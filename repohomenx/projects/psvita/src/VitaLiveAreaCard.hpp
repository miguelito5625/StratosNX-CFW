#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <string>
#include <vector>

namespace psvita {

// Full-screen PlayStation Vita LiveArea screen with authentic unified continuous transition:
// Opening (A):
//   1. Selected 3D sphere sinks slightly as if pressed.
//   2. Sphere rotates backward & upward in real 3D perspective while scaling up with dynamic
//      specular reflection and fading smoothly to transparent.
//   3. Peripheral bubbles simultaneously scatter toward screen edges with progressive blur.
//   4. Behind the sphere, the rectangular LiveArea page emerges with a dramatic top-right folded
//      corner, then smoothly unfolds into the full LiveArea screen (artwork, shortcuts, Iniciar).
// Closing (B):
//   Executes the EXACT mathematical reverse: corner folds back in, page shrinks toward center,
//   transforms back into the glossy 3D sphere rotating forward & downward into its grid slot
//   while all other bubbles smoothly glide back from the edges.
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
        Back,           // Reverse transition back to bubble grid
    };

    struct ShortcutItem {
        std::string label;
        const char* glyph = "";
        Action action = Action::None;
        nxui::Color tint{0.16f, 0.56f, 0.94f, 1.f};
    };

    void open(const cards::Game& g, bool isMounted, bool isRunning,
              const std::string& activeUserName,
              nxui::Vec2 originBubbleCenter, float originBubbleRadius);
    void syncFlags(bool isMounted, bool isRunning, bool isBusy,
                   const std::string& busyLabel, const std::string& activeUserName);
    void updateOriginPose(nxui::Vec2 originBubbleCenter, float originBubbleRadius);
    void beginClose();
    void closeImmediate();

    bool isOpen() const { return m_open; }
    bool isClosing() const { return m_closing; }
    // Unified continuous transition scalar t in [0..1] (0 = Home grid, 1 = LiveArea fully open)
    float transitionT() const { return m_open ? m_anim : 0.f; }
    bool isInteractive() const { return m_open && !m_closing && m_anim >= 0.85f && !m_isBusy; }
    const cards::Game& game() const { return m_game; }

    bool update(float dt);
    bool navigate(int dx, int dy);
    Action activateSelected() const;
    bool hasSecondaryAction() const;
    Action hitTestTouch(float x, float y);

    // Pass 1 (behind the 3D spinning sphere, above scattering bubbles): rectangular LiveArea page + unfolding corner
    void drawLiveAreaSheet(nxui::Renderer& r,
                           VitaArtCache& art,
                           nxui::Font* titleFont,
                           nxui::Font* subFont,
                           nxui::Font* badgeFont,
                           float nowSec) const;

    // Pass 2 (above emerging LiveArea page while 0 < t < 0.62): sinking -> 3D backward-upward flipping sphere + dynamic glare
    void drawTransitionSphere3D(nxui::Renderer& r,
                                VitaArtCache& art,
                                float nowSec) const;

private:
    void rebuildShortcuts();
    nxui::Vec2 shortcutCenter(int index, float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect primaryBtnRect(float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect secondaryBtnRect(float scale, nxui::Vec2 pageCenter) const;
    nxui::Rect peelCornerRect() const;

    bool m_open = false;
    bool m_closing = false;
    float m_anim = 0.f; // single continuous parameter 0..1

    nxui::Vec2 m_originPos{640.f, 362.f};
    float m_originRadius = 84.f;

    cards::Game m_game{};
    bool m_isMounted = false;
    bool m_isRunning = false;
    bool m_isBusy = false;
    std::string m_busyLabel;
    std::string m_userName;

    int m_focusRow = 1;
    int m_shortcutSel = 0;
    int m_gateBtnSel = 0;
    std::vector<ShortcutItem> m_shortcuts;
};

} // namespace psvita
