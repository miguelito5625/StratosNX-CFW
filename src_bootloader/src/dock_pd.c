/*
 * StratosNX-CFW Bootloader - BM92T36 USB-PD / Nintendo Switch Dock Alt-Mode Driver
 *
 * Based on ROHM BM92T36 protocol & Switch L4T bm92txx driver by CTCaer.
 * Uses clean packet-mode I2C writes (without BDK's broken I2C_HEADER_CONT_XFER)
 * for multi-byte Nintendo Dock VDM transfers (> 8 bytes).
 */
#include <string.h>

#include <power/regulator_5v.h>
#include <soc/clock.h>
#include <soc/fuse.h>
#include <soc/gpio.h>
#include <soc/i2c.h>
#include <soc/pinmux.h>
#include <soc/t210.h>
#include <soc/timer.h>
#include <utils/types.h>
#include <utils/util.h>

#include "dock_log.h"
#include "dock_pd.h"

#define BM92T36_I2C_ADDR            0x18u
#define PINMUX_AUX_GPIO_PK5         0x268u
#define REGULATOR_5V_DOCK_VCONN     BIT(3)

/* BM92T36 registers */
#define REG_ALERT_STATUS            0x02u
#define REG_STATUS1                 0x03u
#define REG_STATUS2                 0x04u
#define REG_COMMAND                 0x05u
#define REG_CONFIG1                 0x06u
#define REG_READ_PDOS_SRC           0x08u
#define REG_DP_STATUS               0x18u
#define REG_DP_ALERT_EN             0x19u
#define REG_VENDOR_CONFIG           0x1Au
#define REG_SET_RDO                 0x30u
#define REG_FW_TYPE                 0x4Bu
#define REG_FW_REVISION             0x4Cu
#define REG_MAN_ID                  0x4Du
#define REG_DEV_ID                  0x4Eu
#define REG_INCOMING_VDM            0x50u
#define REG_OUTGOING_VDM            0x60u

/* ALERT_STATUS bits */
#define ALERT_SNK_FAULT             BIT(0)
#define ALERT_SRC_FAULT             BIT(1)
#define ALERT_CMD_DONE              BIT(2)
#define ALERT_PLUGPULL              BIT(3)
#define ALERT_DP_EVENT              BIT(6)
#define ALERT_VDM_RECEIVED          BIT(11)
#define ALERT_CONTRACT              BIT(12)
#define ALERT_SRC_PLUGIN            BIT(13)
#define ALERT_PDO                   BIT(14)

/* STATUS1 bits */
#define STATUS1_FAULT_MASK          0x0003u
#define STATUS1_LASTCMD_SHIFT       4u
#define STATUS1_LASTCMD_MASK        (0x7u << STATUS1_LASTCMD_SHIFT)
#define STATUS1_INSERT              BIT(7)
#define STATUS1_DR_SHIFT            8u
#define STATUS1_DR_MASK             (0x3u << STATUS1_DR_SHIFT)
#define STATUS1_SRC_MODE            BIT(12)
#define STATUS1_SPDSNK              BIT(14)

#define LASTCMD_COMPLETE            0u
#define DATA_ROLE_UFP               1u
#define DATA_ROLE_DFP               2u

/* STATUS2 bits */
#define STATUS2_OTG_INSERT          BIT(13)

/* DP_STATUS bits */
#define DP_STATUS_DP_EN             BIT(15)

/* CONFIG1 bits */
#define CONFIG1_SPDSRC_SHIFT        14u
#define CONFIG1_SPDSRC_MASK         (0x3u << CONFIG1_SPDSRC_SHIFT)
#define SPDSRC12_ON                 0u
#define SPDSRC12_OFF                3u

/* VENDOR_CONFIG bits */
#define VENDOR_CONFIG_OCP_DISABLE   BIT(2)

/* BM92T36 commands */
#define CMD_PS_RDY                  0x0505u
#define CMD_SEND_RDO                0x0707u
#define CMD_PD_HARD_RST             0x0808u
#define CMD_SYS_RESET               0x0D0Du
#define CMD_SEND_VDM                0x1111u
#define CMD_ACCEPT_VDM              0x1616u
#define CMD_DR_SWAP                 0x1818u
#define CMD_DP_ENTER_MODE           0x3131u
#define CMD_DP_CFG_AND_START_HPD    0x3636u
#define CMD_STOP_HPD_EXIT_DP        0x3B3Bu

/* PDO / VDM constants */
#define PDO_TYPE_FIXED              0u
#define PDO_INFO_DR_DATA            BIT(5)

#define VDM_CMD_DISC_ID             0x01u
#define VDM_CMD_DISC_SVID           0x02u
#define VDM_CMD_DISC_MODE           0x03u
#define VDM_CMD_ENTER_MODE          0x04u

#define VDM_ACK                     0x40u
#define VDM_UNSTRUCTURED            0x00u
#define VDM_STRUCTURED              0x80u

#define VDO_ID_TYPE_ALTERNATE       5u
#define VDO_DP_UFP_D                BIT(0)
#define VDO_DP_U_UFP_D              BIT(1)
#define VDO_DP_SUPPORT              BIT(2)
#define VDO_DP_RECEPTACLE           BIT(6)
#define VDO_DP_PIN_C                BIT(2)
#define VDO_DP_PIN_D                BIT(3)

#define VID_NINTENDO                0x057Eu
#define PID_NIN_DOCK                0x2003u

#define VDM_NCMD_LED_CONTROL        0x01u
#define VDM_NCMD_DEVICE_STATE       0x16u
#define VDM_ND_READ                 0u
#define VDM_ND_WRITE                1u
#define VDM_ND_HOST                 1u
#define VDM_ND_REQST                0x00u

/* Tegra210 I2C1 packet-mode register offsets (clean STOP + REP_START) */
#define I2C_CNFG                    (0x00u / 4u)
#define I2C_CMD_ADDR0               (0x04u / 4u)
#define I2C_STATUS                  (0x1Cu / 4u)
#define I2C_TX_FIFO                 (0x50u / 4u)
#define I2C_RX_FIFO                 (0x54u / 4u)
#define I2C_PACKET_TRANSFER_STATUS  (0x58u / 4u)
#define I2C_FIFO_CONTROL            (0x5Cu / 4u)
#define I2C_FIFO_STATUS             (0x60u / 4u)
#define I2C_INT_STATUS              (0x68u / 4u)
#define I2C_CONFIG_LOAD             (0x8Cu / 4u)

#define I2C_CNFG_CMD1_WRITE         (0u << 6)
#define I2C_CNFG_CMD1_READ          BIT(6)
#define I2C_CNFG_NORMAL_MODE_GO     BIT(9)
#define I2C_CNFG_PACKET_MODE_GO     BIT(10)
#define I2C_CNFG_NEW_MASTER_FSM     BIT(11)
#define I2C_CNFG_DEBOUNCE_4T        (2u << 12)
#define I2C_STATUS_NOACK            0xFu
#define I2C_STATUS_BUSY             BIT(8)
#define I2C_FIFO_RX_FLUSH           BIT(0)
#define I2C_FIFO_TX_FLUSH           BIT(1)
#define I2C_FIFO_RX_FULL_CNT        0xFu
#define I2C_INT_ARB_LOST            BIT(2)
#define I2C_INT_NO_ACK              BIT(3)
#define I2C_INT_ALL_PACKETS_COMPLETE BIT(6)
#define I2C_INT_PACKET_COMPLETE     BIT(7)
#define I2C_PKT_PROT_I2C            BIT(4)
#define I2C_HDR_REP_START           BIT(16)
#define I2C_HDR_IE_ENABLE           BIT(17)
#define I2C_HDR_READ                BIT(19)
#define I2C_PKT_XFER_COMPLETE       BIT(24)
#define I2C_CFG_LOAD_MSTR           BIT(0)
#define I2C_CFG_LOAD_TIMEOUT        BIT(2)
#define I2C_PKT_TMO_MS              25u

typedef struct __attribute__((packed)) _pd_object_t
{
	u32 amp  : 10;
	u32 volt : 10;
	u32 info : 10;
	u32 type : 2;
} pd_object_t;

typedef struct __attribute__((packed)) _rd_object_t
{
	u32 max_amp   : 10;
	u32 op_amp    : 10;
	u32 info      : 6;
	u32 usb_comms : 1;
	u32 mismatch  : 1;
	u32 obj_no    : 4;
} rd_object_t;

typedef struct __attribute__((packed)) _vd_object_t
{
	u32 vid   : 16;
	u32 rsvd  : 10;
	u32 modal : 1;
	u32 type  : 3;
	u32 ufp   : 1;
	u32 dfp   : 1;
	u32 xid;
	u32 bcd   : 16;
	u32 pid   : 16;
	u32 prod_type;
} vd_object_t;

typedef enum _bm92t_state_t
{
	ST_BOOT_WAIT_VCONN = 0,
	ST_BOOT_WAIT_RESET,
	ST_BOOT_WAIT_SETTLE,
	ST_INIT,
	ST_NEW_PDO,
	ST_PS_RDY_SENT,
	ST_DR_SWAP_SENT,
	ST_VDM_DISC_ID_SENT,
	ST_VDM_ACCEPT_DISC_ID,
	ST_VDM_DISC_SVID_SENT,
	ST_VDM_ACCEPT_DISC_SVID,
	ST_VDM_DISC_MODE_SENT,
	ST_VDM_ACCEPT_DISC_MODE,
	ST_VDM_ENTER_ND_SENT,
	ST_VDM_ACCEPT_ENTER_ND,
	ST_DP_ENTER_WAIT,
	ST_DP_DISCOVER_MODE,
	ST_DP_CFG_START_HPD_SENT,
	ST_VDM_ND_QUERY_SENT,
	ST_VDM_ACCEPT_ND_QUERY,
	ST_VDM_ND_LED_SENT,
	ST_VDM_ACCEPT_ND_LED,
	ST_ND_HANDLED,
	ST_NORMAL_HANDLED
} bm92t_state_t;

static const u8 s_vdm_discover_id[6] = {
	REG_OUTGOING_VDM, 4, VDM_CMD_DISC_ID, VDM_STRUCTURED, 0x00, 0xFF
};
static const u8 s_vdm_discover_svid[6] = {
	REG_OUTGOING_VDM, 4, VDM_CMD_DISC_SVID, VDM_STRUCTURED, 0x00, 0xFF
};
static const u8 s_vdm_discover_mode[6] = {
	REG_OUTGOING_VDM, 4, VDM_CMD_DISC_MODE, VDM_STRUCTURED, 0x01, 0xFF
};
static const u8 s_vdm_enter_nin_alt[6] = {
	REG_OUTGOING_VDM, 4, VDM_CMD_ENTER_MODE, VDM_STRUCTURED | 1, 0x7E, 0x05
};
static const u8 s_vdm_nd_query_dev[10] = {
	REG_OUTGOING_VDM, 8,
	VDM_ND_REQST, VDM_UNSTRUCTURED, 0x7E, 0x05,
	VDM_ND_READ, VDM_ND_HOST, VDM_NCMD_DEVICE_STATE, 0x00
};

static const u32 s_current_limits[8] = {
	100, 150, 500, 900, 1200, 1500, 2000, 3000
};

static struct
{
	bool          inited;
	bool          first_init;
	bool          plugged;
	bool          dp_ready;
	bool          is_nintendo_dock;
	bool          drd_support;
	bool          sys_reset_pending;
	bool          vconn_5v_on;
	u32           preferred_lanes;
	u32           active_lanes;
	u32           pdo_no;
	u32           charging_limit;
	pd_object_t   pdo;
	bm92t_state_t state;
	u32           state_ts_ms;
	u32           init_ts_ms;
	u32           last_pdo_try_ms;
	u32           i2c_err_streak;
	u32           next_poll_ms;
	bool          have_prev_regs;
	u16           prev_s1;
	u16           prev_s2;
	u16           prev_dp_st;
} s_pd;

#if DOCK_DEBUG_LOG_ENABLE
static const char * const s_state_names[] = {
	"ST_BOOT_WAIT_VCONN",
	"ST_BOOT_WAIT_RESET",
	"ST_BOOT_WAIT_SETTLE",
	"ST_INIT",
	"ST_NEW_PDO",
	"ST_PS_RDY_SENT",
	"ST_DR_SWAP_SENT",
	"ST_VDM_DISC_ID_SENT",
	"ST_VDM_ACCEPT_DISC_ID",
	"ST_VDM_DISC_SVID_SENT",
	"ST_VDM_ACCEPT_DISC_SVID",
	"ST_VDM_DISC_MODE_SENT",
	"ST_VDM_ACCEPT_DISC_MODE",
	"ST_VDM_ENTER_ND_SENT",
	"ST_VDM_ACCEPT_ENTER_ND",
	"ST_DP_ENTER_WAIT",
	"ST_DP_DISCOVER_MODE",
	"ST_DP_CFG_START_HPD_SENT",
	"ST_VDM_ND_QUERY_SENT",
	"ST_VDM_ACCEPT_ND_QUERY",
	"ST_VDM_ND_LED_SENT",
	"ST_VDM_ACCEPT_ND_LED",
	"ST_ND_HANDLED",
	"ST_NORMAL_HANDLED"
};
#endif

static void _i2c1_load_cfg_wait(vu32 *base)
{
	base[I2C_CONFIG_LOAD] = BIT(5) | I2C_CFG_LOAD_TIMEOUT | I2C_CFG_LOAD_MSTR;
	for (u32 i = 0; i < 20; i++)
	{
		if (!(base[I2C_CONFIG_LOAD] & I2C_CFG_LOAD_MSTR))
			break;
		usleep(1);
	}
}

static void _i2c1_flush_fifos_wait(vu32 *base)
{
	base[I2C_FIFO_CONTROL] = I2C_FIFO_RX_FLUSH | I2C_FIFO_TX_FLUSH;
	for (u32 i = 0; i < 200; i++)
	{
		if (!(base[I2C_FIFO_CONTROL] & (I2C_FIFO_RX_FLUSH | I2C_FIFO_TX_FLUSH)))
			break;
		usleep(1);
	}
}

/* Reset Tegra210 I2C_1 master FSM and run 9-SCL-clock hardware Bus Clear to unstick SDA. */
static void _i2c1_recover_bus(void)
{
	clock_enable_i2c(I2C_1);
	i2c_init(I2C_1);
}

/*
 * Clean packet-mode write on I2C_1 with proper I2C STOP (no CONT_XFER).
 * Supports up to 20 bytes in one 32-byte FIFO transfer (covers 14-byte Dock VDMs).
 */
static int _bm92t_write_packet(const u8 *buf, u32 size)
{
	if (!buf || size == 0 || size > 20)
		return 1;

	vu32 *base = (vu32 *)I2C_BASE; /* I2C_1 offset is 0x0 */
	int res = 0;
	bool need_recover = false;

	base[I2C_CMD_ADDR0] = (BM92T36_I2C_ADDR << 1);
	base[I2C_CNFG] = I2C_CNFG_DEBOUNCE_4T | I2C_CNFG_NEW_MASTER_FSM | I2C_CNFG_CMD1_WRITE;
	_i2c1_flush_fifos_wait(base);
	base[I2C_INT_STATUS] = base[I2C_INT_STATUS];
	_i2c1_load_cfg_wait(base);

	base[I2C_CNFG] = (base[I2C_CNFG] & ~I2C_CNFG_NORMAL_MODE_GO) | I2C_CNFG_PACKET_MODE_GO;

	/* 3-word packet header without CONT_XFER so STOP is generated after payload */
	base[I2C_TX_FIFO] = I2C_PKT_PROT_I2C;
	base[I2C_TX_FIFO] = size - 1u;
	base[I2C_TX_FIFO] = I2C_HDR_IE_ENABLE | (BM92T36_I2C_ADDR << 1);

	u32 rem = size;
	while (rem)
	{
		u32 chunk = MIN(rem, 4u);
		u32 word = 0;
		memcpy(&word, buf, chunk);
		base[I2C_TX_FIFO] = word;
		buf += chunk;
		rem -= chunk;
	}

	u32 deadline = get_tmr_ms() + I2C_PKT_TMO_MS;
	while (true)
	{
		u32 ist    = base[I2C_INT_STATUS];
		u32 pkt_st = base[I2C_PACKET_TRANSFER_STATUS];
		if ((ist & I2C_INT_NO_ACK) || (base[I2C_STATUS] & I2C_STATUS_NOACK))
		{
			res = 1;
			break;
		}
		if (ist & I2C_INT_ARB_LOST)
		{
			res = 1;
			need_recover = true;
			break;
		}
		if (ist & (I2C_INT_ALL_PACKETS_COMPLETE | I2C_INT_PACKET_COMPLETE))
			break;
		if ((pkt_st & I2C_PKT_XFER_COMPLETE) &&
		    (((pkt_st >> 4) & 0xFFFu) == (size - 1u)))
		{
			/* Give 100 kHz I2C bus time for final ACK + STOP before leaving packet mode */
			usleep(120);
			break;
		}
		if ((s32)(get_tmr_ms() - deadline) >= 0)
		{
			res = 1;
			need_recover = true;
			break;
		}
		usleep(20);
	}

	if (!res && (base[I2C_STATUS] & I2C_STATUS_NOACK))
		res = 1;

	/* Allow bus-free t_BUF before disabling packet mode and reloading clean config */
	usleep(40);
	base[I2C_CNFG] &= ~(I2C_CNFG_PACKET_MODE_GO | I2C_CNFG_NORMAL_MODE_GO);
	_i2c1_load_cfg_wait(base);
	base[I2C_INT_STATUS] = base[I2C_INT_STATUS];

	if (need_recover)
		_i2c1_recover_bus();

	return res;
}

static int _bm92t_write_raw(const u8 *buf, u32 len)
{
	if (!buf || len < 2)
		return 1;
	if (len <= 8)
		return i2c_send_buf_small(I2C_1, BM92T36_I2C_ADDR, buf[0], buf + 1, len - 1);
	return _bm92t_write_packet(buf, len);
}

/*
 * Clean packet-mode repeated-start read on I2C_1 (1-byte reg + up to 32-byte RX)
 * with early NOACK/ARB_LOST detection, ALL_PACKETS_COMPLETE sync, and auto bus-clear.
 */
static int _bm92t_read_packet(u8 reg, u8 *rx_buf, u32 rx_size)
{
	if (!rx_buf || rx_size == 0 || rx_size > 32u)
		return 1;

	vu32 *base = (vu32 *)I2C_BASE; /* I2C_1 offset is 0x0 */
	int res = 0;
	bool need_recover = false;

	base[I2C_CMD_ADDR0] = (BM92T36_I2C_ADDR << 1) | 1u;
	base[I2C_CNFG] = I2C_CNFG_DEBOUNCE_4T | I2C_CNFG_NEW_MASTER_FSM | I2C_CNFG_CMD1_READ;
	_i2c1_flush_fifos_wait(base);
	base[I2C_INT_STATUS] = base[I2C_INT_STATUS];
	_i2c1_load_cfg_wait(base);

	base[I2C_CNFG] = (base[I2C_CNFG] & ~I2C_CNFG_NORMAL_MODE_GO) | I2C_CNFG_PACKET_MODE_GO;

	/* Packet 1: write 1-byte register address with Repeated START */
	base[I2C_TX_FIFO] = I2C_PKT_PROT_I2C;
	base[I2C_TX_FIFO] = 0u; /* tx_size - 1 */
	base[I2C_TX_FIFO] = I2C_HDR_REP_START | (BM92T36_I2C_ADDR << 1);
	base[I2C_TX_FIFO] = (u32)reg;

	/* Packet 2: read rx_size bytes followed by STOP + completion flag */
	base[I2C_TX_FIFO] = I2C_PKT_PROT_I2C;
	base[I2C_TX_FIFO] = rx_size - 1u;
	base[I2C_TX_FIFO] = I2C_HDR_IE_ENABLE | I2C_HDR_READ | (BM92T36_I2C_ADDR << 1);

	u32 rem = rx_size;
	u32 deadline = get_tmr_ms() + I2C_PKT_TMO_MS;
	while (rem)
	{
		if (base[I2C_FIFO_STATUS] & I2C_FIFO_RX_FULL_CNT)
		{
			u32 chunk = MIN(rem, 4u);
			u32 word = base[I2C_RX_FIFO];
			memcpy(rx_buf, &word, chunk);
			rx_buf += chunk;
			rem -= chunk;
			continue;
		}
		u32 ist = base[I2C_INT_STATUS];
		if ((ist & I2C_INT_NO_ACK) || (base[I2C_STATUS] & I2C_STATUS_NOACK))
		{
			res = 1;
			break;
		}
		if (ist & I2C_INT_ARB_LOST)
		{
			res = 1;
			need_recover = true;
			break;
		}
		if ((s32)(get_tmr_ms() - deadline) >= 0)
		{
			res = 1;
			need_recover = true;
			break;
		}
		usleep(15);
	}

	if (!res)
	{
		/* Wait briefly for hardware STOP completion (typically ~20 us, never 10 ms) */
		u32 stop_wait = get_tmr_ms() + 2u;
		while (!(base[I2C_INT_STATUS] & I2C_INT_ALL_PACKETS_COMPLETE) &&
		       (s32)(get_tmr_ms() - stop_wait) < 0)
			usleep(10);
		if (base[I2C_STATUS] & I2C_STATUS_NOACK)
			res = 1;
	}

	usleep(40);
	base[I2C_CNFG] &= ~(I2C_CNFG_PACKET_MODE_GO | I2C_CNFG_NORMAL_MODE_GO);
	_i2c1_load_cfg_wait(base);
	base[I2C_INT_STATUS] = base[I2C_INT_STATUS];

	if (need_recover)
		_i2c1_recover_bus();

	return res;
}

static int _bm92t_read_reg(u8 reg, u8 *buf, u32 len)
{
	return _bm92t_read_packet(reg, buf, len);
}

static int _bm92t_read_u16(u8 reg, u16 *out)
{
	u8 tmp[2] = { 0, 0 };
	int err = _bm92t_read_reg(reg, tmp, 2);
	if (!err && out)
		*out = (u16)tmp[0] | ((u16)tmp[1] << 8);
	return err;
}

static int _bm92t_send_cmd(u16 cmd)
{
	u8 msg[3];
	msg[0] = REG_COMMAND;
	msg[1] = (u8)(cmd & 0xFFu);
	msg[2] = (u8)((cmd >> 8) & 0xFFu);
	return _bm92t_write_raw(msg, sizeof(msg));
}

static int _bm92t_send_vdm(const u8 *msg, u32 len)
{
	if (_bm92t_write_raw(msg, len))
		return 1;
	return _bm92t_send_cmd(CMD_SEND_VDM);
}

static void _bm92t_set_state(bm92t_state_t st)
{
#if DOCK_DEBUG_LOG_ENABLE
	if (st != s_pd.state)
		dock_log_printf("PD: state %s -> %s", s_state_names[s_pd.state], s_state_names[st]);
#endif
	s_pd.state = st;
	s_pd.state_ts_ms = get_tmr_ms();
}

static void _bm92t_set_source_mode(u32 role)
{
	u16 val = 0;
	if (_bm92t_read_u16(REG_CONFIG1, &val))
		return;
	if (((val & CONFIG1_SPDSRC_MASK) >> CONFIG1_SPDSRC_SHIFT) != role)
	{
		val = (u16)((val & ~CONFIG1_SPDSRC_MASK) | (role << CONFIG1_SPDSRC_SHIFT));
		u8 msg[3] = { REG_CONFIG1, (u8)(val & 0xFFu), (u8)(val >> 8) };
		_bm92t_write_raw(msg, sizeof(msg));
	}
}

static void _bm92t_enable_ocp(void)
{
	u16 val = 0;
	if (_bm92t_read_u16(REG_VENDOR_CONFIG, &val))
		return;
	if (val & VENDOR_CONFIG_OCP_DISABLE)
	{
		val &= (u16)~VENDOR_CONFIG_OCP_DISABLE;
		u8 msg[3] = { REG_VENDOR_CONFIG, (u8)(val & 0xFFu), (u8)(val >> 8) };
		_bm92t_write_raw(msg, sizeof(msg));
	}
}

static void _bm92t_set_dp_alerts(bool enable)
{
	u8 msg[3] = {
		REG_DP_ALERT_EN,
		enable ? 0xFFu : 0x00u,
		enable ? 0xFFu : 0x00u
	};
	_bm92t_write_raw(msg, sizeof(msg));
}

static inline bool _is_plugged(u16 s1)   { return (s1 & STATUS1_INSERT) != 0; }
static inline bool _is_ufp(u16 s1)       { return ((s1 & STATUS1_DR_MASK) >> STATUS1_DR_SHIFT) == DATA_ROLE_UFP; }
static inline bool _is_dfp(u16 s1)       { return ((s1 & STATUS1_DR_MASK) >> STATUS1_DR_SHIFT) == DATA_ROLE_DFP; }
static inline bool _is_lastcmd_ok(u16 s1){ return ((s1 & STATUS1_LASTCMD_MASK) >> STATUS1_LASTCMD_SHIFT) == LASTCMD_COMPLETE; }

static void _bm92t_system_reset_auto(bool force)
{
	u16 alert = 0, s1 = 0, dp_st = 0;

	if (force)
	{
		dock_log_printf("PD: SYS_RESET (force)");
		_bm92t_send_cmd(CMD_SYS_RESET);
		msleep(35);
		_bm92t_read_u16(REG_ALERT_STATUS, &alert);
		dock_log_printf("PD: post force SYS_RESET alert=0x%04X", alert);
		return;
	}

	if (_bm92t_read_u16(REG_STATUS1, &s1))
		return;
	if (_bm92t_read_u16(REG_DP_STATUS, &dp_st))
		return;

	dock_log_printf("PD: pre-reset s1=0x%04X dp_st=0x%04X plugged=%u dfp=%u cmd_ok=%u",
	                s1, dp_st, _is_plugged(s1) ? 1u : 0u,
	                _is_dfp(s1) ? 1u : 0u, _is_lastcmd_ok(s1) ? 1u : 0u);

	if (_is_plugged(s1))
	{
		if (_is_dfp(s1) || (dp_st & DP_STATUS_DP_EN) || !_is_lastcmd_ok(s1))
		{
			dock_log_printf("PD: triggering auto SYS_RESET");
			_bm92t_send_cmd(CMD_SYS_RESET);
			msleep(100);
			_bm92t_read_u16(REG_ALERT_STATUS, &alert);
			dock_log_printf("PD: post auto SYS_RESET alert=0x%04X", alert);
		}
	}
}

static u32 _calc_charging_limit(u32 voltage_mv, u32 amperage_ma)
{
	u32 reserve = (voltage_mv > 5000u) ? (4500000u / voltage_mv) : (2500000u / voltage_mv);
	u32 lim = (amperage_ma > reserve) ? (amperage_ma - reserve) : 0u;
	u32 max_lim = 1200u;

	switch (voltage_mv)
	{
	case 5000u:  max_lim = 2000u; break;
	case 9000u:  max_lim = 2000u; break;
	case 12000u: max_lim = 1500u; break;
	case 15000u:
	default:     max_lim = 1200u; break;
	}

	if (lim > max_lim)
		lim = max_lim;

	for (int i = 7; i >= 0; i--)
	{
		if (lim >= s_current_limits[i])
			return s_current_limits[i];
	}
	return 100u;
}

static bool _bm92t_check_pdo(void)
{
	u8 pdos_raw[29];
	pd_object_t pdo[7];
	memset(pdos_raw, 0, sizeof(pdos_raw));
	memset(pdo, 0, sizeof(pdo));

	s_pd.pdo_no = 0;
	s_pd.drd_support = false;
	s_pd.is_nintendo_dock = false;
	memset(&s_pd.pdo, 0, sizeof(s_pd.pdo));

	if (_bm92t_read_reg(REG_READ_PDOS_SRC, pdos_raw, sizeof(pdos_raw)))
	{
		dock_log_printf("PD: check_pdo I2C read failed");
		return false;
	}

	u32 byte_cnt = pdos_raw[0];
	if (byte_cnt > 28u)
		byte_cnt = 28u;
	u32 pdos_no = byte_cnt / sizeof(pd_object_t);
	dock_log_printf("PD: check_pdo raw_bytes=%u count=%u", pdos_raw[0], pdos_no);
	if (pdos_no == 0)
		return false;

	memcpy(pdo, pdos_raw + 1, pdos_no * sizeof(pd_object_t));

	for (u32 i = 0; i < pdos_no; i++)
	{
		dock_log_printf("PD:  PDO[%u]: type=%u %umV %umA info=0x%03X",
		                i + 1u, (u32)pdo[i].type,
		                (u32)pdo[i].volt * 50u, (u32)pdo[i].amp * 10u, (u32)pdo[i].info);
	}

	if (pdo[0].info & PDO_INFO_DR_DATA)
		s_pd.drd_support = true;

	/* Official Nintendo Switch Dock signature: 2 PDOs (5V 0.5A + 15V 2.6-3.0A) */
	if (pdos_no == 2u &&
	    (pdo[0].volt * 50u) == 5000u &&
	    (pdo[0].amp * 10u) == 500u)
	{
		u32 v1 = pdo[1].volt * 50u;
		u32 a1 = pdo[1].amp * 10u;
		if (pdo[1].type == PDO_TYPE_FIXED &&
		    v1 == 15000u &&
		    a1 >= 2600u && a1 <= 3000u)
		{
			s_pd.pdo_no = 2u;
			s_pd.pdo = pdo[1];
			dock_log_printf("PD: matched Nintendo Dock PDO#2 (15V %umA, drd=%u)",
			                a1, s_pd.drd_support ? 1u : 0u);
			return true;
		}
		dock_log_printf("PD: 2-PDO non-dock rejected (v1=%u a1=%u type=%u)", v1, a1, (u32)pdo[1].type);
		return false;
	}

	/* Generic USB-C PD hub / DP adapter: select highest valid fixed PDO <= 15V, <= 3A */
	u32 prev_watt = 0;
	for (u32 i = 0; i < pdos_no; i++)
	{
		u32 voltage = pdo[i].volt * 50u;
		u32 amperage = pdo[i].amp * 10u;
		u32 watt = voltage * amperage;

		if (voltage != 5000u && voltage != 9000u &&
		    voltage != 12000u && voltage != 15000u)
			continue;

		if (pdo[i].type == PDO_TYPE_FIXED && amperage <= 3000u)
		{
			if (watt > prev_watt ||
			    (voltage > (s_pd.pdo.volt * 50u) && watt && watt == prev_watt) ||
			    (!s_pd.pdo_no && !amperage && voltage == 5000u))
			{
				prev_watt = watt;
				s_pd.pdo_no = i + 1u;
				s_pd.pdo = pdo[i];
			}
		}
	}

	dock_log_printf("PD: selected generic PDO#%u (%umV %umA, drd=%u)",
	                s_pd.pdo_no, (u32)s_pd.pdo.volt * 50u, (u32)s_pd.pdo.amp * 10u,
	                s_pd.drd_support ? 1u : 0u);
	return (s_pd.pdo_no != 0);
}

static bool _bm92t_send_rdo(void)
{
	rd_object_t rdo;
	memset(&rdo, 0, sizeof(rdo));

	s_pd.charging_limit = _calc_charging_limit(s_pd.pdo.volt * 50u, s_pd.pdo.amp * 10u);

	rdo.usb_comms = 1u;
	rdo.obj_no    = s_pd.pdo_no;
	rdo.max_amp   = s_pd.pdo.amp;
	rdo.op_amp    = s_pd.charging_limit / 10u;

	u8 msg[6] = { REG_SET_RDO, 0x04, 0, 0, 0, 0 };
	memcpy(&msg[2], &rdo, sizeof(rdo));

	if (_bm92t_write_raw(msg, sizeof(msg)))
	{
		dock_log_printf("PD: send_rdo write SET_RDO failed");
		return false;
	}
	int err = _bm92t_send_cmd(CMD_SEND_RDO);
	dock_log_printf("PD: send_rdo obj=%u max=%umA op=%umA err=%d",
	                s_pd.pdo_no, (u32)s_pd.pdo.amp * 10u, s_pd.charging_limit, err);
	return (err == 0);
}

static void _bm92t_send_nd_led(u8 duty, u8 time_on, u8 time_off, u8 fade)
{
	u8 msg[14] = {
		REG_OUTGOING_VDM, 12,
		VDM_ND_REQST, VDM_UNSTRUCTURED, 0x7E, 0x05,
		VDM_ND_WRITE, VDM_ND_HOST, VDM_NCMD_LED_CONTROL, 0x00,
		fade, time_off, time_on, duty
	};
	_bm92t_send_vdm(msg, sizeof(msg));
}

static bool _bm92t_handle_dp_config_and_hpd(void)
{
	u8 msg[5];
	memset(msg, 0, sizeof(msg));

	if (_bm92t_read_reg(REG_INCOMING_VDM, msg, sizeof(msg)))
	{
		dock_log_printf("PD: dp_cfg read INCOMING_VDM failed");
		return false;
	}

	dock_log_hex("PD: dp_cfg INCOMING_VDM:", msg, sizeof(msg));

	u8 cfg[6] = {
		REG_OUTGOING_VDM, 0x04,
		(u8)(VDO_DP_SUPPORT | VDO_DP_U_UFP_D),
		0x00, 0x00, 0x00
	};

	u8 pin_cfg = (s_pd.preferred_lanes == 4u) ? (u8)VDO_DP_PIN_C : (u8)VDO_DP_PIN_D;
	u32 valid_lanes = 0;

	for (int i = 0; i < 2; i++)
	{
		if (s_pd.is_nintendo_dock)
		{
			/* Dock reports Plug but uses Receptacle pin assignment field (msg[3]). */
			if (msg[3] & pin_cfg)
			{
				cfg[3] = 0x00;
				cfg[4] = pin_cfg;
				valid_lanes = (pin_cfg == VDO_DP_PIN_C) ? 4u : 2u;
				break;
			}
		}
		else if (!(msg[1] & VDO_DP_RECEPTACLE))
		{
			if (msg[2] & pin_cfg)
			{
				cfg[3] = pin_cfg;
				cfg[4] = 0x00;
				valid_lanes = (pin_cfg == VDO_DP_PIN_C) ? 4u : 2u;
				break;
			}
		}
		else
		{
			if (msg[3] & pin_cfg)
			{
				cfg[3] = pin_cfg;
				cfg[4] = 0x00;
				valid_lanes = (pin_cfg == VDO_DP_PIN_C) ? 4u : 2u;
				break;
			}
		}

		pin_cfg = (s_pd.preferred_lanes == 4u) ? (u8)VDO_DP_PIN_D : (u8)VDO_DP_PIN_C;
	}

	if (msg[0] != 4u || valid_lanes == 0)
	{
		dock_log_printf("PD: dp_cfg invalid msg[0]=%u valid_lanes=%u nin=%u",
		                msg[0], valid_lanes, s_pd.is_nintendo_dock ? 1u : 0u);
		return false;
	}

	if (_bm92t_write_raw(cfg, sizeof(cfg)))
	{
		dock_log_printf("PD: dp_cfg write OUTGOING_VDM failed");
		return false;
	}

	if (_bm92t_send_cmd(CMD_DP_CFG_AND_START_HPD))
	{
		dock_log_printf("PD: dp_cfg CMD_DP_CFG_AND_START_HPD failed");
		return false;
	}

	s_pd.active_lanes = (valid_lanes > s_pd.preferred_lanes) ? s_pd.preferred_lanes : valid_lanes;
	dock_log_printf("PD: dp_cfg sent cfg=[%02X %02X %02X %02X] valid_lanes=%u active_lanes=%u",
	                cfg[2], cfg[3], cfg[4], cfg[5], valid_lanes, s_pd.active_lanes);
	return true;
}

static void _bm92t_finish_boot_cfg(void)
{
	/* Enable OCP, re-enable SPDSRC12, keep DP alerts muted to avoid polling noise. */
	_bm92t_enable_ocp();
	_bm92t_set_source_mode(SPDSRC12_ON);
	_bm92t_set_dp_alerts(false);

	/* Read initial plug presence. */
	u16 s1 = 0, s2 = 0, dp_st = 0;
	if (!_bm92t_read_u16(REG_STATUS1, &s1))
		s_pd.plugged = _is_plugged(s1);
	(void)_bm92t_read_u16(REG_STATUS2, &s2);
	(void)_bm92t_read_u16(REG_DP_STATUS, &dp_st);
	dock_log_printf("PD: init OK s1=0x%04X s2=0x%04X dp_st=0x%04X plugged=%u",
	                s1, s2, dp_st, s_pd.plugged ? 1u : 0u);

	s_pd.init_ts_ms = get_tmr_ms();
	_bm92t_set_state(ST_BOOT_WAIT_SETTLE);
}

bool dock_pd_init(void)
{
	memset(&s_pd, 0, sizeof(s_pd));

	/* Switch Lite (Hoag) has no DisplayPort mux/output and repurposes LDO8 for I2C1. */
	u32 hw_type = fuse_read_hw_type();
	if (hw_type == FUSE_NX_HW_TYPE_HOAG)
	{
		dock_log_printf("PD: skipped on Switch Lite (hw_type=%u)", hw_type);
		return false;
	}

	/* Icosa/Iowa have 2 DP lanes routed through PI3USB30532; Aula supports 2 (and 4 on Pin C). */
	s_pd.preferred_lanes = (hw_type == FUSE_NX_HW_TYPE_AULA) ? 4u : 2u;
	s_pd.active_lanes = 2u;

	/* Probe BM92T36 over I2C_1 (already initialized by hw_init()). */
	u16 fw_type = 0, fw_rev = 0, man_id = 0, dev_id = 0;
	int err_ft = _bm92t_read_u16(REG_FW_TYPE, &fw_type);
	int err_fr = _bm92t_read_u16(REG_FW_REVISION, &fw_rev);
	int err_mi = _bm92t_read_u16(REG_MAN_ID, &man_id);
	int err_di = _bm92t_read_u16(REG_DEV_ID, &dev_id);
	(void)err_ft; (void)err_mi; (void)err_di;

	dock_log_printf("PD: probe hw=%u pref_lanes=%u err=[%d,%d,%d,%d] fw_type=0x%04X fw_rev=0x%04X man=0x%04X dev=0x%04X",
	                hw_type, s_pd.preferred_lanes, err_ft, err_fr, err_mi, err_di,
	                fw_type, fw_rev, man_id, dev_id);

	/* Match Switch L4T bm92t_probe(): only require valid I2C response and fw_rev > 0x0644. */
	if (err_fr != 0 || fw_rev <= 0x0644u || fw_rev == 0xFFFFu)
	{
		dock_log_printf("PD: probe FAILED (err_fr=%d fw_rev=0x%04X)", err_fr, fw_rev);
		return false;
	}

	/* Configure VCONN enable GPIO (PK5) LOW before enabling 5V source rail. */
	PINMUX_AUX(PINMUX_AUX_GPIO_PK5) = PINMUX_PULL_DOWN;
	gpio_direction_output(GPIO_PORT_K, GPIO_PIN_5, GPIO_LOW);

	/* Disable source mode briefly during boot configuration. */
	_bm92t_set_source_mode(SPDSRC12_OFF);

	/* Enable 5V boost supply (v_vdd5v3) + VCONN GPIO; settle waits run non-blockingly in dock_pd_poll(). */
	regulator_5v_enable(REGULATOR_5V_DOCK_VCONN);
	s_pd.vconn_5v_on = true;
	gpio_write(GPIO_PORT_K, GPIO_PIN_5, GPIO_HIGH);

	s_pd.inited     = true;
	s_pd.first_init = true;
	s_pd.init_ts_ms = get_tmr_ms();
	_bm92t_set_state(ST_BOOT_WAIT_VCONN);
	return true;
}

void dock_pd_poll(void)
{
	if (!s_pd.inited)
		return;

	u32 poll_now = get_tmr_ms();
	if (s_pd.next_poll_ms && (s32)(poll_now - s_pd.next_poll_ms) < 0)
		return;

	/* Non-blocking post-init settle sequence (replaces 100-200 ms boot msleep stalls) */
	if (s_pd.state == ST_BOOT_WAIT_VCONN)
	{
		if ((s32)(poll_now - s_pd.state_ts_ms) < 40)
			return;

		u16 s1 = 0, dp_st = 0;
		if (!_bm92t_read_u16(REG_STATUS1, &s1) &&
		    !_bm92t_read_u16(REG_DP_STATUS, &dp_st))
		{
			dock_log_printf("PD: pre-reset s1=0x%04X dp_st=0x%04X plugged=%u dfp=%u cmd_ok=%u",
			                s1, dp_st, _is_plugged(s1) ? 1u : 0u,
			                _is_dfp(s1) ? 1u : 0u, _is_lastcmd_ok(s1) ? 1u : 0u);
			if (_is_plugged(s1) &&
			    (_is_dfp(s1) || (dp_st & DP_STATUS_DP_EN) || !_is_lastcmd_ok(s1)))
			{
				dock_log_printf("PD: triggering auto SYS_RESET (async)");
				_bm92t_send_cmd(CMD_SYS_RESET);
				_bm92t_set_state(ST_BOOT_WAIT_RESET);
				return;
			}
		}

		_bm92t_finish_boot_cfg();
		return;
	}
	else if (s_pd.state == ST_BOOT_WAIT_RESET)
	{
		if ((s32)(get_tmr_ms() - s_pd.state_ts_ms) < 100)
			return;
		u16 alert = 0;
		_bm92t_read_u16(REG_ALERT_STATUS, &alert);
		dock_log_printf("PD: post auto SYS_RESET alert=0x%04X", alert);
		_bm92t_finish_boot_cfg();
		return;
	}
	else if (s_pd.state == ST_BOOT_WAIT_SETTLE)
	{
		if ((s32)(get_tmr_ms() - s_pd.state_ts_ms) < 60)
			return;
		s_pd.init_ts_ms = get_tmr_ms();
		_bm92t_set_state(ST_INIT);
	}
	else if (s_pd.state == ST_DP_ENTER_WAIT)
	{
		if ((s32)(get_tmr_ms() - s_pd.state_ts_ms) < 100)
			return;
		_bm92t_set_state(ST_DP_DISCOVER_MODE);
	}

	u16 alert = 0, s1 = 0, s2 = 0, dp_st = 0;
	if (_bm92t_read_u16(REG_ALERT_STATUS, &alert) ||
	    _bm92t_read_u16(REG_STATUS1, &s1) ||
	    _bm92t_read_u16(REG_STATUS2, &s2) ||
	    _bm92t_read_u16(REG_DP_STATUS, &dp_st))
	{
		s_pd.i2c_err_streak++;
		if (s_pd.i2c_err_streak <= 2u || (s_pd.i2c_err_streak % 5u) == 0u)
			_i2c1_recover_bus();

		u32 backoff = 100u;
		if (s_pd.i2c_err_streak >= 6u)      backoff = 1000u;
		else if (s_pd.i2c_err_streak >= 4u) backoff = 500u;
		else if (s_pd.i2c_err_streak >= 2u) backoff = 250u;

		u32 err_now = get_tmr_ms();
		s_pd.next_poll_ms = err_now + backoff;
		if (err_now - s_pd.last_pdo_try_ms >= 1000u)
		{
			s_pd.last_pdo_try_ms = err_now;
			dock_log_printf("PD: poll I2C read error (streak=%u backoff=%ums)",
			                s_pd.i2c_err_streak, backoff);
		}
		return;
	}
	s_pd.i2c_err_streak = 0;
	s_pd.next_poll_ms   = 0;

	/* Ignore spurious pure DP event bit without blocking state machine or watchdog. */
	alert &= (u16)~ALERT_DP_EVENT;

	if (alert || !s_pd.have_prev_regs ||
	    s1 != s_pd.prev_s1 || s2 != s_pd.prev_s2 || dp_st != s_pd.prev_dp_st)
	{
#if DOCK_DEBUG_LOG_ENABLE
		dock_log_printf("PD: poll st=%s alert=0x%04X s1=0x%04X s2=0x%04X dp=0x%04X",
		                s_state_names[s_pd.state], alert, s1, s2, dp_st);
#endif
		s_pd.have_prev_regs = true;
		s_pd.prev_s1 = s1;
		s_pd.prev_s2 = s2;
		s_pd.prev_dp_st = dp_st;
	}

	s_pd.plugged = _is_plugged(s1);

	/* Internal BM92T36 fault recovery. */
	if (s1 & STATUS1_FAULT_MASK)
	{
		dock_log_printf("PD: FAULT in s1=0x%04X alert=0x%04X", s1, alert);
		s_pd.dp_ready = false;
		s_pd.is_nintendo_dock = false;
		_bm92t_set_state(ST_INIT);
		if (s_pd.plugged || (alert & ALERT_SNK_FAULT) || alert == 0)
		{
			_bm92t_system_reset_auto(true);
			s_pd.sys_reset_pending = true;
		}
		return;
	}

	if (s_pd.sys_reset_pending)
	{
		s_pd.sys_reset_pending = false;
		msleep(100);
		_bm92t_enable_ocp();
		_bm92t_set_source_mode(SPDSRC12_ON);
	}

	if (alert & ALERT_SRC_FAULT)
	{
		dock_log_printf("PD: ALERT_SRC_FAULT -> CMD_PD_HARD_RST");
		_bm92t_send_cmd(CMD_PD_HARD_RST);
		s_pd.dp_ready = false;
		s_pd.is_nintendo_dock = false;
		_bm92t_set_state(ST_INIT);
		return;
	}

	/* Handle physical unplug (either via ALERT_PLUGPULL or status bit dropping). */
	if (!s_pd.plugged)
	{
		if (s_pd.state != ST_INIT || s_pd.dp_ready)
		{
			dock_log_printf("PD: unplugged -> reset state");
			s_pd.dp_ready = false;
			s_pd.is_nintendo_dock = false;
			_bm92t_set_state(ST_INIT);
		}
		return;
	}

	if (alert & ALERT_PLUGPULL)
	{
		if ((s1 & STATUS1_SRC_MODE) && (s2 & STATUS2_OTG_INSERT))
			return;
		if ((alert & ALERT_CONTRACT) && !s_pd.first_init)
		{
			if (!(alert & ALERT_PDO))
				msleep(300);
		}
		else if (!s_pd.first_init)
		{
			/* Simple plug event; wait for ALERT_CONTRACT on next poll. */
			return;
		}
	}

	u8 vdm[29];
	u32 now = get_tmr_ms();

	/* Watchdog: if stuck in a transient negotiation state > 2.5s, reset to ST_INIT. */
	if (s_pd.state != ST_INIT &&
	    s_pd.state != ST_ND_HANDLED &&
	    s_pd.state != ST_NORMAL_HANDLED &&
	    (now - s_pd.state_ts_ms) > 2500u)
	{
#if DOCK_DEBUG_LOG_ENABLE
		dock_log_printf("PD: WATCHDOG timeout in %s (s1=0x%04X dp=0x%04X)",
		                s_state_names[s_pd.state], s1, dp_st);
#endif
		s_pd.dp_ready = false;
		_bm92t_set_state(ST_INIT);
		s_pd.first_init = true;
		s_pd.init_ts_ms = now;
		return;
	}

	switch (s_pd.state)
	{
	case ST_INIT:
		if (alert & ALERT_SRC_PLUGIN)
		{
			s_pd.first_init = false;
			if (_is_dfp(s1))
			{
				s_pd.is_nintendo_dock = false;
				_bm92t_send_vdm(s_vdm_discover_id, sizeof(s_vdm_discover_id));
				_bm92t_set_state(ST_VDM_DISC_ID_SENT);
			}
			break;
		}

		if ((s1 & STATUS1_SRC_MODE) && (s2 & STATUS2_OTG_INSERT))
		{
			s_pd.first_init = false;
			break;
		}

		/*
		 * Trigger PDO negotiation on ALERT_CONTRACT, or on first_init when
		 * already plugged in Sink mode (booted inside the Dock).
		 * Cap first_init window to 3s so plain 5V non-PD chargers stay idle.
		 */
		if (s_pd.first_init && (now - s_pd.init_ts_ms) > 3000u)
			s_pd.first_init = false;

		if ((alert & ALERT_CONTRACT) ||
		    (s_pd.first_init && (s1 & STATUS1_SPDSNK) && (now - s_pd.last_pdo_try_ms >= 150u)))
		{
			s_pd.last_pdo_try_ms = now;
			if ((alert & ALERT_PLUGPULL) && (alert & ALERT_CONTRACT) && !(alert & ALERT_PDO))
				msleep(300);

			if (!_bm92t_check_pdo())
				break;

			s_pd.first_init = false;
			if (_bm92t_send_rdo())
			{
				_bm92t_set_state(ST_NEW_PDO);
				msleep(20);
			}
		}
		break;

	case ST_NEW_PDO:
		if (alert & ALERT_CONTRACT)
		{
			if (_bm92t_send_cmd(CMD_PS_RDY) == 0)
				_bm92t_set_state(ST_PS_RDY_SENT);
		}
		break;

	case ST_PS_RDY_SENT:
		if (alert & ALERT_CMD_DONE)
		{
			if (_is_ufp(s1))
			{
				if (!s_pd.drd_support)
				{
					_bm92t_set_state(ST_NORMAL_HANDLED);
					break;
				}
				if (_bm92t_send_cmd(CMD_DR_SWAP) == 0)
					_bm92t_set_state(ST_DR_SWAP_SENT);
			}
			else if (_is_dfp(s1))
			{
				if (_bm92t_send_vdm(s_vdm_discover_id, sizeof(s_vdm_discover_id)) == 0)
					_bm92t_set_state(ST_VDM_DISC_ID_SENT);
			}
		}
		break;

	case ST_DR_SWAP_SENT:
		if ((alert & ALERT_CMD_DONE) && _is_lastcmd_ok(s1) && _is_dfp(s1))
		{
			if (_bm92t_send_vdm(s_vdm_discover_id, sizeof(s_vdm_discover_id)) == 0)
				_bm92t_set_state(ST_VDM_DISC_ID_SENT);
		}
		break;

	case ST_VDM_DISC_ID_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_DISC_ID);
		}
		break;

	case ST_VDM_ACCEPT_DISC_ID:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			if (_bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm)))
			{
				_bm92t_set_state(ST_INIT);
				break;
			}

			vd_object_t vdo;
			memcpy(&vdo, &vdm[5], sizeof(vdo));
			dock_log_hex("PD: DISC_ID VDM:", vdm, 21u);
			dock_log_printf("PD: VDO type=%u vid=0x%04X pid=0x%04X modal=%u",
			                (u32)vdo.type, (u32)vdo.vid, (u32)vdo.pid, (u32)vdo.modal);

			if (vdo.type == VDO_ID_TYPE_ALTERNATE &&
			    vdo.vid == VID_NINTENDO &&
			    vdo.pid == PID_NIN_DOCK)
			{
				s_pd.is_nintendo_dock = true;
				if (_bm92t_send_vdm(s_vdm_enter_nin_alt, sizeof(s_vdm_enter_nin_alt)) == 0)
					_bm92t_set_state(ST_VDM_ENTER_ND_SENT);
			}
			else
			{
				s_pd.is_nintendo_dock = false;
				if (_bm92t_send_vdm(s_vdm_discover_svid, sizeof(s_vdm_discover_svid)) == 0)
					_bm92t_set_state(ST_VDM_DISC_SVID_SENT);
			}
		}
		break;

	case ST_VDM_DISC_SVID_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_DISC_SVID);
		}
		break;

	case ST_VDM_ACCEPT_DISC_SVID:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			int r = _bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm));
			dock_log_hex("PD: DISC_SVID VDM:", vdm, 13u);
			if (!r && vdm[1] == (VDM_ACK | VDM_CMD_DISC_SVID))
			{
				if (_bm92t_send_vdm(s_vdm_discover_mode, sizeof(s_vdm_discover_mode)) == 0)
					_bm92t_set_state(ST_VDM_DISC_MODE_SENT);
			}
			else
			{
				dock_log_printf("PD: DISC_SVID rejected r=%d", r);
				_bm92t_set_state(ST_NORMAL_HANDLED);
			}
		}
		break;

	case ST_VDM_DISC_MODE_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_DISC_MODE);
		}
		break;

	case ST_VDM_ACCEPT_DISC_MODE:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			int r = _bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm));
			dock_log_hex("PD: DISC_MODE VDM:", vdm, 13u);
			if (!r &&
			    vdm[0] > 4u &&
			    vdm[1] == (VDM_ACK | VDM_CMD_DISC_MODE) &&
			    vdm[2] == VDM_STRUCTURED &&
			    vdm[3] == 0x01u && vdm[4] == 0xFFu &&
			    (vdm[5] & VDO_DP_UFP_D) &&
			    (vdm[5] & VDO_DP_SUPPORT))
			{
				if (_bm92t_send_cmd(CMD_DP_ENTER_MODE) == 0)
					_bm92t_set_state(ST_DP_ENTER_WAIT);
			}
			else
			{
				dock_log_printf("PD: DISC_MODE no DP UFP_D r=%d", r);
				_bm92t_set_state(ST_NORMAL_HANDLED);
			}
		}
		break;

	case ST_VDM_ENTER_ND_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_ENTER_ND);
		}
		break;

	case ST_VDM_ACCEPT_ENTER_ND:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			int r = _bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm));
			dock_log_hex("PD: ENTER_ND VDM:", vdm, 9u);
			if (!r &&
			    vdm[1] == (VDM_ACK | VDM_CMD_ENTER_MODE) &&
			    vdm[2] == (VDM_STRUCTURED | 1u) &&
			    vdm[3] == 0x7Eu && vdm[4] == 0x05u)
			{
				if (_bm92t_send_cmd(CMD_DP_ENTER_MODE) == 0)
					_bm92t_set_state(ST_DP_ENTER_WAIT);
			}
			else
			{
				dock_log_printf("PD: ENTER_ND failed r=%d", r);
				_bm92t_set_state(ST_INIT);
			}
		}
		break;

	case ST_DP_DISCOVER_MODE:
		if (alert & ALERT_CMD_DONE)
		{
			if (_bm92t_handle_dp_config_and_hpd())
				_bm92t_set_state(ST_DP_CFG_START_HPD_SENT);
			else
				_bm92t_set_state(ST_INIT);
		}
		break;

	case ST_DP_CFG_START_HPD_SENT:
		if (alert & ALERT_CMD_DONE)
		{
			if (_is_lastcmd_ok(s1))
			{
				/* BM92T36 has routed DP mux (PI3USB30532) and started HPD forwarding! */
				s_pd.dp_ready = true;
				dock_log_printf("PD: DP ALT-MODE READY! lanes=%u nin_dock=%u dp_st=0x%04X",
				                s_pd.active_lanes, s_pd.is_nintendo_dock ? 1u : 0u, dp_st);
				if (s_pd.is_nintendo_dock)
				{
					_bm92t_send_vdm(s_vdm_nd_query_dev, sizeof(s_vdm_nd_query_dev));
					_bm92t_set_state(ST_VDM_ND_QUERY_SENT);
				}
				else
				{
					_bm92t_set_state(ST_NORMAL_HANDLED);
				}
			}
			else
			{
				dock_log_printf("PD: CMD_DP_CFG_AND_START_HPD FAILED s1=0x%04X", s1);
				_bm92t_set_state(ST_INIT);
			}
		}
		break;

	case ST_VDM_ND_QUERY_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_ND_QUERY);
		}
		break;

	case ST_VDM_ACCEPT_ND_QUERY:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			(void)_bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm));

			/* Turn on official Nintendo Dock green status LED (solid). */
			_bm92t_send_nd_led(128, 0, 0, 64);
			_bm92t_set_state(ST_VDM_ND_LED_SENT);
		}
		break;

	case ST_VDM_ND_LED_SENT:
		if (alert & ALERT_VDM_RECEIVED)
		{
			if (_bm92t_send_cmd(CMD_ACCEPT_VDM) == 0)
				_bm92t_set_state(ST_VDM_ACCEPT_ND_LED);
		}
		break;

	case ST_VDM_ACCEPT_ND_LED:
		if (alert & ALERT_CMD_DONE)
		{
			memset(vdm, 0, sizeof(vdm));
			(void)_bm92t_read_reg(REG_INCOMING_VDM, vdm, sizeof(vdm));
			_bm92t_set_state(ST_ND_HANDLED);
		}
		break;

	case ST_ND_HANDLED:
	case ST_NORMAL_HANDLED:
	default:
		break;
	}
}

bool dock_pd_is_plugged(void)
{
	return s_pd.inited && s_pd.plugged;
}

bool dock_pd_is_dp_ready(void)
{
	return s_pd.inited && s_pd.plugged && s_pd.dp_ready;
}

u32 dock_pd_get_lanes(void)
{
	return s_pd.active_lanes ? s_pd.active_lanes : 2u;
}

bool dock_pd_is_nintendo_dock(void)
{
	return s_pd.inited && s_pd.plugged && s_pd.is_nintendo_dock;
}

void dock_pd_shutdown(void)
{
	if (!s_pd.inited)
		return;

	/* Turn off Dock green LED gently if active. */
	if (s_pd.is_nintendo_dock && s_pd.plugged && s_pd.state == ST_ND_HANDLED)
	{
		_bm92t_send_nd_led(0, 0, 0, 128);
		msleep(25);
		u16 alert = 0;
		if (!_bm92t_read_u16(REG_ALERT_STATUS, &alert) && (alert & ALERT_VDM_RECEIVED))
		{
			_bm92t_send_cmd(CMD_ACCEPT_VDM);
			msleep(15);
		}
	}

	/* Exit DP Alt-Mode and stop HPD so next OS (HOS / Atmosphere / Hekate) gets a clean state. */
	if (s_pd.dp_ready && s_pd.plugged)
	{
		_bm92t_send_cmd(CMD_STOP_HPD_EXIT_DP);
		msleep(30);
	}

	_bm92t_set_dp_alerts(false);
	_bm92t_set_source_mode(SPDSRC12_OFF);

	gpio_write(GPIO_PORT_K, GPIO_PIN_5, GPIO_LOW);
	if (s_pd.vconn_5v_on)
	{
		regulator_5v_disable(REGULATOR_5V_DOCK_VCONN);
		s_pd.vconn_5v_on = false;
	}

	s_pd.dp_ready = false;
	s_pd.inited = false;
}
