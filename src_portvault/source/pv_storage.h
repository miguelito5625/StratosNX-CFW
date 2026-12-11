#pragma once

#include "pv_types.h"

/* Lightweight early init (mutexes only, zero blocking I/O on main thread) */
void pv_storage_init_early(void);

/* Heavy backend init (mounts @SdRaw:/, StratosNX USB or libusbhsfs, loads NACP/icon cache).
 * Safe to call from the background scan worker thread so frame 1 renders immediately! */
bool pv_storage_init_backends(void);
bool pv_storage_is_inited(void);
void pv_storage_exit(void);

/* Check if USB device list / generation changed since last acknowledged (fast, non-blocking) */
bool pv_storage_poll_usb_changed(void);

/* Storage backend info */
bool pv_storage_is_stratos_mode(void);
bool pv_storage_has_raw_sd(void);
u32  pv_storage_get_usb_count(void);
bool pv_storage_eject_usb(u32 index);

/* Refresh devoptab mounts for StratosNX USB volumes (safe to call from scan thread) */
void pv_storage_sync_mounts(void);

/* Check if an entry name or NACP title is a protected CFW/system app */
bool pv_is_protected_app(const char *entry_name, const char *nacp_title);

/* Fast native FsDir batched scans into unfiltered catalogs (safe to run SD and USB in parallel!) */
void pv_storage_scan_sd_catalog(PvRawCatalog *sd_cat, PvScanStatus *progress);
void pv_storage_scan_usb_catalog(PvRawCatalog *usb_cat, u32 usb_idx, PvScanStatus *progress);

/* Build a filtered PvStoragePane from an in-RAM catalog (instant [-] filter switching + lazy NACP/icon cache) */
void pv_storage_apply_filter(PvRawCatalog *cat, PvStoragePane *out_pane,
                             PvFilterMode filter, bool bypass_meta_cache);

/* Flush updated NACP/icon metadata cache to microSD if dirty (call after parallel scan joins) */
void pv_storage_flush_meta_cache(void);

/* Zero-I/O in-RAM cross-check using catalog top_names */
void pv_storage_cross_check_catalogs(PvStoragePane *sd_pane, const PvRawCatalog *sd_cat,
                                     PvStoragePane *usb_pane, const PvRawCatalog *usb_cat);

/* Format byte count into human-readable string (e.g. "342.5 MB", "1.84 GB") */
void pv_format_bytes(u64 bytes, char *out, size_t out_size);
