/*
 * StratosNX-CFW Stage 2 - Automated Host Simulation & Verification Test Suite
 *
 * IMPORTANT: This is an automated PC host test suite using a virtual BCM4356
 * HCI/L2CAP/Nintendo-HID simulator connected through the exact same
 * `bt_transport_ops_t` interface used by Stage 2 on Nintendo Switch.
 * Passing these tests validates protocol logic, state machines, binary formats,
 * memory safety, and teardown ordering; physical RF/UART_D validation still
 * requires running on real Nintendo Switch hardware.
 *
 * License: GNU GPLv2
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "bt_types.h"
#include "bt_transport.h"
#include "bt_db.h"
#include "bt_bcm4356.h"
#include "bt_hci.h"
#include "bt_l2cap.h"
#include "bt_nx_hid.h"
#include "bt_manager.h"
#include "boot_input.h"

/* =========================================================================
 * Minimal Test Assertion Harness
 * ========================================================================= */
static int s_tests_run = 0;
static int s_tests_failed = 0;
static int s_checks_passed = 0;

#define CHECK(cond, fmt, ...)                                                      \
	do                                                                             \
	{                                                                              \
		if (!(cond))                                                               \
		{                                                                          \
			fprintf(stderr, "  [FAIL] %s:%d: " fmt "\n", __FILE__, __LINE__,       \
			        ##__VA_ARGS__);                                                \
			return false;                                                          \
		}                                                                          \
		s_checks_passed++;                                                         \
	} while (0)

#define RUN_TEST(fn)                                                               \
	do                                                                             \
	{                                                                              \
		s_tests_run++;                                                             \
		printf("[TEST %02d] %s...\n", s_tests_run, #fn);                           \
		if (fn())                                                                  \
		{                                                                          \
			printf("  [PASS] %s\n", #fn);                                          \
		}                                                                          \
		else                                                                       \
		{                                                                          \
			s_tests_failed++;                                                      \
			printf("  [FAIL] %s\n", #fn);                                          \
		}                                                                          \
	} while (0)

/* =========================================================================
 * Virtual BCM4356 + Virtual Nintendo Switch Controller Simulator
 * ========================================================================= */
#define SIM_RX_RING_SZ  65536u
#define SIM_MAX_DEVS    4u

typedef struct _sim_ctrl_t
{
	bool     configured;
	uint8_t  canon_addr[6];
	uint8_t  expected_key[16];
	bool     expect_reversed_key;
	bool     accept_active_page;

	bool     acl_up;
	uint16_t handle;
	bool     authenticated;
	bool     encrypted;
	bool     ctrl_open;
	bool     intr_open;
	uint16_t remote_ctrl_cid;
	uint16_t remote_intr_cid;
	uint16_t remote_sdp_cid;
	uint16_t host_ctrl_cid;
	uint16_t host_intr_cid;
	uint16_t host_sdp_cid;
	bool     sdp_open;
	bool     drop_intr_cfg_rsp;
	uint8_t  l2cap_sig_id;

	uint32_t hid_subcmd_03_count;
	uint32_t hid_subcmd_30_count;
	uint32_t hid_subcmd_06_sleep_count;
	uint8_t  last_input_mode;
	uint8_t  last_player_leds;
} sim_ctrl_t;

typedef struct _sim_bcm_t
{
	bool     powered;
	uint32_t power_on_calls;
	uint32_t power_off_calls;
	uint32_t power_step_stage;
	uint32_t power_step_ts;
	uint32_t send_nb_calls;
	uint32_t sleep_calls;
	uint32_t baud;
	uint32_t now_ms;

	uint8_t  bd_addr_le[6];
	bool     minidrv_started;
	uint32_t write_ram_cmds;
	bool     patchram_launched;
	bool     post_launch_silent_115k;
	bool     post_launch_silent_all;
	uint8_t  scan_enable;
	uint16_t def_link_policy;
	uint8_t  last_accept_role;
	uint16_t last_hid_out_len;
	uint32_t l2_pending_rsps;
	uint32_t rem_feat_cmds;
	uint32_t rem_ver_cmds;
	uint32_t l2_info_reqs;
	uint32_t sdp_rsp_count;
	bool     sdp_saw_nintendo_vid;

	uint32_t pin_neg_replies;
	uint32_t io_cap_neg_replies;
	uint32_t conn_reject_cmds;
	uint32_t create_conn_cmds;
	uint32_t disconnect_cmds;

	/* Host -> Controller stream accumulator */
	uint8_t  tx_buf[4096];
	size_t   tx_len;

	/* Controller -> Host H4 RX ring */
	uint8_t  rx_ring[SIM_RX_RING_SZ];
	size_t   rx_head;
	size_t   rx_tail;

	sim_ctrl_t devs[SIM_MAX_DEVS];
} sim_bcm_t;

static uint16_t _le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void _put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void sim_rx_push(sim_bcm_t *sim, const uint8_t *data, size_t len)
{
	for (size_t i = 0; i < len; i++)
	{
		size_t next = (sim->rx_head + 1u) % SIM_RX_RING_SZ;
		if (next != sim->rx_tail)
		{
			sim->rx_ring[sim->rx_head] = data[i];
			sim->rx_head = next;
		}
	}
}

static void sim_emit_evt(sim_bcm_t *sim, uint8_t evt_code, const uint8_t *params, uint8_t plen)
{
	uint8_t hdr[3] = { 0x04u, evt_code, plen };
	sim_rx_push(sim, hdr, 3);
	if (plen > 0 && params)
		sim_rx_push(sim, params, plen);
}

static void sim_emit_cmd_complete(sim_bcm_t *sim, uint16_t opcode, const uint8_t *ret, uint8_t rlen)
{
	uint8_t p[3 + 255];
	p[0] = 1u; /* Num_HCI_Command_Packets */
	p[1] = (uint8_t)(opcode & 0xFFu);
	p[2] = (uint8_t)((opcode >> 8) & 0xFFu);
	if (rlen > 0 && ret)
		memcpy(p + 3, ret, rlen);
	sim_emit_evt(sim, HCI_EVT_CMD_COMPLETE, p, (uint8_t)(3u + rlen));
}

static void sim_emit_cmd_status(sim_bcm_t *sim, uint8_t status, uint16_t opcode)
{
	uint8_t p[4];
	p[0] = status;
	p[1] = 1u;
	p[2] = (uint8_t)(opcode & 0xFFu);
	p[3] = (uint8_t)((opcode >> 8) & 0xFFu);
	sim_emit_evt(sim, HCI_EVT_CMD_STATUS, p, 4);
}

/* Emit L2CAP PDU optionally split across multiple ACL fragments to test PB=0x02 + PB=0x01 reassembly */
static void sim_emit_acl_l2cap(sim_bcm_t *sim, uint16_t handle, uint16_t dst_cid,
                               const uint8_t *payload, uint16_t len, uint16_t frag_mtu)
{
	uint8_t pdu[1024];
	_put_le16(pdu + 0, len);
	_put_le16(pdu + 2, dst_cid);
	if (len > 0 && payload)
		memcpy(pdu + 4, payload, len);

	uint16_t total = (uint16_t)(4u + len);
	if (frag_mtu == 0 || frag_mtu > total)
		frag_mtu = total;

	uint16_t off = 0;
	bool first = true;
	while (off < total)
	{
		uint16_t chunk = total - off;
		if (chunk > frag_mtu)
			chunk = frag_mtu;

		uint8_t pb = first ? 0x02u : 0x01u;
		uint16_t hf = (uint16_t)((handle & 0x0FFFu) | ((uint16_t)pb << 12));
		uint8_t hdr[5];
		hdr[0] = 0x02u; /* H4 ACL */
		_put_le16(hdr + 1, hf);
		_put_le16(hdr + 3, chunk);
		sim_rx_push(sim, hdr, 5);
		sim_rx_push(sim, pdu + off, chunk);

		off = (uint16_t)(off + chunk);
		first = false;
	}
}

static void sim_emit_l2cap_sig(sim_bcm_t *sim, uint16_t handle, uint8_t code, uint8_t id,
                               const uint8_t *data, uint16_t dlen, uint16_t frag_mtu)
{
	uint8_t sig[128];
	sig[0] = code;
	sig[1] = id;
	_put_le16(sig + 2, dlen);
	if (dlen > 0 && data)
		memcpy(sig + 4, data, dlen);
	sim_emit_acl_l2cap(sim, handle, L2CAP_CID_SIGNALING, sig, (uint16_t)(4u + dlen), frag_mtu);
}

static sim_ctrl_t *sim_find_by_hci_addr(sim_bcm_t *sim, const uint8_t hci_le[6])
{
	uint8_t canon[6];
	bt_addr_from_hci(hci_le, canon);
	for (uint32_t i = 0; i < SIM_MAX_DEVS; i++)
	{
		if (sim->devs[i].configured && bt_addr_eq(sim->devs[i].canon_addr, canon))
			return &sim->devs[i];
	}
	return NULL;
}

static sim_ctrl_t *sim_find_by_handle(sim_bcm_t *sim, uint16_t handle)
{
	for (uint32_t i = 0; i < SIM_MAX_DEVS; i++)
	{
		if (sim->devs[i].configured && sim->devs[i].acl_up && sim->devs[i].handle == handle)
			return &sim->devs[i];
	}
	return NULL;
}

/* Controller-initiated L2CAP HID Control (0x0011) + Interrupt (0x0013) open */
static void sim_ctrl_open_l2cap_ctrl(sim_bcm_t *sim, sim_ctrl_t *dev, uint16_t frag_mtu)
{
	uint8_t p[4];
	_put_le16(p + 0, L2CAP_PSM_HID_CTRL);
	_put_le16(p + 2, dev->remote_ctrl_cid);
	sim_emit_l2cap_sig(sim, dev->handle, 0x02u /* CONN_REQ */, ++dev->l2cap_sig_id, p, 4, frag_mtu);
}

static void sim_ctrl_open_l2cap_intr(sim_bcm_t *sim, sim_ctrl_t *dev, uint16_t frag_mtu)
{
	uint8_t p[4];
	_put_le16(p + 0, L2CAP_PSM_HID_INTR);
	_put_le16(p + 2, dev->remote_intr_cid);
	sim_emit_l2cap_sig(sim, dev->handle, 0x02u /* CONN_REQ */, ++dev->l2cap_sig_id, p, 4, frag_mtu);
}

/* Handle one complete H4 HCI Command sent by the Stage 2 stack */
static void sim_handle_hci_cmd(sim_bcm_t *sim, uint16_t op, const uint8_t *p, uint8_t plen)
{
	uint8_t ok = 0x00u;

	switch (op)
	{
	case 0x0C03u: /* HCI_Reset */
		if (sim->patchram_launched)
		{
			if (sim->post_launch_silent_all)
				break; /* Simulate bricked/incompatible PatchRAM image -> forces cold ROM fallback */
			if (sim->post_launch_silent_115k && sim->baud == BT_BCM_INITIAL_BAUD)
				break; /* Simulate firmware that boots directly at 3 Mbaud after Launch_RAM */
		}
		sim->scan_enable = 0;
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case 0x1001u: /* Read_Local_Version_Information */
	{
		uint8_t r[9] = { 0x00u, 0x07u, 0x12u, 0x01u, 0x07u, 0x0Fu, 0x00u, 0x56u, 0x43u };
		sim_emit_cmd_complete(sim, op, r, sizeof(r));
		break;
	}

	case 0x1009u: /* Read_BD_ADDR */
	{
		uint8_t r[7];
		r[0] = 0x00u;
		memcpy(r + 1, sim->bd_addr_le, 6);
		sim_emit_cmd_complete(sim, op, r, 7);
		break;
	}

	case 0xFC2Eu: /* Broadcom Download_Minidriver */
		sim->minidrv_started = true;
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case 0xFC4Cu: /* Broadcom Write_RAM */
		sim->write_ram_cmds++;
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case 0xFC4Eu: /* Broadcom Launch_RAM */
		sim->patchram_launched = true;
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case 0xFC18u: /* Broadcom Update_UART_Baud_Rate */
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case 0xFC01u: /* Broadcom Write_BD_ADDR */
		if (plen >= 6)
			memcpy(sim->bd_addr_le, p, 6);
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case HCI_OP_WRITE_SCAN_ENABLE:
		if (plen >= 1)
			sim->scan_enable = p[0];
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case HCI_OP_WRITE_DEF_LINK_POLICY:
		if (plen >= 2)
			sim->def_link_policy = _le16(p);
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case HCI_OP_SET_EVENT_MASK:
	case HCI_OP_WRITE_LOCAL_NAME:
	case HCI_OP_WRITE_CLASS_OF_DEV:
	case HCI_OP_WRITE_AUTH_ENABLE:
	case HCI_OP_WRITE_SSP_MODE:
	case HCI_OP_WRITE_PAGE_SCAN_ACT:
	case HCI_OP_WRITE_PAGE_SCAN_TYPE:
	case HCI_OP_WRITE_LINK_SUP_TIMEOUT:
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;

	case HCI_OP_ACCEPT_CONN_REQ:
	{
		sim_emit_cmd_status(sim, 0x00u, op);
		if (plen >= 7)
			sim->last_accept_role = p[6];
		sim_ctrl_t *dev = (plen >= 6) ? sim_find_by_hci_addr(sim, p) : NULL;
		if (dev)
		{
			/* When Host requests Role=0x00 (Become Master), emit HCI_Role_Change before Conn_Complete */
			if (plen >= 7 && p[6] == 0x00u)
			{
				uint8_t rch[8];
				rch[0] = 0x00u; /* Status OK */
				bt_addr_to_hci(dev->canon_addr, rch + 1);
				rch[7] = 0x00u; /* New Role = Master */
				sim_emit_evt(sim, HCI_EVT_ROLE_CHANGE, rch, 8);
			}
			dev->acl_up = true;
			uint8_t ev[11];
			ev[0] = 0x00u; /* Status OK */
			_put_le16(ev + 1, dev->handle);
			bt_addr_to_hci(dev->canon_addr, ev + 3);
			ev[9] = 0x01u;  /* ACL */
			ev[10] = 0x00u; /* Encryption initially off */
			sim_emit_evt(sim, HCI_EVT_CONN_COMPLETE, ev, 11);
		}
		break;
	}

	case HCI_OP_REJECT_CONN_REQ:
		sim->conn_reject_cmds++;
		sim_emit_cmd_status(sim, 0x00u, op);
		break;

	case HCI_OP_CREATE_CONN:
	{
		sim->create_conn_cmds++;
		sim_emit_cmd_status(sim, 0x00u, op);
		sim_ctrl_t *dev = (plen >= 6) ? sim_find_by_hci_addr(sim, p) : NULL;
		uint8_t ev[11];
		if (dev && dev->accept_active_page)
		{
			dev->acl_up = true;
			ev[0] = 0x00u;
			_put_le16(ev + 1, dev->handle);
			bt_addr_to_hci(dev->canon_addr, ev + 3);
			ev[9] = 0x01u;
			ev[10] = 0x00u;
		}
		else
		{
			ev[0] = 0x04u; /* Page Timeout */
			_put_le16(ev + 1, 0x0000u);
			if (plen >= 6)
				memcpy(ev + 3, p, 6);
			else
				memset(ev + 3, 0, 6);
			ev[9] = 0x01u;
			ev[10] = 0x00u;
		}
		sim_emit_evt(sim, HCI_EVT_CONN_COMPLETE, ev, 11);
		break;
	}

	case HCI_OP_AUTH_REQUESTED:
	{
		sim_emit_cmd_status(sim, 0x00u, op);
		uint16_t handle = (plen >= 2) ? _le16(p) : 0;
		sim_ctrl_t *dev = sim_find_by_handle(sim, handle);
		if (dev)
		{
			uint8_t le_addr[6];
			bt_addr_to_hci(dev->canon_addr, le_addr);
			sim_emit_evt(sim, HCI_EVT_LINK_KEY_REQ, le_addr, 6);
		}
		break;
	}

	case HCI_OP_LINK_KEY_REQ_REPLY:
	{
		uint8_t ret[7];
		ret[0] = 0x00u;
		if (plen >= 6)
			memcpy(ret + 1, p, 6);
		sim_emit_cmd_complete(sim, op, ret, 7);

		sim_ctrl_t *dev = (plen >= 22) ? sim_find_by_hci_addr(sim, p) : NULL;
		if (dev)
		{
			uint8_t expected[16];
			if (dev->expect_reversed_key)
				bt_link_key_reverse(dev->expected_key, expected);
			else
				memcpy(expected, dev->expected_key, 16);

			bool match = (memcmp(p + 6, expected, 16) == 0);
			uint8_t ev[3];
			ev[0] = match ? 0x00u : 0x05u; /* 0x05 = Authentication Failure */
			_put_le16(ev + 1, dev->handle);
			dev->authenticated = match;
			sim_emit_evt(sim, HCI_EVT_AUTH_COMPLETE, ev, 3);
		}
		break;
	}

	case HCI_OP_LINK_KEY_REQ_NEG_REPLY:
	{
		uint8_t ret[7] = { 0 };
		if (plen >= 6)
			memcpy(ret + 1, p, 6);
		sim_emit_cmd_complete(sim, op, ret, 7);
		break;
	}

	case HCI_OP_PIN_CODE_REQ_NEG_REPLY:
	{
		sim->pin_neg_replies++;
		uint8_t ret[7] = { 0 };
		if (plen >= 6)
			memcpy(ret + 1, p, 6);
		sim_emit_cmd_complete(sim, op, ret, 7);
		break;
	}

	case HCI_OP_IO_CAP_REQ_NEG_REPLY:
	{
		sim->io_cap_neg_replies++;
		uint8_t ret[7] = { 0 };
		if (plen >= 6)
			memcpy(ret + 1, p, 6);
		sim_emit_cmd_complete(sim, op, ret, 7);
		break;
	}

	case HCI_OP_SET_CONN_ENCRYPTION:
	{
		sim_emit_cmd_status(sim, 0x00u, op);
		uint16_t handle = (plen >= 2) ? _le16(p) : 0;
		uint8_t en = (plen >= 3) ? p[2] : 0;
		sim_ctrl_t *dev = sim_find_by_handle(sim, handle);
		if (dev)
		{
			dev->encrypted = (en != 0);
			uint8_t ev[4];
			ev[0] = 0x00u;
			_put_le16(ev + 1, dev->handle);
			ev[3] = en;
			sim_emit_evt(sim, HCI_EVT_ENCRYPTION_CHANGE, ev, 4);
		}
		break;
	}

	case HCI_OP_READ_REMOTE_FEATURES:
	{
		sim->rem_feat_cmds++;
		sim_emit_cmd_status(sim, 0x00u, op);
		uint16_t handle = (plen >= 2) ? _le16(p) : 0;
		uint8_t ev[11];
		memset(ev, 0, sizeof(ev));
		ev[0] = 0x00u;
		_put_le16(ev + 1, handle);
		ev[3] = 0xFFu;
		sim_emit_evt(sim, HCI_EVT_READ_REM_FEATURES_CMP, ev, 11);
		break;
	}

	case HCI_OP_READ_REMOTE_VERSION:
	{
		sim->rem_ver_cmds++;
		sim_emit_cmd_status(sim, 0x00u, op);
		uint16_t handle = (plen >= 2) ? _le16(p) : 0;
		uint8_t ev[8];
		ev[0] = 0x00u;
		_put_le16(ev + 1, handle);
		ev[3] = 0x08u; /* BT 4.2 */
		_put_le16(ev + 4, 0x000Fu); /* Broadcom */
		_put_le16(ev + 6, 0x220Eu);
		sim_emit_evt(sim, HCI_EVT_READ_REM_VERSION_CMP, ev, 8);
		break;
	}

	case HCI_OP_DISCONNECT:
	{
		sim->disconnect_cmds++;
		sim_emit_cmd_status(sim, 0x00u, op);
		uint16_t handle = (plen >= 2) ? _le16(p) : 0;
		uint8_t reason = (plen >= 3) ? p[2] : 0x13u;
		sim_ctrl_t *dev = sim_find_by_handle(sim, handle);
		if (dev)
		{
			dev->acl_up = false;
			dev->authenticated = false;
			dev->encrypted = false;
			dev->ctrl_open = false;
			dev->intr_open = false;
			uint8_t ev[4];
			ev[0] = 0x00u;
			_put_le16(ev + 1, handle);
			ev[3] = reason;
			sim_emit_evt(sim, HCI_EVT_DISCONN_COMPLETE, ev, 4);
		}
		break;
	}

	default:
		sim_emit_cmd_complete(sim, op, &ok, 1);
		break;
	}
}

/* Handle one H4 ACL packet sent by Stage 2 stack */
static void sim_handle_hci_acl(sim_bcm_t *sim, uint16_t handle, const uint8_t *acl, uint16_t len)
{
	sim_ctrl_t *dev = sim_find_by_handle(sim, handle);
	if (!dev || len < 4)
		return;

	uint16_t l2_len = _le16(acl + 0);
	uint16_t dst_cid = _le16(acl + 2);
	if ((uint16_t)(4u + l2_len) > len)
		return;

	const uint8_t *pay = acl + 4;

	if (dst_cid == L2CAP_CID_SIGNALING && l2_len >= 4)
	{
		uint8_t code = pay[0];
		uint8_t id   = pay[1];
		uint16_t sl  = _le16(pay + 2);
		const uint8_t *sd = pay + 4;
		if ((uint16_t)(4u + sl) > l2_len)
			return;

		switch (code)
		{
		case 0x02u: /* L2CAP Conn Req from Host (active page) */
			if (sl >= 4)
			{
				uint16_t psm = _le16(sd + 0);
				uint16_t host_cid = _le16(sd + 2);
				uint16_t rem_cid = (psm == L2CAP_PSM_HID_CTRL) ? dev->remote_ctrl_cid : dev->remote_intr_cid;
				if (psm == L2CAP_PSM_HID_CTRL)
					dev->host_ctrl_cid = host_cid;
				else if (psm == L2CAP_PSM_HID_INTR)
					dev->host_intr_cid = host_cid;

				uint8_t rsp[8];
				_put_le16(rsp + 0, rem_cid);
				_put_le16(rsp + 2, host_cid);
				_put_le16(rsp + 4, 0x0000u); /* Success */
				_put_le16(rsp + 6, 0x0000u);
				sim_emit_l2cap_sig(sim, handle, 0x03u /* CONN_RSP */, id, rsp, 8, 0);

				/* Also send our Config Req to Host */
				uint8_t cfg[8];
				_put_le16(cfg + 0, host_cid);
				_put_le16(cfg + 2, 0x0000u);
				cfg[4] = 0x01u; cfg[5] = 0x02u; _put_le16(cfg + 6, 672u);
				sim_emit_l2cap_sig(sim, handle, 0x04u /* CFG_REQ */, ++dev->l2cap_sig_id, cfg, 8, 0);
			}
			break;

		case 0x03u: /* L2CAP Conn Rsp from Host (passive reconnect) */
			if (sl >= 8)
			{
				uint16_t host_cid = _le16(sd + 0);
				uint16_t rem_cid  = _le16(sd + 2);
				uint16_t result   = _le16(sd + 4);
				if (result == 0x0001u)
				{
					/* Connection Pending (Auth Pending) - wait for follow-up Success */
					sim->l2_pending_rsps++;
					break;
				}
				if (rem_cid == dev->remote_ctrl_cid)
					dev->host_ctrl_cid = host_cid;
				else if (rem_cid == dev->remote_intr_cid)
					dev->host_intr_cid = host_cid;
				else if (rem_cid == dev->remote_sdp_cid)
					dev->host_sdp_cid = host_cid;

				uint8_t cfg[8];
				_put_le16(cfg + 0, host_cid);
				_put_le16(cfg + 2, 0x0000u);
				cfg[4] = 0x01u; cfg[5] = 0x02u; _put_le16(cfg + 6, 672u);
				sim_emit_l2cap_sig(sim, handle, 0x04u /* CFG_REQ */, ++dev->l2cap_sig_id, cfg, 8, 0);
			}
			break;

		case 0x04u: /* L2CAP Config Req from Host */
			if (sl >= 4)
			{
				uint16_t rem_cid = _le16(sd + 0);
				uint16_t host_cid = 0;
				if (rem_cid == dev->remote_ctrl_cid)      host_cid = dev->host_ctrl_cid;
				else if (rem_cid == dev->remote_intr_cid) host_cid = dev->host_intr_cid;
				else if (rem_cid == dev->remote_sdp_cid)  host_cid = dev->host_sdp_cid;

				if (rem_cid == dev->remote_intr_cid && dev->drop_intr_cfg_rsp)
				{
					/* Simulate GameSir quirk: silently drop CFG_RSP on HID Interrupt! */
					dev->intr_open = true;
					break;
				}

				uint8_t rsp[6];
				_put_le16(rsp + 0, host_cid);
				_put_le16(rsp + 2, 0x0000u);
				_put_le16(rsp + 4, 0x0000u); /* Success */
				sim_emit_l2cap_sig(sim, handle, 0x05u /* CFG_RSP */, id, rsp, 6, 0);

				if (rem_cid == dev->remote_sdp_cid)
				{
					dev->sdp_open = true;
				}
				else if (rem_cid == dev->remote_ctrl_cid)
				{
					dev->ctrl_open = true;
					/* For passive controller-initiated connect, immediately open HID Intr next! */
					if (!dev->intr_open && dev->host_intr_cid == 0)
						sim_ctrl_open_l2cap_intr(sim, dev, 7u /* fragmented ACL test */);
				}
				else if (rem_cid == dev->remote_intr_cid)
				{
					dev->intr_open = true;
				}
			}
			break;

		case 0x05u: /* L2CAP Config Rsp from Host */
			break;

		case 0x0Au: /* L2CAP Info Req from Host */
			if (sl >= 2)
			{
				sim->l2_info_reqs++;
				uint16_t itype = _le16(sd + 0);
				uint8_t rsp[8];
				_put_le16(rsp + 0, itype);
				_put_le16(rsp + 2, 0x0000u); /* Success */
				rsp[4] = 0x80u; rsp[5] = 0x00u; rsp[6] = 0x00u; rsp[7] = 0x00u;
				sim_emit_l2cap_sig(sim, handle, 0x0Bu /* INFO_RSP */, id, rsp, 8, 0);
			}
			break;
		}
	}
	else if (dst_cid == dev->remote_sdp_cid && l2_len >= 7 && dev->remote_sdp_cid != 0)
	{
		if (pay[0] == 0x07u || pay[0] == 0x05u || pay[0] == 0x03u)
		{
			sim->sdp_rsp_count++;
			for (uint16_t i = 0; i + 2u <= l2_len; i++)
			{
				if (pay[i] == 0x05u && pay[i + 1u] == 0x7Eu)
					sim->sdp_saw_nintendo_vid = true;
			}
		}
	}
	else if (dst_cid == dev->remote_intr_cid && l2_len >= 12)
	{
		/* Nintendo Switch HID Output Report over HIDP 0xA2 */
		if (pay[0] == 0xA2u && pay[1] == 0x01u)
		{
			sim->last_hid_out_len = l2_len;
			uint8_t subcmd = pay[11];
			uint8_t arg0   = (l2_len >= 13) ? pay[12] : 0;

			if (subcmd == 0x03u)
			{
				dev->hid_subcmd_03_count++;
				dev->last_input_mode = arg0;
			}
			else if (subcmd == 0x30u)
			{
				dev->hid_subcmd_30_count++;
				dev->last_player_leds = arg0;
			}
			else if (subcmd == 0x06u && arg0 == 0x00u)
			{
				dev->hid_subcmd_06_sleep_count++;
			}

			/* Send back a realistic Nintendo 0x21 Subcommand ACK input report */
			uint8_t rep[50];
			memset(rep, 0, sizeof(rep));
			rep[0]  = 0xA1u;
			rep[1]  = 0x21u; /* Subcmd reply */
			rep[2]  = 0x01u; /* Timer */
			rep[3]  = 0x80u; /* Battery full */
			/* Neutral sticks: X=2048 (0x800), Y=2048 (0x800) */
			rep[7]  = 0x00u; rep[8]  = 0x08u; rep[9]  = 0x80u;
			rep[10] = 0x00u; rep[11] = 0x08u; rep[12] = 0x80u;
			rep[14] = 0x80u; /* ACK bit set */
			rep[15] = subcmd;
			sim_emit_acl_l2cap(sim, handle, dev->host_intr_cid, rep, sizeof(rep), 0);
		}
	}
}

/* Parse buffered Host->Controller H4 stream */
static void sim_process_tx(sim_bcm_t *sim)
{
	size_t pos = 0;
	while (pos < sim->tx_len)
	{
		uint8_t type = sim->tx_buf[pos];
		if (type == 0x01u) /* HCI CMD */
		{
			if (sim->tx_len - pos < 4u)
				break;
			uint16_t op = _le16(sim->tx_buf + pos + 1);
			uint8_t plen = sim->tx_buf[pos + 3];
			if (sim->tx_len - pos < (size_t)(4u + plen))
				break;
			sim_handle_hci_cmd(sim, op, sim->tx_buf + pos + 4, plen);
			pos += 4u + (size_t)plen;
		}
		else if (type == 0x02u) /* HCI ACL */
		{
			if (sim->tx_len - pos < 5u)
				break;
			uint16_t handle = _le16(sim->tx_buf + pos + 1) & 0x0FFFu;
			uint16_t alen   = _le16(sim->tx_buf + pos + 3);
			if (sim->tx_len - pos < (size_t)(5u + alen))
				break;
			sim_handle_hci_acl(sim, handle, sim->tx_buf + pos + 5, alen);
			pos += 5u + (size_t)alen;
		}
		else
		{
			pos++;
		}
	}

	if (pos > 0)
	{
		size_t rem = sim->tx_len - pos;
		if (rem > 0)
			memmove(sim->tx_buf, sim->tx_buf + pos, rem);
		sim->tx_len = rem;
	}
}

/* bt_transport_ops_t implementation backed by sim_bcm_t */
static bool sim_power_on(void *ctx)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	sim->powered = true;
	sim->power_on_calls++;
	sim->baud = 115200u;
	sim->rx_head = sim->rx_tail = 0;
	sim->tx_len = 0;
	return true;
}

static void sim_power_off(void *ctx)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	sim->powered = false;
	sim->power_off_calls++;
	sim->power_step_stage = 0;
	sim->patchram_launched = false;
	sim->minidrv_started = false;
}

static bool sim_set_baud(void *ctx, uint32_t baud)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	sim->baud = baud;
	return true;
}

static bool sim_send(void *ctx, const uint8_t *data, size_t len)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	if (!sim->powered || !data || sim->tx_len + len > sizeof(sim->tx_buf))
		return false;
	memcpy(sim->tx_buf + sim->tx_len, data, len);
	sim->tx_len += len;
	sim_process_tx(sim);
	return true;
}

static size_t sim_recv(void *ctx, uint8_t *out, size_t max_len)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	size_t n = 0;
	while (n < max_len && sim->rx_tail != sim->rx_head)
	{
		out[n++] = sim->rx_ring[sim->rx_tail];
		sim->rx_tail = (sim->rx_tail + 1u) % SIM_RX_RING_SZ;
	}
	return n;
}

static size_t sim_rx_avail(void *ctx)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	return (sim->rx_head + SIM_RX_RING_SZ - sim->rx_tail) % SIM_RX_RING_SZ;
}

static void sim_rx_flush(void *ctx)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	sim->rx_tail = sim->rx_head;
}

static uint32_t sim_get_ms(void *ctx)
{
	return ((sim_bcm_t *)ctx)->now_ms;
}

static void sim_sleep_ms(void *ctx, uint32_t ms)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	sim->sleep_calls++;
	sim->now_ms += ms;
}

static bt_power_step_t sim_power_on_step(void *ctx)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	if (sim->powered)
		return BT_POWER_STEP_DONE;

	if (sim->power_step_stage == 0u)
	{
		sim->power_step_ts    = sim->now_ms;
		sim->power_step_stage = 1u;
		return BT_POWER_STEP_BUSY;
	}
	if (sim->power_step_stage == 1u)
	{
		if ((int32_t)(sim->now_ms - sim->power_step_ts) < 30)
			return BT_POWER_STEP_BUSY;
		sim->power_step_ts    = sim->now_ms;
		sim->power_step_stage = 2u;
		return BT_POWER_STEP_BUSY;
	}
	if ((int32_t)(sim->now_ms - sim->power_step_ts) < 20)
		return BT_POWER_STEP_BUSY;

	sim->power_step_stage = 0u;
	sim_power_on(ctx);
	return BT_POWER_STEP_DONE;
}

static size_t sim_send_nb(void *ctx, const uint8_t *data, size_t len)
{
	sim_bcm_t *sim = (sim_bcm_t *)ctx;
	if (!sim->powered || !data || len == 0)
		return 0;
	sim->send_nb_calls++;
	/* Simulate 4-byte partial HW TX FIFO chunks to exercise multi-tick streaming! */
	size_t chunk = (len > 4u) ? 4u : len;
	if (sim->tx_len + chunk > sizeof(sim->tx_buf))
		return 0;
	memcpy(sim->tx_buf + sim->tx_len, data, chunk);
	sim->tx_len += chunk;
	sim_process_tx(sim);
	return chunk;
}

static bool sim_tx_idle(void *ctx)
{
	(void)ctx;
	return true;
}

/* Simulate real Switch FAT32 bt_boot_log_line() ~5ms latency to catch clock-ordering bugs! */
static void sim_log_advance_ms(void *ctx, const char *msg)
{
	(void)msg;
	((sim_bcm_t *)ctx)->now_ms += 5u;
}

static const bt_transport_ops_t s_sim_ops = {
	.power_on     = sim_power_on,
	.power_off    = sim_power_off,
	.set_baud     = sim_set_baud,
	.send         = sim_send,
	.recv         = sim_recv,
	.rx_available = sim_rx_avail,
	.rx_flush     = sim_rx_flush,
	.get_ms       = sim_get_ms,
	.sleep_ms     = sim_sleep_ms,
	.log          = sim_log_advance_ms,
};

static const bt_transport_ops_t s_sim_async_ops = {
	.power_on      = sim_power_on,
	.power_off     = sim_power_off,
	.set_baud      = sim_set_baud,
	.send          = sim_send,
	.recv          = sim_recv,
	.rx_available  = sim_rx_avail,
	.rx_flush      = sim_rx_flush,
	.get_ms        = sim_get_ms,
	.sleep_ms      = sim_sleep_ms,
	.log           = sim_log_advance_ms,
	.power_on_step = sim_power_on_step,
	.send_nb       = sim_send_nb,
	.tx_idle       = sim_tx_idle,
};

/* Helpers to inject synthetic Switch 0x30 Full Input Report and 0x3F Basic Report */
static void pack_stick(uint8_t out[3], uint16_t x, uint16_t y)
{
	out[0] = (uint8_t)(x & 0xFFu);
	out[1] = (uint8_t)(((x >> 8) & 0x0Fu) | ((y & 0x0Fu) << 4));
	out[2] = (uint8_t)((y >> 4) & 0xFFu);
}

static void sim_send_nx_report_30(sim_bcm_t *sim, sim_ctrl_t *dev,
                                  uint32_t buttons,
                                  uint16_t lx, uint16_t ly,
                                  uint16_t rx, uint16_t ry,
                                  uint16_t frag_mtu)
{
	uint8_t rep[50];
	memset(rep, 0, sizeof(rep));
	rep[0] = 0xA1u;
	rep[1] = 0x30u;
	rep[2] = 0x42u; /* timer */
	rep[3] = 0x80u; /* battery */
	rep[4] = (uint8_t)(buttons & 0xFFu);
	rep[5] = (uint8_t)((buttons >> 8) & 0xFFu);
	rep[6] = (uint8_t)((buttons >> 16) & 0xFFu);
	pack_stick(rep + 7,  lx, ly);
	pack_stick(rep + 10, rx, ry);
	sim_emit_acl_l2cap(sim, dev->handle, dev->host_intr_cid, rep, sizeof(rep), frag_mtu);
}

static void sim_send_nx_report_3f(sim_bcm_t *sim, sim_ctrl_t *dev,
                                  uint8_t b0, uint8_t b1, uint8_t hat)
{
	uint8_t rep[13];
	memset(rep, 0, sizeof(rep));
	rep[0] = 0xA1u;
	rep[1] = 0x3Fu;
	rep[2] = b0;
	rep[3] = b1;
	rep[4] = hat;
	sim_emit_acl_l2cap(sim, dev->handle, dev->host_intr_cid, rep, sizeof(rep), 0);
}

/* Build synthetic Atmosphere bluetooth_devices.db buffer */
static size_t build_test_ams_db(uint8_t *out, size_t max_len)
{
	static const uint8_t mac_jcl[6]   = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x01 };
	static const uint8_t mac_jcr[6]   = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x02 };
	static const uint8_t mac_pro[6]   = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x03 };
	static const uint8_t mac_audio[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01 };
	static const uint8_t mac_nokey[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };

	const uint64_t total = 7u;
	size_t need = 8u + (size_t)total * BT_AMS_RECORD_SIZE;
	if (need > max_len)
		return 0;

	memset(out, 0, need);
	memcpy(out, &total, 8u);

	bt_ams_device_record_t *recs = (bt_ams_device_record_t *)(out + 8u);

	/* 0: Older Pro Controller entry (must be overridden by entry 4!) */
	memcpy(recs[0].address, mac_pro, 6);
	strcpy(recs[0].name, "Pro Controller");
	memset(recs[0].link_key, 0xAA, 16);
	recs[0].link_key_present = 1;
	recs[0].vid = BT_VID_NINTENDO;
	recs[0].pid = BT_PID_PRO_CONTROLLER;

	/* 1: Invalid record with link_key_present == 0 (must be skipped) */
	memcpy(recs[1].address, mac_nokey, 6);
	strcpy(recs[1].name2, "Broken Pairing");
	recs[1].link_key_present = 0;

	/* 2: Zero-MAC empty slot (must be skipped) */
	recs[2].link_key_present = 1;
	memset(recs[2].link_key, 0x55, 16);

	/* 3: Non-Nintendo BT Audio headset (valid paired, BT_CTRL_UNKNOWN) */
	memcpy(recs[3].address, mac_audio, 6);
	strcpy(recs[3].name2, "WH-1000XM5");
	for (int i = 0; i < 16; i++) recs[3].link_key[i] = (uint8_t)(0x40 + i);
	recs[3].link_key_present = 1;
	recs[3].vid = 0x054Cu;
	recs[3].pid = 0x0CE0u;

	/* 4: Newest Pro Controller entry (overrides entry 0!) */
	memcpy(recs[4].address, mac_pro, 6);
	strcpy(recs[4].name, "Pro Controller");
	for (int i = 0; i < 16; i++) recs[4].link_key[i] = (uint8_t)(0x30 + i);
	recs[4].link_key_present = 1;
	recs[4].vid = BT_VID_NINTENDO;
	recs[4].pid = BT_PID_PRO_CONTROLLER;

	/* 5: Joy-Con (L) (HOS 13+ name2) */
	memcpy(recs[5].address, mac_jcl, 6);
	strcpy(recs[5].name2, "Joy-Con (L)");
	for (int i = 0; i < 16; i++) recs[5].link_key[i] = (uint8_t)(0x10 + i);
	recs[5].link_key_present = 1;
	recs[5].vid = BT_VID_NINTENDO;
	recs[5].pid = BT_PID_JOYCON_L;

	/* 6: Joy-Con (R) (HOS 13+ name2) */
	memcpy(recs[6].address, mac_jcr, 6);
	strcpy(recs[6].name2, "Joy-Con (R)");
	for (int i = 0; i < 16; i++) recs[6].link_key[i] = (uint8_t)(0x20 + i);
	recs[6].link_key_present = 1;
	recs[6].vid = BT_VID_NINTENDO;
	recs[6].pid = BT_PID_JOYCON_R;

	return need;
}

static size_t build_test_host_info(uint8_t *out, size_t max_len, const uint8_t bd_addr[6])
{
	if (max_len < sizeof(stratos_bt_host_info_t))
		return 0;
	stratos_bt_host_info_t hi;
	memset(&hi, 0, sizeof(hi));
	hi.magic      = STRATOS_BT_HOST_INFO_MAGIC;
	hi.version    = STRATOS_BT_HOST_INFO_VERSION;
	memcpy(hi.bd_addr, bd_addr, 6);
	hi.hw_type    = 3u; /* Iowa (Mariko V2) */
	hi.flags      = STRATOS_BT_HOST_FLAG_BDADDR_VALID |
	                STRATOS_BT_HOST_FLAG_HCD_VALID |
	                STRATOS_BT_HOST_FLAG_DB_SYNCED;
	hi.db_entries = 7u;
	hi.crc32      = bt_crc32(&hi, sizeof(hi) - sizeof(hi.crc32));
	memcpy(out, &hi, sizeof(hi));
	return sizeof(hi);
}

static size_t build_test_hcd(uint8_t *out, size_t max_len)
{
	/* Two 0xFC4C Write_RAM commands + one 0xFC4E Launch_RAM command */
	size_t pos = 0;
	if (max_len < 64u)
		return 0;

	/* Cmd 1: 0xFC4C, len=8 (4-byte addr + 4-byte data) */
	out[pos++] = 0x4Cu; out[pos++] = 0xFCu; out[pos++] = 0x08u;
	out[pos++] = 0x00u; out[pos++] = 0x00u; out[pos++] = 0x20u; out[pos++] = 0x00u;
	out[pos++] = 0x11u; out[pos++] = 0x22u; out[pos++] = 0x33u; out[pos++] = 0x44u;

	/* Cmd 2: 0xFC4C, len=8 */
	out[pos++] = 0x4Cu; out[pos++] = 0xFCu; out[pos++] = 0x08u;
	out[pos++] = 0x04u; out[pos++] = 0x00u; out[pos++] = 0x20u; out[pos++] = 0x00u;
	out[pos++] = 0x55u; out[pos++] = 0x66u; out[pos++] = 0x77u; out[pos++] = 0x88u;

	/* Cmd 3: 0xFC4E Launch_RAM, len=4 */
	out[pos++] = 0x4Eu; out[pos++] = 0xFCu; out[pos++] = 0x04u;
	out[pos++] = 0xFFu; out[pos++] = 0xFFu; out[pos++] = 0xFFu; out[pos++] = 0xFFu;

	return pos;
}

static void sim_configure_default_devs(sim_bcm_t *sim)
{
	static const uint8_t mac_jcl[6] = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x01 };
	static const uint8_t mac_jcr[6] = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x02 };
	static const uint8_t mac_pro[6] = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x03 };

	memset(sim->devs, 0, sizeof(sim->devs));

	/* Dev 0: Joy-Con (L) - real HOS stores Link Keys reversed vs HCI wire order */
	sim->devs[0].configured          = true;
	sim->devs[0].expect_reversed_key = true;
	memcpy(sim->devs[0].canon_addr, mac_jcl, 6);
	for (int i = 0; i < 16; i++) sim->devs[0].expected_key[i] = (uint8_t)(0x10 + i);
	sim->devs[0].handle              = 0x000Bu;
	sim->devs[0].remote_ctrl_cid     = 0x0040u;
	sim->devs[0].remote_intr_cid     = 0x0041u;

	/* Dev 1: Joy-Con (R) */
	sim->devs[1].configured          = true;
	sim->devs[1].expect_reversed_key = true;
	memcpy(sim->devs[1].canon_addr, mac_jcr, 6);
	for (int i = 0; i < 16; i++) sim->devs[1].expected_key[i] = (uint8_t)(0x20 + i);
	sim->devs[1].handle              = 0x000Cu;
	sim->devs[1].remote_ctrl_cid     = 0x0050u;
	sim->devs[1].remote_intr_cid     = 0x0051u;

	/* Dev 2: Pro Controller */
	sim->devs[2].configured          = true;
	sim->devs[2].expect_reversed_key = true;
	memcpy(sim->devs[2].canon_addr, mac_pro, 6);
	for (int i = 0; i < 16; i++) sim->devs[2].expected_key[i] = (uint8_t)(0x30 + i);
	sim->devs[2].handle              = 0x000Du;
	sim->devs[2].remote_ctrl_cid     = 0x0060u;
	sim->devs[2].remote_intr_cid     = 0x0061u;
}

static void sim_pump(bt_manager_t *mgr, sim_bcm_t *sim, int ticks, uint32_t step_ms)
{
	for (int i = 0; i < ticks; i++)
	{
		bt_manager_poll(mgr);
		sim->now_ms += step_ms;
	}
}

/* =========================================================================
 * TEST 1: Stage 1 size & Stage 2 SNX2 binary header + CRC32 validation
 * ========================================================================= */
typedef struct __attribute__((packed)) _test_s2_hdr_t
{
	uint32_t magic;
	uint32_t version;
	uint32_t load_addr;
	uint32_t entry_addr;
	uint32_t image_size;
	uint32_t payload_crc32;
	uint32_t bss_end;
	uint32_t flags;
	uint8_t  reserved[32];
} test_s2_hdr_t;

static bool test_stage2_image_validation(void)
{
	/* Verify Stage 1 payload.bin fits comfortably inside 128 KiB IRAM window */
	FILE *f1 = fopen("output/payload.bin", "rb");
	CHECK(f1 != NULL, "output/payload.bin missing");
	fseek(f1, 0, SEEK_END);
	long sz1 = ftell(f1);
	fclose(f1);
	CHECK(sz1 > 32768 && sz1 <= 131072, "Stage 1 size out of IRAM bounds: %ld B", sz1);

	/* Load real compiled Stage 2 bootmenu.bin and run Stage 1's exact validation checks */
	FILE *f2 = fopen("output/bootmenu.bin", "rb");
	CHECK(f2 != NULL, "output/bootmenu.bin missing");
	fseek(f2, 0, SEEK_END);
	long sz2 = ftell(f2);
	fseek(f2, 0, SEEK_SET);
	CHECK(sz2 > 64 && sz2 < 0x400000, "Stage 2 file size invalid: %ld B", sz2);

	uint8_t *buf = (uint8_t *)malloc((size_t)sz2);
	CHECK(buf != NULL, "malloc failed");
	CHECK(fread(buf, 1, (size_t)sz2, f2) == (size_t)sz2, "fread failed");
	fclose(f2);

	const test_s2_hdr_t *hdr = (const test_s2_hdr_t *)buf;
	CHECK(hdr->magic == 0x32584E53u, "Bad SNX2 magic: 0x%08X", hdr->magic);
	CHECK(hdr->version == 1u, "Bad ABI version: %u", hdr->version);
	CHECK(hdr->load_addr == 0x81000000u, "Bad load_addr: 0x%08X", hdr->load_addr);
	CHECK(hdr->entry_addr == 0x81000040u, "Bad entry_addr: 0x%08X", hdr->entry_addr);
	CHECK(hdr->image_size == (uint32_t)sz2, "image_size mismatch: %u vs %ld", hdr->image_size, sz2);
	CHECK(hdr->bss_end > 0x81000040u && hdr->bss_end < 0x81F00000u,
	      "bss_end out of DRAM window: 0x%08X", hdr->bss_end);
	CHECK((hdr->flags & 1u) != 0, "STAGE2_FLAG_BT_ENABLED not set");

	uint32_t crc = bt_crc32(buf + 64u, (size_t)sz2 - 64u);
	CHECK(crc == hdr->payload_crc32, "CRC32 mismatch: calc=0x%08X hdr=0x%08X",
	      crc, hdr->payload_crc32);

	/* Corrupt 1 bit and verify Stage 1 CRC32 check catches it for safe fallback */
	buf[sz2 - 1] ^= 0x01u;
	uint32_t bad_crc = bt_crc32(buf + 64u, (size_t)sz2 - 64u);
	CHECK(bad_crc != hdr->payload_crc32, "Corrupted payload must fail CRC32 check");

	free(buf);
	return true;
}

/* =========================================================================
 * TEST 2: Atmosphere bluetooth_devices.db + host_info.bin parsing
 * ========================================================================= */
static bool test_atmosphere_db_and_host_info(void)
{
	uint8_t db_raw[4096];
	size_t db_len = build_test_ams_db(db_raw, sizeof(db_raw));
	CHECK(db_len > 0, "build_test_ams_db failed");

	bt_db_t db;
	CHECK(bt_db_parse_memory(&db, db_raw, db_len), "bt_db_parse_memory failed");
	CHECK(db.total_raw_entries == 7u, "expected 7 raw entries, got %u", db.total_raw_entries);
	CHECK(db.count == 4u, "expected 4 valid deduplicated devices, got %u", db.count);
	CHECK(db.switch_count == 3u, "expected 3 Switch controllers, got %u", db.switch_count);

	/* Verify deduplication kept newest Pro Controller Link Key (0x30..0x3F, NOT 0xAA) */
	static const uint8_t mac_pro[6] = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x03 };
	bt_paired_device_t *pro = bt_db_find_by_canon_addr(&db, mac_pro);
	CHECK(pro != NULL, "Pro Controller not found");
	CHECK(pro->ctrl_type == BT_CTRL_PRO_CONTROLLER, "wrong Pro Controller type");
	CHECK(pro->link_key[0] == 0x30u && pro->link_key[15] == 0x3Fu,
	      "deduplication failed to keep newest Link Key (got 0x%02X)", pro->link_key[0]);
	CHECK(strcmp(pro->name, "Pro Controller") == 0, "pre-13 name mismatch: %s", pro->name);

	/* Verify HOS 13+ name2 parsing for Joy-Con (L) & (R) */
	static const uint8_t mac_jcl[6] = { 0x98, 0xB6, 0xE9, 0x11, 0x22, 0x01 };
	bt_paired_device_t *jcl = bt_db_find_by_canon_addr(&db, mac_jcl);
	CHECK(jcl != NULL && jcl->ctrl_type == BT_CTRL_JOYCON_L, "Joy-Con L missing");
	CHECK(strcmp(jcl->name, "Joy-Con (L)") == 0, "HOS 13+ name2 mismatch: %s", jcl->name);

	/* Verify HCI LSB-first lookup works identically */
	uint8_t jcl_le[6];
	bt_addr_to_hci(mac_jcl, jcl_le);
	CHECK(bt_db_find_by_hci_addr(&db, jcl_le) == jcl, "HCI LE address lookup failed");

	/* Validate host_info.bin + CRC32 tamper detection */
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x12, 0x34, 0x56 };
	uint8_t hi_raw[64];
	size_t hi_len = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	stratos_bt_host_info_t hi;
	CHECK(bt_db_parse_host_info(&hi, hi_raw, hi_len), "valid host_info.bin rejected");
	CHECK(bt_addr_eq(hi.bd_addr, host_bd), "host BD_ADDR mismatch");

	hi_raw[10] ^= 0x80u;
	CHECK(!bt_db_parse_host_info(&hi, hi_raw, hi_len), "corrupted host_info.bin was accepted!");
	return true;
}

/* =========================================================================
 * TEST 3: BCM4356 PatchRAM upload, 3 Mbaud switch, and BD_ADDR programming
 * ========================================================================= */
static bool test_bcm4356_patchram_and_bdaddr(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));

	uint8_t hcd[128];
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));
	uint32_t hcd_cmds = 0;
	CHECK(bt_bcm4356_validate_hcd(hcd, hcd_len, &hcd_cmds) && hcd_cmds == 3u,
	      "valid HCD rejected (cmds=%u)", hcd_cmds);

	uint8_t bad_hcd[8] = { 0x4Cu, 0xFCu, 0x99u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };
	CHECK(!bt_bcm4356_validate_hcd(bad_hcd, sizeof(bad_hcd), NULL), "truncated HCD accepted");

	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0xAA, 0xBB, 0xCC };
	bt_bcm_info_t info;
	CHECK(bt_bcm4356_init(&s_sim_ops, &sim, host_bd, hcd, hcd_len,
	                      BT_BCM_OPERATIONAL_BAUD, &info),
	      "bt_bcm4356_init failed");

	CHECK(sim.power_on_calls == 1u && sim.powered, "power_on not invoked");
	CHECK(sim.minidrv_started && sim.write_ram_cmds == 2u && sim.patchram_launched,
	      "PatchRAM sequence incomplete (mini=%u ram=%u launch=%u)",
	      sim.minidrv_started, sim.write_ram_cmds, sim.patchram_launched);
	CHECK(info.patchram_loaded, "info.patchram_loaded false");
	CHECK(sim.baud == BT_BCM_OPERATIONAL_BAUD && info.active_baud == BT_BCM_OPERATIONAL_BAUD,
	      "baud switch to 3M failed (got %u)", sim.baud);
	CHECK(info.bd_addr_set && bt_addr_eq(info.active_bd_addr, host_bd),
	      "host BD_ADDR readback mismatch");

	/* Verify wire byte order of programmed BD_ADDR is LSB-first */
	uint8_t expected_le[6];
	bt_addr_to_hci(host_bd, expected_le);
	CHECK(memcmp(sim.bd_addr_le, expected_le, 6) == 0, "BD_ADDR wire endianness wrong");

	bt_bcm4356_shutdown(&s_sim_ops, &sim, &info);
	CHECK(!sim.powered && sim.power_off_calls == 1u, "BCM4356 cold reset failed");
	return true;
}

/* =========================================================================
 * TEST 4: Link Key Endian Fallback + Strict No-Re-Pairing Protection
 * ========================================================================= */
static bool test_link_key_auth_endian_fallback_and_no_repair(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	/* Force Pro Controller to require raw (non-reversed) Link Key to test auto-fallback flip! */
	sim.devs[2].expect_reversed_key = false;

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");

	/* 1. Inject connection request from UNKNOWN (unpaired) MAC -> must be REJECTED */
	uint8_t unknown_conn_req[10] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01, 0x08, 0x25, 0x00, 0x01 };
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, unknown_conn_req, 10);
	sim_pump(&mgr, &sim, 5, 10);
	CHECK(sim.conn_reject_cmds == 1u, "unknown MAC was not rejected!");

	/* 2. Inject unsolicited PIN_CODE_REQ & IO_CAP_REQ -> MUST get Negative Reply (no re-pairing!) */
	uint8_t pro_le[6];
	bt_addr_to_hci(sim.devs[2].canon_addr, pro_le);
	sim_emit_evt(&sim, HCI_EVT_PIN_CODE_REQ, pro_le, 6);
	sim_emit_evt(&sim, HCI_EVT_IO_CAP_REQ, pro_le, 6);
	sim_pump(&mgr, &sim, 5, 10);
	CHECK(sim.pin_neg_replies == 1u, "PIN_CODE_REQ did not receive Negative Reply");
	CHECK(sim.io_cap_neg_replies == 1u, "IO_CAP_REQ did not receive Negative Reply");
	CHECK(mgr.hci.repair_blocked_count == 2u, "repair_blocked_count=%u", mgr.hci.repair_blocked_count);

	/* 3. Pro Controller wakes -> 1st auth fails (0x05), stack disconnects & auto-flips key order */
	uint8_t pro_req[10];
	memcpy(pro_req, pro_le, 6);
	pro_req[6] = 0x08u; pro_req[7] = 0x25u; pro_req[8] = 0x00u; pro_req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, pro_req, 10);
	sim_pump(&mgr, &sim, 8, 10);

	CHECK(mgr.hci.auth_fail_count == 1u, "expected 1 initial auth failure before fallback");
	CHECK(sim.disconnect_cmds >= 1u, "expected clean disconnect after 0x05 auth failure");

	/* 4. Controller retries reconnect -> stack automatically supplies reversed Link Key -> SUCCESS! */
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, pro_req, 10);
	sim_pump(&mgr, &sim, 10, 10);

	CHECK(mgr.hci.auth_ok_count == 1u, "expected automatic reversed-key auth success on retry");
	CHECK(sim.devs[2].authenticated && sim.devs[2].encrypted,
	      "Pro Controller not authenticated+encrypted after fallback");

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 5: Passive Pro Controller Reconnect, ACL Reassembly & HID 0x30/0x3F
 * ========================================================================= */
static bool test_passive_reconnect_pro_controller_and_hid_reports(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_READY, "expected BT_MGR_READY");
	CHECK(sim.def_link_policy == 0x0001u, "Default Link Policy not set to 0x0001 (got 0x%04X)", sim.def_link_policy);

	/* Pro Controller wakes and connects */
	uint8_t pro_req[10];
	bt_addr_to_hci(sim.devs[2].canon_addr, pro_req);
	pro_req[6] = 0x08u; pro_req[7] = 0x25u; pro_req[8] = 0x00u; pro_req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, pro_req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	CHECK(sim.last_accept_role == 0x00u, "Host did not request Master role (0x00) on Accept_Conn_Req!");
	CHECK(sim.devs[2].encrypted, "ACL encryption not established");

	/* Controller opens L2CAP HID Control (fragmented!) -> simulator auto-opens HID Intr (fragmented!) */
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[2], 6u);
	sim_pump(&mgr, &sim, 20, 20);

	CHECK(sim.devs[2].ctrl_open && sim.devs[2].intr_open, "L2CAP HID channels not open");
	CHECK(sim.rem_feat_cmds >= 1u && sim.rem_ver_cmds >= 1u,
	      "Host did not query Read_Remote_Features/Version (f=%u v=%u)",
	      sim.rem_feat_cmds, sim.rem_ver_cmds);
	CHECK(sim.l2_info_reqs >= 1u, "Host did not send L2CAP_INFO_REQ (0x0002)");
	CHECK(sim.last_hid_out_len == 50u, "HID Output Report must be full 50 bytes (got %u)", sim.last_hid_out_len);
	CHECK(sim.devs[2].hid_subcmd_03_count >= 1u && sim.devs[2].last_input_mode == 0x30u,
	      "Nintendo subcmd 0x03 (Full Mode 0x30) not sent");
	CHECK(sim.devs[2].hid_subcmd_30_count >= 1u && sim.devs[2].last_player_leds == 0x01u,
	      "Nintendo subcmd 0x30 (Player 1 LED) not sent");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "manager not BT_MGR_CONNECTED");

	char hud[32];
	bt_manager_get_hud_label(&mgr, hud, sizeof(hud));
	CHECK(strcmp(hud, "BT: PRO") == 0, "unexpected HUD label: '%s'", hud);

	/* 1. Center stick calibration sample (2048, 2048) */
	sim_send_nx_report_30(&sim, &sim.devs[2], 0, 2048, 2048, 2048, 2048, 16u /* fragmented! */);
	uint32_t mask = bt_manager_poll(&mgr);
	CHECK(mask == 0, "neutral report produced non-zero mask: 0x%X", mask);

	/* 2. D-Pad DOWN + A (CONFIRM) */
	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_DOWN | NX_BTN_A, 2048, 2048, 2048, 2048, 12u);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == (BT_NAV_DOWN | BT_NAV_CONFIRM), "D-Pad DOWN + A mismatch: 0x%X", mask);

	/* 3. B (BACK) + Left Stick deflected RIGHT (X=3400) & UP (Y=3500) */
	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_B, 3400, 3500, 2048, 2048, 0);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == (BT_NAV_BACK | BT_NAV_RIGHT | BT_NAV_UP),
	      "Stick+B mismatch: 0x%X", mask);

	/* 4. Return stick inside hysteresis release deadzone (2100, 2100) -> cleared */
	sim_send_nx_report_30(&sim, &sim.devs[2], 0, 2100, 2100, 2048, 2048, 0);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == 0, "Stick did not release cleanly in deadzone: 0x%X", mask);

	/* 5. Test Basic Report 0x3F fallback (hat=0x06 LEFT, button B=0x01, A=0x02) */
	sim_send_nx_report_3f(&sim, &sim.devs[2], 0x02u, 0x00u, 0x06u);
	mask = bt_manager_poll(&mgr);
	CHECK((mask & (BT_NAV_LEFT | BT_NAV_CONFIRM)) == (BT_NAV_LEFT | BT_NAV_CONFIRM),
	      "0x3F basic report decode failed: 0x%X", mask);

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 6: Joy-Con (L), Joy-Con (R) Standalone & Dual Joy-Con L+R Combined
 * ========================================================================= */
static bool test_joycon_l_r_standalone_and_dual_combined(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");

	/* Connect Joy-Con (L) first */
	uint8_t req[10];
	bt_addr_to_hci(sim.devs[0].canon_addr, req);
	req[6] = 0x08u; req[7] = 0x25u; req[8] = 0x00u; req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[0], 0);
	sim_pump(&mgr, &sim, 16, 20);

	CHECK(!bt_nx_hid_is_dual_joycon(&mgr.hid), "should not be dual joycon yet");
	char hud[32];
	bt_manager_get_hud_label(&mgr, hud, sizeof(hud));
	CHECK(strcmp(hud, "BT: JC (L)") == 0, "expected BT: JC (L), got '%s'", hud);

	/* Joy-Con (L) standalone: D-Pad RIGHT + L/SR confirm */
	sim_send_nx_report_30(&sim, &sim.devs[0], NX_BTN_RIGHT | NX_BTN_SR_L, 2048, 2048, 2048, 2048, 0);
	uint32_t mask = bt_manager_poll(&mgr);
	CHECK(mask == (BT_NAV_RIGHT | BT_NAV_CONFIRM), "Joy-Con L standalone mismatch: 0x%X", mask);

	/* Now also connect Joy-Con (R) -> automatically enters Dual Joy-Con L+R mode! */
	bt_addr_to_hci(sim.devs[1].canon_addr, req);
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[1], 0);
	sim_pump(&mgr, &sim, 16, 20);

	CHECK(bt_nx_hid_is_dual_joycon(&mgr.hid), "Dual Joy-Con L+R not detected!");
	bt_manager_get_hud_label(&mgr, hud, sizeof(hud));
	CHECK(strcmp(hud, "BT: JC L+R") == 0, "expected BT: JC L+R, got '%s'", hud);

	/* Combined Dual Joy-Con: Joy-Con L presses D-Pad UP, Joy-Con R presses A (CONFIRM) */
	sim_send_nx_report_30(&sim, &sim.devs[0], NX_BTN_UP, 2048, 2048, 2048, 2048, 0);
	sim_send_nx_report_30(&sim, &sim.devs[1], NX_BTN_A,  2048, 2048, 2048, 2048, 0);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == (BT_NAV_UP | BT_NAV_CONFIRM), "Dual Joy-Con combined mismatch: 0x%X", mask);

	/* In Dual Joy-Con mode, Right Stick does NOT move menu cursor (only B fires) */
	sim_send_nx_report_30(&sim, &sim.devs[0], 0, 2048, 2048, 2048, 2048, 0);
	sim_send_nx_report_30(&sim, &sim.devs[1], NX_BTN_B, 2048, 2048, 600, 2048, 0);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == BT_NAV_BACK, "Dual mode should ignore Right Stick cursor: 0x%X", mask);

	/* Disconnect Joy-Con (L) -> Joy-Con (R) becomes standalone and Right Stick navigates! */
	sim.devs[0].acl_up = false;
	uint8_t disc_l[4] = { 0x00u, (uint8_t)(sim.devs[0].handle & 0xFFu),
	                      (uint8_t)(sim.devs[0].handle >> 8), 0x13u };
	sim_emit_evt(&sim, HCI_EVT_DISCONN_COMPLETE, disc_l, 4);
	bt_manager_poll(&mgr);

	CHECK(!bt_nx_hid_is_dual_joycon(&mgr.hid), "dual flag still set after Joy-Con L disconnect");
	bt_manager_get_hud_label(&mgr, hud, sizeof(hud));
	CHECK(strcmp(hud, "BT: JC (R)") == 0, "expected BT: JC (R), got '%s'", hud);

	sim_send_nx_report_30(&sim, &sim.devs[1], NX_BTN_B, 2048, 2048, 600, 2048, 0);
	mask = bt_manager_poll(&mgr);
	CHECK(mask == (BT_NAV_BACK | BT_NAV_LEFT), "Standalone Joy-Con R stick+B mismatch: 0x%X", mask);

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 7: Active Host-Initiated Reconnection (HCI_Create_Connection)
 * ========================================================================= */
static bool test_active_host_paging_reconnect(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	/* Make Joy-Con (R) (the newest paired device in DB) respond to active paging */
	sim.devs[1].accept_active_page = true;

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD,
	                                   true /* active paging ON */),
	      "manager init failed");

	/* Advance simulated time so active paging triggers Create_Connection -> Auth -> L2CAP -> HID */
	sim_pump(&mgr, &sim, 40, 50);

	CHECK(sim.create_conn_cmds >= 1u, "host never issued HCI_Create_Connection");
	CHECK(sim.devs[1].authenticated && sim.devs[1].encrypted, "active page auth/enc failed");
	CHECK(sim.devs[1].ctrl_open && sim.devs[1].intr_open, "host-initiated L2CAP failed");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "active reconnect did not reach CONNECTED");

	/* Confirm button events flow over actively-reconnected controller */
	sim_send_nx_report_30(&sim, &sim.devs[1], NX_BTN_A, 2048, 2048, 2048, 2048, 0);
	uint32_t mask = bt_manager_poll(&mgr);
	CHECK(mask == BT_NAV_CONFIRM, "active reconnected Joy-Con R CONFIRM failed: 0x%X", mask);

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 8: Unified Boot Menu Navigation, Hold-to-Repeat & Modal Navigation
 * ========================================================================= */
static bool test_boot_menu_navigation_and_hold_repeat(void)
{
	boot_input_state_t st;
	boot_input_events_t ev;
	boot_input_reset(&st, 0, 1000u);

	/* 1. Initial focus: Atmosphere (0). Press RIGHT -> OFW (1) */
	int focus = BOOT_MENU_ATMOSPHERE;
	boot_input_update(&st, BT_NAV_RIGHT, 1020u, &ev);
	CHECK(ev.nav_pulse == BT_NAV_RIGHT && ev.any_active, "initial RIGHT pulse missing");
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_OFW, "expected OFW (1), got %d", focus);

	/* 2. Hold RIGHT for 200 ms -> NO repeat before 380 ms delay */
	boot_input_update(&st, BT_NAV_RIGHT, 1220u, &ev);
	CHECK(ev.nav_pulse == 0, "spurious early repeat at 200 ms");

	/* 3. At +380 ms (t=1400 ms) -> first hold-to-repeat pulse fires! OFW -> Hekate (2) */
	boot_input_update(&st, BT_NAV_RIGHT, 1400u, &ev);
	CHECK(ev.nav_pulse == BT_NAV_RIGHT, "first hold-repeat missing at 380 ms");
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_HEKATE, "expected Hekate (2), got %d", focus);

	/* 4. At +130 ms (t=1530 ms) -> second repeat pulse fires! Hekate (2) wraps to Atmosphere (0) */
	boot_input_update(&st, BT_NAV_RIGHT, 1530u, &ev);
	CHECK(ev.nav_pulse == BT_NAV_RIGHT, "second hold-repeat missing at +130 ms");
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_ATMOSPHERE, "expected Atmosphere wrap (0), got %d", focus);

	/* 5. Press DOWN from Atmosphere (0) -> Power Off (4) */
	boot_input_update(&st, BT_NAV_DOWN, 1600u, &ev);
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_POWEROFF, "DOWN from Atmosphere should reach POWEROFF, got %d", focus);

	/* 6. Press UP from Power Off (4) -> centered card OFW (1) */
	boot_input_update(&st, BT_NAV_UP, 1650u, &ev);
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_OFW, "UP from POWEROFF should reach OFW (1), got %d", focus);

	/* 6b. Release UP, press UP again from OFW (1) -> emuMMC (3), then DOWN -> OFW (1) */
	boot_input_update(&st, 0u, 1655u, &ev);
	boot_input_update(&st, BT_NAV_UP, 1660u, &ev);
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_EMUMMC, "UP from OFW should reach emuMMC (3), got %d", focus);
	boot_input_update(&st, BT_NAV_DOWN, 1670u, &ev);
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_OFW, "DOWN from emuMMC should reach OFW (1), got %d", focus);

	/* 7. Press LEFT from OFW (1) -> Atmosphere (0) */
	boot_input_update(&st, BT_NAV_LEFT, 1680u, &ev);
	focus = boot_nav_move_main(focus, ev.nav_pulse);
	CHECK(focus == BOOT_MENU_ATMOSPHERE, "LEFT from OFW should reach Atmosphere (0), got %d", focus);

	/* 7. CONFIRM & BACK are edge-triggered (never repeat while held!) */
	boot_input_update(&st, BT_NAV_CONFIRM, 1700u, &ev);
	CHECK(ev.confirm_pressed == 1u, "CONFIRM rising edge missed");
	boot_input_update(&st, BT_NAV_CONFIRM, 2500u, &ev);
	CHECK(ev.confirm_pressed == 0u, "CONFIRM must not repeat while held!");

	boot_input_update(&st, BT_NAV_BACK, 2600u, &ev);
	CHECK(ev.back_pressed == 1u, "BACK rising edge missed");

	/* 8. Modal navigation skips disabled buttons (e.g., SD-File/RAW disabled when SD too small) */
	const bool modal_en[4] = { true, false, false, true };
	int mf = 0;
	mf = boot_nav_move_modal(mf, modal_en, 4, BT_NAV_DOWN);
	CHECK(mf == 3, "modal nav failed to skip disabled slots (got %d)", mf);
	mf = boot_nav_move_modal(mf, modal_en, 4, BT_NAV_UP);
	CHECK(mf == 0, "modal nav UP wrap failed (got %d)", mf);

	return true;
}

/* =========================================================================
 * TEST 9: Mid-Press Disconnect Recovery & Seamless Reconnection
 * ========================================================================= */
static bool test_disconnect_and_reconnect_recovery(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");

	/* Connect Pro Controller */
	uint8_t req[10];
	bt_addr_to_hci(sim.devs[2].canon_addr, req);
	req[6] = 0x08u; req[7] = 0x25u; req[8] = 0x00u; req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[2], 0);
	sim_pump(&mgr, &sim, 16, 20);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "initial connect failed");

	/* Hold DOWN + CONFIRM right before sudden RF loss */
	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_DOWN | NX_BTN_A, 2048, 2048, 2048, 2048, 0);
	CHECK(bt_manager_poll(&mgr) == (BT_NAV_DOWN | BT_NAV_CONFIRM), "buttons not held");

	/* Sudden Link Supervision Timeout (reason 0x08) */
	sim.devs[2].acl_up = false;
	sim.devs[2].authenticated = false;
	sim.devs[2].encrypted = false;
	sim.devs[2].ctrl_open = false;
	sim.devs[2].intr_open = false;
	sim.devs[2].host_ctrl_cid = 0;
	sim.devs[2].host_intr_cid = 0;
	uint8_t disc[4] = { 0x00u, (uint8_t)(sim.devs[2].handle & 0xFFu),
	                    (uint8_t)(sim.devs[2].handle >> 8), 0x08u };
	sim_emit_evt(&sim, HCI_EVT_DISCONN_COMPLETE, disc, 4);

	/* Next poll must immediately clear stuck buttons & return cleanly to BT_MGR_READY */
	uint32_t mask_after = bt_manager_poll(&mgr);
	CHECK(mask_after == 0, "STUCK BUTTONS after disconnect: 0x%X!", mask_after);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_READY, "state did not return to BT_MGR_READY");
	CHECK(bt_manager_consume_status_changed(&mgr), "HUD status_changed flag not raised");

	/* Reconnect the same controller again seamlessly without re-pairing */
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[2], 0);
	sim_pump(&mgr, &sim, 16, 20);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "reconnection failed");

	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_UP, 2048, 2048, 2048, 2048, 0);
	CHECK(bt_manager_poll(&mgr) == BT_NAV_UP, "post-reconnect input failed");

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 10: Clean Shutdown Ordering for Safe Atmosphere / OFW Handoff
 * ========================================================================= */
static bool test_clean_shutdown_for_hos_handoff(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");

	/* Connect Pro Controller */
	uint8_t req[10];
	bt_addr_to_hci(sim.devs[2].canon_addr, req);
	req[6] = 0x08u; req[7] = 0x25u; req[8] = 0x00u; req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[2], 0);
	sim_pump(&mgr, &sim, 16, 20);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "connect failed");

	/* Trigger pre-HOS-boot teardown */
	bt_manager_shutdown(&mgr);

	CHECK(sim.devs[2].hid_subcmd_06_sleep_count == 1u,
	      "HID Sleep subcmd (0x06 0x00) not sent prior to teardown");
	CHECK(sim.scan_enable == 0x00u, "Page Scan not disabled during teardown");
	CHECK(sim.disconnect_cmds >= 1u, "HCI_Disconnect not issued during teardown");
	CHECK(!sim.powered && sim.power_off_calls == 1u,
	      "BCM4356 hardware cold-reset (power_off) not executed!");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_DISABLED, "state not BT_MGR_DISABLED");
	CHECK(bt_manager_poll(&mgr) == 0, "poll after shutdown must return 0");

	return true;
}

/* =========================================================================
 * TEST 11: Third-Party Controller (GameSir Nova Lite) SDP + Missing CFG_RSP
 * ========================================================================= */
static bool test_third_party_sdp_and_cfg_rsp_recovery(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	sim.devs[2].remote_sdp_cid    = 0x0040u;
	sim.devs[2].drop_intr_cfg_rsp = true; /* Reproduce exact GameSir Nova Lite intr_ch stall! */

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_init_from_buffers(&mgr, &s_sim_ops, &sim,
	                                   db_raw, db_len, hi_raw, hi_len, NULL,
	                                   hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "manager init failed");

	/* 1. Controller wakes & encrypts */
	uint8_t req[10];
	bt_addr_to_hci(sim.devs[2].canon_addr, req);
	req[6] = 0x08u; req[7] = 0x25u; req[8] = 0x00u; req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	CHECK(sim.devs[2].encrypted, "encryption failed");

	/* 2. Controller opens SDP (PSM 0x0001) and sends ServiceSearchAttributeRequest for PnP (0x1200) */
	uint8_t sdp_creq[4];
	_put_le16(sdp_creq + 0, L2CAP_PSM_SDP);
	_put_le16(sdp_creq + 2, sim.devs[2].remote_sdp_cid);
	sim_emit_l2cap_sig(&sim, sim.devs[2].handle, 0x02u, ++sim.devs[2].l2cap_sig_id, sdp_creq, 4, 0);
	sim_pump(&mgr, &sim, 6, 20);
	CHECK(sim.devs[2].sdp_open, "Host rejected or failed SDP (PSM 0x0001) open!");

	/* Send SDP_ServiceSearchAttributeRequest (0x06) querying UUID 0x1200 (PnP) */
	uint8_t sdp_req[18] = {
		0x06u, 0x00u, 0x01u, 0x00u, 0x0Du,
		0x35u, 0x03u, 0x19u, 0x12u, 0x00u, /* ServiceSearchPattern: [UUID 0x1200] */
		0x00u, 0xFFu,                      /* MaxAttributeByteCount */
		0x35u, 0x05u, 0x0Au, 0x00u, 0x00u, 0xFFu /* AttributeIDList */
	};
	sim_emit_acl_l2cap(&sim, sim.devs[2].handle, sim.devs[2].host_sdp_cid, sdp_req, sizeof(sdp_req), 0);
	sim_pump(&mgr, &sim, 4, 20);
	CHECK(sim.sdp_rsp_count == 1u && sim.sdp_saw_nintendo_vid,
	      "SDP PnP response missing or lacked Nintendo VID 0x057E (cnt=%u)", sim.sdp_rsp_count);

	/* 3. Controller closes SDP cleanly -> Host waits 350ms then kicks HID 0x0011 -> 0x0013! */
	uint8_t sdp_dreq[4];
	_put_le16(sdp_dreq + 0, sim.devs[2].host_sdp_cid);
	_put_le16(sdp_dreq + 2, sim.devs[2].remote_sdp_cid);
	sim_emit_l2cap_sig(&sim, sim.devs[2].handle, 0x06u /* DISCONN_REQ */, ++sim.devs[2].l2cap_sig_id, sdp_dreq, 4, 0);

	/* Pump 2000ms: host kicks 0x0011, opens 0x0013, recovers from missing intr CFG_RSP -> CONNECTED! */
	sim_pump(&mgr, &sim, 40, 50);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED,
	      "GameSir SDP + missing intr CFG_RSP recovery did not reach BT_MGR_CONNECTED!");

	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_A | NX_BTN_RIGHT, 2048, 2048, 2048, 2048, 0);
	CHECK(bt_manager_poll(&mgr) == (BT_NAV_CONFIRM | BT_NAV_RIGHT),
	      "Post-recovery HID report failed!");

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 12: Zero-Blocking Async Init (power_on_step + send_nb) + Full Connect
 * ========================================================================= */
static bool test_async_nonblocking_init_and_connect(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	bt_manager_t mgr;
	CHECK(bt_manager_begin_from_buffers(&mgr, &s_sim_async_ops, &sim,
	                                    db_raw, db_len, hi_raw, hi_len, NULL,
	                                    hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "bt_manager_begin_from_buffers failed");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_INITIALIZING, "expected BT_MGR_INITIALIZING");
	CHECK(bt_manager_is_initializing(&mgr), "bt_manager_is_initializing should be true");
	CHECK(sim.sleep_calls == 0u, "begin_from_buffers must never call sleep_ms!");

	char hud[32];
	bt_manager_get_hud_label(&mgr, hud, sizeof(hud));
	CHECK(strcmp(hud, "BT: INIT...") == 0, "expected 'BT: INIT...', got '%s'", hud);
	CHECK(bt_manager_consume_status_changed(&mgr), "initial status_changed not set");

	/* Advance cooperatively with zero blocking sleep_ms() calls inside bt_manager_poll! */
	uint32_t ticks = 0;
	while (bt_manager_is_initializing(&mgr) && ticks < 2000u)
	{
		CHECK(bt_manager_poll(&mgr) == 0u, "nav mask must be 0 during async init");
		sim.now_ms += 2u;
		ticks++;
	}

	CHECK(!bt_manager_is_initializing(&mgr), "async init did not finish within 2000 ticks");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_READY, "expected BT_MGR_READY (got %d)",
	      (int)bt_manager_get_state(&mgr));
	CHECK(sim.sleep_calls == 0u, "async poll must NEVER call sleep_ms (called %u times!)",
	      sim.sleep_calls);
	CHECK(sim.send_nb_calls > 10u, "send_nb partial FIFO streaming was not exercised (%u)",
	      sim.send_nb_calls);
	CHECK(sim.patchram_launched && sim.baud == BT_BCM_OPERATIONAL_BAUD && sim.scan_enable == 0x02u,
	      "async PatchRAM/baud/PageScan incomplete (launch=%u baud=%u scan=0x%02X)",
	      sim.patchram_launched, sim.baud, sim.scan_enable);
	CHECK(bt_manager_consume_status_changed(&mgr), "status_changed not set on READY transition");

	/* Confirm a waking Pro Controller connects normally after async bring-up */
	uint8_t req[10];
	bt_addr_to_hci(sim.devs[2].canon_addr, req);
	req[6] = 0x08u; req[7] = 0x25u; req[8] = 0x00u; req[9] = 0x01u;
	sim_emit_evt(&sim, HCI_EVT_CONN_REQUEST, req, 10);
	sim_pump(&mgr, &sim, 6, 10);
	sim_ctrl_open_l2cap_ctrl(&sim, &sim.devs[2], 0);
	sim_pump(&mgr, &sim, 16, 20);
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_CONNECTED, "Pro Controller connect failed after async init");

	sim_send_nx_report_30(&sim, &sim.devs[2], NX_BTN_A, 2048, 2048, 2048, 2048, 0);
	CHECK(bt_manager_poll(&mgr) == BT_NAV_CONFIRM, "Pro Controller CONFIRM failed after async init");

	bt_manager_shutdown(&mgr);
	return true;
}

/* =========================================================================
 * TEST 13: Instant Abort & Clean Cold-Reset Mid-Initialization (HOS Safety)
 * ========================================================================= */
static bool test_abort_shutdown_mid_async_init(void)
{
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);

	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	/* Case A: User launches Atmosphere 10 ms after boot (mid power_on_step!) */
	bt_manager_t mgr;
	CHECK(bt_manager_begin_from_buffers(&mgr, &s_sim_async_ops, &sim,
	                                    db_raw, db_len, hi_raw, hi_len, NULL,
	                                    hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "begin A failed");
	bt_manager_poll(&mgr);
	sim.now_ms += 10u;
	CHECK(bt_manager_is_initializing(&mgr) && !sim.powered, "should be mid power-on");

	bt_manager_shutdown(&mgr);
	CHECK(sim.power_off_calls == 1u, "power_off not called on mid-power-on abort!");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_DISABLED, "state not DISABLED after abort A");
	CHECK(!bt_manager_is_initializing(&mgr), "still initializing after abort A");

	/* Case B: User launches Hekate mid-PatchRAM Write_RAM streaming */
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	CHECK(bt_manager_begin_from_buffers(&mgr, &s_sim_async_ops, &sim,
	                                    db_raw, db_len, hi_raw, hi_len, NULL,
	                                    hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "begin B failed");
	for (int i = 0; i < 60 && !sim.minidrv_started; i++)
	{
		bt_manager_poll(&mgr);
		sim.now_ms += 2u;
	}
	CHECK(sim.minidrv_started && bt_manager_is_initializing(&mgr), "did not reach mid-PatchRAM");

	bt_manager_shutdown(&mgr);
	CHECK(!sim.powered && sim.power_off_calls == 1u, "power_off not called on mid-PatchRAM abort!");
	CHECK(bt_manager_get_state(&mgr) == BT_MGR_DISABLED, "state not DISABLED after abort B");
	CHECK(bt_manager_poll(&mgr) == 0u, "poll after abort B must return 0");

	return true;
}

/* =========================================================================
 * TEST 14: Post-PatchRAM Recovery (3 Mbaud Probe + Cold-Reset ROM Fallback)
 * ========================================================================= */
static bool test_post_patchram_recovery_3m_and_cold_rom_fallback(void)
{
	uint8_t db_raw[4096], hi_raw[64], hcd[128];
	uint8_t host_bd[6] = { 0xD8, 0x6B, 0xF7, 0x10, 0x20, 0x30 };
	size_t db_len  = build_test_ams_db(db_raw, sizeof(db_raw));
	size_t hi_len  = build_test_host_info(hi_raw, sizeof(hi_raw), host_bd);
	size_t hcd_len = build_test_hcd(hcd, sizeof(hcd));

	/* Case A: Post-Launch_RAM silent @ 115200, responds cleanly @ 3,000,000 baud */
	sim_bcm_t sim;
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	sim.post_launch_silent_115k = true;

	bt_manager_t mgr;
	CHECK(bt_manager_begin_from_buffers(&mgr, &s_sim_async_ops, &sim,
	                                    db_raw, db_len, hi_raw, hi_len, NULL,
	                                    hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "Case A begin failed");

	uint32_t ticks = 0;
	while (bt_manager_is_initializing(&mgr) && ticks < 4000u)
	{
		bt_manager_poll(&mgr);
		sim.now_ms += 10u;
		ticks++;
	}

	CHECK(bt_manager_get_state(&mgr) == BT_MGR_READY, "Case A expected BT_MGR_READY (got %d)",
	      (int)bt_manager_get_state(&mgr));
	CHECK(mgr.bcm.patchram_loaded && mgr.bcm.active_baud == BT_BCM_OPERATIONAL_BAUD,
	      "Case A expected PatchRAM @ 3M (patch=%u baud=%u)",
	      mgr.bcm.patchram_loaded, mgr.bcm.active_baud);
	CHECK(sim.sleep_calls == 0u, "Case A must remain 100%% non-blocking");
	bt_manager_shutdown(&mgr);

	/* Case B: Post-Launch_RAM completely unresponsive -> automatic cold-reset ROM fallback */
	memset(&sim, 0, sizeof(sim));
	sim_configure_default_devs(&sim);
	sim.post_launch_silent_all = true;

	CHECK(bt_manager_begin_from_buffers(&mgr, &s_sim_async_ops, &sim,
	                                    db_raw, db_len, hi_raw, hi_len, NULL,
	                                    hcd, hcd_len, BT_BCM_OPERATIONAL_BAUD, false),
	      "Case B begin failed");

	ticks = 0;
	while (bt_manager_is_initializing(&mgr) && ticks < 6000u)
	{
		bt_manager_poll(&mgr);
		sim.now_ms += 10u;
		ticks++;
	}

	CHECK(bt_manager_get_state(&mgr) == BT_MGR_READY, "Case B expected BT_MGR_READY via ROM fallback (got %d)",
	      (int)bt_manager_get_state(&mgr));
	CHECK(!mgr.bcm.patchram_loaded && mgr.bcm.active_baud == BT_BCM_INITIAL_BAUD,
	      "Case B expected ROM mode @ 115200 (patch=%u baud=%u)",
	      mgr.bcm.patchram_loaded, mgr.bcm.active_baud);
	CHECK(sim.power_off_calls >= 1u && sim.power_on_calls >= 2u,
	      "Case B expected cold hardware power cycle (off=%u on=%u)",
	      sim.power_off_calls, sim.power_on_calls);
	CHECK(mgr.bcm.bd_addr_set && sim.scan_enable == 0x02u,
	      "Case B expected BD_ADDR + Page Scan ready (bd=%u scan=0x%02X)",
	      mgr.bcm.bd_addr_set, sim.scan_enable);
	CHECK(sim.sleep_calls == 0u, "Case B must remain 100%% non-blocking");
	bt_manager_shutdown(&mgr);

	return true;
}

int main(void)
{
	printf("=== StratosNX Stage 2 Bluetooth Stack - Automated Host Simulation Suite ===\n");
	printf("NOTE: Uses virtual BCM4356 + virtual Switch controller transport (NOT real hardware).\n\n");

	RUN_TEST(test_stage2_image_validation);
	RUN_TEST(test_atmosphere_db_and_host_info);
	RUN_TEST(test_bcm4356_patchram_and_bdaddr);
	RUN_TEST(test_link_key_auth_endian_fallback_and_no_repair);
	RUN_TEST(test_passive_reconnect_pro_controller_and_hid_reports);
	RUN_TEST(test_joycon_l_r_standalone_and_dual_combined);
	RUN_TEST(test_active_host_paging_reconnect);
	RUN_TEST(test_boot_menu_navigation_and_hold_repeat);
	RUN_TEST(test_disconnect_and_reconnect_recovery);
	RUN_TEST(test_clean_shutdown_for_hos_handoff);
	RUN_TEST(test_third_party_sdp_and_cfg_rsp_recovery);
	RUN_TEST(test_async_nonblocking_init_and_connect);
	RUN_TEST(test_abort_shutdown_mid_async_init);
	RUN_TEST(test_post_patchram_recovery_3m_and_cold_rom_fallback);

	printf("\n=== SUMMARY: %d/%d tests passed (%d assertions verified) ===\n",
	       s_tests_run - s_tests_failed, s_tests_run, s_checks_passed);
	return (s_tests_failed == 0) ? 0 : 1;
}
