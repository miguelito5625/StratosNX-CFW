/*
 * StratosNX-CFW - Shared Bluetooth Host Metadata Format
 * Used by both StratosBTPrep.nro (Horizon OS) and Stage 2 Bootloader (BPMP).
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_HOST_INFO_FMT_H_
#define _STRATOS_BT_HOST_INFO_FMT_H_

#include <stdint.h>

#define STRATOS_BT_HOST_INFO_MAGIC   0x54425453u /* "STBT" */
#define STRATOS_BT_HOST_INFO_VERSION 1u

#define STRATOS_BT_HOST_FLAG_BDADDR_VALID (1u << 0)
#define STRATOS_BT_HOST_FLAG_HCD_VALID    (1u << 1)
#define STRATOS_BT_HOST_FLAG_DB_SYNCED    (1u << 2)

/* Exact 64-byte binary structure stored at sdmc:/StratosNX/bt/host_info.bin */
typedef struct __attribute__((packed)) _stratos_bt_host_info_t
{
	uint32_t magic;         /* STRATOS_BT_HOST_INFO_MAGIC ("STBT") */
	uint32_t version;       /* STRATOS_BT_HOST_INFO_VERSION (1) */
	uint8_t  bd_addr[6];    /* Console BD_ADDR in canonical MSB-first order (CAL0 0x220) */
	uint8_t  hw_type;       /* 0=Erista, 1=Copper, 2=Hoag(Lite), 3=Iowa(Mariko), 4=Calcio, 5=Aula(OLED), 0xFF=unknown */
	uint8_t  reserved0;
	uint32_t flags;         /* STRATOS_BT_HOST_FLAG_* */
	uint32_t hcd_size;      /* Size in bytes of sdmc:/StratosNX/bt/bcm4356.hcd (0 if absent) */
	uint32_t hcd_crc32;     /* IEEE 802.3 CRC32 of bcm4356.hcd */
	uint32_t db_entries;    /* Number of entries synced into bluetooth_devices.db */
	uint8_t  reserved1[28]; /* Zero-filled future expansion */
	uint32_t crc32;         /* IEEE 802.3 CRC32 over bytes [0..59] */
} stratos_bt_host_info_t;

#endif /* _STRATOS_BT_HOST_INFO_FMT_H_ */
