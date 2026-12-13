/*
 * StratosNX-CFW Bootloader - Payload chainloading, OFW launch, and power control
 */
#include <string.h>
#include <stdlib.h>

#include <display/di.h>
#include <display/vic.h>
#include <input/touch.h>
#include <mem/heap.h>
#include <soc/hw_init.h>
#include <soc/timer.h>
#include <storage/sd.h>
#include <utils/types.h>
#include <utils/util.h>

#include "boot_actions.h"
#include "dock_log.h"
#include "dock_pd.h"
#include "dp_dock.h"
#ifdef STRATOS_STAGE2
#include <soc/irq.h>
#include "bt/bt_manager.h"
#endif

#define EXT_PAYLOAD_DRAM_ADDR 0xC0000000u
#define RCM_PAYLOAD_IRAM_ADDR 0x40010000u
#define RELOC_STUB_IRAM_ADDR  0x4003FE00u
#define MAX_PAYLOAD_SIZE      0x2E000u /* 184 KB: fits cleanly below 0x4003FE00 */

#define HEKATE_BOOT_CFG_OFF   0x94u
#define HEKATE_IPL_VER_OFF    0x118u
#define HEKATE_MAGIC_ICTC     0x43544349u /* "ICTC" */

extern const u8 stratos_reloc_stub_start[];
extern const u8 stratos_reloc_stub_end[];
extern void irq_disable_cpu_irq_exceptions(void);

typedef void (*stratos_reloc_fn_t)(u32 src_dram, u32 dst_iram, u32 aligned_size, u32 entry_iram);

static bool s_vic_ready = false;
static bool s_touch_ready = false;

void boot_actions_set_hw_flags(bool vic_ready, bool touch_ready)
{
	s_vic_ready = vic_ready;
	s_touch_ready = touch_ready;
}

static void _teardown_extra_hw(void)
{
#ifdef STRATOS_STAGE2
	/*
	 * Cleanly sleep paired controllers, send HCI_Disconnect, free IRQ_UARTD,
	 * and cold-reset BCM4356 (BT_RST LOW) BEFORE handing off to Horizon OS.
	 */
	stratos_bt_shutdown();
	irq_end();
#endif

	/* Cleanly shut down Dock HDMI (SOR1/DISPLAY_B/LDO8) and BM92T36 Alt-Mode first. */
	dock_log_end();
	dp_dock_disable();
	dock_pd_shutdown();

	if (s_vic_ready)
	{
		vic_end();
		s_vic_ready = false;
	}
	if (s_touch_ready)
	{
		touch_power_off();
		s_touch_ready = false;
	}
}

static void _set_err(char *err_msg, u32 err_max, const char *msg)
{
	if (!err_msg || err_max == 0)
		return;
	u32 n = strlen(msg);
	if (n >= err_max)
		n = err_max - 1;
	memcpy(err_msg, msg, n);
	err_msg[n] = '\0';
}

/*
 * Find 1-based boot entry index inside bootloader/hekate_ipl.ini
 * that contains "stock=1" (e.g. [Oficial Firmware] = entry 2).
 * Returns 0 if not found.
 */
static u8 _find_hekate_stock_entry(void)
{
	u32 size = 0;
	char *buf = (char *)sd_file_read("bootloader/hekate_ipl.ini", &size);
	if (!buf || size == 0)
	{
		if (buf)
			free(buf);
		return 0;
	}

	char *text = (char *)malloc(size + 1);
	if (!text)
	{
		free(buf);
		return 0;
	}
	memcpy(text, buf, size);
	text[size] = '\0';
	free(buf);

	u8 entry_idx = 0;
	bool in_config = false;
	bool in_entry = false;
	u8 found_idx = 0;

	char *p = text;
	while (*p)
	{
		char *line = p;
		while (*p && *p != '\n' && *p != '\r')
			p++;
		char saved = *p;
		*p = '\0';

		const char *trim = line;
		while (*trim == ' ' || *trim == '\t')
			trim++;

		if (trim[0] == '[')
		{
			if (!strncmp(trim, "[config]", 8))
			{
				in_config = true;
				in_entry = false;
			}
			else
			{
				in_config = false;
				in_entry = true;
				entry_idx++;
			}
		}
		else if (in_entry && !in_config)
		{
			if (!strncmp(trim, "stock", 5))
			{
				const char *v = trim + 5;
				while (*v == ' ' || *v == '\t')
					v++;
				if (*v == '=')
				{
					v++;
					while (*v == ' ' || *v == '\t')
						v++;
					if (*v == '1')
					{
						found_idx = entry_idx;
						break;
					}
				}
			}
		}

		if (!saved)
			break;
		p++;
		if (saved == '\r' && *p == '\n')
			p++;
	}

	free(text);
	return found_idx;
}

static bool _chainload_payload(const char *path, const boot_cfg_t *patch_cfg,
                               bool clear_hekate_cfg, char *err_msg, u32 err_max)
{
	u32 size = 0;
	void *buf = sd_file_read(path, &size);
	if (!buf || size < 0x200)
	{
		if (buf)
			free(buf);
		_set_err(err_msg, err_max, "Payload missing on SD");
		return false;
	}

	if (size > MAX_PAYLOAD_SIZE)
	{
		free(buf);
		_set_err(err_msg, err_max, "Payload exceeds IRAM limit");
		return false;
	}

	u32 aligned_size = ALIGN(size, 0x10);
	u8 *dram_dst = (u8 *)EXT_PAYLOAD_DRAM_ADDR;
	memset(dram_dst, 0, aligned_size);
	memcpy(dram_dst, buf, size);
	free(buf);

	/* Patch or clear Hekate boot_cfg_t if target is a valid Hekate payload */
	if (size > (HEKATE_IPL_VER_OFF + 4))
	{
		u32 magic = *(u32 *)(dram_dst + HEKATE_IPL_VER_OFF);
		if (magic == HEKATE_MAGIC_ICTC)
		{
			if (patch_cfg)
				memcpy(dram_dst + HEKATE_BOOT_CFG_OFF, patch_cfg, sizeof(boot_cfg_t));
			else if (clear_hekate_cfg)
				memset(dram_dst + HEKATE_BOOT_CFG_OFF, 0, sizeof(boot_cfg_t));
		}
	}

	/* Graceful visual fade-out + complete peripheral shutdown BEFORE writing IRAM stub */
	display_backlight_brightness(0, 1000);
	_teardown_extra_hw();
	sd_end();
	irq_disable_cpu_irq_exceptions();
	hw_deinit(false);

	/* Stage position-independent ARM relocator stub in uncached IRAM after MMU & IRQs are off */
	u32 stub_sz = (u32)(stratos_reloc_stub_end - stratos_reloc_stub_start);
	memcpy((void *)RELOC_STUB_IRAM_ADDR, stratos_reloc_stub_start, stub_sz);

	/* Relocate from DRAM to 0x40010000 and jump! Does not return. */
	stratos_reloc_fn_t jump = (stratos_reloc_fn_t)RELOC_STUB_IRAM_ADDR;
	jump(EXT_PAYLOAD_DRAM_ADDR, RCM_PAYLOAD_IRAM_ADDR, aligned_size, RCM_PAYLOAD_IRAM_ADDR);

	return true;
}

bool boot_action_atmosphere(char *err_msg, u32 err_max)
{
	if (_chainload_payload("bootloader/payloads/fusee.bin", NULL, false, err_msg, err_max))
		return true;
	if (_chainload_payload("atmosphere/fusee.bin", NULL, false, err_msg, err_max))
		return true;

	_set_err(err_msg, err_max, "Missing: bootloader/payloads/fusee.bin");
	return false;
}

bool boot_action_ofw(char *err_msg, u32 err_max)
{
	/* Prefer Hekate stock=1 entry (works on all Mariko/Erista/OLED modchips & preserves fuses). */
	u8 stock_idx = _find_hekate_stock_entry();
	if (stock_idx > 0)
	{
		boot_cfg_t cfg;
		memset(&cfg, 0, sizeof(cfg));
		cfg.boot_cfg      = BOOT_CFG_AUTOBOOT_EN | BOOT_CFG_FROM_LAUNCH;
		cfg.autoboot      = stock_idx;
		cfg.autoboot_list = 0;

		if (_chainload_payload("bootloader/update.bin", &cfg, false, err_msg, err_max))
			return true;
		if (_chainload_payload("bootloader/payloads/hekate.bin", &cfg, false, err_msg, err_max))
			return true;
	}

	/* Fallback: direct hardware OFW reboot bypassing fuse burning. */
	display_backlight_brightness(0, 1000);
	_teardown_extra_hw();
	power_set_state(REBOOT_BYPASS_FUSES);
	return true;
}

bool boot_action_hekate(char *err_msg, u32 err_max)
{
	if (_chainload_payload("bootloader/update.bin", NULL, true, err_msg, err_max))
		return true;
	if (_chainload_payload("bootloader/payloads/hekate.bin", NULL, true, err_msg, err_max))
		return true;

	_set_err(err_msg, err_max, "Missing: bootloader/update.bin or hekate.bin");
	return false;
}

void boot_action_poweroff(void)
{
	display_backlight_brightness(0, 2000);
	_teardown_extra_hw();
	power_set_state(POWER_OFF_RESET);
}
