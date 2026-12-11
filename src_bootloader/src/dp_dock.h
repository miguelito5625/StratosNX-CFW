/*
 * StratosNX-CFW Bootloader - Bare-Metal Tegra210 / Tegra210B01 DisplayPort Driver
 *
 * Drives DISPLAY_B (Head 1) -> SOR1 -> DPAUX1 -> USB-C DP Alt-Mode -> Switch Dock HDMI
 * at CEA-861 1280x720p @ 60.00 Hz (74.250 MHz), scanning directly out of NYX_FB2_ADDRESS
 * (zero-copy simultaneous mirror of the 1280x720 landscape bootloader UI).
 */
#ifndef _DP_DOCK_H_
#define _DP_DOCK_H_

#include <utils/types.h>

/*
 * Bring up LDO8, PLL_D2 (74.25 MHz), PLL_DP (270 MHz), DPAUX1, SOR1, Link Training,
 * and DISPLAY_B (Head 1) at 1280x720p60 over the Dock HDMI bridge.
 *
 * max_lanes: lane count negotiated by dock_pd (typically 2 on V1/V2, 2 or 4 on OLED).
 * Returns true if link training & attach succeeded and HDMI output is live.
 * Always returns false cleanly on Switch Lite (Hoag).
 */
bool dp_dock_enable(u32 max_lanes);

/*
 * Cleanly detach SOR1, stop DISPLAY_B, put sink to D3 (if HPD still high),
 * power down SOR1 pads/DPD, gate clocks/PLLs, and disable LDO8.
 * Safe to call repeatedly or when inactive.
 */
void dp_dock_disable(void);

/* True while Dock DisplayPort / HDMI video output is active. */
bool dp_dock_is_active(void);

/* Check live DPAUX1 HPD status while active (returns false if cable/dock unplugged). */
bool dp_dock_check_hpd(void);

#endif /* _DP_DOCK_H_ */
