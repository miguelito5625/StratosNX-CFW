/*
 * StratosNX-CFW Stage 2 - High-Level Bluetooth Controller Manager
 *
 * Orchestrates:
 *  - Loading sdmc:/atmosphere/bluetooth_devices.db + sdmc:/StratosNX/bt/host_info.bin
 *    + sdmc:/StratosNX/bt/bcm4356.hcd (and safe CAL0 fallback if host_info.bin is missing)
 *  - Non-fatal BCM4356 hardware init + BR/EDR HCI + L2CAP + Nintendo Switch HID
 *  - Non-blocking polling inside the 60 Hz Boot Menu & emuMMC Wizard loops
 *  - Clean sleep + HCI_Disconnect + BCM4356 cold-reset teardown before HOS boot
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_MANAGER_H_
#define _STRATOS_BT_MANAGER_H_

#include "bt_types.h"

#include "bt_bcm4356.h"
#include "bt_db.h"
#include "bt_hci.h"
#include "bt_l2cap.h"
#include "bt_nx_hid.h"
#include "bt_transport.h"

#define BT_SD_DB_PATH        "atmosphere/bluetooth_devices.db"
#define BT_SD_HOST_INFO_PATH "StratosNX/bt/host_info.bin"
#define BT_SD_HCD_PATH       "StratosNX/bt/bcm4356.hcd"

typedef enum _bt_mgr_state_t
{
	BT_MGR_DISABLED = 0,
	BT_MGR_INITIALIZING,  /* Non-blocking BCM4356 PatchRAM + HCI bring-up in background */
	BT_MGR_NO_DB,         /* bluetooth_devices.db missing or 0 paired devices */
	BT_MGR_NO_HOST_ADDR,  /* Console BD_ADDR unavailable (run StratosBTPrep.nro) */
	BT_MGR_HW_FAILED,     /* BCM4356 did not respond on UART_D */
	BT_MGR_READY,         /* Page Scan + auto-reconnect active, waiting for controller */
	BT_MGR_CONNECTED,     /* >= 1 paired Switch controller active & delivering HID */
} bt_mgr_state_t;

typedef struct _bt_manager_t
{
	bt_mgr_state_t            state;
	uint8_t                   init_phase;
	bool                      enable_active_paging;
	const bt_transport_ops_t *ops;
	void                     *ops_ctx;
	bt_db_t                   db;
	bt_bcm_info_t             bcm;
	bt_bcm4356_async_t        bcm_async;
	bt_hci_t                  hci;
	bt_l2cap_t                l2cap;
	bt_nx_hid_t               hid;
	uint32_t                  last_conn_count;
	bool                      status_changed;
} bt_manager_t;

/*
 * Start non-blocking initialization from memory buffers (returns immediately in
 * BT_MGR_INITIALIZING; advance cooperatively via bt_manager_poll()).
 * Note: `hcd_buf` (if non-NULL) must remain valid until bt_manager_is_initializing()
 * becomes false or bt_manager_shutdown() is called.
 */
bool bt_manager_begin_from_buffers(bt_manager_t *mgr,
                                   const bt_transport_ops_t *ops, void *ops_ctx,
                                   const uint8_t *db_buf, size_t db_len,
                                   const uint8_t *host_info_buf, size_t host_info_len,
                                   const uint8_t *fallback_bd_addr,
                                   const uint8_t *hcd_buf, size_t hcd_len,
                                   uint32_t target_baud,
                                   bool enable_active_paging);

/*
 * Initialize manager synchronously from already-loaded memory buffers (portable: used by
 * automated PC HCI simulation suite).
 */
bool bt_manager_init_from_buffers(bt_manager_t *mgr,
                                  const bt_transport_ops_t *ops, void *ops_ctx,
                                  const uint8_t *db_buf, size_t db_len,
                                  const uint8_t *host_info_buf, size_t host_info_len,
                                  const uint8_t *fallback_bd_addr,
                                  const uint8_t *hcd_buf, size_t hcd_len,
                                  uint32_t target_baud,
                                  bool enable_active_paging);

/* Non-blocking poll (advances async init if INITIALIZING, else polls HCI/L2CAP/HID). */
uint32_t bt_manager_poll(bt_manager_t *mgr);

/* Cleanly abort in-progress init or sleep/disconnect controllers and cold-reset BCM4356. */
void bt_manager_shutdown(bt_manager_t *mgr);

/* Query state & HUD status badge text. */
bt_mgr_state_t bt_manager_get_state(const bt_manager_t *mgr);
bool           bt_manager_is_initializing(const bt_manager_t *mgr);
bool           bt_manager_consume_status_changed(bt_manager_t *mgr);
void           bt_manager_get_hud_label(const bt_manager_t *mgr, char *out, size_t out_sz);

/* Stage 2 convenience global API (loads files from microSD & drives Tegra UART_D). */
#ifndef STRATOS_HOST_TEST
bool           stratos_bt_init_async(bool sd_ok);
bool           stratos_bt_init(bool sd_ok);
uint32_t       stratos_bt_poll(void);
void           stratos_bt_shutdown(void);
bt_mgr_state_t stratos_bt_get_state(void);
bool           stratos_bt_is_initializing(void);
bool           stratos_bt_consume_status_changed(void);
void           stratos_bt_get_hud_label(char *out, size_t out_sz);
#endif

#endif /* _STRATOS_BT_MANAGER_H_ */
