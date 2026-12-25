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

/* Non-blocking BCM4356 async bring-up result */
typedef enum _bt_bcm_step_res_t
{
	BT_BCM_STEP_BUSY = 0, /* Still initializing (call again next tick) */
	BT_BCM_STEP_DONE,     /* Controller ready (info populated) */
	BT_BCM_STEP_FAILED,   /* Unrecoverable error (hardware already powered off) */
} bt_bcm_step_res_t;

/* Non-blocking BCM4356 async initialization state machine context */
typedef struct _bt_bcm4356_async_t
{
	const bt_transport_ops_t *ops;
	void                     *ctx;
	const uint8_t            *hcd;
	size_t                    hcd_len;
	size_t                    hcd_pos;
	uint32_t                  hcd_cmds_sent;
	uint16_t                  hcd_cur_op;
	uint8_t                   hcd_cur_plen;
	uint32_t                  target_baud;
	bool                      host_bd_valid;
	uint8_t                   host_bd_addr[6];

	uint8_t                   stage;
	uint8_t                   reset_attempt;
	bool                      skip_patchram;
	bool                      rom_fallback_tried;
	uint32_t                  wait_until_ms;

	/* In-flight non-blocking HCI command transaction */
	uint8_t                   tx_pkt[4 + 255];
	uint16_t                  tx_len;
	uint16_t                  tx_pos;
	uint32_t                  tx_last_progress_ms;
	uint16_t                  cmd_opcode;
	uint32_t                  cmd_start_ms;
	uint32_t                  cmd_timeout_ms;
	uint8_t                   rx_st;
	uint8_t                   rx_evt_code;
	uint8_t                   rx_evt_len;
	uint8_t                   rx_pos;
	uint8_t                   rx_buf[256];
	uint8_t                   ret_buf[16];
	size_t                    ret_len;

	bt_bcm_info_t             info;
} bt_bcm4356_async_t;

/* Validate a Broadcom .hcd buffer before attempting upload. */
bool bt_bcm4356_validate_hcd(const uint8_t *hcd, size_t hcd_len, uint32_t *out_cmds);

/*
 * Non-blocking BCM4356 bring-up API (zero msleep; runs cooperatively inside UI loop).
 * Note: `hcd` buffer (if non-NULL) must remain valid until step returns DONE/FAILED
 * or bt_bcm4356_shutdown() is called.
 */
bool              bt_bcm4356_async_begin(bt_bcm4356_async_t *st,
                                         const bt_transport_ops_t *ops, void *ctx,
                                         const uint8_t *host_bd_addr,
                                         const uint8_t *hcd, size_t hcd_len,
                                         uint32_t target_baud);
bt_bcm_step_res_t bt_bcm4356_async_step(bt_bcm4356_async_t *st);

/*
 * Synchronous wrapper: power on and initialize BCM4356/CYW4356 over the given transport.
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
