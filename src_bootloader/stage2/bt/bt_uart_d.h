/*
 * StratosNX-CFW Stage 2 - Tegra X1/X1+ UART_D + BCM4356 Hardware Transport
 *
 * Features:
 *  - Full 4-wire hardware flow control (RTS/CTS: UART_MCR_RTS_EN | UART_MCR_CTS_EN)
 *  - Asynchronous BPMP IRQ_UARTD (IRQ 90) RX handler draining into a 16 KiB ring buffer
 *  - MAX77620 CLK_32K_OUT (32.768 kHz) slow clock enable + save/restore
 *  - BCM4356 GPIO control (PH4 BT_RST, PH3 AP_WAKE_BT, PH5 BT_WAKE_AP)
 *  - Safe baudrate switching (115200 <-> 3000000 baud)
 *  - Guaranteed cold-reset shutdown so Horizon OS btdrv starts cleanly
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_UART_D_H_
#define _STRATOS_BT_UART_D_H_

#include <utils/types.h>
#include "bt_transport.h"

/* Obtain the Tegra UART_D hardware transport ops and context pointer. */
const bt_transport_ops_t *bt_uart_d_get_ops(void);
void                     *bt_uart_d_get_ctx(void);

/* Telemetry counters for diagnostics. */
u32  bt_uart_d_get_rx_overruns(void);
u32  bt_uart_d_get_irq_count(void);
u32  bt_uart_d_get_rx_total(void);
bool bt_uart_d_is_powered(void);

/* Stage 2 dedicated bounds-checked BT boot diagnostic logger (sdmc:/StratosNX/bt/bt_boot.log). */
void bt_boot_log_line(const char *msg);
void bt_boot_log_printf(const char *fmt, ...);
void bt_boot_log_end(void);

#endif /* _STRATOS_BT_UART_D_H_ */
