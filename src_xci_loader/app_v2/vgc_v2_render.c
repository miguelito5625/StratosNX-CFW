/*
 * vgc_v2_render.c — Motor de renderizado 60 FPS estilo Wii / Cartuchos Nintendo Switch
 * para StratosNX XCI Loader v2.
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

static inline uint8_t colR(uint32_t c) { return (uint8_t)(c & 0xFFu); }
static inline uint8_t colG(uint32_t c) { return (uint8_t)((c >> 8) & 0xFFu); }
static inline uint8_t colB(uint32_t c) { return (uint8_t)((c >> 16) & 0xFFu); }
static inline uint8_t colA(uint32_t c) { return (uint8_t)((c >> 24) & 0xFFu); }

static inline uint32_t scaleAlpha(uint32_t c, float mul) {
    uint32_t a = (uint32_t)((float)colA(c) * clampf(mul, 0.0f, 1.0f) + 0.5f);
    if (a > 255u) a = 255u;
    return (c & 0x00FFFFFFu) | (a << 24);
}

static inline uint32_t lerpRgba(uint32_t c0, uint32_t c1, float t) {
    if (t <= 0.0f) return c0;
    if (t >= 1.0f) return c1;
    uint32_t t256  = (uint32_t)(t * 256.0f + 0.5f);
    uint32_t it256 = 256u - t256;
    uint32_t r = ((c0 & 0xFFu) * it256 + (c1 & 0xFFu) * t256 + 128u) >> 8;
    uint32_t g = (((c0 >> 8) & 0xFFu) * it256 + ((c1 >> 8) & 0xFFu) * t256 + 128u) >> 8;
    uint32_t b = (((c0 >> 16) & 0xFFu) * it256 + ((c1 >> 16) & 0xFFu) * t256 + 128u) >> 8;
    uint32_t a = (((c0 >> 24) & 0xFFu) * it256 + ((c1 >> 24) & 0xFFu) * t256 + 128u) >> 8;
    return RGBA8(r, g, b, a);
}

/* -------------------------------------------------------------------------- */
/* Paletas centralizadas de Tema Claro (Wii/Switch) y Oscuro (Glassmorphism)  */
/* -------------------------------------------------------------------------- */
static const ThemePalette kThemeLight = {
    /* Fondo superior y estante curvo inferior */
    .bg_top_start          = RGBA8(242, 244, 247, 255),
    .bg_top_end            = RGBA8(236, 239, 243, 255),
    .tray_top              = RGBA8(227, 231, 237, 255),
    .tray_bot              = RGBA8(213, 218, 225, 255),
    .curve_shadow_tint     = RGBA8(116, 134, 158, 44),
    .curve_sheen_tint      = RGBA8(255, 255, 255, 34),
    .curve_highlight       = RGBA8(255, 255, 255, 120),
    .curve_line            = RGBA8(68, 186, 245, 235),
    .curve_glow            = RGBA8(56, 198, 255, 34),
    .fade_base_col         = RGBA8(242, 244, 247, 255),

    /* Marca superior izquierda */
    .brand_main            = RGBA8(36, 68, 92, 255),
    .brand_accent          = RGBA8(20, 168, 240, 255),

    /* Pildora indicadora de tema */
    .theme_pill_shadow     = RGBA8(112, 126, 144, 34),
    .theme_pill_bg_top     = RGBA8(254, 255, 255, 228),
    .theme_pill_bg_bot     = RGBA8(243, 247, 252, 220),
    .theme_pill_border     = RGBA8(194, 212, 230, 220),
    .theme_pill_text       = RGBA8(52, 70, 90, 255),
    .theme_pill_badge_fg   = RGBA8(74, 88, 106, 255),
    .theme_pill_icon_sun   = RGBA8(242, 158, 24, 255),
    .theme_pill_icon_moon  = RGBA8(74, 196, 255, 255),

    /* Barra inferior de acciones */
    .footer_shadow         = RGBA8(112, 124, 142, 52),
    .footer_bg_top         = RGBA8(252, 253, 255, 255),
    .footer_bg_bot         = RGBA8(244, 246, 250, 255),
    .footer_border         = RGBA8(212, 218, 228, 220),
    .footer_icon           = RGBA8(74, 84, 98, 255),
    .footer_text           = RGBA8(46, 54, 66, 255),

    /* Flechas de navegacion estilo Wii */
    .arrow_shadow          = RGBA8(110, 140, 165, 36),
    .arrow_fill_top        = RGBA8(208, 244, 255, 255),
    .arrow_fill_bot        = RGBA8(126, 214, 247, 255),
    .arrow_border          = RGBA8(72, 162, 218, 255),

    /* Ranura/dock retroiluminada */
    .dock_shadow           = RGBA8(104, 122, 142, 62),
    .dock_glow             = RGBA8(42, 206, 255, 76),
    .dock_body_top         = RGBA8(248, 252, 255, 242),
    .dock_body_bot         = RGBA8(226, 235, 244, 246),
    .dock_lip_top          = RGBA8(88, 212, 255, 175),
    .dock_lip_bot          = RGBA8(180, 238, 255, 110),
    .dock_lip_line         = RGBA8(168, 246, 255, 240),
    .dock_border           = RGBA8(192, 216, 236, 235),

    /* Sombra de cartuchos laterales */
    .cart_shadow_rgb       = RGBA8(38, 48, 64, 255),

    /* Reloj digital 7 segmentos */
    .clock_seg_on          = RGBA8(84, 88, 94, 255),
    .clock_seg_off         = RGBA8(206, 211, 218, 175),
    .clock_colon_on        = RGBA8(84, 88, 94, 255),
    .clock_colon_off       = RGBA8(178, 184, 192, 220),

    /* Barra superior de filtros */
    .filter_shadow         = RGBA8(112, 126, 144, 42),
    .filter_bg_top         = RGBA8(253, 254, 255, 245),
    .filter_bg_bot         = RGBA8(243, 246, 250, 245),
    .filter_border         = RGBA8(208, 216, 226, 225),
    .filter_divider        = RGBA8(200, 210, 222, 195),
    .filter_tab_inactive   = RGBA8(102, 114, 130, 255),
    .filter_tab_disabled   = RGBA8(168, 178, 190, 210),
    .filter_lr_bg_top      = RGBA8(248, 250, 253, 215),
    .filter_lr_bg_bot      = RGBA8(238, 242, 248, 215),
    .filter_lr_border      = RGBA8(116, 128, 144, 225),
    .filter_lr_fg          = RGBA8(82, 94, 110, 255),
    .counter_primary       = RGBA8(44, 68, 92, 255),
    .counter_secondary     = RGBA8(118, 132, 148, 255),

    /* Tarjeta dual de almacenamiento */
    .storage_shadow        = RGBA8(112, 126, 144, 38),
    .storage_bg_top        = RGBA8(254, 255, 255, 232),
    .storage_bg_bot        = RGBA8(244, 248, 252, 224),
    .storage_border        = RGBA8(208, 218, 230, 220),
    .storage_divider       = RGBA8(214, 222, 232, 165),
    .storage_icon_on       = RGBA8(32, 178, 248, 255),
    .storage_icon_off      = RGBA8(168, 178, 190, 220),
    .storage_text_on       = RGBA8(54, 70, 88, 255),
    .storage_text_off      = RGBA8(138, 148, 162, 255),
    .storage_track_on_top  = RGBA8(216, 224, 234, 235),
    .storage_track_on_bot  = RGBA8(224, 230, 238, 235),
    .storage_track_off     = RGBA8(226, 232, 238, 195),

    /* Titulo del juego, pildora Update y estado vacio */
    .game_title            = RGBA8(36, 68, 92, 255),
    .empty_title           = RGBA8(64, 86, 108, 255),
    .empty_subtitle        = RGBA8(112, 128, 146, 255),
    .upd_pill_shadow       = RGBA8(118, 138, 162, 34),
    .upd_pill_glow         = RGBA8(64, 194, 248, 34),
    .upd_pill_bg_top       = RGBA8(255, 255, 255, 224),
    .upd_pill_bg_bot       = RGBA8(242, 248, 254, 212),
    .upd_pill_border       = RGBA8(116, 200, 244, 225),
    .upd_pill_text         = RGBA8(64, 80, 98, 255),

    /* Pildora de actualizacion disponible (ambar/naranja suave) */
    .upd_warn_pill_shadow  = RGBA8(178, 128, 44, 42),
    .upd_warn_pill_glow    = RGBA8(246, 174, 48, 52),
    .upd_warn_pill_bg_top  = RGBA8(255, 250, 236, 242),
    .upd_warn_pill_bg_bot  = RGBA8(254, 238, 204, 236),
    .upd_warn_pill_border  = RGBA8(238, 172, 62, 238),
    .upd_warn_pill_icon    = RGBA8(226, 136, 18, 255),
    .upd_warn_pill_text    = RGBA8(152, 88, 16, 255),
    .upd_warn_pill_accent  = RGBA8(204, 108, 10, 255),

    /* Pildora Nextendo (Tema Claro: vidrio menta esmeralda / pizarra suave) */
    .nx_pill_shadow        = RGBA8(42, 124, 78, 36),
    .nx_pill_glow          = RGBA8(40, 206, 118, 46),
    .nx_pill_bg_top        = RGBA8(236, 253, 244, 242),
    .nx_pill_bg_bot        = RGBA8(216, 246, 230, 236),
    .nx_pill_border        = RGBA8(56, 198, 122, 232),
    .nx_pill_dot           = RGBA8(22, 196, 102, 255),
    .nx_pill_dot_glow      = RGBA8(36, 220, 122, 78),
    .nx_pill_text          = RGBA8(16, 98, 56, 255),
    .nx_idle_bg_top        = RGBA8(248, 251, 254, 234),
    .nx_idle_bg_bot        = RGBA8(236, 242, 248, 226),
    .nx_idle_border        = RGBA8(146, 174, 196, 212),
    .nx_idle_dot           = RGBA8(102, 152, 184, 235),
    .nx_idle_text          = RGBA8(68, 92, 112, 245),

    /* Banner toast flotante */
    .toast_bg_top          = RGBA8(255, 255, 255, 245),
    .toast_bg_bot          = RGBA8(244, 249, 255, 245),
    .toast_border          = RGBA8(72, 192, 248, 230),
    .toast_text            = RGBA8(34, 68, 96, 255),
    .toast_err_bg_top      = RGBA8(255, 238, 240, 245),
    .toast_err_bg_bot      = RGBA8(252, 226, 230, 245),
    .toast_err_border      = RGBA8(232, 92, 108, 230),
    .toast_err_text        = RGBA8(158, 32, 46, 255),

    /* Modales flotantes */
    .modal_backdrop_tint   = RGBA8(18, 28, 42, 79),
    .modal_shadow          = RGBA8(16, 36, 58, 90),
    .modal_halo            = RGBA8(180, 232, 255, 76),
    .modal_bg_top          = RGBA8(255, 255, 255, 238),
    .modal_bg_bot          = RGBA8(236, 246, 255, 230),
    .modal_border          = RGBA8(255, 255, 255, 248),
    .modal_title           = RGBA8(26, 42, 60, 255),
    .modal_subtitle        = RGBA8(68, 86, 108, 255),
    .modal_accent_title    = RGBA8(22, 108, 184, 255),
    .modal_muted           = RGBA8(88, 106, 128, 245),
    .modal_slot_top        = RGBA8(246, 251, 255, 242),
    .modal_slot_bot        = RGBA8(224, 236, 248, 242),
    .modal_slot_border     = RGBA8(168, 194, 218, 225),
    .modal_track_top       = RGBA8(202, 216, 232, 225),
    .modal_track_bot       = RGBA8(216, 226, 240, 225),
    .modal_ring_track      = RGBA8(190, 206, 222, 115),
    .modal_ring_text       = RGBA8(36, 62, 86, 255),
    .modal_dir_bg_top      = RGBA8(236, 244, 252, 238),
    .modal_dir_bg_bot      = RGBA8(222, 234, 246, 238),
    .modal_dir_border      = RGBA8(190, 210, 228, 215),
    .modal_dir_text        = RGBA8(54, 78, 102, 255),
    .modal_btn_sec_shadow  = RGBA8(96, 114, 134, 58),
    .modal_btn_sec_top     = RGBA8(255, 255, 255, 246),
    .modal_btn_sec_bot     = RGBA8(240, 245, 252, 246),
    .modal_btn_sec_border  = RGBA8(204, 214, 228, 235),
    .modal_btn_sec_text    = RGBA8(54, 66, 82, 255),
    .modal_btn_sec_disabled= RGBA8(140, 152, 166, 220),

    /* Modal de error */
    .err_modal_bg_top      = RGBA8(255, 255, 255, 244),
    .err_modal_bg_bot      = RGBA8(255, 244, 246, 240),
    .err_modal_border      = RGBA8(236, 98, 112, 225),
    .err_modal_title       = RGBA8(146, 30, 44, 255),
    .err_modal_body        = RGBA8(64, 78, 96, 255),
};

static const ThemePalette kThemeDark = {
    /* Fondo grafito/carbon oscuro y estante curvo con iluminacion azul neon */
    .bg_top_start          = RGBA8(24, 28, 36, 255),
    .bg_top_end            = RGBA8(17, 21, 28, 255),
    .tray_top              = RGBA8(30, 36, 46, 255),
    .tray_bot              = RGBA8(19, 23, 31, 255),
    .curve_shadow_tint     = RGBA8(6, 10, 16, 128),
    .curve_sheen_tint      = RGBA8(84, 156, 206, 26),
    .curve_highlight       = RGBA8(136, 232, 255, 92),
    .curve_line            = RGBA8(52, 208, 255, 248),
    .curve_glow            = RGBA8(22, 198, 255, 105),
    .fade_base_col         = RGBA8(20, 24, 32, 255),

    /* Marca superior izquierda */
    .brand_main            = RGBA8(242, 247, 254, 255),
    .brand_accent          = RGBA8(56, 212, 255, 255),

    /* Pildora indicadora de tema (Dark Glassmorphism) */
    .theme_pill_shadow     = RGBA8(4, 8, 14, 96),
    .theme_pill_bg_top     = RGBA8(38, 47, 62, 220),
    .theme_pill_bg_bot     = RGBA8(26, 33, 45, 224),
    .theme_pill_border     = RGBA8(116, 154, 190, 158),
    .theme_pill_text       = RGBA8(236, 243, 252, 255),
    .theme_pill_badge_fg   = RGBA8(190, 214, 238, 255),
    .theme_pill_icon_sun   = RGBA8(255, 194, 68, 255),
    .theme_pill_icon_moon  = RGBA8(102, 226, 255, 255),

    /* Barra inferior de acciones (Dark Glassmorphism) */
    .footer_shadow         = RGBA8(4, 8, 14, 136),
    .footer_bg_top         = RGBA8(36, 44, 58, 232),
    .footer_bg_bot         = RGBA8(24, 30, 41, 238),
    .footer_border         = RGBA8(112, 148, 184, 155),
    .footer_icon           = RGBA8(210, 226, 244, 255),
    .footer_text           = RGBA8(242, 247, 254, 255),

    /* Flechas de navegacion estilo Wii */
    .arrow_shadow          = RGBA8(4, 12, 22, 95),
    .arrow_fill_top        = RGBA8(124, 230, 255, 255),
    .arrow_fill_bot        = RGBA8(32, 168, 244, 255),
    .arrow_border          = RGBA8(168, 242, 255, 255),

    /* Ranura/dock retroiluminada */
    .dock_shadow           = RGBA8(4, 8, 14, 148),
    .dock_glow             = RGBA8(32, 212, 255, 132),
    .dock_body_top         = RGBA8(40, 50, 66, 240),
    .dock_body_bot         = RGBA8(24, 31, 43, 246),
    .dock_lip_top          = RGBA8(56, 216, 255, 200),
    .dock_lip_bot          = RGBA8(136, 236, 255, 130),
    .dock_lip_line         = RGBA8(176, 248, 255, 250),
    .dock_border           = RGBA8(106, 174, 222, 210),

    /* Sombra de cartuchos laterales */
    .cart_shadow_rgb       = RGBA8(4, 8, 14, 255),

    /* Reloj digital 7 segmentos */
    .clock_seg_on          = RGBA8(226, 238, 250, 255),
    .clock_seg_off         = RGBA8(48, 58, 72, 175),
    .clock_colon_on        = RGBA8(226, 238, 250, 255),
    .clock_colon_off       = RGBA8(76, 92, 112, 210),

    /* Barra superior de filtros */
    .filter_shadow         = RGBA8(4, 8, 14, 112),
    .filter_bg_top         = RGBA8(36, 44, 58, 228),
    .filter_bg_bot         = RGBA8(25, 31, 42, 234),
    .filter_border         = RGBA8(110, 148, 184, 155),
    .filter_divider        = RGBA8(84, 108, 134, 155),
    .filter_tab_inactive   = RGBA8(204, 216, 230, 255),
    .filter_tab_disabled   = RGBA8(102, 116, 134, 205),
    .filter_lr_bg_top      = RGBA8(40, 50, 66, 220),
    .filter_lr_bg_bot      = RGBA8(28, 35, 48, 225),
    .filter_lr_border      = RGBA8(112, 148, 184, 175),
    .filter_lr_fg          = RGBA8(222, 234, 248, 255),
    .counter_primary       = RGBA8(244, 248, 255, 255),
    .counter_secondary     = RGBA8(152, 170, 192, 255),

    /* Tarjeta dual de almacenamiento */
    .storage_shadow        = RGBA8(4, 8, 14, 108),
    .storage_bg_top        = RGBA8(35, 43, 56, 226),
    .storage_bg_bot        = RGBA8(24, 30, 41, 232),
    .storage_border        = RGBA8(110, 148, 184, 150),
    .storage_divider       = RGBA8(88, 114, 144, 135),
    .storage_icon_on       = RGBA8(56, 208, 255, 255),
    .storage_icon_off      = RGBA8(106, 120, 138, 215),
    .storage_text_on       = RGBA8(236, 243, 252, 255),
    .storage_text_off      = RGBA8(136, 150, 168, 245),
    .storage_track_on_top  = RGBA8(52, 64, 82, 235),
    .storage_track_on_bot  = RGBA8(42, 52, 68, 235),
    .storage_track_off     = RGBA8(44, 54, 68, 195),

    /* Titulo del juego, pildora Update y estado vacio */
    .game_title            = RGBA8(244, 248, 255, 255),
    .empty_title           = RGBA8(236, 242, 250, 255),
    .empty_subtitle        = RGBA8(168, 184, 204, 255),
    .upd_pill_shadow       = RGBA8(4, 8, 14, 96),
    .upd_pill_glow         = RGBA8(48, 204, 255, 64),
    .upd_pill_bg_top       = RGBA8(38, 48, 64, 226),
    .upd_pill_bg_bot       = RGBA8(26, 34, 46, 230),
    .upd_pill_border       = RGBA8(84, 200, 250, 215),
    .upd_pill_text         = RGBA8(236, 244, 254, 255),

    /* Pildora de actualizacion disponible (Dark Glassmorphism ambar suave) */
    .upd_warn_pill_shadow  = RGBA8(6, 4, 2, 112),
    .upd_warn_pill_glow    = RGBA8(252, 174, 48, 72),
    .upd_warn_pill_bg_top  = RGBA8(66, 50, 28, 234),
    .upd_warn_pill_bg_bot  = RGBA8(46, 34, 19, 238),
    .upd_warn_pill_border  = RGBA8(248, 180, 68, 226),
    .upd_warn_pill_icon    = RGBA8(255, 186, 58, 255),
    .upd_warn_pill_text    = RGBA8(255, 232, 186, 255),
    .upd_warn_pill_accent  = RGBA8(255, 200, 88, 255),

    /* Pildora Nextendo (Tema Oscuro: estilo XCI Flow esmeralda / pizarra) */
    .nx_pill_shadow        = RGBA8(4, 14, 10, 96),
    .nx_pill_glow          = RGBA8(36, 224, 122, 62),
    .nx_pill_bg_top        = RGBA8(18, 46, 32, 236),
    .nx_pill_bg_bot        = RGBA8(12, 34, 24, 240),
    .nx_pill_border        = RGBA8(76, 235, 143, 230),
    .nx_pill_dot           = RGBA8(66, 250, 143, 255),
    .nx_pill_dot_glow      = RGBA8(62, 255, 148, 86),
    .nx_pill_text          = RGBA8(240, 252, 245, 255),
    .nx_idle_bg_top        = RGBA8(22, 30, 42, 230),
    .nx_idle_bg_bot        = RGBA8(16, 23, 33, 234),
    .nx_idle_border        = RGBA8(97, 133, 153, 184),
    .nx_idle_dot           = RGBA8(107, 168, 199, 235),
    .nx_idle_text          = RGBA8(194, 214, 230, 240),

    /* Banner toast flotante */
    .toast_bg_top          = RGBA8(34, 44, 58, 242),
    .toast_bg_bot          = RGBA8(24, 31, 42, 244),
    .toast_border          = RGBA8(68, 206, 255, 235),
    .toast_text            = RGBA8(240, 246, 254, 255),
    .toast_err_bg_top      = RGBA8(58, 24, 32, 244),
    .toast_err_bg_bot      = RGBA8(42, 18, 24, 244),
    .toast_err_border      = RGBA8(246, 98, 116, 235),
    .toast_err_text        = RGBA8(255, 216, 222, 255),

    /* Modales flotantes (Dark Glassmorphism) */
    .modal_backdrop_tint   = RGBA8(6, 10, 16, 118),
    .modal_shadow          = RGBA8(2, 6, 12, 155),
    .modal_halo            = RGBA8(56, 202, 255, 86),
    .modal_bg_top          = RGBA8(34, 43, 58, 238),
    .modal_bg_bot          = RGBA8(22, 28, 39, 238),
    .modal_border          = RGBA8(122, 174, 216, 185),
    .modal_title           = RGBA8(244, 248, 255, 255),
    .modal_subtitle        = RGBA8(192, 206, 224, 255),
    .modal_accent_title    = RGBA8(94, 214, 255, 255),
    .modal_muted           = RGBA8(162, 178, 198, 245),
    .modal_slot_top        = RGBA8(44, 56, 74, 242),
    .modal_slot_bot        = RGBA8(28, 36, 50, 244),
    .modal_slot_border     = RGBA8(108, 168, 214, 210),
    .modal_track_top       = RGBA8(50, 62, 80, 232),
    .modal_track_bot       = RGBA8(40, 50, 66, 232),
    .modal_ring_track      = RGBA8(74, 92, 114, 155),
    .modal_ring_text       = RGBA8(238, 246, 255, 255),
    .modal_dir_bg_top      = RGBA8(44, 56, 74, 238),
    .modal_dir_bg_bot      = RGBA8(32, 42, 56, 238),
    .modal_dir_border      = RGBA8(102, 148, 188, 195),
    .modal_dir_text        = RGBA8(222, 238, 252, 255),
    .modal_btn_sec_shadow  = RGBA8(4, 8, 14, 105),
    .modal_btn_sec_top     = RGBA8(48, 59, 76, 244),
    .modal_btn_sec_bot     = RGBA8(34, 43, 56, 244),
    .modal_btn_sec_border  = RGBA8(116, 148, 182, 195),
    .modal_btn_sec_text    = RGBA8(238, 244, 252, 255),
    .modal_btn_sec_disabled= RGBA8(122, 136, 154, 215),

    /* Modal de error */
    .err_modal_bg_top      = RGBA8(44, 26, 34, 244),
    .err_modal_bg_bot      = RGBA8(30, 18, 24, 244),
    .err_modal_border      = RGBA8(246, 98, 116, 235),
    .err_modal_title       = RGBA8(255, 148, 160, 255),
    .err_modal_body        = RGBA8(226, 234, 244, 255),
};

static void computeInterpolatedPalette(ThemePalette *out, float t) {
    if (t <= 0.0005f) {
        *out = kThemeLight;
        return;
    }
    if (t >= 0.9995f) {
        *out = kThemeDark;
        return;
    }
    const uint32_t *a = (const uint32_t *)&kThemeLight;
    const uint32_t *b = (const uint32_t *)&kThemeDark;
    uint32_t *d = (uint32_t *)out;
    const size_t n = sizeof(ThemePalette) / sizeof(uint32_t);
    for (size_t i = 0; i < n; i++) {
        d[i] = lerpRgba(a[i], b[i], t);
    }
}

/* Mezcla lineal rapida de dos buffers RGBA8888 (con alfa) en destino */
static void blendRgbaBuffers(uint32_t *dst, const uint32_t *src0, const uint32_t *src1,
                             size_t count, float t, bool opaque_alpha) {
    uint32_t t256  = (uint32_t)(clampf(t, 0.0f, 1.0f) * 256.0f + 0.5f);
    if (t256 > 256u) t256 = 256u;
    uint32_t it256 = 256u - t256;
    if (opaque_alpha) {
        for (size_t i = 0; i < count; i++) {
            uint32_t p0 = src0[i];
            uint32_t p1 = src1[i];
            uint32_t rb = (((p0 & 0x00FF00FFu) * it256 + (p1 & 0x00FF00FFu) * t256 + 0x00800080u) >> 8) & 0x00FF00FFu;
            uint32_t g  = ((((p0 >> 8) & 0xFFu) * it256 + ((p1 >> 8) & 0xFFu) * t256 + 128u) >> 8);
            dst[i] = 0xFF000000u | rb | (g << 8);
        }
    } else {
        for (size_t i = 0; i < count; i++) {
            uint32_t p0 = src0[i];
            uint32_t p1 = src1[i];
            if ((p0 | p1) == 0u) { dst[i] = 0u; continue; }
            uint32_t rb = (((p0 & 0x00FF00FFu) * it256 + (p1 & 0x00FF00FFu) * t256 + 0x00800080u) >> 8) & 0x00FF00FFu;
            uint32_t ga = ((((p0 >> 8) & 0x00FF00FFu) * it256 + ((p1 >> 8) & 0x00FF00FFu) * t256 + 0x00800080u) >> 8) & 0x00FF00FFu;
            dst[i] = rb | (ga << 8);
        }
    }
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
                            bool dst_has_alpha, const ThemePalette *pal) {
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
    uint8_t sh_r = colR(pal->arrow_shadow), sh_g = colG(pal->arrow_shadow), sh_b = colB(pal->arrow_shadow);
    float   sh_a = (float)colA(pal->arrow_shadow);
    float   ft_r = (float)colR(pal->arrow_fill_top), ft_g = (float)colG(pal->arrow_fill_top), ft_b = (float)colB(pal->arrow_fill_top);
    float   fb_r = (float)colR(pal->arrow_fill_bot), fb_g = (float)colG(pal->arrow_fill_bot), fb_b = (float)colB(pal->arrow_fill_bot);
    float   bd_r = (float)colR(pal->arrow_border),   bd_g = (float)colG(pal->arrow_border),   bd_b = (float)colB(pal->arrow_border);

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
                    uint8_t sa = (uint8_t)(sa_f * sa_f * sh_a);
                    row[px] = dst_has_alpha
                        ? blendOverRgba(row[px], sh_r, sh_g, sh_b, sa)
                        : blendOver(row[px], sh_r, sh_g, sh_b, sa);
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
                float fr = ft_r + (fb_r - ft_r) * t_grad;
                float fg = ft_g + (fb_g - ft_g) * t_grad;
                float fb_c = ft_b + (fb_b - ft_b) * t_grad;

                if (flash > 0.01f) {
                    fr = clampf(fr * boost, 0.0f, 255.0f);
                    fg = clampf(fg * boost, 0.0f, 255.0f);
                }

                float border_mix = 1.0f - smoothstepf(1.4f, 3.0f, d);
                uint8_t r = (uint8_t)(fr * (1.0f - border_mix) + bd_r * border_mix);
                uint8_t g = (uint8_t)(fg * (1.0f - border_mix) + bd_g * border_mix);
                uint8_t b = (uint8_t)(fb_c * (1.0f - border_mix) + bd_b * border_mix);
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
/* Pre-renderizado de fondo estatico (Claro u Oscuro + curva Wii + footer)    */
/* -------------------------------------------------------------------------- */
static void buildStaticBackground(const VgcV2Renderer *r, uint32_t *bg, const ThemePalette *pal) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float invS = 1.0f / S;

    const float u0_r = (float)colR(pal->bg_top_start), u0_g = (float)colG(pal->bg_top_start), u0_b = (float)colB(pal->bg_top_start);
    const float u1_r = (float)colR(pal->bg_top_end),   u1_g = (float)colG(pal->bg_top_end),   u1_b = (float)colB(pal->bg_top_end);
    const float t0_r = (float)colR(pal->tray_top),     t0_g = (float)colG(pal->tray_top),     t0_b = (float)colB(pal->tray_top);
    const float t1_r = (float)colR(pal->tray_bot),     t1_g = (float)colG(pal->tray_bot),     t1_b = (float)colB(pal->tray_bot);

    const uint8_t sh_r = colR(pal->curve_shadow_tint), sh_g = colG(pal->curve_shadow_tint), sh_b = colB(pal->curve_shadow_tint);
    const float   sh_a = (float)colA(pal->curve_shadow_tint);
    const uint8_t sn_r = colR(pal->curve_sheen_tint),  sn_g = colG(pal->curve_sheen_tint),  sn_b = colB(pal->curve_sheen_tint);
    const float   sn_a = (float)colA(pal->curve_sheen_tint);
    const uint8_t hi_r = colR(pal->curve_highlight),   hi_g = colG(pal->curve_highlight),   hi_b = colB(pal->curve_highlight);
    const float   hi_a = (float)colA(pal->curve_highlight);
    const uint8_t ln_r = colR(pal->curve_line),        ln_g = colG(pal->curve_line),        ln_b = colB(pal->curve_line);
    const float   ln_a = (float)colA(pal->curve_line);
    const uint8_t gl_r = colR(pal->curve_glow),        gl_g = colG(pal->curve_glow),        gl_b = colB(pal->curve_glow);
    const float   gl_a = (float)colA(pal->curve_glow);

    /* 1. Fondo superior + separador curvo azul neon + estante curvo inferior */
    for (int y = 0; y < H; y++) {
        float dy = ((float)y + 0.5f) * invS;
        float top_t = clampf(dy / 576.0f, 0.0f, 1.0f);
        uint8_t ur = (uint8_t)(u0_r + (u1_r - u0_r) * top_t + 0.5f);
        uint8_t ug = (uint8_t)(u0_g + (u1_g - u0_g) * top_t + 0.5f);
        uint8_t ub = (uint8_t)(u0_b + (u1_b - u0_b) * top_t + 0.5f);
        uint32_t upper_col = RGBA8(ur, ug, ub, 255);

        uint32_t *row = &bg[y * W];
        for (int x = 0; x < W; x++) {
            float dx = ((float)x + 0.5f) * invS;
            float cy = wiiCurveDesignY(dx);
            float dist = dy - cy; /* < 0 arriba de la curva, > 0 abajo (franja inferior) */

            if (dist < -10.0f) {
                row[x] = upper_col;
            } else {
                uint32_t px_col = upper_col;
                if (dist > -1.0f) {
                    /* Estante inferior con degradado suave */
                    float tray_t = clampf((dy - 521.0f) / 199.0f, 0.0f, 1.0f);
                    uint8_t lr = (uint8_t)clampi((int)(t0_r + (t1_r - t0_r) * tray_t + 0.5f), 0, 255);
                    uint8_t lg = (uint8_t)clampi((int)(t0_g + (t1_g - t0_g) * tray_t + 0.5f), 0, 255);
                    uint8_t lb = (uint8_t)clampi((int)(t0_b + (t1_b - t0_b) * tray_t + 0.5f), 0, 255);
                    uint32_t lower_col = RGBA8(lr, lg, lb, 255);

                    /* Sombra suave debajo de la curva */
                    if (dist > 0.0f && dist < 14.0f) {
                        float sh = 1.0f - (dist / 14.0f);
                        uint8_t sa = (uint8_t)(sh * sh * sh_a);
                        if (sa > 0) lower_col = blendOver(lower_col, sh_r, sh_g, sh_b, sa);
                    }
                    /* Banda sutil tipo brillo Wii sobre el estante */
                    if (dist >= 12.0f && dist < 50.0f) {
                        float b_t = sinf(((dist - 12.0f) / 38.0f) * (float)M_PI);
                        uint8_t sa = (uint8_t)(b_t * sn_a);
                        if (sa > 0) lower_col = blendOver(lower_col, sn_r, sn_g, sn_b, sa);
                    }

                    /* Mezcla anti-aliased entre area superior e inferior */
                    float lower_mix = smoothstepf(-0.7f, 0.7f, dist);
                    px_col = (lower_mix <= 0.0f) ? upper_col :
                             (lower_mix >= 1.0f) ? lower_col :
                             blendOver(upper_col,
                                       colR(lower_col), colG(lower_col), colB(lower_col),
                                       (uint8_t)(lower_mix * 255.0f));
                }

                /* Halo difuso azul neon cian alrededor de la linea curva */
                float line_d = fabsf(dist);
                if (line_d < 10.0f && gl_a > 0.5f) {
                    float gt = 1.0f - (line_d / 10.0f);
                    uint8_t ga = (uint8_t)(gt * gt * gl_a);
                    if (ga > 0) px_col = blendOver(px_col, gl_r, gl_g, gl_b, ga);
                }

                /* Brillo sutil justo encima de la linea azul */
                if (dist > -2.5f && dist < -0.5f) {
                    float hi = 1.0f - fabsf(dist + 1.5f);
                    if (hi > 0.0f) px_col = blendOver(px_col, hi_r, hi_g, hi_b, (uint8_t)(hi * hi_a));
                }

                /* Linea curva azul neon cian brillante */
                if (line_d < 2.2f) {
                    float la = clampf(1.0f - (line_d - 0.85f) / 1.35f, 0.0f, 1.0f);
                    px_col = blendOver(px_col, ln_r, ln_g, ln_b, (uint8_t)(la * ln_a));
                }

                row[x] = px_col;
            }
        }
    }

    /* 2. Pildora flotante glassmorphism en el footer (4 acciones: A, B, Y, +) */
    float pill_w = 588.0f * S;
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
        uint8_t fsr = colR(pal->footer_shadow), fsg = colG(pal->footer_shadow), fsb = colB(pal->footer_shadow);
        float   fsa = (float)colA(pal->footer_shadow);
        for (int py = iy0; py <= iy1; py++) {
            uint32_t *row = &bg[py * W];
            for (int px = ix0; px <= ix1; px++) {
                float d = sdfRoundedBox((float)px + 0.5f, (float)py + 0.5f, sh_cx, sh_cy, sh_hx, sh_hy, pill_r);
                if (d < blur_r) {
                    float t = (d <= 0.0f) ? 1.0f : (1.0f - d / blur_r);
                    uint8_t a = (uint8_t)(t * t * fsa);
                    if (a > 0) row[px] = blendOver(row[px], fsr, fsg, fsb, a);
                }
            }
        }
    }

    /* Cuerpo de la pildora + borde sutil */
    fillRoundedRectAA(bg, (uint32_t)W, W, H, pill_x, pill_y, pill_w, pill_h, pill_r,
                      pal->footer_bg_top, pal->footer_bg_bot, false);
    strokeRoundedRectAA(bg, (uint32_t)W, W, H, pill_x, pill_y, pill_w, pill_h, pill_r,
                        1.25f * S, pal->footer_border, false);

    /* 3. Opciones minimalistas dentro de la pildora: (A) Lanzar  (B) Atrás  (Y) Mover  (+) Salir */
    const uint32_t icon_col = pal->footer_icon;
    const uint32_t text_col = pal->footer_text;
    float btn_cy = pill_y + pill_h * 0.5f;
    float btn_r  = 14.5f * S;
    float text_base = btn_cy + 8.5f * S;

    /* Item 1: (A) Lanzar */
    float x1 = pill_x + 42.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x1, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "A", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x1 - gw * 0.5f, btn_cy + 6.8f * S, "A", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x1 + 23.0f * S, text_base, "Lanzar", text_col, S, 0.0f, false);
    }

    /* Item 2: (B) Atrás */
    float x2 = pill_x + 204.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x2, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "B", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x2 - gw * 0.5f, btn_cy + 6.8f * S, "B", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x2 + 23.0f * S, text_base, "Atr\xC3\xA1s", text_col, S, 0.0f, false);
    }

    /* Item 3: (Y) Mover */
    float x3 = pill_x + 338.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x3, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        float gw = measureTextScaled(&g_font_btn, "Y", S, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_btn, x3 - gw * 0.5f, btn_cy + 6.8f * S, "Y", icon_col, S, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x3 + 23.0f * S, text_base, "Mover", text_col, S, 0.0f, false);
    }

    /* Item 4: (+) Salir */
    float x4 = pill_x + 486.0f * S;
    drawCircleOutlineAA(bg, (uint32_t)W, W, H, x4, btn_cy, btn_r, 1.8f * S, icon_col);
    {
        /* Cruz '+' dibujada vectorialmente para simetria perfecta dentro del circulo */
        float arm = 6.5f * S;
        drawLineCapsuleAA(bg, (uint32_t)W, W, H, x4 - arm, btn_cy, x4 + arm, btn_cy, 1.15f * S, icon_col, false);
        drawLineCapsuleAA(bg, (uint32_t)W, W, H, x4, btn_cy - arm, x4, btn_cy + arm, 1.15f * S, icon_col, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_pill, x4 + 23.0f * S, text_base, "Salir", text_col, S, 0.0f, false);
    }

    /* 4. Titulo "XCI Loader NX" limpio arriba a la izquierda */
    {
        const float tx = 26.0f * S;
        const float ty = 50.0f * S;
        const float ts = 0.90f * S;
        const char *brand_main = "XCI Loader ";
        float main_w = measureTextScaled(&g_font_title, brand_main, ts, 0.0f);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_title, tx, ty,
                       brand_main, pal->brand_main, ts, 0.0f, false);
        drawTextBuffer(bg, (uint32_t)W, W, H, &g_font_title, tx + main_w, ty,
                       "NX", pal->brand_accent, ts, 0.2f, false);
    }
}

static void computeArcTransform(const VgcV2Renderer *r, float rel,
                                float *out_x, float *out_y, float *out_angle, float *out_scale);
static void drawPillOuterGlow(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                              float x0, float y0, float w, float h, float r,
                              float y_off, float blur_r,
                              uint8_t gr, uint8_t gg, uint8_t gb, float max_alpha, bool dst_has_alpha);

static void buildDockFrontSprite(uint32_t *spr, int dock_w, int dock_h, int fb_w,
                                 int dock_x0, int dock_y0, int dock_clip_y, float S,
                                 const ThemePalette *pal) {
    if (!spr || !pal) return;
    float lcx   = (float)fb_w * 0.5f - (float)dock_x0;
    float lip_y = (float)dock_clip_y - (float)dock_y0;
    float bw = 240.0f * S;
    float bh = 46.0f * S;
    float bx = lcx - bw * 0.5f;
    float by = lip_y - 4.0f * S;
    float br = 16.0f * S;

    /* Sombra suave debajo del dock */
    drawPillOuterGlow(spr, (uint32_t)dock_w, dock_w, dock_h,
                      bx, by, bw, bh, br,
                      5.0f * S, 13.0f * S,
                      colR(pal->dock_shadow), colG(pal->dock_shadow), colB(pal->dock_shadow),
                      (float)colA(pal->dock_shadow), true);

    /* Halo cian suave en el contorno del dock */
    drawPillOuterGlow(spr, (uint32_t)dock_w, dock_w, dock_h,
                      bx, by, bw, bh, br,
                      0.0f, 9.0f * S,
                      colR(pal->dock_glow), colG(pal->dock_glow), colB(pal->dock_glow),
                      (float)colA(pal->dock_glow), true);

    /* Cuerpo glassmorphism del frente del dock */
    fillRoundedRectAA(spr, (uint32_t)dock_w, dock_w, dock_h,
                      bx, by, bw, bh, br,
                      pal->dock_body_top, pal->dock_body_bot, true);

    /* Recorte/borde luminoso superior donde entra el cartucho */
    float in_w = 204.0f * S;
    float in_h = 10.0f * S;
    float in_x = lcx - in_w * 0.5f;
    float in_y = by + 3.5f * S;
    fillRoundedRectAA(spr, (uint32_t)dock_w, dock_w, dock_h,
                      in_x, in_y, in_w, in_h, 5.0f * S,
                      pal->dock_lip_top, pal->dock_lip_bot, true);

    /* Linea de luz neon brillante a lo largo del labio de la ranura */
    drawLineCapsuleAA(spr, (uint32_t)dock_w, dock_w, dock_h,
                      in_x + 12.0f * S, in_y + 2.0f * S,
                      in_x + in_w - 12.0f * S, in_y + 2.0f * S,
                      1.4f * S, pal->dock_lip_line, true);

    /* Borde exterior nitido del bisel */
    strokeRoundedRectAA(spr, (uint32_t)dock_w, dock_w, dock_h,
                        bx, by, bw, bh, br,
                        1.5f * S, pal->dock_border, true);
}

static void buildFooterVariantSprites(const VgcV2Renderer *r, const uint32_t *bg,
                                      uint32_t *out_launch, uint32_t *out_eject,
                                      const ThemePalette *pal) {
    if (!r || !bg || !out_launch || !out_eject || !pal) return;
    const float S = r->scale;
    float pill_w = 588.0f * S;
    float pill_h = 56.0f * S;
    float pill_x = ((float)r->fb_w - pill_w) * 0.5f;
    float pill_y = 626.0f * S;

    /* Copiar "(A) Lanzar" directamente desde el fondo pre-renderizado */
    for (int y = 0; y < r->footer_h; y++) {
        memcpy(&out_launch[y * r->footer_w],
               &bg[(r->footer_y0 + y) * r->fb_w + r->footer_x0],
               (size_t)r->footer_w * sizeof(uint32_t));
    }

    /* Construir "(A) Expulsar" sobre el mismo degradado real de la pildora (coloreado segun bg) */
    uint32_t top_c = pal->footer_bg_top;
    uint32_t bot_c = pal->footer_bg_bot;
    for (int y = 0; y < r->footer_h; y++) {
        float py_f = (float)(r->footer_y0 + y) + 0.5f;
        float t = clampf((py_f - pill_y) / pill_h, 0.0f, 1.0f);
        uint32_t c_grad = lerpRgba(top_c, bot_c, t);
        /* Tomar color de fondo ya compuesto bajo la pildora desde una columna libre del mismo renglon */
        int sample_x = clampi((int)floorf(pill_x + 178.0f * S), 0, r->fb_w - 1);
        uint32_t bgc = (colA(c_grad) == 255) ? c_grad : bg[(r->footer_y0 + y) * r->fb_w + sample_x];
        uint32_t *row = &out_eject[y * r->footer_w];
        for (int x = 0; x < r->footer_w; x++) row[x] = bgc;
    }

    float btn_cy = pill_y + pill_h * 0.5f;
    float text_base = btn_cy + 8.5f * S - (float)r->footer_y0;
    float text_x = (pill_x + 42.0f * S + 23.0f * S) - (float)r->footer_x0;
    drawTextBuffer(out_eject, (uint32_t)r->footer_w, r->footer_w, r->footer_h,
                   &g_font_pill, text_x, text_base, "Expulsar",
                   pal->footer_text, S, 0.0f, false);
}

static void buildCartUpdateBadgeSprite(uint32_t *spr, int W, int H, const ThemePalette *pal) {
    if (!spr || !pal || W <= 0 || H <= 0) return;
    memset(spr, 0, (size_t)W * (size_t)H * sizeof(uint32_t));

    /* Pildora crema/ambar discreta "↑ Update" en espacio de cartucho (180x276) */
    const float pw = 104.0f;
    const float ph = 28.0f;
    const float pr = ph * 0.5f;
    const float px = ((float)W - pw) * 0.5f;
    const float py = ((float)H - ph) * 0.5f;
    const float cy = py + ph * 0.5f;

    /* Sombra suave + halo calido discreto */
    drawPillOuterGlow(spr, (uint32_t)W, W, H, px, py, pw, ph, pr,
                      1.8f, 6.0f,
                      colR(pal->upd_warn_pill_shadow), colG(pal->upd_warn_pill_shadow), colB(pal->upd_warn_pill_shadow),
                      (float)colA(pal->upd_warn_pill_shadow) * 1.15f, true);
    drawPillOuterGlow(spr, (uint32_t)W, W, H, px, py, pw, ph, pr,
                      0.0f, 3.8f,
                      colR(pal->upd_warn_pill_glow), colG(pal->upd_warn_pill_glow), colB(pal->upd_warn_pill_glow),
                      (float)colA(pal->upd_warn_pill_glow) * 0.85f, true);

    /* Cuerpo de la pildora + borde ambar suave */
    fillRoundedRectAA(spr, (uint32_t)W, W, H, px, py, pw, ph, pr,
                      pal->upd_warn_pill_bg_top, pal->upd_warn_pill_bg_bot, true);
    strokeRoundedRectAA(spr, (uint32_t)W, W, H, px + 0.5f, py + 0.5f, pw - 1.0f, ph - 1.0f,
                        pr - 0.5f, 1.5f, pal->upd_warn_pill_border, true);

    /* Circulo ambar-naranja con flecha blanca hacia arriba "↑" + texto "Update" */
    const float text_sc = 0.84f;
    const float circ_r  = 7.8f;
    const float ico_gap = 6.0f;
    const float tw      = measureTextScaled(&g_font_badge_b, "Update", text_sc, 0.25f);
    const float cw      = circ_r * 2.0f + ico_gap + tw;
    const float x0      = px + (pw - cw) * 0.5f;

    const float icx = x0 + circ_r;
    const float icy = cy;
    fillCircleAA(spr, (uint32_t)W, W, H, icx, icy, circ_r, pal->upd_warn_pill_icon, true);

    /* Flecha blanca "↑" vectorial nítida dentro del circulo */
    const uint32_t white = RGBA8(255, 255, 255, 255);
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, icx, icy + 4.0f, icx, icy - 3.6f, 1.15f, white, true);
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, icx, icy - 4.0f, icx - 3.3f, icy - 0.5f, 1.10f, white, true);
    drawLineCapsuleAA(spr, (uint32_t)W, W, H, icx, icy - 4.0f, icx + 3.3f, icy - 0.5f, 1.10f, white, true);

    drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_badge_b,
                   x0 + circ_r * 2.0f + ico_gap, cy + 5.2f,
                   "Update", pal->upd_warn_pill_text, text_sc, 0.25f, true);
}

static void formatNextendoCompactCount(int count, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (count < 1000) {
        snprintf(out, out_sz, "%d", count);
    } else if (count < 10000) {
        snprintf(out, out_sz, "%d,%03d", count / 1000, count % 1000);
    } else {
        float k = (float)count / 1000.0f;
        snprintf(out, out_sz, (k >= 100.0f) ? "%.0fK" : "%.1fK", k);
    }
}

/* Obtiene o construye en cache el sprite RGBA de la mini-pildora Nextendo ("● N") en espacio de cartucho */
static const uint32_t *getOrBuildCartNextendoBadge(VgcV2Renderer *r, int count,
                                                   int *out_w, int *out_h, float *out_pill_w) {
    if (!r || count <= 0) return NULL;

    for (int i = 0; i < r->cart_nx_badge_count; i++) {
        if (r->cart_nx_badges[i].count == count && r->cart_nx_badges[i].spr) {
            if (out_w) *out_w = r->cart_nx_badges[i].w;
            if (out_h) *out_h = r->cart_nx_badges[i].h;
            if (out_pill_w) *out_pill_w = r->cart_nx_badges[i].pill_w;
            return r->cart_nx_badges[i].spr;
        }
    }

    char label[24];
    formatNextendoCompactCount(count, label, sizeof(label));

    const float text_sc = 0.78f;
    const float dot_r   = 3.4f;
    const float dot_gap = 5.5f;
    const float tw      = measureTextScaled(&g_font_badge_b, label, text_sc, 0.2f);
    const float ph      = 21.0f;
    const float pr      = ph * 0.5f;
    const float pw      = clampf(10.0f + dot_r * 2.0f + dot_gap + tw + 10.0f, 44.0f, 92.0f);

    const int pad = 7;
    int W = (int)ceilf(pw) + pad * 2;
    int H = (int)ceilf(ph) + pad * 2;
    if (W & 1) W++;
    if (H & 1) H++;

    uint32_t *spr = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    if (!spr) return NULL;

    const float px = ((float)W - pw) * 0.5f;
    const float py = ((float)H - ph) * 0.5f;
    const float cy = py + ph * 0.5f;

    /* Sombra suave + pildora oscura translucida con borde sutil (identica a XCI Flow) */
    drawPillOuterGlow(spr, (uint32_t)W, W, H, px, py, pw, ph, pr,
                      1.2f, 4.5f, 4, 8, 14, 130.0f, true);
    fillRoundedRectAA(spr, (uint32_t)W, W, H, px, py, pw, ph, pr,
                      RGBA8(22, 29, 39, 236), RGBA8(14, 20, 28, 238), true);
    strokeRoundedRectAA(spr, (uint32_t)W, W, H, px + 0.5f, py + 0.5f, pw - 1.0f, ph - 1.0f,
                        pr - 0.5f, 1.15f, RGBA8(136, 178, 168, 150), true);

    /* Punto verde esmeralda luminoso a la izquierda */
    const float inner_w = dot_r * 2.0f + dot_gap + tw;
    const float x0      = px + (pw - inner_w) * 0.5f;
    const float dot_cx  = x0 + dot_r;
    fillCircleAA(spr, (uint32_t)W, W, H, dot_cx, cy, dot_r + 2.2f, RGBA8(32, 232, 124, 86), true);
    fillCircleAA(spr, (uint32_t)W, W, H, dot_cx, cy, dot_r,        RGBA8(44, 242, 138, 255), true);
    fillCircleAA(spr, (uint32_t)W, W, H, dot_cx - 0.9f, cy - 0.9f, 1.1f, RGBA8(206, 255, 228, 195), true);

    /* Numero blanco nitido con sombra oscura compacta */
    const float tx = x0 + dot_r * 2.0f + dot_gap;
    const float tb = cy + 4.8f;
    drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_badge_b,
                   tx + 0.8f, tb + 1.0f, label, RGBA8(6, 10, 14, 165), text_sc, 0.2f, true);
    drawTextBuffer(spr, (uint32_t)W, W, H, &g_font_badge_b,
                   tx, tb, label, RGBA8(248, 252, 255, 255), text_sc, 0.2f, true);

    int slot = 0;
    if (r->cart_nx_badge_count < 24) {
        slot = r->cart_nx_badge_count++;
    } else {
        slot = r->cart_nx_badge_next;
        r->cart_nx_badge_next = (r->cart_nx_badge_next + 1) % 24;
        free(r->cart_nx_badges[slot].spr);
    }
    r->cart_nx_badges[slot].count  = count;
    r->cart_nx_badges[slot].w      = W;
    r->cart_nx_badges[slot].h      = H;
    r->cart_nx_badges[slot].pill_w = pw;
    r->cart_nx_badges[slot].spr    = spr;

    if (out_w) *out_w = W;
    if (out_h) *out_h = H;
    if (out_pill_w) *out_pill_w = pw;
    return spr;
}

static void buildPrebakedStaticSprites(VgcV2Renderer *r) {
    const float S = r->scale;

    /* 1. Flechas Wii izquierda/derecha pre-renderizadas en sprites RGBA (Claro y Oscuro) */
    r->arrow_w = (int)ceilf((44.0f * 1.55f + 18.0f) * S);
    r->arrow_h = (int)ceilf((64.0f * 1.35f + 18.0f) * S);
    if (r->arrow_w & 1) r->arrow_w++;
    if (r->arrow_h & 1) r->arrow_h++;
    size_t acnt = (size_t)r->arrow_w * (size_t)r->arrow_h;
    r->arrow_l_light   = (uint32_t *)calloc(acnt, sizeof(uint32_t));
    r->arrow_r_light   = (uint32_t *)calloc(acnt, sizeof(uint32_t));
    r->arrow_l_dark    = (uint32_t *)calloc(acnt, sizeof(uint32_t));
    r->arrow_r_dark    = (uint32_t *)calloc(acnt, sizeof(uint32_t));
    r->arrow_blend_tmp = (uint32_t *)calloc(acnt, sizeof(uint32_t));
    if (r->arrow_l_light) {
        drawWiiNavArrow(r->arrow_l_light, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, true, 0.0f, true, &kThemeLight);
    }
    if (r->arrow_r_light) {
        drawWiiNavArrow(r->arrow_r_light, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, false, 0.0f, true, &kThemeLight);
    }
    if (r->arrow_l_dark) {
        drawWiiNavArrow(r->arrow_l_dark, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, true, 0.0f, true, &kThemeDark);
    }
    if (r->arrow_r_dark) {
        drawWiiNavArrow(r->arrow_r_dark, (uint32_t)r->arrow_w, r->arrow_w, r->arrow_h,
                        (float)r->arrow_w * 0.5f, (float)r->arrow_h * 0.5f,
                        44.0f * S, 64.0f * S, false, 0.0f, true, &kThemeDark);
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
            float margin = rad + 4.0f * S;
            r->glow_skip_x0 = clampi((int)ceilf((c_x - hx + margin) - (float)ix0), 0, r->glow_w);
            r->glow_skip_x1 = clampi((int)floorf((c_x + hx - margin) - (float)ix0), 0, r->glow_w);
            r->glow_skip_y0 = clampi((int)ceilf((c_y - hy + margin) - (float)iy0), 0, r->glow_h);
            r->glow_skip_y1 = clampi((int)floorf((c_y + hy - margin) - (float)iy0), 0, r->glow_h);
        }
    }

    /* 3b. Sprite pre-renderizado del badge ambar "↑ Update" para cartuchos no seleccionados (Claro y Oscuro) */
    r->cart_upd_w = 124;
    r->cart_upd_h = 44;
    {
        size_t ucnt = (size_t)r->cart_upd_w * (size_t)r->cart_upd_h;
        r->cart_upd_badge_light = (uint32_t *)calloc(ucnt, sizeof(uint32_t));
        r->cart_upd_badge_dark  = (uint32_t *)calloc(ucnt, sizeof(uint32_t));
        r->cart_upd_badge_blend = (uint32_t *)calloc(ucnt, sizeof(uint32_t));
        buildCartUpdateBadgeSprite(r->cart_upd_badge_light, r->cart_upd_w, r->cart_upd_h, &kThemeLight);
        buildCartUpdateBadgeSprite(r->cart_upd_badge_dark,  r->cart_upd_w, r->cart_upd_h, &kThemeDark);
    }

    /* 4. Buffers de cache dinamico: titulo+pildoras(+Nextendo), reloj 7-seg, topbar, theme_pill, storage y banner overlay */
    r->meta_w  = clampi((int)ceilf(1040.0f * S), 64, r->fb_w);
    r->meta_h  = clampi((int)ceilf(126.0f * S), 32, r->fb_h);
    r->meta_x0 = (r->fb_w - r->meta_w) / 2;
    r->meta_y0 = clampi((int)floorf(408.0f * S), 0, r->fb_h - r->meta_h);
    r->meta_cache = (uint32_t *)calloc((size_t)r->meta_w * (size_t)r->meta_h, sizeof(uint32_t));
    r->meta_cached_sel        = -2;
    r->meta_cached_count      = -1;
    r->meta_cached_has_upd    = false;
    r->meta_cached_inserted   = false;
    r->meta_cached_has_nx     = false;
    r->meta_cached_nx_players = -1;
    r->meta_cached_theme      = -1.0f;
    r->meta_cached_latest_ver[0] = '\0';
    r->meta_used_x0 = 1;
    r->meta_used_x1 = 0;

    /* 4b. Pre-renderizado de las variantes del boton (A) en la pildora footer: Lanzar vs Expulsar (Claro y Oscuro) */
    {
        float pill_w = 588.0f * S;
        float pill_x = ((float)r->fb_w - pill_w) * 0.5f;
        float pill_y = 626.0f * S;
        r->footer_x0 = clampi((int)floorf(pill_x + 61.0f * S), 0, r->fb_w - 1);
        r->footer_y0 = clampi((int)floorf(pill_y + 8.0f * S), 0, r->fb_h - 1);
        r->footer_w  = clampi((int)ceilf(120.0f * S), 32, r->fb_w - r->footer_x0);
        r->footer_h  = clampi((int)ceilf(40.0f * S), 16, r->fb_h - r->footer_y0);
        size_t fcnt  = (size_t)r->footer_w * (size_t)r->footer_h;
        r->footer_launch_light = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_eject_light  = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_launch_dark  = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_eject_dark   = (uint32_t *)malloc(fcnt * sizeof(uint32_t));
        r->footer_cached_mode  = -1;
        buildFooterVariantSprites(r, r->bg_cache_light, r->footer_launch_light, r->footer_eject_light, &kThemeLight);
        buildFooterVariantSprites(r, r->bg_cache_dark,  r->footer_launch_dark,  r->footer_eject_dark,  &kThemeDark);
    }

    /* 4c. Pre-renderizado de la ranura/dock fisica retroiluminada (capa trasera + bisel frontal Claro/Oscuro) */
    {
        r->dock_w  = clampi((int)ceilf(284.0f * S), 64, r->fb_w);
        r->dock_h  = clampi((int)ceilf(110.0f * S), 32, r->fb_h);
        r->dock_x0 = (r->fb_w - r->dock_w) / 2;
        r->dock_y0 = clampi((int)floorf(324.0f * S), 0, r->fb_h - r->dock_h);
        r->dock_clip_y = clampi((int)lroundf(362.0f * S), 0, r->fb_h);

        size_t dcnt = (size_t)r->dock_w * (size_t)r->dock_h;
        r->dock_back_spr    = (uint32_t *)calloc(dcnt, sizeof(uint32_t));
        r->dock_front_light = (uint32_t *)calloc(dcnt, sizeof(uint32_t));
        r->dock_front_dark  = (uint32_t *)calloc(dcnt, sizeof(uint32_t));
        r->dock_front_blend = (uint32_t *)calloc(dcnt, sizeof(uint32_t));

        float lcx   = (float)r->fb_w * 0.5f - (float)r->dock_x0;
        float lip_y = (float)r->dock_clip_y - (float)r->dock_y0;

        if (r->dock_back_spr) {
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

        buildDockFrontSprite(r->dock_front_light, r->dock_w, r->dock_h, r->fb_w,
                             r->dock_x0, r->dock_y0, r->dock_clip_y, S, &kThemeLight);
        buildDockFrontSprite(r->dock_front_dark,  r->dock_w, r->dock_h, r->fb_w,
                             r->dock_x0, r->dock_y0, r->dock_clip_y, S, &kThemeDark);
    }

    r->clock_w  = clampi((int)ceilf(168.0f * S), 32, r->fb_w);
    r->clock_h  = clampi((int)ceilf(44.0f * S), 16, r->fb_h);
    r->clock_x0 = (r->fb_w - r->clock_w) / 2;
    r->clock_y0 = clampi((int)floorf(528.0f * S), 0, r->fb_h - r->clock_h);
    r->clock_cache = (uint32_t *)calloc((size_t)r->clock_w * (size_t)r->clock_h, sizeof(uint32_t));
    r->clock_cached_h = -1;
    r->clock_cached_m = -1;
    r->clock_cached_colon = -1;
    r->clock_cached_theme = -1.0f;

    r->topbar_w  = clampi((int)ceilf(540.0f * S), 64, r->fb_w);
    r->topbar_h  = clampi((int)ceilf(104.0f * S), 32, r->fb_h);
    r->topbar_x0 = (r->fb_w - r->topbar_w) / 2;
    r->topbar_y0 = clampi((int)floorf(10.0f * S), 0, r->fb_h - r->topbar_h);
    r->topbar_cache = (uint32_t *)calloc((size_t)r->topbar_w * (size_t)r->topbar_h, sizeof(uint32_t));
    r->topbar_cached_filter   = -1;
    r->topbar_cached_sel      = -2;
    r->topbar_cached_count    = -1;
    r->topbar_cached_usb_conn = false;
    r->topbar_cached_theme    = -1.0f;
    r->topbar_used_x0 = 1;
    r->topbar_used_x1 = 0;

    /* Pildora indicadora de tema en esquina superior izquierda debajo de "XCI Loader NX" */
    r->theme_pill_w  = clampi((int)ceilf(212.0f * S), 64, r->fb_w);
    r->theme_pill_h  = clampi((int)ceilf(52.0f * S), 24, r->fb_h);
    r->theme_pill_x0 = clampi((int)floorf(14.0f * S), 0, r->fb_w - r->theme_pill_w);
    r->theme_pill_y0 = clampi((int)floorf(52.0f * S), 0, r->fb_h - r->theme_pill_h);
    r->theme_pill_cache = (uint32_t *)calloc((size_t)r->theme_pill_w * (size_t)r->theme_pill_h, sizeof(uint32_t));
    r->theme_pill_cached_t = -1.0f;
    r->theme_pill_used_x0 = 1;
    r->theme_pill_used_x1 = 0;

    r->storage_w  = clampi((int)ceilf(324.0f * S), 64, r->fb_w);
    r->storage_h  = clampi((int)ceilf(114.0f * S), 32, r->fb_h);
    r->storage_x0 = clampi(r->fb_w - r->storage_w - (int)floorf(6.0f * S), 0, r->fb_w - r->storage_w);
    r->storage_y0 = clampi((int)floorf(4.0f * S), 0, r->fb_h - r->storage_h);
    r->storage_cache = (uint32_t *)calloc((size_t)r->storage_w * (size_t)r->storage_h, sizeof(uint32_t));
    r->storage_cached_valid = false;
    r->storage_cached_theme = -1.0f;
    r->storage_used_x0 = 1;
    r->storage_used_x1 = 0;

    r->overlay_w  = clampi((int)ceilf(848.0f * S), 64, r->fb_w);
    r->overlay_h  = clampi((int)ceilf(48.0f * S), 16, r->fb_h);
    r->overlay_x0 = (r->fb_w - r->overlay_w) / 2;
    r->overlay_y0 = clampi((int)floorf(22.0f * S), 0, r->fb_h - r->overlay_h);
    r->overlay_cache = (uint32_t *)calloc((size_t)r->overlay_w * (size_t)r->overlay_h, sizeof(uint32_t));
    r->overlay_cached_msg[0] = '\0';
    r->overlay_cached_err = false;
    r->overlay_cached_theme = -1.0f;

    r->blur_w = (r->fb_w + 3) / 4;
    r->blur_h = (r->fb_h + 3) / 4;
    r->blur_a = (uint32_t *)calloc((size_t)r->blur_w * (size_t)r->blur_h, sizeof(uint32_t));
    r->blur_b = (uint32_t *)calloc((size_t)r->blur_w * (size_t)r->blur_h, sizeof(uint32_t));
    r->modal_was_active = false;
}

bool vgcV2RenderInit(VgcV2Renderer *r, int fb_w, int fb_h) {
    if (!r || fb_w <= 0 || fb_h <= 0) return false;
    memset(r, 0, sizeof(VgcV2Renderer));
    r->fb_w          = fb_w;
    r->fb_h          = fb_h;
    r->scale         = (float)fb_h / (float)VGC_V2_DESIGN_H;
    r->dirty_h       = clampi((int)ceilf(616.0f * r->scale), 0, fb_h);
    r->last_bg_blend = -1.0f;

    size_t fb_bytes = (size_t)fb_w * (size_t)fb_h * sizeof(uint32_t);
    r->bg_cache_light = (uint32_t *)malloc(fb_bytes);
    r->bg_cache_dark  = (uint32_t *)malloc(fb_bytes);
    r->backbuf        = (uint32_t *)malloc(fb_bytes);
    if (!r->bg_cache_light || !r->bg_cache_dark || !r->backbuf) {
        vgcV2RenderFree(r);
        return false;
    }

    buildStaticBackground(r, r->bg_cache_light, &kThemeLight);
    buildStaticBackground(r, r->bg_cache_dark,  &kThemeDark);
    memcpy(r->backbuf, r->bg_cache_light, fb_bytes);
    buildPrebakedStaticSprites(r);
    return true;
}

void vgcV2RenderFree(VgcV2Renderer *r) {
    if (!r) return;
    free(r->bg_cache_light);      r->bg_cache_light      = NULL;
    free(r->bg_cache_dark);       r->bg_cache_dark       = NULL;
    free(r->backbuf);             r->backbuf             = NULL;
    free(r->arrow_l_light);       r->arrow_l_light       = NULL;
    free(r->arrow_r_light);       r->arrow_r_light       = NULL;
    free(r->arrow_l_dark);        r->arrow_l_dark        = NULL;
    free(r->arrow_r_dark);        r->arrow_r_dark        = NULL;
    free(r->arrow_blend_tmp);     r->arrow_blend_tmp     = NULL;
    free(r->glow_spr);            r->glow_spr            = NULL;
    free(r->shadow_mask);         r->shadow_mask         = NULL;
    free(r->cart_upd_badge_light); r->cart_upd_badge_light = NULL;
    free(r->cart_upd_badge_dark);  r->cart_upd_badge_dark  = NULL;
    free(r->cart_upd_badge_blend); r->cart_upd_badge_blend = NULL;
    for (int i = 0; i < r->cart_nx_badge_count; i++) {
        free(r->cart_nx_badges[i].spr);
        r->cart_nx_badges[i].spr = NULL;
    }
    r->cart_nx_badge_count = 0;
    r->cart_nx_badge_next  = 0;
    free(r->meta_cache);          r->meta_cache          = NULL;
    free(r->footer_launch_light); r->footer_launch_light = NULL;
    free(r->footer_eject_light);  r->footer_eject_light  = NULL;
    free(r->footer_launch_dark);  r->footer_launch_dark  = NULL;
    free(r->footer_eject_dark);   r->footer_eject_dark   = NULL;
    free(r->dock_back_spr);       r->dock_back_spr       = NULL;
    free(r->dock_front_light);    r->dock_front_light    = NULL;
    free(r->dock_front_dark);     r->dock_front_dark     = NULL;
    free(r->dock_front_blend);    r->dock_front_blend    = NULL;
    free(r->clock_cache);         r->clock_cache         = NULL;
    free(r->topbar_cache);        r->topbar_cache        = NULL;
    free(r->theme_pill_cache);    r->theme_pill_cache    = NULL;
    free(r->storage_cache);       r->storage_cache       = NULL;
    free(r->overlay_cache);       r->overlay_cache       = NULL;
    free(r->blur_a);              r->blur_a              = NULL;
    free(r->blur_b);              r->blur_b              = NULL;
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

/* Blit rotado bilineal ultrarrapido para sprites RGBA pequenos (ej. badge "↑ Update" en cartuchos) */
static void drawRgbaSpriteRotated(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                                  const uint32_t *spr, int sw, int sh,
                                  float cx, float cy, float angle_rad, float scale, float opacity) {
    if (!fb || !spr || sw <= 1 || sh <= 1 || scale <= 0.05f || opacity <= 0.005f) return;
    const uint32_t op256 = (opacity >= 0.995f) ? 256u : (uint32_t)(clampf(opacity, 0.0f, 1.0f) * 256.0f + 0.5f);
    if (op256 == 0u) return;

    const float half_sw = (float)sw * 0.5f;
    const float half_sh = (float)sh * 0.5f;
    const float cos_a = cosf(angle_rad);
    const float sin_a = sinf(angle_rad);
    const float inv_s = 1.0f / scale;

    const float ext_x = (fabsf(cos_a) * half_sw + fabsf(sin_a) * half_sh) * scale + 2.0f;
    const float ext_y = (fabsf(sin_a) * half_sw + fabsf(cos_a) * half_sh) * scale + 2.0f;
    if (cx + ext_x < 0.0f || cx - ext_x >= (float)fb_w ||
        cy + ext_y < 0.0f || cy - ext_y >= (float)fb_h) {
        return;
    }

    const int ix0 = clampi((int)floorf(cx - ext_x), 0, fb_w - 1);
    const int iy0 = clampi((int)floorf(cy - ext_y), 0, fb_h - 1);
    const int ix1 = clampi((int)ceilf(cx + ext_x), 0, fb_w - 1);
    const int iy1 = clampi((int)ceilf(cy + ext_y), 0, fb_h - 1);
    if (ix0 > ix1 || iy0 > iy1) return;

    const int32_t du_dx = (int32_t)(cos_a * inv_s * 65536.0f);
    const int32_t dv_dx = (int32_t)(-sin_a * inv_s * 65536.0f);
    const int32_t du_dy = (int32_t)(sin_a * inv_s * 65536.0f);
    const int32_t dv_dy = (int32_t)(cos_a * inv_s * 65536.0f);
    const int32_t max_u = (sw - 1) << 16;
    const int32_t max_v = (sh - 1) << 16;

    const float s_dx0 = (float)ix0 + 0.5f - cx;
    const float s_dy0 = (float)iy0 + 0.5f - cy;
    int32_t row_u = (int32_t)((half_sw + (s_dx0 * cos_a + s_dy0 * sin_a) * inv_s - 0.5f) * 65536.0f);
    int32_t row_v = (int32_t)((half_sh + (-s_dx0 * sin_a + s_dy0 * cos_a) * inv_s - 0.5f) * 65536.0f);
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
                const int ux = u >> 16;
                const int vy = v >> 16;
                const uint32_t wx  = (uint32_t)((u >> 12) & 0xFu);
                const uint32_t wy  = (uint32_t)((v >> 12) & 0xFu);
                const uint32_t iwx = 16u - wx;
                const uint32_t iwy = 16u - wy;
                const uint32_t *s0 = &spr[vy * sw + ux];
                const uint32_t *s1 = s0 + sw;
                const uint32_t c00 = s0[0], c10 = s0[1], c01 = s1[0], c11 = s1[1];
                if ((c00 | c10 | c01 | c11) != 0u) {
                    const uint32_t w00 = iwx * iwy;
                    const uint32_t w10 = wx  * iwy;
                    const uint32_t w01 = iwx * wy;
                    const uint32_t w11 = wx  * wy;
                    uint32_t a = (((c00 >> 24) & 0xFFu) * w00 + ((c10 >> 24) & 0xFFu) * w10 +
                                  ((c01 >> 24) & 0xFFu) * w01 + ((c11 >> 24) & 0xFFu) * w11 + 128u) >> 8;
                    if (op256 < 256u) a = (a * op256) >> 8;
                    if (a > 0u) {
                        uint32_t rb = (((c00 & 0x00FF00FFu) * w00 + (c10 & 0x00FF00FFu) * w10 +
                                        (c01 & 0x00FF00FFu) * w01 + (c11 & 0x00FF00FFu) * w11 + 0x00800080u) >> 8) & 0x00FF00FFu;
                        uint32_t gg = ((((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 +
                                        ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11 + 128u) >> 8);
                        dst_row[k] = blendOver(dst_row[k], (uint8_t)(rb & 0xFFu), (uint8_t)gg,
                                               (uint8_t)((rb >> 16) & 0xFFu), (uint8_t)(a > 255u ? 255u : a));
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

/* -------------------------------------------------------------------------- */
/* Blit ultrarrapido de cartucho (sombra LUT + bilineal empaquetado + fast 0°)*/
/* -------------------------------------------------------------------------- */
static void drawCartridgeRotated(const VgcV2Renderer *r, uint32_t *fb, uint32_t stride_px,
                                 int fb_w, int fb_h,
                                 const uint32_t *spr, float cx, float cy,
                                 float angle_rad, float scale, bool draw_shadow, int clip_max_y,
                                 float opacity, uint32_t shadow_rgb) {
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
        const uint8_t sr = colR(shadow_rgb), sg = colG(shadow_rgb), sb = colB(shadow_rgb);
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
                        if (sa != 0) dst_row[k] = blendOver(dst_row[k], sr, sg, sb, sa);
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
                              float x, float y, float w, float h, float thick, int digit,
                              bool dst_has_alpha, const ThemePalette *pal) {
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
    const uint32_t col_on  = pal->clock_seg_on;
    const uint32_t col_off = pal->clock_seg_off;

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
                                 float cx, float top_y, float S, int hour, int min, int sec,
                                 bool dst_has_alpha, const ThemePalette *pal) {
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

    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, x0, top_y, dw, dh, thick, h1, dst_has_alpha, pal);
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, x0 + dw + dgap, top_y, dw, dh, thick, h2, dst_has_alpha, pal);

    /* Dos puntos ':' estilo LCD */
    float colon_x = x0 + dw * 2.0f + dgap + cgap * 0.5f;
    float dot_sz = 4.2f * S;
    uint32_t colon_col = ((sec & 1) == 0) ? pal->clock_colon_on : pal->clock_colon_off;
    fillRoundedRectAA(fb, stride_px, fb_w, fb_h, colon_x - dot_sz * 0.5f, top_y + dh * 0.28f - dot_sz * 0.5f,
                      dot_sz, dot_sz, 0.8f * S, colon_col, colon_col, dst_has_alpha);
    fillRoundedRectAA(fb, stride_px, fb_w, fb_h, colon_x - dot_sz * 0.5f, top_y + dh * 0.72f - dot_sz * 0.5f,
                      dot_sz, dot_sz, 0.8f * S, colon_col, colon_col, dst_has_alpha);

    float mx0 = x0 + dw * 2.0f + dgap + cgap;
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, mx0, top_y, dw, dh, thick, m1, dst_has_alpha, pal);
    drawSevenSegDigit(fb, stride_px, fb_w, fb_h, mx0 + dw + dgap, top_y, dw, dh, thick, m2, dst_has_alpha, pal);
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

/* Etiquetas minimalistas en pildora (Update vX.Y.Z [↗ vA.B.C] + DLC ✓ + Tamano + INSERTADO) solo para el juego seleccionado */
static void drawSelectedGameMetaPills(uint32_t *fb, uint32_t stride_px, int fb_w, int fb_h,
                                      float cx, float top_y, float S, float pulse,
                                      const VgcV2GameEntry *g, bool is_inserted, bool dst_has_alpha,
                                      const ThemePalette *pal) {
    if (!g || !pal) return;

    const char *ver_tag = (g->update_version[0]) ? g->update_version
                        : ((g->version[0]) ? g->version : "v1.0.0");
    bool has_upd_alert = (g->has_available_update && g->latest_version[0] != '\0');
    char upd_label[48];
    snprintf(upd_label, sizeof(upd_label), "Update %.26s", ver_tag);

    float pill_h   = 31.0f * S;
    float pill_r   = pill_h * 0.5f;
    float pill_cy  = top_y + pill_h * 0.5f;
    float pill_gap = 12.0f * S;

    /* Dimensiones de la pildora izquierda (Update vX.Y.Z o ⚠ Update v2.1.0 ↗ v2.2.0) */
    float upd_tw      = measureTextScaled(&g_font_badge, upd_label, S, 0.0f);
    float warn_ico_w  = 16.0f * S;
    float warn_gap    = 7.0f * S;
    float arr_w       = 10.5f * S;
    float arr_gap     = 6.5f * S;
    float latest_tw   = 0.0f;
    float upd_w       = 0.0f;
    if (has_upd_alert) {
        latest_tw = measureTextScaled(&g_font_badge_b, g->latest_version, S, 0.2f);
        float inner_w = warn_ico_w + warn_gap + upd_tw + arr_gap + arr_w + arr_gap + latest_tw;
        upd_w = clampf(inner_w + 30.0f * S, 180.0f * S, 360.0f * S);
    } else {
        upd_w = clampf(upd_tw + 32.0f * S, 118.0f * S, 244.0f * S);
    }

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

    /* 1. Pildora izquierda: ambar/naranja suave si requiere actualizacion, o glass azul neon original si esta al dia */
    float text_base = pill_cy + 6.5f * S;
    if (has_upd_alert) {
        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          2.0f * S, 7.5f * S,
                          colR(pal->upd_warn_pill_shadow), colG(pal->upd_warn_pill_shadow), colB(pal->upd_warn_pill_shadow),
                          (float)colA(pal->upd_warn_pill_shadow), dst_has_alpha);
        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          0.0f, 5.5f * S,
                          colR(pal->upd_warn_pill_glow), colG(pal->upd_warn_pill_glow), colB(pal->upd_warn_pill_glow),
                          (float)colA(pal->upd_warn_pill_glow), dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          pal->upd_warn_pill_bg_top, pal->upd_warn_pill_bg_bot, dst_has_alpha);
        strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                            cur_x, top_y, upd_w, pill_h, pill_r,
                            1.5f * S, pal->upd_warn_pill_border, dst_has_alpha);

        float content_w = warn_ico_w + warn_gap + upd_tw + arr_gap + arr_w + arr_gap + latest_tw;
        float x = cur_x + (upd_w - content_w) * 0.5f;

        /* Icono vectorial de advertencia ⚠ (triangulo ambar con "!" blanco) */
        float tcx = x + warn_ico_w * 0.5f;
        float t_top = pill_cy - 6.8f * S;
        float t_bot = pill_cy + 6.4f * S;
        float t_hw  = 7.6f * S;
        fillTriangleAA(fb, stride_px, fb_w, fb_h,
                       tcx, t_top,
                       tcx - t_hw, t_bot,
                       tcx + t_hw, t_bot,
                       pal->upd_warn_pill_icon, dst_has_alpha);
        /* Suavizar esquinas del triangulo con bordes redondeados sutiles */
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, tcx, t_top + 0.6f * S, tcx - t_hw + 0.6f * S, t_bot - 0.5f * S,
                          0.85f * S, pal->upd_warn_pill_icon, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, tcx, t_top + 0.6f * S, tcx + t_hw - 0.6f * S, t_bot - 0.5f * S,
                          0.85f * S, pal->upd_warn_pill_icon, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, tcx - t_hw + 0.6f * S, t_bot - 0.5f * S, tcx + t_hw - 0.6f * S, t_bot - 0.5f * S,
                          0.85f * S, pal->upd_warn_pill_icon, dst_has_alpha);
        /* Signo de exclamacion blanco nitido */
        uint32_t white = RGBA8(255, 255, 255, 255);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, tcx, pill_cy - 2.6f * S, tcx, pill_cy + 1.4f * S,
                          0.95f * S, white, dst_has_alpha);
        fillCircleAA(fb, stride_px, fb_w, fb_h, tcx, pill_cy + 4.1f * S, 1.05f * S, white, dst_has_alpha);
        x += warn_ico_w + warn_gap;

        /* Texto version actual ("Update v2.1.0") */
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge,
                       x, text_base, upd_label, pal->upd_warn_pill_text, S, 0.0f, dst_has_alpha);
        x += upd_tw + arr_gap;

        /* Flecha vectorial diagonal "↗" */
        float ax0 = x + 1.0f * S;
        float ay0 = pill_cy + 4.4f * S;
        float ax1 = x + arr_w - 1.0f * S;
        float ay1 = pill_cy - 4.4f * S;
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, ax0, ay0, ax1, ay1, 1.05f * S, pal->upd_warn_pill_accent, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, ax1, ay1, ax1 - 4.8f * S, ay1, 1.05f * S, pal->upd_warn_pill_accent, dst_has_alpha);
        drawLineCapsuleAA(fb, stride_px, fb_w, fb_h, ax1, ay1, ax1, ay1 + 4.8f * S, 1.05f * S, pal->upd_warn_pill_accent, dst_has_alpha);
        x += arr_w + arr_gap;

        /* Version comercial disponible ("v2.2.0") en semi-bold */
        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge_b,
                       x, text_base, g->latest_version, pal->upd_warn_pill_accent, S, 0.2f, dst_has_alpha);
    } else {
        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          2.0f * S, 7.0f * S,
                          colR(pal->upd_pill_shadow), colG(pal->upd_pill_shadow), colB(pal->upd_pill_shadow),
                          (float)colA(pal->upd_pill_shadow), dst_has_alpha);
        drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          0.0f, 4.5f * S,
                          colR(pal->upd_pill_glow), colG(pal->upd_pill_glow), colB(pal->upd_pill_glow),
                          (float)colA(pal->upd_pill_glow), dst_has_alpha);
        fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                          cur_x, top_y, upd_w, pill_h, pill_r,
                          pal->upd_pill_bg_top, pal->upd_pill_bg_bot, dst_has_alpha);
        strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                            cur_x, top_y, upd_w, pill_h, pill_r,
                            1.45f * S, pal->upd_pill_border, dst_has_alpha);

        drawTextTruncCentered(fb, stride_px, fb_w, fb_h, &g_font_badge,
                              cur_x + upd_w * 0.5f, text_base,
                              upd_label, upd_w - 22.0f * S,
                              pal->upd_pill_text, S, dst_has_alpha);
    }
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

    /* 4. Segunda fila centrada directamente debajo de Update/DLC/Tamano: jugadores activos en Nextendo (estilo XCI Flow) */
    if (g->has_nextendo && g->nextendo_players >= 0) {
        char count_str[24];
        if (g->nextendo_players >= 1000) {
            snprintf(count_str, sizeof(count_str), "%d,%03d",
                     g->nextendo_players / 1000, g->nextendo_players % 1000);
        } else {
            snprintf(count_str, sizeof(count_str), "%d", g->nextendo_players);
        }
        char nx_label[64];
        if (g->nextendo_players == 1) {
            snprintf(nx_label, sizeof(nx_label), "1 jugador activo en Nextendo");
        } else {
            snprintf(nx_label, sizeof(nx_label), "%s jugadores activos en Nextendo", count_str);
        }

        const float nx_scale = 0.90f * S;
        const float nx_h     = 26.0f * S;
        const float nx_r     = nx_h * 0.5f;
        const float nx_y     = top_y + pill_h + 8.0f * S;
        const float nx_cy    = nx_y + nx_h * 0.5f;
        const float dot_r    = 4.1f * S;
        const float dot_gap  = 8.0f * S;

        const float nx_tw    = measureTextScaled(&g_font_badge, nx_label, nx_scale, 0.0f);
        const float inner_w  = dot_r * 2.0f + dot_gap + nx_tw;
        const float nx_w     = inner_w + 28.0f * S;
        const float nx_x     = cx - nx_w * 0.5f;
        const bool  active   = (g->nextendo_players > 0);

        if (active) {
            drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                              nx_x, nx_y, nx_w, nx_h, nx_r,
                              1.5f * S, 6.5f * S,
                              colR(pal->nx_pill_shadow), colG(pal->nx_pill_shadow), colB(pal->nx_pill_shadow),
                              (float)colA(pal->nx_pill_shadow), dst_has_alpha);
            drawPillOuterGlow(fb, stride_px, fb_w, fb_h,
                              nx_x, nx_y, nx_w, nx_h, nx_r,
                              0.0f, 5.0f * S,
                              colR(pal->nx_pill_glow), colG(pal->nx_pill_glow), colB(pal->nx_pill_glow),
                              (float)colA(pal->nx_pill_glow) * pulse, dst_has_alpha);
            fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                              nx_x, nx_y, nx_w, nx_h, nx_r,
                              pal->nx_pill_bg_top, pal->nx_pill_bg_bot, dst_has_alpha);
            strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                                nx_x, nx_y, nx_w, nx_h, nx_r,
                                1.45f * S, pal->nx_pill_border, dst_has_alpha);
        } else {
            fillRoundedRectAA(fb, stride_px, fb_w, fb_h,
                              nx_x, nx_y, nx_w, nx_h, nx_r,
                              pal->nx_idle_bg_top, pal->nx_idle_bg_bot, dst_has_alpha);
            strokeRoundedRectAA(fb, stride_px, fb_w, fb_h,
                                nx_x, nx_y, nx_w, nx_h, nx_r,
                                1.30f * S, pal->nx_idle_border, dst_has_alpha);
        }

        const float x0     = nx_x + (nx_w - inner_w) * 0.5f;
        const float dot_cx = x0 + dot_r;
        if (active) {
            fillCircleAA(fb, stride_px, fb_w, fb_h, dot_cx, nx_cy, dot_r + 2.5f * S,
                         pal->nx_pill_dot_glow, dst_has_alpha);
            fillCircleAA(fb, stride_px, fb_w, fb_h, dot_cx, nx_cy, dot_r,
                         pal->nx_pill_dot, dst_has_alpha);
        } else {
            fillCircleAA(fb, stride_px, fb_w, fb_h, dot_cx, nx_cy, dot_r,
                         pal->nx_idle_dot, dst_has_alpha);
        }

        drawTextBuffer(fb, stride_px, fb_w, fb_h, &g_font_badge,
                       x0 + dot_r * 2.0f + dot_gap, nx_cy + 5.6f * S,
                       nx_label, active ? pal->nx_pill_text : pal->nx_idle_text,
                       nx_scale, 0.0f, dst_has_alpha);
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

/* Tarjeta dual translucida de almacenamiento (microSD + USB) en esquina superior derecha */
static void drawStorageDualCard(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                float card_x, float card_y, float S,
                                const VgcV2StorageInfo *sd, const VgcV2StorageInfo *usb,
                                const ThemePalette *pal) {
    const float card_w = 296.0f * S;
    const float card_h = 88.0f * S;
    const float card_r = 14.0f * S;
    const float row_h  = card_h * 0.5f;

    /* 1. Sombra difusa + cuerpo glassmorphism con borde sutil */
    drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                      card_x, card_y, card_w, card_h, card_r,
                      2.5f * S, 9.0f * S,
                      colR(pal->storage_shadow), colG(pal->storage_shadow), colB(pal->storage_shadow),
                      (float)colA(pal->storage_shadow), true);
    fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                      card_x, card_y, card_w, card_h, card_r,
                      pal->storage_bg_top, pal->storage_bg_bot, true);
    strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                        card_x, card_y, card_w, card_h, card_r,
                        1.15f * S, pal->storage_border, true);

    /* Separador horizontal sutil entre fila microSD y fila USB */
    drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                      card_x + 12.0f * S, card_y + row_h,
                      card_x + card_w - 12.0f * S, card_y + row_h,
                      0.55f * S, pal->storage_divider, true);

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
        uint32_t sd_icon_col = sd_ok ? pal->storage_icon_on : pal->storage_icon_off;
        uint32_t sd_txt_col  = sd_ok ? pal->storage_text_on : pal->storage_text_off;

        drawMiniMicroSdIcon(buf, stride_px, buf_w, buf_h, icon_cx, ry + row_h * 0.5f, S, sd_icon_col);

        char sd_lbl[64];
        formatStorageLabel(sd_lbl, sizeof(sd_lbl), "microSD", sd);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                       content_x, ry + 19.5f * S, sd_lbl, sd_txt_col, txt_scale, 0.0f, true);

        float by = ry + 27.5f * S;
        fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                          content_x, by, bar_w, bar_h, bar_r,
                          pal->storage_track_on_top, pal->storage_track_on_bot, true);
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
        uint32_t usb_icon_col = usb_conn ? pal->storage_icon_on : pal->storage_icon_off;
        uint32_t usb_txt_col  = usb_conn ? pal->storage_text_on : pal->storage_text_off;

        drawMiniUsbIcon(buf, stride_px, buf_w, buf_h, icon_cx, ry + row_h * 0.5f, S, usb_icon_col);

        char usb_lbl[64];
        formatStorageLabel(usb_lbl, sizeof(usb_lbl), "USB", usb);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                       content_x, ry + 19.5f * S, usb_lbl, usb_txt_col, txt_scale, 0.0f, true);

        float by = ry + 27.5f * S;
        uint32_t track_top = usb_conn ? pal->storage_track_on_top : pal->storage_track_off;
        uint32_t track_bot = usb_conn ? pal->storage_track_on_bot : pal->storage_track_off;
        fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                          content_x, by, bar_w, bar_h, bar_r,
                          track_top, track_bot, true);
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
                                    bool usb_connected, const ThemePalette *pal) {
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
                      3.0f * S, 10.0f * S,
                      colR(pal->filter_shadow), colG(pal->filter_shadow), colB(pal->filter_shadow),
                      (float)colA(pal->filter_shadow), true);

    /* 2. Cuerpo glassmorphism de la pildora + borde sutil */
    fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                      pill_x, pill_y, pill_w, pill_h, pill_r,
                      pal->filter_bg_top, pal->filter_bg_bot, true);
    strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                        pill_x, pill_y, pill_w, pill_h, pill_r,
                        1.2f * S, pal->filter_border, true);

    /* 3. Separadores verticales sutiles entre pestanas inactivas */
    for (int d = 1; d <= 2; d++) {
        if (active_tab == d - 1 || active_tab == d) continue;
        float dx = pill_x + (float)d * tab_w;
        drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                          dx, pill_cy - 9.0f * S, dx, pill_cy + 9.0f * S,
                          0.65f * S, pal->filter_divider, true);
    }

    /* 4. Pildora interior activa azul cian/neon con resplandor suave */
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
                ? pal->filter_tab_disabled
                : pal->filter_tab_inactive;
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
        const uint32_t bg_t = pal->filter_lr_bg_top;
        const uint32_t bg_b = pal->filter_lr_bg_bot;
        const uint32_t brd  = pal->filter_lr_border;
        const uint32_t fg   = pal->filter_lr_fg;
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
                       x0, counter_base_y, cur_str, pal->counter_primary, cur_scale, 0.0f, true);
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_pill,
                       x0 + w_cur, counter_base_y, tot_str, pal->counter_secondary, tot_scale, 0.0f, true);
    }
}

/* Icono vectorial anti-aliased de Sol (☀) y Luna creciente (☾) con transicion animada */
static void drawSunMoonIconAA(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                              float cx, float cy, float S, float theme_blend,
                              const ThemePalette *pal) {
    float t = clampf(theme_blend, 0.0f, 1.0f);

    /* 1. Sol ☀ (visible en Tema Claro, se encoge y gira suavemente al pasar a Oscuro) */
    float sun_a = clampf(1.0f - t * 1.55f, 0.0f, 1.0f);
    if (sun_a > 0.01f) {
        float sc = (0.55f + 0.45f * sun_a) * S;
        float rot = t * 1.15f;
        uint32_t scol = scaleAlpha(pal->theme_pill_icon_sun, sun_a);
        fillCircleAA(buf, stride_px, buf_w, buf_h, cx, cy, 3.8f * sc, scol, true);
        for (int i = 0; i < 8; i++) {
            float ang = rot + (float)i * ((float)M_PI * 0.25f);
            float ca = cosf(ang), sa = sinf(ang);
            float r0 = 5.4f * sc;
            float r1 = 7.5f * sc;
            drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                              cx + ca * r0, cy + sa * r0,
                              cx + ca * r1, cy + sa * r1,
                              0.85f * sc, scol, true);
        }
    }

    /* 2. Luna creciente ☾ (emerge rotando suavemente al pasar a Tema Oscuro) */
    float moon_a = clampf((t - 0.35f) * 1.55f, 0.0f, 1.0f);
    if (moon_a > 0.01f) {
        float sc = (0.55f + 0.45f * moon_a) * S;
        float rot = (1.0f - moon_a) * -0.9f;
        float outer_r = 6.6f * sc;
        float cut_r   = 5.5f * sc;
        float off_x   = (3.3f * cosf(rot) - (-2.1f) * sinf(rot)) * sc;
        float off_y   = (3.3f * sinf(rot) + (-2.1f) * cosf(rot)) * sc;
        uint8_t mr = colR(pal->theme_pill_icon_moon);
        uint8_t mg = colG(pal->theme_pill_icon_moon);
        uint8_t mb = colB(pal->theme_pill_icon_moon);
        float   ma = (float)colA(pal->theme_pill_icon_moon) * moon_a;

        int ix0 = clampi((int)floorf(cx - outer_r - 2.0f), 0, buf_w - 1);
        int iy0 = clampi((int)floorf(cy - outer_r - 2.0f), 0, buf_h - 1);
        int ix1 = clampi((int)ceilf(cx + outer_r + 2.0f), 0, buf_w - 1);
        int iy1 = clampi((int)ceilf(cy + outer_r + 2.0f), 0, buf_h - 1);
        for (int py = iy0; py <= iy1; py++) {
            float y = (float)py + 0.5f;
            uint32_t *row = &buf[py * stride_px];
            for (int px = ix0; px <= ix1; px++) {
                float x = (float)px + 0.5f;
                float d_out = hypotf(x - cx, y - cy) - outer_r;
                float d_cut = -(hypotf(x - (cx + off_x), y - (cy + off_y)) - cut_r);
                float d = (d_out > d_cut) ? d_out : d_cut;
                if (d < 0.75f) {
                    float cov = clampf(0.5f - d, 0.0f, 1.0f);
                    uint8_t a = (uint8_t)(cov * ma + 0.5f);
                    if (a > 0) row[px] = blendOverRgba(row[px], mr, mg, mb, a);
                }
            }
        }
    }
}

/* Pequena pildora translucida indicadora debajo del titulo: "(-) Tema: Claro ☀" / "(-) Tema: Oscuro ☾" */
static void drawThemeIndicatorPill(uint32_t *buf, uint32_t stride_px, int buf_w, int buf_h,
                                   float px, float py, float S, float theme_blend,
                                   const ThemePalette *pal) {
    const float pw = 178.0f * S;
    const float ph = 29.0f * S;
    const float pr = ph * 0.5f;
    const float cy = py + ph * 0.5f;

    /* Sombra difusa + cuerpo glassmorphism translucido + borde sutil */
    drawPillOuterGlow(buf, stride_px, buf_w, buf_h,
                      px, py, pw, ph, pr,
                      2.0f * S, 7.0f * S,
                      colR(pal->theme_pill_shadow), colG(pal->theme_pill_shadow), colB(pal->theme_pill_shadow),
                      (float)colA(pal->theme_pill_shadow), true);
    fillRoundedRectAA(buf, stride_px, buf_w, buf_h,
                      px, py, pw, ph, pr,
                      pal->theme_pill_bg_top, pal->theme_pill_bg_bot, true);
    strokeRoundedRectAA(buf, stride_px, buf_w, buf_h,
                        px, py, pw, ph, pr,
                        1.15f * S, pal->theme_pill_border, true);

    /* Icono circular compacto (-) a la izquierda */
    float bx = px + 16.0f * S;
    float br = 8.0f * S;
    {
        /* Dibujo AA del aro circular sobre buffer RGBA */
        float half_t = 0.75f * S;
        int ix0 = clampi((int)floorf(bx - br - half_t - 1.5f), 0, buf_w - 1);
        int iy0 = clampi((int)floorf(cy - br - half_t - 1.5f), 0, buf_h - 1);
        int ix1 = clampi((int)ceilf(bx + br + half_t + 1.5f), 0, buf_w - 1);
        int iy1 = clampi((int)ceilf(cy + br + half_t + 1.5f), 0, buf_h - 1);
        uint8_t cr = colR(pal->theme_pill_badge_fg);
        uint8_t cg = colG(pal->theme_pill_badge_fg);
        uint8_t cb = colB(pal->theme_pill_badge_fg);
        float   ca = (float)colA(pal->theme_pill_badge_fg);
        for (int yy = iy0; yy <= iy1; yy++) {
            float dy = (float)yy + 0.5f - cy;
            uint32_t *row = &buf[yy * stride_px];
            for (int xx = ix0; xx <= ix1; xx++) {
                float dx = (float)xx + 0.5f - bx;
                float d = fabsf(hypotf(dx, dy) - br) - half_t;
                if (d < 0.75f) {
                    float cov = clampf(0.5f - d, 0.0f, 1.0f);
                    uint8_t a = (uint8_t)(cov * ca + 0.5f);
                    if (a > 0) row[xx] = blendOverRgba(row[xx], cr, cg, cb, a);
                }
            }
        }
        drawLineCapsuleAA(buf, stride_px, buf_w, buf_h,
                          bx - 3.6f * S, cy, bx + 3.6f * S, cy,
                          0.9f * S, pal->theme_pill_badge_fg, true);
    }

    /* Texto "Tema: Claro" <-> "Tema: Oscuro" con crossfade limpio */
    const float tscale = 0.80f * S;
    const float tx = px + 30.0f * S;
    const float tb = cy + 5.3f * S;
    const char *prefix = "Tema: ";
    float pref_w = measureTextScaled(&g_font_badge, prefix, tscale, 0.0f);
    drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge,
                   tx, tb, prefix, pal->theme_pill_text, tscale, 0.0f, true);

    float light_txt_a = clampf(1.0f - theme_blend * 2.0f, 0.0f, 1.0f);
    float dark_txt_a  = clampf((theme_blend - 0.5f) * 2.0f, 0.0f, 1.0f);
    if (light_txt_a > 0.01f) {
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                       tx + pref_w, tb, "Claro",
                       scaleAlpha(pal->theme_pill_text, light_txt_a), tscale, 0.0f, true);
    }
    if (dark_txt_a > 0.01f) {
        drawTextBuffer(buf, stride_px, buf_w, buf_h, &g_font_badge_b,
                       tx + pref_w, tb, "Oscuro",
                       scaleAlpha(pal->theme_pill_text, dark_txt_a), tscale, 0.0f, true);
    }

    /* Icono vectorial animado Sol ☀ / Luna ☾ en el extremo derecho de la pildora */
    drawSunMoonIconAA(buf, stride_px, buf_w, buf_h, px + pw - 19.0f * S, cy, S, theme_blend, pal);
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
    const float center_y   = 262.0f * S;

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
static void applyBackdropBlurAndDim(VgcV2Renderer *r, uint32_t *bb, float alpha,
                                    const ThemePalette *pal) {
    if (!r || !bb || alpha <= 0.005f || !pal) return;
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float a = clampf(alpha, 0.0f, 1.0f);
    const uint32_t dim_r = colR(pal->modal_backdrop_tint);
    const uint32_t dim_g = colG(pal->modal_backdrop_tint);
    const uint32_t dim_b = colB(pal->modal_backdrop_tint);
    const uint32_t dim_w = colA(pal->modal_backdrop_tint);
    const uint32_t src_w = 255u - dim_w;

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

        /* 3. Desenfoque separable 3-tap vertical (1-2-1) + atenuacion segun tema activo */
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
                sr = (sr * src_w + dim_r * dim_w) >> 8;
                sg = (sg * src_w + dim_g * dim_w) >> 8;
                sb = (sb * src_w + dim_b * dim_w) >> 8;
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
        uint8_t da = (uint8_t)(a * (float)dim_w + 0.5f);
        for (int i = 0; i < W * H; i++) {
            bb[i] = blendOver(bb[i], (uint8_t)dim_r, (uint8_t)dim_g, (uint8_t)dim_b, da);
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
                              const VgcV2Catalog *cat, const VgcV2UiState *ui,
                              const ThemePalette *pal) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->mount_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f || !pal) return;

    const float t = ui->mount_modal_time;
    const float slide_y = (1.0f - a) * 14.0f * S;
    const float cw = 368.0f * S;
    const float ch = 456.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + slide_y;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 24.0f * S;

    /* Sombra suave + halo perimetral glassmorphism */
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 10.0f * S, cw, ch, rad,
                      0.0f, 26.0f * S,
                      colR(pal->modal_shadow), colG(pal->modal_shadow), colB(pal->modal_shadow),
                      a * (float)colA(pal->modal_shadow), false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S,
                      colR(pal->modal_halo), colG(pal->modal_halo), colB(pal->modal_halo),
                      a * (float)colA(pal->modal_halo), false);

    /* Tarjeta modal translucida (glassmorphism) */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      scaleAlpha(pal->modal_bg_top, a),
                      scaleAlpha(pal->modal_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        scaleAlpha(pal->modal_border, a), false);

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
                      scaleAlpha(pal->modal_slot_top, a),
                      scaleAlpha(pal->modal_slot_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H,
                        slot_cx - slot_bw * 0.5f, slot_cy - slot_bh * 0.5f, slot_bw, slot_bh, 11.0f * S,
                        1.4f * S, scaleAlpha(pal->modal_slot_border, a), false);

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
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cx, cart_cy, -0.025f, 0.45f, false, H, a, pal->cart_shadow_rgb);
    } else {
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
                          scaleAlpha(pal->modal_title, a), 1.04f * S, false);
    const char *gtitle = (ui->mount_modal_title[0]) ? ui->mount_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 296.0f * S, gtitle, cw - 48.0f * S,
                          scaleAlpha(pal->modal_subtitle, a), 0.94f * S, false);

    /* --- Spinner circular azul neon --- */
    drawNeonSpinnerAA(bb, stride_px, W, H, cx, y0 + 340.0f * S, 17.0f * S, 4.0f * S, t * 4.8f, a);

    /* --- Barra de progreso delgada y fluida --- */
    float bar_w = 228.0f * S;
    float bar_h = 8.0f * S;
    float bar_x = cx - bar_w * 0.5f;
    float bar_y = y0 + 382.0f * S;
    fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f,
                      scaleAlpha(pal->modal_track_top, a),
                      scaleAlpha(pal->modal_track_bot, a), false);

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
                          scaleAlpha(pal->modal_muted, a), 0.86f * S, false);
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
                                        float prog, float S, float alpha,
                                        const ThemePalette *pal) {
    if (alpha <= 0.01f || !pal) return;
    prog = clampf(prog, 0.0f, 1.0f);
    float half_t = thickness * 0.5f;
    int ix0 = clampi((int)floorf(cx - radius - half_t - 3.0f), 0, W - 1);
    int ix1 = clampi((int)ceilf(cx + radius + half_t + 3.0f), 0, W - 1);
    int iy0 = clampi((int)floorf(cy - radius - half_t - 3.0f), 0, H - 1);
    int iy1 = clampi((int)ceilf(cy + radius + half_t + 3.0f), 0, H - 1);
    const float two_pi = (float)(2.0 * M_PI);
    const float start_ang = -(float)(M_PI * 0.5);
    const float fill_ang = prog * two_pi;
    const uint8_t tr = colR(pal->modal_ring_track), tg = colG(pal->modal_ring_track), tb = colB(pal->modal_ring_track);
    const float   ta_max = (float)colA(pal->modal_ring_track);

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
                    /* Pista segun tema */
                    uint8_t ta = (uint8_t)(cov * ta_max * alpha + 0.5f);
                    if (ta > 0) row[px] = blendOver(row[px], tr, tg, tb, ta);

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
                          scaleAlpha(pal->modal_ring_text, alpha), 0.78f * S, false);
}

static void drawMoveConfirmModal(VgcV2Renderer *r, uint32_t *bb, uint32_t stride_px,
                                 const VgcV2Catalog *cat, const VgcV2UiState *ui,
                                 const ThemePalette *pal) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->confirm_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f || !pal) return;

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
                      0.0f, 26.0f * S,
                      colR(pal->modal_shadow), colG(pal->modal_shadow), colB(pal->modal_shadow),
                      a * (float)colA(pal->modal_shadow), false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S,
                      colR(pal->modal_halo), colG(pal->modal_halo), colB(pal->modal_halo),
                      a * (float)colA(pal->modal_halo), false);

    /* Tarjeta modal translucida con bordes redondeados */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      scaleAlpha(pal->modal_bg_top, a),
                      scaleAlpha(pal->modal_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        scaleAlpha(pal->modal_border, a), false);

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
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cart_x, cart_y, cart_ang, 0.36f * S, true, H, a, pal->cart_shadow_rgb);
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
                      scaleAlpha(pal->modal_dir_bg_top, a),
                      scaleAlpha(pal->modal_dir_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f, 1.1f * S,
                        scaleAlpha(pal->modal_dir_border, a), false);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, dp_y + dp_h * 0.70f, dir_txt, dp_w - 14.0f * S,
                          scaleAlpha(pal->modal_dir_text, a), 0.86f * S, false);

    /* --- Textos centrados y limpios --- */
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_title,
                          cx, y0 + 204.0f * S, "\xC2\xBFMover juego?", cw - 44.0f * S,
                          scaleAlpha(pal->modal_title, a), 1.04f * S, false);

    const char *gtitle = (ui->confirm_modal_title[0]) ? ui->confirm_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 236.0f * S, gtitle, cw - 48.0f * S,
                          scaleAlpha(pal->modal_accent_title, a), 1.05f * S, false);

    const char *desc_txt = ui->confirm_sd_to_usb
        ? "Se mover\xC3\xA1 de la tarjeta microSD al USB."
        : "Se mover\xC3\xA1 del USB a la tarjeta microSD.";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 266.0f * S, desc_txt, cw - 48.0f * S,
                          scaleAlpha(pal->modal_subtitle, a), 0.90f * S, false);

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

    /* Boton derecho: [B] Cancelar (glassmorphism acorde al tema) */
    drawPillOuterGlow(bb, stride_px, W, H, bx_no, by + 3.0f * S, bw, bh, bh * 0.5f,
                      0.0f, 10.0f * S,
                      colR(pal->modal_btn_sec_shadow), colG(pal->modal_btn_sec_shadow), colB(pal->modal_btn_sec_shadow),
                      a * (float)colA(pal->modal_btn_sec_shadow), false);
    fillRoundedRectAA(bb, stride_px, W, H, bx_no, by, bw, bh, bh * 0.5f,
                      scaleAlpha(pal->modal_btn_sec_top, a),
                      scaleAlpha(pal->modal_btn_sec_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, bx_no, by, bw, bh, bh * 0.5f, 1.3f * S,
                        scaleAlpha(pal->modal_btn_sec_border, a), false);
    {
        uint32_t dcol = scaleAlpha(pal->modal_btn_sec_text, a);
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
                              const VgcV2Catalog *cat, const VgcV2UiState *ui,
                              const ThemePalette *pal) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->transfer_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f || !pal) return;

    const float t = ui->transfer_modal_time;
    const float slide_y = (1.0f - a) * 14.0f * S;
    const float cw = 376.0f * S;
    const float ch = 486.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + slide_y;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 24.0f * S;

    /* Sombra difusa + halo glassmorphism */
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 10.0f * S, cw, ch, rad,
                      0.0f, 26.0f * S,
                      colR(pal->modal_shadow), colG(pal->modal_shadow), colB(pal->modal_shadow),
                      a * (float)colA(pal->modal_shadow), false);
    drawPillOuterGlow(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      0.0f, 14.0f * S,
                      colR(pal->modal_halo), colG(pal->modal_halo), colB(pal->modal_halo),
                      a * (float)colA(pal->modal_halo), false);

    /* Ventana modal translucida con bordes redondeados */
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      scaleAlpha(pal->modal_bg_top, a),
                      scaleAlpha(pal->modal_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.6f * S,
                        scaleAlpha(pal->modal_border, a), false);

    /* --- Ilustracion superior dinamica --- */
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
        drawCartridgeRotated(r, bb, stride_px, W, H, cspr, cart_x, cart_y, cart_ang, 0.44f * S, true, H, a, pal->cart_shadow_rgb);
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
                          scaleAlpha(pal->modal_title, a), 1.06f * S, false);

    const char *gtitle = (ui->transfer_modal_title[0]) ? ui->transfer_modal_title : "Cartucho Nintendo Switch";
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                          cx, y0 + 284.0f * S, gtitle, cw - 44.0f * S,
                          scaleAlpha(pal->modal_subtitle, a), 0.96f * S, false);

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
                      scaleAlpha(pal->modal_dir_bg_top, a),
                      scaleAlpha(pal->modal_dir_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, dp_x, dp_y, dp_w, dp_h, dp_h * 0.5f, 1.1f * S,
                        scaleAlpha(pal->modal_dir_border, a), false);
    drawTextTruncCentered(bb, stride_px, W, H, &g_font_badge_b,
                          cx, dp_y + dp_h * 0.69f, dir_txt, dp_w - 14.0f * S,
                          scaleAlpha(pal->modal_dir_text, a), 0.88f * S, false);

    /* --- Fila de progreso: anillo con porcentaje real + barra horizontal delgada azul neon --- */
    float prog = clampf(ui->transfer_modal_progress, 0.0f, 1.0f);
    float row_y = y0 + 366.0f * S;
    float ring_cx = x0 + 62.0f * S;
    drawProgressRingWithPercent(bb, stride_px, W, H, ring_cx, row_y, 23.0f * S, 4.2f * S, prog, S, a, pal);

    float bar_x = x0 + 98.0f * S;
    float bar_w = cw - 134.0f * S;
    float bar_h = 10.0f * S;
    float bar_y = row_y - bar_h * 0.5f;
    fillRoundedRectAA(bb, stride_px, W, H, bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f,
                      scaleAlpha(pal->modal_track_top, a),
                      scaleAlpha(pal->modal_track_bot, a), false);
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
                          scaleAlpha(pal->modal_muted, a), 0.88f * S, false);

    /* --- Boton inferior "[B] Cancelar" --- */
    float bw = 166.0f * S;
    float bh = 40.0f * S;
    float bx = cx - bw * 0.5f;
    float by = y0 + ch - 56.0f * S;
    drawPillOuterGlow(bb, stride_px, W, H, bx, by + 3.0f * S, bw, bh, bh * 0.5f,
                      0.0f, 10.0f * S,
                      colR(pal->modal_btn_sec_shadow), colG(pal->modal_btn_sec_shadow), colB(pal->modal_btn_sec_shadow),
                      a * (float)colA(pal->modal_btn_sec_shadow), false);
    fillRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, bh * 0.5f,
                      scaleAlpha(pal->modal_btn_sec_top, a),
                      scaleAlpha(pal->modal_btn_sec_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, bx, by, bw, bh, bh * 0.5f, 1.3f * S,
                        scaleAlpha(pal->modal_btn_sec_border, a), false);

    uint32_t btn_col = ui->transfer_cancelling
        ? scaleAlpha(pal->modal_btn_sec_disabled, a)
        : scaleAlpha(pal->modal_btn_sec_text, a);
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
                           const VgcV2UiState *ui, const ThemePalette *pal) {
    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    const float a = clampf(ui->error_modal_alpha, 0.0f, 1.0f);
    if (a <= 0.005f || !pal) return;

    const float cw = 540.0f * S;
    const float ch = 264.0f * S;
    const float cx = (float)W * 0.5f;
    const float cy = (float)H * 0.5f + (1.0f - a) * 10.0f * S;
    const float x0 = cx - cw * 0.5f;
    const float y0 = cy - ch * 0.5f;
    const float rad = 22.0f * S;

    drawPillOuterGlow(bb, stride_px, W, H, x0, y0 + 8.0f * S, cw, ch, rad,
                      0.0f, 24.0f * S,
                      colR(pal->modal_shadow), colG(pal->modal_shadow), colB(pal->modal_shadow),
                      a * (float)colA(pal->modal_shadow), false);
    fillRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad,
                      scaleAlpha(pal->err_modal_bg_top, a),
                      scaleAlpha(pal->err_modal_bg_bot, a), false);
    strokeRoundedRectAA(bb, stride_px, W, H, x0, y0, cw, ch, rad, 1.8f * S,
                        scaleAlpha(pal->err_modal_border, a), false);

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
                          scaleAlpha(pal->err_modal_title, a), 0.90f * S, false);

    const char *msg = (ui->error_modal_msg[0]) ? ui->error_modal_msg
                    : "Error al montar el juego. Verifica el archivo o el almacenamiento.";
    /* Dividir limpiamente en 2 lineas si contiene ". " para lectura clara y equilibrada */
    const char *split = strstr(msg, ". ");
    uint32_t body_col = scaleAlpha(pal->err_modal_body, a);
    if (split) {
        char line1[160];
        size_t len1 = (size_t)(split - msg) + 1;
        if (len1 >= sizeof(line1)) len1 = sizeof(line1) - 1;
        memcpy(line1, msg, len1);
        line1[len1] = '\0';
        const char *line2 = split + 2;
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 146.0f * S, line1, cw - 52.0f * S,
                              body_col, 0.90f * S, false);
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 172.0f * S, line2, cw - 52.0f * S,
                              body_col, 0.90f * S, false);
    } else {
        drawTextTruncCentered(bb, stride_px, W, H, &g_font_ui,
                              cx, y0 + 156.0f * S, msg, cw - 52.0f * S,
                              body_col, 0.90f * S, false);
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
    if (!r || !r->bg_cache_light || !r->bg_cache_dark || !r->backbuf || !fb || !ui) return;

    const int W = r->fb_w;
    const int H = r->fb_h;
    const float S = r->scale;
    uint32_t *bb = r->backbuf;
    const uint32_t bb_stride = (uint32_t)W;

    const float theme_t = clampf(ui->theme_blend, 0.0f, 1.0f);
    ThemePalette pal;
    computeInterpolatedPalette(&pal, theme_t);

    bool modal_active = (ui->mount_modal_active && ui->mount_modal_alpha > 0.005f) ||
                        (ui->confirm_modal_active && ui->confirm_modal_alpha > 0.005f) ||
                        (ui->transfer_modal_active && ui->transfer_modal_alpha > 0.005f) ||
                        (ui->error_modal_active && ui->error_modal_alpha > 0.005f);
    bool  intro_active  = ui->intro_active;
    float ui_alpha      = intro_active ? clampf(ui->intro_ui_alpha, 0.0f, 1.0f) : 1.0f;
    float focus_alpha   = intro_active ? clampf(ui->intro_focus_alpha, 0.0f, 1.0f) : 1.0f;
    bool  theme_changed = (fabsf(r->last_bg_blend - theme_t) > 0.0005f);
    bool  full_redraw   = modal_active || (ui_alpha < 0.995f) || theme_changed;

    /* 1. Restaurar fondo (copia rapida en reposo o interpolacion 60 FPS durante transicion de tema) */
    if (theme_t <= 0.0005f) {
        if (full_redraw || r->modal_was_active) {
            memcpy(bb, r->bg_cache_light, (size_t)W * (size_t)H * sizeof(uint32_t));
            r->footer_cached_mode = -1;
        } else {
            memcpy(bb, r->bg_cache_light, (size_t)W * (size_t)r->dirty_h * sizeof(uint32_t));
        }
    } else if (theme_t >= 0.9995f) {
        if (full_redraw || r->modal_was_active) {
            memcpy(bb, r->bg_cache_dark, (size_t)W * (size_t)H * sizeof(uint32_t));
            r->footer_cached_mode = -1;
        } else {
            memcpy(bb, r->bg_cache_dark, (size_t)W * (size_t)r->dirty_h * sizeof(uint32_t));
        }
    } else {
        size_t copy_px = (size_t)W * (size_t)((full_redraw || r->modal_was_active) ? H : r->dirty_h);
        blendRgbaBuffers(bb, r->bg_cache_light, r->bg_cache_dark, copy_px, theme_t, true);
        if (full_redraw || r->modal_was_active) {
            r->footer_cached_mode = -1;
        }
    }
    r->last_bg_blend    = theme_t;
    r->modal_was_active = modal_active || (ui_alpha < 0.995f);

    /* 2. Flechas minimalistas pre-renderizadas en extremos izquierdo y derecho */
    float nudge_l = ui->arrow_flash_l * 4.0f * S;
    float nudge_r = ui->arrow_flash_r * 4.0f * S;
    if (theme_t <= 0.0005f) {
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_l_light, r->arrow_w, r->arrow_h,
                            84.0f * S - nudge_l, 156.0f * S, ui->arrow_flash_l);
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_r_light, r->arrow_w, r->arrow_h,
                            (float)W - 84.0f * S + nudge_r, 156.0f * S, ui->arrow_flash_r);
    } else if (theme_t >= 0.9995f) {
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_l_dark, r->arrow_w, r->arrow_h,
                            84.0f * S - nudge_l, 156.0f * S, ui->arrow_flash_l);
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_r_dark, r->arrow_w, r->arrow_h,
                            (float)W - 84.0f * S + nudge_r, 156.0f * S, ui->arrow_flash_r);
    } else if (r->arrow_blend_tmp && r->arrow_l_light && r->arrow_l_dark && r->arrow_r_light && r->arrow_r_dark) {
        size_t acnt = (size_t)r->arrow_w * (size_t)r->arrow_h;
        blendRgbaBuffers(r->arrow_blend_tmp, r->arrow_l_light, r->arrow_l_dark, acnt, theme_t, false);
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_blend_tmp, r->arrow_w, r->arrow_h,
                            84.0f * S - nudge_l, 156.0f * S, ui->arrow_flash_l);
        blendRgbaBuffers(r->arrow_blend_tmp, r->arrow_r_light, r->arrow_r_dark, acnt, theme_t, false);
        blitWiiNavArrowFast(bb, bb_stride, W, H, r->arrow_blend_tmp, r->arrow_w, r->arrow_h,
                            (float)W - 84.0f * S + nudge_r, 156.0f * S, ui->arrow_flash_r);
    }

    /* 2a. Pildora indicadora de tema debajo del titulo "XCI Loader NX" (esquina superior izquierda) */
    if (r->theme_pill_cache) {
        if (fabsf(r->theme_pill_cached_t - theme_t) > 0.002f) {
            memset(r->theme_pill_cache, 0, (size_t)r->theme_pill_w * (size_t)r->theme_pill_h * sizeof(uint32_t));
            drawThemeIndicatorPill(r->theme_pill_cache, (uint32_t)r->theme_pill_w,
                                   r->theme_pill_w, r->theme_pill_h,
                                   26.0f * S - (float)r->theme_pill_x0,
                                   62.0f * S - (float)r->theme_pill_y0,
                                   S, theme_t, &pal);
            computeTightAlphaBounds(r->theme_pill_cache, r->theme_pill_w, r->theme_pill_h,
                                    &r->theme_pill_used_x0, &r->theme_pill_used_y0,
                                    &r->theme_pill_used_x1, &r->theme_pill_used_y1);
            r->theme_pill_cached_t = theme_t;
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->theme_pill_cache, r->theme_pill_w, r->theme_pill_h,
                           r->theme_pill_x0, r->theme_pill_y0,
                           r->theme_pill_used_x0, r->theme_pill_used_y0,
                           r->theme_pill_used_x1, r->theme_pill_used_y1);
    }

    /* 2b. Pildora superior de filtro (L/R: Todos | microSD | USB) y contador de posicion */
    int count = (cat) ? clampi(ui->filtered_count, 0, cat->count) : 0;
    int clamped_sel = (count > 0) ? clampi(ui->selected_idx, 0, count - 1) : 0;
    if (r->topbar_cache) {
        if (r->topbar_cached_filter != (int)ui->filter_mode ||
            r->topbar_cached_sel != clamped_sel ||
            r->topbar_cached_count != count ||
            r->topbar_cached_usb_conn != ui->usb_connected ||
            fabsf(r->topbar_cached_theme - theme_t) > 0.002f) {
            memset(r->topbar_cache, 0, (size_t)r->topbar_w * (size_t)r->topbar_h * sizeof(uint32_t));
            float local_cx = (float)W * 0.5f - (float)r->topbar_x0;
            drawTopFilterAndCounter(r->topbar_cache, (uint32_t)r->topbar_w, r->topbar_w, r->topbar_h,
                                    local_cx,
                                    22.0f * S - (float)r->topbar_y0,
                                    95.0f * S - (float)r->topbar_y0,
                                    S, ui->filter_mode, clamped_sel, count, ui->usb_connected, &pal);
            computeTightAlphaBounds(r->topbar_cache, r->topbar_w, r->topbar_h,
                                    &r->topbar_used_x0, &r->topbar_used_y0,
                                    &r->topbar_used_x1, &r->topbar_used_y1);
            r->topbar_cached_filter   = (int)ui->filter_mode;
            r->topbar_cached_sel      = clamped_sel;
            r->topbar_cached_count    = count;
            r->topbar_cached_usb_conn = ui->usb_connected;
            r->topbar_cached_theme    = theme_t;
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
                     (r->storage_cached_usb_total != usb->total_bytes) ||
                     (fabsf(r->storage_cached_theme - theme_t) > 0.002f);
        if (dirty) {
            memset(r->storage_cache, 0, (size_t)r->storage_w * (size_t)r->storage_h * sizeof(uint32_t));
            float card_x = (float)W - 296.0f * S - 20.0f * S - (float)r->storage_x0;
            float card_y = 14.0f * S - (float)r->storage_y0;
            drawStorageDualCard(r->storage_cache, (uint32_t)r->storage_w, r->storage_w, r->storage_h,
                                card_x, card_y, S, sd, usb, &pal);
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
            r->storage_cached_theme     = theme_t;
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

        /* Seleccionar sprite de badge "↑ Update" segun el tema actual (Claro/Oscuro/interpolado) */
        const uint32_t *upd_badge_spr = NULL;
        if (theme_t <= 0.0005f) {
            upd_badge_spr = r->cart_upd_badge_light;
        } else if (theme_t >= 0.9995f) {
            upd_badge_spr = r->cart_upd_badge_dark;
        } else if (r->cart_upd_badge_blend && r->cart_upd_badge_light && r->cart_upd_badge_dark) {
            blendRgbaBuffers(r->cart_upd_badge_blend, r->cart_upd_badge_light, r->cart_upd_badge_dark,
                             (size_t)r->cart_upd_w * (size_t)r->cart_upd_h, theme_t, false);
            upd_badge_spr = r->cart_upd_badge_blend;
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
            float ang_eff = ang + tilt_off;
            float sc_eff  = sc * sc_mul;
            drawCartridgeRotated(r, bb, bb_stride, W, H, cat->games[vis[i].idx].cart_sprite,
                                 cx + slide_x, cy + slide_y, ang_eff, sc_eff,
                                 true, H, card_opacity, pal.cart_shadow_rgb);

            /* Badge ambar discreto "↑ Update" en esquina superior derecha de cartuchos NO seleccionados */
            bool side_has_upd_badge = false;
            if (upd_badge_spr && cat->games[vis[i].idx].has_available_update) {
                float badge_op = card_opacity * smoothstepf(0.45f, 0.72f, vis[i].abs_rel);
                if (badge_op > 0.01f) {
                    side_has_upd_badge = true;
                    const float local_bx =  46.0f;
                    const float local_by = -132.0f;
                    float ca = cosf(ang_eff);
                    float sa = sinf(ang_eff);
                    float bx = (cx + slide_x) + (local_bx * ca - local_by * sa) * sc_eff;
                    float by = (cy + slide_y) + (local_bx * sa + local_by * ca) * sc_eff;
                    drawRgbaSpriteRotated(bb, bb_stride, W, H, upd_badge_spr,
                                          r->cart_upd_w, r->cart_upd_h,
                                          bx, by, ang_eff, sc_eff, badge_op);
                }
            }

            /* Mini-pildora verde Nextendo ("● N") en esquina superior derecha del cartucho si hay jugadores activos */
            if (cat->games[vis[i].idx].has_nextendo && cat->games[vis[i].idx].nextendo_players > 0) {
                int bw = 0, bh = 0;
                float bpw = 0.0f;
                const uint32_t *nx_spr = getOrBuildCartNextendoBadge(r, cat->games[vis[i].idx].nextendo_players,
                                                                     &bw, &bh, &bpw);
                if (nx_spr && bw > 0 && bh > 0) {
                    const float local_bx = 82.0f - bpw * 0.5f;
                    const float local_by = side_has_upd_badge ? -100.0f : -114.0f;
                    float ca = cosf(ang_eff);
                    float sa = sinf(ang_eff);
                    float bx = (cx + slide_x) + (local_bx * ca - local_by * sa) * sc_eff;
                    float by = (cy + slide_y) + (local_bx * sa + local_by * ca) * sc_eff;
                    drawRgbaSpriteRotated(bb, bb_stride, W, H, nx_spr, bw, bh,
                                          bx, by, ang_eff, sc_eff, card_opacity);
                }
            }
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
                const VgcV2GameEntry *cg = &cat->games[vis[center_vis_idx].idx];
                float c_ang = ang + tilt_off;
                float c_sc  = sc * sc_mul;
                float c_x   = cx + slide_x;
                float c_y   = cy + descend_px + slide_y;
                drawCartridgeRotated(r, bb, bb_stride, W, H, cg->cart_sprite,
                                     c_x, c_y, c_ang, c_sc,
                                     false, cart_clip, card_opacity, pal.cart_shadow_rgb);

                /* Mini-pildora verde Nextendo ("● N") en esquina superior derecha del cartucho central */
                if (cg->has_nextendo && cg->nextendo_players > 0) {
                    int bw = 0, bh = 0;
                    float bpw = 0.0f;
                    const uint32_t *nx_spr = getOrBuildCartNextendoBadge(r, cg->nextendo_players, &bw, &bh, &bpw);
                    if (nx_spr && bw > 0 && bh > 0) {
                        const float local_bx = 82.0f - bpw * 0.5f;
                        const float local_by = -114.0f;
                        float ca = cosf(c_ang);
                        float sa = sinf(c_ang);
                        float bx = c_x + (local_bx * ca - local_by * sa) * c_sc;
                        float by = c_y + (local_bx * sa + local_by * ca) * c_sc;
                        drawRgbaSpriteRotated(bb, bb_stride, W, H, nx_spr, bw, bh,
                                              bx, by, c_ang, c_sc, card_opacity);
                    }
                }
            }
        }

        /* Bisel frontal translucido de la ranura (cubre suavemente la mitad inferior del cartucho) */
        if (dock_open > 0.01f) {
            const uint32_t *df = NULL;
            if (theme_t <= 0.0005f) {
                df = r->dock_front_light;
            } else if (theme_t >= 0.9995f) {
                df = r->dock_front_dark;
            } else if (r->dock_front_blend && r->dock_front_light && r->dock_front_dark) {
                blendRgbaBuffers(r->dock_front_blend, r->dock_front_light, r->dock_front_dark,
                                 (size_t)r->dock_w * (size_t)r->dock_h, theme_t, false);
                df = r->dock_front_blend;
            }
            if (df) {
                blitRgbaSpriteAlpha(bb, bb_stride, W, H, df, r->dock_w, r->dock_h,
                                    r->dock_x0, r->dock_y0, dock_open);
            }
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

        /* 4. Titulo + etiquetas Update/DLC/INSERTADO cacheadas (se redibujan al cambiar seleccion o tema) */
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
                              (r->meta_cached_has_upd != g->has_available_update) ||
                              (r->meta_cached_inserted != show_ins) ||
                              (r->meta_cached_has_nx != g->has_nextendo) ||
                              (r->meta_cached_nx_players != g->nextendo_players) ||
                              (r->meta_cached_size != g_sz) ||
                              (fabsf(r->meta_cached_theme - theme_t) > 0.002f) ||
                              (strcmp(r->meta_cached_title, g->title_name) != 0) ||
                              (strcmp(r->meta_cached_ver, ver_tag) != 0) ||
                              (strcmp(r->meta_cached_latest_ver, g->latest_version) != 0);
            if (meta_dirty) {
                memset(r->meta_cache, 0, (size_t)r->meta_w * (size_t)r->meta_h * sizeof(uint32_t));
                float local_cx = (float)W * 0.5f - (float)r->meta_x0;
                drawTextTruncCentered(r->meta_cache, (uint32_t)r->meta_w, r->meta_w, r->meta_h, &g_font_title,
                                      local_cx, 442.0f * S - (float)r->meta_y0,
                                      g->title_name, 740.0f * S,
                                      pal.game_title, S, true);
                drawSelectedGameMetaPills(r->meta_cache, (uint32_t)r->meta_w, r->meta_w, r->meta_h,
                                          local_cx, 456.0f * S - (float)r->meta_y0,
                                          S, 0.98f, g, show_ins, true, &pal);
                computeTightAlphaBounds(r->meta_cache, r->meta_w, r->meta_h,
                                        &r->meta_used_x0, &r->meta_used_y0,
                                        &r->meta_used_x1, &r->meta_used_y1);
                r->meta_cached_sel        = real_sel;
                r->meta_cached_count      = count;
                r->meta_cached_has_dlc    = g->has_dlc;
                r->meta_cached_has_upd    = g->has_available_update;
                r->meta_cached_inserted   = show_ins;
                r->meta_cached_has_nx     = g->has_nextendo;
                r->meta_cached_nx_players = g->nextendo_players;
                r->meta_cached_size       = g_sz;
                r->meta_cached_theme      = theme_t;
                snprintf(r->meta_cached_title, sizeof(r->meta_cached_title), "%s", g->title_name);
                snprintf(r->meta_cached_ver, sizeof(r->meta_cached_ver), "%s", ver_tag);
                snprintf(r->meta_cached_latest_ver, sizeof(r->meta_cached_latest_ver), "%s", g->latest_version);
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
                              pal.empty_title, S, false);
        drawTextTruncCentered(bb, bb_stride, W, H, &g_font_ui,
                              (float)W * 0.5f, 326.0f * S,
                              empty_sub,
                              920.0f * S, pal.empty_subtitle, S, false);
    }

    /* 5. Reloj digital de 7 segmentos cacheado (se redibuja al cambiar segundo/minuto o tema) */
    if (r->clock_cache) {
        int colon_state = ui->clock_sec & 1;
        if (r->clock_cached_h != ui->clock_hour ||
            r->clock_cached_m != ui->clock_min ||
            r->clock_cached_colon != colon_state ||
            fabsf(r->clock_cached_theme - theme_t) > 0.002f) {
            memset(r->clock_cache, 0, (size_t)r->clock_w * (size_t)r->clock_h * sizeof(uint32_t));
            drawDigitalClock7Seg(r->clock_cache, (uint32_t)r->clock_w, r->clock_w, r->clock_h,
                                 (float)W * 0.5f - (float)r->clock_x0,
                                 532.0f * S - (float)r->clock_y0, S,
                                 ui->clock_hour, ui->clock_min, ui->clock_sec, true, &pal);
            r->clock_cached_h     = ui->clock_hour;
            r->clock_cached_m     = ui->clock_min;
            r->clock_cached_colon = colon_state;
            r->clock_cached_theme = theme_t;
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
        if (r->overlay_cached_err != is_err ||
            fabsf(r->overlay_cached_theme - theme_t) > 0.002f ||
            strcmp(r->overlay_cached_msg, msg) != 0) {
            memset(r->overlay_cache, 0, (size_t)r->overlay_w * (size_t)r->overlay_h * sizeof(uint32_t));
            float tw = measureTextScaled(&g_font_ui, msg, S, 0.0f);
            float pw = clampf(tw + 44.0f * S, 240.0f * S, 820.0f * S);
            float ph = 38.0f * S;
            float px = ((float)r->overlay_w - pw) * 0.5f;
            float py = 26.0f * S - (float)r->overlay_y0;
            uint32_t bg_top = is_err ? pal.toast_err_bg_top : pal.toast_bg_top;
            uint32_t bg_bot = is_err ? pal.toast_err_bg_bot : pal.toast_bg_bot;
            uint32_t brd    = is_err ? pal.toast_err_border : pal.toast_border;
            uint32_t fg     = is_err ? pal.toast_err_text   : pal.toast_text;
            fillRoundedRectAA(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h,
                              px, py, pw, ph, ph * 0.5f, bg_top, bg_bot, true);
            strokeRoundedRectAA(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h,
                                px, py, pw, ph, ph * 0.5f, 1.5f * S, brd, true);
            drawTextTruncCentered(r->overlay_cache, (uint32_t)r->overlay_w, r->overlay_w, r->overlay_h, &g_font_ui,
                                  (float)r->overlay_w * 0.5f, py + ph * 0.67f, msg, pw - 28.0f * S, fg, S, true);
            r->overlay_cached_err   = is_err;
            r->overlay_cached_theme = theme_t;
            snprintf(r->overlay_cached_msg, sizeof(r->overlay_cached_msg), "%s", msg);
        }
        blitRgbaSpriteRect(bb, bb_stride, W, H, r->overlay_cache, r->overlay_w, r->overlay_h,
                           r->overlay_x0, r->overlay_y0, 0, 0, r->overlay_w - 1, r->overlay_h - 1);
    }

    /* 6b. Boton dinamico (A) Lanzar <-> (A) Expulsar en la pildora inferior */
    {
        int want_mode = ui->footer_show_eject ? 1 : 0;
        if (r->footer_cached_mode != want_mode) {
            const uint32_t *fspr0 = want_mode ? r->footer_eject_light : r->footer_launch_light;
            const uint32_t *fspr1 = want_mode ? r->footer_eject_dark  : r->footer_launch_dark;
            if (fspr0 && fspr1) {
                if (theme_t <= 0.0005f) {
                    for (int y = 0; y < r->footer_h; y++) {
                        memcpy(&bb[(r->footer_y0 + y) * bb_stride + r->footer_x0],
                               &fspr0[y * r->footer_w],
                               (size_t)r->footer_w * sizeof(uint32_t));
                    }
                } else if (theme_t >= 0.9995f) {
                    for (int y = 0; y < r->footer_h; y++) {
                        memcpy(&bb[(r->footer_y0 + y) * bb_stride + r->footer_x0],
                               &fspr1[y * r->footer_w],
                               (size_t)r->footer_w * sizeof(uint32_t));
                    }
                } else {
                    for (int y = 0; y < r->footer_h; y++) {
                        blendRgbaBuffers(&bb[(r->footer_y0 + y) * bb_stride + r->footer_x0],
                                         &fspr0[y * r->footer_w],
                                         &fspr1[y * r->footer_w],
                                         (size_t)r->footer_w, theme_t, true);
                    }
                }
                r->footer_cached_mode = want_mode;
            }
        }
    }

    /* 6c. Ventana flotante ilustrativa de confirmacion, transferencia, montaje o alerta modal (glassmorphism) */
    if (ui->confirm_modal_active && ui->confirm_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->confirm_modal_alpha, &pal);
        drawMoveConfirmModal(r, bb, bb_stride, cat, ui, &pal);
    } else if (ui->transfer_modal_active && ui->transfer_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->transfer_modal_alpha, &pal);
        drawTransferModal(r, bb, bb_stride, cat, ui, &pal);
    } else if (ui->mount_modal_active && ui->mount_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->mount_modal_alpha, &pal);
        drawMountingModal(r, bb, bb_stride, cat, ui, &pal);
    } else if (ui->error_modal_active && ui->error_modal_alpha > 0.005f) {
        applyBackdropBlurAndDim(r, bb, ui->error_modal_alpha, &pal);
        drawErrorModal(r, bb, bb_stride, ui, &pal);
    }

    /* 6d. Fade-in global suave de la interfaz base acorde al tema activo (sin parpadeo claro/oscuro) */
    if (ui_alpha < 0.995f) {
        uint32_t a256  = (uint32_t)(ui_alpha * 256.0f + 0.5f);
        if (a256 > 256u) a256 = 256u;
        uint32_t ia256 = 256u - a256;
        const uint32_t base_rb = pal.fade_base_col & 0x00FF00FFu;
        const uint32_t base_g  = (pal.fade_base_col >> 8) & 0xFFu;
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

    /* Pildora indicadora de tema en esquina superior izquierda debajo de "XCI Loader NX" */
    if (fx >= 22.0f * S && fx <= 208.0f * S && fy >= 58.0f * S && fy <= 96.0f * S) {
        return VGC_V2_HIT_BTN_THEME;
    }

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
    float pill_w = 588.0f * S;
    float pill_x = (W - pill_w) * 0.5f;
    float pill_y = 620.0f * S;
    float pill_h = 68.0f * S;
    if (fy >= pill_y && fy <= pill_y + pill_h && fx >= pill_x && fx <= pill_x + pill_w) {
        float rel_x = (fx - pill_x) / S;
        if (rel_x < 186.0f) return VGC_V2_HIT_BTN_LAUNCH;
        if (rel_x < 316.0f) return VGC_V2_HIT_BTN_BACK;
        if (rel_x < 462.0f) return VGC_V2_HIT_BTN_MOVE;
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
