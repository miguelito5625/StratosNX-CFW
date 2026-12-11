#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#define SW_APP_NAME    "SwitchSweep NX"
#define SW_APP_VERSION "1.1.0"
#define SW_APP_AUTHOR  "StratosNX CFW Team"

#define SW_MAX_APPS    384
#define SW_PATH_MAX    1024
#define SW_NAME_MAX    256
#define SW_ICON_DIM    64

#define SW_MIB         (1024ULL * 1024ULL)
#define SW_GIB         (1024ULL * 1024ULL * 1024ULL)

typedef enum {
    SW_LOC_SD  = 0,
    SW_LOC_USB = 1
} SwLocation;

typedef enum {
    SW_TAB_ALL = 0,
    SW_TAB_SD  = 1,
    SW_TAB_USB = 2
} SwFilterTab;

typedef enum {
    SW_SORT_NAME = 0,
    SW_SORT_SIZE = 1
} SwSortMode;

typedef struct {
    char       display_name[SW_NAME_MAX];
    char       author[128];
    char       version[32];
    char       entry_name[SW_NAME_MAX];
    char       full_path[SW_PATH_MAX];
    char       nro_path[SW_PATH_MAX];
    char       mount_root[32];    /* "sdraw:", "sdmc:", "usb0:", "ums0:" */
    char       fs_type_str[16];   /* "SDMC", "exFAT", "NTFS", "FAT32" */
    SwLocation location;
    bool       writable;
    bool       is_directory;
    bool       is_self;
    bool       is_system_warning;
    u64        nro_file_size;
    u64        total_bytes;
    u32        file_count;
    bool       has_icon;
    u32        icon_rgba[SW_ICON_DIM * SW_ICON_DIM];
} SwAppEntry;

/* Per-side staging result so SD and USB can scan in parallel & commit progressively */
typedef struct {
    bool       raw_sd_active;
    bool       stratos_mode;
    u64        total_bytes;
    u64        free_bytes;

    bool       usb_available;
    bool       usb_writable;
    bool       has_fat32_rejected;
    char       fat32_usb_name[64];
    char       usb_label[128];
    char       usb_fs_str[16];

    u32        app_count;
    SwAppEntry apps[SW_MAX_APPS];
} SwSideCatalog;

typedef struct {
    bool       raw_sd_active;
    bool       stratos_mode;
    u64        sd_total_bytes;
    u64        sd_free_bytes;

    bool       usb_available;
    bool       usb_writable;
    bool       has_fat32_rejected;
    char       fat32_usb_name[64];
    char       usb_label[128];
    char       usb_fs_str[16];
    u64        usb_total_bytes;
    u64        usb_free_bytes;

    u32        total_count;
    u32        sd_count;
    u32        usb_count;
    SwAppEntry apps[SW_MAX_APPS];
} SwCatalog;

typedef struct {
    Mutex lock;
    bool  active;
    bool  sd_active;
    bool  usb_active;
    bool  sd_ready;
    bool  usb_ready;
    bool  all_completed;
    u32   sd_scanned;
    u32   sd_total;
    u32   usb_scanned;
    u32   usb_total;
    char  sd_stage[128];
    char  sd_item[128];
    char  usb_stage[128];
    char  usb_item[128];
} SwScanStatus;

typedef struct {
    Mutex      lock;
    bool       active;
    bool       completed;
    bool       success;
    SwLocation location;
    char       app_name[SW_NAME_MAX];
    char       entry_name[SW_NAME_MAX];
    char       target_path[SW_PATH_MAX];
    u32        total_files;
    u32        files_deleted;
    u64        bytes_freed;
    char       current_file[SW_NAME_MAX];
    char       error_msg[256];
} SwDeleteState;
