/*
 * StratosNX-CFW Bootloader - Temporary microSD Dock HDMI Debug Logger
 *
 * Writes timestamped diagnostic traces to sdmc:/StratosNX/dock_debug.log
 * with immediate f_sync + f_close on each line so power-off never loses logs.
 *
 * Set DOCK_DEBUG_LOG_ENABLE to 0 to completely disable logging (zero overhead).
 */
#ifndef STRATOS_DOCK_LOG_H
#define STRATOS_DOCK_LOG_H

#include <utils/types.h>

#define DOCK_DEBUG_LOG_ENABLE 0

#if DOCK_DEBUG_LOG_ENABLE

void dock_log_init(bool sd_ok);
void dock_log_printf(const char *fmt, ...);
void dock_log_hex(const char *prefix, const u8 *buf, u32 len);
void dock_log_end(void);

#else

#define dock_log_init(sd_ok)           ((void)(sd_ok))
#define dock_log_printf(...)           ((void)0)
#define dock_log_hex(prefix, buf, len) do { (void)(prefix); (void)(buf); (void)(len); } while (0)
#define dock_log_end()                 ((void)0)

#endif

#endif /* STRATOS_DOCK_LOG_H */
