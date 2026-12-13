/*
 * StratosNX-CFW Stage 2 - Atmosphere External Bluetooth Database & Host Info Parser
 *
 * Parses:
 *  - sdmc:/atmosphere/bluetooth_devices.db (exact Atmosphere set.mitm format:
 *    u64 total_entries + total_entries * 512-byte BluetoothDevicesSettings)
 *  - sdmc:/StratosNX/bt/host_info.bin (console BD_ADDR + HCD metadata from StratosBTPrep)
 *
 * Verified against repoatmosphere/stratosphere/ams_mitm/source/set_mitm/setsys_mitm_service.cpp
 * and repoatmosphere/libraries/libstratosphere/include/stratosphere/settings/settings_types.hpp.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_DB_H_
#define _STRATOS_BT_DB_H_

#include "bt_types.h"

#include "bt_host_info_fmt.h"

#define BT_DB_MAX_DEVICES     32u
#define BT_AMS_RECORD_SIZE    0x200u /* 512 bytes: sizeof(settings::BluetoothDevicesSettings) */

#define BT_VID_NINTENDO       0x057Eu
#define BT_PID_JOYCON_L       0x2006u
#define BT_PID_JOYCON_R       0x2007u
#define BT_PID_PRO_CONTROLLER 0x2009u
#define BT_PID_JOYCON_GRIP    0x200Eu
#define BT_PID_SNES_CTRL      0x2017u
#define BT_PID_N64_CTRL       0x2019u
#define BT_PID_GENESIS_CTRL   0x201Au

typedef enum _bt_ctrl_type_t
{
	BT_CTRL_UNKNOWN = 0,
	BT_CTRL_JOYCON_L,
	BT_CTRL_JOYCON_R,
	BT_CTRL_PRO_CONTROLLER,
	BT_CTRL_SWITCH_OTHER,
} bt_ctrl_type_t;

/* Exact binary layout of Atmosphere/HOS settings::BluetoothDevicesSettings (0x200 bytes) */
typedef struct __attribute__((packed)) _bt_ams_device_record_t
{
	uint8_t  address[0x06];       /* +0x000: Canonical MSB-first BD_ADDR */
	char     name[0x20];          /* +0x006: Pre-13.0.0 device name */
	uint8_t  class_of_device[3];  /* +0x026: 3-byte Class of Device */
	uint8_t  link_key[0x10];      /* +0x029: 16-byte BR/EDR Link Key */
	uint8_t  link_key_present;    /* +0x039: Non-zero if link_key is valid */
	uint16_t version;             /* +0x03A */
	uint32_t trusted_services;    /* +0x03C */
	uint16_t vid;                 /* +0x040: Vendor ID (0x057E = Nintendo) */
	uint16_t pid;                 /* +0x042: Product ID */
	uint8_t  sub_class;           /* +0x044 */
	uint8_t  attribute_mask;      /* +0x045 */
	uint16_t descriptor_length;   /* +0x046 */
	uint8_t  descriptor[0x80];    /* +0x048 */
	uint8_t  key_type;            /* +0x0C8 */
	uint8_t  device_type;         /* +0x0C9 */
	uint16_t brr_size;            /* +0x0CA */
	uint8_t  brr[0x09];           /* +0x0CC */
	uint8_t  reserved0;           /* +0x0D5: audio_source_volume on 13.0+ */
	char     name2[0xF9];         /* +0x0D6: 13.0.0+ device name */
	uint8_t  reserved1[0x31];     /* +0x1CF..0x1FF */
} bt_ams_device_record_t;

typedef struct _bt_paired_device_t
{
	uint8_t        addr[6];           /* Canonical MSB-first BD_ADDR (AA:BB:CC:DD:EE:FF) */
	uint8_t        link_key[16];      /* Raw 16-byte BR/EDR Link Key as stored in HOS DB */
	uint16_t       vid;
	uint16_t       pid;
	uint8_t        key_type;
	bt_ctrl_type_t ctrl_type;
	char           name[32];
	bool           valid;
	bool           use_reversed_key;  /* Default true for HOS DB; auto-toggled if 0x05 occurs once */
	bool           tried_reversed;
	bool           prefer_slave_role; /* Default false (Host Master); auto-flipped on 0x21/0x25 */
} bt_paired_device_t;

typedef struct _bt_db_t
{
	uint8_t            host_bd_addr[6]; /* Console's own BD_ADDR (MSB-first) */
	bool               host_bd_valid;
	uint32_t           total_raw_entries;
	uint32_t           count;           /* Valid paired devices with Link Key */
	uint32_t           switch_count;    /* Valid Nintendo Switch controllers */
	bt_paired_device_t devices[BT_DB_MAX_DEVICES];
} bt_db_t;

/* CRC32 (IEEE 802.3) shared across BT modules */
uint32_t bt_crc32(const void *data, size_t len);

/* Address helpers: canonical MSB-first <-> HCI wire LSB-first */
void bt_addr_to_hci(const uint8_t canon[6], uint8_t hci_le[6]);
void bt_addr_from_hci(const uint8_t hci_le[6], uint8_t canon[6]);
bool bt_addr_eq(const uint8_t a[6], const uint8_t b[6]);
bool bt_addr_is_zero(const uint8_t a[6]);
void bt_link_key_reverse(const uint8_t in[16], uint8_t out[16]);

/* Parse raw memory buffer containing Atmosphere bluetooth_devices.db */
bool bt_db_parse_memory(bt_db_t *db, const uint8_t *buf, size_t len);

/* Parse & validate StratosBTPrep host_info.bin */
bool bt_db_parse_host_info(stratos_bt_host_info_t *out, const uint8_t *buf, size_t len);

/* Set host BD_ADDR directly (e.g. from host_info.bin or CAL0 fallback) */
bool bt_db_set_host_bd_addr(bt_db_t *db, const uint8_t bd_addr[6]);

/* Lookup paired device by canonical MSB-first BD_ADDR (or HCI LSB-first BD_ADDR) */
bt_paired_device_t *bt_db_find_by_canon_addr(bt_db_t *db, const uint8_t canon[6]);
bt_paired_device_t *bt_db_find_by_hci_addr(bt_db_t *db, const uint8_t hci_le[6]);

/* Human-readable controller type label */
const char *bt_ctrl_type_name(bt_ctrl_type_t type);

#endif /* _STRATOS_BT_DB_H_ */
