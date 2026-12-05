#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <string>

namespace psvita {

// Iconic PlayStation Vita LiveArea unfold/gate screen shown when opening an app bubble.
// Features the glossy LiveArea card tinted with the game's dominant color, full metadata
// badges (version, update available, DLC, SD/USB size), the signature central "Iniciar"
// button, and secondary actions (Unmount XCI / Close Running App / Peel Back).
class VitaLiveAreaCard {
public:
    enum class Action {
        None,
        Primary,    // Start / Resume / Mount XCI
        Secondary,  // Unmount XCI or Close running app (when present)
        Back,       // Peel back to bubble grid
    };

    struct State {
        bool open = false;
        bool closing = false;
        float anim = 0.f; // 0 = folded, 1 = fully unfolded
        cards::Game game{};
        bool isMounted = false;
        bool isRunning = false;
        bool isBusy = false;
        std::string busyLabel;
        int selectedButton = 0; // 0 = primary, 1 = secondary (if available)
    };

    void open(const cards::Game& g, bool isMounted, bool isRunning);
    void syncFlags(bool isMounted, bool isRunning, bool isBusy, const std::string& busyLabel);
    void beginClose();
    void closeImmediate();

    bool isOpen() const { return m_state.open; }
    bool isClosing() const { return m_state.closing; }
    float animProgress() const { return m_state.anim; }
    const cards::Game& game() const { return m_state.game; }

    // Advances unfold/fold animation; returns true while animating.
    bool update(float dt);

    // Moves focus between primary & secondary button (returns true if changed).
    bool moveSelection(int delta);
    Action activateSelected() const;
    bool hasSecondaryAction() const;

    // Touch hit test in logical 1280x720 coordinates.
    Action hitTestTouch(float x, float y);

    void draw(nxui::Renderer& r,
              VitaArtCache& art,
              nxui::Font* titleFont,
              nxui::Font* subFont,
              float nowSec) const;

private:
    nxui::Rect primaryBtnRect(float scale, float yShift) const;
    nxui::Rect secondaryBtnRect(float scale, float yShift) const;
    nxui::Rect peelCornerRect(float scale, float yShift) const;

    State m_state{};
};

} // namespace psvita
