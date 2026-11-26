/*
 * vgc_v2_data.h — Capa compartida de catalogo, deteccion microSD/USB, metadatos NACP/caratulas
 * y lanzamiento/montaje XCI para StarDust XCI Loader v2.
 * Reutiliza vgc_core, vgc_debug, vgc_usb_state, nanojpeg.h y la cache VGCB de v1.
 */
#ifndef VGC_V2_DATA_H
#define VGC_V2_DATA_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "../common/vgc_core.h"
#include "../common/vgc_usb_state.h"

#define VGC_V2_MAX_GAMES   64
#define VGC_V2_COVER_SIZE  256

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;                 /* 'VGCM' (0x5647434D) */
    uint32_t virtual_handle;        /* 0x56474301 */
    uint64_t secure_offset;
    uint64_t secure_size;
    uint64_t title_id;
    char     xci_path[512];
} VgcV2MountedState;

typedef struct {
    uint32_t magic;                 /* 'VGCC' (0x56474343) */
    uint32_t command;               /* 1 = Mount, 2 = Unmount, 3 = Ping */
    char     target_path[512];
} VgcV2CommandPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCS' (0x56474353) */
    uint32_t status;                /* 1 = Mounted, 2 = Unmounted, 0 = Error */
    uint64_t secure_offset;
    uint64_t secure_size;
    uint64_t title_id;
    char     xci_path[512];
} VgcV2StatusPacket;
#pragma pack(pop)

typedef struct {
    char      path[512];
    char      filename[256];
    char      title_name[256];      /* UTF-8 limpio (conserva acentos espanoles) */
    char      publisher[128];
    char      version[32];
    char      update_version[32];   /* Version efectiva para la pildora Update (ej. "v2.2.0") */
    char      cart_code[32];        /* Codigo impreso en el cartucho, ej. LA-H-XXXX-USA */
    uint64_t  size_bytes;
    uint64_t  package_id;
    uint64_t  title_id;
    uint32_t  partition_count;
    uint32_t  nca_count;
    uint32_t  dlc_count;            /* Cantidad de DLC (AddOnContent) instalados para este Title ID */
    uint8_t   rom_size_code;
    bool      is_usb;
    uint8_t   usb_fs_type;
    char      usb_vol_label[64];
    bool      is_split;
    bool      valid_xci;
    bool      has_real_cover;
    bool      has_real_nacp;
    bool      has_installed_update; /* true si se detecto parche (Patch 0x81) instalado en SD/NAND */
    bool      has_dlc;              /* true si existen DLC (AddOnContent 0x82) instalados */
    int       parse_error;
    uint32_t *cover_rgba;           /* 256x256 RGBA8888 (de Control NCA, cache VGCB o .jpg) */
    uint32_t *cart_sprite;          /* Sprite RGBA8888 pre-renderizado del cartucho fisico */
} VgcV2GameEntry;

typedef struct {
    bool     connected;          /* true si el medio esta montado y accesible */
    bool     has_space_info;     /* true si total_bytes > 0 y los datos son validos */
    uint64_t total_bytes;        /* Capacidad total en bytes */
    uint64_t free_bytes;         /* Espacio libre en bytes */
    uint64_t used_bytes;         /* Espacio ocupado en bytes (<= total_bytes) */
    float    used_ratio;         /* Porcentaje ocupado en [0.0f .. 1.0f] */
} VgcV2StorageInfo;

typedef struct {
    VgcV2GameEntry   games[VGC_V2_MAX_GAMES];
    int              count;
    int              sd_count;
    int              usb_count;
    VgcUsbStateFile  usb_state;
    bool             usb_state_valid;
    uint32_t         last_usb_gen;
    VgcV2StorageInfo sd_storage;
    VgcV2StorageInfo usb_storage;
    char             status_msg[256];
    bool             status_is_err;
} VgcV2Catalog;

typedef void (*VgcV2ProgressCb)(const char *message, void *userdata);

void vgcV2CatalogInit(VgcV2Catalog *cat);
void vgcV2CatalogFree(VgcV2Catalog *cat);

/* Consulta segura de espacio para microSD y USB (valida montaje antes de consultar) */
void vgcV2RefreshStorageStats(VgcV2Catalog *cat);

/* Devuelve true solo si existe un medio USB montado, usable y accesible */
bool vgcV2CanAccessUsb(const VgcV2Catalog *cat);

/* Escanea microSD (/games, /xci, /) + USB NTFS/exFAT (vgc_usb_state.bin) con la misma logica de v1 */
void vgcV2CatalogRescan(VgcV2Catalog *cat, bool force_refresh_cache, VgcV2ProgressCb cb, void *userdata);

/* Sondeo ligero hot-plug USB (12 bytes de cabecera generation) */
bool vgcV2CatalogPollUsbHotplug(VgcV2Catalog *cat, int *selected_idx, VgcV2ProgressCb cb, void *userdata);

/* Lectura de estado actual del cartucho montado */
bool vgcV2ReadMountedState(VgcV2MountedState *out_state);

/* Verifica si una entrada del catalogo corresponde al cartucho actualmente montado */
bool vgcV2IsGameMounted(const VgcV2GameEntry *g, uint64_t mounted_tid, const char *mounted_path);

/* Montaje / lanzamiento del XCI seleccionado via sysmodulo + fs.mitm */
bool vgcV2MountGame(VgcV2Catalog *cat, const VgcV2GameEntry *game, VgcV2ProgressCb cb, void *userdata);

/* Expulsion del cartucho virtual */
void vgcV2UnmountGame(VgcV2Catalog *cat);

/* Regreso limpio al Menu Home tras montar el cartucho (sin crash en Applet/Title) */
void vgcV2ReturnToHomeClean(void);

#endif /* VGC_V2_DATA_H */
