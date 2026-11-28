/*
 * vgc_v2_audio.c — Efecto de sonido digital suave tipo "tic" (estilo Home UI) para XCI Loader NX.
 * Diseno:
 *  - Pre-sintetiza una sola vez un tono corto (~20 ms) en formato 48 kHz estereo Int16.
 *  - Pool de 4 buffers alineados a 0x1000 (4096 bytes cada uno = 1024 muestras = 21.33 ms).
 *  - Reproduccion 100% no bloqueante mediante audoutAppendAudioOutBuffer + drenado inmediato.
 */
#include "vgc_v2_audio.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include <switch.h>

#include "../common/vgc_debug.h"

#define VGC_AUDIO_SAMPLE_RATE  48000u
#define VGC_AUDIO_CHANNELS     2u
#define VGC_AUDIO_FRAMES       1024u /* 21.33 ms a 48 kHz */
#define VGC_AUDIO_BUF_BYTES    (VGC_AUDIO_FRAMES * VGC_AUDIO_CHANNELS * sizeof(int16_t)) /* 4096 bytes (0x1000) */
#define VGC_AUDIO_POOL_SIZE    4
#define VGC_AUDIO_MAX_QUEUED   2

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    bool           initialized;
    bool           started;
    AudioOutBuffer buffers[VGC_AUDIO_POOL_SIZE];
    int16_t       *pcm_mem[VGC_AUDIO_POOL_SIZE];
    bool           in_use[VGC_AUDIO_POOL_SIZE];
    int            in_use_count;
} VgcV2AudioState;

static VgcV2AudioState g_audio;

static void synthesizeSoftNavTick(int16_t *dst, u32 frames, u32 sample_rate) {
    if (!dst || frames == 0 || sample_rate == 0) return;

    const double sr        = (double)sample_rate;
    const double dur_sec   = (double)frames / sr;
    const double attack_s  = 0.0007;  /* 0.7 ms subida suave sin chasquido DC */
    const double fadeout_s = 0.0025;  /* 2.5 ms caida final limpia a cero */
    const double peak_amp  = 0.24 * 32767.0; /* Volumen suave y refinado (~-12 dBFS) */

    double phase1 = 0.0;
    double phase2 = 0.0;

    for (u32 i = 0; i < frames; i++) {
        double t = (double)i / sr;

        /* Envolvente suave: ataque instantaneo limpio + decaimiento exponencial corto */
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

        /* Tono principal con leve deslizamiento descendente (1180 Hz -> 840 Hz) */
        double f1 = 840.0 + 340.0 * exp(-t / 0.0055);
        phase1 += (2.0 * M_PI * f1) / sr;

        /* Armonico digital sutil (~2350 Hz) muy breve para definicion tactil tipo Home */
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

static void drainReleasedBuffers(void) {
    if (!g_audio.started) return;

    for (int iter = 0; iter < VGC_AUDIO_POOL_SIZE; iter++) {
        AudioOutBuffer *rel = NULL;
        u32 count = 0;
        Result rc = audoutGetReleasedAudioOutBuffer(&rel, &count);
        if (R_FAILED(rc) || count == 0 || !rel) {
            break;
        }
        for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
            if (&g_audio.buffers[i] == rel && g_audio.in_use[i]) {
                g_audio.in_use[i] = false;
                if (g_audio.in_use_count > 0) g_audio.in_use_count--;
                break;
            }
        }
    }
}

bool vgcV2AudioInit(void) {
    memset(&g_audio, 0, sizeof(g_audio));

    Result rc = audoutInitialize();
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][AUDIO][WARN] audoutInitialize fallo (0x%X); audio deshabilitado.", rc);
        return false;
    }

    u32 sr = audoutGetSampleRate();
    u32 ch = audoutGetChannelCount();
    PcmFormat fmt = audoutGetPcmFormat();
    if (sr == 0) sr = VGC_AUDIO_SAMPLE_RATE;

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

    /* Reservar pool de buffers alineados a 0x1000 y pre-sintetizar el tic una sola vez */
    for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
        g_audio.pcm_mem[i] = (int16_t *)memalign(0x1000, VGC_AUDIO_BUF_BYTES);
        if (!g_audio.pcm_mem[i]) {
            vgcLog("[XCI-APP-V2][AUDIO][WARN] Sin memoria para buffer %d; audio deshabilitado.", i);
            vgcV2AudioExit();
            return false;
        }
        if (i == 0) {
            synthesizeSoftNavTick(g_audio.pcm_mem[0], VGC_AUDIO_FRAMES, sr);
        } else {
            memcpy(g_audio.pcm_mem[i], g_audio.pcm_mem[0], VGC_AUDIO_BUF_BYTES);
        }
        memset(&g_audio.buffers[i], 0, sizeof(AudioOutBuffer));
        g_audio.buffers[i].next        = NULL;
        g_audio.buffers[i].buffer      = g_audio.pcm_mem[i];
        g_audio.buffers[i].buffer_size = VGC_AUDIO_BUF_BYTES;
        g_audio.buffers[i].data_size   = VGC_AUDIO_BUF_BYTES;
        g_audio.buffers[i].data_offset = 0;
        g_audio.in_use[i]              = false;
    }

    g_audio.initialized  = true;
    g_audio.started      = true;
    g_audio.in_use_count = 0;
    vgcLog("[XCI-APP-V2][AUDIO] Motor de sonido listo (sr=%u Hz, %u frames, pool=%d).",
           sr, VGC_AUDIO_FRAMES, VGC_AUDIO_POOL_SIZE);
    return true;
}

void vgcV2AudioPoll(void) {
    if (!g_audio.initialized) return;
    if (g_audio.in_use_count > 0) {
        drainReleasedBuffers();
    }
}

void vgcV2AudioPlayNavTick(void) {
    if (!g_audio.initialized || !g_audio.started) return;

    /* Liberar buffers ya reproducidos antes de encolar uno nuevo */
    drainReleasedBuffers();

    /* Evitar acumulacion de cola en desplazamientos ultra rapidos */
    if (g_audio.in_use_count >= VGC_AUDIO_MAX_QUEUED) {
        return;
    }

    int slot = -1;
    for (int i = 0; i < VGC_AUDIO_POOL_SIZE; i++) {
        if (!g_audio.in_use[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return;

    Result rc = audoutAppendAudioOutBuffer(&g_audio.buffers[slot]);
    if (R_SUCCEEDED(rc)) {
        g_audio.in_use[slot] = true;
        g_audio.in_use_count++;
    }
}

void vgcV2AudioExit(void) {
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
