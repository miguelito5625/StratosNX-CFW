/*
 * StratosNX-CFW Bootloader - BM92T36 USB-PD / Nintendo Switch Dock Alt-Mode Driver
 *
 * Bare-metal polling state machine for the ROHM BM92T36 USB-C PD controller on
 * Nintendo Switch (Erista T210, Mariko T210B01, OLED Aula).
 * Negotiates USB-PD power contract, Data Role Swap to DFP, Nintendo Dock Alt-Mode
 * (VID 0x057E / PID 0x2003) or standard USB-C DisplayPort Alt-Mode (SVID 0xFF01),
 * configures DP lane pin assignment, starts HPD forwarding, and controls Dock LED.
 */
#ifndef _STRATOS_DOCK_PD_H_
#define _STRATOS_DOCK_PD_H_

#include <utils/types.h>

/*
 * Initialize BM92T36 USB-PD controller for Dock / DisplayPort Alt-Mode.
 * Safely returns false without touching hardware on Switch Lite (Hoag).
 */
bool dock_pd_init(void);

/*
 * Advance the BM92T36 USB-PD / VDM / DP Alt-Mode state machine.
 * Designed to be called periodically (~15-30 ms) from the bootloader loop.
 */
void dock_pd_poll(void);

/* Returns true if a USB-C cable / Dock is physically plugged in. */
bool dock_pd_is_plugged(void);

/* Returns true once BM92T36 has entered DP Alt-Mode and started HPD handling. */
bool dock_pd_is_dp_ready(void);

/* Returns negotiated DP lane count (2 or 4). */
u32 dock_pd_get_lanes(void);

/* Returns true if connected to an official Nintendo Switch Dock (057E:2003). */
bool dock_pd_is_nintendo_dock(void);

/*
 * Cleanly exit DP Alt-Mode, turn off Dock LED, disable VCONN/SPDSRC, and leave
 * BM92T36 in a clean state prior to payload chainloading or power-off.
 */
void dock_pd_shutdown(void);

#endif /* _STRATOS_DOCK_PD_H_ */
