#pragma once

#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

namespace xciflow {

enum class SlotLedMode {
    Off,
    Mounting, // Pulsing blue/cyan
    Mounted,  // Solid bright cyan-teal
    Ejecting, // Pulsing amber
    Error,    // Flashing red
};

// Dark bottom-center Nintendo Switch cartridge reader slot with status LED.
// Drawn in two passes: drawBack() behind the centered cartridge, and drawFront()
// in front of the cartridge so it visually slides inside the slot mouth.
class CartridgeSlotView {
public:
    // Y coordinate of the top mouth of the slot when fully visible (vis = 1.0).
    // Used to clip the bottom portion of the inserted cartridge cleanly.
    float slotMouthY(float vis) const;

    void drawBack(nxui::Renderer& r, float vis) const;
    void drawFront(nxui::Renderer& r, float vis, SlotLedMode ledMode, float timeSec) const;
};

} // namespace xciflow
