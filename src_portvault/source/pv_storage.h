#pragma once

#include "pv_types.h"

/* Initialize storage backends (StratosNX fs.mitm native USB + @SdRaw:/, or libusbhsfs fallback) */
bool pv_storage_init(void);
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

/* Scan microSD (/switch) and active USB (<usbX>:/switch or <umsX>:/switch) with filter & live progress */
void pv_storage_scan_sd(PvStoragePane *sd_pane, PvFilterMode filter, PvScanStatus *progress);
void pv_storage_scan_usb(PvStoragePane *usb_pane, u32 usb_idx, PvFilterMode filter, PvScanStatus *progress);

/* Mark cross-presence (exists_on_other) between both panes */
void pv_storage_cross_check(PvStoragePane *sd_pane, PvStoragePane *usb_pane);

/* Format byte count into human-readable string (e.g. "342.5 MB", "1.84 GB") */
void pv_format_bytes(u64 bytes, char *out, size_t out_size);
