#pragma once

#include "CartridgeArt.hpp"
#include "CartridgeSlotView.hpp"
#include "Library.hpp"
#include <nxui/core/Renderer.hpp>
#include <functional>
#include <vector>

namespace xciflow {

// 3D CoverFlow / WiiFlow horizontal perspective carousel for both
// Nintendo Switch cartridges and rounded-square application icons.
class FlowCarousel {
public:
    struct ExitingItem {
        std::uint64_t id = 0;
        float relD = 0.f;      // Frozen relative slot (idx - scroll) at disconnect
        float progress = 0.f;  // 0 = in-place, 1 = fully exited downward & faded out
    };

    struct RenderParams {
        ArtStyle style = ArtStyle::Cartridge;
        float scroll = 0.f;
        int focusIndex = 0;
        int mountedIndex = -1;     // Index of mounted cartridge (or -1)
        int runningIndex = -1;     // Index of currently running app/game (or -1)
        float slotVis = 0.f;       // 0..1 visibility of bottom reader slot
        float insertT = 0.f;       // 0..1 vertical insertion depth of focused cartridge
        SlotLedMode ledMode = SlotLedMode::Off;
        float nowSec = 0.f;
        float alpha = 1.f;
        const std::vector<float>* enterProgress = nullptr;      // Optional per-item 0..1 enter progress
        const std::vector<ExitingItem>* exitingItems = nullptr; // Optional disconnecting USB ghost cartridges
    };

    void draw(nxui::Renderer& r,
              const std::vector<cards::Game>& items,
              CartridgeArtCache& artCache,
              const CartridgeSlotView& slotView,
              const RenderParams& params) const;

    // Hit-test for touch taps: returns item index (or -1).
    int hitTest(float x, float y, int itemCount, float scroll, ArtStyle style) const;

    // Hit-test for minimalist left/right arrows: returns -1 (left), +1 (right), or 0 (none).
    int hitTestArrow(float x, float y) const;
};

} // namespace xciflow
