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
        // 0: Classic PlayStation Vita Blue (faithful to reference: deep cobalt top -> luminous milky-cyan wave -> bright sky reflection)
        {
            "Azul PS Vita",
            {0.020f, 0.125f, 0.525f, 1.f},
            {0.055f, 0.345f, 0.865f, 1.f},
            {0.240f, 0.680f, 0.960f, 1.f},
            {0.840f, 0.960f, 1.000f, 1.f},
            {0.180f, 0.620f, 0.980f, 1.f},
            {0.580f, 0.880f, 1.000f, 1.f},
            {0.920f, 0.985f, 1.000f, 1.f},
        },
        // 1: Deep Ocean Turquoise / Aqua
        {
            "Cian Oceano",
            {0.012f, 0.200f, 0.365f, 1.f},
            {0.045f, 0.520f, 0.675f, 1.f},
            {0.210f, 0.780f, 0.850f, 1.f},
            {0.820f, 0.985f, 0.980f, 1.f},
            {0.110f, 0.740f, 0.820f, 1.f},
            {0.460f, 0.930f, 0.940f, 1.f},
            {0.900f, 1.000f, 0.990f, 1.f},
        },
        // 2: Cosmos Violet / Purple
        {
            "Purpura Cosmos",
            {0.120f, 0.055f, 0.380f, 1.f},
            {0.310f, 0.160f, 0.720f, 1.f},
            {0.520f, 0.380f, 0.920f, 1.f},
            {0.910f, 0.860f, 1.000f, 1.f},
            {0.540f, 0.320f, 0.940f, 1.f},
            {0.780f, 0.600f, 1.000f, 1.f},
            {0.960f, 0.910f, 1.000f, 1.f},
        },
        // 3: Emerald Mint
        {
            "Esmeralda",
            {0.015f, 0.220f, 0.195f, 1.f},
            {0.055f, 0.540f, 0.405f, 1.f},
            {0.260f, 0.800f, 0.620f, 1.f},
            {0.840f, 1.000f, 0.920f, 1.f},
            {0.140f, 0.760f, 0.560f, 1.f},
            {0.500f, 0.940f, 0.780f, 1.f},
            {0.900f, 1.000f, 0.950f, 1.f},
        },
        // 4: Sunset Coral / Orange
        {
            "Atardecer",
            {0.360f, 0.085f, 0.155f, 1.f},
            {0.780f, 0.285f, 0.175f, 1.f},
            {0.960f, 0.620f, 0.340f, 1.f},
            {1.000f, 0.920f, 0.800f, 1.f},
            {0.960f, 0.480f, 0.240f, 1.f},
            {1.000f, 0.760f, 0.500f, 1.f},
            {1.000f, 0.950f, 0.860f, 1.f},
        },
        // 5: Sakura Crystal Pink
        {
            "Rosa Sakura",
            {0.355f, 0.065f, 0.265f, 1.f},
            {0.740f, 0.220f, 0.525f, 1.f},
            {0.950f, 0.560f, 0.780f, 1.f},
            {1.000f, 0.890f, 0.950f, 1.f},
            {0.950f, 0.400f, 0.700f, 1.f},
            {1.000f, 0.690f, 0.860f, 1.f},
            {1.000f, 0.920f, 0.970f, 1.f},
        },
        // 6: Golden Amber
        {
            "Dorado",
            {0.270f, 0.165f, 0.030f, 1.f},
            {0.640f, 0.440f, 0.095f, 1.f},
            {0.920f, 0.740f, 0.300f, 1.f},
            {1.000f, 0.960f, 0.820f, 1.f},
            {0.900f, 0.680f, 0.200f, 1.f},
            {1.000f, 0.860f, 0.480f, 1.f},
            {1.000f, 0.975f, 0.880f, 1.f},
        },
        // 7: Midnight Obsidian
        {
            "Obsidiana",
            {0.022f, 0.032f, 0.068f, 1.f},
            {0.065f, 0.105f, 0.205f, 1.f},
            {0.135f, 0.245f, 0.420f, 1.f},
            {0.580f, 0.760f, 0.960f, 1.f},
            {0.180f, 0.340f, 0.600f, 1.f},
            {0.380f, 0.600f, 0.860f, 1.f},
            {0.780f, 0.900f, 1.000f, 1.f},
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
        orb.radius = 4.f + nextF() * 18.f;
        orb.speedY = 6.f + nextF() * 15.f;
        orb.driftAmp = 12.f + nextF() * 28.f;
        orb.driftFreq = 0.22f + nextF() * 0.48f;
        orb.phase = nextF() * 6.2831853f;
        orb.alpha = 0.04f + nextF() * 0.085f;
    }
}

void VitaWaveBackground::setPalette(int index, bool immediate) {
    m_paletteIdx = ((index % kPaletteCount) + kPaletteCount) % kPaletteCount;
    if (immediate) {
        const auto& p = paletteAt(m_paletteIdx);
        m_top = p.bgTop;
        m_mid = p.bgMid;
        m_bot = p.bgBot;
        m_horizon = p.horizonGlow;
        m_waveA = p.waveA;
        m_waveB = p.waveB;
        m_crest = p.crest;
    }
}

void VitaWaveBackground::setFocusReactive(nxui::Vec2 focusScreenPos,
                                          const nxui::Color& accentColor,
                                          float scrollVelocity) {
    m_focusTarget = focusScreenPos;
    m_accentTarget = accentColor;
    m_scrollBoostTarget = std::clamp(scrollVelocity, -3.5f, 3.5f);
}

void VitaWaveBackground::update(float dt) {
    m_time += dt;

    const auto& target = paletteAt(m_paletteIdx);
    const float k = 1.f - std::exp(-4.5f * dt);
    m_top     = lerpColor(m_top,     target.bgTop, k);
    m_mid     = lerpColor(m_mid,     target.bgMid, k);
    m_bot     = lerpColor(m_bot,     target.bgBot, k);
    m_horizon = lerpColor(m_horizon, target.horizonGlow, k);
    m_waveA   = lerpColor(m_waveA,   target.waveA, k);
    m_waveB   = lerpColor(m_waveB,   target.waveB, k);
    m_crest   = lerpColor(m_crest,   target.crest, k);

    const float fk = 1.f - std::exp(-6.5f * dt);
    m_focusPos.x += (m_focusTarget.x - m_focusPos.x) * fk;
    m_focusPos.y += (m_focusTarget.y - m_focusPos.y) * fk;
    m_accentCur = lerpColor(m_accentCur, m_accentTarget, 1.f - std::exp(-3.2f * dt));
    m_scrollBoost += (m_scrollBoostTarget - m_scrollBoost) * (1.f - std::exp(-9.0f * dt));

    for (auto& orb : m_orbs) {
        orb.y -= (orb.speedY + std::abs(m_scrollBoost) * 24.f) * dt;
        if (orb.y < -orb.radius * 2.f) {
            orb.y = 720.f + orb.radius * 2.f;
        }
    }
}

void VitaWaveBackground::draw(nxui::Renderer& r, float pageScroll, float alpha) const {
    if (alpha <= 0.005f) return;

    // Subtly blend active app's accent color (~14%) into mid/wave highlights so the
    // wallpaper gently adapts to the selected bubble while preserving the iconic PS Vita palette.
    const nxui::Color dynMid   = lerpColor(m_mid,   m_accentCur, 0.13f);
    const nxui::Color dynWaveA = lerpColor(m_waveA, m_accentCur, 0.16f);
    const nxui::Color dynWaveB = lerpColor(m_waveB, m_accentCur, 0.10f);

    // 1. Rich PS Vita 3-stop vertical sky gradient (deep cobalt top -> vibrant mid -> bright lower sky)
    const float midSplitY = 395.f + std::sin(m_time * 0.24f) * 20.f;
    r.drawGradientRect({0.f, 0.f, 1280.f, midSplitY},
                       m_top.withAlpha(alpha), dynMid.withAlpha(alpha));
    r.drawGradientRect({0.f, midSplitY - 1.f, 1280.f, 720.f - midSplitY + 1.f},
                       dynMid.withAlpha(alpha), m_bot.withAlpha(alpha));

    // 2. Focus-reactive soft atmospheric bloom following the currently selected bubble
    {
        const float fx = 640.f + (m_focusPos.x - 640.f) * 0.55f;
        const float fy = 360.f + (m_focusPos.y - 360.f) * 0.45f;
        for (int i = 0; i < 4; ++i) {
            const float rad = 360.f - i * 66.f;
            r.drawCircle({fx, fy}, rad, m_accentCur.withAlpha(0.036f * alpha), 36);
        }
    }

    // 3. Signature PlayStation Vita sweeping diagonal luminous silk-wave horizon!
    //    Matches the reference screenshot: rises gracefully from bottom-left (~y=520) up toward mid-right (~y=370)
    //    with a soft multi-layered milky-white/cyan glowing crest and smooth undulating drift.
    constexpr int kSegs = 32;
    constexpr float kStepX = 1280.f / static_cast<float>(kSegs);
    const float focusTilt = (m_focusPos.x - 640.f) / 640.f * 18.f;
    const float scrollShift = -std::fmod(pageScroll * 28.f, 120.f) + m_scrollBoost * 16.f;

    auto evalMainHorizon = [&](float u) -> float {
        // Diagonal sweep like PS Vita's iconic wave: higher on the right, sweeping gracefully across lower-middle
        const float diag = (0.5f - u) * 145.f + focusTilt * (u - 0.5f);
        const float undulate = std::sin(u * 3.8f + m_time * 0.32f) * 34.f
                             + std::cos(u * 6.4f - m_time * 0.24f) * 14.f;
        return 465.f + diag + undulate + scrollShift * 0.45f;
    };

    // Draw the luminous milky-white/cyan diagonal Vita silk body in 3 soft feathered passes
    struct SilkLayer {
        float yOff;
        float thick;
        float alphaMul;
        bool useHorizon;
    };
    static constexpr SilkLayer kHeroLayers[3] = {
        {-24.f, 260.f, 0.24f, true},  // wide soft luminous haze under the crest
        {  0.f, 165.f, 0.42f, true},  // core bright milky-cyan PS Vita sweeping wave
        { 36.f, 240.f, 0.30f, false}, // lower glowing sky reflection below the crest
    };

    for (const auto& layer : kHeroLayers) {
        const nxui::Color col = (layer.useHorizon ? m_horizon : dynWaveB).withAlpha(layer.alphaMul * alpha);
        float px = 0.f;
        float py0 = evalMainHorizon(0.f) + layer.yOff;
        float py1 = py0 + layer.thick;
        for (int s = 1; s <= kSegs; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(kSegs);
            const float cx = static_cast<float>(s) * kStepX;
            const float cy0 = evalMainHorizon(u) + layer.yOff;
            const float cy1 = cy0 + layer.thick * (0.85f + 0.25f * std::sin(u * 3.14159f + m_time * 0.25f));
            r.drawTriangle({px, py0}, {cx, cy0}, {px, py1}, col);
            r.drawTriangle({cx, cy0}, {cx, cy1}, {px, py1}, col);
            px = cx; py0 = cy0; py1 = cy1;
        }
    }

    // 4. Three secondary flowing silk ribbons weaving above & through the horizon for authentic Vita depth
    struct WaveSpec {
        float baseY;
        float slope;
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
    static constexpr WaveSpec kRibbons[3] = {
        {295.f, -95.f, 145.f, 44.f, 1.8f,  0.29f, 18.f, 3.8f, -0.20f, 0.4f, 20.f, 0.14f, 0.20f, false},
        {420.f, -120.f, 160.f, 52.f, 1.5f, -0.25f, 22.f, 3.3f,  0.28f, 2.1f, 34.f, 0.18f, 0.28f, true},
        {545.f, -75.f, 155.f, 38.f, 2.1f,  0.34f, 16.f, 4.4f, -0.22f, 4.0f, 48.f, 0.15f, 0.22f, false},
    };

    for (const WaveSpec& w : kRibbons) {
        const nxui::Color bodyCol  = (w.useB ? dynWaveB : dynWaveA).withAlpha(w.bodyAlpha * alpha);
        const nxui::Color crestCol = m_crest.withAlpha(w.crestAlpha * alpha);
        const float pOff = -std::fmod(pageScroll * w.parallax, 180.f) + m_scrollBoost * (w.parallax * 0.35f);

        auto evalY = [&](float u) -> float {
            const float xAng = u * 6.2831853f;
            return w.baseY + (u - 0.5f) * w.slope + pOff
                 + std::sin(xAng * w.freq1 * 0.5f + m_time * w.speed1 + w.phase) * w.amp1
                 + std::cos(xAng * w.freq2 * 0.5f + m_time * w.speed2 + w.phase * 1.2f) * w.amp2;
        };

        float px = 0.f;
        float py0 = evalY(0.f);
        float py1 = py0 + w.thickness;
        for (int s = 1; s <= kSegs; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(kSegs);
            const float cx = static_cast<float>(s) * kStepX;
            const float cy0 = evalY(u);
            const float thick = w.thickness * (0.72f + 0.28f * std::sin(u * 4.0f - m_time * 0.32f + w.phase));
            const float cy1 = cy0 + thick;

            r.drawTriangle({px, py0}, {cx, cy0}, {px, py1}, bodyCol);
            r.drawTriangle({cx, cy0}, {cx, cy1}, {px, py1}, bodyCol);

            // Soft luminous specular silk crest along top edge
            const float ch = 10.f + 5.f * std::sin(u * 5.2f + m_time * 0.55f + w.phase);
            r.drawTriangle({px, py0}, {cx, cy0}, {px, py0 + ch}, crestCol);
            r.drawTriangle({cx, cy0}, {cx, cy0 + ch}, {px, py0 + ch}, crestCol);

            px = cx; py0 = cy0; py1 = cy1;
        }
    }

    // 5. Gentle drifting luminous bokeh particles & sparkling dust motes
    for (const auto& orb : m_orbs) {
        const float ox = orb.x + std::sin(m_time * orb.driftFreq + orb.phase) * orb.driftAmp;
        const float pulse = 0.65f + 0.35f * std::sin(m_time * 1.05f + orb.phase);
        const float a = orb.alpha * pulse * alpha;
        r.drawCircle({ox, orb.y}, orb.radius, m_crest.withAlpha(a), 16);
        r.drawCircle({ox, orb.y}, orb.radius * 0.42f, nxui::Color(1.f, 1.f, 1.f, a * 1.35f), 12);
    }
}

} // namespace psvita
