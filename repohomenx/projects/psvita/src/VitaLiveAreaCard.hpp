#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <string>
#include <vector>

namespace psvita {

// Full-screen PlayStation Vita LiveArea page with authentic top-down film-peel transition.
// - Opening: unfolds downward like peeling/unrolling a glossy film sheet from the top bar
//   with a gleaming curled bottom edge and cast shadow over the receding bubble screen.
// - Closing: reverses the exact peel-up animation smoothly back into the top edge (zero abrupt cuts).
// - Layout: top circular LiveArea shortcut bubbles, iconic central framed Gate banner with
//   overlapping glossy "Iniciar" button, lower LiveArea info/profile cards, and top-right peel corner.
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
        Back,           // Reverse-peel LiveArea back to bubble grid
    };

    struct ShortcutItem {
        std::string label;
        const char* glyph = "";
        Action action = Action::None;
        nxui::Color tint{0.16f, 0.56f, 0.94f, 1.f};
    };

    void open(const cards::Game& g, bool isMounted, bool isRunning, const std::string& activeUserName);
    void syncFlags(bool isMounted, bool isRunning, bool isBusy,
                   const std::string& busyLabel, const std::string& activeUserName);
    void beginClose();
    void closeImmediate();

    bool isOpen() const { return m_open; }
    bool isClosing() const { return m_closing; }
    // Smooth 0..1 eased film-peel progress (used by VitaBubbleGrid for 3D depth recession!)
    float peelProgress() const;
    float rawAnim() const { return m_anim; }
    const cards::Game& game() const { return m_game; }

    // Advances peel-down / peel-up animation & focus springs; returns true while animating.
    bool update(float dt);

    // 2D Joy-Con navigation inside LiveArea:
    //   Row 0 = Top circular shortcut bubbles
    //   Row 1 = Center Gate buttons (Iniciar / Secondary)
    bool navigate(int dx, int dy);
    Action activateSelected() const;
    bool hasSecondaryAction() const;

    // Touch hit-test across shortcuts, Gate buttons, and top-right peel corner.
    Action hitTestTouch(float x, float y);

    void draw(nxui::Renderer& r,
              VitaArtCache& art,
              nxui::Font* titleFont,
              nxui::Font* subFont,
              nxui::Font* badgeFont,
              float nowSec) const;

private:
    void rebuildShortcuts();
    nxui::Vec2 shortcutCenter(int index, float contentOffsetY) const;
    nxui::Rect primaryBtnRect(float contentOffsetY) const;
    nxui::Rect secondaryBtnRect(float contentOffsetY) const;
    nxui::Rect peelCornerRect() const;

    bool m_open = false;
    bool m_closing = false;
    float m_anim = 0.f; // 0 = folded up behind top bar, 1 = fully unrolled

    cards::Game m_game{};
    bool m_isMounted = false;
    bool m_isRunning = false;
    bool m_isBusy = false;
    std::string m_busyLabel;
    std::string m_userName;

    // Focus navigation: m_focusRow == 0 (top shortcuts), m_focusRow == 1 (gate buttons)
    int m_focusRow = 1;
    int m_shortcutSel = 0;
    int m_gateBtnSel = 0;
    std::vector<ShortcutItem> m_shortcuts;
};

} // namespace psvita
