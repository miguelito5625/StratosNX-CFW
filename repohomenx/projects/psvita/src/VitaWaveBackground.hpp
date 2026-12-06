#pragma once

#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <array>

namespace psvita {

// PlayStation Vita animated "Wave" wallpaper faithfully ported from the HTML LiveArea 3D simulator:
// - Smoothly interpolated 3-stop sky gradient (Azul PS Vita, Turquesa, Violeta + extra presets)
// - Central soft radial glow + subtle edge vignette
// - 28 gentle drifting luminous particles
// - 4 layered silk sine/cosine wave sheets fading downward with crisp luminous crest lines
// - Smooth 1.0 -> 1.09 depth zoom & brightness dimming (0.76x) while LiveArea is open
class VitaWaveBackground {
public:
    static constexpr int kPaletteCount = 8;

    VitaWaveBackground();

    void setPalette(int index, bool immediate = false);
    int paletteIndex() const { return m_paletteIdx; }
    static const char* paletteName(int index);

    // Live interpolated colors derived from the active Wave background palette
    nxui::Color midColor() const { return m_mid; }
    nxui::Color accentColor() const;

    // Feeds live focus/scroll context and LiveArea depth zoom target (0 = Home, 1 = LiveArea open)
    void setFocusReactive(nxui::Vec2 focusScreenPos, const nxui::Color& accentColor, float scrollVelocity);
    void setLiveAreaOpen(bool open);

    void update(float dt);
    void draw(nxui::Renderer& r, float pageScroll, float alpha = 1.f) const;

private:
    struct Palette {
        const char* name;
        nxui::Color bgTop;
        nxui::Color bgMid;
        nxui::Color bgBot;
    };

    struct Particle {
        float x = 0.f;  // normalized 0..1
        float y = 0.f;  // normalized 0..1
        float r = 2.f;  // radius in logical px
        float vx = 0.f; // normalized per frame @ 60Hz
        float vy = 0.f;
        float a = 0.25f;
    };

    static const Palette& paletteAt(int idx);

    int m_paletteIdx = 0;
    float m_waveTime = 0.f;

    nxui::Color m_top{};
    nxui::Color m_mid{};
    nxui::Color m_bot{};

    bool m_liveAreaOpen = false;
    float m_zoomProgress = 0.f; // 0..1 smooth depth zoom & dim when LiveArea opens

    float m_scrollBoostTarget = 0.f;
    float m_scrollBoost = 0.f;

    std::array<Particle, 28> m_particles{};
};

} // namespace psvita
