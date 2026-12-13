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

static char _l2_hex(uint8_t v)
{
	static const char hex[] = "0123456789ABCDEF";
	return hex[v & 0x0Fu];
}

static void _l2_log(bt_l2cap_t *l2, const char *tag, uint16_t v1, uint8_t v2)
{
	if (!l2 || !l2->hci || !l2->hci->ops || !l2->hci->ops->log)
		return;
	char buf[64];
	size_t p = 0;
	while (tag && *tag && p < 36u)
		buf[p++] = *tag++;
	buf[p++] = ' '; buf[p++] = 'v'; buf[p++] = '1'; buf[p++] = '=';
	buf[p++] = _l2_hex((uint8_t)(v1 >> 12));
	buf[p++] = _l2_hex((uint8_t)(v1 >> 8));
	buf[p++] = _l2_hex((uint8_t)(v1 >> 4));
	buf[p++] = _l2_hex((uint8_t)v1);
	buf[p++] = ' '; buf[p++] = 'v'; buf[p++] = '2'; buf[p++] = '=';
	buf[p++] = _l2_hex((uint8_t)(v2 >> 4));
	buf[p++] = _l2_hex(v2);
	buf[p]   = '\0';
	l2->hci->ops->log(l2->hci->ops_ctx, buf);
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
	if (l2->hci && l2->hci->ops)
		ch->conn_sent_ms = l2->hci->ops->get_ms(l2->hci->ops_ctx);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_REQ, _next_id(lk), p, 4);
}

static void _send_cfg_req_mtu(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch, uint16_t mtu)
{
	/* Config Request: Dest CID (2), Flags (2), MTU Option (type=1, len=2, mtu) */
	uint8_t p[8];
	_put_le16(p + 0, ch->remote_cid);
	_put_le16(p + 2, 0x0000u);
	p[4] = 0x01u; /* Option: MTU */
	p[5] = 0x02u; /* Length: 2 */
	_put_le16(p + 6, mtu);
	if (l2->hci && l2->hci->ops)
		ch->cfg_sent_ms = l2->hci->ops->get_ms(l2->hci->ops_ctx);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CFG_REQ, _next_id(lk), p, 8);
}

static void _send_cfg_req(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch)
{
	_send_cfg_req_mtu(l2, lk, ch, L2CAP_LOCAL_MTU);
}

static void _send_info_req(bt_l2cap_t *l2, bt_l2cap_link_t *lk, uint16_t info_type)
{
	uint8_t p[2];
	_put_le16(p + 0, info_type);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_INFO_REQ, _next_id(lk), p, 2);
}

static void _send_cfg_req_empty(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch)
{
	/* Config Request with no options (uses default L2CAP parameters, universally accepted) */
	uint8_t p[4];
	_put_le16(p + 0, ch->remote_cid);
	_put_le16(p + 2, 0x0000u);
	if (l2->hci && l2->hci->ops)
		ch->cfg_sent_ms = l2->hci->ops->get_ms(l2->hci->ops_ctx);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CFG_REQ, _next_id(lk), p, 4);
}

/*
 * Minimal SDP (PSM 0x0001) responder for third-party multi-mode Switch controllers
 * (such as GameSir Nova Lite) that query the Switch host's PnP Device ID (0x1200)
 * immediately after encryption before bringing up HID channels.
 */
static const uint8_t s_sdp_pnp_attr_list[53] = {
	0x35u, 0x33u,                                       /* DES Sequence (51 bytes) */
	0x09u, 0x00u, 0x00u, 0x0Au, 0x00u, 0x01u, 0x00u, 0x01u, /* 0x0000 ServiceRecordHandle */
	0x09u, 0x00u, 0x01u, 0x35u, 0x03u, 0x19u, 0x12u, 0x00u, /* 0x0001 ServiceClassIDList = [0x1200 PnP] */
	0x09u, 0x02u, 0x00u, 0x09u, 0x01u, 0x03u,           /* 0x0200 SpecificationID = 1.3 */
	0x09u, 0x02u, 0x01u, 0x09u, 0x05u, 0x7Eu,           /* 0x0201 VendorID = 0x057E (Nintendo) */
	0x09u, 0x02u, 0x02u, 0x09u, 0x20u, 0x00u,           /* 0x0202 ProductID = 0x2000 (Switch Host) */
	0x09u, 0x02u, 0x03u, 0x09u, 0x01u, 0x00u,           /* 0x0203 Version = 0x0100 */
	0x09u, 0x02u, 0x04u, 0x28u, 0x01u,                  /* 0x0204 PrimaryRecord = true */
	0x09u, 0x02u, 0x05u, 0x09u, 0x00u, 0x02u,           /* 0x0205 VendorIDSource = USB-IF */
};

static uint16_t _sdp_find_uuid16(const uint8_t *buf, uint16_t len)
{
	/* Scan SDP data element buffer for 16-bit UUID (type 0x19 + 2B big-endian) */
	for (uint16_t i = 0; i + 3u <= len; i++)
	{
		if (buf[i] == 0x19u)
			return (uint16_t)(((uint16_t)buf[i + 1u] << 8) | buf[i + 2u]);
	}
	return 0u;
}

static void _handle_sdp_pdu(bt_l2cap_t *l2, bt_l2cap_link_t *lk, const uint8_t *buf, uint16_t len)
{
	if (!lk->sdp_ch.remote_cid || len < 5u)
		return;

	uint8_t pdu_id = buf[0];
	uint8_t tid_hi = buf[1];
	uint8_t tid_lo = buf[2];
	uint16_t uuid  = _sdp_find_uuid16(buf + 5u, (uint16_t)(len - 5u));
	bool match_pnp = (uuid == 0x1200u || uuid == 0x1002u || uuid == 0x0100u || uuid == 0u);

	_l2_log(l2, "SDP_RX_PDU", uuid, pdu_id);

	if (pdu_id == 0x02u) /* SDP_ServiceSearchRequest */
	{
		if (match_pnp)
		{
			uint8_t rsp[14] = {
				0x03u, tid_hi, tid_lo, 0x00u, 0x09u,
				0x00u, 0x01u, 0x00u, 0x01u,
				0x00u, 0x01u, 0x00u, 0x01u,
				0x00u
			};
			_send_l2cap_pdu(l2, lk->acl_handle, lk->sdp_ch.remote_cid, rsp, sizeof(rsp));
		}
		else
		{
			uint8_t rsp[10] = {
				0x03u, tid_hi, tid_lo, 0x00u, 0x05u,
				0x00u, 0x00u, 0x00u, 0x00u, 0x00u
			};
			_send_l2cap_pdu(l2, lk->acl_handle, lk->sdp_ch.remote_cid, rsp, sizeof(rsp));
		}
	}
	else if (pdu_id == 0x04u) /* SDP_ServiceAttributeRequest */
	{
		uint8_t rsp[5u + 2u + sizeof(s_sdp_pnp_attr_list) + 1u];
		uint16_t attr_cnt  = (uint16_t)sizeof(s_sdp_pnp_attr_list);
		uint16_t param_len = (uint16_t)(2u + attr_cnt + 1u);
		rsp[0] = 0x05u;
		rsp[1] = tid_hi;
		rsp[2] = tid_lo;
		rsp[3] = (uint8_t)(param_len >> 8);
		rsp[4] = (uint8_t)(param_len & 0xFFu);
		rsp[5] = (uint8_t)(attr_cnt >> 8);
		rsp[6] = (uint8_t)(attr_cnt & 0xFFu);
		memcpy(rsp + 7u, s_sdp_pnp_attr_list, attr_cnt);
		rsp[7u + attr_cnt] = 0x00u; /* ContinuationState = 0 */
		_send_l2cap_pdu(l2, lk->acl_handle, lk->sdp_ch.remote_cid, rsp, (uint16_t)sizeof(rsp));
	}
	else if (pdu_id == 0x06u) /* SDP_ServiceSearchAttributeRequest */
	{
		if (match_pnp)
		{
			uint8_t rsp[5u + 2u + 2u + sizeof(s_sdp_pnp_attr_list) + 1u];
			uint16_t attr_cnt  = (uint16_t)(2u + sizeof(s_sdp_pnp_attr_list));
			uint16_t param_len = (uint16_t)(2u + attr_cnt + 1u);
			rsp[0] = 0x07u;
			rsp[1] = tid_hi;
			rsp[2] = tid_lo;
			rsp[3] = (uint8_t)(param_len >> 8);
			rsp[4] = (uint8_t)(param_len & 0xFFu);
			rsp[5] = (uint8_t)(attr_cnt >> 8);
			rsp[6] = (uint8_t)(attr_cnt & 0xFFu);
			rsp[7] = 0x35u;
			rsp[8] = (uint8_t)sizeof(s_sdp_pnp_attr_list);
			memcpy(rsp + 9u, s_sdp_pnp_attr_list, sizeof(s_sdp_pnp_attr_list));
			rsp[9u + sizeof(s_sdp_pnp_attr_list)] = 0x00u;
			_send_l2cap_pdu(l2, lk->acl_handle, lk->sdp_ch.remote_cid, rsp, (uint16_t)sizeof(rsp));
		}
		else
		{
			uint8_t rsp[10] = {
				0x07u, tid_hi, tid_lo, 0x00u, 0x05u,
				0x00u, 0x02u, 0x35u, 0x00u, 0x00u
			};
			_send_l2cap_pdu(l2, lk->acl_handle, lk->sdp_ch.remote_cid, rsp, sizeof(rsp));
		}
	}
}

static void _check_hid_ready(bt_l2cap_t *l2, int conn_idx, bt_l2cap_link_t *lk)
{
	if (lk->sdp_ch.local_cfg_done && lk->sdp_ch.remote_cfg_done)
		lk->sdp_ch.state = L2CAP_CH_OPEN;
	if (lk->ctrl_ch.local_cfg_done && lk->ctrl_ch.remote_cfg_done)
		lk->ctrl_ch.state = L2CAP_CH_OPEN;
	if (lk->intr_ch.local_cfg_done && lk->intr_ch.remote_cfg_done)
		lk->intr_ch.state = L2CAP_CH_OPEN;

	/* If host initiated Ctrl and Ctrl just opened, now open Intr (PSM 0x0013) */
	if (lk->ctrl_ch.state == L2CAP_CH_OPEN &&
	    lk->intr_ch.state == L2CAP_CH_CLOSED &&
	    !lk->intr_ch.conn_pending &&
	    (lk->host_initiated || lk->host_kick_sent))
	{
		lk->intr_kick_sent = true;
		_l2_log(l2, "L2_TX_CREQ", L2CAP_PSM_HID_INTR, (uint8_t)conn_idx);
		_send_conn_req(l2, lk, &lk->intr_ch);
	}

	if (!lk->hid_ready_notified &&
	    lk->encrypted &&
	    lk->ctrl_ch.state == L2CAP_CH_OPEN &&
	    lk->intr_ch.state == L2CAP_CH_OPEN)
	{
		lk->hid_ready_notified = true;
		_l2_log(l2, "L2_HID_READY", lk->acl_handle, (uint8_t)lk->ctrl_type);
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
	if (lk->sdp_ch.local_cid == lcid)
		return &lk->sdp_ch;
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
				_l2_log(l2, "L2_RX_CREQ", psm, (uint8_t)scid);
				bt_l2cap_chan_t *ch = NULL;
				bool is_sdp = false;
				if (psm == L2CAP_PSM_HID_CTRL) ch = &lk->ctrl_ch;
				else if (psm == L2CAP_PSM_HID_INTR) ch = &lk->intr_ch;
				else if (psm == L2CAP_PSM_SDP) { ch = &lk->sdp_ch; is_sdp = true; }

				uint8_t rsp[8];
				if (ch)
				{
					ch->remote_cid      = scid;
					ch->local_cfg_done  = false;
					ch->remote_cfg_done = false;
					ch->cfg_retried     = false;
					ch->cfg_retry_cnt   = 0;

					if (!is_sdp && !lk->encrypted)
					{
						/*
						 * Controller requested HID channel before link encryption completed:
						 * reply Pending (Authentication Pending) per L2CAP Core Spec and
						 * complete with Success immediately once HCI_Encryption_Change fires!
						 */
						ch->conn_pending    = true;
						ch->pending_conn_id = id;
						_l2_log(l2, "L2_CONN_PEND", psm, id);

						_put_le16(rsp + 0, ch->local_cid);
						_put_le16(rsp + 2, scid);
						_put_le16(rsp + 4, 0x0001u); /* Connection Pending */
						_put_le16(rsp + 6, 0x0001u); /* Authentication Pending */
						_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_RSP, id, rsp, 8);
					}
					else
					{
						ch->conn_pending = false;
						ch->state        = L2CAP_CH_CONFIG;

						_put_le16(rsp + 0, ch->local_cid);
						_put_le16(rsp + 2, scid);
						_put_le16(rsp + 4, 0x0000u); /* Success */
						_put_le16(rsp + 6, 0x0000u);
						_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_RSP, id, rsp, 8);

						/* Immediately send our Configuration Request */
						_send_cfg_req(l2, lk, ch);
					}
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
				_l2_log(l2, "L2_RX_CRSP", result, (uint8_t)dcid);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, scid);
				if (ch)
				{
					if (result == 0x0000u)
					{
						ch->remote_cid    = dcid;
						ch->state         = L2CAP_CH_CONFIG;
						ch->cfg_retried   = false;
						ch->cfg_retry_cnt = 0;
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
				_l2_log(l2, "L2_RX_CFGRQ", dcid, (uint8_t)clen);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, dcid);
				if (ch && ch->remote_cid != 0)
				{
					/* Echo accepted MTU option if present (required by some 3rd-party BT stacks) */
					uint8_t rsp[10];
					uint16_t rlen = 6u;
					_put_le16(rsp + 0, ch->remote_cid);
					_put_le16(rsp + 2, flags & 0x0001u);
					_put_le16(rsp + 4, 0x0000u); /* Success */
					uint16_t opt = 4u;
					while (opt + 2u <= clen)
					{
						uint8_t otype = p[opt] & 0x7Fu;
						uint8_t olen  = p[opt + 1u];
						if (opt + 2u + olen > clen)
							break;
						if (otype == 0x01u && olen == 2u && rlen + 4u <= sizeof(rsp))
						{
							rsp[rlen++] = 0x01u;
							rsp[rlen++] = 0x02u;
							rsp[rlen++] = p[opt + 2u];
							rsp[rlen++] = p[opt + 3u];
						}
						opt += (uint16_t)(2u + olen);
					}
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_CFG_RSP, id, rsp, rlen);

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
				_l2_log(l2, "L2_RX_CFGRS", result, (uint8_t)scid);
				bt_l2cap_chan_t *ch = _find_ch_by_local_cid(lk, scid);
				if (ch)
				{
					if (result == 0x0000u && (flags & 0x0001u) == 0)
					{
						ch->local_cfg_done = true;
						_check_hid_ready(l2, conn_idx, lk);
					}
					else if (result != 0x0000u && !ch->cfg_retried)
					{
						/* Adopt peer-proposed MTU if provided, else retry empty default config */
						uint16_t peer_mtu = 0;
						uint16_t opt = 6u;
						while (opt + 2u <= clen)
						{
							uint8_t otype = p[opt] & 0x7Fu;
							uint8_t olen  = p[opt + 1u];
							if (opt + 2u + olen > clen)
								break;
							if (otype == 0x01u && olen == 2u)
								peer_mtu = _le16(p + opt + 2u);
							opt += (uint16_t)(2u + olen);
						}
						_l2_log(l2, "L2_CFG_ERR", peer_mtu ? peer_mtu : ch->psm, (uint8_t)result);
						ch->cfg_retried = true;
						if (peer_mtu >= 48u)
							_send_cfg_req_mtu(l2, lk, ch, peer_mtu);
						else
							_send_cfg_req_empty(l2, lk, ch);
					}
				}
			}
			break;

		case L2CAP_CMD_DISCONN_REQ:
			if (clen >= 4u)
			{
				uint16_t dcid = _le16(p + 0);
				uint16_t scid = _le16(p + 2);
				_l2_log(l2, "L2_RX_DREQ", dcid, (uint8_t)scid);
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
					ch->cfg_retry_cnt   = 0;
					if (ch == &lk->sdp_ch)
					{
						if (l2->hci && l2->hci->ops)
							lk->sdp_closed_ts_ms = l2->hci->ops->get_ms(l2->hci->ops_ctx);
					}
					else if (lk->hid_ready_notified)
					{
						lk->hid_ready_notified = false;
						if (l2->hid_cb.on_hid_disconnected)
							l2->hid_cb.on_hid_disconnected(l2->hid_user, conn_idx);
					}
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
				_l2_log(l2, "L2_RX_IREQ", info_type, id);
				if (info_type == 0x0002u) /* Extended Features Mask */
				{
					uint8_t rsp[8];
					_put_le16(rsp + 0, info_type);
					_put_le16(rsp + 2, 0x0000u); /* Success */
					/* Bit 7 (0x80) = Fixed Channels Supported (matches Horizon OS BlueDroid) */
					rsp[4] = 0x80u; rsp[5] = 0x00u; rsp[6] = 0x00u; rsp[7] = 0x00u;
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_INFO_RSP, id, rsp, 8);
				}
				else if (info_type == 0x0003u) /* Fixed Channels Supported */
				{
					uint8_t rsp[12];
					memset(rsp, 0, sizeof(rsp));
					_put_le16(rsp + 0, info_type);
					_put_le16(rsp + 2, 0x0000u); /* Success */
					rsp[4] = 0x02u;              /* Bit 1: L2CAP Signaling Channel (0x0001) */
					_send_sig(l2, lk->acl_handle, L2CAP_CMD_INFO_RSP, id, rsp, 12);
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

		case L2CAP_CMD_INFO_RSP:
			if (clen >= 4u)
				_l2_log(l2, "L2_RX_IRSP", _le16(p + 0), p[2]);
			break;

		case L2CAP_CMD_REJECT:
			_l2_log(l2, "L2_RX_REJ", (clen >= 2u) ? _le16(p + 0) : 0u, id);
			break;

		default:
			_l2_log(l2, "L2_RX_UNK", (uint16_t)code, (uint8_t)clen);
			break;
		}

		off += (uint16_t)(4u + clen);
	}
}

static void _init_link_slot(bt_l2cap_link_t *lk, int conn_idx, uint16_t handle,
                            const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
                            bool host_initiated)
{
	memset(lk, 0, sizeof(*lk));
	lk->active         = true;
	lk->encrypted      = false;
	lk->host_initiated = host_initiated;
	lk->acl_handle     = handle;
	memcpy(lk->addr, addr, 6);
	lk->ctrl_type      = ctrl_type;
	lk->next_sig_id    = 1u;

	/* Assign deterministic unique local CIDs (0x0060..0x0073) away from peer default 0x0040..0x004F */
	lk->ctrl_ch.psm       = L2CAP_PSM_HID_CTRL;
	lk->ctrl_ch.local_cid = (uint16_t)(0x0060u + (uint16_t)(conn_idx * 2));
	lk->intr_ch.psm       = L2CAP_PSM_HID_INTR;
	lk->intr_ch.local_cid = (uint16_t)(0x0061u + (uint16_t)(conn_idx * 2));
	lk->sdp_ch.psm        = L2CAP_PSM_SDP;
	lk->sdp_ch.local_cid  = (uint16_t)(0x0070u + (uint16_t)conn_idx);
}

static void _complete_pending_conn(bt_l2cap_t *l2, bt_l2cap_link_t *lk, bt_l2cap_chan_t *ch)
{
	if (!ch->conn_pending)
		return;
	ch->conn_pending = false;
	ch->state        = L2CAP_CH_CONFIG;
	_l2_log(l2, "L2_CONN_DONE", ch->psm, ch->pending_conn_id);

	uint8_t rsp[8];
	_put_le16(rsp + 0, ch->local_cid);
	_put_le16(rsp + 2, ch->remote_cid);
	_put_le16(rsp + 4, 0x0000u); /* Success */
	_put_le16(rsp + 6, 0x0000u);
	_send_sig(l2, lk->acl_handle, L2CAP_CMD_CONN_RSP, ch->pending_conn_id, rsp, 8);
	_send_cfg_req(l2, lk, ch);
}

static void _on_acl_connected(void *user, int conn_idx, uint16_t handle,
                              const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
                              bool host_initiated)
{
	bt_l2cap_t *l2 = (bt_l2cap_t *)user;
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	if (!lk->active || lk->acl_handle != handle)
		_init_link_slot(lk, conn_idx, handle, addr, ctrl_type, host_initiated);
}

static void _on_acl_encrypted(void *user, int conn_idx, uint16_t handle,
                              const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
                              bool host_initiated)
{
	bt_l2cap_t *l2 = (bt_l2cap_t *)user;
	if (!l2 || conn_idx < 0 || conn_idx >= (int)BT_HCI_MAX_CONNS)
		return;

	bt_l2cap_link_t *lk = &l2->links[conn_idx];
	if (!lk->active || lk->acl_handle != handle)
		_init_link_slot(lk, conn_idx, handle, addr, ctrl_type, host_initiated);

	lk->encrypted       = true;
	lk->encrypted_ts_ms = l2->hci->ops->get_ms(l2->hci->ops_ctx);

	/* Match Horizon OS (BlueDroid) / BlueZ: send L2CAP Information Request (Extended Features) */
	if (!lk->info_req_sent)
	{
		lk->info_req_sent = true;
		_send_info_req(l2, lk, 0x0002u);
	}

	/* Complete any controller CONN_REQ that arrived while encryption was in progress */
	_complete_pending_conn(l2, lk, &lk->ctrl_ch);
	_complete_pending_conn(l2, lk, &lk->intr_ch);

	/* If host paged the controller, open HID Control (PSM 0x0011) immediately. */
	if (host_initiated && lk->ctrl_ch.state == L2CAP_CH_CLOSED)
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
	else if (cid == lk->sdp_ch.local_cid)
	{
		_handle_sdp_pdu(l2, lk, payload, plen);
	}
	else if (lk->encrypted && cid == lk->intr_ch.local_cid)
	{
		if (l2->hid_cb.on_hid_data)
			l2->hid_cb.on_hid_data(l2->hid_user, conn_idx, true, payload, plen);
	}
	else if (lk->encrypted && cid == lk->ctrl_ch.local_cid)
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
	out_cb->on_acl_connected    = _on_acl_connected;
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
		if (!lk->active || !lk->encrypted || lk->hid_ready_notified)
			continue;

		/*
		 * Recover from third-party controllers (e.g. GameSir Nova Lite) that drop/ignore
		 * an MTU CFG_REQ on HID Interrupt or skip sending CFG_RSP after finishing their side.
		 */
		bt_l2cap_chan_t *hid_chs[2] = { &lk->ctrl_ch, &lk->intr_ch };
		for (int c = 0; c < 2; c++)
		{
			bt_l2cap_chan_t *ch = hid_chs[c];
			if (ch->state == L2CAP_CH_WAIT_CONN_RSP &&
			    ch->conn_retry_cnt < 3u &&
			    (int32_t)(now - ch->conn_sent_ms) >= 800)
			{
				ch->conn_retry_cnt++;
				_l2_log(l2, "L2_CREQ_RETRY", ch->psm, ch->conn_retry_cnt);
				_send_conn_req(l2, lk, ch);
			}
			else if (ch->state == L2CAP_CH_CONFIG && !ch->local_cfg_done && ch->remote_cid != 0)
			{
				int32_t elapsed = (int32_t)(now - ch->cfg_sent_ms);
				if (ch->cfg_retry_cnt == 0 && elapsed >= 400)
				{
					ch->cfg_retry_cnt = 1u;
					_l2_log(l2, "L2_CFG_RETRY", ch->psm, (uint8_t)ch->local_cid);
					_send_cfg_req_empty(l2, lk, ch);
				}
				else if (ch->cfg_retry_cnt == 1u && ch->remote_cfg_done && elapsed >= 600)
				{
					ch->cfg_retry_cnt  = 2u;
					ch->local_cfg_done = true;
					_l2_log(l2, "L2_CFG_FORCE", ch->psm, (uint8_t)ch->local_cid);
					_check_hid_ready(l2, (int)i, lk);
				}
			}
		}

		if (lk->hid_ready_notified)
			continue;

		/*
		 * Wait for any active SDP query (PSM 0x0001) to finish before kicking HID Control;
		 * once SDP closes (or after 650ms with no SDP), open HID Control -> HID Interrupt!
		 */
		bool sdp_busy = (lk->sdp_ch.state != L2CAP_CH_CLOSED) &&
		                ((int32_t)(now - lk->encrypted_ts_ms) < 1500);
		uint32_t kick_ref   = lk->sdp_closed_ts_ms ? lk->sdp_closed_ts_ms : lk->encrypted_ts_ms;
		int32_t  kick_delay = lk->sdp_closed_ts_ms ? 350 : 650;

		if (!sdp_busy &&
		    !lk->host_kick_sent &&
		    lk->ctrl_ch.state == L2CAP_CH_CLOSED &&
		    !lk->ctrl_ch.conn_pending &&
		    (int32_t)(now - kick_ref) >= kick_delay)
		{
			lk->host_kick_sent = true;
			_l2_log(l2, "L2_HOST_KICK", L2CAP_PSM_HID_CTRL, (uint8_t)i);
			_send_conn_req(l2, lk, &lk->ctrl_ch);
		}
		else if (!lk->intr_kick_sent &&
		         lk->ctrl_ch.state == L2CAP_CH_OPEN &&
		         lk->intr_ch.state == L2CAP_CH_CLOSED &&
		         !lk->intr_ch.conn_pending &&
		         (int32_t)(now - lk->encrypted_ts_ms) >= 1500)
		{
			lk->intr_kick_sent = true;
			_l2_log(l2, "L2_HOST_KICK", L2CAP_PSM_HID_INTR, (uint8_t)i);
			_send_conn_req(l2, lk, &lk->intr_ch);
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
