/*
 * StratosNX-CFW Stage 2 - High-Level Bluetooth Controller Manager
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_manager.h"

#define BT_MGR_INIT_NONE  0u
#define BT_MGR_INIT_BCM   1u
#define BT_MGR_INIT_HCI   2u

bool bt_manager_begin_from_buffers(bt_manager_t *mgr,
                                   const bt_transport_ops_t *ops, void *ops_ctx,
                                   const uint8_t *db_buf, size_t db_len,
                                   const uint8_t *host_info_buf, size_t host_info_len,
                                   const uint8_t *fallback_bd_addr,
                                   const uint8_t *hcd_buf, size_t hcd_len,
                                   uint32_t target_baud,
                                   bool enable_active_paging)
{
	if (!mgr || !ops)
		return false;

	memset(mgr, 0, sizeof(*mgr));
	mgr->ops                  = ops;
	mgr->ops_ctx              = ops_ctx;
	mgr->enable_active_paging = enable_active_paging;
	mgr->state                = BT_MGR_DISABLED;

	/* 1. Parse Atmosphere bluetooth_devices.db */
	if (!db_buf || db_len < 8u || !bt_db_parse_memory(&mgr->db, db_buf, db_len) || mgr->db.count == 0)
	{
		mgr->state          = BT_MGR_NO_DB;
		mgr->status_changed = true;
		if (ops->log)
			ops->log(ops_ctx, "BT_MGR: No valid paired devices in bluetooth_devices.db");
		return false;
	}

	/* 2. Obtain console BD_ADDR (prefer StratosBTPrep host_info.bin, fallback to CAL0) */
	stratos_bt_host_info_t hinfo;
	if (host_info_buf && bt_db_parse_host_info(&hinfo, host_info_buf, host_info_len) &&
	    (hinfo.flags & STRATOS_BT_HOST_FLAG_BDADDR_VALID))
	{
		bt_db_set_host_bd_addr(&mgr->db, hinfo.bd_addr);
	}
	else if (fallback_bd_addr)
	{
		bt_db_set_host_bd_addr(&mgr->db, fallback_bd_addr);
	}

	if (!mgr->db.host_bd_valid)
	{
		mgr->state          = BT_MGR_NO_HOST_ADDR;
		mgr->status_changed = true;
		if (ops->log)
			ops->log(ops_ctx, "BT_MGR: Console BD_ADDR unavailable (run StratosBTPrep.nro)");
		return false;
	}

	/* 3. Arm non-blocking BCM4356 hardware init + PatchRAM upload state machine */
	if (!bt_bcm4356_async_begin(&mgr->bcm_async, ops, ops_ctx, mgr->db.host_bd_addr,
	                            hcd_buf, hcd_len, target_baud))
	{
		mgr->state          = BT_MGR_HW_FAILED;
		mgr->status_changed = true;
		return false;
	}

	mgr->init_phase     = BT_MGR_INIT_BCM;
	mgr->state          = BT_MGR_INITIALIZING;
	mgr->status_changed = true;
	return true;
}

bool bt_manager_init_from_buffers(bt_manager_t *mgr,
                                  const bt_transport_ops_t *ops, void *ops_ctx,
                                  const uint8_t *db_buf, size_t db_len,
                                  const uint8_t *host_info_buf, size_t host_info_len,
                                  const uint8_t *fallback_bd_addr,
                                  const uint8_t *hcd_buf, size_t hcd_len,
                                  uint32_t target_baud,
                                  bool enable_active_paging)
{
	if (!bt_manager_begin_from_buffers(mgr, ops, ops_ctx,
	                                   db_buf, db_len, host_info_buf, host_info_len,
	                                   fallback_bd_addr, hcd_buf, hcd_len,
	                                   target_baud, enable_active_paging))
		return false;

	while (mgr->state == BT_MGR_INITIALIZING)
	{
		bt_manager_poll(mgr);
		if (mgr->state == BT_MGR_INITIALIZING && ops->sleep_ms)
			ops->sleep_ms(ops_ctx, 1);
	}

	return (mgr->state == BT_MGR_READY || mgr->state == BT_MGR_CONNECTED);
}

uint32_t bt_manager_poll(bt_manager_t *mgr)
{
	if (!mgr)
		return 0;

	if (mgr->state == BT_MGR_INITIALIZING)
	{
		if (mgr->init_phase == BT_MGR_INIT_BCM)
		{
			bt_bcm_step_res_t r = bt_bcm4356_async_step(&mgr->bcm_async);
			if (r == BT_BCM_STEP_BUSY)
				return 0;
			if (r == BT_BCM_STEP_FAILED)
			{
				mgr->init_phase     = BT_MGR_INIT_NONE;
				mgr->state          = BT_MGR_HW_FAILED;
				mgr->status_changed = true;
				if (mgr->ops && mgr->ops->log)
					mgr->ops->log(mgr->ops_ctx, "BT_MGR: BCM4356 hardware init failed -> continuing without BT");
				return 0;
			}

			mgr->bcm = mgr->bcm_async.info;

			/* 4. Bind HID -> L2CAP -> HCI layers and start non-blocking BR/EDR HCI setup */
			bt_nx_hid_init(&mgr->hid, &mgr->l2cap);
			bt_l2cap_hid_cb_t hid_cb;
			bt_nx_hid_get_l2cap_callbacks(&hid_cb);
			bt_l2cap_init(&mgr->l2cap, &mgr->hci, &hid_cb, &mgr->hid);

			bt_hci_callbacks_t hci_cb;
			bt_l2cap_get_hci_callbacks(&hci_cb);

			if (!bt_hci_start_begin(&mgr->hci, mgr->ops, mgr->ops_ctx, &mgr->db,
			                        &hci_cb, &mgr->l2cap, mgr->enable_active_paging))
			{
				bt_bcm4356_shutdown(mgr->ops, mgr->ops_ctx, &mgr->bcm);
				mgr->init_phase     = BT_MGR_INIT_NONE;
				mgr->state          = BT_MGR_HW_FAILED;
				mgr->status_changed = true;
				return 0;
			}
			mgr->init_phase = BT_MGR_INIT_HCI;
		}

		if (mgr->init_phase == BT_MGR_INIT_HCI)
		{
			bt_hci_start_res_t hr = bt_hci_start_step(&mgr->hci);
			if (hr == BT_HCI_START_BUSY)
				return 0;
			if (hr == BT_HCI_START_FAIL)
			{
				bt_bcm4356_shutdown(mgr->ops, mgr->ops_ctx, &mgr->bcm);
				mgr->init_phase     = BT_MGR_INIT_NONE;
				mgr->state          = BT_MGR_HW_FAILED;
				mgr->status_changed = true;
				return 0;
			}

			mgr->init_phase     = BT_MGR_INIT_NONE;
			mgr->state          = BT_MGR_READY;
			mgr->status_changed = true;
			return 0;
		}
		return 0;
	}

	if (mgr->state != BT_MGR_READY && mgr->state != BT_MGR_CONNECTED)
		return 0;

	bt_hci_poll(&mgr->hci);
	bt_l2cap_poll(&mgr->l2cap);
	bt_nx_hid_poll(&mgr->hid);

	uint32_t conn_cnt = bt_nx_hid_connected_count(&mgr->hid);
	if (conn_cnt != mgr->last_conn_count)
	{
		mgr->last_conn_count = conn_cnt;
		mgr->state           = (conn_cnt > 0) ? BT_MGR_CONNECTED : BT_MGR_READY;
		mgr->status_changed  = true;
		if (mgr->ops && mgr->ops->log)
		{
			char hud[32];
			bt_manager_get_hud_label(mgr, hud, sizeof(hud));
			mgr->ops->log(mgr->ops_ctx, hud);
		}
	}

	return bt_nx_hid_get_nav_mask(&mgr->hid);
}

void bt_manager_shutdown(bt_manager_t *mgr)
{
	if (!mgr)
		return;
	if (mgr->state == BT_MGR_INITIALIZING)
	{
		/* Cleanly abort in-progress BCM4356 / HCI bring-up & restore hardware for HOS */
		bt_bcm4356_shutdown(mgr->ops, mgr->ops_ctx, &mgr->bcm);
		mgr->init_phase = BT_MGR_INIT_NONE;
	}
	else if (mgr->state == BT_MGR_READY || mgr->state == BT_MGR_CONNECTED)
	{
		/* 1. Politely tell active Joy-Cons/Pro Controllers to enter sleep (subcmd 0x06 0x00) */
		bt_nx_hid_sleep_all(&mgr->hid);
		if (mgr->ops && mgr->ops->sleep_ms)
			mgr->ops->sleep_ms(mgr->ops_ctx, 20);

		/* 2. Disable Page Scan and send HCI_Disconnect to all active links */
		bt_hci_disconnect_all(&mgr->hci, 120);

		/* 3. Cold hardware reset of BCM4356 (BT_RST LOW, IRQ freed, UART_D clock disabled) */
		bt_bcm4356_shutdown(mgr->ops, mgr->ops_ctx, &mgr->bcm);
	}
	mgr->state           = BT_MGR_DISABLED;
	mgr->init_phase      = BT_MGR_INIT_NONE;
	mgr->last_conn_count = 0;
	mgr->status_changed  = false;
}

bt_mgr_state_t bt_manager_get_state(const bt_manager_t *mgr)
{
	return mgr ? mgr->state : BT_MGR_DISABLED;
}

bool bt_manager_is_initializing(const bt_manager_t *mgr)
{
	return mgr ? (mgr->state == BT_MGR_INITIALIZING) : false;
}

bool bt_manager_consume_status_changed(bt_manager_t *mgr)
{
	if (!mgr || !mgr->status_changed)
		return false;
	mgr->status_changed = false;
	return true;
}

void bt_manager_get_hud_label(const bt_manager_t *mgr, char *out, size_t out_sz)
{
	if (!out || out_sz == 0)
		return;

	if (!mgr)
	{
		out[0] = '\0';
		return;
	}

	const char *txt = "";
	switch (mgr->state)
	{
	case BT_MGR_CONNECTED:
		bt_nx_hid_format_status(&mgr->hid, out, out_sz);
		return;
	case BT_MGR_INITIALIZING:
		txt = "BT: INIT...";
		break;
	case BT_MGR_READY:
		txt = "BT: READY";
		break;
	case BT_MGR_NO_DB:
	case BT_MGR_NO_HOST_ADDR:
		txt = "BT: SETUP";
		break;
	case BT_MGR_HW_FAILED:
		txt = "BT: ERR";
		break;
	default:
		txt = "";
		break;
	}

	size_t n = strlen(txt);
	if (n >= out_sz)
		n = out_sz - 1u;
	memcpy(out, txt, n);
	out[n] = '\0';
}

#ifndef STRATOS_HOST_TEST
/* =========================================================================
 * Stage 2 Nintendo Switch Platform Glue (loads files from microSD + UART_D)
 * ========================================================================= */
#include <stdarg.h>
#include <stdlib.h>
#include <libs/fatfs/ff.h>
#include <soc/timer.h>
#include <storage/sd.h>
#include "dock_log.h"
#include "bt_uart_d.h"

#define BT_BOOT_LOG_PATH      "StratosNX/bt/bt_boot.log"
#define BT_BOOT_LOG_MAX_LINES 160u

static bt_manager_t s_bt_mgr;
static bool s_bt_log_enabled     = false;
static u32  s_bt_log_lines       = 0;
static bool s_bt_pending_sd_load = false;
static u8  *s_bt_hcd_buf         = NULL;
static u32  s_bt_init_t0_ms      = 0;

/*
 * 100% bounds-checked mini formatter (BDK's s_printf does NOT support %u and
 * does not clamp buffer length, which caused stack corruption / Data Abort!).
 */
static void _bf_putc(char *out, u32 max, u32 *pos, char c)
{
	if (*pos + 1u < max)
		out[(*pos)++] = c;
}

static void _bf_puts(char *out, u32 max, u32 *pos, const char *s)
{
	if (!s) s = "(null)";
	while (*s)
		_bf_putc(out, max, pos, *s++);
}

static void _bf_putu(char *out, u32 max, u32 *pos, u32 val, u32 base, bool upper, int width, char pad)
{
	char tmp[16];
	int n = 0;
	const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	if (val == 0u)
		tmp[n++] = '0';
	else
	{
		while (val && n < (int)sizeof(tmp))
		{
			tmp[n++] = dig[val % base];
			val /= base;
		}
	}
	while (n < width)
	{
		_bf_putc(out, max, pos, pad);
		width--;
	}
	while (n > 0)
		_bf_putc(out, max, pos, tmp[--n]);
}

static u32 _bf_vsnprintf(char *out, u32 max, const char *fmt, va_list ap)
{
	u32 pos = 0;
	if (!out || max == 0)
		return 0;

	while (*fmt && pos + 1u < max)
	{
		if (*fmt != '%')
		{
			_bf_putc(out, max, &pos, *fmt++);
			continue;
		}
		fmt++;
		if (*fmt == '%')
		{
			_bf_putc(out, max, &pos, '%');
			fmt++;
			continue;
		}
		char pad = ' ';
		if (*fmt == '0')
		{
			pad = '0';
			fmt++;
		}
		int width = 0;
		while (*fmt >= '0' && *fmt <= '9')
		{
			width = width * 10 + (*fmt - '0');
			fmt++;
		}
		if (*fmt == 'l')
			fmt++;

		switch (*fmt)
		{
		case 'u':
			_bf_putu(out, max, &pos, va_arg(ap, u32), 10u, false, width, pad);
			break;
		case 'd':
		{
			s32 v = va_arg(ap, s32);
			if (v < 0)
			{
				_bf_putc(out, max, &pos, '-');
				_bf_putu(out, max, &pos, (u32)(-(v + 1)) + 1u, 10u, false, width > 0 ? width - 1 : 0, pad);
			}
			else
			{
				_bf_putu(out, max, &pos, (u32)v, 10u, false, width, pad);
			}
			break;
		}
		case 'x':
			_bf_putu(out, max, &pos, va_arg(ap, u32), 16u, false, width, pad);
			break;
		case 'X':
			_bf_putu(out, max, &pos, va_arg(ap, u32), 16u, true, width, pad);
			break;
		case 's':
			_bf_puts(out, max, &pos, va_arg(ap, const char *));
			break;
		case 'c':
			_bf_putc(out, max, &pos, (char)va_arg(ap, int));
			break;
		default:
			_bf_putc(out, max, &pos, '%');
			if (*fmt)
				_bf_putc(out, max, &pos, *fmt);
			break;
		}
		if (*fmt)
			fmt++;
	}
	out[pos] = '\0';
	return pos;
}

static void _bt_boot_log_init(bool sd_ok)
{
	s_bt_log_enabled = false;
	s_bt_log_lines   = 0;
	if (!sd_ok)
		return;

	f_mkdir("StratosNX");
	f_mkdir("StratosNX/bt");
	FIL fp;
	if (f_open(&fp, BT_BOOT_LOG_PATH, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
	{
		const char *hdr = "=== StratosNX Stage 2 Bluetooth Boot Log ===\r\n";
		UINT bw = 0;
		f_write(&fp, hdr, (UINT)strlen(hdr), &bw);
		f_sync(&fp);
		f_close(&fp);
		s_bt_log_enabled = true;
	}
}

void bt_boot_log_end(void)
{
	s_bt_log_enabled = false;
}

void bt_boot_log_line(const char *msg)
{
	if (!s_bt_log_enabled || !msg || s_bt_log_lines >= BT_BOOT_LOG_MAX_LINES)
		return;

	FIL fp;
	if (f_open(&fp, BT_BOOT_LOG_PATH, FA_OPEN_ALWAYS | FA_WRITE) == FR_OK)
	{
		f_lseek(&fp, f_size(&fp));
		char line[256];
		u32 pos = 0;
		_bf_putc(line, sizeof(line), &pos, '[');
		_bf_putu(line, sizeof(line), &pos, get_tmr_ms(), 10u, false, 6, '0');
		_bf_puts(line, sizeof(line), &pos, " ms] ");
		_bf_puts(line, sizeof(line), &pos, msg);
		_bf_puts(line, sizeof(line), &pos, "\r\n");
		line[pos] = '\0';

		UINT bw = 0;
		f_write(&fp, line, (UINT)pos, &bw);
		f_sync(&fp);
		f_close(&fp);
		s_bt_log_lines++;
	}
}

void bt_boot_log_printf(const char *fmt, ...)
{
	if (!s_bt_log_enabled || !fmt || s_bt_log_lines >= BT_BOOT_LOG_MAX_LINES)
		return;

	char buf[220];
	va_list ap;
	va_start(ap, fmt);
	_bf_vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	bt_boot_log_line(buf);
}

static void _stratos_bt_log_summary(bool ok)
{
	u32 elapsed = get_tmr_ms() - s_bt_init_t0_ms;
	bt_boot_log_printf(
	         "BT_INIT: ok=%u state=%u elapsed=%ums paired=%u switch=%u patchram=%u baud=%u mfg=0x%04X bd_set=%u bd=%02X:%02X:%02X:%02X:%02X:%02X",
	         ok ? 1u : 0u, (u32)s_bt_mgr.state, elapsed,
	         (u32)s_bt_mgr.db.count, (u32)s_bt_mgr.db.switch_count,
	         s_bt_mgr.bcm.patchram_loaded ? 1u : 0u,
	         (u32)s_bt_mgr.bcm.active_baud,
	         (u32)s_bt_mgr.bcm.manufacturer,
	         s_bt_mgr.bcm.bd_addr_set ? 1u : 0u,
	         (u32)s_bt_mgr.bcm.active_bd_addr[0], (u32)s_bt_mgr.bcm.active_bd_addr[1],
	         (u32)s_bt_mgr.bcm.active_bd_addr[2], (u32)s_bt_mgr.bcm.active_bd_addr[3],
	         (u32)s_bt_mgr.bcm.active_bd_addr[4], (u32)s_bt_mgr.bcm.active_bd_addr[5]);
}

static void _stratos_bt_free_hcd(void)
{
	if (s_bt_hcd_buf)
	{
		free(s_bt_hcd_buf);
		s_bt_hcd_buf = NULL;
	}
}

static void _stratos_bt_begin_sd_load(void)
{
	s_bt_pending_sd_load = false;
	s_bt_init_t0_ms      = get_tmr_ms();

	_bt_boot_log_init(true);
	_stratos_bt_free_hcd();

	u32 db_sz = 0, hi_sz = 0, hcd_sz = 0;
	u8 *db_buf = (u8 *)sd_file_read(BT_SD_DB_PATH, &db_sz);
	u8 *hi_buf = (u8 *)sd_file_read(BT_SD_HOST_INFO_PATH, &hi_sz);
	s_bt_hcd_buf = (u8 *)sd_file_read(BT_SD_HCD_PATH, &hcd_sz);

	bt_boot_log_printf("BT_INIT: db=%u B host_info=%u B hcd=%u B (async)", db_sz, hi_sz, hcd_sz);

	/*
	 * Use continuous Page Scan (enable_active_paging=false) so the single-radio
	 * BCM4356 dedicates 100% of air time to listening for waking Joy-Con,
	 * Pro Controller, and third-party Switch controllers (e.g. GameSir Nova Lite).
	 */
	bool ok = bt_manager_begin_from_buffers(&s_bt_mgr,
	                                        bt_uart_d_get_ops(), bt_uart_d_get_ctx(),
	                                        db_buf, (size_t)db_sz,
	                                        hi_buf, (size_t)hi_sz,
	                                        NULL,
	                                        s_bt_hcd_buf, (size_t)hcd_sz,
	                                        BT_BCM_OPERATIONAL_BAUD,
	                                        false);

	if (db_buf) free(db_buf);
	if (hi_buf) free(hi_buf);

	if (!ok)
	{
		_stratos_bt_free_hcd();
		_stratos_bt_log_summary(false);
		return;
	}

	/* Frame 0 already rendered "BT: INIT..."; suppress redundant initial HUD repaint */
	s_bt_mgr.status_changed = false;

	/* Kick off the very first non-blocking hardware power-on step immediately */
	bt_manager_poll(&s_bt_mgr);
	if (!bt_manager_is_initializing(&s_bt_mgr))
	{
		_stratos_bt_free_hcd();
		_stratos_bt_log_summary(s_bt_mgr.state == BT_MGR_READY || s_bt_mgr.state == BT_MGR_CONNECTED);
	}
}

bool stratos_bt_init_async(bool sd_ok)
{
	memset(&s_bt_mgr, 0, sizeof(s_bt_mgr));
	_stratos_bt_free_hcd();
	s_bt_pending_sd_load = false;

	if (!sd_ok)
	{
		s_bt_mgr.state = BT_MGR_DISABLED;
		return false;
	}

	/*
	 * Defer even the microSD reads & BCM4356 power-on until the UI loop has already
	 * rendered frame 0 and polled touch/buttons -> guaranteed 0 ms UI boot latency!
	 */
	s_bt_pending_sd_load    = true;
	s_bt_mgr.state          = BT_MGR_INITIALIZING;
	s_bt_mgr.status_changed = false; /* Frame 0 already renders "BT: INIT..." */
	return true;
}

bool stratos_bt_init(bool sd_ok)
{
	if (!stratos_bt_init_async(sd_ok))
		return false;

	while (stratos_bt_is_initializing())
	{
		stratos_bt_poll();
		if (stratos_bt_is_initializing())
			msleep(1);
	}

	return (s_bt_mgr.state == BT_MGR_READY || s_bt_mgr.state == BT_MGR_CONNECTED);
}

uint32_t stratos_bt_poll(void)
{
	if (s_bt_pending_sd_load)
	{
		_stratos_bt_begin_sd_load();
		return 0;
	}

	bool was_init = bt_manager_is_initializing(&s_bt_mgr);
	uint32_t mask = bt_manager_poll(&s_bt_mgr);

	if (was_init && !bt_manager_is_initializing(&s_bt_mgr))
	{
		_stratos_bt_free_hcd();
		_stratos_bt_log_summary(s_bt_mgr.state == BT_MGR_READY || s_bt_mgr.state == BT_MGR_CONNECTED);
	}
	return mask;
}

void stratos_bt_shutdown(void)
{
	if (bt_manager_is_initializing(&s_bt_mgr))
	{
		bt_boot_log_printf("BT_INIT: aborted phase=%u stage=%u hcd_cmds=%u tx=%u/%u rx_st=%u",
		                   (u32)s_bt_mgr.init_phase,
		                   (u32)s_bt_mgr.bcm_async.stage,
		                   (u32)s_bt_mgr.bcm_async.hcd_cmds_sent,
		                   (u32)s_bt_mgr.bcm_async.tx_pos,
		                   (u32)s_bt_mgr.bcm_async.tx_len,
		                   (u32)s_bt_mgr.bcm_async.rx_st);
	}
	s_bt_pending_sd_load = false;
	bt_manager_shutdown(&s_bt_mgr);
	_stratos_bt_free_hcd();
	bt_boot_log_end();
}

bt_mgr_state_t stratos_bt_get_state(void)
{
	return bt_manager_get_state(&s_bt_mgr);
}

bool stratos_bt_is_initializing(void)
{
	return s_bt_pending_sd_load || bt_manager_is_initializing(&s_bt_mgr);
}

bool stratos_bt_consume_status_changed(void)
{
	return bt_manager_consume_status_changed(&s_bt_mgr);
}

void stratos_bt_get_hud_label(char *out, size_t out_sz)
{
	bt_manager_get_hud_label(&s_bt_mgr, out, out_sz);
}
#endif /* STRATOS_HOST_TEST */
