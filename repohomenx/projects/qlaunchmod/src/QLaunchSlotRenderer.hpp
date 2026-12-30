#pragma once

#include "CartridgeArt.hpp"
#include "QLaunchArcLayout.hpp"
#include "QLaunchMountAnim.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace qlaunchmod {
namespace slot_render {

// Canonical top-right virtual gamecard slot coordinates (logical 1280x720),
// positioned in the upper-right corner aligned with the top bar (avatar & centered
// clock/Wi-Fi/battery) and cleanly above the Switch HOME game row (kTileY = 192).
inline constexpr float kSlotX             = mount_anim::kSlotX;
inline constexpr float kSlotY             = mount_anim::kSlotY;
inline constexpr float kSlotOuterW        = 180.f;
inline constexpr float kSlotOuterH        = 22.f;
inline constexpr float kSlotInnerW        = 152.f;
inline constexpr float kSlotInnerH        = 10.f;

// Cartridge resting pose inside the slot:
// - Strictly vertical, rotated 180° (cartridge bottom pointing UP inside the slot)
// - Scale 0.78 -> 137.3 x 191.9 px (halfH = 95.95 px)
// - Center at y = kSlotY (60.f) -> EXACTLY 50% inserted inside the slot,
//   50% protruding cleanly below (y = 60..156, leaving 36px clear above the game row at y = 192).
inline constexpr float kSlotCartScale     = mount_anim::kSlotCartScale;
inline constexpr float kSlotHalfInsertedY = mount_anim::kSlotHalfInsertedY;
inline constexpr float kSlotEmergedY      = mount_anim::kSlotEmergedY;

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

    static Mat4 orthoCentered(float w, float h) {
        Mat4 r = identity();
        r.m[0]  = 2.f / std::max(1.f, w);
        r.m[5]  = 2.f / std::max(1.f, h);
        r.m[10] = -0.01f;
        return r;
    }

    static Mat4 translate(float x, float y, float z = 0.f) {
        Mat4 r = identity();
        r.m[12] = x;
        r.m[13] = y;
        r.m[14] = z;
        return r;
    }

    static Mat4 rotateZ(float deg) {
        const float rad = deg * arc::kPi / 180.f;
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        Mat4 r = identity();
        r.m[0] =  c;
        r.m[4] = -s;
        r.m[1] =  s;
        r.m[5] =  c;
        return r;
    }

    static Mat4 scale(float sx, float sy) {
        Mat4 r = identity();
        r.m[0] = sx;
        r.m[5] = sy;
        return r;
    }
};

inline Mat4 buildQuadMvp(float cx, float cy, float rotZDeg, float sc,
                         float screenW = 1280.f, float screenH = 720.f) {
    const float tx = cx - screenW * 0.5f;
    const float ty = screenH * 0.5f - cy;
    const Mat4 proj = Mat4::orthoCentered(screenW, screenH);
    const Mat4 model = Mat4::multiply(
        Mat4::translate(tx, ty, 0.f),
        Mat4::multiply(Mat4::rotateZ(rotZDeg), Mat4::scale(sc, sc)));
    return Mat4::multiply(proj, model);
}

// 1. Recessed slot back housing & deep cavity groove (drawn BEFORE the clipped cartridge)
inline void drawSlotBack(nxui::Renderer& r, float slotX, float slotY, float vis, bool darkMode) {
    const float v = arc::clamp01(vis);
    if (v <= 0.005f) return;

    const float outerX = slotX - kSlotOuterW * 0.5f;
    const float outerY = slotY - kSlotOuterH * 0.5f;

    // Subtle soft ambient rim glow matching the clean recessed Switch slot in the reference image
    const nxui::Color haloCol = darkMode
        ? nxui::Color(0.75f, 0.88f, 0.96f, 0.10f * v)
        : nxui::Color(1.00f, 0.97f, 0.92f, 0.42f * v);
    r.drawRoundedRect({outerX - 8.f, outerY - 5.f, kSlotOuterW + 16.f, kSlotOuterH + 10.f},
                      haloCol, 15.f);

    // Outer recessed bezel bevel (light metallic/cream in light mode, dark graphite in dark mode)
    const nxui::Color bezelCol = darkMode
        ? nxui::Color(0.24f, 0.25f, 0.28f, 0.96f * v)
        : nxui::Color(0.83f, 0.82f, 0.80f, 0.96f * v);
    const nxui::Color bezelHi = darkMode
        ? nxui::Color(0.36f, 0.38f, 0.42f, 0.65f * v)
        : nxui::Color(0.99f, 0.99f, 0.98f, 0.88f * v);
    r.drawRoundedRect({outerX, outerY, kSlotOuterW, kSlotOuterH}, bezelCol, kSlotOuterH * 0.5f);
    r.drawRoundedRectOutline({outerX, outerY, kSlotOuterW, kSlotOuterH}, bezelHi, kSlotOuterH * 0.5f, 1.4f);

    // Inner dark recessed cavity groove where the cartridge physically seats
    const float innerX = slotX - kSlotInnerW * 0.5f;
    const float innerY = slotY - kSlotInnerH * 0.5f;
    r.drawRoundedRect({innerX, innerY, kSlotInnerW, kSlotInnerH},
                      nxui::Color(0.06f, 0.065f, 0.075f, 0.98f * v), kSlotInnerH * 0.5f);
}

// 2. Cartridge surface quad (supports 0..180° rotation and clean horizontal slot clipping)
inline void drawCartridgeQuad(nxui::Renderer& r,
                              xciflow::CartridgeArtCache& artCache,
                              std::uint64_t gameId,
                              float cx, float cy,
                              float rotZDeg, float sc,
                              float alpha, float glow,
                              bool useTopClip, float clipTopY,
                              float nowSec) {
    const float a = arc::clamp01(alpha);
    if (a <= 0.005f || sc <= 0.01f) return;

    const float halfW = arc::kBaseCartW * 0.5f;
    const float halfH = arc::kBaseCartH * 0.5f;
    constexpr float cornerRad = 13.5f;

    if (useTopClip) {
        r.pushClipRect({0.f, clipTopY, 1280.f, std::max(1.f, 720.f - clipTopY)});
    }

    const Mat4 mvp = buildQuadMvp(cx, cy, rotZDeg, sc);

    // Soft elevation drop shadow beneath the cartridge
    {
        const Mat4 shMvp = buildQuadMvp(cx + 2.f, cy + 9.f * sc, rotZDeg, sc);
        r.drawQuad3D(nullptr, shMvp.m, halfW + 3.f, halfH + 3.f, cornerRad + 3.f,
                     nxui::Color(0.f, 0.f, 0.f, 0.30f * a));
    }

    // Optional confirmation / insertion luminous glow halo
    const float g = arc::clamp01(glow) * a;
    if (g > 0.01f) {
        const nxui::Color glowCol(0.24f, 0.86f, 0.98f, 1.f);
        r.drawQuad3D(nullptr, mvp.m, halfW + 14.f, halfH + 14.f, cornerRad + 11.f,
                     glowCol.withAlpha(0.16f * g));
        r.drawQuad3D(nullptr, mvp.m, halfW + 8.f, halfH + 8.f, cornerRad + 7.f,
                     glowCol.withAlpha(0.32f * g));
        r.drawQuad3D(nullptr, mvp.m, halfW + 3.5f, halfH + 3.5f, cornerRad + 3.5f,
                     nxui::Color(0.96f, 0.99f, 1.00f, 0.70f * g));
    }

    // Cartridge artwork texture
    float texFade = 0.f;
    const nxui::Texture* tex = (gameId != 0)
        ? artCache.find(gameId, xciflow::ArtStyle::Cartridge, nowSec, texFade)
        : nullptr;
    if (!tex || !tex->valid() || texFade < 0.99f) {
        r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad,
                     nxui::Color(0.14f, 0.15f, 0.18f, a));
    }
    if (tex && tex->valid()) {
        r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad,
                     nxui::Color(1.f, 1.f, 1.f, a * texFade));
    }

    // Crisp illuminated rim outline during active confirmation/travel
    if (g > 0.02f) {
        r.drawQuad3D(nullptr, mvp.m, halfW + 2.2f, halfH + 2.2f, cornerRad + 2.2f,
                     nxui::Color(0.88f, 0.97f, 1.00f, 0.92f * g), 2.5f);
    }

    if (useTopClip) {
        r.popClipRect();
    }
}

// 3. Front upper bezel lip, recessed cast shadow onto cartridge seam, and optional insertion LED flash
inline void drawSlotFrontLip(nxui::Renderer& r, float slotX, float slotY,
                             float vis, float glow, float flash, float errorFlash,
                             bool waitingOp, bool darkMode, float nowSec) {
    const float v = arc::clamp01(vis);
    if (v <= 0.005f && flash <= 0.005f && errorFlash <= 0.005f) return;

    const float outerX = slotX - kSlotOuterW * 0.5f;
    const float innerX = slotX - kSlotInnerW * 0.5f;

    if (v > 0.005f) {
        // Upper lip mask overlapping the clip edge (y = slotY-11..slotY) so the cartridge visibly enters inside
        const nxui::Color lipCol = darkMode
            ? nxui::Color(0.22f, 0.23f, 0.26f, 0.95f * v)
            : nxui::Color(0.86f, 0.85f, 0.83f, 0.94f * v);
        r.drawRoundedRect({outerX + 2.f, slotY - 11.f, kSlotOuterW - 4.f, 9.5f}, lipCol, 4.5f);
        // Dark seam shadow cast right onto the cartridge where it emerges from the cavity
        r.drawGradientRect({innerX + 2.f, slotY - 1.f, kSlotInnerW - 4.f, 10.f},
                           nxui::Color(0.f, 0.f, 0.f, (darkMode ? 0.52f : 0.36f) * v),
                           nxui::Color(0.f, 0.f, 0.f, 0.f));
    }

    // Active cyan LED streak along the slot lip during insertion/wait
    const float g = arc::clamp01(glow);
    if (g > 0.01f && errorFlash <= 0.01f) {
        const float pulse = waitingOp ? (0.72f + 0.28f * std::sin(nowSec * 8.f)) : 1.f;
        const nxui::Color ledCol(0.10f, 0.84f, 0.98f, 1.f);
        r.drawRoundedRect({innerX - 6.f, slotY - 4.f, kSlotInnerW + 12.f, 8.f},
                          ledCol.withAlpha(0.18f * g * v * pulse), 4.f);
        r.drawRoundedRect({innerX, slotY - 1.5f, kSlotInnerW, 3.0f},
                          ledCol.withAlpha(0.86f * g * v * pulse), 1.5f);
    }

    // Crisp white-cyan lock-in flash on impact
    if (flash > 0.01f) {
        const float fl = arc::clamp01(flash);
        const float spread = 8.f + 36.f * (1.f - fl);
        r.drawRoundedRect({innerX - spread, slotY - 6.f, kSlotInnerW + spread * 2.f, 12.f},
                          nxui::Color(0.32f, 0.92f, 1.00f, 0.34f * fl), 6.f);
        r.drawRoundedRect({innerX - spread * 0.35f, slotY - 2.f, kSlotInnerW + spread * 0.7f, 4.2f},
                          nxui::Color(0.95f, 0.99f, 1.00f, 0.94f * fl), 2.f);
    }

    // Red error indicator on mount/eject failure
    if (errorFlash > 0.01f) {
        const float ef = arc::clamp01(errorFlash);
        r.drawRoundedRect({innerX - 6.f, slotY - 4.f, kSlotInnerW + 12.f, 8.f},
                          nxui::Color(0.96f, 0.22f, 0.26f, 0.42f * ef), 4.f);
        r.drawRoundedRect({innerX, slotY - 1.5f, kSlotInnerW, 3.0f},
                          nxui::Color(1.00f, 0.45f, 0.48f, 0.94f * ef), 1.5f);
    }
}

// 4. Optional brief floating speech bubble next to the slot: "● Cartucho insertado: [Título]"
inline void drawInsertedBubble(nxui::Renderer& r, nxui::Font* subFont,
                               const std::string& gameTitle,
                               float slotX, float slotY,
                               float alpha, bool darkMode) {
    const float a = arc::clamp01(alpha);
    if (a <= 0.005f || !subFont) return;

    const char* line1 = "Cartucho insertado:";
    std::string line2 = gameTitle.empty() ? "Cartucho virtual" : gameTitle;
    if (line2.size() > 28) line2 = line2.substr(0, 26) + "..";

    constexpr float sc1 = 0.94f;
    constexpr float sc2 = 0.78f;
    const nxui::Vec2 sz1 = subFont->measure(line1);
    const nxui::Vec2 sz2 = subFont->measure(line2);
    const float contentW = std::max(sz1.x * sc1 + 18.f, sz2.x * sc2 + 18.f);
    const float boxW = std::clamp(contentW + 38.f, 224.f, 304.f);
    const float boxH = 66.f;

    const float cartLeftX = slotX - (arc::kBaseCartW * kSlotCartScale) * 0.5f; // ~1057
    const float slideX = (1.f - a) * 10.f;
    const float boxRightX = cartLeftX - 24.f + slideX;
    const float boxX = boxRightX - boxW;
    const float boxY = slotY + 26.f; // 86..152, neatly aligned beside the protruding half-cartridge below the top bar

    const nxui::Rect box{boxX, boxY, boxW, boxH};
    const nxui::Color bg = darkMode
        ? nxui::Color(0.16f, 0.175f, 0.205f, 0.95f * a)
        : nxui::Color(0.985f, 0.988f, 0.992f, 0.95f * a);
    const nxui::Color border = darkMode
        ? nxui::Color(1.f, 1.f, 1.f, 0.16f * a)
        : nxui::Color(1.f, 1.f, 1.f, 0.95f * a);
    const nxui::Color ink1 = darkMode
        ? nxui::Color(0.95f, 0.96f, 0.98f, a)
        : nxui::Color(0.16f, 0.17f, 0.19f, a);
    const nxui::Color ink2 = darkMode
        ? nxui::Color(0.68f, 0.72f, 0.78f, 0.95f * a)
        : nxui::Color(0.46f, 0.48f, 0.52f, 0.96f * a);

    // Soft drop shadow
    r.drawRoundedRect({box.x, box.y + 4.f, box.width, box.height},
                      nxui::Color(0.f, 0.f, 0.f, (darkMode ? 0.34f : 0.16f) * a), 14.f);
    // Speech-bubble card + right-pointing arrow tail toward the cartridge
    r.drawRoundedRect(box, bg, 14.f);
    r.drawTriangle({box.right() - 1.f, box.y + boxH * 0.5f - 8.f},
                   {box.right() - 1.f, box.y + boxH * 0.5f + 8.f},
                   {box.right() + 11.f, box.y + boxH * 0.5f},
                   bg);
    r.drawRoundedRectOutline(box, border, 14.f, 1.2f);

    // Cyan indicator dot + "Cartucho insertado:" + game title
    const float dotX = box.x + 22.f;
    const float l1Y = box.y + 13.f;
    r.drawCircle({dotX, l1Y + sz1.y * sc1 * 0.52f}, 4.5f,
                 nxui::Color(0.16f, 0.78f, 0.92f, a), 16);
    r.drawText(line1, {dotX + 13.f, l1Y}, subFont, ink1, sc1);
    r.drawText(line2, {dotX + 13.f, box.y + 39.f}, subFont, ink2, sc2);
}

inline bool hitTestSlotCartridge(float tx, float ty) {
    const float halfW = (arc::kBaseCartW * kSlotCartScale) * 0.5f + 12.f;
    const float halfH = (arc::kBaseCartH * kSlotCartScale) * 0.5f + 10.f;
    return (tx >= kSlotX - halfW && tx <= kSlotX + halfW &&
            ty >= kSlotY - 14.f && ty <= kSlotY + halfH);
}

} // namespace slot_render
} // namespace qlaunchmod
