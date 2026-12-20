#include "CartridgeSlotView.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace xciflow {
namespace {

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

inline nxui::Color resolveAccent(const nxui::Color& in) {
    if (in.a <= 0.01f) return CartridgeSlotView::defaultAccent();
    return nxui::Color(
        std::clamp(in.r, 0.f, 1.f),
        std::clamp(in.g, 0.f, 1.f),
        std::clamp(in.b, 0.f, 1.f),
        1.f);
}

inline nxui::Color mixWhite(const nxui::Color& c, float t, float alpha) {
    t = std::clamp(t, 0.f, 1.f);
    return nxui::Color(
        c.r + (1.f - c.r) * t,
        c.g + (1.f - c.g) * t,
        c.b + (1.f - c.b) * t,
        alpha);
}

// Draws a smooth polyline with rounded joints (small circles at intermediate points)
// so glowing neon edges never show miter gaps or sharp kinks at corners.
void drawPolyline(nxui::Renderer& r, const nxui::Vec2* pts, int count,
                  const nxui::Color& col, float thickness) {
    if (count < 2 || col.a <= 0.002f || thickness <= 0.f) return;
    const float halfT = thickness * 0.5f;
    for (int i = 0; i < count - 1; ++i) {
        r.drawLine(pts[i], pts[i + 1], col, thickness);
    }
    for (int i = 0; i < count; ++i) {
        r.drawCircle(pts[i], halfT, col, 10);
    }
}

// Builds the perspective U-shaped front/side rim with smooth rounded front corners:
//   back-left -> angled left side -> rounded front-left -> front edge ->
//   rounded front-right -> angled right side -> back-right
int buildFrontRimPoints(const CartridgeSlotView::Layout& L, std::array<nxui::Vec2, 16>& out) {
    const float cx = L.centerX;
    const float topY = L.backY;
    const float botY = L.frontY;
    const float topHW = L.backHalfW;
    const float botHW = L.frontHalfW;
    const float r = std::min(L.cornerR, (botY - topY) * 0.42f);

    const float dx = botHW - topHW;
    const float dy = std::max(1.f, botY - topY);
    const float sideLen = std::sqrt(dx * dx + dy * dy);
    const float ux = dx / sideLen; // unit vector pointing down-outward along side
    const float uy = dy / sideLen;

    const nxui::Vec2 blCorner{cx - botHW, botY};
    const nxui::Vec2 blIn{blCorner.x + ux * r, blCorner.y - uy * r};
    const nxui::Vec2 blOut{blCorner.x + r, botY};

    const nxui::Vec2 brCorner{cx + botHW, botY};
    const nxui::Vec2 brIn{brCorner.x - r, botY};
    const nxui::Vec2 brOut{brCorner.x - ux * r, brCorner.y - uy * r};

    auto quadBezier = [](const nxui::Vec2& p0, const nxui::Vec2& p1, const nxui::Vec2& p2, float t) {
        const float u = 1.f - t;
        return nxui::Vec2{
            u * u * p0.x + 2.f * u * t * p1.x + t * t * p2.x,
            u * u * p0.y + 2.f * u * t * p1.y + t * t * p2.y,
        };
    };

    int n = 0;
    out[n++] = {cx - topHW, topY};
    out[n++] = blIn;
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.33f);
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.67f);
    out[n++] = blOut;
    out[n++] = brIn;
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.33f);
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.67f);
    out[n++] = brOut;
    out[n++] = {cx + topHW, topY};
    return n;
}

void drawFilledTrapezoid(nxui::Renderer& r, float cx, float topY, float botY,
                         float topHW, float botHW, const nxui::Color& col) {
    if (col.a <= 0.002f) return;
    const nxui::Vec2 tl{cx - topHW, topY};
    const nxui::Vec2 tr{cx + topHW, topY};
    const nxui::Vec2 br{cx + botHW, botY};
    const nxui::Vec2 bl{cx - botHW, botY};
    r.drawTriangle(tl, tr, br, col);
    r.drawTriangle(tl, br, bl, col);
}

} // namespace

// ---------------------------------------------------------------------------
// SlotParticlePool (zero-allocation fixed object pool)
// ---------------------------------------------------------------------------

float SlotParticlePool::nextRand01() {
    std::uint32_t x = m_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rng = x ? x : 0xA341316Cu;
    return static_cast<float>(m_rng & 0x00FFFFFFu) * (1.f / 16777216.f);
}

void SlotParticlePool::clear() {
    for (auto& pt : m_pool) {
        pt.active = false;
    }
    m_activeCount = 0;
}

void SlotParticlePool::emitBurst(float centerX, float cutY, float cartW, float scaleY,
                                 const nxui::Color& accent, int count) {
    const nxui::Color col = resolveAccent(accent);
    const int spawnN = std::clamp(count, 25, std::min(40, kCapacity));
    const float halfSpan = std::max(40.f, cartW * 0.50f);

    // Clear previous burst cleanly so rapid re-triggers never stack or double-allocate
    clear();

    for (int i = 0; i < spawnN; ++i) {
        Particle& pt = m_pool[static_cast<std::size_t>(i)];

        // Stratified horizontal placement across the slot mouth with organic jitter
        // so particles fan symmetrically upward and outward to both sides in a clean arc.
        const float baseU = (spawnN > 1)
            ? (2.f * (static_cast<float>(i) + 0.5f) / static_cast<float>(spawnN) - 1.f)
            : 0.f;
        const float jitterU = (nextRand01() - 0.5f) * 0.22f;
        const float u = std::clamp(baseU + jitterU, -1.04f, 1.04f);

        pt.active = true;
        pt.x = centerX + u * halfSpan;
        pt.y = cutY + (nextRand01() - 0.5f) * 6.f * scaleY;

        // Fan outward laterally proportional to u, with strong upward fountain impulse
        const float sideSpeed = (92.f + 98.f * nextRand01()) * scaleY;
        const float randVx = (nextRand01() - 0.5f) * 58.f * scaleY;
        pt.vx = u * sideSpeed + randVx;

        // Arc profile: highest near the middle/inner rim, sweeping outward at the flanks
        const float archBoost = 1.f - 0.30f * std::abs(u);
        pt.vy = -(138.f + 148.f * nextRand01()) * archBoost * scaleY;

        pt.age = 0.f;
        pt.life = 0.66f + 0.24f * nextRand01(); // ~0.78s average fade-out
        pt.radius = (2.0f + 2.3f * nextRand01()) * scaleY;
        pt.coreMix = (nextRand01() < 0.35f) ? (0.45f + 0.30f * nextRand01()) : (0.12f + 0.18f * nextRand01());
        pt.color = col;
    }
    m_activeCount = spawnN;
}

void SlotParticlePool::update(float dt) {
    if (m_activeCount <= 0 || dt <= 0.f) return;
    const float clampedDt = std::min(dt, 0.05f);
    const float drag = std::exp(-1.75f * clampedDt);
    constexpr float kGravity = 290.f;

    int alive = 0;
    for (auto& pt : m_pool) {
        if (!pt.active) continue;
        pt.age += clampedDt;
        if (pt.age >= pt.life) {
            pt.active = false;
            continue;
        }
        pt.vx *= drag;
        pt.vy += kGravity * clampedDt;
        pt.x += pt.vx * clampedDt;
        pt.y += pt.vy * clampedDt;
        ++alive;
    }
    m_activeCount = alive;
}

void SlotParticlePool::draw(nxui::Renderer& r, const nxui::Texture* glowTex, float alpha) const {
    if (m_activeCount <= 0 || alpha <= 0.01f) return;

    for (const auto& pt : m_pool) {
        if (!pt.active) continue;
        const float t = std::clamp(pt.age / std::max(0.05f, pt.life), 0.f, 1.f);
        const float fadeIn = std::clamp(pt.age / 0.045f, 0.f, 1.f);
        const float fadeOut = std::pow(1.f - t, 1.65f);
        const float a = fadeIn * fadeOut * alpha;
        if (a <= 0.008f) continue;

        const float rad = pt.radius * (1.f - 0.50f * t);
        if (rad <= 0.3f) continue;

        // Soft luminous outer halo (uses precomputed radial texture when available for silky glow)
        if (glowTex && glowTex->valid()) {
            const float haloSz = rad * 7.2f;
            r.drawTexture(glowTex,
                          {pt.x - haloSz * 0.5f, pt.y - haloSz * 0.5f, haloSz, haloSz},
                          pt.color.withAlpha(0.55f * a));
        } else {
            r.drawCircle({pt.x, pt.y}, rad * 2.4f, pt.color.withAlpha(0.28f * a), 12);
        }

        // Crisp glowing particle body + hot white-tinted spark center
        r.drawCircle({pt.x, pt.y}, rad, mixWhite(pt.color, pt.coreMix, 0.94f * a), 12);
        r.drawCircle({pt.x, pt.y}, rad * 0.48f, mixWhite(pt.color, 0.78f, 0.92f * a), 10);
    }
}

// ---------------------------------------------------------------------------
// CartridgeSlotView (dynamic Ambient Glow tinted minimalist virtual slot)
// ---------------------------------------------------------------------------

CartridgeSlotView::Layout CartridgeSlotView::computeLayout(float screenW, float screenH,
                                                           float cartScreenW, float cartBottomY) {
    Layout L{};
    L.screenW = (screenW > 0.f) ? screenW : 1280.f;
    L.screenH = (screenH > 0.f) ? screenH : 720.f;
    const float sy = L.screenH / 720.f;

    L.centerX = L.screenW * 0.5f;
    L.cartW = cartScreenW;

    // Anchor the cut line just below the resting uninserted cartridge bottom so that
    // entering the slot is 100% continuous (0 px clipped at insertPos == 0) while
    // leaving ample bottom margin for the glowing rim and "● INSERTADO" indicator.
    L.cutY = std::min(cartBottomY + 6.f * sy, L.screenH * 0.836f);
    L.backY = L.cutY - 17.f * sy;
    L.frontY = L.cutY + 14.f * sy;

    const float halfCartW = cartScreenW * 0.5f;
    L.backHalfW = halfCartW + 13.f * sy;
    L.frontHalfW = halfCartW + 28.f * sy;
    L.cornerR = 8.5f * sy;
    L.labelY = L.frontY + 25.f * sy;
    return L;
}

CartridgeSlotView::Layout CartridgeSlotView::computeLayoutAt(float screenW, float screenH,
                                                             float cartScreenW,
                                                             float cutY720,
                                                             float slotScale) {
    Layout L{};
    L.screenW = (screenW > 0.f) ? screenW : 1280.f;
    L.screenH = (screenH > 0.f) ? screenH : 720.f;
    const float sy = L.screenH / 720.f;
    const float sc = std::clamp(slotScale, 0.55f, 1.25f) * sy;

    L.centerX = L.screenW * 0.5f;
    L.cartW = cartScreenW;
    L.cutY = cutY720 * sy;
    L.backY = L.cutY - 17.f * sc;
    L.frontY = L.cutY + 14.f * sc;

    const float halfCartW = cartScreenW * 0.5f;
    L.backHalfW = halfCartW + 13.f * sc;
    L.frontHalfW = halfCartW + 28.f * sc;
    L.cornerR = 8.5f * sc;
    L.labelY = std::min(L.frontY + 24.f * sc, L.screenH - 16.f * sy);
    L.visualScale = std::clamp(slotScale, 0.55f, 1.25f);
    return L;
}

CartridgeSlotView::Layout CartridgeSlotView::computeLayoutForPose(float screenW, float screenH,
                                                                  float centerX, float cutY,
                                                                  float cartScreenW,
                                                                  float visualScale) {
    Layout L{};
    L.screenW = (screenW > 0.f) ? screenW : 1280.f;
    L.screenH = (screenH > 0.f) ? screenH : 720.f;
    const float sy = L.screenH / 720.f;
    const float vs = std::clamp(visualScale, 0.45f, 1.25f);
    const float sc = vs * sy;

    L.centerX = centerX;
    L.cartW = std::max(24.f * sc, cartScreenW);
    L.cutY = cutY;
    L.backY = L.cutY - 17.f * sc;
    L.frontY = L.cutY + 14.f * sc;

    const float halfCartW = L.cartW * 0.5f;
    L.backHalfW = halfCartW + 13.f * sc;
    L.frontHalfW = halfCartW + 28.f * sc;
    L.cornerR = 8.5f * sc;
    L.labelY = std::min(L.frontY + 24.f * sc, L.screenH - 14.f * sy);
    L.visualScale = vs;
    return L;
}

void CartridgeSlotView::drawBack(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const float sy = (L.screenH / 720.f) * std::clamp(L.visualScale, 0.45f, 1.25f);
    const nxui::Color acc = resolveAccent(p.accent);
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);
    const float flash = std::clamp(p.impactFlash, 0.f, 1.f);
    const float breath = p.mounting
        ? (0.72f + 0.28f * std::sin(p.timeSec * 6.5f))
        : (0.91f + 0.09f * std::sin(p.timeSec * 2.3f));
    const float glow = std::min(1.45f, vis * (0.28f + 0.72f * glowBase) * breath + 0.42f * flash * vis);

    // 1. Soft elliptical ambient floor bloom tinted with dominant cover color
    if (p.glowTex && p.glowTex->valid() && glow > 0.01f) {
        const float gw = L.frontHalfW * (3.1f + 0.25f * flash);
        const float gh = (112.f + 16.f * flash) * sy;
        r.drawTexture(p.glowTex,
                      {L.centerX - gw * 0.5f, L.cutY - gh * 0.44f, gw, gh},
                      acc.withAlpha(std::min(0.62f, 0.34f * glow)));
    }

    // 2. Outer subtle recessed shadow housing on pure black background
    drawFilledTrapezoid(r, L.centerX,
                        L.backY - 3.f * sy, L.frontY + 5.f * sy,
                        L.backHalfW + 6.f * sy, L.frontHalfW + 8.f * sy,
                        nxui::Color(0.01f, 0.015f, 0.025f, 0.85f * vis));

    // 3. Dark recessed perspective slot cavity (gives sunken depth behind the cartridge)
    drawFilledTrapezoid(r, L.centerX,
                        L.backY, L.frontY,
                        L.backHalfW, L.frontHalfW,
                        nxui::Color(0.022f + 0.032f * acc.r,
                                    0.024f + 0.032f * acc.g,
                                    0.030f + 0.036f * acc.b,
                                    0.96f * vis));

    // Inner recessed deeper shadow step
    drawFilledTrapezoid(r, L.centerX,
                        L.backY + 3.f * sy, L.frontY - 2.f * sy,
                        L.backHalfW - 4.f * sy, L.frontHalfW - 5.f * sy,
                        nxui::Color(0.010f + 0.012f * acc.r,
                                    0.011f + 0.012f * acc.g,
                                    0.014f + 0.014f * acc.b,
                                    0.98f * vis));

    // Deep pitch-black inner slot mouth slit right behind where the cartridge descends
    const float slitHalfW = L.cartW * 0.5f + 5.f * sy;
    r.drawRoundedRect({L.centerX - slitHalfW, L.cutY - 7.f * sy, slitHalfW * 2.f, 13.f * sy},
                      nxui::Color(0.004f, 0.006f, 0.010f, 0.99f * vis), 3.f * sy);

    // 4. Thin rear horizontal neon edge (occluded by the inserted cartridge in front of it)
    const nxui::Vec2 backL{L.centerX - L.backHalfW, L.backY};
    const nxui::Vec2 backR{L.centerX + L.backHalfW, L.backY};
    r.drawLine(backL, backR, acc.withAlpha(std::min(0.45f, 0.16f * glow)), 6.0f * sy);
    r.drawLine(backL, backR, mixWhite(acc, 0.30f, std::min(0.85f, 0.55f * glow)), 1.6f * sy);
}

void CartridgeSlotView::drawFront(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const float sy = (L.screenH / 720.f) * std::clamp(L.visualScale, 0.45f, 1.25f);
    const nxui::Color acc = resolveAccent(p.accent);
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);
    const float flash = std::clamp(p.impactFlash, 0.f, 1.f);
    const float breath = p.mounting
        ? (0.72f + 0.28f * std::sin(p.timeSec * 6.5f))
        : (0.91f + 0.09f * std::sin(p.timeSec * 2.3f));
    const float glow = std::min(1.45f, vis * (0.28f + 0.72f * glowBase) * breath + 0.45f * flash * vis);

    // 1. Soft upward ambient light spill projected onto the lower visible face of the cartridge
    //    Strictly clipped to the cartridge's horizontal bounds above cutY.
    if ((glowBase > 0.01f || flash > 0.01f) && L.cartW > 4.f) {
        const float spillH = (74.f + 16.f * flash) * sy;
        const float cartLeft = L.centerX - L.cartW * 0.5f;
        r.pushClipRect({cartLeft, L.cutY - spillH, L.cartW, spillH});

        r.drawGradientRect({cartLeft, L.cutY - 34.f * sy, L.cartW, 34.f * sy},
                           acc.withAlpha(0.f),
                           acc.withAlpha(std::min(0.44f, 0.20f * glow)));

        if (p.glowTex && p.glowTex->valid()) {
            const float rw = L.cartW * (1.18f + 0.10f * flash);
            const float rh = spillH * 1.65f;
            r.drawTexture(p.glowTex,
                          {L.centerX - rw * 0.5f, L.cutY - rh * 0.52f, rw, rh},
                          acc.withAlpha(std::min(0.60f, 0.34f * glow)));
        }

        // Crisp luminous rim reflection right at the cartridge-slot contact line
        r.drawRect({cartLeft, L.cutY - 1.8f * sy, L.cartW, 1.8f * sy},
                   mixWhite(acc, 0.42f, std::min(0.75f, 0.34f * glow)));

        r.popClipRect();
    }

    // 2. Dark recessed front lip covering the area directly below cutY (clean Z-order seam)
    const float tCut = std::clamp((L.cutY - L.backY) / std::max(1.f, L.frontY - L.backY), 0.f, 1.f);
    const float cutHW = L.backHalfW + (L.frontHalfW - L.backHalfW) * tCut;
    drawFilledTrapezoid(r, L.centerX,
                        L.cutY, L.frontY,
                        cutHW - 1.5f * sy, L.frontHalfW - 1.5f * sy,
                        nxui::Color(0.014f + 0.018f * acc.r,
                                    0.015f + 0.018f * acc.g,
                                    0.019f + 0.020f * acc.b,
                                    0.96f * vis));

    // Faint dominant-color inner floor bounce inside the front lip
    r.drawGradientRect({L.centerX - cutHW + 6.f * sy, L.cutY + 1.f * sy,
                        (cutHW - 6.f * sy) * 2.f, std::max(1.f, L.frontY - L.cutY - 2.f * sy)},
                       acc.withAlpha(std::min(0.32f, 0.13f * glow)),
                       acc.withAlpha(std::min(0.48f, 0.24f * glow)));

    // 3. Thin glowing neon perspective U-rim tinted with dominant Ambient Glow color
    std::array<nxui::Vec2, 16> rimPts{};
    const int rimCount = buildFrontRimPoints(L, rimPts);

    drawPolyline(r, rimPts.data(), rimCount,
                 acc.withAlpha(std::min(0.42f, 0.17f * glow)), (10.5f + 2.5f * flash) * sy);
    drawPolyline(r, rimPts.data(), rimCount,
                 mixWhite(acc, 0.16f, std::min(0.72f, 0.39f * glow)), (4.8f + 1.0f * flash) * sy);
    drawPolyline(r, rimPts.data(), rimCount,
                 mixWhite(acc, 0.40f + 0.24f * flash, 0.96f * vis * (0.55f + 0.45f * glowBase)), 2.1f * sy);

    // Subtle specular sheen along the center of the front edge
    const float sheenHW = (L.frontHalfW - L.cornerR) * 0.62f;
    r.drawLine({L.centerX - sheenHW, L.frontY}, {L.centerX + sheenHW, L.frontY},
               mixWhite(acc, 0.68f, std::min(0.95f, 0.68f * glow)), 1.3f * sy);

    // 4. Minimalist status label directly beneath the slot: accent LED + "INSERTADO"
    //    NO title text ("RANURA VIRTUAL" omitted). Strictly hidden unless actually mounted.
    const float lblAlpha = std::clamp(p.labelAlpha, 0.f, 1.f) * vis;
    if (lblAlpha > 0.01f && p.labelFont) {
        static const std::string kInsertedText = "INSERTADO";
        const float textScale = 0.74f * sy;
        const nxui::Vec2 tsz = p.labelFont->measure(kInsertedText);
        const float textW = tsz.x * textScale;
        const float textH = tsz.y * textScale;

        const float dotR = 4.2f * sy;
        const float gap = 8.5f * sy;
        const float totalW = dotR * 2.f + gap + textW;
        const float startX = L.centerX - totalW * 0.5f;
        const nxui::Vec2 dotPos{startX + dotR, L.labelY};

        // Dominant-accent glowing LED with soft dual-layer bloom + bright core
        const float dotGlowBoost = 1.f + 0.35f * flash;
        r.drawCircle(dotPos, dotR * 2.5f * dotGlowBoost, acc.withAlpha(0.24f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR * 1.5f * dotGlowBoost, mixWhite(acc, 0.18f, 0.46f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR, mixWhite(acc, 0.30f, 0.98f * lblAlpha), 16);
        r.drawCircle({dotPos.x - dotR * 0.25f, dotPos.y - dotR * 0.25f}, dotR * 0.34f,
                     mixWhite(acc, 0.85f, 0.88f * lblAlpha), 10);

        // Soft light-gray / off-white "INSERTADO" text with subtle 14% accent harmony
        const float textX = startX + dotR * 2.f + gap;
        const float textY = L.labelY - textH * 0.5f;
        const nxui::Color lblCol(
            0.85f + (acc.r - 0.85f) * 0.14f,
            0.88f + (acc.g - 0.88f) * 0.14f,
            0.93f + (acc.b - 0.93f) * 0.14f,
            0.95f * lblAlpha);
        r.drawText(kInsertedText, {textX, textY}, p.labelFont, lblCol, textScale);
    }
}

} // namespace xciflow
