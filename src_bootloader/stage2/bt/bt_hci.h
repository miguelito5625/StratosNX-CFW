/*
 * StratosNX-CFW Stage 2 - Clean-Room Bluetooth Classic (BR/EDR) HCI Host Stack
 *
 * Implements Bluetooth Core Spec H4 UART transport, event/ACL parser & reassembler,
 * Page Scan + non-blocking active reconnection for paired Switch controllers,
 * strict no-repair Link Key authentication, mandatory link encryption, and
 * clean disconnect/supervision timeout recovery.
 *
 * License: GNU GPLv2 (compatible with Hekate BDK; zero proprietary dependencies)
 */
#ifndef _STRATOS_BT_HCI_H_
#define _STRATOS_BT_HCI_H_

#include "bt_types.h"

#include "bt_db.h"
#include "bt_transport.h"

#define BT_HCI_MAX_CONNS         4u
#define BT_HCI_ACL_REASM_MAX     1024u
#define BT_HCI_HANDLE_INVALID    0xFFFFu

/* Standard HCI Opcodes */
#define HCI_OP_CREATE_CONN             0x0405u
#define HCI_OP_DISCONNECT              0x0406u
#define HCI_OP_CREATE_CONN_CANCEL      0x0408u
#define HCI_OP_ACCEPT_CONN_REQ         0x0409u
#define HCI_OP_REJECT_CONN_REQ         0x040Au
#define HCI_OP_LINK_KEY_REQ_REPLY      0x040Bu
#define HCI_OP_LINK_KEY_REQ_NEG_REPLY  0x040Cu
#define HCI_OP_PIN_CODE_REQ_NEG_REPLY  0x040Eu
#define HCI_OP_AUTH_REQUESTED          0x0411u
#define HCI_OP_SET_CONN_ENCRYPTION     0x0413u
#define HCI_OP_READ_REMOTE_FEATURES    0x041Bu
#define HCI_OP_READ_REMOTE_VERSION     0x041Du
#define HCI_OP_IO_CAP_REQ_NEG_REPLY    0x0434u

#define HCI_OP_SWITCH_ROLE             0x080Bu
#define HCI_OP_WRITE_DEF_LINK_POLICY   0x080Fu

#define HCI_OP_SET_EVENT_MASK          0x0C01u
#define HCI_OP_WRITE_LOCAL_NAME        0x0C13u
#define HCI_OP_WRITE_SCAN_ENABLE       0x0C1Au
#define HCI_OP_WRITE_PAGE_SCAN_ACT     0x0C1Cu
#define HCI_OP_WRITE_AUTH_ENABLE       0x0C20u
#define HCI_OP_WRITE_CLASS_OF_DEV      0x0C24u
#define HCI_OP_WRITE_LINK_SUP_TIMEOUT  0x0C37u
#define HCI_OP_WRITE_PAGE_SCAN_TYPE    0x0C47u
#define HCI_OP_WRITE_SSP_MODE          0x0C56u

/* Standard HCI Event Codes */
#define HCI_EVT_CONN_COMPLETE          0x03u
#define HCI_EVT_CONN_REQUEST           0x04u
#define HCI_EVT_DISCONN_COMPLETE       0x05u
#define HCI_EVT_AUTH_COMPLETE          0x06u
#define HCI_EVT_ENCRYPTION_CHANGE      0x08u
#define HCI_EVT_READ_REM_FEATURES_CMP  0x0Bu
#define HCI_EVT_READ_REM_VERSION_CMP   0x0Cu
#define HCI_EVT_CMD_COMPLETE           0x0Eu
#define HCI_EVT_CMD_STATUS             0x0Fu
#define HCI_EVT_HW_ERROR               0x10u
#define HCI_EVT_ROLE_CHANGE            0x12u
#define HCI_EVT_NUM_COMPLETED_PKTS     0x13u
#define HCI_EVT_MODE_CHANGE            0x14u
#define HCI_EVT_PIN_CODE_REQ           0x16u
#define HCI_EVT_LINK_KEY_REQ           0x17u
#define HCI_EVT_LINK_KEY_NOTIFY        0x18u
#define HCI_EVT_MAX_SLOTS_CHANGE       0x1Bu
#define HCI_EVT_ENC_KEY_REFRESH_CMP    0x30u
#define HCI_EVT_IO_CAP_REQ             0x31u

typedef enum _bt_acl_state_t
{
	BT_ACL_FREE = 0,
	BT_ACL_CONNECTED,       /* ACL up, awaiting authentication */
	BT_ACL_AUTHENTICATED,   /* Auth succeeded, awaiting encryption */
	BT_ACL_ENCRYPTED,       /* Auth + Encryption active -> L2CAP ready */
	BT_ACL_DISCONNECTING,
} bt_acl_state_t;

typedef struct _bt_acl_conn_t
{
	bool                in_use;
	bool                host_initiated;
	bool                is_master;
	bool                role_switch_tried;
	uint8_t             feat_stage;      /* 0=idle, 1=wait_sup_tmo, 2=wait_feat, 3=wait_ver, 4=done */
	uint16_t            handle;
	uint8_t             addr[6];         /* Canonical MSB-first MAC */
	bt_ctrl_type_t      ctrl_type;
	bt_acl_state_t      state;
	uint32_t            state_ts_ms;
	bt_paired_device_t *paired_dev;      /* Pointer into bt_db->devices */

	/* Per-connection L2CAP ACL reassembly buffer */
	uint8_t             reasm_buf[BT_HCI_ACL_REASM_MAX];
	uint16_t            reasm_expected;
	uint16_t            reasm_have;
} bt_acl_conn_t;

/* Upper-layer (L2CAP) callbacks invoked by HCI */
typedef struct _bt_hci_callbacks_t
{
	void (*on_acl_connected)(void *user, int conn_idx, uint16_t handle,
	                         const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
	                         bool host_initiated);
	void (*on_acl_encrypted)(void *user, int conn_idx, uint16_t handle,
	                         const uint8_t addr[6], bt_ctrl_type_t ctrl_type,
	                         bool host_initiated);
	void (*on_acl_disconnected)(void *user, int conn_idx, uint16_t handle, uint8_t reason);
	void (*on_acl_data)(void *user, int conn_idx, uint16_t handle,
	                    const uint8_t *l2cap_pdu, uint16_t l2cap_len);
} bt_hci_callbacks_t;

typedef struct _bt_hci_t
{
	const bt_transport_ops_t *ops;
	void                     *ops_ctx;
	bt_db_t                  *db;
	bt_hci_callbacks_t        cb;
	void                     *cb_user;

	bool                      ready;
	bool                      active_paging_enabled;
	bool                      paging_in_flight;
	uint8_t                   paging_addr[6];
	uint32_t                  paging_start_ms;
	uint32_t                  next_page_ms;
	uint32_t                  page_cursor;

	/* H4 non-blocking RX parser state */
	uint8_t                   rx_state;
	uint8_t                   rx_type;
	uint8_t                   rx_hdr[4];
	uint16_t                  rx_hdr_pos;
	uint16_t                  rx_hdr_need;
	uint16_t                  rx_pay_pos;
	uint16_t                  rx_pay_need;
	uint32_t                  rx_last_byte_ms;
	uint8_t                   rx_pay[1032];

	/* Active ACL connection slots */
	bt_acl_conn_t             conns[BT_HCI_MAX_CONNS];

	/* Latest HCI_Role_Change captured prior to HCI_Connection_Complete */
	bool                      last_role_valid;
	bool                      last_role_is_master;
	uint8_t                   last_role_addr[6];

	/* Non-blocking BR/EDR startup sequence state */
	uint8_t                   start_step;
	bool                      start_in_flight;
	uint16_t                  start_cmd_op;
	uint32_t                  start_seq_before;
	uint32_t                  start_cmd_ts_ms;
	uint16_t                  start_ok_mask;
	uint8_t                   start_scan_st;

	/* Diagnostics & sync command tracking */
	uint16_t                  last_cc_op;
	uint8_t                   last_cc_status;
	uint32_t                  last_cc_seq;
	uint32_t                  evt_count;
	uint32_t                  acl_rx_count;
	uint32_t                  acl_tx_count;
	uint32_t                  auth_ok_count;
	uint32_t                  auth_fail_count;
	uint32_t                  repair_blocked_count;
} bt_hci_t;

typedef enum _bt_hci_start_res_t
{
	BT_HCI_START_BUSY = 0, /* Non-blocking BR/EDR HCI setup still in progress */
	BT_HCI_START_OK,       /* Page Scan enabled and HCI stack ready */
	BT_HCI_START_FAIL,     /* Write_Scan_Enable failed */
} bt_hci_start_res_t;

/* Non-blocking BR/EDR host setup (zero msleep; runs cooperatively inside UI loop). */
bool               bt_hci_start_begin(bt_hci_t *hci, const bt_transport_ops_t *ops, void *ops_ctx,
                                      bt_db_t *db, const bt_hci_callbacks_t *cb, void *cb_user,
                                      bool enable_active_paging);
bt_hci_start_res_t bt_hci_start_step(bt_hci_t *hci);

/* Configure BR/EDR host parameters & enable Page Scan (must be called after bt_bcm4356_init). */
bool bt_hci_start(bt_hci_t *hci, const bt_transport_ops_t *ops, void *ops_ctx,
                  bt_db_t *db, const bt_hci_callbacks_t *cb, void *cb_user,
                  bool enable_active_paging);

/* Non-blocking poll: drains RX ring, dispatches HCI events/ACL, runs active-paging timer. */
void bt_hci_poll(bt_hci_t *hci);

/* Send a raw HCI command (H4 0x01). */
bool bt_hci_send_cmd(bt_hci_t *hci, uint16_t opcode, const uint8_t *params, uint8_t plen);

/* Send a complete L2CAP PDU as one or more H4 ACL packets (PB=0x02 / PB=0x01). */
bool bt_hci_send_acl(bt_hci_t *hci, uint16_t handle, const uint8_t *l2cap_pdu, uint16_t len);

/* Initiate non-blocking connection to a specific paired MAC (canonical MSB-first). */
bool bt_hci_connect_device(bt_hci_t *hci, const uint8_t canon_addr[6]);

/* Disconnect one handle or all active handles cleanly (for teardown). */
void bt_hci_disconnect(bt_hci_t *hci, uint16_t handle, uint8_t reason);
void bt_hci_disconnect_all(bt_hci_t *hci, uint32_t wait_ms);

/* Query active connection slot by index or handle. */
bt_acl_conn_t *bt_hci_find_conn(bt_hci_t *hci, uint16_t handle, int *out_idx);
uint32_t       bt_hci_connected_count(const bt_hci_t *hci);

#endif /* _STRATOS_BT_HCI_H_ */
