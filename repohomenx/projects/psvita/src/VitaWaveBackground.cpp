#include "VitaWaveBackground.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace psvita {
namespace {

inline nxui::Color lerpColor(const nxui::Color& a, const nxui::Color& b, float k) {
    return {
        a.r + (b.r - a.r) * k,
        a.g + (b.g - a.g) * k,
        a.b + (b.b - a.b) * k,
        a.a + (b.a - a.a) * k,
    };
}

} // namespace

const VitaWaveBackground::Palette& VitaWaveBackground::paletteAt(int idx) {
    static const Palette kPalettes[kPaletteCount] = {
        // 0: Classic PlayStation Vita Blue (signature LiveArea wave)
        {
            "Azul PS Vita",
            {0.018f, 0.175f, 0.495f, 1.f},
            {0.035f, 0.365f, 0.775f, 1.f},
            {0.015f, 0.135f, 0.395f, 1.f},
            {0.110f, 0.560f, 0.960f, 1.f},
            {0.250f, 0.780f, 1.000f, 1.f},
            {0.680f, 0.930f, 1.000f, 1.f},
        },
        // 1: Deep Ocean Turquoise / Aqua
        {
            "Cian Oceano",
            {0.012f, 0.215f, 0.340f, 1.f},
            {0.025f, 0.475f, 0.595f, 1.f},
            {0.010f, 0.165f, 0.265f, 1.f},
            {0.080f, 0.720f, 0.800f, 1.f},
            {0.280f, 0.910f, 0.920f, 1.f},
            {0.720f, 0.990f, 0.980f, 1.f},
        },
        // 2: Cosmos Violet / Purple
        {
            "Purpura Cosmos",
            {0.130f, 0.055f, 0.340f, 1.f},
            {0.285f, 0.135f, 0.620f, 1.f},
            {0.090f, 0.035f, 0.250f, 1.f},
            {0.520f, 0.260f, 0.920f, 1.f},
            {0.730f, 0.470f, 1.000f, 1.f},
            {0.910f, 0.780f, 1.000f, 1.f},
        },
        // 3: Emerald Mint
        {
            "Esmeralda",
            {0.015f, 0.230f, 0.195f, 1.f},
            {0.045f, 0.505f, 0.375f, 1.f},
            {0.012f, 0.175f, 0.145f, 1.f},
            {0.120f, 0.740f, 0.520f, 1.f},
            {0.360f, 0.930f, 0.680f, 1.f},
            {0.760f, 1.000f, 0.880f, 1.f},
        },
        // 4: Sunset Coral / Orange
        {
            "Atardecer",
            {0.340f, 0.085f, 0.140f, 1.f},
            {0.730f, 0.260f, 0.165f, 1.f},
            {0.260f, 0.060f, 0.125f, 1.f},
            {0.960f, 0.450f, 0.210f, 1.f},
            {1.000f, 0.690f, 0.340f, 1.f},
            {1.000f, 0.900f, 0.700f, 1.f},
        },
        // 5: Sakura Crystal Pink
        {
            "Rosa Sakura",
            {0.345f, 0.065f, 0.245f, 1.f},
            {0.690f, 0.185f, 0.475f, 1.f},
            {0.255f, 0.045f, 0.195f, 1.f},
            {0.950f, 0.360f, 0.670f, 1.f},
            {1.000f, 0.610f, 0.820f, 1.f},
            {1.000f, 0.850f, 0.940f, 1.f},
        },
        // 6: Golden Amber
        {
            "Dorado",
            {0.260f, 0.165f, 0.030f, 1.f},
            {0.590f, 0.410f, 0.085f, 1.f},
            {0.200f, 0.120f, 0.020f, 1.f},
            {0.890f, 0.660f, 0.180f, 1.f},
            {1.000f, 0.840f, 0.380f, 1.f},
            {1.000f, 0.960f, 0.760f, 1.f},
        },
        // 7: Midnight Obsidian
        {
            "Obsidiana",
            {0.025f, 0.035f, 0.065f, 1.f},
            {0.065f, 0.095f, 0.165f, 1.f},
            {0.018f, 0.024f, 0.045f, 1.f},
            {0.180f, 0.320f, 0.560f, 1.f},
            {0.340f, 0.540f, 0.820f, 1.f},
            {0.720f, 0.860f, 1.000f, 1.f},
        },
    };
    const int safe = ((idx % kPaletteCount) + kPaletteCount) % kPaletteCount;
    return kPalettes[safe];
}

const char* VitaWaveBackground::paletteName(int index) {
    return paletteAt(index).name;
}

VitaWaveBackground::VitaWaveBackground() {
    setPalette(0, true);

    std::uint32_t rng = 0x2468ACE1u;
    auto nextF = [&]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) * (1.f / 16777216.f);
    };

    for (auto& orb : m_orbs) {
        orb.x = nextF() * 1280.f;
        orb.y = nextF() * 720.f;
        orb.radius = 6.f + nextF() * 22.f;
        orb.speedY = 7.f + nextF() * 14.f;
        orb.driftAmp = 14.f + nextF() * 28.f;
        orb.driftFreq = 0.25f + nextF() * 0.45f;
        orb.phase = nextF() * 6.2831853f;
        orb.alpha = 0.035f + nextF() * 0.065f;
    }
}

void VitaWaveBackground::setPalette(int index, bool immediate) {
    m_paletteIdx = ((index % kPaletteCount) + kPaletteCount) % kPaletteCount;
    if (immediate) {
        const auto& p = paletteAt(m_paletteIdx);
        m_top = p.bgTop;
        m_mid = p.bgMid;
        m_bot = p.bgBot;
        m_waveA = p.waveA;
        m_waveB = p.waveB;
        m_crest = p.crest;
    }
}

void VitaWaveBackground::update(float dt) {
    m_time += dt;

    const auto& target = paletteAt(m_paletteIdx);
    const float k = 1.f - std::exp(-5.0f * dt);
    m_top   = lerpColor(m_top,   target.bgTop, k);
    m_mid   = lerpColor(m_mid,   target.bgMid, k);
    m_bot   = lerpColor(m_bot,   target.bgBot, k);
    m_waveA = lerpColor(m_waveA, target.waveA, k);
    m_waveB = lerpColor(m_waveB, target.waveB, k);
    m_crest = lerpColor(m_crest, target.crest, k);

    for (auto& orb : m_orbs) {
        orb.y -= orb.speedY * dt;
        if (orb.y < -orb.radius * 2.f) {
            orb.y = 720.f + orb.radius * 2.f;
        }
    }
}

void VitaWaveBackground::draw(nxui::Renderer& r, float pageScroll, float alpha) const {
    if (alpha <= 0.005f) return;

    // 1. Two-part rich vertical Vita sky gradient (top -> bright core -> deep bottom)
    const float midShift = std::sin(m_time * 0.22f) * 28.f;
    const float splitY = 340.f + midShift;
    r.drawGradientRect({0.f, 0.f, 1280.f, splitY},
                       m_top.withAlpha(alpha), m_mid.withAlpha(alpha));
    r.drawGradientRect({0.f, splitY - 1.f, 1280.f, 720.f - splitY + 1.f},
                       m_mid.withAlpha(alpha), m_bot.withAlpha(alpha));

    // 2. Soft luminous atmospheric glow behind center waves
    const float glowX = 640.f + std::sin(m_time * 0.19f) * 140.f;
    const float glowY = 360.f + std::cos(m_time * 0.15f) * 55.f;
    for (int i = 0; i < 4; ++i) {
        const float rad = 420.f - i * 72.f;
        r.drawCircle({glowX, glowY}, rad, m_waveB.withAlpha(0.042f * alpha), 40);
    }

    // 3. Four overlapping translucent PS Vita silk-wave ribbons
    //    Each ribbon is a smooth curved band drawn as a lightweight triangle strip (28 segments).
    struct WaveSpec {
        float baseY;
        float thickness;
        float amp1;
        float freq1;
        float speed1;
        float amp2;
        float freq2;
        float speed2;
        float phase;
        float parallax;
        float bodyAlpha;
        float crestAlpha;
        bool useB;
    };

    static constexpr WaveSpec kWaves[4] = {
        {240.f, 165.f, 52.f, 2.1f, 0.34f, 22.f, 4.3f, -0.22f, 0.0f, 18.f, 0.14f, 0.16f, false},
        {355.f, 190.f, 64.f, 1.7f, -0.28f, 28.f, 3.6f, 0.31f, 1.7f, 30.f, 0.16f, 0.22f, true},
        {475.f, 175.f, 56.f, 2.4f, 0.41f, 24.f, 5.1f, -0.27f, 3.2f, 44.f, 0.15f, 0.20f, false},
        {590.f, 150.f, 44.f, 1.9f, -0.36f, 18.f, 4.0f, 0.24f, 4.8f, 56.f, 0.13f, 0.18f, true},
    };

    constexpr int kSegs = 28;
    constexpr float kStepX = 1280.f / static_cast<float>(kSegs);

    for (const WaveSpec& w : kWaves) {
        const nxui::Color bodyCol  = (w.useB ? m_waveB : m_waveA).withAlpha(w.bodyAlpha * alpha);
        const nxui::Color crestCol = m_crest.withAlpha(w.crestAlpha * alpha);
        const float scrollOff = -std::fmod(pageScroll * w.parallax, 180.f);

        auto evalTop = [&](float u) -> float {
            const float xAng = u * 6.2831853f;
            return w.baseY + scrollOff
                 + std::sin(xAng * w.freq1 * 0.5f + m_time * w.speed1 + w.phase) * w.amp1
                 + std::cos(xAng * w.freq2 * 0.5f + m_time * w.speed2 + w.phase * 1.3f) * w.amp2;
        };
        auto evalThickness = [&](float u) -> float {
            return w.thickness * (0.68f + 0.32f * std::sin(u * 4.2f - m_time * 0.35f + w.phase));
        };

        float prevX = 0.f;
        float prevY0 = evalTop(0.f);
        float prevY1 = prevY0 + evalThickness(0.f);

        for (int s = 1; s <= kSegs; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(kSegs);
            const float curX = static_cast<float>(s) * kStepX;
            const float curY0 = evalTop(u);
            const float curY1 = curY0 + evalThickness(u);

            // Translucent silk ribbon body
            const nxui::Vec2 p0{prevX, prevY0};
            const nxui::Vec2 p1{curX,  curY0};
            const nxui::Vec2 p2{prevX, prevY1};
            const nxui::Vec2 p3{curX,  curY1};
            r.drawTriangle(p0, p1, p2, bodyCol);
            r.drawTriangle(p1, p3, p2, bodyCol);

            // Luminous upper silk crest highlight (signature PS Vita ribbon fold sheen)
            const float crestH = 12.f + 6.f * std::sin(u * 5.f + m_time * 0.6f + w.phase);
            const nxui::Vec2 c2{prevX, prevY0 + crestH};
            const nxui::Vec2 c3{curX,  curY0 + crestH};
            r.drawTriangle(p0, p1, c2, crestCol);
            r.drawTriangle(p1, c3, c2, crestCol);

            prevX = curX;
            prevY0 = curY0;
            prevY1 = curY1;
        }
    }

    // 4. Gentle floating luminous bokeh orbs
    for (const auto& orb : m_orbs) {
        const float ox = orb.x + std::sin(m_time * orb.driftFreq + orb.phase) * orb.driftAmp;
        const float pulse = 0.72f + 0.28f * std::sin(m_time * 0.9f + orb.phase);
        const float a = orb.alpha * pulse * alpha;
        r.drawCircle({ox, orb.y}, orb.radius, m_crest.withAlpha(a), 18);
        r.drawCircle({ox, orb.y}, orb.radius * 0.48f, nxui::Color(1.f, 1.f, 1.f, a * 1.25f), 14);
    }
}

} // namespace psvita
