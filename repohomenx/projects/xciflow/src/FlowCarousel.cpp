#include "FlowCarousel.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace xciflow {
namespace {

constexpr float kPi = 3.14159265358979323846f;

struct Mat4 {
    float m[16]{};

    static Mat4 identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f;
        return r;
    }

    static Mat4 multiply(const Mat4& a, const Mat4& b) {
        Mat4 r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                r.m[col * 4 + row] =
                    a.m[0 * 4 + row] * b.m[col * 4 + 0] +
                    a.m[1 * 4 + row] * b.m[col * 4 + 1] +
                    a.m[2 * 4 + row] * b.m[col * 4 + 2] +
                    a.m[3 * 4 + row] * b.m[col * 4 + 3];
            }
        }
        return r;
    }

    // Standard right-handed OpenGL/deko3d perspective projection (camera looks down -Z).
    static Mat4 perspective(float fovYDeg, float aspect, float zNear, float zFar) {
        const float f = 1.f / std::tan(fovYDeg * 0.5f * kPi / 180.f);
        Mat4 r{};
        r.m[0]  = f / aspect;
        r.m[5]  = f;
        r.m[10] = (zFar + zNear) / (zNear - zFar);
        r.m[11] = -1.f;
        r.m[14] = (2.f * zFar * zNear) / (zNear - zFar);
        return r;
    }

    static Mat4 translate(float x, float y, float z) {
        Mat4 r = identity();
        r.m[12] = x;
        r.m[13] = y;
        r.m[14] = z;
        return r;
    }

    static Mat4 rotateY(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        Mat4 r = identity();
        r.m[0]  =  c;
        r.m[8]  =  s;
        r.m[2]  = -s;
        r.m[10] =  c;
        return r;
    }

    static Mat4 scale(float sx, float sy, float sz = 1.f) {
        Mat4 r = identity();
        r.m[0] = sx;
        r.m[5] = sy;
        r.m[10] = sz;
        return r;
    }
};

inline float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float easeInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t < 0.5f ? (4.f * t * t * t) : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeInCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * t;
}

struct ItemPose {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float rotYDeg = 0.f;
    float scale = 1.f;
    float shadeL = 1.f;
    float shadeR = 1.f;
    float alpha = 1.f;
};

ItemPose computePose(float d, ArtStyle style, float insertT, bool isMountedFocus) {
    ItemPose p;
    const float ad = std::abs(d);
    const float sign = (d < 0.f) ? -1.f : 1.f;
    const float sideMix = smoothstep(0.f, 1.0f, ad);

    if (style == ArtStyle::Cartridge) {
        // Classic 3D CoverFlow: centered front cartridge (~378px tall) with 4 angled
        // cartridges fanning cleanly to each side and generous top/bottom black margins.
        const float baseGap = 232.f;
        const float extraStep = 136.f;
        p.x = (ad <= 1.f) ? (d * baseGap)
                          : (sign * (baseGap + (ad - 1.f) * extraStep));
        p.y = -48.f;
        p.z = -175.f * sideMix - 74.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (42.f * sideMix + 6.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.0f - 0.15f * sideMix - 0.04f * std::max(0.f, ad - 1.f);

        if (isMountedFocus && insertT > 0.f) {
            const float ie = easeInOutCubic(insertT);
            // Smoothly lowers the focused cartridge into the bottom reader slot
            p.y -= 152.f * ie;
            p.scale *= (1.0f - 0.06f * ie);
        }
    } else {
        // Crisp rounded square icons in the same balanced 3D perspective.
        const float baseGap = 278.f;
        const float extraStep = 162.f;
        p.x = (ad <= 1.f) ? (d * baseGap)
                          : (sign * (baseGap + (ad - 1.f) * extraStep));
        p.y = -48.f;
        p.z = -185.f * sideMix - 78.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (40.f * sideMix + 5.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.0f - 0.14f * sideMix - 0.04f * std::max(0.f, ad - 1.f);
    }

    // Subtle directional lighting: inner edge brighter, outer recessed edge gently shaded
    const float baseShade = std::clamp(1.0f - 0.14f * sideMix - 0.10f * std::max(0.f, ad - 1.f), 0.34f, 1.0f);
    if (ad < 0.05f) {
        p.shadeL = p.shadeR = 1.0f;
    } else if (d < 0.f) {
        p.shadeL = baseShade * 0.80f;
        p.shadeR = baseShade * 1.00f;
    } else {
        p.shadeL = baseShade * 1.00f;
        p.shadeR = baseShade * 0.80f;
    }

    p.alpha = std::clamp(1.0f - std::max(0.f, ad - 3.65f) * 0.65f, 0.f, 1.f);
    return p;
}

void drawMinimalNavArrow(nxui::Renderer& r, float cx, float cy, bool pointRight, float alpha) {
    if (alpha <= 0.01f) return;
    const float hw = 7.5f;
    const float hh = 11.5f;
    const nxui::Vec2 tip{pointRight ? (cx + hw) : (cx - hw), cy};
    const nxui::Vec2 top{pointRight ? (cx - hw) : (cx + hw), cy - hh};
    const nxui::Vec2 bot{pointRight ? (cx - hw) : (cx + hw), cy + hh};
    const nxui::Color col(0.78f, 0.82f, 0.88f, alpha);
    r.drawLine(tip, top, col, 1.7f);
    r.drawLine(tip, bot, col, 1.7f);
    r.drawLine(top, bot, col, 1.5f);
}

} // namespace

void FlowCarousel::draw(nxui::Renderer& r,
                        const std::vector<cards::Game>& items,
                        CartridgeArtCache& artCache,
                        const CartridgeSlotView& slotView,
                        const RenderParams& params) const {
    const int n = static_cast<int>(items.size());
    const bool hasExiting = (params.exitingItems != nullptr && !params.exitingItems->empty());
    if ((n <= 0 && !hasExiting) || params.alpha <= 0.01f) return;

    // Camera positioned at (0, 0, +1040) looking down -Z toward origin.
    // At z = 0, visible vertical half-height = 1040 * tan(20 deg) ~= 378.5 units (~1.05x logical px).
    constexpr float kCamZ = 1040.f;
    const Mat4 proj = Mat4::perspective(40.f, 1280.f / 720.f, 20.f, 4000.f);
    const Mat4 view = Mat4::translate(0.f, 0.f, -kCamZ);
    const Mat4 vp = Mat4::multiply(proj, view);

    const float halfW = (params.style == ArtStyle::Cartridge) ? 142.f : 142.f;
    const float halfH = (params.style == ArtStyle::Cartridge) ? 198.f : 142.f;
    const float cornerRad = (params.style == ArtStyle::Cartridge) ? 20.f : 24.f;

    // Render any USB-disconnecting ghost cartridges sliding downward + fading out
    if (hasExiting && params.style == ArtStyle::Cartridge) {
        const auto& exList = *params.exitingItems;
        std::vector<std::size_t> exOrder;
        exOrder.reserve(exList.size());
        for (std::size_t i = 0; i < exList.size(); ++i) {
            if (exList[i].progress < 0.999f) exOrder.push_back(i);
        }
        std::sort(exOrder.begin(), exOrder.end(), [&](std::size_t a, std::size_t b) {
            return std::abs(exList[a].relD) > std::abs(exList[b].relD);
        });
        for (std::size_t eiIdx : exOrder) {
            const auto& ex = exList[eiIdx];
            ItemPose pose = computePose(ex.relD, ArtStyle::Cartridge, 0.f, false);
            const float p = std::clamp(ex.progress, 0.f, 1.f);
            const float ei = easeInCubic(p);
            pose.y -= 195.f * ei;
            pose.scale *= (1.0f - 0.10f * ei);
            pose.alpha *= (1.0f - std::clamp(p * 1.15f, 0.f, 1.f));
            const float a = pose.alpha * params.alpha;
            if (a <= 0.01f) continue;

            const Mat4 modelBase = Mat4::multiply(
                Mat4::translate(pose.x, pose.y, pose.z - 22.f * ei),
                Mat4::multiply(Mat4::rotateY(pose.rotYDeg), Mat4::scale(pose.scale, pose.scale, 1.f)));

            if (std::abs(pose.rotYDeg) > 3.f) {
                const float edgeShiftX = (ex.relD < 0.f) ? -10.f : 10.f;
                const Mat4 backModel = Mat4::multiply(
                    Mat4::translate(pose.x + edgeShiftX, pose.y, pose.z - 22.f * ei - 14.f),
                    Mat4::multiply(Mat4::rotateY(pose.rotYDeg), Mat4::scale(pose.scale, pose.scale, 1.f)));
                const Mat4 backMvp = Mat4::multiply(vp, backModel);
                const nxui::Color edgeCol(0.14f * pose.shadeL, 0.15f * pose.shadeL, 0.18f * pose.shadeL, 0.90f * a);
                r.drawQuad3D(nullptr, backMvp.m, halfW, halfH, cornerRad, edgeCol);
            }

            const Mat4 mvp = Mat4::multiply(vp, modelBase);
            float texFade = 0.f;
            const nxui::Texture* tex = artCache.find(ex.id, ArtStyle::Cartridge, params.nowSec, texFade);
            if (!tex || texFade < 0.99f) {
                const nxui::Color phL(0.13f * pose.shadeL, 0.14f * pose.shadeL, 0.17f * pose.shadeL, a);
                const nxui::Color phR(0.13f * pose.shadeR, 0.14f * pose.shadeR, 0.17f * pose.shadeR, a);
                r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad, phL, phR);
            }
            if (tex) {
                const float ta = a * texFade;
                const nxui::Color cL(pose.shadeL, pose.shadeL, pose.shadeL, ta);
                const nxui::Color cR(pose.shadeR, pose.shadeR, pose.shadeR, ta);
                r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad, cL, cR);
            }
        }
    }

    if (n <= 0) return;

    // Collect visible items within [-4.5 .. +4.5] and sort back-to-front (Painter's Algorithm).
    std::vector<int> drawOrder;
    drawOrder.reserve(11);
    const int center = std::clamp(static_cast<int>(std::lround(params.scroll)), 0, n - 1);
    for (int i = std::max(0, center - 5); i <= std::min(n - 1, center + 5); ++i) {
        if (std::abs(static_cast<float>(i) - params.scroll) <= 4.6f) {
            drawOrder.push_back(i);
        }
    }
    std::sort(drawOrder.begin(), drawOrder.end(), [&](int a, int b) {
        return std::abs(static_cast<float>(a) - params.scroll) >
               std::abs(static_cast<float>(b) - params.scroll);
    });

    const bool showSlot = (params.style == ArtStyle::Cartridge) && (params.slotVis > 0.005f);
    bool slotDrawn = false;

    for (int idx : drawOrder) {
        const float d = static_cast<float>(idx) - params.scroll;
        const bool isCenter = (idx == params.focusIndex && std::abs(d) < 0.65f);
        const bool isInsertedItem = showSlot && isCenter && (params.insertT > 0.001f);
        const bool isRunning = (idx == params.runningIndex);

        // Draw slot back immediately before the center cartridge
        if (showSlot && isCenter && !slotDrawn) {
            slotView.drawBack(r, params.slotVis);
        }

        ItemPose pose = computePose(d, params.style, params.insertT, isInsertedItem);
        if (params.enterProgress && idx >= 0 &&
            static_cast<std::size_t>(idx) < params.enterProgress->size()) {
            const float ep = std::clamp((*params.enterProgress)[static_cast<std::size_t>(idx)], 0.f, 1.f);
            if (ep < 0.999f) {
                const float ee = easeOutCubic(ep);
                pose.y -= 195.f * (1.f - ee);
                pose.scale *= (0.90f + 0.10f * ee);
                pose.alpha *= std::clamp(ep * 1.45f, 0.f, 1.f);
            }
        }
        if (pose.alpha <= 0.01f) continue;

        const float a = pose.alpha * params.alpha;

        // Clip lower portion of center cartridge at the slot mouth while inserting/mounted
        const bool clipForSlot = isInsertedItem && (params.slotVis > 0.05f);
        if (clipForSlot) {
            const float mouthY = slotView.slotMouthY(params.slotVis);
            r.pushClipRect({0.f, 0.f, 1280.f, mouthY});
        }

        const Mat4 modelBase = Mat4::multiply(
            Mat4::translate(pose.x, pose.y, pose.z),
            Mat4::multiply(Mat4::rotateY(pose.rotYDeg), Mat4::scale(pose.scale, pose.scale, 1.f)));

        // Subtle 3D thickness edge (recessed dark backplate slightly shifted along -Z)
        if (std::abs(pose.rotYDeg) > 3.f) {
            const float edgeShiftX = (d < 0.f) ? -10.f : 10.f;
            const Mat4 backModel = Mat4::multiply(
                Mat4::translate(pose.x + edgeShiftX, pose.y, pose.z - 14.f),
                Mat4::multiply(Mat4::rotateY(pose.rotYDeg), Mat4::scale(pose.scale, pose.scale, 1.f)));
            const Mat4 backMvp = Mat4::multiply(vp, backModel);
            const nxui::Color edgeCol(0.14f * pose.shadeL, 0.15f * pose.shadeL, 0.18f * pose.shadeL, 0.96f * a);
            r.drawQuad3D(nullptr, backMvp.m, halfW, halfH, cornerRad, edgeCol);
        }

        const Mat4 mvp = Mat4::multiply(vp, modelBase);

        // Luminous emerald outer glow behind a currently running application icon
        if (isRunning) {
            const float pulse = 0.80f + 0.20f * std::sin(params.nowSec * 3.6f);
            const nxui::Color outerGlow(0.10f, 0.88f, 0.48f, (isCenter ? 0.28f : 0.16f) * pulse * a);
            const nxui::Color innerGlow(0.20f, 0.96f, 0.56f, (isCenter ? 0.40f : 0.22f) * pulse * a);
            r.drawQuad3D(nullptr, mvp.m, halfW + 10.f, halfH + 10.f, cornerRad + 8.f, outerGlow);
            r.drawQuad3D(nullptr, mvp.m, halfW + 4.5f, halfH + 4.5f, cornerRad + 4.f, innerGlow);
        }

        const cards::Game& item = items[static_cast<std::size_t>(idx)];
        float texFade = 0.f;
        const nxui::Texture* tex = artCache.find(item.id, params.style, params.nowSec, texFade);

        // Always draw dark rounded placeholder shell underneath while texture fades in
        if (!tex || texFade < 0.99f) {
            const nxui::Color phL(0.13f * pose.shadeL, 0.14f * pose.shadeL, 0.17f * pose.shadeL, a);
            const nxui::Color phR(0.13f * pose.shadeR, 0.14f * pose.shadeR, 0.17f * pose.shadeR, a);
            r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad, phL, phR);
        }

        if (tex) {
            const float ta = a * texFade;
            const nxui::Color cL(pose.shadeL, pose.shadeL, pose.shadeL, ta);
            const nxui::Color cR(pose.shadeR, pose.shadeR, pose.shadeR, ta);
            r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad, cL, cR);
        }

        // Crisp rim outline (luminous green on running app, teal on mounted cartridge, subtle silver on focused)
        if (isRunning || params.style == ArtStyle::SquareIcon || idx == params.mountedIndex || isCenter) {
            nxui::Color borderCol(0.46f, 0.50f, 0.58f, (isCenter ? 0.42f : 0.22f) * a);
            float thick = isCenter ? 2.2f : 1.4f;
            if (isRunning) {
                borderCol = nxui::Color(0.24f, 0.98f, 0.58f, (isCenter ? 0.98f : 0.78f) * a);
                thick = isCenter ? 3.8f : 2.6f;
            } else if (idx == params.mountedIndex && params.style == ArtStyle::Cartridge) {
                borderCol = nxui::Color(0.24f, 0.88f, 0.86f, (isCenter ? 0.65f : 0.48f) * a);
                thick = 2.6f;
            }
            r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad, borderCol, thick);
        }

        if (clipForSlot) {
            r.popClipRect();
        }

        // Draw slot front lip over the inserted center cartridge
        if (showSlot && isCenter && !slotDrawn) {
            slotView.drawFront(r, params.slotVis, params.ledMode, params.nowSec);
            slotDrawn = true;
        }
    }

    // Fallback if slot is visible while center was out of range
    if (showSlot && !slotDrawn) {
        slotView.drawBack(r, params.slotVis);
        slotView.drawFront(r, params.slotVis, params.ledMode, params.nowSec);
    }

    // Minimalist hollow triangular navigation arrows (< and >) on left & right screen edges
    if (n > 1) {
        const float leftAlpha  = (params.focusIndex > 0)     ? (0.76f * params.alpha) : (0.20f * params.alpha);
        const float rightAlpha = (params.focusIndex < n - 1) ? (0.76f * params.alpha) : (0.20f * params.alpha);
        drawMinimalNavArrow(r, 32.f,   405.f, false, leftAlpha);
        drawMinimalNavArrow(r, 1248.f, 405.f, true,  rightAlpha);
    }
}

int FlowCarousel::hitTest(float x, float y, int itemCount, float scroll, ArtStyle style) const {
    if (itemCount <= 0 || y < 200.f || y > 620.f) return -1;
    const int center = std::clamp(static_cast<int>(std::lround(scroll)), 0, itemCount - 1);
    const float centerHalfW = (style == ArtStyle::Cartridge) ? 140.f : 142.f;
    if (std::abs(x - 640.f) <= centerHalfW) return center;
    const float step = (style == ArtStyle::Cartridge) ? 142.f : 165.f;
    const float delta = (x - 640.f) / step;
    const int pick = std::clamp(static_cast<int>(std::lround(scroll + delta)), 0, itemCount - 1);
    return pick;
}

int FlowCarousel::hitTestArrow(float x, float y) const {
    if (y < 340.f || y > 470.f) return 0;
    if (x <= 72.f) return -1;
    if (x >= 1208.f) return +1;
    return 0;
}

} // namespace xciflow
