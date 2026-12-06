#pragma once

#include "CartridgeArt.hpp"
#include "CartridgeSlotView.hpp"
#include "Library.hpp"
#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <map>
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
        int mountedIndex = -1;     // Index of currently mounted cartridge (or -1)
        int slotCartIndex = -1;    // Sole cartridge index eligible for slot insertion & clipping
        int runningIndex = -1;     // Index of currently running app/game (or -1)
        float slotVis = 0.f;       // 0..1 visibility of minimalist virtual slot
        float slotGlow = 0.f;      // 0..1 neon glow intensity
        float slotImpactFlash = 0.f; // 0..1 synchronized impact glow pulse on seating
        float insertDepth = 0.f;   // Eased 0..~1.02 vertical descent into slot (~47% submerged at 1.0)
        float labelAlpha = 0.f;    // 0..1 opacity of "● INSERTADO" beneath slot
        bool slotMounting = false; // Gentle pulse while async mount is running
        nxui::Color slotAccent = CartridgeSlotView::defaultAccent(); // Dominant Ambient Glow color (#00D2FF fallback)
        float nowSec = 0.f;
        float alpha = 1.f;
        const nxui::Texture* glowTex = nullptr;
        nxui::Font* slotFont = nullptr;
        const SlotParticlePool* particles = nullptr;
        const std::vector<float>* enterProgress = nullptr;      // Optional per-item 0..1 enter progress
        const std::vector<ExitingItem>* exitingItems = nullptr; // Optional disconnecting USB ghost cartridges
        const std::map<std::uint64_t, int>* nextendoPlayers = nullptr; // Optional Nextendo counts by Title ID
    };

    // Single source of truth for resolution-proportional slot layout (shared with particle emitter)
    static CartridgeSlotView::Layout computeSlotLayout(float screenW, float screenH);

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
