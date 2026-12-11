/*
 * StratosNX-CFW Bootloader - emuMMC/emummc.ini reader, verifier & safe writer
 */
#ifndef _STRATOS_EMUMMC_CFG_H_
#define _STRATOS_EMUMMC_CFG_H_

#include <utils/types.h>

typedef struct _stratos_emummc_state_t
{
	bool exists;
	bool enabled;
	u8   enabled_val; /* 1..3 for RAW partitions, 1 for file-based */
	u32  sector;      /* Non-zero for RAW partition emuMMC */
	char path[96];
} stratos_emummc_state_t;

/* Reads sd:/emuMMC/emummc.ini, verifies raw GPT or file-based files exist, and populates state. */
bool emummc_cfg_load(stratos_emummc_state_t *st);

/* Updates ONLY enabled=0/1..3 inside sd:/emuMMC/emummc.ini preserving all other keys. */
bool emummc_cfg_set_enabled(stratos_emummc_state_t *st, bool enable);

/* Creates emuMMC/RAW<part_idx>/raw_based and writes Hekate/Atmosphere-compatible emuMMC/emummc.ini. */
bool emummc_cfg_save_raw(u32 part_idx, u32 sector_start, const char *path);

#endif /* _STRATOS_EMUMMC_CFG_H_ */
