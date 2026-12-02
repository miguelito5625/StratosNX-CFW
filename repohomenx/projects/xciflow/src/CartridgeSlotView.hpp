#pragma once

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

namespace xciflow {

// Minimalist dark recessed virtual cartridge slot with neon cyan/blue border,
// soft upward light projection onto the inserted cartridge, and a conditional
// green LED + "INSERTADO" status indicator beneath the slot (no title text).
//
// Rendered in two passes around the clipped center cartridge for accurate Z-order:
//   1. drawBack()  — behind the cartridge (ambient floor glow, dark recessed bay, back walls)
//   2. [Center cartridge drawn with hardware scissor clip at cutY]
//   3. drawFront() — over the cut line (upward cyan sheen on cartridge, recessed front lip,
//                    neon cyan U-rim, and conditional "● INSERTADO" indicator)
class CartridgeSlotView {
public:
    struct Layout {
        float screenW = 1280.f;
        float screenH = 720.f;
        float centerX = 640.f;
        float cartW = 264.f;     // Logical screen width of the inserted center cartridge
        float cutY = 600.f;      // Exact vertical clipping line (inner slot mouth)
        float backY = 582.f;     // Rear top edge of the perspective slot opening
        float frontY = 615.f;    // Front bottom edge of the perspective slot rim
        float backHalfW = 148.f; // Half-width at backY (narrower in 3D perspective)
        float frontHalfW = 162.f;// Half-width at frontY (wider in 3D perspective)
        float cornerR = 9.f;     // Smooth rounded corners on the front neon rim
        float labelY = 640.f;    // Vertical center for the "● INSERTADO" status label
    };

    struct DrawParams {
        Layout layout{};
        float vis = 0.f;         // 0..1 overall slot visibility (fade in/out)
        float glow = 0.f;        // 0..1 cyan neon glow intensity (ramps up during insertion)
        float labelAlpha = 0.f;  // 0..1 visibility of "● INSERTADO" (ONLY when actually mounted)
        float timeSec = 0.f;     // Animation clock for subtle cyan breathing shimmer
        bool mounting = false;   // Gentle cyan pulse while async mount is in progress
        const nxui::Texture* glowTex = nullptr; // Soft radial texture for smooth ambient glow
        nxui::Font* labelFont = nullptr;        // Font for "INSERTADO" indicator
    };

    // Computes resolution-proportional slot geometry aligned directly beneath the
    // center cartridge so clipping and borders align identically at 720p and 1080p.
    static Layout computeLayout(float screenW, float screenH, float cartScreenW, float cartBottomY);

    void drawBack(nxui::Renderer& r, const DrawParams& p) const;
    void drawFront(nxui::Renderer& r, const DrawParams& p) const;
};

} // namespace xciflow
