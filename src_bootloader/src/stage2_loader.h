/*
 * StratosNX-CFW Bootloader - Stage 1 -> Stage 2 DRAM Loader
 * License: GNU GPLv2
 */
#ifndef _STRATOS_STAGE2_LOADER_H_
#define _STRATOS_STAGE2_LOADER_H_

#include <utils/types.h>

/*
 * Attempt to load, CRC32-verify, and launch StratosNX/bootmenu.bin in DRAM
 * at STAGE2_LOAD_ADDR (0x81000000).
 *
 * Returns false (allowing seamless fallback to the built-in Stage 1 menu) if:
 *  - SD card is not mounted
 *  - User holds VOL+ at boot (Safe Mode override)
 *  - Stage 2 file is missing, malformed, out-of-bounds, or fails CRC32
 *
 * Does not return on success.
 */
bool stage2_try_launch(bool sd_ok, bool is_mariko, u32 stage1_version);

#endif /* _STRATOS_STAGE2_LOADER_H_ */
