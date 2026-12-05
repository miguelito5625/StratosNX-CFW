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
// - Row 0: 3 bubbles
// - Row 1: 4 bubbles (offset half-column wider)
// - Row 2: 3 bubbles
// Supports smooth vertical page sliding, spring selection zoom, organic breathing float,
// right-edge vertical page dots, spatial D-pad/stick navigation, and touch hit-testing.
class VitaBubbleGrid {
public:
    static constexpr int kPerPage = 10;

    struct RenderParams {
        int focusIndex = 0;
        float pageScroll = 0.f;      // continuous vertical page index (0.0, 1.0, ...)
        int mountedIndex = -1;
        int runningIndex = -1;
        float nowSec = 0.f;
        float alpha = 1.f;
        float cardOpenProgress = 0.f; // 0..1 subtly dims/recedes background bubbles when LiveArea card opens
        bool isTvMode = false;
    };

    static int totalPages(int itemCount);
    static int pageOf(int index);
    static int slotOf(int index);
    static int rowOfSlot(int slot);
    static int colOfSlot(int slot);
    static nxui::Vec2 slotCenter(int slot, bool isTvMode = false);

    // Spatial 2D navigation across the staggered 3-4-3 bubble layout and vertical pages.
    // Returns the new item index (or currentIndex if unchanged). Sets outPageChanged when crossing pages.
    static int navigate(int currentIndex, int itemCount, int dx, int dy,
                        float& preferredX, bool& outPageChanged);

    void update(float dt, int focusIndex, const std::vector<cards::Game>& items);

    void draw(nxui::Renderer& r,
              const std::vector<cards::Game>& items,
              VitaArtCache& art,
              nxui::Font* labelFont,
              nxui::Font* badgeFont,
              const RenderParams& params);

    // Returns global item index if (x, y) hits a bubble on the current page, else -1.
    static int hitTestBubble(float x, float y, int itemCount, float pageScroll, bool isTvMode = false);

    // Returns page index if (x, y) hits the right-side vertical page dots, else -1.
    static int hitTestPageDot(float x, float y, int pageCount);

private:
    void drawPage(nxui::Renderer& r,
                  const std::vector<cards::Game>& items,
                  int pageIdx,
                  float pageOffsetY,
                  float pageAlpha,
                  VitaArtCache& art,
                  nxui::Font* labelFont,
                  nxui::Font* badgeFont,
                  const RenderParams& params);

    void drawPageIndicators(nxui::Renderer& r, int pageCount, float pageScroll, float alpha) const;

    // Per-item smooth focus emphasis (0..1) for spring zoom & halo glow
    std::unordered_map<std::uint64_t, float> m_focusAnim;
};

} // namespace psvita
