/*
 * StratosNX-CFW Stage 2 - Broadcom BCM4356 / CYW4356 Controller Init & PatchRAM Loader
 *
 * Implements both non-blocking cooperative bring-up (for 0 ms instant Boot Menu UI)
 * and a synchronous wrapper sharing the exact same verified wire-level HCI sequence.
 *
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

#define BCM_TX_STALL_TMO_MS      200u

typedef enum _bt_bcm_cmd_res_t
{
	BCM_CMD_BUSY = 0,
	BCM_CMD_OK,
	BCM_CMD_FAIL,
} bt_bcm_cmd_res_t;

typedef enum _bt_bcm_stage_t
{
	BCM_ST_IDLE = 0,
	BCM_ST_POWER_ON,
	BCM_ST_INIT_RESET,
	BCM_ST_INIT_RESET_WAIT,
	BCM_ST_MINIDRV_CMD,
	BCM_ST_MINIDRV_WAIT,
	BCM_ST_HCD_CMD,
	BCM_ST_LAUNCH_WAIT,
	BCM_ST_POST_PATCH_BAUD_WAIT,
	BCM_ST_POST_PATCH_RESET,
	BCM_ST_POST_PATCH_RESET_WAIT,
	BCM_ST_POST_PATCH_PROBE_3M_WAIT,
	BCM_ST_POST_PATCH_PROBE_3M,
	BCM_ST_COLD_ROM_WAIT,
	BCM_ST_FALLBACK_RESET,
	BCM_ST_BAUD_CMD,
	BCM_ST_BAUD_PRE_SWITCH,
	BCM_ST_BAUD_POST_SWITCH,
	BCM_ST_BAUD_PROBE,
	BCM_ST_READ_VER,
	BCM_ST_WRITE_BD_ADDR,
	BCM_ST_READ_BD_ADDR,
	BCM_ST_DONE,
	BCM_ST_FAILED,
} bt_bcm_stage_t;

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

static void _bcm_cmd_start(bt_bcm4356_async_t *st, uint16_t opcode,
                           const uint8_t *params, uint8_t plen, uint32_t timeout_ms)
{
	uint32_t now = st->ops->get_ms(st->ctx);

	st->tx_pkt[0] = H4_CMD;
	st->tx_pkt[1] = (uint8_t)(opcode & 0xFFu);
	st->tx_pkt[2] = (uint8_t)((opcode >> 8) & 0xFFu);
	st->tx_pkt[3] = plen;
	if (plen > 0 && params)
		memcpy(st->tx_pkt + 4, params, plen);

	st->tx_len              = (uint16_t)(4u + (uint16_t)plen);
	st->tx_pos              = 0;
	st->tx_last_progress_ms = now;
	st->cmd_opcode          = opcode;
	st->cmd_start_ms        = now;
	st->cmd_timeout_ms      = timeout_ms;
	st->rx_st               = 0;
	st->rx_evt_code         = 0;
	st->rx_evt_len          = 0;
	st->rx_pos              = 0;
	st->ret_len             = 0;
}

static bt_bcm_cmd_res_t _bcm_cmd_step(bt_bcm4356_async_t *st)
{
	const bt_transport_ops_t *ops = st->ops;
	void *ctx = st->ctx;
	uint32_t now = ops->get_ms(ctx);

	/* Phase 1: Non-blocking TX (1 bounded call per tick if send_nb available, else fallback to send) */
	if (st->tx_pos < st->tx_len)
	{
		if (ops->send_nb)
		{
			size_t rem = (size_t)(st->tx_len - st->tx_pos);
			size_t n = ops->send_nb(ctx, st->tx_pkt + st->tx_pos, rem);
			if (n > 0)
			{
				st->tx_pos = (uint16_t)(st->tx_pos + n);
				st->tx_last_progress_ms = ops->get_ms(ctx);
			}

			if (st->tx_pos < st->tx_len)
			{
				if ((int32_t)(ops->get_ms(ctx) - st->tx_last_progress_ms) >= (int32_t)BCM_TX_STALL_TMO_MS)
					return BCM_CMD_FAIL;
				return BCM_CMD_BUSY;
			}
		}
		else
		{
			if (!ops->send(ctx, st->tx_pkt, st->tx_len))
				return BCM_CMD_FAIL;
			st->tx_pos = st->tx_len;
		}

		/* Start RX response timeout once full command has been queued */
		st->cmd_start_ms = ops->get_ms(ctx);
	}

	/* Phase 2: Non-blocking RX event drain until matching Command_Complete / Command_Status */
	uint8_t chunk[64];
	for (int rounds = 0; rounds < 8; rounds++)
	{
		size_t n = ops->recv(ctx, chunk, sizeof(chunk));
		if (n == 0)
			break;

		for (size_t i = 0; i < n; i++)
		{
			uint8_t b = chunk[i];

			if (st->rx_st == 0u)
			{
				if (b == H4_EVT)
				{
					st->rx_st  = 1u;
					st->rx_pos = 0u;
				}
				/* Skip stray cold-boot noise bytes outside H4_EVT frames */
			}
			else if (st->rx_st == 1u)
			{
				st->rx_buf[st->rx_pos++] = b;
				if (st->rx_pos >= 2u)
				{
					st->rx_evt_code = st->rx_buf[0];
					st->rx_evt_len  = st->rx_buf[1];
					st->rx_pos      = 0u;
					st->rx_st       = (st->rx_evt_len == 0u) ? 0u : 2u;
				}
			}
			else if (st->rx_st == 2u)
			{
				st->rx_buf[st->rx_pos++] = b;
				if (st->rx_pos >= st->rx_evt_len)
				{
					st->rx_st = 0u;
					if (st->rx_evt_code == EVT_CMD_COMPLETE && st->rx_evt_len >= 4u)
					{
						uint16_t rsp_op = (uint16_t)st->rx_buf[1] | ((uint16_t)st->rx_buf[2] << 8);
						if (rsp_op == st->cmd_opcode)
						{
							uint8_t status = st->rx_buf[3];
							size_t copy_n = (size_t)(st->rx_evt_len - 3u);
							if (copy_n > sizeof(st->ret_buf))
								copy_n = sizeof(st->ret_buf);
							memcpy(st->ret_buf, st->rx_buf + 3, copy_n);
							st->ret_len = copy_n;
							return (status == 0x00u) ? BCM_CMD_OK : BCM_CMD_FAIL;
						}
					}
					else if (st->rx_evt_code == EVT_CMD_STATUS && st->rx_evt_len >= 4u)
					{
						uint16_t rsp_op = (uint16_t)st->rx_buf[2] | ((uint16_t)st->rx_buf[3] << 8);
						if (rsp_op == st->cmd_opcode)
							return (st->rx_buf[0] == 0x00u) ? BCM_CMD_OK : BCM_CMD_FAIL;
					}
				}
			}
		}
	}

	now = ops->get_ms(ctx);
	if ((int32_t)(now - st->cmd_start_ms) >= (int32_t)st->cmd_timeout_ms)
		return BCM_CMD_FAIL;

	return BCM_CMD_BUSY;
}

static void _parse_local_ver(bt_bcm4356_async_t *st)
{
	if (st->ret_len >= 9u)
	{
		st->info.hci_version    = st->ret_buf[1];
		st->info.hci_revision   = (uint16_t)st->ret_buf[2] | ((uint16_t)st->ret_buf[3] << 8);
		st->info.lmp_version    = st->ret_buf[4];
		st->info.manufacturer   = (uint16_t)st->ret_buf[5] | ((uint16_t)st->ret_buf[6] << 8);
		st->info.lmp_subversion = (uint16_t)st->ret_buf[7] | ((uint16_t)st->ret_buf[8] << 8);
	}
}

static void _start_write_or_read_bd_addr(bt_bcm4356_async_t *st)
{
	if (st->host_bd_valid)
	{
		uint8_t hci_bd[6];
		bt_addr_to_hci(st->host_bd_addr, hci_bd);
		_bcm_cmd_start(st, BCM_OP_WRITE_BD_ADDR, hci_bd, 6, 400);
		st->stage = BCM_ST_WRITE_BD_ADDR;
	}
	else
	{
		_bcm_cmd_start(st, HCI_OP_READ_BD_ADDR, NULL, 0, 400);
		st->stage = BCM_ST_READ_BD_ADDR;
	}
}

static bool _start_next_hcd_cmd(bt_bcm4356_async_t *st)
{
	if (!st->hcd || st->hcd_pos + 3u > st->hcd_len)
		return false;

	uint16_t op   = (uint16_t)st->hcd[st->hcd_pos] | ((uint16_t)st->hcd[st->hcd_pos + 1] << 8);
	uint8_t  plen = st->hcd[st->hcd_pos + 2];
	if (st->hcd_pos + 3u + (size_t)plen > st->hcd_len)
		return false;

	st->hcd_cur_op   = op;
	st->hcd_cur_plen = plen;
	_bcm_cmd_start(st, op, st->hcd + st->hcd_pos + 3u, plen, 1000);
	st->stage = BCM_ST_HCD_CMD;
	return true;
}

static void _begin_rom_fallback_reset(bt_bcm4356_async_t *st)
{
	if (st->ops->log)
		st->ops->log(st->ctx, "BT_BCM: PatchRAM upload failed -> attempting ROM fallback");
	st->ops->rx_flush(st->ctx);
	_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 500);
	st->stage = BCM_ST_FALLBACK_RESET;
}

static bool _begin_cold_rom_fallback(bt_bcm4356_async_t *st, uint32_t now, const char *reason)
{
	if (st->rom_fallback_tried)
		return false;

	if (st->ops->log && reason)
		st->ops->log(st->ctx, reason);

	st->ops->power_off(st->ctx);
	st->rom_fallback_tried   = true;
	st->skip_patchram        = true;
	st->info.patchram_loaded = false;
	st->info.patchram_cmds   = 0;
	st->info.active_baud     = BT_BCM_INITIAL_BAUD;
	st->reset_attempt        = 0;
	st->wait_until_ms        = now + 30u;
	st->stage                = BCM_ST_COLD_ROM_WAIT;
	return true;
}

bool bt_bcm4356_async_begin(bt_bcm4356_async_t *st,
                            const bt_transport_ops_t *ops, void *ctx,
                            const uint8_t *host_bd_addr,
                            const uint8_t *hcd, size_t hcd_len,
                            uint32_t target_baud)
{
	if (!st || !ops || !ops->power_on || !ops->send || !ops->recv)
		return false;

	memset(st, 0, sizeof(*st));
	st->ops              = ops;
	st->ctx              = ctx;
	st->hcd              = hcd;
	st->hcd_len          = hcd_len;
	st->target_baud      = target_baud;
	st->info.active_baud = BT_BCM_INITIAL_BAUD;
	st->stage            = BCM_ST_POWER_ON;

	if (host_bd_addr && !bt_addr_is_zero(host_bd_addr))
	{
		memcpy(st->host_bd_addr, host_bd_addr, 6);
		st->host_bd_valid = true;
	}

	return true;
}

bt_bcm_step_res_t bt_bcm4356_async_step(bt_bcm4356_async_t *st)
{
	if (!st || !st->ops)
		return BT_BCM_STEP_FAILED;

	const bt_transport_ops_t *ops = st->ops;
	void *ctx = st->ctx;

	/* Allow at most one atomic blocking TX per call so UI stays ~55-60 Hz during PatchRAM */
	bool did_blocking_tx = false;
	for (int hops = 0; hops < 4; hops++)
	{
		uint32_t now = ops->get_ms(ctx);

		switch ((bt_bcm_stage_t)st->stage)
		{
		case BCM_ST_POWER_ON:
		{
			bt_power_step_t pr;
			if (ops->power_on_step)
				pr = ops->power_on_step(ctx);
			else
				pr = ops->power_on(ctx) ? BT_POWER_STEP_DONE : BT_POWER_STEP_FAILED;

			if (pr == BT_POWER_STEP_BUSY)
				return BT_BCM_STEP_BUSY;
			if (pr == BT_POWER_STEP_FAILED)
			{
				st->stage = BCM_ST_FAILED;
				return BT_BCM_STEP_FAILED;
			}

			st->reset_attempt = 0;
			ops->rx_flush(ctx);
			_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 400);
			st->stage = BCM_ST_INIT_RESET;
			break;
		}

		case BCM_ST_INIT_RESET:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				st->reset_attempt++;
				if (st->reset_attempt < 3u)
				{
					st->wait_until_ms = now + 50u;
					st->stage = BCM_ST_INIT_RESET_WAIT;
					return BT_BCM_STEP_BUSY;
				}
				if (ops->log)
					ops->log(ctx, "BT_BCM: HCI_Reset failed after 3 attempts (no response on UART_D)");
				ops->power_off(ctx);
				st->stage = BCM_ST_FAILED;
				return BT_BCM_STEP_FAILED;
			}

			if (ops->log)
				ops->log(ctx, "BT_BCM: Initial HCI_Reset OK @ 115200");

			if (!st->skip_patchram && st->hcd && st->hcd_len > 0 &&
			    bt_bcm4356_validate_hcd(st->hcd, st->hcd_len, NULL))
			{
				_bcm_cmd_start(st, BCM_OP_DOWNLOAD_MINIDRV, NULL, 0, 500);
				st->stage = BCM_ST_MINIDRV_CMD;
			}
			else
			{
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
			}
			break;
		}

		case BCM_ST_INIT_RESET_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			ops->rx_flush(ctx);
			_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 400);
			st->stage = BCM_ST_INIT_RESET;
			break;

		case BCM_ST_MINIDRV_CMD:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				_begin_rom_fallback_reset(st);
				break;
			}

			/* Broadcom datasheet requires >= 50 ms settle time after Download_Minidriver */
			st->hcd_pos       = 0;
			st->hcd_cmds_sent = 0;
			st->wait_until_ms = now + 50u;
			st->stage         = BCM_ST_MINIDRV_WAIT;
			return BT_BCM_STEP_BUSY;
		}

		case BCM_ST_MINIDRV_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			if (!_start_next_hcd_cmd(st))
			{
				_begin_rom_fallback_reset(st);
				break;
			}
			break;

		case BCM_ST_HCD_CMD:
		{
			bool was_unsent = (st->tx_pos == 0u);
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (was_unsent && !ops->send_nb)
				did_blocking_tx = true;
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				_begin_rom_fallback_reset(st);
				break;
			}

			st->hcd_cmds_sent++;
			st->hcd_pos += 3u + (size_t)st->hcd_cur_plen;
			if (st->hcd_cur_op == BCM_OP_LAUNCH_RAM || st->hcd_pos + 3u > st->hcd_len)
			{
				/* Allow newly launched BCM4356 RAM firmware to boot (250 ms) */
				st->wait_until_ms = now + 250u;
				st->stage         = BCM_ST_LAUNCH_WAIT;
				return BT_BCM_STEP_BUSY;
			}

			if (!_start_next_hcd_cmd(st))
			{
				_begin_rom_fallback_reset(st);
				break;
			}
			/* Yield back to UI loop if this tick already performed an atomic 18ms TX */
			if (did_blocking_tx)
				return BT_BCM_STEP_BUSY;
			break;
		}

		case BCM_ST_LAUNCH_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			ops->rx_flush(ctx);
			st->info.patchram_loaded = true;
			st->info.patchram_cmds   = st->hcd_cmds_sent;

			/* Post-PatchRAM HCI_Reset (controller returns to 115200 after Launch_RAM) */
			ops->set_baud(ctx, BT_BCM_INITIAL_BAUD);
			st->reset_attempt = 0;
			st->wait_until_ms = now + 20u;
			st->stage         = BCM_ST_POST_PATCH_BAUD_WAIT;
			return BT_BCM_STEP_BUSY;

		case BCM_ST_POST_PATCH_BAUD_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 500);
			st->stage = BCM_ST_POST_PATCH_RESET;
			break;

		case BCM_ST_POST_PATCH_RESET:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				st->reset_attempt++;
				if (st->reset_attempt < 3u)
				{
					st->wait_until_ms = now + 50u;
					st->stage = BCM_ST_POST_PATCH_RESET_WAIT;
					return BT_BCM_STEP_BUSY;
				}
				/*
				 * Some Broadcom BCM4356A3 HCD images or fast host handoffs come up directly
				 * at operational baudrate after Launch_RAM: probe target_baud before falling
				 * back to a clean cold-reset ROM boot instead of giving up with BT: ERR.
				 */
				if (st->target_baud > BT_BCM_INITIAL_BAUD && ops->set_baud(ctx, st->target_baud))
				{
					if (ops->log)
						ops->log(ctx, "BT_BCM: Post-PatchRAM reset silent @ 115200 -> probing target baud");
					st->wait_until_ms = now + 20u;
					st->stage         = BCM_ST_POST_PATCH_PROBE_3M_WAIT;
					return BT_BCM_STEP_BUSY;
				}
				if (_begin_cold_rom_fallback(st, now, "BT_BCM: Post-PatchRAM reset failed -> cold ROM fallback"))
					return BT_BCM_STEP_BUSY;
				ops->power_off(ctx);
				st->stage = BCM_ST_FAILED;
				return BT_BCM_STEP_FAILED;
			}

			if (st->info.patchram_loaded && st->target_baud > BT_BCM_INITIAL_BAUD)
			{
				uint8_t params[6];
				params[0] = 0x00u;
				params[1] = 0x00u;
				params[2] = (uint8_t)(st->target_baud & 0xFFu);
				params[3] = (uint8_t)((st->target_baud >> 8) & 0xFFu);
				params[4] = (uint8_t)((st->target_baud >> 16) & 0xFFu);
				params[5] = (uint8_t)((st->target_baud >> 24) & 0xFFu);
				_bcm_cmd_start(st, BCM_OP_UPDATE_BAUDRATE, params, 6, 500);
				st->stage = BCM_ST_BAUD_CMD;
			}
			else
			{
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
			}
			break;
		}

		case BCM_ST_POST_PATCH_RESET_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			ops->rx_flush(ctx);
			_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 500);
			st->stage = BCM_ST_POST_PATCH_RESET;
			break;

		case BCM_ST_POST_PATCH_PROBE_3M_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			ops->rx_flush(ctx);
			_bcm_cmd_start(st, HCI_OP_RESET, NULL, 0, 500);
			st->stage = BCM_ST_POST_PATCH_PROBE_3M;
			break;

		case BCM_ST_POST_PATCH_PROBE_3M:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_OK)
			{
				st->info.active_baud = st->target_baud;
				if (ops->log)
					ops->log(ctx, "BT_BCM: Post-PatchRAM HCI_Reset OK @ target baud");
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
				break;
			}
			if (_begin_cold_rom_fallback(st, now, "BT_BCM: Post-PatchRAM reset failed -> cold ROM fallback"))
				return BT_BCM_STEP_BUSY;
			ops->power_off(ctx);
			st->stage = BCM_ST_FAILED;
			return BT_BCM_STEP_FAILED;
		}

		case BCM_ST_COLD_ROM_WAIT:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			st->stage = BCM_ST_POWER_ON;
			break;

		case BCM_ST_FALLBACK_RESET:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				if (_begin_cold_rom_fallback(st, now, "BT_BCM: Warm ROM fallback failed -> cold ROM fallback"))
					return BT_BCM_STEP_BUSY;
				ops->power_off(ctx);
				st->stage = BCM_ST_FAILED;
				return BT_BCM_STEP_FAILED;
			}
			_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
			st->stage = BCM_ST_READ_VER;
			break;
		}

		case BCM_ST_BAUD_CMD:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_FAIL)
			{
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
				break;
			}
			st->wait_until_ms = now + 20u;
			st->stage         = BCM_ST_BAUD_PRE_SWITCH;
			return BT_BCM_STEP_BUSY;
		}

		case BCM_ST_BAUD_PRE_SWITCH:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			if (ops->tx_idle && !ops->tx_idle(ctx))
				return BT_BCM_STEP_BUSY;
			if (!ops->set_baud(ctx, st->target_baud))
			{
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
				break;
			}
			st->wait_until_ms = now + 20u;
			st->stage         = BCM_ST_BAUD_POST_SWITCH;
			return BT_BCM_STEP_BUSY;

		case BCM_ST_BAUD_POST_SWITCH:
			if ((int32_t)(now - st->wait_until_ms) < 0)
				return BT_BCM_STEP_BUSY;
			ops->rx_flush(ctx);
			_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
			st->stage = BCM_ST_BAUD_PROBE;
			break;

		case BCM_ST_BAUD_PROBE:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_OK)
			{
				st->info.active_baud = st->target_baud;
				_parse_local_ver(st);
				_start_write_or_read_bd_addr(st);
			}
			else
			{
				/* Safe fallback to 115200 */
				ops->set_baud(ctx, BT_BCM_INITIAL_BAUD);
				ops->rx_flush(ctx);
				_bcm_cmd_start(st, HCI_OP_READ_LOCAL_VER, NULL, 0, 400);
				st->stage = BCM_ST_READ_VER;
			}
			break;
		}

		case BCM_ST_READ_VER:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_OK)
				_parse_local_ver(st);
			_start_write_or_read_bd_addr(st);
			break;
		}

		case BCM_ST_WRITE_BD_ADDR:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_OK)
				st->info.bd_addr_set = true;
			_bcm_cmd_start(st, HCI_OP_READ_BD_ADDR, NULL, 0, 400);
			st->stage = BCM_ST_READ_BD_ADDR;
			break;
		}

		case BCM_ST_READ_BD_ADDR:
		{
			bt_bcm_cmd_res_t cr = _bcm_cmd_step(st);
			if (cr == BCM_CMD_BUSY)
				return BT_BCM_STEP_BUSY;
			if (cr == BCM_CMD_OK && st->ret_len >= 7u)
				bt_addr_from_hci(st->ret_buf + 1, st->info.active_bd_addr);

			st->info.initialized = true;
			st->stage            = BCM_ST_DONE;
			return BT_BCM_STEP_DONE;
		}

		case BCM_ST_DONE:
			return BT_BCM_STEP_DONE;

		case BCM_ST_FAILED:
		default:
			return BT_BCM_STEP_FAILED;
		}
	}

	return BT_BCM_STEP_BUSY;
}

bool bt_bcm4356_init(const bt_transport_ops_t *ops, void *ctx,
                     const uint8_t *host_bd_addr,
                     const uint8_t *hcd, size_t hcd_len,
                     uint32_t target_baud,
                     bt_bcm_info_t *out_info)
{
	bt_bcm4356_async_t st;
	if (!bt_bcm4356_async_begin(&st, ops, ctx, host_bd_addr, hcd, hcd_len, target_baud))
		return false;

	bt_bcm_step_res_t res;
	while ((res = bt_bcm4356_async_step(&st)) == BT_BCM_STEP_BUSY)
	{
		if (ops->sleep_ms)
			ops->sleep_ms(ctx, 1);
	}

	if (res != BT_BCM_STEP_DONE)
		return false;

	if (out_info)
		*out_info = st.info;
	return true;
}

void bt_bcm4356_shutdown(const bt_transport_ops_t *ops, void *ctx, bt_bcm_info_t *info)
{
	if (ops && ops->power_off)
		ops->power_off(ctx);
	if (info)
		info->initialized = false;
}
