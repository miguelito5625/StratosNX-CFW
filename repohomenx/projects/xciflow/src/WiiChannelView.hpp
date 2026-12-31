#pragma once

#include "BannerArtCache.hpp"
#include "CartridgeArt.hpp"
#include "Library.hpp"
#include "TopCategoryBar.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xciflow {

// Modular Wii Menu ("Modo Canales") renderer, layout calculator, animation controller,
// and touch hit-tester — fully decoupled from FlowCarousel / CoverFlowView.
//
// Features:
//   - Fixed classic 3x2 grid (6 channels/page) with rounded metallic TV-frame bezels
//   - Smooth Light <-> Dark Wii aesthetic toggled via Minus (-) with 60 FPS color blending
//   - Iconic Nintendo Wii pointing hand cursor gliding smoothly between channels (no floating info card)
//   - Smooth per-channel staggered Zoom-In entrance animation when entering Modo Canales via (X)
//   - Full-screen Channel Preview with exact tile-to-fullscreen Zoom-In (360 ms ease-out) and
//     Zoom-Out (340 ms ease-in-out), horizontal (<) / (>) switching, and glossy Wii pills
class WiiChannelView {
public:
    static constexpr int kGridCols = 3;
    static constexpr int kGridRows = 2;
    static constexpr int kChannelsPerPage = kGridCols * kGridRows; // 6 channels per page

    enum class ChannelPhase {
        Closed = 0,
        Opening,
        Open,
        Closing,
    };

    enum class GridHitKind {
        None = 0,
        Tab,
        Settings,
        Channel,
        PagePrev,
        PageNext,
        ModeSwitch,
        ThemeToggle,
    };

    struct GridHit {
        GridHitKind kind = GridHitKind::None;
        int index = -1; // Tab index (0..2) or item index (0..itemCount-1)
    };

    enum class ChannelHitKind {
        None = 0,
        Back,
        Primary,
        Secondary, // Compact Eject / Close action when mounted or running
        PrevChannel,
        NextChannel,
    };

    struct DrawParams {
        Category activeCategory = Category::Cartridges;
        int selectedIndex = 0;
        int mountedIndex = -1;
        int runningIndex = -1;
        bool hasMountedAny = false;
        bool isBusy = false;
        std::string statusNote;
        cards::XciStorageSummary storage{};
        TopCategoryBar::ClockState clock{};
        TopCategoryBar::SystemStatus sysStatus{};
        const cards::OnlineCountsMap* nextendoPlayers = nullptr;
        bool nextendoEnabled = true;
        float nowSec = 0.f;
        float viewMix = 1.f;       // 0..1 transition blend from dark carousel -> Wii Channels
        float introAlpha = 1.f;
    };

    WiiChannelView() = default;
    ~WiiChannelView() = default;

    // Pre-bakes tiny GPU scanline backdrops (Light & Dark) + crisp 2x Wii hand cursor texture once.
    void initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren);
    void clearGpuResources();

    // Fixed 3x2 grid & pagination helpers
    int gridCols() const { return kGridCols; }
    int gridRows() const { return kGridRows; }
    int channelsPerPage() const { return kChannelsPerPage; }
    int totalPages(int itemCount) const;
    int pageForIndex(int itemIdx) const;
    int currentPage() const { return m_currentPage; }
    nxui::Rect computeCellRect(int slotInPage) const;
    nxui::Rect computeCellRectForIndex(int itemIdx) const;

    // Smooth Light <-> Dark theme toggle (bound to Minus button)
    bool isDarkMode() const { return m_darkMode; }
    void setDarkMode(bool dark, bool animate = true);
    bool toggleDarkMode();

    // Triggers staggered per-tile Zoom-In entrance choreography when entering Wii mode (X)
    void triggerEntranceAnim();

    // Keeps page, hover scale, & Wii hand cursor synced with external selection changes
    void syncSelection(int selectedIndex, int itemCount, bool animatePage = true);
    void onCategoryChanged(int selectedIndex, int itemCount);

    // Full-screen Channel Preview lifecycle
    ChannelPhase channelPhase() const { return m_channelPhase; }
    bool isChannelOpen() const { return m_channelPhase != ChannelPhase::Closed; }
    bool isChannelInteractive() const { return m_channelPhase == ChannelPhase::Open; }
    bool isChannelAnimating() const {
        return m_channelPhase == ChannelPhase::Opening ||
               m_channelPhase == ChannelPhase::Closing ||
               std::abs(m_channelSlide) > 0.004f;
    }
    void openChannel(int itemIdx);
    void closeChannel(int currentItemIdx);
    void forceCloseChannel();
    void notifyChannelStepped(int direction); // -1 = prev, +1 = next

    // Advances all 60 FPS animations; returns true while animating.
    bool update(float dt, Category activeCategory, int selectedIndex, int itemCount);
    bool isAnimating() const;

    // Renders the complete Wii Channels experience (3x2 grid + Wii hand cursor + bars + full-screen channel).
    void draw(nxui::Renderer& r,
              const std::vector<cards::Game>& items,
              CartridgeArtCache& artCache,
              const BannerArtCache& bannerCache,
              nxui::Font* tabFont,
              nxui::Font* titleFont,
              nxui::Font* subFont,
              const DrawParams& params);

    // Touch hit-testing in 1280x720 logical coordinates
    GridHit hitTestGrid(float x, float y, int itemCount) const;
    ChannelHitKind hitTestChannel(float x, float y, bool hasSecondary, int itemCount) const;

private:
    void drawWiiBackdrop(nxui::Renderer& r, float alpha) const;
    void drawChannelBackdrop(nxui::Renderer& r, const nxui::Rect& bounds, float radius,
                             const cards::Game& item, const nxui::Texture* watermarkTex,
                             float alpha) const;
    void drawTopBar(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
                    const DrawParams& params, float alpha);
    void drawBottomBar(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                       const DrawParams& params, int itemCount, float alpha);
    void drawGridPage(nxui::Renderer& r,
                      const std::vector<cards::Game>& items,
                      CartridgeArtCache& artCache,
                      nxui::Font* tabFont,
                      nxui::Font* subFont,
                      const DrawParams& params,
                      int pageIdx,
                      float offsetX,
                      float alpha,
                      bool isActivePage);
    void drawSingleChannelTile(nxui::Renderer& r,
                               const nxui::Rect& rect,
                               const cards::Game* item,
                               const nxui::Texture* thumbTex,
                               float thumbFade,
                               bool isFocused,
                               bool isMounted,
                               bool isRunning,
                               bool hasOnline,
                               int openpakCount,
                               int pandoCount,
                               nxui::Font* tabFont,
                               nxui::Font* subFont,
                               float nowSec,
                               float alpha) const;
    void drawWiiHandCursor(nxui::Renderer& r, float nowSec, float alpha) const;
    void drawFullScreenChannel(nxui::Renderer& r,
                               const std::vector<cards::Game>& items,
                               CartridgeArtCache& artCache,
                               const BannerArtCache& bannerCache,
                               nxui::Font* tabFont,
                               nxui::Font* titleFont,
                               nxui::Font* subFont,
                               const DrawParams& params,
                               float masterAlpha);

    // Pre-baked backdrop & cursor textures
    nxui::Texture m_menuBgLightTex;
    nxui::Texture m_menuBgDarkTex;
    nxui::Texture m_channelBgLightTex;
    nxui::Texture m_channelBgDarkTex;
    nxui::Texture m_handCursorTex;

    // Light <-> Dark Wii mode interpolation (0.0 = Light, 1.0 = Dark)
    bool m_darkMode = false;
    float m_darkBlend = 0.f;

    // Pagination & page slide
    int m_currentPage = 0;
    int m_prevPage = 0;
    float m_pageSlideT = 1.f;
    int m_pageSlideDir = 0;

    // Per-tile staggered Zoom-In entrance animation
    bool m_enterAnimActive = false;
    float m_enterAnimElapsed = 10.f;

    // Smooth tab indicator, per-slot hover scale springs & gliding Wii hand cursor
    float m_tabPos = 0.f;
    std::array<float, kChannelsPerPage> m_slotHover{};
    float m_cursorX = 640.f;
    float m_cursorY = 330.f;
    bool m_cursorInit = false;
    float m_cursorAlpha = 0.f;

    // Full-screen Channel Zoom-In / Zoom-Out & horizontal switch animation
    ChannelPhase m_channelPhase = ChannelPhase::Closed;
    float m_channelAnimT = 0.f;
    nxui::Rect m_channelOriginRect{};
    float m_channelSlide = 0.f;

    // Cached interactive rects for crisp touch hit-testing
    std::array<nxui::Rect, TopCategoryBar::kTabCount> m_tabRects{};
    nxui::Rect m_settingsRect{};
    nxui::Rect m_modeBtnRect{};
    nxui::Rect m_themeBtnRect{};
    nxui::Rect m_pagePrevBarRect{};
    nxui::Rect m_pageNextBarRect{};
    nxui::Rect m_pagePrevSideRect{};
    nxui::Rect m_pageNextSideRect{};

    nxui::Rect m_chanBackRect{};
    nxui::Rect m_chanPrimaryRect{};
    nxui::Rect m_chanSecondaryRect{};
    nxui::Rect m_chanPrevRect{};
    nxui::Rect m_chanNextRect{};
};

} // namespace xciflow
