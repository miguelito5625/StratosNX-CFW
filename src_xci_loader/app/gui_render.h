/*
 * gui_render.h — Motor grafico 1280x720 RGBA8888 para StratosNX XCI Loader v3.0 (Virtual GameCard)
 * Renderiza Galeria de Caratulas (4x2), Hero Cover 216x216, Vista Tecnica HFS0/NCA,
 * reescalado bilineal / area-average de alta nitidez y controles tactiles/mando.
 */
#ifndef GUI_RENDER_H
#define GUI_RENDER_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define GUI_WIDTH        1280
#define GUI_HEIGHT       720
#define COVER_SIZE       256   /* Resolucion nativa de icon_*.dat en Nintendo Switch */
#define GRID_COVER_SIZE  168   /* Caratula en tarjeta de la Galeria 4x2 */
#define HERO_COVER_SIZE  216   /* Caratula destacada en panel derecho */
#define LIST_COVER_SIZE  180   /* Caratula en ficha tecnica clasica */
#define THUMB_SIZE       48    /* Miniatura en lista lateral */

#ifndef RGBA8
#define RGBA8(r, g, b, a) ( ((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r) )
#endif

/* Paleta StratosNX Dark / Nintendo Switch UI */
#define COL_BG_TOP         RGBA8( 15,  20,  32, 255)
#define COL_BG_BOTTOM      RGBA8(  9,  12,  20, 255)
#define COL_HEADER_BG      RGBA8( 20,  26,  40, 255)
#define COL_FOOTER_BG      RGBA8( 16,  21,  32, 255)
#define COL_PANEL_BG       RGBA8( 21,  28,  42, 255)
#define COL_PANEL_ALT      RGBA8( 27,  36,  54, 255)
#define COL_CARD_BG        RGBA8( 28,  37,  54, 255)
#define COL_CARD_SEL       RGBA8( 36,  58,  90, 255)
#define COL_CARD_MOUNTED   RGBA8( 20,  56,  44, 255)
#define COL_BORDER         RGBA8( 46,  62,  90, 255)
#define COL_ACCENT_CYAN    RGBA8(  0, 214, 255, 255)
#define COL_ACCENT_CYAN_D  RGBA8( 14,  62,  82, 255)
#define COL_ACCENT_BLUE    RGBA8( 45, 136, 255, 255)
#define COL_ACCENT_GOLD    RGBA8(255, 196,  46, 255)
#define COL_ACCENT_GREEN   RGBA8( 34, 220, 124, 255)
#define COL_ACCENT_GREEN_D RGBA8( 18,  74,  48, 255)
#define COL_ACCENT_RED     RGBA8(245,  75,  85, 255)
#define COL_ACCENT_RED_D   RGBA8( 84,  24,  34, 255)
#define COL_ACCENT_ORANGE  RGBA8(255, 148,  42, 255)
#define COL_ACCENT_ORANGE_D RGBA8( 84,  40,  10, 255)
#define COL_TEXT_WHITE     RGBA8(246, 249, 255, 255)
#define COL_TEXT_LIGHT     RGBA8(194, 208, 228, 255)
#define COL_TEXT_MUTED     RGBA8(126, 144, 172, 255)
#define COL_TEXT_DARK      RGBA8( 12,  16,  24, 255)

/* Fuente bitmap 8x8 ASCII completa (caracteres 32..126) */
static const uint8_t g_gui_font8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 32 ' ' */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, /* 33 '!' */
    {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, /* 34 '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, /* 35 '#' */
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, /* 36 '$' */
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00}, /* 37 '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, /* 38 '&' */
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, /* 39 '\'' */
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, /* 40 '(' */
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, /* 41 ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* 42 '*' */
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, /* 43 '+' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, /* 44 ',' */
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, /* 45 '-' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* 46 '.' */
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, /* 47 '/' */
    {0x7C,0xC6,0xCE,0xDE,0xF6,0xE6,0x7C,0x00}, /* 48 '0' */
    {0x18,0x38,0x78,0x18,0x18,0x18,0x7E,0x00}, /* 49 '1' */
    {0x7C,0xC6,0x06,0x1C,0x30,0x66,0xFE,0x00}, /* 50 '2' */
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, /* 51 '3' */
    {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x1E,0x00}, /* 52 '4' */
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, /* 53 '5' */
    {0x38,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, /* 54 '6' */
    {0xFE,0xC6,0x0C,0x18,0x30,0x30,0x30,0x00}, /* 55 '7' */
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, /* 56 '8' */
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, /* 57 '9' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, /* 58 ':' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, /* 59 ';' */
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, /* 60 '<' */
    {0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00}, /* 61 '=' */
    {0x60,0x30,0x18,0x0C,0x18,0x30,0x60,0x00}, /* 62 '>' */
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, /* 63 '?' */
    {0x7C,0xC6,0xDE,0xDE,0xDE,0xC0,0x78,0x00}, /* 64 '@' */
    {0x38,0x6C,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 65 'A' */
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00}, /* 66 'B' */
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00}, /* 67 'C' */
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00}, /* 68 'D' */
    {0xFE,0x62,0x68,0x78,0x68,0x62,0xFE,0x00}, /* 69 'E' */
    {0xFE,0x62,0x68,0x78,0x68,0x60,0xF0,0x00}, /* 70 'F' */
    {0x3C,0x66,0xC0,0xC0,0xCE,0x66,0x3E,0x00}, /* 71 'G' */
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 72 'H' */
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 73 'I' */
    {0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00}, /* 74 'J' */
    {0xE6,0x66,0x6C,0x78,0x6C,0x66,0xE6,0x00}, /* 75 'K' */
    {0xF0,0x60,0x60,0x60,0x62,0x66,0xFE,0x00}, /* 76 'L' */
    {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0x00}, /* 77 'M' */
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, /* 78 'N' */
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 79 'O' */
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00}, /* 80 'P' */
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x0E}, /* 81 'Q' */
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0xE6,0x00}, /* 82 'R' */
    {0x7C,0xC6,0x60,0x38,0x0C,0xC6,0x7C,0x00}, /* 83 'S' */
    {0x7E,0x7E,0x5A,0x18,0x18,0x18,0x3C,0x00}, /* 84 'T' */
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 85 'U' */
    {0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x00}, /* 86 'V' */
    {0xC6,0xC6,0xD6,0xFE,0xFE,0xEE,0xC6,0x00}, /* 87 'W' */
    {0xC6,0xC6,0x6C,0x38,0x6C,0xC6,0xC6,0x00}, /* 88 'X' */
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x3C,0x00}, /* 89 'Y' */
    {0xFE,0xC6,0x8C,0x18,0x32,0x66,0xFE,0x00}, /* 90 'Z' */
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, /* 91 '[' */
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, /* 92 '\\' */
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* 93 ']' */
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, /* 94 '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, /* 95 '_' */
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, /* 96 '`' */
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00}, /* 97 'a' */
    {0xE0,0x60,0x7C,0x66,0x66,0x66,0xDC,0x00}, /* 98 'b' */
    {0x00,0x00,0x78,0xCC,0xC0,0xCC,0x78,0x00}, /* 99 'c' */
    {0x1C,0x0C,0x7C,0xCC,0xCC,0xCC,0x76,0x00}, /* 100 'd' */
    {0x00,0x00,0x78,0xCC,0xFC,0xC0,0x78,0x00}, /* 101 'e' */
    {0x38,0x6C,0x60,0xF8,0x60,0x60,0xF0,0x00}, /* 102 'f' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x78}, /* 103 'g' */
    {0xE0,0x60,0x6C,0x76,0x66,0x66,0xE6,0x00}, /* 104 'h' */
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, /* 105 'i' */
    {0x06,0x00,0x0E,0x06,0x06,0x66,0x66,0x3C}, /* 106 'j' */
    {0xE0,0x60,0x66,0x6C,0x78,0x6C,0xE6,0x00}, /* 107 'k' */
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 108 'l' */
    {0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xC6,0x00}, /* 109 'm' */
    {0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x00}, /* 110 'n' */
    {0x00,0x00,0x78,0xCC,0xCC,0xCC,0x78,0x00}, /* 111 'o' */
    {0x00,0x00,0xDC,0x66,0x66,0x7C,0x60,0xF0}, /* 112 'p' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x1E}, /* 113 'q' */
    {0x00,0x00,0xDC,0x76,0x62,0x60,0xF0,0x00}, /* 114 'r' */
    {0x00,0x00,0x7C,0xC0,0x78,0x0C,0xF8,0x00}, /* 115 's' */
    {0x10,0x30,0x7C,0x30,0x30,0x34,0x18,0x00}, /* 116 't' */
    {0x00,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00}, /* 117 'u' */
    {0x00,0x00,0xCC,0xCC,0xCC,0x78,0x30,0x00}, /* 118 'v' */
    {0x00,0x00,0xC6,0xD6,0xD6,0xFE,0x6C,0x00}, /* 119 'w' */
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00}, /* 120 'x' */
    {0x00,0x00,0xCC,0xCC,0xCC,0x7C,0x0C,0x78}, /* 121 'y' */
    {0x00,0x00,0xFC,0x98,0x30,0x64,0xFC,0x00}, /* 122 'z' */
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, /* 123 '{' */
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, /* 124 '|' */
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, /* 125 '}' */
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}  /* 126 '~' */
};

static inline void guiPutPixel(uint32_t *fb, uint32_t stride_px, int x, int y, uint32_t color) {
    if ((unsigned)x < GUI_WIDTH && (unsigned)y < GUI_HEIGHT) {
        fb[y * stride_px + x] = color;
    }
}

static void guiFillRect(uint32_t *fb, uint32_t stride_px, int x0, int y0, int w, int h, uint32_t color) {
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > GUI_WIDTH)  w = GUI_WIDTH - x0;
    if (y0 + h > GUI_HEIGHT) h = GUI_HEIGHT - y0;
    if (w <= 0 || h <= 0) return;

    for (int y = y0; y < y0 + h; y++) {
        uint32_t *row = &fb[y * stride_px + x0];
        for (int x = 0; x < w; x++) {
            row[x] = color;
        }
    }
}

static void guiFillVerticalGradient(uint32_t *fb, uint32_t stride_px, int x0, int y0, int w, int h, uint32_t top_col, uint32_t bot_col) {
    if (w <= 0 || h <= 0) return;
    int r0 = (int)(top_col & 0xFF), g0 = (int)((top_col >> 8) & 0xFF), b0 = (int)((top_col >> 16) & 0xFF);
    int r1 = (int)(bot_col & 0xFF), g1 = (int)((bot_col >> 8) & 0xFF), b1 = (int)((bot_col >> 16) & 0xFF);
    int denom = (h > 1) ? (h - 1) : 1;
    for (int y = 0; y < h; y++) {
        int r = r0 + ((r1 - r0) * y) / denom;
        int g = g0 + ((g1 - g0) * y) / denom;
        int b = b0 + ((b1 - b0) * y) / denom;
        guiFillRect(fb, stride_px, x0, y0 + y, w, 1, RGBA8(r, g, b, 255));
    }
}

static void guiFillRoundedRect(uint32_t *fb, uint32_t stride_px, int x0, int y0, int w, int h, int r, uint32_t color) {
    if (r <= 0) {
        guiFillRect(fb, stride_px, x0, y0, w, h, color);
        return;
    }
    for (int y = 0; y < h; y++) {
        int dy = 0;
        if (y < r) dy = r - 1 - y;
        else if (y >= h - r) dy = y - (h - r);

        int inset = 0;
        if (dy > 0) {
            while ((r - inset - 1) * (r - inset - 1) + dy * dy > r * r && inset < r) {
                inset++;
            }
        }
        guiFillRect(fb, stride_px, x0 + inset, y0 + y, w - 2 * inset, 1, color);
    }
}

static void guiDrawRectBorder(uint32_t *fb, uint32_t stride_px, int x0, int y0, int w, int h, int thickness, uint32_t color) {
    guiFillRect(fb, stride_px, x0, y0, w, thickness, color);
    guiFillRect(fb, stride_px, x0, y0 + h - thickness, w, thickness, color);
    guiFillRect(fb, stride_px, x0, y0 + thickness, thickness, h - 2 * thickness, color);
    guiFillRect(fb, stride_px, x0 + w - thickness, y0 + thickness, thickness, h - 2 * thickness, color);
}

static void guiDrawChar(uint32_t *fb, uint32_t stride_px, int x0, int y0, char c, int scale, uint32_t fg) {
    unsigned char uc = (unsigned char)c;
    if (uc < 32 || uc > 126) uc = '?';
    const uint8_t *glyph = g_gui_font8x8[uc - 32];

    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        if (!bits) continue;
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                int px = x0 + col * scale;
                int py = y0 + row * scale;
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        guiPutPixel(fb, stride_px, px + sx, py + sy, fg);
                    }
                }
            }
        }
    }
}

static void guiDrawText(uint32_t *fb, uint32_t stride_px, int x, int y, const char *text, int scale, uint32_t fg) {
    if (!text) return;
    int cur_x = x;
    int step = 8 * scale + (scale > 1 ? 1 : 0);
    while (*text) {
        guiDrawChar(fb, stride_px, cur_x, y, *text, scale, fg);
        cur_x += step;
        text++;
    }
}

static int guiMeasureText(const char *text, int scale) {
    if (!text) return 0;
    int step = 8 * scale + (scale > 1 ? 1 : 0);
    return (int)strlen(text) * step;
}

static void guiDrawTextTrunc(uint32_t *fb, uint32_t stride_px, int x, int y, const char *text, int scale, int max_width_px, uint32_t fg) {
    if (!text || max_width_px <= 0) return;
    int step = 8 * scale + (scale > 1 ? 1 : 0);
    int max_chars = max_width_px / step;
    if (max_chars <= 0) return;

    int len = (int)strlen(text);
    if (len <= max_chars) {
        guiDrawText(fb, stride_px, x, y, text, scale, fg);
        return;
    }

    char buf[256];
    if (max_chars >= (int)sizeof(buf)) max_chars = (int)sizeof(buf) - 1;
    if (max_chars > 3) {
        memcpy(buf, text, (size_t)(max_chars - 3));
        buf[max_chars - 3] = '.';
        buf[max_chars - 2] = '.';
        buf[max_chars - 1] = '.';
        buf[max_chars] = '\0';
    } else {
        memcpy(buf, text, (size_t)max_chars);
        buf[max_chars] = '\0';
    }
    guiDrawText(fb, stride_px, x, y, buf, scale, fg);
}

/* Dibuja texto envuelto en hasta 2 lineas (con opcion de centrado horizontal dentro de max_width_px) */
static void guiDrawTextWrapped2(uint32_t *fb, uint32_t stride_px, int x, int y, const char *text, int scale, int max_width_px, int line_gap, bool center, uint32_t fg) {
    if (!text || max_width_px <= 0) return;
    int step = 8 * scale + (scale > 1 ? 1 : 0);
    int chars_per_line = max_width_px / step;
    if (chars_per_line < 4) chars_per_line = 4;

    int len = (int)strlen(text);
    if (len <= chars_per_line) {
        int dx = x;
        if (center) {
            int tw = guiMeasureText(text, scale);
            if (tw < max_width_px) dx = x + (max_width_px - tw) / 2;
        }
        guiDrawText(fb, stride_px, dx, y, text, scale, fg);
        return;
    }

    int split_pos = chars_per_line;
    while (split_pos > chars_per_line / 2 && text[split_pos] != ' ') {
        split_pos--;
    }
    if (split_pos <= chars_per_line / 2) {
        split_pos = chars_per_line;
    }

    char line1[128];
    if (split_pos >= (int)sizeof(line1)) split_pos = (int)sizeof(line1) - 1;
    memcpy(line1, text, (size_t)split_pos);
    line1[split_pos] = '\0';

    const char *line2 = text + split_pos;
    while (*line2 == ' ') line2++;

    int dx1 = x;
    if (center) {
        int tw1 = guiMeasureText(line1, scale);
        if (tw1 < max_width_px) dx1 = x + (max_width_px - tw1) / 2;
    }
    guiDrawText(fb, stride_px, dx1, y, line1, scale, fg);

    if (*line2) {
        int dx2 = x;
        if (center) {
            int l2len = (int)strlen(line2);
            int draw_chars = (l2len > chars_per_line) ? chars_per_line : l2len;
            int tw2 = draw_chars * step;
            if (tw2 < max_width_px) dx2 = x + (max_width_px - tw2) / 2;
        }
        guiDrawTextTrunc(fb, stride_px, dx2, y + 8 * scale + line_gap, line2, scale, max_width_px, fg);
    }
}

static void guiDrawBadge(uint32_t *fb, uint32_t stride_px, int x, int y, const char *label, uint32_t bg_col, uint32_t fg_col) {
    int tw = guiMeasureText(label, 1);
    int bw = tw + 14;
    int bh = 18;
    guiFillRoundedRect(fb, stride_px, x, y, bw, bh, 4, bg_col);
    guiDrawText(fb, stride_px, x + 7, y + 5, label, 1, fg_col);
}

/* Mini icono pixel-art de tarjeta microSD (10x12 px) */
static void guiDrawMiniSdIcon(uint32_t *fb, uint32_t stride_px, int x, int y, uint32_t fg_col) {
    static const uint16_t sd_rows[12] = {
        0x01F8, /* .######... */
        0x03FC, /* ########.. */
        0x0354, /* ##.#.#.#.. (contactos) */
        0x0354, /* ##.#.#.#.. */
        0x03FE, /* #########. */
        0x03FF, /* ########## */
        0x03FF, /* ########## */
        0x01FF, /* .######### (muesca) */
        0x03FF, /* ########## */
        0x03FF, /* ########## */
        0x03FF, /* ########## */
        0x01FE  /* .########. */
    };
    for (int r = 0; r < 12; r++) {
        uint16_t bits = sd_rows[r];
        for (int c = 0; c < 10; c++) {
            if (bits & (1u << (9 - c))) {
                guiPutPixel(fb, stride_px, x + c, y + r, fg_col);
            }
        }
    }
}

/* Mini icono pixel-art de conector/tridente USB (12x12 px) */
static void guiDrawMiniUsbIcon(uint32_t *fb, uint32_t stride_px, int x, int y, uint32_t fg_col) {
    static const uint16_t usb_rows[12] = {
        0x0060, /* .....##..... (flecha sup) */
        0x00F0, /* ....####.... */
        0x0060, /* .....##..... */
        0x0C63, /* ##...##...## (ramas izq/der) */
        0x0C63, /* ##...##...## */
        0x0666, /* .##..##..##. */
        0x03FC, /* ..########.. */
        0x0060, /* .....##..... */
        0x0060, /* .....##..... */
        0x01F8, /* ...######... (base) */
        0x01F8, /* ...######... */
        0x00F0  /* ....####.... */
    };
    for (int r = 0; r < 12; r++) {
        uint16_t bits = usb_rows[r];
        for (int c = 0; c < 12; c++) {
            if (bits & (1u << (11 - c))) {
                guiPutPixel(fb, stride_px, x + c, y + r, fg_col);
            }
        }
    }
}

/* Calcula el ancho de un badge de origen SD / USB con mini icono integrado */
static int guiMeasureSourceBadge(bool is_usb, const char *custom_label) {
    const char *lbl = custom_label ? custom_label : (is_usb ? "USB" : "SD");
    int icon_w = is_usb ? 12 : 10;
    return 6 + icon_w + 4 + guiMeasureText(lbl, 1) + 6;
}

/* Dibuja badge de origen con mini icono pixel-art (microSD en cian, USB en naranja) */
static int guiDrawSourceBadge(uint32_t *fb, uint32_t stride_px, int x, int y, bool is_usb, const char *custom_label) {
    const char *lbl = custom_label ? custom_label : (is_usb ? "USB" : "SD");
    int icon_w = is_usb ? 12 : 10;
    int bw = 6 + icon_w + 4 + guiMeasureText(lbl, 1) + 6;
    int bh = 18;
    uint32_t bg  = is_usb ? RGBA8(48, 22, 6, 255)  : RGBA8(10, 30, 48, 255);
    uint32_t fg  = is_usb ? COL_ACCENT_ORANGE      : COL_ACCENT_CYAN;
    guiFillRoundedRect(fb, stride_px, x, y, bw, bh, 4, bg);
    guiDrawRectBorder(fb, stride_px, x, y, bw, bh, 1, fg);
    if (is_usb) {
        guiDrawMiniUsbIcon(fb, stride_px, x + 5, y + 3, fg);
    } else {
        guiDrawMiniSdIcon(fb, stride_px, x + 5, y + 3, fg);
    }
    guiDrawText(fb, stride_px, x + 5 + icon_w + 4, y + 5, lbl, 1, fg);
    return bw;
}

/* Reescalado bilineal suave desde RGB24/Gris (NanoJPEG) hacia RGBA8888 (dst_w x dst_h) */
static void guiResampleRgbToRgba(const uint8_t *src, int src_w, int src_h, int channels, uint32_t *dst, int dst_w, int dst_h) {
    if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;

    /* Copia directa 1:1 sin degradacion cuando la caratula ya es 256x256 */
    if (src_w == dst_w && src_h == dst_h) {
        int total = dst_w * dst_h;
        for (int i = 0; i < total; i++) {
            const uint8_t *p = &src[i * channels];
            uint8_t r = p[0];
            uint8_t g = (channels >= 3) ? p[1] : p[0];
            uint8_t b = (channels >= 3) ? p[2] : p[0];
            dst[i] = RGBA8(r, g, b, 255);
        }
        return;
    }

    for (int y = 0; y < dst_h; y++) {
        uint32_t fy = (uint32_t)(((uint64_t)y * (uint64_t)((src_h - 1) << 16)) / (uint64_t)(dst_h > 1 ? dst_h - 1 : 1));
        int y0 = (int)(fy >> 16);
        int y1 = (y0 + 1 < src_h) ? (y0 + 1) : y0;
        uint32_t wy = (fy >> 8) & 0xFF;
        uint32_t iwy = 256 - wy;

        for (int x = 0; x < dst_w; x++) {
            uint32_t fx = (uint32_t)(((uint64_t)x * (uint64_t)((src_w - 1) << 16)) / (uint64_t)(dst_w > 1 ? dst_w - 1 : 1));
            int x0 = (int)(fx >> 16);
            int x1 = (x0 + 1 < src_w) ? (x0 + 1) : x0;
            uint32_t wx = (fx >> 8) & 0xFF;
            uint32_t iwx = 256 - wx;

            const uint8_t *p00 = &src[(y0 * src_w + x0) * channels];
            const uint8_t *p10 = &src[(y0 * src_w + x1) * channels];
            const uint8_t *p01 = &src[(y1 * src_w + x0) * channels];
            const uint8_t *p11 = &src[(y1 * src_w + x1) * channels];

            uint32_t w00 = iwx * iwy;
            uint32_t w10 = wx  * iwy;
            uint32_t w01 = iwx * wy;
            uint32_t w11 = wx  * wy;

            uint32_t r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
            uint32_t g = (channels >= 3)
                ? ((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16) : r;
            uint32_t b = (channels >= 3)
                ? ((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16) : r;
            dst[y * dst_w + x] = RGBA8(r, g, b, 255);
        }
    }
}

/* Reescalado bilineal/area-average RGBA8888 (ej. 256x256 -> 168x168 o 48x48) con alta nitidez */
static void guiDownscaleRgba(const uint32_t *src, int src_w, int src_h, uint32_t *dst, int dst_w, int dst_h) {
    if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;

    /* Para reducciones grandes (>2x) usar promedio de area; para moderadas usar bilineal */
    if (src_w >= dst_w * 2 && src_h >= dst_h * 2) {
        for (int y = 0; y < dst_h; y++) {
            int sy0 = (y * src_h) / dst_h;
            int sy1 = ((y + 1) * src_h) / dst_h;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (int x = 0; x < dst_w; x++) {
                int sx0 = (x * src_w) / dst_w;
                int sx1 = ((x + 1) * src_w) / dst_w;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                uint32_t r_acc = 0, g_acc = 0, b_acc = 0, cnt = 0;
                for (int sy = sy0; sy < sy1 && sy < src_h; sy++) {
                    for (int sx = sx0; sx < sx1 && sx < src_w; sx++) {
                        uint32_t c = src[sy * src_w + sx];
                        r_acc += (c & 0xFF);
                        g_acc += ((c >> 8) & 0xFF);
                        b_acc += ((c >> 16) & 0xFF);
                        cnt++;
                    }
                }
                if (cnt == 0) cnt = 1;
                dst[y * dst_w + x] = RGBA8(r_acc / cnt, g_acc / cnt, b_acc / cnt, 255);
            }
        }
        return;
    }

    for (int y = 0; y < dst_h; y++) {
        uint32_t fy = (uint32_t)(((uint64_t)y * (uint64_t)((src_h - 1) << 16)) / (uint64_t)(dst_h > 1 ? dst_h - 1 : 1));
        int y0 = (int)(fy >> 16);
        int y1 = (y0 + 1 < src_h) ? (y0 + 1) : y0;
        uint32_t wy = (fy >> 8) & 0xFF;
        uint32_t iwy = 256 - wy;

        for (int x = 0; x < dst_w; x++) {
            uint32_t fx = (uint32_t)(((uint64_t)x * (uint64_t)((src_w - 1) << 16)) / (uint64_t)(dst_w > 1 ? dst_w - 1 : 1));
            int x0 = (int)(fx >> 16);
            int x1 = (x0 + 1 < src_w) ? (x0 + 1) : x0;
            uint32_t wx = (fx >> 8) & 0xFF;
            uint32_t iwx = 256 - wx;

            uint32_t c00 = src[y0 * src_w + x0];
            uint32_t c10 = src[y0 * src_w + x1];
            uint32_t c01 = src[y1 * src_w + x0];
            uint32_t c11 = src[y1 * src_w + x1];

            uint32_t w00 = iwx * iwy;
            uint32_t w10 = wx  * iwy;
            uint32_t w01 = iwx * wy;
            uint32_t w11 = wx  * wy;

            uint32_t r = ((c00 & 0xFF) * w00 + (c10 & 0xFF) * w10 + (c01 & 0xFF) * w01 + (c11 & 0xFF) * w11) >> 16;
            uint32_t g = (((c00 >> 8) & 0xFF) * w00 + ((c10 >> 8) & 0xFF) * w10 + ((c01 >> 8) & 0xFF) * w01 + ((c11 >> 8) & 0xFF) * w11) >> 16;
            uint32_t b = (((c00 >> 16) & 0xFF) * w00 + ((c10 >> 16) & 0xFF) * w10 + ((c01 >> 16) & 0xFF) * w01 + ((c11 >> 16) & 0xFF) * w11) >> 16;
            dst[y * dst_w + x] = RGBA8(r, g, b, 255);
        }
    }
}

/* Dibuja un buffer RGBA8888 (w x h) en el framebuffer con esquinas redondeadas */
static void guiBlitCoverRgba(uint32_t *fb, uint32_t stride_px, int dst_x, int dst_y, const uint32_t *img, int w, int h, int radius) {
    if (!img) return;
    for (int y = 0; y < h; y++) {
        int dy = 0;
        if (y < radius) dy = radius - 1 - y;
        else if (y >= h - radius) dy = y - (h - radius);

        for (int x = 0; x < w; x++) {
            int dx = 0;
            if (x < radius) dx = radius - 1 - x;
            else if (x >= w - radius) dx = x - (w - radius);

            if (dx > 0 && dy > 0 && (dx * dx + dy * dy > radius * radius)) {
                continue;
            }
            guiPutPixel(fb, stride_px, dst_x + x, dst_y + y, img[y * w + x]);
        }
    }
}

/* Dibuja un buffer RGBA8888 (src_w x src_h) reescalado bilinealmente al vuelo hacia (dst_w x dst_h) */
static void guiBlitCoverScaledRgba(uint32_t *fb, uint32_t stride_px, int dst_x, int dst_y,
                                   const uint32_t *src, int src_w, int src_h, int dst_w, int dst_h, int radius) {
    if (!src || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    if (src_w == dst_w && src_h == dst_h) {
        guiBlitCoverRgba(fb, stride_px, dst_x, dst_y, src, dst_w, dst_h, radius);
        return;
    }
    for (int y = 0; y < dst_h; y++) {
        int dy = 0;
        if (y < radius) dy = radius - 1 - y;
        else if (y >= dst_h - radius) dy = y - (dst_h - radius);

        uint32_t fy = (uint32_t)(((uint64_t)y * (uint64_t)((src_h - 1) << 16)) / (uint64_t)(dst_h > 1 ? dst_h - 1 : 1));
        int y0 = (int)(fy >> 16);
        int y1 = (y0 + 1 < src_h) ? (y0 + 1) : y0;
        uint32_t wy = (fy >> 8) & 0xFF;
        uint32_t iwy = 256 - wy;

        for (int x = 0; x < dst_w; x++) {
            int dx = 0;
            if (x < radius) dx = radius - 1 - x;
            else if (x >= dst_w - radius) dx = x - (dst_w - radius);
            if (dx > 0 && dy > 0 && (dx * dx + dy * dy > radius * radius)) {
                continue;
            }

            uint32_t fx = (uint32_t)(((uint64_t)x * (uint64_t)((src_w - 1) << 16)) / (uint64_t)(dst_w > 1 ? dst_w - 1 : 1));
            int x0 = (int)(fx >> 16);
            int x1 = (x0 + 1 < src_w) ? (x0 + 1) : x0;
            uint32_t wx = (fx >> 8) & 0xFF;
            uint32_t iwx = 256 - wx;

            uint32_t c00 = src[y0 * src_w + x0];
            uint32_t c10 = src[y0 * src_w + x1];
            uint32_t c01 = src[y1 * src_w + x0];
            uint32_t c11 = src[y1 * src_w + x1];

            uint32_t w00 = iwx * iwy;
            uint32_t w10 = wx  * iwy;
            uint32_t w01 = iwx * wy;
            uint32_t w11 = wx  * wy;

            uint32_t r = ((c00 & 0xFF) * w00 + (c10 & 0xFF) * w10 + (c01 & 0xFF) * w01 + (c11 & 0xFF) * w11) >> 16;
            uint32_t g = (((c00 >> 8) & 0xFF) * w00 + ((c10 >> 8) & 0xFF) * w10 + ((c01 >> 8) & 0xFF) * w01 + ((c11 >> 8) & 0xFF) * w11) >> 16;
            uint32_t b = (((c00 >> 16) & 0xFF) * w00 + ((c10 >> 16) & 0xFF) * w10 + ((c01 >> 16) & 0xFF) * w01 + ((c11 >> 16) & 0xFF) * w11) >> 16;
            guiPutPixel(fb, stride_px, dst_x + x, dst_y + y, RGBA8(r, g, b, 255));
        }
    }
}

/*
 * Genera una caratula ilustrada de cartucho Nintendo Switch (256x256 RGBA8888)
 * como respaldo elegante cuando un XCI no tiene Control NCA legible ni .jpg externo.
 */
static void guiGenerateProceduralCover(uint32_t *out_rgba, const char *title, uint64_t pkg_id, const char *rom_size_str) {
    static const uint8_t palettes[8][3] = {
        { 22, 108, 178 }, /* Azul Zafiro */
        { 196, 42,  68 }, /* Rojo Carmesi */
        {  24, 148, 96 }, /* Verde Esmeralda */
        { 132,  56, 178 }, /* Purpura */
        { 204, 112,  24 }, /* Ambar */
        {  20, 140, 156 }, /* Turquesa */
        {  68,  84, 186 }, /* Indigo */
        { 178,  52, 118 }  /* Magenta */
    };

    uint32_t hash = (uint32_t)(pkg_id ^ (pkg_id >> 32));
    if (title) {
        for (const char *p = title; *p; p++) {
            hash = hash * 33u + (unsigned char)(*p);
        }
    }
    const uint8_t *pal = palettes[hash & 7];

    /* 1. Fondo degradado suave 256x256 */
    for (int y = 0; y < COVER_SIZE; y++) {
        int shade = 228 - (y * 100) / COVER_SIZE;
        uint32_t col = RGBA8((pal[0] * shade) / 255, (pal[1] * shade) / 255, (pal[2] * shade) / 255, 255);
        for (int x = 0; x < COVER_SIZE; x++) {
            out_rgba[y * COVER_SIZE + x] = col;
        }
    }

    /* 2. Silueta de Cartucho Fisico Nintendo Switch centrado (176 x 218) */
    const int cx0 = 40, cy0 = 19, cw = 176, ch = 218;
    const uint32_t body_col = RGBA8(38, 43, 52, 255);
    const uint32_t edge_col = RGBA8(64, 72, 86, 255);
    for (int y = cy0; y < cy0 + ch; y++) {
        for (int x = cx0; x < cx0 + cw; x++) {
            if (x > cx0 + cw - 20 && y < cy0 + 20 && (x - (cx0 + cw - 20)) + (cy0 + 20 - y) > 20) {
                continue;
            }
            bool is_border = (x == cx0 || x == cx0 + cw - 1 || y == cy0 || y == cy0 + ch - 1);
            out_rgba[y * COVER_SIZE + x] = is_border ? edge_col : body_col;
        }
    }

    /* 3. Etiqueta frontal del cartucho (148 x 172) */
    const int lx0 = cx0 + 14, ly0 = cy0 + 20, lw = 148, lh = 172;
    for (int y = ly0; y < ly0 + 30; y++) {
        for (int x = lx0; x < lx0 + lw; x++) {
            out_rgba[y * COVER_SIZE + x] = RGBA8(230, 0, 18, 255);
        }
    }
    for (int y = ly0 + 30; y < ly0 + lh; y++) {
        int shade = 255 - ((y - (ly0 + 30)) * 75) / lh;
        uint32_t lcol = RGBA8((pal[0] * shade) / 220, (pal[1] * shade) / 220, (pal[2] * shade) / 220, 255);
        for (int x = lx0; x < lx0 + lw; x++) {
            out_rgba[y * COVER_SIZE + x] = lcol;
        }
    }

    /* 4. Texto "SWITCH XCI" */
    guiDrawText(out_rgba, COVER_SIZE, lx0 + 34, ly0 + 11, "SWITCH XCI", 1, COL_TEXT_WHITE);

    /* 5. Monograma central de 2 letras */
    char initials[3] = { 'X', 'C', '\0' };
    if (title && title[0]) {
        initials[0] = (title[0] >= 'a' && title[0] <= 'z') ? (char)(title[0] - 32) : title[0];
        initials[1] = '\0';
        const char *sp = strchr(title, ' ');
        if (sp && sp[1]) {
            char c2 = sp[1];
            initials[1] = (c2 >= 'a' && c2 <= 'z') ? (char)(c2 - 32) : c2;
            initials[2] = '\0';
        } else if (title[1]) {
            char c2 = title[1];
            initials[1] = (c2 >= 'a' && c2 <= 'z') ? (char)(c2 - 32) : c2;
            initials[2] = '\0';
        }
    }

    int init_scale = 5;
    int init_w = (int)strlen(initials) * (8 * init_scale + 1);
    int init_x = lx0 + (lw - init_w) / 2;
    int init_y = ly0 + 64;
    guiDrawText(out_rgba, COVER_SIZE, init_x + 3, init_y + 3, initials, init_scale, RGBA8(10, 14, 22, 255));
    guiDrawText(out_rgba, COVER_SIZE, init_x, init_y, initials, init_scale, COL_TEXT_WHITE);

    /* 6. Banda inferior con capacidad ROM */
    for (int y = ly0 + lh - 28; y < ly0 + lh; y++) {
        for (int x = lx0; x < lx0 + lw; x++) {
            out_rgba[y * COVER_SIZE + x] = RGBA8(16, 20, 28, 255);
        }
    }
    const char *cap = (rom_size_str && rom_size_str[0]) ? rom_size_str : "XCI";
    int cap_w = (int)strlen(cap) * 8;
    guiDrawText(out_rgba, COVER_SIZE, lx0 + (lw - cap_w) / 2, ly0 + lh - 18, cap, 1, COL_ACCENT_GOLD);

    /* 7. Triangulo indicador inferior en el plastico */
    for (int ty = 0; ty < 8; ty++) {
        for (int tx = -ty; tx <= ty; tx++) {
            out_rgba[(cy0 + ch - 14 + (7 - ty)) * COVER_SIZE + (cx0 + cw / 2 + tx)] = RGBA8(98, 112, 134, 255);
        }
    }
}

#endif /* GUI_RENDER_H */
