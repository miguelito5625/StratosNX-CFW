/*
 * StratosNX-CFW Stage 2 - Broadcom BCM4356 / CYW4356 Controller Init & PatchRAM Loader
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_bcm4356.h"
#include "bt_db.h"

#define H4_CMD                   0x01u
#define H4_EVT                   0x04u

#define EVT_CMD_COMPLETE         0x0Eu
#define EVT_CMD_STATUS           0x0Fu

#define HCI_OP_RESET             0x0C03u
#define HCI_OP_READ_LOCAL_VER    0x1001u
#define HCI_OP_READ_BD_ADDR      0x1009u

/* Broadcom / Cypress vendor-specific HCI opcodes (OGF = 0x3F) */
#define BCM_OP_WRITE_BD_ADDR     0xFC01u
#define BCM_OP_UPDATE_BAUDRATE   0xFC18u
#define BCM_OP_DOWNLOAD_MINIDRV  0xFC2Eu
#define BCM_OP_WRITE_RAM         0xFC4Cu
#define BCM_OP_LAUNCH_RAM        0xFC4Eu

static bool _read_exact(const bt_transport_ops_t *ops, void *ctx,
                        uint8_t *dst, size_t len, uint32_t timeout_ms)
{
	uint32_t t0 = ops->get_ms(ctx);
	size_t got = 0;

	while (got < len)
	{
		size_t n = ops->recv(ctx, dst + got, len - got);
		if (n > 0)
		{
			got += n;
		}
		else
		{
			if ((ops->get_ms(ctx) - t0) >= timeout_ms)
				return false;
			ops->sleep_ms(ctx, 1);
		}
	}
	return true;
}

/*
 * Synchronous HCI command transaction used exclusively during BCM4356 cold bring-up
 * (before any ACL/L2CAP connections exist). Drains unrelated events cleanly until the
 * matching Command_Complete arrives or timeout expires.
 */
static bool _bcm_hci_cmd_sync(const bt_transport_ops_t *ops, void *ctx,
                              uint16_t opcode, const uint8_t *params, uint8_t plen,
                              uint8_t *out_ret, size_t out_max, size_t *out_len,
                              uint32_t timeout_ms)
{
	uint8_t pkt[4 + 255];
	pkt[0] = H4_CMD;
	pkt[1] = (uint8_t)(opcode & 0xFFu);
	pkt[2] = (uint8_t)((opcode >> 8) & 0xFFu);
	pkt[3] = plen;
	if (plen > 0 && params)
		memcpy(pkt + 4, params, plen);

	if (!ops->send(ctx, pkt, 4u + (size_t)plen))
		return false;

	uint32_t t0 = ops->get_ms(ctx);
	while ((ops->get_ms(ctx) - t0) < timeout_ms)
	{
		uint8_t h4_type = 0;
		uint32_t rem = timeout_ms - (ops->get_ms(ctx) - t0);
		if (rem == 0)
			rem = 1;
		if (!_read_exact(ops, ctx, &h4_type, 1, rem))
			return false;

		if (h4_type != H4_EVT)
			continue; /* Skip stray noise/bytes on cold boot */

		uint8_t evt_hdr[2];
		if (!_read_exact(ops, ctx, evt_hdr, 2, 100))
			return false;

		uint8_t evt_code = evt_hdr[0];
		uint8_t evt_len  = evt_hdr[1];
		uint8_t evt_buf[256];
		if (evt_len > 0)
		{
			if (!_read_exact(ops, ctx, evt_buf, evt_len, 200))
				return false;
		}

		if (evt_code == EVT_CMD_COMPLETE && evt_len >= 4u)
		{
			uint16_t rsp_op = (uint16_t)evt_buf[1] | ((uint16_t)evt_buf[2] << 8);
			if (rsp_op == opcode)
			{
				uint8_t status = evt_buf[3];
				if (out_ret && out_max > 0)
				{
					size_t copy_n = evt_len - 3u; /* includes status byte at [0] */
					if (copy_n > out_max)
						copy_n = out_max;
					memcpy(out_ret, evt_buf + 3, copy_n);
					if (out_len)
						*out_len = copy_n;
				}
				return (status == 0x00u);
			}
		}
		else if (evt_code == EVT_CMD_STATUS && evt_len >= 4u)
		{
			uint16_t rsp_op = (uint16_t)evt_buf[2] | ((uint16_t)evt_buf[3] << 8);
			if (rsp_op == opcode)
				return (evt_buf[0] == 0x00u);
		}
	}

	return false;
}

bool bt_bcm4356_validate_hcd(const uint8_t *hcd, size_t hcd_len, uint32_t *out_cmds)
{
	if (!hcd || hcd_len < 16u || hcd_len > 256u * 1024u)
		return false;

	size_t pos = 0;
	uint32_t cmds = 0;
	uint32_t wr_cmds = 0;
	bool saw_launch = false;

	while (pos + 3u <= hcd_len)
	{
		uint16_t op   = (uint16_t)hcd[pos] | ((uint16_t)hcd[pos + 1] << 8);
		uint8_t  plen = hcd[pos + 2];
		if (pos + 3u + (size_t)plen > hcd_len)
			return false;

		if (op == BCM_OP_WRITE_RAM)
		{
			if (plen < 5u)
				return false;
			wr_cmds++;
		}
		else if (op == BCM_OP_LAUNCH_RAM)
		{
			if (plen != 4u)
				return false;
			saw_launch = true;
			cmds++;
			pos += 3u + (size_t)plen;
			break;
		}
		else if ((op >> 10) != 0x3Fu)
		{
			return false;
		}

		cmds++;
		pos += 3u + (size_t)plen;
	}

	if (out_cmds)
		*out_cmds = cmds;

	return (wr_cmds >= 1u && saw_launch && pos == hcd_len);
}

static bool _bcm_set_baudrate(const bt_transport_ops_t *ops, void *ctx, uint32_t baud)
{
	uint8_t params[6];
	params[0] = 0x00u;
	params[1] = 0x00u;
	params[2] = (uint8_t)(baud & 0xFFu);
	params[3] = (uint8_t)((baud >> 8) & 0xFFu);
	params[4] = (uint8_t)((baud >> 16) & 0xFFu);
	params[5] = (uint8_t)((baud >> 24) & 0xFFu);

	if (!_bcm_hci_cmd_sync(ops, ctx, BCM_OP_UPDATE_BAUDRATE, params, 6, NULL, 0, NULL, 500))
		return false;

	ops->sleep_ms(ctx, 20);
	if (!ops->set_baud(ctx, baud))
		return false;
	ops->sleep_ms(ctx, 20);
	ops->rx_flush(ctx);
	return true;
}

static bool _bcm_upload_patchram(const bt_transport_ops_t *ops, void *ctx,
                                 const uint8_t *hcd, size_t hcd_len, uint32_t *out_cmds)
{
	if (!bt_bcm4356_validate_hcd(hcd, hcd_len, NULL))
		return false;

	/* Enter Broadcom PatchRAM minidriver mode */
	if (!_bcm_hci_cmd_sync(ops, ctx, BCM_OP_DOWNLOAD_MINIDRV, NULL, 0, NULL, 0, NULL, 500))
		return false;

	/* Broadcom datasheet requires >= 50 ms settle time after Download_Minidriver */
	ops->sleep_ms(ctx, 50);

	size_t pos = 0;
	uint32_t sent = 0;
	while (pos + 3u <= hcd_len)
	{
		uint16_t op   = (uint16_t)hcd[pos] | ((uint16_t)hcd[pos + 1] << 8);
		uint8_t  plen = hcd[pos + 2];
		const uint8_t *params = hcd + pos + 3u;

		if (!_bcm_hci_cmd_sync(ops, ctx, op, params, plen, NULL, 0, NULL, 1000))
			return false;

		sent++;
		pos += 3u + (size_t)plen;
		if (op == BCM_OP_LAUNCH_RAM)
			break;
	}

	/* Allow newly launched BCM4356 RAM firmware to boot (250 ms) */
	ops->sleep_ms(ctx, 250);
	ops->rx_flush(ctx);

	if (out_cmds)
		*out_cmds = sent;
	return true;
}

bool bt_bcm4356_init(const bt_transport_ops_t *ops, void *ctx,
                     const uint8_t *host_bd_addr,
                     const uint8_t *hcd, size_t hcd_len,
                     uint32_t target_baud,
                     bt_bcm_info_t *out_info)
{
	if (!ops || !ops->power_on || !ops->send || !ops->recv)
		return false;

	bt_bcm_info_t local;
	memset(&local, 0, sizeof(local));
	local.active_baud = BT_BCM_INITIAL_BAUD;

	/* 1. Power on hardware (32kHz clk, BT_RST, AP_WAKE_BT, UART_D @ 115200) */
	if (!ops->power_on(ctx))
		return false;

	/* 2. Initial HCI_Reset (up to 3 attempts) */
	bool reset_ok = false;
	for (int attempt = 0; attempt < 3; attempt++)
	{
		ops->rx_flush(ctx);
		if (_bcm_hci_cmd_sync(ops, ctx, HCI_OP_RESET, NULL, 0, NULL, 0, NULL, 400))
		{
			reset_ok = true;
			break;
		}
		ops->sleep_ms(ctx, 50);
	}
	if (!reset_ok)
	{
		if (ops->log)
			ops->log(ctx, "BT_BCM: HCI_Reset failed after 3 attempts (no response on UART_D)");
		ops->power_off(ctx);
		return false;
	}
	if (ops->log)
		ops->log(ctx, "BT_BCM: Initial HCI_Reset OK @ 115200");

	/* 3. Upload Broadcom PatchRAM (.hcd) if supplied */
	if (hcd && hcd_len > 0)
	{
		uint32_t cmds = 0;
		if (_bcm_upload_patchram(ops, ctx, hcd, hcd_len, &cmds))
		{
			local.patchram_loaded = true;
			local.patchram_cmds   = cmds;

			/* Post-PatchRAM HCI_Reset (controller returns to 115200 after Launch_RAM) */
			ops->set_baud(ctx, BT_BCM_INITIAL_BAUD);
			ops->sleep_ms(ctx, 20);
			bool post_reset = false;
			for (int a = 0; a < 3; a++)
			{
				if (_bcm_hci_cmd_sync(ops, ctx, HCI_OP_RESET, NULL, 0, NULL, 0, NULL, 500))
				{
					post_reset = true;
					break;
				}
				ops->sleep_ms(ctx, 50);
			}
			if (!post_reset)
			{
				ops->power_off(ctx);
				return false;
			}
		}
		else if (ops->log)
		{
			ops->log(ctx, "BT_BCM: PatchRAM upload failed -> attempting ROM fallback");
			/* Clean reset before fallback */
			ops->rx_flush(ctx);
			if (!_bcm_hci_cmd_sync(ops, ctx, HCI_OP_RESET, NULL, 0, NULL, 0, NULL, 500))
			{
				ops->power_off(ctx);
				return false;
			}
		}
	}

	/* 4. Optional high-speed baudrate upgrade (only after PatchRAM is loaded; ROM stays 115200) */
	if (local.patchram_loaded && target_baud > BT_BCM_INITIAL_BAUD)
	{
		if (_bcm_set_baudrate(ops, ctx, target_baud))
		{
			/* Probe controller at new baudrate */
			uint8_t ver_rsp[12];
			size_t ver_len = 0;
			if (_bcm_hci_cmd_sync(ops, ctx, HCI_OP_READ_LOCAL_VER, NULL, 0,
			                      ver_rsp, sizeof(ver_rsp), &ver_len, 400))
			{
				local.active_baud = target_baud;
			}
			else
			{
				/* Safe fallback to 115200 */
				ops->set_baud(ctx, BT_BCM_INITIAL_BAUD);
				ops->rx_flush(ctx);
			}
		}
	}

	/* 5. Read Local Version Information (0x1001) */
	uint8_t ver[12];
	size_t ver_len = 0;
	if (_bcm_hci_cmd_sync(ops, ctx, HCI_OP_READ_LOCAL_VER, NULL, 0,
	                      ver, sizeof(ver), &ver_len, 400) && ver_len >= 9u)
	{
		local.hci_version    = ver[1];
		local.hci_revision   = (uint16_t)ver[2] | ((uint16_t)ver[3] << 8);
		local.lmp_version    = ver[4];
		local.manufacturer   = (uint16_t)ver[5] | ((uint16_t)ver[6] << 8);
		local.lmp_subversion = (uint16_t)ver[7] | ((uint16_t)ver[8] << 8);
	}

	/* 6. Program console's real BD_ADDR via Broadcom 0xFC01 (LSB-first on wire) */
	if (host_bd_addr && !bt_addr_is_zero(host_bd_addr))
	{
		uint8_t hci_bd[6];
		bt_addr_to_hci(host_bd_addr, hci_bd);
		if (_bcm_hci_cmd_sync(ops, ctx, BCM_OP_WRITE_BD_ADDR, hci_bd, 6, NULL, 0, NULL, 400))
			local.bd_addr_set = true;
	}

	/* 7. Verify active BD_ADDR via standard HCI Read_BD_ADDR (0x1009) */
	uint8_t bd_rsp[8];
	size_t bd_len = 0;
	if (_bcm_hci_cmd_sync(ops, ctx, HCI_OP_READ_BD_ADDR, NULL, 0,
	                      bd_rsp, sizeof(bd_rsp), &bd_len, 400) && bd_len >= 7u)
	{
		bt_addr_from_hci(bd_rsp + 1, local.active_bd_addr);
	}

	local.initialized = true;
	if (out_info)
		*out_info = local;
	return true;
}

void bt_bcm4356_shutdown(const bt_transport_ops_t *ops, void *ctx, bt_bcm_info_t *info)
{
	if (ops && ops->power_off)
		ops->power_off(ctx);
	if (info)
		info->initialized = false;
}
