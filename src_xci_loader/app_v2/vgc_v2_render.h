/*
 * vgc_v2_render.h — Motor grafico 60 FPS estilo Wii / Switch GameCards para StarDust XCI Loader v2.
 * Disenado para escalado limpio 16:9 (1280x720 / 1920x1080) en framebuffer RGBA8888.
 */
#ifndef VGC_V2_RENDER_H
#define VGC_V2_RENDER_H

#include <stdint.h>
#include <stdbool.h>
#include "vgc_v2_data.h"

#define VGC_V2_DESIGN_W    1280
#define VGC_V2_DESIGN_H    720

/* Dimensiones del sprite pre-renderizado de cada cartucho fisico Nintendo Switch */
#define VGC_V2_CART_PAD    8
#define VGC_V2_CART_BODY_W 180
#define VGC_V2_CART_BODY_H 276
#define VGC_V2_CART_SPR_W  (VGC_V2_CART_BODY_W + VGC_V2_CART_PAD * 2) /* 196 */
#define VGC_V2_CART_SPR_H  (VGC_V2_CART_BODY_H + VGC_V2_CART_PAD * 2) /* 292 */

typedef struct {
    int       fb_w;
    int       fb_h;
    float     scale;          /* fb_h / 720.0f (1.0 en 720p, 1.5 en 1080p) */
    int       dirty_h;        /* Filas dinamicas a restaurar desde bg_cache (0..dirty_h) */
    uint32_t *bg_cache;       /* Fondo estatico pre-renderizado (fb_w * fb_h RGBA8888) */
    uint32_t *backbuf;        /* Backbuffer en RAM cacheable CPU (elimina lecturas WC del framebuffer) */

    /* Sprites pre-renderizados estaticos para 60 FPS sostenidos */
    uint32_t *arrow_l_spr;
    uint32_t *arrow_r_spr;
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

    /* Cache dinamico del titulo + pildoras Update/DLC (solo se redibuja al cambiar seleccion) */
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
    bool      meta_cached_inserted;
    uint64_t  meta_cached_size;
    char      meta_cached_title[256];
    char      meta_cached_ver[32];

    /* Sprites pre-renderizados del boton (A) en la pildora inferior: Lanzar vs Expulsar */
    uint32_t *footer_launch_spr;
    uint32_t *footer_eject_spr;
    int       footer_x0;
    int       footer_y0;
    int       footer_w;
    int       footer_h;
    int       footer_cached_mode; /* -1=none, 0=Lanzar, 1=Expulsar */

    /* Sprites pre-renderizados de la ranura/dock retroiluminada (fondo detras + bisel frontal) */
    uint32_t *dock_back_spr;
    uint32_t *dock_front_spr;
    int       dock_w;
    int       dock_h;
    int       dock_x0;
    int       dock_y0;
    int       dock_clip_y;       /* Linea Y de recorte donde el cartucho entra en la ranura */

    /* Cache dinamico del reloj digital 7 segmentos (solo se redibuja 1 vez/segundo) */
    uint32_t *clock_cache;
    int       clock_w;
    int       clock_h;
    int       clock_x0;
    int       clock_y0;
    int       clock_cached_h;
    int       clock_cached_m;
    int       clock_cached_colon;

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
    int       topbar_cached_sel;
    int       topbar_cached_count;
    bool      topbar_cached_usb_conn;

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

    /* Cache dinamico de la pildora superior de aviso/error */
    uint32_t *overlay_cache;
    int       overlay_w;
    int       overlay_h;
    int       overlay_x0;
    int       overlay_y0;
    bool      overlay_cached_err;
    char      overlay_cached_msg[256];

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
    char            transfer_modal_title[256];

    /* Secuencia de animacion de entrada de la interfaz principal */
    bool            intro_active;         /* true mientras corre fade-in base / stagger / focus */
    float           intro_ui_alpha;       /* 0..1 fade-in suave de la interfaz base (250-300 ms) */
    float           intro_cart_elapsed;   /* Segundos transcurridos en la entrada escalonada izq->der */
    float           intro_focus_alpha;    /* 0..1 zoom/elevacion + brillo cian + fade-in de metadatos */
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
    VGC_V2_HIT_BTN_BACK,
    VGC_V2_HIT_BTN_MOVE,
    VGC_V2_HIT_BTN_EXIT,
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
