#include "VitaStatusBar.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace psvita {
namespace {

constexpr const char* kTabLabels[4] = {
    "Inicio",
    "XCI",
    "Apps",
    "NRO",
};

constexpr float kTabStartX = 62.f;
constexpr float kTabW      = 72.f;
constexpr float kTabGap    = 5.f;
constexpr float kTabY      = 8.f;
constexpr float kTabH      = 26.f;

// Iconic PlayStation Vita large top-right corner notification quarter-sphere
constexpr float kOrbCenterX = 1258.f;
constexpr float kOrbCenterY = 20.f;
constexpr float kOrbRadius  = 50.f;

// Center Home House icon X coordinate
constexpr float kHomeHouseX = 560.f;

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

void drawHomeHouseGlyph(nxui::Renderer& r, float cx, float cy, bool active, float alpha) {
    const nxui::Color col = active
        ? nxui::Color(0.96f, 0.98f, 1.f, alpha)
        : nxui::Color(0.62f, 0.68f, 0.76f, 0.78f * alpha);
    // Roof triangle
    r.drawTriangle({cx, cy - 12.f}, {cx - 13.f, cy - 1.f}, {cx + 13.f, cy - 1.f}, col);
    // House body
    r.drawRect({cx - 9.f, cy - 1.f, 18.f, 11.f}, col);
    // Tiny black doorway cutout
    r.drawRect({cx - 2.6f, cy + 3.f, 5.2f, 7.5f}, nxui::Color(0.02f, 0.02f, 0.04f, alpha));
}

// Authentic PlayStation Vita glossy green battery icon with clear Charging (animated sheen + lightning bolt)
// vs Discharging indicator!
void drawVitaBatteryGlyph(nxui::Renderer& r, float x, float cy, int pct, bool charging,
                          float nowSec, float alpha) {
    constexpr float bw = 42.f;
    constexpr float bh = 19.f;
    const float y = cy - bh * 0.5f;

    // Subtle emerald-cyan glow halo behind battery while charging
    if (charging) {
        const float pulse = 0.55f + 0.45f * std::sin(nowSec * 3.6f);
        r.drawRoundedRect({x - 3.f, y - 3.f, bw + 9.f, bh + 6.f},
                          nxui::Color(0.28f, 0.94f, 0.58f, 0.22f * pulse * alpha), 6.f);
    }

    // Metallic dark-silver housing + right terminal nub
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
            // Vibrant animated charging emerald-lime gradient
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
        // Glossy top horizontal shine inside battery bar
        r.drawRect({x + 2.5f, y + 2.5f, fw, 3.2f}, nxui::Color(1.f, 1.f, 1.f, 0.34f * alpha));

        // Subtle traveling charge gleam inside the battery while charging
        if (charging && fw > 8.f) {
            const float sweep = std::fmod(nowSec * 0.95f, 1.f);
            const float gx = x + 2.5f + sweep * std::max(0.f, fw - 7.f);
            r.drawRect({gx, y + 2.5f, std::min(7.f, fw), bh - 5.f},
                       nxui::Color(1.f, 1.f, 1.f, 0.38f * alpha));
        }
    }

    // Crisp high-contrast golden-white lightning bolt directly over the battery when CHARGING!
    if (charging) {
        const float bx = x + bw * 0.5f;
        const float by = cy;
        // Dark contrast shadow behind bolt
        const nxui::Color sh(0.02f, 0.08f, 0.04f, 0.88f * alpha);
        r.drawTriangle({bx + 2.5f, by - 8.5f}, {bx - 6.0f, by + 1.5f}, {bx + 0.8f, by + 1.5f}, sh);
        r.drawTriangle({bx - 0.8f, by - 1.5f}, {bx + 6.0f, by - 1.5f}, {bx - 2.5f, by + 8.5f}, sh);
        // Bright gold-white lightning bolt
        const nxui::Color bolt(1.f, 0.96f, 0.42f, alpha);
        r.drawTriangle({bx + 1.8f, by - 7.5f}, {bx - 4.8f, by + 0.8f}, {bx + 0.5f, by + 0.8f}, bolt);
        r.drawTriangle({bx - 0.5f, by - 0.8f}, {bx + 4.8f, by - 0.8f}, {bx - 1.8f, by + 7.5f}, bolt);
    }
}

} // namespace

void VitaStatusBar::update(float dt, VitaCategory active) {
    const float target = static_cast<float>(active);
    const float k = 1.f - std::exp(-15.f * dt);
    m_pillPos += (target - m_pillPos) * k;
    if (std::abs(target - m_pillPos) < 0.002f) m_pillPos = target;
}

int VitaStatusBar::hitTestTab(float x, float y) const {
    if (y > kBarH + 6.f) return -1;
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = kTabStartX + i * (kTabW + kTabGap);
        if (x >= tx - 3.f && x <= tx + kTabW + 3.f) return i;
    }
    return -1;
}

bool VitaStatusBar::hitTestNotifOrb(float x, float y) const {
    const float dx = x - kOrbCenterX;
    const float dy = y - kOrbCenterY;
    return (dx * dx + dy * dy) <= (kOrbRadius + 10.f) * (kOrbRadius + 10.f);
}

bool VitaStatusBar::hitTestHomeHouse(float x, float y) const {
    return y <= kBarH + 4.f && std::abs(x - kHomeHouseX) <= 22.f;
}

void VitaStatusBar::draw(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, const DrawParams& p) const {
    if (p.alpha <= 0.01f || !font) return;
    const float a = p.alpha;

    // 1. Authentic PlayStation Vita solid jet-black top status bar (y=0..42)
    r.drawGradientRect({0.f, 0.f, 1280.f, kBarH},
                       nxui::Color(0.035f, 0.04f, 0.055f, 0.96f * a),
                       nxui::Color(0.005f, 0.008f, 0.014f, 0.96f * a));
    r.drawRect({0.f, kBarH - 1.f, 1280.f, 1.f}, nxui::Color(0.28f, 0.36f, 0.48f, 0.30f * a));

    // 2. Left side: Wi-Fi glyph + sleek category filter tabs
    if (p.sys.valid) {
        drawWifiGlyph(r, 32.f, kBarH * 0.5f, p.sys.wifiConnected, p.sys.isEthernet,
                      p.sys.airplaneMode, p.sys.wifiStrength, a);
    }

    {
        const float px = kTabStartX + m_pillPos * (kTabW + kTabGap);
        r.drawRoundedRect({px, kTabY, kTabW, kTabH},
                          nxui::Color(0.18f, 0.62f, 1.f, 0.34f * a), 13.f);
        r.drawRoundedRectOutline({px, kTabY, kTabW, kTabH},
                                 nxui::Color(0.55f, 0.88f, 1.f, 0.72f * a), 13.f, 1.2f);
    }
    for (int i = 0; i < kTabCount; ++i) {
        const float tx = kTabStartX + i * (kTabW + kTabGap);
        const bool active = (i == static_cast<int>(p.category));
        const float sc = 0.72f;
        const nxui::Vec2 sz = font->measure(kTabLabels[i]);
        r.drawText(kTabLabels[i],
                   {tx + (kTabW - sz.x * sc) * 0.5f, kTabY + (kTabH - sz.y * sc) * 0.5f},
                   font,
                   active ? nxui::Color(1.f, 1.f, 1.f, a) : nxui::Color(0.66f, 0.72f, 0.80f, 0.82f * a),
                   sc);
    }

    // 3. Center: Iconic PlayStation Vita Home House + circular LiveArea mini-icons strip!
    drawHomeHouseGlyph(r, kHomeHouseX, kBarH * 0.5f, !p.liveAreaOpen, a);

    const std::size_t miniCount = std::min<std::size_t>(p.recentBubbleIds.size(), 4);
    for (std::size_t i = 0; i < miniCount; ++i) {
        const std::uint64_t bid = p.recentBubbleIds[i];
        const float mx = kHomeHouseX + 34.f + static_cast<float>(i) * 32.f;
        const float my = kBarH * 0.5f;
        const float mr = 12.f;
        const bool isActiveLive = p.liveAreaOpen && (bid == p.liveAreaItemId);
        const nxui::Rect mrect{mx - mr, my - mr, mr * 2.f, mr * 2.f};

        float fade = 0.f;
        if (const nxui::Texture* tex = art.find(bid, p.nowSec, fade)) {
            const float ia = isActiveLive ? a : (0.58f * a);
            r.drawTextureRounded(tex, mrect, mr, nxui::Color(1.f, 1.f, 1.f, fade * ia));
        } else {
            r.drawCircle({mx, my}, mr, nxui::Color(0.22f, 0.44f, 0.72f, 0.65f * a), 18);
        }
        if (isActiveLive) {
            r.drawRoundedRectOutline({mx - mr - 1.5f, my - mr - 1.5f, (mr + 1.5f) * 2.f, (mr + 1.5f) * 2.f},
                                     nxui::Color(0.45f, 0.90f, 1.f, a), mr + 1.5f, 1.8f);
        }
    }

    // 4. Right side: Compact storage readout + Bold Vita Clock (9:34 PM) + Green PS Vita Battery
    float rightX = 1190.f;

    if (p.sys.valid && p.sys.batteryPercent >= 0) {
        rightX -= 46.f;
        drawVitaBatteryGlyph(r, rightX, kBarH * 0.5f, p.sys.batteryPercent, p.sys.charging, p.nowSec, a);

        // Crisp battery percentage beside icon (bright mint-green when charging, clean white when on battery)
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
        rightX -= 22.f;
    }

    if (p.storage.sdHasSpace || p.storage.usbConnected) {
        std::string st = "SD " + cards::XciManager::formatBytes(p.storage.sdFreeBytes);
        if (p.storage.usbConnected && p.storage.usbHasSpace) {
            st += " | USB " + cards::XciManager::formatBytes(p.storage.usbFreeBytes);
        } else if (p.storage.usbConnected) {
            st += " | USB";
        }
        const float sc = 0.66f;
        const nxui::Vec2 ssz = font->measure(st);
        rightX -= ssz.x * sc;
        r.drawText(st, {rightX, (kBarH - ssz.y * sc) * 0.5f},
                   font, nxui::Color(0.68f, 0.78f, 0.90f, 0.80f * a), sc);
    }

    // 5. Iconic PlayStation Vita Top-Right Corner Notification Quarter-Sphere!
    //    Overlaps slightly below the black bar just like the reference screenshot.
    {
        const bool lit = p.hasMountedCart || p.hasRunningApp;
        const float pulse = lit ? (0.65f + 0.35f * std::sin(p.nowSec * 3.2f)) : 0.f;

        // Soft cast shadow onto blue wallpaper beneath the protruding corner orb
        r.drawCircle({kOrbCenterX - 3.f, kOrbCenterY + 5.f}, kOrbRadius + 4.f,
                     nxui::Color(0.01f, 0.03f, 0.08f, 0.45f * a), 40);

        if (lit) {
            r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius + 8.f + pulse * 4.f,
                         nxui::Color(0.28f, 0.84f, 1.f, 0.24f * pulse * a), 40);
        }

        // Translucent glossy sky-blue sphere body
        const nxui::Color baseCol = lit
            ? nxui::Color(0.18f, 0.62f, 0.96f, 0.96f * a)
            : nxui::Color(0.30f, 0.48f, 0.72f, 0.92f * a);
        r.drawCircle({kOrbCenterX, kOrbCenterY}, kOrbRadius, baseCol, 44);

        // Lower-left luminous bounce highlight inside corner orb (matches screenshot's bright blue bottom-left rim)
        r.drawCircle({kOrbCenterX - 10.f, kOrbCenterY + 10.f}, kOrbRadius * 0.72f,
                     nxui::Color(0.64f, 0.84f, 1.f, 0.26f * a), 32);

        // Crisp bright outer rim arc
        r.drawRoundedRectOutline(
            {kOrbCenterX - kOrbRadius, kOrbCenterY - kOrbRadius, kOrbRadius * 2.f, kOrbRadius * 2.f},
            nxui::Color(0.84f, 0.94f, 1.f, (0.68f + 0.24f * pulse) * a), kOrbRadius, 2.0f);

        // Subtle notification badge dot when a cartridge is mounted or app is running
        if (lit) {
            const nxui::Color dot = p.hasRunningApp
                ? nxui::Color(0.32f, 1.f, 0.66f, a)
                : nxui::Color(0.85f, 0.98f, 1.f, a);
            r.drawCircle({kOrbCenterX - 20.f, kOrbCenterY + 14.f}, 6.f, dot, 16);
        }
    }
}

} // namespace psvita
