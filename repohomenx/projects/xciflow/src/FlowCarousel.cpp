#include "FlowCarousel.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace xciflow {
namespace {

using namespace layout_metrics;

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

    static Mat4 rotateX(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        Mat4 r = identity();
        r.m[5]  =  c;
        r.m[9]  = -s;
        r.m[6]  =  s;
        r.m[10] =  c;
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

    static Mat4 rotateZ(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        Mat4 r = identity();
        r.m[0] =  c;
        r.m[4] = -s;
        r.m[1] =  s;
        r.m[5] =  c;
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

Mat4 buildRotation(const LayoutPose& pose) {
    Mat4 rot = Mat4::identity();
    if (std::abs(pose.rotYDeg) > 0.01f) rot = Mat4::multiply(rot, Mat4::rotateY(pose.rotYDeg));
    if (std::abs(pose.rotXDeg) > 0.01f) rot = Mat4::multiply(rot, Mat4::rotateX(pose.rotXDeg));
    if (std::abs(pose.rotZDeg) > 0.01f) rot = Mat4::multiply(rot, Mat4::rotateZ(pose.rotZDeg));
    return rot;
}

inline float phase01(float x, float e0, float e1) {
    return std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
}

inline float easeInOutCubicLocal(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f) ? (4.f * t * t * t)
                      : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline float easeOutCubicLocal(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

// Renders the perpendicular 3D side wall of a closed Nintendo Switch retail box:
//   - Left boxes (rotYDeg > 0): official vibrant red Nintendo Switch spine on local -kBoxHalfW
//   - Right boxes (rotYDeg < 0): frosted translucent clear-white polycarbonate edge on local +kBoxHalfW
void drawBoxSideWall(nxui::Renderer& r,
                     const Mat4& vp,
                     const LayoutPose& pose,
                     const Mat4& rotM,
                     const nxui::Texture* spineTex,
                     float alpha) {
    if (pose.thicknessEdge <= 0.02f || std::abs(pose.rotYDeg) <= 2.5f) return;
    const float halfD = kBoxDepth * 0.5f;
    const bool showLeftSpine = (pose.rotYDeg > 0.f);
    const float edgeX = showLeftSpine ? -kBoxHalfW : +kBoxHalfW;
    const float sideRotY = showLeftSpine ? -90.f : +90.f;

    const Mat4 boxWorld = Mat4::multiply(
        Mat4::translate(pose.x, pose.y, pose.z),
        Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, pose.scale)));
    const Mat4 sideLocal = Mat4::multiply(
        Mat4::translate(edgeX, 0.f, -halfD),
        Mat4::rotateY(sideRotY));
    const Mat4 sideMvp = Mat4::multiply(vp, Mat4::multiply(boxWorld, sideLocal));

    const float sa = alpha * pose.thicknessEdge;
    if (showLeftSpine && spineTex) {
        const float sh = std::clamp(pose.shadeR * 0.96f, 0.38f, 1.0f);
        const nxui::Color cBack(sh * 0.78f, sh * 0.78f, sh * 0.78f, sa);
        const nxui::Color cFront(sh, sh, sh, sa);
        r.drawQuad3D(spineTex, sideMvp.m, halfD, kBoxHalfH, 3.5f, cBack, cFront);
    } else {
        const float sh = std::clamp(pose.shadeL * 0.96f, 0.42f, 1.0f);
        const nxui::Color cFront(0.88f * sh, 0.91f * sh, 0.96f * sh, 0.94f * sa);
        const nxui::Color cBack(0.68f * sh, 0.72f * sh, 0.78f * sh, 0.88f * sa);
        r.drawQuad3D(nullptr, sideMvp.m, halfD, kBoxHalfH, 4.f, cFront, cBack);
        r.drawQuad3D(nullptr, sideMvp.m, 1.4f, kBoxHalfH * 0.94f, 0.f,
                     nxui::Color(0.32f * sh, 0.36f * sh, 0.44f * sh, 0.55f * sa));
        r.drawQuad3D(nullptr, sideMvp.m, halfD, kBoxHalfH, 4.f,
                     nxui::Color(0.96f * sh, 0.98f * sh, 1.0f * sh, 0.72f * sa), 1.3f);
    }
}

bool projectLocalPoint(const Mat4& mvp, float lx, float ly, float screenW, float screenH, nxui::Vec2& out) {
    const float cx = mvp.m[0] * lx + mvp.m[4] * ly + mvp.m[12];
    const float cy = mvp.m[1] * lx + mvp.m[5] * ly + mvp.m[13];
    const float cw = mvp.m[3] * lx + mvp.m[7] * ly + mvp.m[15];
    if (cw <= 1e-4f) return false;
    out.x = (cx / cw * 0.5f + 0.5f) * screenW;
    out.y = (0.5f - cy / cw * 0.5f) * screenH;
    return true;
}

void drawNavArrow(nxui::Renderer& r, float cx, float cy, bool pointRight, float chevronMix, float alpha) {
    if (alpha <= 0.01f) return;
    const float cm = std::clamp(chevronMix, 0.f, 1.f);

    // Classic CoverFlow hollow triangle fades out cleanly into modern crisp "<" / ">" chevron
    if (cm < 0.99f) {
        const float triA = alpha * (1.f - cm);
        const float hw = 7.5f;
        const float hh = 11.5f;
        const nxui::Vec2 tip{pointRight ? (cx + hw) : (cx - hw), cy};
        const nxui::Vec2 top{pointRight ? (cx - hw) : (cx + hw), cy - hh};
        const nxui::Vec2 bot{pointRight ? (cx - hw) : (cx + hw), cy + hh};
        const nxui::Color col(0.78f, 0.82f, 0.88f, triA);
        r.drawLine(tip, top, col, 1.7f);
        r.drawLine(tip, bot, col, 1.7f);
        r.drawLine(top, bot, col, 1.5f);
    }

    if (cm > 0.01f) {
        const float chevA = alpha * cm;
        const float hw = 7.5f;
        const float hh = 14.5f;
        const nxui::Vec2 tip{pointRight ? (cx + hw) : (cx - hw), cy};
        const nxui::Vec2 top{pointRight ? (cx - hw) : (cx + hw), cy - hh};
        const nxui::Vec2 bot{pointRight ? (cx - hw) : (cx + hw), cy + hh};
        const nxui::Color shadowCol(0.02f, 0.04f, 0.08f, 0.55f * chevA);
        const nxui::Color col(0.92f, 0.96f, 1.0f, 0.94f * chevA);
        r.drawLine({tip.x + 1.f, tip.y + 1.f}, {top.x + 1.f, top.y + 1.f}, shadowCol, 3.6f);
        r.drawLine({tip.x + 1.f, tip.y + 1.f}, {bot.x + 1.f, bot.y + 1.f}, shadowCol, 3.6f);
        r.drawLine(tip, top, col, 2.4f);
        r.drawLine(tip, bot, col, 2.4f);
        r.drawCircle(tip, 1.2f, col, 8);
    }
}

void drawBottomSelectionPointer(nxui::Renderer& r, const nxui::Vec2& baseCenter, float sy,
                                const nxui::Color& accentCol, float strength) {
    if (strength <= 0.02f) return;
    const float s = std::clamp(strength, 0.f, 1.f);
    const float hw = 13.5f * sy;
    const float hh = 12.0f * sy;
    const nxui::Vec2 leftPt{baseCenter.x - hw, baseCenter.y - 0.5f * sy};
    const nxui::Vec2 rightPt{baseCenter.x + hw, baseCenter.y - 0.5f * sy};
    const nxui::Vec2 tipPt{baseCenter.x, baseCenter.y + hh};

    // Soft outer glow halo around the downward notch
    r.drawLine({leftPt.x - 1.f, leftPt.y}, {tipPt.x, tipPt.y + 1.5f * sy},
               accentCol.withAlpha(0.26f * s), 7.5f * sy);
    r.drawLine({rightPt.x + 1.f, rightPt.y}, {tipPt.x, tipPt.y + 1.5f * sy},
               accentCol.withAlpha(0.26f * s), 7.5f * sy);

    // Dark interior fill matching the card shadow seam
    r.drawTriangle(leftPt, rightPt, tipPt, nxui::Color(0.03f, 0.06f, 0.12f, 0.94f * s));

    // Crisp luminous cyan V-border seamlessly continuing the selected card outline
    const nxui::Color brightEdge(
        accentCol.r + (1.f - accentCol.r) * 0.40f,
        accentCol.g + (1.f - accentCol.g) * 0.40f,
        accentCol.b + (1.f - accentCol.b) * 0.40f,
        0.96f * s);
    r.drawLine(leftPt, tipPt, accentCol.withAlpha(0.95f * s), 3.4f * sy);
    r.drawLine(rightPt, tipPt, accentCol.withAlpha(0.95f * s), 3.4f * sy);
    r.drawLine(leftPt, tipPt, brightEdge, 1.7f * sy);
    r.drawLine(rightPt, tipPt, brightEdge, 1.7f * sy);
    r.drawCircle(tipPt, 1.8f * sy, brightEdge, 10);
}

} // namespace

CartridgeSlotView::Layout FlowCarousel::computeSlotLayout(float screenW, float screenH) {
    const float safeW = (screenW > 0.f) ? screenW : 1280.f;
    const float safeH = (screenH > 0.f) ? screenH : 720.f;
    const float projScale = (safeH * 0.5f) / (kCamZ * std::tan(kFovYDeg * 0.5f * kPi / 180.f));
    const float uninsertedBotY = safeH * 0.5f - (kBaseY - kCartHalfH) * projScale;
    const float insertedCartW = 2.f * kCartHalfW * kInsertScale * projScale;
    return CartridgeSlotView::computeLayout(safeW, safeH, insertedCartW, uninsertedBotY);
}

void FlowCarousel::draw(nxui::Renderer& r,
                        const std::vector<cards::Game>& items,
                        CartridgeArtCache& artCache,
                        const CartridgeSlotView& slotView,
                        const LayoutManager& layoutManager,
                        const RenderParams& params) const {
    const int n = static_cast<int>(items.size());
    const bool hasExiting = (params.exitingItems != nullptr && !params.exitingItems->empty());
    if ((n <= 0 && !hasExiting) || params.alpha <= 0.01f) return;

    const float screenW = static_cast<float>(r.width());
    const float screenH = static_cast<float>(r.height());
    const float aspect = screenW / std::max(1.f, screenH);
    const float sx = screenW / 1280.f;
    const float sy = screenH / 720.f;

    // Camera positioned at (0, 0, +1040) looking down -Z toward origin.
    const Mat4 proj = Mat4::perspective(kFovYDeg, aspect, 20.f, 4000.f);
    const Mat4 view = Mat4::translate(0.f, 0.f, -kCamZ);
    const Mat4 vp = Mat4::multiply(proj, view);

    const LayoutVisualStyle vis = layoutManager.evaluateVisualStyle(params.style);
    const float slotStrength = std::clamp(vis.slotStrength, 0.f, 1.f);

    // Exact screen-space projection factor at z = 0 (proportional to screenH -> 720p/1080p invariant)
    const float projScale = (screenH * 0.5f) / (kCamZ * std::tan(kFovYDeg * 0.5f * kPi / 180.f));
    const float insertedCartH = 2.f * kCartHalfH * kInsertScale * projScale;

    // CoverFlow/BoxFlow use the canonical CoverFlow slot geometry; compact layouts (e.g. BottomRow)
    // seamlessly morph slot position, width and rim scale using LayoutVisualStyle.
    const CartridgeSlotView::Layout baseSlotLayout = computeSlotLayout(screenW, screenH);
    const CartridgeSlotView::Layout slotLayout = (std::abs(vis.slotCutY - 600.f) > 0.5f ||
                                                  std::abs(vis.slotScale - 1.f) > 0.005f)
        ? CartridgeSlotView::computeLayoutAt(screenW, screenH, vis.slotCartWidth * sy, vis.slotCutY, vis.slotScale)
        : baseSlotLayout;

    const float targetTopY = baseSlotLayout.cutY - (1.f - kSubmergedRatio) * insertedCartH;
    const float targetMidY = targetTopY + 0.5f * insertedCartH;
    const float insertedWorldY = (screenH * 0.5f - targetMidY) / projScale;
    const float descentDeltaY = insertedWorldY - kBaseY;

    const bool isCartCategory = (params.style == ArtStyle::Cartridge || params.style == ArtStyle::BoxCase);
    const LayoutManager::ArtSwapEffect artFx = layoutManager.evaluateArtSwapEffect(isCartCategory);
    const nxui::Texture* boxSpineTex = (params.style == ArtStyle::BoxCase)
        ? artCache.getBoxSpineTexture(r.gpu(), r)
        : nullptr;

    LayoutContext layoutCtx{};
    layoutCtx.style = params.style;
    layoutCtx.scroll = params.scroll;
    layoutCtx.itemCount = n;
    layoutCtx.focusIndex = params.focusIndex;
    layoutCtx.insertDepth = params.insertDepth;
    layoutCtx.boxOpenActive = (params.style == ArtStyle::BoxCase) &&
                              (params.slotCartIndex >= 0 && params.slotCartIndex < n) &&
                              (params.insertDepth > 0.005f) &&
                              (slotStrength > 0.10f) &&
                              !artFx.active;
    layoutCtx.openBoxRelD = layoutCtx.boxOpenActive
        ? (static_cast<float>(params.slotCartIndex) - params.scroll)
        : 0.f;
    layoutCtx.descentDeltaY = descentDeltaY;
    layoutCtx.nowSec = params.nowSec;
    layoutCtx.screenW = screenW;
    layoutCtx.screenH = screenH;

    const float halfW = (params.style == ArtStyle::Cartridge)
        ? kCartHalfW
        : ((params.style == ArtStyle::BoxCase) ? kBoxHalfW : kIconHalf);
    const float halfH = (params.style == ArtStyle::Cartridge)
        ? kCartHalfH
        : ((params.style == ArtStyle::BoxCase) ? kBoxHalfH : kIconHalf);
    const float cornerRad = (params.style == ArtStyle::Cartridge)
        ? 20.f
        : ((params.style == ArtStyle::BoxCase) ? 13.f : 24.f);

    // Render any USB-disconnecting ghost cartridges/boxes sliding downward + fading out
    if (hasExiting && isCartCategory) {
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
            LayoutPose pose = layoutManager.evaluatePose(ex.relD, layoutCtx, false);
            layoutManager.applyExitAnimation(pose, ex.progress);
            const float a = pose.alpha * params.alpha;
            if (a <= 0.01f) continue;

            const Mat4 rotM = buildRotation(pose);
            const Mat4 modelBase = Mat4::multiply(
                Mat4::translate(pose.x, pose.y, pose.z),
                Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, 1.f)));

            if (params.style == ArtStyle::BoxCase) {
                drawBoxSideWall(r, vp, pose, rotM, boxSpineTex, a);
            } else if (pose.thicknessEdge > 0.02f && std::abs(pose.rotYDeg) > 3.f) {
                const float edgeShiftX = (ex.relD < 0.f) ? -10.f : 10.f;
                const Mat4 backModel = Mat4::multiply(
                    Mat4::translate(pose.x + edgeShiftX, pose.y, pose.z - 14.f),
                    Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, 1.f)));
                const Mat4 backMvp = Mat4::multiply(vp, backModel);
                const nxui::Color edgeCol(0.14f * pose.shadeL, 0.15f * pose.shadeL, 0.18f * pose.shadeL,
                                          0.90f * a * pose.thicknessEdge);
                r.drawQuad3D(nullptr, backMvp.m, halfW, halfH, cornerRad, edgeCol);
            }

            const Mat4 mvp = Mat4::multiply(vp, modelBase);
            float texFade = 0.f;
            const nxui::Texture* tex = artCache.find(ex.id, params.style, params.nowSec, texFade);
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

    // Collect visible items within active/transitioning layout span and sort back-to-front.
    std::vector<int> drawOrder;
    const int visRad = std::max(5, vis.visibleRadius);
    const float maxSpan = std::max(4.2f, vis.visibleHalfSpan);
    drawOrder.reserve(static_cast<std::size_t>(visRad * 2 + 2));
    const int center = std::clamp(static_cast<int>(std::lround(params.scroll)), 0, n - 1);
    for (int i = std::max(0, center - visRad); i <= std::min(n - 1, center + visRad); ++i) {
        if (std::abs(static_cast<float>(i) - params.scroll) <= maxSpan) {
            drawOrder.push_back(i);
        }
    }
    std::sort(drawOrder.begin(), drawOrder.end(), [&](int a, int b) {
        return std::abs(static_cast<float>(a) - params.scroll) >
               std::abs(static_cast<float>(b) - params.scroll);
    });

    const bool showSlot = isCartCategory &&
                          (slotStrength > 0.008f) &&
                          (params.slotVis > 0.005f) &&
                          (params.slotCartIndex >= 0 && params.slotCartIndex < n);

    const nxui::Color slotAcc = (params.slotAccent.a > 0.01f)
        ? params.slotAccent
        : CartridgeSlotView::defaultAccent();

    CartridgeSlotView::DrawParams slotDraw{};
    if (showSlot) {
        slotDraw.layout = slotLayout;
        slotDraw.vis = params.slotVis * params.alpha * slotStrength;
        slotDraw.glow = params.slotGlow;
        slotDraw.impactFlash = params.slotImpactFlash;
        slotDraw.labelAlpha = params.labelAlpha * slotStrength;
        slotDraw.timeSec = params.nowSec;
        slotDraw.mounting = params.slotMounting;
        slotDraw.accent = slotAcc;
        slotDraw.glowTex = params.glowTex;
        slotDraw.labelFont = params.slotFont;
    }

    bool slotDrawn = false;

    for (int idx : drawOrder) {
        const float d = static_cast<float>(idx) - params.scroll;
        const bool isCenter = (idx == params.focusIndex && std::abs(d) < 0.65f);
        const bool isSlotCart = isCartCategory &&
                                (idx == params.slotCartIndex) &&
                                (params.insertDepth > 0.0005f || showSlot);
        const bool isMountedCart = isCartCategory && (idx == params.mountedIndex);
        const bool isRunning = (idx == params.runningIndex);

        // Pass 1 of slot: for CoverFlow/BottomRow compute position-aware slot layout matching the
        // mounted cartridge's current carousel position so it remains inserted while browsing!
        const bool willOpenBoxInsert = (params.style == ArtStyle::BoxCase) &&
                                       isSlotCart &&
                                       (params.insertDepth > 0.005f) &&
                                       (slotStrength > 0.10f) &&
                                       !artFx.active;

        LayoutPose pose = layoutManager.evaluatePose(d, layoutCtx, isSlotCart);
        if (params.enterProgress && idx >= 0 &&
            static_cast<std::size_t>(idx) < params.enterProgress->size()) {
            layoutManager.applyEnterAnimation(pose, (*params.enterProgress)[static_cast<std::size_t>(idx)]);
        }
        if (artFx.active) {
            pose.rotYDeg += artFx.flipRotYDeg;
            pose.scale *= artFx.scaleMul;
            pose.alpha *= artFx.alphaMul;
        }
        if (pose.alpha <= 0.01f || pose.scale <= 0.01f) continue;

        const float a = pose.alpha * params.alpha;

        // Cinematic 3-stage BoxFlow INSERTADO choreography (real hinged book-opening physics):
        //   Stage 1 (0.00..0.42): Front cover swings open 0° -> 162.5° around the left spine hinge
        //                         like opening a real book, naturally uncovering the frosted interior
        //                         tray and the cartridge clipped inside while neighbors spread outward.
        //   Stage 2 (0.38..0.74): The cartridge unclips forward out of the right interior tray and
        //                         glides in a smooth 3D arc to center while scaling up above the slot.
        //   Stage 3 (0.70..1.00): The cartridge descends smoothly and deliberately into the luminous
        //                         virtual slot with cushioned seating & scissor clipping at cutY.
        // Anchored to the mounted box's own (pose.x, pose.y, pose.z, pose.scale) so the opened case
        // and its inserted cartridge move cleanly with the carousel when browsing other games!
        if (willOpenBoxInsert) {
            const float openT = std::clamp(params.insertDepth, 0.f, 1.f);
            const float openPhase   = easeInOutCubicLocal(phase01(openT, 0.00f, 0.42f));
            const float unclipPhase = easeOutCubicLocal(phase01(openT, 0.38f, 0.52f));
            const float glidePhase  = easeInOutCubicLocal(phase01(openT, 0.42f, 0.74f));
            const float seatMain    = easeInOutCubicLocal(phase01(openT, 0.70f, 0.96f));
            const float settleT     = phase01(openT, 0.93f, 1.00f);
            const float settleDip   = (openT > 0.93f) ? (-2.8f * std::sin(kPi * settleT)) : 0.f;

            const cards::Game& item = items[static_cast<std::size_t>(idx)];
            float boxTexFade = 0.f;
            const nxui::Texture* boxTex = artCache.find(item.id, ArtStyle::BoxCase, params.nowSec, boxTexFade);
            const nxui::Texture* interiorTex = artCache.getBoxInteriorTexture(r.gpu(), r);

            const float relScale = pose.scale / 1.02f;
            const float depthShade = std::clamp(0.5f * (pose.shadeL + pose.shadeR), 0.42f, 1.0f);
            const float boxScale = pose.scale * (1.0f - 0.06f * openPhase);
            const float boxY = pose.y + 18.f * relScale * openPhase;
            const float boxZ = pose.z - 46.f * relScale * openPhase;

            // Perspective-accurate target slot geometry anchored directly in front of this opened box
            const float centerProximity = 1.f - std::clamp(std::abs(d), 0.f, 1.f);
            const float targetCartX = pose.x;
            const float targetCartZ = pose.z - 18.f * centerProximity;
            const float targetCartScale = relScale * kInsertScale;
            const float cartDepthFactor = kCamZ / std::max(120.f, kCamZ - targetCartZ);
            const float cartWorldToScreen = projScale * cartDepthFactor;
            const float cartScreenW = 2.f * kCartHalfW * targetCartScale * cartWorldToScreen;
            const float cartScreenH = 2.f * kCartHalfH * targetCartScale * cartWorldToScreen;
            const float restCartBotY = screenH * 0.5f - (kBaseY - kCartHalfH * relScale) * cartWorldToScreen;
            const float localCutY = std::min(restCartBotY + 6.f * sy * cartDepthFactor, baseSlotLayout.cutY);
            const float localTargetTopY = localCutY - (1.f - kSubmergedRatio) * cartScreenH;
            const float localTargetMidY = localTargetTopY + 0.5f * cartScreenH;
            const float localInsertedWorldY = (screenH * 0.5f - localTargetMidY) / cartWorldToScreen;
            const float localHoverY = pose.y + 18.f * relScale;
            const float localSlotCenterX = screenW * 0.5f + targetCartX * cartWorldToScreen;
            const float localSlotScale = std::clamp(cartDepthFactor * relScale, 0.45f, 1.0f);

            CartridgeSlotView::DrawParams localSlotDraw = slotDraw;
            if (showSlot) {
                localSlotDraw.layout = CartridgeSlotView::computeLayoutForPose(
                    screenW, screenH, localSlotCenterX, localCutY, cartScreenW, localSlotScale);
                localSlotDraw.vis = params.slotVis * a * slotStrength;
            }

            // Spine hinge starts at the left edge of the closed case (pose.x - kBoxHalfW * boxScale)
            // and glides smoothly to pose.x as the front cover swings open like a book.
            const float hingeX = pose.x - kBoxHalfW * boxScale * (1.f - openPhase);
            const float hingeHalfW = 7.5f * boxScale * openPhase;
            const float leftHingeX = hingeX - hingeHalfW;
            const float rightHingeX = hingeX + hingeHalfW;

            // Right interior tray rotates gently from 0° (behind closed cover) -> -17.5° around rightHingeX
            const float trayAngleDeg = 17.5f * openPhase;
            const float trayRad = trayAngleDeg * kPi / 180.f;
            const float rightRotY = -trayAngleDeg;
            const float rightX = rightHingeX + kBoxHalfW * boxScale * std::cos(trayRad);
            const float rightZ = boxZ - 3.5f * (1.f - openPhase) + kBoxHalfW * boxScale * std::sin(trayRad);

            // Front cover swings like a real book lid from theta = 0° (closed over tray) -> 162.5° (opened left)
            const float coverThetaDeg = 162.5f * openPhase;
            const float coverThetaRad = coverThetaDeg * kPi / 180.f;
            const float coverX = leftHingeX + kBoxHalfW * boxScale * std::cos(coverThetaRad);
            const float coverZ = boxZ + kBoxHalfW * boxScale * std::sin(coverThetaRad);
            const bool coverPastMid = (coverThetaDeg > 90.f);
            const float coverRotY = coverPastMid ? (180.f - coverThetaDeg) : (-coverThetaDeg);

            auto drawExtractedCartridge = [&](bool allowSlotClip) {
                const float cartAlpha = a * easeOutCubicLocal(phase01(openT, 0.02f, 0.10f));
                if (cartAlpha <= 0.01f) return;

                const float rRad = rightRotY * kPi / 180.f;
                const float cosR = std::cos(rRad);
                const float sinR = std::sin(rRad);
                constexpr float kTrayLocalX = 3.5f;
                constexpr float kTrayLocalY = -16.0f;
                constexpr float kTrayLocalZ = 1.8f;
                const float trayWorldX = rightX + (kTrayLocalX * cosR + kTrayLocalZ * sinR) * boxScale;
                const float trayWorldY = boxY + kTrayLocalY * boxScale;
                const float trayWorldZ = rightZ + (-kTrayLocalX * sinR + kTrayLocalZ * cosR) * boxScale;
                const float trayScale = 0.39f * boxScale;

                const float arcSin = std::sin(kPi * glidePhase);

                const float cartX = trayWorldX + (targetCartX - trayWorldX) * glidePhase;
                const float cartY = trayWorldY + (localHoverY - trayWorldY) * glidePhase
                                  + 54.f * relScale * arcSin
                                  + (localInsertedWorldY - localHoverY) * seatMain
                                  + settleDip * relScale;
                const float cartZ = trayWorldZ + (targetCartZ - trayWorldZ) * glidePhase
                                  + 28.f * relScale * unclipPhase * (1.f - glidePhase)
                                  + 72.f * relScale * arcSin;
                const float cartScale = trayScale + (targetCartScale - trayScale) * glidePhase;
                const float cartRotY = rightRotY * (1.f - glidePhase);
                const float cartRotX = -8.0f * arcSin;
                const float cartRotZ = +4.5f * arcSin;

                const bool clipCart = allowSlotClip && showSlot && (seatMain > 0.005f);
                if (clipCart) {
                    const float clipBottomY = localSlotDraw.layout.cutY +
                        (screenH - localSlotDraw.layout.cutY) * (1.f - slotStrength);
                    r.pushClipRect({0.f, 0.f, screenW, clipBottomY});
                }

                Mat4 cartRot = Mat4::rotateY(cartRotY);
                if (std::abs(cartRotX) > 0.01f) cartRot = Mat4::multiply(cartRot, Mat4::rotateX(cartRotX));
                if (std::abs(cartRotZ) > 0.01f) cartRot = Mat4::multiply(cartRot, Mat4::rotateZ(cartRotZ));
                const Mat4 cartModel = Mat4::multiply(
                    Mat4::translate(cartX, cartY, cartZ),
                    Mat4::multiply(cartRot, Mat4::scale(cartScale, cartScale, 1.f)));
                const Mat4 cartMvp = Mat4::multiply(vp, cartModel);

                float cartTexFade = 0.f;
                const nxui::Texture* cartTex = artCache.find(item.id, ArtStyle::Cartridge, params.nowSec, cartTexFade);
                if (!cartTex || cartTexFade < 0.99f) {
                    r.drawQuad3D(nullptr, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                                 nxui::Color(0.13f * depthShade, 0.14f * depthShade, 0.18f * depthShade, cartAlpha));
                }
                if (cartTex) {
                    r.drawQuad3D(cartTex, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                                 nxui::Color(depthShade, depthShade, depthShade, cartAlpha * cartTexFade));
                }
                const float rimGlow = 0.18f + 0.52f * seatMain;
                r.drawQuad3D(nullptr, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                             slotAcc.withAlpha(rimGlow * cartAlpha), 2.2f);

                if (clipCart) {
                    r.popClipRect();
                }
            };

            // 1. Central frosted polycarbonate book spine hinge
            if (openPhase > 0.03f) {
                const Mat4 spineModel = Mat4::multiply(
                    Mat4::translate(hingeX, boxY, boxZ - 1.5f),
                    Mat4::scale(boxScale, boxScale, 1.f));
                const Mat4 spineMvp = Mat4::multiply(vp, spineModel);
                const float ha = openPhase * a;
                const float spineW = std::max(1.5f, 8.0f * openPhase);
                r.drawQuad3D(nullptr, spineMvp.m, spineW, kBoxHalfH * 0.985f, 3.f,
                             nxui::Color(0.82f * depthShade, 0.85f * depthShade, 0.90f * depthShade, 0.86f * ha),
                             nxui::Color(0.70f * depthShade, 0.74f * depthShade, 0.80f * depthShade, 0.86f * ha));
                r.drawQuad3D(nullptr, spineMvp.m, 1.2f, kBoxHalfH * 0.95f, 0.f,
                             nxui::Color(0.30f * depthShade, 0.34f * depthShade, 0.42f * depthShade, 0.50f * ha));
            }

            // 2. Right interior tray (already sitting directly behind the closed front cover!)
            const float rightAlpha = a * easeOutCubicLocal(phase01(openT, 0.015f, 0.08f));
            if (rightAlpha > 0.01f) {
                const float trayScaleFit = boxScale * (0.992f + 0.008f * openPhase);
                const Mat4 rightRot = Mat4::rotateY(rightRotY);
                const Mat4 rightModel = Mat4::multiply(
                    Mat4::translate(rightX, boxY, rightZ),
                    Mat4::multiply(rightRot, Mat4::scale(trayScaleFit, trayScaleFit, 1.f)));
                const Mat4 rightMvp = Mat4::multiply(vp, rightModel);

                // Subtle 3D frosted polycarbonate outer right edge thickness
                if (openPhase > 0.12f) {
                    const float halfLeafD = kBoxDepth * 0.24f;
                    const Mat4 rEdgeWorld = Mat4::multiply(
                        Mat4::translate(rightX, boxY, rightZ),
                        Mat4::multiply(rightRot, Mat4::scale(trayScaleFit, trayScaleFit, trayScaleFit)));
                    const Mat4 rEdgeLocal = Mat4::multiply(
                        Mat4::translate(+kBoxHalfW, 0.f, -halfLeafD),
                        Mat4::rotateY(+90.f));
                    const Mat4 rEdgeMvp = Mat4::multiply(vp, Mat4::multiply(rEdgeWorld, rEdgeLocal));
                    r.drawQuad3D(nullptr, rEdgeMvp.m, halfLeafD, kBoxHalfH, 3.f,
                                 nxui::Color(0.90f * depthShade, 0.93f * depthShade, 0.97f * depthShade, 0.82f * rightAlpha),
                                 nxui::Color(0.72f * depthShade, 0.76f * depthShade, 0.82f * depthShade, 0.72f * rightAlpha));
                }

                if (interiorTex) {
                    r.drawQuad3D(interiorTex, rightMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                                 nxui::Color(0.98f * depthShade, 0.99f * depthShade, 1.0f * depthShade, rightAlpha),
                                 nxui::Color(0.84f * depthShade, 0.87f * depthShade, 0.92f * depthShade, rightAlpha));
                } else {
                    r.drawQuad3D(nullptr, rightMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                                 nxui::Color(0.55f * depthShade, 0.58f * depthShade, 0.64f * depthShade, 0.75f * rightAlpha));
                }
                r.drawQuad3D(nullptr, rightMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                             nxui::Color(0.95f * depthShade, 0.97f * depthShade, 1.0f * depthShade, 0.45f * rightAlpha), 1.6f);
            }

            // 3. While the book cover is swinging open (openT < 0.36), draw the cartridge inside the
            //    right tray BEFORE the cover so the swinging lid physically uncovers the cartridge!
            const bool cartInFront = (openT >= 0.36f);
            if (!cartInFront) {
                drawExtractedCartridge(false);
            }

            // 4. Swinging front cover book lid (rotates 0° -> 162.5° around the spine hinge)
            {
                const Mat4 coverRot = Mat4::rotateY(coverRotY);
                const Mat4 coverModel = Mat4::multiply(
                    Mat4::translate(coverX, boxY, coverZ),
                    Mat4::multiply(coverRot, Mat4::scale(boxScale, boxScale, 1.f)));
                const Mat4 coverMvp = Mat4::multiply(vp, coverModel);

                // Subtle 3D frosted polycarbonate thickness on the swinging outer edge
                if (openPhase > 0.04f) {
                    const float halfLeafD = kBoxDepth * 0.24f;
                    const Mat4 cEdgeWorld = Mat4::multiply(
                        Mat4::translate(coverX, boxY, coverZ),
                        Mat4::multiply(coverRot, Mat4::scale(boxScale, boxScale, boxScale)));
                    const float edgeSideX = coverPastMid ? -kBoxHalfW : +kBoxHalfW;
                    const float edgeSideRot = coverPastMid ? -90.f : +90.f;
                    const Mat4 cEdgeLocal = Mat4::multiply(
                        Mat4::translate(edgeSideX, 0.f, -halfLeafD),
                        Mat4::rotateY(edgeSideRot));
                    const Mat4 cEdgeMvp = Mat4::multiply(vp, Mat4::multiply(cEdgeWorld, cEdgeLocal));
                    r.drawQuad3D(nullptr, cEdgeMvp.m, halfLeafD, kBoxHalfH, 3.f,
                                 nxui::Color(0.76f * depthShade, 0.80f * depthShade, 0.86f * depthShade, 0.84f * a),
                                 nxui::Color(0.92f * depthShade, 0.95f * depthShade, 0.98f * depthShade, 0.92f * a));
                }

                // Natural directional shading as the book lid turns through 3D space
                const float turnLight = (0.80f + 0.20f * std::abs(std::cos(coverThetaRad))) * depthShade;
                const float shL = coverPastMid ? (turnLight * 0.90f) : turnLight;
                const float shR = coverPastMid ? turnLight : (turnLight * 0.90f);

                if (!boxTex || boxTexFade < 0.99f) {
                    r.drawQuad3D(nullptr, coverMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                                 nxui::Color(0.72f * shL, 0.75f * shL, 0.80f * shL, a),
                                 nxui::Color(0.72f * shR, 0.75f * shR, 0.80f * shR, a));
                }
                if (boxTex) {
                    r.drawQuad3D(boxTex, coverMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                                 nxui::Color(shL, shL, shL, a * boxTexFade),
                                 nxui::Color(shR, shR, shR, a * boxTexFade));
                }
                r.drawQuad3D(nullptr, coverMvp.m, kBoxHalfW, kBoxHalfH, 13.f,
                             nxui::Color(0.95f * depthShade, 0.97f * depthShade, 1.0f * depthShade, 0.42f * a), 1.6f);
            }

            // 5. Pass 1 of slot: dark recessed slot mouth & ambient glow sits IN FRONT of open case bottom
            if (showSlot && !slotDrawn) {
                slotView.drawBack(r, localSlotDraw);
            }

            // 6. Once open, draw the cartridge IN FRONT of both leaves as it unclips, arcs & seats into slot
            if (cartInFront) {
                drawExtractedCartridge(true);
            }

            // 7. Pass 2 of slot: glowing front lip, neon U-rim & "● INSERTADO" OVER the clipped cartridge
            if (showSlot && !slotDrawn) {
                slotView.drawFront(r, localSlotDraw);
                slotDrawn = true;
            }
            continue;
        }

        const Mat4 rotM = buildRotation(pose);
        const Mat4 modelBase = Mat4::multiply(
            Mat4::translate(pose.x, pose.y, pose.z),
            Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, 1.f)));
        const Mat4 mvp = Mat4::multiply(vp, modelBase);

        // Compute dynamic position- & perspective-aware slot geometry anchored directly to this
        // mounted cartridge so the glowing slot travels seamlessly with it in CoverFlow & BottomRow.
        CartridgeSlotView::DrawParams localSlotDraw = slotDraw;
        if (showSlot && idx == params.slotCartIndex && !slotDrawn) {
            nxui::Vec2 pCenter{screenW * 0.5f, screenH * 0.5f};
            nxui::Vec2 pLeft{};
            nxui::Vec2 pRight{};
            const bool gotCenter = projectLocalPoint(mvp, 0.f, 0.f, screenW, screenH, pCenter);
            const bool gotSpan = projectLocalPoint(mvp, -halfW, 0.f, screenW, screenH, pLeft) &&
                                 projectLocalPoint(mvp, +halfW, 0.f, screenW, screenH, pRight);
            const float depthFactor = kCamZ / std::max(120.f, kCamZ - pose.z);
            const float worldToScreen = projScale * depthFactor;
            const float spanW = gotSpan ? std::abs(pRight.x - pLeft.x)
                                        : (2.f * halfW * pose.scale * worldToScreen);

            // Smoothly blend perspective floor cutY (CoverFlow) with horizontal row cutY (BottomRow)
            const float flatMix = std::clamp((vis.slotCutY - 600.f) / 74.f, 0.f, 1.f);
            const float uninsertedScale = pose.scale / std::max(0.15f,
                1.f - (1.f - kInsertScale) * std::clamp(params.insertDepth, 0.f, 1.f));
            const float restBotY = screenH * 0.5f - (kBaseY - kCartHalfH * uninsertedScale) * worldToScreen;
            const float perspCutY = std::min(restBotY + 6.f * sy * depthFactor, screenH * 0.836f);
            const float flatCutY = vis.slotCutY * sy;
            const float dynCutY = perspCutY + (flatCutY - perspCutY) * flatMix;

            const float perspSlotScale = std::clamp(depthFactor * uninsertedScale, 0.45f, 1.0f);
            const float flatSlotScale = vis.slotScale * std::clamp(uninsertedScale / 0.605f, 0.58f, 1.05f);
            const float dynSlotScale = perspSlotScale + (flatSlotScale - perspSlotScale) * flatMix;

            localSlotDraw.layout = CartridgeSlotView::computeLayoutForPose(
                screenW, screenH, gotCenter ? pCenter.x : (screenW * 0.5f), dynCutY, spanW, dynSlotScale);
            localSlotDraw.vis = params.slotVis * a * slotStrength;
            slotView.drawBack(r, localSlotDraw);
        }

        // Hardware scissor clip applied smoothly ONLY to the mounted cartridge at its exact slot cutY.
        const bool clipForSlot = showSlot && (slotStrength > 0.05f) &&
                                 (idx == params.slotCartIndex) && (params.insertDepth > 0.005f);
        if (clipForSlot) {
            const float clipBottomY = localSlotDraw.layout.cutY +
                (screenH - localSlotDraw.layout.cutY) * (1.f - slotStrength);
            r.pushClipRect({0.f, 0.f, screenW, clipBottomY});
        }

        const cards::Game& item = items[static_cast<std::size_t>(idx)];
        float texFade = 0.f;
        const nxui::Texture* tex = artCache.find(item.id, params.style, params.nowSec, texFade);

        // Optional glossy floor reflection beneath cards (used in BottomRowLayout and extensible to others)
        if (pose.reflectionAlpha > 0.01f && !clipForSlot && tex && texFade > 0.05f) {
            nxui::Vec2 cardBot{};
            if (projectLocalPoint(mvp, 0.f, -halfH, screenW, screenH, cardBot) && cardBot.y < screenH - 2.f) {
                const float reflH = std::min(56.f * sy, screenH - cardBot.y);
                if (reflH > 4.f) {
                    const float reflWorldY = pose.y - 2.f * halfH * pose.scale - 5.f;
                    const Mat4 reflModel = Mat4::multiply(
                        Mat4::translate(pose.x, reflWorldY, pose.z),
                        Mat4::multiply(rotM, Mat4::scale(pose.scale, -pose.scale, 1.f)));
                    const Mat4 reflMvp = Mat4::multiply(vp, reflModel);
                    const float ra = pose.reflectionAlpha * a * texFade;
                    const nxui::Color rcL(pose.shadeL * 0.72f, pose.shadeL * 0.76f, pose.shadeL * 0.84f, ra);
                    const nxui::Color rcR(pose.shadeR * 0.72f, pose.shadeR * 0.76f, pose.shadeR * 0.84f, ra);

                    r.pushClipRect({0.f, cardBot.y + 1.f * sy, screenW, reflH});
                    r.drawQuad3D(tex, reflMvp.m, halfW, halfH, cornerRad, rcL, rcR);
                    r.drawGradientRect({0.f, cardBot.y + 1.f * sy, screenW, reflH},
                                       nxui::Color(0.008f, 0.012f, 0.022f, 0.28f),
                                       nxui::Color(0.006f, 0.010f, 0.018f, 0.96f));
                    r.popClipRect();
                }
            }
        }

        // 3D thickness edge: true perpendicular Switch red spine / frosted plastic side wall for
        // BoxCase, or recessed matte backplate for cartridges/icons when rotated.
        if (params.style == ArtStyle::BoxCase) {
            drawBoxSideWall(r, vp, pose, rotM, boxSpineTex, a);
        } else if (pose.thicknessEdge > 0.02f && std::abs(pose.rotYDeg) > 3.f) {
            const float edgeShiftX = (d < 0.f) ? -10.f : 10.f;
            const Mat4 backModel = Mat4::multiply(
                Mat4::translate(pose.x + edgeShiftX, pose.y, pose.z - 14.f),
                Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, 1.f)));
            const Mat4 backMvp = Mat4::multiply(vp, backModel);
            const nxui::Color edgeCol(0.14f * pose.shadeL, 0.15f * pose.shadeL, 0.18f * pose.shadeL,
                                      0.96f * a * pose.thicknessEdge);
            r.drawQuad3D(nullptr, backMvp.m, halfW, halfH, cornerRad, edgeCol);
        }

        // Luminous outer focus halo for layouts with active selection frame (e.g. BottomRowLayout)
        const nxui::Color focusHaloCol = isRunning
            ? nxui::Color(0.16f, 0.94f, 0.56f, 1.f)
            : (isMountedCart ? slotAcc : nxui::Color(0.12f, 0.74f, 1.0f, 1.f));
        if (pose.focusHighlight > 0.02f) {
            const float fh = std::clamp(pose.focusHighlight, 0.f, 1.f);
            const float pulse = 0.88f + 0.12f * std::sin(params.nowSec * 3.2f);
            r.drawQuad3D(nullptr, mvp.m, halfW + 14.f, halfH + 14.f, cornerRad + 11.f,
                         focusHaloCol.withAlpha(0.24f * fh * pulse * a));
            r.drawQuad3D(nullptr, mvp.m, halfW + 6.5f, halfH + 6.5f, cornerRad + 5.5f,
                         focusHaloCol.withAlpha(0.42f * fh * pulse * a));
        }

        // Luminous emerald outer glow behind a currently running application icon
        if (isRunning) {
            const float pulse = 0.80f + 0.20f * std::sin(params.nowSec * 3.6f);
            const nxui::Color outerGlow(0.10f, 0.88f, 0.48f, (isCenter ? 0.28f : 0.16f) * pulse * a);
            const nxui::Color innerGlow(0.20f, 0.96f, 0.56f, (isCenter ? 0.40f : 0.22f) * pulse * a);
            r.drawQuad3D(nullptr, mvp.m, halfW + 10.f, halfH + 10.f, cornerRad + 8.f, outerGlow);
            r.drawQuad3D(nullptr, mvp.m, halfW + 4.5f, halfH + 4.5f, cornerRad + 4.f, innerGlow);
        }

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

        // Perspective-locked OpenPak + Pando active players pill in the top-right corner of the cartridge header
        if (params.nextendoPlayers && !params.nextendoPlayers->empty()) {
            const std::uint64_t nxTid = cards::nextendoTitleId(item);
            cards::OnlineTitleCounts oc{};
            if (nxTid != 0 && cards::findOnlineCounts(*params.nextendoPlayers, nxTid, oc)
                && oc.total() > 0) {
                const int onlineCount = oc.total();
                int bw = 0, bh = 0;
                if (const nxui::Texture* badgeTex = artCache.getNextendoBadge(r.gpu(), r, onlineCount, bw, bh);
                    badgeTex && bw > 0 && bh > 0) {
                    float localX = 0.f, localY = 0.f, bHalfW = 0.f, bHalfH = 0.f;
                    if (params.style == ArtStyle::Cartridge) {
                        constexpr float kTexToLocalX = (2.f * kCartHalfW) / static_cast<float>(CartridgeArtCache::kCartW);
                        constexpr float kTexToLocalY = (2.f * kCartHalfH) / static_cast<float>(CartridgeArtCache::kCartH);
                        constexpr float kPillH_px = 31.f;
                        const float pillW_px = std::min(118.f, kPillH_px * (static_cast<float>(bw) / static_cast<float>(bh)));
                        const float right_px = 295.f;
                        const float top_px = 31.f;
                        const float cx_px = right_px - pillW_px * 0.5f;
                        const float cy_px = top_px + kPillH_px * 0.5f;
                        localX = (cx_px - 160.f) * kTexToLocalX;
                        localY = (224.f - cy_px) * kTexToLocalY;
                        bHalfW = pillW_px * 0.5f * kTexToLocalX;
                        bHalfH = kPillH_px * 0.5f * kTexToLocalY;
                    } else if (params.style == ArtStyle::BoxCase) {
                        bHalfH = 13.5f;
                        bHalfW = std::min(54.f, bHalfH * (static_cast<float>(bw) / static_cast<float>(bh)));
                        localX = halfW - 12.f - bHalfW;
                        localY = halfH - 14.f - bHalfH;
                    } else {
                        bHalfH = 14.0f;
                        bHalfW = std::min(56.f, bHalfH * (static_cast<float>(bw) / static_cast<float>(bh)));
                        localX = halfW - 10.f - bHalfW;
                        localY = halfH - 10.f - bHalfH;
                    }
                    const Mat4 badgeModel = Mat4::multiply(modelBase, Mat4::translate(localX, localY, 0.5f));
                    const Mat4 badgeMvp = Mat4::multiply(vp, badgeModel);
                    const float ba = a * (tex ? texFade : 1.f);
                    const nxui::Color bcL(pose.shadeL, pose.shadeL, pose.shadeL, ba);
                    const nxui::Color bcR(pose.shadeR, pose.shadeR, pose.shadeR, ba);
                    r.drawQuad3D(badgeTex, badgeMvp.m, bHalfW, bHalfH, 0.f, bcL, bcR);
                }
            }
        }

        // Crisp rim outline (blends CoverFlow subtle silver/cyan/emerald rim with BottomRow luminous selection frame)
        if (isRunning || params.style == ArtStyle::SquareIcon || isMountedCart || isCenter || pose.focusHighlight > 0.02f) {
            nxui::Color borderCol(0.46f, 0.50f, 0.58f, (isCenter ? 0.42f : 0.22f) * a);
            float thick = isCenter ? 2.2f : 1.4f;
            if (isRunning) {
                borderCol = nxui::Color(0.24f, 0.98f, 0.58f, (isCenter ? 0.98f : 0.78f) * a);
                thick = isCenter ? 3.8f : 2.6f;
            } else if (pose.focusHighlight > 0.02f) {
                const float fh = std::clamp(pose.focusHighlight, 0.f, 1.f);
                const nxui::Color hiCol(
                    focusHaloCol.r + (1.f - focusHaloCol.r) * 0.32f,
                    focusHaloCol.g + (1.f - focusHaloCol.g) * 0.32f,
                    focusHaloCol.b + (1.f - focusHaloCol.b) * 0.32f,
                    0.98f * a);
                const nxui::Color baseCol = isMountedCart
                    ? slotAcc.withAlpha((isCenter ? 0.68f : 0.56f) * a)
                    : borderCol;
                borderCol = nxui::Color(
                    baseCol.r + (hiCol.r - baseCol.r) * fh,
                    baseCol.g + (hiCol.g - baseCol.g) * fh,
                    baseCol.b + (hiCol.b - baseCol.b) * fh,
                    baseCol.a + (hiCol.a - baseCol.a) * fh);
                thick = (isCenter ? 2.4f : 1.8f) + 3.4f * fh;
            } else if (isMountedCart) {
                borderCol = slotAcc.withAlpha((isCenter ? 0.68f : 0.56f) * a);
                thick = isCenter ? 2.4f : 2.2f;
            }
            r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad, borderCol, thick);
        }

        if (clipForSlot) {
            r.popClipRect();
        }

        // Crisp downward selection pointer chevron beneath focused card (BottomRowLayout)
        if (pose.pointerStrength > 0.02f && !clipForSlot) {
            nxui::Vec2 botCenter{};
            if (projectLocalPoint(mvp, 0.f, -halfH, screenW, screenH, botCenter)) {
                drawBottomSelectionPointer(r, botCenter, sy, focusHaloCol, pose.pointerStrength * a);
            }
        }

        // Persistent LED indicator on the mounted cartridge (visible whenever slot "● INSERTADO" isn't shown)
        if (isMountedCart) {
            const float slotLabelShown = params.labelAlpha * slotStrength;
            const float sideDotVis = std::clamp(1.f - slotLabelShown * 1.4f, 0.f, 1.f) * a;
            if (sideDotVis > 0.02f) {
                nxui::Vec2 dotPos{};
                if (projectLocalPoint(mvp, -halfW + 22.f, halfH - 22.f, screenW, screenH, dotPos)) {
                    const float depthScale = std::clamp(
                        pose.scale * (kCamZ / std::max(240.f, kCamZ - pose.z)), 0.45f, 1.15f);
                    const float dotR = 4.6f * depthScale * sy;
                    r.drawCircle(dotPos, dotR * 2.15f, nxui::Color(0.03f, 0.05f, 0.08f, 0.82f * sideDotVis), 16);
                    r.drawCircle(dotPos, dotR * 1.75f, slotAcc.withAlpha(0.30f * sideDotVis), 16);
                    r.drawCircle(dotPos, dotR, nxui::Color(
                        slotAcc.r + (1.f - slotAcc.r) * 0.25f,
                        slotAcc.g + (1.f - slotAcc.g) * 0.25f,
                        slotAcc.b + (1.f - slotAcc.b) * 0.25f,
                        0.98f * sideDotVis), 16);
                    r.drawCircle({dotPos.x - dotR * 0.25f, dotPos.y - dotR * 0.25f}, dotR * 0.34f,
                                 nxui::Color(0.95f, 0.98f, 1.f, 0.85f * sideDotVis), 10);
                }
            }
        }

        // Pass 2 of slot: render upward glow, front lip, neon U-rim & "● INSERTADO" OVER the cut line
        if (showSlot && idx == params.slotCartIndex && !slotDrawn) {
            slotView.drawFront(r, localSlotDraw);
            slotDrawn = true;
        }
    }

    // Draw pooled luminous insertion burst particles above the slot rim / cartridge
    if (isCartCategory && params.particles && params.particles->hasActive()) {
        params.particles->draw(r, params.glowTex, params.alpha);
    }

    // Minimalist navigation arrows on left & right screen edges (smoothly moving Y & style between layouts)
    if (n > 1) {
        const float leftAlpha  = (params.focusIndex > 0)     ? (0.82f * params.alpha) : (0.22f * params.alpha);
        const float rightAlpha = (params.focusIndex < n - 1) ? (0.82f * params.alpha) : (0.22f * params.alpha);
        const float arrowX = vis.arrowMarginX * sx;
        const float arrowY = vis.arrowY * sy;
        drawNavArrow(r, arrowX, arrowY, false, vis.chevronArrowMix, leftAlpha);
        drawNavArrow(r, screenW - arrowX, arrowY, true, vis.chevronArrowMix, rightAlpha);
    }
}

int FlowCarousel::hitTest(float x, float y, int itemCount, float scroll, ArtStyle style,
                          const LayoutManager& layoutManager) const {
    LayoutContext ctx{};
    ctx.style = style;
    ctx.scroll = scroll;
    ctx.itemCount = itemCount;
    return layoutManager.hitTest(x, y, ctx);
}

int FlowCarousel::hitTestArrow(float x, float y, ArtStyle style,
                               const LayoutManager& layoutManager) const {
    return layoutManager.hitTestArrow(x, y, style);
}

} // namespace xciflow
