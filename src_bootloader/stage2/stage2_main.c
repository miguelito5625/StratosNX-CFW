/*
 * StratosNX-CFW Bootloader - Stage 2 (DRAM 0x81000000) Interactive Boot Menu
 *
 * Executed from DRAM after Stage 1 completes Tegra hw_init(), SDRAM init,
 * BPMP MMU enable, and CRC32 verification of StratosNX/bootmenu.bin.
 *
 * Adds full bare-metal Bluetooth Classic (BR/EDR) controller support
 * (Joy-Con L, Joy-Con R, Dual Joy-Con L+R, Pro Controller) using Atmosphere's
 * external pairing database (sdmc:/atmosphere/bluetooth_devices.db) while
 * preserving 100% compatibility with Touchscreen, VOL+/VOL-/POWER, Dock HDMI,
 * and the RAW emuMMC creation wizard.
 *
 * License: GNU GPLv2
 */
#include <string.h>
#include <stdlib.h>

#include <bdk.h>

#include "boot_actions.h"
#include "boot_input.h"
#include "bt/bt_manager.h"
#include "dock_log.h"
#include "dock_pd.h"
#include "dp_dock.h"
#include "emummc_cfg.h"
#include "emummc_wizard.h"
#include "stage2_abi.h"
#include "ui.h"

extern void pivot_stack(u32 stack_top);

static void _read_battery(int *out_pct, bool *out_charging)
{
	int soc_raw = 0;
	int chg_status = 0;

	max17050_get_property(MAX17050_RepSOC, &soc_raw);
	bq24193_get_property(BQ24193_ChargeStatus, &chg_status);

	int pct = soc_raw >> 8;
	if (pct < 0)   pct = 0;
	if (pct > 100) pct = 100;

	*out_pct = pct;
	*out_charging = (chg_status == 1 || chg_status == 2);
}

static bool _activate_item(ui_item_t item, stratos_emummc_state_t *emummc,
                           bool touch_ok, int *batt_pct, bool *charging,
                           char *toast, u32 toast_max, u32 *toast_col, u32 *toast_until)
{
	char err[96];
	memset(err, 0, sizeof(err));
	bool ran_modal = false;

	switch (item)
	{
	case UI_ITEM_EMUMMC:
		if (!sd_get_card_mounted())
		{
			strcpy(toast, "microSD no montada! Verifica la tarjeta SD.");
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 2600u;
		}
		else if (emummc->exists && emummc->enabled)
		{
			if (emummc_cfg_set_enabled(emummc, false))
			{
				strcpy(toast, "emuMMC OFF (Atmosphere iniciara en sysMMC)");
				*toast_col = 0xFFFF524A;
			}
			else
			{
				strcpy(toast, "Error al guardar emuMMC/emummc.ini");
				*toast_col = 0xFFFF3B30;
			}
			*toast_until = get_tmr_ms() + 2200u;
		}
		else
		{
			if (emummc_cfg_load(emummc) && emummc->exists)
			{
				if (emummc_cfg_set_enabled(emummc, true))
				{
					strcpy(toast, "emuMMC ON");
					if (emummc->path[0])
					{
						u32 cur = strlen(toast);
						if (cur + 3 < toast_max)
						{
							toast[cur++] = ' ';
							toast[cur++] = '(';
							u32 plen = strlen(emummc->path);
							if (cur + plen + 2 > toast_max)
								plen = toast_max - cur - 2;
							memcpy(toast + cur, emummc->path, plen);
							cur += plen;
							toast[cur++] = ')';
							toast[cur] = '\0';
						}
					}
					*toast_col = 0xFF34FF6B;
				}
				else
				{
					strcpy(toast, "Error al guardar emuMMC/emummc.ini");
					*toast_col = 0xFFFF3B30;
				}
				*toast_until = get_tmr_ms() + 2200u;
			}
			else
			{
				ran_modal = true;
				if (emummc_wizard_run(emummc, touch_ok, batt_pct, charging))
				{
					strcpy(toast, "emuMMC creada y habilitada (ON)");
					*toast_col = 0xFF34FF6B;
					*toast_until = get_tmr_ms() + 3000u;
				}
				else
				{
					toast[0] = '\0';
					*toast_until = 0;
				}
			}
		}
		break;

	case UI_ITEM_ATMOSPHERE:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          (emummc->exists && emummc->enabled)
		              ? "Launching Atmosphere (emuMMC)..."
		              : "Launching Atmosphere (sysMMC)...",
		          0xFF38EEFF);
		msleep(100);
		if (!boot_action_atmosphere(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000u;
		}
		break;

	case UI_ITEM_OFW:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          "Launching Official Firmware...",
		          0xFFFF3B30);
		msleep(100);
		if (!boot_action_ofw(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000u;
		}
		break;

	case UI_ITEM_HEKATE:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          "Launching Hekate...",
		          0xFFE040FB);
		msleep(100);
		if (!boot_action_hekate(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000u;
		}
		break;

	case UI_ITEM_POWEROFF:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          "Apagando consola...",
		          0xFFFF3B30);
		msleep(160);
		boot_action_poweroff();
		break;

	default:
		break;
	}

	return ran_modal;
}

static void __attribute__((noinline)) _stage2_run(void)
{
	/* Re-ensure BPMP MMU & HOST1X clock (safe recovery if ever re-entered via excp_reset). */
	bpmp_mmu_enable();
	clock_enable_host1x();

	/* Initialize DRAM heap (256 MiB at 0x82000000; Stage 1 never overlaps this). */
	heap_init((void *)IPL_HEAP_START);

	/* Sync BDK's BPMP clock tracker with live PLL already boosted by Stage 1. */
	bpmp_clk_rate_get();

	/* Validate handoff metadata from Stage 1 (non-fatal if absent on watchdog reset). */
	const stratos_stage1_handoff_t *handoff = (const stratos_stage1_handoff_t *)STAGE2_HANDOFF_ADDR;
	bool handoff_ok = (handoff->magic == STAGE1_HANDOFF_MAGIC &&
	                   handoff->version == STAGE1_HANDOFF_VERSION);
	(void)handoff_ok;

	/* Mount microSD cleanly with Stage 2's own SDMMC/FatFS state. */
	bool sd_ok = (sd_mount() == 0);
	dock_log_init(sd_ok);
	dock_log_printf("STAGE2: started at 0x%08X handoff=%u chip=0x%02X hw=%u sd_ok=%u",
	                STAGE2_LOAD_ADDR, handoff_ok ? 1u : 0u,
	                hw_get_chip_id(), fuse_read_hw_type(), sd_ok ? 1u : 0u);

	/* Initialize display panel & backlight PWM (0 until first frame is ready). */
	display_init();
	display_backlight_pwm_init();
	display_backlight_brightness(0, 0);

	/* Initialize touchscreen controller. */
	bool touch_ok = (touch_power_on() == 0);

	/* Initialize 1280x720 VIC-rotated landscape UI & load BMP assets. */
	bool vic_ok = ui_init(sd_ok);
	boot_actions_set_hw_flags(vic_ok, touch_ok);

	/* Load emuMMC/emummc.ini state & initial battery telemetry. */
	stratos_emummc_state_t emummc;
	memset(&emummc, 0, sizeof(emummc));
	if (sd_ok)
		emummc_cfg_load(&emummc);

	int batt_pct = 100;
	bool charging = false;
	_read_battery(&batt_pct, &charging);

	/*
	 * Arm non-blocking Bluetooth Classic (BR/EDR) bring-up (0 ms: defers SD reads,
	 * BCM4356 power-on, PatchRAM upload, and HCI setup to the interactive loop).
	 * Done BEFORE ui_show_initial() so frame 0 already renders the "BT: INIT..." badge.
	 */
	bool bt_ok = stratos_bt_init_async(sd_ok);

	/* Present first frame immediately with zero Bluetooth or Dock PD delay! */
	ui_show_initial(&emummc, batt_pct, charging);
	display_backlight_brightness(100, 200);

	/* Start non-blocking USB-C PD Alt-Mode probe (~1 ms, settle runs in dock_pd_poll()). */
	bool dock_pd_ok = dock_pd_init();
	dock_log_printf("STAGE2: touch=%u vic=%u dock_pd=%u bt_async=%u (state=%u)",
	                touch_ok ? 1u : 0u, vic_ok ? 1u : 0u,
	                dock_pd_ok ? 1u : 0u, bt_ok ? 1u : 0u, (u32)stratos_bt_get_state());

	u32  last_dock_ms   = 0;
	u32  next_dp_retry  = 0;
	u32  dp_retry_count = 0;

	/* Interactive state */
	ui_item_t          focused       = UI_ITEM_NONE;
	ui_item_t          touch_down    = UI_ITEM_NONE;
	bool               touch_active  = false;
	u8                 prev_btn      = btn_read();
	u32                pwr_hold_t0   = 0;
	bool               pwr_holding   = false;
	bt_mgr_state_t     prev_bt_state = stratos_bt_get_state();
	boot_input_state_t bt_in;
	boot_input_reset(&bt_in, 0, get_tmr_ms());

	char toast[96];
	toast[0] = '\0';
	u32  toast_col   = 0xFF38EEFF;
	u32  toast_until = 0;

	if (!sd_ok)
	{
		strcpy(toast, "microSD not mounted! Check SD card.");
		toast_col   = 0xFFFF3B30;
		toast_until = get_tmr_ms() + 60000u;
		ui_render(&emummc, batt_pct, charging, focused, UI_ITEM_NONE, toast, toast_col);
	}

	u32  last_batt_ms   = get_tmr_ms();
	u32  last_active_ms = get_tmr_ms();
	u32  last_input_ms  = get_tmr_ms();
	bool first_tick     = true;
	bool dimmed         = false;
	touch_event_t tev;
	memset(&tev, 0, sizeof(tev));

	/* Main interactive loop (60 Hz input/UI; sub-ms cooperative BT background pump while init) */
	while (true)
	{
		u32  now           = get_tmr_ms();
		bool dirty         = false;
		bool do_input_tick = first_tick || ((now - last_input_ms) >= 16u);
		if (do_input_tick)
		{
			last_input_ms = now;
			first_tick    = false;
		}

		/* Expire temporary status toast */
		if (toast[0] && toast_until && (s32)(now - toast_until) >= 0)
		{
			toast[0] = '\0';
			toast_until = 0;
			dirty = true;
		}

		/* 1. Poll touchscreen & hardware buttons FIRST (instant 0 ms reaction on frame 0!) */
		if (do_input_tick && touch_ok)
		{
			if (touch_poll(&tev) == 0)
			{
				last_active_ms = now;
				if (dimmed)
				{
					display_backlight_brightness(100, 500);
					dimmed = false;
				}

				if (tev.touch)
				{
					ui_item_t hit = ui_hit_test((int)tev.x, (int)tev.y);
					if (!touch_active)
					{
						touch_active = true;
						touch_down = hit;
						if (hit != UI_ITEM_NONE)
						{
							focused = UI_ITEM_NONE;
							dirty = true;
						}
					}
					else if (touch_down != UI_ITEM_NONE && hit != touch_down)
					{
						touch_down = UI_ITEM_NONE;
						dirty = true;
					}
				}
				else if (touch_active)
				{
					ui_item_t released = touch_down;
					touch_active = false;
					touch_down = UI_ITEM_NONE;
					if (released != UI_ITEM_NONE)
					{
						if (_activate_item(released, &emummc, touch_ok, &batt_pct, &charging,
						                   toast, sizeof(toast), &toast_col, &toast_until))
						{
							prev_btn = btn_read();
							pwr_holding = false;
							if (bt_ok)
							{
								boot_input_reset(&bt_in, stratos_bt_poll(), get_tmr_ms());
								prev_bt_state = stratos_bt_get_state();
							}
							last_active_ms = get_tmr_ms();
						}
						dirty = true;
					}
				}
			}
		}

		/* 2. Poll hardware buttons (VOL+ / VOL- / POWER) at 60 Hz */
		if (do_input_tick)
		{
			u8 cur_btn       = btn_read();
			u8 pressed_edge  = cur_btn & ~prev_btn;
			u8 released_edge = ~cur_btn & prev_btn;
			prev_btn = cur_btn;

			if (cur_btn)
			{
				last_active_ms = now;
				if (dimmed)
				{
					display_backlight_brightness(100, 500);
					dimmed = false;
				}
			}

			if (pressed_edge & BTN_VOL_UP)
			{
				if (focused == UI_ITEM_NONE)
					focused = UI_ITEM_ATMOSPHERE;
				else
					focused = (ui_item_t)((focused + UI_ITEM_COUNT - 1) % UI_ITEM_COUNT);
				dirty = true;
			}
			else if (pressed_edge & BTN_VOL_DOWN)
			{
				if (focused == UI_ITEM_NONE)
					focused = UI_ITEM_ATMOSPHERE;
				else
					focused = (ui_item_t)((focused + 1) % UI_ITEM_COUNT);
				dirty = true;
			}

			if (pressed_edge & BTN_POWER)
			{
				pwr_holding = true;
				pwr_hold_t0 = now;
			}
			if (pwr_holding && (cur_btn & BTN_POWER))
			{
				if (now - pwr_hold_t0 >= 1800u)
				{
					ui_render(&emummc, batt_pct, charging, focused, UI_ITEM_NONE,
					          "Powering off...", 0xFFFF3B30);
					msleep(160);
					boot_action_poweroff();
				}
			}
			if (released_edge & BTN_POWER)
			{
				if (pwr_holding && (now - pwr_hold_t0 < 1200u))
				{
					ui_item_t target = (focused == UI_ITEM_NONE) ? UI_ITEM_ATMOSPHERE : focused;
					if (_activate_item(target, &emummc, touch_ok, &batt_pct, &charging,
					                   toast, sizeof(toast), &toast_col, &toast_until))
					{
						prev_btn     = btn_read();
						touch_active = false;
						touch_down   = UI_ITEM_NONE;
						if (bt_ok)
						{
							boot_input_reset(&bt_in, stratos_bt_poll(), get_tmr_ms());
							prev_bt_state = stratos_bt_get_state();
						}
						last_active_ms = get_tmr_ms();
					}
					dirty = true;
				}
				pwr_holding = false;
			}
		}

		/* 3. Advance non-blocking Bluetooth init / poll connected BT controllers */
		if (bt_ok)
		{
			uint32_t bt_mask = stratos_bt_poll();

			if (stratos_bt_consume_status_changed())
			{
				bt_mgr_state_t st = stratos_bt_get_state();
				if (st == BT_MGR_CONNECTED)
				{
					char label[32];
					stratos_bt_get_hud_label(label, sizeof(label));
					strcpy(toast, label);
					toast_col   = 0xFF34FF6B;
					toast_until = now + 2200u;
					if (focused == UI_ITEM_NONE)
						focused = UI_ITEM_ATMOSPHERE;
				}
				else if (st == BT_MGR_READY && prev_bt_state == BT_MGR_CONNECTED)
				{
					strcpy(toast, "Bluetooth controller disconnected");
					toast_col   = 0xFFFFAA33;
					toast_until = now + 2000u;
				}
				prev_bt_state = st;
				dirty = true;
			}

			if (!stratos_bt_is_initializing())
			{
				boot_input_events_t btev;
				boot_input_update(&bt_in, bt_mask, now, &btev);

				if (btev.any_active)
				{
					last_active_ms = now;
					if (dimmed)
					{
						display_backlight_brightness(100, 500);
						dimmed = false;
					}
				}

				if (btev.nav_pulse)
				{
					int nf = boot_nav_move_main((int)focused, btev.nav_pulse);
					if (nf != (int)focused)
					{
						focused = (ui_item_t)nf;
						dirty = true;
					}
				}

				if (btev.confirm_pressed)
				{
					ui_item_t target = (focused == UI_ITEM_NONE) ? UI_ITEM_ATMOSPHERE : focused;
					if (_activate_item(target, &emummc, touch_ok, &batt_pct, &charging,
					                   toast, sizeof(toast), &toast_col, &toast_until))
					{
						prev_btn     = btn_read();
						touch_active = false;
						touch_down   = UI_ITEM_NONE;
						pwr_holding  = false;
						boot_input_reset(&bt_in, stratos_bt_poll(), get_tmr_ms());
						prev_bt_state = stratos_bt_get_state();
						last_active_ms = get_tmr_ms();
					}
					dirty = true;
				}
				else if (btev.back_pressed)
				{
					if (toast[0])
					{
						toast[0]    = '\0';
						toast_until = 0;
						dirty       = true;
					}
					else if (focused != UI_ITEM_NONE)
					{
						focused = UI_ITEM_NONE;
						dirty   = true;
					}
				}
			}
		}

		/* 4. Poll USB-C PD & manage Dock HDMI output */
		if (dock_pd_ok && (now - last_dock_ms >= 30u))
		{
			last_dock_ms = now;
			dock_pd_poll();

			if (dp_dock_is_active())
			{
				if (!dock_pd_is_dp_ready() || !dp_dock_check_hpd())
				{
					dp_dock_disable();
					dp_retry_count = 0;
					next_dp_retry  = now + 1000u;
					strcpy(toast, "Dock HDMI Disconnected");
					toast_col   = 0xFFFFAA33;
					toast_until = now + 2000u;
					dirty = true;
				}
			}
			else if (dock_pd_is_dp_ready())
			{
				/*
				 * Defer heavy DP SOR1/PLL/LDO8 activation until BCM4356 finishes its
				 * ~3.5s PatchRAM bring-up (matches proven c8e4356 hardware ordering while
				 * keeping touchscreen & physical buttons 100% instant from frame 0).
				 */
				if (!(bt_ok && stratos_bt_is_initializing()) &&
				    dp_retry_count < 3u && (s32)(now - next_dp_retry) >= 0)
				{
					if (dp_dock_enable(dock_pd_get_lanes()))
					{
						dp_retry_count = 0;
						if (focused == UI_ITEM_NONE)
							focused = UI_ITEM_ATMOSPHERE;
						strcpy(toast, "Dock HDMI 720p Active");
						toast_col   = 0xFF38EEFF;
						toast_until = get_tmr_ms() + 3000u;
						dirty = true;
					}
					else
					{
						dp_retry_count++;
						next_dp_retry = get_tmr_ms() + 2000u;
					}
					last_dock_ms = get_tmr_ms();
				}
			}
			else
			{
				dp_retry_count = 0;
				next_dp_retry  = 0;
			}
		}

		/* 5. Refresh live battery telemetry every 3 seconds */
		if (now - last_batt_ms >= 3000u)
		{
			int new_pct = batt_pct;
			bool new_chg = charging;
			_read_battery(&new_pct, &new_chg);
			last_batt_ms = now;
			if (new_pct != batt_pct || new_chg != charging)
			{
				batt_pct = new_pct;
				charging = new_chg;
				dirty = true;
			}
		}

		/* 6. Gentle screen dim after 90 seconds of inactivity */
		if (!dimmed && (now - last_active_ms >= 90000u))
		{
			display_backlight_brightness(25, 1000);
			dimmed = true;
		}

		if (dirty)
		{
			ui_render(&emummc, batt_pct, charging, focused, touch_down,
			          toast[0] ? toast : NULL, toast_col);
		}

		/*
		 * While BCM4356 PatchRAM streams in the background (1 atomic HCD cmd ~18ms per tick),
		 * yield briefly (500 us) so RX Command_Complete arrives cleanly while touch/buttons
		 * continue running at ~55-60 Hz with 0 ms startup freeze.
		 */
		if (bt_ok && stratos_bt_is_initializing())
			usleep(500);
		else
			msleep(16);
	}
}

void ipl_main(void)
{
	/* Pivot stack cleanly BEFORE entering _stage2_run() so its entire frame is below 0x81FFF000. */
	pivot_stack(STAGE2_STACK_TOP);
	_stage2_run();
	while (1)
		;
}
