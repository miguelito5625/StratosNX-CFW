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

    // Left corner tangents (entering along left side, exiting rightward along front edge)
    const nxui::Vec2 blCorner{cx - botHW, botY};
    const nxui::Vec2 blIn{blCorner.x + ux * r, blCorner.y - uy * r};
    const nxui::Vec2 blOut{blCorner.x + r, botY};

    // Right corner tangents (entering rightward along front edge, exiting up-inward along right side)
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

void CartridgeSlotView::drawBack(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const float sy = L.screenH / 720.f;
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);
    const float breath = p.mounting
        ? (0.72f + 0.28f * std::sin(p.timeSec * 6.5f))
        : (0.91f + 0.09f * std::sin(p.timeSec * 2.3f));
    const float glow = vis * (0.28f + 0.72f * glowBase) * breath;

    // 1. Soft elliptical cyan ambient floor bloom behind & under the slot
    if (p.glowTex && p.glowTex->valid() && glow > 0.01f) {
        const float gw = L.frontHalfW * 3.1f;
        const float gh = 112.f * sy;
        r.drawTexture(p.glowTex,
                      {L.centerX - gw * 0.5f, L.cutY - gh * 0.44f, gw, gh},
                      nxui::Color(0.10f, 0.72f, 1.0f, 0.34f * glow));
    }

    // 2. Outer subtle recessed shadow housing on pure black background
    drawFilledTrapezoid(r, L.centerX,
                        L.backY - 3.f * sy, L.frontY + 5.f * sy,
                        L.backHalfW + 6.f * sy, L.frontHalfW + 8.f * sy,
                        nxui::Color(0.01f, 0.02f, 0.035f, 0.85f * vis));

    // 3. Dark recessed perspective slot cavity (gives sunken depth behind the cartridge)
    drawFilledTrapezoid(r, L.centerX,
                        L.backY, L.frontY,
                        L.backHalfW, L.frontHalfW,
                        nxui::Color(0.030f, 0.052f, 0.082f, 0.96f * vis));

    // Inner recessed deeper shadow step
    drawFilledTrapezoid(r, L.centerX,
                        L.backY + 3.f * sy, L.frontY - 2.f * sy,
                        L.backHalfW - 4.f * sy, L.frontHalfW - 5.f * sy,
                        nxui::Color(0.012f, 0.020f, 0.032f, 0.98f * vis));

    // Deep pitch-black inner slot mouth slit right behind where the cartridge descends
    const float slitHalfW = L.cartW * 0.5f + 5.f * sy;
    r.drawRoundedRect({L.centerX - slitHalfW, L.cutY - 7.f * sy, slitHalfW * 2.f, 13.f * sy},
                      nxui::Color(0.004f, 0.007f, 0.012f, 0.99f * vis), 3.f * sy);

    // 4. Thin rear horizontal cyan edge (occluded by the inserted cartridge in front of it)
    const nxui::Vec2 backL{L.centerX - L.backHalfW, L.backY};
    const nxui::Vec2 backR{L.centerX + L.backHalfW, L.backY};
    r.drawLine(backL, backR, nxui::Color(0.14f, 0.76f, 1.0f, 0.16f * glow), 6.0f * sy);
    r.drawLine(backL, backR, nxui::Color(0.32f, 0.88f, 1.0f, 0.55f * glow), 1.6f * sy);
}

void CartridgeSlotView::drawFront(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const float sy = L.screenH / 720.f;
    const float glowBase = std::clamp(p.glow, 0.f, 1.f);
    const float breath = p.mounting
        ? (0.72f + 0.28f * std::sin(p.timeSec * 6.5f))
        : (0.91f + 0.09f * std::sin(p.timeSec * 2.3f));
    const float glow = vis * (0.28f + 0.72f * glowBase) * breath;

    // 1. Soft upward cyan light spill projected onto the lower visible face of the cartridge
    //    Strictly clipped to the cartridge's horizontal bounds above cutY so it never bleeds
    //    onto adjacent side cartridges or below the slot opening.
    if (glowBase > 0.01f && L.cartW > 4.f) {
        const float spillH = 74.f * sy;
        const float cartLeft = L.centerX - L.cartW * 0.5f;
        r.pushClipRect({cartLeft, L.cutY - spillH, L.cartW, spillH});

        // Subtle vertical cyan light wash rising from the slot mouth
        r.drawGradientRect({cartLeft, L.cutY - 34.f * sy, L.cartW, 34.f * sy},
                           nxui::Color(0.14f, 0.80f, 1.0f, 0.f),
                           nxui::Color(0.18f, 0.86f, 1.0f, 0.20f * glow));

        // Centered volumetric radial neon highlight onto the lower center of the cover
        if (p.glowTex && p.glowTex->valid()) {
            const float rw = L.cartW * 1.18f;
            const float rh = spillH * 1.65f;
            r.drawTexture(p.glowTex,
                          {L.centerX - rw * 0.5f, L.cutY - rh * 0.52f, rw, rh},
                          nxui::Color(0.16f, 0.84f, 1.0f, 0.34f * glow));
        }

        // Crisp subtle rim reflection right at the cartridge-slot contact line
        r.drawRect({cartLeft, L.cutY - 1.8f * sy, L.cartW, 1.8f * sy},
                   nxui::Color(0.45f, 0.94f, 1.0f, 0.32f * glow));

        r.popClipRect();
    }

    // 2. Dark recessed front lip covering the area directly below cutY (clean Z-order seam)
    const float tCut = std::clamp((L.cutY - L.backY) / std::max(1.f, L.frontY - L.backY), 0.f, 1.f);
    const float cutHW = L.backHalfW + (L.frontHalfW - L.backHalfW) * tCut;
    drawFilledTrapezoid(r, L.centerX,
                        L.cutY, L.frontY,
                        cutHW - 1.5f * sy, L.frontHalfW - 1.5f * sy,
                        nxui::Color(0.016f, 0.032f, 0.055f, 0.96f * vis));

    // Faint cyan inner floor bounce inside the front lip
    r.drawGradientRect({L.centerX - cutHW + 6.f * sy, L.cutY + 1.f * sy,
                        (cutHW - 6.f * sy) * 2.f, std::max(1.f, L.frontY - L.cutY - 2.f * sy)},
                       nxui::Color(0.06f, 0.36f, 0.54f, 0.14f * glow),
                       nxui::Color(0.14f, 0.72f, 0.98f, 0.24f * glow));

    // 3. Thin glowing neon cyan/blue perspective U-rim (outer halo + mid glow + crisp core)
    std::array<nxui::Vec2, 16> rimPts{};
    const int rimCount = buildFrontRimPoints(L, rimPts);

    drawPolyline(r, rimPts.data(), rimCount,
                 nxui::Color(0.08f, 0.68f, 1.0f, 0.16f * glow), 10.5f * sy);
    drawPolyline(r, rimPts.data(), rimCount,
                 nxui::Color(0.16f, 0.82f, 1.0f, 0.38f * glow), 4.8f * sy);
    drawPolyline(r, rimPts.data(), rimCount,
                 nxui::Color(0.46f, 0.93f, 1.0f, 0.96f * vis * (0.55f + 0.45f * glowBase)), 2.1f * sy);

    // Subtle specular cyan-white sheen along the center of the front edge
    const float sheenHW = (L.frontHalfW - L.cornerR) * 0.62f;
    r.drawLine({L.centerX - sheenHW, L.frontY}, {L.centerX + sheenHW, L.frontY},
               nxui::Color(0.76f, 0.97f, 1.0f, 0.68f * glow), 1.3f * sy);

    // 4. Minimalist status label directly beneath the slot: bright green LED + "INSERTADO"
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

        // Bright green LED with soft luminous bloom
        r.drawCircle(dotPos, dotR * 2.4f, nxui::Color(0.16f, 0.94f, 0.44f, 0.20f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR * 1.45f, nxui::Color(0.22f, 0.98f, 0.50f, 0.42f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR, nxui::Color(0.28f, 0.98f, 0.52f, 0.98f * lblAlpha), 16);
        r.drawCircle({dotPos.x - dotR * 0.25f, dotPos.y - dotR * 0.25f}, dotR * 0.34f,
                     nxui::Color(0.88f, 1.0f, 0.92f, 0.85f * lblAlpha), 10);

        // Soft light-gray / off-white "INSERTADO" text
        const float textX = startX + dotR * 2.f + gap;
        const float textY = L.labelY - textH * 0.5f;
        r.drawText(kInsertedText, {textX, textY}, p.labelFont,
                   nxui::Color(0.84f, 0.88f, 0.93f, 0.95f * lblAlpha), textScale);
    }
}

} // namespace xciflow
