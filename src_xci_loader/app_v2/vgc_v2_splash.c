/*
 * vgc_v2_splash.c — Reproductor MJPEG compacto (VSP1) para el splash screen de 6.0 s.
 * Usa su propia unidad de traduccion de nanojpeg.h (totalmente aislada de vgc_v2_data.c)
 * para permitir el escaneo asincrono del catalogo en segundo plano durante la intro.
 */
#include "vgc_v2_splash.h"
#include "../app/nanojpeg.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#ifndef RGBA8
#define RGBA8(r, g, b, a) ( ((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r) )
#endif

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;       /* 'VSP1' = 0x31505356 */
    uint16_t width;
    uint16_t height;
    uint16_t fps_num;
    uint16_t fps_den;
    uint32_t frame_count;
} Vsp1Header;
#pragma pack(pop)

#define VSP1_MAGIC 0x31505356u

static inline float clampf01(float v) {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

/* Escalado bilineal 2x ultrarrapido (640x360 RGB24 -> 1280x720 RGBA8888) */
static void upscale2xRgbToRgba(const uint8_t *src, int sw, int sh, uint32_t *dst) {
    const int dw = sw * 2;
    for (int y = 0; y < sh; y++) {
        const uint8_t *r0 = &src[(size_t)y * (size_t)sw * 3u];
        const uint8_t *r1 = (y + 1 < sh) ? (r0 + (size_t)sw * 3u) : r0;
        uint32_t *d0 = &dst[(size_t)(y * 2) * (size_t)dw];
        uint32_t *d1 = d0 + dw;

        for (int x = 0; x < sw; x++) {
            const uint8_t *p00 = &r0[x * 3];
            const uint8_t *p10 = (x + 1 < sw) ? (p00 + 3) : p00;
            const uint8_t *p01 = &r1[x * 3];
            const uint8_t *p11 = (x + 1 < sw) ? (p01 + 3) : p01;

            uint32_t c00 = RGBA8(p00[0], p00[1], p00[2], 255);
            uint32_t c10 = RGBA8((p00[0] + p10[0] + 1u) >> 1,
                                 (p00[1] + p10[1] + 1u) >> 1,
                                 (p00[2] + p10[2] + 1u) >> 1, 255);
            uint32_t c01 = RGBA8((p00[0] + p01[0] + 1u) >> 1,
                                 (p00[1] + p01[1] + 1u) >> 1,
                                 (p00[2] + p01[2] + 1u) >> 1, 255);
            uint32_t c11 = RGBA8((p00[0] + p10[0] + p01[0] + p11[0] + 2u) >> 2,
                                 (p00[1] + p10[1] + p01[1] + p11[1] + 2u) >> 2,
                                 (p00[2] + p10[2] + p01[2] + p11[2] + 2u) >> 2, 255);

            d0[x * 2]     = c00;
            d0[x * 2 + 1] = c10;
            d1[x * 2]     = c01;
            d1[x * 2 + 1] = c11;
        }
    }
}

/* Respaldo generico si las dimensiones no fueran exactamente 2x */
static void scaleGenericRgbToRgba(const uint8_t *src, int sw, int sh, int ch,
                                  uint32_t *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int sy = (int)(((int64_t)y * sh) / dh);
        if (sy >= sh) sy = sh - 1;
        const uint8_t *srow = &src[(size_t)sy * (size_t)sw * (size_t)ch];
        uint32_t *drow = &dst[(size_t)y * (size_t)dw];
        for (int x = 0; x < dw; x++) {
            int sx = (int)(((int64_t)x * sw) / dw);
            if (sx >= sw) sx = sw - 1;
            const uint8_t *p = &srow[sx * ch];
            uint8_t r = p[0];
            uint8_t g = (ch >= 3) ? p[1] : p[0];
            uint8_t b = (ch >= 3) ? p[2] : p[0];
            drow[x] = RGBA8(r, g, b, 255);
        }
    }
}

bool vgcV2SplashOpen(VgcV2SplashPlayer *sp, const char *path, int dst_w, int dst_h) {
    if (!sp || !path || dst_w <= 0 || dst_h <= 0) return false;
    memset(sp, 0, sizeof(*sp));
    sp->dst_w = dst_w;
    sp->dst_h = dst_h;
    sp->decoded_idx = -1;

    FILE *fp = fopen(path, "rb");
    if (!fp) return false;

    Vsp1Header hdr;
    if (fread(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
        hdr.magic != VSP1_MAGIC ||
        hdr.width == 0 || hdr.height == 0 ||
        hdr.fps_num == 0 || hdr.fps_den == 0 ||
        hdr.frame_count == 0 || hdr.frame_count > 600) {
        fclose(fp);
        return false;
    }

    uint32_t *offsets = (uint32_t *)malloc((size_t)(hdr.frame_count + 1u) * sizeof(uint32_t));
    if (!offsets) {
        fclose(fp);
        return false;
    }
    if (fread(offsets, sizeof(uint32_t), (size_t)(hdr.frame_count + 1u), fp) != (size_t)(hdr.frame_count + 1u)) {
        free(offsets);
        fclose(fp);
        return false;
    }

    uint32_t max_sz = 0;
    for (uint32_t i = 0; i < hdr.frame_count; i++) {
        if (offsets[i + 1] < offsets[i]) {
            free(offsets);
            fclose(fp);
            return false;
        }
        uint32_t sz = offsets[i + 1] - offsets[i];
        if (sz > max_sz) max_sz = sz;
    }
    if (max_sz == 0 || max_sz > 2u * 1024u * 1024u) {
        free(offsets);
        fclose(fp);
        return false;
    }

    uint8_t *jpg_buf = (uint8_t *)malloc(max_sz);
    uint32_t *frame_rgba = (uint32_t *)calloc((size_t)dst_w * (size_t)dst_h, sizeof(uint32_t));
    if (!jpg_buf || !frame_rgba) {
        free(jpg_buf);
        free(frame_rgba);
        free(offsets);
        fclose(fp);
        return false;
    }

    sp->fp          = fp;
    sp->src_w       = hdr.width;
    sp->src_h       = hdr.height;
    sp->fps         = (float)hdr.fps_num / (float)hdr.fps_den;
    sp->frame_count = hdr.frame_count;
    sp->offsets     = offsets;
    sp->jpg_buf     = jpg_buf;
    sp->jpg_cap     = max_sz;
    sp->frame_rgba  = frame_rgba;
    sp->decoded_idx = -1;
    sp->ready       = true;
    return true;
}

void vgcV2SplashClose(VgcV2SplashPlayer *sp) {
    if (!sp) return;
    if (sp->fp) {
        fclose(sp->fp);
        sp->fp = NULL;
    }
    free(sp->offsets);    sp->offsets    = NULL;
    free(sp->jpg_buf);    sp->jpg_buf    = NULL;
    free(sp->frame_rgba); sp->frame_rgba = NULL;
    sp->ready       = false;
    sp->decoded_idx = -1;
}

bool vgcV2SplashSeekTime(VgcV2SplashPlayer *sp, float time_sec) {
    if (!sp || !sp->ready || !sp->fp) return false;
    if (time_sec < 0.0f) time_sec = 0.0f;
    if (time_sec > VGC_V2_SPLASH_MAX_SEC) time_sec = VGC_V2_SPLASH_MAX_SEC;

    int idx = (int)floorf(time_sec * sp->fps);
    if (idx < 0) idx = 0;
    if ((uint32_t)idx >= sp->frame_count) idx = (int)sp->frame_count - 1;
    if (idx == sp->decoded_idx) return true;

    uint32_t off = sp->offsets[idx];
    uint32_t sz  = sp->offsets[idx + 1] - off;
    if (sz == 0 || sz > sp->jpg_cap) return false;

    if (fseek(sp->fp, (long)off, SEEK_SET) != 0) return false;
    if (fread(sp->jpg_buf, 1, sz, sp->fp) != sz) return false;

    nj_result_t res = njDecode(sp->jpg_buf, (int)sz);
    if (res != NJ_OK) {
        njDone();
        return false;
    }

    const uint8_t *img = njGetImage();
    int w  = njGetWidth();
    int h  = njGetHeight();
    int ch = njIsColor() ? 3 : 1;
    if (img && w > 0 && h > 0) {
        if (ch == 3 && w * 2 == sp->dst_w && h * 2 == sp->dst_h) {
            upscale2xRgbToRgba(img, w, h, sp->frame_rgba);
        } else {
            scaleGenericRgbToRgba(img, w, h, ch, sp->frame_rgba, sp->dst_w, sp->dst_h);
        }
        sp->decoded_idx = idx;
    }
    njDone();
    return (sp->decoded_idx == idx);
}

void vgcV2SplashPresent(const VgcV2SplashPlayer *sp, uint32_t *fb, uint32_t stride_px) {
    if (!sp || !sp->frame_rgba || !fb) return;
    const int W = sp->dst_w;
    const int H = sp->dst_h;
    if (stride_px == (uint32_t)W) {
        memcpy(fb, sp->frame_rgba, (size_t)W * (size_t)H * sizeof(uint32_t));
    } else {
        for (int y = 0; y < H; y++) {
            memcpy(&fb[(size_t)y * stride_px], &sp->frame_rgba[(size_t)y * (size_t)W], (size_t)W * sizeof(uint32_t));
        }
    }
}

void vgcV2SplashCompositeCrossfade(const VgcV2SplashPlayer *sp,
                                   const uint32_t *bg_target,
                                   uint32_t *out_bb,
                                   int w, int h, float t) {
    if (!out_bb || w <= 0 || h <= 0) return;
    float p = clampf01(t);
    /* Curva suave ease-out para el paso del ultimo cuadro del video al fondo claro */
    float u = 1.0f - p;
    float mix = 1.0f - u * u * u;
    /* Destello luminoso blanco suave (#FAFBFD) que alcanza su pico en el centro del crossfade */
    float bloom = sinf(p * (float)M_PI) * 0.42f;

    uint32_t m256 = (uint32_t)(mix * 256.0f + 0.5f);
    if (m256 > 256u) m256 = 256u;
    uint32_t im256 = 256u - m256;

    uint32_t b256 = (uint32_t)(bloom * 256.0f + 0.5f);
    if (b256 > 256u) b256 = 256u;
    uint32_t ib256 = 256u - b256;

    const uint32_t *vid = (sp && sp->frame_rgba && sp->dst_w == w && sp->dst_h == h) ? sp->frame_rgba : NULL;
    const size_t total = (size_t)w * (size_t)h;
    const uint32_t solid_bg = RGBA8(242, 244, 247, 255); /* #F2F4F7 */

    if (!vid) {
        /* Respaldo limpio desde blanco luminoso si no hubo video */
        for (size_t i = 0; i < total; i++) {
            uint32_t bg = bg_target ? bg_target[i] : solid_bg;
            uint32_t rb = ((bg & 0x00FF00FFu) * m256 + 0x00FD00FAu * im256) >> 8;
            uint32_t g  = (((bg >> 8) & 0xFFu) * m256 + 251u * im256) >> 8;
            out_bb[i] = 0xFF000000u | (rb & 0x00FF00FFu) | (g << 8);
        }
        return;
    }

    for (size_t i = 0; i < total; i++) {
        uint32_t v  = vid[i];
        uint32_t bg = bg_target ? bg_target[i] : solid_bg;

        uint32_t rb = (((v & 0x00FF00FFu) * im256 + (bg & 0x00FF00FFu) * m256) >> 8) & 0x00FF00FFu;
        uint32_t g  = ((((v >> 8) & 0xFFu) * im256 + ((bg >> 8) & 0xFFu) * m256) >> 8);

        if (b256 > 0u) {
            rb = ((rb * ib256 + 0x00FD00FAu * b256) >> 8) & 0x00FF00FFu;
            g  = (g * ib256 + 251u * b256) >> 8;
        }
        out_bb[i] = 0xFF000000u | rb | (g << 8);
    }
}
