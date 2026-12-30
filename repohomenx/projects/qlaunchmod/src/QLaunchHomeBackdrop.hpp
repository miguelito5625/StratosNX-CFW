#pragma once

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
#include <string>
#include <vector>

namespace qlaunchmod {

enum class HomeFocusZone {
    Profile = 0,
    Games   = 1,
    Actions = 2,
};

struct HomeTileEntry {
    cards::Game game;
    bool isXciShortcut = false;
    bool isMounted = false;
    bool isRunning = false;
};

class QLaunchHomeBackdrop {
public:
    static constexpr int kActionCount = 5;

    struct DrawParams {
        bool darkMode = false;
        float nowSec = 0.f;
        float overlayAnim = 0.f; // 0 = base HOME interactive, 1 = overlay open
        HomeFocusZone focusZone = HomeFocusZone::Actions;
        int focusedTile = 0;
        float tileScroll = 0.f;
        int focusedAction = 0;
        std::uint64_t mountedTitleId = 0;
        std::uint64_t runningTitleId = 0;
        const nxui::Texture* userAvatar = nullptr;
        std::string userName;
        int hour24 = 14;
        int minute = 16;
        xciflow::TopCategoryBar::SystemStatus sysStatus{};
        bool showBaseControlHints = true;
        bool suppressBaseFocus = false;
        bool focusedTileIsRunning = false;
        bool showPersistentSlot = false;
        std::uint64_t mountedCartArtId = 0;
        std::string mountedCartName;
        float insertedBubbleAlpha = 0.f;
        int hiddenTileIndex = -1;
        const cards::OnlineCountsMap* onlinePlayers = nullptr;
    };

    struct LoadedActionIcon {
        int slot = 0;
        std::vector<std::uint8_t> bytes;
    };

    void initResources(nxui::GpuDevice& gpu, nxui::Renderer& ren);
    static std::vector<LoadedActionIcon> readActionIconFiles();
    void uploadActionIcons(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                           const std::vector<LoadedActionIcon>& icons);
    void clearResources();

    void draw(nxui::Renderer& r,
              const std::vector<HomeTileEntry>& tiles,
              xciflow::CartridgeArtCache& artCache,
              nxui::Font* titleFont,
              nxui::Font* subFont,
              nxui::Font* badgeFont,
              const DrawParams& params) const;

    // Hit testing & geometry helpers for touchscreen support and launch transition
    static bool hitTestProfile(float tx, float ty);
    static int hitTestActionCircle(float tx, float ty);
    static int hitTestGameTile(float tx, float ty, int tileCount, float tileScroll);
    static nxui::Rect gameTileRect(int idx, float tileScroll);
    static bool hitTestSlotCartridge(float tx, float ty);
    static const char* actionLabel(int idx);

private:
    void drawTopBar(nxui::Renderer& r, nxui::Font* subFont, nxui::Font* badgeFont,
                    const DrawParams& p) const;
    void drawGameRow(nxui::Renderer& r, const std::vector<HomeTileEntry>& tiles,
                     xciflow::CartridgeArtCache& artCache, nxui::Font* titleFont,
                     nxui::Font* subFont, nxui::Font* badgeFont, const DrawParams& p) const;
    void drawActionBar(nxui::Renderer& r, nxui::Font* subFont, nxui::Font* badgeFont,
                       const DrawParams& p) const;
    void drawBottomBar(nxui::Renderer& r, nxui::Font* subFont, nxui::Font* badgeFont,
                       const DrawParams& p) const;

    std::array<nxui::Texture, kActionCount> m_actionIcons{};
};

} // namespace qlaunchmod
