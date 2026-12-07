/*
 * StratosNX-CFW Bootloader - Payload chainloading, OFW launch, and power control
 */
#ifndef _STRATOS_BOOT_ACTIONS_H_
#define _STRATOS_BOOT_ACTIONS_H_

#include <utils/types.h>

/* Track optional peripherals initialized so teardown is always safe. */
void boot_actions_set_hw_flags(bool vic_ready, bool touch_ready);

/* Chainload Atmosphere (fusee.bin). Returns false only if missing/failed. */
bool boot_action_atmosphere(char *err_msg, u32 err_max);

/* Launch Official Firmware (Hekate stock=1 autoboot, fallback REBOOT_BYPASS_FUSES). */
bool boot_action_ofw(char *err_msg, u32 err_max);

/* Launch Hekate Nyx cleanly (bootloader/update.bin or bootloader/payloads/hekate.bin). */
bool boot_action_hekate(char *err_msg, u32 err_max);

/* Clean hardware shutdown (POWER_OFF_RESET). Does not return. */
void boot_action_poweroff(void);

#endif /* _STRATOS_BOOT_ACTIONS_H_ */
