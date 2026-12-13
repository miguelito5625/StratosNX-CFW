/*
 * StratosNX-CFW Stage 2 - Tegra X1/X1+ UART_D + BCM4356 Hardware Transport
 *
 * Pinout & register addresses verified directly against Horizon OS / libstratosphere
 * board tables (icosa / iowa / hoag / aula):
 *   - UART_D (Uart4): MMIO 0x70006300, CLK_U_UARTD, IRQ_UARTD (90)
 *     PINMUX_AUX_UART4_TX=0x114, RX=0x118, RTS=0x11C, CTS=0x120
 *   - AP_WAKE_BT    : GPIO_PORT_H Pin 3, PINMUX_AUX 0x1C0 (Output)
 *   - BT_RST        : GPIO_PORT_H Pin 4, PINMUX_AUX 0x1C4 (Output, active high)
 *   - BT_WAKE_AP    : GPIO_PORT_H Pin 5, PINMUX_AUX 0x1C8 (Input)
 *   - CLK_32K_OUT   : MAX77620_REG_CNFG1_32K bit 2 (32K_OUT0_EN), PINMUX_AUX 0x164
 *
 * License: GNU GPLv2
 */
#include <string.h>

#include <power/max77620.h>
#include <soc/bpmp.h>
#include <soc/clock.h>
#include <soc/gpio.h>
#include <soc/i2c.h>
#include <soc/irq.h>
#include <soc/pinmux.h>
#include <soc/t210.h>
#include <soc/timer.h>
#include <soc/uart.h>
#include <utils/types.h>

#include "dock_log.h"
#include "bt_uart_d.h"

/* Verified PINMUX_AUX offsets from libstratosphere pinmux_pad_characters.inc */
#define PINMUX_AUX_AP_WAKE_BT   0x1C0u
#define PINMUX_AUX_BT_RST       0x1C4u
#define PINMUX_AUX_BT_WAKE_AP   0x1C8u

#define UART_D_BASE             (UART_BASE + 0x300u)
#define UART_IER_RHR            BIT(0) /* RX Data Ready + RX Character Timeout IRQ */
#define UART_IER_RLSI           BIT(2) /* Receiver Line Status IRQ */
#define UART_FCR_RX_TRIG_8      (2u << 6)
#define UART_MSR_CTS            BIT(4)

/* 16 KiB power-of-2 lock-free SPSC ring buffer for async IRQ RX */
#define BT_UART_RX_RING_SIZE    16384u
#define BT_UART_RX_RING_MASK    (BT_UART_RX_RING_SIZE - 1u)

typedef struct _bt_uart_d_state_t
{
	bool          powered;
	bool          irq_registered;
	bool          clk32k_saved;
	u8            orig_clk32k_reg;
	u32           baud;
	volatile u32  rx_head;
	volatile u32  rx_tail;
	volatile u32  rx_overruns;
	volatile u32  irq_count;
	u8            rx_ring[BT_UART_RX_RING_SIZE];
} bt_uart_d_state_t;

static bt_uart_d_state_t s_uart_d;

static inline uart_t *_uart_d_regs(void)
{
	return (uart_t *)UART_D_BASE;
}

static int _uart_d_irq_handler(u32 irq, void *data)
{
	(void)irq;
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)data;
	uart_t *u = _uart_d_regs();

	st->irq_count++;

	/* Read IIR to acknowledge interrupt source */
	u32 iir = u->UART_IIR_FCR;
	(void)iir;

	/* Drain all bytes currently in the 36-byte HW FIFO */
	u32 safety = 0;
	while ((u->UART_LSR & UART_LSR_RDR) && safety < 256u)
	{
		u8 byte = (u8)(u->UART_THR_DLAB & 0xFFu);
		u32 next_head = (st->rx_head + 1u) & BT_UART_RX_RING_MASK;
		if (next_head != st->rx_tail)
		{
			st->rx_ring[st->rx_head] = byte;
			st->rx_head = next_head;
		}
		else
		{
			st->rx_overruns++;
		}
		safety++;
	}

	return IRQ_HANDLED;
}

static void _uart_d_configure_regs(u32 baud)
{
	uart_t *u = _uart_d_regs();

	/* Disable UART interrupts during reconfiguration */
	u->UART_IER_DLAB = 0;
	(void)u->UART_SPR;

	/* Wait for any pending TX to finish (bounded timeout so we never hang) */
	u32 t0 = get_tmr_ms();
	while (!(u->UART_LSR & UART_LSR_TMTY) && (get_tmr_ms() - t0 < 20u))
		;

	/* Configure Tegra CAR clock divider for UART_D (exact 3.000 Mbaud via PLLP/8.5/16) */
	bool clk_type = clock_uart_use_src_div(UART_D, baud);
	u32 div = clk_type ? ((8u * baud + 408000000u) / (16u * baud)) : 1u;

	/* Standard 8N1 (1 stop bit) matching BCM4356 HCI H4 UART specification */
	u->UART_LCR      = UART_LCR_DLAB | UART_LCR_WORD_LENGTH_8;
	u->UART_THR_DLAB = (u8)(div & 0xFFu);
	u->UART_IER_DLAB = (u8)((div >> 8) & 0xFFu);
	u->UART_LCR      = UART_LCR_WORD_LENGTH_8;
	(void)u->UART_SPR;

	/* Enable & flush 36-byte FIFOs with 8-byte RX trigger threshold */
	u->UART_MCR     = 0;
	(void)u->UART_SPR;
	usleep(100);
	u->UART_IIR_FCR = UART_IIR_FCR_EN_FIFO | UART_IIR_FCR_TX_CLR | UART_IIR_FCR_RX_CLR | UART_FCR_RX_TRIG_8;
	(void)u->UART_SPR;
	usleep(20);

	/* Enable 4-wire hardware flow control (Auto-RTS + Auto-CTS) */
	u->UART_MCR = UART_MCR_RTS_EN | UART_MCR_CTS_EN;
	(void)u->UART_SPR;

	/* Drain any stray startup bytes */
	u32 drain = 0;
	while ((u->UART_LSR & UART_LSR_RDR) && drain < 64u)
	{
		(void)u->UART_THR_DLAB;
		drain++;
	}

	/* Re-enable RX Data Ready + Timeout interrupt */
	u->UART_IER_DLAB = UART_IER_RHR;
	(void)u->UART_SPR;

	/* Settle for >= 3 symbol times */
	usleep(100);
}

static bool _uart_d_power_on(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (st->powered)
		return true;

	memset((void *)st->rx_ring, 0, sizeof(st->rx_ring));
	st->rx_head     = 0;
	st->rx_tail     = 0;
	st->rx_overruns = 0;
	st->irq_count   = 0;
	st->baud        = BAUD_115200;

	/* 1. Enable 32.768 kHz slow clock output from MAX77620 PMIC (mandatory for BCM4356) */
	u8 clk32 = i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K);
	st->orig_clk32k_reg = clk32;
	st->clk32k_saved = true;
	if (!(clk32 & MAX77620_CNFG1_32K_OUT0_EN))
	{
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K,
		              clk32 | MAX77620_CNFG1_32K_OUT0_EN);
	}
	PINMUX_AUX(PINMUX_AUX_CLK_32K_OUT) = PINMUX_PULL_NONE;

	/* 2. Configure BCM4356 control GPIOs (PH3 AP_WAKE_BT, PH4 BT_RST, PH5 BT_WAKE_AP) */
	PINMUX_AUX(PINMUX_AUX_AP_WAKE_BT) = PINMUX_PULL_NONE;
	PINMUX_AUX(PINMUX_AUX_BT_RST)     = PINMUX_PULL_NONE;
	PINMUX_AUX(PINMUX_AUX_BT_WAKE_AP) = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_DOWN;

	/* Hold BT_RST low first for a deterministic cold power-on reset */
	gpio_config(GPIO_PORT_H, GPIO_PIN_3, GPIO_MODE_GPIO);
	gpio_config(GPIO_PORT_H, GPIO_PIN_4, GPIO_MODE_GPIO);
	gpio_config(GPIO_PORT_H, GPIO_PIN_5, GPIO_MODE_GPIO);
	gpio_direction_output(GPIO_PORT_H, GPIO_PIN_4, GPIO_LOW);
	gpio_direction_output(GPIO_PORT_H, GPIO_PIN_3, GPIO_LOW);
	gpio_direction_input(GPIO_PORT_H, GPIO_PIN_5);
	msleep(20);

	/* 3. Configure UART_D pinmux (4-wire TX/RX/RTS/CTS) & clock */
	PINMUX_AUX(PINMUX_AUX_UARTX_TX(UART_D))  = PINMUX_PULL_NONE;
	PINMUX_AUX(PINMUX_AUX_UARTX_RX(UART_D))  = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_UP;
	PINMUX_AUX(PINMUX_AUX_UARTX_RTS(UART_D)) = PINMUX_PULL_NONE;
	PINMUX_AUX(PINMUX_AUX_UARTX_CTS(UART_D)) = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_UP;
	clock_enable_uart(UART_D);

	/* 4. Register IRQ_UARTD (90) before bringing BCM4356 out of reset */
	irq_status_t ist = irq_request(IRQ_UARTD, _uart_d_irq_handler, st, IRQ_FLAG_REPLACEABLE);
	st->irq_registered = (ist == IRQ_ENABLED);

	_uart_d_configure_regs(BAUD_115200);

	/* 5. Bring BCM4356 out of reset: assert AP_WAKE_BT high, then BT_RST high */
	gpio_write(GPIO_PORT_H, GPIO_PIN_3, GPIO_HIGH);
	msleep(5);
	gpio_write(GPIO_PORT_H, GPIO_PIN_4, GPIO_HIGH);

	/* Wait for BCM4356 internal ROM boot + CTS assertion (typical 50-120 ms) */
	u32 t0 = get_tmr_ms();
	uart_t *u = _uart_d_regs();
	while (get_tmr_ms() - t0 < 180u)
	{
		if (u->UART_MSR & UART_MSR_CTS)
		{
			msleep(15);
			break;
		}
		msleep(5);
	}

	/* Clear any boot glitch bytes */
	st->rx_tail = st->rx_head;
	st->powered = true;
	dock_log_printf("BT_HW: UART_D powered on (irq=%u msr=0x%02X)",
	                st->irq_registered ? 1u : 0u, (u32)(u->UART_MSR & 0xFFu));
	return true;
}

static void _uart_d_power_off(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered)
		return;

	uart_t *u = _uart_d_regs();

	/* 1. Silence UART_D interrupts and free BPMP IRQ_UARTD */
	u->UART_IER_DLAB = 0;
	(void)u->UART_SPR;
	if (st->irq_registered)
	{
		irq_free(IRQ_UARTD);
		st->irq_registered = false;
	}

	/* 2. Cold hardware reset of BCM4356 (discards PatchRAM so HOS starts clean) */
	gpio_write(GPIO_PORT_H, GPIO_PIN_3, GPIO_LOW); /* AP_WAKE_BT = LOW */
	gpio_write(GPIO_PORT_H, GPIO_PIN_4, GPIO_LOW); /* BT_RST     = LOW */
	msleep(25);

	/* 3. Disable UART_D clock & reset */
	u->UART_MCR = 0;
	clock_disable_uart(UART_D);

	/* 4. Restore original PMIC CLK_32K_OUT register if we modified it */
	if (st->clk32k_saved)
	{
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K, st->orig_clk32k_reg);
		st->clk32k_saved = false;
	}

	st->powered = false;
	dock_log_printf("BT_HW: BCM4356 cold-reset & UART_D shutdown complete (irqs=%u ovr=%u)",
	                st->irq_count, st->rx_overruns);
}

static bool _uart_d_set_baud(void *ctx, uint32_t baud)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered)
		return false;

	_uart_d_configure_regs(baud);
	st->baud = baud;
	return true;
}

static bool _uart_d_send(void *ctx, const uint8_t *data, size_t len)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered || !data || len == 0)
		return false;

	uart_t *u = _uart_d_regs();

	/* Keep BCM4356 awake during TX */
	gpio_write(GPIO_PORT_H, GPIO_PIN_3, GPIO_HIGH);

	for (size_t i = 0; i < len; i++)
	{
		u32 t0 = get_tmr_ms();
		while (!(u->UART_LSR & UART_LSR_THRE))
		{
			if (get_tmr_ms() - t0 > 50u)
				return false; /* Never hang if CTS stays deasserted */
		}
		u->UART_THR_DLAB = data[i];
	}

	/* Wait for shift register to finish transmitting (bounded) */
	u32 t0 = get_tmr_ms();
	while (!(u->UART_LSR & UART_LSR_TMTY))
	{
		if (get_tmr_ms() - t0 > 50u)
			break;
	}

	return true;
}

static size_t _uart_d_rx_available(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	/* Also opportunistically poll FIFO in case IRQ wasn't registered */
	if (st->powered && !st->irq_registered)
		_uart_d_irq_handler(IRQ_UARTD, st);

	return (size_t)((st->rx_head - st->rx_tail) & BT_UART_RX_RING_MASK);
}

static size_t _uart_d_recv(void *ctx, uint8_t *out, size_t max_len)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!out || max_len == 0)
		return 0;

	if (st->powered && !st->irq_registered)
		_uart_d_irq_handler(IRQ_UARTD, st);

	size_t n = 0;
	while (n < max_len && st->rx_tail != st->rx_head)
	{
		out[n++] = st->rx_ring[st->rx_tail];
		st->rx_tail = (st->rx_tail + 1u) & BT_UART_RX_RING_MASK;
	}
	return n;
}

static void _uart_d_rx_flush(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	st->rx_tail = st->rx_head;
	if (st->powered)
	{
		uart_t *u = _uart_d_regs();
		u32 drain = 0;
		while ((u->UART_LSR & UART_LSR_RDR) && drain < 64u)
		{
			(void)u->UART_THR_DLAB;
			drain++;
		}
	}
}

static uint32_t _uart_d_get_ms(void *ctx)
{
	(void)ctx;
	return get_tmr_ms();
}

static void _uart_d_sleep_ms(void *ctx, uint32_t ms)
{
	(void)ctx;
	msleep(ms);
}

static void _uart_d_log(void *ctx, const char *msg)
{
	(void)ctx;
	if (msg)
		dock_log_printf("%s", msg);
}

static const bt_transport_ops_t s_uart_d_ops = {
	.power_on     = _uart_d_power_on,
	.power_off    = _uart_d_power_off,
	.set_baud     = _uart_d_set_baud,
	.send         = _uart_d_send,
	.recv         = _uart_d_recv,
	.rx_available = _uart_d_rx_available,
	.rx_flush     = _uart_d_rx_flush,
	.get_ms       = _uart_d_get_ms,
	.sleep_ms     = _uart_d_sleep_ms,
	.log          = _uart_d_log,
};

const bt_transport_ops_t *bt_uart_d_get_ops(void)
{
	return &s_uart_d_ops;
}

void *bt_uart_d_get_ctx(void)
{
	return &s_uart_d;
}

u32 bt_uart_d_get_rx_overruns(void)
{
	return s_uart_d.rx_overruns;
}

u32 bt_uart_d_get_irq_count(void)
{
	return s_uart_d.irq_count;
}

bool bt_uart_d_is_powered(void)
{
	return s_uart_d.powered;
}
