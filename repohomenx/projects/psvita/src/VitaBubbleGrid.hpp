#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace psvita {

// Iconic PlayStation Vita LiveArea 10-bubble staggered 3-4-3 honeycomb page grid.
// - Exact concentric cyan selection aura centered pixel-perfectly on the focused bubble
// - Underdamped harmonic spring physics for focus zoom, elastic bounce & neighbor repulsion
// - Coordinated LiveArea opening/closing choreography: peripheral bubbles scatter radially
//   toward screen edges with progressive defocus/blur & dissolve while the selected bubble
//   transitions into a 3D spinning sphere (and reverses seamlessly on B!)
// - Sequential randomized Zoom-In / Zoom-Out animations for USB-hotplugged XCI bubbles
class VitaBubbleGrid {
public:
    static constexpr int kPerPage = 10;
    static constexpr float kRestRadius = 74.f;

    struct UsbExitBubble {
        std::string pathKey;
        std::uint64_t id = 0;
        std::string name;
        int pageIdx = 0;
        int slotIdx = 0;
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.28f;
        bool sfxPlayed = false;
    };

    struct RenderParams {
        int focusIndex = 0;
        float pageScroll = 0.f;           // continuous vertical page index with spring inertia
        float edgeBounceY = 0.f;          // elastic rubber-band offset when bumping page limits
        int mountedIndex = -1;
        int runningIndex = -1;
        float nowSec = 0.f;
        float alpha = 1.f;
        float liveAreaTransition = 0.f;   // 0 = Home grid, 0..1 = LiveArea transition scalar
        float scatterProgress = 0.f;      // HTML radial scatter (0 = grid, 1 = dispersed; <0 on elastic return)
        float scatterAlpha = 1.f;         // HTML peripheral bubble fade (1 = visible, 0 = dispersed)
        bool hideSelectedBubble = false;  // Matches HTML .launching-hidden while 3D sphere flies
        nxui::Vec2 scatterOrigin{640.f, 360.f};
        std::uint64_t transitionItemId = 0;
        bool isTvMode = false;
        // Optional USB enter progress (0..1 per lowercase xciPath) and exiting USB bubbles
        const std::unordered_map<std::string, float>* usbEnterProgress = nullptr;
        const std::vector<UsbExitBubble>* usbExiting = nullptr;
        // Optional OpenPak + Pando active player counts indexed by 64-bit Title ID
        const cards::OnlineCountsMap* nextendoPlayers = nullptr;
    };

    static int totalPages(int itemCount);
    static int pageOf(int index);
    static int slotOf(int index);
    static int rowOfSlot(int slot);
    static int colOfSlot(int slot);
    static nxui::Vec2 slotCenter(int slot, bool isTvMode = false);

    // Computes the exact live screen center & radius of a given item index (used so LiveArea's
    // 3D sphere transition starts and lands on the exact pixel of the bubble!).
    void queryBubblePose(int itemIndex, std::uint64_t itemId, float pageScroll,
                         float edgeBounceY, float nowSec, bool isTvMode,
                         nxui::Vec2& outCenter, float& outRadius) const;

    static int navigate(int currentIndex, int itemCount, int dx, int dy,
                        float& preferredX, bool& outPageChanged);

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

    std::unordered_map<std::uint64_t, SpringState> m_focusSprings;
    std::uint64_t m_rippleItemId = 0;
    float m_rippleProgress = 1.f;
};

} // namespace psvita
