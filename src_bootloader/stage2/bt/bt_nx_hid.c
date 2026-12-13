/*
 * StratosNX-CFW Stage 2 - Nintendo Switch Bluetooth HID Controller Protocol
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_nx_hid.h"

#define HIDP_DATA_INPUT           0xA1u
#define HIDP_DATA_OUTPUT          0xA2u

#define NX_OUT_RPT_SUBCMD         0x01u
#define NX_IN_RPT_SUBCMD_ACK      0x21u
#define NX_IN_RPT_FULL            0x30u
#define NX_IN_RPT_SIMPLE          0x3Fu

#define NX_SUBCMD_SET_INPUT_MODE  0x03u
#define NX_SUBCMD_SET_HCI_STATE   0x06u
#define NX_SUBCMD_SET_PLAYER_LEDS 0x30u

#define STICK_CENTER_DEFAULT      2048u
#define STICK_CENTER_MIN          1300u
#define STICK_CENTER_MAX          2800u
#define STICK_DEADZONE_PRESS      720
#define STICK_DEADZONE_RELEASE    500

static const uint8_t s_neutral_rumble[8] = {
	0x00u, 0x01u, 0x40u, 0x40u, 0x00u, 0x01u, 0x40u, 0x40u
};

static bool _send_subcmd(bt_nx_hid_t *hid, int conn_idx, uint8_t subcmd,
                         const uint8_t *arg, uint8_t arg_len)
{
	if (!hid || !hid->l2cap || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return false;

	bt_nx_ctrl_slot_t *s = &hid->slots[conn_idx];
	if (!s->connected || arg_len > 36u)
		return false;

	/* Standard 49-byte HID Output Report 0x01 prefixed with HIDP 0xA2 (full 50 bytes!)
	 * Third-party Switch controllers (e.g. GameSir, 8BitDo) strictly validate full
	 * 50-byte report length matching Horizon OS and Linux hid-nintendo.
	 */
	uint8_t pkt[50];
	memset(pkt, 0, sizeof(pkt));
	pkt[0] = HIDP_DATA_OUTPUT;
	pkt[1] = NX_OUT_RPT_SUBCMD;
	pkt[2] = (uint8_t)(s->pkt_counter++ & 0x0Fu);
	memcpy(pkt + 3, s_neutral_rumble, 8);
	pkt[11] = subcmd;
	if (arg && arg_len > 0)
		memcpy(pkt + 12, arg, arg_len);

	return bt_l2cap_send_hid(hid->l2cap, conn_idx, true, pkt, (uint16_t)sizeof(pkt));
}

static uint8_t _eval_stick_axis(uint16_t x, uint16_t y, uint16_t cx, uint16_t cy, uint8_t prev_dir)
{
	int32_t dx = (int32_t)x - (int32_t)cx;
	int32_t dy = (int32_t)y - (int32_t)cy;
	uint8_t dir = 0;

	/* +Y is UP on Nintendo Switch sticks */
	int32_t up_th    = (prev_dir & BT_NAV_UP)    ? STICK_DEADZONE_RELEASE : STICK_DEADZONE_PRESS;
	int32_t down_th  = (prev_dir & BT_NAV_DOWN)  ? STICK_DEADZONE_RELEASE : STICK_DEADZONE_PRESS;
	int32_t left_th  = (prev_dir & BT_NAV_LEFT)  ? STICK_DEADZONE_RELEASE : STICK_DEADZONE_PRESS;
	int32_t right_th = (prev_dir & BT_NAV_RIGHT) ? STICK_DEADZONE_RELEASE : STICK_DEADZONE_PRESS;

	if (dy >= up_th)         dir |= BT_NAV_UP;
	else if (dy <= -down_th) dir |= BT_NAV_DOWN;

	if (dx >= right_th)      dir |= BT_NAV_RIGHT;
	else if (dx <= -left_th) dir |= BT_NAV_LEFT;

	return dir;
}

static void _parse_full_report(bt_nx_ctrl_slot_t *s, const uint8_t *rpt, uint16_t len)
{
	/* rpt points to Report ID (0x30 or 0x21), after HIDP 0xA1 header */
	if (len < 12u)
		return;

	s->battery_level = (uint8_t)((rpt[2] >> 5) & 0x07u);
	s->raw_buttons   = (uint32_t)rpt[3] |
	                   ((uint32_t)rpt[4] << 8) |
	                   ((uint32_t)rpt[5] << 16);

	/* Packed 12-bit analog sticks */
	s->lstick_x = (uint16_t)rpt[6] | ((uint16_t)(rpt[7] & 0x0Fu) << 8);
	s->lstick_y = (uint16_t)(rpt[7] >> 4) | ((uint16_t)rpt[8] << 4);
	s->rstick_x = (uint16_t)rpt[9] | ((uint16_t)(rpt[10] & 0x0Fu) << 8);
	s->rstick_y = (uint16_t)(rpt[10] >> 4) | ((uint16_t)rpt[11] << 4);

	/* Auto-capture resting stick center once on valid middle range */
	if (!s->lcenter_valid &&
	    s->lstick_x >= STICK_CENTER_MIN && s->lstick_x <= STICK_CENTER_MAX &&
	    s->lstick_y >= STICK_CENTER_MIN && s->lstick_y <= STICK_CENTER_MAX)
	{
		s->lcenter_x     = s->lstick_x;
		s->lcenter_y     = s->lstick_y;
		s->lcenter_valid = true;
	}
	if (!s->rcenter_valid &&
	    s->rstick_x >= STICK_CENTER_MIN && s->rstick_x <= STICK_CENTER_MAX &&
	    s->rstick_y >= STICK_CENTER_MIN && s->rstick_y <= STICK_CENTER_MAX)
	{
		s->rcenter_x     = s->rstick_x;
		s->rcenter_y     = s->rstick_y;
		s->rcenter_valid = true;
	}

	uint16_t lcx = s->lcenter_valid ? s->lcenter_x : STICK_CENTER_DEFAULT;
	uint16_t lcy = s->lcenter_valid ? s->lcenter_y : STICK_CENTER_DEFAULT;
	uint16_t rcx = s->rcenter_valid ? s->rcenter_x : STICK_CENTER_DEFAULT;
	uint16_t rcy = s->rcenter_valid ? s->rcenter_y : STICK_CENTER_DEFAULT;

	if (s->ctrl_type == BT_CTRL_JOYCON_R)
		s->stick_dir_latched = _eval_stick_axis(s->rstick_x, s->rstick_y, rcx, rcy, s->stick_dir_latched);
	else
		s->stick_dir_latched = _eval_stick_axis(s->lstick_x, s->lstick_y, lcx, lcy, s->stick_dir_latched);

	s->report_count++;
}

static void _parse_simple_report(bt_nx_ctrl_slot_t *s, const uint8_t *rpt, uint16_t len)
{
	/* Simple HID Report 0x3F fallback: [0]=0x3F, [1]=btn_lo, [2]=btn_hi, [3]=hat */
	if (len < 4u)
		return;

	uint16_t b = (uint16_t)rpt[1] | ((uint16_t)rpt[2] << 8);
	uint8_t hat = rpt[3] & 0x0Fu;
	uint32_t btns = 0;

	if (s->ctrl_type == BT_CTRL_PRO_CONTROLLER || s->ctrl_type == BT_CTRL_SWITCH_OTHER)
	{
		if (b & (1u << 0))  btns |= NX_BTN_B;
		if (b & (1u << 1))  btns |= NX_BTN_A;
		if (b & (1u << 2))  btns |= NX_BTN_Y;
		if (b & (1u << 3))  btns |= NX_BTN_X;
		if (b & (1u << 4))  btns |= NX_BTN_L;
		if (b & (1u << 5))  btns |= NX_BTN_R;
		if (b & (1u << 6))  btns |= NX_BTN_ZL;
		if (b & (1u << 7))  btns |= NX_BTN_ZR;
		if (b & (1u << 8))  btns |= NX_BTN_MINUS;
		if (b & (1u << 9))  btns |= NX_BTN_PLUS;
		if (b & (1u << 12)) btns |= NX_BTN_HOME;

		if (hat == 0 || hat == 1 || hat == 7) btns |= NX_BTN_UP;
		if (hat == 1 || hat == 2 || hat == 3) btns |= NX_BTN_RIGHT;
		if (hat == 3 || hat == 4 || hat == 5) btns |= NX_BTN_DOWN;
		if (hat == 5 || hat == 6 || hat == 7) btns |= NX_BTN_LEFT;

		/* Also decode 16-bit Left Stick in 0x3F mode (center=0x8000, Y=0 is UP) */
		if (len >= 8u)
		{
			uint16_t lx = (uint16_t)rpt[4] | ((uint16_t)rpt[5] << 8);
			uint16_t ly = (uint16_t)rpt[6] | ((uint16_t)rpt[7] << 8);
			/* Only treat as valid analog reading when non-zero (ignore zero-padded 0x3F) */
			if (lx != 0 || ly != 0)
			{
				uint8_t sdir = 0;
				if (ly < 0x4800u)      sdir |= BT_NAV_UP;
				else if (ly > 0xB800u) sdir |= BT_NAV_DOWN;
				if (lx > 0xB800u)      sdir |= BT_NAV_RIGHT;
				else if (lx < 0x4800u) sdir |= BT_NAV_LEFT;
				s->stick_dir_latched = sdir;
			}
		}
	}
	else if (s->ctrl_type == BT_CTRL_JOYCON_L)
	{
		/* 0x3F on Joy-Con (L) reports sideways buttons; map cleanly to standard flags */
		if (b & (1u << 0)) btns |= NX_BTN_LEFT;
		if (b & (1u << 1)) btns |= NX_BTN_DOWN;
		if (b & (1u << 2)) btns |= NX_BTN_UP;
		if (b & (1u << 3)) btns |= NX_BTN_RIGHT;
		if (b & (1u << 4)) btns |= NX_BTN_SL_L;
		if (b & (1u << 5)) btns |= NX_BTN_SR_L;
		if (b & (1u << 8)) btns |= NX_BTN_MINUS;
		if (b & (1u << 14)) btns |= NX_BTN_L;
		if (b & (1u << 15)) btns |= NX_BTN_ZL;
	}
	else if (s->ctrl_type == BT_CTRL_JOYCON_R)
	{
		if (b & (1u << 0)) btns |= NX_BTN_A;
		if (b & (1u << 1)) btns |= NX_BTN_X;
		if (b & (1u << 2)) btns |= NX_BTN_B;
		if (b & (1u << 3)) btns |= NX_BTN_Y;
		if (b & (1u << 4)) btns |= NX_BTN_SL_R;
		if (b & (1u << 5)) btns |= NX_BTN_SR_R;
		if (b & (1u << 9)) btns |= NX_BTN_PLUS;
		if (b & (1u << 12)) btns |= NX_BTN_HOME;
	}

	s->raw_buttons = btns;
	s->report_count++;
}

static void _on_hid_connected(void *user, int conn_idx, const uint8_t addr[6], bt_ctrl_type_t ctrl_type)
{
	bt_nx_hid_t *hid = (bt_nx_hid_t *)user;
	if (!hid || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	bt_nx_ctrl_slot_t *s = &hid->slots[conn_idx];
	memset(s, 0, sizeof(*s));
	s->connected   = true;
	memcpy(s->addr, addr, 6);
	s->ctrl_type   = (ctrl_type != BT_CTRL_UNKNOWN) ? ctrl_type : BT_CTRL_PRO_CONTROLLER;
	s->init_stage  = NX_HID_INIT_SET_MODE;
	s->last_cmd_ms = 0; /* Trigger immediate 0x03 Full Mode subcmd on first poll */

	/* Send Set Input Report Mode = 0x30 (Standard Full 60 Hz) right away */
	uint8_t mode = NX_IN_RPT_FULL;
	_send_subcmd(hid, conn_idx, NX_SUBCMD_SET_INPUT_MODE, &mode, 1);
	if (hid->l2cap && hid->l2cap->hci && hid->l2cap->hci->ops)
	{
		s->last_cmd_ms = hid->l2cap->hci->ops->get_ms(hid->l2cap->hci->ops_ctx);
		s->last_rx_ms  = s->last_cmd_ms;
	}
}

static void _on_hid_disconnected(void *user, int conn_idx)
{
	bt_nx_hid_t *hid = (bt_nx_hid_t *)user;
	if (!hid || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	/* Zero entire slot immediately so zero phantom/stuck buttons ever linger! */
	memset(&hid->slots[conn_idx], 0, sizeof(hid->slots[conn_idx]));
}

static void _on_hid_data(void *user, int conn_idx, bool is_interrupt, const uint8_t *data, uint16_t len)
{
	(void)is_interrupt;
	bt_nx_hid_t *hid = (bt_nx_hid_t *)user;
	if (!hid || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS || !data || len < 2u)
		return;

	bt_nx_ctrl_slot_t *s = &hid->slots[conn_idx];
	if (!s->connected)
		return;

	if (data[0] != HIDP_DATA_INPUT)
		return;

	const uint8_t *rpt = data + 1u;
	uint16_t rlen = (uint16_t)(len - 1u);

	if (hid->l2cap && hid->l2cap->hci && hid->l2cap->hci->ops)
		s->last_rx_ms = hid->l2cap->hci->ops->get_ms(hid->l2cap->hci->ops_ctx);

	if (s->report_count == 0 && hid->l2cap && hid->l2cap->hci &&
	    hid->l2cap->hci->ops && hid->l2cap->hci->ops->log)
	{
		static const char hex[] = "0123456789ABCDEF";
		char msg[40] = "HID_FIRST_RPT id=00 len=00 type=0";
		msg[17] = hex[(rpt[0] >> 4) & 0xFu];
		msg[18] = hex[rpt[0] & 0xFu];
		msg[24] = hex[(rlen >> 4) & 0xFu];
		msg[25] = hex[rlen & 0xFu];
		msg[32] = hex[(uint8_t)s->ctrl_type & 0xFu];
		hid->l2cap->hci->ops->log(hid->l2cap->hci->ops_ctx, msg);
	}

	if (rpt[0] == NX_IN_RPT_FULL)
	{
		_parse_full_report(s, rpt, rlen);
		if (s->init_stage == NX_HID_INIT_SET_MODE)
		{
			s->init_stage   = NX_HID_INIT_SET_LEDS;
			s->init_retries = 0;
			uint8_t led = (uint8_t)(1u << (conn_idx & 3));
			_send_subcmd(hid, conn_idx, NX_SUBCMD_SET_PLAYER_LEDS, &led, 1);
			s->last_cmd_ms = s->last_rx_ms;
		}
	}
	else if (rpt[0] == NX_IN_RPT_SUBCMD_ACK)
	{
		_parse_full_report(s, rpt, rlen);
		if (rlen >= 15u)
		{
			uint8_t ack_subcmd = rpt[14];
			if (ack_subcmd == NX_SUBCMD_SET_INPUT_MODE && s->init_stage == NX_HID_INIT_SET_MODE)
			{
				s->init_stage   = NX_HID_INIT_SET_LEDS;
				s->init_retries = 0;
				uint8_t led = (uint8_t)(1u << (conn_idx & 3));
				_send_subcmd(hid, conn_idx, NX_SUBCMD_SET_PLAYER_LEDS, &led, 1);
				s->last_cmd_ms = s->last_rx_ms;
			}
			else if (ack_subcmd == NX_SUBCMD_SET_PLAYER_LEDS && s->init_stage == NX_HID_INIT_SET_LEDS)
			{
				s->init_stage = NX_HID_INIT_READY;
			}
		}
	}
	else if (rpt[0] == NX_IN_RPT_SIMPLE)
	{
		_parse_simple_report(s, rpt, rlen);
	}
}

void bt_nx_hid_init(bt_nx_hid_t *hid, bt_l2cap_t *l2cap)
{
	memset(hid, 0, sizeof(*hid));
	hid->l2cap = l2cap;
}

void bt_nx_hid_get_l2cap_callbacks(bt_l2cap_hid_cb_t *out_cb)
{
	if (!out_cb)
		return;
	out_cb->on_hid_connected    = _on_hid_connected;
	out_cb->on_hid_disconnected = _on_hid_disconnected;
	out_cb->on_hid_data         = _on_hid_data;
}

void bt_nx_hid_poll(bt_nx_hid_t *hid)
{
	if (!hid || !hid->l2cap || !hid->l2cap->hci || !hid->l2cap->hci->ops)
		return;

	uint32_t now = hid->l2cap->hci->ops->get_ms(hid->l2cap->hci->ops_ctx);

	for (int i = 0; i < (int)BT_HCI_MAX_CONNS; i++)
	{
		bt_nx_ctrl_slot_t *s = &hid->slots[i];
		if (!s->connected || s->init_stage == NX_HID_INIT_READY)
			continue;

		if ((int32_t)(now - s->last_cmd_ms) >= 250)
		{
			if (s->init_retries >= 5u)
			{
				s->init_stage = NX_HID_INIT_READY; /* Accept simple/current mode without hanging */
				continue;
			}
			s->init_retries++;
			s->last_cmd_ms = now;

			if (s->init_stage == NX_HID_INIT_SET_MODE)
			{
				uint8_t mode = NX_IN_RPT_FULL;
				_send_subcmd(hid, i, NX_SUBCMD_SET_INPUT_MODE, &mode, 1);
			}
			else if (s->init_stage == NX_HID_INIT_SET_LEDS)
			{
				uint8_t led = (uint8_t)(1u << (i & 3));
				_send_subcmd(hid, i, NX_SUBCMD_SET_PLAYER_LEDS, &led, 1);
			}
		}
	}
}

void bt_nx_hid_sleep_all(bt_nx_hid_t *hid)
{
	if (!hid)
		return;
	uint8_t hci_sleep = 0x00u; /* Disconnect & sleep */
	for (int i = 0; i < (int)BT_HCI_MAX_CONNS; i++)
	{
		if (hid->slots[i].connected)
			_send_subcmd(hid, i, NX_SUBCMD_SET_HCI_STATE, &hci_sleep, 1);
	}
}

bool bt_nx_hid_is_dual_joycon(const bt_nx_hid_t *hid)
{
	if (!hid)
		return false;
	bool has_l = false, has_r = false;
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (!hid->slots[i].connected)
			continue;
		if (hid->slots[i].ctrl_type == BT_CTRL_JOYCON_L) has_l = true;
		if (hid->slots[i].ctrl_type == BT_CTRL_JOYCON_R) has_r = true;
	}
	return (has_l && has_r);
}

uint32_t bt_nx_hid_get_nav_mask(const bt_nx_hid_t *hid)
{
	if (!hid)
		return 0;

	bool dual_jc = bt_nx_hid_is_dual_joycon(hid);
	uint32_t nav = 0;

	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		const bt_nx_ctrl_slot_t *s = &hid->slots[i];
		if (!s->connected)
			continue;

		uint32_t b = s->raw_buttons;

		if (s->ctrl_type == BT_CTRL_PRO_CONTROLLER || s->ctrl_type == BT_CTRL_SWITCH_OTHER)
		{
			if (b & NX_BTN_UP)    nav |= BT_NAV_UP;
			if (b & NX_BTN_DOWN)  nav |= BT_NAV_DOWN;
			if (b & NX_BTN_LEFT)  nav |= BT_NAV_LEFT;
			if (b & NX_BTN_RIGHT) nav |= BT_NAV_RIGHT;
			nav |= (uint32_t)s->stick_dir_latched;

			if (b & (NX_BTN_A | NX_BTN_PLUS))  nav |= BT_NAV_CONFIRM;
			if (b & (NX_BTN_B | NX_BTN_MINUS)) nav |= BT_NAV_BACK;
			if (b & NX_BTN_HOME)               nav |= BT_NAV_HOME;
			if (b & NX_BTN_PLUS)               nav |= BT_NAV_PLUS;
			if (b & NX_BTN_MINUS)              nav |= BT_NAV_MINUS;
		}
		else if (s->ctrl_type == BT_CTRL_JOYCON_L)
		{
			if (b & NX_BTN_UP)    nav |= BT_NAV_UP;
			if (b & NX_BTN_DOWN)  nav |= BT_NAV_DOWN;
			if (b & NX_BTN_LEFT)  nav |= BT_NAV_LEFT;
			if (b & NX_BTN_RIGHT) nav |= BT_NAV_RIGHT;
			nav |= (uint32_t)s->stick_dir_latched;
			if (b & NX_BTN_MINUS) nav |= BT_NAV_MINUS;

			/* Standalone Joy-Con (L) without Joy-Con (R): L/SR_L/L3 = Confirm, ZL/SL_L/Minus = Back */
			if (!dual_jc)
			{
				if (b & (NX_BTN_L | NX_BTN_SR_L | NX_BTN_L3))    nav |= BT_NAV_CONFIRM;
				if (b & (NX_BTN_ZL | NX_BTN_SL_L | NX_BTN_MINUS)) nav |= BT_NAV_BACK;
			}
		}
		else if (s->ctrl_type == BT_CTRL_JOYCON_R)
		{
			if (b & (NX_BTN_A | NX_BTN_PLUS)) nav |= BT_NAV_CONFIRM;
			if (b & NX_BTN_B)                 nav |= BT_NAV_BACK;
			if (b & NX_BTN_HOME)              nav |= BT_NAV_HOME;
			if (b & NX_BTN_PLUS)              nav |= BT_NAV_PLUS;

			/* Standalone Joy-Con (R) without Joy-Con (L): Right Stick provides directions */
			if (!dual_jc)
			{
				nav |= (uint32_t)s->stick_dir_latched;
				if (b & (NX_BTN_R | NX_BTN_SR_R)) nav |= BT_NAV_CONFIRM;
				if (b & (NX_BTN_ZR | NX_BTN_SL_R)) nav |= BT_NAV_BACK;
			}
		}
	}

	return nav;
}

uint32_t bt_nx_hid_connected_count(const bt_nx_hid_t *hid)
{
	if (!hid)
		return 0;
	uint32_t cnt = 0;
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hid->slots[i].connected)
			cnt++;
	}
	return cnt;
}

void bt_nx_hid_format_status(const bt_nx_hid_t *hid, char *out, size_t out_sz)
{
	if (!out || out_sz == 0)
		return;

	bool has_pro = false, has_l = false, has_r = false, has_other = false;
	uint32_t total = 0;

	if (hid)
	{
		for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
		{
			if (!hid->slots[i].connected)
				continue;
			total++;
			switch (hid->slots[i].ctrl_type)
			{
			case BT_CTRL_PRO_CONTROLLER: has_pro = true; break;
			case BT_CTRL_JOYCON_L:       has_l   = true; break;
			case BT_CTRL_JOYCON_R:       has_r   = true; break;
			default:                     has_other = true; break;
			}
		}
	}

	const char *txt = "BT READY";
	if (total == 0)
		txt = "BT READY";
	else if (has_pro && has_l && has_r)
		txt = "BT: PRO+JC";
	else if (has_pro)
		txt = "BT: PRO";
	else if (has_l && has_r)
		txt = "BT: JC L+R";
	else if (has_l)
		txt = "BT: JC (L)";
	else if (has_r)
		txt = "BT: JC (R)";
	else if (has_other)
		txt = "BT: CTRL";

	size_t n = strlen(txt);
	if (n >= out_sz)
		n = out_sz - 1u;
	memcpy(out, txt, n);
	out[n] = '\0';
}
