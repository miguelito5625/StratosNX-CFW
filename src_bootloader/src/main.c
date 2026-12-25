/*
 * StratosNX-CFW Bootloader (v2.64)
 * Custom Nintendo Switch bare-metal bootloader built on Hekate v6.5.5 BDK.
 * Supports Erista (T210), Mariko V2 / Lite (T210B01), and OLED (Aula).
 */
#include <string.h>
#include <stdlib.h>

#include <bdk.h>

#include "boot_actions.h"
#include "dock_log.h"
#include "dock_pd.h"
#include "dp_dock.h"
#include "emummc_cfg.h"
#include "emummc_wizard.h"
#include "stage2_loader.h"
#include "ui.h"

/* Bootloader metadata sections expected by link.ld */
boot_cfg_t __attribute__((section("._boot_cfg"))) b_cfg;
const volatile ipl_ver_meta_t __attribute__((section("._ipl_version"))) ipl_ver = {
	.magic             = 0x584E5453u, /* "STNX" */
	.version           = ('2') | ('6' << 8) | ('4' << 16) | ('0' << 24),
	.rcfg.rsvd_flags   = 0,
	.rcfg.bclk_t210    = BPMP_CLK_LOWER_BOOST,
	.rcfg.bclk_t210b01 = BPMP_CLK_DEFAULT_BOOST
};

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
	/* BQ24193 ChargeStatus: 1 = pre-charge, 2 = fast-charge */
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
			*toast_until = get_tmr_ms() + 2600;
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
			*toast_until = get_tmr_ms() + 2200;
		}
		else
		{
			/* Re-verify emuMMC presence before enabling; launch creation wizard if absent. */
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
				*toast_until = get_tmr_ms() + 2200;
			}
			else
			{
				ran_modal = true;
				if (emummc_wizard_run(emummc, touch_ok, batt_pct, charging))
				{
					strcpy(toast, "emuMMC creada y habilitada (ON)");
					*toast_col = 0xFF34FF6B;
					*toast_until = get_tmr_ms() + 3000;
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
		msleep(120);
		if (!boot_action_atmosphere(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000;
		}
		break;

	case UI_ITEM_OFW:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          "Launching Official Firmware...",
		          0xFFFF3B30);
		msleep(120);
		if (!boot_action_ofw(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000;
		}
		break;

	case UI_ITEM_HEKATE:
		ui_render(emummc, *batt_pct, *charging, item, item,
		          "Launching Hekate...",
		          0xFFE040FB);
		msleep(120);
		if (!boot_action_hekate(err, sizeof(err)))
		{
			strncpy(toast, err, toast_max - 1);
			toast[toast_max - 1] = '\0';
			*toast_col = 0xFFFF3B30;
			*toast_until = get_tmr_ms() + 3000;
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

void ipl_main(void)
{
	/* Full Tegra X1 / X1+ hardware init (compatible with Mariko V2 & Erista). */
	hw_init();

	/* Pivot stack safely right below IPL_LOAD_ADDR. */
	pivot_stack(IPL_LOAD_ADDR);

	/* Initialize DRAM heap (256 MB at 0x82000000). */
	heap_init((void *)IPL_HEAP_START);

	/* Enable battery charger & prep RTC (stops stray HOS shutdown alarm). */
	bq24193_enable_charger();
	max77620_rtc_prep_read();
	(void)i2c_recv_byte(I2C_5, MAX77620_RTC_I2C_ADDR, MAX77620_RTC_RTCINT_REG);
	max77620_rtc_stop_alarm();

	/* Boost BPMP clock for snappy SD reads and UI rendering. */
	bool is_mariko = (hw_get_chip_id() == GP_HIDREV_MAJOR_T210B01);
	bpmp_clk_rate_set(is_mariko ? BPMP_CLK_DEFAULT_BOOST : BPMP_CLK_LOWER_BOOST);

	/* Mount microSD card. */
	bool sd_ok = (sd_mount() == 0);
	dock_log_init(sd_ok);
	dock_log_printf("BOOT: chip=0x%02X is_mariko=%u hw_type=%u sd_ok=%u",
	                hw_get_chip_id(), is_mariko ? 1u : 0u, fuse_read_hw_type(), sd_ok ? 1u : 0u);

	/* Emergency shortcut: holding VOL- at power-on boots directly into Hekate. */
	if (sd_ok && btn_read_vol() == BTN_VOL_DOWN)
	{
		char dummy[32];
		boot_action_hekate(dummy, sizeof(dummy));
	}

	/*
	 * Two-stage DRAM architecture: try loading StratosNX/bootmenu.bin at 0x81000000.
	 * If missing, invalid CRC32, or VOL+ (Safe Mode) is held, seamlessly fall back
	 * to the built-in Stage 1 Boot Menu below.
	 */
	(void)stage2_try_launch(sd_ok, is_mariko, ipl_ver.version);

	/* Fallback Stage 1 Boot Menu: initialize display panel now. */
	display_init();

	/* Initialize backlight PWM (starts at 0 until first frame is ready). */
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

	/* Render first frame off-screen, switch window A to VIC, and fade backlight in smoothly. */
	ui_show_initial(&emummc, batt_pct, charging);
	display_backlight_brightness(100, 200);

	/* Initialize USB-C PD Alt-Mode driver for Switch Dock HDMI output (no-op on Switch Lite). */
	bool dock_pd_ok      = dock_pd_init();
	dock_log_printf("MAIN: touch_ok=%u vic_ok=%u dock_pd_ok=%u",
	                touch_ok ? 1u : 0u, vic_ok ? 1u : 0u, dock_pd_ok ? 1u : 0u);
	u32  last_dock_ms    = 0;
	u32  next_dp_retry   = 0;
	u32  dp_retry_count  = 0;

	/* Interactive state */
	ui_item_t focused      = UI_ITEM_NONE;
	ui_item_t touch_down   = UI_ITEM_NONE;
	bool      touch_active = false;
	u8        prev_btn     = btn_read();
	u32       pwr_hold_t0  = 0;
	bool      pwr_holding  = false;

	char toast[96];
	toast[0] = '\0';
	u32  toast_col   = 0xFF38EEFF;
	u32  toast_until = 0;

	if (!sd_ok)
	{
		strcpy(toast, "microSD not mounted! Check SD card.");
		toast_col   = 0xFFFF3B30;
		toast_until = get_tmr_ms() + 60000;
		ui_render(&emummc, batt_pct, charging, focused, UI_ITEM_NONE, toast, toast_col);
	}

	u32 last_batt_ms   = get_tmr_ms();
	u32 last_active_ms = get_tmr_ms();
	bool dimmed        = false;
	touch_event_t tev;
	memset(&tev, 0, sizeof(tev));

	/* Main 60Hz interactive loop */
	while (true)
	{
		u32 now = get_tmr_ms();
		bool dirty = false;

		/* Expire temporary status toast */
		if (toast[0] && toast_until && (s32)(now - toast_until) >= 0)
		{
			toast[0] = '\0';
			toast_until = 0;
			dirty = true;
		}

		/* Poll touchscreen events */
		if (touch_ok)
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
						/* Finger dragged outside original target: cancel press highlight */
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
							last_active_ms = get_tmr_ms();
						}
						dirty = true;
					}
				}
			}
		}

		/* Poll hardware buttons (VOL+ / VOL- / POWER) */
		u8 cur_btn = btn_read();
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
			if (now - pwr_hold_t0 >= 1800)
			{
				ui_render(&emummc, batt_pct, charging, focused, UI_ITEM_NONE,
				          "Powering off...", 0xFFFF3B30);
				msleep(180);
				boot_action_poweroff();
			}
		}
		if (released_edge & BTN_POWER)
		{
			if (pwr_holding && (now - pwr_hold_t0 < 1200))
			{
				ui_item_t target = (focused == UI_ITEM_NONE) ? UI_ITEM_ATMOSPHERE : focused;
				if (_activate_item(target, &emummc, touch_ok, &batt_pct, &charging,
				                   toast, sizeof(toast), &toast_col, &toast_until))
				{
					prev_btn = btn_read();
					touch_active = false;
					touch_down = UI_ITEM_NONE;
					last_active_ms = get_tmr_ms();
				}
				dirty = true;
			}
			pwr_holding = false;
		}

		/* Poll USB-C PD & manage Dock HDMI output (non-blocking, supports hot-plug). */
		if (dock_pd_ok && (now - last_dock_ms >= 30u))
		{
			last_dock_ms = now;
			dock_pd_poll();

			if (dp_dock_is_active())
			{
				if (!dock_pd_is_dp_ready() || !dp_dock_check_hpd())
				{
					dock_log_printf("MAIN: Dock HDMI lost pd_ready=%u hpd=%u -> disabling",
					                dock_pd_is_dp_ready() ? 1u : 0u,
					                dp_dock_check_hpd() ? 1u : 0u);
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
				if (dp_retry_count < 3u && (s32)(now - next_dp_retry) >= 0)
				{
					dock_log_printf("MAIN: invoking dp_dock_enable(lanes=%u) attempt=%u",
					                dock_pd_get_lanes(), dp_retry_count + 1u);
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
						dock_log_printf("MAIN: dp_dock_enable failed (retry=%u/3)", dp_retry_count);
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

		/* Refresh live battery telemetry every 3 seconds */
		if (now - last_batt_ms >= 3000)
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

		/* Gentle screen dim after 90 seconds of inactivity (saves OLED/LCD) */
		if (!dimmed && (now - last_active_ms >= 90000))
		{
			display_backlight_brightness(25, 1000);
			dimmed = true;
		}

		if (dirty)
		{
			ui_render(&emummc, batt_pct, charging, focused, touch_down,
			          toast[0] ? toast : NULL, toast_col);
		}

		msleep(16);
	}
}
