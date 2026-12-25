/*
 * StratosNX-CFW Stage 2 - Unified Navigation & Hold-to-Repeat Input Layer
 * License: GNU GPLv2
 */
#include <string.h>

#include "boot_input.h"

#define BT_NAV_DIRS (BT_NAV_UP | BT_NAV_DOWN | BT_NAV_LEFT | BT_NAV_RIGHT)

void boot_input_reset(boot_input_state_t *st, uint32_t current_bt_mask, uint32_t now_ms)
{
	if (!st)
		return;
	st->prev_bt_mask   = current_bt_mask;
	st->held_dir       = 0;
	st->next_repeat_ms = now_ms + BOOT_NAV_REPEAT_DELAY_MS;
}

void boot_input_update(boot_input_state_t *st, uint32_t cur_bt_mask, uint32_t now_ms,
                       boot_input_events_t *out_ev)
{
	if (!st || !out_ev)
		return;

	memset(out_ev, 0, sizeof(*out_ev));

	uint32_t rising = cur_bt_mask & ~st->prev_bt_mask;
	st->prev_bt_mask = cur_bt_mask;

	out_ev->any_active      = (cur_bt_mask != 0);
	out_ev->confirm_pressed = (rising & BT_NAV_CONFIRM) ? 1u : 0u;
	out_ev->back_pressed    = (rising & BT_NAV_BACK)    ? 1u : 0u;
	out_ev->home_pressed    = (rising & BT_NAV_HOME)    ? 1u : 0u;

	uint32_t cur_dirs    = cur_bt_mask & BT_NAV_DIRS;
	uint32_t rising_dirs = rising & BT_NAV_DIRS;

	if (rising_dirs)
	{
		/* Immediate pulse on newly pressed direction */
		out_ev->nav_pulse = rising_dirs;
		/* Track single dominant direction for clean hold-to-repeat */
		if (rising_dirs & BT_NAV_UP)         st->held_dir = BT_NAV_UP;
		else if (rising_dirs & BT_NAV_DOWN)  st->held_dir = BT_NAV_DOWN;
		else if (rising_dirs & BT_NAV_LEFT)  st->held_dir = BT_NAV_LEFT;
		else if (rising_dirs & BT_NAV_RIGHT) st->held_dir = BT_NAV_RIGHT;
		st->next_repeat_ms = now_ms + BOOT_NAV_REPEAT_DELAY_MS;
	}
	else if (st->held_dir && (cur_dirs & st->held_dir))
	{
		if ((int32_t)(now_ms - st->next_repeat_ms) >= 0)
		{
			out_ev->nav_pulse  = st->held_dir;
			st->next_repeat_ms = now_ms + BOOT_NAV_REPEAT_INTERVAL_MS;
		}
	}
	else
	{
		st->held_dir = 0;
	}
}

int boot_nav_move_main(int focused, uint32_t dir_pulse)
{
	if (!dir_pulse)
		return focused;

	if (focused < 0 || focused >= BOOT_MENU_COUNT)
	{
		if (dir_pulse & BT_NAV_UP)    return BOOT_MENU_EMUMMC;
		if (dir_pulse & BT_NAV_DOWN)  return BOOT_MENU_POWEROFF;
		if (dir_pulse & BT_NAV_RIGHT) return BOOT_MENU_OFW;
		if (dir_pulse & BT_NAV_LEFT)  return BOOT_MENU_HEKATE;
		return BOOT_MENU_ATMOSPHERE;
	}

	if (dir_pulse & BT_NAV_RIGHT)
	{
		switch (focused)
		{
		case BOOT_MENU_ATMOSPHERE: return BOOT_MENU_OFW;
		case BOOT_MENU_OFW:        return BOOT_MENU_HEKATE;
		case BOOT_MENU_HEKATE:     return BOOT_MENU_ATMOSPHERE;
		case BOOT_MENU_EMUMMC:     return BOOT_MENU_HEKATE;
		case BOOT_MENU_POWEROFF:   return BOOT_MENU_HEKATE;
		default:                   return BOOT_MENU_ATMOSPHERE;
		}
	}

	if (dir_pulse & BT_NAV_LEFT)
	{
		switch (focused)
		{
		case BOOT_MENU_ATMOSPHERE: return BOOT_MENU_HEKATE;
		case BOOT_MENU_OFW:        return BOOT_MENU_ATMOSPHERE;
		case BOOT_MENU_HEKATE:     return BOOT_MENU_OFW;
		case BOOT_MENU_EMUMMC:     return BOOT_MENU_ATMOSPHERE;
		case BOOT_MENU_POWEROFF:   return BOOT_MENU_ATMOSPHERE;
		default:                   return BOOT_MENU_ATMOSPHERE;
		}
	}

	if (dir_pulse & BT_NAV_UP)
	{
		if (focused == BOOT_MENU_POWEROFF)
			return BOOT_MENU_OFW;
		if (focused == BOOT_MENU_EMUMMC)
			return BOOT_MENU_POWEROFF;
		return BOOT_MENU_EMUMMC;
	}

	if (dir_pulse & BT_NAV_DOWN)
	{
		if (focused == BOOT_MENU_EMUMMC)
			return BOOT_MENU_OFW;
		if (focused == BOOT_MENU_POWEROFF)
			return BOOT_MENU_EMUMMC;
		return BOOT_MENU_POWEROFF;
	}

	return focused;
}

int boot_nav_move_modal(int focused, const bool *enabled, int count, uint32_t dir_pulse)
{
	if (!enabled || count <= 0 || !dir_pulse)
		return focused;

	if (dir_pulse & (BT_NAV_UP | BT_NAV_LEFT))
	{
		for (int step = 1; step <= count; step++)
		{
			int cand = (focused < 0) ? (count - step) : ((focused + count - step) % count);
			if (enabled[cand])
				return cand;
		}
	}
	else if (dir_pulse & (BT_NAV_DOWN | BT_NAV_RIGHT))
	{
		for (int step = 1; step <= count; step++)
		{
			int cand = (focused < 0) ? (step - 1) : ((focused + step) % count);
			if (enabled[cand])
				return cand;
		}
	}

	return focused;
}
