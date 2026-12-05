#include "VitaStatusBar.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace psvita {
namespace {

constexpr const char* kTabLabels[4] = {
    "Inicio",
    "Cartuchos",
    "Apps",
    "Homebrew",
};

constexpr float kTabStartX = 68.f;
constexpr float kTabW      = 106.f;
constexpr float kTabGap    = 8.f;
constexpr float kTabY      = 7.f;
constexpr float kTabH      = 28.f;

constexpr float kOrbCenterX = 1252.f;
constexpr float kOrbCenterY = 26.f;
constexpr float kOrbRadius  = 24.f;

void drawWifiGlyph(nxui::Renderer& r, float cx, float cy, bool connected, bool ethernet,
                   bool airplane, int strength, float alpha) {
    if (airplane) {
        const nxui::Color c(0.95f, 0.72f, 0.30f, alpha);
        r.drawLine({cx - 7.f, cy}, {cx + 7.f, cy}, c, 2.2f);
        r.drawLine({cx, cy - 6.f}, {cx, cy + 6.f}, c, 2.2f);
        return;
    }
    if (ethernet) {
        const nxui::Color c(0.42f, 0.88f, 1.f, alpha);
        r.drawRoundedRectOutline({cx - 7.f, cy - 5.f, 14.f, 10.f}, c, 2.f, 1.8f);
        r.drawLine({cx - 3.f, cy + 5.f}, {cx + 3.f, cy + 5.f}, c, 2.f);
        return;
    }
    const nxui::Color lit(0.92f, 0.96f, 1.f, alpha);
    const nxui::Color dim(0.55f, 0.62f, 0.72f, 0.36f * alpha);
    // 3 rising signal bars (clean, crisp at both 720p and 1080p)
    for (int i = 0; i < 3; ++i) {
        const float bh = 4.5f + i * 3.5f;
        const float bx = cx - 7.f + i * 5.5f;
        const bool on = connected && (strength >= (i + 1) || (strength == 0 && i == 0));
        r.drawRoundedRect({bx, cy + 6.f - bh, 3.6f, bh}, on ? lit : dim, 1.2f);
    }
}

void drawBatteryGlyph(nxui::Renderer& r, float x, float cy, int pct, bool charging, float alpha) {
    const float bw = 28.f;
    const float bh = 14.f;
    const float y = cy - bh * 0.5f;
    const nxui::Color frameCol(0.86f, 0.92f, 0.98f, 0.85f * alpha);
    r.drawRoundedRectOutline({x, y, bw, bh}, frameCol, 3.f, 1.6f);
    r.drawRoundedRect({x + bw + 1.f, cy - 3.5f, 3.f, 7.f}, frameCol, 1.2f);

    if (pct >= 0) {
        const float ratio = std::clamp(pct / 100.f, 0.f, 1.f);
        nxui::Color fill(0.32f, 0.90f, 0.54f, 0.95f * alpha);
        if (charging) fill = nxui::Color(0.36f, 0.84f, 1.f, 0.96f * alpha);
        else if (pct <= 18) fill = nxui::Color(0.96f, 0.30f, 0.32f, 0.96f * alpha);
        else if (pct <= 35) fill = nxui::Color(0.98f, 0.76f, 0.24f, 0.96f * alpha);
        const float fw = std::max(2.f, (bw - 5.f) * ratio);
        r.drawRoundedRect({x + 2.5f, y + 2.5f, fw, bh - 5.f}, fill, 1.6f);
    }
}

} // namespace

void VitaStatusBar::update(float dt, VitaCategory active) {
    const float target = static_cast<float>(active);
    const float k = 1.f - std::exp(-14.f * dt);
    m_pillPos += (target - m_pillPos) * k;
    if (std::abs(target - m_pillPos) < 0.002f) m_pillPos = target;
}

int VitaStatusBar::hitTestTab(float x, float y) const {
    if (y > kBarH + 8.f) return -1;
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = kTabStartX + i * (kTabW + kTabGap);
        if (x >= tx - 4.f && x <= tx + kTabW + 4.f) return i;
    }
    return -1;
}

bool VitaStatusBar::hitTestNotifOrb(float x, float y) const {
    const float dx = x - kOrbCenterX;
    const float dy = y - kOrbCenterY;
    return (dx * dx + dy * dy) <= (kOrbRadius + 14.f) * (kOrbRadius + 14.f);
}

void VitaStatusBar::draw(nxui::Renderer& r, nxui::Font* font, const DrawParams& p) const {
    if (p.alpha <= 0.01f || !font) return;
    const float a = p.alpha;

    // 1. Classic PlayStation Vita glossy dark translucent top status bar
    r.drawGradientRect({0.f, 0.f, 1280.f, kBarH},
                       nxui::Color(0.02f, 0.035f, 0.065f, 0.86f * a),
                       nxui::Color(0.04f, 0.065f, 0.115f, 0.72f * a));
    r.drawRect({0.f, kBarH - 1.f, 1280.f, 1.f}, nxui::Color(0.75f, 0.90f, 1.f, 0.20f * a));

    // 2. Left Wi-Fi / signal icon
    if (p.sys.valid) {
        drawWifiGlyph(r, 34.f, kBarH * 0.5f, p.sys.wifiConnected, p.sys.isEthernet,
                      p.sys.airplaneMode, p.sys.wifiStrength, a);
    }

    // 3. Category filter pills (Inicio / Cartuchos / Apps / Homebrew) with animated glass indicator
    {
        const float px = kTabStartX + m_pillPos * (kTabW + kTabGap);
        r.drawRoundedRect({px, kTabY, kTabW, kTabH},
                          nxui::Color(0.24f, 0.68f, 1.f, 0.34f * a), 14.f);
        r.drawRoundedRectOutline({px, kTabY, kTabW, kTabH},
                                 nxui::Color(0.62f, 0.90f, 1.f, 0.72f * a), 14.f, 1.3f);
    }
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = kTabStartX + i * (kTabW + kTabGap);
        const bool active = (i == static_cast<int>(p.category));
        const float sc = 0.78f;
        const nxui::Vec2 sz = font->measure(kTabLabels[i]);
        const nxui::Color col = active
            ? nxui::Color(1.f, 1.f, 1.f, a)
            : nxui::Color(0.74f, 0.82f, 0.92f, 0.78f * a);
        r.drawText(kTabLabels[i],
                   {tx + (kTabW - sz.x * sc) * 0.5f, kTabY + (kTabH - sz.y * sc) * 0.5f},
                   font, col, sc);
    }

    // Subtle [L] / [R] shoulder cue beside tabs
    {
        const char* cue = "L / R";
        const float sc = 0.66f;
        const nxui::Vec2 sz = font->measure(cue);
        const float cx = kTabStartX + kTabCount * (kTabW + kTabGap) + 4.f;
        r.drawRoundedRect({cx, 11.f, sz.x * sc + 14.f, 20.f},
                          nxui::Color(1.f, 1.f, 1.f, 0.08f * a), 10.f);
        r.drawText(cue, {cx + 7.f, 11.f + (20.f - sz.y * sc) * 0.5f},
                   font, nxui::Color(0.76f, 0.86f, 0.96f, 0.72f * a), sc);
    }

    // 4. Right side telemetry: Storage free space + Clock + Battery
    float rightCursor = 1212.f;

    // Battery percentage + icon
    if (p.sys.valid && p.sys.batteryPercent >= 0) {
        rightCursor -= 34.f;
        drawBatteryGlyph(r, rightCursor, kBarH * 0.5f, p.sys.batteryPercent, p.sys.charging, a);

        char batBuf[16]{};
        std::snprintf(batBuf, sizeof(batBuf), "%d%%", p.sys.batteryPercent);
        const float sc = 0.74f;
        const nxui::Vec2 bsz = font->measure(batBuf);
        rightCursor -= (bsz.x * sc + 8.f);
        r.drawText(batBuf, {rightCursor, (kBarH - bsz.y * sc) * 0.5f},
                   font, nxui::Color(0.90f, 0.95f, 1.f, 0.92f * a), sc);
        rightCursor -= 18.f;
    }

    // Clock (classic PS Vita top-right 12h clock)
    if (p.clock.valid) {
        char timeBuf[24]{};
        std::snprintf(timeBuf, sizeof(timeBuf), "%d:%02d %s",
                      p.clock.hour12, p.clock.minute, p.clock.isPm ? "PM" : "AM");
        const float sc = 0.80f;
        const nxui::Vec2 tsz = font->measure(timeBuf);
        rightCursor -= tsz.x * sc;
        r.drawText(timeBuf, {rightCursor, (kBarH - tsz.y * sc) * 0.5f},
                   font, nxui::Color(0.98f, 0.99f, 1.f, a), sc);
        rightCursor -= 20.f;
    }

    // Compact SD / USB storage readout
    if (p.storage.sdHasSpace || p.storage.usbConnected) {
        std::string st = "SD " + cards::XciManager::formatBytes(p.storage.sdFreeBytes);
        if (p.storage.usbConnected && p.storage.usbHasSpace) {
            st += "  •  USB " + cards::XciManager::formatBytes(p.storage.usbFreeBytes);
        } else if (p.storage.usbConnected) {
            st += "  •  USB";
        }
        const float sc = 0.68f;
        const nxui::Vec2 ssz = font->measure(st);
        rightCursor -= ssz.x * sc;
        r.drawText(st, {rightCursor, (kBarH - ssz.y * sc) * 0.5f},
                   font, nxui::Color(0.72f, 0.84f, 0.96f, 0.82f * a), sc);
        rightCursor -= 16.f;
    }

    // Active status indicator pill (Mounted XCI or Running App)
    if (p.hasRunningApp || p.hasMountedCart) {
        const char* tag = p.hasRunningApp ? "APP ABIERTA" : "XCI MONTADO";
        const float sc = 0.64f;
        const nxui::Vec2 gsz = font->measure(tag);
        const float pw = gsz.x * sc + 22.f;
        rightCursor -= pw;
        const nxui::Color accent = p.hasRunningApp
            ? nxui::Color(0.20f, 0.88f, 0.58f, 1.f)
            : nxui::Color(0.22f, 0.78f, 1.f, 1.f);
        r.drawRoundedRect({rightCursor, 10.f, pw, 22.f}, accent.withAlpha(0.20f * a), 11.f);
        r.drawRoundedRectOutline({rightCursor, 10.f, pw, 22.f}, accent.withAlpha(0.75f * a), 11.f, 1.2f);
        const float pulse = 0.65f + 0.35f * std::sin(p.nowSec * 3.8f);
        r.drawCircle({rightCursor + 10.f, 21.f}, 3.5f, accent.withAlpha(pulse * a), 12);
        r.drawText(tag, {rightCursor + 17.f, 10.f + (22.f - gsz.y * sc) * 0.5f},
                   font, nxui::Color(0.96f, 0.99f, 1.f, a), sc);
    }

    // 5. Iconic PlayStation Vita top-right Notification Orb
    {
        const bool lit = p.hasMountedCart || p.hasRunningApp;
        const float pulse = lit ? (0.72f + 0.28f * std::sin(p.nowSec * 2.8f)) : 0.f;
        if (lit) {
            r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius + 6.f + pulse * 3.f,
                         nxui::Color(0.25f, 0.82f, 1.f, 0.22f * pulse * a), 28);
        }
        r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius,
                     lit ? nxui::Color(0.14f, 0.62f, 0.96f, 0.92f * a)
                         : nxui::Color(0.16f, 0.24f, 0.36f, 0.88f * a), 32);
        // Glossy specular top highlight on the notification orb
        r.drawCircle({kOrbCenterX - 5.f, kOrbCenterY - 7.f}, kOrbRadius * 0.42f,
                     nxui::Color(1.f, 1.f, 1.f, 0.32f * a), 20);
        // Outer white glass ring
        r.drawRoundedRectOutline(
            {kOrbCenterX - kOrbRadius, kOrbCenterY - kOrbRadius, kOrbRadius * 2.f, kOrbRadius * 2.f},
            nxui::Color(0.82f, 0.94f, 1.f, 0.72f * a), kOrbRadius, 1.6f);

        const char* glyph = lit ? "!" : "+";
        const float sc = 0.82f;
        const nxui::Vec2 qsz = font->measure(glyph);
        r.drawText(glyph, {kOrbCenterX - qsz.x * sc * 0.5f - 2.f, kOrbCenterY - qsz.y * sc * 0.5f},
                   font, nxui::Color(1.f, 1.f, 1.f, a), sc);
    }
}

} // namespace psvita
