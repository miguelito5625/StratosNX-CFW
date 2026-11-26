#ifndef OSD_BANNER_H
#define OSD_BANNER_H

#include <switch.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "../common/vgc_debug.h"

extern u64 __nx_vi_layer_id;

/* Fuente bitmap 8x8 ASCII (caracteres 32..95: ' ' hasta '_') */
static const uint8_t g_font8x8[64][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, /* '!' */
    {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, /* '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, /* '#' */
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, /* '$' */
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00}, /* '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, /* '&' */
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, /* '\'' */
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, /* '(' */
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, /* ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* '*' */
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, /* '+' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, /* ',' */
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, /* '-' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* '.' */
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, /* '/' */
    {0x7C,0xC6,0xCE,0xDE,0xF6,0xE6,0x7C,0x00}, /* '0' */
    {0x18,0x38,0x78,0x18,0x18,0x18,0x7E,0x00}, /* '1' */
    {0x7C,0xC6,0x06,0x1C,0x30,0x66,0xFE,0x00}, /* '2' */
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, /* '3' */
    {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x1E,0x00}, /* '4' */
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, /* '5' */
    {0x38,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, /* '6' */
    {0xFE,0xC6,0x0C,0x18,0x30,0x30,0x30,0x00}, /* '7' */
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, /* '8' */
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, /* '9' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, /* ':' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, /* ';' */
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, /* '<' */
    {0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00}, /* '=' */
    {0x60,0x30,0x18,0x0C,0x18,0x30,0x60,0x00}, /* '>' */
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, /* '?' */
    {0x7C,0xC6,0xDE,0xDE,0xDE,0xC0,0x78,0x00}, /* '@' */
    {0x38,0x6C,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 'A' */
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00}, /* 'B' */
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00}, /* 'C' */
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00}, /* 'D' */
    {0xFE,0x62,0x68,0x78,0x68,0x62,0xFE,0x00}, /* 'E' */
    {0xFE,0x62,0x68,0x78,0x68,0x60,0xF0,0x00}, /* 'F' */
    {0x3C,0x66,0xC0,0xC0,0xCE,0x66,0x3E,0x00}, /* 'G' */
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 'H' */
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'I' */
    {0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00}, /* 'J' */
    {0xE6,0x66,0x6C,0x78,0x6C,0x66,0xE6,0x00}, /* 'K' */
    {0xF0,0x60,0x60,0x60,0x62,0x66,0xFE,0x00}, /* 'L' */
    {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0x00}, /* 'M' */
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, /* 'N' */
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 'O' */
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00}, /* 'P' */
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x0E}, /* 'Q' */
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0xE6,0x00}, /* 'R' */
    {0x7C,0xC6,0x60,0x38,0x0C,0xC6,0x7C,0x00}, /* 'S' */
    {0x7E,0x7E,0x5A,0x18,0x18,0x18,0x3C,0x00}, /* 'T' */
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 'U' */
    {0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x00}, /* 'V' */
    {0xC6,0xC6,0xD6,0xFE,0xFE,0xEE,0xC6,0x00}, /* 'W' */
    {0xC6,0xC6,0x6C,0x38,0x6C,0xC6,0xC6,0x00}, /* 'X' */
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x3C,0x00}, /* 'Y' */
    {0xFE,0xC6,0x8C,0x18,0x32,0x66,0xFE,0x00}, /* 'Z' */
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, /* '[' */
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, /* '\\' */
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* ']' */
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, /* '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}  /* '_' */
};

#define OSD_WIDTH  480
#define OSD_HEIGHT 64

static inline void osdPutPixel(uint16_t *fb_buf, uint32_t stride_px, int x, int y, uint16_t rgba4444) {
    if (x >= 0 && x < OSD_WIDTH && y >= 0 && y < OSD_HEIGHT) {
        fb_buf[y * stride_px + x] = rgba4444;
    }
}

static void osdFillRect(uint16_t *fb_buf, uint32_t stride_px, int x0, int y0, int w, int h, uint16_t color) {
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            osdPutPixel(fb_buf, stride_px, x, y, color);
        }
    }
}

static void osdDrawChar(uint16_t *fb_buf, uint32_t stride_px, int x0, int y0, char c, int scale, uint16_t fg) {
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - ('a' - 'A'));
    }
    if (c < 32 || c > 95) {
        c = ' ';
    }
    const uint8_t *glyph = g_font8x8[(int)(c - 32)];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        osdPutPixel(fb_buf, stride_px, x0 + col * scale + sx, y0 + row * scale + sy, fg);
                    }
                }
            }
        }
    }
}

static void osdDrawText(uint16_t *fb_buf, uint32_t stride_px, int x, int y, const char *text, int scale, uint16_t fg) {
    int cur_x = x;
    while (*text) {
        osdDrawChar(fb_buf, stride_px, cur_x, y, *text, scale, fg);
        cur_x += 8 * scale + 1;
        text++;
    }
}

/* Comando 6000 de IManagerDisplayService: AddToLayerStack(ViLayerStack stack, u64 layer_id) */
static Result osdViAddToLayerStack(ViLayer *layer, ViLayerStack stack) {
    const struct {
        u32 stack;
        u32 pad;
        u64 layer_id;
    } in = { (u32)stack, 0, layer->layer_id };
    return serviceDispatchIn(viGetSession_IManagerDisplayService(), 6000, in);
}

typedef void (*OsdPollCallback)(void);

/*
 * Muestra un banner OSD superpuesto sobre cualquier pantalla de Horizon OS (qlaunch / juegos)
 * utilizando exactamente el flujo de capa gestionada de libtesla (vi:m + nvdrv:s).
 */
static bool osdShowBannerToast(const char *title_line, const char *sub_line, uint32_t duration_ms, OsdPollCallback poll_cb) {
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
        vgcLog("[SYSMODULE][OSD] viInitialize(Manager) fallo: 0x%08X", rc);
        return false;
    }

    rc = viOpenDefaultDisplay(&display);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] viOpenDefaultDisplay fallo: 0x%08X", rc);
        viExit();
        return false;
    }

    rc = viGetDisplayVsyncEvent(&display, &vsync_event);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] viGetDisplayVsyncEvent fallo: 0x%08X", rc);
    }

    __nx_vi_layer_id = 0;
    rc = viCreateManagedLayer(&display, (ViLayerFlags)0, 0, &__nx_vi_layer_id);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] viCreateManagedLayer fallo: 0x%08X", rc);
        eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = viCreateLayer(&display, &layer);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] viCreateLayer fallo: 0x%08X", rc);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    viSetLayerScalingMode(&layer, ViScalingMode_FitToLayer);

    s32 max_z = 0;
    if (R_SUCCEEDED(viGetZOrderCountMax(&display, &max_z)) && max_z > 0) {
        viSetLayerZ(&layer, max_z);
    } else {
        viSetLayerZ(&layer, 100);
    }

    /* Registrar la capa en todos los stacks de pantalla de Horizon OS (TV, LCD, Screenshot, Application) */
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
    for (size_t i = 0; i < sizeof(stacks) / sizeof(stacks[0]); i++) {
        osdViAddToLayerStack(&layer, stacks[i]);
    }

    viSetLayerSize(&layer, OSD_WIDTH, OSD_HEIGHT);
    viSetLayerPosition(&layer, 32.0f, 28.0f);

    rc = nwindowCreateFromLayer(&win, &layer);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] nwindowCreateFromLayer fallo: 0x%08X", rc);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = framebufferCreate(&fb, &win, OSD_WIDTH, OSD_HEIGHT, PIXEL_FORMAT_RGBA_4444, 2);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] framebufferCreate fallo: 0x%08X", rc);
        nwindowClose(&win);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    rc = framebufferMakeLinear(&fb);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][OSD] framebufferMakeLinear fallo: 0x%08X", rc);
        framebufferClose(&fb);
        nwindowClose(&win);
        viDestroyManagedLayer(&layer);
        __nx_vi_layer_id = 0;
        eventClose(&vsync_event);
        viCloseDisplay(&display);
        viExit();
        return false;
    }

    const uint16_t col_bg     = RGBA4_FROM_RGBA8(14, 22, 36, 245);
    const uint16_t col_border = RGBA4_FROM_RGBA8(0, 230, 118, 255);
    const uint16_t col_accent = RGBA4_FROM_RGBA8(0, 200, 255, 255);
    const uint16_t col_white  = RGBA4_FROM_RGBA8(255, 255, 255, 255);
    const uint16_t col_green  = RGBA4_FROM_RGBA8(80, 255, 140, 255);

    /* Renderizar en ambos buffers (doble buffer) */
    for (int f_idx = 0; f_idx < 2; f_idx++) {
        u32 stride_bytes = 0;
        uint16_t *buf = (uint16_t *)framebufferBegin(&fb, &stride_bytes);
        if (buf) {
            uint32_t stride_px = stride_bytes / sizeof(uint16_t);
            /* Fondo oscuro */
            osdFillRect(buf, stride_px, 0, 0, OSD_WIDTH, OSD_HEIGHT, col_bg);
            /* Bordes verde esmeralda */
            osdFillRect(buf, stride_px, 0, 0, OSD_WIDTH, 3, col_border);
            osdFillRect(buf, stride_px, 0, OSD_HEIGHT - 3, OSD_WIDTH, 3, col_border);
            osdFillRect(buf, stride_px, 0, 0, 8, OSD_HEIGHT, col_border);
            osdFillRect(buf, stride_px, OSD_WIDTH - 3, 0, 3, OSD_HEIGHT, col_border);

            /* Icono estilizado de cartucho Switch a la izquierda */
            osdFillRect(buf, stride_px, 14, 10, 32, 44, col_accent);
            osdFillRect(buf, stride_px, 18, 14, 24, 24, col_bg);
            osdDrawText(buf, stride_px, 19, 22, "XCI", 1, col_green);

            /* Texto principal (escala 2x: 16x16) y subtitulo (escala 1x: 8x8) */
            osdDrawText(buf, stride_px, 56, 12, title_line, 2, col_green);
            osdDrawText(buf, stride_px, 56, 40, sub_line, 1, col_white);

            framebufferEnd(&fb);
        }
    }

    vgcLog("[SYSMODULE][OSD] Banner en pantalla activo: '%s' | '%s'", title_line, sub_line);

    /* Mantener el banner visible durante duration_ms sin bloquear la escucha de comandos */
    uint32_t elapsed = 0;
    while (elapsed < duration_ms) {
        if (poll_cb) {
            poll_cb();
        }
        svcSleepThread(50000000ULL); /* 50 ms */
        elapsed += 50;
    }

    framebufferClose(&fb);
    nwindowClose(&win);
    viDestroyManagedLayer(&layer);
    __nx_vi_layer_id = 0;
    eventClose(&vsync_event);
    viCloseDisplay(&display);
    viExit();

    return true;
}

#endif /* OSD_BANNER_H */
