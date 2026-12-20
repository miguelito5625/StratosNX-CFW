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
//   - Light minimalist Wii aesthetic with subtle horizontal scanlines & rounded metallic TV frames
//   - Configurable grid zoom defaulting to classic 4x3 (12 channels/page), adjustable via (-)/(+)
//   - Smooth 60 FPS page-slide transitions, focus hover scaling (1.0 -> 1.055), & floating info card
//   - Full-screen Channel Preview with exact tile-to-fullscreen Zoom-In (360 ms ease-out) and
//     Zoom-Out (340 ms ease-in-out), horizontal (<) / (>) channel switching, and glossy Wii buttons
class WiiChannelView {
public:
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
        ZoomOut,
        ZoomIn,
        Mail,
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
        const std::map<std::uint64_t, int>* nextendoPlayers = nullptr;
        bool nextendoEnabled = true;
        float nowSec = 0.f;
        float viewMix = 1.f;       // 0..1 transition blend from dark carousel -> Wii Channels
        float introAlpha = 1.f;
        int pressedZone = 0;       // Optional visual press highlight
        int pendingNotifications = 0;
    };

    WiiChannelView() = default;
    ~WiiChannelView() = default;

    // Pre-bakes tiny GPU scanline/pattern textures once (92 KB VRAM total) for 1-quad 60 FPS backdrops.
    void initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren);
    void clearGpuResources();

    // Grid dimensions & pagination math (pure, unit-testable)
    // Zoom levels: 0 = 5x3 (15/page), 1 = 4x3 (12/page, default), 2 = 3x2 (6/page).
    int zoomLevel() const { return m_zoomLevel; }
    void setZoomLevel(int level);
    bool stepZoom(int delta);
    int gridCols() const;
    int gridRows() const;
    int channelsPerPage() const { return gridCols() * gridRows(); }
    int totalPages(int itemCount) const;
    int pageForIndex(int itemIdx) const;
    int currentPage() const { return m_currentPage; }
    nxui::Rect computeCellRect(int slotInPage) const;
    nxui::Rect computeCellRectForIndex(int itemIdx) const;

    // Keeps page & focus scale animations synchronized with external selection changes.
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
    void notifyChannelStepped(int direction); // -1 = prev, +1 = next (triggers smooth horizontal slide)

    // Advances all 60 FPS animations; returns true while animating.
    bool update(float dt, Category activeCategory, int selectedIndex, int itemCount);
    bool isAnimating() const;

    // Renders the complete Wii Channels experience (grid + bars + full-screen channel zoom overlay).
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
    static constexpr int kMaxSlots = 15; // Max slots per page (5x3)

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
                      nxui::Font* titleFont,
                      nxui::Font* subFont,
                      const DrawParams& params,
                      int pageIdx,
                      float offsetX,
                      float gridScale,
                      float alpha,
                      bool drawHoverCard);
    void drawSingleChannelTile(nxui::Renderer& r,
                               const nxui::Rect& rect,
                               const cards::Game* item,
                               const nxui::Texture* thumbTex,
                               float thumbFade,
                               bool isFocused,
                               bool isMounted,
                               bool isRunning,
                               int nextendoCount,
                               nxui::Font* tabFont,
                               nxui::Font* subFont,
                               float nowSec,
                               float alpha) const;
    void drawFloatingMetaCard(nxui::Renderer& r,
                              const nxui::Rect& anchorCell,
                              int rowInPage,
                              const cards::Game& item,
                              bool isMounted,
                              bool isRunning,
                              bool hasNextendo,
                              int nextendoPlayers,
                              const DrawParams& params,
                              nxui::Font* tabFont,
                              nxui::Font* titleFont,
                              nxui::Font* subFont,
                              float alpha) const;
    void drawFullScreenChannel(nxui::Renderer& r,
                               const std::vector<cards::Game>& items,
                               CartridgeArtCache& artCache,
                               const BannerArtCache& bannerCache,
                               nxui::Font* tabFont,
                               nxui::Font* titleFont,
                               nxui::Font* subFont,
                               const DrawParams& params,
                               float masterAlpha);

    // Pre-baked backdrop textures (16x720 Wii menu stripes, 64x64 subtle channel diamond pattern)
    nxui::Texture m_menuBgTex;
    nxui::Texture m_channelBgTex;

    // Grid & pagination state
    int m_zoomLevel = 1; // Default 1 => 4x3 (12 channels/page)
    int m_currentPage = 0;
    int m_prevPage = 0;
    float m_pageSlideT = 1.f;  // 0..1 horizontal page-flip progress
    int m_pageSlideDir = 0;    // -1 = sliding from left, +1 = sliding from right

    // Smooth tab indicator & per-slot hover scale springs
    float m_tabPos = 0.f;
    std::array<float, kMaxSlots> m_slotHover{};
    float m_hoverCardAlpha = 0.f;
    int m_lastHoveredIdx = -1;

    // Full-screen Channel Zoom-In / Zoom-Out & horizontal switch animation
    ChannelPhase m_channelPhase = ChannelPhase::Closed;
    float m_channelAnimT = 0.f;     // 0 = tile rect, 1 = full-screen
    nxui::Rect m_channelOriginRect{};
    float m_channelSlide = 0.f;     // -1..+1 smooth horizontal slide on (<) / (>) inside fullscreen

    // Cached interactive rects for crisp touch hit-testing
    std::array<nxui::Rect, TopCategoryBar::kTabCount> m_tabRects{};
    nxui::Rect m_settingsRect{};
    nxui::Rect m_modeBtnRect{};
    nxui::Rect m_zoomOutRect{};
    nxui::Rect m_zoomInRect{};
    nxui::Rect m_pagePrevBarRect{};
    nxui::Rect m_pageNextBarRect{};
    nxui::Rect m_pagePrevSideRect{};
    nxui::Rect m_pageNextSideRect{};
    nxui::Rect m_mailBtnRect{};

    nxui::Rect m_chanBackRect{};
    nxui::Rect m_chanPrimaryRect{};
    nxui::Rect m_chanSecondaryRect{};
    nxui::Rect m_chanPrevRect{};
    nxui::Rect m_chanNextRect{};
};

} // namespace xciflow
