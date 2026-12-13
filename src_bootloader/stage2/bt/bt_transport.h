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
} bt_transport_ops_t;

#endif /* _STRATOS_BT_TRANSPORT_H_ */
