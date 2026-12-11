/*
 * StratosNX-CFW Bootloader - Bare-Metal Tegra210 / Tegra210B01 DisplayPort Driver
 *
 * Drives DISPLAY_B (Head 1) -> SOR1 -> DPAUX1 -> USB-C DP Alt-Mode -> Switch Dock HDMI
 * at CEA-861 1280x720p @ 60.00 Hz (74.250 MHz, 24bpp RGB, positive H/V sync).
 * Scans directly from NYX_FB2_ADDRESS (1280x720 X8R8G8B8 landscape framebuffer).
 *
 * Verified against NVIDIA Tegra210/T210B01 L4T sor.c / dp.c / dp_lt.c / dpaux.c
 * and Nintendo Switch Erista/Mariko/Aula device trees.
 */
#include <string.h>

#include <display/di.h>
#include <memory_map.h>
#include <power/max7762x.h>
#include <soc/clock.h>
#include <soc/fuse.h>
#include <soc/gpio.h>
#include <soc/hw_init.h>
#include <soc/pinmux.h>
#include <soc/pmc.h>
#include <soc/t210.h>
#include <soc/timer.h>
#include <utils/types.h>
#include <utils/util.h>

#include "dock_log.h"
#include "dp_dock.h"

/* =========================================================================
 * Clock & PLL Register Offsets (Tegra210 / Tegra210B01 CAR)
 * ========================================================================= */
#define CLK_RST_CONTROLLER_CLK_SOURCE_DISP2    0x13Cu
#define CLK_RST_CONTROLLER_PLLD2_BASE          0x4B8u
#define CLK_RST_CONTROLLER_PLLD2_MISC          0x4BCu
#define CLK_RST_CONTROLLER_PLLD2_SS_CFG        0x570u
#define CLK_RST_CONTROLLER_PLLD2_SS_CTRL1      0x574u
#define CLK_RST_CONTROLLER_PLLD2_SS_CTRL2      0x578u
#define CLK_RST_CONTROLLER_PLLDP_BASE          0x590u
#define CLK_RST_CONTROLLER_PLLDP_MISC          0x594u
#define CLK_RST_CONTROLLER_PLLDP_SS_CFG        0x598u
#define CLK_RST_CONTROLLER_PLLDP_SS_CTRL1      0x59Cu
#define CLK_RST_CONTROLLER_PLLDP_SS_CTRL2      0x5A0u

#define PLL_BASE_IDDQ                          BIT(18)

/* Pinmux offset for hdmi_int_dp_hpd_pcc1 */
#define PINMUX_AUX_HDMI_INT_DP_HPD             0x19Cu

/* PMC IO DPD bit for SOR1 (TEGRA_IO_PAD_HDMI in APBDEV_PMC_IO_DPD_REQ/STATUS) */
#define PMC_IO_DPD_HDMI_BIT                    BIT(28)

/* =========================================================================
 * DPAUX1 Register Word Indices (MMIO byte offset = reg << 2)
 * ========================================================================= */
#define DPAUX_INTR_EN_AUX                      0x01u
#define DPAUX_INTR_AUX                         0x05u
#define DPAUX_DP_AUXDATA_WRITE_W(i)            (0x09u + 4u * (i))
#define DPAUX_DP_AUXDATA_READ_W(i)             (0x19u + 4u * (i))
#define DPAUX_DP_AUXADDR                       0x29u
#define DPAUX_DP_AUXCTL                        0x2Du
#define  DPAUX_AUXCTL_CMDLEN_MASK              0x000000FFu
#define  DPAUX_AUXCTL_ADDR_ONLY                BIT(8)
#define  DPAUX_AUXCTL_CMD_MASK                 (0xFu << 12)
#define  DPAUX_AUXCTL_CMD_AUXWR                (8u << 12)
#define  DPAUX_AUXCTL_CMD_AUXRD                (9u << 12)
#define  DPAUX_AUXCTL_TRANSACTREQ              BIT(16)
#define  DPAUX_AUXCTL_RST                      BIT(31)
#define DPAUX_DP_AUXSTAT                       0x31u
#define  DPAUX_AUXSTAT_REPLY_M_MASK            0x000000FFu
#define  DPAUX_AUXSTAT_TIMEOUT_ERR             BIT(8)
#define  DPAUX_AUXSTAT_RX_ERR                  BIT(9)
#define  DPAUX_AUXSTAT_SINKSTAT_ERR            BIT(10)
#define  DPAUX_AUXSTAT_NO_STOP_ERR             BIT(11)
#define  DPAUX_AUXSTAT_REPLYTYPE_MASK          (0xFu << 16)
#define  DPAUX_AUXSTAT_REPLYTYPE_ACK           (0u << 16)
#define  DPAUX_AUXSTAT_REPLYTYPE_DEFER         (2u << 16)
#define  DPAUX_AUXSTAT_REPLYTYPE_I2CDEFER      (8u << 16)
#define  DPAUX_AUXSTAT_HPD_PLUGGED             BIT(28)
#define DPAUX_HPD_CONFIG                       0x3Du
#define DPAUX_HPD_IRQ_CONFIG                   0x41u
#define DPAUX_HYBRID_PADCTL                    0x49u
#define DPAUX_HYBRID_SPARE                     0x4Du

/* =========================================================================
 * SOR1 Register Word Indices (MMIO byte offset = reg << 2)
 * ========================================================================= */
#define NV_SOR_SUPER_STATE0                    0x01u
#define NV_SOR_SUPER_STATE1                    0x02u
#define  SOR_SS1_HEAD_SLEEP                    0u
#define  SOR_SS1_HEAD_AWAKE                    2u
#define  SOR_SS1_ORMODE_SAFE                   (0u << 2)
#define  SOR_SS1_ORMODE_NORMAL                 (1u << 2)
#define  SOR_SS1_ATTACHED_NO                   (0u << 3)
#define  SOR_SS1_ATTACHED_YES                  (1u << 3)
#define NV_SOR_STATE0                          0x03u
#define NV_SOR_STATE1                          0x04u
#define  SOR_S1_OWNER_NONE                     0u
#define  SOR_S1_OWNER_HEAD1                    2u
#define  SOR_S1_SUBOWNER_NONE                  (0u << 4)
#define  SOR_S1_CRCMODE_COMPLETE               (1u << 6)
#define  SOR_S1_PROTO_LVDS                     (0u << 8)
#define  SOR_S1_PROTO_DP_A                     (8u << 8)
#define  SOR_S1_HSYNC_POS                      (0u << 12)
#define  SOR_S1_VSYNC_POS                      (0u << 13)
#define  SOR_S1_BPP_24_444                     (5u << 17)
#define NV_HEAD_STATE0(i)                      (0x05u + (i))
#define NV_HEAD_STATE1(i)                      (0x07u + (i))
#define NV_HEAD_STATE2(i)                      (0x09u + (i))
#define NV_HEAD_STATE3(i)                      (0x0Bu + (i))
#define NV_HEAD_STATE4(i)                      (0x0Du + (i))
#define NV_HEAD_STATE5(i)                      (0x0Fu + (i))
#define NV_SOR_CLK_CNTRL                       0x13u
#define  SOR_CLK_SEL_MASK                      0x3u
#define  SOR_CLK_SEL_DIFF_DPCLK                0x3u
#define  SOR_CLK_LINK_SPEED_SHIFT              2u
#define  SOR_CLK_LINK_SPEED_MASK               (0x1Fu << 2)
#define NV_SOR_PWR                             0x15u
#define  SOR_PWR_NORMAL_STATE_PD               0u
#define  SOR_PWR_NORMAL_STATE_PU               BIT(0)
#define  SOR_PWR_MODE_MASK                     BIT(28)
#define  SOR_PWR_MODE_SAFE                     BIT(28)
#define  SOR_PWR_SETTING_NEW_TRIGGER           BIT(31)
#define NV_SOR_TEST                            0x16u
#define  SOR_TEST_HEAD_OPMODE_MASK             (0x3u << 8)
#define  SOR_TEST_HEAD_OPMODE_SLEEP            (0u << 8)
#define  SOR_TEST_HEAD_OPMODE_AWAKE            (2u << 8)
#define  SOR_TEST_ATTACHED_MASK                BIT(10)
#define  SOR_TEST_ATTACHED_FALSE               0u
#define  SOR_TEST_ATTACHED_TRUE                BIT(10)
#define NV_SOR_PLL0                            0x17u
#define  SOR_PLL0_PWR_MASK                     BIT(0)
#define  SOR_PLL0_PWR_ON                       0u
#define  SOR_PLL0_PWR_OFF                      BIT(0)
#define  SOR_PLL0_VCOPD_MASK                   BIT(2)
#define  SOR_PLL0_VCOPD_RESCIND                0u
#define  SOR_PLL0_VCOPD_ASSERT                 BIT(2)
#define NV_SOR_PLL1                            0x18u
#define  SOR_PLL1_TMDS_TERM_EN                 BIT(8)
#define  SOR_PLL1_TMDS_TERMADJ_SHIFT           9u
#define  SOR_PLL1_TMDS_TERMADJ_MASK            (0xFu << 9)
#define  SOR_PLL1_TERM_COMPOUT_HIGH            BIT(15)
#define NV_SOR_PLL2                            0x19u
#define  SOR_PLL2_AUX1_MASK                    BIT(17)
#define  SOR_PLL2_AUX1_OVERRIDE                BIT(17)
#define  SOR_PLL2_AUX2_MASK                    BIT(18)
#define  SOR_PLL2_AUX2_OVERRIDE_PD             0u
#define  SOR_PLL2_AUX6_BG_PD_MASK              BIT(22)
#define  SOR_PLL2_AUX6_BG_PD_DIS               0u
#define  SOR_PLL2_AUX6_BG_PD_EN                BIT(22)
#define  SOR_PLL2_AUX7_PORT_PD_MASK            BIT(23)
#define  SOR_PLL2_AUX7_PORT_PD_DIS             0u
#define  SOR_PLL2_AUX7_PORT_PD_EN              BIT(23)
#define  SOR_PLL2_AUX8_CAPPD_MASK              BIT(24)
#define  SOR_PLL2_AUX8_CAPPD_DIS               0u
#define  SOR_PLL2_AUX8_CAPPD_EN                BIT(24)
#define NV_SOR_PLL3                            0x1Au
#define NV_SOR_CSTM                            0x1Bu
#define  SOR_CSTM_LVDS_EN                      BIT(16)
#define  SOR_CSTM_ROTCLK_MASK                  (0xFu << 24)
#define  SOR_CSTM_ROTCLK_SHIFT                 24u
#define NV_SOR_LVDS                            0x1Cu
#define NV_SOR_LANE_SEQ_CTL                    0x21u
#define  SOR_LANE_SEQ_DELAY_SHIFT              12u
#define  SOR_LANE_SEQ_STATE_PU                 (0u << 16)
#define  SOR_LANE_SEQ_STATE_PD                 (1u << 16)
#define  SOR_LANE_SEQ_DOWN                     (1u << 20)
#define  SOR_LANE_SEQ_BUSY                     BIT(28)
#define  SOR_LANE_SEQ_TRIGGER                  BIT(31)
#define NV_SOR_PWM_DIV                         0x32u
#define NV_SOR_PWM_CTL                         0x33u
#define  SOR_PWM_CTL_TRIGGER                   BIT(31)
#define NV_SOR_XBAR_CTRL                       0x4Au
#define NV_SOR_XBAR_POL                        0x4Bu
#define NV_SOR_DP_LINKCTL0                     0x4Cu
#define  SOR_LINKCTL_ENABLE                    BIT(0)
#define  SOR_LINKCTL_TUSIZE_SHIFT              2u
#define  SOR_LINKCTL_TUSIZE_MASK               (0x7Fu << 2)
#define  SOR_LINKCTL_ENHANCEDFRAME             BIT(14)
#define  SOR_LINKCTL_LANECOUNT_MASK            (0x1Fu << 16)
#define  SOR_LINKCTL_LANECOUNT_1               (1u << 16)
#define  SOR_LINKCTL_LANECOUNT_2               (3u << 16)
#define  SOR_LINKCTL_LANECOUNT_4               (15u << 16)
#define NV_SOR_DC0                             0x4Eu
#define NV_SOR_PR0                             0x52u
#define NV_SOR_POSTCURSOR0                     0x56u
#define NV_SOR_DP_CONFIG0                      0x58u
#define  SOR_DPCFG_WATERMARK_MASK              0x3Fu
#define  SOR_DPCFG_ACTIVESYM_CNT_SHIFT         8u
#define  SOR_DPCFG_ACTIVESYM_CNT_MASK          (0x7Fu << 8)
#define  SOR_DPCFG_ACTIVESYM_FRAC_SHIFT        16u
#define  SOR_DPCFG_ACTIVESYM_FRAC_MASK         (0xFu << 16)
#define  SOR_DPCFG_ACTIVESYM_POL_POS           BIT(24)
#define  SOR_DPCFG_ACTIVESYM_CNTL_EN           BIT(26)
#define  SOR_DPCFG_IDLE_BEFORE_ATTACH          BIT(28)
#define  SOR_DPCFG_RD_RESET_NEG                BIT(31)
#define NV_SOR_DP_PADCTL0                      0x5Cu
#define  SOR_PADCTL_PD_TXD_2_NO                BIT(0) /* DP Lane 2 */
#define  SOR_PADCTL_PD_TXD_1_NO                BIT(1) /* DP Lane 1 */
#define  SOR_PADCTL_PD_TXD_0_NO                BIT(2) /* DP Lane 0 */
#define  SOR_PADCTL_PD_TXD_3_NO                BIT(3) /* DP Lane 3 */
#define  SOR_PADCTL_PD_TXD_MASK                0xFu
#define  SOR_PADCTL_COMODE_SHIFT               4u
#define  SOR_PADCTL_COMODE_MASK                (0xFu << 4)
#define  SOR_PADCTL_TX_PU_VAL_SHIFT            8u
#define  SOR_PADCTL_TX_PU_VAL_MASK             (0xFFu << 8)
#define  SOR_PADCTL_TX_PU_EN                   BIT(22)
#define  SOR_PADCTL_PAD_CAL_PD                 BIT(23)
#define NV_SOR_DP_SPARE0                       0x60u
#define  SOR_SPARE_SEQ_ENABLE                  BIT(0)
#define  SOR_SPARE_PANEL_INTERNAL              BIT(1)
#define  SOR_SPARE_MACRO_SORCLK                BIT(2)
#define NV_SOR_DP_AUDIO_HBLANK_SYM             0x63u
#define NV_SOR_DP_AUDIO_VBLANK_SYM             0x64u
#define NV_SOR_DP_TPG                          0x6Du
#define NV_SOR_T210B01_PLL4                    0x72u /* byte 0x1C8 */
#define NV_SOR_T210B01_PADCTL2                 0x73u /* byte 0x1CC */

/* =========================================================================
 * DPCD Register Addresses & Constants (DisplayPort 1.2)
 * ========================================================================= */
#define DPCD_REV                               0x00000u
#define DPCD_MAX_LINK_RATE                     0x00001u
#define DPCD_MAX_LANE_COUNT                    0x00002u
#define  DPCD_MAX_LANE_COUNT_MASK              0x1Fu
#define  DPCD_TPS3_SUPPORTED                   BIT(6)
#define  DPCD_ENHANCED_FRAME_CAP               BIT(7)
#define DPCD_MAX_DOWNSPREAD                    0x00003u
#define DPCD_EDP_CONFIG_CAP                    0x0000Du
#define  DPCD_ASSR_CAP                         BIT(0)
#define DPCD_TRAINING_AUX_RD_INTERVAL          0x0000Eu
#define  DPCD_AUX_RD_INTERVAL_MASK             0x7Fu
#define DPCD_LINK_BW_SET                       0x00100u
#define DPCD_LANE_COUNT_SET                    0x00101u
#define  DPCD_LANE_COUNT_ENHANCED_FRAME_EN     BIT(7)
#define DPCD_TRAINING_PATTERN_SET              0x00102u
#define  DPCD_TP_NONE                          0x00u
#define  DPCD_TP_1                             0x21u /* TPS1 + scramble disable */
#define  DPCD_TP_2                             0x22u /* TPS2 + scramble disable */
#define  DPCD_TP_3                             0x23u /* TPS3 + scramble disable */
#define DPCD_TRAINING_LANE0_SET                0x00103u
#define DPCD_DOWNSPREAD_CTRL                   0x00107u
#define DPCD_MAIN_LINK_CHANNEL_CODING_SET      0x00108u
#define DPCD_EDP_CONFIG_SET                    0x0010Au
#define DPCD_TRAINING_LANE0_1_SET2             0x0010Fu
#define DPCD_LANE0_1_STATUS                    0x00202u
#define DPCD_LANE_ALIGN_STATUS_UPDATED         0x00204u
#define DPCD_ADJUST_REQUEST_LANE0_1            0x00206u
#define DPCD_ADJUST_REQUEST_POST_CURSOR2       0x0020Cu
#define DPCD_SOURCE_IEEE_OUI                   0x00300u
#define DPCD_SET_POWER                         0x00600u
#define  DPCD_SET_POWER_D0                     0x01u
#define  DPCD_SET_POWER_D3                     0x02u

#define DP_LINK_BW_RBR                         0x06u /* 1.62 Gbps */
#define DP_LINK_BW_HBR                         0x0Au /* 2.70 Gbps */

/* CEA-861 VIC 4: 1280x720p @ 60.00 Hz (74.250 MHz exact) */
#define MODE_PCLK_HZ                           74250000u
#define MODE_H_REF_TO_SYNC                     1u
#define MODE_H_SYNC_WIDTH                      40u
#define MODE_H_BACK_PORCH                      220u
#define MODE_H_ACTIVE                          1280u
#define MODE_H_FRONT_PORCH                     110u
#define MODE_H_TOTAL                           (MODE_H_SYNC_WIDTH + MODE_H_BACK_PORCH + MODE_H_ACTIVE + MODE_H_FRONT_PORCH) /* 1650 */

#define MODE_V_REF_TO_SYNC                     1u
#define MODE_V_SYNC_WIDTH                      5u
#define MODE_V_BACK_PORCH                      20u
#define MODE_V_ACTIVE                          720u
#define MODE_V_FRONT_PORCH                     5u
#define MODE_V_TOTAL                           (MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH + MODE_V_ACTIVE + MODE_V_FRONT_PORCH) /* 750 */

#define MODE_BPP                               24u

/* =========================================================================
 * Exact Nintendo Switch Link-Training Calibration Tables
 * Indexed by [pc2 (0..3)][idx (0..9)] where idx = vs_base[vs] + pe
 * ========================================================================= */
static const u8 s_vs_base[4] = { 0, 4, 7, 9 };

static const u8 s_lt_vs_t210[4][10] = {
	{ 0x13, 0x19, 0x1E, 0x28, 0x1E, 0x25, 0x2D, 0x28, 0x32, 0x3C },
	{ 0x12, 0x17, 0x1B, 0x25, 0x1C, 0x23, 0x2A, 0x25, 0x2F, 0x39 },
	{ 0x12, 0x16, 0x1A, 0x22, 0x1B, 0x20, 0x27, 0x24, 0x2D, 0x36 },
	{ 0x11, 0x14, 0x17, 0x1F, 0x19, 0x1E, 0x24, 0x22, 0x2A, 0x32 },
};

static const u8 s_lt_vs_t210b01[4][10] = {
	{ 0x13, 0x19, 0x1E, 0x28, 0x1E, 0x25, 0x2D, 0x28, 0x32, 0x39 },
	{ 0x12, 0x17, 0x1B, 0x25, 0x1C, 0x23, 0x2A, 0x25, 0x2F, 0x37 },
	{ 0x12, 0x16, 0x1A, 0x22, 0x1B, 0x20, 0x27, 0x24, 0x2D, 0x35 },
	{ 0x11, 0x14, 0x17, 0x1F, 0x19, 0x1E, 0x24, 0x22, 0x2A, 0x32 },
};

static const u8 s_lt_pe[4][10] = {
	{ 0x00, 0x08, 0x12, 0x24, 0x01, 0x0E, 0x1D, 0x01, 0x13, 0x00 },
	{ 0x00, 0x08, 0x12, 0x24, 0x00, 0x0E, 0x1D, 0x00, 0x13, 0x00 },
	{ 0x00, 0x08, 0x12, 0x24, 0x00, 0x0E, 0x1D, 0x00, 0x13, 0x00 },
	{ 0x00, 0x08, 0x12, 0x24, 0x00, 0x0E, 0x1D, 0x00, 0x13, 0x00 },
};

static const u8 s_lt_pc[4][10] = {
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0x02, 0x02, 0x04, 0x05, 0x02, 0x04, 0x05, 0x04, 0x05, 0x05 },
	{ 0x04, 0x05, 0x08, 0x0B, 0x05, 0x09, 0x0B, 0x08, 0x0A, 0x0B },
	{ 0x05, 0x09, 0x0B, 0x12, 0x09, 0x0D, 0x12, 0x0B, 0x0F, 0x12 },
};

static const u8 s_lt_tx_pu[4][10] = {
	{ 0x20, 0x30, 0x40, 0x60, 0x30, 0x40, 0x60, 0x40, 0x60, 0x60 },
	{ 0x20, 0x20, 0x30, 0x50, 0x30, 0x40, 0x50, 0x40, 0x50, 0x60 },
	{ 0x20, 0x20, 0x30, 0x40, 0x30, 0x30, 0x40, 0x40, 0x50, 0x60 },
	{ 0x20, 0x20, 0x20, 0x40, 0x30, 0x30, 0x40, 0x40, 0x40, 0x60 },
};

/*
 * Tegra210 / Tegra210B01 SOR1 uses xbar_ctrl = {2, 1, 0, 3, 4} (tegra210-soc-base.dtsi
 * and Linux tegra210_sor_lane_map = {0, 1, 2, 3}), so DP Lane 0..3 map linearly to
 * physical pad bytes 0..3 inside NV_SOR_DC0 / NV_SOR_PR0 / NV_SOR_POSTCURSOR0.
 */
static const u8 s_sor_lane_shift[4] = { 0u, 8u, 16u, 24u };

typedef struct _dp_link_cfg_t
{
	u8   link_bw;
	u8   lane_count;
	u8   max_link_bw;
	u8   max_lane_count;
	bool enhanced_framing;
	bool tps3_supported;
	bool assr_cap;
	u8   aux_rd_interval;
	u32  tu_size;
	u32  watermark;
	u32  active_count;
	u32  active_frac;
	u32  active_polarity;
	u32  hblank_sym;
	u32  vblank_sym;
} dp_link_cfg_t;

static struct
{
	bool          active;
	bool          hw_powered;
	bool          ldo8_on;
	bool          pad_powered;
	bool          sor_attached;
	bool          is_t210;
	dp_link_cfg_t cfg;
} s_dp;

/* =========================================================================
 * Low-level MMIO helpers
 * ========================================================================= */
static inline u32 _sor1_r(u32 reg)
{
	return SOR1(reg << 2u);
}

static inline void _sor1_w(u32 reg, u32 val)
{
	SOR1(reg << 2u) = val;
}

static inline void _sor1_mod(u32 reg, u32 mask, u32 val)
{
	_sor1_w(reg, (_sor1_r(reg) & ~mask) | (val & mask));
}

static inline u32 _dpaux1_r(u32 reg)
{
	return DPAUX1(reg << 2u);
}

static inline void _dpaux1_w(u32 reg, u32 val)
{
	DPAUX1(reg << 2u) = val;
}

static inline void _dpaux1_mod(u32 reg, u32 mask, u32 val)
{
	_dpaux1_w(reg, (_dpaux1_r(reg) & ~mask) | (val & mask));
}

static bool _sor1_poll(u32 reg, u32 mask, u32 exp_val, u32 timeout_ms)
{
	u32 deadline = get_tmr_ms() + timeout_ms;
	while (true)
	{
		if ((_sor1_r(reg) & mask) == exp_val)
			return true;
		if ((s32)(get_tmr_ms() - deadline) >= 0)
			return false;
		usleep(50);
	}
}

static bool _dpaux1_poll(u32 reg, u32 mask, u32 exp_val, u32 timeout_ms)
{
	u32 deadline = get_tmr_ms() + timeout_ms;
	while (true)
	{
		if ((_dpaux1_r(reg) & mask) == exp_val)
			return true;
		if ((s32)(get_tmr_ms() - deadline) >= 0)
			return false;
		usleep(50);
	}
}

/* =========================================================================
 * PMC Power-Gating, IO DPD, PLL_D2, PLL_DP & Clocks
 * ========================================================================= */
static void _pmc_remove_clamping(pmc_power_rail_t part)
{
	if (PMC(APBDEV_PMC_CLAMP_STATUS) & BIT(part))
	{
		PMC(APBDEV_PMC_REMOVE_CLAMPING_CMD) = BIT(part);
		u32 deadline = get_tmr_ms() + 10u;
		while ((PMC(APBDEV_PMC_CLAMP_STATUS) & BIT(part)) &&
		       (s32)(get_tmr_ms() - deadline) < 0)
			usleep(10);
		usleep(20);
	}
}

/*
 * Tegra210 TRM power-ungate sequence for DISB and SOR partitions:
 * 1) Hold module resets asserted
 * 2) Unpowergate PMC partitions
 * 3) Enable clocks while still in reset
 * 4) Remove PMC clamping
 */
static void _pmc_unpowergate_disb_sor(void)
{
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_L_SET) = BIT(CLK_L_DISP2);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_X_SET) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_Y_SET) = BIT(CLK_Y_DPAUX1);

	if (!(PMC(APBDEV_PMC_PWRGATE_STATUS) & BIT(POWER_RAIL_DISB)))
		pmc_domain_pwrgate_set(POWER_RAIL_DISB, 1);
	if (!(PMC(APBDEV_PMC_PWRGATE_STATUS) & BIT(POWER_RAIL_SOR)))
		pmc_domain_pwrgate_set(POWER_RAIL_SOR, 1);

	/* Enable clocks while resets are held */
	clock_enable_sor_safe();
	CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_SOR1) = 0u; /* sor_safe */
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_L_SET) = BIT(CLK_L_DISP2);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_SET) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_Y_SET) = BIT(CLK_Y_DPAUX1);
	usleep(20);

	_pmc_remove_clamping(POWER_RAIL_DISB);
	_pmc_remove_clamping(POWER_RAIL_SOR);
}

static void _sor1_io_set_dpd(bool power_up)
{
	if (power_up)
	{
		PMC(APBDEV_PMC_IO_DPD_REQ) = PMC_IO_DPD_REQ_DPD_OFF | PMC_IO_DPD_HDMI_BIT;
		u32 deadline = get_tmr_ms() + 10u;
		while ((PMC(APBDEV_PMC_IO_DPD_STATUS) & PMC_IO_DPD_HDMI_BIT) &&
		       (s32)(get_tmr_ms() - deadline) < 0)
			usleep(10);
	}
	else
	{
		PMC(APBDEV_PMC_IO_DPD_REQ) = PMC_IO_DPD_REQ_DPD_ON | PMC_IO_DPD_HDMI_BIT;
		u32 deadline = get_tmr_ms() + 10u;
		while (!(PMC(APBDEV_PMC_IO_DPD_STATUS) & PMC_IO_DPD_HDMI_BIT) &&
		       (s32)(get_tmr_ms() - deadline) < 0)
			usleep(10);
	}
}

/*
 * PLL_D2 -> exact 74.250000 MHz from 38.4 MHz oscillator:
 * DIVM=1, DIVN=30, DIVP_hw=11 (/16), SDM_DIN=0x0E00 (+3584/8192)
 * Fvco = 38.4 * (30.5 + 3584/8192) = 1188.000 MHz -> /16 = 74.250 MHz.
 */
static bool _pll_d2_enable_74250khz(void)
{
	u32 base = CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE);
	base &= ~PLL_BASE_ENABLE;
	base |= PLL_BASE_IDDQ;
	CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE) = base;
	usleep(5);

	CLOCK(CLK_RST_CONTROLLER_PLLD2_MISC)     = 0x40000020u; /* LOCK_ENABLE, CPCON */
	CLOCK(CLK_RST_CONTROLLER_PLLD2_SS_CFG)   = 0x90000000u; /* EN_SDM=1, EN_SSC=0 */
	CLOCK(CLK_RST_CONTROLLER_PLLD2_SS_CTRL1) = 0xF6E0F620u;
	CLOCK(CLK_RST_CONTROLLER_PLLD2_SS_CTRL2) = 0x00010E00u; /* SDM_DIN=0x0E00 */

	/* Clear IDDQ and program M=1, N=30, P=11 (/16) */
	base = (11u << 19) | (30u << 8) | 1u;
	CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE) = base;
	usleep(5);

	CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE) = base | PLL_BASE_ENABLE;

	u32 deadline = get_tmr_us() + 2000u;
	while (!(CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE) & PLL_BASE_LOCK))
	{
		if ((s32)(get_tmr_us() - deadline) >= 0)
			return false;
		usleep(5);
	}
	usleep(10);
	return true;
}

static void _pll_d2_disable(void)
{
	u32 base = CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE);
	base &= ~PLL_BASE_ENABLE;
	base |= PLL_BASE_IDDQ;
	CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE) = base;
}

/*
 * PLL_DP -> exact 270.000000 MHz from 38.4 MHz oscillator:
 * DIVM=1, DIVN=28, DIVP_hw=3 (/4), SDM_DIN=0xF400 (-3072/8192)
 * Fvco = 38.4 * (28.5 - 3072/8192) = 1080.000 MHz -> /4 = 270.000 MHz.
 */
static bool _pll_dp_enable_270mhz(void)
{
	u32 base = CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE);
	base &= ~PLL_BASE_ENABLE;
	base |= PLL_BASE_IDDQ;
	CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE) = base;
	usleep(5);

	CLOCK(CLK_RST_CONTROLLER_PLLDP_MISC)     = 0x40000020u; /* LOCK_ENABLE */
	CLOCK(CLK_RST_CONTROLLER_PLLDP_SS_CFG)   = 0x80000000u; /* EN_SDM=1, EN_SSC=0 */
	CLOCK(CLK_RST_CONTROLLER_PLLDP_SS_CTRL1) = 0xF400F0DAu;
	CLOCK(CLK_RST_CONTROLLER_PLLDP_SS_CTRL2) = 0x2004F400u; /* SDM_DIN=0xF400 */

	/* Clear IDDQ and program M=1, N=28, P=3 (/4) */
	base = (3u << 19) | (28u << 8) | 1u;
	CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE) = base;
	usleep(5);

	CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE) = base | PLL_BASE_ENABLE;

	u32 deadline = get_tmr_us() + 2000u;
	while (!(CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE) & PLL_BASE_LOCK))
	{
		if ((s32)(get_tmr_us() - deadline) >= 0)
			return false;
		usleep(5);
	}
	usleep(10);
	return true;
}

static void _pll_dp_disable(void)
{
	u32 base = CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE);
	base &= ~PLL_BASE_ENABLE;
	base |= PLL_BASE_IDDQ;
	CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE) = base;
}

/* Glitchless switch of CLK_SOURCE_SOR1 bits 15:14 (0 = sor_safe, 1 = sor1_brick) */
static void _sor1_set_clk_mux(u32 sel_bits_15_14)
{
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_CLR) = BIT(CLK_X_SOR1);
	usleep(2);
	u32 val = CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_SOR1);
	val = (val & ~(3u << 14)) | ((sel_bits_15_14 & 3u) << 14);
	CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_SOR1) = val;
	usleep(2);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_SET) = BIT(CLK_X_SOR1);
	usleep(5);
}

/* =========================================================================
 * DPAUX1 Transactions & DPCD Helpers
 * ========================================================================= */
static void _dpaux1_hw_init(void)
{
	/* Configure HPD pin (PCC1) in SFIO DP mode with input enabled. */
	PINMUX_AUX(PINMUX_AUX_HDMI_INT_DP_HPD) = PINMUX_INPUT_ENABLE | PINMUX_TRISTATE;
	gpio_config(GPIO_PORT_CC, GPIO_PIN_1, GPIO_MODE_SPIO);

	/* Enable sor_safe & DPAUX1 clock and pulse DPAUX1 reset. */
	clock_enable_sor_safe();
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_Y_SET) = BIT(CLK_Y_DPAUX1);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_Y_SET) = BIT(CLK_Y_DPAUX1);
	usleep(20);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_Y_CLR) = BIT(CLK_Y_DPAUX1);
	msleep(2);

	/* Mute interrupts, clear pending flags. */
	_dpaux1_w(DPAUX_INTR_EN_AUX, 0u);
	_dpaux1_w(DPAUX_INTR_AUX, 0xFFFFFFFFu);

	/* Configure hybrid pad for AUX mode + SoC-specific prod_c_dpaux_dp. */
	u32 padctl = _dpaux1_r(DPAUX_HYBRID_PADCTL);
	padctl &= ~(BIT(15) | BIT(14) | BIT(0) | 0x37FEu);
	padctl |= s_dp.is_t210 ? 0x24C2u : 0x23A2u;
	_dpaux1_w(DPAUX_HYBRID_PADCTL, padctl);
	_dpaux1_w(DPAUX_HYBRID_SPARE, 0u); /* Power up pad, 1.8V */

	/* Standard Tegra HPD debounce timers (250us plug / 2000us unplug / 250us IRQ). */
	_dpaux1_w(DPAUX_HPD_CONFIG, 250u | (2000u << 16));
	_dpaux1_w(DPAUX_HPD_IRQ_CONFIG, 250u);
	usleep(200);
}

static bool _dpaux1_is_hpd_high(void)
{
	return (_dpaux1_r(DPAUX_DP_AUXSTAT) & DPAUX_AUXSTAT_HPD_PLUGGED) != 0;
}

static bool _dpaux1_xfer(u32 cmd, u32 addr, u8 *data, u32 len)
{
	if (!data || len == 0 || len > 16u)
		return false;

	bool is_write = (cmd == DPAUX_AUXCTL_CMD_AUXWR);

	if (is_write)
	{
		u32 wbuf[4] = { 0, 0, 0, 0 };
		memcpy(wbuf, data, len);
		for (u32 i = 0; i < 4u; i++)
			_dpaux1_w(DPAUX_DP_AUXDATA_WRITE_W(i), wbuf[i]);
	}

	_dpaux1_w(DPAUX_DP_AUXADDR, addr);

	u32 ctl = _dpaux1_r(DPAUX_DP_AUXCTL);
	ctl &= ~(DPAUX_AUXCTL_CMD_MASK | DPAUX_AUXCTL_CMDLEN_MASK | DPAUX_AUXCTL_ADDR_ONLY);
	ctl |= cmd | ((len - 1u) & DPAUX_AUXCTL_CMDLEN_MASK);
	_dpaux1_w(DPAUX_DP_AUXCTL, ctl);

	u32 timeout_retries = 4u;
	u32 defer_retries   = 12u;

	while (true)
	{
		if (!_dpaux1_is_hpd_high())
		{
			dock_log_printf("DP: AUX abort HPD=0 cmd=0x%X addr=0x%X len=%u", cmd, addr, len);
			return false;
		}

		_dpaux1_w(DPAUX_DP_AUXCTL, ctl | DPAUX_AUXCTL_TRANSACTREQ);
		(void)_dpaux1_poll(DPAUX_DP_AUXCTL, DPAUX_AUXCTL_TRANSACTREQ, 0u, 40u);

		u32 st = _dpaux1_r(DPAUX_DP_AUXSTAT);

		if (st & (DPAUX_AUXSTAT_TIMEOUT_ERR | DPAUX_AUXSTAT_RX_ERR |
		          DPAUX_AUXSTAT_SINKSTAT_ERR | DPAUX_AUXSTAT_NO_STOP_ERR))
		{
			_dpaux1_w(DPAUX_DP_AUXSTAT, st);
			if (timeout_retries-- == 0)
			{
				dock_log_printf("DP: AUX err cmd=0x%X addr=0x%X len=%u st=0x%08X", cmd, addr, len, st);
				return false;
			}
			usleep(500);
			continue;
		}

		u32 rtype = st & DPAUX_AUXSTAT_REPLYTYPE_MASK;
		if (rtype == DPAUX_AUXSTAT_REPLYTYPE_DEFER ||
		    rtype == DPAUX_AUXSTAT_REPLYTYPE_I2CDEFER)
		{
			_dpaux1_w(DPAUX_DP_AUXSTAT, st);
			if (defer_retries-- == 0)
			{
				dock_log_printf("DP: AUX defer exhausted cmd=0x%X addr=0x%X st=0x%08X", cmd, addr, st);
				return false;
			}
			usleep(500);
			continue;
		}

		if (rtype != DPAUX_AUXSTAT_REPLYTYPE_ACK)
		{
			dock_log_printf("DP: AUX non-ACK cmd=0x%X addr=0x%X st=0x%08X", cmd, addr, st);
			return false;
		}

		if (!is_write)
		{
			u32 rbuf[4];
			for (u32 i = 0; i < 4u; i++)
				rbuf[i] = _dpaux1_r(DPAUX_DP_AUXDATA_READ_W(i));
			u32 got = st & DPAUX_AUXSTAT_REPLY_M_MASK;
			if (got > len)
				got = len;
			memcpy(data, rbuf, got);
		}
		return true;
	}
}

static bool _dpcd_read(u32 addr, u8 *val)
{
	return _dpaux1_xfer(DPAUX_AUXCTL_CMD_AUXRD, addr, val, 1u);
}

static bool _dpcd_read_buf(u32 addr, u8 *buf, u32 len)
{
	return _dpaux1_xfer(DPAUX_AUXCTL_CMD_AUXRD, addr, buf, len);
}

static bool _dpcd_write(u32 addr, u8 val)
{
	return _dpaux1_xfer(DPAUX_AUXCTL_CMD_AUXWR, addr, &val, 1u);
}

static bool _dpcd_write_buf(u32 addr, const u8 *buf, u32 len)
{
	u8 tmp[16];
	if (len > sizeof(tmp))
		return false;
	memcpy(tmp, buf, len);
	return _dpaux1_xfer(DPAUX_AUXCTL_CMD_AUXWR, addr, tmp, len);
}

/* =========================================================================
 * SOR1 Configuration, Pad Power, TU Calculation & Link Training
 * ========================================================================= */
static inline void _sor1_update(void)
{
	_sor1_w(NV_SOR_STATE0, 0u);
	_sor1_w(NV_SOR_STATE0, 1u);
	_sor1_w(NV_SOR_STATE0, 0u);
}

static inline void _sor1_super_update(void)
{
	_sor1_w(NV_SOR_SUPER_STATE0, 0u);
	_sor1_w(NV_SOR_SUPER_STATE0, 1u);
	_sor1_w(NV_SOR_SUPER_STATE0, 0u);
}

/*
 * Tegra210 / Tegra210B01 SOR1 xbar_ctrl = {2, 1, 0, 3, 4} maps DP Lane 0 -> pad bit 0,
 * DP Lane 1 -> pad bit 1, DP Lane 2 -> pad bit 2, DP Lane 3 -> pad bit 3.
 */
static u32 _sor1_pd_tx_bitmap(u32 lane_count)
{
	u32 val = 0u;
	if (lane_count >= 1u) val |= BIT(0); /* DP Lane 0 (xbar index 2 -> PD_TXD_2_NO) */
	if (lane_count >= 2u) val |= BIT(1); /* DP Lane 1 (xbar index 1 -> PD_TXD_1_NO) */
	if (lane_count >= 4u) val |= BIT(2) | BIT(3); /* DP Lanes 2 & 3 */
	return val;
}

static void _sor1_set_lane_count(u8 lane_count)
{
	u32 reg = 0u;
	if (lane_count == 1u)      reg = SOR_LINKCTL_LANECOUNT_1;
	else if (lane_count == 2u) reg = SOR_LINKCTL_LANECOUNT_2;
	else if (lane_count == 4u) reg = SOR_LINKCTL_LANECOUNT_4;
	_sor1_mod(NV_SOR_DP_LINKCTL0, SOR_LINKCTL_LANECOUNT_MASK, reg);
}

static void _sor1_set_link_bw(u8 link_bw)
{
	_sor1_mod(NV_SOR_CLK_CNTRL, SOR_CLK_LINK_SPEED_MASK,
	          ((u32)link_bw) << SOR_CLK_LINK_SPEED_SHIFT);
	usleep(300);
}

static void _sor1_apply_prods(u8 link_bw)
{
	u32 loadadj = (link_bw <= DP_LINK_BW_RBR) ? 3u : 4u; /* Switch DTSI: RBR=3, HBR=4 */

	_sor1_mod(NV_SOR_CLK_CNTRL, SOR_CLK_SEL_MASK, SOR_CLK_SEL_DIFF_DPCLK);
	_sor1_w(NV_SOR_LVDS, 0u);
	_sor1_mod(NV_SOR_DP_SPARE0, SOR_SPARE_SEQ_ENABLE, SOR_SPARE_SEQ_ENABLE);

	if (s_dp.is_t210)
	{
		/* soc_t210_prods.dtsi -> sor1 prod_c_dp */
		_sor1_mod(NV_SOR_PLL0, 0x0F000F10u, 0x01000310u);
		_sor1_mod(NV_SOR_PLL1, 0x03F00100u, (loadadj << 20) | 0x00000100u);
		_sor1_mod(NV_SOR_PLL3, 0x00002000u, 0x00002000u);
	}
	else
	{
		/* soc_t210b01_prods.dtsi -> sor1 prod_c_dp + prod_c_rbr/hbr/hbr2 */
		_sor1_mod(NV_SOR_PLL0, 0x000F0000u, 0x00050000u);
		_sor1_mod(NV_SOR_PLL1, 0x00F00100u, (loadadj << 20) | 0x00000100u);
		_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_TX_PU_VAL_MASK,
		          ((link_bw > DP_LINK_BW_HBR) ? 0x20u : 0x10u) << SOR_PADCTL_TX_PU_VAL_SHIFT);
		_sor1_mod(NV_SOR_T210B01_PLL4, 0x00400000u, 0u);
		_sor1_mod(NV_SOR_T210B01_PADCTL2, 0xFF000000u, 0x34000000u);
	}
}

static void _sor1_rterm_cal(void)
{
	_sor1_io_set_dpd(true);
	usleep(20);

	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX6_BG_PD_MASK, SOR_PLL2_AUX6_BG_PD_DIS);
	_sor1_mod(NV_SOR_PLL1, SOR_PLL1_TMDS_TERM_EN, SOR_PLL1_TMDS_TERM_EN);
	usleep(100);

	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_PAD_CAL_PD, 0u); /* Power up cal */
	usleep(20);

	u32 termadj = 8u;
	u32 cur_try = 8u;
	_sor1_mod(NV_SOR_PLL1, SOR_PLL1_TMDS_TERMADJ_MASK,
	          termadj << SOR_PLL1_TMDS_TERMADJ_SHIFT);

	while (cur_try)
	{
		usleep(150);
		if (_sor1_r(NV_SOR_PLL1) & SOR_PLL1_TERM_COMPOUT_HIGH)
			termadj -= cur_try;
		cur_try >>= 1;
		termadj += cur_try;
		_sor1_mod(NV_SOR_PLL1, SOR_PLL1_TMDS_TERMADJ_MASK,
		          termadj << SOR_PLL1_TMDS_TERMADJ_SHIFT);
	}

	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_PAD_CAL_PD, SOR_PADCTL_PAD_CAL_PD); /* Power down cal */
	usleep(20);

	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX6_BG_PD_MASK, SOR_PLL2_AUX6_BG_PD_EN);
	_sor1_mod(NV_SOR_PLL1, SOR_PLL1_TMDS_TERM_EN, 0u);
	usleep(100);

	_sor1_io_set_dpd(false);
	usleep(20);

	dock_log_printf("DP: rterm_cal done termadj=%u PLL1=0x%08X", termadj, _sor1_r(NV_SOR_PLL1));
}

static void _sor1_dp_pad_power_up(void)
{
	if (s_dp.pad_powered)
		return;

	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX2_MASK | SOR_PLL2_AUX1_MASK,
	          SOR_PLL2_AUX2_OVERRIDE_PD | SOR_PLL2_AUX1_OVERRIDE);

	/* Step 1: power down all analog macro sections before releasing DPD */
	_sor1_mod(NV_SOR_PLL2,
	          SOR_PLL2_AUX7_PORT_PD_MASK | SOR_PLL2_AUX6_BG_PD_MASK | SOR_PLL2_AUX8_CAPPD_MASK,
	          SOR_PLL2_AUX7_PORT_PD_EN | SOR_PLL2_AUX6_BG_PD_EN | SOR_PLL2_AUX8_CAPPD_EN);
	_sor1_mod(NV_SOR_PLL0, SOR_PLL0_PWR_MASK | SOR_PLL0_VCOPD_MASK,
	          SOR_PLL0_PWR_OFF | SOR_PLL0_VCOPD_ASSERT);
	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_PAD_CAL_PD, SOR_PADCTL_PAD_CAL_PD);

	/* Step 2: release IO DPD */
	_sor1_io_set_dpd(true);
	usleep(25);

	/* Step 3: enable bandgap */
	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX6_BG_PD_MASK, SOR_PLL2_AUX6_BG_PD_DIS);
	usleep(120);

	/* Step 4: power up PLL + VCO + capacitor */
	_sor1_mod(NV_SOR_PLL0, SOR_PLL0_PWR_MASK | SOR_PLL0_VCOPD_MASK,
	          SOR_PLL0_PWR_ON | SOR_PLL0_VCOPD_RESCIND);
	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX8_CAPPD_MASK, SOR_PLL2_AUX8_CAPPD_DIS);
	usleep(300);

	/* Step 5: enable DP port + termination */
	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX7_PORT_PD_MASK, SOR_PLL2_AUX7_PORT_PD_DIS);
	_sor1_mod(NV_SOR_PLL1, SOR_PLL1_TMDS_TERM_EN, SOR_PLL1_TMDS_TERM_EN);
	usleep(20);

	s_dp.pad_powered = true;
}

static void _sor1_dp_pad_power_down(void)
{
	if (!s_dp.pad_powered)
		return;

	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX7_PORT_PD_MASK, SOR_PLL2_AUX7_PORT_PD_EN);
	usleep(30);

	_sor1_mod(NV_SOR_PLL0, SOR_PLL0_PWR_MASK | SOR_PLL0_VCOPD_MASK,
	          SOR_PLL0_PWR_OFF | SOR_PLL0_VCOPD_ASSERT);
	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX1_MASK | SOR_PLL2_AUX8_CAPPD_MASK,
	          SOR_PLL2_AUX1_OVERRIDE | SOR_PLL2_AUX8_CAPPD_EN);
	usleep(30);

	_sor1_mod(NV_SOR_PLL2, SOR_PLL2_AUX6_BG_PD_MASK, SOR_PLL2_AUX6_BG_PD_EN);
	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_PAD_CAL_PD, SOR_PADCTL_PAD_CAL_PD);
	usleep(100);

	_sor1_io_set_dpd(false);
	usleep(100);

	s_dp.pad_powered = false;
}

static bool _sor1_power_lanes(u32 lane_count, bool power_up)
{
	u32 bm = power_up ? _sor1_pd_tx_bitmap(lane_count) : 0u;
	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_PD_TXD_MASK, bm);
	if (power_up)
		_sor1_set_lane_count((u8)lane_count);

	(void)_sor1_poll(NV_SOR_LANE_SEQ_CTL, SOR_LANE_SEQ_BUSY, 0u, 100u);

	u32 seq = SOR_LANE_SEQ_TRIGGER | SOR_LANE_SEQ_DOWN | (15u << SOR_LANE_SEQ_DELAY_SHIFT) |
	          (power_up ? SOR_LANE_SEQ_STATE_PU : SOR_LANE_SEQ_STATE_PD);
	_sor1_w(NV_SOR_LANE_SEQ_CTL, seq);

	return _sor1_poll(NV_SOR_LANE_SEQ_CTL, SOR_LANE_SEQ_TRIGGER, 0u, 100u);
}

static void _sor1_precharge_lanes(u32 lane_count)
{
	u32 bm = _sor1_pd_tx_bitmap(lane_count);
	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_COMODE_MASK, bm << SOR_PADCTL_COMODE_SHIFT);
	usleep(50);
	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_COMODE_MASK, 0u);
}

static void _sor1_config_xbar(void)
{
	/* Tegra210 / T210B01 Switch sor1: nvidia,xbar-ctrl = <2 1 0 3 4> (tegra210-soc-base.dtsi) */
	u32 val = (2u << 2) | (1u << 5) | (0u << 8) | (3u << 11) | (4u << 14);
	_sor1_mod(NV_SOR_XBAR_CTRL, 0x1FFFFu, val);
	_sor1_w(NV_SOR_XBAR_POL, 0u);
}

static void _sor1_set_tpg(u32 tp_idx, u32 n_lanes)
{
	/*
	 * tp_idx: 0 = disable (0x50: 8b/10b + scrambler),
	 *         1 = TP1     (0x41: 8b/10b, no scrambler),
	 *         2 = TP2     (0x42),
	 *         3 = TP3     (0x43).
	 */
	u32 lane_byte = (tp_idx == 0u) ? 0x50u : (0x40u | (tp_idx & 0xFu));
	u32 reg = 0u;
	for (u32 i = 0; i < n_lanes && i < 4u; i++)
		reg |= lane_byte << (i * 8u);
	_sor1_w(NV_SOR_DP_TPG, reg);
}

static void _dp_set_tpg(u32 tp_idx, u32 n_lanes)
{
	_sor1_set_tpg(tp_idx, n_lanes);
	u8 dpcd_tp = DPCD_TP_NONE;
	if (tp_idx == 1u)      dpcd_tp = DPCD_TP_1;
	else if (tp_idx == 2u) dpcd_tp = DPCD_TP_2;
	else if (tp_idx == 3u) dpcd_tp = DPCD_TP_3;
	(void)_dpcd_write(DPCD_TRAINING_PATTERN_SET, dpcd_tp);
}

/* Compute exact Tegra SOR1 TU / watermark / activesym / HBLANK / VBLANK parameters */
static bool _dp_calc_config(dp_link_cfg_t *cfg)
{
	const u32 link_rate = 27000000u * (u32)cfg->link_bw;
	const u64 f         = 100000ULL;

	if (!link_rate || !cfg->lane_count)
		return false;

	if ((u64)MODE_PCLK_HZ * MODE_BPP >= (u64)link_rate * 8ULL * cfg->lane_count)
		return false;

	u32 num_linkclk_line = (u32)(((u64)link_rate * MODE_H_ACTIVE) / MODE_PCLK_HZ);

	u64 ratio_f = ((u64)MODE_PCLK_HZ * MODE_BPP * f) / 8ULL;
	ratio_f /= ((u64)link_rate * cfg->lane_count);

	u32 best_tu       = 64u;
	u32 best_cnt      = 0u;
	u32 best_pol      = 0u;
	u32 best_frac     = 0u;
	u64 best_err_f    = 64ULL * f;

	for (u32 i = 64u; i >= 32u; --i)
	{
		u64 activesym_f   = ratio_f * i;
		u64 activecount_f = (activesym_f / f) * f;
		u64 frac_f        = activesym_f - activecount_f;
		u32 activecount   = (u32)(activecount_f / f);
		u32 activepol     = 0u;
		u32 activefrac    = 0u;

		if (frac_f < (f / 2ULL))
		{
			activepol = 0u;
		}
		else
		{
			activepol = 1u;
			frac_f = f - frac_f;
		}

		if (frac_f != 0ULL)
		{
			frac_f = (f * f) / frac_f;
			if (frac_f > (15ULL * f))
				activefrac = activepol ? 1u : 15u;
			else
				activefrac = activepol ? ((u32)(frac_f / f) + 1u) : (u32)(frac_f / f);
		}

		if (activefrac == 1u)
			activepol = 0u;

		u64 approx_f;
		if (activepol == 1u)
			approx_f = activefrac ? (activecount_f + ((activefrac - 1ULL) * f) / activefrac)
			                      : (activecount_f + f);
		else
			approx_f = activefrac ? (activecount_f + (f / activefrac))
			                      : activecount_f;

		bool neg;
		u64 err_f;
		if (activesym_f < approx_f)
		{
			err_f = (u64)num_linkclk_line * ((approx_f - activesym_f) / i);
			neg = true;
		}
		else
		{
			err_f = (u64)num_linkclk_line * ((activesym_f - approx_f) / i);
			neg = false;
		}

		if ((neg && (err_f < best_err_f)) || (err_f == 0ULL))
		{
			best_err_f = err_f;
			best_tu    = i;
			best_cnt   = activecount;
			best_pol   = activepol;
			best_frac  = activefrac;
			if (err_f == 0ULL)
				break;
		}
	}

	if (best_frac == 0u)
	{
		cfg->active_polarity = 0u;
		cfg->active_count    = best_pol ? best_cnt : (best_cnt ? best_cnt - 1u : 0u);
		cfg->tu_size         = best_tu;
		cfg->active_frac     = 1u;
	}
	else
	{
		cfg->active_polarity = best_pol;
		cfg->active_count    = best_cnt;
		cfg->tu_size         = best_tu;
		cfg->active_frac     = best_frac;
	}

	u64 wm_f = (ratio_f * cfg->tu_size * (f - ratio_f)) / f;
	cfg->watermark = (u32)((wm_f + best_err_f) / f) + (MODE_BPP / 4u) - 1u;

	u32 sym_per_line = (MODE_H_ACTIVE * MODE_BPP) / (8u * cfg->lane_count);
	if (cfg->watermark > 30u || cfg->watermark > sym_per_line)
		return false;

	s32 hblank = (s32)(((u64)(MODE_H_BACK_PORCH + MODE_H_FRONT_PORCH + MODE_H_SYNC_WIDTH - 7u)
	                    * link_rate) / MODE_PCLK_HZ)
	             - (cfg->enhanced_framing ? 3 : 0)
	             - (s32)(12u / cfg->lane_count);
	cfg->hblank_sym = (hblank > 0) ? (u32)hblank : 0u;

	s32 vblank = (s32)(((u64)(MODE_H_ACTIVE - 25u) * link_rate) / MODE_PCLK_HZ)
	             - (s32)(36u / cfg->lane_count) - 4;
	cfg->vblank_sym = (vblank > 0) ? (u32)vblank : 0u;

	return true;
}

static void _sor1_program_tu_and_symbols(const dp_link_cfg_t *cfg)
{
	_sor1_mod(NV_SOR_DP_LINKCTL0, SOR_LINKCTL_TUSIZE_MASK,
	          cfg->tu_size << SOR_LINKCTL_TUSIZE_SHIFT);

	_sor1_mod(NV_SOR_DP_LINKCTL0, SOR_LINKCTL_ENHANCEDFRAME,
	          cfg->enhanced_framing ? SOR_LINKCTL_ENHANCEDFRAME : 0u);

	u32 dpcfg = _sor1_r(NV_SOR_DP_CONFIG0);
	dpcfg &= ~(SOR_DPCFG_WATERMARK_MASK | SOR_DPCFG_ACTIVESYM_CNT_MASK |
	           SOR_DPCFG_ACTIVESYM_FRAC_MASK | SOR_DPCFG_ACTIVESYM_POL_POS);
	dpcfg |= (cfg->watermark & SOR_DPCFG_WATERMARK_MASK);
	dpcfg |= (cfg->active_count << SOR_DPCFG_ACTIVESYM_CNT_SHIFT) & SOR_DPCFG_ACTIVESYM_CNT_MASK;
	dpcfg |= (cfg->active_frac << SOR_DPCFG_ACTIVESYM_FRAC_SHIFT) & SOR_DPCFG_ACTIVESYM_FRAC_MASK;
	if (cfg->active_polarity)
		dpcfg |= SOR_DPCFG_ACTIVESYM_POL_POS;
	dpcfg |= SOR_DPCFG_ACTIVESYM_CNTL_EN | SOR_DPCFG_IDLE_BEFORE_ATTACH | SOR_DPCFG_RD_RESET_NEG;
	_sor1_w(NV_SOR_DP_CONFIG0, dpcfg);

	_sor1_mod(NV_SOR_DP_AUDIO_HBLANK_SYM, 0x1FFFFu, cfg->hblank_sym);
	_sor1_mod(NV_SOR_DP_AUDIO_VBLANK_SYM, 0x1FFFFu, cfg->vblank_sym);
}

static void _lt_apply_drive(const u8 vs[4], const u8 pe[4], const u8 pc[4],
                            u32 n_lanes, bool pc2_supported)
{
	u32 max_tx_pu = 0u;

	for (u32 i = 0; i < n_lanes && i < 4u; i++)
	{
		u8 v = (vs[i] > 3u) ? 3u : vs[i];
		u8 p = pe[i];
		if (p > (3u - v))
			p = (u8)(3u - v);
		u8 c = (pc2_supported && pc[i] <= 3u) ? pc[i] : 0u;

		u32 idx = s_vs_base[v] + p;
		u32 vs_reg = s_dp.is_t210 ? s_lt_vs_t210[c][idx] : s_lt_vs_t210b01[c][idx];
		u32 pe_reg = s_lt_pe[c][idx];
		u32 pc_reg = s_lt_pc[c][idx];
		u32 tx_pu  = s_lt_tx_pu[c][idx];
		if (tx_pu > max_tx_pu)
			max_tx_pu = tx_pu;

		u32 sh   = s_sor_lane_shift[i];
		u32 mask = 0xFFu << sh;

		_sor1_mod(NV_SOR_PR0, mask, pe_reg << sh);
		_sor1_mod(NV_SOR_DC0, mask, vs_reg << sh);
		if (pc2_supported)
			_sor1_mod(NV_SOR_POSTCURSOR0, mask, pc_reg << sh);
	}

	_sor1_mod(NV_SOR_DP_PADCTL0, SOR_PADCTL_TX_PU_VAL_MASK | SOR_PADCTL_TX_PU_EN,
	          (max_tx_pu << SOR_PADCTL_TX_PU_VAL_SHIFT) | SOR_PADCTL_TX_PU_EN);
	usleep(20);

	/* Program sink DPCD TRAINING_LANE0_SET..LANE3_SET */
	u8 lane_set[4] = { 0, 0, 0, 0 };
	for (u32 i = 0; i < n_lanes && i < 4u; i++)
	{
		u8 v = (vs[i] > 3u) ? 3u : vs[i];
		u8 p = pe[i];
		if (p > (3u - v))
			p = (u8)(3u - v);
		u8 max_vs = (v == 3u) ? BIT(2) : 0u;
		u8 max_pe = (p >= (3u - v)) ? BIT(5) : 0u;
		lane_set[i] = v | max_vs | (u8)(p << 3) | max_pe;
	}
	(void)_dpcd_write_buf(DPCD_TRAINING_LANE0_SET, lane_set, 4u);

	if (pc2_supported)
	{
		u32 loopcnt = (n_lanes == 1u) ? 1u : (n_lanes >> 1);
		for (u32 i = 0; i < loopcnt; i++)
		{
			u8 c0 = (pc[2u * i] > 3u) ? 3u : pc[2u * i];
			u8 c1 = (pc[2u * i + 1u] > 3u) ? 3u : pc[2u * i + 1u];
			u8 val = c0 | ((c0 == 3u) ? BIT(2) : 0u) |
			         (u8)(c1 << 4) | ((c1 == 3u) ? BIT(6) : 0u);
			(void)_dpcd_write(DPCD_TRAINING_LANE0_1_SET2 + i, val);
		}
	}
}

static void _lt_wait_aux(u8 aux_rd_interval, bool is_cr)
{
	if (aux_rd_interval == 0u)
		usleep(is_cr ? 200u : 500u);
	else
		msleep((u32)aux_rd_interval * 4u);
}

static bool _lt_read_status(u32 n_lanes, bool *cr_ok, bool *ce_ok, u32 *cr_mask, u8 raw_st[3])
{
	u8 st[3] = { 0, 0, 0 }; /* 0x202, 0x203, 0x204 */
	if (!_dpcd_read_buf(DPCD_LANE0_1_STATUS, st, 3u))
		return false;

	if (raw_st)
	{
		raw_st[0] = st[0];
		raw_st[1] = st[1];
		raw_st[2] = st[2];
	}

	bool cr = true;
	bool ce = true;
	u32 mask = 0u;

	for (u32 i = 0; i < n_lanes && i < 4u; i++)
	{
		u8 nib = (st[i >> 1] >> ((i & 1u) * 4u)) & 0xFu;
		if (nib & BIT(0))
			mask |= BIT(i);
		else
			cr = false;

		if ((nib & 0x7u) != 0x7u) /* CR_DONE | EQ_DONE | SYMBOL_LOCKED */
			ce = false;
	}

	if (!(st[2] & BIT(0))) /* INTERLANE_ALIGN_DONE */
		ce = false;

	*cr_ok   = cr;
	*ce_ok   = ce;
	*cr_mask = mask;
	return true;
}

static bool _lt_read_adjust(u32 n_lanes, bool pc2_supported, u8 vs[4], u8 pe[4], u8 pc[4])
{
	u8 adj[2] = { 0, 0 }; /* 0x206, 0x207 */
	u32 cnt = (n_lanes <= 2u) ? 1u : 2u;
	if (!_dpcd_read_buf(DPCD_ADJUST_REQUEST_LANE0_1, adj, cnt))
		return false;

	for (u32 i = 0; i < n_lanes && i < 4u; i++)
	{
		u8 nib = (adj[i >> 1] >> ((i & 1u) * 4u)) & 0xFu;
		vs[i] = nib & 0x3u;
		pe[i] = (nib >> 2) & 0x3u;
		if (pe[i] > (3u - vs[i]))
			pe[i] = (u8)(3u - vs[i]);
	}

	if (pc2_supported)
	{
		u8 adj_pc = 0u;
		if (_dpcd_read(DPCD_ADJUST_REQUEST_POST_CURSOR2, &adj_pc))
		{
			for (u32 i = 0; i < n_lanes && i < 4u; i++)
				pc[i] = (adj_pc >> (i * 2u)) & 0x3u;
		}
	}
	return true;
}

static bool _dp_train_current_cfg(const dp_link_cfg_t *cfg)
{
	u8 vs[4] = { 0, 0, 0, 0 };
	u8 pe[4] = { 0, 0, 0, 0 };
	u8 pc[4] = { 0, 0, 0, 0 };
	u8 prev_vs[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
	u32 n_lanes = cfg->lane_count;
	bool pc2_supported = cfg->tps3_supported;

	_sor1_precharge_lanes(n_lanes);

	/* Phase 1: Clock Recovery (TPS1) */
	_dp_set_tpg(1u, n_lanes);
	u32 same_vs_cnt = 0u;
	bool cr_passed = false;

	for (u32 attempt = 0; attempt < 10u; attempt++)
	{
		_lt_apply_drive(vs, pe, pc, n_lanes, pc2_supported);
		_lt_wait_aux(cfg->aux_rd_interval, true);

		bool cr_ok = false, ce_ok = false;
		u32 cr_mask = 0u;
		u8 raw_st[3] = { 0, 0, 0 };
		if (!_lt_read_status(n_lanes, &cr_ok, &ce_ok, &cr_mask, raw_st))
		{
			dock_log_printf("DP: LT CR#%u read_status failed", attempt);
			_dp_set_tpg(0u, n_lanes);
			return false;
		}
		dock_log_printf("DP: LT CR#%u vs=[%u,%u] pe=[%u,%u] st=[%02X %02X %02X] cr=%u",
		                attempt, vs[0], vs[1], pe[0], pe[1],
		                raw_st[0], raw_st[1], raw_st[2], cr_ok ? 1u : 0u);
		if (cr_ok)
		{
			cr_passed = true;
			break;
		}

		bool all_max_vs = true;
		for (u32 i = 0; i < n_lanes; i++)
		{
			if (vs[i] < 3u)
				all_max_vs = false;
		}

		memcpy(prev_vs, vs, sizeof(prev_vs));
		if (!_lt_read_adjust(n_lanes, pc2_supported, vs, pe, pc))
		{
			dock_log_printf("DP: LT CR#%u read_adjust failed", attempt);
			_dp_set_tpg(0u, n_lanes);
			return false;
		}

		if (memcmp(prev_vs, vs, n_lanes) == 0)
		{
			if (all_max_vs)
				break;
			if (++same_vs_cnt >= 5u)
				break;
		}
		else
		{
			same_vs_cnt = 1u;
		}
	}

	if (!cr_passed)
	{
		dock_log_printf("DP: LT CR FAILED");
		_dp_set_tpg(0u, n_lanes);
		return false;
	}

	/* Phase 2: Channel Equalization (TPS3 if supported, else TPS2) */
	_dp_set_tpg(cfg->tps3_supported ? 3u : 2u, n_lanes);
	bool ce_passed = false;

	for (u32 attempt = 0; attempt < 6u; attempt++)
	{
		_lt_wait_aux(cfg->aux_rd_interval, false);

		bool cr_ok = false, ce_ok = false;
		u32 cr_mask = 0u;
		u8 raw_st[3] = { 0, 0, 0 };
		if (!_lt_read_status(n_lanes, &cr_ok, &ce_ok, &cr_mask, raw_st))
		{
			dock_log_printf("DP: LT CE#%u read_status failed", attempt);
			break;
		}
		dock_log_printf("DP: LT CE#%u vs=[%u,%u] pe=[%u,%u] st=[%02X %02X %02X] cr=%u ce=%u",
		                attempt, vs[0], vs[1], pe[0], pe[1],
		                raw_st[0], raw_st[1], raw_st[2], cr_ok ? 1u : 0u, ce_ok ? 1u : 0u);
		if (!cr_ok)
			break;

		if (ce_ok)
		{
			ce_passed = true;
			break;
		}

		if (attempt == 5u)
			break;

		if (!_lt_read_adjust(n_lanes, pc2_supported, vs, pe, pc))
			break;
		_lt_apply_drive(vs, pe, pc, n_lanes, pc2_supported);
	}

	_dp_set_tpg(0u, n_lanes);
	dock_log_printf("DP: LT result ce_passed=%u", ce_passed ? 1u : 0u);
	return ce_passed;
}

static bool _dp_apply_and_train(dp_link_cfg_t *cfg)
{
	/* Try preferred (max_bw, max_lanes) then fallback combinations that fit 720p60 */
	static const u8 s_bw_list[2]   = { DP_LINK_BW_HBR, DP_LINK_BW_RBR };
	static const u8 s_lane_list[3] = { 4u, 2u, 1u };

	for (u32 bi = 0; bi < ARRAY_SIZE(s_bw_list); bi++)
	{
		u8 bw = s_bw_list[bi];
		if (bw > cfg->max_link_bw)
			continue;

		for (u32 li = 0; li < ARRAY_SIZE(s_lane_list); li++)
		{
			u8 lanes = s_lane_list[li];
			if (lanes > cfg->max_lane_count)
				continue;

			cfg->link_bw    = bw;
			cfg->lane_count = lanes;
			if (!_dp_calc_config(cfg))
			{
				dock_log_printf("DP: calc_config rejected bw=0x%02X lanes=%u", bw, lanes);
				continue;
			}

			dock_log_printf("DP: try bw=0x%02X lanes=%u tu=%u wm=%u cnt=%u frac=%u pol=%u hb=%u vb=%u",
			                bw, lanes, cfg->tu_size, cfg->watermark,
			                cfg->active_count, cfg->active_frac, cfg->active_polarity,
			                cfg->hblank_sym, cfg->vblank_sym);

			/* Switch to safe clk while updating link rate & lanes */
			_sor1_set_clk_mux(0u);
			_sor1_set_link_bw(cfg->link_bw);
			_sor1_apply_prods(cfg->link_bw);
			if (!_sor1_power_lanes(cfg->lane_count, true))
			{
				dock_log_printf("DP: power_lanes(%u) timeout", cfg->lane_count);
				continue;
			}

			/* Configure sink DPCD link parameters (lane count before enhanced framing, per L4T) */
			if (!_dpcd_write(DPCD_MAIN_LINK_CHANNEL_CODING_SET, 0x01u) ||
			    !_dpcd_write(DPCD_DOWNSPREAD_CTRL, 0x00u) ||
			    !_dpcd_write(DPCD_LINK_BW_SET, cfg->link_bw) ||
			    !_dpcd_write(DPCD_LANE_COUNT_SET, cfg->lane_count))
			{
				dock_log_printf("DP: DPCD link config write failed");
				continue;
			}
			if (cfg->enhanced_framing)
			{
				if (!_dpcd_write(DPCD_LANE_COUNT_SET,
				                 cfg->lane_count | DPCD_LANE_COUNT_ENHANCED_FRAME_EN))
				{
					dock_log_printf("DP: DPCD enhanced_framing write failed");
					continue;
				}
			}

			_sor1_program_tu_and_symbols(cfg);
			/* Select DP-A protocol before enabling port & link training (matches Linux sor.c). */
			_sor1_mod(NV_SOR_STATE1, (0xFu << 8), SOR_S1_PROTO_DP_A);
			_sor1_mod(NV_SOR_DP_LINKCTL0, SOR_LINKCTL_ENABLE, SOR_LINKCTL_ENABLE);
			_sor1_config_xbar();

			/* Switch SOR1 clock to macro brick clock */
			_sor1_set_clk_mux(1u);
			dock_log_printf("DP: SOR1 clk_src=0x%08X PTO_SOR1=%u kHz XBAR=0x%08X PADCTL=0x%08X LINKCTL=0x%08X",
			                CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_SOR1),
			                clock_get_dev_freq(CLK_PTO_SOR1),
			                _sor1_r(NV_SOR_XBAR_CTRL),
			                _sor1_r(NV_SOR_DP_PADCTL0),
			                _sor1_r(NV_SOR_DP_LINKCTL0));

			if (_dp_train_current_cfg(cfg))
				return true;
		}
	}

	return false;
}

/* =========================================================================
 * DISPLAY_B (Head 1) 1280x720p60 Configuration & SOR1 Attach / Detach
 * ========================================================================= */
static void _display_b_setup_720p(void)
{
	/* Route DISP2 clock directly from PLL_D2_OUT0 (74.250 MHz). */
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_L_SET) = BIT(CLK_L_DISP2);
	CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_DISP2) = (5u << 29); /* PLL_D2_OUT0 */
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_L_SET) = BIT(CLK_L_DISP2);
	usleep(20);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_L_CLR) = BIT(CLK_L_DISP2);
	usleep(20);

	dock_log_printf("DP: DISP2 clk_src=0x%08X enb_l=0x%08X PTO_DISP2=%u kHz fb=0x%08X",
	                CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_DISP2),
	                CLOCK(CLK_RST_CONTROLLER_CLK_OUT_ENB_L),
	                clock_get_dev_freq(CLK_PTO_DISP2),
	                (u32)NYX_FB2_ADDRESS);

	DISPLAY_B(DC_CMD_STATE_ACCESS) = READ_MUX_ASSEMBLY | WRITE_MUX_ASSEMBLY;
	DISPLAY_B(DC_CMD_INT_ENABLE)   = 0u;
	DISPLAY_B(DC_CMD_INT_MASK)     = 0u;
	DISPLAY_B(DC_CMD_REG_ACT_CONTROL) = 0u;

	DISPLAY_B(DC_DISP_DC_MCCIF_FIFOCTRL)         = 0u;
	DISPLAY_B(DC_DISP_DISP_MEM_HIGH_PRIORITY)    = 0u;
	DISPLAY_B(DC_DISP_DISP_MEM_HIGH_PRIORITY_TIMER) = 0u;
	DISPLAY_B(DC_CMD_DISPLAY_POWER_CONTROL) =
		PW0_ENABLE | PW1_ENABLE | PW2_ENABLE | PW3_ENABLE | PW4_ENABLE | PM0_ENABLE | PM1_ENABLE;
	DISPLAY_B(DC_CMD_GENERAL_INCR_SYNCPT_CNTRL) = SYNCPT_CNTRL_NO_STALL;
	DISPLAY_B(DC_CMD_CONT_SYNCPT_VSYNC) = 0u;

	/* Disable all windows cleanly first. */
	DISPLAY_B(DC_CMD_DISPLAY_WINDOW_HEADER) =
		WINDOW_A_SELECT | WINDOW_B_SELECT | WINDOW_C_SELECT | WINDOW_D_SELECT;
	DISPLAY_B(DC_WIN_WIN_OPTIONS) = 0u;
	DISPLAY_B(DC_WIN_DV_CONTROL)  = 0u;
	DISPLAY_B(DC_WINBUF_BLEND_LAYER_CONTROL) = WIN_BLEND_BYPASS | WIN_BLEND_DEPTH(255);

	/* Color, pixel clock 1:1 (74.250 MHz), and CEA-861 720p60 raster timings. */
	DISPLAY_B(DC_DISP_DISP_COLOR_CONTROL)     = BASE_COLOR_SIZE_888;
	DISPLAY_B(DC_DISP_DISP_INTERFACE_CONTROL) = DISP_DATA_FORMAT_DF1P1C | DISP_ALIGNMENT_MSB | DISP_ORDER_RED_BLUE;
	DISPLAY_B(DC_COM_PIN_OUTPUT_POLARITY(1))  = LSC0_OUTPUT_POLARITY_LOW;
	DISPLAY_B(DC_COM_PIN_OUTPUT_POLARITY(3))  = 0u;
	DISPLAY_B(DC_DISP_BLEND_BACKGROUND_COLOR) = 0x00000000u;
	DISPLAY_B(DC_COM_CRC_CONTROL)             = 0u;

	DISPLAY_B(DC_DISP_DISP_CLOCK_CONTROL)     = PIXEL_CLK_DIVIDER_PCD1 | SHIFT_CLK_DIVIDER(0);
	DISPLAY_B(DC_DISP_DISP_TIMING_OPTIONS)    = VSYNC_H_POSITION(1);
	DISPLAY_B(DC_DISP_REF_TO_SYNC)            = V_REF_TO_SYNC(MODE_V_REF_TO_SYNC) | H_REF_TO_SYNC(MODE_H_REF_TO_SYNC);
	DISPLAY_B(DC_DISP_SYNC_WIDTH)             = V_SYNC_WIDTH(MODE_V_SYNC_WIDTH)   | H_SYNC_WIDTH(MODE_H_SYNC_WIDTH);
	/* Tegra DC subtracts v_ref_to_sync from V_BACK_PORCH and adds it to V_FRONT_PORCH */
	DISPLAY_B(DC_DISP_BACK_PORCH)             = V_BACK_PORCH(MODE_V_BACK_PORCH - MODE_V_REF_TO_SYNC) | H_BACK_PORCH(MODE_H_BACK_PORCH);
	DISPLAY_B(DC_DISP_ACTIVE)                 = V_DISP_ACTIVE(MODE_V_ACTIVE)      | H_DISP_ACTIVE(MODE_H_ACTIVE);
	DISPLAY_B(DC_DISP_FRONT_PORCH)            = V_FRONT_PORCH(MODE_V_FRONT_PORCH + MODE_V_REF_TO_SYNC) | H_FRONT_PORCH(MODE_H_FRONT_PORCH);
	DISPLAY_B(DC_DISP_SHIFT_CLOCK_OPTIONS)    = SC1_H_QUALIFIER_NONE | SC0_H_QUALIFIER_NONE;
	DISPLAY_B(DC_DISP_DATA_ENABLE_OPTIONS)    = DE_SELECT_ACTIVE | DE_CONTROL_NORMAL;

	/* Window A: zero-copy direct scanout of 1280x720 landscape NYX_FB2_ADDRESS (X8R8G8B8 / B8G8R8A8). */
	DISPLAY_B(DC_CMD_DISPLAY_WINDOW_HEADER)   = WINDOW_A_SELECT;
	DISPLAY_B(DC_WIN_COLOR_DEPTH)             = WIN_COLOR_DEPTH_B8G8R8A8;
	DISPLAY_B(DC_WIN_POSITION)                = 0u;
	DISPLAY_B(DC_WIN_H_INITIAL_DDA)           = 0u;
	DISPLAY_B(DC_WIN_V_INITIAL_DDA)           = 0u;
	DISPLAY_B(DC_WIN_PRESCALED_SIZE)          = V_PRESCALED_SIZE(MODE_V_ACTIVE) | H_PRESCALED_SIZE(MODE_H_ACTIVE * 4u);
	DISPLAY_B(DC_WIN_DDA_INC)                 = V_DDA_INC(0x1000) | H_DDA_INC(0x1000);
	DISPLAY_B(DC_WIN_SIZE)                    = V_SIZE(MODE_V_ACTIVE) | H_SIZE(MODE_H_ACTIVE);
	DISPLAY_B(DC_WIN_LINE_STRIDE)             = UV_LINE_STRIDE(MODE_H_ACTIVE * 2u) | LINE_STRIDE(MODE_H_ACTIVE * 4u);
	DISPLAY_B(DC_WIN_BUFFER_CONTROL)          = BUFFER_CONTROL_HOST;
	DISPLAY_B(DC_WINBUF_SURFACE_KIND)         = PITCH;
	DISPLAY_B(DC_WINBUF_START_ADDR)           = NYX_FB2_ADDRESS;
	DISPLAY_B(DC_WINBUF_ADDR_H_OFFSET)        = 0u;
	DISPLAY_B(DC_WINBUF_ADDR_V_OFFSET)        = 0u;
	DISPLAY_B(DC_WINBUF_BLEND_LAYER_CONTROL)  = WIN_BLEND_BYPASS | WIN_BLEND_DEPTH(255);
	DISPLAY_B(DC_WIN_WIN_OPTIONS)             = WIN_ENABLE;

	DISPLAY_B(DC_CMD_DISPLAY_COMMAND_OPTION0) = 0u;
	DISPLAY_B(DC_DISP_DISP_WIN_OPTIONS)       = 0u;
	DISPLAY_B(DC_CMD_DISPLAY_COMMAND)         = DISP_CTRL_MODE_STOP;
	DISPLAY_B(DC_CMD_STATE_CONTROL)           = GENERAL_UPDATE  | WIN_A_UPDATE;
	DISPLAY_B(DC_CMD_STATE_CONTROL)           = GENERAL_ACT_REQ | WIN_A_ACT_REQ;
}

static void _sor1_config_head1_panel(void)
{
	const u32 head_num = 1u;

	u32 state1 = SOR_S1_OWNER_HEAD1 |
	             SOR_S1_PROTO_DP_A |
	             SOR_S1_SUBOWNER_NONE |
	             SOR_S1_CRCMODE_COMPLETE |
	             SOR_S1_HSYNC_POS |
	             SOR_S1_VSYNC_POS |
	             SOR_S1_BPP_24_444;
	_sor1_w(NV_SOR_STATE1, state1);

	/* Progressive, full-range VESA RGB */
	_sor1_w(NV_HEAD_STATE0(head_num), 0u);

	u32 vsync_end    = MODE_V_SYNC_WIDTH - 1u;           /* 4 */
	u32 hsync_end    = MODE_H_SYNC_WIDTH - 1u;           /* 39 */
	u32 vblank_end   = vsync_end + MODE_V_BACK_PORCH;    /* 24 */
	u32 hblank_end   = hsync_end + MODE_H_BACK_PORCH;    /* 259 */
	u32 vblank_start = vblank_end + MODE_V_ACTIVE;       /* 744 */
	u32 hblank_start = hblank_end + MODE_H_ACTIVE;       /* 1539 */

	_sor1_w(NV_HEAD_STATE1(head_num), (MODE_V_TOTAL << 16) | MODE_H_TOTAL);
	_sor1_w(NV_HEAD_STATE2(head_num), (vsync_end << 16) | hsync_end);
	_sor1_w(NV_HEAD_STATE3(head_num), (vblank_end << 16) | hblank_end);
	_sor1_w(NV_HEAD_STATE4(head_num), (vblank_start << 16) | hblank_start);
	_sor1_w(NV_HEAD_STATE5(head_num), 1u);

	_sor1_mod(NV_SOR_CSTM, SOR_CSTM_ROTCLK_MASK | SOR_CSTM_LVDS_EN,
	          2u << SOR_CSTM_ROTCLK_SHIFT);

	_sor1_w(NV_SOR_PWM_DIV, 1024u);
	_sor1_w(NV_SOR_PWM_CTL, 1024u | SOR_PWM_CTL_TRIGGER);
	(void)_sor1_poll(NV_SOR_PWM_CTL, SOR_PWM_CTL_TRIGGER, 0u, 100u);
}

static bool _sor1_set_power_state(bool pu)
{
	u32 reg = pu ? SOR_PWR_NORMAL_STATE_PU : SOR_PWR_NORMAL_STATE_PD;
	if ((_sor1_r(NV_SOR_PWR) & SOR_PWR_NORMAL_STATE_PU) == reg)
		return true;
	_sor1_w(NV_SOR_PWR, reg | SOR_PWR_SETTING_NEW_TRIGGER);
	return _sor1_poll(NV_SOR_PWR, SOR_PWR_SETTING_NEW_TRIGGER, 0u, 250u);
}

static bool _sor1_attach_head1(void)
{
	if (!_sor1_set_power_state(true))
		dock_log_printf("DP: WARN SOR_PWR PU timeout PWR=0x%08X", _sor1_r(NV_SOR_PWR));

	u32 saved_access = DISPLAY_B(DC_CMD_STATE_ACCESS);
	DISPLAY_B(DC_CMD_STATE_ACCESS) = saved_access | WRITE_MUX_ACTIVE;

	_sor1_config_head1_panel();
	_sor1_update();

	/* Step 1: Request attach in SLEEP + SAFE */
	_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_SLEEP | SOR_SS1_ORMODE_SAFE | SOR_SS1_ATTACHED_YES);
	_sor1_super_update();
	if (!_sor1_poll(NV_SOR_TEST, SOR_TEST_ATTACHED_MASK, SOR_TEST_ATTACHED_TRUE, 250u))
	{
		dock_log_printf("DP: attach TIMEOUT NV_SOR_TEST=0x%08X PWR=0x%08X S1=0x%08X",
		                _sor1_r(NV_SOR_TEST), _sor1_r(NV_SOR_PWR), _sor1_r(NV_SOR_STATE1));
		DISPLAY_B(DC_CMD_STATE_ACCESS) = saved_access;
		return false;
	}

	/* Step 2: Transition OR to NORMAL while head sleeps */
	_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_SLEEP | SOR_SS1_ORMODE_NORMAL | SOR_SS1_ATTACHED_YES);
	_sor1_super_update();

	/* Step 3: Start DISPLAY_B continuous scanout first, then enable DC -> SOR1 path (per L4T) */
	DISPLAY_B(DC_DISP_DISP_TIMING_OPTIONS) = VSYNC_H_POSITION(1);
	DISPLAY_B(DC_CMD_DISPLAY_COMMAND)      = DISP_CTRL_MODE_C_DISPLAY;
	DISPLAY_B(DC_DISP_DISP_WIN_OPTIONS)    = SOR1_ENABLE;

	/* Step 4: Wake SOR1 head */
	_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_AWAKE | SOR_SS1_ORMODE_NORMAL | SOR_SS1_ATTACHED_YES);
	_sor1_super_update();
	bool awake_ok = _sor1_poll(NV_SOR_TEST, SOR_TEST_HEAD_OPMODE_MASK, SOR_TEST_HEAD_OPMODE_AWAKE, 250u);
	(void)awake_ok;

	/* Keep ASSEMBLY in sync with ACTIVE so any future state update preserves SOR1_ENABLE & Win A */
	DISPLAY_B(DC_CMD_STATE_ACCESS)      = saved_access;
	DISPLAY_B(DC_DISP_DISP_WIN_OPTIONS) = SOR1_ENABLE;
	DISPLAY_B(DC_CMD_STATE_CONTROL)     = GENERAL_UPDATE  | WIN_A_UPDATE;
	DISPLAY_B(DC_CMD_STATE_CONTROL)     = GENERAL_ACT_REQ | WIN_A_ACT_REQ;

	dock_log_printf("DP: attach DONE awake=%u TEST=0x%08X PWR=0x%08X S1=0x%08X SS1=0x%08X DC_CMD=0x%08X DC_WIN=0x%08X",
	                awake_ok ? 1u : 0u,
	                _sor1_r(NV_SOR_TEST), _sor1_r(NV_SOR_PWR),
	                _sor1_r(NV_SOR_STATE1), _sor1_r(NV_SOR_SUPER_STATE1),
	                DISPLAY_B(DC_CMD_DISPLAY_COMMAND),
	                DISPLAY_B(DC_DISP_DISP_WIN_OPTIONS));

	s_dp.sor_attached = true;
	return true;
}

static void _sor1_detach_and_stop_dc(void)
{
	if (s_dp.sor_attached)
	{
		/* Sleep SOR1 cleanly: AWAKE/SAFE -> SLEEP/SAFE -> DETACH */
		_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_AWAKE | SOR_SS1_ORMODE_SAFE | SOR_SS1_ATTACHED_YES);
		_sor1_super_update();
		(void)_sor1_poll(NV_SOR_PWR, SOR_PWR_MODE_MASK, SOR_PWR_MODE_SAFE, 100u);

		_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_SLEEP | SOR_SS1_ORMODE_SAFE | SOR_SS1_ATTACHED_YES);
		_sor1_super_update();
		(void)_sor1_poll(NV_SOR_TEST, SOR_TEST_HEAD_OPMODE_MASK, SOR_TEST_HEAD_OPMODE_SLEEP, 100u);

		_sor1_w(NV_SOR_SUPER_STATE1, SOR_SS1_HEAD_SLEEP | SOR_SS1_ORMODE_SAFE | SOR_SS1_ATTACHED_NO);
		_sor1_super_update();
		(void)_sor1_poll(NV_SOR_TEST, SOR_TEST_ATTACHED_MASK, SOR_TEST_ATTACHED_FALSE, 100u);

		_sor1_w(NV_SOR_STATE1, SOR_S1_OWNER_NONE | SOR_S1_SUBOWNER_NONE | SOR_S1_PROTO_LVDS);
		_sor1_update();
		(void)_sor1_set_power_state(false);
		s_dp.sor_attached = false;
	}

	/* Stop DISPLAY_B cleanly (ONLY if clock is enabled AND reset is deasserted!) */
	if ((CLOCK(CLK_RST_CONTROLLER_CLK_OUT_ENB_L) & BIT(CLK_L_DISP2)) &&
	    !(CLOCK(CLK_RST_CONTROLLER_RST_DEVICES_L) & BIT(CLK_L_DISP2)))
	{
		DISPLAY_B(DC_CMD_STATE_ACCESS) = READ_MUX_ASSEMBLY | WRITE_MUX_ASSEMBLY;
		DISPLAY_B(DC_CMD_DISPLAY_WINDOW_HEADER) = WINDOW_A_SELECT;
		DISPLAY_B(DC_WIN_WIN_OPTIONS) = 0u;
		DISPLAY_B(DC_DISP_DISP_WIN_OPTIONS) = 0u;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_UPDATE | WIN_A_UPDATE;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_ACT_REQ | WIN_A_ACT_REQ;

		DISPLAY_B(DC_CMD_DISPLAY_COMMAND) = DISP_CTRL_MODE_STOP;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_UPDATE;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_ACT_REQ;
		msleep(20);

		DISPLAY_B(DC_CMD_DISPLAY_POWER_CONTROL) = 0u;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_UPDATE;
		DISPLAY_B(DC_CMD_STATE_CONTROL) = GENERAL_ACT_REQ;
	}
}

/* =========================================================================
 * Public API
 * ========================================================================= */
bool dp_dock_enable(u32 max_lanes)
{
	/* Switch Lite (Hoag) has no DP output and uses LDO8 (2.8V) for I2C1 pads! */
	if (fuse_read_hw_type() == FUSE_NX_HW_TYPE_HOAG)
		return false;

	if (s_dp.active)
		return true;

	memset(&s_dp, 0, sizeof(s_dp));
	s_dp.is_t210 = (hw_get_chip_id() == GP_HIDREV_MAJOR_T210);
	dock_log_printf("DP: enable start chip=0x%02X is_t210=%u max_lanes=%u",
	                hw_get_chip_id(), s_dp.is_t210 ? 1u : 0u, max_lanes);

	/* 1. Power up LDO8 (vdd-dp-pad: 1.05V on Erista T210, 1.00V on Mariko/OLED T210B01). */
	max7762x_regulator_set_voltage(REGULATOR_LDO8, s_dp.is_t210 ? 1050000u : 1000000u);
	max7762x_regulator_enable(REGULATOR_LDO8, true);
	s_dp.ldo8_on = true;
	msleep(5);

	/* 2. Unpowergate DISB and SOR partitions following Tegra210 TRM sequence. */
	_pmc_unpowergate_disb_sor();
	s_dp.hw_powered = true;
	dock_log_printf("DP: PMC pwrgate=0x%08X clamp=0x%08X",
	                PMC(APBDEV_PMC_PWRGATE_STATUS), PMC(APBDEV_PMC_CLAMP_STATUS));

	/* 3. Bring up DPAUX1 and wait briefly for Dock HPD assertion. */
	_dpaux1_hw_init();
	dock_log_printf("DP: DPAUX1 init padctl=0x%08X spare=0x%08X auxstat=0x%08X",
	                _dpaux1_r(DPAUX_HYBRID_PADCTL),
	                _dpaux1_r(DPAUX_HYBRID_SPARE),
	                _dpaux1_r(DPAUX_DP_AUXSTAT));

	u32 hpd_t0 = get_tmr_ms();
	u32 hpd_deadline = hpd_t0 + 300u;
	while (!_dpaux1_is_hpd_high())
	{
		if ((s32)(get_tmr_ms() - hpd_deadline) >= 0)
		{
			dock_log_printf("DP: FAIL HPD stayed LOW (auxstat=0x%08X)", _dpaux1_r(DPAUX_DP_AUXSTAT));
			goto fail;
		}
		msleep(10);
	}
	dock_log_printf("DP: HPD HIGH after %u ms (auxstat=0x%08X)",
	                get_tmr_ms() - hpd_t0, _dpaux1_r(DPAUX_DP_AUXSTAT));
	/* Brief debounce after HPD goes high (DP bridges need ~15ms to initialize AUX). */
	msleep(20);

	/* 4. Wake DP sink (D0) and read DPCD capabilities. */
	bool woke = false;
	for (u32 i = 0; i < 5u; i++)
	{
		if (_dpcd_write(DPCD_SET_POWER, DPCD_SET_POWER_D0))
		{
			woke = true;
			break;
		}
		msleep(5);
	}
	if (!woke)
	{
		dock_log_printf("DP: FAIL sink D0 wake failed");
		goto fail;
	}

	u8 caps[16];
	memset(caps, 0, sizeof(caps));
	if (!_dpcd_read_buf(DPCD_REV, caps, sizeof(caps)))
	{
		dock_log_printf("DP: FAIL DPCD caps read failed");
		goto fail;
	}
	dock_log_hex("DP: DPCD 0x00..0x0F:", caps, sizeof(caps));

	u8 sink_bw    = caps[DPCD_MAX_LINK_RATE];
	u8 sink_lanes = caps[DPCD_MAX_LANE_COUNT] & DPCD_MAX_LANE_COUNT_MASK;
	if (sink_bw < DP_LINK_BW_RBR || sink_lanes == 0u)
	{
		dock_log_printf("DP: FAIL invalid caps bw=0x%02X lanes=%u", sink_bw, sink_lanes);
		goto fail;
	}

	/* Cap at HBR (2.70 Gbps): plenty of margin for 720p60 with superior cable/dock stability. */
	u8 cap_bw = (sink_bw >= DP_LINK_BW_HBR) ? DP_LINK_BW_HBR : DP_LINK_BW_RBR;

	u32 hw_max_lanes = (max_lanes >= 4u) ? 4u : ((max_lanes >= 2u) ? 2u : 1u);
	u8 cap_lanes = (sink_lanes < hw_max_lanes) ? sink_lanes : (u8)hw_max_lanes;
	if (cap_lanes >= 4u)      cap_lanes = 4u;
	else if (cap_lanes >= 2u) cap_lanes = 2u;
	else                      cap_lanes = 1u;

	s_dp.cfg.max_link_bw      = cap_bw;
	s_dp.cfg.max_lane_count   = cap_lanes;
	s_dp.cfg.enhanced_framing = (caps[DPCD_MAX_LANE_COUNT] & DPCD_ENHANCED_FRAME_CAP) != 0;
	s_dp.cfg.tps3_supported   = (caps[DPCD_MAX_LANE_COUNT] & DPCD_TPS3_SUPPORTED) != 0;
	s_dp.cfg.assr_cap         = (caps[DPCD_EDP_CONFIG_CAP] & DPCD_ASSR_CAP) != 0;
	s_dp.cfg.aux_rd_interval  = caps[DPCD_TRAINING_AUX_RD_INTERVAL] & DPCD_AUX_RD_INTERVAL_MASK;
	s_dp.cfg.link_bw          = cap_bw;
	s_dp.cfg.lane_count       = cap_lanes;

	dock_log_printf("DP: caps rev=0x%02X sink_bw=0x%02X->0x%02X sink_lanes=%u->%u ef=%u tps3=%u assr=%u aux_rd=%u",
	                caps[0], sink_bw, cap_bw, sink_lanes, cap_lanes,
	                s_dp.cfg.enhanced_framing ? 1u : 0u,
	                s_dp.cfg.tps3_supported ? 1u : 0u,
	                s_dp.cfg.assr_cap ? 1u : 0u,
	                s_dp.cfg.aux_rd_interval);

	/* Write NVIDIA source IEEE OUI (0x00044B) as Tegra L4T does. */
	static const u8 nv_oui[3] = { 0x00, 0x04, 0x4B };
	(void)_dpcd_write_buf(DPCD_SOURCE_IEEE_OUI, nv_oui, sizeof(nv_oui));

	/* 5. Lock PLL_D2 (74.250 MHz) and PLL_DP (270.000 MHz), enable DP2 & SOR1 clocks. */
	if (!_pll_d2_enable_74250khz())
	{
		dock_log_printf("DP: FAIL PLL_D2 lock timeout BASE=0x%08X", CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE));
		goto fail;
	}
	if (!_pll_dp_enable_270mhz())
	{
		dock_log_printf("DP: FAIL PLL_DP lock timeout BASE=0x%08X", CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE));
		goto fail;
	}
	dock_log_printf("DP: PLLs locked PLLD2=0x%08X PLLDP=0x%08X",
	                CLOCK(CLK_RST_CONTROLLER_PLLD2_BASE),
	                CLOCK(CLK_RST_CONTROLLER_PLLDP_BASE));

	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_W_SET) = BIT(CLK_W_DP2);

	/* Put SOR1 in reset, switch to safe clock, enable and deassert reset. */
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_X_SET) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_CLR) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_CLK_SOURCE_SOR1) = 0u; /* sor_safe */
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_SET) = BIT(CLK_X_SOR1);
	usleep(20);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_X_CLR) = BIT(CLK_X_SOR1);
	usleep(20);

	/* 6. Prepare SOR1 analog macro: prods, RTERM calibration, 5-step pad power-up. */
	_sor1_set_link_bw(s_dp.cfg.link_bw);
	_sor1_apply_prods(s_dp.cfg.link_bw);
	_sor1_rterm_cal();
	_sor1_dp_pad_power_up();
	dock_log_printf("DP: pad_up IO_DPD=0x%08X PLL0=0x%08X PLL1=0x%08X PLL2=0x%08X",
	                PMC(APBDEV_PMC_IO_DPD_STATUS),
	                _sor1_r(NV_SOR_PLL0), _sor1_r(NV_SOR_PLL1), _sor1_r(NV_SOR_PLL2));

	/* Configure external panel & macro clock select in DP_SPARE0. */
	u32 spare = _sor1_r(NV_SOR_DP_SPARE0);
	if (s_dp.cfg.assr_cap)
	{
		(void)_dpcd_write(DPCD_EDP_CONFIG_SET, 0x01u);
		spare |= SOR_SPARE_PANEL_INTERNAL;
	}
	else
	{
		spare &= ~SOR_SPARE_PANEL_INTERNAL;
	}
	spare |= SOR_SPARE_MACRO_SORCLK | SOR_SPARE_SEQ_ENABLE;
	_sor1_w(NV_SOR_DP_SPARE0, spare);

	/* 7. Run DisplayPort Link Training (with automatic HBR->RBR / lane fallback). */
	if (!_dp_apply_and_train(&s_dp.cfg))
	{
		dock_log_printf("DP: FAIL all link training configs failed");
		goto fail;
	}

	/* 8. Bring up DISPLAY_B scanning NYX_FB2_ADDRESS at 1280x720p60 & attach SOR1. */
	_display_b_setup_720p();
	if (!_sor1_attach_head1())
	{
		dock_log_printf("DP: FAIL sor1_attach_head1 failed");
		goto fail;
	}

	s_dp.active = true;
	dock_log_printf("DP: ENABLED OK! 1280x720p60 bw=0x%02X lanes=%u",
	                s_dp.cfg.link_bw, s_dp.cfg.lane_count);
	return true;

fail:
	dp_dock_disable();
	return false;
}

void dp_dock_disable(void)
{
	/* Never touch LDO8 on Switch Lite (Hoag). */
	if (fuse_read_hw_type() == FUSE_NX_HW_TYPE_HOAG)
		return;

	if (!s_dp.active && !s_dp.hw_powered && !s_dp.ldo8_on)
		return;

	bool dpaux_live = s_dp.hw_powered &&
	                  (CLOCK(CLK_RST_CONTROLLER_CLK_OUT_ENB_Y) & BIT(CLK_Y_DPAUX1)) &&
	                  !(CLOCK(CLK_RST_CONTROLLER_RST_DEVICES_Y) & BIT(CLK_Y_DPAUX1));
	bool sor1_live  = s_dp.hw_powered &&
	                  (CLOCK(CLK_RST_CONTROLLER_CLK_OUT_ENB_X) & BIT(CLK_X_SOR1)) &&
	                  !(CLOCK(CLK_RST_CONTROLLER_RST_DEVICES_X) & BIT(CLK_X_SOR1));

	/* Put DP sink to D3 power-save if DPAUX1 is live and HPD is still asserted. */
	if (dpaux_live)
	{
		if (_dpaux1_is_hpd_high())
			(void)_dpcd_write(DPCD_SET_POWER, DPCD_SET_POWER_D3);
	}

	/* Detach SOR1 and stop DISPLAY_B cleanly (NEVER touch SOR1 MMIO while held in reset!). */
	if (sor1_live)
	{
		_sor1_detach_and_stop_dc();
		_sor1_set_clk_mux(0u); /* Return to sor_safe */
		(void)_sor1_power_lanes(4u, false);
		_sor1_dp_pad_power_down();
	}
	else
	{
		s_dp.sor_attached = false;
		s_dp.pad_powered  = false;
		_sor1_detach_and_stop_dc();
	}

	/* Power down DPAUX1 hybrid pad. */
	if (dpaux_live)
	{
		_dpaux1_w(DPAUX_INTR_EN_AUX, 0u);
		_dpaux1_w(DPAUX_HYBRID_SPARE, 1u); /* Power down */
	}

	/* Assert resets & gate peripheral clocks. */
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_X_SET) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_X_CLR) = BIT(CLK_X_SOR1);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_Y_SET) = BIT(CLK_Y_DPAUX1);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_Y_CLR) = BIT(CLK_Y_DPAUX1);
	CLOCK(CLK_RST_CONTROLLER_RST_DEV_L_SET) = BIT(CLK_L_DISP2);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_L_CLR) = BIT(CLK_L_DISP2);
	CLOCK(CLK_RST_CONTROLLER_CLK_ENB_W_CLR) = BIT(CLK_W_DP2);
	clock_disable_sor_safe();

	/* Power down PLL_DP and PLL_D2. */
	_pll_dp_disable();
	_pll_d2_disable();

	/* Disable LDO8 (vdd-dp-pad) cleanly. */
	if (s_dp.ldo8_on)
	{
		max7762x_regulator_enable(REGULATOR_LDO8, false);
		s_dp.ldo8_on = false;
	}

	s_dp.active       = false;
	s_dp.hw_powered   = false;
	s_dp.pad_powered  = false;
	s_dp.sor_attached = false;
}

bool dp_dock_is_active(void)
{
	return s_dp.active;
}

bool dp_dock_check_hpd(void)
{
	if (!s_dp.active || !s_dp.hw_powered)
		return false;
	return _dpaux1_is_hpd_high();
}
