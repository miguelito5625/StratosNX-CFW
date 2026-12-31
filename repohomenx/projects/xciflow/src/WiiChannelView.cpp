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

inline nxui::Color lerpColor(const nxui::Color& a, const nxui::Color& b, float t) {
    return nxui::Color(
        lerpF(a.r, b.r, t),
        lerpF(a.g, b.g, t),
        lerpF(a.b, b.b, t),
        lerpF(a.a, b.a, t));
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeOutBackSoft(float t) {
    t = std::clamp(t, 0.f, 1.f);
    constexpr float c1 = 1.10f; // Gentle Wii springy pop (~3% peak) without jank
    constexpr float c3 = c1 + 1.f;
    const float u = t - 1.f;
    return 1.f + c3 * u * u * u + c1 * u * u;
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

inline std::uint8_t clampU8(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

// Smooth minimum for organic SDF blending (used to sculpt the Wii pointing hand cursor)
inline float smin(float a, float b, float k) {
    const float h = std::clamp(0.5f + 0.5f * (b - a) / k, 0.f, 1.f);
    return lerpF(b, a, h) - k * h * (1.f - h);
}

inline float sdCapsule(float px, float py, float ax, float ay, float bx, float by, float r) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = (denom > 1e-6f) ? std::clamp((pax * bax + pay * bay) / denom, 0.f, 1.f) : 0.f;
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy) - r;
}

inline float sdRoundBox(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::abs(px - cx) - (hx - r);
    const float qy = std::abs(py - cy) - (hy - r);
    const float ox = std::max(qx, 0.f);
    const float oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}

inline float evalWiiHandSdf(float px, float py) {
    // Classic Nintendo Wii pointing gloved hand silhouette (112x128 space, fingertip near (28, 16))
    const float indexFinger = sdCapsule(px, py, 28.f, 17.f, 44.f, 56.f, 9.2f);
    const float thumb       = sdCapsule(px, py, 19.f, 62.f, 41.f, 77.f, 8.8f);
    const float middleFing  = sdCapsule(px, py, 56.f, 47.f, 59.f, 64.f, 8.4f);
    const float ringFing    = sdCapsule(px, py, 70.f, 52.f, 72.f, 68.f, 8.0f);
    const float pinkyFing   = sdCapsule(px, py, 82.f, 61.f, 81.f, 75.f, 7.2f);
    const float palm        = sdRoundBox(px, py, 58.f, 77.f, 24.f, 21.f, 15.f);
    const float wrist       = sdRoundBox(px, py, 58.f, 102.f, 18.f, 9.5f, 6.5f);

    float d = smin(indexFinger, palm, 5.5f);
    d = smin(d, thumb, 5.5f);
    d = smin(d, middleFing, 4.0f);
    d = smin(d, ringFing, 3.8f);
    d = smin(d, pinkyFing, 3.5f);
    d = smin(d, wrist, 4.0f);
    return d;
}

inline void blendOver(std::uint8_t* dst, float sr, float sg, float sb, float sa) {
    if (sa <= 0.001f) return;
    const float da = dst[3] / 255.f;
    const float outA = sa + da * (1.f - sa);
    if (outA <= 0.001f) return;
    const float dr = dst[0] / 255.f;
    const float dg = dst[1] / 255.f;
    const float db = dst[2] / 255.f;
    const float r = (sr * sa + dr * da * (1.f - sa)) / outA;
    const float g = (sg * sa + dg * da * (1.f - sa)) / outA;
    const float b = (sb * sa + db * da * (1.f - sa)) / outA;
    dst[0] = clampU8(static_cast<int>(std::lround(r * 255.f)));
    dst[1] = clampU8(static_cast<int>(std::lround(g * 255.f)));
    dst[2] = clampU8(static_cast<int>(std::lround(b * 255.f)));
    dst[3] = clampU8(static_cast<int>(std::lround(outA * 255.f)));
}

// Procedurally bakes an iconic, ultra-crisp 2x supersampled Nintendo Wii P1 Hand Pointer (112x128 RGBA)
std::vector<std::uint8_t> bakeWiiHandCursorRgba(int& outW, int& outH) {
    constexpr int W = 112;
    constexpr int H = 128;
    outW = W;
    outH = H;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(W) * H * 4, 0);

    for (int y = 0; y < H; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        for (int x = 0; x < W; ++x) {
            const float fx = static_cast<float>(x) + 0.5f;
            std::uint8_t* dst = px.data() + (static_cast<std::size_t>(y) * W + x) * 4;

            // 1. Soft drop shadow beneath hand
            const float dShad = evalWiiHandSdf(fx - 3.5f, fy - 5.5f);
            if (dShad < 12.f) {
                const float sh = std::clamp(1.f - (dShad + 2.f) / 14.f, 0.f, 1.f);
                blendOver(dst, 0.04f, 0.10f, 0.18f, sh * sh * 0.34f);
            }

            // 2. Iconic Wii vibrant sky-blue outer outline (#00A6F5)
            const float d = evalWiiHandSdf(fx, fy);
            constexpr float kOutlineW = 4.2f;
            const float outlineCov = std::clamp(0.5f - (d - kOutlineW), 0.f, 1.f);
            if (outlineCov > 0.001f) {
                const float vt = std::clamp((fy - 10.f) / 104.f, 0.f, 1.f);
                blendOver(dst,
                          lerpF(0.06f, 0.02f, vt),
                          lerpF(0.72f, 0.56f, vt),
                          lerpF(1.00f, 0.94f, vt),
                          outlineCov);
            }

            // 3. Glossy pure white gloved hand interior with gentle spherical shading
            const float fillCov = std::clamp(0.5f - d, 0.f, 1.f);
            if (fillCov > 0.001f) {
                const float vt = std::clamp((fy - 12.f) / 100.f, 0.f, 1.f);
                const float innerRim = std::clamp((-d) / 5.5f, 0.f, 1.f);
                float wr = lerpF(0.92f, 1.00f, innerRim) - 0.05f * vt;
                float wg = lerpF(0.96f, 1.00f, innerRim) - 0.04f * vt;
                float wb = lerpF(1.00f, 1.00f, innerRim) - 0.01f * vt;

                // Subtle sky-tinted finger fold creases between folded fingers
                const float c1 = sdCapsule(fx, fy, 49.f, 52.f, 51.f, 65.f, 1.1f);
                const float c2 = sdCapsule(fx, fy, 64.f, 53.f, 65.f, 67.f, 1.1f);
                const float c3 = sdCapsule(fx, fy, 76.f, 60.f, 76.f, 72.f, 1.1f);
                const float crease = std::min({c1, c2, c3});
                if (crease < 1.2f) {
                    const float ca = std::clamp(1.f - (crease + 0.4f) / 1.6f, 0.f, 1.f) * 0.42f;
                    wr = lerpF(wr, 0.48f, ca);
                    wg = lerpF(wg, 0.72f, ca);
                    wb = lerpF(wb, 0.92f, ca);
                }

                // Wrist cuff subtle light-blue separator line
                const float cuffLine = sdCapsule(fx, fy, 44.f, 96.f, 72.f, 96.f, 1.0f);
                if (cuffLine < 1.0f) {
                    const float ca = std::clamp(1.f - (cuffLine + 0.3f) / 1.3f, 0.f, 1.f) * 0.45f;
                    wr = lerpF(wr, 0.38f, ca);
                    wg = lerpF(wg, 0.68f, ca);
                    wb = lerpF(wb, 0.92f, ca);
                }

                // Iconic Wii Player "1" numeral in bright cyan-blue on the palm
                const float stem1 = sdCapsule(fx, fy, 58.f, 74.f, 58.f, 89.f, 2.0f);
                const float flag1 = sdCapsule(fx, fy, 53.5f, 77.f, 58.f, 73.5f, 1.8f);
                const float base1 = sdCapsule(fx, fy, 54.f, 89.5f, 62.f, 89.5f, 1.7f);
                const float dOne = std::min({stem1, flag1, base1});
                if (dOne < 1.0f) {
                    const float oa = std::clamp(0.5f - dOne, 0.f, 1.f);
                    wr = lerpF(wr, 0.04f, oa);
                    wg = lerpF(wg, 0.62f, oa);
                    wb = lerpF(wb, 0.94f, oa);
                }

                blendOver(dst, wr, wg, wb, fillCov);
            }
        }
    }
    return px;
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

void drawWifiArcThemed(nxui::Renderer& r, float cx, float cy, float radius, float thickness, const nxui::Color& col) {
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
                     const TopCategoryBar::SystemStatus& sys, float darkT, float alpha) {
    const nxui::Color onCol = lerpColor(nxui::Color(0.08f, 0.56f, 0.86f, 0.96f * alpha),
                                        nxui::Color(0.28f, 0.82f, 1.00f, 0.98f * alpha), darkT);
    const nxui::Color dimCol = lerpColor(nxui::Color(0.45f, 0.53f, 0.62f, 0.32f * alpha),
                                         nxui::Color(0.60f, 0.68f, 0.78f, 0.28f * alpha), darkT);
    const nxui::Color neutralCol = lerpColor(nxui::Color(0.24f, 0.31f, 0.40f, 0.92f * alpha),
                                             nxui::Color(0.84f, 0.90f, 0.96f, 0.94f * alpha), darkT);

    if (sys.airplaneMode) {
        r.drawLine({cx - 7.f, cy}, {cx + 7.f, cy}, neutralCol, 2.0f);
        r.drawTriangle({cx + 2.f, cy}, {cx - 2.f, cy - 6.5f}, {cx - 0.5f, cy}, neutralCol);
        r.drawTriangle({cx + 2.f, cy}, {cx - 2.f, cy + 6.5f}, {cx - 0.5f, cy}, neutralCol);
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
            drawWifiArcThemed(r, cx, originY, kRadii[i], 1.6f, (i < bars) ? onCol : dimCol);
        }
    } else {
        r.drawCircle({cx, originY}, 1.5f, dimCol, 10);
        for (int i = 0; i < 3; ++i) {
            drawWifiArcThemed(r, cx, originY, kRadii[i], 1.5f, dimCol);
        }
        r.drawLine({cx - 6.5f, cy + 5.5f}, {cx + 6.5f, cy - 5.5f}, neutralCol, 1.6f);
    }
}

void drawWiiBatteryIcon(nxui::Renderer& r, float x0, float cy, int percent, bool charging,
                        float darkT, float alpha) {
    constexpr float bw = 22.f;
    constexpr float bh = 12.f;
    const float y0 = cy - bh * 0.5f;
    const nxui::Color borderCol = lerpColor(nxui::Color(0.24f, 0.32f, 0.42f, 0.92f * alpha),
                                            nxui::Color(0.84f, 0.90f, 0.96f, 0.94f * alpha), darkT);

    r.drawRoundedRectOutline({x0, y0, bw, bh}, borderCol, 2.5f, 1.5f);
    r.drawRoundedRect({x0 + bw + 0.5f, cy - 2.5f, 2.2f, 5.f}, borderCol, 1.f);

    if (percent >= 0) {
        const float frac = std::clamp(static_cast<float>(percent) / 100.f, 0.f, 1.f);
        const float fw = (bw - 4.5f) * frac;
        if (fw >= 1.f) {
            nxui::Color fillCol = lerpColor(nxui::Color(0.14f, 0.62f, 0.90f, 0.96f * alpha),
                                            nxui::Color(0.26f, 0.80f, 1.00f, 0.98f * alpha), darkT);
            if (charging) fillCol = nxui::Color(0.18f, 0.82f, 0.48f, 0.98f * alpha);
            else if (percent <= 15) fillCol = nxui::Color(0.95f, 0.28f, 0.28f, 0.98f * alpha);
            r.drawRoundedRect({x0 + 2.2f, cy - 3.6f, fw, 7.2f}, fillCol, 1.2f);
        }
    }
}

void drawSunMoonIcon(nxui::Renderer& r, float cx, float cy, float darkT,
                     const nxui::Color& bgCol, float alpha) {
    if (darkT > 0.5f) {
        // Sleek crescent moon icon (Dark Mode)
        const nxui::Color moonCol(0.42f, 0.84f, 1.0f, alpha);
        r.drawCircle({cx, cy}, 7.2f, moonCol, 18);
        r.drawCircle({cx + 3.2f, cy - 2.2f}, 6.0f, bgCol, 18);
    } else {
        // Crisp warm sun icon (Light Mode)
        const nxui::Color sunCol(0.96f, 0.66f, 0.14f, alpha);
        r.drawCircle({cx, cy}, 4.6f, sunCol, 16);
        constexpr float r0 = 6.4f, r1 = 8.4f;
        for (int i = 0; i < 8; ++i) {
            const float ang = static_cast<float>(i) * (3.14159265f * 0.25f);
            r.drawLine({cx + std::cos(ang) * r0, cy + std::sin(ang) * r0},
                       {cx + std::cos(ang) * r1, cy + std::sin(ang) * r1},
                       sunCol, 1.5f);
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
                       bool pressed, float pulse, float darkT, float alpha) {
    const float rad = rect.height * 0.5f;

    // Soft outer shadow + pulsing Wii cyan halo
    r.drawRoundedRect({rect.x, rect.y + 4.f, rect.width, rect.height},
                      nxui::Color(0.02f, 0.06f, 0.12f, lerpF(0.20f, 0.46f, darkT) * alpha), rad);
    if (primaryCyan) {
        r.drawRoundedRect({rect.x - 6.f, rect.y - 6.f, rect.width + 12.f, rect.height + 12.f},
                          nxui::Color(0.08f, 0.72f, 1.0f, (pressed ? 0.36f : 0.24f) * pulse * alpha), rad + 6.f);
        r.drawRoundedRect({rect.x - 2.5f, rect.y - 2.5f, rect.width + 5.f, rect.height + 5.f},
                          nxui::Color(0.24f, 0.84f, 1.0f, (pressed ? 0.46f : 0.34f) * pulse * alpha), rad + 2.5f);
    }

    const nxui::Color secLight = pressed
        ? nxui::Color(0.84f, 0.90f, 0.96f, 0.98f * alpha)
        : nxui::Color(0.95f, 0.97f, 0.99f, 0.98f * alpha);
    const nxui::Color secDark = pressed
        ? nxui::Color(0.20f, 0.27f, 0.37f, 0.98f * alpha)
        : nxui::Color(0.15f, 0.20f, 0.28f, 0.98f * alpha);

    const nxui::Color bodyCol = primaryCyan
        ? (pressed ? nxui::Color(0.05f, 0.54f, 0.86f, 0.98f * alpha)
                   : nxui::Color(0.08f, 0.65f, 0.96f, 0.98f * alpha))
        : lerpColor(secLight, secDark, darkT);
    r.drawRoundedRect(rect, bodyCol, rad);

    // Classic Wii upper half glossy glass highlight
    const nxui::Rect gloss{rect.x + 8.f, rect.y + 3.f, std::max(0.f, rect.width - 16.f), rect.height * 0.44f};
    if (gloss.width > 8.f) {
        const float glossA = primaryCyan ? 0.26f : lerpF(0.76f, 0.14f, darkT);
        r.drawRoundedRect(gloss, nxui::Color(1.f, 1.f, 1.f, glossA * alpha), gloss.height * 0.5f);
    }

    const nxui::Color rimCol = primaryCyan
        ? nxui::Color(0.56f, 0.93f, 1.0f, 0.96f * alpha)
        : lerpColor(nxui::Color(0.32f, 0.68f, 0.90f, 0.86f * alpha),
                    nxui::Color(0.30f, 0.68f, 0.92f, 0.80f * alpha), darkT);
    r.drawRoundedRectOutline(rect, rimCol, rad, primaryCyan ? 2.6f : 2.2f);
}

void drawMetadataPillRow(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                         float centerX, float y, float maxWidth,
                         const cards::Game& item, Category category,
                         bool isMounted, bool isRunning,
                         bool hasNextendo, const cards::OnlineTitleCounts& onlineCounts,
                         float darkT, float alpha) {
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
    const bool showNx = hasNextendo;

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

    const float textScale = 0.74f;
    const float pillH = 28.f;
    const float pillR = pillH * 0.5f;
    const float gap = 8.f;

    if (showVer) {
        PillSpec p;
        const std::string base = (category == Category::AppletNro) ? verTag : ("Update " + verTag);
        if (hasUpdAlert) {
            p.text = "! " + base + " -> " + item.xciLatestVersion;
            p.bg = lerpColor(nxui::Color(1.0f, 0.94f, 0.80f, 0.98f * alpha),
                             nxui::Color(0.28f, 0.19f, 0.08f, 0.96f * alpha), darkT);
            p.border = nxui::Color(0.95f, 0.66f, 0.18f, 0.95f * alpha);
            p.fg = lerpColor(nxui::Color(0.58f, 0.34f, 0.04f, alpha),
                             nxui::Color(1.0f, 0.88f, 0.64f, alpha), darkT);
        } else {
            p.text = base;
            p.bg = lerpColor(nxui::Color(0.90f, 0.93f, 0.97f, 0.98f * alpha),
                             nxui::Color(0.14f, 0.19f, 0.27f, 0.96f * alpha), darkT);
            p.border = lerpColor(nxui::Color(0.68f, 0.75f, 0.84f, 0.92f * alpha),
                                 nxui::Color(0.32f, 0.42f, 0.54f, 0.88f * alpha), darkT);
            p.fg = lerpColor(nxui::Color(0.22f, 0.29f, 0.38f, alpha),
                             nxui::Color(0.88f, 0.93f, 0.98f, alpha), darkT);
        }
        p.width = subFont->measure(p.text).x * textScale + 24.f;
        pills.push_back(std::move(p));
    }

    if (showDlc) {
        PillSpec p;
        p.text = "DLC";
        p.bg = nxui::Color(0.08f, 0.66f, 0.96f, 0.96f * alpha);
        p.border = nxui::Color(0.42f, 0.88f, 1.0f, 0.95f * alpha);
        p.fg = nxui::Color(1.f, 1.f, 1.f, alpha);
        p.width = boldFont->measure(p.text).x * 0.68f + 22.f;
        pills.push_back(std::move(p));
    }

    if (showSize) {
        PillSpec p;
        p.text = formatSizeTag(item.xciSizeBytes);
        p.bg = lerpColor(nxui::Color(0.86f, 0.95f, 1.0f, 0.98f * alpha),
                         nxui::Color(0.08f, 0.24f, 0.38f, 0.96f * alpha), darkT);
        p.border = nxui::Color(0.26f, 0.74f, 0.98f, 0.92f * alpha);
        p.fg = lerpColor(nxui::Color(0.04f, 0.42f, 0.68f, alpha),
                         nxui::Color(0.76f, 0.94f, 1.0f, alpha), darkT);
        p.width = boldFont->measure(p.text).x * 0.68f + 24.f;
        pills.push_back(std::move(p));
    }

    if (showInserted) {
        PillSpec p;
        p.text = "INSERTADO";
        p.bg = nxui::Color(0.05f, 0.60f, 0.90f, 0.98f * alpha);
        p.border = nxui::Color(0.48f, 0.90f, 1.0f, 0.98f * alpha);
        p.fg = nxui::Color(1.f, 1.f, 1.f, alpha);
        p.hasDot = true;
        p.dotCol = nxui::Color(0.68f, 0.98f, 1.0f, alpha);
        p.width = boldFont->measure(p.text).x * 0.66f + 32.f;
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

    if (showNx) {
        const bool anyActive = onlineCounts.anyActive();
        PillSpec p;
        p.text = cards::formatOnlinePlayersLabel(onlineCounts);
        p.bg = anyActive
            ? lerpColor(nxui::Color(0.86f, 0.97f, 0.91f, 0.98f * alpha),
                        nxui::Color(0.08f, 0.24f, 0.16f, 0.96f * alpha), darkT)
            : lerpColor(nxui::Color(0.90f, 0.93f, 0.96f, 0.96f * alpha),
                        nxui::Color(0.11f, 0.15f, 0.21f, 0.92f * alpha), darkT);
        p.border = anyActive
            ? nxui::Color(0.24f, 0.84f, 0.50f, 0.92f * alpha)
            : nxui::Color(0.48f, 0.58f, 0.68f, 0.72f * alpha);
        p.fg = anyActive
            ? lerpColor(nxui::Color(0.08f, 0.46f, 0.24f, alpha),
                        nxui::Color(0.76f, 0.98f, 0.84f, alpha), darkT)
            : lerpColor(nxui::Color(0.24f, 0.34f, 0.44f, alpha),
                        nxui::Color(0.78f, 0.86f, 0.94f, alpha), darkT);
        p.hasDot = true;
        p.dotCol = anyActive
            ? nxui::Color(0.20f, 0.88f, 0.48f, alpha)
            : nxui::Color(0.50f, 0.62f, 0.74f, alpha);
        p.width = subFont->measure(p.text).x * textScale + 28.f;
        pills.push_back(std::move(p));
    }

    float totalW = 0.f;
    for (std::size_t i = 0; i < pills.size(); ++i) {
        totalW += pills[i].width;
        if (i + 1 < pills.size()) totalW += gap;
    }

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
        if (p.hasDot) {
            constexpr float dotR = 3.5f;
            const float innerW = dotR * 2.f + 6.f + tsz.x * textScale;
            const float x0 = rc.x + (rc.width - innerW) * 0.5f;
            r.drawCircle({x0 + dotR, rc.y + pillH * 0.5f}, dotR, p.dotCol, 12);
            r.drawText(p.text, {x0 + dotR * 2.f + 6.f, rc.y + (pillH - tsz.y * textScale) * 0.5f},
                       subFont, p.fg, textScale);
        } else {
            r.drawText(p.text, {rc.x + (rc.width - tsz.x * textScale) * 0.5f,
                                rc.y + (pillH - tsz.y * textScale) * 0.5f},
                       subFont, p.fg, textScale);
        }
        cx += p.width + gap;
    }
}

void buildScanlineBg(std::vector<std::uint8_t>& px, int W, int H,
                     float r0, float g0, float b0,
                     float r1, float g1, float b1,
                     int stripePeriod, int stripeThick,
                     float stripeDeltaR, float stripeDeltaG, float stripeDeltaB) {
    px.assign(static_cast<std::size_t>(W) * H * 4, 255);
    for (int y = 0; y < H; ++y) {
        const float vt = static_cast<float>(y) / static_cast<float>(H - 1);
        float r = lerpF(r0, r1, vt);
        float g = lerpF(g0, g1, vt);
        float b = lerpF(b0, b1, vt);
        if ((y % stripePeriod) < stripeThick) {
            r += stripeDeltaR;
            g += stripeDeltaG;
            b += stripeDeltaB;
        }
        const auto cr = clampU8(static_cast<int>(std::lround(r)));
        const auto cg = clampU8(static_cast<int>(std::lround(g)));
        const auto cb = clampU8(static_cast<int>(std::lround(b)));
        for (int x = 0; x < W; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 4;
            px[idx + 0] = cr;
            px[idx + 1] = cg;
            px[idx + 2] = cb;
            px[idx + 3] = 255;
        }
    }
}

} // namespace

// ===========================================================================
// GPU Pre-baked Backdrop Textures (Light + Dark) & Wii Hand Pointer Cursor
// ===========================================================================

void WiiChannelView::initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    std::vector<std::uint8_t> px;

    if (!m_menuBgLightTex.valid()) {
        buildScanlineBg(px, 16, 720, 248.f, 250.f, 253.f, 229.f, 234.f, 241.f, 6, 2, -5.5f, -5.0f, -4.5f);
        m_menuBgLightTex.loadFromPixels(gpu, ren, px.data(), 16, 720);
    }
    if (!m_menuBgDarkTex.valid()) {
        buildScanlineBg(px, 16, 720, 17.f, 22.f, 32.f, 10.f, 14.f, 21.f, 6, 2, 4.5f, 5.5f, 7.0f);
        m_menuBgDarkTex.loadFromPixels(gpu, ren, px.data(), 16, 720);
    }
    if (!m_channelBgLightTex.valid()) {
        buildScanlineBg(px, 16, 720, 252.f, 253.f, 255.f, 238.f, 243.f, 249.f, 8, 1, -4.5f, -4.0f, -3.5f);
        m_channelBgLightTex.loadFromPixels(gpu, ren, px.data(), 16, 720);
    }
    if (!m_channelBgDarkTex.valid()) {
        buildScanlineBg(px, 16, 720, 18.f, 25.f, 37.f, 11.f, 15.f, 23.f, 8, 1, 5.0f, 6.0f, 8.0f);
        m_channelBgDarkTex.loadFromPixels(gpu, ren, px.data(), 16, 720);
    }
    if (!m_handCursorTex.valid()) {
        int hw = 0, hh = 0;
        const std::vector<std::uint8_t> handRgba = bakeWiiHandCursorRgba(hw, hh);
        m_handCursorTex.loadFromPixels(gpu, ren, handRgba.data(), hw, hh);
    }
}

void WiiChannelView::clearGpuResources() {
    m_menuBgLightTex = nxui::Texture{};
    m_menuBgDarkTex = nxui::Texture{};
    m_channelBgLightTex = nxui::Texture{};
    m_channelBgDarkTex = nxui::Texture{};
    m_handCursorTex = nxui::Texture{};
}

// ===========================================================================
// Fixed 3x2 Grid Geometry, Pagination & Theme Mode
// ===========================================================================

void WiiChannelView::setDarkMode(bool dark, bool animate) {
    m_darkMode = dark;
    if (!animate) {
        m_darkBlend = dark ? 1.f : 0.f;
    }
}

bool WiiChannelView::toggleDarkMode() {
    m_darkMode = !m_darkMode;
    return m_darkMode;
}

void WiiChannelView::triggerEntranceAnim() {
    m_enterAnimActive = true;
    m_enterAnimElapsed = 0.f;
}

int WiiChannelView::totalPages(int itemCount) const {
    if (itemCount <= 0) return 1;
    return (itemCount + kChannelsPerPage - 1) / kChannelsPerPage;
}

int WiiChannelView::pageForIndex(int itemIdx) const {
    if (itemIdx <= 0) return 0;
    return itemIdx / kChannelsPerPage;
}

nxui::Rect WiiChannelView::computeCellRect(int slotInPage) const {
    const int clampedSlot = std::clamp(slotInPage, 0, kChannelsPerPage - 1);
    const int col = clampedSlot % kGridCols;
    const int row = clampedSlot / kGridCols;

    // Generous 3x2 Wii TV-frame layout centered cleanly between top bar (y=84) and bottom curved tray (y=582)
    constexpr float areaX = 82.f;
    constexpr float areaY = 98.f;
    constexpr float areaW = 1116.f;
    constexpr float areaH = 472.f;
    constexpr float gapX = 28.f;
    constexpr float gapY = 24.f;

    const float cellW = (areaW - gapX * static_cast<float>(kGridCols - 1)) / static_cast<float>(kGridCols);
    constexpr float cellH = 200.f; // 353 x 200 px => crisp 16:9 Wii Channel aspect ratio

    const float usedH = cellH * static_cast<float>(kGridRows) + gapY * static_cast<float>(kGridRows - 1);
    const float startY = areaY + (areaH - usedH) * 0.5f;

    return nxui::Rect{
        areaX + static_cast<float>(col) * (cellW + gapX),
        startY + static_cast<float>(row) * (cellH + gapY),
        cellW,
        cellH,
    };
}

nxui::Rect WiiChannelView::computeCellRectForIndex(int itemIdx) const {
    const int slot = (itemIdx >= 0) ? (itemIdx % kChannelsPerPage) : 0;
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

    if (itemCount > 0 && !m_cursorInit) {
        const nxui::Rect rc = computeCellRectForIndex(std::clamp(selectedIndex, 0, itemCount - 1));
        m_cursorX = rc.x + rc.width * 0.60f;
        m_cursorY = rc.y + rc.height * 0.56f;
        m_cursorInit = true;
    }
}

void WiiChannelView::onCategoryChanged(int selectedIndex, int itemCount) {
    forceCloseChannel();
    m_slotHover.fill(0.f);
    m_prevPage = pageForIndex(selectedIndex);
    m_currentPage = std::clamp(m_prevPage, 0, std::max(0, totalPages(itemCount) - 1));
    m_pageSlideT = 1.f;
    m_pageSlideDir = 0;
    m_cursorInit = false;
    syncSelection(selectedIndex, itemCount, false);
    triggerEntranceAnim();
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

    // 1. Light <-> Dark theme smooth 300ms transition
    const float darkTarget = m_darkMode ? 1.f : 0.f;
    if (std::abs(m_darkBlend - darkTarget) > 0.002f) {
        const float step = clampedDt / 0.30f;
        if (m_darkBlend < darkTarget) m_darkBlend = std::min(darkTarget, m_darkBlend + step);
        else m_darkBlend = std::max(darkTarget, m_darkBlend - step);
        animating = true;
    } else {
        m_darkBlend = darkTarget;
    }

    // 2. Top category tab indicator smooth glide
    const float tabTarget = static_cast<float>(static_cast<int>(activeCategory));
    const float tabK = 1.f - std::exp(-16.f * clampedDt);
    m_tabPos += (tabTarget - m_tabPos) * tabK;
    if (std::abs(tabTarget - m_tabPos) > 0.002f) {
        animating = true;
    } else {
        m_tabPos = tabTarget;
    }

    // 3. Per-channel staggered Zoom-In entrance animation (~0.62 s total for 6 tiles)
    if (m_enterAnimActive) {
        m_enterAnimElapsed += clampedDt;
        if (m_enterAnimElapsed >= 0.64f) {
            m_enterAnimActive = false;
            m_enterAnimElapsed = 10.f;
        } else {
            animating = true;
        }
    }

    // 4. Keep active page synced to selection
    syncSelection(selectedIndex, itemCount, /*animatePage=*/true);

    // 5. Page horizontal slide (280 ms ease-out)
    if (m_pageSlideT < 1.f) {
        m_pageSlideT = std::min(1.f, m_pageSlideT + clampedDt / 0.28f);
        animating = true;
    }

    // 6. Per-slot hover scale spring (1.0 -> 1.05) + gliding Wii Hand Cursor
    const int activeSlot = (itemCount > 0 && selectedIndex >= 0 && selectedIndex < itemCount &&
                            pageForIndex(selectedIndex) == m_currentPage)
        ? (selectedIndex % kChannelsPerPage) : -1;
    const float hoverK = 1.f - std::exp(-18.f * clampedDt);
    for (int i = 0; i < kChannelsPerPage; ++i) {
        const float target = (i == activeSlot && m_channelPhase == ChannelPhase::Closed) ? 1.f : 0.f;
        m_slotHover[static_cast<std::size_t>(i)] += (target - m_slotHover[static_cast<std::size_t>(i)]) * hoverK;
        if (std::abs(target - m_slotHover[static_cast<std::size_t>(i)]) > 0.003f) {
            animating = true;
        } else {
            m_slotHover[static_cast<std::size_t>(i)] = target;
        }
    }

    if (activeSlot >= 0) {
        const nxui::Rect cell = computeCellRect(activeSlot);
        const float tx = cell.x + cell.width * 0.62f;
        const float ty = cell.y + cell.height * 0.58f;
        if (!m_cursorInit) {
            m_cursorX = tx;
            m_cursorY = ty;
            m_cursorInit = true;
        } else {
            const float ck = 1.f - std::exp(-20.f * clampedDt);
            m_cursorX += (tx - m_cursorX) * ck;
            m_cursorY += (ty - m_cursorY) * ck;
            if (std::abs(tx - m_cursorX) + std::abs(ty - m_cursorY) > 0.4f) {
                animating = true;
            } else {
                m_cursorX = tx;
                m_cursorY = ty;
            }
        }
    }

    const float cursorTargetA = (activeSlot >= 0 && m_channelPhase == ChannelPhase::Closed) ? 1.f : 0.f;
    if (std::abs(m_cursorAlpha - cursorTargetA) > 0.003f) {
        const float step = clampedDt / 0.16f;
        if (m_cursorAlpha < cursorTargetA) m_cursorAlpha = std::min(cursorTargetA, m_cursorAlpha + step);
        else m_cursorAlpha = std::max(cursorTargetA, m_cursorAlpha - step);
        animating = true;
    } else {
        m_cursorAlpha = cursorTargetA;
    }

    // 7. Full-screen Channel Zoom-In (360 ms) / Zoom-Out (340 ms)
    if (m_channelPhase == ChannelPhase::Opening) {
        m_channelAnimT = std::min(1.f, m_channelAnimT + clampedDt / 0.36f);
        if (m_channelAnimT >= 1.f) {
            m_channelAnimT = 1.f;
            m_channelPhase = ChannelPhase::Open;
        } else {
            animating = true;
        }
    } else if (m_channelPhase == ChannelPhase::Closing) {
        m_channelOriginRect = computeCellRectForIndex(selectedIndex);
        m_channelAnimT = std::max(0.f, m_channelAnimT - clampedDt / 0.34f);
        if (m_channelAnimT <= 0.f) {
            m_channelAnimT = 0.f;
            m_channelPhase = ChannelPhase::Closed;
        } else {
            animating = true;
        }
    }

    // 8. Smooth horizontal slide when switching channels (< / >) inside Full-Screen mode
    if (std::abs(m_channelSlide) > 0.003f) {
        m_channelSlide *= std::exp(-15.f * clampedDt);
        if (std::abs(m_channelSlide) <= 0.003f) m_channelSlide = 0.f;
        else animating = true;
    }

    return animating;
}

bool WiiChannelView::isAnimating() const {
    const float darkTarget = m_darkMode ? 1.f : 0.f;
    if (std::abs(m_darkBlend - darkTarget) > 0.002f) return true;
    if (m_enterAnimActive) return true;
    if (std::abs(m_tabPos - std::round(m_tabPos)) > 0.002f) return true;
    if (m_pageSlideT < 0.999f) return true;
    if (m_channelPhase == ChannelPhase::Opening || m_channelPhase == ChannelPhase::Closing) return true;
    if (std::abs(m_channelSlide) > 0.003f) return true;
    if (m_cursorAlpha > 0.004f && m_cursorAlpha < 0.996f) return true;
    for (float v : m_slotHover) {
        if (v > 0.004f && v < 0.996f) return true;
    }
    return false;
}

// ===========================================================================
// Backdrops (Light <-> Dark Blended) & Top / Bottom Wii Chrome Bars
// ===========================================================================

void WiiChannelView::drawWiiBackdrop(nxui::Renderer& r, float alpha) const {
    if (alpha <= 0.005f) return;
    const float darkT = easeInOutCubic(m_darkBlend);
    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};

    if (darkT < 0.995f) {
        if (m_menuBgLightTex.valid()) {
            r.drawTexture(&m_menuBgLightTex, screen, nxui::Color(1.f, 1.f, 1.f, alpha * (1.f - darkT)));
        } else {
            r.drawGradientRect(screen,
                               nxui::Color(0.97f, 0.98f, 0.99f, alpha * (1.f - darkT)),
                               nxui::Color(0.90f, 0.92f, 0.95f, alpha * (1.f - darkT)));
        }
    }
    if (darkT > 0.005f) {
        if (m_menuBgDarkTex.valid()) {
            r.drawTexture(&m_menuBgDarkTex, screen, nxui::Color(1.f, 1.f, 1.f, alpha * darkT));
        } else {
            r.drawGradientRect(screen,
                               nxui::Color(0.065f, 0.085f, 0.125f, alpha * darkT),
                               nxui::Color(0.038f, 0.052f, 0.082f, alpha * darkT));
        }
    }
}

void WiiChannelView::drawChannelBackdrop(nxui::Renderer& r, const nxui::Rect& bounds, float radius,
                                         const cards::Game& item, const nxui::Texture* watermarkTex,
                                         float alpha) const {
    if (alpha <= 0.005f) return;
    const float darkT = easeInOutCubic(m_darkBlend);

    const nxui::Color baseTop = lerpColor(nxui::Color(0.985f, 0.992f, 1.0f, alpha),
                                          nxui::Color(0.070f, 0.098f, 0.145f, alpha), darkT);
    const nxui::Color baseBot = lerpColor(nxui::Color(0.925f, 0.945f, 0.972f, alpha),
                                          nxui::Color(0.042f, 0.058f, 0.090f, alpha), darkT);
    if (radius > 0.5f) {
        r.drawRoundedRect(bounds, baseTop, radius);
    } else {
        r.drawGradientRect(bounds, baseTop, baseBot);
    }

    if (bounds.width > 64.f && bounds.height > 64.f) {
        r.pushClipRect(bounds);
        if (darkT < 0.995f && m_channelBgLightTex.valid()) {
            r.drawTexture(&m_channelBgLightTex, bounds, nxui::Color(1.f, 1.f, 1.f, 0.96f * alpha * (1.f - darkT)));
        }
        if (darkT > 0.005f && m_channelBgDarkTex.valid()) {
            r.drawTexture(&m_channelBgDarkTex, bounds, nxui::Color(1.f, 1.f, 1.f, 0.96f * alpha * darkT));
        }

        // Soft geometric diagonal accent lines & concentric Wii rings
        const nxui::Color diagCol = lerpColor(nxui::Color(0.76f, 0.86f, 0.95f, 0.22f * alpha),
                                              nxui::Color(0.20f, 0.58f, 0.88f, 0.14f * alpha), darkT);
        for (int i = -2; i <= 5; ++i) {
            const float x0 = bounds.x + static_cast<float>(i) * 240.f;
            r.drawLine({x0, bounds.y}, {x0 + bounds.height * 0.65f, bounds.bottom()}, diagCol, 1.2f);
        }

        const nxui::Color ringCol = lerpColor(nxui::Color(0.68f, 0.84f, 0.96f, 0.14f * alpha),
                                              nxui::Color(0.14f, 0.64f, 0.96f, 0.08f * alpha), darkT);
        r.drawCircle({bounds.x + bounds.width * 0.10f, bounds.y + bounds.height * 0.16f},
                     bounds.height * 0.32f, ringCol, 36);
        r.drawCircle({bounds.x + bounds.width * 0.90f, bounds.y + bounds.height * 0.22f},
                     bounds.height * 0.28f, ringCol, 36);

        // Subtle translucent game art watermark behind showcase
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
                                         nxui::Color(0.88f, 0.94f, 1.0f, lerpF(0.085f, 0.10f, darkT) * alpha));
        }

        (void)item;
        r.popClipRect();
    }
}

void WiiChannelView::drawTopBar(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
                                const DrawParams& params, float alpha) {
    if (alpha <= 0.005f) return;
    const float darkT = easeInOutCubic(m_darkBlend);

    // Top bar frosted header strip
    const nxui::Color barTop = lerpColor(nxui::Color(0.99f, 0.995f, 1.0f, 0.94f * alpha),
                                         nxui::Color(0.085f, 0.112f, 0.162f, 0.95f * alpha), darkT);
    const nxui::Color barBot = lerpColor(nxui::Color(0.93f, 0.95f, 0.98f, 0.90f * alpha),
                                         nxui::Color(0.058f, 0.078f, 0.118f, 0.92f * alpha), darkT);
    r.drawGradientRect({0.f, 0.f, 1280.f, 82.f}, barTop, barBot);
    r.drawRect({0.f, 81.f, 1280.f, 1.5f},
               lerpColor(nxui::Color(0.76f, 0.82f, 0.89f, 0.85f * alpha),
                         nxui::Color(0.18f, 0.30f, 0.44f, 0.72f * alpha), darkT));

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

        const nxui::Color brandLeft = lerpColor(nxui::Color(0.11f, 0.16f, 0.24f, alpha),
                                                nxui::Color(0.96f, 0.98f, 1.00f, alpha), darkT);
        const nxui::Color brandRight = lerpColor(nxui::Color(0.02f, 0.62f, 0.94f, alpha),
                                                 nxui::Color(0.20f, 0.76f, 1.00f, alpha), darkT);
        r.drawText(leftPart, {bx, by}, titleFont, brandLeft, brandScale);
        r.drawText(rightPart, {bx + lsz.x * brandScale, by}, titleFont, brandRight, brandScale);

        if (subFont) {
            r.drawText("[+] Opciones", {bx + 2.f, by + lsz.y * brandScale - 2.f}, subFont,
                       lerpColor(nxui::Color(0.42f, 0.50f, 0.60f, 0.90f * alpha),
                                 nxui::Color(0.60f, 0.72f, 0.84f, 0.90f * alpha), darkT),
                       0.64f);
        }

        m_settingsRect = {bx - 6.f, 10.f, (lsz.x + rsz.x) * brandScale + 24.f, 62.f};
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

    auto drawShoulder = [&](float cx, const char* txt) {
        const nxui::Rect box{cx - kBadgeW * 0.5f, barCy - kBadgeH * 0.5f, kBadgeW, kBadgeH};
        r.drawRoundedRect(box,
                          lerpColor(nxui::Color(0.95f, 0.97f, 0.99f, 0.96f * alpha),
                                    nxui::Color(0.11f, 0.15f, 0.22f, 0.96f * alpha), darkT),
                          6.f);
        r.drawRoundedRectOutline(box,
                                 lerpColor(nxui::Color(0.62f, 0.70f, 0.80f, 0.90f * alpha),
                                           nxui::Color(0.32f, 0.44f, 0.58f, 0.85f * alpha), darkT),
                                 6.f, 1.4f);
        if (tabFont) {
            const float sc = 0.64f;
            const nxui::Vec2 sz = tabFont->measure(txt);
            r.drawText(txt, {cx - sz.x * sc * 0.5f, barCy - sz.y * sc * 0.5f},
                       tabFont,
                       lerpColor(nxui::Color(0.24f, 0.32f, 0.42f, alpha),
                                 nxui::Color(0.86f, 0.92f, 0.98f, alpha), darkT),
                       sc);
        }
    };
    drawShoulder(kBarX - kBadgeGap - kBadgeW * 0.5f, "L");
    drawShoulder(kBarX + kBarW + kBadgeGap + kBadgeW * 0.5f, "R");

    const nxui::Rect pill{kBarX, kBarY, kBarW, kBarH};
    r.drawRoundedRect({pill.x, pill.y + 2.f, pill.width, pill.height},
                      nxui::Color(0.05f, 0.10f, 0.18f, lerpF(0.10f, 0.30f, darkT) * alpha), kBarH * 0.5f);
    r.drawRoundedRect(pill,
                      lerpColor(nxui::Color(0.88f, 0.91f, 0.95f, 0.96f * alpha),
                                nxui::Color(0.10f, 0.14f, 0.20f, 0.96f * alpha), darkT),
                      kBarH * 0.5f);
    r.drawRoundedRectOutline(pill,
                             lerpColor(nxui::Color(0.70f, 0.77f, 0.85f, 0.92f * alpha),
                                       nxui::Color(0.26f, 0.36f, 0.48f, 0.86f * alpha), darkT),
                             kBarH * 0.5f, 1.4f);

    const float activeX = kBarX + m_tabPos * kTabW;
    const nxui::Rect actRc{activeX + 3.f, kBarY + 3.f, kTabW - 6.f, kBarH - 6.f};
    const float actR = actRc.height * 0.5f;
    r.drawRoundedRect({actRc.x - 2.f, actRc.y - 2.f, actRc.width + 4.f, actRc.height + 4.f},
                      nxui::Color(0.10f, 0.72f, 1.0f, 0.24f * alpha), actR + 2.f);
    r.drawRoundedRect(actRc, nxui::Color(0.06f, 0.64f, 0.95f, 0.98f * alpha), actR);
    r.drawRoundedRect({actRc.x + 6.f, actRc.y + 2.f, actRc.width - 12.f, actRc.height * 0.42f},
                      nxui::Color(1.f, 1.f, 1.f, 0.22f * alpha), actR * 0.42f);
    r.drawRoundedRectOutline(actRc, nxui::Color(0.48f, 0.90f, 1.0f, 0.94f * alpha), actR, 1.4f);

    const int activeIdx = static_cast<int>(params.activeCategory);
    const nxui::Color inactiveTabCol = lerpColor(nxui::Color(0.28f, 0.35f, 0.45f, alpha),
                                                 nxui::Color(0.70f, 0.76f, 0.84f, alpha), darkT);
    for (int i = 0; i < TopCategoryBar::kTabCount; ++i) {
        const nxui::Rect tr{kBarX + static_cast<float>(i) * kTabW, kBarY, kTabW, kBarH};
        m_tabRects[static_cast<std::size_t>(i)] = tr;
        if (!tabFont) continue;
        const float dist = std::clamp(1.f - std::abs(m_tabPos - static_cast<float>(i)), 0.f, 1.f);
        const nxui::Color col = lerpColor(inactiveTabCol, nxui::Color(1.f, 1.f, 1.f, alpha), dist);
        const float sc = 0.72f;
        const nxui::Vec2 sz = tabFont->measure(kWiiTabLabels[i]);
        r.drawText(kWiiTabLabels[i], {tr.x + (tr.width - sz.x * sc) * 0.5f, tr.y + (tr.height - sz.y * sc) * 0.5f},
                   tabFont, nxui::Color(col.r, col.g, col.b, ((i == activeIdx) ? 1.f : 0.92f) * alpha), sc);
    }

    // 3. Right: Compact microSD & USB bars + Battery % + Wi-Fi + Clock
    constexpr float rightEdge = 1256.f;
    float curX = rightEdge;
    const float topRowCy = 23.f;
    const nxui::Color topTxtCol = lerpColor(nxui::Color(0.14f, 0.22f, 0.32f, alpha),
                                            nxui::Color(0.92f, 0.96f, 1.00f, alpha), darkT);

    if (params.clock.valid && tabFont) {
        char timeBuf[24]{};
        std::snprintf(timeBuf, sizeof(timeBuf), "%d:%02d %s",
                      params.clock.hour12, params.clock.minute, params.clock.isPm ? "PM" : "AM");
        constexpr float tScale = 0.76f;
        const nxui::Vec2 tsz = tabFont->measure(timeBuf);
        curX -= tsz.x * tScale;
        r.drawText(timeBuf, {curX, topRowCy - tsz.y * tScale * 0.5f}, tabFont, topTxtCol, tScale);
        curX -= 14.f;
    }

    if (params.sysStatus.valid) {
        if (params.sysStatus.batteryPercent >= 0) {
            constexpr float batW = 24.5f;
            curX -= batW;
            drawWiiBatteryIcon(r, curX, topRowCy, params.sysStatus.batteryPercent, params.sysStatus.charging, darkT, alpha);
            curX -= 6.f;
            if (subFont) {
                char pctBuf[16]{};
                std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", std::clamp(params.sysStatus.batteryPercent, 0, 100));
                constexpr float pScale = 0.72f;
                const nxui::Vec2 psz = subFont->measure(pctBuf);
                curX -= psz.x * pScale;
                r.drawText(pctBuf, {curX, topRowCy - psz.y * pScale * 0.5f}, subFont, topTxtCol, pScale);
                curX -= 12.f;
            }
        }
        curX -= 9.f;
        drawWiiWifiIcon(r, curX, topRowCy, params.sysStatus, darkT, alpha);
    }

    // Compact dual microSD & USB storage bars
    constexpr float kMiniW = 148.f;
    constexpr float kMiniGap = 10.f;
    constexpr float kMiniH = 29.f;
    const float usbX = rightEdge - kMiniW;
    const float sdX = usbX - kMiniGap - kMiniW;
    constexpr float miniY = 44.f;

    auto drawCompactStoragePill = [&](float x, const char* label, bool conn, bool hasSpace,
                                      std::uint64_t usedB, std::uint64_t totalB, float ratio) {
        const nxui::Rect rc{x, miniY, kMiniW, kMiniH};
        r.drawRoundedRect(rc,
                          lerpColor(nxui::Color(0.92f, 0.95f, 0.98f, 0.96f * alpha),
                                    nxui::Color(0.10f, 0.14f, 0.21f, 0.96f * alpha), darkT),
                          8.f);
        r.drawRoundedRectOutline(rc,
                                 conn ? lerpColor(nxui::Color(0.58f, 0.74f, 0.88f, 0.86f * alpha),
                                                  nxui::Color(0.24f, 0.46f, 0.66f, 0.85f * alpha), darkT)
                                      : lerpColor(nxui::Color(0.76f, 0.80f, 0.86f, 0.75f * alpha),
                                                  nxui::Color(0.22f, 0.27f, 0.34f, 0.75f * alpha), darkT),
                                 8.f, 1.1f);
        if (subFont) {
            constexpr float sc = 0.62f;
            const nxui::Color lblCol = conn
                ? lerpColor(nxui::Color(0.18f, 0.28f, 0.40f, alpha),
                            nxui::Color(0.88f, 0.93f, 0.98f, alpha), darkT)
                : lerpColor(nxui::Color(0.52f, 0.58f, 0.66f, 0.90f * alpha),
                            nxui::Color(0.50f, 0.56f, 0.64f, 0.86f * alpha), darkT);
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
        r.drawRoundedRect({bx, by, bw, bh},
                          lerpColor(nxui::Color(0.80f, 0.85f, 0.91f, 0.95f * alpha),
                                    nxui::Color(0.16f, 0.22f, 0.30f, 0.95f * alpha), darkT),
                          2.5f);
        if (conn && hasSpace && totalB > 0 && ratio > 0.002f) {
            const float fw = std::clamp(bw * ratio, bh, bw);
            r.drawRoundedRect({bx, by, fw, bh}, nxui::Color(0.10f, 0.70f, 1.0f, alpha), 2.5f);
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
    const float darkT = easeInOutCubic(m_darkBlend);

    // Authentic sculpted Wii curved metallic bottom tray (Light Silver <-> Dark Titanium)
    constexpr float trayTopMid = 602.f;
    constexpr float trayTopWing = 584.f;

    r.drawGradientRect({0.f, trayTopMid - 14.f, 1280.f, 16.f},
                       nxui::Color(0.06f, 0.12f, 0.22f, 0.0f),
                       nxui::Color(0.06f, 0.12f, 0.22f, lerpF(0.14f, 0.36f, darkT) * alpha));

    const nxui::Color trayTop = lerpColor(nxui::Color(0.90f, 0.93f, 0.96f, 0.98f * alpha),
                                          nxui::Color(0.115f, 0.150f, 0.210f, 0.98f * alpha), darkT);
    const nxui::Color trayBot = lerpColor(nxui::Color(0.76f, 0.81f, 0.87f, 0.99f * alpha),
                                          nxui::Color(0.068f, 0.092f, 0.135f, 0.99f * alpha), darkT);
    r.drawGradientRect({0.f, trayTopMid, 1280.f, 720.f - trayTopMid}, trayTop, trayBot);
    r.drawRoundedRect({-30.f, trayTopWing, 360.f, 160.f}, trayTop, 56.f);
    r.drawRoundedRect({950.f, trayTopWing, 360.f, 160.f}, trayTop, 56.f);

    // Glowing Wii sky-blue signature rim contour
    const nxui::Color rimCyan = lerpColor(nxui::Color(0.24f, 0.74f, 0.96f, 0.78f * alpha),
                                          nxui::Color(0.18f, 0.74f, 1.00f, 0.84f * alpha), darkT);
    const nxui::Color rimHi = lerpColor(nxui::Color(1.0f, 1.0f, 1.0f, 0.72f * alpha),
                                        nxui::Color(0.45f, 0.86f, 1.0f, 0.30f * alpha), darkT);
    r.drawLine({0.f, trayTopWing + 1.f}, {275.f, trayTopWing + 1.f}, rimCyan, 2.2f);
    r.drawLine({275.f, trayTopWing + 1.f}, {334.f, trayTopMid + 1.f}, rimCyan, 2.2f);
    r.drawLine({334.f, trayTopMid + 1.f}, {946.f, trayTopMid + 1.f}, rimCyan, 2.2f);
    r.drawLine({946.f, trayTopMid + 1.f}, {1005.f, trayTopWing + 1.f}, rimCyan, 2.2f);
    r.drawLine({1005.f, trayTopWing + 1.f}, {1280.f, trayTopWing + 1.f}, rimCyan, 2.2f);
    r.drawLine({336.f, trayTopMid + 3.f}, {944.f, trayTopMid + 3.f}, rimHi, 1.2f);

    // --- LEFT: Iconic circular Wii "XCI" View-Mode button + "[-] Claro / Oscuro" theme toggle pill ---
    {
        const float cx = 68.f;
        const float cy = 652.f;
        constexpr float R = 36.f;
        m_modeBtnRect = {cx - R, cy - R, R * 2.f, R * 2.f};

        const nxui::Color btnFill = lerpColor(nxui::Color(0.94f, 0.96f, 0.99f, 0.98f * alpha),
                                              nxui::Color(0.14f, 0.19f, 0.27f, 0.98f * alpha), darkT);
        r.drawCircle({cx, cy + 3.f}, R + 2.f,
                     nxui::Color(0.04f, 0.08f, 0.14f, lerpF(0.18f, 0.42f, darkT) * alpha), 32);
        r.drawCircle({cx, cy}, R, btnFill, 32);
        r.drawRoundedRect({cx - R * 0.70f, cy - R + 5.f, R * 1.40f, R * 0.76f},
                          nxui::Color(1.f, 1.f, 1.f, lerpF(0.74f, 0.14f, darkT) * alpha), R * 0.38f);
        r.drawRoundedRectOutline({cx - R, cy - R, R * 2.f, R * 2.f},
                                 nxui::Color(0.24f, 0.74f, 0.98f, 0.90f * alpha), R, 2.4f);

        if (tabFont) {
            constexpr float sc = 0.82f;
            const nxui::Vec2 sz = tabFont->measure("XCI");
            r.drawText("XCI", {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 6.f},
                       tabFont,
                       lerpColor(nxui::Color(0.16f, 0.28f, 0.42f, alpha),
                                 nxui::Color(0.95f, 0.98f, 1.00f, alpha), darkT),
                       sc);
        }
        if (subFont) {
            constexpr float xsc = 0.58f;
            const std::string tag = "[X] Vista";
            const nxui::Vec2 xsz = subFont->measure(tag);
            r.drawText(tag, {cx - xsz.x * xsc * 0.5f, cy + 10.f},
                       subFont,
                       lerpColor(nxui::Color(0.06f, 0.58f, 0.88f, 0.96f * alpha),
                                 nxui::Color(0.36f, 0.84f, 1.00f, 0.96f * alpha), darkT),
                       xsc);
        }

        // Theme toggle pill: "[-] Claro" / "[-] Oscuro" (toggled by physical Minus or touch)
        const float tx = 122.f;
        const float ty = 632.f;
        constexpr float tw = 156.f;
        constexpr float th = 40.f;
        constexpr float tr = th * 0.5f;
        const nxui::Rect tPill{tx, ty, tw, th};
        m_themeBtnRect = tPill;

        const nxui::Color pillBg = lerpColor(nxui::Color(0.95f, 0.97f, 0.99f, 0.98f * alpha),
                                             nxui::Color(0.14f, 0.19f, 0.27f, 0.98f * alpha), darkT);
        r.drawRoundedRect({tx, ty + 2.f, tw, th},
                          nxui::Color(0.04f, 0.08f, 0.14f, lerpF(0.14f, 0.36f, darkT) * alpha), tr);
        r.drawRoundedRect(tPill, pillBg, tr);
        r.drawRoundedRectOutline(tPill,
                                 lerpColor(nxui::Color(0.54f, 0.72f, 0.86f, 0.88f * alpha),
                                           nxui::Color(0.28f, 0.64f, 0.88f, 0.86f * alpha), darkT),
                                 tr, 1.6f);

        const float pillCy = ty + th * 0.5f;
        drawSunMoonIcon(r, tx + 22.f, pillCy, darkT, pillBg, alpha);

        if (subFont) {
            const std::string tLabel = m_darkMode ? "[-] Oscuro" : "[-] Claro";
            constexpr float lsc = 0.74f;
            const nxui::Vec2 lsz = subFont->measure(tLabel);
            r.drawText(tLabel, {tx + 40.f, pillCy - lsz.y * lsc * 0.5f},
                       subFont,
                       lerpColor(nxui::Color(0.18f, 0.28f, 0.40f, alpha),
                                 nxui::Color(0.92f, 0.96f, 1.00f, alpha), darkT),
                       lsc);
        }
    }

    // --- CENTER: Pagination ("Página X / Y", total counter "9 / 20") + navigable (< / >) arrows ---
    {
        const int pages = totalPages(itemCount);
        const int dispPage = std::clamp(m_currentPage + 1, 1, pages);
        const int dispCur = (itemCount > 0) ? (std::clamp(params.selectedIndex, 0, itemCount - 1) + 1) : 0;

        constexpr float cx = 640.f;
        constexpr float midY = 660.f;
        constexpr float btnOff = 152.f;
        constexpr float btnR = 20.f;
        const bool canPrev = (m_currentPage > 0);
        const bool canNext = (m_currentPage + 1 < pages);

        auto drawPageArrowBtn = [&](float bx, bool left, bool enabled, nxui::Rect& outRect) {
            outRect = {bx - btnR - 4.f, midY - btnR - 4.f, (btnR + 4.f) * 2.f, (btnR + 4.f) * 2.f};
            const nxui::Color fill = enabled
                ? lerpColor(nxui::Color(0.96f, 0.98f, 1.0f, 0.98f * alpha),
                            nxui::Color(0.16f, 0.22f, 0.31f, 0.98f * alpha), darkT)
                : lerpColor(nxui::Color(0.86f, 0.89f, 0.93f, 0.65f * alpha),
                            nxui::Color(0.11f, 0.14f, 0.20f, 0.60f * alpha), darkT);
            const nxui::Color border = enabled
                ? nxui::Color(0.24f, 0.74f, 0.98f, 0.92f * alpha)
                : lerpColor(nxui::Color(0.68f, 0.74f, 0.80f, 0.55f * alpha),
                            nxui::Color(0.26f, 0.32f, 0.40f, 0.50f * alpha), darkT);
            const nxui::Color chev = enabled
                ? lerpColor(nxui::Color(0.06f, 0.58f, 0.90f, alpha),
                            nxui::Color(0.36f, 0.84f, 1.00f, alpha), darkT)
                : lerpColor(nxui::Color(0.58f, 0.64f, 0.72f, 0.55f * alpha),
                            nxui::Color(0.40f, 0.46f, 0.54f, 0.48f * alpha), darkT);
            r.drawCircle({bx, midY}, btnR, fill, 24);
            r.drawRoundedRectOutline({bx - btnR, midY - btnR, btnR * 2.f, btnR * 2.f}, border, btnR, 1.8f);
            drawChevronArrow(r, bx + (left ? -1.f : 1.f), midY, 6.5f, left, chev, 2.4f);
        };

        drawPageArrowBtn(cx - btnOff, true, canPrev, m_pagePrevBarRect);
        drawPageArrowBtn(cx + btnOff, false, canNext, m_pageNextBarRect);

        if (tabFont) {
            char pageBuf[32]{};
            std::snprintf(pageBuf, sizeof(pageBuf), "Página %d / %d", dispPage, pages);
            constexpr float psc = 0.82f;
            const nxui::Vec2 psz = tabFont->measure(pageBuf);
            r.drawText(pageBuf, {cx - psz.x * psc * 0.5f, 626.f},
                       tabFont,
                       lerpColor(nxui::Color(0.15f, 0.24f, 0.35f, alpha),
                                 nxui::Color(0.94f, 0.97f, 1.00f, alpha), darkT),
                       psc);
        }
        if (subFont) {
            char cntBuf[32]{};
            std::snprintf(cntBuf, sizeof(cntBuf), "%d / %d", dispCur, itemCount);
            constexpr float csc = 0.82f;
            const nxui::Vec2 csz = subFont->measure(cntBuf);
            r.drawText(cntBuf, {cx - csz.x * csc * 0.5f, 656.f},
                       subFont,
                       lerpColor(nxui::Color(0.34f, 0.44f, 0.56f, 0.95f * alpha),
                                 nxui::Color(0.66f, 0.76f, 0.88f, 0.95f * alpha), darkT),
                       csc);
        }

        if (pages > 1 && pages <= 10) {
            constexpr float dotSpacing = 13.f;
            const float dotsW = static_cast<float>(pages - 1) * dotSpacing;
            for (int p = 0; p < pages; ++p) {
                const bool active = (p == m_currentPage);
                r.drawCircle({cx - dotsW * 0.5f + static_cast<float>(p) * dotSpacing, 692.f},
                             active ? 4.0f : 2.8f,
                             active ? nxui::Color(0.10f, 0.70f, 1.0f, alpha)
                                    : lerpColor(nxui::Color(0.56f, 0.64f, 0.74f, 0.65f * alpha),
                                                nxui::Color(0.38f, 0.46f, 0.56f, 0.65f * alpha), darkT),
                             12);
            }
        }
    }

    // --- RIGHT: Enlarged, clean Date (Messages/Envelope icon completely removed!) ---
    if (!params.clock.spanishDate.empty()) {
        nxui::Font* dateFont = tabFont ? tabFont : subFont;
        if (dateFont) {
            constexpr float dsc = 0.94f;
            const std::string dateTxt = fitTextWidth(params.clock.spanishDate, dateFont, dsc, 290.f);
            const nxui::Vec2 dsz = dateFont->measure(dateTxt);
            const float dx = 1252.f - dsz.x * dsc;
            const float dy = 652.f - dsz.y * dsc * 0.5f;
            r.drawText(dateTxt, {dx, dy}, dateFont,
                       lerpColor(nxui::Color(0.18f, 0.28f, 0.40f, 0.98f * alpha),
                                 nxui::Color(0.90f, 0.95f, 1.00f, 0.98f * alpha), darkT),
                       dsc);
        }
    }

    // Floating lateral (< / >) grid-edge page arrows when multiple pages exist
    const int pages = totalPages(itemCount);
    m_pagePrevSideRect = {};
    m_pageNextSideRect = {};
    if (pages > 1) {
        constexpr float sideCy = 334.f;
        constexpr float aw = 42.f;
        constexpr float ah = 78.f;
        const nxui::Color sideFill = lerpColor(nxui::Color(0.96f, 0.98f, 1.0f, 0.92f * alpha),
                                               nxui::Color(0.14f, 0.19f, 0.27f, 0.92f * alpha), darkT);
        const nxui::Color sideChev = lerpColor(nxui::Color(0.06f, 0.58f, 0.90f, alpha),
                                               nxui::Color(0.36f, 0.84f, 1.00f, alpha), darkT);
        if (m_currentPage > 0) {
            const nxui::Rect rc{18.f, sideCy - ah * 0.5f, aw, ah};
            m_pagePrevSideRect = rc;
            r.drawRoundedRect({rc.x, rc.y + 3.f, rc.width, rc.height},
                              nxui::Color(0.04f, 0.08f, 0.16f, lerpF(0.14f, 0.34f, darkT) * alpha), 18.f);
            r.drawRoundedRect(rc, sideFill, 18.f);
            r.drawRoundedRectOutline(rc, nxui::Color(0.26f, 0.74f, 0.98f, 0.86f * alpha), 18.f, 1.8f);
            drawChevronArrow(r, rc.x + rc.width * 0.5f - 1.f, sideCy, 11.f, true, sideChev, 3.0f);
        }
        if (m_currentPage + 1 < pages) {
            const nxui::Rect rc{1220.f, sideCy - ah * 0.5f, aw, ah};
            m_pageNextSideRect = rc;
            r.drawRoundedRect({rc.x, rc.y + 3.f, rc.width, rc.height},
                              nxui::Color(0.04f, 0.08f, 0.16f, lerpF(0.14f, 0.34f, darkT) * alpha), 18.f);
            r.drawRoundedRect(rc, sideFill, 18.f);
            r.drawRoundedRectOutline(rc, nxui::Color(0.26f, 0.74f, 0.98f, 0.86f * alpha), 18.f, 1.8f);
            drawChevronArrow(r, rc.x + rc.width * 0.5f + 1.f, sideCy, 11.f, false, sideChev, 3.0f);
        }
    }
}

// ===========================================================================
// 3x2 Channel Grid Tiles & Iconic Nintendo Wii Pointing Hand Cursor
// ===========================================================================

void WiiChannelView::drawSingleChannelTile(nxui::Renderer& r,
                                           const nxui::Rect& rect,
                                           const cards::Game* item,
                                           const nxui::Texture* thumbTex,
                                           float thumbFade,
                                           bool isFocused,
                                           bool isMounted,
                                           bool isRunning,
                                           bool hasOnline,
                                           int openpakCount,
                                           int pandoCount,
                                           nxui::Font* tabFont,
                                           nxui::Font* subFont,
                                           float nowSec,
                                           float alpha) const {
    if (alpha <= 0.005f || rect.width <= 4.f || rect.height <= 4.f) return;
    const float darkT = easeInOutCubic(m_darkBlend);

    constexpr float outerR = 24.f;
    constexpr float inset = 5.f;
    constexpr float innerR = 19.f;
    const nxui::Rect inner{rect.x + inset, rect.y + inset, rect.width - inset * 2.f, rect.height - inset * 2.f};

    // Soft drop shadow
    r.drawRoundedRect({rect.x + 1.f, rect.y + (isFocused ? 8.f : 4.f), rect.width, rect.height},
                      nxui::Color(0.04f, 0.08f, 0.16f,
                                  (isFocused ? lerpF(0.24f, 0.50f, darkT) : lerpF(0.13f, 0.34f, darkT)) * alpha),
                      outerR);

    if (!item) {
        // Authentic Wii empty channel TV bezel (adapts cleanly to Light & Dark themes)
        r.drawRoundedRect(rect,
                          lerpColor(nxui::Color(0.86f, 0.89f, 0.93f, 0.82f * alpha),
                                    nxui::Color(0.12f, 0.16f, 0.23f, 0.82f * alpha), darkT),
                          outerR);
        r.drawRoundedRect(inner,
                          lerpColor(nxui::Color(0.92f, 0.94f, 0.97f, 0.78f * alpha),
                                    nxui::Color(0.09f, 0.12f, 0.18f, 0.80f * alpha), darkT),
                          innerR);
        r.drawRoundedRectOutline(rect,
                                 lerpColor(nxui::Color(0.73f, 0.78f, 0.85f, 0.80f * alpha),
                                           nxui::Color(0.20f, 0.27f, 0.36f, 0.78f * alpha), darkT),
                                 outerR, 1.6f);
        if (tabFont) {
            constexpr float wsc = 0.80f;
            const nxui::Vec2 wsz = tabFont->measure("XCI");
            r.drawText("XCI", {rect.x + (rect.width - wsz.x * wsc) * 0.5f,
                               rect.y + (rect.height - wsz.y * wsc) * 0.5f},
                       tabFont,
                       lerpColor(nxui::Color(0.74f, 0.79f, 0.85f, 0.55f * alpha),
                                 nxui::Color(0.24f, 0.32f, 0.42f, 0.55f * alpha), darkT),
                       wsc);
        }
        return;
    }

    // Focused Wii pulsing bright blue glow halo
    if (isFocused) {
        const float pulse = 0.84f + 0.16f * std::sin(nowSec * 4.2f);
        r.drawRoundedRect({rect.x - 8.f, rect.y - 8.f, rect.width + 16.f, rect.height + 16.f},
                          nxui::Color(0.06f, 0.72f, 1.0f, lerpF(0.24f, 0.34f, darkT) * pulse * alpha), outerR + 8.f);
        r.drawRoundedRect({rect.x - 3.5f, rect.y - 3.5f, rect.width + 7.f, rect.height + 7.f},
                          nxui::Color(0.20f, 0.84f, 1.0f, lerpF(0.42f, 0.54f, darkT) * pulse * alpha), outerR + 3.5f);
    }

    // Metallic TV bezel frame
    const nxui::Color bezelCol = isFocused
        ? nxui::Color(0.16f, 0.76f, 1.0f, 0.98f * alpha)
        : lerpColor(nxui::Color(0.77f, 0.82f, 0.89f, 0.98f * alpha),
                    nxui::Color(0.20f, 0.27f, 0.36f, 0.98f * alpha), darkT);
    r.drawRoundedRect(rect, bezelCol, outerR);
    r.drawRoundedRect(inner,
                      lerpColor(nxui::Color(0.93f, 0.95f, 0.98f, alpha),
                                nxui::Color(0.09f, 0.12f, 0.17f, alpha), darkT),
                      innerR);

    // Channel thumbnail artwork
    if (thumbTex && thumbTex->valid()) {
        const float ta = std::clamp(thumbFade, 0.f, 1.f) * alpha;
        r.drawTextureRounded(thumbTex, inner, innerR, nxui::Color(1.f, 1.f, 1.f, ta));
    } else if (subFont) {
        const std::string shortTitle = fitTextWidth(item->name, subFont, 0.78f, inner.width - 28.f);
        const nxui::Vec2 tsz = subFont->measure(shortTitle);
        r.drawText(shortTitle, {inner.x + (inner.width - tsz.x * 0.78f) * 0.5f,
                                inner.y + (inner.height - tsz.y * 0.78f) * 0.5f},
                   subFont,
                   lerpColor(nxui::Color(0.24f, 0.34f, 0.46f, 0.88f * alpha),
                             nxui::Color(0.84f, 0.90f, 0.98f, 0.90f * alpha), darkT),
                   0.78f);
    }

    // Subtle crisp glass rim & top specular highlight
    r.drawRoundedRect({inner.x + 10.f, inner.y + 4.f, std::max(0.f, inner.width - 20.f), inner.height * 0.22f},
                      nxui::Color(1.f, 1.f, 1.f, (isFocused ? 0.18f : 0.12f) * alpha), innerR * 0.5f);

    if (isFocused) {
        r.drawRoundedRectOutline(rect, nxui::Color(0.10f, 0.76f, 1.0f, alpha), outerR, 3.4f);
        r.drawRoundedRectOutline(inner, nxui::Color(1.f, 1.f, 1.f, 0.86f * alpha), innerR, 1.4f);
    } else {
        r.drawRoundedRectOutline(rect,
                                 lerpColor(nxui::Color(0.60f, 0.67f, 0.76f, 0.88f * alpha),
                                           nxui::Color(0.30f, 0.40f, 0.52f, 0.82f * alpha), darkT),
                                 outerR, 1.6f);
        r.drawRoundedRectOutline(inner,
                                 nxui::Color(1.f, 1.f, 1.f, lerpF(0.65f, 0.18f, darkT) * alpha),
                                 innerR, 1.0f);
    }

    // Compact unobtrusive corner indicators (Mounted / Running / Update / Nextendo)
    if (subFont) {
        if (isMounted) {
            constexpr float bh = 22.f;
            const std::string lbl = "INSERTADO";
            const float sc = 0.58f;
            const float bw = subFont->measure(lbl).x * sc + 22.f;
            const nxui::Rect brc{inner.x + 9.f, inner.bottom() - bh - 9.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.04f, 0.60f, 0.92f, 0.96f * alpha), bh * 0.5f);
            r.drawRoundedRectOutline(brc, nxui::Color(0.62f, 0.94f, 1.0f, 0.92f * alpha), bh * 0.5f, 1.1f);
            r.drawCircle({brc.x + 9.f, brc.y + bh * 0.5f}, 3.0f, nxui::Color(0.76f, 0.98f, 1.f, alpha), 10);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + 15.f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        } else if (isRunning) {
            constexpr float bh = 22.f;
            const std::string lbl = "ACTIVO";
            const float sc = 0.58f;
            const float bw = subFont->measure(lbl).x * sc + 22.f;
            const nxui::Rect brc{inner.x + 9.f, inner.bottom() - bh - 9.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.10f, 0.72f, 0.40f, 0.96f * alpha), bh * 0.5f);
            r.drawCircle({brc.x + 9.f, brc.y + bh * 0.5f}, 3.0f, nxui::Color(0.84f, 1.f, 0.90f, alpha), 10);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + 15.f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        }

        if (item->xciHasAvailableUpdate && !item->xciLatestVersion.empty()) {
            constexpr float bh = 20.f;
            const std::string lbl = "Update";
            const float sc = 0.56f;
            const float bw = subFont->measure(lbl).x * sc + 18.f;
            const nxui::Rect brc{inner.right() - bw - 9.f, inner.y + 9.f, bw, bh};
            r.drawRoundedRect(brc, nxui::Color(0.96f, 0.64f, 0.14f, 0.96f * alpha), bh * 0.5f);
            r.drawRoundedRectOutline(brc, nxui::Color(1.0f, 0.92f, 0.70f, 0.92f * alpha), bh * 0.5f, 1.0f);
            const nxui::Vec2 sz = subFont->measure(lbl);
            r.drawText(lbl, {brc.x + (bw - sz.x * sc) * 0.5f, brc.y + (bh - sz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
        }

        if (hasOnline) {
            constexpr float bh = 20.f;
            const std::string opLbl = "OP " + std::to_string(std::max(0, openpakCount));
            const std::string pnLbl = "PN " + std::to_string(std::max(0, pandoCount));
            const float sc = 0.52f;
            const nxui::Vec2 opSz = subFont->measure(opLbl);
            const nxui::Vec2 pnSz = subFont->measure(pnLbl);
            const float bw = 8.f + 7.f + 4.f + opSz.x * sc + 8.f + 7.f + 4.f + pnSz.x * sc + 8.f;
            const nxui::Rect brc{inner.x + 8.f, inner.y + 8.f, bw, bh};
            const bool anyActive = (openpakCount > 0 || pandoCount > 0);
            r.drawRoundedRect(brc, nxui::Color(0.07f, 0.12f, 0.18f, (anyActive ? 0.90f : 0.78f) * alpha), bh * 0.5f);
            float cx = brc.x + 9.5f;
            const float cy = brc.y + bh * 0.5f;
            r.drawCircle({cx, cy}, 2.8f,
                         (openpakCount > 0 ? nxui::Color(0.24f, 0.94f, 0.54f, alpha)
                                           : nxui::Color(0.50f, 0.60f, 0.70f, 0.85f * alpha)), 10);
            cx += 6.5f;
            r.drawText(opLbl, {cx, brc.y + (bh - opSz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, (openpakCount > 0 ? 1.f : 0.80f) * alpha), sc);
            cx += opSz.x * sc + 8.5f;
            r.drawCircle({cx, cy}, 2.8f,
                         (pandoCount > 0 ? nxui::Color(0.24f, 0.82f, 1.f, alpha)
                                         : nxui::Color(0.50f, 0.60f, 0.70f, 0.85f * alpha)), 10);
            cx += 6.5f;
            r.drawText(pnLbl, {cx, brc.y + (bh - pnSz.y * sc) * 0.5f},
                       subFont, nxui::Color(1.f, 1.f, 1.f, (pandoCount > 0 ? 1.f : 0.80f) * alpha), sc);
        }
    }
}

void WiiChannelView::drawWiiHandCursor(nxui::Renderer& r, float nowSec, float alpha) const {
    const float a = alpha * m_cursorAlpha;
    if (a <= 0.01f || !m_handCursorTex.valid()) return;

    // Gentle Wii idle floating motion
    const float bobY = std::sin(nowSec * 3.6f) * 2.6f;
    const float bobX = std::cos(nowSec * 2.2f) * 1.2f;

    // Smooth zoom-in scale when entrance choreography runs
    float enterScale = 1.f;
    float enterA = 1.f;
    if (m_enterAnimActive) {
        const float u = std::clamp((m_enterAnimElapsed - 0.14f) / 0.28f, 0.f, 1.f);
        enterScale = lerpF(0.70f, 1.0f, easeOutBackSoft(u));
        enterA = easeOutCubic(u);
    }

    const float drawW = 58.f * enterScale;
    const float drawH = 66.f * enterScale;
    // Anchor fingertip (approx 25% X, 13% Y of hand texture) directly at (m_cursorX, m_cursorY)
    const nxui::Rect dst{
        m_cursorX + bobX - drawW * 0.25f,
        m_cursorY + bobY - drawH * 0.13f,
        drawW,
        drawH,
    };
    r.drawTexture(&m_handCursorTex, dst, nxui::Color(1.f, 1.f, 1.f, a * enterA));
}

void WiiChannelView::drawGridPage(nxui::Renderer& r,
                                  const std::vector<cards::Game>& items,
                                  CartridgeArtCache& artCache,
                                  nxui::Font* tabFont,
                                  nxui::Font* subFont,
                                  const DrawParams& params,
                                  int pageIdx,
                                  float offsetX,
                                  float alpha,
                                  bool isActivePage) {
    if (alpha <= 0.005f) return;
    const int baseIdx = pageIdx * kChannelsPerPage;
    const int itemCount = static_cast<int>(items.size());

    int focusedSlot = -1;

    // Per-tile staggered Zoom-In entrance transform + hover scale (1.0 -> 1.055)
    auto computeTileTransform = [&](int slot, const nxui::Rect& base, float hover01, float& outTileAlpha) {
        float enterScale = 1.f;
        float enterLiftY = 0.f;
        float enterAlpha = 1.f;

        if (m_enterAnimActive && isActivePage) {
            // Smooth wave across the 3x2 grid (42 ms per slot, 360 ms per card)
            const float delay = static_cast<float>(slot) * 0.042f;
            const float u = std::clamp((m_enterAnimElapsed - delay) / 0.36f, 0.f, 1.f);
            enterScale = lerpF(0.64f, 1.0f, easeOutBackSoft(u));
            enterLiftY = (1.f - easeOutCubic(u)) * 18.f;
            enterAlpha = smoothRange(0.f, 0.55f, u);
        }

        // Subtle zoom boost synchronized with layout viewMix as well
        const float mixE = easeOutCubic(std::clamp(params.viewMix, 0.f, 1.f));
        const float mixScale = lerpF(0.84f, 1.0f, mixE);

        const float sc = enterScale * mixScale * (1.0f + 0.055f * hover01);
        const float cx = base.x + base.width * 0.5f + offsetX;
        const float cy = base.y + base.height * 0.5f + enterLiftY;
        const float w = base.width * sc;
        const float h = base.height * sc;
        outTileAlpha = alpha * enterAlpha;
        return nxui::Rect{cx - w * 0.5f, cy - h * 0.5f, w, h};
    };

    auto lookupNextendo = [&](const cards::Game& g, bool& hasNx, int& opCnt, int& pnCnt) {
        hasNx = false;
        opCnt = 0;
        pnCnt = 0;
        if (!params.nextendoEnabled || !params.nextendoPlayers || params.nextendoPlayers->empty()) return;
        const std::uint64_t tid = cards::nextendoTitleId(g);
        if (tid == 0) return;
        cards::OnlineTitleCounts oc{};
        cards::findOnlineCounts(*params.nextendoPlayers, tid, oc);
        hasNx = true;
        opCnt = oc.openpakCount();
        pnCnt = oc.pandoCount();
    };

    // Pass 1: Non-focused tiles
    for (int slot = 0; slot < kChannelsPerPage; ++slot) {
        const int idx = baseIdx + slot;
        const bool occupied = (idx >= 0 && idx < itemCount);
        const bool isFocused = isActivePage && occupied && (idx == params.selectedIndex);
        if (isFocused) {
            focusedSlot = slot;
            continue;
        }
        const float hov = isActivePage ? m_slotHover[static_cast<std::size_t>(slot)] : 0.f;
        float tileAlpha = alpha;
        const nxui::Rect cell = computeTileTransform(slot, computeCellRect(slot), hov, tileAlpha);
        if (tileAlpha <= 0.005f) continue;

        if (!occupied) {
            drawSingleChannelTile(r, cell, nullptr, nullptr, 0.f, false, false, false, false, 0, 0,
                                  tabFont, subFont, params.nowSec, tileAlpha);
            continue;
        }
        const cards::Game& g = items[static_cast<std::size_t>(idx)];
        float fade = 1.f;
        const nxui::Texture* tex = artCache.find(g.id, ArtStyle::WiiChannel, params.nowSec, fade);
        bool hasNx = false;
        int opCnt = 0, pnCnt = 0;
        lookupNextendo(g, hasNx, opCnt, pnCnt);

        drawSingleChannelTile(r, cell, &g, tex, fade, false,
                              (params.activeCategory == Category::Cartridges && idx == params.mountedIndex),
                              (params.activeCategory == Category::InstalledApps && idx == params.runningIndex),
                              hasNx, opCnt, pnCnt,
                              tabFont, subFont, params.nowSec, tileAlpha);
    }

    // Pass 2: Focused tile on top (NO floating metadata tooltip — clean Wii Hand Pointer selector!)
    if (focusedSlot >= 0) {
        const int idx = baseIdx + focusedSlot;
        const cards::Game& g = items[static_cast<std::size_t>(idx)];
        const float hov = m_slotHover[static_cast<std::size_t>(focusedSlot)];
        float tileAlpha = alpha;
        const nxui::Rect cell = computeTileTransform(focusedSlot, computeCellRect(focusedSlot), hov, tileAlpha);

        if (tileAlpha > 0.005f) {
            float fade = 1.f;
            const nxui::Texture* tex = artCache.find(g.id, ArtStyle::WiiChannel, params.nowSec, fade);
            bool hasNx = false;
            int opCnt = 0, pnCnt = 0;
            lookupNextendo(g, hasNx, opCnt, pnCnt);
            const bool isMnt = (params.activeCategory == Category::Cartridges && idx == params.mountedIndex);
            const bool isRun = (params.activeCategory == Category::InstalledApps && idx == params.runningIndex);

            drawSingleChannelTile(r, cell, &g, tex, fade, true, isMnt, isRun,
                                  hasNx, opCnt, pnCnt,
                                  tabFont, subFont, params.nowSec, tileAlpha);
        }
    }
}

// ===========================================================================
// Full-Screen Channel Preview (Light & Dark aware, Zoom-In / Zoom-Out)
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
    const float darkT = easeInOutCubic(m_darkBlend);

    const int itemCount = static_cast<int>(items.size());
    const int idx = std::clamp(params.selectedIndex, 0, itemCount - 1);
    const cards::Game& item = items[static_cast<std::size_t>(idx)];

    const float eased = (m_channelPhase == ChannelPhase::Closing)
        ? easeInOutCubic(m_channelAnimT)
        : easeOutCubic(m_channelAnimT);

    const nxui::Rect full{0.f, 0.f, 1280.f, 720.f};
    const nxui::Rect bounds{
        lerpF(m_channelOriginRect.x, full.x, eased),
        lerpF(m_channelOriginRect.y, full.y, eased),
        lerpF(m_channelOriginRect.width, full.width, eased),
        lerpF(m_channelOriginRect.height, full.height, eased),
    };
    const float cornerR = lerpF(24.f, 0.f, eased);
    const float frameAlpha = masterAlpha * std::clamp(eased * 3.5f, 0.15f, 1.f);

    float thumbFade = 1.f;
    const nxui::Texture* thumbTex = artCache.find(item.id, ArtStyle::WiiChannel, params.nowSec, thumbFade);
    const BannerArtCache::ActiveBanner banner = bannerCache.currentBanner(BannerArtCache::resolveKey(item));
    const nxui::Texture* showcaseTex = (banner.tex && !banner.isFallback) ? banner.tex : thumbTex;
    if (!showcaseTex && banner.tex) showcaseTex = banner.tex;

    if (eased < 0.995f) {
        r.drawRoundedRect({bounds.x, bounds.y + 8.f, bounds.width, bounds.height},
                          nxui::Color(0.04f, 0.10f, 0.20f, 0.30f * (1.f - eased) * masterAlpha),
                          cornerR + 2.f);
    }

    // 1. Clean Light or Dark Wii channel background with geometric pattern & watermark
    drawChannelBackdrop(r, bounds, cornerR, item, showcaseTex, frameAlpha);

    r.pushClipRect(bounds);

    const float contentAlpha = masterAlpha * smoothRange(0.18f, 0.85f, eased);
    const float slidePx = m_channelSlide * 240.f;

    // Subtle Title ID & author watermark
    if (titleFont && contentAlpha > 0.02f) {
        const std::string wmId = formatTitleIdWatermark(item);
        const nxui::Color wmCol = lerpColor(nxui::Color(0.45f, 0.58f, 0.72f, 0.14f * contentAlpha),
                                            nxui::Color(0.36f, 0.62f, 0.84f, 0.18f * contentAlpha), darkT);
        r.drawText(wmId, {bounds.x + 38.f, bounds.y + 24.f}, titleFont, wmCol, 0.78f);
        if (!item.author.empty()) {
            const std::string wmAuth = fitTextWidth(item.author, subFont ? subFont : titleFont, 0.82f, 360.f);
            const nxui::Vec2 asz = (subFont ? subFont : titleFont)->measure(wmAuth);
            r.drawText(wmAuth, {bounds.right() - 38.f - asz.x * 0.82f, bounds.y + 28.f},
                       subFont ? subFont : titleFont,
                       lerpColor(nxui::Color(0.45f, 0.58f, 0.72f, 0.24f * contentAlpha),
                                 nxui::Color(0.56f, 0.72f, 0.88f, 0.28f * contentAlpha), darkT),
                       0.82f);
        }
    }

    // 2. Center: Large framed Banner / Cover showcase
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
                              nxui::Color(0.02f, 0.06f, 0.14f, lerpF(0.20f, 0.48f, darkT) * contentAlpha), artR);
            r.drawRoundedRect({artRect.x - 5.f, artRect.y - 5.f, artRect.width + 10.f, artRect.height + 10.f},
                              lerpColor(nxui::Color(0.84f, 0.89f, 0.94f, 0.96f * contentAlpha),
                                        nxui::Color(0.18f, 0.25f, 0.35f, 0.96f * contentAlpha), darkT),
                              artR + 5.f);
        }

        if (showcaseTex && showcaseTex->valid()) {
            drawTextureAspectFillRounded(r, showcaseTex, artRect, artR,
                                         nxui::Color(1.f, 1.f, 1.f, masterAlpha));
        } else {
            r.drawRoundedRect(artRect,
                              lerpColor(nxui::Color(0.88f, 0.93f, 0.98f, masterAlpha),
                                        nxui::Color(0.12f, 0.17f, 0.24f, masterAlpha), darkT),
                              artR);
        }

        r.drawRoundedRect({artRect.x + 14.f, artRect.y + 5.f, std::max(0.f, artRect.width - 28.f), artRect.height * 0.22f},
                          nxui::Color(1.f, 1.f, 1.f, 0.14f * contentAlpha), artR * 0.55f);
        r.drawRoundedRectOutline(artRect,
                                 lerpColor(nxui::Color(0.54f, 0.72f, 0.88f, 0.85f * contentAlpha),
                                           nxui::Color(0.26f, 0.72f, 0.96f, 0.80f * contentAlpha), darkT),
                                 artR, 2.2f);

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

    // 3. Title in Wii Cyan + Metadata Pills + Subtitle
    if (contentAlpha > 0.02f) {
        const float cx = 640.f + slidePx;
        if (titleFont) {
            constexpr float titleScale = 1.04f;
            const std::string titleTxt = fitTextWidth(item.name, titleFont, titleScale, 920.f);
            const nxui::Vec2 tsz = titleFont->measure(titleTxt);
            r.drawText(titleTxt, {cx - tsz.x * titleScale * 0.5f, 405.f}, titleFont,
                       nxui::Color(0.02f, 0.24f, 0.44f, lerpF(0.14f, 0.45f, darkT) * contentAlpha), titleScale);
            r.drawText(titleTxt, {cx - tsz.x * titleScale * 0.5f, 403.f}, titleFont,
                       lerpColor(nxui::Color(0.00f, 0.60f, 0.92f, contentAlpha),
                                 nxui::Color(0.30f, 0.82f, 1.00f, contentAlpha), darkT),
                       titleScale);
        }

        const bool isMounted = (params.activeCategory == Category::Cartridges && idx == params.mountedIndex);
        const bool isRunning = (params.activeCategory == Category::InstalledApps && idx == params.runningIndex);
        bool hasNx = false;
        cards::OnlineTitleCounts nxCounts{};
        if (params.nextendoEnabled && params.nextendoPlayers && !params.nextendoPlayers->empty()) {
            const std::uint64_t tid = cards::nextendoTitleId(item);
            if (tid != 0) {
                cards::findOnlineCounts(*params.nextendoPlayers, tid, nxCounts);
                hasNx = true;
            }
        }

        drawMetadataPillRow(r, tabFont, subFont, cx, 456.f, 960.f, item, params.activeCategory,
                            isMounted, isRunning, hasNx, nxCounts, darkT, contentAlpha);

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
                r.drawText(disp, {cx - ssz.x * sc * 0.5f, 498.f}, subFont,
                           lerpColor(nxui::Color(0.40f, 0.48f, 0.58f, 0.94f * contentAlpha),
                                     nxui::Color(0.70f, 0.78f, 0.88f, 0.94f * contentAlpha), darkT),
                           sc);
            }

            char posBuf[32]{};
            std::snprintf(posBuf, sizeof(posBuf), "Canal %d de %d", idx + 1, itemCount);
            constexpr float psc = 0.72f;
            const nxui::Vec2 psz = subFont->measure(posBuf);
            r.drawText(posBuf, {640.f - psz.x * psc * 0.5f, 536.f}, subFont,
                       lerpColor(nxui::Color(0.52f, 0.60f, 0.70f, 0.86f * contentAlpha),
                                 nxui::Color(0.54f, 0.64f, 0.76f, 0.86f * contentAlpha), darkT),
                       psc);
        }

        // 4. Lateral (< / >) channel navigation arrows
        m_chanPrevRect = {};
        m_chanNextRect = {};
        if (itemCount > 1) {
            constexpr float aw = 56.f;
            constexpr float ah = 94.f;
            constexpr float ay = 266.f;
            const nxui::Color arrFill = lerpColor(nxui::Color(0.96f, 0.98f, 1.0f, 0.95f * contentAlpha),
                                                  nxui::Color(0.14f, 0.20f, 0.29f, 0.94f * contentAlpha), darkT);
            const nxui::Color arrChev = lerpColor(nxui::Color(0.06f, 0.58f, 0.90f, contentAlpha),
                                                  nxui::Color(0.36f, 0.84f, 1.00f, contentAlpha), darkT);

            auto drawChanArrow = [&](float x, bool left, nxui::Rect& outRect) {
                outRect = {x, ay, aw, ah};
                r.drawRoundedRect({x, ay + 4.f, aw, ah},
                                  nxui::Color(0.04f, 0.10f, 0.20f, lerpF(0.16f, 0.40f, darkT) * contentAlpha), 22.f);
                r.drawRoundedRect(outRect, arrFill, 22.f);
                r.drawRoundedRectOutline(outRect, nxui::Color(0.24f, 0.74f, 0.98f, 0.90f * contentAlpha), 22.f, 2.0f);
                drawChevronArrow(r, x + aw * 0.5f + (left ? -1.f : 1.f), ay + ah * 0.5f, 14.f, left, arrChev, 3.4f);
            };
            drawChanArrow(32.f, true, m_chanPrevRect);
            drawChanArrow(1192.f, false, m_chanNextRect);
        }

        // 5. Metallic Wii bottom bar with two large glossy pill buttons ("Volver" & "Iniciar"/"Montar")
        const float barY = lerpF(720.f, 582.f, eased);
        r.drawGradientRect({0.f, barY - 10.f, 1280.f, 10.f},
                           nxui::Color(0.06f, 0.12f, 0.22f, 0.0f),
                           nxui::Color(0.06f, 0.12f, 0.22f, lerpF(0.16f, 0.40f, darkT) * contentAlpha));
        r.drawGradientRect({0.f, barY, 1280.f, 720.f - barY},
                           lerpColor(nxui::Color(0.84f, 0.87f, 0.91f, 0.98f * contentAlpha),
                                     nxui::Color(0.12f, 0.16f, 0.23f, 0.98f * contentAlpha), darkT),
                           lerpColor(nxui::Color(0.70f, 0.75f, 0.82f, 0.99f * contentAlpha),
                                     nxui::Color(0.07f, 0.10f, 0.15f, 0.99f * contentAlpha), darkT));
        r.drawLine({0.f, barY + 1.f}, {1280.f, barY + 1.f},
                   lerpColor(nxui::Color(0.98f, 0.99f, 1.0f, 0.88f * contentAlpha),
                             nxui::Color(0.24f, 0.72f, 0.98f, 0.65f * contentAlpha), darkT),
                   2.0f);

        const float btnY = barY + 32.f;
        constexpr float btnW = 304.f;
        constexpr float btnH = 72.f;
        const float pulse = 0.86f + 0.14f * std::sin(params.nowSec * 3.2f);

        // Left button: "Volver" (B)
        m_chanBackRect = {184.f, btnY, btnW, btnH};
        drawGlossyWiiPill(r, m_chanBackRect, false, false, pulse, darkT, contentAlpha);
        {
            const float cy = btnY + btnH * 0.5f;
            const float badgeCx = m_chanBackRect.x + 34.f;
            r.drawCircle({badgeCx, cy}, 15.f,
                         lerpColor(nxui::Color(0.86f, 0.90f, 0.95f, contentAlpha),
                                   nxui::Color(0.22f, 0.30f, 0.42f, contentAlpha), darkT),
                         20);
            r.drawRoundedRectOutline({badgeCx - 15.f, cy - 15.f, 30.f, 30.f},
                                     nxui::Color(0.46f, 0.66f, 0.82f, 0.90f * contentAlpha), 15.f, 1.4f);
            if (tabFont) {
                const nxui::Vec2 bsz = tabFont->measure("B");
                r.drawText("B", {badgeCx - bsz.x * 0.76f * 0.5f, cy - bsz.y * 0.76f * 0.5f},
                           tabFont,
                           lerpColor(nxui::Color(0.20f, 0.28f, 0.38f, contentAlpha),
                                     nxui::Color(0.92f, 0.96f, 1.00f, contentAlpha), darkT),
                           0.76f);
            }
            if (titleFont) {
                constexpr float lsc = 0.88f;
                const nxui::Vec2 lsz = titleFont->measure("Volver");
                r.drawText("Volver", {m_chanBackRect.x + (btnW - lsz.x * lsc) * 0.5f + 12.f,
                                      cy - lsz.y * lsc * 0.5f},
                           titleFont,
                           lerpColor(nxui::Color(0.16f, 0.24f, 0.34f, contentAlpha),
                                     nxui::Color(0.94f, 0.97f, 1.00f, contentAlpha), darkT),
                           lsc);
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
        drawGlossyWiiPill(r, m_chanPrimaryRect, true, false, pulse, darkT, contentAlpha);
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

        // Optional compact center secondary pill ("Expulsar" / "Cerrar")
        m_chanSecondaryRect = {};
        if ((params.activeCategory == Category::Cartridges && isMounted) ||
            (params.activeCategory == Category::InstalledApps && isRunning)) {
            const std::string secLabel = (params.activeCategory == Category::Cartridges)
                ? "[Y] Expulsar" : "[Y] Cerrar";
            constexpr float sw = 188.f;
            constexpr float sh = 46.f;
            m_chanSecondaryRect = {640.f - sw * 0.5f, btnY + (btnH - sh) * 0.5f, sw, sh};
            r.drawRoundedRect(m_chanSecondaryRect,
                              lerpColor(nxui::Color(0.95f, 0.97f, 0.99f, 0.94f * contentAlpha),
                                        nxui::Color(0.24f, 0.12f, 0.15f, 0.95f * contentAlpha), darkT),
                              sh * 0.5f);
            r.drawRoundedRectOutline(m_chanSecondaryRect, nxui::Color(0.84f, 0.36f, 0.38f, 0.86f * contentAlpha),
                                     sh * 0.5f, 1.6f);
            if (subFont) {
                constexpr float ssc = 0.76f;
                const nxui::Vec2 ssz = subFont->measure(secLabel);
                r.drawText(secLabel,
                           {m_chanSecondaryRect.x + (sw - ssz.x * ssc) * 0.5f,
                            m_chanSecondaryRect.y + (sh - ssz.y * ssc) * 0.5f},
                           subFont,
                           lerpColor(nxui::Color(0.72f, 0.20f, 0.24f, contentAlpha),
                                     nxui::Color(1.00f, 0.68f, 0.68f, contentAlpha), darkT),
                           ssc);
            }
        }
    }

    r.popClipRect();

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

    float gridOpacity = masterAlpha;
    if (m_channelPhase != ChannelPhase::Closed) {
        const float chFadeOut = 1.f - smoothRange(0.0f, 0.58f, m_channelAnimT);
        gridOpacity *= chFadeOut;
    }

    // 1. Light or Dark Wii scanline background
    if (gridOpacity > 0.005f || m_channelAnimT < 0.98f) {
        drawWiiBackdrop(r, masterAlpha);
    }

    // 2. 3x2 Channel Grid + Top/Bottom Wii Bars + Wii Pointing Hand Cursor
    if (gridOpacity > 0.005f) {
        const int itemCount = static_cast<int>(items.size());
        const float darkT = easeInOutCubic(m_darkBlend);

        if (itemCount == 0) {
            drawGridPage(r, items, artCache, tabFont, subFont, params, 0, 0.f, gridOpacity * 0.65f, true);
            if (subFont) {
                const char* msg = (params.activeCategory == Category::Cartridges)
                    ? "No se encontraron archivos .xci (/games, /xci, / o USB)"
                    : (params.activeCategory == Category::InstalledApps)
                        ? "No hay aplicaciones ni forwarders instalados"
                        : "No se encontraron archivos .nro en sdmc:/switch/";
                const nxui::Vec2 msz = subFont->measure(msg);
                const float pw = std::min(880.f, msz.x * 0.90f + 48.f);
                const nxui::Rect pill{640.f - pw * 0.5f, 308.f, pw, 52.f};
                r.drawRoundedRect(pill,
                                  lerpColor(nxui::Color(1.f, 1.f, 1.f, 0.95f * gridOpacity),
                                            nxui::Color(0.11f, 0.15f, 0.22f, 0.95f * gridOpacity), darkT),
                                  26.f);
                r.drawRoundedRectOutline(pill, nxui::Color(0.24f, 0.72f, 0.96f, 0.85f * gridOpacity), 26.f, 1.8f);
                r.drawText(msg, {640.f - msz.x * 0.90f * 0.5f, pill.y + (pill.height - msz.y * 0.90f) * 0.5f},
                           subFont,
                           lerpColor(nxui::Color(0.20f, 0.30f, 0.42f, gridOpacity),
                                     nxui::Color(0.90f, 0.95f, 1.00f, gridOpacity), darkT),
                           0.90f);
            }
        } else if (m_pageSlideT < 0.999f && m_prevPage != m_currentPage) {
            const float slideE = easeOutCubic(m_pageSlideT);
            const float dir = (m_pageSlideDir >= 0) ? 1.f : -1.f;
            const float outOff = -dir * 1240.f * slideE;
            const float inOff = dir * 1240.f * (1.f - slideE);

            r.pushClipRect({0.f, 82.f, 1280.f, 514.f});
            drawGridPage(r, items, artCache, tabFont, subFont, params,
                         m_prevPage, outOff, gridOpacity * (1.f - slideE * 0.85f), false);
            drawGridPage(r, items, artCache, tabFont, subFont, params,
                         m_currentPage, inOff, gridOpacity, true);
            r.popClipRect();
        } else {
            drawGridPage(r, items, artCache, tabFont, subFont, params,
                         m_currentPage, 0.f, gridOpacity, true);
        }

        drawTopBar(r, tabFont, titleFont, subFont, params, gridOpacity);
        drawBottomBar(r, tabFont, subFont, params, itemCount, gridOpacity);

        // Draw iconic Wii Pointing Hand Cursor above the grid (only when items exist)
        if (itemCount > 0 && m_channelPhase == ChannelPhase::Closed) {
            drawWiiHandCursor(r, params.nowSec, gridOpacity);
        }
    }

    // 3. Full-Screen Channel Overlay (exact 3x2 tile zoom-in/out)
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
    if (m_themeBtnRect.width > 0.f && padded(m_themeBtnRect, 4.f).contains(x, y)) {
        return {GridHitKind::ThemeToggle, -1};
    }
    if ((m_pagePrevBarRect.width > 0.f && m_pagePrevBarRect.contains(x, y)) ||
        (m_pagePrevSideRect.width > 0.f && padded(m_pagePrevSideRect, 8.f).contains(x, y))) {
        return {GridHitKind::PagePrev, -1};
    }
    if ((m_pageNextBarRect.width > 0.f && m_pageNextBarRect.contains(x, y)) ||
        (m_pageNextSideRect.width > 0.f && padded(m_pageNextSideRect, 8.f).contains(x, y))) {
        return {GridHitKind::PageNext, -1};
    }

    const int baseIdx = m_currentPage * kChannelsPerPage;
    for (int slot = 0; slot < kChannelsPerPage; ++slot) {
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
