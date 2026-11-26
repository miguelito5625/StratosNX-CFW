/*
 * vgc_v2_splash.h — Reproductor fullscreen del video de introduccion (6.0 s)
 * y transicion crossfade luminoso hacia el fondo blanco/gris claro en 60 FPS.
 */
#ifndef VGC_V2_SPLASH_H
#define VGC_V2_SPLASH_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#define VGC_V2_SPLASH_MAX_SEC 6.0f

typedef struct {
    FILE     *fp;
    uint16_t  src_w;
    uint16_t  src_h;
    float     fps;
    uint32_t  frame_count;
    uint32_t *offsets;
    uint8_t  *jpg_buf;
    uint32_t  jpg_cap;
    uint32_t *frame_rgba;
    int       dst_w;
    int       dst_h;
    int       decoded_idx;
    bool      ready;
} VgcV2SplashPlayer;

/* Abre el contenedor VSP1 (romfs:/splash.vsp) y prepara los buffers */
bool vgcV2SplashOpen(VgcV2SplashPlayer *sp, const char *path, int dst_w, int dst_h);

/* Libera todos los recursos del reproductor de introduccion */
void vgcV2SplashClose(VgcV2SplashPlayer *sp);

/* Decodifica el cuadro correspondiente al tiempo exacto (limitado a 0..6.0 s) */
bool vgcV2SplashSeekTime(VgcV2SplashPlayer *sp, float time_sec);

/* Presenta el cuadro actual a pantalla completa sin controles ni barras */
void vgcV2SplashPresent(const VgcV2SplashPlayer *sp, uint32_t *fb, uint32_t stride_px);

/*
 * Realiza el crossfade luminoso (t = 0..1) desde el ultimo cuadro del video
 * hacia el fondo blanco/gris claro (bg_target), escribiendo en out_bb.
 */
void vgcV2SplashCompositeCrossfade(const VgcV2SplashPlayer *sp,
                                   const uint32_t *bg_target,
                                   uint32_t *out_bb,
                                   int w, int h, float t);

#endif /* VGC_V2_SPLASH_H */
