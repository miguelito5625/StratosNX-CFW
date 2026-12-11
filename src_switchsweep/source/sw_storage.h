#pragma once

#include "sw_types.h"

/* Lightweight early init (mutexes only, zero main-thread blocking I/O) */
void sw_storage_init_early(void);

/* Heavy backend init (mounts @SdRaw:/, USB volumes, loads NACP/icon cache) on worker thread */
bool sw_storage_init_backends(void);
bool sw_storage_is_inited(void);
void sw_storage_exit(void);

void sw_storage_sync_mounts(void);
bool sw_storage_poll_usb_changed(void);
bool sw_storage_has_raw_sd(void);

/* Fast native FsDir batched per-side scans (safe to run SD and USB in parallel!) */
void sw_storage_scan_sd(SwSideCatalog *sd_out, bool bypass_meta_cache, SwScanStatus *progress);
void sw_storage_scan_usb(SwSideCatalog *usb_out, bool bypass_meta_cache, SwScanStatus *progress);

/* Combine live SD and USB side catalogs into unified SwCatalog (instant in-RAM merge) */
void sw_storage_merge_catalogs(SwCatalog *dst, const SwSideCatalog *sd_cat, const SwSideCatalog *usb_cat);

/* Persist updated NACP/icon cache to microSD once after parallel scan joins */
void sw_storage_flush_meta_cache(void);

void sw_format_bytes(u64 bytes, char *out, size_t out_size);

/* Background deletion engine */
void sw_delete_init(SwDeleteState *st);
void sw_delete_exit(SwDeleteState *st);
bool sw_delete_start(SwDeleteState *st, const SwAppEntry *app);
bool sw_delete_is_running(SwDeleteState *st);
void sw_delete_join_if_done(SwDeleteState *st);
