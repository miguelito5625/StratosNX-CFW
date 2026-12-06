#include "VitaWaveBackground.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace psvita {
namespace {

inline nxui::Color rgb255(int r, int g, int b) {
    return {r / 255.f, g / 255.f, b / 255.f, 1.f};
}

inline nxui::Color lerpColor(const nxui::Color& a, const nxui::Color& b, float k) {
    return {
        a.r + (b.r - a.r) * k,
        a.g + (b.g - a.g) * k,
        a.b + (b.b - a.b) * k,
        a.a + (b.a - a.a) * k,
    };
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

} // namespace

const VitaWaveBackground::Palette& VitaWaveBackground::paletteAt(int idx) {
    static const Palette kPalettes[kPaletteCount] = {
        // Exact 3 themes from the HTML LiveArea simulator first:
        // 0: Sistema PS Vita (Blue)
        {"Azul PS Vita",   rgb255(0, 52, 142),   rgb255(0, 132, 238),  rgb255(0, 26, 78)},
        // 1: Juegos Clásicos (Teal / Turquoise)
        {"Turquesa Vita",  rgb255(0, 82, 86),    rgb255(0, 168, 162),  rgb255(0, 34, 42)},
        // 2: Utilidades y Multimedia (Violet)
        {"Violeta Vita",   rgb255(48, 22, 126),  rgb255(118, 72, 230), rgb255(18, 6, 54)},
        // Additional optional Vita Wave themes when cycling with [Y]:
        {"Esmeralda",      rgb255(6, 72, 58),    rgb255(18, 156, 110), rgb255(4, 30, 24)},
        {"Atardecer",      rgb255(104, 24, 44),  rgb255(212, 82, 46),  rgb255(48, 12, 22)},
        {"Rosa Sakura",    rgb255(102, 18, 76),  rgb255(204, 62, 142), rgb255(46, 8, 34)},
        {"Dorado",         rgb255(78, 46, 8),    rgb255(178, 122, 24), rgb255(36, 20, 4)},
        {"Obsidiana",      rgb255(8, 14, 30),    rgb255(24, 42, 78),   rgb255(4, 8, 18)},
    };
    const int safe = ((idx % kPaletteCount) + kPaletteCount) % kPaletteCount;
    return kPalettes[safe];
}

const char* VitaWaveBackground::paletteName(int index) {
    return paletteAt(index).name;
}

nxui::Color VitaWaveBackground::accentColor() const {
    const float maxC = std::max({m_mid.r, m_mid.g, m_mid.b, 0.01f});
    const float scale = std::min(3.4f, 0.96f / maxC);
    const float nr = std::min(1.f, m_mid.r * scale);
    const float ng = std::min(1.f, m_mid.g * scale);
    const float nb = std::min(1.f, m_mid.b * scale);
    // Lift slightly toward luminous white so deep palettes glow crisply against the jet-black navbar
    constexpr float kLift = 0.18f;
    return {
        nr + (1.f - nr) * kLift,
        ng + (1.f - ng) * kLift,
        nb + (1.f - nb) * kLift,
        1.f,
    };
}

VitaWaveBackground::VitaWaveBackground() {
    setPalette(0, true);

    std::uint32_t rng = 0x2468ACE1u;
    auto nextF = [&]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) * (1.f / 16777216.f);
    };

    // Exact 28 particles from HTML: r = 1.2..3.6, vx = ±0.00025, vy = -0.00015..-0.00050, a = 0.15..0.50
    for (auto& p : m_particles) {
        p.x  = nextF();
        p.y  = nextF();
        p.r  = 1.2f + nextF() * 2.4f;
        p.vx = (nextF() - 0.5f) * 0.00025f;
        p.vy = -0.00015f - nextF() * 0.00035f;
        p.a  = 0.15f + nextF() * 0.35f;
    }
}

void VitaWaveBackground::setPalette(int index, bool immediate) {
    m_paletteIdx = ((index % kPaletteCount) + kPaletteCount) % kPaletteCount;
    if (immediate) {
        const auto& p = paletteAt(m_paletteIdx);
        m_top = p.bgTop;
        m_mid = p.bgMid;
        m_bot = p.bgBot;
    }
}

void VitaWaveBackground::setFocusReactive(nxui::Vec2 /*focusScreenPos*/,
                                          const nxui::Color& /*accentColor*/,
                                          float scrollVelocity) {
    m_scrollBoostTarget = std::clamp(scrollVelocity, -3.5f, 3.5f);
}

void VitaWaveBackground::setLiveAreaOpen(bool open) {
    m_liveAreaOpen = open;
}

void VitaWaveBackground::update(float dt) {
    const float frames = dt * 60.f;
    // Matches HTML waveTime += 0.0085 per 60Hz frame
    m_waveTime += 0.0085f * frames;

    // Matches HTML lerp(..., 0.055) per 60Hz frame
    const auto& target = paletteAt(m_paletteIdx);
    const float k = 1.f - std::pow(1.f - 0.055f, frames);
    m_top = lerpColor(m_top, target.bgTop, k);
    m_mid = lerpColor(m_mid, target.bgMid, k);
    m_bot = lerpColor(m_bot, target.bgBot, k);

    m_scrollBoost += (m_scrollBoostTarget - m_scrollBoost) * (1.f - std::exp(-9.0f * dt));

    // Smooth 0.65s depth zoom & brightness transition matching CSS #wave-canvas
    const float targetZoom = m_liveAreaOpen ? 1.f : 0.f;
    const float step = dt / 0.65f;
    if (m_zoomProgress < targetZoom) {
        m_zoomProgress = std::min(targetZoom, m_zoomProgress + step);
    } else if (m_zoomProgress > targetZoom) {
        m_zoomProgress = std::max(targetZoom, m_zoomProgress - step);
    }

    // Advance floating luminous particles (wrap around [0, 1))
    const float scrollVy = std::abs(m_scrollBoost) * 0.00025f;
    for (auto& p : m_particles) {
        p.x = std::fmod(p.x + p.vx * frames + 1.f, 1.f);
        p.y = std::fmod(p.y + (p.vy - scrollVy) * frames + 1.f, 1.f);
    }
}

void VitaWaveBackground::draw(nxui::Renderer& r, float pageScroll, float alpha) const {
    if (alpha <= 0.005f) return;

    const float zEase = easeOutCubic(m_zoomProgress);
    // Matches CSS body.livearea-open #wave-canvas: scale(1.09) + brightness(0.76)
    const float zoomScale = 1.f + 0.09f * zEase;
    const float bright = 1.f - 0.24f * zEase;

    auto dimCol = [&](const nxui::Color& c, float aMul = 1.f) {
        return nxui::Color(c.r * bright, c.g * bright, c.b * bright, c.a * aMul * alpha);
    };
    auto zx = [&](float x) { return 640.f + (x - 640.f) * zoomScale; };
    auto zy = [&](float y) { return 360.f + (y - 360.f) * zoomScale; };

    // 1. 3-stop background gradient (0% top -> 52% mid -> 100% bot)
    const float midY = 720.f * 0.52f;
    r.drawGradientRect({0.f, 0.f, 1280.f, midY + 1.f}, dimCol(m_top), dimCol(m_mid));
    r.drawGradientRect({0.f, midY, 1280.f, 720.f - midY}, dimCol(m_mid), dimCol(m_bot));

    // 2. Central soft luminous radial glow (w*0.5, h*0.40) + subtle dark edge vignette
    {
        const float gx = zx(640.f);
        const float gy = zy(720.f * 0.40f);
        const float maxR = 640.f * zoomScale;
        r.drawCircle({gx, gy}, maxR * 0.92f, nxui::Color(1.f, 1.f, 1.f, 0.032f * bright * alpha), 44);
        r.drawCircle({gx, gy}, maxR * 0.68f, nxui::Color(1.f, 1.f, 1.f, 0.048f * bright * alpha), 40);
        r.drawCircle({gx, gy}, maxR * 0.44f, nxui::Color(1.f, 1.f, 1.f, 0.064f * bright * alpha), 36);
        r.drawCircle({gx, gy}, maxR * 0.22f, nxui::Color(1.f, 1.f, 1.f, 0.056f * bright * alpha), 28);

        // Subtle top/bottom vignette matching HTML radial stop (rgba(0,0,0,0.28) at corners)
        r.drawGradientRect({0.f, 0.f, 1280.f, 170.f},
                           nxui::Color(0.f, 0.f, 0.f, 0.22f * alpha),
                           nxui::Color(0.f, 0.f, 0.f, 0.f));
        r.drawGradientRect({0.f, 520.f, 1280.f, 200.f},
                           nxui::Color(0.f, 0.f, 0.f, 0.f),
                           nxui::Color(0.f, 0.f, 0.f, 0.26f * alpha));
    }

    // 3. 28 subtle floating luminous particles: rgba(210, 245, 255, p.a)
    for (const auto& p : m_particles) {
        const float px = zx(p.x * 1280.f);
        const float py = zy(p.y * 720.f);
        const float pr = p.r * zoomScale;
        r.drawCircle({px, py}, pr,
                     nxui::Color(210.f / 255.f, 245.f / 255.f, 1.f, p.a * bright * alpha), 12);
    }

    // 4. Four layered silk waves faithfully matching HTML renderWaveBackground()
    struct WaveLayer {
        float amp;
        float freq;
        float speed;
        float yOff;
        float alpha;
    };
    static constexpr WaveLayer kLayers[4] = {
        {44.f, 0.0022f,  1.00f, 0.46f, 0.16f},
        {58.f, 0.0017f, -0.75f, 0.54f, 0.13f},
        {34.f, 0.0028f,  1.35f, 0.62f, 0.11f},
        {66.f, 0.0013f,  0.55f, 0.72f, 0.09f},
    };

    constexpr int kSegs = 64; // 20px steps across 1280px, matching HTML x += 20
    constexpr float kStepX = 1280.f / static_cast<float>(kSegs);
    const float scrollPhase = pageScroll * 0.22f;
    const float botEdge = zy(760.f);

    for (int idx = 0; idx < 4; ++idx) {
        const WaveLayer& layer = kLayers[idx];
        const float baseY = 720.f * layer.yOff;

        // Two translucent bands approximating the HTML vertical waveGrad:
        // top 0..35% -> rgba(255,255,255, alpha+0.08) -> rgba(180,235,255, alpha)
        // bottom 35..100% -> softer cyan tail down to bottom edge
        const nxui::Color topBandCol(0.92f, 0.97f, 1.f, (layer.alpha + 0.05f) * bright * alpha);
        const nxui::Color midBandCol(180.f / 255.f, 235.f / 255.f, 1.f, (layer.alpha * 0.62f) * bright * alpha);
        const nxui::Color lowBandCol(180.f / 255.f, 235.f / 255.f, 1.f, (layer.alpha * 0.24f) * bright * alpha);
        const nxui::Color crestCol(1.f, 1.f, 1.f, (layer.alpha + 0.12f) * bright * alpha);

        auto evalRawY = [&](float x) -> float {
            const float phaseShift = scrollPhase * (0.6f + 0.25f * idx);
            return baseY
                 + std::sin(x * layer.freq + m_waveTime * layer.speed + idx * 1.4f + phaseShift) * layer.amp
                 + std::cos(x * layer.freq * 0.6f - m_waveTime * 0.65f + idx) * (layer.amp * 0.45f);
        };

        float px = zx(0.f);
        float py0 = zy(evalRawY(0.f));
        float py1 = py0 + (botEdge - py0) * 0.24f;
        float py2 = py0 + (botEdge - py0) * 0.58f;

        for (int s = 1; s <= kSegs; ++s) {
            const float rx = static_cast<float>(s) * kStepX;
            const float cx = zx(rx);
            const float cy0 = zy(evalRawY(rx));
            const float cy1 = cy0 + (botEdge - cy0) * 0.24f;
            const float cy2 = cy0 + (botEdge - cy0) * 0.58f;

            // Upper silk band near crest
            r.drawTriangle({px, py0}, {cx, cy0}, {px, py1}, topBandCol);
            r.drawTriangle({cx, cy0}, {cx, cy1}, {px, py1}, topBandCol);

            // Middle translucent cyan silk body
            r.drawTriangle({px, py1}, {cx, cy1}, {px, py2}, midBandCol);
            r.drawTriangle({cx, cy1}, {cx, cy2}, {px, py2}, midBandCol);

            // Lower soft fade down to bottom of screen
            r.drawTriangle({px, py2}, {cx, cy2}, {px, botEdge}, lowBandCol);
            r.drawTriangle({cx, cy2}, {cx, botEdge}, {px, botEdge}, lowBandCol);

            // Crisp luminous crest stroke (matching HTML ctx.lineWidth = 1.4)
            r.drawLine({px, py0}, {cx, cy0}, crestCol, 1.5f);

            px = cx; py0 = cy0; py1 = cy1; py2 = cy2;
        }
    }
}

} // namespace psvita
