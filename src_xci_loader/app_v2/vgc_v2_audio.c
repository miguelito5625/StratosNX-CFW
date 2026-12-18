/*
 * vgc_v2_audio.c — Mezclador de baja latencia (libnx audout 48 kHz estereo Int16)
 * con efecto tactil de navegacion + reproduccion inmediata de jingles .ogg (Tremor).
 */
#include "vgc_v2_audio.h"

#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>
#include <tremor/ivorbisfile.h>

#include "../common/vgc_debug.h"

#define VGC_AUDIO_DEFAULT_SR     48000u
#define VGC_AUDIO_CHANNELS       2u
#define VGC_AUDIO_FRAMES         1024u /* 21.33 ms a 48 kHz -> corte inmediato sin superposicion */
#define VGC_AUDIO_BUF_BYTES      (VGC_AUDIO_FRAMES * VGC_AUDIO_CHANNELS * sizeof(int16_t)) /* 4096 B */
#define VGC_AUDIO_POOL_SIZE      4
#define VGC_AUDIO_MAX_IN_FLIGHT  2

#define VGC_JINGLES_DIR          "sdmc:/config/vgc_cache/jingles"
#define VGC_JINGLE_MAX_FILE_SZ   (512u * 1024u)
#define VGC_JINGLE_MAX_SEC       5u
#define VGC_JINGLE_LRU_CAP       8
#define VGC_JINGLE_MISSING_CAP   128

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    int16_t *samples;    /* Intercalado L,R a g_audio.sample_rate Hz */
    uint32_t frames;
    int      ref_count;
} VgcJinglePcm;

typedef struct {
    uint64_t      tid;
    VgcJinglePcm *pcm;
    uint64_t      stamp;
} VgcJingleCacheEntry;

typedef struct {
    bool           initialized;
    bool           started;
    u32            sample_rate;
    volatile int   stop_flag;

    /* Buffers alineados a 0x1000 para audout */
    AudioOutBuffer buffers[VGC_AUDIO_POOL_SIZE];
    int16_t       *pcm_mem[VGC_AUDIO_POOL_SIZE];
    bool           in_use[VGC_AUDIO_POOL_SIZE];
    int            in_use_count;

    /* Voz 1: tic tactil pre-sintetizado */
    int16_t        tick_pcm[VGC_AUDIO_FRAMES * VGC_AUDIO_CHANNELS];
    bool           tick_active;
    uint32_t       tick_pos;

    /* Voz 2: jingle unico activo (sin superposicion) */
    VgcJinglePcm  *active_jingle;
    uint32_t       jingle_pos;
    int16_t        fade_l;
    int16_t        fade_r;
    uint32_t       fade_rem;

    /* Sincronizacion del hilo mezclador */
    Mutex          mix_mu;
    CondVar        mix_cv;
    Thread         mix_thread;
    bool           mix_thread_started;

    /* Cache LRU en RAM + registro de misses para evitar stat() repetidos */
    Mutex               cache_mu;
    VgcJingleCacheEntry lru[VGC_JINGLE_LRU_CAP];
    uint64_t            lru_clock;
    uint64_t            missing_tids[VGC_JINGLE_MISSING_CAP];
    int                 missing_count;

    /* Hilo decodificador asincrono OGG (Tremor) con contador generacional */
    volatile uint64_t play_gen;
    Mutex             dec_mu;
    CondVar           dec_cv;
    uint64_t          want_tid;
    uint64_t          want_gen;
    bool              has_dec_req;
    Thread            dec_thread;
    bool              dec_thread_started;
} VgcV2AudioState;

static VgcV2AudioState g_audio;

static void jinglePcmAddRefLocked(VgcJinglePcm *p) {
    if (p) p->ref_count++;
}

static void jinglePcmReleaseLocked(VgcJinglePcm *p) {
    if (!p) return;
    p->ref_count--;
    if (p->ref_count <= 0) {
        free(p->samples);
        free(p);
    }
}

static void synthesizeSoftNavTick(int16_t *dst, u32 frames, u32 sample_rate) {
    if (!dst || frames == 0 || sample_rate == 0) return;

    const double sr        = (double)sample_rate;
    const double dur_sec   = (double)frames / sr;
    const double attack_s  = 0.0007;
    const double fadeout_s = 0.0025;
    const double peak_amp  = 0.24 * 32767.0;

    double phase1 = 0.0;
    double phase2 = 0.0;

    for (u32 i = 0; i < frames; i++) {
        double t = (double)i / sr;
        double env = exp(-t / 0.0046);
        if (t < attack_s) {
            double a = t / attack_s;
            env *= 0.5 - 0.5 * cos(M_PI * a);
        }
        double rem = dur_sec - t;
        if (rem < fadeout_s) {
            double f = (rem > 0.0) ? (rem / fadeout_s) : 0.0;
            env *= 0.5 - 0.5 * cos(M_PI * f);
        }
        double f1 = 840.0 + 340.0 * exp(-t / 0.0055);
        phase1 += (2.0 * M_PI * f1) / sr;
        double f2 = 2350.0;
        phase2 += (2.0 * M_PI * f2) / sr;
        double env2 = exp(-t / 0.0019);

        double sample = (sin(phase1) * 0.82 + sin(phase2) * 0.18 * env2) * env * peak_amp;
        if (sample >  32767.0) sample =  32767.0;
        if (sample < -32768.0) sample = -32768.0;

        int16_t s16 = (int16_t)lrint(sample);
        dst[i * 2 + 0] = s16;
        dst[i * 2 + 1] = s16;
    }
}

/* -------------------------------------------------------------------------- */
/* Decodificador Ogg Vorbis (Tremor / libvorbisidec) -> PCM Int16 estereo     */
/* -------------------------------------------------------------------------- */
typedef struct {
    const uint8_t *data;
    size_t         size;
    size_t         pos;
} MemOggCtx;

static size_t memOggRead(void *ptr, size_t size, size_t nmemb, void *ds) {
    MemOggCtx *m = (MemOggCtx *)ds;
    size_t req = size * nmemb;
    if (!m || req == 0 || m->pos >= m->size) return 0;
    size_t avail = m->size - m->pos;
    size_t n = (req < avail) ? req : avail;
    memcpy(ptr, m->data + m->pos, n);
    m->pos += n;
    return n / size;
}

static int memOggSeek(void *ds, ogg_int64_t offset, int whence) {
    MemOggCtx *m = (MemOggCtx *)ds;
    if (!m) return -1;
    ogg_int64_t next = 0;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = (ogg_int64_t)m->pos + offset;
    else if (whence == SEEK_END) next = (ogg_int64_t)m->size + offset;
    else return -1;
    if (next < 0 || (size_t)next > m->size) return -1;
    m->pos = (size_t)next;
    return 0;
}

static long memOggTell(void *ds) {
    MemOggCtx *m = (MemOggCtx *)ds;
    return m ? (long)m->pos : -1;
}

static VgcJinglePcm *decodeOggFile(const char *path, u32 target_sr) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long fsz = ftell(fp);
    if (fsz < 64 || (size_t)fsz > VGC_JINGLE_MAX_FILE_SZ) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }

    uint8_t *raw = (uint8_t *)malloc((size_t)fsz);
    if (!raw) { fclose(fp); return NULL; }
    size_t rd = fread(raw, 1, (size_t)fsz, fp);
    fclose(fp);
    if (rd != (size_t)fsz || memcmp(raw, "OggS", 4) != 0) {
        free(raw);
        return NULL;
    }

    MemOggCtx mctx = { raw, rd, 0 };
    ov_callbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.read_func = memOggRead;
    cbs.seek_func = memOggSeek;
    cbs.tell_func = memOggTell;

    OggVorbis_File vf;
    if (ov_open_callbacks(&mctx, &vf, NULL, 0, cbs) != 0) {
        free(raw);
        return NULL;
    }

    vorbis_info *vi = ov_info(&vf, -1);
    if (!vi || vi->channels <= 0 || vi->rate <= 0) {
        ov_clear(&vf);
        free(raw);
        return NULL;
    }

    int src_ch = vi->channels;
    long src_rate = vi->rate;
    uint32_t max_src_frames = (uint32_t)src_rate * VGC_JINGLE_MAX_SEC;
    if (max_src_frames < 4096u) max_src_frames = 4096u;
    size_t max_src_samples = (size_t)max_src_frames * (size_t)src_ch;

    size_t cap_samples = 65536u;
    ogg_int64_t est = ov_pcm_total(&vf, -1);
    if (est > 0 && (uint64_t)est <= (uint64_t)max_src_frames) {
        cap_samples = (size_t)est * (size_t)src_ch + 4096u;
    }
    int16_t *src_buf = (int16_t *)malloc(cap_samples * sizeof(int16_t));
    if (!src_buf) {
        ov_clear(&vf);
        free(raw);
        return NULL;
    }

    size_t got_samples = 0;
    char tmp[8192];
    int section = 0;
    while (got_samples < max_src_samples) {
        long ret = ov_read(&vf, tmp, sizeof(tmp), &section);
        if (ret == 0) break;
        if (ret < 0) continue;
        size_t n = (size_t)ret / sizeof(int16_t);
        if (got_samples + n > max_src_samples) {
            n = max_src_samples - got_samples;
        }
        if (got_samples + n > cap_samples) {
            size_t ncap = cap_samples * 2u;
            while (ncap < got_samples + n) ncap *= 2u;
            int16_t *nb = (int16_t *)realloc(src_buf, ncap * sizeof(int16_t));
            if (!nb) break;
            src_buf = nb;
            cap_samples = ncap;
        }
        memcpy(src_buf + got_samples, tmp, n * sizeof(int16_t));
        got_samples += n;
    }

    ov_clear(&vf);
    free(raw);

    uint32_t src_frames = (uint32_t)(got_samples / (size_t)src_ch);
    if (src_frames < 64u) {
        free(src_buf);
        return NULL;
    }

    uint32_t max_dst_frames = target_sr * VGC_JINGLE_MAX_SEC;
    double ratio = (double)src_rate / (double)target_sr;
    uint32_t dst_frames = (uint32_t)((double)src_frames / ratio);
    if (dst_frames < 64u) dst_frames = 64u;
    if (dst_frames > max_dst_frames) dst_frames = max_dst_frames;

    int16_t *dst_buf = (int16_t *)malloc((size_t)dst_frames * 2u * sizeof(int16_t));
    if (!dst_buf) {
        free(src_buf);
        return NULL;
    }

    /* Escala suave (~82%) para armonizar con el tic de navegacion sin saturar */
    const float vol = 0.82f;
    if ((u32)src_rate == target_sr && src_ch == 2) {
        for (uint32_t i = 0; i < dst_frames; i++) {
            dst_buf[i * 2 + 0] = (int16_t)lrintf((float)src_buf[i * 2 + 0] * vol);
            dst_buf[i * 2 + 1] = (int16_t)lrintf((float)src_buf[i * 2 + 1] * vol);
        }
    } else {
        for (uint32_t i = 0; i < dst_frames; i++) {
            double sp = (double)i * ratio;
            uint32_t i0 = (uint32_t)sp;
            if (i0 >= src_frames) i0 = src_frames - 1u;
            uint32_t i1 = (i0 + 1u < src_frames) ? (i0 + 1u) : i0;
            float frac = (float)(sp - (double)i0);

            int c1 = (src_ch >= 2) ? 1 : 0;
            float l0 = (float)src_buf[(size_t)i0 * (size_t)src_ch + 0u];
            float l1 = (float)src_buf[(size_t)i1 * (size_t)src_ch + 0u];
            float r0 = (float)src_buf[(size_t)i0 * (size_t)src_ch + (size_t)c1];
            float r1 = (float)src_buf[(size_t)i1 * (size_t)src_ch + (size_t)c1];
            float l = (l0 + (l1 - l0) * frac) * vol;
            float r = (r0 + (r1 - r0) * frac) * vol;
            if (l >  32767.0f) l =  32767.0f;
            if (l < -32768.0f) l = -32768.0f;
            if (r >  32767.0f) r =  32767.0f;
            if (r < -32768.0f) r = -32768.0f;
            dst_buf[i * 2 + 0] = (int16_t)lrintf(l);
            dst_buf[i * 2 + 1] = (int16_t)lrintf(r);
        }
    }
    free(src_buf);

    VgcJinglePcm *out = (VgcJinglePcm *)calloc(1, sizeof(VgcJinglePcm));
    if (!out) {
        free(dst_buf);
        return NULL;
    }
    out->samples   = dst_buf;
    out->frames    = dst_frames;
    out->ref_count = 1;
    return out;
}

/* -------------------------------------------------------------------------- */
/* Helpers de cache LRU y activacion de voz                                   */
/* -------------------------------------------------------------------------- */
static bool isMissingLocked(uint64_t tid) {
    for (int i = 0; i < g_audio.missing_count; i++) {
        if (g_audio.missing_tids[i] == tid) return true;
    }
    return false;
}

static void markMissingLocked(uint64_t tid) {
    if (isMissingLocked(tid)) return;
    if (g_audio.missing_count < VGC_JINGLE_MISSING_CAP) {
        g_audio.missing_tids[g_audio.missing_count++] = tid;
    } else {
        memmove(&g_audio.missing_tids[0], &g_audio.missing_tids[1],
                (VGC_JINGLE_MISSING_CAP - 1) * sizeof(uint64_t));
        g_audio.missing_tids[VGC_JINGLE_MISSING_CAP - 1] = tid;
    }
}

static void clearMissingLocked(uint64_t tid) {
    for (int i = 0; i < g_audio.missing_count; i++) {
        if (g_audio.missing_tids[i] == tid) {
            g_audio.missing_tids[i] = g_audio.missing_tids[g_audio.missing_count - 1];
            g_audio.missing_count--;
            return;
        }
    }
}

static void activateJinglePcm(VgcJinglePcm *pcm) {
    mutexLock(&g_audio.mix_mu);
    if (g_audio.active_jingle && g_audio.jingle_pos < g_audio.active_jingle->frames) {
        uint32_t p = (g_audio.jingle_pos > 0) ? (g_audio.jingle_pos - 1u) : 0u;
        g_audio.fade_l   = g_audio.active_jingle->samples[p * 2u + 0u];
        g_audio.fade_r   = g_audio.active_jingle->samples[p * 2u + 1u];
        g_audio.fade_rem = 64u; /* 1.3 ms anti-clic al cortar el jingle previo */
    }
    VgcJinglePcm *old = g_audio.active_jingle;
    g_audio.active_jingle = pcm; /* Transfiere referencia del llamador */
    g_audio.jingle_pos    = 0;
    condvarWakeOne(&g_audio.mix_cv);
    mutexUnlock(&g_audio.mix_mu);

    if (old) {
        mutexLock(&g_audio.cache_mu);
        jinglePcmReleaseLocked(old);
        mutexUnlock(&g_audio.cache_mu);
    }
}

/* -------------------------------------------------------------------------- */
/* Hilo mezclador 48 kHz (0% CPU en reposo, latencia ~21 ms al navegar)       */
/* -------------------------------------------------------------------------- */
static void drainReleasedNonBlocking(void) {
    for (int iter = 0; iter < VGC_AUDIO_POOL_SIZE; iter++) {
        AudioOutBuffer *rel = NULL;
        u32 count = 0;
        Result rc = audoutGetReleasedAudioOutBuffer(&rel, &count);
        if (R_FAILED(rc) || count == 0 || !rel) break;
        for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
            if (&g_audio.buffers[i] == rel && g_audio.in_use[i]) {
                g_audio.in_use[i] = false;
                if (g_audio.in_use_count > 0) g_audio.in_use_count--;
                break;
            }
        }
    }
}

static void mixWorkerFunc(void *arg) {
    (void)arg;
    while (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) == 0) {
        mutexLock(&g_audio.mix_mu);
        while (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) == 0 &&
               !g_audio.tick_active &&
               g_audio.active_jingle == NULL &&
               g_audio.fade_rem == 0) {
            if (g_audio.in_use_count > 0) {
                mutexUnlock(&g_audio.mix_mu);
                AudioOutBuffer *rel = NULL;
                u32 cnt = 0;
                audoutWaitPlayFinish(&rel, &cnt, 30000000ULL);
                if (rel && cnt > 0) {
                    for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
                        if (&g_audio.buffers[i] == rel && g_audio.in_use[i]) {
                            g_audio.in_use[i] = false;
                            if (g_audio.in_use_count > 0) g_audio.in_use_count--;
                            break;
                        }
                    }
                }
                drainReleasedNonBlocking();
                mutexLock(&g_audio.mix_mu);
                continue;
            }
            condvarWait(&g_audio.mix_cv, &g_audio.mix_mu);
        }

        if (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) != 0) {
            mutexUnlock(&g_audio.mix_mu);
            break;
        }
        mutexUnlock(&g_audio.mix_mu);

        /* Mantener maximo 2 buffers en vuelo (~21-42 ms) para corte inmediato */
        drainReleasedNonBlocking();
        while (g_audio.in_use_count >= VGC_AUDIO_MAX_IN_FLIGHT &&
               __atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) == 0) {
            AudioOutBuffer *rel = NULL;
            u32 cnt = 0;
            audoutWaitPlayFinish(&rel, &cnt, 30000000ULL);
            if (rel && cnt > 0) {
                for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
                    if (&g_audio.buffers[i] == rel && g_audio.in_use[i]) {
                        g_audio.in_use[i] = false;
                        if (g_audio.in_use_count > 0) g_audio.in_use_count--;
                        break;
                    }
                }
            }
            drainReleasedNonBlocking();
        }
        if (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) != 0) break;

        int slot = -1;
        for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
            if (!g_audio.in_use[i]) {
                slot = i;
                break;
            }
        }
        if (slot < 0) continue;

        int16_t *dst = g_audio.pcm_mem[slot];
        memset(dst, 0, VGC_AUDIO_BUF_BYTES);

        VgcJinglePcm *finished_jingle = NULL;
        mutexLock(&g_audio.mix_mu);
        bool any_audio = false;

        /* Anti-clic de salida del jingle interrumpido */
        if (g_audio.fade_rem > 0) {
            any_audio = true;
            uint32_t fn = (g_audio.fade_rem < VGC_AUDIO_FRAMES) ? g_audio.fade_rem : VGC_AUDIO_FRAMES;
            for (uint32_t i = 0; i < fn; i++) {
                float k = (float)(g_audio.fade_rem - i) / 64.0f;
                dst[i * 2 + 0] = (int16_t)((float)g_audio.fade_l * k);
                dst[i * 2 + 1] = (int16_t)((float)g_audio.fade_r * k);
            }
            g_audio.fade_rem -= fn;
        }

        /* Voz 2: jingle personalizado del cartucho */
        if (g_audio.active_jingle) {
            any_audio = true;
            uint32_t rem = g_audio.active_jingle->frames - g_audio.jingle_pos;
            uint32_t n = (rem < VGC_AUDIO_FRAMES) ? rem : VGC_AUDIO_FRAMES;
            const int16_t *src = g_audio.active_jingle->samples + (size_t)g_audio.jingle_pos * 2u;
            for (uint32_t i = 0; i < n * 2u; i++) {
                int32_t s = (int32_t)dst[i] + (int32_t)src[i];
                if (s >  32767) s =  32767;
                if (s < -32768) s = -32768;
                dst[i] = (int16_t)s;
            }
            g_audio.jingle_pos += n;
            if (g_audio.jingle_pos >= g_audio.active_jingle->frames) {
                finished_jingle       = g_audio.active_jingle;
                g_audio.active_jingle = NULL;
                g_audio.jingle_pos    = 0;
            }
        }

        /* Voz 1: tic suave de navegacion */
        if (g_audio.tick_active) {
            any_audio = true;
            uint32_t rem = VGC_AUDIO_FRAMES - g_audio.tick_pos;
            uint32_t n = (rem < VGC_AUDIO_FRAMES) ? rem : VGC_AUDIO_FRAMES;
            const int16_t *src = g_audio.tick_pcm + (size_t)g_audio.tick_pos * 2u;
            for (uint32_t i = 0; i < n * 2u; i++) {
                int32_t s = (int32_t)dst[i] + (int32_t)src[i];
                if (s >  32767) s =  32767;
                if (s < -32768) s = -32768;
                dst[i] = (int16_t)s;
            }
            g_audio.tick_pos += n;
            if (g_audio.tick_pos >= VGC_AUDIO_FRAMES) {
                g_audio.tick_active = false;
                g_audio.tick_pos    = 0;
            }
        }
        mutexUnlock(&g_audio.mix_mu);

        if (finished_jingle) {
            mutexLock(&g_audio.cache_mu);
            jinglePcmReleaseLocked(finished_jingle);
            mutexUnlock(&g_audio.cache_mu);
        }

        if (any_audio) {
            g_audio.buffers[slot].data_size = VGC_AUDIO_BUF_BYTES;
            if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&g_audio.buffers[slot]))) {
                g_audio.in_use[slot] = true;
                g_audio.in_use_count++;
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Hilo decodificador asincrono OGG (nunca bloquea la navegacion a 60 FPS)    */
/* -------------------------------------------------------------------------- */
static void decodeWorkerFunc(void *arg) {
    (void)arg;
    while (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) == 0) {
        uint64_t tid = 0;
        uint64_t gen = 0;

        mutexLock(&g_audio.dec_mu);
        while (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) == 0 && !g_audio.has_dec_req) {
            condvarWait(&g_audio.dec_cv, &g_audio.dec_mu);
        }
        if (__atomic_load_n(&g_audio.stop_flag, __ATOMIC_ACQUIRE) != 0) {
            mutexUnlock(&g_audio.dec_mu);
            break;
        }
        tid = g_audio.want_tid;
        gen = g_audio.want_gen;
        g_audio.has_dec_req = false;
        mutexUnlock(&g_audio.dec_mu);

        if (gen != __atomic_load_n(&g_audio.play_gen, __ATOMIC_ACQUIRE)) continue;

        char path[256];
        snprintf(path, sizeof(path), "%s/%016llX.ogg", VGC_JINGLES_DIR, (unsigned long long)tid);
        struct stat st;
        if (stat(path, &st) != 0) {
            mutexLock(&g_audio.cache_mu);
            markMissingLocked(tid);
            mutexUnlock(&g_audio.cache_mu);
            continue;
        }

        VgcJinglePcm *pcm = decodeOggFile(path, g_audio.sample_rate);
        if (!pcm) continue;

        /* Guardar en cache LRU de 8 elementos */
        VgcJinglePcm *play_ref = NULL;
        mutexLock(&g_audio.cache_mu);
        clearMissingLocked(tid);
        int victim = -1;
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < VGC_JINGLE_LRU_CAP; i++) {
            if (g_audio.lru[i].tid == tid) {
                jinglePcmReleaseLocked(g_audio.lru[i].pcm);
                g_audio.lru[i].pcm = NULL;
                victim = i;
                break;
            }
            if (g_audio.lru[i].pcm == NULL) {
                victim = i;
                break;
            }
            if (g_audio.lru[i].stamp < oldest) {
                oldest = g_audio.lru[i].stamp;
                victim = i;
            }
        }
        if (victim >= 0) {
            if (g_audio.lru[victim].pcm) {
                jinglePcmReleaseLocked(g_audio.lru[victim].pcm);
            }
            g_audio.lru[victim].tid   = tid;
            g_audio.lru[victim].pcm   = pcm; /* La cache toma la ref inicial */
            g_audio.lru[victim].stamp = ++g_audio.lru_clock;
        } else {
            jinglePcmReleaseLocked(pcm);
            pcm = NULL;
        }

        if (pcm && gen == __atomic_load_n(&g_audio.play_gen, __ATOMIC_ACQUIRE)) {
            jinglePcmAddRefLocked(pcm);
            play_ref = pcm;
        }
        mutexUnlock(&g_audio.cache_mu);

        if (play_ref) {
            if (gen == __atomic_load_n(&g_audio.play_gen, __ATOMIC_ACQUIRE)) {
                activateJinglePcm(play_ref);
            } else {
                mutexLock(&g_audio.cache_mu);
                jinglePcmReleaseLocked(play_ref);
                mutexUnlock(&g_audio.cache_mu);
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* API publica                                                                */
/* -------------------------------------------------------------------------- */
bool vgcV2AudioInit(void) {
    memset(&g_audio, 0, sizeof(g_audio));
    mutexInit(&g_audio.mix_mu);
    condvarInit(&g_audio.mix_cv);
    mutexInit(&g_audio.cache_mu);
    mutexInit(&g_audio.dec_mu);
    condvarInit(&g_audio.dec_cv);

    Result rc = audoutInitialize();
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][AUDIO][WARN] audoutInitialize fallo (0x%X); audio deshabilitado.", rc);
        return false;
    }

    u32 sr = audoutGetSampleRate();
    u32 ch = audoutGetChannelCount();
    PcmFormat fmt = audoutGetPcmFormat();
    if (sr == 0) sr = VGC_AUDIO_DEFAULT_SR;

    if (ch != VGC_AUDIO_CHANNELS || fmt != PcmFormat_Int16) {
        vgcLog("[XCI-APP-V2][AUDIO][WARN] Formato audout inesperado (sr=%u ch=%u fmt=%d); audio deshabilitado.",
               sr, ch, (int)fmt);
        audoutExit();
        return false;
    }

    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][AUDIO][WARN] audoutStartAudioOut fallo (0x%X); audio deshabilitado.", rc);
        audoutExit();
        return false;
    }

    g_audio.sample_rate = sr;
    synthesizeSoftNavTick(g_audio.tick_pcm, VGC_AUDIO_FRAMES, sr);

    for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
        g_audio.pcm_mem[i] = (int16_t *)memalign(0x1000, VGC_AUDIO_BUF_BYTES);
        if (!g_audio.pcm_mem[i]) {
            vgcLog("[XCI-APP-V2][AUDIO][WARN] Sin memoria para buffer %d; audio deshabilitado.", i);
            vgcV2AudioExit();
            return false;
        }
        memset(g_audio.pcm_mem[i], 0, VGC_AUDIO_BUF_BYTES);
        memset(&g_audio.buffers[i], 0, sizeof(AudioOutBuffer));
        g_audio.buffers[i].next        = NULL;
        g_audio.buffers[i].buffer      = g_audio.pcm_mem[i];
        g_audio.buffers[i].buffer_size = VGC_AUDIO_BUF_BYTES;
        g_audio.buffers[i].data_size   = VGC_AUDIO_BUF_BYTES;
        g_audio.buffers[i].data_offset = 0;
        g_audio.in_use[i]              = false;
    }

    g_audio.initialized = true;
    g_audio.started     = true;

    u32 cur_core = svcGetCurrentProcessorNumber();
    int alt_core = (cur_core == 0) ? 1 : 0;

    if (R_SUCCEEDED(threadCreate(&g_audio.mix_thread, mixWorkerFunc, NULL, NULL, 0x10000, 0x2B, alt_core)) ||
        R_SUCCEEDED(threadCreate(&g_audio.mix_thread, mixWorkerFunc, NULL, NULL, 0x10000, 0x2C, -2))) {
        if (R_SUCCEEDED(threadStart(&g_audio.mix_thread))) {
            g_audio.mix_thread_started = true;
        } else {
            threadClose(&g_audio.mix_thread);
        }
    }

    if (R_SUCCEEDED(threadCreate(&g_audio.dec_thread, decodeWorkerFunc, NULL, NULL, 0x20000, 0x30, alt_core)) ||
        R_SUCCEEDED(threadCreate(&g_audio.dec_thread, decodeWorkerFunc, NULL, NULL, 0x20000, 0x30, -2))) {
        if (R_SUCCEEDED(threadStart(&g_audio.dec_thread))) {
            g_audio.dec_thread_started = true;
        } else {
            threadClose(&g_audio.dec_thread);
        }
    }

    vgcLog("[XCI-APP-V2][AUDIO] Motor de sonido + jingles OGG listo (sr=%u Hz, mix=%d, dec=%d).",
           sr, g_audio.mix_thread_started ? 1 : 0, g_audio.dec_thread_started ? 1 : 0);
    return true;
}

void vgcV2AudioPoll(void) {
    /* El hilo mezclador gestiona el drenado y la mezcla de forma autonoma. */
}

void vgcV2AudioPlayNavTick(void) {
    if (!g_audio.initialized || !g_audio.started || !g_audio.mix_thread_started) return;
    mutexLock(&g_audio.mix_mu);
    g_audio.tick_active = true;
    g_audio.tick_pos    = 0;
    condvarWakeOne(&g_audio.mix_cv);
    mutexUnlock(&g_audio.mix_mu);
}

void vgcV2AudioStopJingle(void) {
    if (!g_audio.initialized) return;
    __atomic_add_fetch(&g_audio.play_gen, 1ULL, __ATOMIC_ACQ_REL);
    activateJinglePcm(NULL);
}

void vgcV2AudioPlayJingle(uint64_t base_title_id) {
    if (!g_audio.initialized || !g_audio.started || !g_audio.mix_thread_started) return;

    uint64_t gen = __atomic_add_fetch(&g_audio.play_gen, 1ULL, __ATOMIC_ACQ_REL);
    /* Detener inmediatamente el sonido anterior para evitar cualquier superposicion */
    activateJinglePcm(NULL);

    uint64_t tid = base_title_id & ~0xFFFULL;
    if (tid == 0 || (tid >> 56) >= 0xFDULL) return;

    /* 1. Busqueda instantanea en cache LRU en RAM (0 ms SD I/O) */
    VgcJinglePcm *hit = NULL;
    bool known_missing = false;
    mutexLock(&g_audio.cache_mu);
    for (int i = 0; i < VGC_JINGLE_LRU_CAP; i++) {
        if (g_audio.lru[i].tid == tid && g_audio.lru[i].pcm != NULL) {
            g_audio.lru[i].stamp = ++g_audio.lru_clock;
            jinglePcmAddRefLocked(g_audio.lru[i].pcm);
            hit = g_audio.lru[i].pcm;
            break;
        }
    }
    if (!hit) {
        known_missing = isMissingLocked(tid);
    }
    mutexUnlock(&g_audio.cache_mu);

    if (hit) {
        activateJinglePcm(hit);
        return;
    }
    if (known_missing || !g_audio.dec_thread_started) return;

    /* 2. Decodificacion asincrona en segundo plano (descarta obsoletos si el usuario navega rapido) */
    mutexLock(&g_audio.dec_mu);
    g_audio.want_tid    = tid;
    g_audio.want_gen    = gen;
    g_audio.has_dec_req = true;
    condvarWakeOne(&g_audio.dec_cv);
    mutexUnlock(&g_audio.dec_mu);
}

void vgcV2AudioNotifyJingleUpdated(uint64_t base_title_id) {
    if (!g_audio.initialized) return;
    uint64_t tid = base_title_id & ~0xFFFULL;
    if (tid == 0) return;

    mutexLock(&g_audio.cache_mu);
    clearMissingLocked(tid);
    for (int i = 0; i < VGC_JINGLE_LRU_CAP; i++) {
        if (g_audio.lru[i].tid == tid && g_audio.lru[i].pcm != NULL) {
            jinglePcmReleaseLocked(g_audio.lru[i].pcm);
            g_audio.lru[i].pcm = NULL;
            g_audio.lru[i].tid = 0;
        }
    }
    mutexUnlock(&g_audio.cache_mu);
}

void vgcV2AudioExit(void) {
    __atomic_store_n(&g_audio.stop_flag, 1, __ATOMIC_RELEASE);

    if (g_audio.dec_thread_started) {
        mutexLock(&g_audio.dec_mu);
        condvarWakeAll(&g_audio.dec_cv);
        mutexUnlock(&g_audio.dec_mu);
        threadWaitForExit(&g_audio.dec_thread);
        threadClose(&g_audio.dec_thread);
        g_audio.dec_thread_started = false;
    }

    if (g_audio.mix_thread_started) {
        mutexLock(&g_audio.mix_mu);
        condvarWakeAll(&g_audio.mix_cv);
        mutexUnlock(&g_audio.mix_mu);
        threadWaitForExit(&g_audio.mix_thread);
        threadClose(&g_audio.mix_thread);
        g_audio.mix_thread_started = false;
    }

    if (g_audio.active_jingle) {
        jinglePcmReleaseLocked(g_audio.active_jingle);
        g_audio.active_jingle = NULL;
    }
    for (int i = 0; i < VGC_JINGLE_LRU_CAP; i++) {
        if (g_audio.lru[i].pcm) {
            jinglePcmReleaseLocked(g_audio.lru[i].pcm);
            g_audio.lru[i].pcm = NULL;
        }
        g_audio.lru[i].tid = 0;
    }

    if (g_audio.started) {
        audoutStopAudioOut();
        g_audio.started = false;
    }
    if (g_audio.initialized) {
        audoutExit();
        g_audio.initialized = false;
    }
    for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
        if (g_audio.pcm_mem[i]) {
            free(g_audio.pcm_mem[i]);
            g_audio.pcm_mem[i] = NULL;
        }
        g_audio.in_use[i] = false;
    }
    g_audio.in_use_count = 0;
}
