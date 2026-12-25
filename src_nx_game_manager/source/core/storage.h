#ifndef NXGM_STORAGE_H
#define NXGM_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    STORAGE_DEST_SD  = 0,
    STORAGE_DEST_USB = 1
} StorageDest;

typedef struct {
    bool   available;
    bool   write_protected;
    bool   is_fat32;
    char   mount_root[32];    /* Actual devoptab root, e.g. "sdmc:", "sdraw:", "ums0:", "usb0:" */
    char   display_root[32];  /* UI display root: "sdmc:" or "usb:" */
    char   fs_type_str[16];   /* "FAT32", "exFAT", "NTFS", "SDMC", etc. */
    char   device_label[128];
    u64    total_bytes;
    u64    free_bytes;
    u64    used_bytes;
    double used_percent;
} StorageVolumeInfo;

typedef struct {
    StorageVolumeInfo sd;
    StorageVolumeInfo usb;
    bool              usb_backend_stratos;
    bool              usb_backend_hsfs;
    bool              usb_fat32_rejected_stratos;
} StorageSnapshot;

/* Initializes MicroSD and USB hot-plug monitoring (libusbhsfs + StratosNX native USB). */
bool storage_init(void);

/* Cleanly unmounts USB/raw SD handles and shuts down libusbhsfs. */
void storage_exit(void);

/* Refreshes SD and USB capacity stats (thread-safe). */
void storage_refresh(void);

/* Enables verbose diagnostic tracing for storage_refresh() and hotplug polling. */
void storage_set_diag_trace(bool enabled);

/* Polls for USB hot-plug attach/detach events; returns true if USB state changed. */
bool storage_poll_hotplug(void);

/* Copies a thread-safe snapshot of current SD & USB storage status. */
void storage_get_snapshot(StorageSnapshot *out);

/* Copies all currently mounted USB volumes (for File Browser root listing). Returns count written. */
u32 storage_get_usb_volumes(StorageVolumeInfo *out_vols, u32 max_vols);

/* Ensures "<mount_root>/games" exists on the chosen target and fills out_dir (no trailing slash). */
bool storage_ensure_games_dir(StorageDest dest, char *out_dir, size_t out_dir_sz,
                              char *out_display_dir, size_t out_disp_sz,
                              bool *out_is_fat32, char *out_err, size_t out_err_sz);

/* Removes orphaned temp files left behind by an abrupt crash/exit:
 * - sdmc:/atmosphere/vgc_cache/_nxconv_probe.nca (when include_sd)
 * - *.xci.tmp and *.xc<N>.tmp inside <SD>/games/ and/or <USB>/games/
 * Returns the number of deleted files and writes reclaimed bytes to out_freed_bytes (if non-NULL). */
u32 storage_cleanup_orphaned_temps(bool include_sd, bool include_usb, u64 *out_freed_bytes);

/* Flushes filesystem metadata (triggering fs.mitm USB state rescan when dest is USB) and writes
 * sdmc:/config/CardsNX/xci_rescan.flag so HomeNX / SwitchU themes detect newly created/removed XCIs immediately. */
void storage_notify_xci_catalog_changed(StorageDest dest);

/* Formatting helpers matching the UI design (GB/TB/MB). */
void storage_format_size_1dp(u64 bytes, char *out, size_t out_sz);
void storage_format_size_2dp(u64 bytes, char *out, size_t out_sz);
void storage_format_capacity_compact(u64 bytes, char *out, size_t out_sz);

/* Produces a FAT32/exFAT/NTFS-safe base filename (without extension). */
void storage_sanitize_filename(const char *title, u64 title_id, char *out, size_t out_sz);

#ifdef __cplusplus
}
#endif

#endif /* NXGM_STORAGE_H */
