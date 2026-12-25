/*
 * StratosNX-CFW Stage 2 - Clean-Room Bluetooth Classic (BR/EDR) HCI Host Stack
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_hci.h"

#define H4_CMD                   0x01u
#define H4_ACL                   0x02u
#define H4_SCO                   0x03u
#define H4_EVT                   0x04u

#define RX_ST_TYPE               0u
#define RX_ST_HDR                1u
#define RX_ST_PAYLOAD            2u

#define HCI_ACL_MAX_FRAG         256u /* Safe BR/EDR ACL data chunk size */
#define HCI_PAGE_TIMEOUT_MS      4000u
#define HCI_PAGE_INTERVAL_MS     1500u
#define HCI_HANDSHAKE_TMO_MS     5000u

static uint16_t _le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static char _hexn(uint8_t v)
{
	static const char hex[] = "0123456789ABCDEF";
	return hex[v & 0x0Fu];
}

static void _hci_log_hex_evt(bt_hci_t *hci, const char *tag, const uint8_t *addr6,
                             uint16_t val1, uint8_t val2)
{
	if (!hci || !hci->ops || !hci->ops->log)
		return;
	char buf[96];
	size_t p = 0;
	while (tag && *tag && p < 40u)
		buf[p++] = *tag++;
	if (addr6)
	{
		buf[p++] = ' ';
		for (int i = 0; i < 6; i++)
		{
			if (i > 0) buf[p++] = ':';
			buf[p++] = _hexn((uint8_t)(addr6[i] >> 4));
			buf[p++] = _hexn(addr6[i]);
		}
	}
	buf[p++] = ' '; buf[p++] = 'v'; buf[p++] = '1'; buf[p++] = '=';
	buf[p++] = _hexn((uint8_t)(val1 >> 12));
	buf[p++] = _hexn((uint8_t)(val1 >> 8));
	buf[p++] = _hexn((uint8_t)(val1 >> 4));
	buf[p++] = _hexn((uint8_t)val1);
	buf[p++] = ' '; buf[p++] = 'v'; buf[p++] = '2'; buf[p++] = '=';
	buf[p++] = _hexn((uint8_t)(val2 >> 4));
	buf[p++] = _hexn(val2);
	buf[p]   = '\0';
	hci->ops->log(hci->ops_ctx, buf);
}

bool bt_hci_send_cmd(bt_hci_t *hci, uint16_t opcode, const uint8_t *params, uint8_t plen)
{
	if (!hci || !hci->ops || !hci->ops->send)
		return false;

	uint8_t buf[4 + 255];
	buf[0] = H4_CMD;
	buf[1] = (uint8_t)(opcode & 0xFFu);
	buf[2] = (uint8_t)((opcode >> 8) & 0xFFu);
	buf[3] = plen;
	if (plen > 0 && params)
		memcpy(buf + 4, params, plen);

	if (!hci->ops->send(hci->ops_ctx, buf, 4u + (size_t)plen))
	{
		_hci_log_hex_evt(hci, "HCI_TX_CMD_ERR", NULL, opcode, plen);
		return false;
	}
	return true;
}

bool bt_hci_send_acl(bt_hci_t *hci, uint16_t handle, const uint8_t *l2cap_pdu, uint16_t len)
{
	if (!hci || !hci->ops || !hci->ops->send || !l2cap_pdu || len == 0)
		return false;

	uint16_t off = 0;
	bool first = true;
	while (off < len)
	{
		uint16_t chunk = len - off;
		if (chunk > HCI_ACL_MAX_FRAG)
			chunk = HCI_ACL_MAX_FRAG;

		/* PB flags: 0x02 = First Auto-Flushable, 0x01 = Continuing; BC = 0x00 (Point-to-Point) */
		uint16_t hfield = (handle & 0x0FFFu) | ((first ? 0x02u : 0x01u) << 12);

		uint8_t pkt[5 + HCI_ACL_MAX_FRAG];
		pkt[0] = H4_ACL;
		pkt[1] = (uint8_t)(hfield & 0xFFu);
		pkt[2] = (uint8_t)((hfield >> 8) & 0xFFu);
		pkt[3] = (uint8_t)(chunk & 0xFFu);
		pkt[4] = (uint8_t)((chunk >> 8) & 0xFFu);
		memcpy(pkt + 5, l2cap_pdu + off, chunk);

		if (!hci->ops->send(hci->ops_ctx, pkt, 5u + (size_t)chunk))
		{
			_hci_log_hex_evt(hci, "HCI_TX_ACL_ERR", NULL, handle, (uint8_t)chunk);
			return false;
		}

		hci->acl_tx_count++;
		off += chunk;
		first = false;
	}
	return true;
}

bt_acl_conn_t *bt_hci_find_conn(bt_hci_t *hci, uint16_t handle, int *out_idx)
{
	if (!hci)
		return NULL;
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hci->conns[i].in_use && hci->conns[i].handle == handle)
		{
			if (out_idx)
				*out_idx = (int)i;
			return &hci->conns[i];
		}
	}
	return NULL;
}

static bt_acl_conn_t *_find_conn_by_addr(bt_hci_t *hci, const uint8_t canon[6], int *out_idx)
{
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hci->conns[i].in_use && bt_addr_eq(hci->conns[i].addr, canon))
		{
			if (out_idx)
				*out_idx = (int)i;
			return &hci->conns[i];
		}
	}
	return NULL;
}

static bt_acl_conn_t *_alloc_conn(bt_hci_t *hci, int *out_idx)
{
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (!hci->conns[i].in_use)
		{
			memset(&hci->conns[i], 0, sizeof(hci->conns[i]));
			hci->conns[i].in_use = true;
			hci->conns[i].handle = BT_HCI_HANDLE_INVALID;
			if (out_idx)
				*out_idx = (int)i;
			return &hci->conns[i];
		}
	}
	return NULL;
}

static void _set_link_supervision_timeout(bt_hci_t *hci, uint16_t handle, uint16_t slots)
{
	uint8_t p[4];
	p[0] = (uint8_t)(handle & 0xFFu);
	p[1] = (uint8_t)((handle >> 8) & 0xFFu);
	p[2] = (uint8_t)(slots & 0xFFu);
	p[3] = (uint8_t)((slots >> 8) & 0xFFu);
	bt_hci_send_cmd(hci, HCI_OP_WRITE_LINK_SUP_TIMEOUT, p, 4);
}

static void _handle_evt_conn_request(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 10u)
		return;

	uint8_t canon[6];
	bt_addr_from_hci(p, canon);
	uint8_t link_type = p[9];

	/* Accept ONLY ACL (0x01) connections from devices present in our paired DB! */
	bt_paired_device_t *dev = (link_type == 0x01u) ? bt_db_find_by_canon_addr(hci->db, canon) : NULL;

	if (dev && bt_hci_connected_count(hci) < BT_HCI_MAX_CONNS)
	{
		/*
		 * Request Role = 0x00 (Become Master / Central) so our Switch controls
		 * LMP encryption (HCI_Set_Connection_Encryption), Link Supervision Timeout,
		 * and multi-controller piconet scheduling (Joy-Con L + R + Pro / GameSir).
		 * If a stubborn peer rejects role switch with 0x21/0x25, prefer_slave_role flips.
		 */
		uint8_t req_role = dev->prefer_slave_role ? 0x01u : 0x00u;
		_hci_log_hex_evt(hci, "HCI_CONN_REQ_ACC", canon, (uint16_t)dev->ctrl_type, req_role);
		/* Cancel any in-flight active page to avoid controller contention */
		if (hci->paging_in_flight && !bt_addr_eq(hci->paging_addr, canon))
		{
			uint8_t cancel_p[6];
			bt_addr_to_hci(hci->paging_addr, cancel_p);
			bt_hci_send_cmd(hci, HCI_OP_CREATE_CONN_CANCEL, cancel_p, 6);
			hci->paging_in_flight = false;
		}

		uint8_t acc[7];
		memcpy(acc, p, 6); /* Same LSB-first BD_ADDR */
		acc[6] = req_role;
		bt_hci_send_cmd(hci, HCI_OP_ACCEPT_CONN_REQ, acc, 7);
	}
	else
	{
		_hci_log_hex_evt(hci, "HCI_CONN_REQ_REJ", canon, 0, link_type);
		uint8_t rej[7];
		memcpy(rej, p, 6);
		rej[6] = 0x0Fu; /* Connection Rejected due to Unacceptable BD_ADDR */
		bt_hci_send_cmd(hci, HCI_OP_REJECT_CONN_REQ, rej, 7);
	}
}

static void _handle_evt_role_change(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 8u)
		return;

	uint8_t status   = p[0];
	uint8_t canon[6];
	bt_addr_from_hci(p + 1, canon);
	uint8_t new_role = p[7]; /* 0x00 = Master, 0x01 = Slave */

	_hci_log_hex_evt(hci, "HCI_ROLE_CHG", canon, (uint16_t)status, new_role);

	hci->last_role_valid     = true;
	memcpy(hci->last_role_addr, canon, 6);
	hci->last_role_is_master = (status == 0x00u && new_role == 0x00u);

	bt_acl_conn_t *c = _find_conn_by_addr(hci, canon, NULL);
	if (c && status == 0x00u)
		c->is_master = (new_role == 0x00u);
}

static void _handle_evt_conn_complete(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 11u)
		return;

	uint8_t  status    = p[0];
	uint16_t handle    = _le16(p + 1) & 0x0FFFu;
	uint8_t  canon[6];
	bt_addr_from_hci(p + 3, canon);
	uint8_t  link_type = p[9];
	uint8_t  enc_en    = p[10];

	bool was_host_page = false;
	if (hci->paging_in_flight && bt_addr_eq(hci->paging_addr, canon))
	{
		hci->paging_in_flight = false;
		was_host_page = true;
		hci->next_page_ms = hci->ops->get_ms(hci->ops_ctx) + HCI_PAGE_INTERVAL_MS;
	}

	_hci_log_hex_evt(hci, "HCI_CONN_CMP", canon, handle, status);

	if (status != 0x00u || link_type != 0x01u)
	{
		if (status == 0x21u || status == 0x25u)
		{
			/* Role Change Not Allowed / Role Switch Failed: flip preference for retry */
			bt_paired_device_t *fdev = bt_db_find_by_canon_addr(hci->db, canon);
			if (fdev)
				fdev->prefer_slave_role = !fdev->prefer_slave_role;
		}
		hci->last_role_valid = false;
		return;
	}

	bt_paired_device_t *dev = bt_db_find_by_canon_addr(hci->db, canon);
	if (!dev)
	{
		/* Should never happen; disconnect immediately for safety */
		bt_hci_disconnect(hci, handle, 0x13u);
		return;
	}

	int idx = -1;
	bt_acl_conn_t *c = _find_conn_by_addr(hci, canon, &idx);
	if (!c)
		c = _alloc_conn(hci, &idx);
	if (!c)
	{
		bt_hci_disconnect(hci, handle, 0x0Du); /* Limited Resources */
		return;
	}

	bool is_master = was_host_page ? true : !dev->prefer_slave_role;
	if (!was_host_page && hci->last_role_valid && bt_addr_eq(hci->last_role_addr, canon))
		is_master = hci->last_role_is_master;
	hci->last_role_valid = false;

	c->handle            = handle;
	c->host_initiated    = was_host_page;
	c->is_master         = is_master;
	c->role_switch_tried = false;
	memcpy(c->addr, canon, 6);
	c->ctrl_type         = dev->ctrl_type;
	c->paired_dev        = dev;
	c->state             = enc_en ? BT_ACL_ENCRYPTED : BT_ACL_CONNECTED;
	c->state_ts_ms       = hci->ops->get_ms(hci->ops_ctx);
	c->reasm_expected    = 0;
	c->reasm_have        = 0;

	/* Arm L2CAP signaling immediately so early INFO_REQ / CONN_REQ are never dropped */
	if (hci->cb.on_acl_connected)
		hci->cb.on_acl_connected(hci->cb_user, idx, handle, c->addr, c->ctrl_type, c->host_initiated);

	if (enc_en)
	{
		if (c->is_master)
		{
			c->feat_stage = 1u;
			_set_link_supervision_timeout(hci, handle, 0x1400u);
		}
		else
		{
			uint8_t fp[2] = { (uint8_t)(handle & 0xFFu), (uint8_t)((handle >> 8) & 0xFFu) };
			c->feat_stage = 2u;
			bt_hci_send_cmd(hci, HCI_OP_READ_REMOTE_FEATURES, fp, 2);
		}
		if (hci->cb.on_acl_encrypted)
			hci->cb.on_acl_encrypted(hci->cb_user, idx, handle, c->addr, c->ctrl_type, c->host_initiated);
	}
	else
	{
		/* Initiate BR/EDR Link Key Authentication immediately (1 cmd in flight for BCM4356) */
		uint8_t auth_p[2] = { (uint8_t)(handle & 0xFFu), (uint8_t)((handle >> 8) & 0xFFu) };
		bt_hci_send_cmd(hci, HCI_OP_AUTH_REQUESTED, auth_p, 2);
	}
}

static void _handle_evt_link_key_request(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 6u)
		return;

	bt_paired_device_t *dev = bt_db_find_by_hci_addr(hci->db, p);
	if (dev && dev->valid)
	{
		_hci_log_hex_evt(hci, "HCI_LKEY_REQ_OK", dev->addr, dev->use_reversed_key ? 1u : 0u, 1u);
		uint8_t reply[22];
		memcpy(reply, p, 6); /* Same LSB-first BD_ADDR */
		if (dev->use_reversed_key)
			bt_link_key_reverse(dev->link_key, reply + 6);
		else
			memcpy(reply + 6, dev->link_key, 16);

		bt_hci_send_cmd(hci, HCI_OP_LINK_KEY_REQ_REPLY, reply, 22);
	}
	else
	{
		uint8_t canon[6];
		bt_addr_from_hci(p, canon);
		_hci_log_hex_evt(hci, "HCI_LKEY_REQ_MISS", canon, 0, 0);
		bt_hci_send_cmd(hci, HCI_OP_LINK_KEY_REQ_NEG_REPLY, p, 6);
	}
}

static void _handle_evt_auth_complete(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 3u)
		return;

	uint8_t  status = p[0];
	uint16_t handle = _le16(p + 1) & 0x0FFFu;
	int idx = -1;
	bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, &idx);
	if (!c)
		return;

	_hci_log_hex_evt(hci, "HCI_AUTH_CMP", c->addr, handle, status);

	if (status == 0x00u)
	{
		hci->auth_ok_count++;
		c->state       = BT_ACL_AUTHENTICATED;
		c->state_ts_ms = hci->ops->get_ms(hci->ops_ctx);

		/* Mandatory link encryption for Joy-Con & Pro Controller */
		uint8_t enc_p[3] = {
			(uint8_t)(handle & 0xFFu),
			(uint8_t)((handle >> 8) & 0xFFu),
			0x01u /* Link_Level_Encryption = ON */
		};
		bt_hci_send_cmd(hci, HCI_OP_SET_CONN_ENCRYPTION, enc_p, 3);
	}
	else
	{
		hci->auth_fail_count++;
		/*
		 * If Authentication Failure (0x05) occurs once, toggle key byte-order fallback
		 * for next reconnect (handles MSB vs LSB Link Key storage transparently without
		 * ever triggering re-pairing!).
		 */
		if (status == 0x05u && c->paired_dev && !c->paired_dev->tried_reversed)
		{
			c->paired_dev->use_reversed_key = !c->paired_dev->use_reversed_key;
			c->paired_dev->tried_reversed   = true;
		}
		if (c->state != BT_ACL_DISCONNECTING)
			bt_hci_disconnect(hci, handle, 0x05u);
	}
}

static void _handle_evt_encryption_change(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 4u)
		return;

	uint8_t  status = p[0];
	uint16_t handle = _le16(p + 1) & 0x0FFFu;
	uint8_t  enc_en = p[3];

	int idx = -1;
	bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, &idx);
	if (!c)
		return;

	_hci_log_hex_evt(hci, "HCI_ENC_CHG", c->addr,
	                 (uint16_t)((handle & 0x0FFFu) | ((uint16_t)(enc_en & 0x0Fu) << 12)),
	                 status);

	if (status == 0x00u && enc_en != 0x00u)
	{
		bool was_enc = (c->state == BT_ACL_ENCRYPTED);
		c->state       = BT_ACL_ENCRYPTED;
		c->state_ts_ms = hci->ops->get_ms(hci->ops_ctx);
		if (!was_enc)
		{
			/*
			 * Follow Horizon OS (BlueDroid) post-encryption sequence one HCI command at a time:
			 * Write_Link_Supervision_Timeout -> Read_Remote_Features -> Read_Remote_Version.
			 */
			if (c->is_master)
			{
				c->feat_stage = 1u;
				_set_link_supervision_timeout(hci, handle, 0x1400u);
			}
			else
			{
				uint8_t fp[2] = { (uint8_t)(handle & 0xFFu), (uint8_t)((handle >> 8) & 0xFFu) };
				c->feat_stage = 2u;
				bt_hci_send_cmd(hci, HCI_OP_READ_REMOTE_FEATURES, fp, 2);
			}
			if (hci->cb.on_acl_encrypted)
				hci->cb.on_acl_encrypted(hci->cb_user, idx, handle, c->addr, c->ctrl_type, c->host_initiated);
		}
	}
	else if (c->state != BT_ACL_DISCONNECTING)
	{
		bt_hci_disconnect(hci, handle, 0x13u);
	}
}

static void _handle_evt_disconn_complete(bt_hci_t *hci, const uint8_t *p, uint8_t plen)
{
	if (plen < 4u)
		return;

	uint8_t  status = p[0];
	uint16_t handle = _le16(p + 1) & 0x0FFFu;
	uint8_t  reason = p[3];
	if (status != 0x00u)
		return;

	int idx = -1;
	bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, &idx);
	if (!c)
		return;

	_hci_log_hex_evt(hci, "HCI_DISCONN", c->addr, handle, reason);

	if (hci->cb.on_acl_disconnected)
		hci->cb.on_acl_disconnected(hci->cb_user, idx, handle, reason);

	memset(c, 0, sizeof(*c));
	c->handle = BT_HCI_HANDLE_INVALID;
}

static void _dispatch_hci_event(bt_hci_t *hci, uint8_t evt_code, const uint8_t *p, uint8_t plen)
{
	hci->evt_count++;

	switch (evt_code)
	{
	case HCI_EVT_CONN_REQUEST:
		_handle_evt_conn_request(hci, p, plen);
		break;

	case HCI_EVT_CONN_COMPLETE:
		_handle_evt_conn_complete(hci, p, plen);
		break;

	case HCI_EVT_DISCONN_COMPLETE:
		_handle_evt_disconn_complete(hci, p, plen);
		break;

	case HCI_EVT_LINK_KEY_REQ:
		_handle_evt_link_key_request(hci, p, plen);
		break;

	case HCI_EVT_AUTH_COMPLETE:
		_handle_evt_auth_complete(hci, p, plen);
		break;

	case HCI_EVT_ENCRYPTION_CHANGE:
		_handle_evt_encryption_change(hci, p, plen);
		break;

	case HCI_EVT_ROLE_CHANGE:
		_handle_evt_role_change(hci, p, plen);
		break;

	case HCI_EVT_PIN_CODE_REQ:
		/* STRICT SAFETY: never re-pair or overwrite existing HOS pairing! */
		if (plen >= 6u)
		{
			hci->repair_blocked_count++;
			bt_hci_send_cmd(hci, HCI_OP_PIN_CODE_REQ_NEG_REPLY, p, 6);
		}
		break;

	case HCI_EVT_IO_CAP_REQ:
		/* STRICT SAFETY: block SSP re-pairing so existing HOS Link Keys stay untouched! */
		if (plen >= 6u)
		{
			hci->repair_blocked_count++;
			bt_hci_send_cmd(hci, HCI_OP_IO_CAP_REQ_NEG_REPLY, p, 6);
		}
		break;

	case HCI_EVT_CMD_STATUS:
		if (plen >= 4u)
		{
			uint8_t st = p[0];
			uint16_t op = _le16(p + 2);
			if (st != 0x00u)
				_hci_log_hex_evt(hci, "HCI_CMD_ST_ERR", NULL, op, st);
			if (op == HCI_OP_CREATE_CONN && st != 0x00u)
			{
				hci->paging_in_flight = false;
				hci->next_page_ms = hci->ops->get_ms(hci->ops_ctx) + HCI_PAGE_INTERVAL_MS;
			}
		}
		break;

	case HCI_EVT_CMD_COMPLETE:
		if (plen >= 4u)
		{
			hci->last_cc_op     = _le16(p + 1);
			hci->last_cc_status = p[3];
			hci->last_cc_seq++;
			if (hci->ready && p[3] != 0x00u)
				_hci_log_hex_evt(hci, "HCI_CMD_CC_ERR", NULL, hci->last_cc_op, p[3]);

			/* Chain Read_Remote_Supported_Features cleanly after Write_Link_Supervision_Timeout */
			if (hci->ready && hci->last_cc_op == HCI_OP_WRITE_LINK_SUP_TIMEOUT)
			{
				for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
				{
					bt_acl_conn_t *c = &hci->conns[i];
					if (c->in_use && c->feat_stage == 1u)
					{
						uint8_t fp[2] = {
							(uint8_t)(c->handle & 0xFFu),
							(uint8_t)((c->handle >> 8) & 0xFFu)
						};
						c->feat_stage = 2u;
						bt_hci_send_cmd(hci, HCI_OP_READ_REMOTE_FEATURES, fp, 2);
						break;
					}
				}
			}
		}
		break;

	case HCI_EVT_READ_REM_FEATURES_CMP:
		if (plen >= 3u)
		{
			uint16_t handle = _le16(p + 1) & 0x0FFFu;
			bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, NULL);
			if (c && c->feat_stage == 2u)
			{
				_hci_log_hex_evt(hci, "HCI_REM_FEAT", c->addr, handle, p[0]);
				uint8_t vp[2] = {
					(uint8_t)(handle & 0xFFu),
					(uint8_t)((handle >> 8) & 0xFFu)
				};
				c->feat_stage = 3u;
				bt_hci_send_cmd(hci, HCI_OP_READ_REMOTE_VERSION, vp, 2);
			}
		}
		break;

	case HCI_EVT_READ_REM_VERSION_CMP:
		if (plen >= 8u)
		{
			uint16_t handle = _le16(p + 1) & 0x0FFFu;
			uint8_t  lmp_ver = p[3];
			uint16_t mfg_id  = _le16(p + 4);
			bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, NULL);
			if (c)
			{
				c->feat_stage = 4u;
				_hci_log_hex_evt(hci, "HCI_REM_VER", c->addr, mfg_id, lmp_ver);
			}
		}
		break;

	case HCI_EVT_NUM_COMPLETED_PKTS:
	case HCI_EVT_MAX_SLOTS_CHANGE:
	case HCI_EVT_MODE_CHANGE:
	case HCI_EVT_ENC_KEY_REFRESH_CMP:
	case HCI_EVT_LINK_KEY_NOTIFY:
		break;

	default:
		if (hci->ready)
			_hci_log_hex_evt(hci, "HCI_EVT_MISC", NULL, (uint16_t)evt_code, plen);
		break;
	}
}

static void _dispatch_acl_packet(bt_hci_t *hci, const uint8_t hdr[4], const uint8_t *pay, uint16_t plen)
{
	hci->acl_rx_count++;

	uint16_t hword  = _le16(hdr);
	uint16_t handle = hword & 0x0FFFu;
	uint8_t  pb     = (uint8_t)((hword >> 12) & 0x03u);

	int idx = -1;
	bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, &idx);
	if (!c)
		return;

	/* PB = 0x02 (First Automatically Flushable) or 0x00 (First Non-Flushable) */
	if (pb == 0x02u || pb == 0x00u)
	{
		if (plen < 4u)
			return;
		uint16_t l2cap_payload_len = _le16(pay);
		uint16_t total_pdu_len     = (uint16_t)(l2cap_payload_len + 4u);
		if (total_pdu_len > BT_HCI_ACL_REASM_MAX)
		{
			c->reasm_expected = 0;
			c->reasm_have     = 0;
			return;
		}
		if (plen > total_pdu_len)
			plen = total_pdu_len;

		memcpy(c->reasm_buf, pay, plen);
		c->reasm_expected = total_pdu_len;
		c->reasm_have     = plen;
	}
	else if (pb == 0x01u) /* Continuing fragment */
	{
		if (c->reasm_expected == 0 || c->reasm_have >= c->reasm_expected)
			return;
		uint16_t rem = c->reasm_expected - c->reasm_have;
		if (plen > rem)
			plen = rem;
		memcpy(c->reasm_buf + c->reasm_have, pay, plen);
		c->reasm_have += plen;
	}
	else
	{
		return;
	}

	if (c->reasm_expected > 0 && c->reasm_have >= c->reasm_expected)
	{
		uint16_t ready_len = c->reasm_expected;
		c->reasm_expected = 0;
		c->reasm_have     = 0;
		if (hci->cb.on_acl_data)
			hci->cb.on_acl_data(hci->cb_user, idx, handle, c->reasm_buf, ready_len);
	}
}

static void _feed_rx_byte(bt_hci_t *hci, uint8_t b)
{
	switch (hci->rx_state)
	{
	case RX_ST_TYPE:
		if (b == H4_EVT)
		{
			hci->rx_type     = H4_EVT;
			hci->rx_hdr_pos  = 0;
			hci->rx_hdr_need = 2u;
			hci->rx_state    = RX_ST_HDR;
		}
		else if (b == H4_ACL)
		{
			hci->rx_type     = H4_ACL;
			hci->rx_hdr_pos  = 0;
			hci->rx_hdr_need = 4u;
			hci->rx_state    = RX_ST_HDR;
		}
		break;

	case RX_ST_HDR:
		hci->rx_hdr[hci->rx_hdr_pos++] = b;
		if (hci->rx_hdr_pos >= hci->rx_hdr_need)
		{
			if (hci->rx_type == H4_EVT)
				hci->rx_pay_need = hci->rx_hdr[1];
			else
				hci->rx_pay_need = _le16(hci->rx_hdr + 2);

			if (hci->rx_pay_need > sizeof(hci->rx_pay))
			{
				/* Oversized corrupt frame: resync */
				hci->rx_state = RX_ST_TYPE;
				break;
			}
			hci->rx_pay_pos = 0;
			if (hci->rx_pay_need == 0)
			{
				if (hci->rx_type == H4_EVT)
					_dispatch_hci_event(hci, hci->rx_hdr[0], hci->rx_pay, 0);
				hci->rx_state = RX_ST_TYPE;
			}
			else
			{
				hci->rx_state = RX_ST_PAYLOAD;
			}
		}
		break;

	case RX_ST_PAYLOAD:
		hci->rx_pay[hci->rx_pay_pos++] = b;
		if (hci->rx_pay_pos >= hci->rx_pay_need)
		{
			if (hci->rx_type == H4_EVT)
				_dispatch_hci_event(hci, hci->rx_hdr[0], hci->rx_pay, (uint8_t)hci->rx_pay_need);
			else if (hci->rx_type == H4_ACL)
				_dispatch_acl_packet(hci, hci->rx_hdr, hci->rx_pay, hci->rx_pay_need);
			hci->rx_state = RX_ST_TYPE;
		}
		break;

	default:
		hci->rx_state = RX_ST_TYPE;
		break;
	}
}

bool bt_hci_connect_device(bt_hci_t *hci, const uint8_t canon_addr[6])
{
	if (!hci || !hci->ready || hci->paging_in_flight || !canon_addr)
		return false;
	if (_find_conn_by_addr(hci, canon_addr, NULL) != NULL)
		return false;

	uint8_t p[13];
	bt_addr_to_hci(canon_addr, p); /* BD_ADDR (6B LE) */
	p[6]  = 0x18u; p[7] = 0xCCu;   /* Packet_Type: DM1|DH1|DM3|DH3|DM5|DH5 */
	p[8]  = 0x02u;                 /* Page_Scan_Repetition_Mode = R2 */
	p[9]  = 0x00u;                 /* Reserved */
	p[10] = 0x00u; p[11] = 0x00u;  /* Clock_Offset */
	p[12] = 0x01u;                 /* Allow_Role_Switch = 1 */

	if (!bt_hci_send_cmd(hci, HCI_OP_CREATE_CONN, p, 13))
		return false;

	hci->paging_in_flight = true;
	memcpy(hci->paging_addr, canon_addr, 6);
	hci->paging_start_ms = hci->ops->get_ms(hci->ops_ctx);
	return true;
}

static void _poll_active_paging(bt_hci_t *hci)
{
	if (!hci->active_paging_enabled || !hci->db || hci->db->count == 0)
		return;

	uint32_t now = hci->ops->get_ms(hci->ops_ctx);

	if (hci->paging_in_flight)
	{
		if ((now - hci->paging_start_ms) >= HCI_PAGE_TIMEOUT_MS)
		{
			uint8_t cancel_p[6];
			bt_addr_to_hci(hci->paging_addr, cancel_p);
			bt_hci_send_cmd(hci, HCI_OP_CREATE_CONN_CANCEL, cancel_p, 6);
			hci->paging_in_flight = false;
			hci->next_page_ms     = now + HCI_PAGE_INTERVAL_MS;
		}
		return;
	}

	/* Don't actively page if we already have a Pro Controller or both Joy-Cons connected */
	if (bt_hci_connected_count(hci) >= 2u)
		return;
	if ((int32_t)(now - hci->next_page_ms) < 0)
		return;

	/* Pick next unconnected paired Nintendo Switch controller */
	for (uint32_t tried = 0; tried < hci->db->count; tried++)
	{
		uint32_t idx = (hci->page_cursor + tried) % hci->db->count;
		const bt_paired_device_t *dev = &hci->db->devices[idx];
		if (!dev->valid || dev->ctrl_type == BT_CTRL_UNKNOWN)
			continue;
		if (_find_conn_by_addr(hci, dev->addr, NULL) != NULL)
			continue;

		hci->page_cursor = (idx + 1u) % hci->db->count;
		bt_hci_connect_device(hci, dev->addr);
		return;
	}

	hci->next_page_ms = now + HCI_PAGE_INTERVAL_MS;
}

static bool _hci_start_send_step_cmd(bt_hci_t *hci, uint8_t step, uint16_t *out_op)
{
	switch (step)
	{
	case 0u:
	{
		/* 1. Event Mask: enable all standard BR/EDR + Security + SSP events */
		static const uint8_t evt_mask[8] = { 0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D };
		*out_op = HCI_OP_SET_EVENT_MASK;
		return bt_hci_send_cmd(hci, HCI_OP_SET_EVENT_MASK, evt_mask, 8);
	}
	case 1u:
	{
		/* 2. Local Name: "Nintendo Switch" (expected by Nintendo controllers on reconnect) */
		uint8_t local_name[248];
		memset(local_name, 0, sizeof(local_name));
		memcpy(local_name, "Nintendo Switch", 15);
		*out_op = HCI_OP_WRITE_LOCAL_NAME;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_LOCAL_NAME, local_name, 248);
	}
	case 2u:
	{
		/* 3. Class of Device: Switch Host (0x6C0100 little-endian: 00 01 6C) */
		static const uint8_t cod[3] = { 0x00u, 0x01u, 0x6Cu };
		*out_op = HCI_OP_WRITE_CLASS_OF_DEV;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_CLASS_OF_DEV, cod, 3);
	}
	case 3u:
	{
		/* 4a. SSP enabled (for Link Key compatibility) */
		uint8_t ssp_en = 0x01u;
		*out_op = HCI_OP_WRITE_SSP_MODE;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_SSP_MODE, &ssp_en, 1);
	}
	case 4u:
	{
		/* 4b. Auth triggered per-link */
		uint8_t auth_en = 0x00u;
		*out_op = HCI_OP_WRITE_AUTH_ENABLE;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_AUTH_ENABLE, &auth_en, 1);
	}
	case 5u:
	{
		/* 4c. Default Link Policy = 0x0001 (Enable Role Switch ONLY; Sniff Mode DISABLED).
		 * CRITICAL: HCI_Reset resets this to 0x0000 (Role Switch DISABLED). Disabling Sniff
		 * keeps active ACL latency low (~10ms instead of 173ms sniff stalls on 3rd-party pads).
		 */
		static const uint8_t link_policy[2] = { 0x01u, 0x00u };
		*out_op = HCI_OP_WRITE_DEF_LINK_POLICY;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_DEF_LINK_POLICY, link_policy, 2);
	}
	case 6u:
	{
		/* 5a. Fast Interlaced Page Scan (interval=0x0080 / 80ms, window=0x0024 / 22.5ms) */
		static const uint8_t scan_act[4] = { 0x80u, 0x00u, 0x24u, 0x00u };
		*out_op = HCI_OP_WRITE_PAGE_SCAN_ACT;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_PAGE_SCAN_ACT, scan_act, 4);
	}
	case 7u:
	{
		/* 5b. Interlaced Page Scan Type */
		uint8_t scan_type = 0x01u;
		*out_op = HCI_OP_WRITE_PAGE_SCAN_TYPE;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_PAGE_SCAN_TYPE, &scan_type, 1);
	}
	case 8u:
	{
		/* 6. Scan Enable = 0x02 (PAGE SCAN ONLY - NOT discoverable, only accepts paired devices!) */
		uint8_t scan_en = 0x02u;
		*out_op = HCI_OP_WRITE_SCAN_ENABLE;
		return bt_hci_send_cmd(hci, HCI_OP_WRITE_SCAN_ENABLE, &scan_en, 1);
	}
	default:
		return false;
	}
}

bool bt_hci_start_begin(bt_hci_t *hci, const bt_transport_ops_t *ops, void *ops_ctx,
                        bt_db_t *db, const bt_hci_callbacks_t *cb, void *cb_user,
                        bool enable_active_paging)
{
	if (!hci || !ops || !db)
		return false;

	memset(hci, 0, sizeof(*hci));
	hci->ops                   = ops;
	hci->ops_ctx               = ops_ctx;
	hci->db                    = db;
	hci->cb_user               = cb_user;
	hci->active_paging_enabled = enable_active_paging;
	if (cb)
		hci->cb = *cb;

	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
		hci->conns[i].handle = BT_HCI_HANDLE_INVALID;

	hci->start_step      = 0u;
	hci->start_in_flight = false;
	hci->start_ok_mask   = 0u;
	hci->start_scan_st   = 0xFFu;
	return true;
}

bt_hci_start_res_t bt_hci_start_step(bt_hci_t *hci)
{
	if (!hci || !hci->ops)
		return BT_HCI_START_FAIL;
	if (hci->ready)
		return BT_HCI_START_OK;

	static const uint8_t s_step_bit[9] = { 0u, 1u, 2u, 3u, 4u, 8u, 5u, 6u, 7u };

	/* Send one HCI setup command at a time (respecting BCM4356 Num_HCI_Command_Packets == 1) */
	for (int hops = 0; hops < 9; hops++)
	{
		if (hci->start_step >= 9u)
		{
			bool scan_ok = ((hci->start_ok_mask & (1u << 7)) != 0u);
			_hci_log_hex_evt(hci, "HCI_START_DONE", NULL, hci->start_ok_mask, hci->start_scan_st);
			hci->ready        = true;
			hci->next_page_ms = hci->ops->get_ms(hci->ops_ctx) + 600u;
			return scan_ok ? BT_HCI_START_OK : BT_HCI_START_FAIL;
		}

		if (!hci->start_in_flight)
		{
			uint16_t op = 0;
			hci->start_seq_before = hci->last_cc_seq;
			hci->start_cmd_ts_ms  = hci->ops->get_ms(hci->ops_ctx);
			if (!_hci_start_send_step_cmd(hci, hci->start_step, &op))
			{
				if (hci->start_step == 8u)
					hci->start_scan_st = 0xFFu;
				hci->start_step++;
				continue;
			}
			hci->start_cmd_op    = op;
			hci->start_in_flight = true;
		}

		/* Non-blocking RX drain for Command_Complete */
		uint8_t chunk[128];
		bool matched = false;
		for (int rounds = 0; rounds < 8; rounds++)
		{
			size_t n = hci->ops->recv(hci->ops_ctx, chunk, sizeof(chunk));
			if (n == 0)
				break;
			for (size_t i = 0; i < n; i++)
			{
				_feed_rx_byte(hci, chunk[i]);
				if (hci->last_cc_seq != hci->start_seq_before &&
				    hci->last_cc_op == hci->start_cmd_op)
				{
					matched = true;
				}
			}
			if (matched)
				break;
		}

		if (matched)
		{
			if (hci->start_step == 8u)
				hci->start_scan_st = hci->last_cc_status;
			if (hci->last_cc_status == 0x00u)
				hci->start_ok_mask |= (uint16_t)(1u << s_step_bit[hci->start_step]);
			hci->start_in_flight = false;
			hci->start_step++;
			continue;
		}

		uint32_t now = hci->ops->get_ms(hci->ops_ctx);
		if ((int32_t)(now - hci->start_cmd_ts_ms) >= 250)
		{
			if (hci->start_step == 8u)
				hci->start_scan_st = 0xFFu;
			hci->start_in_flight = false;
			hci->start_step++;
			continue;
		}

		return BT_HCI_START_BUSY;
	}

	if (hci->start_step >= 9u)
	{
		bool scan_ok = ((hci->start_ok_mask & (1u << 7)) != 0u);
		_hci_log_hex_evt(hci, "HCI_START_DONE", NULL, hci->start_ok_mask, hci->start_scan_st);
		hci->ready        = true;
		hci->next_page_ms = hci->ops->get_ms(hci->ops_ctx) + 600u;
		return scan_ok ? BT_HCI_START_OK : BT_HCI_START_FAIL;
	}

	return BT_HCI_START_BUSY;
}

bool bt_hci_start(bt_hci_t *hci, const bt_transport_ops_t *ops, void *ops_ctx,
                  bt_db_t *db, const bt_hci_callbacks_t *cb, void *cb_user,
                  bool enable_active_paging)
{
	if (!bt_hci_start_begin(hci, ops, ops_ctx, db, cb, cb_user, enable_active_paging))
		return false;

	bt_hci_start_res_t res;
	while ((res = bt_hci_start_step(hci)) == BT_HCI_START_BUSY)
	{
		if (ops->sleep_ms)
			ops->sleep_ms(ops_ctx, 1);
	}
	return (res == BT_HCI_START_OK);
}

void bt_hci_poll(bt_hci_t *hci)
{
	if (!hci || !hci->ready)
		return;

	uint8_t chunk[256];
	uint32_t rounds = 0;
	bool got_bytes = false;
	while (rounds < 16u)
	{
		size_t n = hci->ops->recv(hci->ops_ctx, chunk, sizeof(chunk));
		if (n == 0)
			break;
		got_bytes = true;
		for (size_t i = 0; i < n; i++)
			_feed_rx_byte(hci, chunk[i]);
		rounds++;
	}

	/* Read clock AFTER RX dispatch (callbacks/logging advance clock and update state_ts_ms!) */
	uint32_t now = hci->ops->get_ms(hci->ops_ctx);

	if (got_bytes)
	{
		hci->rx_last_byte_ms = now;
	}
	else if (hci->rx_state != RX_ST_TYPE && (int32_t)(now - hci->rx_last_byte_ms) >= 250)
	{
		/* Guard against an incomplete H4 frame ever permanently wedging the parser */
		_hci_log_hex_evt(hci, "HCI_RX_RESYNC", NULL, hci->rx_pay_need, hci->rx_state);
		hci->rx_state = RX_ST_TYPE;
	}

	/* Handshake watchdog: prevent a stalled auth/encryption link from holding the radio */
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		bt_acl_conn_t *c = &hci->conns[i];
		if (c->in_use &&
		    (c->state == BT_ACL_CONNECTED || c->state == BT_ACL_AUTHENTICATED) &&
		    (int32_t)(now - c->state_ts_ms) >= (int32_t)HCI_HANDSHAKE_TMO_MS)
		{
			_hci_log_hex_evt(hci, "HCI_LINK_TMO", c->addr, c->handle, (uint8_t)c->state);
			bt_hci_disconnect(hci, c->handle, 0x13u);
		}
	}

	_poll_active_paging(hci);
}

void bt_hci_disconnect(bt_hci_t *hci, uint16_t handle, uint8_t reason)
{
	if (!hci || handle == BT_HCI_HANDLE_INVALID)
		return;

	uint8_t p[3];
	p[0] = (uint8_t)(handle & 0xFFu);
	p[1] = (uint8_t)((handle >> 8) & 0xFFu);
	p[2] = reason;
	bt_hci_send_cmd(hci, HCI_OP_DISCONNECT, p, 3);

	bt_acl_conn_t *c = bt_hci_find_conn(hci, handle, NULL);
	if (c)
		c->state = BT_ACL_DISCONNECTING;
}

void bt_hci_disconnect_all(bt_hci_t *hci, uint32_t wait_ms)
{
	if (!hci || !hci->ready)
		return;

	/* Disable Page Scan first so no new controller connects during teardown */
	uint8_t scan_off = 0x00u;
	bt_hci_send_cmd(hci, HCI_OP_WRITE_SCAN_ENABLE, &scan_off, 1);

	if (hci->paging_in_flight)
	{
		uint8_t cancel_p[6];
		bt_addr_to_hci(hci->paging_addr, cancel_p);
		bt_hci_send_cmd(hci, HCI_OP_CREATE_CONN_CANCEL, cancel_p, 6);
		hci->paging_in_flight = false;
	}

	bool any = false;
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hci->conns[i].in_use && hci->conns[i].handle != BT_HCI_HANDLE_INVALID)
		{
			bt_hci_disconnect(hci, hci->conns[i].handle, 0x13u);
			any = true;
		}
	}

	if (any && wait_ms > 0)
	{
		uint32_t t0 = hci->ops->get_ms(hci->ops_ctx);
		while ((hci->ops->get_ms(hci->ops_ctx) - t0) < wait_ms)
		{
			bt_hci_poll(hci);
			if (bt_hci_connected_count(hci) == 0)
				break;
			hci->ops->sleep_ms(hci->ops_ctx, 5);
		}
	}

	/* Ensure all connection slots are cleared */
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hci->conns[i].in_use)
		{
			if (hci->cb.on_acl_disconnected)
				hci->cb.on_acl_disconnected(hci->cb_user, (int)i, hci->conns[i].handle, 0x13u);
			memset(&hci->conns[i], 0, sizeof(hci->conns[i]));
			hci->conns[i].handle = BT_HCI_HANDLE_INVALID;
		}
	}

	hci->ready = false;
}

uint32_t bt_hci_connected_count(const bt_hci_t *hci)
{
	if (!hci)
		return 0;
	uint32_t cnt = 0;
	for (uint32_t i = 0; i < BT_HCI_MAX_CONNS; i++)
	{
		if (hci->conns[i].in_use)
			cnt++;
	}
	return cnt;
}
