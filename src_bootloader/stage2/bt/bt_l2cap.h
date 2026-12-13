/*
 * StratosNX-CFW Stage 2 - Bluetooth Classic L2CAP Signaling & HID Channel Multiplexer
 *
 * Manages L2CAP Signaling (CID 0x0001) and HID Control (PSM 0x0011) + HID Interrupt
 * (PSM 0x0013) channels for up to BT_HCI_MAX_CONNS simultaneous controllers.
 * Supports both controller-initiated (wake on button press) and host-initiated
 * (active page) L2CAP channel establishment.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_L2CAP_H_
#define _STRATOS_BT_L2CAP_H_

#include "bt_types.h"

#include "bt_hci.h"

#define L2CAP_CID_SIGNALING    0x0001u
#define L2CAP_PSM_SDP          0x0001u
#define L2CAP_PSM_HID_CTRL     0x0011u
#define L2CAP_PSM_HID_INTR     0x0013u

typedef enum _bt_l2cap_ch_state_t
{
	L2CAP_CH_CLOSED = 0,
	L2CAP_CH_WAIT_CONN_RSP,
	L2CAP_CH_CONFIG,
	L2CAP_CH_OPEN,
} bt_l2cap_ch_state_t;

typedef struct _bt_l2cap_chan_t
{
	bt_l2cap_ch_state_t state;
	uint16_t            psm;
	uint16_t            local_cid;
	uint16_t            remote_cid;
	bool                local_cfg_done;
	bool                remote_cfg_done;
	bool                conn_pending;
	uint8_t             pending_conn_id;
	bool                cfg_retried;
	uint8_t             cfg_retry_cnt;
	uint32_t            cfg_sent_ms;
	uint8_t             conn_retry_cnt;
	uint32_t            conn_sent_ms;
} bt_l2cap_chan_t;

typedef struct _bt_l2cap_link_t
{
	bool             active;
	bool             encrypted;
	bool             host_initiated;
	bool             hid_ready_notified;
	bool             host_kick_sent;
	bool             intr_kick_sent;
	bool             info_req_sent;
	uint16_t         acl_handle;
	uint8_t          addr[6];
	bt_ctrl_type_t   ctrl_type;
	uint32_t         encrypted_ts_ms;
	uint32_t         sdp_closed_ts_ms;
	uint8_t          next_sig_id;
	bt_l2cap_chan_t  sdp_ch;  /* PSM 0x0001 (minimal PnP/SDP responder for 3rd-party controllers) */
	bt_l2cap_chan_t  ctrl_ch; /* PSM 0x0011 */
	bt_l2cap_chan_t  intr_ch; /* PSM 0x0013 */
} bt_l2cap_link_t;

typedef struct _bt_l2cap_hid_cb_t
{
	void (*on_hid_connected)(void *user, int conn_idx, const uint8_t addr[6], bt_ctrl_type_t ctrl_type);
	void (*on_hid_disconnected)(void *user, int conn_idx);
	void (*on_hid_data)(void *user, int conn_idx, bool is_interrupt, const uint8_t *data, uint16_t len);
} bt_l2cap_hid_cb_t;

typedef struct _bt_l2cap_t
{
	bt_hci_t         *hci;
	bt_l2cap_hid_cb_t hid_cb;
	void             *hid_user;
	bt_l2cap_link_t   links[BT_HCI_MAX_CONNS];
} bt_l2cap_t;

/* Bind L2CAP onto HCI callbacks (call before bt_hci_start, passing bt_l2cap_get_hci_callbacks). */
void bt_l2cap_init(bt_l2cap_t *l2, bt_hci_t *hci, const bt_l2cap_hid_cb_t *hid_cb, void *hid_user);
void bt_l2cap_get_hci_callbacks(bt_hci_callbacks_t *out_cb);

/* Periodic tick (handles host-initiated fallback if waking controller waits for host L2CAP). */
void bt_l2cap_poll(bt_l2cap_t *l2);

/* Send HID payload over HID Interrupt (PSM 0x0013) or HID Control (PSM 0x0011). */
bool bt_l2cap_send_hid(bt_l2cap_t *l2, int conn_idx, bool is_interrupt,
                       const uint8_t *payload, uint16_t len);

#endif /* _STRATOS_BT_L2CAP_H_ */
