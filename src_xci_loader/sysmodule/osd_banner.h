#ifndef OSD_BANNER_H
#define OSD_BANNER_H

#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <dirent.h>
#include <sys/stat.h>
#include "../common/vgc_debug.h"
#include "osd_font.h"

extern u64 __nx_vi_layer_id;

/* 544 x 104 en RGBA4444 (respaldo directo vi:m si Ultrahand no esta activo) */
#define OSD_WIDTH       544
#define OSD_HEIGHT      104
#define OSD_CORNER_R    16

/* Integracion nativa con el motor de notificaciones globales de Ultrahand (estilo "Ultrahand is started") */
#define UH_PROGRAM_ID       0x420000000007E51AULL
#define UH_BOOT2_FLAG_PATH  "sdmc:/atmosphere/contents/420000000007E51A/flags/boot2.flag"
#define UH_OVL_PATH         "sdmc:/switch/.overlays/ovlmenu.ovl"
#define UH_CONFIG_INI_PATH  "sdmc:/config/ultrahand/config.ini"
#define UH_FLAG_PATH        "sdmc:/config/ultrahand/flags/NOTIFICATIONS.flag"
#define UH_NOTIFY_DIR       "sdmc:/config/ultrahand/notifications"
#define UH_ASSETS_DIR       "sdmc:/config/ultrahand/assets/notifications"
#define UH_ICON_DIM         50
#define UH_ICON_BYTES       (UH_ICON_DIM * UH_ICON_DIM * 4) /* 50x50 RGBA8888 = 10,000 B */

typedef enum {
    OSD_STYLE_SUCCESS   = 0, /* Verde esmeralda Switch (Arranque OK / Cartucho montado) */
    OSD_STYLE_INFO      = 1, /* Cian Switch (Cartucho expulsado / Info general) */
    OSD_STYLE_USB_OK    = 2, /* Azul/Cian Nintendo Switch (USB exFAT/NTFS conectado) */
    OSD_STYLE_USB_ERROR = 3, /* Rojo Nintendo Switch (Formato USB incompatible / Error) */
    OSD_STYLE_USB_EJECT = 4  /* Ambar/Gris Switch (USB desconectado) */
} OsdNotifyStyle;

typedef struct {
    OsdNotifyStyle style;
    uint32_t       duration_ms;
    uint32_t       min_hold_ms;
    bool           show_bar;
    uint8_t        bar_pct;       /* 0..100 */
    char           title[96];
    char           line1[96];
    char           line2[128];
} OsdNotification;

typedef void (*OsdPollCallback)(void);
typedef bool (*OsdHasPendingCallback)(void);

/* Desempaquetado y mezcla SRC_OVER en RGBA4444 con redondeo para antialiasing limpio */
static inline void osdBlendPixel(uint16_t *fb_buf, uint32_t stride_px, int x, int y,
                                 uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (x < 0 || x >= OSD_WIDTH || y < 0 || y >= OSD_HEIGHT || sa == 0) return;

    uint16_t *dst_ptr = &fb_buf[(uint32_t)y * stride_px + (uint32_t)x];
    if (sa >= 250) {
        *dst_ptr = RGBA4_FROM_RGBA8(sr, sg, sb, 255);
        return;
    }

    uint16_t d = *dst_ptr;
    uint32_t dr = ((d >> 0)  & 0xFu) * 17u;
    uint32_t dg = ((d >> 4)  & 0xFu) * 17u;
    uint32_t db = ((d >> 8)  & 0xFu) * 17u;
    uint32_t da = ((d >> 12) & 0xFu) * 17u;

    uint32_t inv_a = 255u - sa;
    uint32_t out_a = sa + ((da * inv_a + 127u) / 255u);
    if (out_a == 0) {
        *dst_ptr = 0;
        return;
    }

    uint32_t da_scaled = (da * inv_a + 127u) / 255u;
    uint32_t out_r = (sr * sa + dr * da_scaled + out_a / 2u) / out_a;
    uint32_t out_g = (sg * sa + dg * da_scaled + out_a / 2u) / out_a;
    uint32_t out_b = (sb * sa + db * da_scaled + out_a / 2u) / out_a;
    if (out_r > 255u) out_r = 255u;
    if (out_g > 255u) out_g = 255u;
    if (out_b > 255u) out_b = 255u;
    if (out_a > 255u) out_a = 255u;

    /* Cuantizar con redondeo a 4 bits por canal */
    uint32_t qr = (out_r * 15u + 127u) / 255u;
    uint32_t qg = (out_g * 15u + 127u) / 255u;
    uint32_t qb = (out_b * 15u + 127u) / 255u;
    uint32_t qa = (out_a * 15u + 127u) / 255u;
    *dst_ptr = (uint16_t)((qa << 12) | (qb << 8) | (qg << 4) | qr);
}

static inline uint8_t osdMulAlpha(uint8_t a, uint8_t global_a) {
    return (uint8_t)(((uint32_t)a * (uint32_t)global_a + 127u) / 255u);
}

static void osdFillRectBlend(uint16_t *fb_buf, uint32_t stride_px, int x0, int y0, int w, int h,
                             uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (w <= 0 || h <= 0 || a == 0) return;
    int x1 = x0 + w;
    int y1 = y0 + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > OSD_WIDTH)  x1 = OSD_WIDTH;
    if (y1 > OSD_HEIGHT) y1 = OSD_HEIGHT;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            osdBlendPixel(fb_buf, stride_px, x, y, r, g, b, a);
        }
    }
}

/* Rectangulo redondeado antialiasing por distancia firmada entera (sin float/math.h) */
static uint32_t osdIsqrt32(uint32_t v) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void osdDrawRoundedCard(uint16_t *fb_buf, uint32_t stride_px,
                               int x0, int y0, int w, int h, int radius,
                               uint8_t bg_r, uint8_t bg_g, uint8_t bg_b, uint8_t bg_a,
                               uint8_t brd_r, uint8_t brd_g, uint8_t brd_b, uint8_t brd_a,
                               uint8_t global_a) {
    if (w <= 0 || h <= 0 || global_a == 0) return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;

    const int cx_l = x0 + radius;
    const int cx_r = x0 + w - 1 - radius;
    const int cy_t = y0 + radius;
    const int cy_b = y0 + h - 1 - radius;
    const int r_fp = radius * 16; /* 4 bits fraccionales */

    const int sy0 = (y0 < 0) ? 0 : y0;
    const int sy1 = (y0 + h > OSD_HEIGHT) ? OSD_HEIGHT : (y0 + h);
    const int sx0 = (x0 < 0) ? 0 : x0;
    const int sx1 = (x0 + w > OSD_WIDTH) ? OSD_WIDTH : (x0 + w);

    for (int y = sy0; y < sy1; y++) {
        int dy = 0;
        if (y < cy_t)      dy = cy_t - y;
        else if (y > cy_b) dy = y - cy_b;

        for (int x = sx0; x < sx1; x++) {
            int dx = 0;
            if (x < cx_l)      dx = cx_l - x;
            else if (x > cx_r) dx = x - cx_r;

            int dist_fp = 0;
            if (dx == 0 && dy == 0) {
                /* Interior alejado de esquinas: comprobar distancia al borde recto */
                int edge = x - x0;
                int e2   = (x0 + w - 1) - x;
                int e3   = y - y0;
                int e4   = (y0 + h - 1) - y;
                if (e2 < edge) edge = e2;
                if (e3 < edge) edge = e3;
                if (e4 < edge) edge = e4;
                if (edge == 0) {
                    osdBlendPixel(fb_buf, stride_px, x, y, brd_r, brd_g, brd_b, osdMulAlpha(brd_a, global_a));
                } else {
                    osdBlendPixel(fb_buf, stride_px, x, y, bg_r, bg_g, bg_b, osdMulAlpha(bg_a, global_a));
                }
                continue;
            }

            if (dx == 0) {
                dist_fp = dy * 16;
            } else if (dy == 0) {
                dist_fp = dx * 16;
            } else {
                dist_fp = (int)osdIsqrt32((uint32_t)(dx * dx + dy * dy) * 256u);
            }

            int diff = dist_fp - r_fp; /* <= 0 dentro, > 0 fuera */
            if (diff > 16) continue;

            if (diff >= -16) {
                /* Borde / antialiasing exterior */
                uint8_t cov = (diff <= 0) ? 255u : (uint8_t)(((16 - diff) * 255) / 16);
                uint8_t a = osdMulAlpha(osdMulAlpha(brd_a, cov), global_a);
                osdBlendPixel(fb_buf, stride_px, x, y, brd_r, brd_g, brd_b, a);
            } else {
                osdBlendPixel(fb_buf, stride_px, x, y, bg_r, bg_g, bg_b, osdMulAlpha(bg_a, global_a));
            }
        }
    }
}

static void osdFillCircleAA(uint16_t *fb_buf, uint32_t stride_px, int cx, int cy, int r,
                            uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    if (r <= 0 || ca == 0) return;
    const int r_fp = r * 16;
    for (int y = cy - r - 1; y <= cy + r + 1; y++) {
        if (y < 0 || y >= OSD_HEIGHT) continue;
        int dy = y - cy;
        for (int x = cx - r - 1; x <= cx + r + 1; x++) {
            if (x < 0 || x >= OSD_WIDTH) continue;
            int dx = x - cx;
            int dist_fp = (int)osdIsqrt32((uint32_t)(dx * dx + dy * dy) * 256u);
            if (dist_fp > r_fp + 16) continue;
            uint8_t cov = (dist_fp <= r_fp) ? 255u : (uint8_t)(((r_fp + 16 - dist_fp) * 255) / 16);
            osdBlendPixel(fb_buf, stride_px, x, y, cr, cg, cb, osdMulAlpha(ca, cov));
        }
    }
}

/* Iconos vectoriales limpios estilo Horizon OS dentro del circulo izquierdo */
static void osdDrawStyleIcon(uint16_t *fb_buf, uint32_t stride_px, int cx, int cy,
                             OsdNotifyStyle style, uint8_t ar, uint8_t ag, uint8_t ab,
                             uint8_t global_a) {
    /* Fondo circular suavemente tintado con el color de acento */
    osdFillCircleAA(fb_buf, stride_px, cx, cy, 22, ar, ag, ab, osdMulAlpha(46, global_a));
    osdFillCircleAA(fb_buf, stride_px, cx, cy, 18, ar, ag, ab, osdMulAlpha(225, global_a));

    const uint8_t wr = 255, wg = 255, wb = 255;
    const uint8_t wa = global_a;

    if (style == OSD_STYLE_USB_OK || style == OSD_STYLE_USB_EJECT) {
        /* Icono de conector / unidad USB estilizado */
        /* Parte metalica superior */
        osdFillRectBlend(fb_buf, stride_px, cx - 5, cy - 11, 10, 6, wr, wg, wb, wa);
        osdFillRectBlend(fb_buf, stride_px, cx - 3, cy - 9, 2, 2, ar, ag, ab, wa);
        osdFillRectBlend(fb_buf, stride_px, cx + 1, cy - 9, 2, 2, ar, ag, ab, wa);
        /* Cuerpo de la memoria USB */
        osdFillRectBlend(fb_buf, stride_px, cx - 7, cy - 5, 14, 15, wr, wg, wb, wa);
        osdFillRectBlend(fb_buf, stride_px, cx - 4, cy + 10, 8, 2, wr, wg, wb, wa);

        if (style == OSD_STYLE_USB_OK) {
            /* Indicador LED verde esmeralda en la esquina inferior derecha del badge */
            osdFillCircleAA(fb_buf, stride_px, cx + 13, cy + 13, 6, 16, 210, 118, wa);
            /* Detalle interior minimalista */
            osdFillRectBlend(fb_buf, stride_px, cx - 3, cy, 6, 2, ar, ag, ab, wa);
        } else {
            /* Linea diagonal de desconexion sobre el cuerpo USB */
            for (int d = -10; d <= 10; d++) {
                osdFillRectBlend(fb_buf, stride_px, cx + d - 1, cy + d - 1, 3, 3, ar, ag, ab, wa);
            }
            /* Punto gris/ambar de desconectado */
            osdFillCircleAA(fb_buf, stride_px, cx + 13, cy + 13, 5, 220, 140, 20, wa);
        }
    } else if (style == OSD_STYLE_USB_ERROR) {
        /* Signo de exclamacion de alerta nativo */
        osdFillRectBlend(fb_buf, stride_px, cx - 2, cy - 10, 4, 12, wr, wg, wb, wa);
        osdFillCircleAA(fb_buf, stride_px, cx, cy + 7, 2, wr, wg, wb, wa);
    } else {
        /* Icono de cartucho Switch (Boot OK / Montaje / Expulsion XCI) */
        osdFillRectBlend(fb_buf, stride_px, cx - 8, cy - 10, 16, 20, wr, wg, wb, wa);
        osdFillRectBlend(fb_buf, stride_px, cx - 6, cy - 5, 12, 11, ar, ag, ab, wa);
        osdFillRectBlend(fb_buf, stride_px, cx - 4, cy - 2, 8, 2, wr, wg, wb, wa);
        osdFillRectBlend(fb_buf, stride_px, cx - 4, cy + 2, 6, 2, wr, wg, wb, wa);
    }
}

/* Decodificador UTF-8 compacto (ASCII, Latin-1 acentuado y signos tipograficos) */
static uint16_t osdDecodeUtf8(const char **p) {
    const unsigned char *s = (const unsigned char *)(*p);
    if (!s || !*s) return 0;
    if (s[0] < 0x80u) {
        *p += 1;
        return (uint16_t)s[0];
    }
    if ((s[0] & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        uint16_t cp = (uint16_t)(((s[0] & 0x1Fu) << 6) | (s[1] & 0x3Fu));
        *p += 2;
        return cp;
    }
    if ((s[0] & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        uint16_t cp = (uint16_t)(((s[0] & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu));
        *p += 3;
        return cp;
    }
    if ((s[0] & 0xF8u) == 0xF0u && s[1] && s[2] && s[3]) {
        *p += 4;
        return (uint16_t)'?';
    }
    *p += 1;
    return (uint16_t)'?';
}

static const OsdFontGlyph *osdFindGlyph(const OsdFontAtlas *font, uint16_t cp) {
    if (!font) return NULL;
    if (cp >= 32 && cp <= 126 && (uint16_t)(cp - 32) < font->glyph_count) {
        const OsdFontGlyph *g = &font->glyphs[cp - 32];
        if (g->codepoint == cp) return g;
    }
    for (uint16_t i = 0; i < font->glyph_count; i++) {
        if (font->glyphs[i].codepoint == cp) return &font->glyphs[i];
    }
    return (font->glyph_count > 0) ? &font->glyphs[0] : NULL;
}

static int osdMeasureText(const OsdFontAtlas *font, const char *text) {
    if (!font || !text) return 0;
    int w = 0;
    const char *p = text;
    while (*p) {
        uint16_t cp = osdDecodeUtf8(&p);
        const OsdFontGlyph *g = osdFindGlyph(font, cp);
        if (g) w += g->xadvance;
    }
    return w;
}

static void osdDrawGlyph(uint16_t *fb_buf, uint32_t stride_px, const OsdFontAtlas *font,
                         const OsdFontGlyph *g, int pen_x, int baseline_y,
                         uint8_t r, uint8_t gcol, uint8_t b, uint8_t global_a) {
    if (!font || !g || g->w == 0 || g->h == 0 || global_a == 0) return;
    const uint8_t *bmp = font->bitmap + g->offset;
    int gx0 = pen_x + g->xoff;
    int gy0 = baseline_y + g->yoff;
    for (int row = 0; row < g->h; row++) {
        int py = gy0 + row;
        if (py < 0 || py >= OSD_HEIGHT) continue;
        const uint8_t *src_row = bmp + row * g->w;
        for (int col = 0; col < g->w; col++) {
            uint8_t cov = src_row[col];
            if (cov < 12) continue;
            osdBlendPixel(fb_buf, stride_px, gx0 + col, py, r, gcol, b, osdMulAlpha(cov, global_a));
        }
    }
}

static void osdDrawTextTrunc(uint16_t *fb_buf, uint32_t stride_px, const OsdFontAtlas *font,
                             int x, int baseline_y, int max_w, const char *text,
                             uint8_t r, uint8_t gcol, uint8_t b, uint8_t global_a) {
    if (!font || !text || !text[0] || max_w <= 0 || global_a == 0) return;

    int total_w = osdMeasureText(font, text);
    bool need_ellipsis = (total_w > max_w);
    const OsdFontGlyph *ell = osdFindGlyph(font, 0x2026u); /* … */
    int ell_w = ell ? ell->xadvance : 10;
    int limit = need_ellipsis ? (max_w - ell_w) : max_w;

    int pen_x = x;
    const char *p = text;
    while (*p) {
        uint16_t cp = osdDecodeUtf8(&p);
        const OsdFontGlyph *g = osdFindGlyph(font, cp);
        if (!g) continue;
        if (pen_x - x + g->xadvance > limit) {
            if (need_ellipsis && ell) {
                osdDrawGlyph(fb_buf, stride_px, font, ell, pen_x, baseline_y, r, gcol, b, global_a);
            }
            break;
        }
        osdDrawGlyph(fb_buf, stride_px, font, g, pen_x, baseline_y, r, gcol, b, global_a);
        pen_x += g->xadvance;
    }
}

/* Consulta el tema actual del sistema Nintendo Switch (Claro u Oscuro) */
static bool osdQuerySystemDarkTheme(void) {
    bool is_dark = true;
    if (R_SUCCEEDED(setsysInitialize())) {
        ColorSetId cs = ColorSetId_Dark;
        if (R_SUCCEEDED(setsysGetColorSetId(&cs))) {
            is_dark = (cs == ColorSetId_Dark);
        }
        setsysExit();
    }
    return is_dark;
}

static void osdRenderNotificationFrame(uint16_t *buf, uint32_t stride_px,
                                       const OsdNotification *n, bool dark_theme,
                                       int x_shift, uint8_t global_a) {
    /* Limpiar buffer completo a transparente */
    for (int y = 0; y < OSD_HEIGHT; y++) {
        memset(buf + (uint32_t)y * stride_px, 0, OSD_WIDTH * sizeof(uint16_t));
    }
    if (global_a == 0) return;

    /* Colores nativos Horizon OS segun tema activo del sistema */
    const uint8_t bg_r  = dark_theme ? 34  : 248;
    const uint8_t bg_g  = dark_theme ? 38  : 250;
    const uint8_t bg_b  = dark_theme ? 46  : 252;
    const uint8_t bg_a  = dark_theme ? 244 : 248;

    const uint8_t brd_r = dark_theme ? 80  : 196;
    const uint8_t brd_g = dark_theme ? 88  : 204;
    const uint8_t brd_b = dark_theme ? 102 : 216;
    const uint8_t brd_a = 232;

    const uint8_t t_r   = dark_theme ? 255 : 24;
    const uint8_t t_g   = dark_theme ? 255 : 28;
    const uint8_t t_b   = dark_theme ? 255 : 36;

    const uint8_t l1_r  = dark_theme ? 232 : 44;
    const uint8_t l1_g  = dark_theme ? 238 : 50;
    const uint8_t l1_b  = dark_theme ? 246 : 62;

    const uint8_t l2_r  = dark_theme ? 168 : 96;
    const uint8_t l2_g  = dark_theme ? 178 : 106;
    const uint8_t l2_b  = dark_theme ? 194 : 122;

    /* Acento semantico Nintendo Switch */
    uint8_t ar = 10, ag = 185, ab = 230; /* Switch Cyan por defecto */
    switch (n->style) {
        case OSD_STYLE_SUCCESS:   ar = 16;  ag = 200; ab = 120; break;
        case OSD_STYLE_INFO:      ar = 32;  ag = 180; ab = 236; break;
        case OSD_STYLE_USB_OK:    ar = 10;  ag = 185; ab = 230; break;
        case OSD_STYLE_USB_ERROR: ar = 236; ag = 44;  ab = 60;  break;
        case OSD_STYLE_USB_EJECT: ar = 238; ag = 156; ab = 28;  break;
    }

    const int card_x = x_shift;
    const int card_y = 0;

    /* Tarjeta principal redondeada estilo notificacion nativa Switch */
    osdDrawRoundedCard(buf, stride_px, card_x, card_y, OSD_WIDTH, OSD_HEIGHT, OSD_CORNER_R,
                       bg_r, bg_g, bg_b, bg_a, brd_r, brd_g, brd_b, brd_a, global_a);

    /* Franja lateral de acento */
    osdFillRectBlend(buf, stride_px, card_x + 4, card_y + 16, 4, OSD_HEIGHT - 32, ar, ag, ab, global_a);

    /* Icono circular izquierdo */
    osdDrawStyleIcon(buf, stride_px, card_x + 42, card_y + OSD_HEIGHT / 2, n->style, ar, ag, ab, global_a);

    /* Textos proporcionales antialiasing */
    const int text_x = card_x + 78;
    const int max_tw = OSD_WIDTH - 96;

    const bool has_l2 = (n->line2[0] != '\0');
    if (has_l2) {
        /* Diseno de 3 lineas (notificaciones USB detalladas) */
        osdDrawTextTrunc(buf, stride_px, &g_osd_font_title, text_x, 30, max_tw, n->title,
                         (n->style == OSD_STYLE_USB_ERROR) ? (dark_theme ? 255 : 210) : t_r,
                         (n->style == OSD_STYLE_USB_ERROR) ? (dark_theme ? 110 : 32)  : t_g,
                         (n->style == OSD_STYLE_USB_ERROR) ? (dark_theme ? 118 : 44)  : t_b,
                         global_a);
        osdDrawTextTrunc(buf, stride_px, &g_osd_font_body, text_x, 54, max_tw, n->line1,
                         l1_r, l1_g, l1_b, global_a);
        osdDrawTextTrunc(buf, stride_px, &g_osd_font_body, text_x, 76, max_tw, n->line2,
                         l2_r, l2_g, l2_b, global_a);

        if (n->show_bar) {
            const int bx = text_x;
            const int by = 88;
            const int bw = max_tw - 4;
            const int bh = 5;
            const uint8_t tr_r = dark_theme ? 62 : 214;
            const uint8_t tr_g = dark_theme ? 70 : 220;
            const uint8_t tr_b = dark_theme ? 84 : 230;
            osdFillRectBlend(buf, stride_px, bx, by, bw, bh, tr_r, tr_g, tr_b, osdMulAlpha(220, global_a));
            uint8_t pct = (n->bar_pct > 100) ? 100 : n->bar_pct;
            int fw = (bw * (int)pct) / 100;
            if (fw < 4 && pct > 0) fw = 4;
            uint8_t fr = ar, fg = ag, fb = ab;
            if (pct >= 95)      { fr = 236; fg = 48;  fb = 64; }
            else if (pct >= 85) { fr = 242; fg = 166; fb = 34; }
            if (fw > 0) {
                osdFillRectBlend(buf, stride_px, bx, by, fw, bh, fr, fg, fb, global_a);
            }
        }
    } else {
        /* Diseno de 2 lineas centrado verticalmente (Arranque / Cartucho XCI) */
        osdDrawTextTrunc(buf, stride_px, &g_osd_font_title, text_x, 44, max_tw, n->title,
                         t_r, t_g, t_b, global_a);
        osdDrawTextTrunc(buf, stride_px, &g_osd_font_body, text_x, 70, max_tw, n->line1,
                         l2_r, l2_g, l2_b, global_a);
    }
}

/* ============================================================================
 * CANAL PRINCIPAL: MOTOR NATIVO DE NOTIFICACIONES GLOBALES DE ULTRAHAND
 * (Mismo sistema que muestra "Ultrahand is started" al encender la consola)
 *   - Archivos JSON atomicos: sdmc:/config/ultrahand/notifications/{App}-{id}.notify
 *   - Iconos 50x50 RGBA8888:  sdmc:/config/ultrahand/assets/notifications/{App}.rgba
 * ============================================================================ */

static uint32_t g_uh_notify_seq = 0;
static bool     g_uh_icons_ready = false;
static int      g_uh_logged_state = -1; /* -1=sin log, 0=inactivo, 1=activo */

static bool osdPathExists(const char *path) {
    struct stat st;
    return (path && stat(path, &st) == 0);
}

static bool osdFileExistsWithMinSize(const char *path, size_t min_size) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return false;
    return S_ISREG(st.st_mode) && (size_t)st.st_size >= min_size;
}

static bool osdFileExistsExactSize(const char *path, size_t exact_size) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return false;
    return S_ISREG(st.st_mode) && (size_t)st.st_size == exact_size;
}

static bool osdIsUltrahandProcessRunning(u64 *out_pid, Result *out_rc) {
    if (out_pid) *out_pid = 0;
    if (out_rc)  *out_rc  = 0;
    if (!hosversionAtLeast(5, 0, 0)) return false;
    u64 pid = 0;
    Result rc = pmdmntGetProcessId(&pid, UH_PROGRAM_ID);
    if (out_pid) *out_pid = pid;
    if (out_rc)  *out_rc  = rc;
    return R_SUCCEEDED(rc) && pid != 0 && pid < 0x100000ULL;
}

static bool osdIsUltrahandInstalledOnBoot(void) {
    return osdPathExists(UH_BOOT2_FLAG_PATH) && osdFileExistsWithMinSize(UH_OVL_PATH, 1024);
}

static bool osdUltrahandConfigNotificationsDisabled(void) {
    FILE *f = fopen(UH_CONFIG_INI_PATH, "rb");
    if (!f) return false;
    char line[256];
    bool disabled = false;
    while (fgets(line, sizeof(line), f)) {
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "notifications", 13) == 0) {
            const char *q = p + 13;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                if (strncmp(q, "false", 5) == 0 || strncmp(q, "FALSE", 5) == 0 ||
                    strncmp(q, "False", 5) == 0 || q[0] == '0') {
                    disabled = true;
                } else {
                    disabled = false;
                }
            }
        }
    }
    fclose(f);
    return disabled;
}

static bool osdIsUltrahandNotifyActive(void) {
    u64 pid = 0;
    Result pid_rc = 0;
    const bool proc_ok = osdIsUltrahandProcessRunning(&pid, &pid_rc);
    const bool ovl_ok  = osdFileExistsWithMinSize(UH_OVL_PATH, 1024);
    const bool flag_ok = osdPathExists(UH_FLAG_PATH);
    const bool cfg_off = osdUltrahandConfigNotificationsDisabled();
    const bool active  = proc_ok && ovl_ok && flag_ok && !cfg_off;

    const int state_now = active ? 1 : 0;
    if (g_uh_logged_state != state_now) {
        g_uh_logged_state = state_now;
        if (active) {
            vgcLog("[SYSMODULE][OSD] Canal Ultrahand activo (PID=%llu, ovlmenu=1, NOTIFICATIONS.flag=1) -> notificaciones globales estilo Ultrahand.",
                   (unsigned long long)pid);
        } else {
            vgcLog("[SYSMODULE][OSD] Canal Ultrahand inactivo (pid_rc=0x%08X pid=%llu ovl=%d flag=%d cfg_off=%d) -> respaldo directo vi:m.",
                   pid_rc, (unsigned long long)pid, ovl_ok ? 1 : 0, flag_ok ? 1 : 0, cfg_off ? 1 : 0);
        }
    }
    return active;
}

/* Mezcla SRC_OVER sobre buffer 50x50 RGBA8888 (alpha recto para iconos Ultrahand) */
static inline void osdBlendPixel8888(uint8_t *px, int x, int y,
                                     uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (x < 0 || x >= UH_ICON_DIM || y < 0 || y >= UH_ICON_DIM || sa == 0) return;
    uint8_t *d = &px[((size_t)y * UH_ICON_DIM + (size_t)x) * 4u];
    if (sa >= 254 || d[3] == 0) {
        d[0] = sr; d[1] = sg; d[2] = sb; d[3] = sa;
        return;
    }
    uint32_t inv_a = 255u - sa;
    uint32_t da_s  = (d[3] * inv_a + 127u) / 255u;
    uint32_t out_a = sa + da_s;
    if (out_a == 0) {
        d[0] = d[1] = d[2] = d[3] = 0;
        return;
    }
    uint32_t out_r = (sr * sa + d[0] * da_s + out_a / 2u) / out_a;
    uint32_t out_g = (sg * sa + d[1] * da_s + out_a / 2u) / out_a;
    uint32_t out_b = (sb * sa + d[2] * da_s + out_a / 2u) / out_a;
    d[0] = (out_r > 255u) ? 255u : (uint8_t)out_r;
    d[1] = (out_g > 255u) ? 255u : (uint8_t)out_g;
    d[2] = (out_b > 255u) ? 255u : (uint8_t)out_b;
    d[3] = (out_a > 255u) ? 255u : (uint8_t)out_a;
}

static void osdIconFillCircle(uint8_t *px, int cx, int cy, int r,
                              uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool sheen) {
    const int r_fp = r * 16;
    for (int y = cy - r - 1; y <= cy + r + 1; y++) {
        if (y < 0 || y >= UH_ICON_DIM) continue;
        int dy = y - cy;
        for (int x = cx - r - 1; x <= cx + r + 1; x++) {
            if (x < 0 || x >= UH_ICON_DIM) continue;
            int dx = x - cx;
            int dist_fp = (int)osdIsqrt32((uint32_t)(dx * dx + dy * dy) * 256u);
            if (dist_fp > r_fp + 16) continue;
            uint8_t cov = (dist_fp <= r_fp) ? 255u : (uint8_t)(((r_fp + 16 - dist_fp) * 255) / 16);
            uint8_t rr = cr, gg = cg, bb = cb;
            if (sheen) {
                /* Sutil degradado superior-izquierdo estilo insignia Nintendo Switch */
                int shade = 255 - ((x + y) * 32) / (2 * UH_ICON_DIM);
                rr = (uint8_t)(((uint32_t)cr * (uint32_t)shade) / 255u);
                gg = (uint8_t)(((uint32_t)cg * (uint32_t)shade) / 255u);
                bb = (uint8_t)(((uint32_t)cb * (uint32_t)shade) / 255u);
            }
            osdBlendPixel8888(px, x, y, rr, gg, bb, osdMulAlpha(ca, cov));
        }
    }
}

static void osdIconFillRect(uint8_t *px, int x0, int y0, int w, int h,
                            uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            osdBlendPixel8888(px, x, y, r, g, b, a);
        }
    }
}

static void osdUltrahandRenderIcon50(uint8_t *px, OsdNotifyStyle style) {
    memset(px, 0, UH_ICON_BYTES);
    uint8_t ar = 10, ag = 185, ab = 230;
    switch (style) {
        case OSD_STYLE_SUCCESS:
        case OSD_STYLE_INFO:      ar = 16;  ag = 200; ab = 120; break;
        case OSD_STYLE_USB_OK:    ar = 10;  ag = 185; ab = 230; break;
        case OSD_STYLE_USB_ERROR: ar = 236; ag = 44;  ab = 60;  break;
        case OSD_STYLE_USB_EJECT: ar = 232; ag = 146; ab = 24;  break;
    }

    const int cx = 25, cy = 25;
    /* Insignia circular principal */
    osdIconFillCircle(px, cx, cy, 22, ar, ag, ab, 255, true);

    if (style == OSD_STYLE_USB_OK || style == OSD_STYLE_USB_EJECT) {
        /* Conector metalico superior del pendrive/SSD USB */
        osdIconFillRect(px, cx - 6, cy - 14, 12, 8, 255, 255, 255, 255);
        osdIconFillRect(px, cx - 4, cy - 12, 3, 3, ar, ag, ab, 255);
        osdIconFillRect(px, cx + 1, cy - 12, 3, 3, ar, ag, ab, 255);
        /* Cuerpo de la unidad USB */
        osdIconFillRect(px, cx - 9, cy - 6, 18, 18, 255, 255, 255, 255);
        osdIconFillRect(px, cx - 6, cy + 12, 12, 3, 255, 255, 255, 255);

        if (style == OSD_STYLE_USB_OK) {
            osdIconFillRect(px, cx - 4, cy + 1, 8, 3, ar, ag, ab, 255);
            /* Punto verde esmeralda de conectado con halo oscuro */
            osdIconFillCircle(px, cx + 14, cy + 14, 8, 16, 40, 52, 255, false);
            osdIconFillCircle(px, cx + 14, cy + 14, 6, 20, 220, 125, 255, false);
        } else {
            /* Barra diagonal de desconexion sobre el icono USB */
            for (int d = -12; d <= 12; d++) {
                osdIconFillRect(px, cx + d - 2, cy + d - 2, 4, 4, ar, ag, ab, 255);
            }
            osdIconFillCircle(px, cx + 14, cy + 14, 7, 56, 38, 14, 255, false);
            osdIconFillCircle(px, cx + 14, cy + 14, 5, 245, 168, 42, 255, false);
        }
    } else if (style == OSD_STYLE_USB_ERROR) {
        /* Signo de exclamacion de error / formato incompatible */
        osdIconFillRect(px, cx - 3, cy - 13, 6, 16, 255, 255, 255, 255);
        osdIconFillCircle(px, cx, cy + 10, 3, 255, 255, 255, 255, false);
    } else {
        /* Icono de cartucho Nintendo Switch */
        osdIconFillRect(px, cx - 10, cy - 13, 20, 26, 255, 255, 255, 255);
        osdIconFillRect(px, cx + 6, cy - 13, 4, 4, ar, ag, ab, 255);
        osdIconFillRect(px, cx - 7, cy - 6, 14, 14, ar, ag, ab, 255);
        osdIconFillRect(px, cx - 5, cy - 2, 10, 3, 255, 255, 255, 255);
        osdIconFillRect(px, cx - 5, cy + 3, 7, 3, 255, 255, 255, 255);
    }
}

static void osdUltrahandEnsureDirs(void) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/ultrahand", 0777);
    mkdir(UH_NOTIFY_DIR, 0777);
    mkdir("sdmc:/config/ultrahand/assets", 0777);
    mkdir(UH_ASSETS_DIR, 0777);
}

static void osdUltrahandEnsureIcons(void) {
    osdUltrahandEnsureDirs();

    static const struct {
        const char    *name;
        OsdNotifyStyle style;
    } kIcons[4] = {
        { "VgcUsbOk",    OSD_STYLE_USB_OK    },
        { "VgcUsbErr",   OSD_STYLE_USB_ERROR },
        { "VgcUsbEject", OSD_STYLE_USB_EJECT },
        { "VgcSys",      OSD_STYLE_SUCCESS   }
    };

    uint8_t *buf = NULL;
    bool all_ok = true;

    for (int i = 0; i < 4; i++) {
        char dst[128], tmp[128];
        snprintf(dst, sizeof(dst), "%s/%s.rgba", UH_ASSETS_DIR, kIcons[i].name);
        if (osdFileExistsExactSize(dst, UH_ICON_BYTES)) {
            continue;
        }
        if (!buf) {
            buf = (uint8_t *)malloc(UH_ICON_BYTES);
            if (!buf) {
                all_ok = false;
                break;
            }
        }
        osdUltrahandRenderIcon50(buf, kIcons[i].style);
        snprintf(tmp, sizeof(tmp), "%s/%s.rgba.tmp", UH_ASSETS_DIR, kIcons[i].name);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            size_t wr = fwrite(buf, 1, UH_ICON_BYTES, f);
            fflush(f);
            fclose(f);
            if (wr == UH_ICON_BYTES) {
                remove(dst);
                if (rename(tmp, dst) != 0) {
                    remove(tmp);
                    all_ok = false;
                }
            } else {
                remove(tmp);
                all_ok = false;
            }
        } else {
            all_ok = false;
        }
    }

    if (buf) free(buf);
    g_uh_icons_ready = all_ok;
}

static void osdUltrahandCleanupMatching(const char *prefix, bool remove_notify, bool remove_tmp) {
    DIR *dir = opendir(UH_NOTIFY_DIR);
    if (!dir) return;
    const size_t plen = prefix ? strlen(prefix) : 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        const char *name = ent->d_name;
        if (name[0] == '.') continue;
        if (plen > 0 && strncmp(name, prefix, plen) != 0) continue;
        size_t len = strlen(name);
        bool match = false;
        if (remove_tmp && len > 4 && strcmp(name + len - 4, ".tmp") == 0) {
            match = true;
        }
        if (remove_notify && len > 7 && strcmp(name + len - 7, ".notify") == 0) {
            match = true;
        }
        if (match) {
            char full[256];
            snprintf(full, sizeof(full), "%s/%s", UH_NOTIFY_DIR, name);
            remove(full);
        }
    }
    closedir(dir);
}

static void osdUltrahandCleanupTempFiles(void) {
    /* Al arrancar, purgar tanto .tmp como cualquier Vgc*.notify rezagado de una sesion anterior */
    osdUltrahandCleanupMatching("Vgc", true, true);
}

static void osdUltrahandCleanupUsbPending(void) {
    /* Garantizar como maximo 1 notificacion USB pendiente en Ultrahand (jamas acumular cola) */
    osdUltrahandCleanupMatching("VgcUsb", true, true);
}

static void osdJsonEscape(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    size_t w = 0;
    if (src) {
        for (const unsigned char *p = (const unsigned char *)src; *p != '\0'; p++) {
            unsigned char c = *p;
            if (c == '"' || c == '\\') {
                if (w + 2 >= dst_sz) break;
                dst[w++] = '\\';
                dst[w++] = (char)c;
            } else if (c < 0x20u) {
                if (w + 1 >= dst_sz) break;
                dst[w++] = ' ';
            } else {
                if (w + 1 >= dst_sz) break;
                dst[w++] = (char)c;
            }
        }
    }
    dst[w] = '\0';
}

static bool osdUltrahandSend(const OsdNotification *notif) {
    if (!notif) return false;
    if (!g_uh_icons_ready) {
        osdUltrahandEnsureIcons();
    } else {
        osdUltrahandEnsureDirs();
    }

    const char *app_id = "VgcSys";
    int priority = 25;
    int font_size = 22;
    switch (notif->style) {
        case OSD_STYLE_USB_OK:
            app_id    = "VgcUsbOk";
            priority  = 30;
            font_size = 20;
            break;
        case OSD_STYLE_USB_ERROR:
            app_id    = "VgcUsbErr";
            priority  = 35;
            font_size = 20;
            break;
        case OSD_STYLE_USB_EJECT:
            app_id    = "VgcUsbEject";
            priority  = 30;
            font_size = 22;
            break;
        case OSD_STYLE_SUCCESS:
        case OSD_STYLE_INFO:
        default:
            app_id    = "VgcSys";
            priority  = 25;
            font_size = 22;
            break;
    }

    uint32_t dur_ms = notif->duration_ms;
    if (dur_ms < 1500)  dur_ms = 4000;
    if (dur_ms > 15000) dur_ms = 15000;

    char raw_body[256];
    if (notif->line1[0] != '\0' && notif->line2[0] != '\0') {
        if (notif->style == OSD_STYLE_USB_OK) {
            snprintf(raw_body, sizeof(raw_body), "%s | %s", notif->line1, notif->line2);
        } else {
            snprintf(raw_body, sizeof(raw_body), "%s - %s", notif->line1, notif->line2);
        }
    } else if (notif->line1[0] != '\0') {
        snprintf(raw_body, sizeof(raw_body), "%s", notif->line1);
    } else if (notif->line2[0] != '\0') {
        snprintf(raw_body, sizeof(raw_body), "%s", notif->line2);
    } else {
        snprintf(raw_body, sizeof(raw_body), "%s", notif->title[0] ? notif->title : "StratosNX XCI Loader");
    }

    char esc_title[200];
    char esc_body[520];
    osdJsonEscape(notif->title, esc_title, sizeof(esc_title));
    osdJsonEscape(raw_body, esc_body, sizeof(esc_body));

    char json[800];
    int json_len = snprintf(json, sizeof(json),
        "{\"title\":\"%s\",\"text\":\"%s\",\"font_size\":%d,\"priority\":%d,"
        "\"duration\":%u,\"alignment\":\"left\",\"split_type\":\"word\",\"show_time\":\"false\"}",
        esc_title, esc_body, font_size, priority, (unsigned)dur_ms);
    if (json_len <= 0 || (size_t)json_len >= sizeof(json)) {
        return false;
    }

    /* Si es una notificacion de estado USB, reemplazar cualquier VgcUsb*.notify previa sin consumir
     * para impedir colas acumuladas cuando Ultrahand esta pausado o la pantalla apagada. */
    if (notif->style == OSD_STYLE_USB_OK ||
        notif->style == OSD_STYLE_USB_ERROR ||
        notif->style == OSD_STYLE_USB_EJECT) {
        osdUltrahandCleanupUsbPending();
    }

    const uint32_t seq = ++g_uh_notify_seq;
    const u64 tick = armGetSystemTick();
    char tmp_path[160];
    char dst_path[160];
    snprintf(tmp_path, sizeof(tmp_path), "%s/%s-%u_%llu.tmp",
             UH_NOTIFY_DIR, app_id, (unsigned)seq, (unsigned long long)tick);
    snprintf(dst_path, sizeof(dst_path), "%s/%s-%u_%llu.notify",
             UH_NOTIFY_DIR, app_id, (unsigned)seq, (unsigned long long)tick);

    for (int attempt = 0; attempt < 8; attempt++) {
        FILE *f = fopen(tmp_path, "wb");
        if (f) {
            size_t wr = fwrite(json, 1, (size_t)json_len, f);
            fflush(f);
            fclose(f);
            if (wr == (size_t)json_len) {
                if (rename(tmp_path, dst_path) == 0) {
                    vgcLog("[SYSMODULE][OSD][ULTRAHAND] Notificacion enviada -> '%s-%u' (style=%d, dur=%ums): '%s' | '%s'",
                           app_id, (unsigned)seq, (int)notif->style, (unsigned)dur_ms, notif->title, raw_body);
                    return true;
                }
            }
            remove(tmp_path);
        }
        svcSleepThread(20000000ULL); /* 20 ms */
    }

    vgcLog("[SYSMODULE][OSD][ULTRAHAND][WARN] No se pudo escribir '%s' tras 8 reintentos.", dst_path);
    return false;
}

/* ============================================================================
 * CANAL DE RESPALDO: CAPA GESTIONADA DIRECTA vi:m + nvdrv:s
 * (Usado automaticamente solo si Ultrahand no esta ejecutandose o API desactivada)
 * ============================================================================ */

/* Comando 6000 de IManagerDisplayService: AddToLayerStack(ViLayerStack stack, u64 layer_id) */
static Result osdViAddToLayerStack(ViLayer *layer, ViLayerStack stack) {
    const struct {
        u32 stack;
        u32 pad;
        u64 layer_id;
    } in = { (u32)stack, 0, layer->layer_id };
    return serviceDispatchIn(viGetSession_IManagerDisplayService(), 6000, in);
}

static void osdWaitFrame(Event *vsync_event, bool has_vsync) {
    if (has_vsync) {
        if (R_SUCCEEDED(eventWait(vsync_event, 25000000ULL))) {
            return;
        }
    }
    svcSleepThread(16666667ULL);
}

static bool osdShowNotificationDirectVi(const OsdNotification *notif,
                                        OsdPollCallback poll_cb,
                                        OsdHasPendingCallback has_pending_cb) {
    if (!notif) return false;

    const bool dark_theme = osdQuerySystemDarkTheme();

    ViDisplay display;
    ViLayer layer;
    NWindow win;
    Framebuffer fb;
    Event vsync_event;

    memset(&display, 0, sizeof(display));
    memset(&layer, 0, sizeof(layer));
    memset(&win, 0, sizeof(win));
    memset(&fb, 0, sizeof(fb));
    memset(&vsync_event, 0, sizeof(vsync_event));

    Result rc = viInitialize(ViServiceType_Manager);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] viInitialize(Manager) fallo: 0x%08X", rc);
        return false;
    }

    rc = viOpenDefaultDisplay(&display);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] viOpenDefaultDisplay fallo: 0x%08X", rc);
        viExit();
        return false;
    }

    bool has_vsync = R_SUCCEEDED(viGetDisplayVsyncEvent(&display, &vsync_event));

    __nx_vi_layer_id = 0;
    rc = viCreateManagedLayer(&display, (ViLayerFlags)0, 0, &__nx_vi_layer_id);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] viCreateManagedLayer fallo: 0x%08X", rc);
        if (has_vsync) eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = viCreateLayer(&display, &layer);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] viCreateLayer fallo: 0x%08X", rc);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        if (has_vsync) eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    Result sc_rc = viSetLayerScalingMode(&layer, ViScalingMode_FitToLayer);

    s32 max_z = 0;
    Result zmax_rc = viGetZOrderCountMax(&display, &max_z);
    Result setz_rc = (R_SUCCEEDED(zmax_rc) && max_z > 0)
                   ? viSetLayerZ(&layer, max_z)
                   : viSetLayerZ(&layer, 100);

    const ViLayerStack stacks[] = {
        ViLayerStack_Default,
        ViLayerStack_Screenshot,
        ViLayerStack_Recording,
        ViLayerStack_Arbitrary,
        ViLayerStack_LastFrame,
        ViLayerStack_Null,
        ViLayerStack_ApplicationForDebug,
        ViLayerStack_Lcd
    };
    Result stack0_rc = 0;
    for (size_t i = 0; i < sizeof(stacks) / sizeof(stacks[0]); i++) {
        Result st_rc = osdViAddToLayerStack(&layer, stacks[i]);
        if (i == 0) stack0_rc = st_rc;
    }

    Result sz_rc  = viSetLayerSize(&layer, OSD_WIDTH, OSD_HEIGHT);
    Result pos_rc = viSetLayerPosition(&layer, 24.0f, 24.0f);

    rc = nwindowCreateFromLayer(&win, &layer);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] nwindowCreateFromLayer fallo: 0x%08X", rc);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        if (has_vsync) eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = framebufferCreate(&fb, &win, OSD_WIDTH, OSD_HEIGHT, PIXEL_FORMAT_RGBA_4444, 2);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] framebufferCreate fallo: 0x%08X", rc);
        nwindowClose(&win);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        if (has_vsync) eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = framebufferMakeLinear(&fb);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD][VI] framebufferMakeLinear fallo: 0x%08X", rc);
        framebufferClose(&fb);
        nwindowClose(&win);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        if (has_vsync) eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    /* 1. Animacion suave de entrada (slide-in + fade-in estilo Switch, 8 pasos ~135 ms) */
    static const int kInShift[8]   = { -120, -82, -52, -30, -16, -7, -2, 0 };
    static const uint8_t kInAlpha[8] = { 48, 92, 138, 178, 212, 234, 248, 255 };
    bool fb_ok = false;
    for (int f = 0; f < 8; f++) {
        u32 stride_bytes = 0;
        uint16_t *buf = (uint16_t *)framebufferBegin(&fb, &stride_bytes);
        if (buf) {
            fb_ok = true;
            osdRenderNotificationFrame(buf, stride_bytes / sizeof(uint16_t), notif, dark_theme, kInShift[f], kInAlpha[f]);
            framebufferEnd(&fb);
        }
        osdWaitFrame(&vsync_event, has_vsync);
    }

    /* Asegurar ambos buffers del swapchain con el fotograma final nitido */
    {
        u32 stride_bytes = 0;
        uint16_t *buf = (uint16_t *)framebufferBegin(&fb, &stride_bytes);
        if (buf) {
            fb_ok = true;
            osdRenderNotificationFrame(buf, stride_bytes / sizeof(uint16_t), notif, dark_theme, 0, 255);
            framebufferEnd(&fb);
        }
    }

    vgcLog("[SYSMODULE][OSD][VI] Notificacion directa (%s, style=%d, lid=%llu max_z=%d sc=0x%X z=0x%X st0=0x%X sz=0x%X pos=0x%X fb=%d): '%s' | '%s' | '%s'",
           dark_theme ? "Oscuro" : "Claro", (int)notif->style, (unsigned long long)layer.layer_id,
           (int)max_z, sc_rc, setz_rc, stack0_rc, sz_rc, pos_rc, fb_ok ? 1 : 0,
           notif->title, notif->line1, notif->line2);

    /* 2. Espera visible sin bloquear polling de comandos XCI ni nuevos eventos USB */
    const uint32_t dur_ms = (notif->duration_ms >= 1000) ? notif->duration_ms : 2500;
    const uint32_t min_ms = (notif->min_hold_ms > 0 && notif->min_hold_ms < dur_ms) ? notif->min_hold_ms : 1400;
    uint32_t elapsed = 0;
    while (elapsed < dur_ms) {
        if (poll_cb) {
            poll_cb();
        }
        if (has_pending_cb && elapsed >= min_ms && has_pending_cb()) {
            break;
        }
        svcSleepThread(25000000ULL); /* 25 ms */
        elapsed += 25;
    }

    /* 3. Animacion suave de salida (slide-out + fade-out, 6 pasos ~100 ms) */
    static const int kOutShift[6]     = { -8, -24, -48, -78, -110, -140 };
    static const uint8_t kOutAlpha[6] = { 220, 172, 120, 72, 32, 0 };
    for (int f = 0; f < 6; f++) {
        u32 stride_bytes = 0;
        uint16_t *buf = (uint16_t *)framebufferBegin(&fb, &stride_bytes);
        if (buf) {
            osdRenderNotificationFrame(buf, stride_bytes / sizeof(uint16_t), notif, dark_theme, kOutShift[f], kOutAlpha[f]);
            framebufferEnd(&fb);
        }
        osdWaitFrame(&vsync_event, has_vsync);
    }

    framebufferClose(&fb);
    nwindowClose(&win);
    viDestroyManagedLayer(&layer);
    __nx_vi_layer_id = 0;
    if (has_vsync) eventClose(&vsync_event);
    viCloseDisplay(&display);
    viExit();

    return true;
}

/*
 * Punto unico de despacho de notificaciones globales del sistema:
 *   1) Si Ultrahand esta ejecutandose con notificaciones activas, usa el mismo motor
 *      nativo de notificaciones de Ultrahand (estilo "Ultrahand is started", visible
 *      en cualquier pantalla sin conflictos de capa vi:m).
 *   2) En caso contrario, usa la capa gestionada directa vi:m como respaldo.
 */
static bool osdShowNotification(const OsdNotification *notif,
                                OsdPollCallback poll_cb,
                                OsdHasPendingCallback has_pending_cb) {
    if (!notif) return false;
    if (osdIsUltrahandNotifyActive()) {
        if (osdUltrahandSend(notif)) {
            return true;
        }
    }
    return osdShowNotificationDirectVi(notif, poll_cb, has_pending_cb);
}

#endif /* OSD_BANNER_H */
