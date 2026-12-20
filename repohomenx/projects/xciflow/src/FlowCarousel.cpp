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

    LayoutContext layoutCtx{};
    layoutCtx.style = params.style;
    layoutCtx.scroll = params.scroll;
    layoutCtx.itemCount = n;
    layoutCtx.focusIndex = params.focusIndex;
    layoutCtx.insertDepth = params.insertDepth;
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
        : ((params.style == ArtStyle::BoxCase) ? 14.f : 24.f);
    const bool isCartCategory = (params.style == ArtStyle::Cartridge || params.style == ArtStyle::BoxCase);
    const LayoutManager::ArtSwapEffect artFx = layoutManager.evaluateArtSwapEffect(isCartCategory);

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

            if (pose.thicknessEdge > 0.02f && std::abs(pose.rotYDeg) > 3.f) {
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

        // Pass 1 of slot: render back recessed bay & ambient floor glow behind the slot cartridge
        if (showSlot && idx == params.slotCartIndex && !slotDrawn) {
            slotView.drawBack(r, slotDraw);
        }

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

        // Special BoxFlow INSERTADO animation:
        //   1. Center Switch case opens smoothly into left cover leaf + right translucent interior tray
        //   2. Game cartridge extracts from the interior holder and descends into the luminous virtual slot
        const bool openBoxInsert = (params.style == ArtStyle::BoxCase) &&
                                   isSlotCart &&
                                   (params.insertDepth > 0.005f) &&
                                   (slotStrength > 0.10f) &&
                                   !artFx.active;
        if (openBoxInsert) {
            auto smoothRangeLocal = [](float e0, float e1, float x) {
                const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
                return t * t * (3.f - 2.f * t);
            };
            const float openT = std::clamp(params.insertDepth, 0.f, 1.f);
            const float openPhase = smoothRangeLocal(0.0f, 0.46f, openT);
            const float extractPhase = smoothRangeLocal(0.24f, 1.0f, openT);
            const float midPhase = smoothRangeLocal(0.0f, 0.46f, extractPhase);
            const float seatPhase = smoothRangeLocal(0.42f, 1.0f, extractPhase);

            const cards::Game& item = items[static_cast<std::size_t>(idx)];
            float boxTexFade = 0.f;
            const nxui::Texture* boxTex = artCache.find(item.id, ArtStyle::BoxCase, params.nowSec, boxTexFade);
            const nxui::Texture* interiorTex = artCache.getBoxInteriorTexture(r.gpu(), r);

            const float boxScale = pose.scale * (1.0f - 0.18f * openPhase);
            const float boxY = pose.y + 48.f * openPhase;
            const float boxZ = pose.z - 68.f * openPhase;
            const float leafOffsetX = kBoxHalfW * boxScale * 0.96f * openPhase;

            // Central translucent spine hinge connecting the two opened case halves
            if (openPhase > 0.06f) {
                const Mat4 spineModel = Mat4::multiply(
                    Mat4::translate(pose.x, boxY, boxZ - 6.f),
                    Mat4::scale(boxScale, boxScale, 1.f));
                const Mat4 spineMvp = Mat4::multiply(vp, spineModel);
                r.drawQuad3D(nullptr, spineMvp.m, 11.f, kBoxHalfH * 0.97f, 4.f,
                             nxui::Color(0.14f, 0.17f, 0.23f, 0.88f * openPhase * a));
            }

            // Right leaf: translucent interior tray with molded cartridge holder (empty once extracted)
            const float rightX = pose.x + leafOffsetX;
            const float rightRotY = -22.f * openPhase;
            if (openPhase > 0.04f) {
                const Mat4 rightModel = Mat4::multiply(
                    Mat4::translate(rightX, boxY, boxZ),
                    Mat4::multiply(Mat4::rotateY(rightRotY), Mat4::scale(boxScale, boxScale, 1.f)));
                const Mat4 rightMvp = Mat4::multiply(vp, rightModel);
                const float ra = a * std::clamp(openPhase * 1.45f, 0.f, 1.f);
                if (interiorTex) {
                    r.drawQuad3D(interiorTex, rightMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                                 nxui::Color(0.95f, 0.97f, 1.0f, ra),
                                 nxui::Color(0.76f, 0.80f, 0.86f, ra));
                } else {
                    r.drawQuad3D(nullptr, rightMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                                 nxui::Color(0.11f, 0.14f, 0.19f, 0.92f * ra));
                }
                r.drawQuad3D(nullptr, rightMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                             slotAcc.withAlpha(0.36f * ra), 1.8f);
            }

            // Left leaf: front retail box cover angled gracefully to the left
            {
                const float leftX = pose.x - leafOffsetX;
                const float leftRotY = +22.f * openPhase;
                const Mat4 leftModel = Mat4::multiply(
                    Mat4::translate(leftX, boxY, boxZ),
                    Mat4::multiply(Mat4::rotateY(leftRotY), Mat4::scale(boxScale, boxScale, 1.f)));
                const Mat4 leftMvp = Mat4::multiply(vp, leftModel);
                if (!boxTex || boxTexFade < 0.99f) {
                    r.drawQuad3D(nullptr, leftMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                                 nxui::Color(0.13f, 0.15f, 0.19f, a));
                }
                if (boxTex) {
                    r.drawQuad3D(boxTex, leftMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                                 nxui::Color(0.84f, 0.86f, 0.90f, a * boxTexFade),
                                 nxui::Color(1.0f, 1.0f, 1.0f, a * boxTexFade));
                }
                r.drawQuad3D(nullptr, leftMvp.m, kBoxHalfW, kBoxHalfH, 14.f,
                             slotAcc.withAlpha(0.44f * a), 2.0f);
            }

            // Extracted cartridge emerging from the right interior tray and descending into the virtual slot
            const float cartAlpha = a * smoothRangeLocal(0.06f, 0.28f, openT);
            if (cartAlpha > 0.01f) {
                const float startX = rightX + 4.f * boxScale;
                const float startY = boxY - 14.f * boxScale;
                const float startZ = boxZ + 8.f;
                const float startScale = 0.36f * boxScale;

                const float cartX = startX + (0.f - startX) * midPhase;
                const float cartY = startY + ((kBaseY + 12.f) - startY) * midPhase
                                  + (descentDeltaY - 12.f) * seatPhase;
                const float cartZ = startZ + (0.f - startZ) * midPhase;
                const float cartScale = startScale + (kInsertScale - startScale) * midPhase;
                const float cartRotY = rightRotY * (1.f - midPhase);

                const bool clipCart = showSlot && (seatPhase > 0.01f);
                if (clipCart) {
                    const float clipBottomY = slotLayout.cutY + (screenH - slotLayout.cutY) * (1.f - slotStrength);
                    r.pushClipRect({0.f, 0.f, screenW, clipBottomY});
                }

                const Mat4 cartModel = Mat4::multiply(
                    Mat4::translate(cartX, cartY, cartZ),
                    Mat4::multiply(Mat4::rotateY(cartRotY), Mat4::scale(cartScale, cartScale, 1.f)));
                const Mat4 cartMvp = Mat4::multiply(vp, cartModel);

                float cartTexFade = 0.f;
                const nxui::Texture* cartTex = artCache.find(item.id, ArtStyle::Cartridge, params.nowSec, cartTexFade);
                if (!cartTex || cartTexFade < 0.99f) {
                    r.drawQuad3D(nullptr, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                                 nxui::Color(0.13f, 0.14f, 0.18f, cartAlpha));
                }
                if (cartTex) {
                    r.drawQuad3D(cartTex, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                                 nxui::Color(1.f, 1.f, 1.f, cartAlpha * cartTexFade));
                }
                r.drawQuad3D(nullptr, cartMvp.m, kCartHalfW, kCartHalfH, 20.f,
                             slotAcc.withAlpha(0.68f * cartAlpha), 2.4f);

                if (clipCart) {
                    r.popClipRect();
                }
            }

            // Pass 2 of slot: render glowing front rim & "● INSERTADO" OVER the clipped cartridge
            if (showSlot && !slotDrawn) {
                slotView.drawFront(r, slotDraw);
                slotDrawn = true;
            }
            continue;
        }

        // Hardware scissor clip applied smoothly ONLY while CoverFlow slot is active.
        // During layout transition away from CoverFlow, the clip line glides smoothly off-screen.
        const bool clipForSlot = showSlot && (slotStrength > 0.05f) &&
                                 (idx == params.slotCartIndex) && (params.insertDepth > 0.005f);
        if (clipForSlot) {
            const float clipBottomY = slotLayout.cutY + (screenH - slotLayout.cutY) * (1.f - slotStrength);
            r.pushClipRect({0.f, 0.f, screenW, clipBottomY});
        }

        const Mat4 rotM = buildRotation(pose);
        const Mat4 modelBase = Mat4::multiply(
            Mat4::translate(pose.x, pose.y, pose.z),
            Mat4::multiply(rotM, Mat4::scale(pose.scale, pose.scale, 1.f)));
        const Mat4 mvp = Mat4::multiply(vp, modelBase);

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

        // Subtle 3D thickness edge (recessed dark backplate slightly shifted along -Z when rotated)
        if (pose.thicknessEdge > 0.02f && std::abs(pose.rotYDeg) > 3.f) {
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

        // Perspective-locked Nextendo active players pill in the top-right corner of the cartridge header
        if (params.nextendoPlayers && !params.nextendoPlayers->empty()) {
            const std::uint64_t nxTid = cards::nextendoTitleId(item);
            int onlineCount = 0;
            if (nxTid != 0 && cards::findNextendoPlayers(*params.nextendoPlayers, nxTid, onlineCount)
                && onlineCount > 0) {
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
            slotView.drawFront(r, slotDraw);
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
