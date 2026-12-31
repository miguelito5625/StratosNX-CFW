#include "QLaunchHomeBackdrop.hpp"
#include "QLaunchSlotRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace qlaunchmod {
namespace {

constexpr float kTileX0      = 106.f;
constexpr float kTileY       = 192.f;
constexpr float kTileSize    = 256.f;
constexpr float kTileGap     = 16.f;
constexpr float kTileStride  = kTileSize + kTileGap; // 272.f

constexpr float kActionY       = 546.f;
constexpr float kActionR       = 42.f;
constexpr float kActionSpacing = 108.f;
constexpr float kActionStartX  = 640.f - 2.f * kActionSpacing; // 424.f (5 centered circles)

constexpr float kProfileCx = 92.f;
constexpr float kProfileCy = 64.f;
constexpr float kProfileR  = 28.f;

constexpr float kPi = 3.14159265358979323846f;

bool tryLoadIcon(nxui::GpuDevice& gpu, nxui::Renderer& ren, nxui::Texture& out,
                 const char* primary, const char* secondary = nullptr) {
    std::error_code ec;
    if (primary && std::filesystem::exists(primary, ec)) {
        if (out.loadFromFile(gpu, ren, primary, 128)) return true;
    }
    ec.clear();
    if (secondary && std::filesystem::exists(secondary, ec)) {
        if (out.loadFromFile(gpu, ren, secondary, 128)) return true;
    }
    return false;
}

void drawWifiArcs(nxui::Renderer& r, float cx, float baseY, int strength,
                  const nxui::Color& active, const nxui::Color& dim) {
    r.drawCircle({cx, baseY}, 2.4f, strength > 0 ? active : dim, 12);
    const float radii[3] = {7.2f, 12.2f, 17.2f};
    constexpr float a0 = -2.32f;
    constexpr float a1 = -0.82f;
    constexpr int segs = 12;
    for (int ring = 0; ring < 3; ++ring) {
        const nxui::Color col = (ring < strength) ? active : dim;
        const float rad = radii[ring];
        for (int s = 0; s < segs; ++s) {
            const float t0 = a0 + (a1 - a0) * (static_cast<float>(s) / segs);
            const float t1 = a0 + (a1 - a0) * (static_cast<float>(s + 1) / segs);
            r.drawLine({cx + std::cos(t0) * rad, baseY + std::sin(t0) * rad},
                       {cx + std::cos(t1) * rad, baseY + std::sin(t1) * rad},
                       col, 2.3f);
        }
    }
}

void drawBatteryGlyph(nxui::Renderer& r, float x, float y, int pct, bool charging,
                      const nxui::Color& ink, const nxui::Color& bg) {
    constexpr float bw = 34.f;
    constexpr float bh = 18.f;
    r.drawRoundedRectOutline({x, y, bw, bh}, ink, 3.2f, 2.2f);
    r.drawRoundedRect({x + bw + 1.f, y + 5.f, 3.5f, 8.f}, ink, 1.5f);

    const float frac = std::clamp(static_cast<float>(pct >= 0 ? pct : 85) / 100.f, 0.05f, 1.f);
    const float fillW = std::max(3.f, (bw - 7.f) * frac);
    const nxui::Color fillCol = charging
        ? nxui::Color(0.16f, 0.78f, 0.42f, ink.a)
        : ((pct >= 0 && pct <= 18) ? nxui::Color(0.92f, 0.22f, 0.24f, ink.a) : ink);
    r.drawRoundedRect({x + 3.5f, y + 3.5f, fillW, bh - 7.f}, fillCol, 1.4f);

    if (charging) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        r.drawTriangle({cx + 1.f, cy - 6.f}, {cx - 5.f, cy + 1.f}, {cx + 1.f, cy + 1.f}, bg);
        r.drawTriangle({cx - 1.f, cy + 6.f}, {cx + 5.f, cy - 1.f}, {cx - 1.f, cy - 1.f}, bg);
    }
}

void drawHandheldIcon(nxui::Renderer& r, float x, float y, const nxui::Color& ink, const nxui::Color& cut) {
    // Classic Nintendo Switch handheld silhouette (matching reference bottom-left icon)
    constexpr float jcW = 13.f;
    constexpr float scrW = 36.f;
    constexpr float h = 28.f;
    // Left Joy-Con
    r.drawRoundedRect({x, y, jcW + 4.f, h}, ink, 6.f);
    r.drawRect({x + jcW - 1.f, y, 5.f, h}, ink);
    // Center screen frame
    r.drawRect({x + jcW + 2.f, y, scrW, h}, ink);
    r.drawRoundedRect({x + jcW + 5.f, y + 3.f, scrW - 6.f, h - 6.f}, cut, 1.5f);
    // Right Joy-Con
    const float rx = x + jcW + scrW + 1.f;
    r.drawRoundedRect({rx - 3.f, y, jcW + 3.f, h}, ink, 6.f);
    r.drawRect({rx - 3.f, y, 5.f, h}, ink);
    // Sticks & button dots
    r.drawCircle({x + 6.5f, y + 8.5f}, 2.4f, cut, 12);
    r.drawCircle({x + 6.5f, y + 18.5f}, 1.5f, cut, 10);
    r.drawCircle({rx + 6.5f, y + 9.5f}, 1.5f, cut, 10);
    r.drawCircle({rx + 6.5f, y + 18.5f}, 2.4f, cut, 12);
}

void drawButtonBadge(nxui::Renderer& r, float cx, float cy, float rad, const char* letter,
                     nxui::Font* font, const nxui::Color& fill, const nxui::Color& textCol) {
    r.drawCircle({cx, cy}, rad, fill, 22);
    if (font && letter) {
        const float sc = (rad * 1.15f) / std::max(12.f, font->measure("A").y);
        const nxui::Vec2 sz = font->measure(letter);
        r.drawText(letter, {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 0.5f}, font, textCol, sc);
    }
}

void drawSwitchJoyConMark(nxui::Renderer& r, float cx, float cy, float sz, const nxui::Color& col,
                          const nxui::Color& cutout) {
    const float half = sz * 0.5f;
    const float w = sz * 0.42f;
    const float gap = sz * 0.12f;
    // Left hollow Joy-Con
    const nxui::Rect lRect{cx - half, cy - half, w, sz};
    r.drawRoundedRectOutline(lRect, col, w * 0.45f, std::max(2.f, sz * 0.11f));
    r.drawCircle({lRect.x + lRect.width * 0.5f, lRect.y + sz * 0.30f}, sz * 0.10f, col, 14);
    // Right filled Joy-Con
    const nxui::Rect rRect{cx + gap * 0.5f, cy - half, w, sz};
    r.drawRoundedRect(rRect, col, w * 0.45f);
    r.drawCircle({rRect.x + rRect.width * 0.5f, rRect.y + sz * 0.62f}, sz * 0.105f, cutout, 14);
}

void drawGamecardMiniIcon(nxui::Renderer& r, float x, float y, float h, const nxui::Color& col) {
    const float w = h * 0.76f;
    r.drawRoundedRectOutline({x, y, w, h}, col, 2.2f, 1.8f);
    r.drawRect({x + 2.5f, y + h * 0.44f, w - 5.f, h * 0.34f}, col.withAlpha(col.a * 0.85f));
    r.drawTriangle({x + w * 0.30f, y + h - 3.f}, {x + w * 0.70f, y + h - 3.f},
                   {x + w * 0.50f, y + h - 0.5f}, col);
}

void drawFallbackActionVector(nxui::Renderer& r, int idx, float cx, float cy,
                              const nxui::Color& iconCol, const nxui::Color& circleBg) {
    switch (idx) {
        case 0: // Mis Cartuchos (XCI) — red circle with crisp Switch mark
            drawSwitchJoyConMark(r, cx, cy - 6.f, 24.f, nxui::Color::white(), iconCol);
            break;
        case 1: // Album (blue landscape photo frame)
            r.drawRoundedRectOutline({cx - 15.f, cy - 11.f, 30.f, 22.f}, iconCol, 3.5f, 2.5f);
            r.drawTriangle({cx - 11.f, cy + 8.f}, {cx - 2.f, cy - 2.f}, {cx + 5.f, cy + 8.f}, iconCol);
            r.drawTriangle({cx + 1.f, cy + 8.f}, {cx + 7.f, cy + 1.f}, {cx + 12.f, cy + 8.f}, iconCol);
            r.drawCircle({cx + 7.f, cy - 4.f}, 2.4f, iconCol, 10);
            break;
        case 2: // Controllers
            drawSwitchJoyConMark(r, cx, cy, 24.f, iconCol, circleBg);
            break;
        case 3: { // Settings gear
            r.drawCircle({cx, cy}, 11.f, iconCol, 24);
            r.drawCircle({cx, cy}, 5.8f, circleBg, 18);
            for (int k = 0; k < 8; ++k) {
                const float ang = k * (kPi * 0.25f);
                const float x0 = cx + std::cos(ang) * 9.5f;
                const float y0 = cy + std::sin(ang) * 9.5f;
                const float x1 = cx + std::cos(ang) * 14.8f;
                const float y1 = cy + std::sin(ang) * 14.8f;
                r.drawLine({x0, y0}, {x1, y1}, iconCol, 4.2f);
            }
            break;
        }
        case 4: { // Power symbol
            constexpr int segs = 22;
            const float a0 = -kPi * 0.28f;
            const float a1 = kPi * 1.28f;
            for (int s = 0; s < segs; ++s) {
                const float t0 = a0 + (a1 - a0) * (static_cast<float>(s) / segs);
                const float t1 = a0 + (a1 - a0) * (static_cast<float>(s + 1) / segs);
                r.drawLine({cx + std::cos(t0) * 12.f, cy + std::sin(t0) * 12.f},
                           {cx + std::cos(t1) * 12.f, cy + std::sin(t1) * 12.f},
                           iconCol, 3.0f);
            }
            r.drawLine({cx, cy - 15.f}, {cx, cy - 2.f}, iconCol, 3.2f);
            break;
        }
        default:
            break;
    }
}

} // namespace

void QLaunchHomeBackdrop::initResources(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    // Load transparent official-style Switch HOME circular icons shipped with SwitchU
    // (drawn untinted with Color::white() since they carry authentic Switch colors).
    tryLoadIcon(gpu, ren, m_actionIcons[1],
                "sdmc:/switch/SwitchU/icons/album.png",
                "romfs:/icons/album.png");
    tryLoadIcon(gpu, ren, m_actionIcons[2],
                "sdmc:/switch/SwitchU/icons/controller.png",
                "romfs:/icons/controller.png");
    tryLoadIcon(gpu, ren, m_actionIcons[3],
                "sdmc:/switch/SwitchU/icons/settings.png",
                "romfs:/icons/settings.png");
    tryLoadIcon(gpu, ren, m_actionIcons[4],
                "sdmc:/switch/SwitchU/icons/power.png",
                "romfs:/icons/power.png");
}

std::vector<QLaunchHomeBackdrop::LoadedActionIcon> QLaunchHomeBackdrop::readActionIconFiles() {
    struct Spec {
        int slot;
        const char* primary;
        const char* secondary;
    };
    static constexpr Spec kSpecs[] = {
        {1, "sdmc:/switch/SwitchU/icons/album.png",      "romfs:/icons/album.png"},
        {2, "sdmc:/switch/SwitchU/icons/controller.png", "romfs:/icons/controller.png"},
        {3, "sdmc:/switch/SwitchU/icons/settings.png",   "romfs:/icons/settings.png"},
        {4, "sdmc:/switch/SwitchU/icons/power.png",      "romfs:/icons/power.png"},
    };

    auto readFileBytes = [](const char* path, std::vector<std::uint8_t>& out) -> bool {
        if (!path || !path[0]) return false;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const auto sz = in.tellg();
        if (sz <= 16 || sz > (2 * 1024 * 1024)) return false;
        out.resize(static_cast<std::size_t>(sz));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(out.data()), sz)) {
            out.clear();
            return false;
        }
        return true;
    };

    std::vector<LoadedActionIcon> loaded;
    loaded.reserve(4);
    for (const auto& sp : kSpecs) {
        LoadedActionIcon item;
        item.slot = sp.slot;
        bool ok = readFileBytes(sp.primary, item.bytes);
#ifndef SWITCHU_MENU
        if (!ok) ok = readFileBytes(sp.secondary, item.bytes);
#endif
        if (ok && !item.bytes.empty()) {
            loaded.push_back(std::move(item));
        }
    }
    return loaded;
}

void QLaunchHomeBackdrop::uploadActionIcons(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                            const std::vector<LoadedActionIcon>& icons) {
    for (const auto& item : icons) {
        if (item.slot < 0 || item.slot >= kActionCount || item.bytes.empty()) continue;
        m_actionIcons[static_cast<std::size_t>(item.slot)].loadFromMemory(
            gpu, ren, item.bytes.data(), item.bytes.size(), 128);
    }
}

void QLaunchHomeBackdrop::clearResources() {
    for (auto& tex : m_actionIcons) {
        tex = nxui::Texture{};
    }
}

const char* QLaunchHomeBackdrop::actionLabel(int idx) {
    switch (idx) {
        case 0: return "Mis Cartuchos (XCI)";
        case 1: return "Album";
        case 2: return "Controles";
        case 3: return "Configuracion";
        case 4: return "Modo de espera";
        default: return "";
    }
}

bool QLaunchHomeBackdrop::hitTestProfile(float tx, float ty) {
    const float dx = tx - kProfileCx;
    const float dy = ty - kProfileCy;
    return (dx * dx + dy * dy) <= (kProfileR + 10.f) * (kProfileR + 10.f);
}

int QLaunchHomeBackdrop::hitTestActionCircle(float tx, float ty) {
    for (int i = 0; i < kActionCount; ++i) {
        const float cx = kActionStartX + i * kActionSpacing;
        const float dx = tx - cx;
        const float dy = ty - kActionY;
        if (dx * dx + dy * dy <= (kActionR + 8.f) * (kActionR + 8.f)) {
            return i;
        }
    }
    return -1;
}

bool QLaunchHomeBackdrop::hitTestSlotCartridge(float tx, float ty) {
    return slot_render::hitTestSlotCartridge(tx, ty);
}

int QLaunchHomeBackdrop::hitTestGameTile(float tx, float ty, int tileCount, float tileScroll) {
    if (tileCount <= 0) return -1;
    if (ty < kTileY - 8.f || ty > kTileY + kTileSize + 8.f) return -1;
    for (int i = 0; i < tileCount; ++i) {
        const float x = kTileX0 + (static_cast<float>(i) - tileScroll) * kTileStride;
        if (tx >= x && tx <= x + kTileSize) {
            return i;
        }
    }
    return -1;
}

nxui::Rect QLaunchHomeBackdrop::gameTileRect(int idx, float tileScroll) {
    const float x = kTileX0 + (static_cast<float>(idx) - tileScroll) * kTileStride;
    return {x, kTileY, kTileSize, kTileSize};
}

void QLaunchHomeBackdrop::drawTopBar(nxui::Renderer& r, nxui::Font* subFont,
                                     nxui::Font* badgeFont, const DrawParams& p) const {
    const nxui::Color ink = p.darkMode
        ? nxui::Color(0.95f, 0.96f, 0.98f, 1.f)
        : nxui::Color(0.18f, 0.19f, 0.21f, 1.f);
    const nxui::Color bg = p.darkMode
        ? nxui::Color(0.176f, 0.176f, 0.176f, 1.f)
        : nxui::Color(0.922f, 0.922f, 0.922f, 1.f);
    const nxui::Color accent = p.darkMode
        ? nxui::Color(0.06f, 0.85f, 0.82f, 1.f)
        : nxui::Color(0.00f, 0.72f, 0.85f, 1.f);

    // 1. Top-left circular user profile icon (matching Nintendo Switch HOME)
    const bool profileFocused = (!p.suppressBaseFocus && p.overlayAnim < 0.05f && p.focusZone == HomeFocusZone::Profile);
    if (profileFocused) {
        const float pulse = 0.5f + 0.5f * std::sin(p.nowSec * 5.2f);
        r.drawCircle({kProfileCx, kProfileCy}, kProfileR + 6.f,
                     accent.withAlpha(0.75f + 0.25f * pulse), 36);
    }
    r.drawCircle({kProfileCx, kProfileCy + 2.f}, kProfileR + 2.f,
                 nxui::Color(0.f, 0.f, 0.f, p.darkMode ? 0.30f : 0.14f), 32);
    r.drawCircle({kProfileCx, kProfileCy}, kProfileR + 2.5f,
                 p.darkMode ? nxui::Color(0.32f, 0.34f, 0.38f, 1.f) : nxui::Color(1.f, 1.f, 1.f, 0.96f), 32);

    const nxui::Rect avRect{kProfileCx - kProfileR, kProfileCy - kProfileR, kProfileR * 2.f, kProfileR * 2.f};
    if (p.userAvatar && p.userAvatar->valid()) {
        r.drawTextureRounded(p.userAvatar, avRect, kProfileR);
    } else {
        // Warm Switch-style avatar fallback
        r.drawCircle({kProfileCx, kProfileCy}, kProfileR, nxui::Color(0.96f, 0.82f, 0.34f, 1.f), 32);
        if (subFont) {
            std::string initial = p.userName.empty() ? "U" : p.userName.substr(0, 1);
            const nxui::Vec2 isz = subFont->measure(initial);
            r.drawText(initial, {kProfileCx - isz.x * 0.6f, kProfileCy - isz.y * 0.6f},
                       subFont, nxui::Color(0.22f, 0.18f, 0.10f, 1.f), 1.2f);
        }
    }

    if (profileFocused && subFont && !p.userName.empty()) {
        std::string label = "Pagina de " + p.userName;
        if (label.size() > 26) label = label.substr(0, 24) + "..";
        r.drawText(label, {kProfileCx + kProfileR + 14.f, kProfileCy - 10.f},
                   subFont, accent, 0.92f);
    }

    // 2. Top-center Switch status cluster: 24h Clock + Wi-Fi + Battery (+ %)
    // Horizontally centered along the top bar, vertically aligned with the profile avatar (y = 64).
    char timeBuf[16]{};
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d",
                  std::clamp(p.hour24, 0, 23), std::clamp(p.minute, 0, 59));

    constexpr float kStatusCy   = kProfileCy; // 64.f
    constexpr float kTimeScale  = 1.28f;
    constexpr float kPctScale   = 0.78f;
    constexpr float kGapTimeW   = 26.f;
    constexpr float kWifiSpanW  = 24.f;
    constexpr float kGapWifiBat = 26.f;
    constexpr float kBatTotalW  = 38.5f; // 34px body + 1px gap + 3.5px terminal nub
    constexpr float kGapBatPct  = 8.f;

    const nxui::Vec2 tsz = subFont ? subFont->measure(timeBuf) : nxui::Vec2{56.f, 20.f};
    const float timeW = tsz.x * kTimeScale;
    const float timeH = tsz.y * kTimeScale;

    char batTxt[12]{};
    const bool showPct = (badgeFont != nullptr && p.sysStatus.batteryPercent >= 0);
    nxui::Vec2 pctSz{};
    float pctW = 0.f;
    if (showPct) {
        std::snprintf(batTxt, sizeof(batTxt), "%d%%", p.sysStatus.batteryPercent);
        pctSz = badgeFont->measure(batTxt);
        pctW = pctSz.x * kPctScale;
    }

    const float clusterW = timeW + kGapTimeW + kWifiSpanW + kGapWifiBat + kBatTotalW
                         + (showPct ? (kGapBatPct + pctW) : 0.f);
    float curX = 640.f - clusterW * 0.5f;

    if (subFont) {
        r.drawText(timeBuf, {curX, kStatusCy - timeH * 0.5f}, subFont, ink, kTimeScale);
    }
    curX += timeW + kGapTimeW;

    const float wifiCx = curX + kWifiSpanW * 0.5f;
    const nxui::Color wifiDim = ink.withAlpha(0.22f);
    if (p.sysStatus.airplaneMode && !p.sysStatus.wifiConnected) {
        // Minimal airplane glyph
        r.drawLine({wifiCx - 8.f, kStatusCy}, {wifiCx + 8.f, kStatusCy}, ink, 2.5f);
        r.drawLine({wifiCx, kStatusCy - 9.f}, {wifiCx, kStatusCy + 9.f}, ink, 2.5f);
    } else {
        const int bars = p.sysStatus.wifiConnected ? std::max(1, p.sysStatus.wifiStrength) : 0;
        drawWifiArcs(r, wifiCx, kStatusCy + 8.f, bars, ink, wifiDim);
    }
    curX += kWifiSpanW + kGapWifiBat;

    drawBatteryGlyph(r, curX, kStatusCy - 9.f, p.sysStatus.batteryPercent, p.sysStatus.charging, ink, bg);
    curX += kBatTotalW;

    if (showPct) {
        r.drawText(batTxt, {curX + kGapBatPct, kStatusCy - pctSz.y * kPctScale * 0.5f},
                   badgeFont, ink.withAlpha(0.84f), kPctScale);
    }
}

void QLaunchHomeBackdrop::drawGameRow(nxui::Renderer& r, const std::vector<HomeTileEntry>& tiles,
                                      xciflow::CartridgeArtCache& artCache, nxui::Font* titleFont,
                                      nxui::Font* subFont, nxui::Font* badgeFont, const DrawParams& p) const {
    const nxui::Color emptyFill = p.darkMode
        ? nxui::Color(0.22f, 0.23f, 0.25f, 1.f)
        : nxui::Color(0.855f, 0.855f, 0.855f, 1.f);
    const nxui::Color emptyBorder = p.darkMode
        ? nxui::Color(0.28f, 0.29f, 0.32f, 0.75f)
        : nxui::Color(0.79f, 0.79f, 0.79f, 0.85f);
    const nxui::Color tileShadow = nxui::Color(0.f, 0.f, 0.f, p.darkMode ? 0.34f : 0.14f);
    const nxui::Color accent = p.darkMode
        ? nxui::Color(0.06f, 0.86f, 0.82f, 1.f)
        : nxui::Color(0.00f, 0.74f, 0.86f, 1.f);

    const int nReal = static_cast<int>(tiles.size());
    const int totalSlots = std::max(5, nReal + 1);
    const bool gamesFocused = (!p.suppressBaseFocus && p.overlayAnim < 0.05f && p.focusZone == HomeFocusZone::Games && nReal > 0);
    const int focusIdx = std::clamp(p.focusedTile, 0, std::max(0, nReal - 1));

    for (int i = 0; i < totalSlots; ++i) {
        const float x = kTileX0 + (static_cast<float>(i) - p.tileScroll) * kTileStride;
        if (x + kTileSize < -40.f || x > 1320.f) continue;

        const nxui::Rect rc{x, kTileY, kTileSize, kTileSize};
        if (i < nReal) {
            if (i == p.hiddenTileIndex) {
                // Tile is currently lifted off by the fullscreen Switch launch transition
                r.drawRoundedRect(rc, p.darkMode ? nxui::Color(0.12f, 0.125f, 0.135f, 0.55f)
                                                 : nxui::Color(0.82f, 0.83f, 0.85f, 0.55f), 3.f);
                continue;
            }
            const auto& entry = tiles[static_cast<std::size_t>(i)];
            const bool isFocused = gamesFocused && (i == focusIdx);

            // Soft classic drop shadow
            r.drawRoundedRect({rc.x, rc.y + 4.f, rc.width, rc.height}, tileShadow, 4.f);

            float fade = 1.f;
            const nxui::Texture* tex = artCache.find(entry.game.id, xciflow::ArtStyle::SquareIcon, p.nowSec, fade);
            if (tex && tex->valid()) {
                r.drawTextureRounded(tex, rc, 3.f, nxui::Color(1.f, 1.f, 1.f, std::max(0.25f, fade)));
            } else {
                r.drawRoundedRect(rc, p.darkMode ? nxui::Color(0.24f, 0.26f, 0.30f, 1.f)
                                                 : nxui::Color(0.80f, 0.82f, 0.85f, 1.f), 3.f);
                if (subFont) {
                    std::string shortName = entry.game.name.empty() ? "Software" : entry.game.name;
                    if (shortName.size() > 16) shortName = shortName.substr(0, 14) + "..";
                    const nxui::Vec2 sz = subFont->measure(shortName);
                    r.drawText(shortName,
                               {rc.x + (rc.width - sz.x * 0.85f) * 0.5f, rc.y + rc.height * 0.46f},
                               subFont,
                               p.darkMode ? nxui::Color(0.88f, 0.90f, 0.94f, 0.9f)
                                          : nxui::Color(0.22f, 0.24f, 0.28f, 0.9f),
                               0.85f);
                }
            }

            // Crisp hairline border around tile
            r.drawRoundedRectOutline(rc, p.darkMode ? nxui::Color(1.f, 1.f, 1.f, 0.08f)
                                                    : nxui::Color(0.f, 0.f, 0.f, 0.08f), 3.f, 1.f);

            // OpenPak + Pando dual-network player badge in upper-right corner of main Switch tile (always showing both networks, never total)
            cards::OnlineTitleCounts tileOnline{};
            bool hasTileOnline = false;
            if (p.onlinePlayers && !p.onlinePlayers->empty()) {
                const std::uint64_t nxTid = cards::nextendoTitleId(entry.game);
                if (nxTid != 0) {
                    cards::findOnlineCounts(*p.onlinePlayers, nxTid, tileOnline);
                    hasTileOnline = true;
                }
            }
            if (hasTileOnline && badgeFont) {
                const int opCnt = tileOnline.openpakCount();
                const int pnCnt = tileOnline.pandoCount();
                const std::string opTxt = (opCnt > 999) ? "OP 999+" : ("OP " + std::to_string(opCnt));
                const std::string pnTxt = (pnCnt > 999) ? "PN 999+" : ("PN " + std::to_string(pnCnt));
                constexpr float bsc = 0.56f;
                const nxui::Vec2 opSz = badgeFont->measure(opTxt);
                const nxui::Vec2 pnSz = badgeFont->measure(pnTxt);
                const float bh = 21.f;
                const float bw = std::min(rc.width - 12.f, 8.f + 7.f + 4.f + opSz.x * bsc + 9.f + 7.f + 4.f + pnSz.x * bsc + 8.f);
                const nxui::Rect bp{rc.x + rc.width - bw - 6.f, rc.y + 7.f, bw, bh};
                const bool anyActive = (opCnt > 0 || pnCnt > 0);
                r.drawRoundedRect({bp.x + 1.f, bp.y + 2.f, bp.width, bp.height},
                                  nxui::Color(0.f, 0.f, 0.f, 0.40f), bh * 0.5f);
                r.drawRoundedRect(bp, anyActive ? nxui::Color(0.04f, 0.16f, 0.12f, 0.90f)
                                                : nxui::Color(0.09f, 0.12f, 0.16f, 0.80f), bh * 0.5f);
                r.drawRoundedRectOutline(bp, anyActive ? nxui::Color(0.28f, 0.94f, 0.58f, 0.84f)
                                                       : nxui::Color(0.50f, 0.60f, 0.70f, 0.54f), bh * 0.5f, 1.1f);
                const float breathe = 0.5f + 0.5f * std::sin(p.nowSec * 3.0f);
                float dx = bp.x + 10.f;
                const float dy = bp.y + bh * 0.5f;
                if (opCnt > 0) {
                    r.drawCircle({dx, dy}, 3.1f + 1.8f * breathe,
                                 nxui::Color(0.22f, 0.98f, 0.56f, 0.28f * (1.f - breathe)), 14);
                    r.drawCircle({dx, dy}, 3.0f, nxui::Color(0.24f, 0.98f, 0.58f, 1.f), 14);
                } else {
                    r.drawCircle({dx, dy}, 2.7f, nxui::Color(0.52f, 0.62f, 0.72f, 0.85f), 12);
                }
                dx += 6.5f;
                r.drawText(opTxt, {dx, bp.y + (bh - opSz.y * bsc) * 0.5f - 0.5f},
                           badgeFont, nxui::Color(0.96f, 1.f, 0.98f, opCnt > 0 ? 1.f : 0.80f), bsc);
                dx += opSz.x * bsc + 9.5f;
                if (pnCnt > 0) {
                    r.drawCircle({dx, dy}, 3.1f + 1.8f * breathe,
                                 nxui::Color(0.24f, 0.82f, 1.f, 0.28f * (1.f - breathe)), 14);
                    r.drawCircle({dx, dy}, 3.0f, nxui::Color(0.26f, 0.84f, 1.f, 1.f), 14);
                } else {
                    r.drawCircle({dx, dy}, 2.7f, nxui::Color(0.52f, 0.62f, 0.72f, 0.85f), 12);
                }
                dx += 6.5f;
                r.drawText(pnTxt, {dx, bp.y + (bh - pnSz.y * bsc) * 0.5f - 0.5f},
                           badgeFont, nxui::Color(0.96f, 1.f, 0.98f, pnCnt > 0 ? 1.f : 0.80f), bsc);
            }

            // Mounted / Running micro status strip at bottom of tile when overlay is closed
            if (entry.isRunning) {
                const char* txt = "En ejecucion";
                constexpr float sc = 0.68f;
                const nxui::Vec2 sz = subFont ? subFont->measure(txt) : nxui::Vec2{88.f, 14.f};
                const float pw = sz.x * sc + 18.f;
                const nxui::Rect pill{rc.x + 8.f, rc.bottom() - 30.f, pw, 22.f};
                r.drawRoundedRect(pill, nxui::Color(0.05f, 0.62f, 0.32f, 0.92f), 11.f);
                if (subFont) {
                    r.drawText(txt, {pill.x + (pw - sz.x * sc) * 0.5f, pill.y + (22.f - sz.y * sc) * 0.5f},
                               subFont, nxui::Color::white(), sc);
                }
            } else if (entry.isMounted) {
                const char* txt = "Cartucho";
                constexpr float sc = 0.68f;
                const nxui::Vec2 sz = subFont ? subFont->measure(txt) : nxui::Vec2{64.f, 14.f};
                const float pw = sz.x * sc + 18.f;
                const nxui::Rect pill{rc.x + 8.f, rc.bottom() - 30.f, pw, 22.f};
                r.drawRoundedRect(pill, nxui::Color(0.08f, 0.52f, 0.92f, 0.92f), 11.f);
                if (subFont) {
                    r.drawText(txt, {pill.x + (pw - sz.x * sc) * 0.5f, pill.y + (22.f - sz.y * sc) * 0.5f},
                               subFont, nxui::Color::white(), sc);
                }
            }

            // Authentic Nintendo Switch animated cyan selection frame + floating game title above
            if (isFocused) {
                const float pulse = 0.5f + 0.5f * std::sin(p.nowSec * 5.2f);
                const nxui::Color outerCol(
                    accent.r * (0.88f + 0.12f * pulse),
                    std::min(1.f, accent.g + 0.14f * pulse),
                    std::min(1.f, accent.b + 0.10f * pulse),
                    1.f);
                r.drawRoundedRectOutline(rc.expanded(7.f), nxui::Color::white(), 6.f, 3.f);
                r.drawRoundedRectOutline(rc.expanded(10.f), outerCol, 8.f, 4.5f);

                if (titleFont && !entry.game.name.empty()) {
                    std::string display = entry.game.name;
                    if (display.size() > 38) display = display.substr(0, 36) + "..";
                    constexpr float tScale = 0.88f;
                    const nxui::Vec2 tsz = titleFont->measure(display);
                    const bool showCardIcon = entry.isMounted || entry.isXciShortcut;
                    const float iconPad = showCardIcon ? 24.f : 0.f;
                    const float totalW = iconPad + tsz.x * tScale;
                    const float maxRightX = p.showPersistentSlot ? 1014.f : 1236.f;
                    const float tx = std::clamp(rc.x + (rc.width - totalW) * 0.5f, 44.f,
                                                std::max(44.f, maxRightX - totalW));
                    const float ty = rc.y - 46.f;
                    if (showCardIcon) {
                        drawGamecardMiniIcon(r, tx, ty + 4.f, 20.f, accent);
                    }
                    r.drawText(display, {tx + iconPad, ty}, titleFont, accent, tScale);
                }

                // Compact OpenPak + Pando breakdown pill centered beneath the focused Switch tile
                if (hasTileOnline && badgeFont) {
                    const std::string onlineLbl = cards::formatOnlinePlayersLabel(tileOnline);
                    constexpr float osc = 0.64f;
                    const nxui::Vec2 osz = badgeFont->measure(onlineLbl);
                    const float oh = 22.f;
                    const float ow = std::min(360.f, 22.f + osz.x * osc + 12.f);
                    const float ox = std::clamp(rc.x + (rc.width - ow) * 0.5f, 24.f, 1256.f - ow);
                    const float oy = rc.bottom() + 9.f;
                    const bool active = tileOnline.anyActive();
                    const nxui::Rect opPill{ox, oy, ow, oh};
                    const nxui::Color fillCol = active
                        ? (p.darkMode ? nxui::Color(0.05f, 0.18f, 0.12f, 0.92f)
                                      : nxui::Color(0.06f, 0.36f, 0.22f, 0.92f))
                        : (p.darkMode ? nxui::Color(0.14f, 0.17f, 0.21f, 0.88f)
                                      : nxui::Color(0.24f, 0.28f, 0.33f, 0.86f));
                    const nxui::Color rimCol = active
                        ? nxui::Color(0.28f, 0.94f, 0.58f, 0.85f)
                        : nxui::Color(0.55f, 0.65f, 0.74f, 0.65f);
                    r.drawRoundedRect(opPill, fillCol, oh * 0.5f);
                    r.drawRoundedRectOutline(opPill, rimCol, oh * 0.5f, 1.15f);
                    const nxui::Vec2 dc{opPill.x + 11.f, opPill.y + oh * 0.5f};
                    r.drawCircle(dc, 3.2f, active ? nxui::Color(0.26f, 0.98f, 0.58f, 1.f)
                                                  : nxui::Color(0.62f, 0.76f, 0.86f, 0.9f), 14);
                    r.drawText(onlineLbl, {opPill.x + 19.f, opPill.y + (oh - osz.y * osc) * 0.5f - 0.5f},
                               badgeFont, nxui::Color(0.96f, 1.f, 0.98f, 1.f), osc);
                }
            }
        } else {
            // Classic empty Switch HOME square placeholder tile (visible on right side in reference image)
            r.drawRoundedRect(rc, emptyFill, 2.f);
            r.drawRoundedRectOutline(rc, emptyBorder, 2.f, 1.f);
        }
    }
}

void QLaunchHomeBackdrop::drawActionBar(nxui::Renderer& r, nxui::Font* subFont,
                                        nxui::Font* badgeFont, const DrawParams& p) const {
    const nxui::Color circleFill = p.darkMode
        ? nxui::Color(0.28f, 0.29f, 0.31f, 1.f)
        : nxui::Color(0.985f, 0.985f, 0.988f, 1.f);
    const nxui::Color circleShadow = nxui::Color(0.f, 0.f, 0.f, p.darkMode ? 0.30f : 0.12f);
    const nxui::Color accent = p.darkMode
        ? nxui::Color(0.06f, 0.86f, 0.82f, 1.f)
        : nxui::Color(0.00f, 0.64f, 0.72f, 1.f);

    const nxui::Color iconColors[kActionCount] = {
        nxui::Color(0.90f, 0.04f, 0.11f, 1.f), // 0: Red filled circle (Mis Cartuchos XCI)
        nxui::Color(0.14f, 0.48f, 0.88f, 1.f), // 1: Switch blue (Album)
        p.darkMode ? nxui::Color(0.82f, 0.84f, 0.88f, 1.f) : nxui::Color(0.32f, 0.33f, 0.36f, 1.f), // 2: Controllers
        p.darkMode ? nxui::Color(0.82f, 0.84f, 0.88f, 1.f) : nxui::Color(0.32f, 0.33f, 0.36f, 1.f), // 3: Settings
        p.darkMode ? nxui::Color(0.82f, 0.84f, 0.88f, 1.f) : nxui::Color(0.32f, 0.33f, 0.36f, 1.f), // 4: Power
    };

    const bool actionZoneActive = (!p.suppressBaseFocus && p.focusZone == HomeFocusZone::Actions);
    const int hlIdx = (p.overlayAnim > 0.05f) ? 0 : std::clamp(p.focusedAction, 0, kActionCount - 1);

    for (int i = 0; i < kActionCount; ++i) {
        const float cx = kActionStartX + i * kActionSpacing;
        const bool isHighlighted = (p.overlayAnim > 0.05f) ? (i == 0 && !p.suppressBaseFocus) : (actionZoneActive && i == hlIdx);

        // Soft drop shadow
        r.drawCircle({cx, kActionY + 3.f}, kActionR, circleShadow, 40);

        if (isHighlighted) {
            const float pulse = (p.overlayAnim > 0.05f) ? 0.5f : (0.5f + 0.5f * std::sin(p.nowSec * 5.2f));
            const nxui::Color ringCol = (i == 0 && p.overlayAnim > 0.05f)
                ? nxui::Color(0.10f, 0.72f, 0.78f, 0.85f)
                : nxui::Color(accent.r, std::min(1.f, accent.g + 0.14f * pulse),
                              std::min(1.f, accent.b + 0.10f * pulse), 0.96f);
            r.drawCircle({cx, kActionY}, kActionR + 5.5f, ringCol, 44);
            r.drawCircle({cx, kActionY}, kActionR + 1.5f,
                         p.darkMode ? nxui::Color(0.18f, 0.19f, 0.21f, 1.f) : nxui::Color::white(), 44);
        }

        const nxui::Color bgCol = (i == 0) ? iconColors[0] : circleFill;
        r.drawCircle({cx, kActionY}, kActionR, bgCol, 44);

        if (i == 0) {
            // Iconic red circle matching the left-most circle in the reference image
            drawSwitchJoyConMark(r, cx, kActionY - 7.f, 24.f, nxui::Color::white(), iconColors[0]);
            if (badgeFont) {
                const char* tag = "XCI";
                constexpr float sc = 0.62f;
                const nxui::Vec2 sz = badgeFont->measure(tag);
                r.drawText(tag, {cx - sz.x * sc * 0.5f, kActionY + 12.f}, badgeFont,
                           nxui::Color(1.f, 1.f, 1.f, 0.96f), sc);
            }
        } else if (m_actionIcons[static_cast<std::size_t>(i)].valid()) {
            constexpr float iconSz = 42.f;
            const nxui::Rect dst{cx - iconSz * 0.5f, kActionY - iconSz * 0.5f, iconSz, iconSz};
            // Icons carry their authentic Switch HOME colors; draw cleanly untinted.
            r.drawTexture(&m_actionIcons[static_cast<std::size_t>(i)], dst, nxui::Color::white());
        } else {
            drawFallbackActionVector(r, i, cx, kActionY, iconColors[i], bgCol);
        }

        // Classic teal caption beneath the focused circle (matching "Nintendo Switch Online" position in reference)
        if (isHighlighted && subFont) {
            const char* lbl = actionLabel(i);
            constexpr float sc = 0.96f;
            const nxui::Vec2 sz = subFont->measure(lbl);
            const float lx = std::clamp(cx - sz.x * sc * 0.5f, 36.f, 1244.f - sz.x * sc);
            r.drawText(lbl, {lx, kActionY + kActionR + 14.f}, subFont, accent, sc);
        }
    }
}

void QLaunchHomeBackdrop::drawBottomBar(nxui::Renderer& r, nxui::Font* subFont,
                                        nxui::Font* badgeFont, const DrawParams& p) const {
    const nxui::Color ink = p.darkMode
        ? nxui::Color(0.92f, 0.93f, 0.96f, 1.f)
        : nxui::Color(0.18f, 0.19f, 0.21f, 1.f);
    const nxui::Color bg = p.darkMode
        ? nxui::Color(0.176f, 0.176f, 0.176f, 1.f)
        : nxui::Color(0.922f, 0.922f, 0.922f, 1.f);
    const nxui::Color lineCol = p.darkMode
        ? nxui::Color(1.f, 1.f, 1.f, 0.24f)
        : nxui::Color(0.15f, 0.16f, 0.18f, 0.42f);

    // Classic horizontal divider line
    r.drawRect({32.f, 648.f, 1216.f, 1.5f}, lineCol);

    // Left handheld icon
    drawHandheldIcon(r, 56.f, 670.f, ink, bg);

    // Right classic prompts
    if (subFont && badgeFont) {
        const float cy = 684.f;
        const float txtY = 674.f;
        if (p.showBaseControlHints && p.overlayAnim < 0.08f) {
            // When overlay is closed: authentic Switch prompts (with X Cerrar + A Continuar when focused app is running)
            float rx = 1222.f;

            const char* aLabel = p.focusedTileIsRunning ? "Continuar" : "OK";
            const nxui::Vec2 aSz = subFont->measure(aLabel);
            rx -= aSz.x * 0.92f;
            r.drawText(aLabel, {rx, txtY}, subFont, ink, 0.92f);
            rx -= 20.f;
            drawButtonBadge(r, rx, cy, 11.5f, "A", badgeFont, ink, bg);
            rx -= 32.f;

            if (p.focusedTileIsRunning) {
                const char* xLabel = "Cerrar programa";
                const nxui::Vec2 xSz = subFont->measure(xLabel);
                rx -= xSz.x * 0.90f;
                r.drawText(xLabel, {rx, txtY + 0.5f}, subFont, ink, 0.90f);
                rx -= 20.f;
                drawButtonBadge(r, rx, cy, 11.5f, "X", badgeFont, ink, bg);
                rx -= 32.f;
            }

            const nxui::Vec2 menuSz = subFont->measure("Menu");
            rx -= menuSz.x * 0.88f;
            r.drawText("Menu", {rx, txtY + 0.5f}, subFont, ink.withAlpha(0.85f), 0.88f);
            rx -= 20.f;
            drawButtonBadge(r, rx, cy, 11.5f, "+", badgeFont, ink.withAlpha(0.85f), bg);
            rx -= 32.f;

            const nxui::Vec2 cartSz = subFont->measure("Mis Cartuchos");
            rx -= cartSz.x * 0.90f;
            r.drawText("Mis Cartuchos", {rx, txtY + 0.5f}, subFont, ink, 0.90f);
            rx -= 20.f;
            drawButtonBadge(r, rx, cy, 11.5f, "Y", badgeFont, nxui::Color(0.90f, 0.06f, 0.14f, 1.f),
                            nxui::Color::white());
        } else {
            // Matching reference image right prompt: (A) OK
            drawButtonBadge(r, 1150.f, cy, 12.f, "A", badgeFont, ink, bg);
            r.drawText("OK", {1172.f, txtY}, subFont, ink, 0.96f);
        }
    }
}

void QLaunchHomeBackdrop::draw(nxui::Renderer& r,
                               const std::vector<HomeTileEntry>& tiles,
                               xciflow::CartridgeArtCache& artCache,
                               nxui::Font* titleFont,
                               nxui::Font* subFont,
                               nxui::Font* badgeFont,
                               const DrawParams& params) const {
    const nxui::Color bgColor = params.darkMode
        ? nxui::Color(0.176f, 0.176f, 0.176f, 1.f)
        : nxui::Color(0.922f, 0.922f, 0.922f, 1.f);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, bgColor);

    drawTopBar(r, subFont, badgeFont, params);
    drawGameRow(r, tiles, artCache, titleFont, subFont, badgeFont, params);
    drawActionBar(r, subFont, badgeFont, params);
    drawBottomBar(r, subFont, badgeFont, params);

    // Persistent top-right virtual gamecard slot + 180°-rotated half-inserted cartridge
    // (strictly hidden when no cartridge is mounted, matching the clean official HOME Menu)
    if (params.showPersistentSlot && params.mountedCartArtId != 0) {
        slot_render::drawSlotBack(r, slot_render::kSlotX, slot_render::kSlotY, 1.f, params.darkMode);
        slot_render::drawCartridgeQuad(r, artCache, params.mountedCartArtId,
                                       slot_render::kSlotX, slot_render::kSlotHalfInsertedY,
                                       -180.f, slot_render::kSlotCartScale,
                                       1.f, 0.f,
                                       /*useTopClip=*/true, slot_render::kSlotY,
                                       params.nowSec);
        slot_render::drawSlotFrontLip(r, slot_render::kSlotX, slot_render::kSlotY,
                                      1.f, 0.f, 0.f, 0.f, false, params.darkMode, params.nowSec);
        if (params.insertedBubbleAlpha > 0.005f && params.overlayAnim < 0.08f) {
            slot_render::drawInsertedBubble(r, subFont, params.mountedCartName,
                                            slot_render::kSlotX, slot_render::kSlotY,
                                            params.insertedBubbleAlpha, params.darkMode);
        }
    }
}

} // namespace qlaunchmod
