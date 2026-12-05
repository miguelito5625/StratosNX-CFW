#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace psvita {

// Iconic PlayStation Vita LiveArea 10-bubble staggered 3-4-3 honeycomb page grid.
// Faithfully modeled after the official PS Vita HOME screen:
// - Large glossy 3D spherical bubbles (148px rest diameter) in 3-4-3 honeycomb symmetry
// - Underdamped harmonic spring physics on focus zoom, elastic bounce, and neighbor repulsion
// - Concentric glowing electric-cyan double aura + expanding selection ripple ring
// - Vertical page indicator dots with luminous glow on the LEFT edge
// - Glossy silver directional arrow (▸) on the RIGHT edge
// - Smooth depth recession (scale 1.0 -> 0.89 + dim) when the LiveArea film unfolds over it
class VitaBubbleGrid {
public:
    static constexpr int kPerPage = 10;

    struct RenderParams {
        int focusIndex = 0;
        float pageScroll = 0.f;        // continuous vertical page index with spring inertia
        float edgeBounceY = 0.f;       // elastic rubber-band offset when bumping page limits
        int mountedIndex = -1;
        int runningIndex = -1;
        float nowSec = 0.f;
        float alpha = 1.f;
        float liveAreaProgress = 0.f;  // 0..1 smoothly pushes bubble grid back into 3D depth
        bool isTvMode = false;
    };

    static int totalPages(int itemCount);
    static int pageOf(int index);
    static int slotOf(int index);
    static int rowOfSlot(int slot);
    static int colOfSlot(int slot);
    static nxui::Vec2 slotCenter(int slot, bool isTvMode = false);

    // Spatial 2D navigation across the staggered 3-4-3 bubble layout and vertical pages.
    // Returns the new item index (or currentIndex if at boundary). Sets outPageChanged when crossing pages.
    static int navigate(int currentIndex, int itemCount, int dx, int dy,
                        float& preferredX, bool& outPageChanged);

    // Triggers the expanding cyan selection ripple & elastic focus kick on the newly selected bubble.
    void notifySelectionChanged(std::uint64_t newItemId);

    void update(float dt, int focusIndex, const std::vector<cards::Game>& items);

    void draw(nxui::Renderer& r,
              const std::vector<cards::Game>& items,
              VitaArtCache& art,
              nxui::Font* labelFont,
              nxui::Font* badgeFont,
              const RenderParams& params);

    static int hitTestBubble(float x, float y, int itemCount, float pageScroll, bool isTvMode = false);
    static int hitTestPageDot(float x, float y, int pageCount);
    static bool hitTestRightArrow(float x, float y);

private:
    struct SpringState {
        float value = 0.f;
        float vel = 0.f;
    };

    void drawPage(nxui::Renderer& r,
                  const std::vector<cards::Game>& items,
                  int pageIdx,
                  float pageOffsetY,
                  float pageAlpha,
                  VitaArtCache& art,
                  nxui::Font* labelFont,
                  nxui::Font* badgeFont,
                  const RenderParams& params);

    void drawLeftPageIndicators(nxui::Renderer& r, int pageCount, float pageScroll, float alpha) const;
    void drawRightNavArrow(nxui::Renderer& r, float nowSec, float alpha) const;

    // Per-item underdamped spring (0 = rest, 1 = focused with smooth elastic overshoot)
    std::unordered_map<std::uint64_t, SpringState> m_focusSprings;

    // Expanding cyan ripple emitted whenever selection lands on a bubble
    std::uint64_t m_rippleItemId = 0;
    float m_rippleProgress = 1.f;
};

} // namespace psvita
