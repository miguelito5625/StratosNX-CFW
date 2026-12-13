/*
 * StratosNX-CFW Stage 2 - High-Level Bluetooth Controller Manager
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_manager.h"

bool bt_manager_init_from_buffers(bt_manager_t *mgr,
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
	mgr->ops     = ops;
	mgr->ops_ctx = ops_ctx;
	mgr->state   = BT_MGR_DISABLED;

	/* 1. Parse Atmosphere bluetooth_devices.db */
	if (!db_buf || db_len < 8u || !bt_db_parse_memory(&mgr->db, db_buf, db_len) || mgr->db.count == 0)
	{
		mgr->state = BT_MGR_NO_DB;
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
		mgr->state = BT_MGR_NO_HOST_ADDR;
		if (ops->log)
			ops->log(ops_ctx, "BT_MGR: Console BD_ADDR unavailable (run StratosBTPrep.nro)");
		return false;
	}

	/* 3. Power on BCM4356, upload PatchRAM (.hcd) if available, program BD_ADDR */
	if (!bt_bcm4356_init(ops, ops_ctx, mgr->db.host_bd_addr,
	                     hcd_buf, hcd_len, target_baud, &mgr->bcm))
	{
		mgr->state = BT_MGR_HW_FAILED;
		if (ops->log)
			ops->log(ops_ctx, "BT_MGR: BCM4356 hardware init failed -> continuing without BT");
		return false;
	}

	/* 4. Bind HID -> L2CAP -> HCI layers */
	bt_nx_hid_init(&mgr->hid, &mgr->l2cap);
	bt_l2cap_hid_cb_t hid_cb;
	bt_nx_hid_get_l2cap_callbacks(&hid_cb);
	bt_l2cap_init(&mgr->l2cap, &mgr->hci, &hid_cb, &mgr->hid);

	bt_hci_callbacks_t hci_cb;
	bt_l2cap_get_hci_callbacks(&hci_cb);

	if (!bt_hci_start(&mgr->hci, ops, ops_ctx, &mgr->db, &hci_cb, &mgr->l2cap, enable_active_paging))
	{
		bt_bcm4356_shutdown(ops, ops_ctx, &mgr->bcm);
		mgr->state = BT_MGR_HW_FAILED;
		return false;
	}

	mgr->state          = BT_MGR_READY;
	mgr->status_changed = true;
	return true;
}

uint32_t bt_manager_poll(bt_manager_t *mgr)
{
	if (!mgr || (mgr->state != BT_MGR_READY && mgr->state != BT_MGR_CONNECTED))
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
	}

	return bt_nx_hid_get_nav_mask(&mgr->hid);
}

void bt_manager_shutdown(bt_manager_t *mgr)
{
	if (!mgr)
		return;
	if (mgr->state == BT_MGR_READY || mgr->state == BT_MGR_CONNECTED)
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
	mgr->last_conn_count = 0;
	mgr->status_changed  = false;
}

bt_mgr_state_t bt_manager_get_state(const bt_manager_t *mgr)
{
	return mgr ? mgr->state : BT_MGR_DISABLED;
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
#include <stdlib.h>
#include <libs/fatfs/ff.h>
#include <soc/timer.h>
#include <storage/sd.h>
#include <utils/sprintf.h>
#include "dock_log.h"
#include "bt_uart_d.h"

#define BT_BOOT_LOG_PATH      "StratosNX/bt/bt_boot.log"
#define BT_BOOT_LOG_MAX_LINES 96u

static bt_manager_t s_bt_mgr;
static bool s_bt_log_enabled = false;
static u32  s_bt_log_lines   = 0;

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

void bt_boot_log_line(const char *msg)
{
	if (!s_bt_log_enabled || !msg || s_bt_log_lines >= BT_BOOT_LOG_MAX_LINES)
		return;

	FIL fp;
	if (f_open(&fp, BT_BOOT_LOG_PATH, FA_OPEN_APPEND | FA_WRITE) == FR_OK)
	{
		char line[240];
		s_printf(line, "[%06u ms] %s\r\n", get_tmr_ms(), msg);
		UINT bw = 0;
		f_write(&fp, line, (UINT)strlen(line), &bw);
		f_sync(&fp);
		f_close(&fp);
		s_bt_log_lines++;
	}
}

bool stratos_bt_init(bool sd_ok)
{
	if (!sd_ok)
	{
		s_bt_mgr.state = BT_MGR_DISABLED;
		return false;
	}

	_bt_boot_log_init(sd_ok);

	u32 db_sz = 0, hi_sz = 0, hcd_sz = 0;
	u8 *db_buf  = (u8 *)sd_file_read(BT_SD_DB_PATH, &db_sz);
	u8 *hi_buf  = (u8 *)sd_file_read(BT_SD_HOST_INFO_PATH, &hi_sz);
	u8 *hcd_buf = (u8 *)sd_file_read(BT_SD_HCD_PATH, &hcd_sz);

	char lbuf[160];
	s_printf(lbuf, "BT_INIT: db=%u B host_info=%u B hcd=%u B", db_sz, hi_sz, hcd_sz);
	bt_boot_log_line(lbuf);
	dock_log_printf("%s", lbuf);

	/*
	 * Note on boot speed: we intentionally do NOT run BIS/TSEC decryption at boot
	 * because StratosBTPrep.nro caches the console's BD_ADDR in StratosNX/bt/host_info.bin
	 * via Horizon OS set:cal. This keeps boot time fast and avoids pausing Erista Dock HDMI!
	 */
	bool ok = bt_manager_init_from_buffers(&s_bt_mgr,
	                                       bt_uart_d_get_ops(), bt_uart_d_get_ctx(),
	                                       db_buf, (size_t)db_sz,
	                                       hi_buf, (size_t)hi_sz,
	                                       NULL,
	                                       hcd_buf, (size_t)hcd_sz,
	                                       BT_BCM_OPERATIONAL_BAUD,
	                                       true);

	if (db_buf)  free(db_buf);
	if (hi_buf)  free(hi_buf);
	if (hcd_buf) free(hcd_buf);

	s_printf(lbuf,
	         "BT_INIT: ok=%u state=%u paired=%u switch=%u patchram=%u baud=%u mfg=0x%04X bd_set=%u",
	         ok ? 1u : 0u, (u32)s_bt_mgr.state,
	         (u32)s_bt_mgr.db.count, (u32)s_bt_mgr.db.switch_count,
	         s_bt_mgr.bcm.patchram_loaded ? 1u : 0u,
	         (u32)s_bt_mgr.bcm.active_baud,
	         (u32)s_bt_mgr.bcm.manufacturer,
	         s_bt_mgr.bcm.bd_addr_set ? 1u : 0u);
	bt_boot_log_line(lbuf);
	dock_log_printf("%s", lbuf);
	return ok;
}

uint32_t stratos_bt_poll(void)
{
	return bt_manager_poll(&s_bt_mgr);
}

void stratos_bt_shutdown(void)
{
	bt_manager_shutdown(&s_bt_mgr);
}

bt_mgr_state_t stratos_bt_get_state(void)
{
	return bt_manager_get_state(&s_bt_mgr);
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
