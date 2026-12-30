#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <string>
#include <vector>

namespace psvita {

// Full-screen PlayStation Vita LiveArea screen with the exact 3D animations from the HTML LiveArea simulator:
// Opening (A):
//   1. Cyan tap-ripple bursts from the selected bubble (420ms).
//   2. Peripheral bubbles scatter radially with 3D perspective tilt & fade (440ms) while Wave background zooms 1.09x.
//   3. Selected bubble performs a 560ms 3D flight to screen center with 2 FULL 360deg Y-SPINS (720deg),
//      revealing the glowing blue PS Vita back emblem between flips, cyan halo & diagonal specular glint,
//      scaling up 1.0 -> 3.95x and dissolving cleanly into the LiveArea panel (starting at 420ms, scale 0.86 -> 1.0).
// Closing (B or Peel Corner):
//   1. LiveArea sheet folds back (B: scale 1.0 -> 0.84) or peels away down-left (Peel corner).
//   2. After 140ms (260ms peel), Wave background zooms back out, peripheral bubbles glide back with gentle
//      elastic bounce (540ms, cubic-bezier(0.22, 1.18, 0.36, 1)), and the 3D sphere flies back from center
//      to its exact grid slot with 2 REVERSE SPINS (-720deg -> 0deg, 520ms).
class VitaLiveAreaCard {
public:
    enum class Action {
        None,
        Primary,        // Start / Resume / Mount XCI
        Secondary,      // Unmount XCI or Close running app
        TitleOverride,  // Launch installed app with Title Override (R+A -> hbmenu)
        PickProfile,    // Switch Switch user profile
        Rescan,         // Rescan XCI & installed apps
        OpenSettings,   // Open Console Settings
        Back,           // Close via button B (folding-back + reverse 720deg flight)
        BackPeel,       // Close via top-right folded corner (peeling-close + reverse 720deg flight)
    };

    struct ShortcutItem {
        std::string label;
        const char* glyph = "";
        Action action = Action::None;
        nxui::Color tint{0.16f, 0.56f, 0.94f, 1.f};
    };

    struct NextendoStatus {
        bool enabled = true;
        bool wifiConnected = false;
        bool fetching = false;
        bool hasData = false;
        bool supported = false;
        int players = -1;
        cards::OnlineTitleCounts counts{};
        float updatedAgoSec = -1.f;
    };

    void open(const cards::Game& g, bool isMounted, bool isRunning,
              const std::string& activeUserName,
              nxui::Vec2 originBubbleCenter, float originBubbleRadius);
    void syncFlags(bool isMounted, bool isRunning, bool isBusy,
                   const std::string& busyLabel, const std::string& activeUserName);
    void syncNextendo(const NextendoStatus& status) { m_nextendo = status; }
    void updateOriginPose(nxui::Vec2 originBubbleCenter, float originBubbleRadius);
    void beginClose(bool viaPeel = false);
    void closeImmediate();

    bool isOpen() const { return m_phase != Phase::Closed; }
    bool isClosing() const { return m_phase == Phase::Closing; }
    bool isAnimating() const { return m_phase == Phase::Opening || m_phase == Phase::Closing; }
    bool isInteractive() const { return m_phase == Phase::Open && !m_isBusy; }

    // Synchronized animation channels for VitaBubbleGrid, VitaWaveBackground & HUD:
    // - transitionT: 0 (Home) .. 1 (LiveArea fully open) for general fades (bottom guide, side dots)
    float transitionT() const;
    // - bubbleScatterProgress: 0 = in grid, 1 = dispersed radially (can slightly overshoot <0 on return bounce!)
    float bubbleScatterProgress() const;
    // - bubbleScatterAlpha: 1 = visible in grid, 0 = dispersed invisible
    float bubbleScatterAlpha() const;
    // - isSelectedBubbleHidden: true while the 3D flying sphere owns the selected bubble (matches .launching-hidden)
    bool isSelectedBubbleHidden() const { return m_phase != Phase::Closed; }
    // - waveZoomActive: true while Wave background should zoom 1.09x & dim 0.76x (matches body.livearea-open)
    bool waveZoomActive() const;
    nxui::Vec2 originCenter() const { return m_originPos; }

    const cards::Game& game() const { return m_game; }

    bool update(float dt);
    bool navigate(int dx, int dy);
    Action activateSelected() const;
    bool hasSecondaryAction() const;
    Action hitTestTouch(float x, float y);

    // Pass 1: LiveArea sheet (scale 0.86->1.0 fade-in at 420ms on open; folding-back or peeling-close on close)
    void drawLiveAreaSheet(nxui::Renderer& r,
                           VitaArtCache& art,
                           nxui::Font* titleFont,
                           nxui::Font* subFont,
                           nxui::Font* badgeFont,
                           float nowSec) const;

    // Pass 2: 3D flying sphere with 2 full spins (720deg open / -720deg close), PS back face, halo, glint & tap ripple
    void drawTransitionSphere3D(nxui::Renderer& r,
                                VitaArtCache& art,
                                float nowSec) const;

private:
    enum class Phase {
        Closed,
        Opening,
        Open,
        Closing,
    };

    void rebuildShortcuts();
    nxui::Vec2 shortcutCenter(int index, float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect primaryBtnRect(float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect secondaryBtnRect(float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect peelCornerRect() const;

    Phase m_phase = Phase::Closed;
    float m_phaseTime = 0.f;
    bool m_closeViaPeel = false;

    nxui::Vec2 m_originPos{640.f, 362.f};
    float m_originRadius = 84.f;

    cards::Game m_game{};
    bool m_isMounted = false;
    bool m_isRunning = false;
    bool m_isBusy = false;
    std::string m_busyLabel;
    std::string m_userName;
    NextendoStatus m_nextendo{};

    int m_focusRow = 1;
    int m_shortcutSel = 0;
    int m_gateBtnSel = 0;
    std::vector<ShortcutItem> m_shortcuts;
};

} // namespace psvita
