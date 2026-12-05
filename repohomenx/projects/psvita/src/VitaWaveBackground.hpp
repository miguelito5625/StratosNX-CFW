#pragma once

#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <array>

namespace psvita {

// Iconic PlayStation Vita dynamic silk-wave wallpaper modeled after the official PS Vita HOME screen:
// - Deep luminous sky gradient transitioning into the signature sweeping diagonal milky-cyan/white wave band
// - Multi-layered translucent silk ribbons with glowing crests and smooth motion
// - Dynamic illumination & ambient color tint that smoothly follows the selected bubble & page scroll
// - Gentle floating specular bokeh particles (fixed array, zero per-frame allocations)
class VitaWaveBackground {
public:
    static constexpr int kPaletteCount = 8;

    VitaWaveBackground();

    void setPalette(int index, bool immediate = false);
    int paletteIndex() const { return m_paletteIdx; }
    static const char* paletteName(int index);

    // Feeds the currently focused bubble's screen position and dominant accent color
    // so the background lighting and wave sheen subtly react to user navigation.
    void setFocusReactive(nxui::Vec2 focusScreenPos, const nxui::Color& accentColor, float scrollVelocity);

    void update(float dt);
    void draw(nxui::Renderer& r, float pageScroll, float alpha = 1.f) const;

private:
    struct Palette {
        const char* name;
        nxui::Color bgTop;       // deep upper sky
        nxui::Color bgMid;       // vivid core midtone
        nxui::Color bgBot;       // luminous lower reflection
        nxui::Color horizonGlow; // signature PS Vita bright milky-cyan/white sweeping band
        nxui::Color waveA;       // primary translucent ribbon
        nxui::Color waveB;       // secondary luminous ribbon
        nxui::Color crest;       // specular silk fold crest
    };

    struct BokehOrb {
        float x = 0.f;
        float y = 0.f;
        float radius = 10.f;
        float speedY = 10.f;
        float driftAmp = 18.f;
        float driftFreq = 0.4f;
        float phase = 0.f;
        float alpha = 0.08f;
    };

    static const Palette& paletteAt(int idx);

    int m_paletteIdx = 0;
    float m_time = 0.f;

    // Live smoothly-interpolated palette colors
    nxui::Color m_top{};
    nxui::Color m_mid{};
    nxui::Color m_bot{};
    nxui::Color m_horizon{};
    nxui::Color m_waveA{};
    nxui::Color m_waveB{};
    nxui::Color m_crest{};

    // Focus-reactive spotlight & subtle accent tinting
    nxui::Vec2 m_focusTarget{640.f, 360.f};
    nxui::Vec2 m_focusPos{640.f, 360.f};
    nxui::Color m_accentTarget{0.20f, 0.72f, 1.f, 1.f};
    nxui::Color m_accentCur{0.20f, 0.72f, 1.f, 1.f};
    float m_scrollBoostTarget = 0.f;
    float m_scrollBoost = 0.f;

    std::array<BokehOrb, 28> m_orbs{};
};

} // namespace psvita
