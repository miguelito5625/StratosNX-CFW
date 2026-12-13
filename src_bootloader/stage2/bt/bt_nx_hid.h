/*
 * StratosNX-CFW Stage 2 - Nintendo Switch Bluetooth HID Controller Protocol
 *
 * Supports:
 *  - Joy-Con (L) standalone
 *  - Joy-Con (R) standalone
 *  - Joy-Con (L) + Joy-Con (R) automatically combined as a single controller
 *  - Nintendo Switch Pro Controller (and Switch NSO/Charging Grip controllers)
 *
 * Implements HIDP framing (0xA1 input / 0xA2 output) over L2CAP PSM 0x0013,
 * Nintendo subcommands (0x03 Set Input Report Mode -> 0x30 Full Mode,
 * 0x30 Set Player Lights, 0x06 Set HCI State Sleep on teardown),
 * Report 0x30 / 0x21 / 0x3F parsing, and auto-centered 12-bit stick deadzone.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_NX_HID_H_
#define _STRATOS_BT_NX_HID_H_

#include "bt_types.h"

#include "bt_l2cap.h"

/* Unified logical navigation bitmask produced by Bluetooth controllers */
#define BT_NAV_UP       (1u << 0)
#define BT_NAV_DOWN     (1u << 1)
#define BT_NAV_LEFT     (1u << 2)
#define BT_NAV_RIGHT    (1u << 3)
#define BT_NAV_CONFIRM  (1u << 4)
#define BT_NAV_BACK     (1u << 5)
#define BT_NAV_HOME     (1u << 6)
#define BT_NAV_PLUS     (1u << 7)
#define BT_NAV_MINUS    (1u << 8)

/* Raw Switch standard button bitmasks (24 bits: byte0=right, byte1=shared, byte2=left) */
#define NX_BTN_Y        (1u << 0)
#define NX_BTN_X        (1u << 1)
#define NX_BTN_B        (1u << 2)
#define NX_BTN_A        (1u << 3)
#define NX_BTN_SR_R     (1u << 4)
#define NX_BTN_SL_R     (1u << 5)
#define NX_BTN_R        (1u << 6)
#define NX_BTN_ZR       (1u << 7)

#define NX_BTN_MINUS    (1u << 8)
#define NX_BTN_PLUS     (1u << 9)
#define NX_BTN_R3       (1u << 10)
#define NX_BTN_L3       (1u << 11)
#define NX_BTN_HOME     (1u << 12)
#define NX_BTN_CAPTURE  (1u << 13)

#define NX_BTN_DOWN     (1u << 16)
#define NX_BTN_UP       (1u << 17)
#define NX_BTN_RIGHT    (1u << 18)
#define NX_BTN_LEFT     (1u << 19)
#define NX_BTN_SR_L     (1u << 20)
#define NX_BTN_SL_L     (1u << 21)
#define NX_BTN_L        (1u << 22)
#define NX_BTN_ZL       (1u << 23)

typedef enum _bt_nx_init_stage_t
{
	NX_HID_INIT_NONE = 0,
	NX_HID_INIT_SET_MODE,
	NX_HID_INIT_SET_LEDS,
	NX_HID_INIT_READY,
} bt_nx_init_stage_t;

typedef struct _bt_nx_ctrl_slot_t
{
	bool               connected;
	uint8_t            addr[6];
	bt_ctrl_type_t     ctrl_type;
	bt_nx_init_stage_t init_stage;
	uint8_t            pkt_counter;
	uint32_t           last_cmd_ms;
	uint32_t           last_rx_ms;
	uint8_t            init_retries;
	uint8_t            battery_level; /* 0..4 (empty..full) */

	/* Decoded live state */
	uint32_t           raw_buttons;
	uint16_t           lstick_x;
	uint16_t           lstick_y;
	uint16_t           rstick_x;
	uint16_t           rstick_y;
	uint16_t           lcenter_x;
	uint16_t           lcenter_y;
	uint16_t           rcenter_x;
	uint16_t           rcenter_y;
	bool               lcenter_valid;
	bool               rcenter_valid;
	uint8_t            stick_dir_latched; /* Hysteresis bitmask (UP/DOWN/LEFT/RIGHT) */
	uint32_t           report_count;
} bt_nx_ctrl_slot_t;

typedef struct _bt_nx_hid_t
{
	bt_l2cap_t       *l2cap;
	bt_nx_ctrl_slot_t slots[BT_HCI_MAX_CONNS];
} bt_nx_hid_t;

/* Initialize Nintendo Switch HID host and retrieve L2CAP callbacks. */
void bt_nx_hid_init(bt_nx_hid_t *hid, bt_l2cap_t *l2cap);
void bt_nx_hid_get_l2cap_callbacks(bt_l2cap_hid_cb_t *out_cb);

/* Periodic non-blocking tick (drives 0x03 Full Mode & 0x30 Player LED handshake). */
void bt_nx_hid_poll(bt_nx_hid_t *hid);

/* Send clean HCI_STATE_SLEEP (subcmd 0x06 0x00) to all active controllers prior to teardown. */
void bt_nx_hid_sleep_all(bt_nx_hid_t *hid);

/* Aggregate all active controllers (including Dual Joy-Con L+R merge) into BT_NAV_* bitmask. */
uint32_t bt_nx_hid_get_nav_mask(const bt_nx_hid_t *hid);

/* Query connection status summary (for HUD indicator). */
uint32_t bt_nx_hid_connected_count(const bt_nx_hid_t *hid);
bool     bt_nx_hid_is_dual_joycon(const bt_nx_hid_t *hid);
void     bt_nx_hid_format_status(const bt_nx_hid_t *hid, char *out, size_t out_sz);

#endif /* _STRATOS_BT_NX_HID_H_ */
