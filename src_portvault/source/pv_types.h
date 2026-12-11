#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#define PV_APP_NAME        "PortVault NX"
#define PV_APP_VERSION     "1.3.0"
#define PV_APP_AUTHOR      "StratosNX CFW Team"

#define PV_MAX_APPS        256
#define PV_MAX_USB_DEVICES 16
#define PV_PATH_MAX        1024
#define PV_NAME_MAX        256
#define PV_ICON_DIM        64

/* Default minimum size threshold: 120 MiB */
#define PV_MIB             (1024ULL * 1024ULL)
#define PV_GIB             (1024ULL * 1024ULL * 1024ULL)
#define PV_FAT32_MAX_FILE  0xFFFFFFFFULL
#define PV_SAFETY_MARGIN   (32ULL * PV_MIB)

typedef enum {
    PV_SIDE_SD  = 0,
    PV_SIDE_USB = 1
} PvSide;

typedef enum {
    PV_FILTER_120MB = 0, /* Default: >= 120 MB (ports & heavy apps) */
    PV_FILTER_250MB = 1, /* >= 250 MB */
    PV_FILTER_50MB  = 2, /* >= 50 MB */
    PV_FILTER_ALL   = 3  /* All non-protected apps */
} PvFilterMode;

typedef enum {
    PV_TRANSFER_MOVE = 0, /* Copy + Verify + Delete source */
    PV_TRANSFER_COPY = 1  /* Copy + Verify (keep source) */
} PvTransferMode;

typedef enum {
    PV_PHASE_IDLE = 0,
    PV_PHASE_PREPARING,
    PV_PHASE_COPYING,
    PV_PHASE_VERIFYING,
    PV_PHASE_DELETING_SRC,
    PV_PHASE_DONE,
    PV_PHASE_CANCELLED,
    PV_PHASE_ERROR
} PvTransferPhase;

typedef struct {
    char display_name[PV_NAME_MAX];   /* NACP title or folder/file name */
    char author[128];                 /* NACP author */
    char version[32];                 /* NACP version */
    char entry_name[PV_NAME_MAX];     /* Folder name or filename under /switch/ */
    char full_path[PV_PATH_MAX];      /* e.g. "sdraw:/switch/sm64" or "usb0:/switch/clx" */
    char nro_path[PV_PATH_MAX];       /* Primary .nro path inside folder or self */
    bool is_directory;                /* true = folder in /switch/, false = standalone .nro */
    u64  nro_file_size;               /* Primary .nro file size (for metadata cache validation) */
    u64  total_bytes;                 /* Total recursive size in bytes */
    u64  max_file_bytes;              /* Largest single file inside (for FAT32 check) */
    u32  file_count;                  /* Total number of files */
    bool exists_on_other;             /* True if same entry_name exists on opposite storage */
    bool has_icon;                    /* True if icon_rgba is populated */
    u32  icon_rgba[PV_ICON_DIM * PV_ICON_DIM]; /* 64x64 RGBA8888 thumbnail */
} PvAppEntry;

/* Lightweight unfiltered entry kept in RAM for instant [-] filter switching */
typedef struct {
    char display_name[PV_NAME_MAX];
    char author[128];
    char version[32];
    char entry_name[PV_NAME_MAX];
    char full_path[PV_PATH_MAX];
    char nro_path[PV_PATH_MAX];
    bool is_directory;
    bool is_protected;
    bool meta_loaded;
    u64  nro_file_size;
    u64  total_bytes;
    u64  max_file_bytes;
    u32  file_count;
} PvRawAppEntry;

typedef struct {
    bool available;
    bool writable;
    bool is_fat32;
    bool is_stratos_mitm;
    bool raw_sd_active;
    bool has_fat32_rejected_usb;
    char fat32_usb_name[64];
    char mount_root[64];
    char label[128];
    char fs_type_str[16];
    u64  total_bytes;
    u64  free_bytes;
    u32  base_protected_count;
    u32  raw_app_count;
    PvRawAppEntry apps[PV_MAX_APPS];
    u32  top_name_count;
    char top_names[PV_MAX_APPS][PV_NAME_MAX];
} PvRawCatalog;

typedef struct {
    bool available;
    bool writable;
    bool is_fat32;
    bool is_stratos_mitm;  /* true when backed by StratosNX fs.mitm */
    bool raw_sd_active;    /* true when SD uses @SdRaw:/ (zero overlay bleed) */
    bool has_fat32_rejected_usb;
    char fat32_usb_name[64];
    char mount_root[64];   /* e.g. "sdraw:", "sdmc:", "usb0:", or "ums0:" */
    char label[128];       /* Friendly label */
    char fs_type_str[16];  /* "SDMC", "exFAT", "NTFS", "FAT32", etc. */
    u64  total_bytes;
    u64  free_bytes;
    u32  hidden_small_count;     /* Apps hidden because < threshold */
    u32  hidden_protected_count; /* System/CFW apps hidden for safety */
    u32  app_count;
    PvAppEntry apps[PV_MAX_APPS];
} PvStoragePane;

typedef struct {
    bool can_transfer;
    bool usb_ready;
    bool dest_writable;
    bool space_ok;
    bool fat32_ok;
    bool not_protected;
    bool dest_exists;
    bool needs_package3_update;
    u64  required_bytes;
    u64  available_bytes;
    u64  max_file_bytes;
    char blocking_reason[256];
    char warning_msg[256];
} PvValidationReport;

typedef struct {
    Mutex lock;
    bool active;
    bool sd_active;
    bool usb_active;
    bool sd_ready;
    bool usb_ready;
    bool all_completed;
    u32  sd_scanned;
    u32  sd_total;
    u32  usb_scanned;
    u32  usb_total;
    char sd_stage[128];
    char sd_item[128];
    char usb_stage[128];
    char usb_item[128];
} PvScanStatus;

typedef struct {
    Mutex lock;
    bool active;
    bool cancel_requested;
    PvSide src_side;
    PvSide dst_side;
    PvTransferMode mode;
    PvTransferPhase phase;
    char app_name[PV_NAME_MAX];
    char src_path[PV_PATH_MAX];
    char dst_path[PV_PATH_MAX];
    bool is_directory;
    bool overwrite_existing;
    u64  total_bytes;
    u64  bytes_copied;
    u32  total_files;
    u32  files_copied;
    u32  files_verified;
    double speed_mbps;
    u64  start_tick;
    char current_file[PV_NAME_MAX];
    char status_msg[256];
    char error_msg[256];
} PvTransferState;

static inline u64 pv_filter_min_bytes(PvFilterMode mode) {
    switch (mode) {
        case PV_FILTER_120MB: return 120ULL * PV_MIB;
        case PV_FILTER_250MB: return 250ULL * PV_MIB;
        case PV_FILTER_50MB:  return 50ULL  * PV_MIB;
        case PV_FILTER_ALL:   return 0ULL;
        default:              return 120ULL * PV_MIB;
    }
}

static inline const char *pv_filter_label(PvFilterMode mode) {
    switch (mode) {
        case PV_FILTER_120MB: return ">= 120 MB (Ports)";
        case PV_FILTER_250MB: return ">= 250 MB";
        case PV_FILTER_50MB:  return ">= 50 MB";
        case PV_FILTER_ALL:   return "Todas (sin criticas)";
        default:              return ">= 120 MB (Ports)";
    }
}
