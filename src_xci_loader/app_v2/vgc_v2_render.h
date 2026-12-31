/*
 * vgc_v2_render.h — Motor grafico 60 FPS estilo Wii / Switch GameCards para StratosNX XCI Loader v2.
 * Disenado para escalado limpio 16:9 (1280x720 / 1920x1080) en framebuffer RGBA8888.
 */
#ifndef VGC_V2_RENDER_H
#define VGC_V2_RENDER_H

#include <stdint.h>
#include <stdbool.h>
#include "vgc_v2_data.h"
#include "vgc_v2_jingles.h"

#define VGC_V2_DESIGN_W    1280
#define VGC_V2_DESIGN_H    720

/* Dimensiones del sprite pre-renderizado de cada cartucho fisico Nintendo Switch */
#define VGC_V2_CART_PAD    8
#define VGC_V2_CART_BODY_W 180
#define VGC_V2_CART_BODY_H 276
#define VGC_V2_CART_SPR_W  (VGC_V2_CART_BODY_W + VGC_V2_CART_PAD * 2) /* 196 */
#define VGC_V2_CART_SPR_H  (VGC_V2_CART_BODY_H + VGC_V2_CART_PAD * 2) /* 292 */

/* Paleta centralizada de colores RGBA8888 para alternar e interpolar entre Tema Claro y Oscuro */
typedef struct {
    /* Fondo superior y estante curvo inferior */
    uint32_t bg_top_start;
    uint32_t bg_top_end;
    uint32_t tray_top;
    uint32_t tray_bot;
    uint32_t curve_shadow_tint;
    uint32_t curve_sheen_tint;
    uint32_t curve_highlight;
    uint32_t curve_line;
    uint32_t curve_glow;
    uint32_t fade_base_col;

    /* Marca superior izquierda ("XCI Loader NX") */
    uint32_t brand_main;
    uint32_t brand_accent;

    /* Pildora indicadora de tema debajo del titulo */
    uint32_t theme_pill_shadow;
    uint32_t theme_pill_bg_top;
    uint32_t theme_pill_bg_bot;
    uint32_t theme_pill_border;
    uint32_t theme_pill_text;
    uint32_t theme_pill_badge_fg;
    uint32_t theme_pill_icon_sun;
    uint32_t theme_pill_icon_moon;

    /* Barra inferior de acciones (footer dock) */
    uint32_t footer_shadow;
    uint32_t footer_bg_top;
    uint32_t footer_bg_bot;
    uint32_t footer_border;
    uint32_t footer_divider;
    uint32_t footer_btn_bg;
    uint32_t footer_icon;
    uint32_t footer_text;
    uint32_t footer_muted;
    uint32_t shelf_hint;

    /* Flechas de navegacion minimalistas */
    uint32_t arrow_shadow;
    uint32_t arrow_fill_top;
    uint32_t arrow_fill_bot;
    uint32_t arrow_border;
    uint32_t arrow_chevron;

    /* Ranura/dock retroiluminada */
    uint32_t dock_shadow;
    uint32_t dock_glow;
    uint32_t dock_body_top;
    uint32_t dock_body_bot;
    uint32_t dock_lip_top;
    uint32_t dock_lip_bot;
    uint32_t dock_lip_line;
    uint32_t dock_border;

    /* Sombra proyectada de cartuchos laterales */
    uint32_t cart_shadow_rgb;

    /* Reloj digital 7 segmentos */
    uint32_t clock_seg_on;
    uint32_t clock_seg_off;
    uint32_t clock_colon_on;
    uint32_t clock_colon_off;

    /* Barra superior de filtros [L] Todos | microSD | USB [R] y contador */
    uint32_t filter_shadow;
    uint32_t filter_bg_top;
    uint32_t filter_bg_bot;
    uint32_t filter_border;
    uint32_t filter_divider;
    uint32_t filter_tab_inactive;
    uint32_t filter_tab_disabled;
    uint32_t filter_lr_bg_top;
    uint32_t filter_lr_bg_bot;
    uint32_t filter_lr_border;
    uint32_t filter_lr_fg;
    uint32_t counter_primary;
    uint32_t counter_secondary;

    /* Tarjeta dual de almacenamiento microSD / USB */
    uint32_t storage_shadow;
    uint32_t storage_bg_top;
    uint32_t storage_bg_bot;
    uint32_t storage_border;
    uint32_t storage_divider;
    uint32_t storage_icon_on;
    uint32_t storage_icon_off;
    uint32_t storage_text_on;
    uint32_t storage_text_off;
    uint32_t storage_track_on_top;
    uint32_t storage_track_on_bot;
    uint32_t storage_track_off;

    /* Titulo del juego, pildora Update y estado vacio */
    uint32_t game_title;
    uint32_t empty_title;
    uint32_t empty_subtitle;
    uint32_t upd_pill_shadow;
    uint32_t upd_pill_glow;
    uint32_t upd_pill_bg_top;
    uint32_t upd_pill_bg_bot;
    uint32_t upd_pill_border;
    uint32_t upd_pill_text;

    /* Pildora de actualizacion disponible (tono ambar/naranja suave) */
    uint32_t upd_warn_pill_shadow;
    uint32_t upd_warn_pill_glow;
    uint32_t upd_warn_pill_bg_top;
    uint32_t upd_warn_pill_bg_bot;
    uint32_t upd_warn_pill_border;
    uint32_t upd_warn_pill_icon;
    uint32_t upd_warn_pill_text;
    uint32_t upd_warn_pill_accent;

    /* Pildora Nextendo (jugadores activos en linea / 0 jugadores) */
    uint32_t nx_pill_shadow;
    uint32_t nx_pill_glow;
    uint32_t nx_pill_bg_top;
    uint32_t nx_pill_bg_bot;
    uint32_t nx_pill_border;
    uint32_t nx_pill_dot;
    uint32_t nx_pill_dot_glow;
    uint32_t nx_pill_text;
    uint32_t nx_idle_bg_top;
    uint32_t nx_idle_bg_bot;
    uint32_t nx_idle_border;
    uint32_t nx_idle_dot;
    uint32_t nx_idle_text;

    /* Banner toast flotante superior */
    uint32_t toast_bg_top;
    uint32_t toast_bg_bot;
    uint32_t toast_border;
    uint32_t toast_text;
    uint32_t toast_err_bg_top;
    uint32_t toast_err_bg_bot;
    uint32_t toast_err_border;
    uint32_t toast_err_text;

    /* Modales flotantes (glassmorphism) */
    uint32_t modal_backdrop_tint;
    uint32_t modal_shadow;
    uint32_t modal_halo;
    uint32_t modal_bg_top;
    uint32_t modal_bg_bot;
    uint32_t modal_border;
    uint32_t modal_title;
    uint32_t modal_subtitle;
    uint32_t modal_accent_title;
    uint32_t modal_muted;
    uint32_t modal_slot_top;
    uint32_t modal_slot_bot;
    uint32_t modal_slot_border;
    uint32_t modal_track_top;
    uint32_t modal_track_bot;
    uint32_t modal_ring_track;
    uint32_t modal_ring_text;
    uint32_t modal_dir_bg_top;
    uint32_t modal_dir_bg_bot;
    uint32_t modal_dir_border;
    uint32_t modal_dir_text;
    uint32_t modal_btn_sec_shadow;
    uint32_t modal_btn_sec_top;
    uint32_t modal_btn_sec_bot;
    uint32_t modal_btn_sec_border;
    uint32_t modal_btn_sec_text;
    uint32_t modal_btn_sec_disabled;

    /* Modal de alerta de error */
    uint32_t err_modal_bg_top;
    uint32_t err_modal_bg_bot;
    uint32_t err_modal_border;
    uint32_t err_modal_title;
    uint32_t err_modal_body;
} ThemePalette;

typedef struct {
    int       fb_w;
    int       fb_h;
    float     scale;          /* fb_h / 720.0f (1.0 en 720p, 1.5 en 1080p) */
    int       dirty_h;        /* Filas dinamicas a restaurar desde bg_cache (0..dirty_h) */
    uint32_t *bg_cache_light; /* Fondo estatico pre-renderizado Tema Claro (fb_w * fb_h RGBA8888) */
    uint32_t *bg_cache_dark;  /* Fondo estatico pre-renderizado Tema Oscuro (fb_w * fb_h RGBA8888) */
    uint32_t *backbuf;        /* Backbuffer en RAM cacheable CPU (elimina lecturas WC del framebuffer) */
    float     last_bg_blend;  /* Ultimo factor de mezcla de tema aplicado al backbuffer (-1 = sin inicializar) */

    /* Sprites pre-renderizados estaticos para 60 FPS sostenidos (Claro y Oscuro) */
    uint32_t *arrow_l_light;
    uint32_t *arrow_r_light;
    uint32_t *arrow_l_dark;
    uint32_t *arrow_r_dark;
    uint32_t *arrow_blend_tmp;
    int       arrow_w;
    int       arrow_h;

    uint32_t *glow_spr;       /* Halo cian/neon del cartucho central pre-calculado */
    int       glow_w;
    int       glow_h;
    int       glow_x0;
    int       glow_y0;
    int       glow_skip_x0;   /* Rectangulo interior vacio (cubierto por el cartucho central) */
    int       glow_skip_x1;
    int       glow_skip_y0;
    int       glow_skip_y1;

    uint8_t  *shadow_mask;    /* Mascara alfa compartida de sombra suave para cartuchos laterales */
    int       shadow_w;
    int       shadow_h;

    /* Sprite pre-renderizado del badge ambar "↑ Update" para cartuchos no seleccionados con parche pendiente */
    uint32_t *cart_upd_badge_light;
    uint32_t *cart_upd_badge_dark;
    uint32_t *cart_upd_badge_blend;
    int       cart_upd_w;
    int       cart_upd_h;

    /* Sprite pre-renderizado del badge cian "● INSERTADO" para cartuchos laterales montados */
    uint32_t *cart_ins_badge;
    int       cart_ins_w;
    int       cart_ins_h;

    /* Cache de mini-pildoras duales OpenPak/Pando ("● OP X · ● PN Y") en esquina superior derecha de cartuchos */
    struct {
        int       openpak;
        int       pando;
        int       w;
        int       h;
        float     pill_w;
        uint32_t *spr;
    } cart_nx_badges[24];
    int       cart_nx_badge_count;
    int       cart_nx_badge_next;

    /* Cache dinamico del titulo + pildoras Update/DLC/Tamano/Nextendo (solo se redibuja al cambiar seleccion, conteo o tema) */
    uint32_t *meta_cache;
    int       meta_w;
    int       meta_h;
    int       meta_x0;
    int       meta_y0;
    int       meta_used_x0;
    int       meta_used_x1;
    int       meta_used_y0;
    int       meta_used_y1;
    int       meta_cached_sel;
    int       meta_cached_count;
    bool      meta_cached_has_dlc;
    bool      meta_cached_has_upd;
    bool      meta_cached_inserted;
    bool      meta_cached_has_nx;
    int       meta_cached_nx_players;
    int       meta_cached_op_players;
    int       meta_cached_pn_players;
    uint64_t  meta_cached_size;
    float     meta_cached_theme;
    char      meta_cached_title[256];
    char      meta_cached_ver[32];
    char      meta_cached_latest_ver[32];

    /* Rectangulo tactil calculado del chip (i) de detalles en coordenadas de framebuffer */
    float     info_btn_x0;
    float     info_btn_y0;
    float     info_btn_x1;
    float     info_btn_y1;
    bool      info_btn_valid;

    /* Cache dinamico del Action Dock inferior: (A) Lanzar/Expulsar | (Y) Mover | (X) Actualizar | (+) Salir */
    uint32_t *footer_cache;
    int       footer_x0;
    int       footer_y0;
    int       footer_w;
    int       footer_h;
    int       footer_used_x0;
    int       footer_used_x1;
    int       footer_used_y0;
    int       footer_used_y1;
    int       footer_cached_mode;    /* -1=dirty, 0=Lanzar, 1=Expulsar */
    bool      footer_cached_has_game;
    bool      footer_cached_usb;
    float     footer_cached_theme;

    /* Sprites pre-renderizados de la ranura/dock retroiluminada (fondo detras + bisel frontal Claro/Oscuro) */
    uint32_t *dock_back_spr;
    uint32_t *dock_front_light;
    uint32_t *dock_front_dark;
    uint32_t *dock_front_blend;
    int       dock_w;
    int       dock_h;
    int       dock_x0;
    int       dock_y0;
    int       dock_clip_y;       /* Linea Y de recorte donde el cartucho entra en la ranura */

    /* Cache dinamico del reloj digital 7 segmentos (solo se redibuja al cambiar segundo/minuto o tema) */
    uint32_t *clock_cache;
    int       clock_w;
    int       clock_h;
    int       clock_x0;
    int       clock_y0;
    int       clock_cached_h;
    int       clock_cached_m;
    int       clock_cached_colon;
    float     clock_cached_theme;

    /* Cache dinamico de la pildora superior de filtro (L/R) y contador de posicion */
    uint32_t *topbar_cache;
    int       topbar_w;
    int       topbar_h;
    int       topbar_x0;
    int       topbar_y0;
    int       topbar_used_x0;
    int       topbar_used_x1;
    int       topbar_used_y0;
    int       topbar_used_y1;
    int       topbar_cached_filter;
    float     topbar_cached_filter_pos;
    int       topbar_cached_sel;
    int       topbar_cached_count;
    int       topbar_cached_total;
    int       topbar_cached_sd_cnt;
    int       topbar_cached_usb_cnt;
    bool      topbar_cached_usb_conn;
    float     topbar_cached_theme;

    /* Cache dinamico de la pildora indicadora de tema debajo del titulo "XCI Loader NX" */
    uint32_t *theme_pill_cache;
    int       theme_pill_w;
    int       theme_pill_h;
    int       theme_pill_x0;
    int       theme_pill_y0;
    int       theme_pill_used_x0;
    int       theme_pill_used_x1;
    int       theme_pill_used_y0;
    int       theme_pill_used_y1;
    float     theme_pill_cached_t;

    /* Cache dinamico de la tarjeta dual de almacenamiento (microSD / USB) en esquina superior derecha */
    uint32_t *storage_cache;
    int       storage_w;
    int       storage_h;
    int       storage_x0;
    int       storage_y0;
    int       storage_used_x0;
    int       storage_used_x1;
    int       storage_used_y0;
    int       storage_used_y1;
    bool      storage_cached_valid;
    bool      storage_cached_sd_ok;
    uint64_t  storage_cached_sd_used;
    uint64_t  storage_cached_sd_total;
    bool      storage_cached_usb_conn;
    bool      storage_cached_usb_ok;
    uint64_t  storage_cached_usb_used;
    uint64_t  storage_cached_usb_total;
    float     storage_cached_theme;

    /* Cache dinamico de la pildora superior de aviso/error */
    uint32_t *overlay_cache;
    int       overlay_w;
    int       overlay_h;
    int       overlay_x0;
    int       overlay_y0;
    bool      overlay_cached_err;
    float     overlay_cached_theme;
    char      overlay_cached_msg[256];

    /* Cache pre-renderizado del modal de Detalles del juego (apertura instantanea 60 FPS + texto 1:1 nitido) */
    uint32_t *details_cache;
    int       details_w;
    int       details_h;
    int       details_x0;
    int       details_y0;
    int       details_cached_game;
    bool      details_cached_mounted;
    bool      details_cached_usb;
    float     details_cached_theme;

    /* Buffers 1/4 de escala para desenfoque suave (glassmorphism) en modales */
    uint32_t *blur_a;
    uint32_t *blur_b;
    int       blur_w;
    int       blur_h;
    bool      modal_was_active;
} VgcV2Renderer;

typedef enum {
    VGC_V2_FILTER_ALL = 0,
    VGC_V2_FILTER_SD  = 1,
    VGC_V2_FILTER_USB = 2,
    VGC_V2_FILTER_COUNT = 3
} VgcV2FilterMode;

typedef struct {
    float           anim_pos;        /* Posicion continua animada en el carrusel */
    int             selected_idx;    /* Indice objetivo seleccionado en la lista filtrada */
    float           time_sec;        /* Reloj de animacion en segundos (para brillo suave) */
    float           arrow_flash_l;   /* Pulso visual breve flecha izquierda (0..1) */
    float           arrow_flash_r;   /* Pulso visual breve flecha derecha (0..1) */
    int             clock_hour;      /* Hora local (0..23) */
    int             clock_min;       /* Minuto local (0..59) */
    int             clock_sec;       /* Segundo local (0..59) */
    VgcV2FilterMode filter_mode;     /* Filtro activo: Todos / microSD / USB */
    float           filter_anim_pos; /* Posicion animada continua del indicador de filtro (0.0 .. 2.0) */
    int             filtered_indices[VGC_V2_MAX_GAMES]; /* Indices reales en catalog->games[] */
    int             filtered_count;  /* Cantidad de juegos visibles bajo el filtro activo */
    bool            usb_connected;   /* true si hay un volumen USB NTFS/exFAT montado y accesible */

    /* Estado de cartucho montado y animacion de insercion/expulsion */
    uint64_t        mounted_title_id;
    char            mounted_path[512];
    bool            selected_is_mounted; /* true si el cartucho central actual esta montado */
    bool            show_inserted_pill;  /* true para mostrar pildora INSERTADO en metadatos */
    bool            footer_show_eject;   /* true para mostrar "(A) Expulsar" en vez de "(A) Lanzar" */
    float           dock_open;           /* 0..1 apertura/visibilidad de la ranura retroiluminada */
    float           dock_depth;          /* 0..1 profundidad de insercion del cartucho central */
    float           neighbor_spread;     /* 0..1 separacion visual de los cartuchos vecinos */
    float           click_flash;         /* 0..1 destello azul neon de confirmacion "¡CLICK!" */
    bool            show_click_tag;      /* true durante el pulso breve "¡CLICK! INSERTADO" */

    const char     *overlay_msg;     /* Mensaje modal minimalista opcional (carga/montaje/error) */
    bool            overlay_is_err;

    /* Ventana flotante ilustrativa de montaje (previa a la animacion de insercion) */
    bool            mount_modal_active;
    float           mount_modal_alpha;    /* 0..1 desvanecimiento suave entrada/salida */
    float           mount_modal_progress; /* 0..1 progreso fluido de la barra */
    float           mount_modal_time;     /* Tiempo animado del spinner, halo y flecha */
    int             mount_modal_game_idx; /* Indice real en catalog->games[] para ilustrar el cartucho */
    char            mount_modal_title[256];

    /* Alerta modal de error o aviso */
    bool            error_modal_active;
    float           error_modal_alpha;    /* 0..1 entrada/salida suave */
    char            error_modal_title[128];
    char            error_modal_msg[256];

    /* Ventana flotante de confirmacion simplificada antes de mover ("[Y] Mover") */
    bool            confirm_modal_active;
    float           confirm_modal_alpha;    /* 0..1 entrada/salida suave */
    float           confirm_modal_time;     /* Tiempo animado del cartucho y flecha */
    int             confirm_modal_game_idx; /* Indice real en catalog->games[] */
    bool            confirm_sd_to_usb;      /* true: microSD -> USB, false: USB -> microSD */
    char            confirm_modal_title[256];

    /* Ventana flotante ilustrativa de transferencia (microSD <-> USB) */
    bool            transfer_modal_active;
    float           transfer_modal_alpha;    /* 0..1 desvanecimiento suave entrada/salida */
    float           transfer_modal_progress; /* 0..1 progreso real de bytes copiados */
    float           transfer_modal_time;     /* Tiempo animado del cartucho deslizandose y destellos */
    int             transfer_modal_game_idx; /* Indice real en catalog->games[] para miniatura real */
    bool            transfer_sd_to_usb;      /* true: microSD -> USB, false: USB -> microSD */
    bool            transfer_verifying;      /* true durante fflush/fsync/verificacion/renombrado */
    bool            transfer_cancelling;     /* true tras pulsar [B] Cancelar */
    uint64_t        transfer_bytes_copied;   /* Bytes copiados actuales para telemetria */
    uint64_t        transfer_bytes_total;    /* Total de bytes a transferir para telemetria */
    char            transfer_modal_title[256];

    /* Ventana flotante moderna de detalles del juego ([↑] o toque en chip (i)) */
    bool            details_modal_active;
    float           details_modal_alpha;     /* 0..1 desvanecimiento suave entrada/salida */
    int             details_modal_game_idx;  /* Indice real en catalog->games[] */

    /* Secuencia de animacion de entrada de la interfaz principal */
    bool            intro_active;         /* true mientras corre fade-in base / stagger / focus */
    float           intro_ui_alpha;       /* 0..1 fade-in suave de la interfaz base (250-300 ms) */
    float           intro_cart_elapsed;   /* Segundos transcurridos en la entrada escalonada izq->der */
    float           intro_focus_alpha;    /* 0..1 zoom/elevacion + brillo cian + fade-in de metadatos */

    /* Sistema de temas (Claro <-> Oscuro) con interpolacion fluida 60 FPS */
    VgcV2ThemeMode  theme_mode;           /* Tema logico objetivo: LIGHT o DARK */
    float           theme_blend;          /* Factor visual animado: 0.0f = Claro, 1.0f = Oscuro */

    /* HUD compacto en esquina superior izquierda para descarga de sonidos personalizados */
    VgcV2JingleHudSnapshot jingle_hud;
} VgcV2UiState;

/* Constantes de ritmo de la animacion escalonada de cartuchos (izquierda -> derecha) */
#define VGC_V2_INTRO_STAGGER_DELAY 0.075f /* 75 ms entre cartuchos */
#define VGC_V2_INTRO_CART_DUR      0.380f /* 380 ms por cartucho */

/* Inicializa el renderizador y pre-renderiza el fondo estatico + curva Wii + footer pill */
bool vgcV2RenderInit(VgcV2Renderer *r, int fb_w, int fb_h);
void vgcV2RenderFree(VgcV2Renderer *r);

/* Devuelve la cantidad de cartuchos visibles en el arco para calcular la duracion exacta del stagger */
int vgcV2CountVisibleCarts(const VgcV2Catalog *cat, const VgcV2UiState *ui);

/* Pre-renderiza el sprite fisico del cartucho Switch (carcasa + cabecera roja + arte + badge SD/USB) */
void vgcV2BakeCartridgeSprite(VgcV2GameEntry *g);

/* Reconstruye sprites de todos los juegos del catalogo */
void vgcV2BakeAllCartridges(VgcV2Catalog *cat);

/* Renderiza un cuadro completo en el framebuffer RGBA8888 (stride en pixeles) */
void vgcV2RenderFrame(VgcV2Renderer *r, uint32_t *fb, uint32_t stride_px,
                      const VgcV2Catalog *cat, const VgcV2UiState *ui);

/* Hit-testing tactil en coordenadas 1280x720 (devuelve accion) */
typedef enum {
    VGC_V2_HIT_NONE = 0,
    VGC_V2_HIT_ARROW_LEFT,
    VGC_V2_HIT_ARROW_RIGHT,
    VGC_V2_HIT_CENTER_CART,
    VGC_V2_HIT_SIDE_CART,
    VGC_V2_HIT_BTN_LAUNCH,
    VGC_V2_HIT_BTN_MOVE,
    VGC_V2_HIT_BTN_RESCAN,
    VGC_V2_HIT_BTN_DETAILS,
    VGC_V2_HIT_BTN_THEME,
    VGC_V2_HIT_DETAILS_LAUNCH,
    VGC_V2_HIT_DETAILS_MOVE,
    VGC_V2_HIT_DETAILS_CLOSE,
    VGC_V2_HIT_TRANSFER_CANCEL,
    VGC_V2_HIT_CONFIRM_OK,
    VGC_V2_HIT_CONFIRM_CANCEL,
    VGC_V2_HIT_FILTER_ALL,
    VGC_V2_HIT_FILTER_SD,
    VGC_V2_HIT_FILTER_USB,
    VGC_V2_HIT_FILTER_PREV,
    VGC_V2_HIT_FILTER_NEXT
} VgcV2HitAction;

VgcV2HitAction vgcV2HitTest(const VgcV2Renderer *r, const VgcV2Catalog *cat,
                            const VgcV2UiState *ui, int tx, int ty, int *out_game_idx);

#endif /* VGC_V2_RENDER_H */
