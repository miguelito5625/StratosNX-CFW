/*
 * StratosNX-CFW Stage 2 - Unified Navigation & Hold-to-Repeat Input Layer
 *
 * Combines Bluetooth controller navigation (BT_NAV_*) with physical console
 * buttons while preserving touchscreen & VOL+/VOL-/POWER behavior.
 * Supports initial delay + repeat rate for held directions and 2D spatial
 * navigation across the StratosNX Boot Menu tiles.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BOOT_INPUT_H_
#define _STRATOS_BOOT_INPUT_H_

#include "bt/bt_types.h"

#include "bt/bt_nx_hid.h"

#define BOOT_NAV_REPEAT_DELAY_MS    380u
#define BOOT_NAV_REPEAT_INTERVAL_MS 130u

/* Matches ui_item_t values cleanly without requiring BDK headers for host tests */
#define BOOT_MENU_NONE       (-1)
#define BOOT_MENU_ATMOSPHERE (0)
#define BOOT_MENU_OFW        (1)
#define BOOT_MENU_HEKATE     (2)
#define BOOT_MENU_EMUMMC     (3)
#define BOOT_MENU_POWEROFF   (4)
#define BOOT_MENU_COUNT      (5)

typedef struct _boot_input_state_t
{
	uint32_t prev_bt_mask;
	uint32_t held_dir;         /* Currently repeating direction bit (BT_NAV_UP/DOWN/LEFT/RIGHT) */
	uint32_t next_repeat_ms;
} boot_input_state_t;

typedef struct _boot_input_events_t
{
	uint32_t nav_pulse;        /* Edge + repeat pulses for UP/DOWN/LEFT/RIGHT */
	uint32_t confirm_pressed;  /* Rising edge of BT_NAV_CONFIRM */
	uint32_t back_pressed;     /* Rising edge of BT_NAV_BACK */
	uint32_t home_pressed;     /* Rising edge of BT_NAV_HOME */
	bool     any_active;       /* True if any BT input is currently held */
} boot_input_events_t;

void boot_input_reset(boot_input_state_t *st, uint32_t current_bt_mask, uint32_t now_ms);

/* Update state machine with latest BT_NAV_* mask and monotonic millisecond timestamp. */
void boot_input_update(boot_input_state_t *st, uint32_t cur_bt_mask, uint32_t now_ms,
                       boot_input_events_t *out_ev);

/* 2D spatial navigation across StratosNX main menu (Atmosphere / OFW / Hekate / emuMMC). */
int boot_nav_move_main(int focused, uint32_t dir_pulse);

/* Linear navigation across enabled controls inside emuMMC wizard modals. */
int boot_nav_move_modal(int focused, const bool *enabled, int count, uint32_t dir_pulse);

#endif /* _STRATOS_BOOT_INPUT_H_ */
