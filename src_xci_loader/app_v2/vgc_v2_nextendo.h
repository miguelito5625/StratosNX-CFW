/*
 * vgc_v2_nextendo.h — Cliente asincrono no bloqueante de jugadores conectados en
 * OpenPak (https://openpak.org) y Pando Network (https://pandoproject.net)
 * para StratosNX XCI Loader NX.
 *
 * Comparte la cache en disco con HomeNX (sdmc:/config/SwitchU/online_counts.json)
 * para restauracion instantanea sin bloquear el renderizado a 60 FPS.
 */
#ifndef VGC_V2_NEXTENDO_H
#define VGC_V2_NEXTENDO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "vgc_v2_data.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#define VGC_V2_NEXTENDO_MAX_ENTRIES 1024
#define VGC_V2_NEXTENDO_CACHE_PATH  "sdmc:/config/SwitchU/online_counts.json"

typedef struct {
    uint64_t title_id;
    int      players;          /* Total combinado: max(0, openpak) + max(0, pando) */
    int      openpak_players;  /* -1 si no figura en OpenPak, >= 0 si figura */
    int      pando_players;    /* -1 si no figura en Pando Network, >= 0 si figura */
} VgcV2NextendoEntry;

typedef struct {
    VgcV2NextendoEntry entries[VGC_V2_NEXTENDO_MAX_ENTRIES];
    int                count;
    uint32_t           generation;
    bool               has_data;
} VgcV2NextendoTable;

typedef struct {
    VgcV2NextendoTable table;
    VgcV2NextendoTable worker_out;
#ifdef __SWITCH__
    Thread             worker_thread;
#endif
    bool               worker_active;
    volatile int       worker_done;
    volatile int       worker_ok;
    volatile int       stop_flag;
    bool               nifm_ready;
    bool               net_started;
    bool               wifi_connected;
    bool               was_wifi_connected;
    float              wifi_check_acc;
    float              next_poll_at;
    char               cached_cert_openpak[192];
    char               cached_cert_pando[192];
    bool               cert_fallback_openpak;
    bool               cert_fallback_pando;
} VgcV2NextendoClient;

/* Inicializa el cliente, carga cache compartida en disco y programa el primer sondeo */
void vgcV2NextendoInit(VgcV2NextendoClient *cli);

/* Actualiza estado de red y sondeo asincrono; devuelve true si llegaron datos nuevos */
bool vgcV2NextendoUpdate(VgcV2NextendoClient *cli, float now_sec, float dt, bool allow_poll);

/* Programa un refresco inmediato (ej. al pulsar [X] para re-escanear) */
void vgcV2NextendoTriggerRefresh(VgcV2NextendoClient *cli, float now_sec);

/* Cancela cualquier peticion en curso, cierra el hilo y libera sockets/curl/nifm */
void vgcV2NextendoShutdown(VgcV2NextendoClient *cli);

/* Busca un Title ID (coincidencia exacta o mismo Base Title ID) en la tabla */
bool vgcV2NextendoLookup(const VgcV2NextendoTable *tbl, uint64_t title_id, int *out_players);

/* Busca un Title ID devolviendo desglose OpenPak + Pando + total */
bool vgcV2OnlineLookupBreakdown(const VgcV2NextendoTable *tbl, uint64_t title_id,
                                int *out_openpak, int *out_pando, int *out_total);

/* Aplica los conteos actuales de OpenPak + Pando a todas las entradas del catalogo */
void vgcV2NextendoApplyToCatalog(const VgcV2NextendoTable *tbl, VgcV2Catalog *cat);

/* Formatea etiqueta legible en espanol con desglose de redes activas */
void vgcV2FormatOnlineLabel(int openpak_players, int pando_players, int total_players,
                            char *out, size_t out_sz);

/* Inicializacion/cierre seguro compartido de red (sockets + libcurl) entre Online y Jingles */
bool vgcV2NetEnsureInit(void);
void vgcV2NetShutdown(void);

#endif /* VGC_V2_NEXTENDO_H */
