/*
 * StratosNX-CFW Stage 2 - Atmosphere External Bluetooth Database & Host Info Parser
 * License: GNU GPLv2
 */
#include <string.h>

#include "bt_db.h"

_Static_assert(sizeof(bt_ams_device_record_t) == BT_AMS_RECORD_SIZE,
               "bt_ams_device_record_t must match Atmosphere BluetoothDevicesSettings (0x200 B)");
_Static_assert(sizeof(stratos_bt_host_info_t) == 64u,
               "stratos_bt_host_info_t must be exactly 64 bytes");

uint32_t bt_crc32(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++)
	{
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
	}
	return ~crc;
}

void bt_addr_to_hci(const uint8_t canon[6], uint8_t hci_le[6])
{
	for (int i = 0; i < 6; i++)
		hci_le[i] = canon[5 - i];
}

void bt_addr_from_hci(const uint8_t hci_le[6], uint8_t canon[6])
{
	for (int i = 0; i < 6; i++)
		canon[i] = hci_le[5 - i];
}

bool bt_addr_eq(const uint8_t a[6], const uint8_t b[6])
{
	return (memcmp(a, b, 6) == 0);
}

bool bt_addr_is_zero(const uint8_t a[6])
{
	return ((a[0] | a[1] | a[2] | a[3] | a[4] | a[5]) == 0);
}

void bt_link_key_reverse(const uint8_t in[16], uint8_t out[16])
{
	for (int i = 0; i < 16; i++)
		out[i] = in[15 - i];
}

static bool _key_is_zero(const uint8_t key[16])
{
	uint8_t acc = 0;
	for (int i = 0; i < 16; i++)
		acc |= key[i];
	return (acc == 0);
}

static bool _str_contains(const char *haystack, const char *needle)
{
	if (!haystack || !needle || !needle[0])
		return false;
	size_t nlen = strlen(needle);
	for (size_t i = 0; haystack[i] != '\0'; i++)
	{
		size_t j = 0;
		while (j < nlen && haystack[i + j] == needle[j])
			j++;
		if (j == nlen)
			return true;
	}
	return false;
}

static bt_ctrl_type_t _classify_record(const bt_ams_device_record_t *rec, const char *name_str)
{
	if (rec->vid == BT_VID_NINTENDO)
	{
		switch (rec->pid)
		{
		case BT_PID_JOYCON_L:       return BT_CTRL_JOYCON_L;
		case BT_PID_JOYCON_R:       return BT_CTRL_JOYCON_R;
		case BT_PID_PRO_CONTROLLER: return BT_CTRL_PRO_CONTROLLER;
		case BT_PID_JOYCON_GRIP:
		case BT_PID_SNES_CTRL:
		case BT_PID_N64_CTRL:
		case BT_PID_GENESIS_CTRL:   return BT_CTRL_SWITCH_OTHER;
		default:                    break;
		}
	}

	if (name_str && name_str[0])
	{
		if (_str_contains(name_str, "Joy-Con (L)"))
			return BT_CTRL_JOYCON_L;
		if (_str_contains(name_str, "Joy-Con (R)"))
			return BT_CTRL_JOYCON_R;
		if (_str_contains(name_str, "Pro Controller"))
			return BT_CTRL_PRO_CONTROLLER;
		if (_str_contains(name_str, "Lic Pro") || _str_contains(name_str, "SNES Controller") ||
		    _str_contains(name_str, "N64 Controller"))
			return BT_CTRL_SWITCH_OTHER;
	}

	/* Class of Device fallback: Peripheral Gamepad (major=0x05, minor bits 0x08) */
	if (rec->vid == BT_VID_NINTENDO)
		return BT_CTRL_SWITCH_OTHER;

	return BT_CTRL_UNKNOWN;
}

static uint64_t _read_le64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = (v << 8) | p[i];
	return v;
}

bool bt_db_parse_memory(bt_db_t *db, const uint8_t *buf, size_t len)
{
	if (!db || !buf || len < 8u)
		return false;

	/* Preserve any previously set host_bd_addr */
	uint8_t saved_host[6];
	bool saved_valid = db->host_bd_valid;
	memcpy(saved_host, db->host_bd_addr, 6);

	memset(db, 0, sizeof(*db));
	memcpy(db->host_bd_addr, saved_host, 6);
	db->host_bd_valid = saved_valid;

	uint64_t total_entries = _read_le64(buf);
	if (total_entries > 256u)
		return false; /* Sanity guard against corrupt/garbage files */

	size_t max_in_file = (len - 8u) / BT_AMS_RECORD_SIZE;
	if (total_entries > max_in_file)
		total_entries = (uint64_t)max_in_file;

	db->total_raw_entries = (uint32_t)total_entries;

	/*
	 * Atmosphere stores pairings from least recent (index 0) to most recent (total_entries - 1).
	 * Iterate newest-first so the most recently used Switch controllers get top priority!
	 */
	for (size_t rev = 0; rev < (size_t)total_entries && db->count < BT_DB_MAX_DEVICES; rev++)
	{
		size_t idx = (size_t)total_entries - 1u - rev;
		const bt_ams_device_record_t *rec =
			(const bt_ams_device_record_t *)(buf + 8u + idx * BT_AMS_RECORD_SIZE);

		if (bt_addr_is_zero(rec->address))
			continue;
		if (!rec->link_key_present || _key_is_zero(rec->link_key))
			continue;

		/* Deduplicate by MAC */
		if (bt_db_find_by_canon_addr(db, rec->address) != NULL)
			continue;

		/* Pick HOS 13.0+ name2 if populated, else pre-13.0 name */
		char clean_name[32];
		memset(clean_name, 0, sizeof(clean_name));
		const char *src_name = (rec->name2[0] != '\0') ? rec->name2 : rec->name;
		size_t max_src = (rec->name2[0] != '\0') ? sizeof(rec->name2) : sizeof(rec->name);
		size_t n = 0;
		while (n < sizeof(clean_name) - 1u && n < max_src && src_name[n] != '\0')
		{
			clean_name[n] = src_name[n];
			n++;
		}
		clean_name[n] = '\0';

		bt_ctrl_type_t ctype = _classify_record(rec, clean_name);

		bt_paired_device_t *dst = &db->devices[db->count++];
		memcpy(dst->addr, rec->address, 6);
		memcpy(dst->link_key, rec->link_key, 16);
		dst->vid              = rec->vid;
		dst->pid              = rec->pid;
		dst->key_type         = rec->key_type;
		dst->ctrl_type        = ctype;
		memcpy(dst->name, clean_name, sizeof(dst->name));
		dst->valid             = true;
		/* Verified on HOS 23.0.1: settings DB stores Link Keys MSB-first vs HCI LSB-first. */
		dst->use_reversed_key  = true;
		dst->tried_reversed    = false;
		dst->prefer_slave_role = false;

		if (ctype != BT_CTRL_UNKNOWN)
			db->switch_count++;
	}

	return true;
}

bool bt_db_parse_host_info(stratos_bt_host_info_t *out, const uint8_t *buf, size_t len)
{
	if (!out || !buf || len < sizeof(stratos_bt_host_info_t))
		return false;

	stratos_bt_host_info_t tmp;
	memcpy(&tmp, buf, sizeof(tmp));

	if (tmp.magic != STRATOS_BT_HOST_INFO_MAGIC ||
	    tmp.version != STRATOS_BT_HOST_INFO_VERSION)
		return false;

	uint32_t calc = bt_crc32(&tmp, sizeof(tmp) - sizeof(tmp.crc32));
	if (calc != tmp.crc32)
		return false;

	*out = tmp;
	return true;
}

bool bt_db_set_host_bd_addr(bt_db_t *db, const uint8_t bd_addr[6])
{
	if (!db || !bd_addr || bt_addr_is_zero(bd_addr))
		return false;
	memcpy(db->host_bd_addr, bd_addr, 6);
	db->host_bd_valid = true;
	return true;
}

bt_paired_device_t *bt_db_find_by_canon_addr(bt_db_t *db, const uint8_t canon[6])
{
	if (!db || !canon)
		return NULL;
	for (uint32_t i = 0; i < db->count; i++)
	{
		if (db->devices[i].valid && bt_addr_eq(db->devices[i].addr, canon))
			return &db->devices[i];
	}
	return NULL;
}

bt_paired_device_t *bt_db_find_by_hci_addr(bt_db_t *db, const uint8_t hci_le[6])
{
	if (!db || !hci_le)
		return NULL;
	uint8_t canon[6];
	bt_addr_from_hci(hci_le, canon);
	return bt_db_find_by_canon_addr(db, canon);
}

const char *bt_ctrl_type_name(bt_ctrl_type_t type)
{
	switch (type)
	{
	case BT_CTRL_JOYCON_L:       return "Joy-Con (L)";
	case BT_CTRL_JOYCON_R:       return "Joy-Con (R)";
	case BT_CTRL_PRO_CONTROLLER: return "Pro Controller";
	case BT_CTRL_SWITCH_OTHER:   return "Switch Ctrl";
	default:                     return "BT Device";
	}
}
