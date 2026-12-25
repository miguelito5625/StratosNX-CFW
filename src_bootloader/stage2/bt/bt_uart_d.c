/*
 * StratosNX-CFW Stage 2 - Tegra X1/X1+ UART_D + BCM4356 Hardware Transport
 *
 * Pinout & register addresses verified directly against Horizon OS / libstratosphere
 * board tables (icosa / iowa / hoag / aula):
 *   - UART_D (Uart4): MMIO 0x70006300, CLK_U_UARTD, IRQ_UARTD (90)
 *     GPIO Port I pins 4..7 (PI4..PI7 -> GPIO_MODE_SPIO)
 *     PINMUX_AUX_UART4_TX=0x114, RX=0x118, RTS=0x11C, CTS=0x120
 *   - AP_WAKE_BT    : GPIO_PORT_H Pin 3, PINMUX_AUX 0x1C0 (Output)
 *   - BT_RST        : GPIO_PORT_H Pin 4, PINMUX_AUX 0x1C4 (Output, active high)
 *   - BT_WAKE_AP    : GPIO_PORT_H Pin 5, PINMUX_AUX 0x1C8 (Input)
 *   - LPO 32.768kHz : MAX77620_REG_CNFG1_32K (0x03) bit 2 (32K_OUT0_EN) +
 *                     MAX77620 GPIO4 Alternate Mode (AME_GPIO 0x40 bit 4 = 32KOUT1,
 *                     REG_GPIO4 0x3A push-pull)
 *   - 1.8V I/O rail : APBDEV_PMC_PWR_DET (0x48) / PWR_DET_VAL (0xE4) matching HOS boot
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
#include <soc/pmc.h>
#include <soc/t210.h>
#include <soc/timer.h>
#include <soc/uart.h>
#include <utils/types.h>

#include "dock_log.h"
#include "bt_uart_d.h"

extern void irq_enable_cpu_irq_exceptions(void);
extern void irq_disable_cpu_irq_exceptions(void);

/* Verified PINMUX_AUX offsets from libstratosphere pinmux_pad_characters.inc */
#define PINMUX_AUX_AP_WAKE_BT   0x1C0u
#define PINMUX_AUX_BT_RST       0x1C4u
#define PINMUX_AUX_BT_WAKE_AP   0x1C8u

/* Tegra PMC I/O voltage domain bits (matches Atmosphere boot_change_voltage.cpp) */
#define PMC_PWR_DET_OFF         0x48u
#define PMC_PWR_DET_VAL_OFF     0xE4u
#define PMC_VOLT_1V8_MASK       (BIT(13) | BIT(18) | BIT(21) | BIT(23))

#define UART_D_BASE             (UART_BASE + 0x300u)
#define UART_IER_RHR            BIT(0) /* RX Data Ready + RX Character Timeout IRQ */
#define UART_FCR_RX_TRIG_8      (2u << 6)
#define UART_MSR_CTS            BIT(4)

/* 16 KiB power-of-2 lock-free SPSC ring buffer for async IRQ RX */
#define BT_UART_RX_RING_SIZE    16384u
#define BT_UART_RX_RING_MASK    (BT_UART_RX_RING_SIZE - 1u)

/* Non-blocking BCM4356 hardware power-on stages */
typedef enum _uart_d_pwr_stage_t
{
	UART_D_PWR_IDLE = 0,
	UART_D_PWR_WAIT_LPO,        /* Waiting 30 ms for MAX77620 32.768 kHz LPO clock */
	UART_D_PWR_WAIT_WAKE,       /* Waiting 10 ms after AP_WAKE_BT HIGH before BT_RST HIGH */
	UART_D_PWR_WAIT_CTS,        /* Polling BCM4356 CTS assertion up to 300 ms */
	UART_D_PWR_WAIT_CTS_SETTLE, /* Waiting 20 ms after CTS asserted */
	UART_D_PWR_READY,
} uart_d_pwr_stage_t;

typedef struct _bt_uart_d_state_t
{
	bool               powered;
	bool               uart_clk_enabled;
	bool               irq_registered;
	bool               pmic_saved;
	bool               cts_detected;
	uart_d_pwr_stage_t pwr_stage;
	u32                pwr_ts_ms;
	u32                pwr_cts_ms;
	u32                pwr_det_before;
	u32                pwr_det_after;
	u8                 orig_clk32k_reg;
	u8                 orig_ame_gpio;
	u8                 orig_gpio4;
	u32                baud;
	volatile u32       rx_head;
	volatile u32       rx_tail;
	volatile u32       rx_overruns;
	volatile u32       rx_lsr_errs;
	volatile u32       rx_total;
	volatile u32       irq_count;
	u32                tx_timeouts;
	u8                 rx_ring[BT_UART_RX_RING_SIZE];
} bt_uart_d_state_t;

static bt_uart_d_state_t s_uart_d;

static inline uart_t *_uart_d_regs(void)
{
	return (uart_t *)UART_D_BASE;
}

static void _uart_d_drain_fifo(bt_uart_d_state_t *st)
{
	uart_t *u = _uart_d_regs();
	u32 safety = 0;
	while (safety < 256u)
	{
		u32 lsr = u->UART_LSR;
		if (lsr & 0x0Eu) /* OE | PE | FE */
			st->rx_lsr_errs++;
		if (!(lsr & UART_LSR_RDR))
			break;

		u8 byte = (u8)(u->UART_THR_DLAB & 0xFFu);
		u32 next_head = (st->rx_head + 1u) & BT_UART_RX_RING_MASK;
		if (next_head != st->rx_tail)
		{
			st->rx_ring[st->rx_head] = byte;
			st->rx_head = next_head;
			st->rx_total++;
		}
		else
		{
			st->rx_overruns++;
		}
		safety++;
	}
}

/* Main-thread safe FIFO drain: mask CPU IRQ briefly so _uart_d_irq_handler cannot race rx_head! */
static void _uart_d_drain_fifo_safe(bt_uart_d_state_t *st)
{
	irq_disable_cpu_irq_exceptions();
	_uart_d_drain_fifo(st);
	irq_enable_cpu_irq_exceptions();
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

	_uart_d_drain_fifo(st);
	return IRQ_HANDLED;
}

static void _uart_d_configure_regs(u32 baud, bool enable_auto_cts)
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

	/* Enable Auto-RTS (and Auto-CTS once peer CTS has been verified) */
	u->UART_MCR = enable_auto_cts ? (UART_MCR_RTS_EN | UART_MCR_CTS_EN) : UART_MCR_RTS_EN;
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

	usleep(100);
}

static void _uart_d_finish_power_on(bt_uart_d_state_t *st)
{
	uart_t *u = _uart_d_regs();

	if (st->cts_detected)
	{
		/* Enable full 4-wire hardware flow control (Auto-RTS + Auto-CTS) */
		u->UART_MCR = UART_MCR_RTS_EN | UART_MCR_CTS_EN;
		(void)u->UART_SPR;
	}

	/* Clear any boot glitch bytes atomically while IRQ_UARTD is active */
	irq_disable_cpu_irq_exceptions();
	st->rx_tail = st->rx_head;
	irq_enable_cpu_irq_exceptions();

	st->powered   = true;
	st->pwr_stage = UART_D_PWR_READY;

	bt_boot_log_printf(
	         "BT_HW: on pwrdet=0x%08X->0x%08X clk32=0x%02X->0x%02X ame=0x%02X->0x%02X g4=0x%02X irq=%u cts=%u(%ums) msr=0x%02X lsr=0x%02X",
	         st->pwr_det_before, st->pwr_det_after,
	         (u32)st->orig_clk32k_reg, (u32)i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K),
	         (u32)st->orig_ame_gpio, (u32)i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_AME_GPIO),
	         (u32)st->orig_gpio4, st->irq_registered ? 1u : 0u,
	         st->cts_detected ? 1u : 0u, st->pwr_cts_ms,
	         (u32)(u->UART_MSR & 0xFFu), (u32)(u->UART_LSR & 0xFFu));
}

static bt_power_step_t _uart_d_power_on_step(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (st->powered)
		return BT_POWER_STEP_DONE;

	u32 now = get_tmr_ms();

	switch (st->pwr_stage)
	{
	case UART_D_PWR_IDLE:
	{
		memset((void *)st->rx_ring, 0, sizeof(st->rx_ring));
		st->rx_head          = 0;
		st->rx_tail          = 0;
		st->rx_overruns      = 0;
		st->rx_lsr_errs      = 0;
		st->rx_total         = 0;
		st->irq_count        = 0;
		st->tx_timeouts      = 0;
		st->cts_detected     = false;
		st->uart_clk_enabled = false;
		st->pwr_cts_ms       = 0;
		st->baud             = BAUD_115200;

		/* 1. Ensure Tegra GPIO/AUDIO/SPI/SDMMC3 I/O voltage domains are at 1.8V (matches HOS boot) */
		st->pwr_det_before = PMC(PMC_PWR_DET_VAL_OFF);
		PMC(PMC_PWR_DET_OFF)     |= PMC_VOLT_1V8_MASK;
		PMC(PMC_PWR_DET_VAL_OFF) &= ~PMC_VOLT_1V8_MASK;
		usleep(100);
		st->pwr_det_after = PMC(PMC_PWR_DET_VAL_OFF);

		/*
		 * 2. Enable 32.768 kHz slow clock output from MAX77620 PMIC:
		 *    - CNFG1_32K (0x03): Normal mode + 32K_OUT0_EN (feeds Tegra CLK_32K_IN)
		 *    - GPIO4 Alternate Mode (AME_GPIO 0x40 bit 4 + REG_GPIO4 0x3A push-pull):
		 *      outputs 32KOUT1 directly to BCM4356 LPO_IN!
		 */
		u8 orig_clk32 = i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K);
		u8 orig_ame   = i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_AME_GPIO);
		u8 orig_gpio4 = i2c_recv_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_GPIO4);
		st->orig_clk32k_reg = orig_clk32;
		st->orig_ame_gpio   = orig_ame;
		st->orig_gpio4      = orig_gpio4;
		st->pmic_saved      = true;

		u8 new_clk32 = (u8)((orig_clk32 & ~MAX77620_CNFG1_PWR_MD_32K_MASK) | MAX77620_CNFG1_32K_OUT0_EN);
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K, new_clk32);
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_AME_GPIO, (u8)(orig_ame | BIT(4)));
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_GPIO4, MAX77620_CNFG_GPIO_DRV_PUSHPULL);

		PINMUX_AUX(PINMUX_AUX_CLK_32K_OUT) = PINMUX_PULL_NONE;

		/* 3. Configure BCM4356 control GPIOs (PH3 AP_WAKE_BT, PH4 BT_RST, PH5 BT_WAKE_AP) */
		PINMUX_AUX(PINMUX_AUX_AP_WAKE_BT) = PINMUX_PULL_NONE;
		PINMUX_AUX(PINMUX_AUX_BT_RST)     = PINMUX_PULL_NONE;
		PINMUX_AUX(PINMUX_AUX_BT_WAKE_AP) = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_DOWN;

		/* Hold BT_RST low for 30 ms while 32.768 kHz LPO clock stabilizes */
		gpio_config(GPIO_PORT_H, GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5, GPIO_MODE_GPIO);
		gpio_direction_output(GPIO_PORT_H, GPIO_PIN_4, GPIO_LOW);
		gpio_direction_output(GPIO_PORT_H, GPIO_PIN_3, GPIO_LOW);
		gpio_direction_input(GPIO_PORT_H, GPIO_PIN_5);

		st->pwr_ts_ms = get_tmr_ms();
		st->pwr_stage = UART_D_PWR_WAIT_LPO;
		return BT_POWER_STEP_BUSY;
	}

	case UART_D_PWR_WAIT_LPO:
	{
		if ((s32)(now - st->pwr_ts_ms) < 30)
			return BT_POWER_STEP_BUSY;

		/* 4. Route UART4 (PI4..PI7) to SFIO/SPIO, configure pinmux & enable UART_D clock */
		gpio_config(GPIO_PORT_I, GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7, GPIO_MODE_SPIO);
		PINMUX_AUX(PINMUX_AUX_UARTX_TX(UART_D))  = PINMUX_PULL_NONE;
		PINMUX_AUX(PINMUX_AUX_UARTX_RX(UART_D))  = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_UP;
		PINMUX_AUX(PINMUX_AUX_UARTX_RTS(UART_D)) = PINMUX_PULL_NONE;
		PINMUX_AUX(PINMUX_AUX_UARTX_CTS(UART_D)) = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE | PINMUX_PULL_UP;
		clock_enable_uart(UART_D);
		st->uart_clk_enabled = true;

		/* 5. Register IRQ_UARTD (90) before bringing BCM4356 out of reset */
		irq_status_t ist = irq_request(IRQ_UARTD, _uart_d_irq_handler, st, IRQ_FLAG_REPLACEABLE);
		st->irq_registered = (ist == IRQ_ENABLED);

		/* Start with Auto-RTS first (Auto-CTS enabled once CTS assertion is confirmed) */
		_uart_d_configure_regs(BAUD_115200, false);

		/* 6a. Assert AP_WAKE_BT high, wait 10 ms before releasing BT_RST */
		gpio_write(GPIO_PORT_H, GPIO_PIN_3, GPIO_HIGH);
		st->pwr_ts_ms = get_tmr_ms();
		st->pwr_stage = UART_D_PWR_WAIT_WAKE;
		return BT_POWER_STEP_BUSY;
	}

	case UART_D_PWR_WAIT_WAKE:
		if ((s32)(now - st->pwr_ts_ms) < 10)
			return BT_POWER_STEP_BUSY;

		/* 6b. Bring BCM4356 out of reset */
		gpio_write(GPIO_PORT_H, GPIO_PIN_4, GPIO_HIGH);
		st->pwr_ts_ms = get_tmr_ms();
		st->pwr_stage = UART_D_PWR_WAIT_CTS;
		return BT_POWER_STEP_BUSY;

	case UART_D_PWR_WAIT_CTS:
		/* Wait up to 300 ms for BCM4356 internal ROM boot & CTS assertion (active low -> MSR bit 4 = 1) */
		if (_uart_d_regs()->UART_MSR & UART_MSR_CTS)
		{
			st->cts_detected = true;
			st->pwr_cts_ms   = now - st->pwr_ts_ms;
			st->pwr_ts_ms    = now;
			st->pwr_stage    = UART_D_PWR_WAIT_CTS_SETTLE;
			return BT_POWER_STEP_BUSY;
		}
		if ((s32)(now - st->pwr_ts_ms) < 300)
			return BT_POWER_STEP_BUSY;

		_uart_d_finish_power_on(st);
		return BT_POWER_STEP_DONE;

	case UART_D_PWR_WAIT_CTS_SETTLE:
		if ((s32)(now - st->pwr_ts_ms) < 20)
			return BT_POWER_STEP_BUSY;

		_uart_d_finish_power_on(st);
		return BT_POWER_STEP_DONE;

	case UART_D_PWR_READY:
		return BT_POWER_STEP_DONE;

	default:
		st->pwr_stage = UART_D_PWR_IDLE;
		return BT_POWER_STEP_FAILED;
	}
}

static bool _uart_d_power_on(void *ctx)
{
	bt_power_step_t r;
	while ((r = _uart_d_power_on_step(ctx)) == BT_POWER_STEP_BUSY)
		msleep(5);
	return (r == BT_POWER_STEP_DONE);
}

static void _uart_d_power_off(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered && st->pwr_stage == UART_D_PWR_IDLE)
		return;

	uart_t *u = _uart_d_regs();

	/* 1. Silence UART_D interrupts and free BPMP IRQ_UARTD (if clock/IRQ were started) */
	if (st->uart_clk_enabled)
	{
		u->UART_IER_DLAB = 0;
		(void)u->UART_SPR;
	}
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
	if (st->uart_clk_enabled)
	{
		u->UART_MCR = 0;
		clock_disable_uart(UART_D);
		st->uart_clk_enabled = false;
	}

	/* 4. Restore original PMIC 32kHz / GPIO4 / AME registers */
	if (st->pmic_saved)
	{
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_GPIO4, st->orig_gpio4);
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_AME_GPIO, st->orig_ame_gpio);
		i2c_send_byte(I2C_5, MAX77620_I2C_ADDR, MAX77620_REG_CNFG1_32K, st->orig_clk32k_reg);
		st->pmic_saved = false;
	}

	st->powered   = false;
	st->pwr_stage = UART_D_PWR_IDLE;

	bt_boot_log_printf("BT_HW: off irqs=%u rx_tot=%u ovr=%u lerr=%u txto=%u",
	                   st->irq_count, st->rx_total, st->rx_overruns,
	                   st->rx_lsr_errs, st->tx_timeouts);
}

static bool _uart_d_set_baud(void *ctx, uint32_t baud)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered)
		return false;

	_uart_d_configure_regs(baud, st->cts_detected);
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
			if (get_tmr_ms() - t0 > 60u)
			{
				st->tx_timeouts++;
				return false; /* Never hang if CTS stays deasserted */
			}
		}
		u->UART_THR_DLAB = data[i];
	}

	/* Wait for shift register to finish transmitting (bounded) */
	u32 t0 = get_tmr_ms();
	while (!(u->UART_LSR & UART_LSR_TMTY))
	{
		if (get_tmr_ms() - t0 > 60u)
			break;
	}

	return true;
}

static size_t _uart_d_send_nb(void *ctx, const uint8_t *data, size_t len)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered || !data || len == 0)
		return 0;

	uart_t *u = _uart_d_regs();

	/* Keep BCM4356 awake during TX */
	gpio_write(GPIO_PORT_H, GPIO_PIN_3, GPIO_HIGH);

	/*
	 * Check UART_LSR_THRE before EVERY single byte (exact same hardware handshake as
	 * _uart_d_send() / Hekate uart_send()) with an APB read barrier so we NEVER overflow
	 * the 36-byte Tegra TX FIFO. Bounded to <= 1 ms per call so UI touch/buttons stay
	 * completely responsive while sustaining 100% of 115200 baud wire speed.
	 */
	size_t sent = 0;
	u32 t0_us = get_tmr_us();
	while (sent < len)
	{
		if (u->UART_LSR & UART_LSR_THRE)
		{
			u->UART_THR_DLAB = data[sent++];
			(void)u->UART_SPR;
		}
		else if ((u32)(get_tmr_us() - t0_us) >= 1000u)
		{
			break;
		}
	}
	return sent;
}

static bool _uart_d_tx_idle(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!st->powered)
		return true;
	return (_uart_d_regs()->UART_LSR & UART_LSR_TMTY) != 0;
}

static size_t _uart_d_rx_available(void *ctx)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (st->powered)
		_uart_d_drain_fifo_safe(st);

	return (size_t)((st->rx_head - st->rx_tail) & BT_UART_RX_RING_MASK);
}

static size_t _uart_d_recv(void *ctx, uint8_t *out, size_t max_len)
{
	bt_uart_d_state_t *st = (bt_uart_d_state_t *)ctx;
	if (!out || max_len == 0)
		return 0;

	if (st->powered)
		_uart_d_drain_fifo_safe(st);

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
	irq_disable_cpu_irq_exceptions();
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
	irq_enable_cpu_irq_exceptions();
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
	{
		bt_boot_log_line(msg);
		dock_log_printf("%s", msg);
	}
}

static const bt_transport_ops_t s_uart_d_ops = {
	.power_on      = _uart_d_power_on,
	.power_off     = _uart_d_power_off,
	.set_baud      = _uart_d_set_baud,
	.send          = _uart_d_send,
	.recv          = _uart_d_recv,
	.rx_available  = _uart_d_rx_available,
	.rx_flush      = _uart_d_rx_flush,
	.get_ms        = _uart_d_get_ms,
	.sleep_ms      = _uart_d_sleep_ms,
	.log           = _uart_d_log,
	.power_on_step = _uart_d_power_on_step,
	.send_nb       = _uart_d_send_nb,
	.tx_idle       = _uart_d_tx_idle,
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

u32 bt_uart_d_get_rx_total(void)
{
	return s_uart_d.rx_total;
}

bool bt_uart_d_is_powered(void)
{
	return s_uart_d.powered;
}
