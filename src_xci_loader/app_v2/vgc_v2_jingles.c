/*
 * vgc_v2_jingles.c — Descarga incremental en segundo plano, validacion SHA-256/OggS,
 * escritura atomica (.part -> .ogg) y telemetria de progreso individual para XCI Loader NX V2.
 */
#include "vgc_v2_jingles.h"
#include "vgc_v2_audio.h"
#include "vgc_v2_nextendo.h"
#include "../common/vgc_debug.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __SWITCH__
#include <curl/curl.h>
#endif

#define VGC_JG_DIR             "sdmc:/config/vgc_cache/jingles"
#define VGC_JG_MANIFEST        "sdmc:/config/vgc_cache/jingles/manifest.tsv"
#define VGC_JG_MANIFEST_TMP    "sdmc:/config/vgc_cache/jingles/manifest.tsv.tmp"
#define VGC_JG_REMOTE_BASE     "https://raw.githubusercontent.com/miguelito5625/StratosNX-CFW/master/jinglesgames/"
#define VGC_JG_REMOTE_CATALOG  "https://raw.githubusercontent.com/miguelito5625/StratosNX-CFW/master/jinglesgames/catalog.json"
#define VGC_JG_CERTS_DIR       "sdmc:/switch/SwitchU/cards/certs/"

#define VGC_JG_MAX_CAT_BYTES   (512u * 1024u)
#define VGC_JG_MAX_FILE_BYTES  (512u * 1024u)
#define VGC_JG_MAX_REMOTE_ENT  512
#define VGC_JG_MAX_MANIF_ENT   512

static const char *const kJgRootCerts[] = {
    "gts-root-r4.pem",
    "gts-root-r1.pem",
    "isrg-root-x1.pem",
    "isrg-root-x2.pem",
    "gts-root-r3.pem",
    "globalsign-root-r3.pem",
};

/* -------------------------------------------------------------------------- */
/* SHA-256 compacto (FIPS 180-4) para integridad y deteccion de cambios       */
/* -------------------------------------------------------------------------- */
typedef struct {
    uint32_t state[8];
    uint8_t  buf[64];
    uint64_t bitlen;
    size_t   buflen;
} JgSha256;

static inline uint32_t shaRotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256Transform(JgSha256 *ctx, const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8)  |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = shaRotr(w[i - 15], 7) ^ shaRotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = shaRotr(w[i - 2], 17) ^ shaRotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = shaRotr(e, 6) ^ shaRotr(e, 11) ^ shaRotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = shaRotr(a, 2) ^ shaRotr(a, 13) ^ shaRotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256Init(JgSha256 *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256Update(JgSha256 *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            sha256Transform(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buflen = 0;
        }
    }
}

static void sha256FinalHex(JgSha256 *ctx, char out_hex[65]) {
    uint64_t total_bits = ctx->bitlen + (uint64_t)ctx->buflen * 8ULL;
    ctx->buf[ctx->buflen++] = 0x80u;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        sha256Transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; i--) {
        ctx->buf[ctx->buflen++] = (uint8_t)((total_bits >> (i * 8)) & 0xFFu);
    }
    sha256Transform(ctx, ctx->buf);
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) {
            out_hex[i * 8 + j] = kHex[(ctx->state[i] >> ((7 - j) * 4)) & 0xFu];
        }
    }
    out_hex[64] = '\0';
}

static void toLowerStr(char *s) {
    if (!s) return;
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

/* -------------------------------------------------------------------------- */
/* Resolucion de BaseTitleID                                                  */
/* -------------------------------------------------------------------------- */
static bool isValidSwitchTid(uint64_t tid) {
    return (tid != 0 && (tid >> 56) < 0xFDULL);
}

static uint64_t parseTidFromFilename(const char *name) {
    if (!name) return 0;
    for (const char *p = name; *p; p++) {
        if (*p == '[' || *p == '(' || *p == ' ' || *p == '_' || *p == '/') {
            const char *q = p + 1;
            int hex = 0;
            while (hex < 16 && isxdigit((unsigned char)q[hex])) hex++;
            if (hex == 16 && !isxdigit((unsigned char)q[16])) {
                char tmp[17];
                memcpy(tmp, q, 16);
                tmp[16] = '\0';
                uint64_t tid = strtoull(tmp, NULL, 16);
                if (isValidSwitchTid(tid) && (tid >> 48) == 0x0100ULL) {
                    return tid & ~0xFFFULL;
                }
            }
        }
    }
    return 0;
}

uint64_t vgcV2JingleResolveBaseTid(const VgcV2GameEntry *g) {
    if (!g) return 0;
    if (isValidSwitchTid(g->title_id)) {
        return g->title_id & ~0xFFFULL;
    }
    uint64_t from_name = parseTidFromFilename(g->filename);
    if (from_name != 0) return from_name;
    return parseTidFromFilename(g->path);
}

/* -------------------------------------------------------------------------- */
/* Parser JSON ligero para catalog.json remoto                                */
/* -------------------------------------------------------------------------- */
typedef struct {
    uint64_t tid;
    char     tid_hex[17];
    char     file[48];
    size_t   size_bytes;
    char     sha256[65];
} RemoteCatalogEntry;

typedef struct {
    const char *p;
    const char *end;
} JgJsonCur;

static void jgSkipWs(JgJsonCur *c) {
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static bool jgReadStr(JgJsonCur *c, char *out, size_t out_sz) {
    jgSkipWs(c);
    if (c->p >= c->end || *c->p != '"') return false;
    c->p++;
    size_t len = 0;
    while (c->p < c->end && *c->p != '"') {
        char ch = *c->p++;
        if (ch == '\\' && c->p < c->end) {
            char esc = *c->p++;
            switch (esc) {
                case '"':  ch = '"';  break;
                case '\\': ch = '\\'; break;
                case '/':  ch = '/';  break;
                case 'n':  ch = '\n'; break;
                case 'r':  ch = '\r'; break;
                case 't':  ch = '\t'; break;
                default:   ch = esc;  break;
            }
        }
        if (out && len + 1 < out_sz) out[len++] = ch;
    }
    if (c->p >= c->end || *c->p != '"') return false;
    c->p++;
    if (out && out_sz > 0) out[len] = '\0';
    return true;
}

static bool jgReadUint64(JgJsonCur *c, uint64_t *out_val) {
    jgSkipWs(c);
    if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return false;
    const char *start = c->p;
    while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
    if (c->p < c->end && (*c->p == '.' || *c->p == 'e' || *c->p == 'E')) {
        c->p = start;
        return false;
    }
    char tmp[32];
    size_t n = (size_t)(c->p - start);
    if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
    memcpy(tmp, start, n);
    tmp[n] = '\0';
    if (out_val) *out_val = strtoull(tmp, NULL, 10);
    return true;
}

static bool jgSkipVal(JgJsonCur *c, int depth) {
    if (depth > 16) return false;
    jgSkipWs(c);
    if (c->p >= c->end) return false;
    char ch = *c->p;
    if (ch == '"') return jgReadStr(c, NULL, 0);
    if (ch == '{') {
        c->p++;
        jgSkipWs(c);
        if (c->p < c->end && *c->p == '}') { c->p++; return true; }
        while (c->p < c->end) {
            if (!jgReadStr(c, NULL, 0)) return false;
            jgSkipWs(c);
            if (c->p >= c->end || *c->p != ':') return false;
            c->p++;
            if (!jgSkipVal(c, depth + 1)) return false;
            jgSkipWs(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == '}') { c->p++; return true; }
            return false;
        }
        return false;
    }
    if (ch == '[') {
        c->p++;
        jgSkipWs(c);
        if (c->p < c->end && *c->p == ']') { c->p++; return true; }
        while (c->p < c->end) {
            if (!jgSkipVal(c, depth + 1)) return false;
            jgSkipWs(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == ']') { c->p++; return true; }
            return false;
        }
        return false;
    }
    while (c->p < c->end) {
        char v = *c->p;
        if (v == ',' || v == '}' || v == ']' || v == ' ' || v == '\t' || v == '\r' || v == '\n') break;
        c->p++;
    }
    return true;
}

static int parseRemoteCatalogJson(const char *json, size_t len, RemoteCatalogEntry *out, int max_out) {
    JgJsonCur c = { json, json + len };
    jgSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return 0;
    c.p++;
    jgSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return 0;

    int count = 0;
    while (c.p < c.end) {
        char top_key[32];
        if (!jgReadStr(&c, top_key, sizeof(top_key))) break;
        jgSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') break;
        c.p++;
        jgSkipWs(&c);

        if (c.p < c.end && *c.p == '{' && strlen(top_key) == 16 && count < max_out) {
            RemoteCatalogEntry ent;
            memset(&ent, 0, sizeof(ent));
            char *ep = NULL;
            ent.tid = strtoull(top_key, &ep, 16) & ~0xFFFULL;
            snprintf(ent.tid_hex, sizeof(ent.tid_hex), "%016llX", (unsigned long long)ent.tid);
            snprintf(ent.file, sizeof(ent.file), "%s.ogg", ent.tid_hex);

            c.p++;
            jgSkipWs(&c);
            bool obj_ok = true;
            if (c.p < c.end && *c.p == '}') {
                c.p++;
            } else {
                while (c.p < c.end) {
                    char fkey[32];
                    if (!jgReadStr(&c, fkey, sizeof(fkey))) { obj_ok = false; break; }
                    jgSkipWs(&c);
                    if (c.p >= c.end || *c.p != ':') { obj_ok = false; break; }
                    c.p++;
                    if (strcmp(fkey, "file") == 0) {
                        jgReadStr(&c, ent.file, sizeof(ent.file));
                    } else if (strcmp(fkey, "sha256") == 0) {
                        jgReadStr(&c, ent.sha256, sizeof(ent.sha256));
                        toLowerStr(ent.sha256);
                    } else if (strcmp(fkey, "size_bytes") == 0) {
                        uint64_t sz = 0;
                        if (jgReadUint64(&c, &sz)) ent.size_bytes = (size_t)sz;
                        else jgSkipVal(&c, 1);
                    } else {
                        if (!jgSkipVal(&c, 1)) { obj_ok = false; break; }
                    }
                    jgSkipWs(&c);
                    if (c.p < c.end && *c.p == ',') { c.p++; continue; }
                    if (c.p < c.end && *c.p == '}') { c.p++; break; }
                    obj_ok = false;
                    break;
                }
            }
            if (!obj_ok) break;
            if (ent.tid != 0 && ep && *ep == '\0' && ent.file[0]) {
                out[count++] = ent;
            }
        } else {
            if (!jgSkipVal(&c, 1)) break;
        }

        jgSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        break;
    }
    return count;
}

/* -------------------------------------------------------------------------- */
/* Manifest local (sdmc:/config/vgc_cache/jingles/manifest.tsv)               */
/* -------------------------------------------------------------------------- */
typedef struct {
    char   tid_hex[17];
    size_t size;
    char   sha256[65];
} LocalManifestEntry;

static int loadLocalManifest(LocalManifestEntry *out, int max_out) {
    FILE *fp = fopen(VGC_JG_MANIFEST, "r");
    if (!fp) return 0;
    int n = 0;
    char line[160];
    while (fgets(line, sizeof(line), fp) && n < max_out) {
        if (line[0] == '\0' || line[0] == '#') continue;
        char *p1 = strchr(line, '|');
        if (!p1) continue;
        char *p2 = strchr(p1 + 1, '|');
        if (!p2) continue;
        *p1 = '\0';
        *p2 = '\0';
        char *sha = p2 + 1;
        size_t sl = strlen(sha);
        while (sl > 0 && (sha[sl - 1] == '\r' || sha[sl - 1] == '\n' || sha[sl - 1] == ' ')) sha[--sl] = '\0';
        if (strlen(line) == 16 && sl == 64) {
            snprintf(out[n].tid_hex, sizeof(out[n].tid_hex), "%s", line);
            out[n].size = (size_t)strtoull(p1 + 1, NULL, 10);
            snprintf(out[n].sha256, sizeof(out[n].sha256), "%s", sha);
            toLowerStr(out[n].sha256);
            n++;
        }
    }
    fclose(fp);
    return n;
}

static int findManifestIdx(const LocalManifestEntry *m, int count, const char *tid_hex) {
    for (int i = 0; i < count; i++) {
        if (strcmp(m[i].tid_hex, tid_hex) == 0) return i;
    }
    return -1;
}

static void upsertManifest(LocalManifestEntry *m, int *count, int max_out,
                           const char *tid_hex, size_t sz, const char *sha256) {
    int idx = findManifestIdx(m, *count, tid_hex);
    if (idx < 0) {
        if (*count >= max_out) return;
        idx = (*count)++;
    }
    snprintf(m[idx].tid_hex, sizeof(m[idx].tid_hex), "%s", tid_hex);
    m[idx].size = sz;
    snprintf(m[idx].sha256, sizeof(m[idx].sha256), "%s", sha256);
    toLowerStr(m[idx].sha256);
}

static void ensureJinglesDirs(void) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/vgc_cache", 0777);
    mkdir(VGC_JG_DIR, 0777);
}

static void saveLocalManifestAtomic(const LocalManifestEntry *m, int count) {
    ensureJinglesDirs();
    FILE *fp = fopen(VGC_JG_MANIFEST_TMP, "wb");
    if (!fp) return;
    for (int i = 0; i < count; i++) {
        fprintf(fp, "%s|%zu|%s\n", m[i].tid_hex, m[i].size, m[i].sha256);
    }
    fflush(fp);
    fclose(fp);
    remove(VGC_JG_MANIFEST);
    rename(VGC_JG_MANIFEST_TMP, VGC_JG_MANIFEST);
}

static bool inspectLocalOggFile(const char *path, bool need_hash, size_t *out_size, char out_sha[65]) {
    if (out_size) *out_size = 0;
    if (out_sha) out_sha[0] = '\0';
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t hdr[4];
    if (fread(hdr, 1, 4, fp) != 4 || memcmp(hdr, "OggS", 4) != 0) {
        fclose(fp);
        return false;
    }
    if (need_hash && out_sha) {
        JgSha256 sha;
        sha256Init(&sha);
        sha256Update(&sha, hdr, 4);
        uint8_t buf[8192];
        size_t rd;
        while ((rd = fread(buf, 1, sizeof(buf), fp)) > 0) {
            sha256Update(&sha, buf, rd);
        }
        sha256FinalHex(&sha, out_sha);
    }
    fclose(fp);
    if (out_size) *out_size = (size_t)st.st_size;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Transporte libcurl en hilo de fondo con progreso individual                */
/* -------------------------------------------------------------------------- */
#ifdef __SWITCH__
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} JgMemBuf;

static size_t jgWriteMemCb(char *ptr, size_t size, size_t nmemb, void *ud) {
    JgMemBuf *b = (JgMemBuf *)ud;
    size_t add = size * nmemb;
    if (!b || add == 0) return add;
    if (b->len + add > VGC_JG_MAX_CAT_BYTES) return 0;
    if (b->len + add + 1u > b->cap) {
        size_t ncap = (b->cap > 0) ? b->cap * 2u : 8192u;
        while (ncap < b->len + add + 1u) ncap *= 2u;
        if (ncap > VGC_JG_MAX_CAT_BYTES + 1u) ncap = VGC_JG_MAX_CAT_BYTES + 1u;
        char *nb = (char *)realloc(b->data, ncap);
        if (!nb) return 0;
        b->data = nb;
        b->cap  = ncap;
    }
    memcpy(b->data + b->len, ptr, add);
    b->len += add;
    b->data[b->len] = '\0';
    return add;
}

typedef struct {
    FILE     *fp;
    JgSha256  sha;
    size_t    bytes;
    uint8_t   header[4];
    size_t    header_len;
} JgFileSink;

static size_t jgWriteFileCb(char *ptr, size_t size, size_t nmemb, void *ud) {
    JgFileSink *s = (JgFileSink *)ud;
    size_t add = size * nmemb;
    if (!s || !s->fp || add == 0) return add;
    if (s->bytes + add > VGC_JG_MAX_FILE_BYTES) return 0;
    if (fwrite(ptr, 1, add, s->fp) != add) return 0;
    sha256Update(&s->sha, (const uint8_t *)ptr, add);
    if (s->header_len < 4) {
        size_t take = 4 - s->header_len;
        if (add < take) take = add;
        memcpy(s->header + s->header_len, ptr, take);
        s->header_len += take;
    }
    s->bytes += add;
    return add;
}

typedef struct {
    VgcV2JinglesManager *mgr;
    int                  item_idx;
    size_t               expected_size;
    int                  last_pct;
} JgProgCtx;

static int jgXferCb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                    curl_off_t ultotal, curl_off_t ulnow) {
    (void)ultotal; (void)ulnow;
    JgProgCtx *ctx = (JgProgCtx *)clientp;
    if (!ctx || !ctx->mgr) return 0;
    if (__atomic_load_n(&ctx->mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) return 1;

    if (ctx->item_idx >= 0) {
        double tot = (dltotal > 0) ? (double)dltotal : (double)ctx->expected_size;
        if (tot > 0.0 && dlnow >= 0) {
            float p = (float)((double)dlnow / tot);
            if (p < 0.0f) p = 0.0f;
            if (p > 0.99f) p = 0.99f;
            int pct = (int)(p * 100.0f);
            if (pct != ctx->last_pct) {
                ctx->last_pct = pct;
                mutexLock(&ctx->mgr->hud_mu);
                if (ctx->item_idx < ctx->mgr->hud_item_count) {
                    ctx->mgr->hud_items[ctx->item_idx].progress = p;
                    snprintf(ctx->mgr->hud_items[ctx->item_idx].status_text,
                             sizeof(ctx->mgr->hud_items[ctx->item_idx].status_text), "%d%%", pct);
                }
                mutexUnlock(&ctx->mgr->hud_mu);
            }
        }
    }
    return 0;
}

static bool jgIsCertErr(CURLcode rc) {
    return rc == CURLE_PEER_FAILED_VERIFICATION ||
           rc == CURLE_SSL_CONNECT_ERROR ||
           rc == CURLE_SSL_ISSUER_ERROR ||
           rc == CURLE_SSL_INVALIDCERTSTATUS ||
           rc == CURLE_SSL_CACERT_BADFILE;
}

static void jgApplyTls(CURL *curl, const VgcV2JinglesManager *mgr) {
    if (mgr->cert_fallback_insecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else if (mgr->cached_cert_path[0]) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, mgr->cached_cert_path);
    }
}

static CURLcode jgPerformMem(CURL *curl, VgcV2JinglesManager *mgr, JgMemBuf *buf) {
    jgApplyTls(curl, mgr);
    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK && jgIsCertErr(rc) && !mgr->cert_fallback_insecure &&
        __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        bool resolved = false;
        struct stat st;
        for (size_t i = 0; i < sizeof(kJgRootCerts) / sizeof(kJgRootCerts[0]); i++) {
            if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
            char cpath[192];
            snprintf(cpath, sizeof(cpath), "%s%s", VGC_JG_CERTS_DIR, kJgRootCerts[i]);
            if (stat(cpath, &st) != 0) continue;
            buf->len = 0;
            if (buf->data) buf->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, cpath);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                snprintf(mgr->cached_cert_path, sizeof(mgr->cached_cert_path), "%s", cpath);
                resolved = true;
                break;
            }
            if (!jgIsCertErr(rc)) break;
        }
        if (!resolved && jgIsCertErr(rc) && __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0) {
            buf->len = 0;
            if (buf->data) buf->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) mgr->cert_fallback_insecure = true;
        }
    }
    return rc;
}

static bool jgResetPartFile(JgFileSink *sink, const char *part_path) {
    if (sink->fp) {
        fclose(sink->fp);
        sink->fp = NULL;
    }
    remove(part_path);
    sha256Init(&sink->sha);
    sink->bytes      = 0;
    sink->header_len = 0;
    sink->fp         = fopen(part_path, "wb");
    return (sink->fp != NULL);
}

static CURLcode jgPerformFile(CURL *curl, VgcV2JinglesManager *mgr, JgFileSink *sink, const char *part_path) {
    jgApplyTls(curl, mgr);
    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK && jgIsCertErr(rc) && !mgr->cert_fallback_insecure &&
        __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        bool resolved = false;
        struct stat st;
        for (size_t i = 0; i < sizeof(kJgRootCerts) / sizeof(kJgRootCerts[0]); i++) {
            if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
            char cpath[192];
            snprintf(cpath, sizeof(cpath), "%s%s", VGC_JG_CERTS_DIR, kJgRootCerts[i]);
            if (stat(cpath, &st) != 0) continue;
            if (!jgResetPartFile(sink, part_path)) return CURLE_WRITE_ERROR;
            curl_easy_setopt(curl, CURLOPT_CAINFO, cpath);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                snprintf(mgr->cached_cert_path, sizeof(mgr->cached_cert_path), "%s", cpath);
                resolved = true;
                break;
            }
            if (!jgIsCertErr(rc)) break;
        }
        if (!resolved && jgIsCertErr(rc) && __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0) {
            if (!jgResetPartFile(sink, part_path)) return CURLE_WRITE_ERROR;
            curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) mgr->cert_fallback_insecure = true;
        }
    }
    return rc;
}

static void jinglesWorkerFunc(void *arg) {
    VgcV2JinglesManager *mgr = (VgcV2JinglesManager *)arg;
    if (!mgr) return;

    if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0 || mgr->target_count <= 0) {
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    if (!vgcV2NetEnsureInit()) {
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    CURL *curl = curl_easy_init();
    if (!curl) {
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* 1. Descargar catalog.json remoto */
    JgMemBuf cat_buf = { NULL, 0, 0 };
    JgProgCtx cat_prog = { mgr, -1, 0, -1 };

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, VGC_JG_REMOTE_CATALOG);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "StratosNX-XCI-Loader-V2");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, jgWriteMemCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &cat_buf);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, jgXferCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cat_prog);

    CURLcode crc = jgPerformMem(curl, mgr, &cat_buf);
    long c_http = 0;
    if (crc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &c_http);

    if (crc != CURLE_OK || c_http != 200 || !cat_buf.data || cat_buf.len == 0 ||
        __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) {
        free(cat_buf.data);
        curl_easy_cleanup(curl);
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    RemoteCatalogEntry *remote = (RemoteCatalogEntry *)calloc(VGC_JG_MAX_REMOTE_ENT, sizeof(RemoteCatalogEntry));
    LocalManifestEntry *manifest = (LocalManifestEntry *)calloc(VGC_JG_MAX_MANIF_ENT, sizeof(LocalManifestEntry));
    if (!remote || !manifest) {
        free(remote);
        free(manifest);
        free(cat_buf.data);
        curl_easy_cleanup(curl);
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    int remote_count = parseRemoteCatalogJson(cat_buf.data, cat_buf.len, remote, VGC_JG_MAX_REMOTE_ENT);
    free(cat_buf.data);
    cat_buf.data = NULL;

    int manifest_count = loadLocalManifest(manifest, VGC_JG_MAX_MANIF_ENT);
    bool manifest_dirty = false;

    /* 2. Filtrar exclusivamente los juegos del usuario (SD + USB) que falten o esten desactualizados */
    typedef struct {
        uint64_t tid;
        char     tid_hex[17];
        char     game_name[64];
        char     remote_file[48];
        size_t   expected_size;
        char     expected_sha[65];
    } DlTask;

    DlTask *queue = (DlTask *)calloc(VGC_V2_JINGLE_MAX_QUEUE, sizeof(DlTask));
    int queue_n = 0;

    if (queue && remote_count > 0) {
        for (int i = 0; i < mgr->target_count && queue_n < VGC_V2_JINGLE_MAX_QUEUE; i++) {
            if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
            uint64_t tid = mgr->targets[i].tid;
            int ridx = -1;
            for (int r = 0; r < remote_count; r++) {
                if (remote[r].tid == tid) { ridx = r; break; }
            }
            if (ridx < 0) continue;

            const RemoteCatalogEntry *re = &remote[ridx];
            char local_path[256];
            snprintf(local_path, sizeof(local_path), "%s/%s.ogg", VGC_JG_DIR, re->tid_hex);

            bool up_to_date = false;
            int midx = findManifestIdx(manifest, manifest_count, re->tid_hex);
            if (midx >= 0 && re->sha256[0] && strcmp(manifest[midx].sha256, re->sha256) == 0 &&
                (re->size_bytes == 0 || manifest[midx].size == re->size_bytes)) {
                size_t lsz = 0;
                if (inspectLocalOggFile(local_path, false, &lsz, NULL) &&
                    (re->size_bytes == 0 || lsz == re->size_bytes)) {
                    up_to_date = true;
                }
            } else {
                size_t lsz = 0;
                char lsha[65];
                if (inspectLocalOggFile(local_path, re->sha256[0] != '\0', &lsz, lsha) &&
                    (re->size_bytes == 0 || lsz == re->size_bytes) &&
                    (re->sha256[0] == '\0' || strcmp(lsha, re->sha256) == 0)) {
                    up_to_date = true;
                    if (re->sha256[0]) {
                        upsertManifest(manifest, &manifest_count, VGC_JG_MAX_MANIF_ENT,
                                       re->tid_hex, lsz, lsha);
                        manifest_dirty = true;
                    }
                }
            }

            if (!up_to_date) {
                DlTask *t = &queue[queue_n++];
                t->tid           = tid;
                t->expected_size = re->size_bytes;
                snprintf(t->tid_hex,     sizeof(t->tid_hex),     "%s", re->tid_hex);
                snprintf(t->game_name,   sizeof(t->game_name),   "%s", mgr->targets[i].name);
                snprintf(t->remote_file, sizeof(t->remote_file), "%s", re->file);
                snprintf(t->expected_sha, sizeof(t->expected_sha), "%s", re->sha256);
            }
        }
    }

    if (queue_n == 0 || __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) {
        if (manifest_dirty && __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0) {
            saveLocalManifestAtomic(manifest, manifest_count);
        }
        free(queue);
        free(remote);
        free(manifest);
        curl_easy_cleanup(curl);
        __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* 3. Publicar cola en el HUD superior izquierdo */
    ensureJinglesDirs();
    mutexLock(&mgr->hud_mu);
    mgr->hud_active     = true;
    mgr->hud_visible    = true;
    mgr->hud_finished   = false;
    mgr->hud_hold_timer = 0.0f;
    mgr->hud_total      = queue_n;
    mgr->hud_completed  = 0;
    mgr->hud_errors     = 0;
    mgr->hud_active_idx = 0;
    mgr->hud_item_count = queue_n;
    for (int i = 0; i < queue_n; i++) {
        mgr->hud_items[i].tid      = queue[i].tid;
        mgr->hud_items[i].progress = 0.0f;
        mgr->hud_items[i].status   = VGC_JINGLE_STATUS_PENDING;
        snprintf(mgr->hud_items[i].game_name,   sizeof(mgr->hud_items[i].game_name),   "%s", queue[i].game_name);
        snprintf(mgr->hud_items[i].status_text, sizeof(mgr->hud_items[i].status_text), "En cola");
    }
    mutexUnlock(&mgr->hud_mu);

    vgcLog("[XCI-APP-V2][JINGLES] Descargando %d sonido(s) nuevo(s)/actualizado(s) en segundo plano.", queue_n);

    /* 4. Descargar cada archivo atomicamente via .part -> .ogg */
    for (int i = 0; i < queue_n; i++) {
        if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
        const DlTask *task = &queue[i];

        char final_path[256];
        char part_path[264];
        char url[320];
        snprintf(final_path, sizeof(final_path), "%s/%s.ogg", VGC_JG_DIR, task->tid_hex);
        snprintf(part_path,  sizeof(part_path),  "%s.part", final_path);
        snprintf(url,        sizeof(url),        "%s%s", VGC_JG_REMOTE_BASE, task->remote_file);

        mutexLock(&mgr->hud_mu);
        mgr->hud_active_idx           = i;
        mgr->hud_items[i].status      = VGC_JINGLE_STATUS_DOWNLOADING;
        mgr->hud_items[i].progress    = 0.0f;
        snprintf(mgr->hud_items[i].status_text, sizeof(mgr->hud_items[i].status_text), "0%%");
        mutexUnlock(&mgr->hud_mu);

        JgFileSink sink;
        memset(&sink, 0, sizeof(sink));
        bool ok = false;
        const char *err_txt = "Error de conexion";

        if (jgResetPartFile(&sink, part_path)) {
            JgProgCtx pctx = { mgr, i, task->expected_size, -1 };
            curl_easy_reset(curl);
            curl_easy_setopt(curl, CURLOPT_URL, url);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "StratosNX-XCI-Loader-V2");
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, jgWriteFileCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, jgXferCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &pctx);

            CURLcode rc = jgPerformFile(curl, mgr, &sink, part_path);
            long http = 0;
            if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http);

            if (sink.fp) {
                fflush(sink.fp);
                fclose(sink.fp);
                sink.fp = NULL;
            }

            if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) {
                remove(part_path);
                break;
            }

            if (rc == CURLE_OK && http == 200) {
                char got_sha[65];
                sha256FinalHex(&sink.sha, got_sha);
                bool magic_ok = (sink.header_len == 4 && memcmp(sink.header, "OggS", 4) == 0);
                bool size_ok  = (sink.bytes >= 256u) && (task->expected_size == 0 || sink.bytes == task->expected_size);
                bool sha_ok   = (task->expected_sha[0] == '\0') || (strcmp(got_sha, task->expected_sha) == 0);

                if (magic_ok && size_ok && sha_ok) {
                    remove(final_path);
                    if (rename(part_path, final_path) == 0) {
                        ok = true;
                        upsertManifest(manifest, &manifest_count, VGC_JG_MAX_MANIF_ENT,
                                       task->tid_hex, sink.bytes, got_sha);
                        manifest_dirty = true;
                        vgcV2AudioNotifyJingleUpdated(task->tid);
                    } else {
                        remove(part_path);
                        err_txt = "Error de escritura";
                    }
                } else {
                    remove(part_path);
                    err_txt = "Archivo incompleto";
                }
            } else {
                remove(part_path);
                err_txt = (rc == CURLE_OPERATION_TIMEDOUT) ? "Tiempo agotado" : "Error de conexion";
            }
        } else {
            err_txt = "Error de SD";
        }

        mutexLock(&mgr->hud_mu);
        if (ok) {
            mgr->hud_items[i].status   = VGC_JINGLE_STATUS_DONE;
            mgr->hud_items[i].progress = 1.0f;
            snprintf(mgr->hud_items[i].status_text, sizeof(mgr->hud_items[i].status_text), "Listo");
            mgr->hud_completed++;
        } else {
            mgr->hud_items[i].status = VGC_JINGLE_STATUS_ERROR;
            snprintf(mgr->hud_items[i].status_text, sizeof(mgr->hud_items[i].status_text), "%s", err_txt);
            mgr->hud_errors++;
        }
        mutexUnlock(&mgr->hud_mu);
    }

    if (manifest_dirty) {
        saveLocalManifestAtomic(manifest, manifest_count);
    }

    mutexLock(&mgr->hud_mu);
    mgr->hud_active     = false;
    mgr->hud_finished   = true;
    mgr->hud_hold_timer = 2.4f;
    mutexUnlock(&mgr->hud_mu);

    free(queue);
    free(remote);
    free(manifest);
    curl_easy_cleanup(curl);
    __atomic_store_n(&mgr->worker_done, 1, __ATOMIC_RELEASE);
}

static bool launchJinglesWorker(VgcV2JinglesManager *mgr) {
    if (!mgr || mgr->worker_active || mgr->target_count <= 0) return false;
    __atomic_store_n(&mgr->worker_done, 0, __ATOMIC_RELEASE);

    u32 cur_core = svcGetCurrentProcessorNumber();
    int alt_core = (cur_core == 0) ? 1 : 0;
    Result rc = threadCreate(&mgr->worker_thread, jinglesWorkerFunc, mgr, NULL, 0x30000, 0x32, alt_core);
    if (R_FAILED(rc)) {
        rc = threadCreate(&mgr->worker_thread, jinglesWorkerFunc, mgr, NULL, 0x30000, 0x32, -2);
    }
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][JINGLES] threadCreate fallo (0x%X).", rc);
        return false;
    }
    rc = threadStart(&mgr->worker_thread);
    if (R_FAILED(rc)) {
        threadClose(&mgr->worker_thread);
        vgcLog("[XCI-APP-V2][JINGLES] threadStart fallo (0x%X).", rc);
        return false;
    }
    mgr->worker_active = true;
    return true;
}
#endif /* __SWITCH__ */

static bool isTidSynced(const VgcV2JinglesManager *mgr, uint64_t tid) {
    for (int i = 0; i < mgr->synced_count; i++) {
        if (mgr->synced_tids[i] == tid) return true;
    }
    return false;
}

static void recordTidSynced(VgcV2JinglesManager *mgr, uint64_t tid) {
    if (isTidSynced(mgr, tid)) return;
    if (mgr->synced_count < VGC_V2_JINGLE_MAX_QUEUE) {
        mgr->synced_tids[mgr->synced_count++] = tid;
    }
}

/* -------------------------------------------------------------------------- */
/* API publica                                                                */
/* -------------------------------------------------------------------------- */
void vgcV2JinglesInit(VgcV2JinglesManager *mgr) {
    if (!mgr) return;
    memset(mgr, 0, sizeof(*mgr));
#ifdef __SWITCH__
    mutexInit(&mgr->hud_mu);
#endif
}

void vgcV2JinglesSyncCatalog(VgcV2JinglesManager *mgr, const VgcV2Catalog *cat,
                             bool wifi_connected, bool force_recheck) {
    if (!mgr || !cat || !wifi_connected || cat->count <= 0) return;
    if (__atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) != 0) return;

    VgcV2JingleTarget list[VGC_V2_JINGLE_MAX_QUEUE];
    int n = 0;
    for (int i = 0; i < cat->count && n < VGC_V2_JINGLE_MAX_QUEUE; i++) {
        uint64_t tid = vgcV2JingleResolveBaseTid(&cat->games[i]);
        if (tid == 0) continue;
        bool dup = false;
        for (int j = 0; j < n; j++) {
            if (list[j].tid == tid) { dup = true; break; }
        }
        if (dup) continue;
        list[n].tid = tid;
        if (cat->games[i].title_name[0]) {
            snprintf(list[n].name, sizeof(list[n].name), "%s", cat->games[i].title_name);
        } else {
            snprintf(list[n].name, sizeof(list[n].name), "%016llX", (unsigned long long)tid);
        }
        n++;
    }
    if (n == 0) return;

    bool need = force_recheck || !mgr->completed_initial_sync;
    if (!need) {
        for (int i = 0; i < n; i++) {
            if (!isTidSynced(mgr, list[i].tid)) { need = true; break; }
        }
    }
    if (!need) return;

    if (mgr->worker_active) {
        memcpy(mgr->resync_targets, list, (size_t)n * sizeof(VgcV2JingleTarget));
        mgr->resync_count = n;
        mgr->has_resync   = true;
        return;
    }

    memcpy(mgr->targets, list, (size_t)n * sizeof(VgcV2JingleTarget));
    mgr->target_count = n;
    for (int i = 0; i < n; i++) recordTidSynced(mgr, list[i].tid);
#ifdef __SWITCH__
    launchJinglesWorker(mgr);
#endif
}

void vgcV2JinglesUpdate(VgcV2JinglesManager *mgr, float dt, bool wifi_connected,
                        VgcV2JingleHudSnapshot *out_hud) {
    if (!mgr) return;

#ifdef __SWITCH__
    if (mgr->worker_active && __atomic_load_n(&mgr->worker_done, __ATOMIC_ACQUIRE) != 0) {
        threadWaitForExit(&mgr->worker_thread);
        threadClose(&mgr->worker_thread);
        mgr->worker_active = false;
        mgr->completed_initial_sync = true;

        if (mgr->has_resync && wifi_connected &&
            __atomic_load_n(&mgr->stop_flag, __ATOMIC_ACQUIRE) == 0 && mgr->resync_count > 0) {
            memcpy(mgr->targets, mgr->resync_targets, (size_t)mgr->resync_count * sizeof(VgcV2JingleTarget));
            mgr->target_count = mgr->resync_count;
            mgr->has_resync   = false;
            mgr->resync_count = 0;
            for (int i = 0; i < mgr->target_count; i++) recordTidSynced(mgr, mgr->targets[i].tid);
            launchJinglesWorker(mgr);
        }
    }
#else
    (void)wifi_connected;
#endif

    if (!out_hud) return;
    memset(out_hud, 0, sizeof(*out_hud));

#ifdef __SWITCH__
    mutexLock(&mgr->hud_mu);
#endif
    if (mgr->hud_visible) {
        if (mgr->hud_active) {
            mgr->hud_alpha += dt / 0.22f;
            if (mgr->hud_alpha > 1.0f) mgr->hud_alpha = 1.0f;
        } else if (mgr->hud_hold_timer > 0.0f) {
            mgr->hud_alpha += dt / 0.20f;
            if (mgr->hud_alpha > 1.0f) mgr->hud_alpha = 1.0f;
            mgr->hud_hold_timer -= dt;
            if (mgr->hud_hold_timer < 0.0f) mgr->hud_hold_timer = 0.0f;
        } else {
            mgr->hud_alpha -= dt / 0.28f;
            if (mgr->hud_alpha <= 0.004f) {
                mgr->hud_alpha      = 0.0f;
                mgr->hud_visible    = false;
                mgr->hud_item_count = 0;
            }
        }
    }

    if (mgr->hud_visible && mgr->hud_alpha > 0.005f && mgr->hud_item_count > 0) {
        out_hud->visible         = true;
        out_hud->active          = mgr->hud_active;
        out_hud->finished        = mgr->hud_finished;
        out_hud->alpha           = mgr->hud_alpha;
        out_hud->total_count     = mgr->hud_total;
        out_hud->completed_count = mgr->hud_completed;
        out_hud->error_count     = mgr->hud_errors;

        int n = mgr->hud_item_count;
        int vis = (n < VGC_V2_JINGLE_HUD_MAX_ROWS) ? n : VGC_V2_JINGLE_HUD_MAX_ROWS;
        int start = 0;
        if (n > vis) {
            int anchor = (mgr->hud_active_idx >= 0) ? mgr->hud_active_idx : (n - 1);
            start = anchor - 1;
            if (start < 0) start = 0;
            if (start > n - vis) start = n - vis;
        }
        out_hud->vis_count = vis;
        for (int i = 0; i < vis; i++) {
            const VgcV2JingleQueueItem *src = &mgr->hud_items[start + i];
            VgcV2JingleHudRow *dst = &out_hud->rows[i];
            snprintf(dst->game_name,   sizeof(dst->game_name),   "%s", src->game_name);
            snprintf(dst->status_text, sizeof(dst->status_text), "%s", src->status_text);
            dst->progress = src->progress;
            dst->status   = src->status;
        }
    }
#ifdef __SWITCH__
    mutexUnlock(&mgr->hud_mu);
#endif
}

void vgcV2JinglesShutdown(VgcV2JinglesManager *mgr) {
    if (!mgr) return;
    __atomic_store_n(&mgr->stop_flag, 1, __ATOMIC_RELEASE);
#ifdef __SWITCH__
    if (mgr->worker_active) {
        threadWaitForExit(&mgr->worker_thread);
        threadClose(&mgr->worker_thread);
        mgr->worker_active = false;
    }
#endif
}
