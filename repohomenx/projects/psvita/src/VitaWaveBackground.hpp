#pragma once

#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <array>

namespace psvita {

// Iconic PlayStation Vita dynamic silk-wave wallpaper.
// Renders a rich gradient sky, 4 translucent multi-frequency undulating silk wave ribbons
// with glowing crests, and gentle rising bokeh particles — all batched in minimal GPU triangles.
class VitaWaveBackground {
public:
    static constexpr int kPaletteCount = 8;

    VitaWaveBackground();

    void setPalette(int index, bool immediate = false);
    int paletteIndex() const { return m_paletteIdx; }
    static const char* paletteName(int index);

    void update(float dt);
    void draw(nxui::Renderer& r, float pageScroll, float alpha = 1.f) const;

private:
    struct Palette {
        const char* name;
        nxui::Color bgTop;
        nxui::Color bgMid;
        nxui::Color bgBot;
        nxui::Color waveA;
        nxui::Color waveB;
        nxui::Color crest;
    };

    struct BokehOrb {
        float x = 0.f;
        float y = 0.f;
        float radius = 12.f;
        float speedY = 12.f;
        float driftAmp = 18.f;
        float driftFreq = 0.4f;
        float phase = 0.f;
        float alpha = 0.1f;
    };

    static const Palette& paletteAt(int idx);

    int m_paletteIdx = 0;
    float m_time = 0.f;

    // Live smoothly-interpolated palette colors
    nxui::Color m_top{};
    nxui::Color m_mid{};
    nxui::Color m_bot{};
    nxui::Color m_waveA{};
    nxui::Color m_waveB{};
    nxui::Color m_crest{};

    std::array<BokehOrb, 22> m_orbs{};
};

} // namespace psvita
