#include "VitaStatusBar.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace psvita {
namespace {

constexpr const char* kTabLabels[3] = {
    "Juegos",
    "Apps",
    "Homebrews",
};

constexpr float kTabWidths[3] = {
    88.f,
    72.f,
    114.f,
};

constexpr float kTabStartX = 62.f;
constexpr float kTabGap    = 8.f;
constexpr float kTabY      = 8.f;
constexpr float kTabH      = 26.f;

// Iconic PlayStation Vita large top-right corner notification quarter-sphere
constexpr float kOrbCenterX = 1258.f;
constexpr float kOrbCenterY = 20.f;
constexpr float kOrbRadius  = 50.f;

constexpr float kUsbConnectAnimDur    = 1.05f;
constexpr float kUsbDisconnectAnimDur = 0.95f;

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

inline float easeInOutQuad(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f) ? (2.f * t * t) : (1.f - std::pow(-2.f * t + 2.f, 2.f) * 0.5f);
}

inline nxui::Color lerpColor(const nxui::Color& a, const nxui::Color& b, float k) {
    k = std::clamp(k, 0.f, 1.f);
    return {
        a.r + (b.r - a.r) * k,
        a.g + (b.g - a.g) * k,
        a.b + (b.b - a.b) * k,
        a.a + (b.a - a.a) * k,
    };
}

std::string formatFreeCompact(std::uint64_t freeBytes, bool includeSuffix) {
    char buf[48]{};
    constexpr double kTiB = 1024.0 * 1024.0 * 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    const char* sfx = includeSuffix ? " libres" : "";
    if (freeBytes >= static_cast<std::uint64_t>(kTiB)) {
        std::snprintf(buf, sizeof(buf), "%.2f TB%s", static_cast<double>(freeBytes) / kTiB, sfx);
    } else if (freeBytes >= static_cast<std::uint64_t>(kGiB)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB%s", static_cast<double>(freeBytes) / kGiB, sfx);
    } else {
        double mb = static_cast<double>(freeBytes) / kMiB;
        if (mb < 1.0 && freeBytes > 0) mb = 1.0;
        std::snprintf(buf, sizeof(buf), "%.0f MB%s", mb, sfx);
    }
    return buf;
}

void drawWifiGlyph(nxui::Renderer& r, float cx, float cy, bool connected, bool ethernet,
                   bool airplane, int strength, float alpha) {
    if (airplane) {
        const nxui::Color c(0.95f, 0.76f, 0.32f, alpha);
        r.drawLine({cx - 7.f, cy}, {cx + 7.f, cy}, c, 2.2f);
        r.drawLine({cx, cy - 6.f}, {cx, cy + 6.f}, c, 2.2f);
        return;
    }
    if (ethernet) {
        const nxui::Color c(0.45f, 0.88f, 1.f, alpha);
        r.drawRoundedRectOutline({cx - 7.f, cy - 5.f, 14.f, 10.f}, c, 2.f, 1.8f);
        r.drawLine({cx - 3.f, cy + 5.f}, {cx + 3.f, cy + 5.f}, c, 2.f);
        return;
    }
    const nxui::Color lit(0.94f, 0.97f, 1.f, alpha);
    const nxui::Color dim(0.55f, 0.60f, 0.68f, 0.34f * alpha);
    for (int i = 0; i < 3; ++i) {
        const float bh = 4.5f + i * 3.5f;
        const float bx = cx - 7.f + i * 5.5f;
        const bool on = connected && (strength >= (i + 1) || (strength == 0 && i == 0));
        r.drawRoundedRect({bx, cy + 6.f - bh, 3.6f, bh}, on ? lit : dim, 1.1f);
    }
}

// Fallback vector microSD outline icon (used only if pre-baked AA texture isn't ready)
void drawMicroSdFallback(nxui::Renderer& r, float cx, float cy, float size, const nxui::Color& col) {
    const float w = size * 0.62f;
    const float h = size * 0.82f;
    const float x0 = cx - w * 0.5f;
    const float y0 = cy - h * 0.5f;
    r.drawRoundedRectOutline({x0, y0, w, h}, col, 2.f, 1.4f);
    for (int i = 0; i < 3; ++i) {
        const float px = x0 + 2.6f + i * 2.4f;
        r.drawLine({px, y0 + 2.4f}, {px, y0 + 5.4f}, col, 1.1f);
    }
}

// Fallback vector USB trident icon (used only if pre-baked AA texture isn't ready)
void drawUsbFallback(nxui::Renderer& r, float cx, float cy, float size, const nxui::Color& col) {
    const float s = size / 20.f;
    r.drawCircle({cx, cy + 6.5f * s}, 2.1f * s, col, 14);
    r.drawLine({cx, cy + 5.4f * s}, {cx, cy - 5.8f * s}, col, 1.5f);
    r.drawTriangle({cx, cy - 8.6f * s}, {cx - 2.6f * s, cy - 5.0f * s}, {cx + 2.6f * s, cy - 5.0f * s}, col);
    r.drawLine({cx, cy + 2.6f * s}, {cx - 4.4f * s, cy - 0.2f * s}, col, 1.3f);
    r.drawLine({cx - 4.4f * s, cy - 0.2f * s}, {cx - 4.4f * s, cy - 3.0f * s}, col, 1.3f);
    r.drawCircle({cx - 4.4f * s, cy - 3.6f * s}, 1.5f * s, col, 12);
    r.drawLine({cx, cy + 1.2f * s}, {cx + 4.4f * s, cy - 1.6f * s}, col, 1.3f);
    r.drawLine({cx + 4.4f * s, cy - 1.6f * s}, {cx + 4.4f * s, cy - 4.0f * s}, col, 1.3f);
    r.drawRoundedRect({cx + 2.9f * s, cy - 6.0f * s, 3.0f * s, 3.0f * s}, col, 0.5f);
}

// Authentic PlayStation Vita glossy green battery icon with clear Charging (animated sheen + lightning bolt)
// vs Discharging indicator!
void drawVitaBatteryGlyph(nxui::Renderer& r, float x, float cy, int pct, bool charging,
                          float nowSec, float alpha) {
    constexpr float bw = 42.f;
    constexpr float bh = 19.f;
    const float y = cy - bh * 0.5f;

    if (charging) {
        const float pulse = 0.55f + 0.45f * std::sin(nowSec * 3.6f);
        r.drawRoundedRect({x - 3.f, y - 3.f, bw + 9.f, bh + 6.f},
                          nxui::Color(0.28f, 0.94f, 0.58f, 0.22f * pulse * alpha), 6.f);
    }

    const nxui::Color frameCol = charging
        ? nxui::Color(0.62f, 0.98f, 0.78f, 0.95f * alpha)
        : nxui::Color(0.64f, 0.68f, 0.72f, 0.92f * alpha);
    r.drawRoundedRect({x, y, bw, bh}, nxui::Color(0.12f, 0.14f, 0.17f, 0.96f * alpha), 3.2f);
    r.drawRoundedRectOutline({x, y, bw, bh}, frameCol, 3.2f, 1.6f);
    r.drawRoundedRect({x + bw + 0.5f, cy - 4.5f, 3.5f, 9.f}, frameCol, 1.2f);

    if (pct >= 0) {
        const float ratio = std::clamp(pct / 100.f, 0.f, 1.f);
        nxui::Color topCol(0.56f, 0.96f, 0.28f, 0.98f * alpha);
        nxui::Color botCol(0.24f, 0.68f, 0.10f, 0.98f * alpha);
        if (charging) {
            const float pulse = 0.5f + 0.5f * std::sin(nowSec * 3.6f);
            topCol = nxui::Color(0.40f + 0.24f * pulse, 1.00f, 0.52f + 0.20f * pulse, 0.98f * alpha);
            botCol = nxui::Color(0.10f, 0.72f, 0.34f, 0.98f * alpha);
        } else if (pct <= 18) {
            const float blink = 0.65f + 0.35f * std::sin(nowSec * 5.2f);
            topCol = nxui::Color(1.f, 0.36f, 0.32f, blink * alpha);
            botCol = nxui::Color(0.76f, 0.10f, 0.12f, blink * alpha);
        } else if (pct <= 35) {
            topCol = nxui::Color(1.f, 0.84f, 0.28f, 0.98f * alpha);
            botCol = nxui::Color(0.84f, 0.52f, 0.06f, 0.98f * alpha);
        }
        const float innerMaxW = bw - 5.f;
        const float fw = std::max(3.f, innerMaxW * ratio);
        r.drawGradientRect({x + 2.5f, y + 2.5f, fw, bh - 5.f}, topCol, botCol);
        r.drawRect({x + 2.5f, y + 2.5f, fw, 3.2f}, nxui::Color(1.f, 1.f, 1.f, 0.34f * alpha));

        if (charging && fw > 8.f) {
            const float sweep = std::fmod(nowSec * 0.95f, 1.f);
            const float gx = x + 2.5f + sweep * std::max(0.f, fw - 7.f);
            r.drawRect({gx, y + 2.5f, std::min(7.f, fw), bh - 5.f},
                       nxui::Color(1.f, 1.f, 1.f, 0.38f * alpha));
        }
    }

    if (charging) {
        const float bx = x + bw * 0.5f;
        const float by = cy;
        const nxui::Color sh(0.02f, 0.08f, 0.04f, 0.88f * alpha);
        r.drawTriangle({bx + 2.5f, by - 8.5f}, {bx - 6.0f, by + 1.5f}, {bx + 0.8f, by + 1.5f}, sh);
        r.drawTriangle({bx - 0.8f, by - 1.5f}, {bx + 6.0f, by - 1.5f}, {bx - 2.5f, by + 8.5f}, sh);
        const nxui::Color bolt(1.f, 0.96f, 0.42f, alpha);
        r.drawTriangle({bx + 1.8f, by - 7.5f}, {bx - 4.8f, by + 0.8f}, {bx + 0.5f, by + 0.8f}, bolt);
        r.drawTriangle({bx - 0.5f, by - 0.8f}, {bx + 4.8f, by - 0.8f}, {bx - 1.8f, by + 7.5f}, bolt);
    }
}

struct PillVisualSpec {
    float x = 0.f;
    float y = 5.f;
    float w = 200.f;
    float h = 32.f;
    bool isUsb = false;
    bool connected = false;
    std::string title;
    std::string detail;
    float barRatio = 0.f;
    nxui::Color waveAccent{0.18f, 0.72f, 1.f, 1.f};
    nxui::Color waveMid{0.f, 0.52f, 0.93f, 1.f};
    float connectProgress = -1.f;     // [0..1] when USB connect fill animation is active, else -1
    float disconnectProgress = -1.f;  // [0..1] when USB disconnect animation is active, else -1
    float titleScale = 0.78f;
    float detailScale = 0.62f;
    float nowSec = 0.f;
    float alpha = 1.f;
};

void drawStoragePill(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, nxui::Font* boldFont,
                     const PillVisualSpec& s) {
    const float a = s.alpha;
    const float rad = s.h * 0.5f;
    const bool connecting = (s.connectProgress >= 0.f);
    const bool disconnecting = (s.disconnectProgress >= 0.f);

    // Subtle damped horizontal micro-shake during early USB disconnection
    float shakeX = 0.f;
    if (disconnecting && s.disconnectProgress < 0.36f) {
        const float u = s.disconnectProgress / 0.36f;
        shakeX = std::sin(u * 3.14159265f * 4.5f) * 2.6f * (1.f - u);
    }

    const float px = s.x + shakeX;
    const float py = s.y;
    const nxui::Rect pill{px, py, s.w, s.h};

    const nxui::Color discRed(1.00f, 0.34f, 0.34f, 1.f);
    const nxui::Color dimGray(0.46f, 0.52f, 0.60f, 1.f);

    // Determine dynamic glow/border/icon color from live Wave palette + USB hot-plug state
    nxui::Color accent = s.waveAccent;
    float activeStrength = s.connected ? 1.f : 0.f;
    float borderBoost = 0.f;
    float outerPulseAlpha = 0.f;
    float outerPulseExpand = 0.f;

    if (connecting) {
        const float t = s.connectProgress;
        // Bright flare on connect that settles smoothly into steady luminous wave color
        const float flare = std::sin(std::clamp(t / 0.55f, 0.f, 1.f) * 3.14159265f);
        activeStrength = easeOutCubic(std::clamp(t / 0.35f, 0.f, 1.f));
        borderBoost = flare * 0.45f;
        if (t < 0.78f) {
            const float pt = t / 0.78f;
            outerPulseExpand = pt * 7.0f;
            outerPulseAlpha = (1.f - pt) * (1.f - pt) * 0.55f;
        }
    } else if (disconnecting) {
        const float t = s.disconnectProgress;
        // Brief warm red disconnect alert that fades cleanly to standby gray
        const float alertFade = 1.f - easeInOutQuad(std::clamp((t - 0.14f) / 0.72f, 0.f, 1.f));
        accent = lerpColor(dimGray, discRed, alertFade);
        activeStrength = alertFade;
        borderBoost = (t < 0.32f) ? (std::sin((t / 0.32f) * 3.14159265f) * 0.45f) : 0.f;
        if (t < 0.55f) {
            const float pt = t / 0.55f;
            outerPulseExpand = pt * 5.0f;
            outerPulseAlpha = (1.f - pt) * 0.36f;
        }
    } else if (!s.connected) {
        accent = dimGray;
        activeStrength = 0.f;
    }

    // 1. Expanding outer pulse ring on USB connect/disconnect
    if (outerPulseAlpha > 0.01f) {
        const nxui::Rect pulseRect{
            px - outerPulseExpand, py - outerPulseExpand * 0.55f,
            s.w + outerPulseExpand * 2.f, s.h + outerPulseExpand * 1.1f
        };
        r.drawRoundedRectOutline(pulseRect,
                                 nxui::Color(accent.r, accent.g, accent.b, outerPulseAlpha * a),
                                 rad + outerPulseExpand * 0.55f, 1.5f);
    }

    // 2. Soft ambient glow halo behind pill (active pills only)
    if (activeStrength > 0.04f) {
        const float haloAlpha = (0.14f + borderBoost * 0.24f) * activeStrength * a;
        r.drawRoundedRect({px - 2.f, py - 1.5f, s.w + 4.f, s.h + 3.f},
                          nxui::Color(accent.r, accent.g, accent.b, haloAlpha),
                          rad + 2.f);
    }

    // 3. Dark glossy capsule body subtly tinted by the Wave background color
    const float bgTint = 0.08f * (0.35f + 0.65f * activeStrength);
    const nxui::Color bgCol(
        std::clamp(0.045f + s.waveMid.r * bgTint + (disconnecting ? 0.07f * activeStrength : 0.f), 0.f, 0.22f),
        std::clamp(0.068f + s.waveMid.g * bgTint, 0.f, 0.22f),
        std::clamp(0.105f + s.waveMid.b * bgTint, 0.f, 0.26f),
        (s.connected || disconnecting ? 0.94f : 0.80f) * a);
    r.drawRoundedRect(pill, bgCol, rad);

    // Subtle upper specular glass rim inside pill
    r.drawRoundedRect({px + 13.f, py + 1.5f, std::max(8.f, s.w - 26.f), 1.8f},
                      nxui::Color(1.f, 1.f, 1.f, (0.06f + 0.10f * activeStrength) * a), 0.9f);

    // Traveling light sheen across USB pill near completion of connect fill animation
    if (connecting && s.connectProgress > 0.45f && s.connectProgress < 1.f) {
        const float st = (s.connectProgress - 0.45f) / 0.55f;
        const float sheenW = 42.f;
        const float sheenX = px - sheenW + (s.w + sheenW * 2.f) * easeOutCubic(st);
        const float sheenAlpha = std::sin(st * 3.14159265f) * 0.22f * a;
        r.pushClipRect(pill);
        r.drawRoundedRect({sheenX, py + 1.f, sheenW, s.h - 2.f},
                          nxui::Color(1.f, 1.f, 1.f, sheenAlpha), 10.f);
        r.popClipRect();
    }

    // 4. Crisp capsule border tinted by the live Wave accent color (or disconnect alert)
    const float borderAlpha = (0.34f + 0.30f * activeStrength + borderBoost) * a;
    const float borderThick = 1.25f + borderBoost * 0.7f;
    r.drawRoundedRectOutline(pill,
                             nxui::Color(accent.r, accent.g, accent.b, std::min(1.f, borderAlpha)),
                             rad, borderThick);

    // 5. Left icon (microSD outline or USB trident) with luminous Wave glow
    const float iconCx = px + 18.5f;
    const float iconCy = py + s.h * 0.5f;
    float iconScale = 1.f;
    if (connecting) {
        const float popT = std::clamp(s.connectProgress / 0.42f, 0.f, 1.f);
        iconScale = 0.86f + 0.14f * easeOutCubic(popT) + 0.22f * std::sin(popT * 3.14159265f);
    } else if (disconnecting) {
        const float dipT = std::clamp(s.disconnectProgress / 0.52f, 0.f, 1.f);
        iconScale = 1.f - 0.14f * std::sin(dipT * 3.14159265f);
    }

    const float iconSize = 18.5f * iconScale;
    const nxui::Color iconCol = (s.connected || connecting || disconnecting)
        ? nxui::Color(
              std::min(1.f, accent.r * 0.85f + 0.18f),
              std::min(1.f, accent.g * 0.85f + 0.18f),
              std::min(1.f, accent.b * 0.85f + 0.18f),
              (0.55f + 0.45f * activeStrength) * a)
        : nxui::Color(0.46f, 0.52f, 0.60f, 0.58f * a);

    // Soft neon halo behind icon
    if (activeStrength > 0.05f) {
        r.drawCircle({iconCx, iconCy}, iconSize * 0.58f,
                     nxui::Color(accent.r, accent.g, accent.b, (0.20f + borderBoost * 0.25f) * activeStrength * a),
                     20);
    }

    const nxui::Texture* iconTex = s.isUsb ? art.usbOutlineIconTexture() : art.sdOutlineIconTexture();
    if (iconTex) {
        const nxui::Rect ir{iconCx - iconSize * 0.5f, iconCy - iconSize * 0.5f, iconSize, iconSize};
        if (activeStrength > 0.05f) {
            const float gSz = iconSize * 1.18f;
            r.drawTexture(iconTex, {iconCx - gSz * 0.5f, iconCy - gSz * 0.5f, gSz, gSz},
                          nxui::Color(accent.r, accent.g, accent.b, 0.32f * activeStrength * a));
        }
        r.drawTexture(iconTex, ir, iconCol);
    } else {
        if (s.isUsb) drawUsbFallback(r, iconCx, iconCy, iconSize, iconCol);
        else drawMicroSdFallback(r, iconCx, iconCy, iconSize, iconCol);
    }

    // Animated diagonal disconnect slash across USB icon during disconnect animation
    if (s.isUsb && disconnecting && s.disconnectProgress > 0.08f && s.disconnectProgress < 0.86f) {
        const float st = (s.disconnectProgress - 0.08f) / 0.78f;
        const float drawFrac = easeOutCubic(std::clamp(st / 0.30f, 0.f, 1.f));
        const float fadeOut = 1.f - easeInOutQuad(std::clamp((st - 0.55f) / 0.45f, 0.f, 1.f));
        const float slashA = fadeOut * a;
        if (slashA > 0.02f) {
            const float x0 = iconCx - 7.5f;
            const float y0 = iconCy - 7.5f;
            const float x1 = x0 + 15.f * drawFrac;
            const float y1 = y0 + 15.f * drawFrac;
            r.drawLine({x0, y0}, {x1, y1}, nxui::Color(0.04f, 0.06f, 0.10f, 0.85f * slashA), 3.4f);
            r.drawLine({x0, y0}, {x1, y1}, nxui::Color(1.f, 0.42f, 0.42f, slashA), 1.8f);
        }
    }

    // 6. Top text row: Bold title ("microSD" / "USB") + regular capacity readout ("142.8 GB libres")
    const float contentX = px + 34.f;
    const float rightPad = 13.f;
    const float contentW = std::max(28.f, s.w - 34.f - rightPad);

    nxui::Font* tFont = boldFont ? boldFont : font;
    const nxui::Vec2 titleSz = tFont->measure(s.title);
    const nxui::Vec2 detailSz = font->measure(s.detail);

    const float rowTopY = py + 3.5f;
    const float titleH = titleSz.y * s.titleScale;
    const float detailH = detailSz.y * s.detailScale;
    const float detailY = rowTopY + (titleH - detailH) * 0.62f;

    const nxui::Color titleCol = (s.connected || connecting)
        ? nxui::Color(0.98f, 0.99f, 1.f, a)
        : (disconnecting ? lerpColor(nxui::Color(0.58f, 0.63f, 0.70f, 0.76f * a),
                                     nxui::Color(1.f, 0.80f, 0.80f, a), activeStrength)
                         : nxui::Color(0.58f, 0.63f, 0.70f, 0.74f * a));
    const nxui::Color detailCol = (s.connected || connecting)
        ? nxui::Color(0.78f, 0.85f, 0.93f, 0.92f * a)
        : (disconnecting ? lerpColor(nxui::Color(0.46f, 0.52f, 0.60f, 0.72f * a),
                                     nxui::Color(1.f, 0.56f, 0.54f, 0.96f * a), activeStrength)
                         : nxui::Color(0.46f, 0.52f, 0.60f, 0.72f * a));

    r.drawText(s.title, {contentX, rowTopY}, tFont, titleCol, s.titleScale);
    const float detailX = contentX + titleSz.x * s.titleScale + 5.5f;
    r.drawText(s.detail, {detailX, detailY}, font, detailCol, s.detailScale);

    // 7. Bottom horizontal luminous storage bar (colored dynamically by the Wave background!)
    const float barY = py + 23.2f;
    const float barH = 4.2f;
    const float barR = barH * 0.5f;

    const nxui::Color trackCol(1.f, 1.f, 1.f, (s.connected || connecting ? 0.16f : 0.10f) * a);
    r.drawRoundedRect({contentX, barY, contentW, barH}, trackCol, barR);

    const float clampedRatio = std::clamp(s.barRatio, 0.f, 1.f);
    if (clampedRatio > 0.004f) {
        const float fw = std::clamp(contentW * clampedRatio, barH, contentW);

        nxui::Color barCol = s.waveAccent;
        float barAlpha = a;
        if (disconnecting) {
            const float drainFade = 1.f - easeInOutQuad(std::clamp(s.disconnectProgress / 0.75f, 0.f, 1.f));
            // Brief electrical discharge flicker as USB power drops
            const float flicker = 0.78f + 0.22f * std::sin(s.disconnectProgress * 42.f);
            barCol = lerpColor(discRed, s.waveAccent, drainFade * 0.55f);
            barAlpha = a * std::clamp(drainFade * 1.25f, 0.f, 1.f) * flicker;
        }

        if (barAlpha > 0.02f) {
            // Outer soft neon glow bloom
            const float bloomBoost = connecting ? (1.f + 0.55f * std::sin(std::clamp(s.connectProgress / 0.85f, 0.f, 1.f) * 3.14159265f)) : 1.f;
            r.drawRoundedRect({contentX - 2.2f, barY - 2.2f, fw + 4.4f, barH + 4.4f},
                              nxui::Color(barCol.r, barCol.g, barCol.b, std::min(0.65f, 0.30f * bloomBoost) * barAlpha),
                              barR + 2.2f);
            // Mid intense halo
            r.drawRoundedRect({contentX - 0.9f, barY - 0.9f, fw + 1.8f, barH + 1.8f},
                              nxui::Color(barCol.r, barCol.g, barCol.b, std::min(0.78f, 0.48f * bloomBoost) * barAlpha),
                              barR + 0.9f);
            // Core luminous fill
            r.drawRoundedRect({contentX, barY, fw, barH},
                              nxui::Color(barCol.r, barCol.g, barCol.b, 0.98f * barAlpha),
                              barR);
            // Crisp white-hot luminous inner filament along upper center
            if (fw > 4.f) {
                r.drawRoundedRect({contentX + 1.0f, barY + 0.8f, fw - 2.0f, 1.4f},
                                  nxui::Color(1.f, 1.f, 1.f, 0.56f * barAlpha), 0.7f);
            }

            // Gentle travelling wave shimmer inside active luminous bar
            if (!disconnecting && fw > 16.f) {
                const float phase = std::fmod(s.nowSec * 0.38f + (s.isUsb ? 0.5f : 0.f), 1.f);
                const float glowW = std::min(22.f, fw * 0.38f);
                const float gx = contentX + phase * std::max(0.f, fw - glowW);
                const float edgeFade = std::sin(phase * 3.14159265f);
                r.drawRoundedRect({gx, barY + 0.4f, glowW, barH - 0.8f},
                                  nxui::Color(1.f, 1.f, 1.f, 0.36f * edgeFade * barAlpha),
                                  (barH - 0.8f) * 0.5f);
            }

            // Luminous leading-edge energy comet (dramatic during USB connect fill, subtle alive tip at rest)
            const float tipX = contentX + fw - barR;
            const float tipY = barY + barH * 0.5f;
            if (connecting && s.connectProgress < 0.94f) {
                const float spark = std::sin(std::clamp(s.connectProgress / 0.94f, 0.f, 1.f) * 3.14159265f);
                r.drawCircle({tipX, tipY}, 5.5f + spark * 4.0f,
                             nxui::Color(barCol.r, barCol.g, barCol.b, 0.48f * spark * barAlpha), 16);
                r.drawCircle({tipX, tipY}, 2.4f + spark * 1.4f,
                             nxui::Color(1.f, 1.f, 1.f, 0.95f * spark * barAlpha), 14);
            } else if (!disconnecting) {
                r.drawCircle({tipX, tipY}, 3.6f,
                             nxui::Color(barCol.r, barCol.g, barCol.b, 0.28f * barAlpha), 12);
                r.drawCircle({tipX, tipY}, 1.7f,
                             nxui::Color(1.f, 1.f, 1.f, 0.72f * barAlpha), 10);
            }
        }
    }
}

} // namespace

float VitaStatusBar::tabX(int idx) {
    idx = std::clamp(idx, 0, kTabCount - 1);
    float x = kTabStartX;
    for (int i = 0; i < idx; ++i) x += kTabWidths[i] + kTabGap;
    return x;
}

float VitaStatusBar::tabWidth(int idx) {
    idx = std::clamp(idx, 0, kTabCount - 1);
    return kTabWidths[idx];
}

float VitaStatusBar::tabsEndX() {
    return tabX(kTabCount - 1) + tabWidth(kTabCount - 1);
}

float VitaStatusBar::computeSdTargetRatio(const cards::XciStorageSummary& st) {
    if (!st.sdConnected || !st.sdHasSpace || st.sdTotalBytes == 0) return 0.f;
    const std::uint64_t used = st.sdUsedBytes > 0
        ? st.sdUsedBytes
        : (st.sdTotalBytes > st.sdFreeBytes ? st.sdTotalBytes - st.sdFreeBytes : 0ULL);
    const float raw = st.sdUsedRatio > 0.f
        ? st.sdUsedRatio
        : static_cast<float>(static_cast<double>(used) / static_cast<double>(st.sdTotalBytes));
    return std::clamp(raw, 0.05f, 1.f);
}

float VitaStatusBar::computeUsbTargetRatio(const cards::XciStorageSummary& st) {
    if (!st.usbConnected) return 0.f;
    if (!st.usbHasSpace || st.usbTotalBytes == 0) return 0.14f;
    const std::uint64_t used = st.usbUsedBytes > 0
        ? st.usbUsedBytes
        : (st.usbTotalBytes > st.usbFreeBytes ? st.usbTotalBytes - st.usbFreeBytes : 0ULL);
    const float raw = st.usbUsedRatio > 0.f
        ? st.usbUsedRatio
        : static_cast<float>(static_cast<double>(used) / static_cast<double>(st.usbTotalBytes));
    return std::clamp(raw, 0.05f, 1.f);
}

void VitaStatusBar::seedStorage(const cards::XciStorageSummary& storage) {
    m_storageSeeded = true;
    m_prevUsbConnected = storage.usbConnected;
    m_sdDisplayedRatio = computeSdTargetRatio(storage);
    m_usbDisplayedRatio = computeUsbTargetRatio(storage);
    m_usbAnim = UsbAnim::None;
    m_usbAnimTime = 0.f;
}

void VitaStatusBar::triggerUsbConnectAnim() {
    m_usbAnim = UsbAnim::Connecting;
    m_usbAnimTime = 0.f;
    m_usbDisplayedRatio = 0.f;
}

void VitaStatusBar::update(float dt, VitaCategory active, const cards::XciStorageSummary& storage) {
    const int idx = std::clamp(static_cast<int>(active), 0, kTabCount - 1);
    const float targetX = tabX(idx);
    const float targetW = tabWidth(idx);
    const float k = 1.f - std::exp(-16.f * dt);
    m_pillX += (targetX - m_pillX) * k;
    m_pillW += (targetW - m_pillW) * k;
    if (std::abs(targetX - m_pillX) < 0.1f) m_pillX = targetX;
    if (std::abs(targetW - m_pillW) < 0.1f) m_pillW = targetW;

    const float sdTarget = computeSdTargetRatio(storage);
    const float usbTarget = computeUsbTargetRatio(storage);

    if (!m_storageSeeded) {
        seedStorage(storage);
        return;
    }

    // Smooth microSD luminous bar glide (handles async statvfs refresh cleanly)
    const float barLerp = 1.f - std::exp(-7.5f * dt);
    m_sdDisplayedRatio += (sdTarget - m_sdDisplayedRatio) * barLerp;
    if (std::abs(sdTarget - m_sdDisplayedRatio) < 0.001f) m_sdDisplayedRatio = sdTarget;

    // Detect live USB connection / disconnection transitions
    if (!m_prevUsbConnected && storage.usbConnected) {
        m_usbAnim = UsbAnim::Connecting;
        m_usbAnimTime = 0.f;
        m_usbDisplayedRatio = 0.f;
    } else if (m_prevUsbConnected && !storage.usbConnected) {
        m_usbAnim = UsbAnim::Disconnecting;
        m_usbAnimTime = 0.f;
        m_usbDisconnectStartRatio = std::max(m_usbDisplayedRatio, 0.18f);
    }
    m_prevUsbConnected = storage.usbConnected;

    // Advance USB luminous bar fill / disconnect drain animation
    if (m_usbAnim == UsbAnim::Connecting) {
        m_usbAnimTime += dt;
        const float fillPhase = std::clamp((m_usbAnimTime - 0.08f) / 0.78f, 0.f, 1.f);
        m_usbDisplayedRatio = usbTarget * easeOutCubic(fillPhase);
        if (m_usbAnimTime >= kUsbConnectAnimDur) {
            m_usbAnim = UsbAnim::None;
            m_usbAnimTime = 0.f;
            m_usbDisplayedRatio = usbTarget;
        }
    } else if (m_usbAnim == UsbAnim::Disconnecting) {
        m_usbAnimTime += dt;
        const float drainPhase = std::clamp((m_usbAnimTime - 0.10f) / 0.62f, 0.f, 1.f);
        m_usbDisplayedRatio = m_usbDisconnectStartRatio * (1.f - easeInOutQuad(drainPhase));
        if (m_usbAnimTime >= kUsbDisconnectAnimDur) {
            m_usbAnim = UsbAnim::None;
            m_usbAnimTime = 0.f;
            m_usbDisplayedRatio = 0.f;
        }
    } else {
        m_usbDisplayedRatio += (usbTarget - m_usbDisplayedRatio) * barLerp;
        if (std::abs(usbTarget - m_usbDisplayedRatio) < 0.001f) m_usbDisplayedRatio = usbTarget;
    }
}

int VitaStatusBar::hitTestTab(float x, float y) const {
    if (y > kBarH + 6.f) return -1;
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = tabX(i);
        const float tw = tabWidth(i);
        if (x >= tx - 3.f && x <= tx + tw + 3.f) return i;
    }
    return -1;
}

bool VitaStatusBar::hitTestNotifOrb(float x, float y) const {
    const float dx = x - kOrbCenterX;
    const float dy = y - kOrbCenterY;
    return (dx * dx + dy * dy) <= (kOrbRadius + 10.f) * (kOrbRadius + 10.f);
}

void VitaStatusBar::drawStoragePills(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font,
                                     nxui::Font* boldFont, const DrawParams& p,
                                     float availableLeft, float availableRight) const {
    const float availW = availableRight - availableLeft;
    if (availW < 220.f) return;

    nxui::Font* tFont = boldFont ? boldFont : font;
    float titleScale = 0.78f;
    float detailScale = 0.61f;
    constexpr float kPillGap = 10.f;

    const bool sdConn = p.storage.sdConnected || p.storage.sdHasSpace;
    const bool usbConn = p.storage.usbConnected;
    const bool usbConnecting = (m_usbAnim == UsbAnim::Connecting);
    const bool usbDisconnecting = (m_usbAnim == UsbAnim::Disconnecting);

    auto buildLabels = [&](bool fullSuffix, std::string& outSdDetail, std::string& outUsbDetail) {
        if (p.storage.sdHasSpace) {
            outSdDetail = formatFreeCompact(p.storage.sdFreeBytes, fullSuffix);
        } else {
            outSdDetail = "...";
        }

        if (usbConn) {
            if (p.storage.usbHasSpace) {
                outUsbDetail = formatFreeCompact(p.storage.usbFreeBytes, fullSuffix);
            } else if (p.storage.usbFat32Only) {
                outUsbDetail = "FAT32";
            } else {
                outUsbDetail = fullSuffix ? "Conectado" : "OK";
            }
        } else if (usbDisconnecting && m_usbAnimTime < 0.72f) {
            outUsbDetail = fullSuffix ? "Desconectado" : "Off";
        } else {
            outUsbDetail = fullSuffix ? "Sin USB" : "Off";
        }
    };

    std::string sdDetail, usbDetail;
    buildLabels(true, sdDetail, usbDetail);

    auto measurePillW = [&](const std::string& title, const std::string& detail, float minW, float maxW) {
        const float tw = tFont->measure(title).x * titleScale;
        const float dw = font->measure(detail).x * detailScale;
        // 34px left (padding + icon + gap) + title + 5.5px gap + detail + 13px right padding
        return std::clamp(34.f + tw + 5.5f + dw + 13.f, minW, maxW);
    };

    float sdW = measurePillW("microSD", sdDetail, 182.f, 238.f);
    float usbW = measurePillW("USB", usbDetail, 168.f, 224.f);

    // Compact adaptation if center space ever gets tighter
    if (sdW + kPillGap + usbW > availW) {
        buildLabels(false, sdDetail, usbDetail);
        titleScale = 0.73f;
        detailScale = 0.58f;
        sdW = measurePillW("microSD", sdDetail, 146.f, 198.f);
        usbW = measurePillW("USB", usbDetail, 134.f, 188.f);
        if (sdW + kPillGap + usbW > availW) {
            const float ratio = (availW - kPillGap) / std::max(1.f, sdW + usbW);
            sdW *= ratio;
            usbW *= ratio;
        }
    }

    const float totalW = sdW + kPillGap + usbW;
    const float idealStartX = 640.f - totalW * 0.5f;
    const float startX = std::clamp(idealStartX, availableLeft, std::max(availableLeft, availableRight - totalW));

    // Pill 1: microSD
    {
        PillVisualSpec sdSpec{};
        sdSpec.x = startX;
        sdSpec.y = 5.f;
        sdSpec.w = sdW;
        sdSpec.h = 32.f;
        sdSpec.isUsb = false;
        sdSpec.connected = sdConn;
        sdSpec.title = "microSD";
        sdSpec.detail = sdDetail;
        sdSpec.barRatio = sdConn ? m_sdDisplayedRatio : 0.f;
        sdSpec.waveAccent = p.waveAccent;
        sdSpec.waveMid = p.waveMid;
        sdSpec.titleScale = titleScale;
        sdSpec.detailScale = detailScale;
        sdSpec.nowSec = p.nowSec;
        sdSpec.alpha = p.alpha;
        drawStoragePill(r, art, font, boldFont, sdSpec);
    }

    // Pill 2: USB (with live connect fill & disconnect animations)
    {
        PillVisualSpec usbSpec{};
        usbSpec.x = startX + sdW + kPillGap;
        usbSpec.y = 5.f;
        usbSpec.w = usbW;
        usbSpec.h = 32.f;
        usbSpec.isUsb = true;
        usbSpec.connected = usbConn;
        usbSpec.title = "USB";
        usbSpec.detail = usbDetail;
        usbSpec.barRatio = (usbConn || usbDisconnecting) ? m_usbDisplayedRatio : 0.f;
        usbSpec.waveAccent = p.waveAccent;
        usbSpec.waveMid = p.waveMid;
        usbSpec.connectProgress = usbConnecting ? std::clamp(m_usbAnimTime / kUsbConnectAnimDur, 0.f, 1.f) : -1.f;
        usbSpec.disconnectProgress = usbDisconnecting ? std::clamp(m_usbAnimTime / kUsbDisconnectAnimDur, 0.f, 1.f) : -1.f;
        usbSpec.titleScale = titleScale;
        usbSpec.detailScale = detailScale;
        usbSpec.nowSec = p.nowSec;
        usbSpec.alpha = p.alpha;
        drawStoragePill(r, art, font, boldFont, usbSpec);
    }
}

void VitaStatusBar::draw(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, nxui::Font* boldFont,
                         const DrawParams& p) const {
    if (p.alpha <= 0.01f || !font) return;
    const float a = p.alpha;

    // 1. Authentic PlayStation Vita solid jet-black top status bar (y=0..42)
    r.drawGradientRect({0.f, 0.f, 1280.f, kBarH},
                       nxui::Color(0.035f, 0.04f, 0.055f, 0.96f * a),
                       nxui::Color(0.005f, 0.008f, 0.014f, 0.96f * a));
    r.drawRect({0.f, kBarH - 1.f, 1280.f, 1.f}, nxui::Color(0.28f, 0.36f, 0.48f, 0.30f * a));

    // 2. Left side: Wi-Fi glyph + 3 clean category tabs (Juegos / Apps / Homebrews)
    if (p.sys.valid) {
        drawWifiGlyph(r, 32.f, kBarH * 0.5f, p.sys.wifiConnected, p.sys.isEthernet,
                      p.sys.airplaneMode, p.sys.wifiStrength, a);
    }

    {
        r.drawRoundedRect({m_pillX, kTabY, m_pillW, kTabH},
                          nxui::Color(0.18f, 0.62f, 1.f, 0.34f * a), 13.f);
        r.drawRoundedRectOutline({m_pillX, kTabY, m_pillW, kTabH},
                                 nxui::Color(0.55f, 0.88f, 1.f, 0.72f * a), 13.f, 1.2f);
    }
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = tabX(i);
        const float tw = tabWidth(i);
        const bool active = (i == static_cast<int>(p.category));
        const float sc = 0.74f;
        const nxui::Vec2 sz = font->measure(kTabLabels[i]);
        r.drawText(kTabLabels[i],
                   {tx + (tw - sz.x * sc) * 0.5f, kTabY + (kTabH - sz.y * sc) * 0.5f},
                   font,
                   active ? nxui::Color(1.f, 1.f, 1.f, a) : nxui::Color(0.68f, 0.74f, 0.82f, 0.84f * a),
                   sc);
    }

    // 3. Right side: Bold Vita Clock + Battery with % & charging indicator
    float rightX = 1190.f;

    if (p.sys.valid && p.sys.batteryPercent >= 0) {
        rightX -= 46.f;
        drawVitaBatteryGlyph(r, rightX, kBarH * 0.5f, p.sys.batteryPercent, p.sys.charging, p.nowSec, a);

        char batBuf[16]{};
        std::snprintf(batBuf, sizeof(batBuf), "%d%%", p.sys.batteryPercent);
        const float bSc = 0.70f;
        const nxui::Vec2 bsz = font->measure(batBuf);
        rightX -= (bsz.x * bSc + 7.f);
        const nxui::Color pctCol = p.sys.charging
            ? nxui::Color(0.56f, 1.00f, 0.68f, 0.98f * a)
            : (p.sys.batteryPercent <= 18 ? nxui::Color(1.f, 0.46f, 0.44f, 0.98f * a)
                                          : nxui::Color(0.86f, 0.90f, 0.96f, 0.90f * a));
        r.drawText(batBuf, {rightX, (kBarH - bsz.y * bSc) * 0.5f}, font, pctCol, bSc);
        rightX -= 16.f;
    }

    if (p.clock.valid) {
        const char* ampm = p.clock.isPm ? "PM" : "AM";
        const float ampmSc = 0.66f;
        const nxui::Vec2 asz = font->measure(ampm);
        rightX -= asz.x * ampmSc;
        r.drawText(ampm, {rightX, (kBarH - asz.y * ampmSc) * 0.5f + 2.f},
                   font, nxui::Color(0.86f, 0.90f, 0.96f, 0.92f * a), ampmSc);
        rightX -= 5.f;

        char hmBuf[16]{};
        std::snprintf(hmBuf, sizeof(hmBuf), "%d:%02d", p.clock.hour12, p.clock.minute);
        const float hmSc = 0.98f;
        const nxui::Vec2 hsz = font->measure(hmBuf);
        rightX -= hsz.x * hmSc;
        r.drawText(hmBuf, {rightX, (kBarH - hsz.y * hmSc) * 0.5f},
                   font, nxui::Color(1.f, 1.f, 1.f, a), hmSc);
        rightX -= 14.f;
    }

    // 4. Center: Compact microSD & USB luminous storage pills (dynamically tinted by Wave background)
    drawStoragePills(r, art, font, boldFont, p, tabsEndX() + 14.f, rightX);

    // 5. Iconic PlayStation Vita Top-Right Corner Notification Quarter-Sphere
    {
        const bool lit = p.hasMountedCart || p.hasRunningApp;
        const float pulse = lit ? (0.65f + 0.35f * std::sin(p.nowSec * 3.2f)) : 0.f;

        r.drawCircle({kOrbCenterX - 3.f, kOrbCenterY + 5.f}, kOrbRadius + 4.f,
                     nxui::Color(0.01f, 0.03f, 0.08f, 0.45f * a), 40);

        if (lit) {
            r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius + 8.f + pulse * 4.f,
                         nxui::Color(0.28f, 0.84f, 1.f, 0.24f * pulse * a), 40);
        }

        const nxui::Color baseCol = lit
            ? nxui::Color(0.18f, 0.62f, 0.96f, 0.96f * a)
            : nxui::Color(0.30f, 0.48f, 0.72f, 0.92f * a);
        r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius, baseCol, 44);

        r.drawCircle({kOrbCenterX - 10.f, kOrbCenterY + 10.f}, kOrbRadius * 0.72f,
                     nxui::Color(0.64f, 0.84f, 1.f, 0.26f * a), 32);

        r.drawRoundedRectOutline(
            {kOrbCenterX - kOrbRadius, kOrbCenterY - kOrbRadius, kOrbRadius * 2.f, kOrbRadius * 2.f},
            nxui::Color(0.84f, 0.94f, 1.f, (0.68f + 0.24f * pulse) * a), kOrbRadius, 2.0f);

        if (lit) {
            const nxui::Color dot = p.hasRunningApp
                ? nxui::Color(0.32f, 1.f, 0.66f, a)
                : nxui::Color(0.85f, 0.98f, 1.f, a);
            r.drawCircle({kOrbCenterX - 20.f, kOrbCenterY + 14.f}, 6.f, dot, 16);
        }
    }
}

} // namespace psvita
