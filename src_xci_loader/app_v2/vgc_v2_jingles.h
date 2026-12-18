/*
 * vgc_v2_jingles.h — Descargador en segundo plano y cache compartida de sonidos
 * personalizados (.ogg por BaseTitleID) para XCI Loader NX V2.
 *
 * Comparte la carpeta sdmc:/config/vgc_cache/jingles/ y manifest.tsv con XCI Flow
 * para evitar descargas duplicadas o escrituras innecesarias en la microSD.
 */
#ifndef VGC_V2_JINGLES_H
#define VGC_V2_JINGLES_H

#include <stdbool.h>
#include <stdint.h>
#include "vgc_v2_data.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#define VGC_V2_JINGLE_HUD_MAX_ROWS 3
#define VGC_V2_JINGLE_MAX_QUEUE    128

typedef enum {
    VGC_JINGLE_STATUS_PENDING = 0,
    VGC_JINGLE_STATUS_DOWNLOADING,
    VGC_JINGLE_STATUS_DONE,
    VGC_JINGLE_STATUS_ERROR
} VgcV2JingleItemStatus;

typedef struct {
    char                  game_name[64];
    char                  status_text[32];
    float                 progress; /* 0.0 .. 1.0 */
    VgcV2JingleItemStatus status;
} VgcV2JingleHudRow;

typedef struct {
    bool              visible;
    bool              active;
    bool              finished;
    float             alpha;          /* 0.0 .. 1.0 fade fluido */
    int               total_count;
    int               completed_count;
    int               error_count;
    int               vis_count;      /* 0..VGC_V2_JINGLE_HUD_MAX_ROWS */
    VgcV2JingleHudRow rows[VGC_V2_JINGLE_HUD_MAX_ROWS];
} VgcV2JingleHudSnapshot;

typedef struct {
    uint64_t tid;
    char     name[64];
} VgcV2JingleTarget;

typedef struct {
    uint64_t              tid;
    char                  game_name[64];
    char                  status_text[32];
    float                 progress;
    VgcV2JingleItemStatus status;
} VgcV2JingleQueueItem;

typedef struct {
#ifdef __SWITCH__
    Thread                worker_thread;
    Mutex                 hud_mu;
#endif
    bool                  worker_active;
    volatile int          worker_done;
    volatile int          stop_flag;

    /* Lista de objetivos enviada al worker actual */
    VgcV2JingleTarget     targets[VGC_V2_JINGLE_MAX_QUEUE];
    int                   target_count;

    /* Cola pendiente si llegan nuevos juegos (ej. USB hotplug) durante una descarga */
    bool                  has_resync;
    VgcV2JingleTarget     resync_targets[VGC_V2_JINGLE_MAX_QUEUE];
    int                   resync_count;

    /* Registro de TitleIDs ya verificados en esta sesion */
    uint64_t              synced_tids[VGC_V2_JINGLE_MAX_QUEUE];
    int                   synced_count;
    bool                  completed_initial_sync;

    /* Estado de progreso en vivo protegido por hud_mu */
    bool                  hud_active;
    bool                  hud_visible;
    bool                  hud_finished;
    float                 hud_alpha;
    float                 hud_hold_timer;
    int                   hud_total;
    int                   hud_completed;
    int                   hud_errors;
    int                   hud_active_idx;
    int                   hud_item_count;
    VgcV2JingleQueueItem  hud_items[VGC_V2_JINGLE_MAX_QUEUE];

    /* TLS cert cache para libcurl */
    char                  cached_cert_path[192];
    bool                  cert_fallback_insecure;
} VgcV2JinglesManager;

/* Extrae el BaseTitleID (terminado en 000) de una entrada del catalogo XCI (0 si invalido). */
uint64_t vgcV2JingleResolveBaseTid(const VgcV2GameEntry *g);

/* Inicializa el gestor de descargas de jingles. */
void vgcV2JinglesInit(VgcV2JinglesManager *mgr);

/* Programa comprobacion y descarga en segundo plano solo para los juegos del catalogo (SD + USB). */
void vgcV2JinglesSyncCatalog(VgcV2JinglesManager *mgr, const VgcV2Catalog *cat,
                             bool wifi_connected, bool force_recheck);

/* Actualiza estado del hilo, animacion fade-in/out y copia snapshot ligero para el renderizador. */
void vgcV2JinglesUpdate(VgcV2JinglesManager *mgr, float dt, bool wifi_connected,
                        VgcV2JingleHudSnapshot *out_hud);

/* Cancela cualquier descarga en curso (limpiando .part) y cierra el hilo de forma segura. */
void vgcV2JinglesShutdown(VgcV2JinglesManager *mgr);

#endif /* VGC_V2_JINGLES_H */
