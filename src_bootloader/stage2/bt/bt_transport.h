/*
 * StratosNX-CFW Stage 2 - Bluetooth HCI Transport Abstraction Layer
 *
 * Decouples the entire Bluetooth Classic stack (Broadcom PatchRAM, HCI, L2CAP,
 * Nintendo HID, and Boot Menu controller manager) from Tegra hardware MMIO so
 * the exact same C implementation runs both on Nintendo Switch BPMP Stage 2
 * (over UART_D + IRQ + RTS/CTS) and in the automated PC HCI simulation suite.
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_TRANSPORT_H_
#define _STRATOS_BT_TRANSPORT_H_

#include "bt_types.h"

typedef enum _bt_power_step_t
{
	BT_POWER_STEP_BUSY = 0, /* Non-blocking power-on still in progress */
	BT_POWER_STEP_DONE,     /* Hardware powered on, UART_D + IRQ ready */
	BT_POWER_STEP_FAILED,   /* Unrecoverable hardware error */
} bt_power_step_t;

typedef struct _bt_transport_ops_t
{
	/* Power on BCM4356 (32kHz clk, BT_RST high, AP_WAKE_BT high, UART_D @ 115200 + IRQ). */
	bool     (*power_on)(void *ctx);

	/* Clean cold-reset shutdown (IRQ off, BT_RST low, AP_WAKE_BT low, UART_D clock off). */
	void     (*power_off)(void *ctx);

	/* Change UART baud rate (e.g., 115200 -> 3000000 after 0xFC18). */
	bool     (*set_baud)(void *ctx, uint32_t baud);

	/* Blocking write of raw H4 bytes to controller (respecting CTS hardware flow control). */
	bool     (*send)(void *ctx, const uint8_t *data, size_t len);

	/* Non-blocking read of up to max_len available bytes from IRQ RX ring buffer. */
	size_t   (*recv)(void *ctx, uint8_t *out, size_t max_len);

	/* Number of bytes currently queued in RX ring buffer. */
	size_t   (*rx_available)(void *ctx);

	/* Discard any stale bytes in RX ring buffer. */
	void     (*rx_flush)(void *ctx);

	/* Monotonic millisecond clock & millisecond sleep. */
	uint32_t (*get_ms)(void *ctx);
	void     (*sleep_ms)(void *ctx, uint32_t ms);

	/* Optional diagnostic log callback. */
	void     (*log)(void *ctx, const char *msg);

	/* Optional non-blocking power-on step (if NULL, async bring-up calls power_on()). */
	bt_power_step_t (*power_on_step)(void *ctx);

	/* Optional non-blocking partial TX into HW FIFO (returns 0..len bytes queued). */
	size_t   (*send_nb)(void *ctx, const uint8_t *data, size_t len);

	/* Optional check returning true when TX FIFO + shift register are completely empty. */
	bool     (*tx_idle)(void *ctx);
} bt_transport_ops_t;

#endif /* _STRATOS_BT_TRANSPORT_H_ */
