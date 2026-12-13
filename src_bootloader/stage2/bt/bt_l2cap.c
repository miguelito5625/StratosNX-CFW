/*
 * StratosNX-CFW Stage 2 - Bluetooth Classic L2CAP Signaling & HID Channel Multiplexer
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_l2cap.h"

/* L2CAP Signaling command codes (CID 0x0001) */
#define L2CAP_CMD_REJECT       0x01u
#define L2CAP_CMD_CONN_REQ     0x02u
#define L2CAP_CMD_CONN_RSP     0x03u
#define L2CAP_CMD_CFG_REQ      0x04u
#define L2CAP_CMD_CFG_RSP      0x05u
#define L2CAP_CMD_DISCONN_REQ  0x06u
#define L2CAP_CMD_DISCONN_RSP  0x07u
#define L2CAP_CMD_ECHO_REQ     0x08u
#define L2CAP_CMD_ECHO_RSP     0x09u
#define L2CAP_CMD_INFO_REQ     0x0Au
#define L2CAP_CMD_INFO_RSP     0x0Bu

#define L2CAP_LOCAL_MTU        672u

static uint16_t _le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void _put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint8_t _next_id(bt_l2cap_link_t *lk)
{
	lk->next_sig_id++;
	if (lk->next_sig_id == 0)
		lk->next_sig_id = 1;
	return lk->next_sig_id;
}

static bool _send_l2cap_pdu(bt_l2cap_t *l2, uint16_t acl_handle, uint16_t dst_cid,
                            const uint8_t *payload, uint16_t len)
{
	if (len > 900u)
		return false;

	uint8_t pdu[4 + 900];
	_put_le16(pdu + 0, len);
	_put_le16(pdu + 2, dst_cid);
	if (len > 0 && payload)
		memcpy(pdu + 4, payload, len);

	return bt_hci_send_acl(l2->hci, acl_handle, pdu, (uint16_t)(4u + len));
}

static bool _send_sig(bt_l2cap_t *l2, uint16_t acl_handle, uint8_t code, uint8_t id,
                      const uint8_t *data, uint16_t dlen)
{
	if (dlen > 64u)
		return false;
	uint8_t sig[4 + 64];
	sig[0] = code;
	sig[1] = id;
	_put_le16(sig + 2, dlen);
	if (dlen > 0 && data)
		memcpy(sig + 4, data, dlen);
	return _send_l2cap_pdu(l2, acl_handle, L2CAP_CID_SIGNALING, sig, (uint16_t)(4u + dlen));
}

static void _send_conn_req(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch)
{
	uint8_t p[4];
	_put_le16(p + 0, ch->psm);
	_put_le16(p + 2, ch->local_cid);
	ch->state = L2CAP_CH_WAIT_CONN_RSP;
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_REQ, _next_id(lk), p, 4);
}

static void _send_cfg_req(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch)
{
	/* Config Request: Dest CID (2), Flags (2), MTU Option (type=1, len=2, mtu=672) */
	uint8_t p[8];
	_put_le16(p + 0, ch->remote_cid);
	_put_le16(p + 2, 0x0000u);
	p[4] = 0x01u; /* Option: MTU */
	p[5] = 0x02u; /* Length: 2 */
	_put_le16(p + 6, L2CAP_LOCAL_MTU);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CFG_REQ, _next_id(lk), p, 8);
}

static void _check_hid_ready(bt_l2cap_t *l2, int conn_idx, bt_l2cap_link_t *lk)
{
	if (lk->ctrl_ch.local_cfg_done && lk->ctrl_ch.remote_cfg_done)
		lk->ctrl_ch.state = L2CAP_CH_OPEN;
	if (lk->intr_ch.local_cfg_done && lk->intr_ch.remote_cfg_done)
		lk->intr_ch.state = L2CAP_CH_OPEN;

	/* If host initiated Ctrl and Ctrl just opened, now open Intr (PSM 0x0013) */
	if (lk->ctrl_ch.state == L2CAP_CH_OPEN &&
	    lk->intr_ch.state == L2CAP_CH_CLOSED &&
	    (lk->host_initiated || lk->host_kick_sent))
	{
		_send_conn_req(l2, lk, &lk->intr_ch);
	}

	if (!lk->hid_ready_notified &&
	    lk->ctrl_ch.state == L2CAP_CH_OPEN &&
	    lk->intr_ch.state == L2CAP_CH_OPEN)
	{
		lk->hid_ready_notified = true;
		if (l2->hid_cb.on_hid_connected)
			l2->hid_cb.on_hid_connected(l2->hid_user, conn_idx, lk->addr, lk->ctrl_type);
	}
}

static bt_l2cap_chan_t *_find_ch_by_local_cid(bt_l2cap_link_t *lk, uint16_t lcid)
{
	if (lk->ctrl_ch.local_cid == lcid)
		return &lk->ctrl_ch;
	if (lk->intr_ch.local_cid == lcid)
		return &lk->intr_ch;
	return NULL;
}

static void _handle_signaling(bt_l2cap_t *l2, int conn_idx, bt_l2cap_link_t *lk,
                              const uint8_t *buf, uint16_t len)
{
	uint16_t off = 0;
	while (off + 4u <= len)
	{
		uint8_t  code = buf[off + 0];
		uint8_t  id   = buf[off + 1];
		uint16_t clen = _le16(buf + off + 2);
		if (off + 4u + clen > len)
			break;
		const uint8_t *p = buf + off + 4u;

		switch (code)
		{
		case L2CAP_CMD_CONN_REQ:
			if (clen >= 4u)
			{
				uint16_t psm  = _le16(p + 0);
				uint16_t scid = _le16(p + 2);
				bt_l2cap_chan_t *ch = NULL;
				if (psm == L2CAP_PSM_HID_CTRL) ch = &lk->ctrl_ch;
				else if (psm == L2CAP_PSM_HID_INTR) ch = &lk->intr_ch;

				uint8_t rsp[8];
				if (ch)
				{
					ch->remote_cid      = scid;
					ch->state           = L2CAP_CH_CONFIG;
					ch->local_cfg_done  = false;
					ch->remote_cfg_done = false;

					_put_le16(rsp + 0, ch->local_cid);
					_put_le16(rsp + 2, scid);
					_put_le16(rsp + 4, 0x0000u); /* Success */
					_put_le16(rsp + 6, 0x0000u);
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_RSP, id, rsp, 8);

					/* Immediately send our Configuration Request */
					_send_cfg_req(l2, lk, ch);
				}
				else
				{
					_put_le16(rsp + 0, 0x0000u);
					_put_le16(rsp + 2, scid);
					_put_le16(rsp + 4, 0x0002u); /* PSM not supported */
					_put_le16(rsp + 6, 0x0000u);
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_RSP, id, rsp, 8);
				}
			}
			break;

		case L2CAP_CMD_CONN_RSP:
			if (clen >= 8u)
			{
				uint16_t dcid   = _le16(p + 0);
				uint16_t scid   = _le16(p + 2);
				uint16_t result = _le16(p + 4);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, scid);
				if (ch)
				{
					if (result == 0x0000u)
					{
						ch->remote_cid = dcid;
						ch->state      = L2CAP_CH_CONFIG;
						_send_cfg_req(l2, lk, ch);
					}
					else if (result != 0x0001u) /* 0x0001 = Pending */
					{
						ch->state = L2CAP_CH_CLOSED;
					}
				}
			}
			break;

		case L2CAP_CMD_CFG_REQ:
			if (clen >= 4u)
			{
				uint16_t dcid  = _le16(p + 0);
				uint16_t flags = _le16(p + 2);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, dcid);
				if (ch && ch->remote_cid != 0)
				{
					uint8_t rsp[6];
					_put_le16(rsp + 0, ch->remote_cid);
					_put_le16(rsp + 2, flags & 0x0001u);
					_put_le16(rsp + 4, 0x0000u); /* Success */
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_CFG_RSP, id, rsp, 6);

					if ((flags & 0x0001u) == 0)
					{
						ch->remote_cfg_done = true;
						_check_hid_ready(l2, conn_idx, lk);
					}
				}
			}
			break;

		case L2CAP_CMD_CFG_RSP:
			if (clen >= 6u)
			{
				uint16_t scid   = _le16(p + 0);
				uint16_t flags  = _le16(p + 2);
				uint16_t result = _le16(p + 4);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, scid);
				if (ch && result == 0x0000u && (flags & 0x0001u) == 0)
				{
					ch->local_cfg_done = true;
					_check_hid_ready(l2, conn_idx, lk);
				}
			}
			break;

		case L2CAP_CMD_DISCONN_REQ:
			if (clen >= 4u)
			{
				uint16_t dcid = _le16(p + 0);
				uint16_t scid = _le16(p + 2);
				uint8_t rsp[4];
				_put_le16(rsp + 0, dcid);
				_put_le16(rsp + 2, scid);
				_send_sig(l2, lk->acl_handle, L2CAP_CMD_DISCONN_RSP, id, rsp, 4);

				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, dcid);
				if (ch)
				{
					ch->state           = L2CAP_CH_CLOSED;
					ch->remote_cid      = 0;
					ch->local_cfg_done  = false;
					ch->remote_cfg_done = false;
				}
				if (lk->hid_ready_notified)
				{
					lk->hid_ready_notified = false;
					if (l2->hid_cb.on_hid_disconnected)
						l2->hid_cb.on_hid_disconnected(l2->hid_user, conn_idx);
				}
			}
			break;

		case L2CAP_CMD_ECHO_REQ:
			_send_sig(l2, lk->acl_handle, L2CAP_CMD_ECHO_RSP, id, p, (clen > 64u) ? 64u : clen);
			break;

		case L2CAP_CMD_INFO_REQ:
			if (clen >= 2u)
			{
				uint16_t info_type = _le16(p + 0);
				if (info_type == 0x0002u) /* Extended Features Mask */
				{
					uint8_t rsp[8];
					_put_le16(rsp + 0, info_type);
					_put_le16(rsp + 2, 0x0000u); /* Success */
					rsp[4] = 0x00u; rsp[5] = 0x00u; rsp[6] = 0x00u; rsp[7] = 0x00u;
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_INFO_RSP, id, rsp, 8);
				}
				else
				{
					uint8_t rsp[4];
					_put_le16(rsp + 0, info_type);
					_put_le16(rsp + 2, 0x0001u); /* Not supported */
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_INFO_RSP, id, rsp, 4);
				}
			}
			break;

		default:
			break;
		}

		off += (uint16_t)(4u + clen);
	}
}

static void _on_acl_encrypted(void *user, int conn_idx, uint16_t handle,
                              const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
                              bool host_initiated)
{
	bt_l2cap_t *l2 = (bt_l2cap_t *)user;
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	memset(lk, 0, sizeof(*lk));
	lk->active           = true;
	lk->host_initiated   = host_initiated;
	lk->acl_handle       = handle;
	memcpy(lk->addr, addr, 6);
	lk->ctrl_type        = ctrl_type;
	lk->encrypted_ts_ms  = l2->hci->ops->get_ms(l2->hci->ops_ctx);
	lk->next_sig_id      = 1u;

	/* Assign deterministic unique local CIDs per connection slot (0x0040..0x0047) */
	lk->ctrl_ch.psm       = L2CAP_PSM_HID_CTRL;
	lk->ctrl_ch.local_cid = (uint16_t)(0x0040u + (uint16_t)(conn_idx * 2));
	lk->intr_ch.psm       = L2CAP_PSM_HID_INTR;
	lk->intr_ch.local_cid = (uint16_t)(0x0041u + (uint16_t)(conn_idx * 2));

	/* If host paged the controller, open HID Control (PSM 0x0011) immediately. */
	if (host_initiated)
	{
		lk->host_kick_sent = true;
		_send_conn_req(l2, lk, &lk->ctrl_ch);
	}
}

static void _on_acl_disconnected(void *user, int conn_idx, uint16_t handle, uint8_t reason)
{
	(void)handle;
	(void)reason;
	bt_l2cap_t *l2 = (bt_l2cap_t *)user;
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	if (lk->hid_ready_notified && l2->hid_cb.on_hid_disconnected)
		l2->hid_cb.on_hid_disconnected(l2->hid_user, conn_idx);

	memset(lk, 0, sizeof(*lk));
}

static void _on_acl_data(void *user, int conn_idx, uint16_t handle,
                         const uint8_t *l2cap_pdu, uint16_t l2cap_len)
{
	(void)handle;
	bt_l2cap_t *l2 = (bt_l2cap_t *)user;
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS || l2cap_len < 4u)
		return;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	if (!lk->active)
		return;

	uint16_t plen = _le16(l2cap_pdu + 0);
	uint16_t cid  = _le16(l2cap_pdu + 2);
	if (4u + plen > l2cap_len)
		plen = (uint16_t)(l2cap_len - 4u);

	const uint8_t *payload = l2cap_pdu + 4u;

	if (cid == L2CAP_CID_SIGNALING)
	{
		_handle_signaling(l2, conn_idx, lk, payload, plen);
	}
	else if (cid == lk->intr_ch.local_cid)
	{
		if (l2->hid_cb.on_hid_data)
			l2->hid_cb.on_hid_data(l2->hid_user, conn_idx, true, payload, plen);
	}
	else if (cid == lk->ctrl_ch.local_cid)
	{
		if (l2->hid_cb.on_hid_data)
			l2->hid_cb.on_hid_data(l2->hid_user, conn_idx, false, payload, plen);
	}
}

void bt_l2cap_init(bt_l2cap_t *l2, bt_hci_t *hci, const bt_l2cap_hid_cb_t *hid_cb, void *hid_user)
{
	memset(l2, 0, sizeof(*l2));
	l2->hci      = hci;
	l2->hid_user = hid_user;
	if (hid_cb)
		l2->hid_cb = *hid_cb;
}

void bt_l2cap_get_hci_callbacks(bt_hci_callbacks_t *out_cb)
{
	if (!out_cb)
		return;
	out_cb->on_acl_encrypted    = _on_acl_encrypted;
	out_cb->on_acl_disconnected = _on_acl_disconnected;
	out_cb->on_acl_data         = _on_acl_data;
}

void bt_l2cap_poll(bt_l2cap_t *l2)
{
	if (!l2 || !l2->hci || !l2->hci->ready)
		return;

	uint32_t now = l2->hci->ops->get_ms(l2->hci->ops_ctx);
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		bt_l2cap_link_t *lk = &l2->links[i];
		if (!lk->active || lk->hid_ready_notified)
			continue;

		/*
		 * If controller initiated ACL+Encryption but didn't initiate L2CAP within 400ms,
		 * proactively open HID Control (0x0011) -> HID Interrupt (0x0013) from the host!
		 */
		if (!lk->host_kick_sent &&
		    lk->ctrl_ch.state == L2CAP_CH_CLOSED &&
		    (now - lk->encrypted_ts_ms) >= 400u)
		{
			lk->host_kick_sent = true;
			_send_conn_req(l2, lk, &lk->ctrl_ch);
		}
	}
}

bool bt_l2cap_send_hid(bt_l2cap_t *l2, int conn_idx, bool is_interrupt,
                       const uint8_t *payload, uint16_t len)
{
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return false;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	if (!lk->active)
		return false;

	bt_l2cap_chan_t *ch = is_interrupt ? &lk->intr_ch : &lk->ctrl_ch;
	if (ch->state != L2CAP_CH_OPEN || ch->remote_cid == 0)
		return false;

	return _send_l2cap_pdu(l2, lk->acl_handle, ch->remote_cid, payload, len);
}
