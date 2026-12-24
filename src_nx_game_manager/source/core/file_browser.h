#ifndef NXXC_FILE_BROWSER_H
#define NXXC_FILE_BROWSER_H

#include "storage.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BROWSER_MAX_SELECTED    64
#define BROWSER_MAX_USB_VOLS    8
#define BROWSER_MAX_DEPTH       32

typedef enum {
    PKG_FMT_UNKNOWN = 0,
    PKG_FMT_NSP     = 1,
    PKG_FMT_NSZ     = 2,
    PKG_FMT_XCI     = 3,
    PKG_FMT_XCZ     = 4
} PkgFileFormat;

typedef enum {
    FB_ENTRY_DRIVE_SD   = 0,
    FB_ENTRY_DRIVE_USB  = 1,
    FB_ENTRY_PARENT_DIR = 2,
    FB_ENTRY_DIR        = 3,
    FB_ENTRY_FILE       = 4
} FileBrowserEntryKind;

typedef struct {
    FileBrowserEntryKind kind;
    char                 name[256];
    char                 full_path[640];
    char                 display_path[640];
    char                 subtitle[192];
    u64                  size_bytes;
    u64                  total_bytes;
    u64                  free_bytes;
    double               used_percent;
    PkgFileFormat        format;
    bool                 enabled;
    /* Drive metadata when kind is DRIVE_SD / DRIVE_USB */
    char                 mount_root[32];
    char                 display_root[32];
    char                 fs_type_str[16];
    bool                 is_usb;
} FileBrowserEntry;

typedef struct {
    char          full_path[640];
    char          display_path[640];
    char          filename[256];
    u64           size_bytes;
    PkgFileFormat format;
} SelectedSourceFile;

typedef struct {
    SelectedSourceFile items[BROWSER_MAX_SELECTED];
    u32                count;
    u64                total_bytes;
} FileSelectionList;

typedef struct {
    bool              at_root;
    bool              active_is_usb;
    char              active_mount_root[32];    /* e.g. "sdmc:", "sdraw:", "usb0:", "ums0:" */
    char              active_display_root[32];  /* e.g. "sdmc:", "usb:" */
    char              rel_path[512];            /* "" at drive root, or "juegos/switch" */
    char              current_display_path[600];/* e.g. "/ (Raíz del sistema)" or "sdmc:/juegos/" */

    FileBrowserEntry *entries;
    u32               entry_count;
    u32               entry_cap;

    int               selected_row;
    int               scroll_top;

    /* Cursor restoration stack per directory depth */
    int               parent_sel_stack[BROWSER_MAX_DEPTH];
    int               parent_scroll_stack[BROWSER_MAX_DEPTH];
    int               depth;

    FileSelectionList selection;
} FileBrowserState;

/* Initializes/frees the file browser state. */
void file_browser_init(FileBrowserState *fb);
void file_browser_free(FileBrowserState *fb);

/* Detects whether filename has a supported Super XCI source extension (.nsp, .nsz, .xci, .xcz). */
PkgFileFormat file_browser_detect_format(const char *filename);
const char   *file_browser_format_str(PkgFileFormat fmt);

/* Populates root drive list (MicroSD + USB volumes) using the latest storage snapshot. */
void file_browser_open_root(FileBrowserState *fb, const StorageSnapshot *st);

/* Reloads current directory (or root if at_root). */
void file_browser_refresh(FileBrowserState *fb, const StorageSnapshot *st);

/* Enters a drive or subdirectory at entries[idx]. Returns true if navigated. */
bool file_browser_enter_entry(FileBrowserState *fb, int idx, const StorageSnapshot *st);

/* Moves up one directory level; returns false if already at root (caller should return to Mode Select). */
bool file_browser_go_up(FileBrowserState *fb, const StorageSnapshot *st);

/* Selection management (persistent across folders and drives). */
bool file_browser_is_selected(const FileBrowserState *fb, const char *full_path);
bool file_browser_toggle_file(FileBrowserState *fb, int entry_idx, bool *out_now_selected,
                              char *out_err, size_t err_sz);
void file_browser_clear_selection(FileBrowserState *fb);

#ifdef __cplusplus
}
#endif

#endif /* NXXC_FILE_BROWSER_H */
