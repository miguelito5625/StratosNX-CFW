#pragma once

#include "pv_types.h"

/* Initialize libusbhsfs & internal USB device state */
bool pv_storage_init(void);
void pv_storage_exit(void);

/* Check if USB device list changed since last acknowledged */
bool pv_storage_poll_usb_changed(void);

/* USB device queries */
u32  pv_storage_get_usb_count(void);
bool pv_storage_get_usb_device(u32 index, UsbHsFsDevice *out);
bool pv_storage_eject_usb(u32 index);

/* Check if an entry name or NACP title is a protected CFW/system app */
bool pv_is_protected_app(const char *entry_name, const char *nacp_title);

/* Scan microSD (/switch) and active USB (<umsX>:/switch) with filter */
void pv_storage_scan_sd(PvStoragePane *sd_pane, PvFilterMode filter);
void pv_storage_scan_usb(PvStoragePane *usb_pane, u32 usb_idx, PvFilterMode filter);

/* Mark cross-presence (exists_on_other) between both panes */
void pv_storage_cross_check(PvStoragePane *sd_pane, PvStoragePane *usb_pane);

/* Format byte count into human-readable string (e.g. "342.5 MB", "1.84 GB") */
void pv_format_bytes(u64 bytes, char *out, size_t out_size);
