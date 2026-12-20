#include "WiiChannelView.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace xciflow {
namespace {

constexpr const char* kWiiTabLabels[TopCategoryBar::kTabCount] = {
    "Cartuchos",
    "Apps instaladas",
    "Apps NRO",
};

inline float lerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f)
        ? (4.f * t * t * t)
        : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline float smoothRange(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline nxui::Color withAlpha(const nxui::Color& c, float a) {
    return nxui::Color(c.r, c.g, c.b, c.a * std::clamp(a, 0.f, 1.f));
}

void popUtf8Char(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0u) != 0x80u) break;
    }
}

std::string fitTextWidth(const std::string& raw, nxui::Font* font, float scale, float maxW) {
    if (!font || raw.empty() || maxW <= 16.f) return raw;
    if (font->measure(raw).x * scale <= maxW) return raw;
    std::string out = raw;
    while (out.size() > 4 && font->measure(out + "...").x * scale > maxW) {
        popUtf8Char(out);
    }
    return out + "...";
}

std::string normalizeVer(const std::string& raw) {
    std::size_t s = 0;
    while (s < raw.size() && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
    std::size_t e = raw.size();
    while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    if (e <= s) return {};
    std::string trimmed = raw.substr(s, e - s);
    if (trimmed[0] == 'v' || trimmed[0] == 'V') {
        trimmed[0] = 'v';
        return trimmed;
    }
    return "v" + trimmed;
}

std::string formatSizeTag(std::uint64_t bytes) {
    char buf[32]{};
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    if (bytes >= static_cast<std::uint64_t>(kGiB)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / kGiB);
    } else {
        double mb = static_cast<double>(bytes) / kMiB;
        if (mb < 1.0 && bytes > 0) mb = 1.0;
        std::snprintf(buf, sizeof(buf), "%.0f MB", mb);
    }
    return buf;
}

std::string formatShortStorage(std::uint64_t usedBytes, std::uint64_t totalBytes) {
    char buf[32]{};
    constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (totalBytes >= kGiB) {
        unsigned long long tot = static_cast<unsigned long long>((totalBytes + kGiB / 2ULL) / kGiB);
        unsigned long long usd = static_cast<unsigned long long>((usedBytes + kGiB / 2ULL) / kGiB);
        if (tot == 0) tot = 1;
        if (usd > tot) usd = tot;
        std::snprintf(buf, sizeof(buf), "%llu/%lluG", usd, tot);
    } else {
        unsigned long long tot = static_cast<unsigned long long>((totalBytes + kMiB / 2ULL) / kMiB);
        unsigned long long usd = static_cast<unsigned long long>((usedBytes + kMiB / 2ULL) / kMiB);
        if (tot == 0) tot = 1;
        if (usd > tot) usd = tot;
        std::snprintf(buf, sizeof(buf), "%llu/%lluM", usd, tot);
    }
    return buf;
}

std::string formatTitleIdWatermark(const cards::Game& g) {
    const std::uint64_t tid = g.isXci() ? g.xciTitleId : (!g.homebrew ? g.id : 0ULL);
    if (tid != 0 && (tid >> 56) < 0xFDULL) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(tid));
        return buf;
    }
    return g.homebrew ? "HOMEBREW NRO" : "XCI FLOW";
}

void drawTextureAspectFillRounded(nxui::Renderer& r, const nxui::Texture* tex,
                                  const nxui::Rect& dst, float radius,
                                  const nxui::Color& tint) {
    if (!tex || !tex->valid() || dst.width <= 1.f || dst.height <= 1.f) return;
    const float tw = static_cast<float>(tex->width());
    const float th = static_cast<float>(tex->height());
    if (tw <= 0.f || th <= 0.f) return;
    const float scale = std::max(dst.width / tw, dst.height / th);
    const float sw = dst.width / scale;
    const float sh = dst.height / scale;
    const float sx = std::max(0.f, (tw - sw) * 0.5f);
    const float sy = std::max(0.f, (th - sh) * 0.5f);
    r.drawTextureSubRounded(tex, {sx, sy, sw, sh}, dst, radius, tint);
}

void drawWifiArcLight(nxui::Renderer& r, float cx, float cy, float radius, float thickness, const nxui::Color& col) {
    constexpr int kSegs = 8;
    constexpr float kDegToRad = 3.14159265f / 180.f;
    constexpr float kStart = -135.f * kDegToRad;
    constexpr float kEnd = -45.f * kDegToRad;
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = kStart + (kEnd - kStart) * (static_cast<float>(i) / kSegs);
        const float a1 = kStart + (kEnd - kStart) * (static_cast<float>(i + 1) / kSegs);
        r.drawLine({cx + std::cos(a0) * radius, cy + std::sin(a0) * radius},
                   {cx + std::cos(a1) * radius, cy + std::sin(a1) * radius},
                   col, thickness);
    }
}

void drawWiiWifiIcon(nxui::Renderer& r, float cx, float cy,
                     const TopCategoryBar::SystemStatus& sys, float alpha) {
    const nxui::Color onCol(0.08f, 0.56f, 0.86f, 0.96f * alpha);
    const nxui::Color dimCol(0.45f, 0.53f, 0.62f, 0.32f * alpha);
    const nxui::Color darkCol(0.24f, 0.31f, 0.40f, 0.92f * alpha);

    if (sys.airplaneMode) {
        r.drawLine({cx - 7.f, cy}, {cx + 7.f, cy}, darkCol, 2.0f);
        r.drawTriangle({cx + 2.f, cy}, {cx - 2.f, cy - 6.5f}, {cx - 0.5f, cy}, darkCol);
        r.drawTriangle({cx + 2.f, cy}, {cx - 2.f, cy + 6.5f}, {cx - 0.5f, cy}, darkCol);
        return;
    }
    if (sys.wifiConnected && sys.isEthernet) {
        r.drawRoundedRectOutline({cx - 6.5f, cy - 5.5f, 13.f, 8.5f}, onCol, 2.f, 1.5f);
        r.drawLine({cx, cy + 3.f}, {cx, cy + 6.5f}, onCol, 1.6f);
        r.drawLine({cx - 5.f, cy + 6.5f}, {cx + 5.f, cy + 6.5f}, onCol, 1.6f);
        return;
    }

    const float originY = cy + 5.5f;
    static constexpr float kRadii[3] = {4.8f, 8.2f, 11.6f};
    if (sys.wifiConnected) {
        const int bars = std::clamp(sys.wifiStrength, 1, 3);
        r.drawCircle({cx, originY}, 1.5f, onCol, 10);
        for (int i = 0; i < 3; ++i) {
            drawWifiArcLight(r, cx, originY, kRadii[i], 1.6f, (i < bars) ? onCol : dimCol);
        }
    } else {
        r.drawCircle({cx, originY}, 1.5f, dimCol, 10);
        for (int i = 0; i < 3; ++i) {
            drawWifiArcLight(r, cx, originY, kRadii[i], 1.5f, dimCol);
        }
        r.drawLine({cx - 6.5f, cy + 5.5f}, {cx + 6.5f, cy - 5.5f}, darkCol, 1.6f);
    }
}

void drawWiiBatteryIcon(nxui::Renderer& r, float x0, float cy, int percent, bool charging, float alpha) {
    constexpr float bw = 22.f;
    constexpr float bh = 12.f;
    const float y0 = cy - bh * 0.5f;
    const nxui::Color borderCol(0.24f, 0.32f, 0.42f, 0.92f * alpha);

    r.drawRoundedRectOutline({x0, y0, bw, bh}, borderCol, 2.5f, 1.5f);
    r.drawRoundedRect({x0 + bw + 0.5f, cy - 2.5f, 2.2f, 5.f}, borderCol, 1.f);

    if (percent >= 0) {
        const float frac = std::clamp(static_cast<float>(percent) / 100.f, 0.f, 1.f);
        const float fw = (bw - 4.5f) * frac;
        if (fw >= 1.f) {
            nxui::Color fillCol(0.14f, 0.62f, 0.90f, 0.96f * alpha);
            if (charging) fillCol = nxui::Color(0.14f, 0.76f, 0.44f, 0.98f * alpha);
            else if (percent <= 15) fillCol = nxui::Color(0.92f, 0.24f, 0.24f, 0.98f * alpha);
            r.drawRoundedRect({x0 + 2.2f, cy - 3.6f, fw, 7.2f}, fillCol, 1.2f);
        }
    }
}

void drawChevronArrow(nxui::Renderer& r, float cx, float cy, float size, bool left,
                      const nxui::Color& col, float thick) {
    const float dir = left ? -1.f : 1.f;
    const float dx = size * 0.55f * dir;
    const float dy = size;
    r.drawLine({cx - dx, cy - dy}, {cx + dx, cy}, col, thick);
    r.drawLine({cx - dx, cy + dy}, {cx + dx, cy}, col, thick);
    r.drawCircle({cx + dx, cy}, thick * 0.48f, col, 10);
}

void drawGlossyWiiPill(nxui::Renderer& r, const nxui::Rect& rect, bool primaryCyan,
                       bool pressed, float pulse, float alpha) {
    const float rad = rect.height * 0.5f;

    // Soft outer shadow + pulsing Wii cyan halo
    r.drawRoundedRect({rect.x, rect.y + 4.f, rect.width, rect.height},
                      nxui::Color(0.14f, 0.22f, 0.34f, 0.20f * alpha), rad);
    if (primaryCyan) {
        r.drawRoundedRect({rect.x - 6.f, rect.y - 6.f, rect.width + 12.f, rect.height + 12.f},
                          nxui::Color(0.08f, 0.72f, 1.0f, (pressed ? 0.34f : 0.22f) * pulse * alpha), rad + 6.f);
        r.drawRoundedRect({rect.x - 2.5f, rect.y - 2.5f, rect.width + 5.f, rect.height + 5.f},
                          nxui::Color(0.24f, 0.84f, 1.0f, (pressed ? 0.45f : 0.32f) * pulse * alpha), rad + 2.5f);
    }

    // Main pill body
    const nxui::Color bodyCol = primaryCyan
        ? (pressed ? nxui::Color(0.05f, 0.54f, 0.86f, 0.98f * alpha)
                   : nxui::Color(0.08f, 0.65f, 0.96f, 0.98f * alpha))
        : (pressed ? nxui::Color(0.84f, 0.90f, 0.96f, 0.98f * alpha)
                   : nxui::Color(0.95f, 0.97f, 0.99f, 0.98f * alpha));
    r.drawRoundedRect(rect, bodyCol, rad);

    // Classic Wii upper half glossy glass highlight
    const nxui::Rect gloss{rect.x + 8.f, rect.y + 3.f, std::max(0.f, rect.width - 16.f), rect.height * 0.44f};
    if (gloss.width > 8.f) {
        r.drawRoundedRect(gloss,
                          primaryCyan ? nxui::Color(1.f, 1.f, 1.f, 0.26f * alpha)
                                      : nxui::Color(1.f, 1.f, 1.f, 0.78f * alpha),
                          gloss.height * 0.5f);
    }

    // Metallic cyan/silver border
    const nxui::Color rimCol = primaryCyan
        ? nxui::Color(0.56f, 0.93f, 1.0f, 0.96f * alpha)
        : nxui::Color(0.32f, 0.68f, 0.90f, 0.86f * alpha);
    r.drawRoundedRectOutline(rect, rimCol, rad, primaryCyan ? 2.6f : 2.2f);
}

void drawMetadataPillRow(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                         float centerX, float y, float maxWidth,
                         const cards::Game& item, Category category,
                         bool isMounted, bool isRunning,
                         bool hasNextendo, int nextendoPlayers,
                         float alpha) {
    if (!subFont || alpha <= 0.01f) return;
    nxui::Font* boldFont = tabFont ? tabFont : subFont;

    const std::string verTag = normalizeVer(
        (category == Category::Cartridges && item.version.empty()) ? "v1.0.0" : item.version);
    const bool showVer = !verTag.empty();
    const bool hasUpdAlert = showVer && item.xciHasAvailableUpdate && !item.xciLatestVersion.empty();
    const bool showDlc = (category == Category::Cartridges) && item.xciHasDlc;
    const bool showSize = (item.xciSizeBytes > 0);
    const bool showInserted = (category == Category::Cartridges) && isMounted;
    const bool showRunning = (category == Category::InstalledApps) && isRunning;
    const bool showNx = hasNextendo && nextendoPlayers >= 0;

    if (!showVer && !showDlc && !showSize && !showInserted && !showRunning && !showNx) return;

    struct PillSpec {
        std::string text;
        nxui::Color bg;
        nxui::Color border;
        nxui::Color fg;
        bool hasDot = false;
        nxui::Color dotCol{};
        float width = 0.f;
    };

    std::vector<PillSpec> pills;
    pills.reserve(5);

    const float textScale = 0.72f;
    const float pillH = 26.f;
    const float pillR = pillH * 0.5f;
    const float gap = 8.f;

    if (showVer) {
        PillSpec p;
        const std::string base = (category == Category::AppletNro) ? verTag : ("Update " + verTag);
        if (hasUpdAlert) {
            p.text = "! " + base + " -> " + item.xciLatestVersion;
            p.bg = nxui::Color(1.0f, 0.94f, 0.80f, 0.98f * alpha);
            p.border = nxui::Color(0.92f, 0.62f, 0.14f, 0.95f * alpha);
            p.fg = nxui::Color(0.58f, 0.34f, 0.04f, alpha);
        } else {
            p.text = base;
            p.bg = nxui::Color(0.90f, 0.93f, 0.97f, 0.98f * alpha);
            p.border = nxui::Color(0.68f, 0.75f, 0.84f, 0.92f * alpha);
            p.fg = nxui::Color(0.22f, 0.29f, 0.38f, alpha);
        }
        p.width = subFont->measure(p.text).x * textScale + 22.f;
        pills.push_back(std::move(p));
    }

    if (showDlc) {
        PillSpec p;
        p.text = "DLC";
        p.bg = nxui::Color(0.08f, 0.66f, 0.96f, 0.96f * alpha);
        p.border = nxui::Color(0.38f, 0.85f, 1.0f, 0.95f * alpha);
        p.fg = nxui::Color(1.f, 1.f, 1.f, alpha);
        p.width = boldFont->measure(p.text).x * 0.66f + 22.f;
        pills.push_back(std::move(p));
    }

    if (showSize) {
        PillSpec p;
        p.text = formatSizeTag(item.xciSizeBytes);
        p.bg = nxui::Color(0.86f, 0.95f, 1.0f, 0.98f * alpha);
        p.border = nxui::Color(0.26f, 0.72f, 0.96f, 0.92f * alpha);
        p.fg = nxui::Color(0.04f, 0.42f, 0.68f, alpha);
        p.width = boldFont->measure(p.text).x * 0.66f + 22.f;
        pills.push_back(std::move(p));
    }

    if (showInserted) {
        PillSpec p;
        p.text = "INSERTADO";
        p.bg = nxui::Color(0.05f, 0.60f, 0.90f, 0.98f * alpha);
        p.border = nxui::Color(0.45f, 0.88f, 1.0f, 0.98f * alpha);
        p.fg = nxui::Color(1.f, 1.f, 1.f, alpha);
        p.hasDot = true;
        p.dotCol = nxui::Color(0.68f, 0.98f, 1.0f, alpha);
        p.width = boldFont->measure(p.text).x * 0.64f + 32.f;
        pills.push_back(std::move(p));
    } else if (showRunning) {
        PillSpec p;
        p.text = "En ejecución";
        p.bg = nxui::Color(0.10f, 0.72f, 0.40f, 0.96f * alpha);
        p.border = nxui::Color(0.44f, 0.92f, 0.64f, 0.96f * alpha);
        p.fg = nxui::Color(1.f, 1.f, 1.f, alpha);
        p.hasDot = true;
        p.dotCol = nxui::Color(0.82f, 1.0f, 0.88f, alpha);
        p.width = subFont->measure(p.text).x * textScale + 30.f;
        pills.push_back(std::move(p));
    }

    if (showNx && nextendoPlayers > 0) {
        PillSpec p;
        p.text = std::to_string(nextendoPlayers) + " online";
        p.bg = nxui::Color(0.86f, 0.97f, 0.91f, 0.98f * alpha);
        p.border = nxui::Color(0.22f, 0.78f, 0.46f, 0.92f * alpha);
        p.fg = nxui::Color(0.08f, 0.46f, 0.24f, alpha);
        p.hasDot = true;
        p.dotCol = nxui::Color(0.16f, 0.82f, 0.44f, alpha);
        p.width = subFont->measure(p.text).x * textScale + 28.f;
        pills.push_back(std::move(p));
    }

    float totalW = 0.f;
    for (std::size_t i = 0; i < pills.size(); ++i) {
        totalW += pills[i].width;
        if (i + 1 < pills.size()) totalW += gap;
    }

    // Drop trailing optional pills only if width exceeds maxWidth
    while (pills.size() > 1 && totalW > maxWidth) {
        totalW -= pills.back().width + gap;
        pills.pop_back();
    }

    float cx = centerX - totalW * 0.5f;
    for (const auto& p : pills) {
        const nxui::Rect rc{cx, y, p.width, pillH};
        r.drawRoundedRect(rc, p.bg, pillR);
        r.drawRoundedRectOutline(rc, p.border, pillR, 1.3f);

        const nxui::Vec2 tsz = subFont->measure(p.text);
        const float txScale = textScale;
        if (p.hasDot) {
            constexpr float dotR = 3.5f;
            const float innerW = dotR * 2.f + 6.f + tsz.x * txScale;
            const float x0 = rc.x + (rc.width - innerW) * 0.5f;
            r.drawCircle({x0 + dotR, rc.y + pillH * 0.5f}, dotR, p.dotCol, 12);
            r.drawText(p.text, {x0 + dotR * 2.f + 6.f, rc.y + (pillH - tsz.y * txScale) * 0.5f},
                       subFont, p.fg, txScale);
        } else {
            r.drawText(p.text, {rc.x + (rc.width - tsz.x * txScale) * 0.5f,
                                rc.y + (pillH - tsz.y * txScale) * 0.5f},
                       subFont, p.fg, txScale);
        }
        cx += p.width + gap;
    }
}

} // namespace

// ===========================================================================
// GPU Pre-baked Backdrop Textures (1 quad = 60 FPS locked)
// ===========================================================================

void WiiChannelView::initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    if (!m_menuBgTex.valid()) {
        // 16x720 Wii Menu light minimalist vertical gradient + subtle horizontal scanlines (~46 KB VRAM)
        constexpr int W = 16;
        constexpr int H = 720;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(W) * H * 4, 255);
        for (int y = 0; y < H; ++y) {
            const float vt = static_cast<float>(y) / static_cast<float>(H - 1);
            // Soft clean pearl-white top fading to cool Wii mist-gray
            float r = lerpF(248.f, 229.f, vt);
            float g = lerpF(250.f, 234.f, vt);
            float b = lerpF(253.f, 241.f, vt);
            // Iconic subtle horizontal Wii scanlines (every 6 px)
            const int mod = y % 6;
            if (mod == 0 || mod == 1) {
                r -= 5.5f;
                g -= 5.0f;
                b -= 4.5f;
            }
            const auto cr = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(r)), 0, 255));
            const auto cg = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(g)), 0, 255));
            const auto cb = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(b)), 0, 255));
            for (int x = 0; x < W; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 4;
                px[idx + 0] = cr;
                px[idx + 1] = cg;
                px[idx + 2] = cb;
                px[idx + 3] = 255;
            }
        }
        m_menuBgTex.loadFromPixels(gpu, ren, px.data(), W, H);
    }

    if (!m_channelBgTex.valid()) {
        // 16x720 crisp white-to-pearl Wii Channel backdrop with ultra-subtle horizontal scanlines (~46 KB VRAM)
        constexpr int W = 16;
        constexpr int H = 720;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(W) * H * 4, 255);
        for (int y = 0; y < H; ++y) {
            const float vt = static_cast<float>(y) / static_cast<float>(H - 1);
            float r = lerpF(252.f, 238.f, vt);
            float g = lerpF(253.f, 243.f, vt);
            float b = lerpF(255.f, 249.f, vt);
            if ((y % 8) == 0) {
                r -= 4.5f;
                g -= 4.0f;
                b -= 3.5f;
            }
            const auto cr = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(r)), 0, 255));
            const auto cg = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(g)), 0, 255));
            const auto cb = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(b)), 0, 255));
            for (int x = 0; x < W; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 4;
                px[idx + 0] = cr;
                px[idx + 1] = cg;
                px[idx + 2] = cb;
                px[idx + 3] = 255;
            }
        }
        m_channelBgTex.loadFromPixels(gpu, ren, px.data(), W, H);
    }
}

void WiiChannelView::clearGpuResources() {
    m_menuBgTex = nxui::Texture{};
    m_channelBgTex = nxui::Texture{};
}

// ===========================================================================
// Grid Dimensions, Zoom & Exact Cell Geometry
// ===========================================================================

void WiiChannelView::setZoomLevel(int level) {
    m_zoomLevel = std::clamp(level, 0, 2);
}

bool WiiChannelView::stepZoom(int delta) {
    const int next = std::clamp(m_zoomLevel + delta, 0, 2);
    if (next == m_zoomLevel) return false;
    m_zoomLevel = next;
    return true;
}

int WiiChannelView::gridCols() const {
    if (m_zoomLevel == 0) return 5;
    if (m_zoomLevel == 2) return 3;
    return 4; // Default: iconic 4x3 Wii Menu
}

int WiiChannelView::gridRows() const {
    if (m_zoomLevel == 2) return 2;
    return 3; // Default 4x3 (and compact 5x3)
}

int WiiChannelView::totalPages(int itemCount) const {
    const int perPage = std::max(1, channelsPerPage());
    if (itemCount <= 0) return 1;
    return (itemCount + perPage - 1) / perPage;
}

int WiiChannelView::pageForIndex(int itemIdx) const {
    const int perPage = std::max(1, channelsPerPage());
    if (itemIdx <= 0) return 0;
    return itemIdx / perPage;
}

nxui::Rect WiiChannelView::computeCellRect(int slotInPage) const {
    const int cols = gridCols();
    const int rows = gridRows();
    const int clampedSlot = std::clamp(slotInPage, 0, cols * rows - 1);
    const int col = clampedSlot % cols;
    const int row = clampedSlot / cols;

    // Viewport cleanly framed between top bar (y=84) and bottom curved Wii tray (y=582)
    constexpr float areaX = 82.f;
    constexpr float areaY = 98.f;
    constexpr float areaW = 1116.f;
    constexpr float areaH = 472.f;

    float gapX = 22.f;
    float gapY = 18.f;
    float maxCellH = 148.f;
    if (m_zoomLevel == 0) {
        gapX = 16.f;
        gapY = 18.f;
        maxCellH = 124.f;
    } else if (m_zoomLevel == 2) {
        gapX = 28.f;
        gapY = 24.f;
        maxCellH = 202.f;
    }

    const float cellW = (areaW - gapX * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    const float rawCellH = (areaH - gapY * static_cast<float>(rows - 1)) / static_cast<float>(rows);
    const float cellH = std::min(rawCellH, maxCellH);

    const float usedH = cellH * static_cast<float>(rows) + gapY * static_cast<float>(rows - 1);
    const float startY = areaY + (areaH - usedH) * 0.5f;

    return nxui::Rect{
        areaX + static_cast<float>(col) * (cellW + gapX),
        startY + static_cast<float>(row) * (cellH + gapY),
        cellW,
        cellH,
    };
}

nxui::Rect WiiChannelView::computeCellRectForIndex(int itemIdx) const {
    const int perPage = std::max(1, channelsPerPage());
    const int slot = (itemIdx >= 0) ? (itemIdx % perPage) : 0;
    return computeCellRect(slot);
}

// ===========================================================================
// Selection, Page Flip & Channel Open/Close Lifecycle
// ===========================================================================

void WiiChannelView::syncSelection(int selectedIndex, int itemCount, bool animatePage) {
    const int maxPage = std::max(0, totalPages(itemCount) - 1);
    const int targetPage = std::clamp(pageForIndex(selectedIndex), 0, maxPage);

    if (targetPage != m_currentPage) {
        if (animatePage && m_channelPhase == ChannelPhase::Closed) {
            m_prevPage = m_currentPage;
            m_pageSlideDir = (targetPage > m_currentPage) ? +1 : -1;
            m_pageSlideT = 0.f;
        } else {
            m_prevPage = targetPage;
            m_pageSlideDir = 0;
            m_pageSlideT = 1.f;
        }
        m_currentPage = targetPage;
    }

    if (selectedIndex != m_lastHoveredIdx) {
        m_lastHoveredIdx = selectedIndex;
        m_hoverCardAlpha = 0.25f;
    }
}

void WiiChannelView::onCategoryChanged(int selectedIndex, int itemCount) {
    forceCloseChannel();
    m_slotHover.fill(0.f);
    m_prevPage = pageForIndex(selectedIndex);
    m_currentPage = std::clamp(m_prevPage, 0, std::max(0, totalPages(itemCount) - 1));
    m_pageSlideT = 1.f;
    m_pageSlideDir = 0;
    m_lastHoveredIdx = selectedIndex;
    m_hoverCardAlpha = 0.f;
}

void WiiChannelView::openChannel(int itemIdx) {
    m_currentPage = pageForIndex(itemIdx);
    m_prevPage = m_currentPage;
    m_pageSlideT = 1.f;
    m_channelOriginRect = computeCellRectForIndex(itemIdx);
    m_channelPhase = ChannelPhase::Opening;
    m_channelAnimT = 0.f;
    m_channelSlide = 0.f;
}

void WiiChannelView::closeChannel(int currentItemIdx) {
    if (m_channelPhase == ChannelPhase::Closed || m_channelPhase == ChannelPhase::Closing) return;
    // Always contract back into the exact 4x3 cell of the currently selected channel
    m_currentPage = pageForIndex(currentItemIdx);
    m_prevPage = m_currentPage;
    m_pageSlideT = 1.f;
    m_channelOriginRect = computeCellRectForIndex(currentItemIdx);
    m_channelPhase = ChannelPhase::Closing;
    m_channelSlide = 0.f;
}

void WiiChannelView::forceCloseChannel() {
    m_channelPhase = ChannelPhase::Closed;
    m_channelAnimT = 0.f;
    m_channelSlide = 0.f;
}

void WiiChannelView::notifyChannelStepped(int direction) {
    if (direction == 0) return;
    m_channelSlide = (direction > 0) ? 1.f : -1.f;
}

bool WiiChannelView::update(float dt, Category activeCategory, int selectedIndex, int itemCount) {
    const float clampedDt = std::min(std::max(0.f, dt), 0.05f);
    bool animating = false;

    // 1. Top category tab indicator smooth glide
    const float tabTarget = static_cast<float>(static_cast<int>(activeCategory));
    const float tabK = 1.f - std::exp(-16.f * clampedDt);
    m_tabPos += (tabTarget - m_tabPos) * tabK;
    if (std::abs(tabTarget - m_tabPos) > 0.002f) {
        animating = true;
    } else {
        m_tabPos = tabTarget;
    }

    // 2. Keep active page synced to selection
    syncSelection(selectedIndex, itemCount, /*animatePage=*/true);

    // 3. Page horizontal slide (280 ms ease-out)
    if (m_pageSlideT < 1.f) {
        m_pageSlideT = std::min(1.f, m_pageSlideT + clampedDt / 0.28f);
        animating = true;
    }

    // 4. Per-slot hover scale spring (1.0 -> 1.055)
    const int perPage = channelsPerPage();
    const int activeSlot = (itemCount > 0 && selectedIndex >= 0 && selectedIndex < itemCount &&
                            pageForIndex(selectedIndex) == m_currentPage)
        ? (selectedIndex % perPage) : -1;
    const float hoverK = 1.f - std::exp(-18.f * clampedDt);
    for (int i = 0; i < kMaxSlots; ++i) {
        const float target = (i == activeSlot && m_channelPhase == ChannelPhase::Closed) ? 1.f : 0.f;
        m_slotHover[static_cast<std::size_t>(i)] += (target - m_slotHover[static_cast<std::size_t>(i)]) * hoverK;
        if (std::abs(target - m_slotHover[static_cast<std::size_t>(i)]) > 0.003f) {
            animating = true;
        } else {
            m_slotHover[static_cast<std::size_t>(i)] = target;
        }
    }

    // 5. Hover metadata card smooth fade-in
    const float cardTarget = (activeSlot >= 0 && m_channelPhase == ChannelPhase::Closed) ? 1.f : 0.f;
    if (m_hoverCardAlpha != cardTarget) {
        const float step = clampedDt / 0.16f;
        if (m_hoverCardAlpha < cardTarget) m_hoverCardAlpha = std::min(cardTarget, m_hoverCardAlpha + step);
        else m_hoverCardAlpha = std::max(cardTarget, m_hoverCardAlpha - step);
        if (std::abs(m_hoverCardAlpha - cardTarget) > 0.003f) animating = true;
    }

    // 6. Full-screen Channel Zoom-In (360 ms) / Zoom-Out (340 ms)
    if (m_channelPhase == ChannelPhase::Opening) {
        m_channelAnimT = std::min(1.f, m_channelAnimT + clampedDt / 0.36f);
        if (m_channelAnimT >= 1.f) {
            m_channelAnimT = 1.f;
            m_channelPhase = ChannelPhase::Open;
        } else {
            animating = true;
        }
    } else if (m_channelPhase == ChannelPhase::Closing) {
        // Track current item cell live during close
        m_channelOriginRect = computeCellRectForIndex(selectedIndex);
        m_channelAnimT = std::max(0.f, m_channelAnimT - clampedDt / 0.34f);
        if (m_channelAnimT <= 0.f) {
            m_channelAnimT = 0.f;
            m_channelPhase = ChannelPhase::Closed;
        } else {
            animating = true;
        }
    }

    // 7. Smooth horizontal slide when switching channels (< / >) inside Full-Screen mode
    if (std::abs(m_channelSlide) > 0.003f) {
        m_channelSlide *= std::exp(-15.f * clampedDt);
        if (std::abs(m_channelSlide) <= 0.003f) m_channelSlide = 0.f;
        else animating = true;
    }

    return animating;
}

bool WiiChannelView::isAnimating() const {
    if (std::abs(m_tabPos - std::round(m_tabPos)) > 0.002f) return true;
    if (m_pageSlideT < 0.999f) return true;
    if (m_channelPhase == ChannelPhase::Opening || m_channelPhase == ChannelPhase::Closing) return true;
    if (std::abs(m_channelSlide) > 0.003f) return true;
    if (m_hoverCardAlpha > 0.004f && m_hoverCardAlpha < 0.996f) return true;
    for (float v : m_slotHover) {
        if (v > 0.004f && v < 0.996f) return true;
    }
    return false;
}

// ===========================================================================
// Backdrop & Chrome Rendering
// ===========================================================================

void WiiChannelView::drawWiiBackdrop(nxui::Renderer& r, float alpha) const {
    if (alpha <= 0.005f) return;
    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};
    if (m_menuBgTex.valid()) {
        r.drawTexture(&m_menuBgTex, screen, nxui::Color(1.f, 1.f, 1.f, alpha));
    } else {
        r.drawGradientRect(screen,
                           nxui::Color(0.97f, 0.98f, 0.99f, alpha),
                           nxui::Color(0.90f, 0.92f, 0.95f, alpha));
    }
}

void WiiChannelView::drawChannelBackdrop(nxui::Renderer& r, const nxui::Rect& bounds, float radius,
                                         const cards::Game& item, const nxui::Texture* watermarkTex,
                                         float alpha) const {
    if (alpha <= 0.005f) return;

    // Clean bright Wii white-pearl card body
    if (radius > 0.5f) {
        r.drawRoundedRect(bounds, nxui::Color(0.97f, 0.98f, 0.995f, alpha), radius);
    } else {
        r.drawGradientRect(bounds,
                           nxui::Color(0.985f, 0.992f, 1.0f, alpha),
                           nxui::Color(0.925f, 0.945f, 0.972f, alpha));
    }

    // Crisp scanline texture + subtle geometric vector accents inside bounds
    if (bounds.width > 64.f && bounds.height > 64.f) {
        r.pushClipRect(bounds);
        if (m_channelBgTex.valid()) {
            r.drawTexture(&m_channelBgTex, bounds, nxui::Color(1.f, 1.f, 1.f, 0.96f * alpha));
        }

        // Soft geometric diagonal accent lines & concentric Wii rings
        const nxui::Color diagCol(0.76f, 0.86f, 0.95f, 0.22f * alpha);
        for (int i = -2; i <= 5; ++i) {
            const float x0 = bounds.x + static_cast<float>(i) * 240.f;
            r.drawLine({x0, bounds.y}, {x0 + bounds.height * 0.65f, bounds.bottom()}, diagCol, 1.2f);
        }

        const nxui::Color ringCol(0.68f, 0.84f, 0.96f, 0.14f * alpha);
        r.drawCircle({bounds.x + bounds.width * 0.10f, bounds.y + bounds.height * 0.16f},
                     bounds.height * 0.32f, ringCol, 36);
        r.drawCircle({bounds.x + bounds.width * 0.90f, bounds.y + bounds.height * 0.22f},
                     bounds.height * 0.28f, ringCol, 36);

        // Ultra-subtle translucent game art watermark behind the central showcase
        if (watermarkTex && watermarkTex->valid()) {
            const float wmW = bounds.width * 0.80f;
            const float wmH = bounds.height * 0.66f;
            const nxui::Rect wmRect{
                bounds.x + (bounds.width - wmW) * 0.5f,
                bounds.y + (bounds.height - wmH) * 0.34f,
                wmW,
                wmH,
            };
            drawTextureAspectFillRounded(r, watermarkTex, wmRect, 0.f,
                                         nxui::Color(0.88f, 0.94f, 1.0f, 0.085f * alpha));
        }

        (void)item;
        r.popClipRect();
    }
}

void WiiChannelView::drawTopBar(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
                                const DrawParams& params, float alpha) {
    if (alpha <= 0.005f) return;

    // Clean light frosted Wii top bar strip
    r.drawGradientRect({0.f, 0.f, 1280.f, 82.f},
                       nxui::Color(0.99f, 0.995f, 1.0f, 0.94f * alpha),
                       nxui::Color(0.93f, 0.95f, 0.98f, 0.90f * alpha));
    r.drawRect({0.f, 81.f, 1280.f, 1.5f}, nxui::Color(0.76f, 0.82f, 0.89f, 0.85f * alpha));

    const float barCy = 41.f;

    // 1. Left: Logo "XCI Flow" + subtle settings touch target
    if (titleFont) {
        constexpr float brandScale = 0.84f;
        const std::string leftPart = "XCI ";
        const std::string rightPart = "Flow";
        const nxui::Vec2 lsz = titleFont->measure(leftPart);
        const nxui::Vec2 rsz = titleFont->measure(rightPart);
        const float bx = 26.f;
        const float by = barCy - lsz.y * brandScale * 0.5f - 2.f;

        r.drawText(leftPart, {bx, by}, titleFont, nxui::Color(0.11f, 0.16f, 0.24f, alpha), brandScale);
        r.drawText(rightPart, {bx + lsz.x * brandScale, by}, titleFont,
                   nxui::Color(0.02f, 0.62f, 0.94f, alpha), brandScale);

        // Subtle "Modo Canales" tag underneath branding
        if (subFont) {
            r.drawText("Modo Canales", {bx + 2.f, by + lsz.y * brandScale - 2.f}, subFont,
                       nxui::Color(0.42f, 0.50f, 0.60f, 0.90f * alpha), 0.64f);
        }

        m_settingsRect = {bx - 6.f, 10.f, (lsz.x + rsz.x) * brandScale + 20.f, 62.f};
    } else {
        m_settingsRect = {20.f, 12.f, 160.f, 58.f};
    }

    // 2. Center: [L] [ Cartuchos | Apps instaladas | Apps NRO ] [R]
    constexpr float kTabW = 152.f;
    constexpr float kBarH = 40.f;
    constexpr float kBarW = kTabW * TopCategoryBar::kTabCount; // 456 px
    constexpr float kBarX = (1280.f - kBarW) * 0.5f;           // 412 px
    constexpr float kBarY = 21.f;
    constexpr float kBadgeW = 28.f;
    constexpr float kBadgeH = 24.f;
    constexpr float kBadgeGap = 14.f;

    auto drawLightShoulder = [&](float cx, const char* txt) {
        const nxui::Rect box{cx - kBadgeW * 0.5f, barCy - kBadgeH * 0.5f, kBadgeW, kBadgeH};
        r.drawRoundedRect(box, nxui::Color(0.95f, 0.97f, 0.99f, 0.96f * alpha), 6.f);
        r.drawRoundedRectOutline(box, nxui::Color(0.62f, 0.70f, 0.80f, 0.90f * alpha), 6.f, 1.4f);
        if (tabFont) {
            const float sc = 0.64f;
            const nxui::Vec2 sz = tabFont->measure(txt);
            r.drawText(txt, {cx - sz.x * sc * 0.5f, barCy - sz.y * sc * 0.5f},
                       tabFont, nxui::Color(0.24f, 0.32f, 0.42f, alpha), sc);
        }
    };
    drawLightShoulder(kBarX - kBadgeGap - kBadgeW * 0.5f, "L");
    drawLightShoulder(kBarX + kBarW + kBadgeGap + kBadgeW * 0.5f, "R");

    const nxui::Rect pill{kBarX, kBarY, kBarW, kBarH};
    r.drawRoundedRect({pill.x, pill.y + 2.f, pill.width, pill.height},
                      nxui::Color(0.18f, 0.26f, 0.38f, 0.10f * alpha), kBarH * 0.5f);
    r.drawRoundedRect(pill, nxui::Color(0.88f, 0.91f, 0.95f, 0.96f * alpha), kBarH * 0.5f);
    r.drawRoundedRectOutline(pill, nxui::Color(0.70f, 0.77f, 0.85f, 0.92f * alpha), kBarH * 0.5f, 1.4f);

    // Sliding glossy cyan active tab indicator
    const float activeX = kBarX + m_tabPos * kTabW;
    const nxui::Rect actRc{activeX + 3.f, kBarY + 3.f, kTabW - 6.f, kBarH - 6.f};
    const float actR = actRc.height * 0.5f;
    r.drawRoundedRect({actRc.x - 2.f, actRc.y - 2.f, actRc.width + 4.f, actRc.height + 4.f},
                      nxui::Color(0.10f, 0.72f, 1.0f, 0.22f * alpha), actR + 2.f);
    r.drawRoundedRect(actRc, nxui::Color(0.06f, 0.64f, 0.95f, 0.98f * alpha), actR);
    r.drawRoundedRect({actRc.x + 6.f, actRc.y + 2.f, actRc.width - 12.f, actRc.height * 0.42f},
                      nxui::Color(1.f, 1.f, 1.f, 0.24f * alpha), actR * 0.42f);
    r.drawRoundedRectOutline(actRc, nxui::Color(0.46f, 0.88f, 1.0f, 0.92f * alpha), actR, 1.4f);

    const int activeIdx = static_cast<int>(params.activeCategory);
    for (int i = 0; i < TopCategoryBar::kTabCount; ++i) {
        const nxui::Rect tr{kBarX + static_cast<float>(i) * kTabW, kBarY, kTabW, kBarH};
        m_tabRects[static_cast<std::size_t>(i)] = tr;
        if (!tabFont) continue;
        const float dist = std::clamp(1.f - std::abs(m_tabPos - static_cast<float>(i)), 0.f, 1.f);
        const nxui::Color col(
            lerpF(0.28f, 1.0f, dist),
            lerpF(0.35f, 1.0f, dist),
            lerpF(0.45f, 1.0f, dist),
            ((i == activeIdx) ? 1.f : 0.92f) * alpha);
        const float sc = 0.72f;
        const nxui::Vec2 sz = tabFont->measure(kWiiTabLabels[i]);
        r.drawText(kWiiTabLabels[i], {tr.x + (tr.width - sz.x * sc) * 0.5f, tr.y + (tr.height - sz.y * sc) * 0.5f},
                   tabFont, col, sc);
    }

    // 3. Right: Compact microSD & USB bars + Battery % + Wi-Fi + Clock
    constexpr float rightEdge = 1256.f;

    // Top-right row (y = 11..35): Wi-Fi | Battery % + icon | Time (12h)
    float curX = rightEdge;
    const float topRowCy = 23.f;

    if (params.clock.valid && tabFont) {
        char timeBuf[24]{};
        std::snprintf(timeBuf, sizeof(timeBuf), "%d:%02d %s",
                      params.clock.hour12, params.clock.minute, params.clock.isPm ? "PM" : "AM");
        constexpr float tScale = 0.76f;
        const nxui::Vec2 tsz = tabFont->measure(timeBuf);
        curX -= tsz.x * tScale;
        r.drawText(timeBuf, {curX, topRowCy - tsz.y * tScale * 0.5f},
                   tabFont, nxui::Color(0.14f, 0.22f, 0.32f, alpha), tScale);
        curX -= 14.f;
    }

    if (params.sysStatus.valid) {
        if (params.sysStatus.batteryPercent >= 0) {
            constexpr float batW = 24.5f;
            curX -= batW;
            drawWiiBatteryIcon(r, curX, topRowCy, params.sysStatus.batteryPercent, params.sysStatus.charging, alpha);
            curX -= 6.f;
            if (subFont) {
                char pctBuf[16]{};
                std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", std::clamp(params.sysStatus.batteryPercent, 0, 100));
                constexpr float pScale = 0.72f;
                const nxui::Vec2 psz = subFont->measure(pctBuf);
                curX -= psz.x * pScale;
                r.drawText(pctBuf, {curX, topRowCy - psz.y * pScale * 0.5f},
                           subFont, nxui::Color(0.22f, 0.30f, 0.40f, alpha), pScale);
                curX -= 12.f;
            }
        }
        curX -= 9.f;
        drawWiiWifiIcon(r, curX, topRowCy, params.sysStatus, alpha);
    }

    // Bottom-right row (y = 43..72): Compact dual microSD & USB bars side-by-side
    constexpr float kMiniW = 148.f;
    constexpr float kMiniGap = 10.f;
    constexpr float kMiniH = 29.f;
    const float usbX = rightEdge - kMiniW;
    const float sdX = usbX - kMiniGap - kMiniW;
    constexpr float miniY = 44.f;

    auto drawCompactStoragePill = [&](float x, const char* label, bool conn, bool hasSpace,
                                      std::uint64_t usedB, std::uint64_t totalB, float ratio) {
        const nxui::Rect rc{x, miniY, kMiniW, kMiniH};
        r.drawRoundedRect(rc, nxui::Color(0.92f, 0.95f, 0.98f, 0.96f * alpha), 8.f);
        r.drawRoundedRectOutline(rc,
                                 conn ? nxui::Color(0.58f, 0.74f, 0.88f, 0.86f * alpha)
                                      : nxui::Color(0.76f, 0.80f, 0.86f, 0.75f * alpha),
                                 8.f, 1.1f);
        if (subFont) {
            constexpr float sc = 0.62f;
            const nxui::Color lblCol = conn ? nxui::Color(0.18f, 0.28f, 0.40f, alpha)
                                            : nxui::Color(0.52f, 0.58f, 0.66f, 0.90f * alpha);
            r.drawText(label, {x + 8.f, miniY + 3.f}, subFont, lblCol, sc);

            const std::string val = !conn ? "Off"
                : ((hasSpace && totalB > 0) ? formatShortStorage(usedB, totalB) : "OK");
            const nxui::Vec2 vsz = subFont->measure(val);
            r.drawText(val, {x + kMiniW - 8.f - vsz.x * sc, miniY + 3.f}, subFont, lblCol, sc);
        }

        const float bx = x + 8.f;
        const float by = miniY + 20.f;
        const float bw = kMiniW - 16.f;
        const float bh = 5.f;
        r.drawRoundedRect({bx, by, bw, bh}, nxui::Color(0.80f, 0.85f, 0.91f, 0.95f * alpha), 2.5f);
        if (conn && hasSpace && totalB > 0 && ratio > 0.002f) {
            const float fw = std::clamp(bw * ratio, bh, bw);
            r.drawRoundedRect({bx, by, fw, bh}, nxui::Color(0.06f, 0.66f, 0.96f, alpha), 2.5f);
        }
    };

    const auto& st = params.storage;
    const std::uint64_t sdUsed = st.sdUsedBytes > 0 ? st.sdUsedBytes
        : (st.sdTotalBytes > st.sdFreeBytes ? st.sdTotalBytes - st.sdFreeBytes : 0ULL);
    const float sdRatio = (st.sdConnected && st.sdHasSpace && st.sdTotalBytes > 0)
        ? std::clamp(st.sdUsedRatio > 0.f ? st.sdUsedRatio
                                          : static_cast<float>(static_cast<double>(sdUsed) /
                                                               static_cast<double>(st.sdTotalBytes)),
                     0.f, 1.f)
        : 0.f;
    drawCompactStoragePill(sdX, "SD", st.sdConnected, st.sdHasSpace, sdUsed, st.sdTotalBytes, sdRatio);

    const std::uint64_t usbUsed = st.usbUsedBytes > 0 ? st.usbUsedBytes
        : (st.usbTotalBytes > st.usbFreeBytes ? st.usbTotalBytes - st.usbFreeBytes : 0ULL);
    const float usbRatio = (st.usbConnected && st.usbHasSpace && st.usbTotalBytes > 0)
        ? std::clamp(st.usbUsedRatio > 0.f ? st.usbUsedRatio
                                           : static_cast<float>(static_cast<double>(usbUsed) /
                                                                static_cast<double>(st.usbTotalBytes)),
                     0.f, 1.f)
        : 0.f;
    drawCompactStoragePill(usbX, "USB", st.usbConnected, st.usbHasSpace, usbUsed, st.usbTotalBytes, usbRatio);
}

void WiiChannelView::drawBottomBar(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                                   const DrawParams& params, int itemCount, float alpha) {
    if (alpha <= 0.005f) return;

    // Authentic sculpted Wii curved metallic bottom tray
    constexpr float trayTopMid = 602.f;
    constexpr float trayTopWing = 584.f;

    // Soft drop glow above the tray
    r.drawGradientRect({0.f, trayTopMid - 14.f, 1280.f, 16.f},
                       nxui::Color(0.24f, 0.34f, 0.46f, 0.0f),
                       nxui::Color(0.24f, 0.34f, 0.46f, 0.14f * alpha));

    // Left & right elevated Wii curved shoulders + center tray body
    const nxui::Color trayTop(0.90f, 0.93f, 0.96f, 0.98f * alpha);
    const nxui::Color trayBot(0.76f, 0.81f, 0.87f, 0.99f * alpha);
    r.drawGradientRect({0.f, trayTopMid, 1280.f, 720.f - trayTopMid}, trayTop, trayBot);
    r.drawRoundedRect({-30.f, trayTopWing, 360.f, 160.f}, trayTop, 56.f);
    r.drawRoundedRect({950.f, trayTopWing, 360.f, 160.f}, trayTop, 56.f);

    // Crisp sky-blue glowing Wii signature accent rim across the tray contour
    const nxui::Color rimCyan(0.24f, 0.74f, 0.96f, 0.76f * alpha);
    const nxui::Color rimHi(1.0f, 1.0f, 1.0f, 0.72f * alpha);
    r.drawLine({0.f, trayTopWing + 1.f}, {275.f, trayTopWing + 1.f}, rimCyan, 2.2f);
    r.drawLine({275.f, trayTopWing + 1.f}, {334.f, trayTopMid + 1.f}, rimCyan, 2.2f);
    r.drawLine({334.f, trayTopMid + 1.f}, {946.f, trayTopMid + 1.f}, rimCyan, 2.2f);
    r.drawLine({946.f, trayTopMid + 1.f}, {1005.f, trayTopWing + 1.f}, rimCyan, 2.2f);
    r.drawLine({1005.f, trayTopWing + 1.f}, {1280.f, trayTopWing + 1.f}, rimCyan, 2.2f);

    r.drawLine({336.f, trayTopMid + 3.f}, {944.f, trayTopMid + 3.f}, rimHi, 1.2f);

    // --- LEFT: Iconic circular Wii "XCI" View-Mode button + (- / +) Zoom pill ---
    {
        const float cx = 68.f;
        const float cy = 652.f;
        constexpr float R = 36.f;
        m_modeBtnRect = {cx - R, cy - R, R * 2.f, R * 2.f};

        r.drawCircle({cx, cy + 3.f}, R + 2.f, nxui::Color(0.16f, 0.24f, 0.36f, 0.18f * alpha), 32);
        r.drawCircle({cx, cy}, R, nxui::Color(0.94f, 0.96f, 0.99f, 0.98f * alpha), 32);
        r.drawRoundedRect({cx - R * 0.70f, cy - R + 5.f, R * 1.40f, R * 0.76f},
                          nxui::Color(1.f, 1.f, 1.f, 0.74f * alpha), R * 0.38f);
        r.drawRoundedRectOutline({cx - R, cy - R, R * 2.f, R * 2.f},
                                 nxui::Color(0.24f, 0.72f, 0.96f, 0.90f * alpha), R, 2.4f);

        if (tabFont) {
            constexpr float sc = 0.82f;
            const nxui::Vec2 sz = tabFont->measure("XCI");
            r.drawText("XCI", {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 6.f},
                       tabFont, nxui::Color(0.16f, 0.28f, 0.42f, alpha), sc);
        }
        if (subFont) {
            constexpr float xsc = 0.58f;
            const std::string tag = "[X] Vista";
            const nxui::Vec2 xsz = subFont->measure(tag);
            r.drawText(tag, {cx - xsz.x * xsc * 0.5f, cy + 10.f},
                       subFont, nxui::Color(0.06f, 0.58f, 0.88f, 0.96f * alpha), xsc);
        }

        // Zoom controls pill: [ - | 4x3 | + ]
        const float zx = 122.f;
        const float zy = 634.f;
        constexpr float zw = 148.f;
        constexpr float zh = 38.f;
        constexpr float zr = zh * 0.5f;
        const nxui::Rect zPill{zx, zy, zw, zh};

        r.drawRoundedRect({zx, zy + 2.f, zw, zh}, nxui::Color(0.16f, 0.24f, 0.36f, 0.14f * alpha), zr);
        r.drawRoundedRect(zPill, nxui::Color(0.95f, 0.97f, 0.99f, 0.98f * alpha), zr);
        r.drawRoundedRectOutline(zPill, nxui::Color(0.56f, 0.72f, 0.86f, 0.88f * alpha), zr, 1.6f);

        m_zoomOutRect = {zx, zy, 44.f, zh};
        m_zoomInRect = {zx + zw - 44.f, zy, 44.f, zh};

        const nxui::Color zActive(0.10f, 0.56f, 0.86f, alpha);
        const nxui::Color zDisabled(0.64f, 0.70f, 0.78f, 0.75f * alpha);

        // "-" glyph
        r.drawLine({zx + 15.f, zy + zh * 0.5f}, {zx + 29.f, zy + zh * 0.5f},
                   (m_zoomLevel > 0) ? zActive : zDisabled, 2.5f);
        // "+" glyph
        const float px = zx + zw - 22.f;
        const float py = zy + zh * 0.5f;
        const nxui::Color pCol = (m_zoomLevel < 2) ? zActive : zDisabled;
        r.drawLine({px - 7.f, py}, {px + 7.f, py}, pCol, 2.5f);
        r.drawLine({px, py - 7.f}, {px, py + 7.f}, pCol, 2.5f);

        // Center grid density label (e.g. "4x3")
        r.drawLine({zx + 44.f, zy + 8.f}, {zx + 44.f, zy + zh - 8.f},
                   nxui::Color(0.76f, 0.82f, 0.89f, 0.80f * alpha), 1.f);
        r.drawLine({zx + zw - 44.f, zy + 8.f}, {zx + zw - 44.f, zy + zh - 8.f},
                   nxui::Color(0.76f, 0.82f, 0.89f, 0.80f * alpha), 1.f);
        if (subFont) {
            char gridBuf[16]{};
            std::snprintf(gridBuf, sizeof(gridBuf), "%dx%d", gridCols(), gridRows());
            constexpr float gsc = 0.72f;
            const nxui::Vec2 gsz = subFont->measure(gridBuf);
            r.drawText(gridBuf, {zx + (zw - gsz.x * gsc) * 0.5f, zy + (zh - gsz.y * gsc) * 0.5f},
                       subFont, nxui::Color(0.24f, 0.34f, 0.46f, alpha), gsc);
        }
    }

    // --- CENTER: Pagination ("Página X / Y", total counter "9 / 20") + navigable (< / >) arrows ---
    {
        const int pages = totalPages(itemCount);
        const int dispPage = std::clamp(m_currentPage + 1, 1, pages);
        const int dispCur = (itemCount > 0) ? (std::clamp(params.selectedIndex, 0, itemCount - 1) + 1) : 0;

        constexpr float cx = 640.f;
        constexpr float midY = 660.f;

        // Left & right circular pagination arrows in the bottom tray
        constexpr float btnOff = 152.f;
        constexpr float btnR = 20.f;
        const bool canPrev = (m_currentPage > 0);
        const bool canNext = (m_currentPage + 1 < pages);

        auto drawPageArrowBtn = [&](float bx, bool left, bool enabled, nxui::Rect& outRect) {
            outRect = {bx - btnR - 4.f, midY - btnR - 4.f, (btnR + 4.f) * 2.f, (btnR + 4.f) * 2.f};
            const nxui::Color fill = enabled
                ? nxui::Color(0.96f, 0.98f, 1.0f, 0.98f * alpha)
                : nxui::Color(0.86f, 0.89f, 0.93f, 0.65f * alpha);
            const nxui::Color border = enabled
                ? nxui::Color(0.24f, 0.72f, 0.96f, 0.92f * alpha)
                : nxui::Color(0.68f, 0.74f, 0.80f, 0.55f * alpha);
            const nxui::Color chev = enabled
                ? nxui::Color(0.06f, 0.58f, 0.90f, alpha)
                : nxui::Color(0.58f, 0.64f, 0.72f, 0.55f * alpha);
            r.drawCircle({bx, midY}, btnR, fill, 24);
            r.drawRoundedRectOutline({bx - btnR, midY - btnR, btnR * 2.f, btnR * 2.f}, border, btnR, 1.8f);
            drawChevronArrow(r, bx + (left ? -1.f : 1.f), midY, 6.5f, left, chev, 2.4f);
        };

        drawPageArrowBtn(cx - btnOff, true, canPrev, m_pagePrevBarRect);
        drawPageArrowBtn(cx + btnOff, false, canNext, m_pageNextBarRect);

        // Text: "Página X / Y" & "9 / 20"
        if (tabFont) {
            char pageBuf[32]{};
            std::snprintf(pageBuf, sizeof(pageBuf), "Página %d / %d", dispPage, pages);
            constexpr float psc = 0.82f;
            const nxui::Vec2 psz = tabFont->measure(pageBuf);
            r.drawText(pageBuf, {cx - psz.x * psc * 0.5f, 626.f},
                       tabFont, nxui::Color(0.15f, 0.24f, 0.35f, alpha), psc);
        }
        if (subFont) {
            char cntBuf[32]{};
            std::snprintf(cntBuf, sizeof(cntBuf), "%d / %d", dispCur, itemCount);
            constexpr float csc = 0.82f;
            const nxui::Vec2 csz = subFont->measure(cntBuf);
            r.drawText(cntBuf, {cx - csz.x * csc * 0.5f, 656.f},
                       subFont, nxui::Color(0.34f, 0.44f, 0.56f, 0.95f * alpha), csc);
        }

        // Page indicator dots cleanly below the counter when <= 8 pages
        if (pages > 1 && pages <= 8) {
            constexpr float dotSpacing = 13.f;
            const float dotsW = static_cast<float>(pages - 1) * dotSpacing;
            for (int p = 0; p < pages; ++p) {
                const bool active = (p == m_currentPage);
                r.drawCircle({cx - dotsW * 0.5f + static_cast<float>(p) * dotSpacing, 692.f},
                             active ? 4.0f : 2.8f,
                             active ? nxui::Color(0.06f, 0.64f, 0.96f, alpha)
                                    : nxui::Color(0.56f, 0.64f, 0.74f, 0.65f * alpha),
                             12);
            }
        }
    }

    // --- RIGHT: Current Date + Iconic Wii Mail/Notifications Envelope button ---
    {
        const float cx = 1212.f;
        const float cy = 652.f;
        constexpr float R = 36.f;
        m_mailBtnRect = {cx - R, cy - R, R * 2.f, R * 2.f};

        if (subFont && !params.clock.spanishDate.empty()) {
            constexpr float dsc = 0.74f;
            const std::string dateTxt = fitTextWidth(params.clock.spanishDate, subFont, dsc, 210.f);
            const nxui::Vec2 dsz = subFont->measure(dateTxt);
            r.drawText(dateTxt, {cx - R - 18.f - dsz.x * dsc, cy - dsz.y * dsc * 0.5f},
                       subFont, nxui::Color(0.24f, 0.32f, 0.42f, 0.96f * alpha), dsc);
        }

        // Iconic glossy Wii circular Mail / Notifications button
        r.drawCircle({cx, cy + 3.f}, R + 2.f, nxui::Color(0.16f, 0.24f, 0.36f, 0.18f * alpha), 32);
        r.drawCircle({cx, cy}, R, nxui::Color(0.94f, 0.96f, 0.99f, 0.98f * alpha), 32);
        r.drawRoundedRect({cx - R * 0.70f, cy - R + 5.f, R * 1.40f, R * 0.76f},
                          nxui::Color(1.f, 1.f, 1.f, 0.74f * alpha), R * 0.38f);
        r.drawRoundedRectOutline({cx - R, cy - R, R * 2.f, R * 2.f},
                                 nxui::Color(0.24f, 0.72f, 0.96f, 0.90f * alpha), R, 2.4f);

        // Crisp vector Wii envelope icon inside circle
        constexpr float ew = 30.f;
        constexpr float eh = 21.f;
        const float ex = cx - ew * 0.5f;
        const float ey = cy - eh * 0.5f;
        const nxui::Color envCol(0.22f, 0.44f, 0.64f, 0.95f * alpha);
        r.drawRoundedRect({ex, ey, ew, eh}, nxui::Color(1.f, 1.f, 1.f, 0.96f * alpha), 3.f);
        r.drawRoundedRectOutline({ex, ey, ew, eh}, envCol, 3.f, 1.8f);
        r.drawLine({ex + 1.5f, ey + 1.5f}, {cx, cy + 2.f}, envCol, 1.8f);
        r.drawLine({ex + ew - 1.5f, ey + 1.5f}, {cx, cy + 2.f}, envCol, 1.8f);

        // Notification badge if updates or pending notifications exist
        if (params.pendingNotifications > 0) {
            const float bx = cx + R * 0.66f;
            const float by = cy - R * 0.66f;
            r.drawCircle({bx, by}, 10.5f, nxui::Color(0.06f, 0.66f, 0.96f, alpha), 18);
            r.drawRoundedRectOutline({bx - 10.5f, by - 10.5f, 21.f, 21.f},
                                     nxui::Color(1.f, 1.f, 1.f, 0.95f * alpha), 10.5f, 1.6f);
            if (subFont) {
                char nbuf[12]{};
                if (params.pendingNotifications > 99) std::snprintf(nbuf, sizeof(nbuf), "99");
                else std::snprintf(nbuf, sizeof(nbuf), "%d", params.pendingNotifications);
                constexpr float nsc = 0.56f;
                const nxui::Vec2 nsz = subFont->measure(nbuf);
                r.drawText(nbuf, {bx - nsz.x * nsc * 0.5f, by - nsz.y * nsc * 0.5f},
                           subFont, nxui::Color(1.f, 1.f, 1.f, alpha), nsc);
            }
        }
    }

    // Floating lateral (< / >) grid-edge page arrows when multiple pages exist
    const int pages = totalPages(itemCount);
    m_pagePrevSideRect = {};
    m_pageNextSideRect = {};
    if (pages > 1) {
        constexpr float sideCy = 334.f;
        constexpr float aw = 42.f;
        constexpr float ah = 74.f;
        if (m_currentPage > 0) {
            const nxui::Rect rc{18.f, sideCy - ah * 0.5f, aw, ah};
            m_pagePrevSideRect = rc;
            r.drawRoundedRect({rc.x, rc.y + 3.f, rc.width, rc.height},
                              nxui::Color(0.14f, 0.22f, 0.34f, 0.14f * alpha), 18.f);
            r.drawRoundedRect(rc, nxui::Color(0.96f, 0.98f, 1.0f, 0.92f * alpha), 18.f);
            r.drawRoundedRectOutline(rc, nxui::Color(0.28f, 0.74f, 0.96f, 0.85f * alpha), 18.f, 1.8f);
            drawChevronArrow(r, rc.x + rc.width * 0.5f - 1.f, sideCy, 11.f, true,
                             nxui::Color(0.06f, 0.58f, 0.90f, alpha), 3.0f);
        }
        if (m_currentPage + 1 < pages) {
            const nxui::Rect rc{1220.f, sideCy - ah * 0.5f, aw, ah};
            m_pageNextSideRect = rc;
            r.drawRoundedRect({rc.x, rc.y + 3.f, rc.width, rc.height},
                              nxui::Color(0.14f, 0.22f, 0.34f, 0.14f * alpha), 18.f);
            r.drawRoundedRect(rc, nxui::Color(0.96f, 0.98f, 1.0f, 0.92f * alpha), 18.f);
            r.drawRoundedRectOutline(rc, nxui::Color(0.28f, 0.74f, 0.96f, 0.85f * alpha), 18.f, 1.8f);
            drawChevronArrow(r, rc.x + rc.width * 0.5f + 1.f, sideCy, 11.f, false,
                             nxui::Color(0.06f, 0.58f, 0.90f, alpha), 3.0f);
        }
    }
}

// ===========================================================================
// Channel Grid Tiles & Floating Hover Card
// ===========================================================================

void WiiChannelView::drawSingleChannelTile(nxui::Renderer& r,
                                           const nxui::Rect& rect,
                                           const cards::Game* item,
                                           const nxui::Texture* thumbTex,
                                           float thumbFade,
                                           bool isFocused,
                                           bool isMounted,
                                           bool isRunning,
                                           int nextendoCount,
                                           nxui::Font* tabFont,
                                           nxui::Font* subFont,
                                           float nowSec,
                                           float alpha) const {
    if (alpha <= 0.005f || rect.width <= 4.f || rect.height <= 4.f) return;

    const float outerR = (m_zoomLevel == 0) ? 17.f : ((m_zoomLevel == 2) ? 25.f : 21.f);
    const float inset = 4.5f;
    const float innerR = std::max(8.f, outerR - inset);
    const nxui::Rect inner{rect.x + inset, rect.y + inset, rect.width - inset * 2.f, rect.height - inset * 2.f};

    // Soft drop shadow
    r.drawRoundedRect({rect.x + 1.f, rect.y + (isFocused ? 7.f : 4.f), rect.width, rect.height},
                      nxui::Color(0.14f, 0.22f, 0.34f, (isFocused ? 0.22f : 0.13f) * alpha), outerR);

    if (!item) {
        // Authentic Wii empty channel TV bezel (frosted light metallic glass + faint watermark)
        r.drawRoundedRect(rect, nxui::Color(0.86f, 0.89f, 0.93f, 0.82f * alpha), outerR);
        r.drawRoundedRect(inner, nxui::Color(0.92f, 0.94f, 0.97f, 0.78f * alpha), innerR);
        r.drawRoundedRectOutline(rect, nxui::Color(0.73f, 0.78f, 0.85f, 0.80f * alpha), outerR, 1.6f);
        if (tabFont) {
            constexpr float wsc = 0.72f;
            const nxui::Vec2 wsz = tabFont->measure("XCI");
            r.drawText("XCI", {rect.x + (rect.width - wsz.x * wsc) * 0.5f,
                               rect.y + (rect.height - wsz.y * wsc) * 0.5f},
                       tabFont, nxui::Color(0.74f, 0.79f, 0.85f, 0.55f * alpha), wsc);
        }
        return;
    }

    // Focused Wii pulsing bright blue glow halo
    if (isFocused) {
        const float pulse = 0.84f + 0.16f * std::sin(nowSec * 4.2f);
        r.drawRoundedRect({rect.x - 7.f, rect.y - 7.f, rect.width + 14.f, rect.height + 14.f},
                          nxui::Color(0.06f, 0.72f, 1.0f, 0.24f * pulse * alpha), outerR + 7.f);
        r.drawRoundedRect({rect.x - 3.5f, rect.y - 3.5f, rect.width + 7.f, rect.height + 7.f},
                          nxui::Color(0.18f, 0.82f, 1.0f, 0.42f * pulse * alpha), outerR + 3.5f);
    }

    // Metallic silver-blue TV bezel frame
    const nxui::Color bezelCol = isFocused
        ? nxui::Color(0.18f, 0.76f, 1.0f, 0.98f * alpha)
        : nxui::Color(0.77f, 0.82f, 0.89f, 0.98f * alpha);
    r.drawRoundedRect(rect, bezelCol, outerR);
    r.drawRoundedRect(inner, nxui::Color(0.93f, 0.95f, 0.98f, alpha), innerR);

    // Channel thumbnail artwork
    if (thumbTex && thumbTex->valid()) {
        const float ta = std::clamp(thumbFade, 0.f, 1.f) * alpha;
        r.drawTextureRounded(thumbTex, inner, innerR, nxui::Color(1.f, 1.f, 1.f, ta));
    } else if (subFont) {
        const std::string shortTitle = fitTextWidth(item->name, subFont, 0.72f, inner.width - 20.f);
        const nxui::Vec2 tsz = subFont->measure(shortTitle);
        r.drawText(shortTitle, {inner.x + (inner.width - tsz.x * 0.72f) * 0.5f,
                                inner.y + (inner.height - tsz.y * 0.72f) * 0.5f},
                   subFont, nxui::Color(0.24f, 0.34f, 0.46f, 0.88f * alpha), 0.72f);
    }

    // Subtle crisp glass rim & top specular highlight
    r.drawRoundedRect({inner.x + 8.f, inner.y + 3.f, std::max(0.f, inner.width - 16.f), inner.height * 0.22f},
                      nxui::Color(1.f, 1.f, 1.f, (isFocused ? 0.18f : 0.13f) * alpha), innerR * 0.5f);

    if (isFocused) {
        r.drawRoundedRectOutline(rect, nxui::Color(0.08f, 0.72f, 1.0f, alpha), outerR, 3.2f);
        r.drawRoundedRectOutline(inner, nxui::Color(1.f, 1.f, 1.f, 0.88f * alpha), innerR, 1.4f);
    } else {
        r.drawRoundedRectOutline(rect, nxui::Color(0.60f, 0.67f, 0.76f, 0.88f * alpha), outerR, 1.6f);
        r.drawRoundedRectOutline(inner, nxui::Color(1.f, 1.f, 1.f, 0.65f * alpha), innerR, 1.0f);
    }

    // Compact corner status badges (Mounted / Running / Update available / Nextendo)
    if (subFont) {
        if (isMounted) {
            constexpr float bh = 20.f;
            const std::string lbl = "INSERTADO";
            const float sc = 0.54f;
            const float bw = subFont->measure(lbl).x * sc + 20.f;
            const nxui::Rect brc{inner.x + 7.f, inner.bottom() - bh - 7.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.04f, 0.60f, 0.92f, 0.95f * alpha), bh * 0.5f);
            r.drawRoundedRectOutline(brc, nxui::Color(0.62f, 0.94f, 1.0f, 0.92f * alpha), bh * 0.5f, 1.1f);
            r.drawCircle({brc.x + 8.f, brc.y + bh * 0.5f}, 2.8f, nxui::Color(0.76f, 0.98f, 1.f, alpha), 10);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + 14.f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        } else if (isRunning) {
            constexpr float bh = 20.f;
            const std::string lbl = "ACTIVO";
            const float sc = 0.54f;
            const float bw = subFont->measure(lbl).x * sc + 20.f;
            const nxui::Rect brc{inner.x + 7.f, inner.bottom() - bh - 7.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.10f, 0.72f, 0.40f, 0.95f * alpha), bh * 0.5f);
            r.drawCircle({brc.x + 8.f, brc.y + bh * 0.5f}, 2.8f, nxui::Color(0.84f, 1.f, 0.90f, alpha), 10);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + 14.f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        }

        if (item->xciHasAvailableUpdate && !item->xciLatestVersion.empty()) {
            constexpr float bh = 19.f;
            const std::string lbl = "Update";
            const float sc = 0.54f;
            const float bw = subFont->measure(lbl).x * sc + 16.f;
            const nxui::Rect brc{inner.right() - bw - 7.f, inner.y + 7.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.96f, 0.64f, 0.14f, 0.95f * alpha), bh * 0.5f);
            r.drawRoundedRectOutline(brc, nxui::Color(1.0f, 0.92f, 0.70f, 0.92f * alpha), bh * 0.5f, 1.0f);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + (bw - sz.x * sc) * 0.5f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        }

        if (nextendoCount > 0) {
            constexpr float bh = 19.f;
            const std::string lbl = std::to_string(nextendoCount);
            const float sc = 0.56f;
            const float bw = subFont->measure(lbl).x * sc + 20.f;
            const nxui::Rect brc{inner.x + 7.f, inner.y + 7.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.10f, 0.16f, 0.22f, 0.86f * alpha), bh * 0.5f);
            r.drawCircle({brc.x + 8.f, brc.y + bh * 0.5f}, 3.0f, nxui::Color(0.24f, 0.94f, 0.54f, alpha), 10);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + 14.f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        }
    }
}

void WiiChannelView::drawFloatingMetaCard(nxui::Renderer& r,
                                          const nxui::Rect& anchorCell,
                                          int rowInPage,
                                          const cards::Game& item,
                                          bool isMounted,
                                          bool isRunning,
                                          bool hasNextendo,
                                          int nextendoPlayers,
                                          const DrawParams& params,
                                          nxui::Font* tabFont,
                                          nxui::Font* titleFont,
                                          nxui::Font* subFont,
                                          float alpha) const {
    if (alpha <= 0.01f || !titleFont || !subFont) return;

    const float cardW = 492.f;
    const float cardH = 82.f;
    const float cardR = 16.f;

    const float cellCx = anchorCell.x + anchorCell.width * 0.5f;
    const float cardX = std::clamp(cellCx - cardW * 0.5f, 34.f, 1246.f - cardW);

    // Smart vertical placement: below for upper rows, above for the bottom row so it never clips the tray
    const bool placeAbove = (rowInPage >= gridRows() - 1);
    const float slideShift = (1.f - easeOutCubic(alpha)) * (placeAbove ? 6.f : -6.f);
    const float cardY = placeAbove
        ? (anchorCell.y - cardH - 14.f + slideShift)
        : (anchorCell.bottom() + 14.f + slideShift);

    const nxui::Rect card{cardX, cardY, cardW, cardH};

    // Elevated frosted white Wii tooltip card
    r.drawRoundedRect({card.x, card.y + 5.f, card.width, card.height},
                      nxui::Color(0.10f, 0.18f, 0.30f, 0.22f * alpha), cardR);
    r.drawRoundedRect(card, nxui::Color(0.99f, 0.995f, 1.0f, 0.97f * alpha), cardR);
    r.drawRoundedRectOutline(card, nxui::Color(0.14f, 0.72f, 0.98f, 0.92f * alpha), cardR, 2.0f);

    // Crisp pointer triangle aiming directly at the focused channel's center
    const float ptrX = std::clamp(cellCx, card.x + 26.f, card.right() - 26.f);
    if (placeAbove) {
        r.drawTriangle({ptrX - 9.f, card.bottom() - 1.f},
                       {ptrX + 9.f, card.bottom() - 1.f},
                       {ptrX, card.bottom() + 8.f},
                       nxui::Color(0.99f, 0.995f, 1.0f, 0.97f * alpha));
        r.drawLine({ptrX - 9.f, card.bottom()}, {ptrX, card.bottom() + 8.f},
                   nxui::Color(0.14f, 0.72f, 0.98f, 0.90f * alpha), 1.8f);
        r.drawLine({ptrX + 9.f, card.bottom()}, {ptrX, card.bottom() + 8.f},
                   nxui::Color(0.14f, 0.72f, 0.98f, 0.90f * alpha), 1.8f);
    } else {
        r.drawTriangle({ptrX - 9.f, card.y + 1.f},
                       {ptrX + 9.f, card.y + 1.f},
                       {ptrX, card.y - 8.f},
                       nxui::Color(0.99f, 0.995f, 1.0f, 0.97f * alpha));
        r.drawLine({ptrX - 9.f, card.y}, {ptrX, card.y - 8.f},
                   nxui::Color(0.14f, 0.72f, 0.98f, 0.90f * alpha), 1.8f);
        r.drawLine({ptrX + 9.f, card.y}, {ptrX, card.y - 8.f},
                   nxui::Color(0.14f, 0.72f, 0.98f, 0.90f * alpha), 1.8f);
    }

    // Full title centered on row 1
    constexpr float tScale = 0.66f;
    const std::string title = fitTextWidth(item.name, titleFont, tScale, cardW - 32.f);
    const nxui::Vec2 tsz = titleFont->measure(title);
    r.drawText(title, {card.x + (card.width - tsz.x * tScale) * 0.5f, card.y + 11.f},
               titleFont, nxui::Color(0.10f, 0.18f, 0.28f, alpha), tScale);

    // Metadata pills centered on row 2 (Update, DLC, Size GB, INSERTADO, Nextendo)
    drawMetadataPillRow(r, tabFont, subFont, card.x + card.width * 0.5f, card.y + 45.f,
                        cardW - 24.f, item, params.activeCategory, isMounted, isRunning,
                        hasNextendo, nextendoPlayers, alpha);
}

void WiiChannelView::drawGridPage(nxui::Renderer& r,
                                  const std::vector<cards::Game>& items,
                                  CartridgeArtCache& artCache,
                                  nxui::Font* tabFont,
                                  nxui::Font* titleFont,
                                  nxui::Font* subFont,
                                  const DrawParams& params,
                                  int pageIdx,
                                  float offsetX,
                                  float gridScale,
                                  float alpha,
                                  bool drawHoverCard) {
    if (alpha <= 0.005f) return;
    const int perPage = channelsPerPage();
    const int baseIdx = pageIdx * perPage;
    const int itemCount = static_cast<int>(items.size());

    int focusedSlot = -1;
    nxui::Rect focusedRect{};

    auto transformCell = [&](const nxui::Rect& base, float hover01) {
        // Apply view-transition convergence scaling toward grid center (640, 334) + hover scale (1.0 -> 1.055)
        const float cx = 640.f + (base.x + base.width * 0.5f - 640.f) * gridScale + offsetX;
        const float cy = 334.f + (base.y + base.height * 0.5f - 334.f) * gridScale;
        const float sc = gridScale * (1.0f + 0.055f * hover01);
        const float w = base.width * sc;
        const float h = base.height * sc;
        return nxui::Rect{cx - w * 0.5f, cy - h * 0.5f, w, h};
    };

    auto lookupNextendo = [&](const cards::Game& g, bool& hasNx, int& count) {
        hasNx = false;
        count = 0;
        if (!params.nextendoEnabled || !params.nextendoPlayers || params.nextendoPlayers->empty()) return;
        const std::uint64_t tid = cards::nextendoTitleId(g);
        if (tid != 0 && cards::findNextendoPlayers(*params.nextendoPlayers, tid, count)) {
            hasNx = true;
        }
    };

    // Pass 1: Draw all non-focused tiles (occupied + empty Wii static slots)
    for (int slot = 0; slot < perPage; ++slot) {
        const int idx = baseIdx + slot;
        const bool occupied = (idx >= 0 && idx < itemCount);
        const bool isFocused = drawHoverCard && occupied && (idx == params.selectedIndex);
        if (isFocused) {
            focusedSlot = slot;
            continue;
        }
        const float hov = (pageIdx == m_currentPage) ? m_slotHover[static_cast<std::size_t>(slot)] : 0.f;
        const nxui::Rect cell = transformCell(computeCellRect(slot), hov);

        if (!occupied) {
            drawSingleChannelTile(r, cell, nullptr, nullptr, 0.f, false, false, false, 0,
                                  tabFont, subFont, params.nowSec, alpha);
            continue;
        }
        const cards::Game& g = items[static_cast<std::size_t>(idx)];
        float fade = 1.f;
        const nxui::Texture* tex = artCache.find(g.id, ArtStyle::WiiChannel, params.nowSec, fade);
        bool hasNx = false;
        int nxCnt = 0;
        lookupNextendo(g, hasNx, nxCnt);

        drawSingleChannelTile(r, cell, &g, tex, fade, false,
                              (params.activeCategory == Category::Cartridges && idx == params.mountedIndex),
                              (params.activeCategory == Category::InstalledApps && idx == params.runningIndex),
                              hasNx ? nxCnt : 0,
                              tabFont, subFont, params.nowSec, alpha);
    }

    // Pass 2: Draw focused channel on top (clean 1.055x pop without overlapping clipped neighbors)
    if (focusedSlot >= 0) {
        const int idx = baseIdx + focusedSlot;
        const cards::Game& g = items[static_cast<std::size_t>(idx)];
        const float hov = m_slotHover[static_cast<std::size_t>(focusedSlot)];
        focusedRect = transformCell(computeCellRect(focusedSlot), hov);

        float fade = 1.f;
        const nxui::Texture* tex = artCache.find(g.id, ArtStyle::WiiChannel, params.nowSec, fade);
        bool hasNx = false;
        int nxCnt = 0;
        lookupNextendo(g, hasNx, nxCnt);
        const bool isMnt = (params.activeCategory == Category::Cartridges && idx == params.mountedIndex);
        const bool isRun = (params.activeCategory == Category::InstalledApps && idx == params.runningIndex);

        drawSingleChannelTile(r, focusedRect, &g, tex, fade, true, isMnt, isRun,
                              hasNx ? nxCnt : 0,
                              tabFont, subFont, params.nowSec, alpha);

        // Pass 3: Clean floating info card above/below focused tile
        if (drawHoverCard && m_hoverCardAlpha > 0.01f) {
            const int rowInPage = focusedSlot / gridCols();
            drawFloatingMetaCard(r, focusedRect, rowInPage, g, isMnt, isRun, hasNx, nxCnt,
                                 params, tabFont, titleFont, subFont, alpha * m_hoverCardAlpha);
        }
    }
}

// ===========================================================================
// Full-Screen Channel Preview (Zoom-In 360ms ease-out / Zoom-Out 340ms ease-in-out)
// ===========================================================================

void WiiChannelView::drawFullScreenChannel(nxui::Renderer& r,
                                           const std::vector<cards::Game>& items,
                                           CartridgeArtCache& artCache,
                                           const BannerArtCache& bannerCache,
                                           nxui::Font* tabFont,
                                           nxui::Font* titleFont,
                                           nxui::Font* subFont,
                                           const DrawParams& params,
                                           float masterAlpha) {
    if (m_channelPhase == ChannelPhase::Closed || items.empty()) return;

    const int itemCount = static_cast<int>(items.size());
    const int idx = std::clamp(params.selectedIndex, 0, itemCount - 1);
    const cards::Game& item = items[static_cast<std::size_t>(idx)];

    const float eased = (m_channelPhase == ChannelPhase::Closing)
        ? easeInOutCubic(m_channelAnimT)
        : easeOutCubic(m_channelAnimT);

    // Exact interpolation from tile rect in the 4x3 grid -> full 1280x720 screen
    const nxui::Rect full{0.f, 0.f, 1280.f, 720.f};
    const nxui::Rect bounds{
        lerpF(m_channelOriginRect.x, full.x, eased),
        lerpF(m_channelOriginRect.y, full.y, eased),
        lerpF(m_channelOriginRect.width, full.width, eased),
        lerpF(m_channelOriginRect.height, full.height, eased),
    };
    const float cornerR = lerpF(21.f, 0.f, eased);
    const float frameAlpha = masterAlpha * std::clamp(eased * 3.5f, 0.15f, 1.f);

    // Resolve artwork: prefer high-res 1280x720 widescreen banner if ready, else crisp WiiChannel thumbnail
    float thumbFade = 1.f;
    const nxui::Texture* thumbTex = artCache.find(item.id, ArtStyle::WiiChannel, params.nowSec, thumbFade);
    const BannerArtCache::ActiveBanner banner = bannerCache.currentBanner(BannerArtCache::resolveKey(item));
    const nxui::Texture* showcaseTex = (banner.tex && !banner.isFallback) ? banner.tex : thumbTex;
    if (!showcaseTex && banner.tex) showcaseTex = banner.tex;

    // Subtle elevation shadow while expanding/contracting
    if (eased < 0.995f) {
        r.drawRoundedRect({bounds.x, bounds.y + 8.f, bounds.width, bounds.height},
                          nxui::Color(0.10f, 0.18f, 0.30f, 0.28f * (1.f - eased) * masterAlpha),
                          cornerR + 2.f);
    }

    // 1. Clean white Wii channel background with geometric pattern & soft artwork watermark
    drawChannelBackdrop(r, bounds, cornerR, item, showcaseTex, frameAlpha);

    // Clip inner contents neatly to the expanding/contracting frame
    r.pushClipRect(bounds);

    const float contentAlpha = masterAlpha * smoothRange(0.18f, 0.85f, eased);
    const float slidePx = m_channelSlide * 240.f;

    // Faint game / Title ID watermark text in upper-right & lower-left corners of the white canvas
    if (titleFont && contentAlpha > 0.02f) {
        const std::string wmId = formatTitleIdWatermark(item);
        r.drawText(wmId, {bounds.x + 38.f, bounds.y + 24.f}, titleFont,
                   nxui::Color(0.45f, 0.58f, 0.72f, 0.14f * contentAlpha), 0.78f);
        if (!item.author.empty()) {
            const std::string wmAuth = fitTextWidth(item.author, subFont ? subFont : titleFont, 0.82f, 360.f);
            const nxui::Vec2 asz = (subFont ? subFont : titleFont)->measure(wmAuth);
            r.drawText(wmAuth, {bounds.right() - 38.f - asz.x * 0.82f, bounds.y + 28.f},
                       subFont ? subFont : titleFont,
                       nxui::Color(0.45f, 0.58f, 0.72f, 0.22f * contentAlpha), 0.82f);
        }
    }

    // 2. Center: Large framed Banner / Cover showcase (interpolates seamlessly from the expanding card!)
    {
        const float targetW = 604.f;
        const float targetH = 340.f;
        const float targetX = 640.f - targetW * 0.5f + slidePx;
        const float targetY = 46.f;

        const nxui::Rect artRect{
            lerpF(bounds.x + 4.f, targetX, eased),
            lerpF(bounds.y + 4.f, targetY, eased),
            lerpF(std::max(16.f, bounds.width - 8.f), targetW, eased),
            lerpF(std::max(16.f, bounds.height - 8.f), targetH, eased),
        };
        const float artR = lerpF(std::max(8.f, cornerR - 4.f), 24.f, eased);

        if (eased > 0.15f) {
            r.drawRoundedRect({artRect.x, artRect.y + 10.f, artRect.width, artRect.height},
                              nxui::Color(0.12f, 0.20f, 0.34f, 0.20f * contentAlpha), artR);
            r.drawRoundedRect({artRect.x - 5.f, artRect.y - 5.f, artRect.width + 10.f, artRect.height + 10.f},
                              nxui::Color(0.84f, 0.89f, 0.94f, 0.96f * contentAlpha), artR + 5.f);
        }

        if (showcaseTex && showcaseTex->valid()) {
            drawTextureAspectFillRounded(r, showcaseTex, artRect, artR,
                                         nxui::Color(1.f, 1.f, 1.f, masterAlpha));
        } else {
            r.drawRoundedRect(artRect, nxui::Color(0.88f, 0.93f, 0.98f, masterAlpha), artR);
        }

        // Subtle Wii glossy top reflection & metallic rim on showcase banner
        r.drawRoundedRect({artRect.x + 14.f, artRect.y + 5.f, std::max(0.f, artRect.width - 28.f), artRect.height * 0.22f},
                          nxui::Color(1.f, 1.f, 1.f, 0.14f * contentAlpha), artR * 0.55f);
        r.drawRoundedRectOutline(artRect, nxui::Color(0.54f, 0.72f, 0.88f, 0.85f * contentAlpha), artR, 2.2f);

        // Busy status overlay (e.g. "Montando cartucho virtual...") cleanly docked inside showcase bottom
        if (!params.statusNote.empty() && subFont && contentAlpha > 0.05f) {
            const float pulse = 0.85f + 0.15f * std::sin(params.nowSec * 5.0f);
            const nxui::Vec2 ssz = subFont->measure(params.statusNote);
            const float pw = std::min(artRect.width - 40.f, ssz.x * 0.82f + 44.f);
            const float ph = 36.f;
            const nxui::Rect prc{artRect.x + (artRect.width - pw) * 0.5f, artRect.bottom() - ph - 16.f, pw, ph};
            r.drawRoundedRect(prc, nxui::Color(0.05f, 0.14f, 0.24f, 0.92f * contentAlpha), ph * 0.5f);
            r.drawRoundedRectOutline(prc, nxui::Color(0.24f, 0.80f, 1.0f, pulse * contentAlpha), ph * 0.5f, 1.8f);
            r.drawText(params.statusNote,
                       {prc.x + (pw - ssz.x * 0.82f) * 0.5f, prc.y + (ph - ssz.y * 0.82f) * 0.5f},
                       subFont, nxui::Color(0.92f, 0.98f, 1.0f, contentAlpha), 0.82f);
        }
    }

    // 3. Title in bright Wii Cyan + Metadata Pills + Publisher/Media subtitle
    if (contentAlpha > 0.02f) {
        const float cx = 640.f + slidePx;
        if (titleFont) {
            constexpr float titleScale = 1.04f;
            const std::string titleTxt = fitTextWidth(item.name, titleFont, titleScale, 920.f);
            const nxui::Vec2 tsz = titleFont->measure(titleTxt);
            // Soft subtle shadow for legibility on white
            r.drawText(titleTxt, {cx - tsz.x * titleScale * 0.5f, 405.f}, titleFont,
                       nxui::Color(0.02f, 0.42f, 0.68f, 0.14f * contentAlpha), titleScale);
            r.drawText(titleTxt, {cx - tsz.x * titleScale * 0.5f, 403.f}, titleFont,
                       nxui::Color(0.00f, 0.60f, 0.92f, contentAlpha), titleScale);
        }

        const bool isMounted = (params.activeCategory == Category::Cartridges && idx == params.mountedIndex);
        const bool isRunning = (params.activeCategory == Category::InstalledApps && idx == params.runningIndex);
        bool hasNx = false;
        int nxPlayers = 0;
        if (params.nextendoEnabled && params.nextendoPlayers && !params.nextendoPlayers->empty()) {
            const std::uint64_t tid = cards::nextendoTitleId(item);
            if (tid != 0 && cards::findNextendoPlayers(*params.nextendoPlayers, tid, nxPlayers)) {
                hasNx = true;
            }
        }

        drawMetadataPillRow(r, tabFont, subFont, cx, 456.f, 960.f, item, params.activeCategory,
                            isMounted, isRunning, hasNx, nxPlayers, contentAlpha);

        if (subFont) {
            std::string subLine;
            if (params.activeCategory == Category::Cartridges) {
                const std::string media = item.xciIsUsb
                    ? (item.xciUsbLabel.empty() ? std::string("USB") : ("USB: " + item.xciUsbLabel))
                    : std::string("microSD");
                subLine = !item.author.empty() ? (item.author + "  •  " + media) : media;
            } else {
                subLine = item.author;
            }
            if (!subLine.empty()) {
                constexpr float sc = 0.80f;
                const std::string disp = fitTextWidth(subLine, subFont, sc, 780.f);
                const nxui::Vec2 ssz = subFont->measure(disp);
                r.drawText(disp, {cx - ssz.x * sc * 0.5f, 496.f}, subFont,
                           nxui::Color(0.40f, 0.48f, 0.58f, 0.94f * contentAlpha), sc);
            }

            // Subtle channel position indicator (e.g. "Canal 9 de 20")
            char posBuf[32]{};
            std::snprintf(posBuf, sizeof(posBuf), "Canal %d de %d", idx + 1, itemCount);
            constexpr float psc = 0.72f;
            const nxui::Vec2 psz = subFont->measure(posBuf);
            r.drawText(posBuf, {640.f - psz.x * psc * 0.5f, 536.f}, subFont,
                       nxui::Color(0.52f, 0.60f, 0.70f, 0.86f * contentAlpha), psc);
        }

        // 4. Lateral (< / >) channel navigation arrows
        m_chanPrevRect = {};
        m_chanNextRect = {};
        if (itemCount > 1) {
            constexpr float aw = 56.f;
            constexpr float ah = 94.f;
            constexpr float ay = 266.f;

            auto drawChanArrow = [&](float x, bool left, nxui::Rect& outRect) {
                outRect = {x, ay, aw, ah};
                r.drawRoundedRect({x, ay + 4.f, aw, ah}, nxui::Color(0.14f, 0.22f, 0.34f, 0.16f * contentAlpha), 22.f);
                r.drawRoundedRect(outRect, nxui::Color(0.96f, 0.98f, 1.0f, 0.95f * contentAlpha), 22.f);
                r.drawRoundedRectOutline(outRect, nxui::Color(0.24f, 0.72f, 0.96f, 0.90f * contentAlpha), 22.f, 2.0f);
                drawChevronArrow(r, x + aw * 0.5f + (left ? -1.f : 1.f), ay + ah * 0.5f, 14.f, left,
                                 nxui::Color(0.06f, 0.58f, 0.90f, contentAlpha), 3.4f);
            };
            drawChanArrow(32.f, true, m_chanPrevRect);
            drawChanArrow(1192.f, false, m_chanNextRect);
        }

        // 5. Metallic silver-gray Wii bottom bar with two large glossy pill buttons ("Volver" & "Iniciar"/"Montar")
        const float barY = lerpF(720.f, 582.f, eased);
        r.drawGradientRect({0.f, barY - 10.f, 1280.f, 10.f},
                           nxui::Color(0.18f, 0.26f, 0.38f, 0.0f),
                           nxui::Color(0.18f, 0.26f, 0.38f, 0.16f * contentAlpha));
        r.drawGradientRect({0.f, barY, 1280.f, 720.f - barY},
                           nxui::Color(0.84f, 0.87f, 0.91f, 0.98f * contentAlpha),
                           nxui::Color(0.70f, 0.75f, 0.82f, 0.99f * contentAlpha));
        r.drawLine({0.f, barY + 1.f}, {1280.f, barY + 1.f},
                   nxui::Color(0.98f, 0.99f, 1.0f, 0.88f * contentAlpha), 2.0f);
        r.drawLine({0.f, barY + 3.f}, {1280.f, barY + 3.f},
                   nxui::Color(0.56f, 0.64f, 0.74f, 0.50f * contentAlpha), 1.2f);

        const float btnY = barY + 32.f;
        constexpr float btnW = 304.f;
        constexpr float btnH = 72.f;
        const float pulse = 0.86f + 0.14f * std::sin(params.nowSec * 3.2f);

        // Left button: "Volver" (B)
        m_chanBackRect = {184.f, btnY, btnW, btnH};
        drawGlossyWiiPill(r, m_chanBackRect, false, false, pulse, contentAlpha);
        {
            const float cy = btnY + btnH * 0.5f;
            const float badgeCx = m_chanBackRect.x + 34.f;
            r.drawCircle({badgeCx, cy}, 15.f, nxui::Color(0.86f, 0.90f, 0.95f, contentAlpha), 20);
            r.drawRoundedRectOutline({badgeCx - 15.f, cy - 15.f, 30.f, 30.f},
                                     nxui::Color(0.54f, 0.64f, 0.76f, 0.90f * contentAlpha), 15.f, 1.4f);
            if (tabFont) {
                const nxui::Vec2 bsz = tabFont->measure("B");
                r.drawText("B", {badgeCx - bsz.x * 0.76f * 0.5f, cy - bsz.y * 0.76f * 0.5f},
                           tabFont, nxui::Color(0.20f, 0.28f, 0.38f, contentAlpha), 0.76f);
            }
            if (titleFont) {
                constexpr float lsc = 0.88f;
                const nxui::Vec2 lsz = titleFont->measure("Volver");
                r.drawText("Volver", {m_chanBackRect.x + (btnW - lsz.x * lsc) * 0.5f + 12.f,
                                      cy - lsz.y * lsc * 0.5f},
                           titleFont, nxui::Color(0.16f, 0.24f, 0.34f, contentAlpha), lsc);
            }
        }

        // Right button: Primary action ("Iniciar" / "Montar" / "Cambiar" / "Reanudar") (A)
        std::string primaryLabel = "Iniciar";
        if (params.activeCategory == Category::Cartridges) {
            if (isMounted) primaryLabel = "Iniciar";
            else if (params.hasMountedAny) primaryLabel = "Cambiar";
            else primaryLabel = "Montar";
        } else if (params.activeCategory == Category::InstalledApps) {
            primaryLabel = isRunning ? "Reanudar" : "Iniciar";
        } else {
            primaryLabel = "Iniciar";
        }

        m_chanPrimaryRect = {1280.f - 184.f - btnW, btnY, btnW, btnH};
        drawGlossyWiiPill(r, m_chanPrimaryRect, true, false, pulse, contentAlpha);
        {
            const float cy = btnY + btnH * 0.5f;
            const float badgeCx = m_chanPrimaryRect.x + 34.f;
            r.drawCircle({badgeCx, cy}, 15.f, nxui::Color(1.f, 1.f, 1.f, 0.96f * contentAlpha), 20);
            if (tabFont) {
                const nxui::Vec2 asz = tabFont->measure("A");
                r.drawText("A", {badgeCx - asz.x * 0.76f * 0.5f, cy - asz.y * 0.76f * 0.5f},
                           tabFont, nxui::Color(0.04f, 0.50f, 0.82f, contentAlpha), 0.76f);
            }
            if (titleFont) {
                constexpr float lsc = 0.88f;
                const nxui::Vec2 lsz = titleFont->measure(primaryLabel);
                r.drawText(primaryLabel, {m_chanPrimaryRect.x + (btnW - lsz.x * lsc) * 0.5f + 12.f,
                                          cy - lsz.y * lsc * 0.5f},
                           titleFont, nxui::Color(1.f, 1.f, 1.f, contentAlpha), lsc);
            }
        }

        // Optional compact center secondary pill ("Expulsar" when cartridge is mounted, "Cerrar" when app is running)
        m_chanSecondaryRect = {};
        if ((params.activeCategory == Category::Cartridges && isMounted) ||
            (params.activeCategory == Category::InstalledApps && isRunning)) {
            const std::string secLabel = (params.activeCategory == Category::Cartridges)
                ? "[Y] Expulsar" : "[Y] Cerrar";
            constexpr float sw = 188.f;
            constexpr float sh = 46.f;
            m_chanSecondaryRect = {640.f - sw * 0.5f, btnY + (btnH - sh) * 0.5f, sw, sh};
            r.drawRoundedRect(m_chanSecondaryRect, nxui::Color(0.95f, 0.97f, 0.99f, 0.94f * contentAlpha), sh * 0.5f);
            r.drawRoundedRectOutline(m_chanSecondaryRect, nxui::Color(0.76f, 0.34f, 0.36f, 0.82f * contentAlpha), sh * 0.5f, 1.6f);
            if (subFont) {
                constexpr float ssc = 0.76f;
                const nxui::Vec2 ssz = subFont->measure(secLabel);
                r.drawText(secLabel,
                           {m_chanSecondaryRect.x + (sw - ssz.x * ssc) * 0.5f,
                            m_chanSecondaryRect.y + (sh - ssz.y * ssc) * 0.5f},
                           subFont, nxui::Color(0.72f, 0.20f, 0.24f, contentAlpha), ssc);
            }
        }
    }

    r.popClipRect();

    // Crisp outer TV rim while zooming in or out
    if (eased < 0.995f) {
        r.drawRoundedRectOutline(bounds, nxui::Color(0.18f, 0.74f, 1.0f, (1.f - eased * 0.7f) * masterAlpha),
                                 cornerR, 2.5f);
    }
}

// ===========================================================================
// Master Render Entry Point
// ===========================================================================

void WiiChannelView::draw(nxui::Renderer& r,
                          const std::vector<cards::Game>& items,
                          CartridgeArtCache& artCache,
                          const BannerArtCache& bannerCache,
                          nxui::Font* tabFont,
                          nxui::Font* titleFont,
                          nxui::Font* subFont,
                          const DrawParams& params) {
    const float mix = std::clamp(params.viewMix, 0.f, 1.f);
    const float masterAlpha = easeOutCubic(mix) * std::clamp(params.introAlpha, 0.f, 1.f);
    if (masterAlpha <= 0.005f) return;

    // Fade underlying grid & Wii bars smoothly out as the Full-Screen Channel expands
    float gridOpacity = masterAlpha;
    if (m_channelPhase != ChannelPhase::Closed) {
        const float chFadeOut = 1.f - smoothRange(0.0f, 0.58f, m_channelAnimT);
        gridOpacity *= chFadeOut;
    }

    // 1. Light minimalist Wii background with scanlines
    if (gridOpacity > 0.005f || m_channelAnimT < 0.98f) {
        drawWiiBackdrop(r, masterAlpha);
    }

    // 2. Grid pages (with smooth horizontal page-slide and mode-switch convergence scale)
    if (gridOpacity > 0.005f) {
        const float gridScale = lerpF(0.88f, 1.0f, easeOutCubic(mix));
        const int itemCount = static_cast<int>(items.size());

        if (itemCount == 0) {
            // Draw empty 4x3 Wii channel frames + subtle empty notice
            drawGridPage(r, items, artCache, tabFont, titleFont, subFont, params,
                         0, 0.f, gridScale, gridOpacity * 0.65f, false);
            if (subFont) {
                const char* msg = (params.activeCategory == Category::Cartridges)
                    ? "No se encontraron archivos .xci (/games, /xci, / o USB)"
                    : (params.activeCategory == Category::InstalledApps)
                        ? "No hay aplicaciones ni forwarders instalados"
                        : "No se encontraron archivos .nro en sdmc:/switch/";
                const nxui::Vec2 msz = subFont->measure(msg);
                const float pw = std::min(880.f, msz.x * 0.90f + 48.f);
                const nxui::Rect pill{640.f - pw * 0.5f, 308.f, pw, 52.f};
                r.drawRoundedRect(pill, nxui::Color(1.f, 1.f, 1.f, 0.95f * gridOpacity), 26.f);
                r.drawRoundedRectOutline(pill, nxui::Color(0.24f, 0.72f, 0.96f, 0.85f * gridOpacity), 26.f, 1.8f);
                r.drawText(msg, {640.f - msz.x * 0.90f * 0.5f, pill.y + (pill.height - msz.y * 0.90f) * 0.5f},
                           subFont, nxui::Color(0.20f, 0.30f, 0.42f, gridOpacity), 0.90f);
            }
        } else if (m_pageSlideT < 0.999f && m_prevPage != m_currentPage) {
            const float slideE = easeOutCubic(m_pageSlideT);
            const float dir = (m_pageSlideDir >= 0) ? 1.f : -1.f;
            const float outOff = -dir * 1240.f * slideE;
            const float inOff = dir * 1240.f * (1.f - slideE);

            r.pushClipRect({0.f, 82.f, 1280.f, 514.f});
            drawGridPage(r, items, artCache, tabFont, titleFont, subFont, params,
                         m_prevPage, outOff, gridScale, gridOpacity * (1.f - slideE * 0.85f), false);
            drawGridPage(r, items, artCache, tabFont, titleFont, subFont, params,
                         m_currentPage, inOff, gridScale, gridOpacity, false);
            r.popClipRect();
        } else {
            drawGridPage(r, items, artCache, tabFont, titleFont, subFont, params,
                         m_currentPage, 0.f, gridScale, gridOpacity, true);
        }

        // 3. Top & Bottom Wii Chrome Bars
        drawTopBar(r, tabFont, titleFont, subFont, params, gridOpacity);
        drawBottomBar(r, tabFont, subFont, params, itemCount, gridOpacity);
    }

    // 4. Full-Screen Channel Overlay (on top of everything with exact tile zoom-in/out)
    if (m_channelPhase != ChannelPhase::Closed) {
        drawFullScreenChannel(r, items, artCache, bannerCache, tabFont, titleFont, subFont, params, masterAlpha);
    }
}

// ===========================================================================
// Touch Hit-Testing (1280x720 Logical Coordinates)
// ===========================================================================

WiiChannelView::GridHit WiiChannelView::hitTestGrid(float x, float y, int itemCount) const {
    auto padded = [](const nxui::Rect& rc, float pad) {
        return nxui::Rect{rc.x - pad, rc.y - pad, rc.width + pad * 2.f, rc.height + pad * 2.f};
    };

    for (int i = 0; i < TopCategoryBar::kTabCount; ++i) {
        if (m_tabRects[static_cast<std::size_t>(i)].contains(x, y)) {
            return {GridHitKind::Tab, i};
        }
    }
    if (m_settingsRect.width > 0.f && m_settingsRect.contains(x, y)) {
        return {GridHitKind::Settings, -1};
    }
    if (m_modeBtnRect.width > 0.f && padded(m_modeBtnRect, 6.f).contains(x, y)) {
        return {GridHitKind::ModeSwitch, -1};
    }
    if (m_zoomOutRect.width > 0.f && padded(m_zoomOutRect, 4.f).contains(x, y)) {
        return {GridHitKind::ZoomOut, -1};
    }
    if (m_zoomInRect.width > 0.f && padded(m_zoomInRect, 4.f).contains(x, y)) {
        return {GridHitKind::ZoomIn, -1};
    }
    if (m_mailBtnRect.width > 0.f && padded(m_mailBtnRect, 6.f).contains(x, y)) {
        return {GridHitKind::Mail, -1};
    }
    if ((m_pagePrevBarRect.width > 0.f && m_pagePrevBarRect.contains(x, y)) ||
        (m_pagePrevSideRect.width > 0.f && padded(m_pagePrevSideRect, 8.f).contains(x, y))) {
        return {GridHitKind::PagePrev, -1};
    }
    if ((m_pageNextBarRect.width > 0.f && m_pageNextBarRect.contains(x, y)) ||
        (m_pageNextSideRect.width > 0.f && padded(m_pageNextSideRect, 8.f).contains(x, y))) {
        return {GridHitKind::PageNext, -1};
    }

    // Channel tiles in active page
    const int perPage = channelsPerPage();
    const int baseIdx = m_currentPage * perPage;
    for (int slot = 0; slot < perPage; ++slot) {
        const int idx = baseIdx + slot;
        if (idx >= itemCount) break;
        if (computeCellRect(slot).contains(x, y)) {
            return {GridHitKind::Channel, idx};
        }
    }
    return {GridHitKind::None, -1};
}

WiiChannelView::ChannelHitKind WiiChannelView::hitTestChannel(float x, float y, bool hasSecondary,
                                                              int itemCount) const {
    auto padded = [](const nxui::Rect& rc, float pad) {
        return nxui::Rect{rc.x - pad, rc.y - pad, rc.width + pad * 2.f, rc.height + pad * 2.f};
    };
    if (m_chanBackRect.width > 0.f && padded(m_chanBackRect, 6.f).contains(x, y)) {
        return ChannelHitKind::Back;
    }
    if (m_chanPrimaryRect.width > 0.f && padded(m_chanPrimaryRect, 6.f).contains(x, y)) {
        return ChannelHitKind::Primary;
    }
    if (hasSecondary && m_chanSecondaryRect.width > 0.f && padded(m_chanSecondaryRect, 6.f).contains(x, y)) {
        return ChannelHitKind::Secondary;
    }
    if (itemCount > 1) {
        if (m_chanPrevRect.width > 0.f && padded(m_chanPrevRect, 10.f).contains(x, y)) {
            return ChannelHitKind::PrevChannel;
        }
        if (m_chanNextRect.width > 0.f && padded(m_chanNextRect, 10.f).contains(x, y)) {
            return ChannelHitKind::NextChannel;
        }
    }
    return ChannelHitKind::None;
}

} // namespace xciflow
