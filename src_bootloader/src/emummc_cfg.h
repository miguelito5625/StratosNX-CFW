/*
 * StratosNX-CFW Bootloader - emuMMC/emummc.ini reader & safe toggle writer
 */
#ifndef _STRATOS_EMUMMC_CFG_H_
#define _STRATOS_EMUMMC_CFG_H_

#include <utils/types.h>

typedef struct _stratos_emummc_state_t
{
	bool exists;
	bool enabled;
	char path[96];
} stratos_emummc_state_t;

/* Reads sd:/emuMMC/emummc.ini and populates state. */
bool emummc_cfg_load(stratos_emummc_state_t *st);

/* Updates ONLY enabled=0/1 inside sd:/emuMMC/emummc.ini preserving all other keys. */
bool emummc_cfg_set_enabled(stratos_emummc_state_t *st, bool enable);

#endif /* _STRATOS_EMUMMC_CFG_H_ */
