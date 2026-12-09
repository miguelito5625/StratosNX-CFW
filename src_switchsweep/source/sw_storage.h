#pragma once

#include "sw_types.h"

bool sw_storage_init(void);
void sw_storage_exit(void);
void sw_storage_sync_mounts(void);
bool sw_storage_poll_usb_changed(void);
bool sw_storage_has_raw_sd(void);

void sw_storage_scan_all(SwCatalog *cat, SwScanStatus *progress);
void sw_format_bytes(u64 bytes, char *out, size_t out_size);

/* Background deletion engine */
void sw_delete_init(SwDeleteState *st);
void sw_delete_exit(SwDeleteState *st);
bool sw_delete_start(SwDeleteState *st, const SwAppEntry *app);
bool sw_delete_is_running(SwDeleteState *st);
void sw_delete_join_if_done(SwDeleteState *st);
