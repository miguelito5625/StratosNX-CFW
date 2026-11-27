/*
 * vgc_v2_render.c — Motor de renderizado 60 FPS estilo Wii / Cartuchos Nintendo Switch
 * para StarDust XCI Loader v2.
 *
 * Caracteristicas:
 *  - Fondo limpio claro (#F2F4F7 -> #E6EAF0) con separador curvo Wii azul celeste (#4FC3F7)
 *    y sombra suave sobre franja inferior (#DFE4EA).
 *  - Carrusel curvo horizontal de cartuchos fisicos Switch con amplia separacion,
 *    inclinacion progresiva (interpolacion bilineal en punto fijo 16.16) y cartucho central recto (0°).
 *  - Marco rectangular redondeado con brillo azul cian/neon (#00E5FF / #38BDF8) alrededor
 *    unicamente del cartucho central (sin puntero ni cursor).
 *  - Badge azul neon luminoso con icono blanco microSD o USB en la esquina inferior derecha
 *    de cada cartucho (rotando solidariamente con el cartucho).
 *  - Titulo sans-serif limpio en azul grisaceo oscuro + reloj digital 7 segmentos (HH:MM) real.
 *  - Pildora blanca flotante en footer con solo (A) Lanzar, (B) Atras y (+) Salir.
 */
#include "vgc_v2_render.h"
#include "vgc_v2_font.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#ifndef RGBA8
#define RGBA8(r, g, b, a) ( ((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r) )
#endif

static inline float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline int clampi(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/* Division exacta por 255 con redondeo al entero mas cercano (sin instruccion UDIV) */
static inline uint32_t div255u(uint32_t x) {
    x += 128u;
    return (x + (x >> 8)) >> 8;
}

/* Mezcla alfa rapida sin division (R+B empaquetados en paralelo, exacto para 0..255) */
static inline uint32_t blendOver(uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (sa == 0) return dst;
    if (sa == 255) return RGBA8(sr, sg, sb, 255);
    uint32_t ia = 255u - sa;
    uint32_t rb = ((uint32_t)sr | ((uint32_t)sb << 16)) * sa + (dst & 0x00FF00FFu) * ia + 0x00800080u;
    rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    uint32_t g = (uint32_t)sg * sa + ((dst >> 8) & 0xFFu) * ia + 128u;
    g = (g + (g >> 8)) >> 8;
    return 0xFF000000u | rb | (g << 8);
}

/* Mezcla rapida de un pixel RGBA8888 sobre destino opaco */
static inline uint32_t blendOverPixel(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0) return dst;
    if (sa == 255) return src;
    uint32_t ia = 255u - sa;
    uint32_t rb = (src & 0x00FF00FFu) * sa + (dst & 0x00FF00FFu) * ia + 0x00800080u;
    rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    uint32_t g = ((src >> 8) & 0xFFu) * sa + ((dst >> 8) & 0xFFu) * ia + 128u;
    g = (g + (g >> 8)) >> 8;
    return 0xFF000000u | rb | (g << 8);
}

/* Recorte exacto de intervalo 1D: restringe k en [k0..k1] tal que 0 <= start + k*step < limit */
static inline void clipSpan1D(int32_t start, int32_t step, int32_t limit, int *k0, int *k1) {
    if (*k0 > *k1) return;
    if (step == 0) {
        if (start < 0 || start >= limit) {
            *k0 = 1;
            *k1 = 0;
        }
        return;
    }
    int64_t lo, hi;
    if (step > 0) {
        int64_t num_lo = -(int64_t)start;
        lo = (num_lo <= 0) ? 0 : ((num_lo + step - 1) / step);
        int64_t num_hi = (int64_t)(limit - 1) - start;
        if (num_hi < 0) { *k0 = 1; *k1 = 0; return; }
        hi = num_hi / step;
    } else {
        int64_t pstep = -(int64_t)step;
        int64_t num_lo = (int64_t)start - (limit - 1);
        lo = (num_lo <= 0) ? 0 : ((num_lo + pstep - 1) / pstep);
        if (start < 0) { *k0 = 1; *k1 = 0; return; }
        hi = (int64_t)start / pstep;
    }
    if (lo > *k0) *k0 = (int)lo;
    if (hi < *k1) *k1 = (int)hi;
}

/* Blit rapido de un sprite RGBA8888 cacheado sobre el backbuffer opaco */
static void blitRgbaSpriteRect(uint32_t *dst, uint32_t dst_stride, int dst_w, int dst_h,
                               const uint32_t *src, int src_w, int src_h,
                               int dst_x0, int dst_y0,
                               int sub_x0, int sub_y0, int sub_x1, int sub_y1) {
    if (!dst || !src || sub_x0 > sub_x1 || sub_y0 > sub_y1) return;
    int sx0 = clampi(sub_x0, 0, src_w - 1);
    int sy0 = clampi(sub_y0, 0, src_h - 1);
    int sx1 = clampi(sub_x1, 0, src_w - 1);
    int sy1 = clampi(sub_y1, 0, src_h - 1);

    if (dst_x0 + sx0 < 0) sx0 = -dst_x0;
    if (dst_y0 + sy0 < 0) sy0 = -dst_y0;
    if (dst_x0 + sx1 >= dst_w) sx1 = dst_w - 1 - dst_x0;
    if (dst_y0 + sy1 >= dst_h) sy1 = dst_h - 1 - dst_y0;
    if (sx0 > sx1 || sy0 > sy1) return;

    for (int sy = sy0; sy <= sy1; sy++) {
        const uint32_t *srow = &src[sy * src_w];
        uint32_t *drow = &dst[(dst_y0 + sy) * dst_stride + dst_x0];
        for (int sx = sx0; sx <= sx1; sx++) {
            uint32_t sp = srow[sx];
            uint32_t sa = sp >> 24;
            if (sa == 0) continue;
            if (sa == 255) {
                drow[sx] = sp;
            } else {
                drow[sx] = blendOverPixel(drow[sx], sp);
            }
        }
    }
}

/* Calcula caja delimitadora ajustada de pixeles no transparentes de un sprite RGBA8888 */
static void computeTightAlphaBounds(const uint32_t *src, int w, int h,
                                    int *out_x0, int *out_y0, int *out_x1, int *out_y1) {
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = &src[y * w];
        for (int x = 0; x < w; x++) {
            if ((row[x] >> 24) != 0) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
    }
    *out_x0 = x0;
    *out_y0 = y0;
    *out_x1 = x1;
    *out_y1 = y1;
}

/* Mezcla alfa RGBA sobre buffer con canal alfa (para composicion del sprite de cartucho) */
static inline uint32_t blendOverRgba(uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (sa == 0) return dst;
    uint32_t da = (dst >> 24) & 0xFFu;
    if (sa == 255 || da == 0) return RGBA8(sr, sg, sb, sa);
    uint32_t dr = dst & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = (dst >> 16) & 0xFFu;
    uint32_t out_a = sa + (da * (255u - sa) + 127u) / 255u;
    if (out_a == 0) return 0;
    uint32_t w_dst = (da * (255u - sa) + 127u) / 255u;
    uint32_t r = (sr * sa + dr * w_dst) / out_a;
    uint32_t g = (sg * sa + dg * w_dst) / out_a;
    uint32_t b = (sb * sa + db * w_dst) / out_a;
    return RGBA8(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, out_a > 255 ? 255 : out_a);
}

/* Distancia con signo (SDF) a un rectangulo redondeado centrado en (cx, cy) con semidimensiones (hx, hy) */
static inline float sdfRoundedBox(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float qx = fabsf(px - cx) - (hx - r);
    float qy = fabsf(py - cy) - (hy - r);
    float ox = (qx > 0.0f) ? qx : 0.0f;
    float oy = (qy > 0.0f) ? qy : 0.0f;
    float outside = sqrtf(ox * ox + oy * oy);
    float inside = (qx > qy) ? qx : qy;
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - r;
}

/* Distancia a un segmento de linea 2D (p0 -> p1) */
static inline float sdfSegment(float px, float py, float x0, float y0, float x1, float y1) {
    float vx = x1 - x0, vy = y1 - y0;
    float wx = px - x0, wy = py - y0;
    float len2 = vx * vx + vy * vy;
    float t = (len2 > 1e-6f) ? clampf((wx * vx + wy * vy) / len2, 0.0f, 1.0f) : 0.0f;
    float dx = px - (x0 + vx * t);
    float dy = py - (y0 + vy * t);
    return sqrtf(dx * dx + dy * dy);
}

/* Curva inferior estilo Wii en coordenadas de diseno 1280x720 */
static inline float wiiCurveDesignY(float dx) {
    float dist = fabsf(dx - 640.0f);
    if (dist <= 245.0f) return 576.0f;
    if (dist >= 400.0f) return 521.0f;
    float t = smoothstepf(245.0f, 400.0f, dist);
    return 576.0f + (521.0f - 576.0f) * t;
}

/* -------------------------------------------------------------------------- */
/* Decodificador UTF-8 y motor tipografico anti-aliased (VgcFontAtlas)        */
/* -------------------------------------------------------------------------- */
static uint16_t nextUtf8Codepoint(const char **p) {
    const unsigned char *s = (const unsigned char *)(*p);
    if (!s || !*s) return 0;
    if (*s < 0x80) {
        (*p)++;
        return *s;
    }
    if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint16_t cp = (uint16_t)(((s[0] & 0x1Fu) << 6) | (s[1] & 0x3Fu));
        (*p) += 2;
        return cp;
    }
    if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint16_t cp = (uint16_t)(((s[0] & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu));
        (*p) += 3;
        return cp;
    }
    (*p)++;
    return '?';
}

static const VgcFontGlyph *findGlyph(const VgcFontAtlas *font, uint16_t cp) {
    if (!font) return NULL;
    if (cp >= 32 && cp <= 126) {
        return &font->glyphs[cp - 32];
    }
    for (uint16_t i = 95; i < font->glyph_count; i++) {
        if (font->glyphs[i].codepoint == cp) return &font->glyphs[i];
    }
    /* Respaldo para caracteres no cubiertos */
    if (cp == 0x2018 || cp == 0x2019) return &font->glyphs['\'' - 32];
    if (cp == 0x201C || cp == 0x201D) return &font->glyphs['"' - 32];
    return &font->glyphs['?' - 32];
}

static float measureTextScaled(const VgcFontAtlas *font, const char *text, float scale, float extra_track) {
    if (!font || !text) return 0.0f;
    float w = 0.0f;
    const char *p = text;
    while (*p) {
        uint16_t cp = nextUtf8Codepoint(&p);
        const VgcFontGlyph *g = findGlyph(font, cp);
        if (g) w += ((float)g->xadvance + extra_track) * scale;
    }
    return w;
}

/* Dibuja texto anti-aliased sobre buffer destino (opaqueness controla modo blend) */
static void drawTextBuffer(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                           const VgcFontAtlas *font, float x, float baseline_y,
                           const char *text, uint32_t color, float scale, float extra_track,
                           bool dst_has_alpha) {
    if (!buf || !font || !text) return;
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    uint8_t ca = (uint8_t)((color >> 24) & 0xFFu);
    if (ca == 0) return;

    float pen_x = x;
    const char *p = text;
    while (*p) {
        uint16_t cp = nextUtf8Codepoint(&p);
        const VgcFontGlyph *g = findGlyph(font, cp);
        if (!g) continue;

        if (g->w > 0 && g->h > 0) {
            const uint8_t *gbm = &font->bitmap[g->offset];
            if (fabsf(scale - 1.0f) < 0.02f) {
                int gx0 = (int)lroundf(pen_x) + g->xoff;
                int gy0 = (int)lroundf(baseline_y) + g->yoff;
                for (int gy = 0; gy < g->h; gy++) {
                    int dy = gy0 + gy;
                    if (dy < 0 || dy >= buf_h) continue;
                    uint32_t *row = &buf[dy * stride_px];
                    const uint8_t *grow = &gbm[gy * g->w];
                    for (int gx = 0; gx < g->w; gx++) {
                        int dx = gx0 + gx;
                        if (dx < 0 || dx >= buf_w) continue;
                        uint8_t a = (uint8_t)((grow[gx] * ca + 127u) / 255u);
                        if (a > 0) {
                            row[dx] = dst_has_alpha
                                ? blendOverRgba(row[dx], cr, cg, cb, a)
                                : blendOver(row[dx], cr, cg, cb, a);
                        }
                    }
                }
            } else {
                float gx0f = pen_x + g->xoff * scale;
                float gy0f = baseline_y + g->yoff * scale;
                int dw = (int)ceilf(g->w * scale);
                int dh = (int)ceilf(g->h * scale);
                int ix0 = (int)floorf(gx0f);
                int iy0 = (int)floorf(gy0f);
                float inv_s = 1.0f / scale;
                for (int py = 0; py < dh; py++) {
                    int dy = iy0 + py;
                    if (dy < 0 || dy >= buf_h) continue;
                    float sy = ((float)py + 0.5f) * inv_s - 0.5f;
                    int y0 = clampi((int)floorf(sy), 0, g->h - 1);
                    int y1 = clampi(y0 + 1, 0, g->h - 1);
                    float wy = clampf(sy - (float)y0, 0.0f, 1.0f);
                    uint32_t *row = &buf[dy * stride_px];
                    for (int px = 0; px < dw; px++) {
                        int dx = ix0 + px;
                        if (dx < 0 || dx >= buf_w) continue;
                        float sx = ((float)px + 0.5f) * inv_s - 0.5f;
                        int x0 = clampi((int)floorf(sx), 0, g->w - 1);
                        int x1 = clampi(x0 + 1, 0, g->w - 1);
                        float wx = clampf(sx - (float)x0, 0.0f, 1.0f);
                        float a00 = gbm[y0 * g->w + x0];
                        float a10 = gbm[y0 * g->w + x1];
                        float a01 = gbm[y1 * g->w + x0];
                        float a11 = gbm[y1 * g->w + x1];
                        float af = (a00 * (1.0f - wx) + a10 * wx) * (1.0f - wy)
                                 + (a01 * (1.0f - wx) + a11 * wx) * wy;
                        uint8_t a = (uint8_t)((af * (float)ca) / 255.0f + 0.5f);
                        if (a > 0) {
                            row[dx] = dst_has_alpha
                                ? blendOverRgba(row[dx], cr, cg, cb, a)
                                : blendOver(row[dx], cr, cg, cb, a);
                        }
                    }
                }
            }
        }
        pen_x += ((float)g->xadvance + extra_track) * scale;
    }
}

static void drawTextTruncCentered(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                                  const VgcFontAtlas *font, float cx, float baseline_y,
                                  const char *text, float max_w, uint32_t color, float scale,
                                  bool dst_has_alpha) {
    if (!text || !text[0]) return;
    float tw = measureTextScaled(font, text, scale, 0.0f);
    if (tw <= max_w) {
        drawTextBuffer(fb, stride_px, fb_w, fb_h, font, cx - tw * 0.5f, baseline_y, text, color, scale, 0.0f, dst_has_alpha);
        return;
    }

    char buf[260];
    size_t len = strlen(text);
    if (len >= sizeof(buf) - 4) len = sizeof(buf) - 4;
    memcpy(buf, text, len);
    buf[len] = '\0';

    while (len > 4) {
        /* Retroceder por limite de caracter UTF-8 */
        len--;
        while (len > 0 && (((unsigned char)buf[len] & 0xC0u) == 0x80u)) len--;
        buf[len] = '.';
        buf[len + 1] = '.';
        buf[len + 2] = '.';
        buf[len + 3] = '\0';
        tw = measureTextScaled(font, buf, scale, 0.0f);
        if (tw <= max_w) break;
    }
    drawTextBuffer(fb, stride_px, fb_w, fb_h, font, cx - tw * 0.5f, baseline_y, buf, color, scale, 0.0f, dst_has_alpha);
}

/* -------------------------------------------------------------------------- */
/* Primitivas anti-aliased SDF (rectangulos redondeados, circulos, flechas)   */
/* -------------------------------------------------------------------------- */
static void fillRoundedRectAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                              float x0, float y0, float w, float h, float r,
                              uint32_t col_top, uint32_t col_bot, bool dst_has_alpha) {
    int ix0 = clampi((int)floorf(x0 - 1.5f), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(y0 - 1.5f), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(x0 + w + 1.5f), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(y0 + h + 1.5f), 0, buf_h - 1);
    float cx = x0 + w * 0.5f;
    float cy = y0 + h * 0.5f;
    float hx = w * 0.5f;
    float hy = h * 0.5f;

    float r0 = (float)(col_top & 0xFFu), g0 = (float)((col_top >> 8) & 0xFFu),
          b0 = (float)((col_top >> 16) & 0xFFu), a0 = (float)((col_top >> 24) & 0xFFu);
    float r1 = (float)(col_bot & 0xFFu), g1 = (float)((col_bot >> 8) & 0xFFu),
          b1 = (float)((col_bot >> 16) & 0xFFu), a1 = (float)((col_bot >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float t = clampf(((float)py + 0.5f - y0) / (h > 1.0f ? h : 1.0f), 0.0f, 1.0f);
        uint8_t cr = (uint8_t)(r0 + (r1 - r0) * t + 0.5f);
        uint8_t cg = (uint8_t)(g0 + (g1 - g0) * t + 0.5f);
        uint8_t cb = (uint8_t)(b0 + (b1 - b0) * t + 0.5f);
        float base_a = a0 + (a1 - a0) * t;
        uint32_t *row = &buf[py * stride_px];

        for (int px = ix0; px <= ix1; px++) {
            float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, cx, cy, hx, hy, r);
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * base_a + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void strokeRoundedRectAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                float x0, float y0, float w, float h, float r,
                                float thickness, uint32_t color, bool dst_has_alpha) {
    float half_t = thickness * 0.5f;
    int ix0 = clampi((int)floorf(x0 - half_t - 2.0f), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(y0 - half_t - 2.0f), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(x0 + w + half_t + 2.0f), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(y0 + h + half_t + 2.0f), 0, buf_h - 1);
    float cx = x0 + w * 0.5f;
    float cy = y0 + h * 0.5f;
    float hx = w * 0.5f;
    float hy = h * 0.5f;
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float d = fabsf(sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, cx, cy, hx, hy, r)) - half_t;
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void drawCircleOutlineAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                float cx, float cy, float radius, float thickness, uint32_t color) {
    float half_t = thickness * 0.5f;
    int ix0 = clampi((int)floorf(cx - radius - half_t - 2.0f), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(cy - radius - half_t - 2.0f), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(cx + radius + half_t + 2.0f), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(cy + radius + half_t + 2.0f), 0, buf_h - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float dy = (float)py + 0.5f - cy;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = (float)px + 0.5f - cx;
            float dist = sqrtf(dx * dx + dy * dy);
            float d = fabsf(dist - radius) - half_t;
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) row[px] = blendOver(row[px], cr, cg, cb, a);
            }
        }
    }
}

static void fillCircleAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                         float cx, float cy, float radius, uint32_t color, bool dst_has_alpha) {
    int ix0 = clampi((int)floorf(cx - radius - 1.5f), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(cy - radius - 1.5f), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(cx + radius + 1.5f), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(cy + radius + 1.5f), 0, buf_h - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float dy = (float)py + 0.5f - cy;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = (float)px + 0.5f - cx;
            float d = sqrtf(dx * dx + dy * dy) - radius;
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void drawLineCapsuleAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                              float x0, float y0, float x1, float y1, float radius,
                              uint32_t color, bool dst_has_alpha) {
    float minx = (x0 < x1 ? x0 : x1) - radius - 2.0f;
    float maxx = (x0 > x1 ? x0 : x1) + radius + 2.0f;
    float miny = (y0 < y1 ? y0 : y1) - radius - 2.0f;
    float maxy = (y0 > y1 ? y0 : y1) + radius + 2.0f;
    int ix0 = clampi((int)floorf(minx), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(miny), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(maxx), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(maxy), 0, buf_h - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float d = sdfSegment((float)px + 0.5f, (float)py + 0.5f, x0, y0, x1, y1) - radius;
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

/* Rellena un triangulo anti-aliased por funciones de borde */
static void fillTriangleAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                           float x0, float y0, float x1, float y1, float x2, float y2,
                           uint32_t color, bool dst_has_alpha) {
    float minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    float maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    float miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    float maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;
    int ix0 = clampi((int)floorf(minx - 1.5f), 0, buf_w - 1);
    int iy0 = clampi((int)floorf(miny - 1.5f), 0, buf_h - 1);
    int ix1 = clampi((int)ceilf(maxx + 1.5f), 0, buf_w - 1);
    int iy1 = clampi((int)ceilf(maxy + 1.5f), 0, buf_h - 1);

    /* Asegurar orientacion positiva */
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (fabsf(area) < 1e-4f) return;
    if (area < 0.0f) {
        float tx = x1, ty = y1; x1 = x2; y1 = y2; x2 = tx; y2 = ty;
    }

    float l0 = hypotf(x1 - x0, y1 - y0);
    float l1 = hypotf(x2 - x1, y2 - y1);
    float l2 = hypotf(x0 - x2, y0 - y2);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float y = (float)py + 0.5f;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float x = (float)px + 0.5f;
            float e0 = ((x1 - x0) * (y - y0) - (y1 - y0) * (x - x0)) / l0;
            float e1 = ((x2 - x1) * (y - y1) - (y2 - y1) * (x - x1)) / l1;
            float e2 = ((x0 - x2) * (y - y2) - (y0 - y2) * (x - x2)) / l2;
            float d = e0;
            if (e1 < d) d = e1;
            if (e2 < d) d = e2;
            if (d > -0.75f) {
                float cov = clampf(d + 0.5f, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Flechas minimalistas estilo Wii en los extremos superiores izquierdo/der.  */
/* -------------------------------------------------------------------------- */
static void drawWiiNavArrow(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                            float cx, float cy, float w, float h, bool point_left, float flash,
                            bool dst_has_alpha) {
    float dir = point_left ? -1.0f : 1.0f;
    float tip_x = cx + dir * (w * 0.52f);
    float back_x = cx - dir * (w * 0.48f);
    float top_y = cy - h * 0.50f;
    float bot_y = cy + h * 0.50f;

    /* Funcion de distancia a la flecha con borde trasero suavemente concavo (estetica Wii) */
    int ix0 = clampi((int)floorf(cx - w * 0.75f - 6.0f), 0, fb_w - 1);
    int iy0 = clampi((int)floorf(cy - h * 0.65f - 6.0f), 0, fb_h - 1);
    int ix1 = clampi((int)ceilf(cx + w * 0.75f + 6.0f), 0, fb_w - 1);
    int iy1 = clampi((int)ceilf(cy + h * 0.65f + 6.0f), 0, fb_h - 1);

    float dx1 = back_x - tip_x, dy1 = top_y - cy;
    float l1 = hypotf(dx1, dy1);
    float dx2 = back_x - tip_x, dy2 = bot_y - cy;
    float l2 = hypotf(dx2, dy2);

    float boost = 1.0f + flash * 0.25f;

    for (int py = iy0; py <= iy1; py++) {
        float y = (float)py + 0.5f;
        float yn = (y - cy) / (h * 0.5f); /* -1..1 */
        /* Borde trasero concavo */
        float curve_back_x = back_x + dir * (w * 0.16f) * (1.0f - yn * yn);
        uint32_t *row = &fb[py * stride_px];

        for (int px = ix0; px <= ix1; px++) {
            float x = (float)px + 0.5f;

            /* Evaluar sombra desplazada (+1.5, +3) primero */
            {
                float sx = x - 1.5f;
                float sy = y - 3.0f;
                float syn = (sy - cy) / (h * 0.5f);
                float sb_x = back_x + dir * (w * 0.16f) * (1.0f - syn * syn);
                float sd_top = ((sy - cy) * dx1 - (sx - tip_x) * dy1) / l1;
                float sd_bot = ((sx - tip_x) * dy2 - (sy - cy) * dx2) / l2;
                if (point_left) { sd_top = -sd_top; sd_bot = -sd_bot; }
                float sd_back = (sx - sb_x) * dir;
                float sd = sd_top;
                if (sd_bot < sd) sd = sd_bot;
                if (sd_back < sd) sd = sd_back;
                if (sd > -5.5f && sd < 0.0f) {
                    float sa_f = (1.0f + sd / 5.5f);
                    uint8_t sa = (uint8_t)(sa_f * sa_f * 36.0f);
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], 110, 140, 165, sa)
                        : blendOver(row[px], 110, 140, 165, sa);
                }
            }

            float d_top = ((y - cy) * dx1 - (x - tip_x) * dy1) / l1;
            float d_bot = ((x - tip_x) * dy2 - (y - cy) * dx2) / l2;
            if (point_left) { d_top = -d_top; d_bot = -d_bot; }
            float d_back = (x - curve_back_x) * dir;

            /* Suavizado ligero en esquinas */
            float d = d_top;
            if (d_bot < d) d = d_bot;
            if (d_back < d) d = d_back;

            if (d > -1.0f) {
                float cov = clampf(d + 0.6f, 0.0f, 1.0f);
                /* Borde azul suave (~2.4px) y relleno degradado celeste */
                float t_grad = clampf((y - top_y) / h, 0.0f, 1.0f);
                float fr = 208.0f - 82.0f * t_grad;
                float fg = 244.0f - 30.0f * t_grad;
                float fb_c = 255.0f - 8.0f * t_grad;

                if (flash > 0.01f) {
                    fr = clampf(fr * boost, 0.0f, 255.0f);
                    fg = clampf(fg * boost, 0.0f, 255.0f);
                }

                float border_mix = 1.0f - smoothstepf(1.4f, 3.0f, d);
                uint8_t r = (uint8_t)(fr * (1.0f - border_mix) + 72.0f * border_mix);
                uint8_t g = (uint8_t)(fg * (1.0f - border_mix) + 162.0f * border_mix);
                uint8_t b = (uint8_t)(fb_c * (1.0f - border_mix) + 218.0f * border_mix);
                uint8_t a = (uint8_t)(cov * 255.0f);
                row[px] = dst_has_alpha
                    ? blendOverRgba(row[px], r, g, b, a)
                    : blendOver(row[px], r, g, b, a);
            }
        }
    }
}

/* Blit rapido de flecha Wii pre-renderizada (con brillo opcional al pulsar) */
static void blitWiiNavArrowFast(uint32_t *dst, uint32_t dst_stride, int dst_w, int dst_h,
                                const uint32_t *spr, int sw, int sh,
                                float cx, float cy, float flash) {
    if (!dst || !spr) return;
    int dx0 = (int)lroundf(cx - (float)sw * 0.5f);
    int dy0 = (int)lroundf(cy - (float)sh * 0.5f);
    if (flash <= 0.01f) {
        blitRgbaSpriteRect(dst, dst_stride, dst_w, dst_h, spr, sw, sh, dx0, dy0, 0, 0, sw - 1, sh - 1);
        return;
    }

    int sx0 = 0, sy0 = 0, sx1 = sw - 1, sy1 = sh - 1;
    if (dx0 + sx0 < 0) sx0 = -dx0;
    if (dy0 + sy0 < 0) sy0 = -dy0;
    if (dx0 + sx1 >= dst_w) sx1 = dst_w - 1 - dx0;
    if (dy0 + sy1 >= dst_h) sy1 = dst_h - 1 - dy0;
    if (sx0 > sx1 || sy0 > sy1) return;

    uint32_t boost256 = 256u + (uint32_t)(flash * 64.0f);
    for (int sy = sy0; sy <= sy1; sy++) {
        const uint32_t *srow = &spr[sy * sw];
        uint32_t *drow = &dst[(dy0 + sy) * dst_stride + dx0];
        for (int sx = sx0; sx <= sx1; sx++) {
            uint32_t sp = srow[sx];
            uint32_t sa = sp >> 24;
            if (sa == 0) continue;
            uint32_t sr = ((sp & 0xFFu) * boost256) >> 8;
            uint32_t sg = (((sp >> 8) & 0xFFu) * boost256) >> 8;
            uint32_t sb = (sp >> 16) & 0xFFu;
            if (sr > 255u) sr = 255u;
            if (sg > 255u) sg = 255u;
            drow[sx] = blendOver(drow[sx], (uint8_t)sr, (uint8_t)sg, (uint8_t)sb, (uint8_t)sa);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Pre-renderizado de fondo estatico (fondo claro + curva Wii + footer pill)  */
/* -------------------------------------------------------------------------- */
static void buildStaticBackground(VgcV2Renderer *r) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float invS = 1.0f / S;
    uint32_t *bg = r->bg_cache;

    /* 1. Fondo superior claro (#F2F4F7 -> #E8ECF2), separador curvo azul celeste (#4FC3F7) y franja inferior (#DFE4EA) */
    for (int y = 0; y < H; y++) {
        float dy = ((float)y + 0.5f) * invS;
        float top_t = clampf(dy / 576.0f, 0.0f, 1.0f);
        uint8_t ur = (uint8_t)(242.0f - 6.0f * top_t + 0.5f);
        uint8_t ug = (uint8_t)(244.0f - 5.0f * top_t + 0.5f);
        uint8_t ub = (uint8_t)(247.0f - 4.0f * top_t + 0.5f);
        uint32_t upper_col = RGBA8(ur, ug, ub, 255);

        uint32_t *row = &bg[y * W];
        for (int x = 0; x < W; x++) {
            float dx = ((float)x + 0.5f) * invS;
            float cy = wiiCurveDesignY(dx);
            float dist = dy - cy; /* < 0 arriba de la curva, > 0 abajo (franja inferior) */

            if (dist < -2.2f) {
                row[x] = upper_col;
            } else {
                /* Franja inferior gris claro (#DFE4EA -> #D5DCE4) con suave banda clara superior */
                float tray_t = clampf((dy - 521.0f) / 199.0f, 0.0f, 1.0f);
                float lr = 227.0f - 14.0f * tray_t;
                float lg = 231.0f - 13.0f * tray_t;
                float lb = 237.0f - 12.0f * tray_t;

                /* Sombra suave justo debajo de la curva celeste */
                if (dist > 0.0f && dist < 14.0f) {
                    float sh = 1.0f - (dist / 14.0f);
                    sh = sh * sh;
                    lr -= 24.0f * sh;
                    lg -= 18.0f * sh;
                    lb -= 10.0f * sh;
                }
                /* Suave banda clara tipo brillo Wii entre dist=14..42 */
                if (dist >= 12.0f && dist < 50.0f) {
                    float b_t = sinf(((dist - 12.0f) / 38.0f) * (float)M_PI);
                    lr += 7.0f * b_t;
                    lg += 8.0f * b_t;
                    lb += 9.0f * b_t;
                }

                uint32_t lower_col = RGBA8(clampi((int)lr, 0, 255),
                                           clampi((int)lg, 0, 255),
                                           clampi((int)lb, 0, 255), 255);

                /* Mezcla anti-aliased entre area superior e inferior */
                float lower_mix = smoothstepf(-0.7f, 0.7f, dist);
                uint32_t px_col = (lower_mix <= 0.0f) ? upper_col :
                                  (lower_mix >= 1.0f) ? lower_col :
                                  blendOver(upper_col,
                                            (uint8_t)(lower_col & 0xFFu),
                                            (uint8_t)((lower_col >> 8) & 0xFFu),
                                            (uint8_t)((lower_col >> 16) & 0xFFu),
                                            (uint8_t)(lower_mix * 255.0f));

                /* Brillo sutil blanco justo encima de la linea azul */
                if (dist > -2.5f && dist < -0.5f) {
                    float hi = 1.0f - fabsf(dist + 1.5f);
                    if (hi > 0.0f) px_col = blendOver(px_col, 255, 255, 255, (uint8_t)(hi * 120.0f));
                }

                /* Linea curva azul celeste brillante (#4FC3F7 / #38BDF8) */
                float line_d = fabsf(dist);
                if (line_d < 2.2f) {
                    float la = clampf(1.0f - (line_d - 0.85f) / 1.35f, 0.0f, 1.0f);
                    px_col = blendOver(px_col, 68, 186, 245, (uint8_t)(la * 235.0f));
                }

                row[x] = px_col;
            }
        }
    }

    /* 2. Pildora blanca flotante en el footer (x=312..968, y=626..682 en 1280x720) */
    float pill_w = 656.0f * S;
    float pill_h = 56.0f * S;
    float pill_x = ((float)W - pill_w) * 0.5f;
    float pill_y = 626.0f * S;
    float pill_r = pill_h * 0.5f;

    /* Sombra difusa suave bajo la pildora */
    {
        float sh_cx = pill_x + pill_w * 0.5f;
        float sh_cy = pill_y + pill_h * 0.5f + 4.0f * S;
        float sh_hx = pill_w * 0.5f + 1.0f * S;
        float sh_hy = pill_h * 0.5f + 1.0f * S;
        float blur_r = 14.0f * S;
        int ix0 = clampi((int)floorf(sh_cx - sh_hx - blur_r), 0, W - 1);
        int iy0 = clampi((int)floorf(sh_cy - sh_hy - blur_r), 0, H - 1);
        int ix1 = clampi((int)ceilf(sh_cx + sh_hx + blur_r), 0, W - 1);
        int iy1 = clampi((int)ceilf(sh_cy + sh_hy + blur_r), 0, H - 1);
        for (int py = iy0; py <= iy1; py++) {
            uint32_t *row = &bg[py * W];
            for (int px = ix0; px <= ix1; px++) {
                float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, sh_cx, sh_cy, sh_hx, sh_hy, pill_r);
                if (d < blur_r) {
                    float t = (d <= 0.0f) ? 1.0f : (1.0f - d / blur_r);
                    uint8_t a = (uint8_t)(t * t * 52.0f);
                    if (a > 0) row[px] = blendOver(row[px], 112, 124, 142, a);
                }
            }
        }
    }

    /* Cuerpo blanco limpio de la pildora + borde sutil */
    fillRoundedRectAA(bg, (uint32_t)W, W, H, pill_x, pill_y, pill_w, pill_h, pill_r,
                      RGBA8(252, 253, 255, 255), RGBA8(244, 246, 250, 255), false);
    strokeRoundedRectAA(bg, (uint32_t)W, W, H, pill_x, pill_y, pill_w, pill_h, pill_r,
                        1.2f * S, RGBA8(212, 218, 228, 220), false);

    /* 3. Opciones minimalistas dentro de la pildora: (A) Lanzar   (B) Atrás   (Y) Mover   (+) Salir */
    const uint32_t icon_col = RGBA8(74, 84, 98, 255);
    const uint32_t text_col = RGBA8(46, 54, 66, 255);
    float btn_cy = pill_y + pill_h * 0.5f;
    float btn_r  = 14.5f * S;
    float text_base = btn_cy + 8.5f * S;

    /* Item 1: (A) Lanzar */
    float x1 = pill_x + 48.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x1, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "A", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x1 - gw * 0.5f, btn_cy + 6.8f * S, "A", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x1 + 24.0f * S, text_base, "Lanzar", text_col, S, 0.0f, false);
    }

    /* Item 2: (B) Atrás */
    float x2 = pill_x + 216.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x2, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "B", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x2 - gw * 0.5f, btn_cy + 6.8f * S, "B", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x2 + 24.0f * S, text_base, "Atr\xC3\xA1s", text_col, S, 0.0f, false);
    }

    /* Item 3: (Y) Mover */
    float x3 = pill_x + 362.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x3, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "Y", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x3 - gw * 0.5f, btn_cy + 6.8f * S, "Y", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x3 + 24.0f * S, text_base, "Mover", text_col, S, 0.0f, false);
    }

    /* Item 4: (+) Salir */
    float x4 = pill_x + 516.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x4, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        /* Cruz '+' dibujada vectorialmente para simetria perfecta dentro del circulo */
        float arm = 6.5f * S;
        drawLineCapsuleAA(bg, (uint32_t)W, W, H, x4 - arm, btn_cy, x4 + arm, btn_cy, 1.15f * S, icon_col, false);
        drawLineCapsuleAA(bg, (uint32_t)W, W, H, x4, btn_cy - arm, x4, btn_cy + arm, 1.15f * S, icon_col, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x4 + 24.0f * S, text_base, "Salir", text_col, S, 0.0f, false);
    }

    /* 4. Titulo "XCI Loader NX" limpio arriba a la izquierda */
    {
        const float tx = 26.0f * S;
        const float ty = 50.0f * S;
        const float ts = 0.90f * S;
        const char *brand_main = "XCI Loader ";
        float main_w = measureTextScaled(&g_font_title, brand_main, ts, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_title, tx, ty,
                       brand_main, RGBA8(36, 68, 92, 255), ts, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_title, tx + main_w, ty,
                       "NX", RGBA8(20, 168, 240, 255), ts, 0.2f, false);
    }
}

static void computeArcTransform(const VgcV2Renderer *r, float rel,
                                float *out_x, float *out_y, float *out_angle, float *out_scale);
static void drawPillOuterGlow(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                              float x0, float y0, float w, float h, float r,
                              float y_off, float blur_r,
                              uint8_t gr, uint8_t gg, uint8_t gb, float max_alpha, bool dst_has_alpha);

static void buildPrebakedStaticSprites(VgcV2Renderer *r) {
    const float S = r->scale;

    /* 1. Flechas Wii izquierda/derecha pre-renderizadas en sprites RGBA */
    r->arrow_w = (int)ceilf((44.0f * 1.55f + 18.0f) * S);
    r->arrow_h = (int)ceilf((64.0f * 1.35f + 18.0f) * S);
    if (r->arrow_w & 1) r->arrow_w++;
    if (r->arrow_h & 1) r->arrow_h++;
    r->arrow_l_spr = (uint32_t *)calloc((size_t)r->arrow_w * (size_t)r->arrow_h, sizeof(uint32_t));
    r->arrow_r_spr = (uint32_t *)calloc((size_t)r->arrow_w * (size_t)r->arrow_h, sizeof(uint32_t));
    if (r->arrow_l_spr) {
        drawWiiNavArrow(r->arrow_l_spr, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, true, 0.0f, true);
    }
    if (r->arrow_r_spr) {
        drawWiiNavArrow(r->arrow_r_spr, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, false, 0.0f, true);
    }

    /* 2. Mascara compartida de sombra suave para cartuchos laterales (212x308, 1 byte/px) */
    r->shadow_w = VGC_V2_CART_BODY_W + 32; /* 212 */
    r->shadow_h = VGC_V2_CART_BODY_H + 32; /* 308 */
    r->shadow_mask = (uint8_t *)calloc((size_t)r->shadow_w * (size_t)r->shadow_h, 1);
    if (r->shadow_mask) {
        const float half_w = (float)r->shadow_w * 0.5f;
        const float half_h = (float)r->shadow_h * 0.5f;
        const float bhx = (float)VGC_V2_CART_BODY_W * 0.5f;
        const float bhy = (float)VGC_V2_CART_BODY_H * 0.5f;
        /* Nucleo cubierto 100% por el cartucho opaco superpuesto (sombra desplazada +2.5, +7.5) */
        const float cov_x0 = -bhx + 14.0f - 2.5f;
        const float cov_x1 =  bhx - 14.0f - 2.5f;
        const float cov_y0 = -bhy + 14.0f - 7.5f;
        const float cov_y1 =  bhy - 14.0f - 7.5f;
        for (int py = 0; py < r->shadow_h; py++) {
            float ly = (float)py + 0.5f - half_h;
            uint8_t *row = &r->shadow_mask[py * r->shadow_w];
            for (int px = 0; px < r->shadow_w; px++) {
                float lx = (float)px + 0.5f - half_w;
                if (lx > cov_x0 && lx < cov_x1 && ly > cov_y0 && ly < cov_y1) {
                    row[px] = 0;
                    continue;
                }
                float d = sdfRoundedBox(lx, ly, 0.0f, 0.0f, bhx, bhy, 14.0f);
                if (d < 10.0f) {
                    float t = (d <= 0.0f) ? 1.0f : (1.0f - d / 10.0f);
                    row[px] = (uint8_t)(t * t * 56.0f + 0.5f);
                }
            }
        }
    }

    /* 3. Halo luminoso cian/neon del cartucho central (geometria fija, solo varia pulso) */
    {
        float c_x, c_y, c_ang, c_sc;
        computeArcTransform(r, 0.0f, &c_x, &c_y, &c_ang, &c_sc);
        float hx = (float)VGC_V2_CART_BODY_W * c_sc * 0.5f;
        float hy = (float)VGC_V2_CART_BODY_H * c_sc * 0.5f;
        float rad = 16.0f * S;
        float halo_r = 22.0f * S;
        float ring_pos = 5.5f * S;
        float ring_hw  = 2.6f * S;

        int ix0 = clampi((int)floorf(c_x - hx - halo_r), 0, r->fb_w - 1);
        int iy0 = clampi((int)floorf(c_y - hy - halo_r), 0, r->fb_h - 1);
        int ix1 = clampi((int)ceilf(c_x + hx + halo_r), 0, r->fb_w - 1);
        int iy1 = clampi((int)ceilf(c_y + hy + halo_r), 0, r->fb_h - 1);
        r->glow_x0 = ix0;
        r->glow_y0 = iy0;
        r->glow_w  = ix1 - ix0 + 1;
        r->glow_h  = iy1 - iy0 + 1;
        r->glow_spr = (uint32_t *)calloc((size_t)r->glow_w * (size_t)r->glow_h, sizeof(uint32_t));
        if (r->glow_spr) {
            for (int gy = 0; gy < r->glow_h; gy++) {
                float py_f = (float)(iy0 + gy) + 0.5f;
                uint32_t *row = &r->glow_spr[gy * r->glow_w];
                for (int gx = 0; gx < r->glow_w; gx++) {
                    float px_f = (float)(ix0 + gx) + 0.5f;
                    float d = sdfRoundedBox(px_f, py_f, c_x, c_y, hx, hy, rad);
                    if (d < -3.0f * S || d > halo_r) continue;
                    float glow_f = (d >= 0.0f)
                        ? (clampf(1.0f - d / halo_r, 0.0f, 1.0f))
                        : 0.55f;
                    if (d >= 0.0f) glow_f = glow_f * glow_f * glow_f * 0.78f;
                    float rd = fabsf(d - ring_pos) - ring_hw;
                    float ring_f = clampf(0.6f - rd / (1.5f * S), 0.0f, 1.0f);
                    float total_a = glow_f + ring_f * (1.0f - glow_f * 0.4f);
                    if (total_a > 0.005f) {
                        total_a = clampf(total_a, 0.0f, 1.0f);
                        uint8_t cr = (uint8_t)(24.0f + 130.0f * ring_f);
                        uint8_t cg = (uint8_t)(214.0f + 38.0f * ring_f);
                        uint8_t cb = 255u;
                        row[gx] = RGBA8(cr, cg, cb, (uint8_t)(total_a * 255.0f + 0.5f));
                    }
                }
            }
            /* Rectangulo interior vacio (d < -3*S) para saltarlo por completo en cada frame */
            float margin = rad + 4.0f * S;
            r->glow_skip_x0 = clampi((int)ceilf((c_x - hx + margin) - (float)ix0), 0, r->glow_w);
            r->glow_skip_x1 = clampi((int)floorf((c_x + hx - margin) - (float)ix0), 0, r->glow_w);
            r->glow_skip_y0 = clampi((int)ceilf((c_y - hy + margin) - (float)iy0), 0, r->glow_h);
            r->glow_skip_y1 = clampi((int)floorf((c_y + hy - margin) - (float)iy0), 0, r->glow_h);
        }
    }

    /* 4. Buffers de cache dinamico: titulo+pildoras, reloj 7-seg, topbar, storage y banner overlay */
    r->meta_w  = clampi((int)ceilf(840.0f * S), 64, r->fb_w);
    r->meta_h  = clampi((int)ceilf(106.0f * S), 32, r->fb_h);
    r->meta_x0 = (r->fb_w - r->meta_w) / 2;
    r->meta_y0 = clampi((int)floorf(424.0f * S), 0, r->fb_h - r->meta_h);
    r->meta_cache = (uint32_t *)calloc((size_t)r->meta_w * (size_t)r->meta_h, sizeof(uint32_t));
    r->meta_cached_sel      = -2;
    r->meta_cached_count    = -1;
    r->meta_cached_inserted = false;
    r->meta_used_x0 = 1;
    r->meta_used_x1 = 0;

    /* 4b. Pre-renderizado de las dos variantes del boton (A) en la pildora footer: Lanzar vs Expulsar */
    {
        float pill_w = 656.0f * S;
        float pill_h = 56.0f * S;
        float pill_x = ((float)r->fb_w - pill_w) * 0.5f;
        float pill_y = 626.0f * S;
        r->footer_x0 = clampi((int)floorf(pill_x + 68.0f * S), 0, r->fb_w - 1);
        r->footer_y0 = clampi((int)floorf(pill_y + 8.0f * S), 0, r->fb_h - 1);
        r->footer_w  = clampi((int)ceilf(124.0f * S), 32, r->fb_w - r->footer_x0);
        r->footer_h  = clampi((int)ceilf(40.0f * S), 16, r->fb_h - r->footer_y0);
        size_t fcnt  = (size_t)r->footer_w * (size_t)r->footer_h;
        r->footer_launch_spr = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_eject_spr  = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_cached_mode = 0; /* bg_cache ya contiene "(A) Lanzar" */
        if (r->footer_launch_spr && r->footer_eject_spr) {
            /* Copiar "(A) Lanzar" directamente desde bg_cache */
            for (int y = 0; y < r->footer_h; y++) {
                memcpy(&r->footer_launch_spr[y * r->footer_w],
                       &r->bg_cache[(r->footer_y0 + y) * r->fb_w + r->footer_x0],
                       (size_t)r->footer_w * sizeof(uint32_t));
            }
            /* Construir variante "(A) Expulsar" sobre el mismo degradado blanco de la pildora */
            for (int y = 0; y < r->footer_h; y++) {
                float py_f = (float)(r->footer_y0 + y) + 0.5f;
                float t = clampf((py_f - pill_y) / pill_h, 0.0f, 1.0f);
                uint8_t cr = (uint8_t)(252.0f + (244.0f - 252.0f) * t + 0.5f);
                uint8_t cg = (uint8_t)(253.0f + (246.0f - 253.0f) * t + 0.5f);
                uint8_t cb = (uint8_t)(255.0f + (250.0f - 255.0f) * t + 0.5f);
                uint32_t bgc = RGBA8(cr, cg, cb, 255);
                uint32_t *row = &r->footer_eject_spr[y * r->footer_w];
                for (int x = 0; x < r->footer_w; x++) row[x] = bgc;
            }
            float btn_cy = pill_y + pill_h * 0.5f;
            float text_base = btn_cy + 8.5f * S - (float)r->footer_y0;
            float text_x = (pill_x + 48.0f * S + 24.0f * S) - (float)r->footer_x0;
            drawTextBuffer(r->footer_eject_spr, (uint32_t)r->footer_w, r->footer_w, r->footer_h,
                           &g_font_pill, text_x, text_base, "Expulsar",
                           RGBA8(46, 54, 66, 255), S, 0.0f, false);
        }
    }

    /* 4c. Pre-renderizado de la ranura/dock fisica retroiluminada (capa trasera + bisel frontal) */
    {
        r->dock_w  = clampi((int)ceilf(284.0f * S), 64, r->fb_w);
        r->dock_h  = clampi((int)ceilf(110.0f * S), 32, r->fb_h);
        r->dock_x0 = (r->fb_w - r->dock_w) / 2;
        r->dock_y0 = clampi((int)floorf(336.0f * S), 0, r->fb_h - r->dock_h);
        r->dock_clip_y = clampi((int)lroundf(374.0f * S), 0, r->fb_h);

        size_t dcnt = (size_t)r->dock_w * (size_t)r->dock_h;
        r->dock_back_spr  = (uint32_t *)calloc(dcnt, sizeof(uint32_t));
        r->dock_front_spr = (uint32_t *)calloc(dcnt, sizeof(uint32_t));

        float lcx   = (float)r->fb_w * 0.5f - (float)r->dock_x0;
        float lip_y = (float)r->dock_clip_y - (float)r->dock_y0;

        if (r->dock_back_spr) {
            /* Cavidad oscura trasera de la ranura + resplandor azul neon ascendente */
            float slot_w = 212.0f * S;
            float slot_h = 26.0f * S;
            float slot_x = lcx - slot_w * 0.5f;
            float slot_y = lip_y - 16.0f * S;
            drawPillOuterGlow(r->dock_back_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              slot_x, slot_y, slot_w, slot_h, 10.0f * S,
                              -3.0f * S, 16.0f * S, 24, 210, 255, 145.0f, true);
            fillRoundedRectAA(r->dock_back_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              slot_x, slot_y, slot_w, slot_h, 9.0f * S,
                              RGBA8(42, 72, 96, 225), RGBA8(22, 34, 48, 245), true);
            strokeRoundedRectAA(r->dock_back_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                                slot_x, slot_y, slot_w, slot_h, 9.0f * S,
                                1.6f * S, RGBA8(116, 232, 255, 225), true);
        }

        if (r->dock_front_spr) {
            /* Bisel frontal estilo vidrio blanco esmerilado con borde superior iluminado en cian */
            float bw = 240.0f * S;
            float bh = 46.0f * S;
            float bx = lcx - bw * 0.5f;
            float by = lip_y - 4.0f * S;
            float br = 16.0f * S;

            /* Sombra suave debajo del dock */
            drawPillOuterGlow(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              bx, by, bw, bh, br,
                              5.0f * S, 13.0f * S, 104, 122, 142, 62.0f, true);

            /* Halo cian suave en el contorno del dock */
            drawPillOuterGlow(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              bx, by, bw, bh, br,
                              0.0f, 9.0f * S, 42, 206, 255, 76.0f, true);

            /* Cuerpo blanco/plata translucido del frente del dock */
            fillRoundedRectAA(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              bx, by, bw, bh, br,
                              RGBA8(248, 252, 255, 242), RGBA8(226, 235, 244, 246), true);

            /* Recorte/borde luminoso superior donde entra el cartucho */
            float in_w = 204.0f * S;
            float in_h = 10.0f * S;
            float in_x = lcx - in_w * 0.5f;
            float in_y = by + 3.5f * S;
            fillRoundedRectAA(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              in_x, in_y, in_w, in_h, 5.0f * S,
                              RGBA8(88, 212, 255, 175), RGBA8(180, 238, 255, 110), true);

            /* Linea de luz neon brillante a lo largo del labio de la ranura */
            drawLineCapsuleAA(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                              in_x + 12.0f * S, in_y + 2.0f * S,
                              in_x + in_w - 12.0f * S, in_y + 2.0f * S,
                              1.4f * S, RGBA8(168, 246, 255, 240), true);

            /* Borde exterior nitido del bisel */
            strokeRoundedRectAA(r->dock_front_spr, (uint32_t)r->dock_w, r->dock_w, r->dock_h,
                                bx, by, bw, bh, br,
                                1.5f * S, RGBA8(192, 216, 236, 235), true);
        }
    }

    r->clock_w  = clampi((int)ceilf(168.0f * S), 32, r->fb_w);
    r->clock_h  = clampi((int)ceilf(44.0f * S), 16, r->fb_h);
    r->clock_x0 = (r->fb_w - r->clock_w) / 2;
    r->clock_y0 = clampi((int)floorf(520.0f * S), 0, r->fb_h - r->clock_h);
    r->clock_cache = (uint32_t *)calloc((size_t)r->clock_w * (size_t)r->clock_h, sizeof(uint32_t));
    r->clock_cached_h = -1;
    r->clock_cached_m = -1;
    r->clock_cached_colon = -1;

    r->topbar_w  = clampi((int)ceilf(540.0f * S), 64, r->fb_w);
    r->topbar_h  = clampi((int)ceilf(104.0f * S), 32, r->fb_h);
    r->topbar_x0 = (r->fb_w - r->topbar_w) / 2;
    r->topbar_y0 = clampi((int)floorf(10.0f * S), 0, r->fb_h - r->topbar_h);
    r->topbar_cache = (uint32_t *)calloc((size_t)r->topbar_w * (size_t)r->topbar_h, sizeof(uint32_t));
    r->topbar_cached_filter   = -1;
    r->topbar_cached_sel      = -2;
    r->topbar_cached_count    = -1;
    r->topbar_cached_usb_conn = false;
    r->topbar_used_x0 = 1;
    r->topbar_used_x1 = 0;

    r->storage_w  = clampi((int)ceilf(324.0f * S), 64, r->fb_w);
    r->storage_h  = clampi((int)ceilf(114.0f * S), 32, r->fb_h);
    r->storage_x0 = clampi(r->fb_w - r->storage_w - (int)floorf(6.0f * S), 0, r->fb_w - r->storage_w);
    r->storage_y0 = clampi((int)floorf(4.0f * S), 0, r->fb_h - r->storage_h);
    r->storage_cache = (uint32_t *)calloc((size_t)r->storage_w * (size_t)r->storage_h, sizeof(uint32_t));
    r->storage_cached_valid = false;
    r->storage_used_x0 = 1;
    r->storage_used_x1 = 0;

    r->overlay_w  = clampi((int)ceilf(848.0f * S), 64, r->fb_w);
    r->overlay_h  = clampi((int)ceilf(48.0f * S), 16, r->fb_h);
    r->overlay_x0 = (r->fb_w - r->overlay_w) / 2;
    r->overlay_y0 = clampi((int)floorf(22.0f * S), 0, r->fb_h - r->overlay_h);
    r->overlay_cache = (uint32_t *)calloc((size_t)r->overlay_w * (size_t)r->overlay_h, sizeof(uint32_t));
    r->overlay_cached_msg[0] = '\0';
    r->overlay_cached_err = false;

    r->blur_w = (r->fb_w + 3) / 4;
    r->blur_h = (r->fb_h + 3) / 4;
    r->blur_a = (uint32_t *)calloc((size_t)r->blur_w * (size_t)r->blur_h, sizeof(uint32_t));
    r->blur_b = (uint32_t *)calloc((size_t)r->blur_w * (size_t)r->blur_h, sizeof(uint32_t));
    r->modal_was_active = false;
}

bool vgcV2RenderInit(VgcV2Renderer *r, int fb_w, int fb_h) {
    if (!r || fb_w <= 0 || fb_h <= 0) return false;
    memset(r, 0, sizeof(VgcV2Renderer));
    r->fb_w    = fb_w;
    r->fb_h    = fb_h;
    r->scale   = (float)fb_h / (float)VGC_V2_DESIGN_H;
    r->dirty_h = clampi((int)ceilf(616.0f * r->scale), 0, fb_h);

    size_t fb_bytes = (size_t)fb_w * (size_t)fb_h * sizeof(uint32_t);
    r->bg_cache = (uint32_t *)malloc(fb_bytes);
    r->backbuf  = (uint32_t *)malloc(fb_bytes);
    if (!r->bg_cache || !r->backbuf) {
        vgcV2RenderFree(r);
        return false;
    }

    buildStaticBackground(r);
    /* Copiar fondo completo al backbuffer (las filas 616..719 con la pildora footer quedan intactas) */
    memcpy(r->backbuf, r->bg_cache, fb_bytes);
    buildPrebakedStaticSprites(r);
    return true;
}

void vgcV2RenderFree(VgcV2Renderer *r) {
    if (!r) return;
    free(r->bg_cache);      r->bg_cache      = NULL;
    free(r->backbuf);       r->backbuf       = NULL;
    free(r->arrow_l_spr);   r->arrow_l_spr   = NULL;
    free(r->arrow_r_spr);   r->arrow_r_spr   = NULL;
    free(r->glow_spr);      r->glow_spr      = NULL;
    free(r->shadow_mask);   r->shadow_mask   = NULL;
    free(r->meta_cache);        r->meta_cache        = NULL;
    free(r->footer_launch_spr); r->footer_launch_spr = NULL;
    free(r->footer_eject_spr);  r->footer_eject_spr  = NULL;
    free(r->dock_back_spr);     r->dock_back_spr     = NULL;
    free(r->dock_front_spr);    r->dock_front_spr    = NULL;
    free(r->clock_cache);       r->clock_cache       = NULL;
    free(r->topbar_cache);      r->topbar_cache      = NULL;
    free(r->storage_cache);     r->storage_cache     = NULL;
    free(r->overlay_cache);     r->overlay_cache     = NULL;
    free(r->blur_a);            r->blur_a            = NULL;
    free(r->blur_b);            r->blur_b            = NULL;
}

/* -------------------------------------------------------------------------- */
/* Pre-renderizado de Sprite de Cartucho Fisico Nintendo Switch (196x292)     */
/* -------------------------------------------------------------------------- */
static void drawBadgeMicroSdIcon(uint32_t *spr, int W, int H, float cx, float cy) {
    /* Icono blanco de alta nitidez de tarjeta microSD centrado en (cx, cy), ~22x28 px */
    float x0 = cx - 10.5f, y0 = cy - 13.5f;
    float w  = 21.0f,      h  = 27.0f;

    int ix0 = clampi((int)floorf(x0 - 1.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(y0 - 1.0f), 0, H - 1);
    int ix1 = clampi((int)ceilf(x0 + w + 1.0f), 0, W - 1);
    int iy1 = clampi((int)ceilf(y0 + h + 1.0f), 0, H - 1);

    for (int py = iy0; py <= iy1; py++) {
        float ly = ((float)py + 0.5f) - y0;
        uint32_t *row = &spr[py * W];
        for (int px = ix0; px <= ix1; px++) {
            float lx = ((float)px + 0.5f) - x0;

            /* Silueta microSD: cuerpo principal con esquina sup-der biselada y muesca derecha */
            float d_box = sdfRoundedBox(lx, ly, w * 0.5f, h * 0.5f, w * 0.5f, h * 0.5f, 2.2f);
            /* Bisel superior derecho */
            float d_bevel = ((lx - (w - 6.0f)) + (6.0f - ly)) * 0.7071f - 1.6f;
            float d = (d_box > d_bevel) ? d_box : d_bevel;

            /* Muesca lateral derecha caracteristica de microSD (y=11..15.5) */
            float d_notch = -sdfRoundedBox(lx, ly, w + 1.0f, 13.5f, 3.6f, 2.5f, 0.8f);
            if (d_notch > d) d = d_notch;

            /* 4 ranuras de contactos en la parte superior */
            if (ly >= 2.2f && ly <= 8.5f) {
                for (int s = 0; s < 4; s++) {
                    float sx = 4.2f + s * 3.5f;
                    float ds = -sdfRoundedBox(lx, ly, sx, 5.3f, 0.85f, 2.9f, 0.4f);
                    if (ds > d) d = ds;
                }
            }

            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * 255.0f);
                if (a > 0) row[px] = blendOverRgba(row[px], 255, 255, 255, a);
            }
        }
    }
}

static void drawBadgeUsbIcon(uint32_t *spr, int W, int H, float cx, float cy) {
    /* Tridente USB blanco de alto contraste centrado en (cx, cy), ~22x32 px */
    const uint32_t white = RGBA8(255, 255, 255, 255);

    /* Circulo base inferior */
    fillCircleAA(spr, (uint32_t)W, W, H, cx, cy + 11.0f, 3.6f, white, true);

    /* Eje central vertical + punta triangular superior */
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, cx, cy + 9.0f, cx, cy - 10.5f, 1.35f, white, true);
    fillTriangleAA(spr, (uint32_t)W, W, H,
                   cx, cy - 15.5f,
                   cx - 4.2f, cy - 9.0f,
                   cx + 4.2f, cy - 9.0f,
                   white, true);

    /* Rama izquierda con circulo */
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, cx, cy + 4.5f, cx - 7.5f, cy - 0.5f, 1.2f, white, true);
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, cx - 7.5f, cy - 0.5f, cx - 7.5f, cy - 5.2f, 1.2f, white, true);
    fillCircleAA(spr, (uint32_t)W, W, H, cx - 7.5f, cy - 6.0f, 2.5f, white, true);

    /* Rama derecha con cuadrado */
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, cx, cy + 2.0f, cx + 7.5f, cy - 3.0f, 1.2f, white, true);
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, cx + 7.5f, cy - 3.0f, cx + 7.5f, cy - 7.2f, 1.2f, white, true);
    fillRoundedRectAA(spr, (uint32_t)W, W, H, cx + 5.1f, cy - 10.4f, 4.8f, 4.8f, 0.8f, white, white, true);
}

static void drawNeonOriginBadge(uint32_t *spr, int W, int H, float bx, float by, float bw, float bh, bool is_usb) {
    float cx = bx + bw * 0.5f;
    float cy = by + bh * 0.5f;
    float hx = bw * 0.5f;
    float hy = bh * 0.5f;
    float rad = 8.5f;
    float glow_r = 10.5f;

    /* 1. Resplandor azul neon exterior */
    int ix0 = clampi((int)floorf(bx - glow_r), 0, W - 1);
    int iy0 = clampi((int)floorf(by - glow_r), 0, H - 1);
    int ix1 = clampi((int)ceilf(bx + bw + glow_r), 0, W - 1);
    int iy1 = clampi((int)ceilf(by + bh + glow_r), 0, H - 1);

    for (int py = iy0; py <= iy1; py++) {
        uint32_t *row = &spr[py * W];
        for (int px = ix0; px <= ix1; px++) {
            float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, cx, cy, hx, hy, rad);
            if (d > -1.0f && d < glow_r) {
                float t = clampf(1.0f - (d / glow_r), 0.0f, 1.0f);
                uint8_t a = (uint8_t)(t * t * 185.0f);
                if (a > 0) row[px] = blendOverRgba(row[px], 24, 210, 255, a);
            }
        }
    }

    /* 2. Relleno degradado azul neon vibrante (#1BC4FF -> #0082F2) */
    fillRoundedRectAA(spr, (uint32_t)W, W, H, bx, by, bw, bh, rad,
                      RGBA8(32, 198, 255, 255), RGBA8(0, 128, 240, 255), true);

    /* 3. Borde luminoso cian-blanco */
    strokeRoundedRectAA(spr, (uint32_t)W, W, H, bx + 1.0f, by + 1.0f, bw - 2.0f, bh - 2.0f, rad - 1.0f,
                        2.1f, RGBA8(178, 246, 255, 245), true);

    /* 4. Icono blanco de alto contraste (microSD o USB) */
    if (is_usb) {
        drawBadgeUsbIcon(spr, W, H, cx, cy + 0.5f);
    } else {
        drawBadgeMicroSdIcon(spr, W, H, cx, cy);
    }
}

static void drawFallbackArtIntoRect(uint32_t *spr, int W, int lx0, int ay0, int aw, int ah, const VgcV2GameEntry *g) {
    static const uint8_t pals[8][6] = {
        {  30, 118, 214,  14,  58, 128 },
        { 212,  52,  76, 118,  20,  44 },
        {  28, 164, 112,  14,  86,  64 },
        { 140,  68, 204,  74,  28, 122 },
        { 226, 128,  34, 134,  62,  14 },
        {  24, 158, 178,  14,  82, 102 },
        {  76,  98, 212,  36,  48, 126 },
        { 196,  64, 136, 104,  28,  74 }
    };
    uint32_t h = (uint32_t)(g->package_id ^ (g->package_id >> 32));
    for (const char *p = g->title_name; *p; p++) h = h * 33u + (unsigned char)(*p);
    const uint8_t *pal = pals[h & 7u];

    for (int y = 0; y < ah; y++) {
        float ty = (float)y / (float)(ah - 1);
        for (int x = 0; x < aw; x++) {
            float tx = (float)x / (float)(aw - 1);
            float t = clampf(ty * 0.72f + tx * 0.28f, 0.0f, 1.0f);
            float shine = 0.0f;
            float diag = tx * 0.8f - ty * 0.6f;
            if (fabsf(diag - 0.05f) < 0.16f) {
                shine = (1.0f - fabsf(diag - 0.05f) / 0.16f) * 28.0f;
            }
            int rr = clampi((int)(pal[0] + (pal[3] - pal[0]) * t + shine), 0, 255);
            int gg = clampi((int)(pal[1] + (pal[4] - pal[1]) * t + shine), 0, 255);
            int bb = clampi((int)(pal[2] + (pal[5] - pal[2]) * t + shine), 0, 255);
            spr[(ay0 + y) * W + (lx0 + x)] = RGBA8(rr, gg, bb, 255);
        }
    }

    /* Monograma limpio centrado */
    char mono[3] = { 'X', 'C', '\0' };
    if (g->title_name[0]) {
        char c1 = g->title_name[0];
        if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 32);
        mono[0] = c1;
        mono[1] = '\0';
        const char *sp = strchr(g->title_name, ' ');
        char c2 = (sp && sp[1]) ? sp[1] : g->title_name[1];
        if (c2) {
            if (c2 >= 'a' && c2 <= 'z') c2 = (char)(c2 - 32);
            mono[1] = c2;
            mono[2] = '\0';
        }
    }
    float mw = measureTextScaled(&g_font_title, mono, 1.85f, 1.0f);
    float mx = (float)lx0 + ((float)aw - mw) * 0.5f;
    float my = (float)ay0 + (float)ah * 0.58f;
    drawTextBuffer(spr, (uint32_t)W, W, VGC_V2_CART_SPR_H, &g_font_title, mx + 2.0f, my + 2.0f,
                   mono, RGBA8(0, 0, 0, 95), 1.85f, 1.0f, true);
    drawTextBuffer(spr, (uint32_t)W, W, VGC_V2_CART_SPR_H, &g_font_title, mx, my,
                   mono, RGBA8(255, 255, 255, 245), 1.85f, 1.0f, true);
}

void vgcV2BakeCartridgeSprite(VgcV2GameEntry *g) {
    if (!g) return;
    const int W = VGC_V2_CART_SPR_W;
    const int H = VGC_V2_CART_SPR_H;

    if (!g->cart_sprite) {
        g->cart_sprite = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
        if (!g->cart_sprite) return;
    } else {
        memset(g->cart_sprite, 0, (size_t)W * (size_t)H * sizeof(uint32_t));
    }
    uint32_t *spr = g->cart_sprite;

    const float bx = (float)VGC_V2_CART_PAD;
    const float by = (float)VGC_V2_CART_PAD;
    const float bw = (float)VGC_V2_CART_BODY_W;
    const float bh = (float)VGC_V2_CART_BODY_H;

    /* 1. Carcasa fisica gris oscuro/negro mate de cartucho Switch */
    fillRoundedRectAA(spr, (uint32_t)W, W, H, bx, by, bw, bh, 14.0f,
                      RGBA8(46, 49, 56, 255), RGBA8(28, 30, 36, 255), true);

    /* Bisel sutil superior/exterior plastico mate */
    strokeRoundedRectAA(spr, (uint32_t)W, W, H, bx + 1.0f, by + 1.0f, bw - 2.0f, bh - 2.0f, 13.0f,
                        1.8f, RGBA8(74, 79, 90, 155), true);

    /* 2. Ventana de etiqueta frontal (sticker) */
    const int lx0 = VGC_V2_CART_PAD + 13;
    const int ly0 = VGC_V2_CART_PAD + 14;
    const int lw  = VGC_V2_CART_BODY_W - 26; /* 154 */
    const int lh  = VGC_V2_CART_BODY_H - 42; /* 234 */
    const int hdr_h  = 50;                   /* Franja roja Nintendo Switch */
    const int code_h = 22;                   /* Banda negra inferior con codigo */
    const int art_y0 = ly0 + hdr_h;
    const int art_h  = lh - hdr_h - code_h;  /* 162 */

    /* Sombra/ranura de la etiqueta en el plastico */
    fillRoundedRectAA(spr, (uint32_t)W, W, H, (float)(lx0 - 1), (float)(ly0 - 1), (float)(lw + 2), (float)(lh + 2), 9.0f,
                      RGBA8(16, 17, 21, 255), RGBA8(16, 17, 21, 255), true);

    /* Rellenar etiqueta con mascara redondeada (r=8) */
    float lcx = (float)lx0 + (float)lw * 0.5f;
    float lcy = (float)ly0 + (float)lh * 0.5f;
    float lhx = (float)lw * 0.5f;
    float lhy = (float)lh * 0.5f;

    /* Primero copiar portada real (o arte fallback) al area central */
    uint32_t *art_tmp = (uint32_t *)malloc((size_t)lw * (size_t)art_h * sizeof(uint32_t));
    if (art_tmp) {
        if (g->has_real_cover && g->cover_rgba) {
            /* Muestreo bilineal de 256x256 -> lw x art_h (casi 1:1 sin distorsion) */
            for (int y = 0; y < art_h; y++) {
                float fy = ((float)y + 0.5f) * (float)VGC_V2_COVER_SIZE / (float)art_h - 0.5f;
                int y0 = clampi((int)floorf(fy), 0, VGC_V2_COVER_SIZE - 1);
                int y1 = clampi(y0 + 1, 0, VGC_V2_COVER_SIZE - 1);
                float wy = clampf(fy - (float)y0, 0.0f, 1.0f);
                for (int x = 0; x < lw; x++) {
                    float fx = ((float)x + 0.5f) * (float)VGC_V2_COVER_SIZE / (float)lw - 0.5f;
                    int x0 = clampi((int)floorf(fx), 0, VGC_V2_COVER_SIZE - 1);
                    int x1 = clampi(x0 + 1, 0, VGC_V2_COVER_SIZE - 1);
                    float wx = clampf(fx - (float)x0, 0.0f, 1.0f);

                    uint32_t c00 = g->cover_rgba[y0 * VGC_V2_COVER_SIZE + x0];
                    uint32_t c10 = g->cover_rgba[y0 * VGC_V2_COVER_SIZE + x1];
                    uint32_t c01 = g->cover_rgba[y1 * VGC_V2_COVER_SIZE + x0];
                    uint32_t c11 = g->cover_rgba[y1 * VGC_V2_COVER_SIZE + x1];

                    float w00 = (1.0f - wx) * (1.0f - wy);
                    float w10 = wx * (1.0f - wy);
                    float w01 = (1.0f - wx) * wy;
                    float w11 = wx * wy;

                    uint8_t rr = (uint8_t)((c00 & 0xFFu) * w00 + (c10 & 0xFFu) * w10 + (c01 & 0xFFu) * w01 + (c11 & 0xFFu) * w11);
                    uint8_t gg = (uint8_t)(((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 + ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11);
                    uint8_t bb = (uint8_t)(((c00 >> 16) & 0xFFu) * w00 + ((c10 >> 16) & 0xFFu) * w10 + ((c01 >> 16) & 0xFFu) * w01 + ((c11 >> 16) & 0xFFu) * w11);
                    art_tmp[y * lw + x] = RGBA8(rr, gg, bb, 255);
                }
            }
        }
    }

    for (int py = ly0; py < ly0 + lh; py++) {
        for (int px = lx0; px < lx0 + lw; px++) {
            float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, lcx, lcy, lhx, lhy, 8.0f);
            if (d >= 0.75f) continue;
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            uint32_t col;
            if (py < art_y0) {
                /* Cabecera roja Nintendo Switch (#E60012 con sutil brillo superior) */
                float rt = (float)(py - ly0) / (float)hdr_h;
                uint8_t rr = (uint8_t)(238.0f - 14.0f * rt);
                uint8_t gg = (uint8_t)(16.0f - 10.0f * rt);
                uint8_t bb = (uint8_t)(26.0f - 10.0f * rt);
                col = RGBA8(rr, gg, bb, 255);
            } else if (py < art_y0 + art_h) {
                if (art_tmp && g->has_real_cover && g->cover_rgba) {
                    col = art_tmp[(py - art_y0) * lw + (px - lx0)];
                } else {
                    col = RGBA8(36, 78, 134, 255);
                }
            } else {
                /* Banda inferior negra del sticker */
                col = RGBA8(18, 20, 25, 255);
            }
            spr[py * W + px] = blendOverRgba(spr[py * W + px],
                                             (uint8_t)(col & 0xFFu),
                                             (uint8_t)((col >> 8) & 0xFFu),
                                             (uint8_t)((col >> 16) & 0xFFu),
                                             (uint8_t)(cov * 255.0f));
        }
    }
    free(art_tmp);

    if (!g->has_real_cover || !g->cover_rgba) {
        drawFallbackArtIntoRect(spr, W, lx0, art_y0, lw, art_h, g);
    }

    /* 3. Logo blanco Joy-Con + "NINTENDO SWITCH" en la cabecera roja */
    {
        float jx = (float)lx0 + 18.0f;
        float jy = (float)ly0 + 11.0f;
        const uint32_t white = RGBA8(255, 255, 255, 255);
        const uint32_t red   = RGBA8(230, 10, 20, 255);
        /* Joy-Con izquierdo solido blanco + stick rojo */
        fillRoundedRectAA(spr, (uint32_t)W, W, H, jx, jy, 11.0f, 27.0f, 4.5f, white, white, true);
        fillCircleAA(spr, (uint32_t)W, W, H, jx + 5.5f, jy + 8.5f, 2.5f, red, true);
        /* Joy-Con derecho delineado blanco + stick blanco */
        strokeRoundedRectAA(spr, (uint32_t)W, W, H, jx + 15.0f, jy + 1.0f, 10.0f, 25.0f, 4.0f, 2.2f, white, true);
        fillCircleAA(spr, (uint32_t)W, W, H, jx + 20.0f, jy + 17.0f, 2.4f, white, true);

        drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_hdr_sm, jx + 32.0f, jy + 9.5f,  "NINTENDO", white, 1.0f, 0.8f, true);
        drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_hdr_lg, jx + 31.0f, jy + 26.5f, "SWITCH",   white, 1.0f, 0.5f, true);
    }

    /* 4. Codigo impreso en la banda negra inferior del sticker */
    {
        const char *code = g->cart_code[0] ? g->cart_code : "LA-H-VGC1-USA";
        float cw = measureTextScaled(&g_font_code, code, 1.0f, 0.4f);
        float cx = (float)lx0 + ((float)lw - cw) * 0.5f;
        drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_code, cx, (float)(ly0 + lh - 6),
                       code, RGBA8(224, 230, 240, 235), 1.0f, 0.4f, true);
    }

    /* 5. Triangulo indicador moldeado en el plastico inferior del cartucho */
    {
        float tx = bx + bw * 0.5f;
        float ty = by + bh - 12.0f;
        fillTriangleAA(spr, (uint32_t)W, W, H,
                       tx - 7.0f, ty - 4.0f,
                       tx + 7.0f, ty - 4.0f,
                       tx,        ty + 4.5f,
                       RGBA8(64, 69, 79, 210), true);
    }

    /* 6. Badge luminoso azul neon de origen de almacenamiento (microSD / USB) en esquina inferior derecha */
    drawNeonOriginBadge(spr, W, H,
                        (float)(lx0 + lw - 42),
                        (float)(ly0 + lh - 74),
                        46.0f, 52.0f,
                        g->is_usb);
}

void vgcV2BakeAllCartridges(VgcV2Catalog *cat) {
    if (!cat) return;
    for (int i = 0; i < cat->count; i++) {
        vgcV2BakeCartridgeSprite(&cat->games[i]);
    }
}

/* -------------------------------------------------------------------------- */
/* Blit ultrarrapido de cartucho (sombra LUT + bilineal empaquetado + fast 0°)*/
/* -------------------------------------------------------------------------- */
static void drawCartridgeRotated(const VgcV2Renderer *r, uint32_t *fb, uint32_t stride_px,
                                 int fb_w, int fb_h,
                                 const uint32_t *spr, float cx, float cy,
                                 float angle_rad, float scale, bool draw_shadow, int clip_max_y,
                                 float opacity) {
    if (!r || !spr || scale <= 0.05f || opacity <= 0.005f) return;
    const uint32_t op256 = (opacity >= 0.995f) ? 256u : (uint32_t)(clampf(opacity, 0.0f, 1.0f) * 256.0f + 0.5f);
    if (op256 == 0u) return;
    const int sw = VGC_V2_CART_SPR_W;
    const int sh = VGC_V2_CART_SPR_H;
    const float half_sw = (float)sw * 0.5f;
    const float half_sh = (float)sh * 0.5f;

    float cos_a = cosf(angle_rad);
    float sin_a = sinf(angle_rad);
    float inv_s = 1.0f / scale;

    /* Descarte rapido si el cartucho queda totalmente fuera de pantalla */
    float ext_x = (fabsf(cos_a) * half_sw + fabsf(sin_a) * half_sh) * scale + 14.0f;
    float ext_y = (fabsf(sin_a) * half_sw + fabsf(cos_a) * half_sh) * scale + 16.0f;
    if (cx + ext_x < 0.0f || cx - ext_x >= (float)fb_w ||
        cy + ext_y < 0.0f || cy - ext_y >= (float)fb_h) {
        return;
    }

    int max_y_lim = (clip_max_y > 0 && clip_max_y < fb_h) ? (clip_max_y - 1) : (fb_h - 1);
    int ix0 = clampi((int)floorf(cx - ext_x), 0, fb_w - 1);
    int iy0 = clampi((int)floorf(cy - ext_y), 0, max_y_lim);
    int ix1 = clampi((int)ceilf(cx + ext_x), 0, fb_w - 1);
    int iy1 = clampi((int)ceilf(cy + ext_y), 0, max_y_lim);
    if (ix0 > ix1 || iy0 > iy1) return;

    const int32_t du_dx = (int32_t)(cos_a * inv_s * 65536.0f);
    const int32_t dv_dx = (int32_t)(-sin_a * inv_s * 65536.0f);
    const int32_t du_dy = (int32_t)(sin_a * inv_s * 65536.0f);
    const int32_t dv_dy = (int32_t)(cos_a * inv_s * 65536.0f);

    /* 1. Sombra proyectada desde mascara pre-calculada (sin sqrtf, nucleo ya enmascarado a 0) */
    if (draw_shadow && r->shadow_mask) {
        const uint8_t *smask = r->shadow_mask;
        const int mw = r->shadow_w;
        const int mh = r->shadow_h;
        const int32_t smax_u = mw << 16;
        const int32_t smax_v = mh << 16;
        float sh_cx = cx + 2.5f * scale;
        float sh_cy = cy + 7.5f * scale;
        float s_dx0 = (float)ix0 + 0.5f - sh_cx;
        float s_dy0 = (float)iy0 + 0.5f - sh_cy;
        int32_t srow_u = (int32_t)(((float)mw * 0.5f + (s_dx0 * cos_a + s_dy0 * sin_a) * inv_s) * 65536.0f);
        int32_t srow_v = (int32_t)(((float)mh * 0.5f + (-s_dx0 * sin_a + s_dy0 * cos_a) * inv_s) * 65536.0f);
        const int span_max = ix1 - ix0;

        for (int py = iy0; py <= iy1; py++) {
            int k0 = 0, k1 = span_max;
            clipSpan1D(srow_u, du_dx, smax_u, &k0, &k1);
            clipSpan1D(srow_v, dv_dx, smax_v, &k0, &k1);
            if (k0 <= k1) {
                int32_t u = srow_u + k0 * du_dx;
                int32_t v = srow_v + k0 * dv_dx;
                uint32_t *dst_row = &fb[py * stride_px + ix0];
                for (int k = k0; k <= k1; k++) {
                    uint8_t sa = smask[(v >> 16) * mw + (u >> 16)];
                    if (sa != 0) {
                        if (op256 < 256u) sa = (uint8_t)((sa * op256) >> 8);
                        if (sa != 0) dst_row[k] = blendOver(dst_row[k], 38, 48, 64, sa);
                    }
                    u += du_dx;
                    v += dv_dx;
                }
            }
            srow_u += du_dy;
            srow_v += dv_dy;
        }
    }

    /* 2. Ruta ultrarrapida sin rotacion para el cartucho central (angle ~ 0°) */
    const int32_t max_u = (sw - 1) << 16;
    const int32_t max_v = (sh - 1) << 16;
    if (fabsf(angle_rad) < 0.001f) {
        float start_dx = (float)ix0 + 0.5f - cx;
        float start_dy = (float)iy0 + 0.5f - cy;
        int32_t start_u = (int32_t)((half_sw + start_dx * inv_s - 0.5f) * 65536.0f);
        int32_t start_v = (int32_t)((half_sh + start_dy * inv_s - 0.5f) * 65536.0f);
        int32_t step_uv = (int32_t)(inv_s * 65536.0f);

        int kx0 = 0, kx1 = ix1 - ix0;
        int ky0 = 0, ky1 = iy1 - iy0;
        clipSpan1D(start_u, step_uv, max_u, &kx0, &kx1);
        clipSpan1D(start_v, step_uv, max_v, &ky0, &ky1);
        if (kx0 > kx1 || ky0 > ky1) return;

        int span_w = kx1 - kx0 + 1;
        if (span_w <= 384) {
            uint16_t ux_lut[384];
            uint8_t  wx_lut[384];
            int32_t u = start_u + kx0 * step_uv;
            for (int i = 0; i < span_w; i++) {
                ux_lut[i] = (uint16_t)(u >> 16);
                wx_lut[i] = (uint8_t)((u >> 12) & 0xFu);
                u += step_uv;
            }

            int32_t v = start_v + ky0 * step_uv;
            for (int ky = ky0; ky <= ky1; ky++) {
                int vy = v >> 16;
                uint32_t wy  = (uint32_t)((v >> 12) & 0xFu);
                uint32_t iwy = 16u - wy;
                const uint32_t *s0_row = &spr[vy * sw];
                const uint32_t *s1_row = s0_row + sw;
                uint32_t *dst_row = &fb[(iy0 + ky) * stride_px + ix0 + kx0];

                for (int i = 0; i < span_w; i++) {
                    int ux = ux_lut[i];
                    uint32_t c00 = s0_row[ux];
                    uint32_t c10 = s0_row[ux + 1];
                    uint32_t c01 = s1_row[ux];
                    uint32_t c11 = s1_row[ux + 1];
                    if (((c00 | c10 | c01 | c11) >> 24) == 0) continue;

                    uint32_t wx  = wx_lut[i];
                    uint32_t iwx = 16u - wx;
                    uint32_t w00 = iwx * iwy;
                    uint32_t w10 = wx  * iwy;
                    uint32_t w01 = iwx * wy;
                    uint32_t w11 = wx  * wy;

                    uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                                    (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11 + 0x00800080u) >> 8) & 0x00FF00FFu;
                    if (((c00 & c10 & c01 & c11) >> 24) == 0xFFu) {
                        uint32_t g = (((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 +
                                      ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11 + 128u) >> 8;
                        if (op256 == 256u) {
                            dst_row[i] = 0xFF000000u | rb | (g << 8);
                        } else {
                            dst_row[i] = blendOver(dst_row[i], (uint8_t)(rb & 0xFFu), (uint8_t)g, (uint8_t)(rb >> 16), (uint8_t)((255u * op256) >> 8));
                        }
                    } else {
                        uint32_t ga = ((((c00 >> 8) & 0x00FF00FFu) * w00 + ((c10 >> 8) & 0x00FF00FFu) * w10 +
                                        ((c01 >> 8) & 0x00FF00FFu) * w01 + ((c11 >> 8) & 0x00FF00FFu) * w11 + 0x00800080u) >> 8) & 0x00FF00FFu;
                        uint32_t a = ga >> 16;
                        if (op256 < 256u) a = (a * op256) >> 8;
                        if (a > 0) {
                            dst_row[i] = blendOver(dst_row[i], (uint8_t)(rb & 0xFFu), (uint8_t)(ga & 0xFFu), (uint8_t)(rb >> 16), (uint8_t)a);
                        }
                    }
                }
                v += step_uv;
            }
            return;
        }
    }

    /* 3. Mapeo inverso rotado con recorte exacto por scanline y bilineal empaquetado 4-bit (R+B en paralelo) */
    float start_dx = (float)ix0 + 0.5f - cx;
    float start_dy = (float)iy0 + 0.5f - cy;
    int32_t row_u = (int32_t)((half_sw + (start_dx * cos_a + start_dy * sin_a) * inv_s - 0.5f) * 65536.0f);
    int32_t row_v = (int32_t)((half_sh + (-start_dx * sin_a + start_dy * cos_a) * inv_s - 0.5f) * 65536.0f);
    const int span_max = ix1 - ix0;

    for (int py = iy0; py <= iy1; py++) {
        int k0 = 0, k1 = span_max;
        clipSpan1D(row_u, du_dx, max_u, &k0, &k1);
        clipSpan1D(row_v, dv_dx, max_v, &k0, &k1);
        if (k0 <= k1) {
            int32_t u = row_u + k0 * du_dx;
            int32_t v = row_v + k0 * dv_dx;
            uint32_t *dst_row = &fb[py * stride_px + ix0];

            for (int k = k0; k <= k1; k++) {
                const uint32_t *s0 = &spr[(v >> 16) * sw + (u >> 16)];
                uint32_t c00 = s0[0];
                uint32_t c10 = s0[1];
                uint32_t c01 = s0[sw];
                uint32_t c11 = s0[sw + 1];

                if (((c00 | c10 | c01 | c11) >> 24) != 0) {
                    uint32_t wx  = (uint32_t)((u >> 12) & 0xFu);
                    uint32_t wy  = (uint32_t)((v >> 12) & 0xFu);
                    uint32_t iwx = 16u - wx;
                    uint32_t iwy = 16u - wy;

                    uint32_t w00 = iwx * iwy;
                    uint32_t w10 = wx  * iwy;
                    uint32_t w01 = iwx * wy;
                    uint32_t w11 = wx  * wy;

                    uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                                    (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11 + 0x00800080u) >> 8) & 0x00FF00FFu;

                    if (((c00 & c10 & c01 & c11) >> 24) == 0xFFu) {
                        uint32_t g = (((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 +
                                      ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11 + 128u) >> 8;
                        if (op256 == 256u) {
                            dst_row[k] = 0xFF000000u | rb | (g << 8);
                        } else {
                            dst_row[k] = blendOver(dst_row[k], (uint8_t)(rb & 0xFFu), (uint8_t)g, (uint8_t)(rb >> 16), (uint8_t)((255u * op256) >> 8));
                        }
                    } else {
                        uint32_t ga = ((((c00 >> 8) & 0x00FF00FFu) * w00 + ((c10 >> 8) & 0x00FF00FFu) * w10 +
                                        ((c01 >> 8) & 0x00FF00FFu) * w01 + ((c11 >> 8) & 0x00FF00FFu) * w11 + 0x00800080u) >> 8) & 0x00FF00FFu;
                        uint32_t a = ga >> 16;
                        if (op256 < 256u) a = (a * op256) >> 8;
                        if (a > 0) {
                            dst_row[k] = blendOver(dst_row[k], (uint8_t)(rb & 0xFFu), (uint8_t)(ga & 0xFFu), (uint8_t)(rb >> 16), (uint8_t)a);
                        }
                    }
                }
                u += du_dx;
                v += dv_dx;
            }
        }
        row_u += du_dy;
        row_v += dv_dy;
    }
}

/* Blit ultrarrapido del halo cian/neon pre-calculado (con desplazamiento vertical y recorte de ranura) */
static void blitCenterSelectionGlowFast(const VgcV2Renderer *r, uint32_t *fb, uint32_t stride_px,
                                        float pulse, int y_offset, int clip_max_y) {
    if (!r || !r->glow_spr) return;
    const int gw = r->glow_w;
    const int gh = r->glow_h;
    const int x0 = r->glow_x0;
    const int y0 = r->glow_y0 + y_offset;
    const int sx0 = r->glow_skip_x0;
    const int sx1 = r->glow_skip_x1;
    const int sy0 = r->glow_skip_y0;
    const int sy1 = r->glow_skip_y1;
    const uint32_t pulse256 = (uint32_t)(clampf(pulse, 0.0f, 1.0f) * 256.0f + 0.5f);
    const int y_lim = (clip_max_y > 0 && clip_max_y < r->fb_h) ? clip_max_y : r->fb_h;

    for (int gy = 0; gy < gh; gy++) {
        int dy = y0 + gy;
        if (dy < 0 || dy >= y_lim) continue;
        const uint32_t *srow = &r->glow_spr[gy * gw];
        uint32_t *drow = &fb[dy * stride_px + x0];
        if (gy >= sy0 && gy < sy1 && sx0 < sx1) {
            for (int gx = 0; gx < sx0; gx++) {
                uint32_t sp = srow[gx];
                uint32_t a = ((sp >> 24) * pulse256) >> 8;
                if (a > 0) {
                    drow[gx] = blendOver(drow[gx], (uint8_t)(sp & 0xFFu), (uint8_t)((sp >> 8) & 0xFFu), (uint8_t)((sp >> 16) & 0xFFu), (uint8_t)a);
                }
            }
            for (int gx = sx1; gx < gw; gx++) {
                uint32_t sp = srow[gx];
                uint32_t a = ((sp >> 24) * pulse256) >> 8;
                if (a > 0) {
                    drow[gx] = blendOver(drow[gx], (uint8_t)(sp & 0xFFu), (uint8_t)((sp >> 8) & 0xFFu), (uint8_t)((sp >> 16) & 0xFFu), (uint8_t)a);
                }
            }
        } else {
            for (int gx = 0; gx < gw; gx++) {
                uint32_t sp = srow[gx];
                uint32_t a = ((sp >> 24) * pulse256) >> 8;
                if (a > 0) {
                    drow[gx] = blendOver(drow[gx], (uint8_t)(sp & 0xFFu), (uint8_t)((sp >> 8) & 0xFFu), (uint8_t)((sp >> 16) & 0xFFu), (uint8_t)a);
                }
            }
        }
    }
}

/* Blit de sprite RGBA con opacidad global (0..1) para aparicion/desvanecimiento de la ranura */
static void blitRgbaSpriteAlpha(uint32_t *dst, uint32_t dst_stride, int dst_w, int dst_h,
                                const uint32_t *src, int src_w, int src_h,
                                int dst_x0, int dst_y0, float alpha_f) {
    if (!dst || !src || alpha_f <= 0.01f) return;
    if (alpha_f >= 0.99f) {
        blitRgbaSpriteRect(dst, dst_stride, dst_w, dst_h, src, src_w, src_h, dst_x0, dst_y0, 0, 0, src_w - 1, src_h - 1);
        return;
    }
    uint32_t a256 = (uint32_t)(clampf(alpha_f, 0.0f, 1.0f) * 256.0f + 0.5f);
    int sx0 = 0, sy0 = 0, sx1 = src_w - 1, sy1 = src_h - 1;
    if (dst_x0 + sx0 < 0) sx0 = -dst_x0;
    if (dst_y0 + sy0 < 0) sy0 = -dst_y0;
    if (dst_x0 + sx1 >= dst_w) sx1 = dst_w - 1 - dst_x0;
    if (dst_y0 + sy1 >= dst_h) sy1 = dst_h - 1 - dst_y0;
    if (sx0 > sx1 || sy0 > sy1) return;

    for (int sy = sy0; sy <= sy1; sy++) {
        const uint32_t *srow = &src[sy * src_w];
        uint32_t *drow = &dst[(dst_y0 + sy) * dst_stride + dst_x0];
        for (int sx = sx0; sx <= sx1; sx++) {
            uint32_t sp = srow[sx];
            uint32_t a = ((sp >> 24) * a256) >> 8;
            if (a > 0) {
                drow[sx] = blendOver(drow[sx], (uint8_t)(sp & 0xFFu), (uint8_t)((sp >> 8) & 0xFFu), (uint8_t)((sp >> 16) & 0xFFu), (uint8_t)a);
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Reloj Digital de 7 Segmentos estilo LCD Wii (HH:MM)                        */
/* -------------------------------------------------------------------------- */
static void drawSevenSegBarH(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                             float x0, float y_mid, float len, float thick, uint32_t color, bool dst_has_alpha) {
    float half_t = thick * 0.5f;
    int ix0 = clampi((int)floorf(x0 - 1.0f), 0, fb_w - 1);
    int iy0 = clampi((int)floorf(y_mid - half_t - 1.0f), 0, fb_h - 1);
    int ix1 = clampi((int)ceilf(x0 + len + 1.0f), 0, fb_w - 1);
    int iy1 = clampi((int)ceilf(y_mid + half_t + 1.0f), 0, fb_h - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float dy = fabsf((float)py + 0.5f - y_mid);
        if (dy > half_t + 0.8f) continue;
        float bevel = dy; /* Extremos hexagonales a 45 grados */
        uint32_t *row = &fb[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float lx = (float)px + 0.5f - x0;
            float d_left  = lx - bevel;
            float d_right = (len - lx) - bevel;
            float d_vert  = half_t - dy;
            float d = d_left;
            if (d_right < d) d = d_right;
            if (d_vert < d)  d = d_vert;
            if (d > -0.6f) {
                float cov = clampf(d + 0.5f, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void drawSevenSegBarV(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                             float x_mid, float y0, float len, float thick, uint32_t color, bool dst_has_alpha) {
    float half_t = thick * 0.5f;
    int ix0 = clampi((int)floorf(x_mid - half_t - 1.0f), 0, fb_w - 1);
    int iy0 = clampi((int)floorf(y0 - 1.0f), 0, fb_h - 1);
    int ix1 = clampi((int)ceilf(x_mid + half_t + 1.0f), 0, fb_w - 1);
    int iy1 = clampi((int)ceilf(y0 + len + 1.0f), 0, fb_h - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);

    for (int py = iy0; py <= iy1; py++) {
        float ly = (float)py + 0.5f - y0;
        uint32_t *row = &fb[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = fabsf((float)px + 0.5f - x_mid);
            if (dx > half_t + 0.8f) continue;
            float bevel = dx;
            float d_top = ly - bevel;
            float d_bot = (len - ly) - bevel;
            float d_hor = half_t - dx;
            float d = d_top;
            if (d_bot < d) d = d_bot;
            if (d_hor < d) d = d_hor;
            if (d > -0.6f) {
                float cov = clampf(d + 0.5f, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], cr, cg, cb, a)
                        : blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void drawSevenSegDigit(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                              float x, float y, float w, float h, float thick, int digit, bool dst_has_alpha) {
    /* Bits: 0=A(top), 1=B(top-R), 2=C(bot-R), 3=D(bot), 4=E(bot-L), 5=F(top-L), 6=G(mid) */
    static const uint8_t seg_lut[10] = {
        0x3F, /* 0 */
        0x06, /* 1 */
        0x5B, /* 2 */
        0x4F, /* 3 */
        0x66, /* 4 */
        0x6D, /* 5 */
        0x7D, /* 6 */
        0x07, /* 7 */
        0x7F, /* 8 */
        0x6F  /* 9 */
    };
    uint8_t mask = (digit >= 0 && digit <= 9) ? seg_lut[digit] : 0;
    const uint32_t col_on  = RGBA8(84, 88, 94, 255);
    const uint32_t col_off = RGBA8(206, 211, 218, 175);

    float gap = thick * 0.32f;
    float h_len = w - thick - gap * 2.0f;
    float v_len = (h - thick) * 0.5f - gap * 2.0f;
    float hx = x + thick * 0.5f + gap;
    float mid_y = y + h * 0.5f;
    float left_x = x + thick * 0.5f;
    float right_x = x + w - thick * 0.5f;

    /* A (top) */
    drawSevenSegBarH(fb, stride_px, fb_w, fb_h, hx, y + thick * 0.5f, h_len, thick, (mask & 0x01) ? col_on : col_off, dst_has_alpha);
    /* B (top-right) */
    drawSevenSegBarV(fb, stride_px, fb_w, fb_h, right_x, y + thick * 0.5f + gap, v_len, thick, (mask & 0x02) ? col_on : col_off, dst_has_alpha);
    /* C (bottom-right) */
    drawSevenSegBarV(fb, stride_px, fb_w, fb_h, right_x, mid_y + gap, v_len, thick, (mask & 0x04) ? col_on : col_off, dst_has_alpha);
    /* D (bottom) */
    drawSevenSegBarH(fb, stride_px, fb_w, fb_h, hx, y + h - thick * 0.5f, h_len, thick, (mask & 0x08) ? col_on : col_off, dst_has_alpha);
    /* E (bottom-left) */
    drawSevenSegBarV(fb, stride_px, fb_w, fb_h, left_x, mid_y + gap, v_len, thick, (mask & 0x10) ? col_on : col_off, dst_has_alpha);
    /* F (top-left) */
    drawSevenSegBarV(fb, stride_px, fb_w, fb_h, left_x, y + thick * 0.5f + gap, v_len, thick, (mask & 0x20) ? col_on : col_off, dst_has_alpha);
    /* G (middle) */
    drawSevenSegBarH(fb, stride_px, fb_w, fb_h, hx, mid_y, h_len, thick, (mask & 0x40) ? col_on : col_off, dst_has_alpha);
}

static void drawDigitalClock7Seg(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                                 float cx, float top_y, float S, int hour, int min, int sec, bool dst_has_alpha) {
    float dw    = 22.0f * S;
    float dh    = 34.0f * S;
    float thick = 4.2f * S;
    float dgap  = 8.0f * S;
    float cgap  = 16.0f * S;
    float total_w = dw * 4.0f + dgap * 2.0f + cgap;
    float x0 = cx - total_w * 0.5f;

    int h1 = (hour / 10) % 10;
    int h2 = hour % 10;
    int m1 = (min / 10) % 10;
    int m2 = min % 10;

    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, x0, top_y, dw, dh, thick, h1, dst_has_alpha);
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, x0 + dw + dgap, top_y, dw, dh, thick, h2, dst_has_alpha);

    /* Dos puntos ':' estilo LCD */
    float colon_x = x0 + dw * 2.0f + dgap + cgap * 0.5f;
    float dot_sz = 4.2f * S;
    uint32_t colon_col = ((sec & 1) == 0) ? RGBA8(84, 88, 94, 255) : RGBA8(178, 184, 192, 220);
    fillRoundedRectAA(fb, stride_px, fb_w, fb_h, colon_x - dot_sz * 0.5f, top_y + dh * 0.28f - dot_sz * 0.5f,
                      dot_sz, dot_sz, 0.8f * S, colon_col, colon_col, dst_has_alpha);
    fillRoundedRectAA(fb, stride_px, fb_w, fb_h, colon_x - dot_sz * 0.5f, top_y + dh * 0.72f - dot_sz * 0.5f,
                      dot_sz, dot_sz, 0.8f * S, colon_col, colon_col, dst_has_alpha);

    float mx0 = x0 + dw * 2.0f + dgap + cgap;
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, mx0, top_y, dw, dh, thick, m1, dst_has_alpha);
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, mx0 + dw + dgap, top_y, dw, dh, thick, m2, dst_has_alpha);
}

/* Halo/sombra difusa SDF alrededor de una pildora redondeada */
static void drawPillOuterGlow(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                              float x0, float y0, float w, float h, float r,
                              float y_off, float blur_r,
                              uint8_t gr, uint8_t gg, uint8_t gb, float max_alpha, bool dst_has_alpha) {
    float cx = x0 + w * 0.5f;
    float cy = y0 + h * 0.5f + y_off;
    float hx = w * 0.5f;
    float hy = h * 0.5f;
    int ix0 = clampi((int)floorf(cx - hx - blur_r), 0, fb_w - 1);
    int iy0 = clampi((int)floorf(cy - hy - blur_r), 0, fb_h - 1);
    int ix1 = clampi((int)ceilf(cx + hx + blur_r), 0, fb_w - 1);
    int iy1 = clampi((int)ceilf(cy + hy + blur_r), 0, fb_h - 1);

    for (int py = iy0; py <= iy1; py++) {
        uint32_t *row = &fb[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, cx, cy, hx, hy, r);
            if (d < blur_r) {
                float t = (d <= 0.0f) ? 1.0f : (1.0f - d / blur_r);
                uint8_t a = (uint8_t)(t * t * max_alpha);
                if (a > 0) {
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], gr, gg, gb, a)
                        : blendOver(row[px], gr, gg, gb, a);
                }
            }
        }
    }
}

/* Formatea tamano de juego legible ("14.8 GB", "3.2 GB", "850 MB") */
static void formatGameSizePillText(uint64_t bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double gib = 1024.0 * 1024.0 * 1024.0;
    const double mib = 1024.0 * 1024.0;
    if (bytes >= (uint64_t)gib) {
        snprintf(out, out_sz, "%.1f GB", (double)bytes / gib);
    } else {
        double mb = (double)bytes / mib;
        if (mb < 1.0 && bytes > 0) mb = 1.0;
        snprintf(out, out_sz, "%.0f MB", mb);
    }
}

/* Etiquetas minimalistas en pildora (Update vX.Y.Z + DLC ✓ + Tamano + INSERTADO) solo para el juego seleccionado */
static void drawSelectedGameMetaPills(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                                      float cx, float top_y, float S, float pulse,
                                      const VgcV2GameEntry *g, bool is_inserted, bool dst_has_alpha) {
    if (!g) return;

    const char *ver_tag = (g->update_version[0]) ? g->update_version
                        : ((g->version[0]) ? g->version : "v1.0.0");
    char upd_label[48];
    snprintf(upd_label, sizeof(upd_label), "Update %.26s", ver_tag);

    float pill_h   = 32.0f * S;
    float pill_r   = pill_h * 0.5f;
    float pill_cy  = top_y + pill_h * 0.5f;
    float pill_gap = 12.0f * S;

    /* Dimensiones de la pildora izquierda (Update vX.Y.Z) */
    float upd_tw = measureTextScaled(&g_font_badge, upd_label, S, 0.0f);
    float upd_w  = clampf(upd_tw + 32.0f * S, 118.0f * S, 244.0f * S);

    /* Dimensiones de la pildora DLC ✓ (solo si hay DLC) */
    bool  show_dlc = g->has_dlc;
    float dlc_tw   = 0.0f;
    float ck_gap   = 6.5f * S;
    float ck_w     = 12.5f * S;
    float dlc_w    = 0.0f;
    if (show_dlc) {
        dlc_tw = measureTextScaled(&g_font_badge_b, "DLC", S, 0.35f);
        dlc_w  = dlc_tw + ck_gap + ck_w + 28.0f * S;
    }

    /* Dimensiones de la pildora de tamano ([icono disco] 14.8 GB) */
    uint64_t total_sz = (g->display_total_bytes > 0) ? g->display_total_bytes : g->size_bytes;
    bool  show_size = (total_sz > 0);
    char  size_label[32];
    size_label[0] = '\0';
    float sz_ico_w = 15.0f * S;
    float sz_gap   = 7.0f * S;
    float sz_tw    = 0.0f;
    float sz_w     = 0.0f;
    if (show_size) {
        formatGameSizePillText(total_sz, size_label, sizeof(size_label));
        sz_tw = measureTextScaled(&g_font_badge_b, size_label, 0.96f * S, 0.2f);
        sz_w  = sz_ico_w + sz_gap + sz_tw + 28.0f * S;
    }

    /* Dimensiones de la pildora INSERTADO (solo cuando el cartucho esta montado) */
    float ins_tw   = 0.0f;
    float ins_ico  = 14.0f * S;
    float ins_gap  = 6.0f * S;
    float ins_w    = 0.0f;
    if (is_inserted) {
        ins_tw = measureTextScaled(&g_font_badge_b, "INSERTADO", 0.92f * S, 0.35f);
        ins_w  = ins_ico + ins_gap + ins_tw + 26.0f * S;
    }

    float total_w = upd_w;
    if (show_dlc)    total_w += pill_gap + dlc_w;
    if (show_size)   total_w += pill_gap + sz_w;
    if (is_inserted) total_w += pill_gap + ins_w;
    float cur_x = cx - total_w * 0.5f;

    /* 1. Pildora izquierda: blanca translucida con borde sutil azul neon */
    float text_base = pill_cy + 6.5f * S;
    drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                      cur_x, top_y, upd_w, pill_h, pill_r,
                      2.0f * S, 7.0f * S, 118, 138, 162, 34.0f, dst_has_alpha);
    drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                      cur_x, top_y, upd_w, pill_h, pill_r,
                      0.0f, 4.5f * S, 64, 194, 248, 34.0f, dst_has_alpha);
    fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                      cur_x, top_y, upd_w, pill_h, pill_r,
                      RGBA8(255, 255, 255, 224), RGBA8(242, 248, 254, 212), dst_has_alpha);
    strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                        cur_x, top_y, upd_w, pill_h, pill_r,
                        1.45f * S, RGBA8(116, 200, 244, 225), dst_has_alpha);

    drawTextTruncCentered(fb, stride_px, fb_w, fb_h, &g_font_badge,
                          cur_x + upd_w * 0.5f, text_base,
                          upd_label, upd_w - 22.0f * S,
                          RGBA8(64, 80, 98, 255), S, dst_has_alpha);
    cur_x += upd_w;

    /* 2. Pildora DLC ✓: azul neon brillante con texto blanco y check vectorial */
    if (show_dlc) {
        cur_x += pill_gap;
        float dlc_x = cur_x;

        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          dlc_x, top_y, dlc_w, pill_h, pill_r,
                          0.5f * S, 10.5f * S, 24, 206, 255, 148.0f * pulse, dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                          dlc_x, top_y, dlc_w, pill_h, pill_r,
                          RGBA8(36, 204, 255, 255), RGBA8(8, 148, 246, 255), dst_has_alpha);
        strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                            dlc_x + 0.5f * S, top_y + 0.5f * S, dlc_w - 1.0f * S, pill_h - 1.0f * S,
                            pill_r - 0.5f * S, 1.45f * S, RGBA8(178, 246, 255, 240), dst_has_alpha);

        float content_w = dlc_tw + ck_gap + ck_w;
        float content_x = dlc_x + (dlc_w - content_w) * 0.5f;

        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       content_x, text_base + 1.0f * S,
                       "DLC", RGBA8(0, 72, 142, 72), S, 0.35f, dst_has_alpha);
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       content_x, text_base,
                       "DLC", RGBA8(255, 255, 255, 255), S, 0.35f, dst_has_alpha);

        float ck_cx = content_x + dlc_tw + ck_gap + ck_w * 0.5f;
        float ck_cy = pill_cy + 0.2f * S;
        float x0 = ck_cx - 5.0f * S, y0 = ck_cy + 0.3f * S;
        float xm = ck_cx - 1.3f * S, ym = ck_cy + 4.1f * S;
        float x1 = ck_cx + 5.4f * S, y1 = ck_cy - 4.2f * S;
        uint32_t ck_sh = RGBA8(0, 72, 142, 72);
        uint32_t white = RGBA8(255, 255, 255, 255);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, x0, y0 + 1.0f * S, xm, ym + 1.0f * S, 1.25f * S, ck_sh, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, xm, ym + 1.0f * S, x1, y1 + 1.0f * S, 1.25f * S, ck_sh, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, x0, y0, xm, ym, 1.25f * S, white, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, xm, ym, x1, y1, 1.25f * S, white, dst_has_alpha);
        cur_x += dlc_w;
    }

    /* 2b. Pildora de tamano ([icono almacenamiento/disco] 14.8 GB) en tono azul cian translucido */
    if (show_size) {
        cur_x += pill_gap;
        float sx = cur_x;

        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          sx, top_y, sz_w, pill_h, pill_r,
                          0.5f * S, 10.0f * S, 24, 206, 255, 138.0f * pulse, dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                          sx, top_y, sz_w, pill_h, pill_r,
                          RGBA8(32, 202, 255, 242), RGBA8(10, 152, 244, 242), dst_has_alpha);
        strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                            sx + 0.5f * S, top_y + 0.5f * S, sz_w - 1.0f * S, pill_h - 1.0f * S,
                            pill_r - 0.5f * S, 1.45f * S, RGBA8(180, 246, 255, 242), dst_has_alpha);

        float content_w = sz_ico_w + sz_gap + sz_tw;
        float content_x = sx + (sz_w - content_w) * 0.5f;

        /* Icono vectorial de unidad de almacenamiento/disco */
        float dx0 = content_x;
        float dy0 = pill_cy - 5.5f * S;
        uint32_t white = RGBA8(255, 255, 255, 255);
        uint32_t lid   = RGBA8(220, 248, 255, 235);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h, dx0 + 1.5f * S, dy0, 12.0f * S, 4.2f * S, 1.4f * S,
                          lid, lid, dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h, dx0, dy0 + 3.6f * S, 15.0f * S, 7.6f * S, 2.2f * S,
                          white, RGBA8(236, 248, 255, 255), dst_has_alpha);
        fillCircleAA(fb, stride_px, fb_w, fb_h, dx0 + 11.6f * S, dy0 + 7.4f * S, 1.35f * S,
                     RGBA8(16, 168, 244, 255), dst_has_alpha);

        float tx = content_x + sz_ico_w + sz_gap;
        float tb = pill_cy + 6.2f * S;
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       tx, tb + 1.0f * S, size_label, RGBA8(0, 72, 142, 72), 0.96f * S, 0.2f, dst_has_alpha);
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       tx, tb, size_label, white, 0.96f * S, 0.2f, dst_has_alpha);
        cur_x += sz_w;
    }

    /* 3. Pildora INSERTADO: cian neon luminoso con mini icono de cartucho y texto blanco */
    if (is_inserted) {
        cur_x += pill_gap;
        float ix = cur_x;

        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          ix, top_y, ins_w, pill_h, pill_r,
                          0.5f * S, 11.0f * S, 24, 214, 255, 160.0f * pulse, dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                          ix, top_y, ins_w, pill_h, pill_r,
                          RGBA8(42, 214, 255, 255), RGBA8(10, 162, 248, 255), dst_has_alpha);
        strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                            ix + 0.5f * S, top_y + 0.5f * S, ins_w - 1.0f * S, pill_h - 1.0f * S,
                            pill_r - 0.5f * S, 1.45f * S, RGBA8(188, 248, 255, 245), dst_has_alpha);

        float content_w = ins_ico + ins_gap + ins_tw;
        float content_x = ix + (ins_w - content_w) * 0.5f;

        /* Mini icono blanco de cartucho Switch */
        float mc_x = content_x + 1.5f * S;
        float mc_y = pill_cy - 7.0f * S;
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h, mc_x, mc_y, 11.0f * S, 14.0f * S, 2.2f * S,
                          RGBA8(255, 255, 255, 255), RGBA8(242, 250, 255, 255), dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h, mc_x + 2.2f * S, mc_y + 2.2f * S, 6.6f * S, 5.2f * S, 1.0f * S,
                          RGBA8(22, 182, 250, 255), RGBA8(14, 158, 244, 255), dst_has_alpha);

        float tx = content_x + ins_ico + ins_gap;
        float tb = pill_cy + 6.0f * S;
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       tx, tb + 1.0f * S, "INSERTADO", RGBA8(0, 72, 142, 72), 0.92f * S, 0.35f, dst_has_alpha);
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       tx, tb, "INSERTADO", RGBA8(255, 255, 255, 255), 0.92f * S, 0.35f, dst_has_alpha);
    }
}

/* Icono vectorial compacto de tarjeta microSD para la tarjeta de almacenamiento */
static void drawMiniMicroSdIcon(uint32_t *buf, uint32_t stride_px, int W, int H,
                                float cx, float cy, float S, uint32_t color) {
    float w  = 15.5f * S;
    float h  = 20.0f * S;
    float x0 = cx - w * 0.5f;
    float y0 = cy - h * 0.5f;
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca   = (float)((color >> 24) & 0xFFu);

    int ix0 = clampi((int)floorf(x0 - 1.5f), 0, W - 1);
    int iy0 = clampi((int)floorf(y0 - 1.5f), 0, H - 1);
    int ix1 = clampi((int)ceilf(x0 + w + 1.5f), 0, W - 1);
    int iy1 = clampi((int)ceilf(y0 + h + 1.5f), 0, H - 1);

    for (int py = iy0; py <= iy1; py++) {
        float ly = ((float)py + 0.5f) - y0;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float lx = ((float)px + 0.5f) - x0;
            float d_box   = sdfRoundedBox(lx, ly, w * 0.5f, h * 0.5f, w * 0.5f, h * 0.5f, 1.8f * S);
            float d_bevel = ((lx - (w - 4.4f * S)) + (4.4f * S - ly)) * 0.7071f - 1.2f * S;
            float d = (d_box > d_bevel) ? d_box : d_bevel;
            float d_notch = -sdfRoundedBox(lx, ly, w + 0.8f * S, 10.0f * S, 2.7f * S, 1.8f * S, 0.6f * S);
            if (d_notch > d) d = d_notch;

            if (ly >= 1.6f * S && ly <= 6.2f * S) {
                for (int s = 0; s < 4; s++) {
                    float sx = (3.1f + (float)s * 2.55f) * S;
                    float ds = -sdfRoundedBox(lx, ly, sx, 3.9f * S, 0.62f * S, 2.1f * S, 0.3f * S);
                    if (ds > d) d = ds;
                }
            }
            if (d < 0.75f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) row[px] = blendOverRgba(row[px], cr, cg, cb, a);
            }
        }
    }
}

/* Icono vectorial compacto de tridente USB para la tarjeta de almacenamiento */
static void drawMiniUsbIcon(uint32_t *buf, uint32_t stride_px, int W, int H,
                            float cx, float cy, float S, uint32_t color) {
    fillCircleAA(buf, stride_px, W, H, cx, cy + 7.8f * S, 2.5f * S, color, true);
    drawLineCapsuleAA(buf, stride_px, W, H, cx, cy + 6.4f * S, cx, cy - 7.4f * S, 0.95f * S, color, true);
    fillTriangleAA(buf, stride_px, W, H,
                   cx, cy - 11.0f * S,
                   cx - 3.0f * S, cy - 6.4f * S,
                   cx + 3.0f * S, cy - 6.4f * S,
                   color, true);

    drawLineCapsuleAA(buf, stride_px, W, H, cx, cy + 3.2f * S, cx - 5.4f * S, cy - 0.3f * S, 0.88f * S, color, true);
    drawLineCapsuleAA(buf, stride_px, W, H, cx - 5.4f * S, cy - 0.3f * S, cx - 5.4f * S, cy - 3.8f * S, 0.88f * S, color, true);
    fillCircleAA(buf, stride_px, W, H, cx - 5.4f * S, cy - 4.4f * S, 1.8f * S, color, true);

    drawLineCapsuleAA(buf, stride_px, W, H, cx, cy + 1.4f * S, cx + 5.4f * S, cy - 2.1f * S, 0.88f * S, color, true);
    drawLineCapsuleAA(buf, stride_px, W, H, cx + 5.4f * S, cy - 2.1f * S, cx + 5.4f * S, cy - 5.2f * S, 0.88f * S, color, true);
    fillRoundedRectAA(buf, stride_px, W, H, cx + 3.6f * S, cy - 7.4f * S, 3.6f * S, 3.6f * S, 0.6f * S, color, color, true);
}

static void formatStorageLabel(char *dst, size_t dst_sz, const char *prefix, const VgcV2StorageInfo *st) {
    if (!dst || dst_sz == 0) return;
    if (!st || !st->connected) {
        snprintf(dst, dst_sz, "%s: Desconectado", prefix);
        return;
    }
    if (!st->has_space_info || st->total_bytes == 0) {
        snprintf(dst, dst_sz, "%s: Conectado", prefix);
        return;
    }
    const uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
    const uint64_t MiB = 1024ULL * 1024ULL;
    if (st->total_bytes >= GiB) {
        unsigned long long tot_gb  = (unsigned long long)((st->total_bytes + (GiB / 2ULL)) / GiB);
        unsigned long long used_gb = (unsigned long long)((st->used_bytes  + (GiB / 2ULL)) / GiB);
        if (tot_gb == 0) tot_gb = 1;
        if (used_gb > tot_gb) used_gb = tot_gb;
        snprintf(dst, dst_sz, "%s: %llu GB de %llu GB", prefix, used_gb, tot_gb);
    } else {
        unsigned long long tot_mb  = (unsigned long long)((st->total_bytes + (MiB / 2ULL)) / MiB);
        unsigned long long used_mb = (unsigned long long)((st->used_bytes  + (MiB / 2ULL)) / MiB);
        if (tot_mb == 0) tot_mb = 1;
        if (used_mb > tot_mb) used_mb = tot_mb;
        snprintf(dst, dst_sz, "%s: %llu MB de %llu MB", prefix, used_mb, tot_mb);
    }
}

/* Tarjeta dual translúcida de almacenamiento (microSD + USB) en esquina superior derecha */
static void drawStorageDualCard(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                float card_x, float card_y, float S,
                                const VgcV2StorageInfo *sd, const VgcV2StorageInfo *usb) {
    const float card_w = 296.0f * S;
    const float card_h = 88.0f * S;
    const float card_r = 14.0f * S;
    const float row_h  = card_h * 0.5f;

    /* 1. Sombra difusa + cuerpo blanco translucido con borde sutil */
    drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                      card_x, card_y, card_w, card_h, card_r,
                      2.5f * S, 9.0f * S, 112, 126, 144, 38.0f, true);
    fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                      card_x, card_y, card_w, card_h, card_r,
                      RGBA8(254, 255, 255, 232), RGBA8(244, 248, 252, 224), true);
    strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                        card_x, card_y, card_w, card_h, card_r,
                        1.15f * S, RGBA8(208, 218, 230, 220), true);

    /* Separador horizontal sutil entre fila microSD y fila USB */
    drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                      card_x + 12.0f * S, card_y + row_h,
                      card_x + card_w - 12.0f * S, card_y + row_h,
                      0.55f * S, RGBA8(214, 222, 232, 165), true);

    const float icon_cx   = card_x + 24.0f * S;
    const float content_x = card_x + 44.0f * S;
    const float bar_w     = card_w - 58.0f * S;
    const float bar_h     = 7.5f * S;
    const float bar_r     = bar_h * 0.5f;
    const float txt_scale = 0.80f * S;

    /* 2. Fila superior: microSD */
    {
        float ry = card_y;
        bool sd_ok = (sd && sd->connected && sd->has_space_info && sd->total_bytes > 0);
        uint32_t sd_icon_col = sd_ok ? RGBA8(32, 178, 248, 255) : RGBA8(168, 178, 190, 220);
        uint32_t sd_txt_col  = sd_ok ? RGBA8(54, 70, 88, 255)   : RGBA8(138, 148, 162, 255);

        drawMiniMicroSdIcon(buf, stride_px, buf_w, buf_h, icon_cx, ry + row_h * 0.5f, S, sd_icon_col);

        char sd_lbl[64];
        formatStorageLabel(sd_lbl, sizeof(sd_lbl), "microSD", sd);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                       content_x, ry + 19.5f * S, sd_lbl, sd_txt_col, txt_scale, 0.0f, true);

        float by = ry + 27.5f * S;
        fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                          content_x, by, bar_w, bar_h, bar_r,
                          RGBA8(216, 224, 234, 235), RGBA8(224, 230, 238, 235), true);
        if (sd_ok && sd->used_ratio > 0.002f) {
            float fw = clampf(bar_w * sd->used_ratio, bar_h, bar_w);
            drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                              content_x, by, fw, bar_h, bar_r,
                              0.0f, 3.5f * S, 32, 198, 255, 68.0f, true);
            fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                              content_x, by, fw, bar_h, bar_r,
                              RGBA8(44, 206, 255, 255), RGBA8(14, 158, 246, 255), true);
        }
    }

    /* 3. Fila inferior: USB (con estado Desconectado en gris atenuado si no esta montado) */
    {
        float ry = card_y + row_h;
        bool usb_conn = (usb && usb->connected);
        bool usb_ok   = (usb_conn && usb->has_space_info && usb->total_bytes > 0);
        uint32_t usb_icon_col = usb_conn ? RGBA8(32, 178, 248, 255) : RGBA8(168, 178, 190, 220);
        uint32_t usb_txt_col  = usb_conn ? RGBA8(54, 70, 88, 255)   : RGBA8(138, 148, 162, 255);

        drawMiniUsbIcon(buf, stride_px, buf_w, buf_h, icon_cx, ry + row_h * 0.5f, S, usb_icon_col);

        char usb_lbl[64];
        formatStorageLabel(usb_lbl, sizeof(usb_lbl), "USB", usb);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                       content_x, ry + 19.5f * S, usb_lbl, usb_txt_col, txt_scale, 0.0f, true);

        float by = ry + 27.5f * S;
        uint32_t track_col = usb_conn ? RGBA8(216, 224, 234, 235) : RGBA8(226, 232, 238, 195);
        fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                          content_x, by, bar_w, bar_h, bar_r,
                          track_col, track_col, true);
        if (usb_ok && usb->used_ratio > 0.002f) {
            float fw = clampf(bar_w * usb->used_ratio, bar_h, bar_w);
            drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                              content_x, by, fw, bar_h, bar_r,
                              0.0f, 3.5f * S, 32, 198, 255, 68.0f, true);
            fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                              content_x, by, fw, bar_h, bar_r,
                              RGBA8(44, 206, 255, 255), RGBA8(14, 158, 246, 255), true);
        }
    }
}

/* Selector de filtro flotante superior ([L] Todos | microSD | USB [R]) + contador de posicion */
static void drawTopFilterAndCounter(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                    float cx, float pill_y, float counter_base_y, float S,
                                    VgcV2FilterMode filter_mode, int selected_idx, int filtered_count,
                                    bool usb_connected) {
    const float pill_w = 396.0f * S;
    const float pill_h = 42.0f * S;
    const float pill_r = pill_h * 0.5f;
    const float pill_x = cx - pill_w * 0.5f;
    const float pill_cy = pill_y + pill_h * 0.5f;
    const float tab_w = pill_w / 3.0f;
    const int active_tab = clampi((int)filter_mode, 0, VGC_V2_FILTER_COUNT - 1);

    /* 1. Sombra difusa suave bajo la pildora flotante */
    drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                      pill_x, pill_y, pill_w, pill_h, pill_r,
                      3.0f * S, 10.0f * S, 112, 126, 144, 42.0f, true);

    /* 2. Cuerpo blanco minimalista de la pildora + borde sutil */
    fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                      pill_x, pill_y, pill_w, pill_h, pill_r,
                      RGBA8(253, 254, 255, 245), RGBA8(243, 246, 250, 245), true);
    strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                        pill_x, pill_y, pill_w, pill_h, pill_r,
                        1.2f * S, RGBA8(208, 216, 226, 225), true);

    /* 3. Separadores verticales sutiles entre pestanas inactivas */
    for (int d = 1; d <= 2; d++) {
        if (active_tab == d - 1 || active_tab == d) continue;
        float dx = pill_x + (float)d * tab_w;
        drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                          dx, pill_cy - 9.0f * S, dx, pill_cy + 9.0f * S,
                          0.65f * S, RGBA8(200, 210, 222, 195), true);
    }

    /* 4. Pildora interior activa azul cian/celeste con resplandor suave */
    {
        float ax = pill_x + (float)active_tab * tab_w + 4.0f * S;
        float ay = pill_y + 3.5f * S;
        float aw = tab_w - 8.0f * S;
        float ah = pill_h - 7.0f * S;
        float ar = ah * 0.5f;

        drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                          ax, ay, aw, ah, ar,
                          0.5f * S, 9.0f * S, 36, 204, 255, 115.0f, true);
        fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                          ax, ay, aw, ah, ar,
                          RGBA8(64, 206, 255, 255), RGBA8(26, 174, 246, 255), true);
        strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                            ax + 0.5f * S, ay + 0.5f * S, aw - 1.0f * S, ah - 1.0f * S,
                            ar - 0.5f * S, 1.1f * S, RGBA8(168, 238, 255, 210), true);
    }

    /* 5. Etiquetas de las tres pestanas */
    static const char *const kTabLabels[VGC_V2_FILTER_COUNT] = { "Todos", "microSD", "USB" };
    float tab_text_base = pill_cy + 6.5f * S;
    for (int t = 0; t < VGC_V2_FILTER_COUNT; t++) {
        float tcx = pill_x + ((float)t + 0.5f) * tab_w;
        if (t == active_tab) {
            float tw = measureTextScaled(&g_font_badge_b, kTabLabels[t], S, 0.2f);
            drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                           tcx - tw * 0.5f, tab_text_base + 1.0f * S,
                           kTabLabels[t], RGBA8(0, 86, 148, 64), S, 0.2f, true);
            drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                           tcx - tw * 0.5f, tab_text_base,
                           kTabLabels[t], RGBA8(255, 255, 255, 255), S, 0.2f, true);
        } else {
            float tw = measureTextScaled(&g_font_badge, kTabLabels[t], S, 0.0f);
            uint32_t tab_col = (t == VGC_V2_FILTER_USB && !usb_connected)
                ? RGBA8(168, 178, 190, 210)
                : RGBA8(102, 114, 130, 255);
            drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                           tcx - tw * 0.5f, tab_text_base,
                           kTabLabels[t], tab_col, S, 0.0f, true);
        }
    }

    /* 6. Indicadores minimalistas de gatillos [L] y [R] flanqueando la pildora */
    {
        const float bw = 28.0f * S;
        const float bh = 24.0f * S;
        const float br = 6.0f * S;
        const float gap = 16.0f * S;
        const float by = pill_cy - bh * 0.5f;
        const float lx = pill_x - gap - bw;
        const float rx = pill_x + pill_w + gap;
        const uint32_t bg_t = RGBA8(248, 250, 253, 215);
        const uint32_t bg_b = RGBA8(238, 242, 248, 215);
        const uint32_t brd  = RGBA8(116, 128, 144, 225);
        const uint32_t fg   = RGBA8(82, 94, 110, 255);
        const float l_scale = 0.85f * S;
        const float l_base  = pill_cy + 5.5f * S;

        fillRoundedRectAA(buf, stride_px, buf_w, buf_h, lx, by, bw, bh, br, bg_t, bg_b, true);
        strokeRoundedRectAA(buf, stride_px, buf_w, buf_h, lx, by, bw, bh, br, 1.55f * S, brd, true);
        float lw = measureTextScaled(&g_font_badge_b, "L", l_scale, 0.0f);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                       lx + (bw - lw) * 0.5f, l_base, "L", fg, l_scale, 0.0f, true);

        fillRoundedRectAA(buf, stride_px, buf_w, buf_h, rx, by, bw, bh, br, bg_t, bg_b, true);
        strokeRoundedRectAA(buf, stride_px, buf_w, buf_h, rx, by, bw, bh, br, 1.55f * S, brd, true);
        float rw = measureTextScaled(&g_font_badge_b, "R", l_scale, 0.0f);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                       rx + (bw - rw) * 0.5f, l_base, "R", fg, l_scale, 0.0f, true);
    }

    /* 7. Contador de posicion del carrusel debajo de la pildora (ej. "14 / 80" o "0 / 0") */
    {
        int cur_num = (filtered_count > 0) ? (clampi(selected_idx, 0, filtered_count - 1) + 1) : 0;
        char cur_str[16];
        char tot_str[24];
        snprintf(cur_str, sizeof(cur_str), "%d", cur_num);
        snprintf(tot_str, sizeof(tot_str), " / %d", filtered_count);

        float cur_scale = 1.12f * S;
        float tot_scale = 0.85f * S;
        float w_cur = measureTextScaled(&g_font_btn, cur_str, cur_scale, 0.0f);
        float w_tot = measureTextScaled(&g_font_pill, tot_str, tot_scale, 0.0f);
        float x0 = cx - (w_cur + w_tot) * 0.5f;

        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_btn,
                       x0, counter_base_y, cur_str, RGBA8(44, 68, 92, 255), cur_scale, 0.0f, true);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_pill,
                       x0 + w_cur, counter_base_y, tot_str, RGBA8(118, 132, 148, 255), tot_scale, 0.0f, true);
    }
}

/* -------------------------------------------------------------------------- */
/* Calculo de posicion y angulo sobre el arco curvo horizontal                */
/* -------------------------------------------------------------------------- */
static void computeArcTransform(const VgcV2Renderer *r, float rel,
                                float *out_x, float *out_y, float *out_angle, float *out_scale) {
    const float S = r->scale;
    const float radius     = 1660.0f * S;
    const float angle_step = 0.1225f; /* ~7.02 grados -> ~203px pitch -> amplia separacion fiel a referencia */
    const float center_x   = (float)r->fb_w * 0.5f;
    const float center_y   = 274.0f * S;

    float theta = rel * angle_step;
    *out_x = center_x + radius * sinf(theta);
    *out_y = center_y + radius * (1.0f - cosf(theta));
    *out_angle = theta;

    /* Sutil prominencia en el cartucho central (1.02x vs 0.96x en laterales) */
    float abs_r = fabsf(rel);
    float focus = (abs_r < 1.0f) ? (0.5f + 0.5f * cosf(abs_r * (float)M_PI)) : 0.0f;
    *out_scale = (0.96f + 0.06f * focus) * S;
}

static float computeRelativeOffset(int index, float anim_pos, int count) {
    if (count <= 0) return 0.0f;
    if (count >= 7) {
        /* Carrusel circular continuo para bibliotecas de 7+ juegos */
        float d = (float)index - anim_pos;
        float half = (float)count * 0.5f;
        while (d >  half) d -= (float)count;
        while (d < -half) d += (float)count;
        return d;
    }
    return (float)index - anim_pos;
}

static inline float easeOutCubicRender(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

/* Curva ease-out con un asentamiento natural muy sutil (~1.8% overshoot suave) */
static inline float easeOutSettleRender(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float c1 = 0.42f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

int vgcV2CountVisibleCarts(const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    if (!cat || !ui) return 0;
    int count = clampi(ui->filtered_count, 0, cat->count);
    int vis_n = 0;
    for (int i = 0; i < count; i++) {
        int real_idx = ui->filtered_indices[i];
        if (real_idx < 0 || real_idx >= cat->count) continue;
        float rel = computeRelativeOffset(i, ui->anim_pos, count);
        if (fabsf(rel) <= 3.85f && vis_n < 16) {
            vis_n++;
        }
    }
    return vis_n;
}

/* -------------------------------------------------------------------------- */
/* Renderizado completo de un frame 60 FPS en RAM cacheable + blit lineal WC  */
/* -------------------------------------------------------------------------- */
/* Desenfoque suave + atenuacion de fondo y ventanas flotantes (glassmorphism)*/
/* -------------------------------------------------------------------------- */
static void applyBackdropBlurAndDim(VgcV2Renderer *r, uint32_t *bb, float alpha) {
    if (!r || !bb || alpha <= 0.005f) return;
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float a = clampf(alpha, 0.0f, 1.0f);

    if (r->blur_a && r->blur_b && r->blur_w > 2 && r->blur_h > 2) {
        const int bw = r->blur_w;
        const int bh = r->blur_h;

        /* 1. Submuestreo rapido 4x4 (promedio de 4 muestras por bloque) */
        for (int by = 0; by < bh; by++) {
            int sy0 = by * 4;
            int sy1 = (sy0 + 2 < H) ? (sy0 + 2) : (H - 1);
            const uint32_t *row0 = &bb[sy0 * W];
            const uint32_t *row1 = &bb[sy1 * W];
            uint32_t *dst = &r->blur_a[by * bw];
            for (int bx = 0; bx < bw; bx++) {
                int sx0 = bx * 4;
                int sx1 = (sx0 + 2 < W) ? (sx0 + 2) : (W - 1);
                uint32_t p0 = row0[sx0], p1 = row0[sx1], p2 = row1[sx0], p3 = row1[sx1];
                uint32_t sr = (p0 & 0xFFu) + (p1 & 0xFFu) + (p2 & 0xFFu) + (p3 & 0xFFu);
                uint32_t sg = ((p0 >> 8) & 0xFFu) + ((p1 >> 8) & 0xFFu) + ((p2 >> 8) & 0xFFu) + ((p3 >> 8) & 0xFFu);
                uint32_t sb = ((p0 >> 16) & 0xFFu) + ((p1 >> 16) & 0xFFu) + ((p2 >> 16) & 0xFFu) + ((p3 >> 16) & 0xFFu);
                dst[bx] = RGBA8(sr >> 2, sg >> 2, sb >> 2, 255);
            }
        }

        /* 2. Desenfoque separable 3-tap horizontal (1-2-1) */
        for (int by = 0; by < bh; by++) {
            const uint32_t *src = &r->blur_a[by * bw];
            uint32_t *dst = &r->blur_b[by * bw];
            for (int bx = 0; bx < bw; bx++) {
                uint32_t pl = src[(bx > 0) ? (bx - 1) : 0];
                uint32_t pc = src[bx];
                uint32_t pr = src[(bx + 1 < bw) ? (bx + 1) : (bw - 1)];
                uint32_t sr = (pl & 0xFFu) + ((pc & 0xFFu) << 1) + (pr & 0xFFu);
                uint32_t sg = ((pl >> 8) & 0xFFu) + (((pc >> 8) & 0xFFu) << 1) + ((pr >> 8) & 0xFFu);
                uint32_t sb = ((pl >> 16) & 0xFFu) + (((pc >> 16) & 0xFFu) << 1) + ((pr >> 16) & 0xFFu);
                dst[bx] = RGBA8(sr >> 2, sg >> 2, sb >> 2, 255);
            }
        }

        /* 3. Desenfoque separable 3-tap vertical (1-2-1) + atenuacion fria sutil */
        for (int by = 0; by < bh; by++) {
            const uint32_t *ru = &r->blur_b[(by > 0) ? ((by - 1) * bw) : 0];
            const uint32_t *rc = &r->blur_b[by * bw];
            const uint32_t *rd = &r->blur_b[(by + 1 < bh) ? ((by + 1) * bw) : ((bh - 1) * bw)];
            uint32_t *dst = &r->blur_a[by * bw];
            for (int bx = 0; bx < bw; bx++) {
                uint32_t pu = ru[bx], pc = rc[bx], pd = rd[bx];
                uint32_t sr = ((pu & 0xFFu) + ((pc & 0xFFu) << 1) + (pd & 0xFFu)) >> 2;
                uint32_t sg = (((pu >> 8) & 0xFFu) + (((pc >> 8) & 0xFFu) << 1) + ((pd >> 8) & 0xFFu)) >> 2;
                uint32_t sb = (((pu >> 16) & 0xFFu) + (((pc >> 16) & 0xFFu) << 1) + ((pd >> 16) & 0xFFu)) >> 2;
                /* Atenuar fondo ~30% hacia azul pizarra suave para realzar el cristal blanco */
                sr = (sr * 176u + 18u * 79u) >> 8;
                sg = (sg * 176u + 28u * 79u) >> 8;
                sb = (sb * 176u + 42u * 79u) >> 8;
                dst[bx] = RGBA8(sr, sg, sb, 255);
            }
        }

        /* 4. Componer fondo desenfocado + atenuado sobre bb proporcional a alpha */
        uint32_t blend_a = (uint32_t)(a * 235.0f + 0.5f);
        if (blend_a > 255u) blend_a = 255u;
        uint32_t ia = 255u - blend_a;
        for (int y = 0; y < H; y++) {
            int by = y >> 2;
            if (by >= bh) by = bh - 1;
            const uint32_t *brow = &r->blur_a[by * bw];
            uint32_t *drow = &bb[y * W];
            for (int x = 0; x < W; x++) {
                int bx = x >> 2;
                if (bx >= bw) bx = bw - 1;
                uint32_t sp = brow[bx];
                uint32_t dp = drow[x];
                uint32_t rb = (sp & 0x00FF00FFu) * blend_a + (dp & 0x00FF00FFu) * ia + 0x00800080u;
                rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
                uint32_t g = ((sp >> 8) & 0xFFu) * blend_a + ((dp >> 8) & 0xFFu) * ia + 128u;
                g = (g + (g >> 8)) >> 8;
                drow[x] = 0xFF000000u | rb | (g << 8);
            }
        }
    } else {
        uint8_t da = (uint8_t)(a * 96.0f + 0.5f);
        for (int i = 0; i < W * H; i++) {
            bb[i] = blendOver(bb[i], 18, 28, 42, da);
        }
    }
}

static void drawSparkleStarAA(uint32_t *buf, uint32_t stride_px, int W, int H,
                              float cx, float cy, float size, uint32_t color) {
    int ix0 = clampi((int)floorf(cx - size - 2.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(cy - size - 2.0f), 0, H - 1);
    int ix1 = clampi((int)ceilf(cx + size + 2.0f), 0, W - 1);
    int iy1 = clampi((int)ceilf(cy + size + 2.0f), 0, H - 1);
    uint8_t cr = (uint8_t)(color & 0xFFu);
    uint8_t cg = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)((color >> 16) & 0xFFu);
    float ca = (float)((color >> 24) & 0xFFu);
    if (ca <= 0.5f || size <= 1.0f) return;

    float inv_sz = 1.0f / size;
    for (int py = iy0; py <= iy1; py++) {
        float ay = fabsf((float)py + 0.5f - cy) * inv_sz;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float ax = fabsf((float)px + 0.5f - cx) * inv_sz;
            /* Estrella de 4 puntas afiladas (astroide suave) */
            float d = powf(ax, 0.55f) + powf(ay, 0.55f) - 1.0f;
            if (d < 0.25f) {
                float cov = clampf((0.18f - d) * 3.8f, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * ca + 0.5f);
                if (a > 0) row[px] = blendOver(row[px], cr, cg, cb, a);
            }
        }
    }
}

static void drawDownArrowFilledAA(uint32_t *buf, uint32_t stride_px, int W, int H,
                                  float cx, float top_y, float stem_w, float stem_h,
                                  float head_w, float head_h, uint32_t col_top, uint32_t col_bot) {
    float bot_y = top_y + stem_h + head_h;
    float total_h = (bot_y - top_y > 1.0f) ? (bot_y - top_y) : 1.0f;
    int ix0 = clampi((int)floorf(cx - head_w * 0.5f - 2.0f), 0, W - 1);
    int ix1 = clampi((int)ceilf(cx + head_w * 0.5f + 2.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(top_y - 2.0f), 0, H - 1);
    int iy1 = clampi((int)ceilf(bot_y + 2.0f), 0, H - 1);

    float r0 = (float)(col_top & 0xFFu), g0 = (float)((col_top >> 8) & 0xFFu),
          b0 = (float)((col_top >> 16) & 0xFFu), a0 = (float)((col_top >> 24) & 0xFFu);
    float r1 = (float)(col_bot & 0xFFu), g1 = (float)((col_bot >> 8) & 0xFFu),
          b1 = (float)((col_bot >> 16) & 0xFFu), a1 = (float)((col_bot >> 24) & 0xFFu);

    float head_y0 = top_y + stem_h;
    for (int py = iy0; py <= iy1; py++) {
        float y = (float)py + 0.5f;
        if (y < top_y - 1.0f || y > bot_y + 1.0f) continue;
        float t = clampf((y - top_y) / total_h, 0.0f, 1.0f);
        uint8_t cr = (uint8_t)(r0 + (r1 - r0) * t + 0.5f);
        uint8_t cg = (uint8_t)(g0 + (g1 - g0) * t + 0.5f);
        uint8_t cb = (uint8_t)(b0 + (b1 - b0) * t + 0.5f);
        float ba = a0 + (a1 - a0) * t;

        float half_w = 0.0f;
        float y_cov = 1.0f;
        if (y < head_y0) {
            half_w = stem_w * 0.5f;
            y_cov = clampf(y - top_y + 0.5f, 0.0f, 1.0f);
        } else {
            float ht = clampf((y - head_y0) / (head_h > 1.0f ? head_h : 1.0f), 0.0f, 1.0f);
            half_w = (head_w * 0.5f) * (1.0f - ht);
            y_cov = clampf(bot_y - y + 0.5f, 0.0f, 1.0f);
        }
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = fabsf((float)px + 0.5f - cx);
            float x_cov = clampf(half_w - dx + 0.65f, 0.0f, 1.0f);
            float cov = x_cov * y_cov;
            if (cov > 0.01f) {
                uint8_t a = (uint8_t)(cov * ba + 0.5f);
                if (a > 0) row[px] = blendOver(row[px], cr, cg, cb, a);
            }
        }
    }
}

/* Dibuja arco orbital eliptico azul neon (front_half=false detras del cartucho, true delante) */
static void drawOrbitalHaloHalf(uint32_t *buf, uint32_t stride_px, int W, int H,
                                float cx, float cy, float rx, float ry, float thickness,
                                float spin_ang, float alpha, bool front_half) {
    if (alpha <= 0.01f) return;
    int ix0 = clampi((int)floorf(cx - rx - thickness - 4.0f), 0, W - 1);
    int ix1 = clampi((int)ceilf(cx + rx + thickness + 4.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(cy - ry - thickness - 4.0f), 0, H - 1);
    int iy1 = clampi((int)ceilf(cy + ry + thickness + 4.0f), 0, H - 1);

    float inv_rx = 1.0f / (rx > 1.0f ? rx : 1.0f);
    float inv_ry = 1.0f / (ry > 1.0f ? ry : 1.0f);
    float half_t = thickness * 0.5f;

    for (int py = iy0; py <= iy1; py++) {
        float dy = (float)py + 0.5f - cy;
        if (front_half ? (dy < -1.0f) : (dy > 1.0f)) continue;
        float ny = dy * inv_ry;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = (float)px + 0.5f - cx;
            float nx = dx * inv_rx;
            float r = sqrtf(nx * nx + ny * ny);
            if (r < 0.2f) continue;
            /* Distancia aproximada en pixeles a la elipse unitaria */
            float gx = nx * inv_rx;
            float gy = ny * inv_ry;
            float grad = sqrtf(gx * gx + gy * gy);
            float dist_px = fabsf(r - 1.0f) / (grad > 1e-4f ? grad : 1e-4f);
            float d = dist_px - half_t;
            if (d < 2.2f) {
                float ang = atan2f(ny, nx);
                /* Onda giratoria de intensidad azul neon a lo largo del halo */
                float phase = ang - spin_ang;
                float wave = 0.55f + 0.45f * sinf(phase * 2.0f);
                /* Abertura sutil en los extremos para simular dos arcos de movimiento */
                float gap = smoothstepf(0.18f, 0.55f, fabsf(sinf(phase + 0.4f)));
                float core = clampf(0.55f - d, 0.0f, 1.0f);
                float glow = clampf(1.0f - fabsf(dist_px) / (half_t + 2.8f), 0.0f, 1.0f) * 0.45f;
                float cov = clampf((core + glow) * (0.45f + 0.55f * gap) * alpha, 0.0f, 1.0f);
                if (cov > 0.01f) {
                    uint8_t cr = (uint8_t)(28.0f + 92.0f * wave);
                    uint8_t cg = (uint8_t)(200.0f + 46.0f * wave);
                    uint8_t cb = 255;
                    uint8_t a  = (uint8_t)(cov * (front_half ? 235.0f : 155.0f));
                    row[px] = blendOver(row[px], cr, cg, cb, a);
                }
            }
        }
    }
}

static void drawNeonSpinnerAA(uint32_t *buf, uint32_t stride_px, int W, int H,
                              float cx, float cy, float radius, float thickness,
                              float spin_rad, float alpha) {
    if (alpha <= 0.01f) return;
    float half_t = thickness * 0.5f;
    int ix0 = clampi((int)floorf(cx - radius - half_t - 4.0f), 0, W - 1);
    int ix1 = clampi((int)ceilf(cx + radius + half_t + 4.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(cy - radius - half_t - 4.0f), 0, H - 1);
    int iy1 = clampi((int)ceilf(cy + radius + half_t + 4.0f), 0, H - 1);
    const float two_pi = (float)(2.0 * M_PI);
    const float arc_len = 4.55f; /* ~260 grados */

    for (int py = iy0; py <= iy1; py++) {
        float dy = (float)py + 0.5f - cy;
        uint32_t *row = &buf[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = (float)px + 0.5f - cx;
            float dist = sqrtf(dx * dx + dy * dy);
            float d = fabsf(dist - radius) - half_t;
            if (d < 2.5f) {
                float ring_cov = clampf(0.55f - d, 0.0f, 1.0f);
                /* Pista sutil gris-azulada de fondo */
                if (ring_cov > 0.01f) {
                    uint8_t ta = (uint8_t)(ring_cov * 46.0f * alpha + 0.5f);
                    if (ta > 0) row[px] = blendOver(row[px], 150, 184, 210, ta);
                }
                /* Arco giratorio azul neon con degradado suave hacia la punta */
                float ang = atan2f(dy, dx);
                float rel = fmodf(ang - spin_rad, two_pi);
                if (rel < 0.0f) rel += two_pi;
                if (rel <= arc_len) {
                    float t = rel / arc_len; /* 0 = cola, 1 = cabeza brillante */
                    float cap_fade = smoothstepf(0.0f, 0.08f, t) * smoothstepf(1.0f, 0.94f, t);
                    float glow = clampf(1.0f - fabsf(dist - radius) / (half_t + 2.5f), 0.0f, 1.0f) * 0.35f * t;
                    float cov = clampf((ring_cov * (0.28f + 0.72f * t) * (0.35f + 0.65f * cap_fade) + glow) * alpha, 0.0f, 1.0f);
                    if (cov > 0.01f) {
                        uint8_t cr = (uint8_t)(16.0f + 56.0f * t);
                        uint8_t cg = (uint8_t)(176.0f + 68.0f * t);
                        uint8_t cb = 255;
                        uint8_t a  = (uint8_t)(cov * 250.0f);
                        row[px] = blendOver(row[px], cr, cg, cb, a);
                    }
                }
            }
        }
    }
}

static void drawMountingModal(VgcV2Renderer *r, uint32_t *bb, uint32_t stride_px,
                              const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->mount_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f) return;

    const float t = ui->mount_modal_time;
    const float slide_y = (1.0f - a) * 14.0f * S;
    const float cw = 368.0f * S;
    const float ch = 456.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + slide_y;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 24.0f * S;

    /* Sombra suave + halo perimetral glassmorphism blanco/cian */
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 10.0f * S, cw, ch, rad,
                      0.0f, 26.0f * S, 16, 36, 58, a * 88.0f, false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S, 180, 232, 255, a * 75.0f, false);

    /* Tarjeta modal translucida blanca (glassmorphism) */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      RGBA8(255, 255, 255, (uint8_t)(a * 234.0f)),
                      RGBA8(236, 246, 255, (uint8_t)(a * 226.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        RGBA8(255, 255, 255, (uint8_t)(a * 245.0f)), false);

    /* --- Ilustracion superior: cartucho descendiendo hacia ranura brillante --- */
    float slot_cx = cx;
    float slot_cy = y0 + 190.0f * S;
    float slot_bw = 152.0f * S;
    float slot_bh = 36.0f * S;
    float pulse = 0.82f + 0.18f * sinf(t * 4.2f);

    /* Resplandor azul neon bajo y sobre la ranura */
    drawPillOuterGlow(bb, stride_px, W, H,
                      slot_cx - 62.0f * S, slot_cy - 10.0f * S, 124.0f * S, 20.0f * S, 10.0f * S,
                      0.0f, 20.0f * S, 36, 218, 255, a * 125.0f * pulse, false);

    /* Bisel exterior minimalista de la ranura */
    fillRoundedRectAA(bb, stride_px, W, H,
                      slot_cx - slot_bw * 0.5f, slot_cy - slot_bh * 0.5f, slot_bw, slot_bh, 11.0f * S,
                      RGBA8(246, 251, 255, (uint8_t)(a * 242.0f)),
                      RGBA8(224, 236, 248, (uint8_t)(a * 242.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H,
                        slot_cx - slot_bw * 0.5f, slot_cy - slot_bh * 0.5f, slot_bw, slot_bh, 11.0f * S,
                        1.4f * S, RGBA8(168, 194, 218, (uint8_t)(a * 225.0f)), false);

    /* Cavidad oscura retroiluminada de la ranura */
    float cav_w = 114.0f * S;
    float cav_h = 15.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H,
                      slot_cx - cav_w * 0.5f, slot_cy - cav_h * 0.5f, cav_w, cav_h, 5.0f * S,
                      RGBA8(32, 68, 98, (uint8_t)(a * 238.0f)),
                      RGBA8(56, 152, 210, (uint8_t)(a * 238.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H,
                        slot_cx - cav_w * 0.5f, slot_cy - cav_h * 0.5f, cav_w, cav_h, 5.0f * S,
                        1.4f * S, RGBA8(72, 228, 255, (uint8_t)(a * 225.0f * pulse)), false);

    /* Flecha animada azul neon descendiendo hacia la ranura */
    float arrow_bob = sinf(t * 4.5f) * 3.5f * S;
    drawDownArrowFilledAA(bb, stride_px, W, H,
                          cx, y0 + 150.0f * S + arrow_bob,
                          15.0f * S, 18.0f * S, 34.0f * S, 18.0f * S,
                          RGBA8(110, 238, 255, (uint8_t)(a * 215.0f)),
                          RGBA8(16, 184, 248, (uint8_t)(a * 245.0f)));

    /* Mitad trasera del halo giratorio azul neon */
    float cart_bob = sinf(t * 2.8f) * 4.0f * S;
    float cart_cy  = y0 + 102.0f * S + cart_bob;
    float spin_ang = t * 2.9f;
    drawOrbitalHaloHalf(bb, stride_px, W, H, cx, cart_cy + 4.0f * S, 76.0f * S, 24.0f * S,
                        4.2f * S, spin_ang, a, false);

    /* Cartucho de Switch estilizado (usa el sprite real del juego seleccionado) */
    const uint32_t *cspr = NULL;
    if (cat && ui->mount_modal_game_idx >= 0 && ui->mount_modal_game_idx < cat->count) {
        cspr = cat->games[ui->mount_modal_game_idx].cart_sprite;
    }
    if (cspr && a > 0.15f) {
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cx, cart_cy, -0.025f, 0.45f, false, H, a);
    } else {
        /* Respaldo minimalista si no hubiera sprite */
        float kw = 82.0f * S, kh = 118.0f * S;
        fillRoundedRectAA(bb, stride_px, W, H, cx - kw * 0.5f, cart_cy - kh * 0.5f, kw, kh, 9.0f * S,
                          RGBA8(56, 64, 76, (uint8_t)(a * 245.0f)),
                          RGBA8(32, 38, 46, (uint8_t)(a * 245.0f)), false);
        fillRoundedRectAA(bb, stride_px, W, H, cx - kw * 0.40f, cart_cy - kh * 0.40f, kw * 0.80f, kh * 0.24f, 4.0f * S,
                          RGBA8(228, 36, 48, (uint8_t)(a * 245.0f)),
                          RGBA8(204, 24, 36, (uint8_t)(a * 245.0f)), false);
    }

    /* Mitad delantera del halo giratorio azul neon envolviendo el cartucho */
    drawOrbitalHaloHalf(bb, stride_px, W, H, cx, cart_cy + 4.0f * S, 76.0f * S, 24.0f * S,
                        4.5f * S, spin_ang, a, true);

    /* Destellos estelares azul cian alrededor del cartucho */
    float sp1 = 0.55f + 0.45f * sinf(t * 3.8f);
    float sp2 = 0.55f + 0.45f * sinf(t * 3.8f + 2.1f);
    float sp3 = 0.55f + 0.45f * sinf(t * 3.8f + 4.2f);
    drawSparkleStarAA(bb, stride_px, W, H, cx - 64.0f * S, cart_cy - 34.0f * S, 10.5f * S,
                      RGBA8(72, 224, 255, (uint8_t)(a * 225.0f * sp1)));
    drawSparkleStarAA(bb, stride_px, W, H, cx + 68.0f * S, cart_cy + 24.0f * S, 8.5f * S,
                      RGBA8(96, 232, 255, (uint8_t)(a * 210.0f * sp2)));
    drawSparkleStarAA(bb, stride_px, W, H, cx - 58.0f * S, cart_cy + 36.0f * S, 6.5f * S,
                      RGBA8(120, 236, 255, (uint8_t)(a * 195.0f * sp3)));

    /* --- Texto destacado central: "Montando..." + nombre del juego --- */
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_title,
                          cx, y0 + 264.0f * S, "Montando...", cw - 44.0f * S,
                          RGBA8(26, 42, 60, (uint8_t)(a * 255.0f)), 1.04f * S, false);
    const char *gtitle = (ui->mount_modal_title[0]) ? ui->mount_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 296.0f * S, gtitle, cw - 48.0f * S,
                          RGBA8(72, 92, 114, (uint8_t)(a * 255.0f)), 0.94f * S, false);

    /* --- Spinner circular azul neon --- */
    drawNeonSpinnerAA(bb, stride_px, W, H, cx, y0 + 340.0f * S, 17.0f * S, 4.0f * S, t * 4.8f, a);

    /* --- Barra de progreso delgada y fluida --- */
    float bar_w = 228.0f * S;
    float bar_h = 8.0f * S;
    float bar_x = cx - bar_w * 0.5f;
    float bar_y = y0 + 382.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f,
                      RGBA8(198, 214, 230, (uint8_t)(a * 220.0f)),
                      RGBA8(212, 224, 238, (uint8_t)(a * 220.0f)), false);

    float prog = clampf(ui->mount_modal_progress, 0.10f, 1.0f);
    float fill_w = bar_w * prog;
    if (fill_w < bar_h) fill_w = bar_h;
    fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, fill_w, bar_h, bar_h * 0.5f,
                      RGBA8(20, 214, 255, (uint8_t)(a * 250.0f)),
                      RGBA8(14, 158, 238, (uint8_t)(a * 250.0f)), false);
    /* Brillo fluido deslizandose por la barra de progreso */
    float sh_w = 46.0f * S;
    float sh_t = fmodf(t * 0.95f, 1.0f);
    float sh_x = bar_x + sh_t * (fill_w - sh_w);
    if (fill_w > sh_w + 4.0f * S) {
        fillRoundedRectAA(bb, stride_px, W, H, sh_x, bar_y, sh_w, bar_h, bar_h * 0.5f,
                          RGBA8(180, 248, 255, (uint8_t)(a * 165.0f)),
                          RGBA8(110, 236, 255, (uint8_t)(a * 135.0f)), false);
    }

    /* --- Texto complementario inferior simple --- */
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 420.0f * S, "Por favor, espera...", cw - 48.0f * S,
                          RGBA8(96, 114, 136, (uint8_t)(a * 245.0f)), 0.86f * S, false);
}

static void drawModalStorageBadge(uint32_t *bb, uint32_t stride_px, int W, int H,
                                  float cx, float cy, float bw, float bh,
                                  bool is_usb, float alpha) {
    if (alpha <= 0.01f) return;
    float bx = cx - bw * 0.5f;
    float by = cy - bh * 0.5f;
    float rad = bw * 0.19f;

    /* Resplandor azul neon exterior */
    drawPillOuterGlow(bb, stride_px, W, H, bx, by, bw, bh, rad,
                      0.0f, bw * 0.24f, 24, 210, 255, alpha * 165.0f, false);

    /* Relleno degradado azul neon vibrante identico a los badges de cartucho */
    fillRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, rad,
                      RGBA8(32, 198, 255, (uint8_t)(alpha * 255.0f)),
                      RGBA8(0, 128, 240, (uint8_t)(alpha * 255.0f)), false);

    /* Borde luminoso blanco/cian */
    strokeRoundedRectAA(bb, stride_px, W, H, bx + 1.5f, by + 1.5f, bw - 3.0f, bh - 3.0f, rad - 1.5f,
                        2.6f, RGBA8(215, 250, 255, (uint8_t)(alpha * 250.0f)), false);

    /* Icono blanco interior escalado proporcionalmente */
    float sc = bw / 46.0f;
    uint32_t white = RGBA8(255, 255, 255, (uint8_t)(alpha * 255.0f));
    if (is_usb) {
        fillCircleAA(bb, stride_px, W, H, cx, cy + 11.0f * sc, 3.6f * sc, white, false);
        drawLineCapsuleAA(bb, stride_px, W, H, cx, cy + 9.0f * sc, cx, cy - 10.5f * sc, 1.4f * sc, white, false);
        fillTriangleAA(bb, stride_px, W, H,
                       cx, cy - 15.5f * sc,
                       cx - 4.4f * sc, cy - 8.8f * sc,
                       cx + 4.4f * sc, cy - 8.8f * sc,
                       white, false);
        drawLineCapsuleAA(bb, stride_px, W, H, cx, cy + 4.5f * sc, cx - 7.5f * sc, cy - 0.5f * sc, 1.25f * sc, white, false);
        drawLineCapsuleAA(bb, stride_px, W, H, cx - 7.5f * sc, cy - 0.5f * sc, cx - 7.5f * sc, cy - 5.2f * sc, 1.25f * sc, white, false);
        fillCircleAA(bb, stride_px, W, H, cx - 7.5f * sc, cy - 6.0f * sc, 2.5f * sc, white, false);
        drawLineCapsuleAA(bb, stride_px, W, H, cx, cy + 2.0f * sc, cx + 7.5f * sc, cy - 3.0f * sc, 1.25f * sc, white, false);
        drawLineCapsuleAA(bb, stride_px, W, H, cx + 7.5f * sc, cy - 3.0f * sc, cx + 7.5f * sc, cy - 7.2f * sc, 1.25f * sc, white, false);
        fillRoundedRectAA(bb, stride_px, W, H, cx + 5.1f * sc, cy - 10.4f * sc, 4.8f * sc, 4.8f * sc, 0.9f * sc, white, white, false);
    } else {
        float w = 21.0f * sc, h = 27.0f * sc;
        float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f;
        int ix0 = clampi((int)floorf(x0 - 1.5f), 0, W - 1);
        int iy0 = clampi((int)floorf(y0 - 1.5f), 0, H - 1);
        int ix1 = clampi((int)ceilf(x0 + w + 1.5f), 0, W - 1);
        int iy1 = clampi((int)ceilf(y0 + h + 1.5f), 0, H - 1);
        float inv_sc = 1.0f / sc;
        for (int py = iy0; py <= iy1; py++) {
            float ly = (((float)py + 0.5f) - y0) * inv_sc;
            uint32_t *row = &bb[py * stride_px];
            for (int px = ix0; px <= ix1; px++) {
                float lx = (((float)px + 0.5f) - x0) * inv_sc;
                float d_box = sdfRoundedBox(lx, ly, 10.5f, 13.5f, 10.5f, 13.5f, 2.2f);
                float d_bevel = ((lx - 15.0f) + (6.0f - ly)) * 0.7071f - 1.6f;
                float d = (d_box > d_bevel) ? d_box : d_bevel;
                float d_notch = -sdfRoundedBox(lx, ly, 22.0f, 13.5f, 3.6f, 2.5f, 0.8f);
                if (d_notch > d) d = d_notch;
                if (ly >= 2.2f && ly <= 8.5f) {
                    for (int s = 0; s < 4; s++) {
                        float sx = 4.2f + s * 3.5f;
                        float ds = -sdfRoundedBox(lx, ly, sx, 5.3f, 0.85f, 2.9f, 0.4f);
                        if (ds > d) d = ds;
                    }
                }
                float d_px = d * sc;
                if (d_px < 0.75f) {
                    float cov = clampf(0.5f - d_px, 0.0f, 1.0f);
                    uint8_t a = (uint8_t)(cov * alpha * 255.0f);
                    if (a > 0) row[px] = blendOver(row[px], 255, 255, 255, a);
                }
            }
        }
    }
}

/* Flecha curva luminosa en azul cian desde el icono izquierdo hacia el derecho */
static void drawCurvedTransferArrow(uint32_t *bb, uint32_t stride_px, int W, int H,
                                    float x_start, float x_end, float y_base, float arch_h,
                                    float t, float S, float alpha) {
    if (alpha <= 0.01f) return;
    const int segs = 22;
    float prev_x = x_start;
    float prev_y = y_base;
    float wave_pos = fmodf(t * 0.85f, 1.25f) - 0.12f;

    for (int i = 1; i <= segs; i++) {
        float u = (float)i / (float)segs;
        float x = x_start + (x_end - x_start) * u;
        float y = y_base - sinf(u * (float)M_PI) * arch_h;
        float glow_boost = clampf(1.0f - fabsf(u - wave_pos) * 3.6f, 0.0f, 1.0f);
        float thickness = (3.4f + 2.0f * u) * S;

        /* Halo difuso cian */
        drawLineCapsuleAA(bb, stride_px, W, H, prev_x, prev_y, x, y, thickness + 3.4f * S,
                          RGBA8(56, 224, 255, (uint8_t)(alpha * (52.0f + 56.0f * glow_boost))), false);
        /* Nucleo luminoso degradado */
        uint8_t cr = (uint8_t)(74.0f + 110.0f * glow_boost);
        uint8_t cg = (uint8_t)(216.0f + 34.0f * glow_boost);
        uint8_t cb = 255;
        uint8_t ca = (uint8_t)(alpha * (140.0f + 95.0f * u));
        drawLineCapsuleAA(bb, stride_px, W, H, prev_x, prev_y, x, y, thickness, RGBA8(cr, cg, cb, ca), false);
        prev_x = x;
        prev_y = y;
    }

    /* Punta triangular luminosa apuntando a la derecha */
    float tip_x = x_end + 14.0f * S;
    float tip_y = y_base + 1.5f * S;
    float bx = x_end - 8.0f * S;
    fillTriangleAA(bb, stride_px, W, H,
                   tip_x, tip_y,
                   bx, y_base - 14.0f * S,
                   bx + 2.0f * S, y_base + 12.5f * S,
                   RGBA8(72, 226, 255, (uint8_t)(alpha * 235.0f)), false);
}

/* Anillo circular de porcentaje real (ej. "62%") */
static void drawProgressRingWithPercent(uint32_t *bb, uint32_t stride_px, int W, int H,
                                        float cx, float cy, float radius, float thickness,
                                        float prog, float S, float alpha) {
    if (alpha <= 0.01f) return;
    prog = clampf(prog, 0.0f, 1.0f);
    float half_t = thickness * 0.5f;
    int ix0 = clampi((int)floorf(cx - radius - half_t - 3.0f), 0, W - 1);
    int ix1 = clampi((int)ceilf(cx + radius + half_t + 3.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(cy - radius - half_t - 3.0f), 0, H - 1);
    int iy1 = clampi((int)ceilf(cy + radius + half_t + 3.0f), 0, H - 1);
    const float two_pi = (float)(2.0 * M_PI);
    const float start_ang = -(float)(M_PI * 0.5);
    const float fill_ang = prog * two_pi;

    for (int py = iy0; py <= iy1; py++) {
        float dy = (float)py + 0.5f - cy;
        uint32_t *row = &bb[py * stride_px];
        for (int px = ix0; px <= ix1; px++) {
            float dx = (float)px + 0.5f - cx;
            float dist = sqrtf(dx * dx + dy * dy);
            float d = fabsf(dist - radius) - half_t;
            if (d < 1.5f) {
                float cov = clampf(0.55f - d, 0.0f, 1.0f);
                if (cov > 0.01f) {
                    /* Pista gris suave */
                    uint8_t ta = (uint8_t)(cov * 115.0f * alpha + 0.5f);
                    if (ta > 0) row[px] = blendOver(row[px], 190, 206, 222, ta);

                    /* Arco activo azul neon */
                    if (prog > 0.002f) {
                        float ang = atan2f(dy, dx);
                        float rel = fmodf(ang - start_ang, two_pi);
                        if (rel < 0.0f) rel += two_pi;
                        if (rel <= fill_ang) {
                            uint8_t fa = (uint8_t)(cov * 245.0f * alpha + 0.5f);
                            if (fa > 0) row[px] = blendOver(row[px], 18, 178, 246, fa);
                        }
                    }
                }
            }
        }
    }

    char pct_txt[16];
    int pct = clampi((int)(prog * 100.0f + 0.5f), 0, 100);
    snprintf(pct_txt, sizeof(pct_txt), "%d%%", pct);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, cy + 5.5f * S, pct_txt, radius * 1.85f,
                          RGBA8(36, 62, 86, (uint8_t)(alpha * 255.0f)), 0.78f * S, false);
}

static void drawMoveConfirmModal(VgcV2Renderer *r, uint32_t *bb, uint32_t stride_px,
                                 const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->confirm_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f) return;

    const float t = ui->confirm_modal_time;
    const float slide_y = (1.0f - a) * 14.0f * S;
    const float cw = 528.0f * S;
    const float ch = 368.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + slide_y;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 24.0f * S;

    /* Sombra difusa + halo glassmorphism */
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 10.0f * S, cw, ch, rad,
                      0.0f, 26.0f * S, 16, 36, 58, a * 92.0f, false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S, 180, 232, 255, a * 76.0f, false);

    /* Tarjeta modal blanca translucida con bordes redondeados */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      RGBA8(255, 255, 255, (uint8_t)(a * 238.0f)),
                      RGBA8(236, 246, 255, (uint8_t)(a * 230.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        RGBA8(255, 255, 255, (uint8_t)(a * 248.0f)), false);

    /* --- Ilustracion superior visual minimalista --- */
    bool left_is_usb  = !ui->confirm_sd_to_usb;
    bool right_is_usb =  ui->confirm_sd_to_usb;
    float icon_y  = y0 + 112.0f * S;
    float icon_dx = 148.0f * S;
    float icon_w  = 70.0f * S;
    float icon_h  = 76.0f * S;

    drawModalStorageBadge(bb, stride_px, W, H, cx - icon_dx, icon_y, icon_w, icon_h, left_is_usb, a);
    drawModalStorageBadge(bb, stride_px, W, H, cx + icon_dx, icon_y, icon_w, icon_h, right_is_usb, a);

    /* Flecha curva brillante en azul cian con particulas de movimiento */
    drawCurvedTransferArrow(bb, stride_px, W, H,
                            cx - 98.0f * S, cx + 82.0f * S,
                            icon_y - 14.0f * S, 32.0f * S, t, S, a);

    /* Miniatura real del cartucho seleccionado deslizandose suavemente sobre la flecha */
    float glide_phase = fmodf(t * 0.55f, 1.0f);
    float glide_ease  = glide_phase * glide_phase * (3.0f - 2.0f * glide_phase);
    float cart_x   = cx + (glide_ease * 2.0f - 1.0f) * 20.0f * S;
    float cart_y   = y0 + 78.0f * S - sinf(glide_ease * (float)M_PI) * 6.0f * S;
    float cart_ang = -0.05f + glide_ease * 0.10f;

    const uint32_t *cspr = NULL;
    if (cat && ui->confirm_modal_game_idx >= 0 && ui->confirm_modal_game_idx < cat->count) {
        cspr = cat->games[ui->confirm_modal_game_idx].cart_sprite;
    }
    if (cspr && a > 0.15f) {
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cart_x, cart_y, cart_ang, 0.36f * S, true, H, a);
    }

    float sp1 = 0.55f + 0.45f * sinf(t * 3.8f);
    float sp2 = 0.55f + 0.45f * sinf(t * 3.8f + 2.2f);
    drawSparkleStarAA(bb, stride_px, W, H, cx - 64.0f * S, y0 + 60.0f * S, 8.0f * S,
                      RGBA8(72, 224, 255, (uint8_t)(a * 220.0f * sp1)));
    drawSparkleStarAA(bb, stride_px, W, H, cx + 66.0f * S, y0 + 56.0f * S, 7.0f * S,
                      RGBA8(96, 232, 255, (uint8_t)(a * 205.0f * sp2)));

    /* Pequena etiqueta "USB → microSD" o "microSD → USB" centrada */
    const char *dir_txt = ui->confirm_sd_to_usb
        ? "microSD \xE2\x86\x92 USB"
        : "USB \xE2\x86\x92 microSD";
    float dir_tw = measureTextScaled(&g_font_badge_b, dir_txt, 0.86f * S, 0.0f);
    float dp_w = dir_tw + 26.0f * S;
    float dp_h = 26.0f * S;
    float dp_x = cx - dp_w * 0.5f;
    float dp_y = y0 + 132.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f,
                      RGBA8(246, 250, 255, (uint8_t)(a * 242.0f)),
                      RGBA8(232, 240, 250, (uint8_t)(a * 242.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f, 1.1f * S,
                        RGBA8(198, 212, 228, (uint8_t)(a * 215.0f)), false);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, dp_y + dp_h * 0.70f, dir_txt, dp_w - 14.0f * S,
                          RGBA8(54, 72, 92, (uint8_t)(a * 255.0f)), 0.86f * S, false);

    /* --- Textos centrados y limpios --- */
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_title,
                          cx, y0 + 204.0f * S, "\xC2\xBFMover juego?", cw - 44.0f * S,
                          RGBA8(26, 42, 60, (uint8_t)(a * 255.0f)), 1.04f * S, false);

    const char *gtitle = (ui->confirm_modal_title[0]) ? ui->confirm_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 236.0f * S, gtitle, cw - 48.0f * S,
                          RGBA8(22, 108, 184, (uint8_t)(a * 255.0f)), 1.05f * S, false);

    const char *desc_txt = ui->confirm_sd_to_usb
        ? "Se mover\xC3\xA1 de la tarjeta microSD al USB."
        : "Se mover\xC3\xA1 del USB a la tarjeta microSD.";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 266.0f * S, desc_txt, cw - 48.0f * S,
                          RGBA8(76, 94, 114, (uint8_t)(a * 245.0f)), 0.90f * S, false);

    /* --- Botones de accion inferiores en paralelo: [A] Confirmar | [B] Cancelar --- */
    float bw  = 212.0f * S;
    float bh  = 46.0f * S;
    float gap = 20.0f * S;
    float by  = y0 + ch - 66.0f * S;
    float bx_ok = cx - gap * 0.5f - bw;
    float bx_no = cx + gap * 0.5f;

    /* Boton izquierdo: [A] Confirmar (solido azul cian + texto blanco) */
    drawPillOuterGlow(bb, stride_px, W, H, bx_ok, by + 2.0f * S, bw, bh, bh * 0.5f,
                      0.0f, 12.0f * S, 24, 202, 255, a * 125.0f, false);
    fillRoundedRectAA(bb, stride_px, W, H, bx_ok, by, bw, bh, bh * 0.5f,
                      RGBA8(32, 206, 255, (uint8_t)(a * 252.0f)),
                      RGBA8(10, 154, 244, (uint8_t)(a * 252.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, bx_ok + 0.8f * S, by + 0.8f * S, bw - 1.6f * S, bh - 1.6f * S,
                        bh * 0.5f - 0.8f * S, 1.5f * S, RGBA8(186, 246, 255, (uint8_t)(a * 240.0f)), false);
    {
        uint32_t wcol = RGBA8(255, 255, 255, (uint8_t)(a * 255.0f));
        float ac_x = bx_ok + 50.0f * S;
        float ac_y = by + bh * 0.5f;
        drawCircleOutlineAA(bb, stride_px, W, H, ac_x, ac_y, 12.0f * S, 1.7f * S, wcol);
        float gw = measureTextScaled(&g_font_btn, "A", 0.84f * S, 0.0f);
        drawTextBuffer(bb, stride_px, W, H, &g_font_btn,
                       ac_x - gw * 0.5f, ac_y + 5.6f * S, "A", wcol, 0.84f * S, 0.0f, false);
        drawTextBuffer(bb, stride_px, W, H, &g_font_badge_b,
                       ac_x + 21.0f * S, ac_y + 6.8f * S, "Confirmar", wcol, 1.04f * S, 0.2f, false);
    }

    /* Boton derecho: [B] Cancelar (blanco/gris claro translucido + texto oscuro) */
    drawPillOuterGlow(bb, stride_px, W, H, bx_no, by + 3.0f * S, bw, bh, bh * 0.5f,
                      0.0f, 10.0f * S, 96, 114, 134, a * 58.0f, false);
    fillRoundedRectAA(bb, stride_px, W, H, bx_no, by, bw, bh, bh * 0.5f,
                      RGBA8(255, 255, 255, (uint8_t)(a * 246.0f)),
                      RGBA8(240, 245, 252, (uint8_t)(a * 246.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, bx_no, by, bw, bh, bh * 0.5f, 1.3f * S,
                        RGBA8(204, 214, 228, (uint8_t)(a * 235.0f)), false);
    {
        uint32_t dcol = RGBA8(52, 64, 80, (uint8_t)(a * 255.0f));
        float bc_x = bx_no + 54.0f * S;
        float bc_y = by + bh * 0.5f;
        drawCircleOutlineAA(bb, stride_px, W, H, bc_x, bc_y, 12.0f * S, 1.7f * S, dcol);
        float gw = measureTextScaled(&g_font_btn, "B", 0.84f * S, 0.0f);
        drawTextBuffer(bb, stride_px, W, H, &g_font_btn,
                       bc_x - gw * 0.5f, bc_y + 5.6f * S, "B", dcol, 0.84f * S, 0.0f, false);
        drawTextBuffer(bb, stride_px, W, H, &g_font_ui,
                       bc_x + 21.0f * S, bc_y + 6.8f * S, "Cancelar", dcol, 1.04f * S, 0.0f, false);
    }
}

static void drawTransferModal(VgcV2Renderer *r, uint32_t *bb, uint32_t stride_px,
                              const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->transfer_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f) return;

    const float t = ui->transfer_modal_time;
    const float slide_y = (1.0f - a) * 14.0f * S;
    const float cw = 376.0f * S;
    const float ch = 486.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + slide_y;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 24.0f * S;

    /* Sombra difusa + halo glassmorphism blanco/cian */
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 10.0f * S, cw, ch, rad,
                      0.0f, 26.0f * S, 16, 36, 58, a * 92.0f, false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S, 180, 232, 255, a * 78.0f, false);

    /* Ventana modal blanca translucida con bordes redondeados */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      RGBA8(255, 255, 255, (uint8_t)(a * 238.0f)),
                      RGBA8(236, 246, 255, (uint8_t)(a * 230.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        RGBA8(255, 255, 255, (uint8_t)(a * 248.0f)), false);

    /* --- Ilustracion superior dinamica --- */
    /* Si microSD -> USB: izquierda=microSD, derecha=USB; si USB -> microSD: izquierda=USB, derecha=microSD */
    bool left_is_usb  = !ui->transfer_sd_to_usb;
    bool right_is_usb =  ui->transfer_sd_to_usb;
    float icon_y = y0 + 148.0f * S;
    float icon_dx = 122.0f * S;
    float icon_w  = 64.0f * S;
    float icon_h  = 70.0f * S;

    drawModalStorageBadge(bb, stride_px, W, H, cx - icon_dx, icon_y, icon_w, icon_h, left_is_usb, a);
    drawModalStorageBadge(bb, stride_px, W, H, cx + icon_dx, icon_y, icon_w, icon_h, right_is_usb, a);

    /* Flecha curva luminosa en azul cian en direccion izquierda -> derecha */
    drawCurvedTransferArrow(bb, stride_px, W, H,
                            cx - 80.0f * S, cx + 68.0f * S,
                            icon_y - 6.0f * S, 36.0f * S, t, S, a);

    /* Miniatura real del cartucho seleccionado deslizandose suavemente en la direccion de la flecha */
    float glide_phase = fmodf(t * 0.55f, 1.0f);
    float glide_ease  = glide_phase * glide_phase * (3.0f - 2.0f * glide_phase);
    float cart_x = cx + (glide_ease * 2.0f - 1.0f) * 24.0f * S;
    float cart_y = y0 + 108.0f * S - sinf(glide_ease * (float)M_PI) * 8.0f * S;
    float cart_ang = -0.05f + glide_ease * 0.10f;

    const uint32_t *cspr = NULL;
    if (cat && ui->transfer_modal_game_idx >= 0 && ui->transfer_modal_game_idx < cat->count) {
        cspr = cat->games[ui->transfer_modal_game_idx].cart_sprite;
    }
    if (cspr && a > 0.15f) {
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cart_x, cart_y, cart_ang, 0.44f * S, true, H, a);
    }

    /* Destellos estelares azul cian alrededor del cartucho */
    float sp1 = 0.55f + 0.45f * sinf(t * 3.8f);
    float sp2 = 0.55f + 0.45f * sinf(t * 3.8f + 2.1f);
    float sp3 = 0.55f + 0.45f * sinf(t * 3.8f + 4.2f);
    drawSparkleStarAA(bb, stride_px, W, H, cx - 56.0f * S, y0 + 82.0f * S, 9.5f * S,
                      RGBA8(72, 224, 255, (uint8_t)(a * 225.0f * sp1)));
    drawSparkleStarAA(bb, stride_px, W, H, cx + 62.0f * S, y0 + 74.0f * S, 8.0f * S,
                      RGBA8(96, 232, 255, (uint8_t)(a * 210.0f * sp2)));
    drawSparkleStarAA(bb, stride_px, W, H, cx + 52.0f * S, y0 + 162.0f * S, 6.5f * S,
                      RGBA8(120, 236, 255, (uint8_t)(a * 195.0f * sp3)));

    /* --- Titulo "Moviendo..." + nombre real del juego --- */
    const char *hdr_txt = ui->transfer_cancelling ? "Cancelando..."
                        : (ui->transfer_verifying ? "Verificando..." : "Moviendo...");
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_title,
                          cx, y0 + 252.0f * S, hdr_txt, cw - 40.0f * S,
                          RGBA8(26, 42, 60, (uint8_t)(a * 255.0f)), 1.06f * S, false);

    const char *gtitle = (ui->transfer_modal_title[0]) ? ui->transfer_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 284.0f * S, gtitle, cw - 44.0f * S,
                          RGBA8(64, 82, 102, (uint8_t)(a * 255.0f)), 0.96f * S, false);

    /* --- Pildora de direccion: "microSD → USB" o "USB → microSD" --- */
    const char *dir_txt = ui->transfer_sd_to_usb
        ? "microSD \xE2\x86\x92 USB"
        : "USB \xE2\x86\x92 microSD";
    float dir_tw = measureTextScaled(&g_font_badge_b, dir_txt, 0.88f * S, 0.0f);
    float dp_w = dir_tw + 28.0f * S;
    float dp_h = 28.0f * S;
    float dp_x = cx - dp_w * 0.5f;
    float dp_y = y0 + 298.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f,
                      RGBA8(224, 236, 248, (uint8_t)(a * 235.0f)),
                      RGBA8(212, 228, 244, (uint8_t)(a * 235.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f, 1.1f * S,
                        RGBA8(184, 206, 226, (uint8_t)(a * 210.0f)), false);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, dp_y + dp_h * 0.69f, dir_txt, dp_w - 14.0f * S,
                          RGBA8(56, 86, 114, (uint8_t)(a * 255.0f)), 0.88f * S, false);

    /* --- Fila de progreso: anillo con porcentaje real + barra horizontal delgada azul neon --- */
    float prog = clampf(ui->transfer_modal_progress, 0.0f, 1.0f);
    float row_y = y0 + 366.0f * S;
    float ring_cx = x0 + 62.0f * S;
    drawProgressRingWithPercent(bb, stride_px, W, H, ring_cx, row_y, 23.0f * S, 4.2f * S, prog, S, a);

    float bar_x = x0 + 98.0f * S;
    float bar_w = cw - 134.0f * S;
    float bar_h = 10.0f * S;
    float bar_y = row_y - bar_h * 0.5f;
    fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f,
                      RGBA8(206, 218, 232, (uint8_t)(a * 225.0f)),
                      RGBA8(218, 228, 240, (uint8_t)(a * 225.0f)), false);
    if (prog > 0.002f) {
        float fill_w = bar_w * prog;
        if (fill_w < bar_h) fill_w = bar_h;
        fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, fill_w, bar_h, bar_h * 0.5f,
                          RGBA8(24, 214, 255, (uint8_t)(a * 252.0f)),
                          RGBA8(14, 158, 242, (uint8_t)(a * 252.0f)), false);
        float sh_w = 42.0f * S;
        float sh_t = fmodf(t * 0.95f, 1.0f);
        float sh_x = bar_x + sh_t * (fill_w - sh_w);
        if (fill_w > sh_w + 4.0f * S) {
            fillRoundedRectAA(bb, stride_px, W, H, sh_x, bar_y, sh_w, bar_h, bar_h * 0.5f,
                              RGBA8(180, 248, 255, (uint8_t)(a * 165.0f)),
                              RGBA8(110, 236, 255, (uint8_t)(a * 135.0f)), false);
        }
    }

    /* --- Texto complementario "Por favor, espera..." --- */
    const char *wait_txt = ui->transfer_cancelling ? "Deteniendo y limpiando archivo temporal..."
                         : (ui->transfer_verifying ? "Verificando integridad y finalizando..."
                                                   : "Por favor, espera...");
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx + 14.0f * S, row_y + 29.0f * S, wait_txt, cw - 44.0f * S,
                          RGBA8(82, 100, 122, (uint8_t)(a * 245.0f)), 0.88f * S, false);

    /* --- Boton inferior "[B] Cancelar" --- */
    float bw = 166.0f * S;
    float bh = 40.0f * S;
    float bx = cx - bw * 0.5f;
    float by = y0 + ch - 56.0f * S;
    drawPillOuterGlow(bb, stride_px, W, H, bx, by + 3.0f * S, bw, bh, bh * 0.5f,
                      0.0f, 10.0f * S, 96, 114, 134, a * 58.0f, false);
    fillRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, bh * 0.5f,
                      RGBA8(255, 255, 255, (uint8_t)(a * 248.0f)),
                      RGBA8(242, 247, 252, (uint8_t)(a * 248.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, bh * 0.5f, 1.3f * S,
                        RGBA8(202, 214, 228, (uint8_t)(a * 235.0f)), false);

    uint32_t btn_col = ui->transfer_cancelling
        ? RGBA8(140, 152, 166, (uint8_t)(a * 220.0f))
        : RGBA8(56, 68, 84, (uint8_t)(a * 255.0f));
    float bc_x = bx + 34.0f * S;
    float bc_y = by + bh * 0.5f;
    drawCircleOutlineAA(bb, stride_px, W, H, bc_x, bc_y, 11.5f * S, 1.6f * S, btn_col);
    {
        float gw = measureTextScaled(&g_font_btn, "B", 0.82f * S, 0.0f);
        drawTextBuffer(bb, stride_px, W, H, &g_font_btn,
                       bc_x - gw * 0.5f, bc_y + 5.4f * S, "B", btn_col, 0.82f * S, 0.0f, false);
        drawTextBuffer(bb, stride_px, W, H, &g_font_ui,
                       bc_x + 20.0f * S, bc_y + 6.5f * S, "Cancelar", btn_col, 0.98f * S, 0.0f, false);
    }
}

static void drawErrorModal(VgcV2Renderer *r, uint32_t *bb, uint32_t stride_px,
                           const VgcV2UiState *ui) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->error_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f) return;

    const float cw = 540.0f * S;
    const float ch = 264.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + (1.0f - a) * 10.0f * S;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 22.0f * S;

    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 8.0f * S, cw, ch, rad,
                      0.0f, 24.0f * S, 24, 18, 26, a * 96.0f, false);
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      RGBA8(255, 255, 255, (uint8_t)(a * 244.0f)),
                      RGBA8(255, 244, 246, (uint8_t)(a * 240.0f)), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.8f * S,
                        RGBA8(236, 98, 112, (uint8_t)(a * 225.0f)), false);

    /* Icono circular de alerta (!) */
    float ic_y = y0 + 52.0f * S;
    fillCircleAA(bb, stride_px, W, H, cx, ic_y, 24.0f * S,
                 RGBA8(236, 76, 92, (uint8_t)(a * 245.0f)), false);
    drawLineCapsuleAA(bb, stride_px, W, H, cx, ic_y - 10.0f * S, cx, ic_y + 2.0f * S, 2.6f * S,
                      RGBA8(255, 255, 255, (uint8_t)(a * 255.0f)), false);
    fillCircleAA(bb, stride_px, W, H, cx, ic_y + 10.0f * S, 2.8f * S,
                 RGBA8(255, 255, 255, (uint8_t)(a * 255.0f)), false);

    const char *etitle = (ui->error_modal_title[0]) ? ui->error_modal_title : "Error al montar el juego";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_title,
                          cx, y0 + 112.0f * S, etitle, cw - 44.0f * S,
                          RGBA8(146, 30, 44, (uint8_t)(a * 255.0f)), 0.90f * S, false);

    const char *msg = (ui->error_modal_msg[0]) ? ui->error_modal_msg
                    : "Error al montar el juego. Verifica el archivo o el almacenamiento.";
    /* Dividir limpiamente en 2 lineas si contiene ". " para lectura clara y equilibrada */
    const char *split = strstr(msg, ". ");
    if (split) {
        char line1[160];
        size_t len1 = (size_t)(split - msg) + 1;
        if (len1 >= sizeof(line1)) len1 = sizeof(line1) - 1;
        memcpy(line1, msg, len1);
        line1[len1] = '\0';
        const char *line2 = split + 2;
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 146.0f * S, line1, cw - 52.0f * S,
                              RGBA8(64, 78, 96, (uint8_t)(a * 255.0f)), 0.90f * S, false);
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 172.0f * S, line2, cw - 52.0f * S,
                              RGBA8(64, 78, 96, (uint8_t)(a * 255.0f)), 0.90f * S, false);
    } else {
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 156.0f * S, msg, cw - 52.0f * S,
                              RGBA8(64, 78, 96, (uint8_t)(a * 255.0f)), 0.90f * S, false);
    }

    /* Boton pildora inferior (A) Aceptar */
    float bw = 164.0f * S, bh = 38.0f * S;
    float bx = cx - bw * 0.5f, by = y0 + ch - 54.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, bh * 0.5f,
                      RGBA8(32, 184, 244, (uint8_t)(a * 245.0f)),
                      RGBA8(16, 146, 224, (uint8_t)(a * 245.0f)), false);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, by + bh * 0.68f, "(A) Aceptar", bw - 20.0f * S,
                          RGBA8(255, 255, 255, (uint8_t)(a * 255.0f)), 0.98f * S, false);
}

/* -------------------------------------------------------------------------- */
void vgcV2RenderFrame(VgcV2Renderer *r, uint32_t *fb, uint32_t stride_px,
                      const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    if (!r || !r->bg_cache || !r->backbuf || !fb || !ui) return;

    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    uint32_t *bb = r->backbuf;
    const uint32_t bb_stride = (uint32_t)W;

    bool modal_active = (ui->mount_modal_active && ui->mount_modal_alpha > 0.005f) ||
                        (ui->confirm_modal_active && ui->confirm_modal_alpha > 0.005f) ||
                        (ui->transfer_modal_active && ui->transfer_modal_alpha > 0.005f) ||
                        (ui->error_modal_active && ui->error_modal_alpha > 0.005f);
    bool  intro_active = ui->intro_active;
    float ui_alpha     = intro_active ? clampf(ui->intro_ui_alpha, 0.0f, 1.0f) : 1.0f;
    float focus_alpha  = intro_active ? clampf(ui->intro_focus_alpha, 0.0f, 1.0f) : 1.0f;
    bool  full_redraw  = modal_active || (ui_alpha < 0.995f);

    /* 1. Restaurar filas dinamicas (o pantalla completa si hay/hubo modal o fade-in inicial) */
    if (full_redraw || r->modal_was_active) {
        memcpy(bb, r->bg_cache, (size_t)W * (size_t)H * sizeof(uint32_t));
        r->footer_cached_mode = -1;
    } else {
        memcpy(bb, r->bg_cache, (size_t)W * (size_t)r->dirty_h * sizeof(uint32_t));
    }
    r->modal_was_active = full_redraw;

    /* 2. Flechas minimalistas pre-renderizadas en extremos izquierdo y derecho (despejadas de la tarjeta superior derecha) */
    float nudge_l = ui->arrow_flash_l * 4.0f * S;
    float nudge_r = ui->arrow_flash_r * 4.0f * S;
    blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_l_spr, r->arrow_w, r->arrow_h,
                        84.0f * S - nudge_l, 156.0f * S, ui->arrow_flash_l);
    blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_r_spr, r->arrow_w, r->arrow_h,
                        (float)W - 84.0f * S + nudge_r, 156.0f * S, ui->arrow_flash_r);

    /* 2b. Pildora superior de filtro (L/R: Todos | microSD | USB) y contador de posicion */
    int count = (cat) ? clampi(ui->filtered_count, 0, cat->count) : 0;
    int clamped_sel = (count > 0) ? clampi(ui->selected_idx, 0, count - 1) : 0;
    if (r->topbar_cache) {
        if (r->topbar_cached_filter != (int)ui->filter_mode ||
            r->topbar_cached_sel != clamped_sel ||
            r->topbar_cached_count != count ||
            r->topbar_cached_usb_conn != ui->usb_connected) {
            memset(r->topbar_cache, 0, (size_t)r->topbar_w * (size_t)r->topbar_h * sizeof(uint32_t));
            float local_cx = (float)W * 0.5f - (float)r->topbar_x0;
            drawTopFilterAndCounter(r->topbar_cache, (uint32_t)r->topbar_w, r->topbar_w, r->topbar_h,
                                    local_cx,
                                    22.0f * S - (float)r->topbar_y0,
                                    95.0f * S - (float)r->topbar_y0,
                                    S, ui->filter_mode, clamped_sel, count, ui->usb_connected);
            computeTightAlphaBounds(r->topbar_cache, r->topbar_w, r->topbar_h,
                                    &r->topbar_used_x0, &r->topbar_used_y0,
                                    &r->topbar_used_x1, &r->topbar_used_y1);
            r->topbar_cached_filter   = (int)ui->filter_mode;
            r->topbar_cached_sel      = clamped_sel;
            r->topbar_cached_count    = count;
            r->topbar_cached_usb_conn = ui->usb_connected;
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->topbar_cache, r->topbar_w, r->topbar_h,
                           r->topbar_x0, r->topbar_y0,
                           r->topbar_used_x0, r->topbar_used_y0,
                           r->topbar_used_x1, r->topbar_used_y1);
    }

    /* 2c. Tarjeta dual de almacenamiento (microSD / USB) cacheada en esquina superior derecha */
    if (r->storage_cache && cat) {
        const VgcV2StorageInfo *sd  = &cat->sd_storage;
        const VgcV2StorageInfo *usb = &cat->usb_storage;
        bool dirty = !r->storage_cached_valid ||
                     (r->storage_cached_sd_ok     != sd->has_space_info) ||
                     (r->storage_cached_sd_used   != sd->used_bytes) ||
                     (r->storage_cached_sd_total  != sd->total_bytes) ||
                     (r->storage_cached_usb_conn  != usb->connected) ||
                     (r->storage_cached_usb_ok    != usb->has_space_info) ||
                     (r->storage_cached_usb_used  != usb->used_bytes) ||
                     (r->storage_cached_usb_total != usb->total_bytes);
        if (dirty) {
            memset(r->storage_cache, 0, (size_t)r->storage_w * (size_t)r->storage_h * sizeof(uint32_t));
            float card_x = (float)W - 296.0f * S - 20.0f * S - (float)r->storage_x0;
            float card_y = 14.0f * S - (float)r->storage_y0;
            drawStorageDualCard(r->storage_cache, (uint32_t)r->storage_w, r->storage_w, r->storage_h,
                                card_x, card_y, S, sd, usb);
            computeTightAlphaBounds(r->storage_cache, r->storage_w, r->storage_h,
                                    &r->storage_used_x0, &r->storage_used_y0,
                                    &r->storage_used_x1, &r->storage_used_y1);
            r->storage_cached_valid     = true;
            r->storage_cached_sd_ok     = sd->has_space_info;
            r->storage_cached_sd_used   = sd->used_bytes;
            r->storage_cached_sd_total  = sd->total_bytes;
            r->storage_cached_usb_conn  = usb->connected;
            r->storage_cached_usb_ok    = usb->has_space_info;
            r->storage_cached_usb_used  = usb->used_bytes;
            r->storage_cached_usb_total = usb->total_bytes;
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->storage_cache, r->storage_w, r->storage_h,
                           r->storage_x0, r->storage_y0,
                           r->storage_used_x0, r->storage_used_y0,
                           r->storage_used_x1, r->storage_used_y1);
    }

    /* 3. Carrusel curvo de cartuchos Nintendo Switch */
    if (count > 0) {
        typedef struct { int idx; float rel; float abs_rel; int order_lr; } VisibleCard;
        VisibleCard vis[16];
        int vis_n = 0;

        for (int i = 0; i < count; i++) {
            int real_idx = ui->filtered_indices[i];
            if (real_idx < 0 || real_idx >= cat->count) continue;
            float rel = computeRelativeOffset(i, ui->anim_pos, count);
            float ar = fabsf(rel);
            if (ar <= 3.85f && vis_n < 16) {
                vis[vis_n].idx = real_idx;
                vis[vis_n].rel = rel;
                vis[vis_n].abs_rel = ar;
                vis[vis_n].order_lr = 0;
                vis_n++;
            }
        }

        /* Asignar orden estricto de izquierda a derecha (rel ascendente) para la animacion escalonada */
        if (intro_active && vis_n > 0) {
            for (int i = 0; i < vis_n - 1; i++) {
                for (int j = i + 1; j < vis_n; j++) {
                    if (vis[j].rel < vis[i].rel) {
                        VisibleCard tmp = vis[i];
                        vis[i] = vis[j];
                        vis[j] = tmp;
                    }
                }
            }
            for (int i = 0; i < vis_n; i++) {
                vis[i].order_lr = i;
            }
        }

        /* Ordenar de afuera hacia adentro para profundidad de pintado (el central al final) */
        for (int i = 0; i < vis_n - 1; i++) {
            for (int j = i + 1; j < vis_n; j++) {
                if (vis[j].abs_rel > vis[i].abs_rel) {
                    VisibleCard tmp = vis[i];
                    vis[i] = vis[j];
                    vis[j] = tmp;
                }
            }
        }

        /* Dibujar cartuchos laterales primero (con separacion suave cuando el central esta en la ranura) */
        int center_vis_idx = -1;
        float spread = clampf(ui->neighbor_spread, 0.0f, 1.0f);
        for (int i = 0; i < vis_n; i++) {
            if (vis[i].abs_rel < 0.45f) {
                center_vis_idx = i;
                continue;
            }
            float card_opacity = 1.0f;
            float slide_x = 0.0f;
            float slide_y = 0.0f;
            float tilt_off = 0.0f;
            float sc_mul = 1.0f;
            if (intro_active) {
                float local_t = clampf((ui->intro_cart_elapsed - (float)vis[i].order_lr * VGC_V2_INTRO_STAGGER_DELAY) /
                                       VGC_V2_INTRO_CART_DUR, 0.0f, 1.0f);
                if (local_t <= 0.001f) continue;
                float pos_e = easeOutSettleRender(local_t);
                float op_e  = easeOutCubicRender(clampf(local_t / 0.55f, 0.0f, 1.0f));
                float sc_e  = easeOutCubicRender(local_t);
                slide_x      = -240.0f * S * (1.0f - pos_e);
                slide_y      =   12.0f * S * (1.0f - pos_e);
                tilt_off     =  -0.12f     * (1.0f - pos_e);
                sc_mul       = 0.85f + 0.15f * sc_e;
                card_opacity = op_e;
            }
            float rel_adj = vis[i].rel;
            if (spread > 0.001f) {
                rel_adj += (rel_adj > 0.0f ? 0.145f : -0.145f) * spread;
            }
            float cx, cy, ang, sc;
            computeArcTransform(r, rel_adj, &cx, &cy, &ang, &sc);
            drawCartridgeRotated(r, bb, bb_stride, W, H, cat->games[vis[i].idx].cart_sprite,
                                 cx + slide_x, cy + slide_y, ang + tilt_off, sc * sc_mul,
                                 true, H, card_opacity);
        }

        float dock_open  = clampf(ui->dock_open, 0.0f, 1.0f) * focus_alpha;
        float dock_depth = clampf(ui->dock_depth, 0.0f, 1.0f) * focus_alpha;
        float descend_px = dock_depth * 44.0f * S;
        int   cart_clip  = (dock_open > 0.05f && dock_depth > 0.01f) ? r->dock_clip_y : H;

        /* Capa trasera de la ranura/dock retroiluminada (detras del cartucho central) */
        if (dock_open > 0.01f && r->dock_back_spr) {
            blitRgbaSpriteAlpha(bb, bb_stride, W, H, r->dock_back_spr, r->dock_w, r->dock_h,
                                r->dock_x0, r->dock_y0, dock_open);
        }

        /* Marco luminoso cian/neon pre-calculado centrado (solo se revela en la fase de enfoque) */
        if (focus_alpha > 0.005f) {
            float pulse = (0.93f + 0.07f * sinf(ui->time_sec * 2.4f)) * focus_alpha;
            if (ui->click_flash > 0.01f) pulse = clampf(pulse + ui->click_flash * 0.25f, 0.0f, 1.0f);
            blitCenterSelectionGlowFast(r, bb, bb_stride, pulse, (int)lroundf(descend_px), cart_clip);
        }

        /* Dibujar el cartucho que ocupa el centro (con entrada izq->der y zoom/elevacion final de enfoque) */
        if (center_vis_idx >= 0) {
            float card_opacity = 1.0f;
            float slide_x = 0.0f;
            float slide_y = 0.0f;
            float tilt_off = 0.0f;
            float sc_mul = 1.0f;
            bool  draw_center = true;
            if (intro_active) {
                float local_t = clampf((ui->intro_cart_elapsed - (float)vis[center_vis_idx].order_lr * VGC_V2_INTRO_STAGGER_DELAY) /
                                       VGC_V2_INTRO_CART_DUR, 0.0f, 1.0f);
                if (local_t <= 0.001f) {
                    draw_center = false;
                } else {
                    float pos_e = easeOutSettleRender(local_t);
                    float op_e  = easeOutCubicRender(clampf(local_t / 0.55f, 0.0f, 1.0f));
                    float sc_e  = easeOutCubicRender(local_t);
                    float foc_e = easeOutCubicRender(focus_alpha);
                    /* Antes del enfoque final permanece al nivel de los vecinos; al enfocarse se eleva y hace zoom */
                    float focus_sc_mul = 0.962f + 0.038f * foc_e;
                    float focus_y_off  = 5.5f * S * (1.0f - foc_e);
                    slide_x      = -240.0f * S * (1.0f - pos_e);
                    slide_y      =   12.0f * S * (1.0f - pos_e) + focus_y_off;
                    tilt_off     =  -0.12f     * (1.0f - pos_e);
                    sc_mul       = (0.85f + 0.15f * sc_e) * focus_sc_mul;
                    card_opacity = op_e;
                }
            }
            if (draw_center) {
                float cx, cy, ang, sc;
                computeArcTransform(r, vis[center_vis_idx].rel, &cx, &cy, &ang, &sc);
                drawCartridgeRotated(r, bb, bb_stride, W, H, cat->games[vis[center_vis_idx].idx].cart_sprite,
                                     cx + slide_x, cy + descend_px + slide_y, ang + tilt_off, sc * sc_mul,
                                     false, cart_clip, card_opacity);
            }
        }

        /* Bisel frontal translucido de la ranura (cubre suavemente la mitad inferior del cartucho) */
        if (dock_open > 0.01f && r->dock_front_spr) {
            blitRgbaSpriteAlpha(bb, bb_stride, W, H, r->dock_front_spr, r->dock_w, r->dock_h,
                                r->dock_x0, r->dock_y0, dock_open);
        }

        /* Efecto visual breve de destello "¡CLICK! / INSERTADO" al acoplar el cartucho */
        if (ui->click_flash > 0.01f) {
            float cf = clampf(ui->click_flash, 0.0f, 1.0f);
            float fw = (224.0f + (1.0f - cf) * 34.0f) * S;
            float fh = 14.0f * S;
            float fx = (float)W * 0.5f - fw * 0.5f;
            float fy = (float)r->dock_clip_y - fh * 0.5f;
            drawPillOuterGlow(bb, bb_stride, W, H, fx, fy, fw, fh, fh * 0.5f,
                              0.0f, 18.0f * S, 96, 236, 255, cf * 210.0f, false);
            if (ui->show_click_tag) {
                const char *click_txt = "\xC2\xA1""CLICK! INSERTADO";
                float tw = measureTextScaled(&g_font_badge_b, click_txt, 0.88f * S, 0.4f);
                float pw = tw + 26.0f * S;
                float ph = 26.0f * S;
                float px = (float)W * 0.5f - pw * 0.5f;
                float py = (float)r->dock_clip_y + 11.0f * S;
                uint8_t ba = (uint8_t)(cf * 235.0f);
                fillRoundedRectAA(bb, bb_stride, W, H, px, py, pw, ph, ph * 0.5f,
                                  RGBA8(32, 206, 255, ba), RGBA8(10, 152, 244, ba), false);
                drawTextBuffer(bb, bb_stride, W, H, &g_font_badge_b,
                               (float)W * 0.5f - tw * 0.5f, py + ph * 0.72f,
                               click_txt, RGBA8(255, 255, 255, ba), 0.88f * S, 0.4f, false);
            }
        }

        /* 4. Titulo + etiquetas Update/DLC/INSERTADO cacheadas (solo se redibujan al cambiar seleccion) */
        int real_sel = ui->filtered_indices[clamped_sel];
        if (real_sel < 0 || real_sel >= cat->count) real_sel = 0;
        const VgcV2GameEntry *g = &cat->games[real_sel];
        const char *ver_tag = (g->update_version[0]) ? g->update_version
                            : ((g->version[0]) ? g->version : "v1.0.0");
        bool show_ins = ui->show_inserted_pill;
        uint64_t g_sz = (g->display_total_bytes > 0) ? g->display_total_bytes : g->size_bytes;
        if (r->meta_cache) {
            bool meta_dirty = (r->meta_cached_sel != real_sel) ||
                              (r->meta_cached_count != count) ||
                              (r->meta_cached_has_dlc != g->has_dlc) ||
                              (r->meta_cached_inserted != show_ins) ||
                              (r->meta_cached_size != g_sz) ||
                              (strcmp(r->meta_cached_title, g->title_name) != 0) ||
                              (strcmp(r->meta_cached_ver, ver_tag) != 0);
            if (meta_dirty) {
                memset(r->meta_cache, 0, (size_t)r->meta_w * (size_t)r->meta_h * sizeof(uint32_t));
                float local_cx = (float)W * 0.5f - (float)r->meta_x0;
                drawTextTruncCentered(r->meta_cache, (uint32_t)r->meta_w, r->meta_w, r->meta_h, &g_font_title,
                                      local_cx, 464.0f * S - (float)r->meta_y0,
                                      g->title_name, 740.0f * S,
                                      RGBA8(36, 68, 92, 255), S, true);
                drawSelectedGameMetaPills(r->meta_cache, (uint32_t)r->meta_w, r->meta_w, r->meta_h,
                                          local_cx, 479.0f * S - (float)r->meta_y0,
                                          S, 0.98f, g, show_ins, true);
                computeTightAlphaBounds(r->meta_cache, r->meta_w, r->meta_h,
                                        &r->meta_used_x0, &r->meta_used_y0,
                                        &r->meta_used_x1, &r->meta_used_y1);
                r->meta_cached_sel      = real_sel;
                r->meta_cached_count    = count;
                r->meta_cached_has_dlc  = g->has_dlc;
                r->meta_cached_inserted = show_ins;
                r->meta_cached_size     = g_sz;
                snprintf(r->meta_cached_title, sizeof(r->meta_cached_title), "%s", g->title_name);
                snprintf(r->meta_cached_ver, sizeof(r->meta_cached_ver), "%s", ver_tag);
            }
            if (focus_alpha >= 0.995f) {
                blitRgbaSpriteRect(bb, bb_stride, W, H, r->meta_cache, r->meta_w, r->meta_h,
                                   r->meta_x0, r->meta_y0,
                                   r->meta_used_x0, r->meta_used_y0, r->meta_used_x1, r->meta_used_y1);
            } else if (focus_alpha > 0.005f) {
                int dy_slide = (int)lroundf((1.0f - focus_alpha) * 8.0f * S);
                blitRgbaSpriteAlpha(bb, bb_stride, W, H, r->meta_cache, r->meta_w, r->meta_h,
                                    r->meta_x0, r->meta_y0 + dy_slide, focus_alpha);
            }
        }
    } else {
        /* Estado vacio limpio y minimalista segun el filtro activo */
        const char *empty_title = "Sin archivos .XCI en microSD o USB";
        const char *empty_sub   = "Copia tus juegos en /games, /xci o conecta un USB NTFS/exFAT";
        if (ui->filter_mode == VGC_V2_FILTER_SD) {
            empty_title = "Sin archivos .XCI en microSD";
            empty_sub   = "Copia tus juegos en /games, /xci o pulsa L / R para cambiar filtro";
        } else if (ui->filter_mode == VGC_V2_FILTER_USB) {
            empty_title = "Sin archivos .XCI en USB";
            empty_sub   = "Conecta un almacenamiento USB NTFS/exFAT o pulsa L / R para cambiar filtro";
        }
        drawTextTruncCentered(bb, bb_stride, W, H, &g_font_title,
                              (float)W * 0.5f, 290.0f * S,
                              empty_title, 900.0f * S,
                              RGBA8(64, 86, 108, 255), S, false);
        drawTextTruncCentered(bb, bb_stride, W, H, &g_font_ui,
                              (float)W * 0.5f, 326.0f * S,
                              empty_sub,
                              920.0f * S, RGBA8(112, 128, 146, 255), S, false);
    }

    /* 5. Reloj digital de 7 segmentos cacheado (solo se redibuja al cambiar segundo/minuto) */
    if (r->clock_cache) {
        int colon_state = ui->clock_sec & 1;
        if (r->clock_cached_h != ui->clock_hour ||
            r->clock_cached_m != ui->clock_min ||
            r->clock_cached_colon != colon_state) {
            memset(r->clock_cache, 0, (size_t)r->clock_w * (size_t)r->clock_h * sizeof(uint32_t));
            drawDigitalClock7Seg(r->clock_cache, (uint32_t)r->clock_w, r->clock_w, r->clock_h,
                                 (float)W * 0.5f - (float)r->clock_x0,
                                 524.0f * S - (float)r->clock_y0, S,
                                 ui->clock_hour, ui->clock_min, ui->clock_sec, true);
            r->clock_cached_h     = ui->clock_hour;
            r->clock_cached_m     = ui->clock_min;
            r->clock_cached_colon = colon_state;
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->clock_cache, r->clock_w, r->clock_h,
                           r->clock_x0, r->clock_y0, 0, 0, r->clock_w - 1, r->clock_h - 1);
    }

    /* 6. Aviso minimalista flotante cacheado (solo durante carga/montaje/error) */
    const char *msg = (ui->overlay_msg && ui->overlay_msg[0]) ? ui->overlay_msg
                    : ((cat && cat->status_is_err && cat->status_msg[0]) ? cat->status_msg : NULL);
    bool is_err = (ui->overlay_msg && ui->overlay_msg[0]) ? ui->overlay_is_err
                : (cat ? cat->status_is_err : false);
    if (msg && r->overlay_cache) {
        if (r->overlay_cached_err != is_err || strcmp(r->overlay_cached_msg, msg) != 0) {
            memset(r->overlay_cache, 0, (size_t)r->overlay_w * (size_t)r->overlay_h * sizeof(uint32_t));
            float tw = measureTextScaled(&g_font_ui, msg, S, 0.0f);
            float pw = clampf(tw + 44.0f * S, 240.0f * S, 820.0f * S);
            float ph = 38.0f * S;
            float px = ((float)r->overlay_w - pw) * 0.5f;
            float py = 26.0f * S - (float)r->overlay_y0;
            uint32_t bg_top = is_err ? RGBA8(255, 238, 240, 245) : RGBA8(255, 255, 255, 245);
            uint32_t bg_bot = is_err ? RGBA8(252, 226, 230, 245) : RGBA8(244, 249, 255, 245);
            uint32_t brd    = is_err ? RGBA8(232, 92, 108, 230)  : RGBA8(72, 192, 248, 230);
            uint32_t fg     = is_err ? RGBA8(158, 32, 46, 255)   : RGBA8(34, 68, 96, 255);
            fillRoundedRectAA(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h,
                              px, py, pw, ph, ph * 0.5f, bg_top, bg_bot, true);
            strokeRoundedRectAA(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h,
                                px, py, pw, ph, ph * 0.5f, 1.5f * S, brd, true);
            drawTextTruncCentered(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h, &g_font_ui,
                                  (float)r->overlay_w * 0.5f, py + ph * 0.67f, msg, pw - 28.0f * S, fg, S, true);
            r->overlay_cached_err = is_err;
            snprintf(r->overlay_cached_msg, sizeof(r->overlay_cached_msg), "%s", msg);
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->overlay_cache, r->overlay_w, r->overlay_h,
                           r->overlay_x0, r->overlay_y0, 0, 0, r->overlay_w - 1, r->overlay_h - 1);
    }

    /* 6b. Boton dinamico (A) Lanzar <-> (A) Expulsar en la pildora inferior (solo se copia al cambiar) */
    {
        int want_mode = ui->footer_show_eject ? 1 : 0;
        if (r->footer_cached_mode != want_mode) {
            const uint32_t *fspr = want_mode ? r->footer_eject_spr : r->footer_launch_spr;
            if (fspr) {
                for (int y = 0; y < r->footer_h; y++) {
                    memcpy(&bb[(r->footer_y0 + y) * bb_stride + r->footer_x0],
                           &fspr[y * r->footer_w],
                           (size_t)r->footer_w * sizeof(uint32_t));
                }
                r->footer_cached_mode = want_mode;
            }
        }
    }

    /* 6c. Ventana flotante ilustrativa de confirmacion, transferencia, montaje o alerta modal (glassmorphism) */
    if (ui->confirm_modal_active && ui->confirm_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->confirm_modal_alpha);
        drawMoveConfirmModal(r, bb, bb_stride, cat, ui);
    } else if (ui->transfer_modal_active && ui->transfer_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->transfer_modal_alpha);
        drawTransferModal(r, bb, bb_stride, cat, ui);
    } else if (ui->mount_modal_active && ui->mount_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->mount_modal_alpha);
        drawMountingModal(r, bb, bb_stride, cat, ui);
    } else if (ui->error_modal_active && ui->error_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->error_modal_alpha);
        drawErrorModal(r, bb, bb_stride, ui);
    }

    /* 6d. Fade-in global suave de la interfaz base (250-300 ms tras el crossfade del video) */
    if (ui_alpha < 0.995f) {
        uint32_t a256  = (uint32_t)(ui_alpha * 256.0f + 0.5f);
        if (a256 > 256u) a256 = 256u;
        uint32_t ia256 = 256u - a256;
        /* Color luminoso blanco/gris claro (#F2F4F7 -> R=242, G=244, B=247) */
        const uint32_t base_rb = 0x00F700F2u;
        const uint32_t base_g  = 244u;
        const size_t total = (size_t)W * (size_t)H;
        for (size_t i = 0; i < total; i++) {
            uint32_t p  = bb[i];
            uint32_t rb = (((p & 0x00FF00FFu) * a256 + base_rb * ia256) >> 8) & 0x00FF00FFu;
            uint32_t g  = ((((p >> 8) & 0xFFu) * a256 + base_g * ia256) >> 8);
            bb[i] = 0xFF000000u | rb | (g << 8);
        }
    }

    /* 7. Transferencia lineal pura (write-only burst) de RAM cacheable -> framebuffer WC */
    if (stride_px == (uint32_t)W) {
        memcpy(fb, bb, (size_t)W * (size_t)H * sizeof(uint32_t));
    } else {
        for (int y = 0; y < H; y++) {
            memcpy(&fb[y * stride_px], &bb[y * W], (size_t)W * sizeof(uint32_t));
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Hit-testing tactil                                                         */
/* -------------------------------------------------------------------------- */
VgcV2HitAction vgcV2HitTest(const VgcV2Renderer *r, const VgcV2Catalog *cat,
                            const VgcV2UiState *ui, int tx, int ty, int *out_game_idx) {
    if (!r || !ui) return VGC_V2_HIT_NONE;
    if (out_game_idx) *out_game_idx = -1;

    const float S = r->scale;
    float fx = (float)tx * S;
    float fy = (float)ty * S;
    float W = (float)r->fb_w;

    /* Flechas de navegacion (posicionadas a cy=156*S, debajo de la tarjeta de almacenamiento) */
    if (fx >= 44.0f * S && fx <= 128.0f * S && fy >= 112.0f * S && fy <= 200.0f * S) {
        return VGC_V2_HIT_ARROW_LEFT;
    }
    if (fx >= W - 128.0f * S && fx <= W - 44.0f * S && fy >= 112.0f * S && fy <= 200.0f * S) {
        return VGC_V2_HIT_ARROW_RIGHT;
    }

    /* Pildora superior de filtro: [L] Todos | microSD | USB [R] */
    {
        float fp_w = 396.0f * S;
        float fp_x = (W - fp_w) * 0.5f;
        float fp_y = 16.0f * S;
        float fp_h = 54.0f * S;
        if (fy >= fp_y && fy <= fp_y + fp_h) {
            if (fx >= fp_x - 54.0f * S && fx < fp_x - 4.0f * S) {
                return VGC_V2_HIT_FILTER_PREV;
            }
            if (fx > fp_x + fp_w + 4.0f * S && fx <= fp_x + fp_w + 54.0f * S) {
                return VGC_V2_HIT_FILTER_NEXT;
            }
            if (fx >= fp_x && fx <= fp_x + fp_w) {
                float rel_x = fx - fp_x;
                float tab_w = fp_w / 3.0f;
                if (rel_x < tab_w) return VGC_V2_HIT_FILTER_ALL;
                if (rel_x < tab_w * 2.0f) return VGC_V2_HIT_FILTER_SD;
                return VGC_V2_HIT_FILTER_USB;
            }
        }
    }

    /* Si el modal de confirmacion de movimiento esta activo, solo permitir tocar Confirmar o Cancelar */
    if (ui->confirm_modal_active && ui->confirm_modal_alpha > 0.25f) {
        float ch  = 368.0f * S;
        float cx  = W * 0.5f, cy = (float)r->fb_h * 0.5f;
        float y0  = cy - ch * 0.5f;
        float bw  = 216.0f * S, bh = 52.0f * S, gap = 20.0f * S;
        float by  = y0 + ch - 69.0f * S;
        float bx_ok = cx - gap * 0.5f - bw;
        float bx_no = cx + gap * 0.5f;
        if (fy >= by && fy <= by + bh) {
            if (fx >= bx_ok && fx <= bx_ok + bw) return VGC_V2_HIT_CONFIRM_OK;
            if (fx >= bx_no && fx <= bx_no + bw) return VGC_V2_HIT_CONFIRM_CANCEL;
        }
        return VGC_V2_HIT_NONE;
    }

    /* Si el modal de transferencia esta activo, solo permitir tocar "[B] Cancelar" */
    if (ui->transfer_modal_active && ui->transfer_modal_alpha > 0.25f) {
        float ch = 486.0f * S;
        float cx = W * 0.5f, cy = (float)r->fb_h * 0.5f;
        float y0 = cy - ch * 0.5f;
        float bw = 176.0f * S, bh = 48.0f * S;
        float bx = cx - bw * 0.5f, by = y0 + ch - 60.0f * S;
        if (fx >= bx && fx <= bx + bw && fy >= by && fy <= by + bh) {
            return VGC_V2_HIT_TRANSFER_CANCEL;
        }
        return VGC_V2_HIT_NONE;
    }

    /* Pildora inferior: (A) Lanzar, (B) Atras, (Y) Mover, (+) Salir */
    float pill_w = 656.0f * S;
    float pill_x = (W - pill_w) * 0.5f;
    float pill_y = 620.0f * S;
    float pill_h = 68.0f * S;
    if (fy >= pill_y && fy <= pill_y + pill_h && fx >= pill_x && fx <= pill_x + pill_w) {
        float rel_x = (fx - pill_x) / S;
        if (rel_x < 192.0f) return VGC_V2_HIT_BTN_LAUNCH;
        if (rel_x < 338.0f) return VGC_V2_HIT_BTN_BACK;
        if (rel_x < 490.0f) return VGC_V2_HIT_BTN_MOVE;
        return VGC_V2_HIT_BTN_EXIT;
    }

    /* Cartuchos visibles sobre el arco (lista filtrada) */
    int count = (cat) ? clampi(ui->filtered_count, 0, cat->count) : 0;
    if (count > 0) {
        int best_idx = -1;
        float best_dist = 1e9f;
        for (int i = 0; i < count; i++) {
            float rel = computeRelativeOffset(i, ui->anim_pos, count);
            if (fabsf(rel) > 3.6f) continue;
            float cx, cy, ang, sc;
            computeArcTransform(r, rel, &cx, &cy, &ang, &sc);
            float dx = (fx - cx) / sc;
            float dy = (fy - cy) / sc;
            float ca = cosf(ang), sa = sinf(ang);
            float lx = dx * ca + dy * sa;
            float ly = -dx * sa + dy * ca;
            if (fabsf(lx) <= (float)VGC_V2_CART_BODY_W * 0.5f &&
                fabsf(ly) <= (float)VGC_V2_CART_BODY_H * 0.5f) {
                float d2 = lx * lx + ly * ly;
                if (d2 < best_dist) {
                    best_dist = d2;
                    best_idx = i;
                }
            }
        }
        if (best_idx >= 0) {
            if (out_game_idx) *out_game_idx = best_idx;
            if (best_idx == ui->selected_idx) return VGC_V2_HIT_CENTER_CART;
            return VGC_V2_HIT_SIDE_CART;
        }
    }

    return VGC_V2_HIT_NONE;
}
