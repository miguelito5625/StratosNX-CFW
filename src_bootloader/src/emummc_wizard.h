/*
 * StratosNX-CFW Bootloader - Interactive Touch + Button emuMMC Creation Wizard
 */
#ifndef _STRATOS_EMUMMC_WIZARD_H_
#define _STRATOS_EMUMMC_WIZARD_H_

#include <utils/types.h>
#include "emummc_cfg.h"

/*
 * Runs the interactive "emuMMC not found -> Select partition -> Create & Enable" wizard.
 * Returns true if a new emuMMC was successfully created and enabled (emummc state reloaded).
 */
bool emummc_wizard_run(stratos_emummc_state_t *emummc,
                       bool touch_ok, int *batt_pct, bool *charging);

#endif /* _STRATOS_EMUMMC_WIZARD_H_ */
