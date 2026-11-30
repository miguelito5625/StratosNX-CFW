#include "CartridgeSlotView.hpp"
#include <algorithm>
#include <cmath>

namespace xciflow {
namespace {

constexpr float kSlotW       = 476.f;
constexpr float kSlotH       = 190.f;
constexpr float kSlotX       = (1280.f - kSlotW) * 0.5f;
constexpr float kSlotShownY  = 548.f;
constexpr float kSlotHiddenY = 740.f;

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

} // namespace

float CartridgeSlotView::slotMouthY(float vis) const {
    const float e = easeOutCubic(vis);
    const float topY = kSlotHiddenY + (kSlotShownY - kSlotHiddenY) * e;
    // The mouth sits slightly below the top lip bevel so the cartridge enters inside.
    return topY + 86.f;
}

void CartridgeSlotView::drawBack(nxui::Renderer& r, float vis) const {
    if (vis <= 0.005f) return;
    const float e = easeOutCubic(vis);
    const float y = kSlotHiddenY + (kSlotShownY - kSlotHiddenY) * e;

    // Soft ambient shadow behind the slot housing
    r.drawRoundedRect({kSlotX - 18.f, y - 10.f, kSlotW + 36.f, kSlotH + 24.f},
                      nxui::Color(0.f, 0.f, 0.f, 0.42f * e), 32.f);

    // Outer top lip / back housing rim (visible behind the inserted cartridge)
    const nxui::Rect outer{kSlotX, y, kSlotW, kSlotH};
    r.drawRoundedRect(outer, nxui::Color(0.18f, 0.19f, 0.22f, e), 26.f);
    r.drawRoundedRectOutline(outer, nxui::Color(0.34f, 0.37f, 0.42f, 0.72f * e), 26.f, 2.0f);

    // Inner recessed bay
    const nxui::Rect bay{kSlotX + 12.f, y + 12.f, kSlotW - 24.f, 94.f};
    r.drawRoundedRect(bay, nxui::Color(0.12f, 0.13f, 0.15f, e), 16.f);
    r.drawRoundedRectOutline(bay, nxui::Color(0.28f, 0.30f, 0.35f, 0.55f * e), 16.f, 1.4f);

    // Dark recessed cartridge mouth cavity
    const float mouthW = 352.f;
    const float mouthX = (1280.f - mouthW) * 0.5f;
    r.drawRoundedRect({mouthX, y + 48.f, mouthW, 44.f},
                      nxui::Color(0.03f, 0.03f, 0.04f, e), 8.f);

    // Decorative vertical vent/groove on left shoulder (matches reference image 2)
    r.drawRoundedRect({kSlotX + 34.f, y + 32.f, 7.f, 44.f},
                      nxui::Color(0.05f, 0.06f, 0.07f, 0.92f * e), 3.5f);
}

void CartridgeSlotView::drawFront(nxui::Renderer& r, float vis, SlotLedMode ledMode, float timeSec) const {
    if (vis <= 0.005f) return;
    const float e = easeOutCubic(vis);
    const float y = kSlotHiddenY + (kSlotShownY - kSlotHiddenY) * e;
    const float frontY = y + 84.f;

    // Front lip bevel covering the lower portion of the inserted cartridge
    const nxui::Rect frontLip{kSlotX + 8.f, frontY, kSlotW - 16.f, 120.f};
    r.drawRoundedRect(frontLip, nxui::Color(0.15f, 0.16f, 0.19f, e), 16.f);

    // Subtle top metallic highlight edge along the slot mouth
    r.drawRect({kSlotX + 22.f, frontY + 1.f, kSlotW - 44.f, 2.f},
               nxui::Color(0.36f, 0.39f, 0.45f, 0.55f * e));

    // Lower darker chassis face
    const nxui::Rect lowerBody{kSlotX - 4.f, frontY + 26.f, kSlotW + 8.f, 110.f};
    r.drawRoundedRect(lowerBody, nxui::Color(0.09f, 0.10f, 0.12f, e), 12.f);
    r.drawRect({kSlotX + 8.f, frontY + 26.f, kSlotW - 16.f, 1.5f},
               nxui::Color(0.24f, 0.26f, 0.30f, 0.65f * e));

    // Status LED on the right shoulder of the slot
    const nxui::Vec2 ledPos{kSlotX + kSlotW - 38.f, y + 54.f};

    // Dark recessed bezel around LED
    r.drawCircle(ledPos, 7.5f, nxui::Color(0.05f, 0.06f, 0.07f, 0.95f * e), 20);

    nxui::Color ledCol(0.18f, 0.20f, 0.24f, 0.65f * e);
    float glowAlpha = 0.f;
    const float pulse = 0.5f + 0.5f * std::sin(timeSec * 8.5f);

    switch (ledMode) {
        case SlotLedMode::Mounting:
            ledCol = nxui::Color(0.18f, 0.66f, 1.0f, (0.45f + 0.55f * pulse) * e);
            glowAlpha = (0.20f + 0.35f * pulse) * e;
            break;
        case SlotLedMode::Mounted:
            ledCol = nxui::Color(0.24f, 0.92f, 0.84f, e);
            glowAlpha = 0.34f * e;
            break;
        case SlotLedMode::Ejecting:
            ledCol = nxui::Color(1.0f, 0.72f, 0.22f, (0.45f + 0.55f * pulse) * e);
            glowAlpha = (0.18f + 0.30f * pulse) * e;
            break;
        case SlotLedMode::Error:
            ledCol = nxui::Color(1.0f, 0.24f, 0.24f, (0.5f + 0.5f * pulse) * e);
            glowAlpha = 0.42f * e;
            break;
        case SlotLedMode::Off:
        default:
            break;
    }

    if (glowAlpha > 0.01f) {
        r.drawCircle(ledPos, 15.f, ledCol.withAlpha(glowAlpha * 0.45f), 24);
        r.drawCircle(ledPos, 9.5f, ledCol.withAlpha(glowAlpha * 0.85f), 24);
    }
    r.drawCircle(ledPos, 4.4f, ledCol, 20);
    if (ledMode != SlotLedMode::Off) {
        r.drawCircle({ledPos.x - 1.2f, ledPos.y - 1.2f}, 1.5f,
                     nxui::Color(1.f, 1.f, 1.f, 0.72f * e), 12);
    }
}

} // namespace xciflow
