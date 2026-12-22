#pragma once

#include "ArtStyle.hpp"
#include "CartridgeArt.hpp"
#include "Library.hpp"
#include "QLaunchArcLayout.hpp"
#include "QLaunchMountAnim.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace qlaunchmod {

enum class OverlayCategory : int {
    Cartridges = 0,
    InstalledApps = 1,
    AppletNro = 2,
    Count = 3,
};

class QLaunchArcOverlay {
public:
    struct ExitingItem {
        std::uint64_t id = 0;
        float relD = 0.f;
        float progress = 0.f;
    };

    struct DrawParams {
        OverlayCategory category = OverlayCategory::Cartridges;
        xciflow::ArtStyle artStyle = xciflow::ArtStyle::Cartridge;
        float scroll = 0.f;
        int focusIndex = 0;
        int mountedIndex = -1;
        int runningIndex = -1;
        bool isMounting = false;
        bool isEjecting = false;
        bool darkMode = false;
        float overlayAnim = 1.f;
        bool isClosing = false;
        float nowSec = 0.f;
        float mountPulse = 0.f;
        float pillCrossfade = 1.f;
        const std::vector<float>* enterProgress = nullptr;
        const std::vector<ExitingItem>* exitingItems = nullptr;
        const std::map<std::uint64_t, int>* nextendoPlayers = nullptr;
        const MountAnimFrame* mountAnim = nullptr;
        int mountTargetIndex = -1;
        std::uint64_t mountTargetId = 0;
        std::uint64_t ejectTargetId = 0;
        bool hasMountedCartridge = false;
    };

    void draw(nxui::Renderer& r,
              const std::vector<cards::Game>& items,
              xciflow::CartridgeArtCache& artCache,
              nxui::Font* titleFont,
              nxui::Font* subFont,
              nxui::Font* badgeFont,
              const DrawParams& params) const;

    // Touch hit-testing helpers (logical 1280x720 coordinates)
    static int hitTestArcItem(float tx, float ty, int count, float scroll,
                              xciflow::ArtStyle artStyle, float overlayAnim, bool isClosing);
    static bool hitTestTitlePill(float tx, float ty);
    static bool hitTestClosePill(float tx, float ty);

private:
    void drawDimAndBlurBackdrop(nxui::Renderer& r, float dimT, bool darkMode) const;
    void drawArcLine(nxui::Renderer& r, float lineT, float alpha) const;
    void drawHeader(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                    OverlayCategory cat, int count, float uiT) const;
    void drawTitlePill(nxui::Renderer& r, const cards::Game* focused,
                       nxui::Font* subFont, const DrawParams& params, float uiT) const;
    void drawBottomGuidePill(nxui::Renderer& r, nxui::Font* subFont,
                             nxui::Font* badgeFont, float uiT) const;
    void drawTopCartridgeSlotBack(nxui::Renderer& r, const MountAnimFrame& mf, bool darkMode) const;
    void drawTopCartridgeSlotFront(nxui::Renderer& r, const MountAnimFrame& mf, float nowSec) const;
    void drawEjectingCartridge(nxui::Renderer& r, xciflow::CartridgeArtCache& artCache,
                               std::uint64_t ejectId, const MountAnimFrame& mf, float nowSec) const;
    void drawSelectedInsertCartridge(nxui::Renderer& r, xciflow::CartridgeArtCache& artCache,
                                     std::uint64_t targetId, const MountAnimFrame& mf, float nowSec) const;
    void drawTileArrivalFeedback(nxui::Renderer& r, float flash) const;
};

} // namespace qlaunchmod
