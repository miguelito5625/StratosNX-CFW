/*
 * StratosNX-CFW Stage 2 - Broadcom BCM4356 / CYW4356 Controller Init & PatchRAM Loader
 *
 * Implements:
 *  - Cold hardware reset & HCI_Reset handshake @ 115200 baud
 *  - Validation & streaming upload of Broadcom .hcd PatchRAM firmware
 *    (0xFC2E Download_Minidriver -> 0xFC4C Write_RAM -> 0xFC4E Launch_RAM)
 *  - Safe baudrate switch (0xFC18 Update_UART_Baud_Rate -> 3 Mbaud with 115200 fallback)
 *  - Host BD_ADDR programming (0xFC01 Write_BD_ADDR) & verification (0x1009 Read_BD_ADDR)
 *  - Clean cold-reset shutdown before handing off to Horizon OS
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_BCM4356_H_
#define _STRATOS_BT_BCM4356_H_

#include "bt_types.h"

#include "bt_transport.h"

#define BT_BCM_INITIAL_BAUD    115200u
#define BT_BCM_OPERATIONAL_BAUD 3000000u

typedef struct _bt_bcm_info_t
{
	bool     initialized;
	bool     patchram_loaded;
	bool     bd_addr_set;
	uint8_t  hci_version;
	uint16_t hci_revision;
	uint8_t  lmp_version;
	uint16_t manufacturer;
	uint16_t lmp_subversion;
	uint32_t active_baud;
	uint32_t patchram_cmds;
	uint8_t  active_bd_addr[6]; /* Verified via Read_BD_ADDR (canonical MSB-first) */
} bt_bcm_info_t;

/* Validate a Broadcom .hcd buffer before attempting upload. */
bool bt_bcm4356_validate_hcd(const uint8_t *hcd, size_t hcd_len, uint32_t *out_cmds);

/*
 * Power on and initialize BCM4356/CYW4356 over the given transport.
 *  - host_bd_addr : 6-byte console BD_ADDR in canonical MSB-first order (optional if NULL)
 *  - hcd          : PatchRAM .hcd firmware bytes (optional if NULL; ROM-only fallback attempted)
 *  - hcd_len      : size of hcd buffer in bytes
 *  - target_baud  : operational baudrate (e.g. 3000000, or 115200 for no switch)
 */
bool bt_bcm4356_init(const bt_transport_ops_t *ops, void *ctx,
                     const uint8_t *host_bd_addr,
                     const uint8_t *hcd, size_t hcd_len,
                     uint32_t target_baud,
                     bt_bcm_info_t *out_info);

/* Clean cold-reset shutdown of BCM4356. */
void bt_bcm4356_shutdown(const bt_transport_ops_t *ops, void *ctx, bt_bcm_info_t *info);

#endif /* _STRATOS_BT_BCM4356_H_ */
