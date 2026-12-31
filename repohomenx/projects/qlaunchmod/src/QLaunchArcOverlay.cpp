#include "QLaunchArcOverlay.hpp"
#include "QLaunchSlotRenderer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace qlaunchmod {
namespace {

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

    // Centered orthographic projection mapping [-W/2..+W/2] x [-H/2..+H/2] (+Y up) to clip space [-1..+1].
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

// Builds a column-major MVP placing a local [-halfW..+halfW] x [-halfH..+halfH] (+Y up) quad
// at logical screen pixel position (cx, cy), rotated by rotZDeg (+Y up CCW) and scaled uniformly.
Mat4 buildScreenQuadMvp(float cx, float cy, float rotZDeg, float sc,
                        float screenW = 1280.f, float screenH = 720.f) {
    const float tx = cx - screenW * 0.5f;
    const float ty = screenH * 0.5f - cy;
    const Mat4 proj = Mat4::orthoCentered(screenW, screenH);
    const Mat4 model = Mat4::multiply(
        Mat4::translate(tx, ty, 0.f),
        Mat4::multiply(Mat4::rotateZ(rotZDeg), Mat4::scale(sc, sc)));
    return Mat4::multiply(proj, model);
}

std::string toUpperAsciiLimited(const std::string& src, std::size_t maxChars) {
    std::string out;
    out.reserve(std::min(src.size(), maxChars + 4));
    for (unsigned char ch : src) {
        if (ch < 0x80) {
            out.push_back(static_cast<char>(std::toupper(ch)));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    if (out.size() > maxChars) {
        // Trim safely on UTF-8 lead boundary
        std::size_t cut = maxChars - 2;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0u) == 0x80u) {
            --cut;
        }
        out.resize(cut);
        out += "..";
    }
    return out;
}

void drawDpadStickMiniIcon(nxui::Renderer& r, float x, float cy, const nxui::Color& ink) {
    // Mini 4-way D-pad diamond
    r.drawCircle({x + 6.f, cy - 5.5f}, 2.4f, ink, 10);
    r.drawCircle({x + 6.f, cy + 5.5f}, 2.4f, ink, 10);
    r.drawCircle({x + 0.5f, cy}, 2.4f, ink, 10);
    r.drawCircle({x + 11.5f, cy}, 2.4f, ink, 10);
    // Slash separator
    r.drawLine({x + 17.5f, cy + 6.5f}, {x + 22.5f, cy - 6.5f}, ink.withAlpha(ink.a * 0.65f), 1.6f);
    // Mini analog stick knob
    r.drawCircle({x + 31.f, cy}, 6.2f, ink, 16);
    r.drawCircle({x + 31.f, cy}, 3.0f, nxui::Color(0.95f, 0.96f, 0.98f, ink.a), 12);
}

void drawSmallButtonCircle(nxui::Renderer& r, float cx, float cy, float rad, const char* letter,
                           nxui::Font* font, const nxui::Color& fill, const nxui::Color& textCol) {
    r.drawCircle({cx, cy}, rad, fill, 20);
    if (font && letter) {
        const float sc = (rad * 1.18f) / std::max(12.f, font->measure("A").y);
        const nxui::Vec2 sz = font->measure(letter);
        r.drawText(letter, {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 0.5f}, font, textCol, sc);
    }
}

void drawPlayTriangle(nxui::Renderer& r, float cx, float cy, float sz, const nxui::Color& col) {
    const float h = sz * 0.52f;
    const float w = sz * 0.48f;
    r.drawTriangle({cx - w * 0.6f, cy - h},
                   {cx - w * 0.6f, cy + h},
                   {cx + w * 1.1f, cy},
                   col);
}

std::string formatCountDecimal(int n) {
    if (n < 0) n = 0;
    const std::string raw = std::to_string(n);
    if (raw.size() <= 3) return raw;
    std::string out;
    out.reserve(raw.size() + raw.size() / 3);
    const std::size_t rem = raw.size() % 3;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (i > 0 && ((i - rem) % 3 == 0)) out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

// 3-person group silhouette icon (cyan/turquoise) for OpenPak active users
void drawUsersGroupIcon(nxui::Renderer& r, float cx, float cy, float sc,
                        const nxui::Color& col) {
    const nxui::Color sideCol = col.withAlpha(col.a * 0.68f);

    // Left flanking user
    r.drawCircle({cx - 6.9f * sc, cy - 2.3f * sc}, 2.25f * sc, sideCol, 14);
    r.drawRoundedRect({cx - 10.3f * sc, cy + 1.3f * sc, 6.2f * sc, 5.2f * sc},
                      sideCol, 3.0f * sc);

    // Right flanking user
    r.drawCircle({cx + 6.9f * sc, cy - 2.3f * sc}, 2.25f * sc, sideCol, 14);
    r.drawRoundedRect({cx + 4.1f * sc, cy + 1.3f * sc, 6.2f * sc, 5.2f * sc},
                      sideCol, 3.0f * sc);

    // Center foreground user (slightly larger and higher for crisp silhouette separation)
    r.drawCircle({cx, cy - 3.6f * sc}, 3.05f * sc, col, 16);
    r.drawRoundedRect({cx - 4.9f * sc, cy + 0.8f * sc, 9.8f * sc, 6.3f * sc},
                      col, 4.0f * sc);
}

// Wireframe globe/network icon (soft lavender/purple) for Pando Network active users
void drawGlobeNetworkIcon(nxui::Renderer& r, float cx, float cy, float sc,
                          const nxui::Color& col) {
    const float rad = 7.6f * sc;
    const float ringThick = 1.45f * sc;
    const float innerThick = 1.10f * sc;
    const nxui::Color softLine = col.withAlpha(col.a * 0.84f);

    // Subtle tinted interior glow
    r.drawCircle({cx, cy}, rad - 0.5f * sc, col.withAlpha(col.a * 0.14f), 22);

    // Outer circle
    r.drawRoundedRectOutline({cx - rad, cy - rad, rad * 2.f, rad * 2.f},
                             col, rad, ringThick);

    // Inner meridian oval
    const float merRx = rad * 0.48f;
    r.drawRoundedRectOutline({cx - merRx, cy - rad, merRx * 2.f, rad * 2.f},
                             softLine, merRx, innerThick);

    // Vertical prime meridian + horizontal equator
    r.drawLine({cx, cy - rad + 0.8f * sc}, {cx, cy + rad - 0.8f * sc},
               softLine, innerThick);
    r.drawLine({cx - rad + 0.8f * sc, cy}, {cx + rad - 0.8f * sc, cy},
               col, 1.2f * sc);

    // Upper and lower latitude chords
    const float latY = rad * 0.45f;
    const float latHalfW = rad * 0.85f;
    r.drawLine({cx - latHalfW, cy - latY}, {cx + latHalfW, cy - latY},
               softLine, 1.0f * sc);
    r.drawLine({cx - latHalfW, cy + latY}, {cx + latHalfW, cy + latY},
               softLine, 1.0f * sc);
}

} // namespace

int QLaunchArcOverlay::hitTestArcItem(float tx, float ty, int count, float scroll,
                                      float overlayAnim, bool isClosing) {
    if (count <= 0 || overlayAnim < 0.35f) return -1;
    constexpr float halfW = arc::kBaseCartW * 0.5f;
    constexpr float halfH = arc::kBaseCartH * 0.5f;

    // Test front-to-back (closest to center first) so overlapping center cartridge always wins
    const int center = std::clamp(static_cast<int>(std::lround(scroll)), 0, count - 1);
    std::vector<int> order;
    for (int i = std::max(0, center - 4); i <= std::min(count - 1, center + 4); ++i) {
        order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return std::abs(static_cast<float>(a) - scroll) < std::abs(static_cast<float>(b) - scroll);
    });

    for (int idx : order) {
        const float d = static_cast<float>(idx) - scroll;
        const ArcPose pose = arc::evaluatePose(d, overlayAnim, isClosing, 1280.f, 720.f);
        if (pose.alpha <= 0.15f) continue;

        // Transform touch point into local unrotated item frame
        const float dx = tx - pose.x;
        const float dy = ty - pose.y;
        // Screen-space rotation angle is -rotZDeg (+Y down vs +Y up)
        const float rad = pose.rotZDeg * arc::kPi / 180.f;
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float lx = dx * c - dy * s;
        const float ly = dx * s + dy * c;
        const float hw = halfW * pose.scale + 8.f;
        const float hh = halfH * pose.scale + 8.f;
        if (std::abs(lx) <= hw && std::abs(ly) <= hh) {
            return idx;
        }
    }
    return -1;
}

bool QLaunchArcOverlay::hitTestTitlePill(float tx, float ty) {
    return (tx >= 320.f && tx <= 960.f && ty >= 174.f && ty <= 228.f);
}

bool QLaunchArcOverlay::hitTestClosePill(float tx, float ty) {
    return (tx >= 360.f && tx <= 920.f && ty >= 654.f && ty <= 720.f);
}

void QLaunchArcOverlay::drawDimAndBlurBackdrop(nxui::Renderer& r, float dimT, bool darkMode) const {
    if (dimT <= 0.005f) return;

    // 1. Progressive GPU Gaussian blur of the classic HOME Menu rendered underneath
    if (r.gpu().offscreenReady() && dimT > 0.03f) {
        r.captureToOffscreen(false);
        const float blurRadius = 1.45f * dimT;
        if (blurRadius > 0.12f) {
            r.applyBlur(blurRadius, 1);
            r.drawOffscreen(0, {0.f, 0.f, 1280.f, 720.f},
                            nxui::Color::white().withAlpha(std::clamp(dimT * 0.92f, 0.f, 0.92f)));
        }
    }

    // 2. Uniform smoky dimming scrim giving depth while keeping classic HOME Menu clearly recognizable
    const nxui::Color scrim = darkMode
        ? nxui::Color(0.03f, 0.04f, 0.06f, 0.56f * dimT)
        : nxui::Color(0.24f, 0.25f, 0.27f, 0.44f * dimT);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, scrim);

    // Subtle vertical vignette to give crisp contrast for the top white header and center arc
    r.drawGradientRect({0.f, 0.f, 1280.f, 175.f},
                       nxui::Color(0.08f, 0.09f, 0.11f, (darkMode ? 0.34f : 0.24f) * dimT),
                       nxui::Color(0.08f, 0.09f, 0.11f, 0.f));
}

void QLaunchArcOverlay::drawArcLine(nxui::Renderer& r, float lineT, float alpha) const {
    const float a = std::clamp(alpha, 0.f, 1.f);
    const float lt = std::clamp(lineT, 0.f, 1.f);
    if (a <= 0.01f || lt <= 0.01f) return;

    // Symmetrically unfurls from both upper corners (u = +-1.03) toward center (u = 0)
    const float uMinAbs = std::max(0.f, 1.03f * (1.f - lt));

    auto drawHalf = [&](float sign) {
        constexpr int kSteps = 36;
        const float uStart = sign * 1.03f;
        const float uEnd = sign * uMinAbs;
        if (std::abs(uStart - uEnd) < 0.004f) return;

        struct Pass { float thick; nxui::Color col; };
        const Pass passes[4] = {
            {16.0f, nxui::Color(1.00f, 0.80f, 0.82f, 0.10f * a)},
            {9.0f,  nxui::Color(1.00f, 0.88f, 0.90f, 0.22f * a)},
            {4.8f,  nxui::Color(1.00f, 0.95f, 0.96f, 0.48f * a)},
            {2.4f,  nxui::Color(1.00f, 1.00f, 1.00f, 0.94f * a)},
        };

        for (const Pass& pass : passes) {
            Vec2f prev = arc::curvePoint(uStart, 1280.f, 720.f);
            for (int i = 1; i <= kSteps; ++i) {
                const float f = static_cast<float>(i) / static_cast<float>(kSteps);
                const float u = uStart + (uEnd - uStart) * f;
                const Vec2f cur = arc::curvePoint(u, 1280.f, 720.f);
                r.drawLine({prev.x, prev.y}, {cur.x, cur.y}, pass.col, pass.thick);
                prev = cur;
            }
        }
    };

    drawHalf(-1.f);
    drawHalf(+1.f);
}

void QLaunchArcOverlay::drawHeader(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                                   float uiT) const {
    if (uiT <= 0.01f || !titleFont) return;

    const char* heading = "MIS CARTUCHOS";

    const float yOff = -14.f * (1.f - uiT);
    constexpr float titleSc = 0.88f;
    const nxui::Vec2 tsz = titleFont->measure(heading);
    const float tx = 640.f - tsz.x * titleSc * 0.5f;
    const float ty = 42.f + yOff;

    r.drawText(heading, {tx, ty + 1.8f}, titleFont, nxui::Color(0.f, 0.f, 0.f, 0.34f * uiT), titleSc);
    r.drawText(heading, {tx, ty}, titleFont, nxui::Color(0.99f, 0.99f, 1.00f, 0.97f * uiT), titleSc);

    if (subFont) {
        const char* sub = "(OVERLAY)";
        constexpr float subSc = 0.78f;
        const nxui::Vec2 ssz = subFont->measure(sub);
        const float sx = 640.f - ssz.x * subSc * 0.5f;
        const float sy = 76.f + yOff * 0.8f;
        r.drawText(sub, {sx, sy + 1.2f}, subFont, nxui::Color(0.f, 0.f, 0.f, 0.28f * uiT), subSc);
        r.drawText(sub, {sx, sy}, subFont, nxui::Color(0.95f, 0.96f, 0.98f, 0.80f * uiT), subSc);
    }
}

void QLaunchArcOverlay::drawTitlePill(nxui::Renderer& r, const cards::Game* focused,
                                      nxui::Font* subFont, const DrawParams& params, float uiT) const {
    if (uiT <= 0.01f || !subFont || !focused) return;

    const float alpha = uiT * std::clamp(params.pillCrossfade, 0.f, 1.f);
    if (alpha <= 0.01f) return;

    const bool isMounted = (params.mountedIndex >= 0 && params.mountedIndex == params.focusIndex);
    const bool isRunning = (params.runningIndex >= 0 && params.runningIndex == params.focusIndex);

    std::string actionTxt = "Jugar";
    bool showPlayTri = true;
    if (params.isMounting) {
        actionTxt = "Montando...";
        showPlayTri = false;
    } else if (params.isEjecting) {
        actionTxt = "Desmontando...";
        showPlayTri = false;
    } else if (isRunning) {
        actionTxt = "Reanudar";
    } else if (!isMounted) {
        actionTxt = "Montar";
    }

    const std::string titleUpper = toUpperAsciiLimited(
        focused->name.empty() ? std::string("NINTENDO SWITCH") : focused->name, 34);
    const std::string label = titleUpper + "  •  " + actionTxt;

    float textSc = 0.94f;
    const nxui::Vec2 lsz = subFont->measure(label);
    const float triPad = showPlayTri ? 20.f : 0.f;
    const float dotPad = (isMounted && !params.isMounting && !params.isEjecting) ? 16.f : 0.f;
    const float maxTextW = 700.f - dotPad - triPad;
    if (lsz.x * textSc > maxTextW && lsz.x > 1.f) {
        textSc = std::clamp(maxTextW / lsz.x, 0.68f, 0.94f);
    }
    const float contentW = dotPad + lsz.x * textSc + triPad;
    const float pillW = std::clamp(contentW + 46.f, 220.f, 760.f);
    const float pillH = 42.f;

    const float sc = 0.92f + 0.08f * uiT;
    const float yRise = 10.f * (1.f - uiT);
    const float w = pillW * sc;
    const float h = pillH * sc;
    const nxui::Rect pill{640.f - w * 0.5f, 182.f + (pillH - h) * 0.5f + yRise, w, h};
    const float rad = h * 0.5f;

    // Soft drop shadow
    r.drawRoundedRect({pill.x, pill.y + 4.f, pill.width, pill.height},
                      nxui::Color(0.f, 0.f, 0.f, 0.24f * alpha), rad);

    // Translucent frosted light pill matching the reference image
    r.drawRoundedRect(pill, nxui::Color(0.955f, 0.968f, 0.976f, 0.89f * alpha), rad);
    r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.92f * alpha), rad, 1.4f);

    const float startX = 640.f - (contentW * sc) * 0.5f;
    const float cy = pill.y + pill.height * 0.5f;
    const float finalSc = textSc * sc;

    float curX = startX;
    if (dotPad > 0.f) {
        r.drawCircle({curX + 4.f * sc, cy}, 4.5f * sc,
                     nxui::Color(0.08f, 0.72f, 0.44f, alpha), 16);
        curX += dotPad * sc;
    }

    const nxui::Color textCol(0.11f, 0.13f, 0.16f, 0.96f * alpha);
    r.drawText(label, {curX, cy - lsz.y * finalSc * 0.5f}, subFont, textCol, finalSc);
    curX += lsz.x * finalSc;

    if (showPlayTri) {
        drawPlayTriangle(r, curX + 11.f * sc, cy + 0.5f, 11.f * sc, textCol);
    }
}

void QLaunchArcOverlay::drawOnlineBreakdownPill(nxui::Renderer& r, const cards::Game* focused,
                                                nxui::Font* subFont, const DrawParams& params,
                                                float uiT, bool shiftForMountedBadge) const {
    if (uiT <= 0.01f || !subFont || !focused || !params.showOnlineBreakdown) return;

    const float alpha = arc::clamp01(uiT);
    if (alpha <= 0.01f) return;

    int openpak = 0;
    int pando = 0;
    if (params.nextendoPlayers) {
        const std::uint64_t nxTid = cards::nextendoTitleId(*focused);
        if (nxTid != 0) {
            cards::OnlineTitleCounts oc{};
            cards::findOnlineCounts(*params.nextendoPlayers, nxTid, oc);
            openpak = oc.openpakCount();
            pando = oc.pandoCount();
        }
    }

    const std::string opText = formatCountDecimal(openpak) + " OpenPak";
    const std::string pnText = formatCountDecimal(pando) + " Pando Network";

    float textSc = 0.88f;
    const nxui::Vec2 opSz = subFont->measure(opText);
    const nxui::Vec2 pnSz = subFont->measure(pnText);

    constexpr float kOpIconW = 21.f;
    constexpr float kPnIconW = 16.f;
    constexpr float kIconGap = 8.f;
    constexpr float kSepGap  = 16.f;
    constexpr float kSepW    = 1.3f;
    constexpr float kPadX    = 22.f;

    const float fixedExtras = kOpIconW + kIconGap + kSepGap + kSepW + kSepGap + kPnIconW + kIconGap;
    const float rawTextW = opSz.x + pnSz.x;
    const float maxTextW = 680.f - fixedExtras;
    if (rawTextW * textSc > maxTextW && rawTextW > 1.f) {
        textSc = std::clamp(maxTextW / rawTextW, 0.68f, 0.88f);
    }

    const float contentW = fixedExtras + rawTextW * textSc;
    const float pillW = std::clamp(contentW + kPadX * 2.f, 290.f, 740.f);
    const float pillH = 42.f;

    const float sc = 0.94f + 0.06f * alpha;
    const float yRise = 10.f * (1.f - alpha);
    const float baseY = shiftForMountedBadge ? 540.f : 532.f;
    const float w = pillW * sc;
    const float h = pillH * sc;
    const nxui::Rect pill{640.f - w * 0.5f, baseY + (pillH - h) * 0.5f + yRise, w, h};
    const float rad = h * 0.5f;
    const float cy = pill.y + pill.height * 0.5f;

    const nxui::Color bgCol(0.095f, 0.110f, 0.148f, 0.80f * alpha);
    const nxui::Color borderCol(0.86f, 0.91f, 0.98f, 0.28f * alpha);
    const nxui::Color opIconCol(0.29f, 0.85f, 0.90f, 0.98f * alpha);
    const nxui::Color opTextCol(0.35f, 0.88f, 0.93f, 0.98f * alpha);
    const nxui::Color sepCol(1.f, 1.f, 1.f, 0.24f * alpha);
    const nxui::Color pnIconCol(0.67f, 0.56f, 0.99f, 0.98f * alpha);
    const nxui::Color pnTextCol(0.73f, 0.64f, 1.00f, 0.98f * alpha);
    const nxui::Color textShadow(0.f, 0.f, 0.f, 0.30f * alpha);

    // Subtle soft drop shadow + dark translucent capsule + thin translucent border
    r.drawRoundedRect({pill.x, pill.y + 3.5f * sc, pill.width, pill.height},
                      nxui::Color(0.f, 0.f, 0.f, 0.28f * alpha), rad);
    r.drawRoundedRect(pill, bgCol, rad);
    r.drawRoundedRectOutline(pill, borderCol, rad, 1.35f);

    const float finalSc = textSc * sc;
    float curX = 640.f - (contentW * sc) * 0.5f;

    // 1. Left: OpenPak group icon + "<N> OpenPak" (cyan/turquoise)
    drawUsersGroupIcon(r, curX + (kOpIconW * 0.5f) * sc, cy, sc, opIconCol);
    curX += (kOpIconW + kIconGap) * sc;

    const float opTy = cy - opSz.y * finalSc * 0.5f;
    r.drawText(opText, {curX, opTy + 1.0f * sc}, subFont, textShadow, finalSc);
    r.drawText(opText, {curX, opTy}, subFont, opTextCol, finalSc);
    curX += opSz.x * finalSc + kSepGap * sc;

    // 2. Center: thin low-opacity vertical divider
    const float sepH = 20.f * sc;
    r.drawRect({curX, cy - sepH * 0.5f, kSepW * sc, sepH}, sepCol);
    curX += (kSepW + kSepGap) * sc;

    // 3. Right: Pando Network globe icon + "<M> Pando Network" (soft purple/lavender)
    drawGlobeNetworkIcon(r, curX + (kPnIconW * 0.5f) * sc, cy, sc, pnIconCol);
    curX += (kPnIconW + kIconGap) * sc;

    const float pnTy = cy - pnSz.y * finalSc * 0.5f;
    r.drawText(pnText, {curX, pnTy + 1.0f * sc}, subFont, textShadow, finalSc);
    r.drawText(pnText, {curX, pnTy}, subFont, pnTextCol, finalSc);
}

void QLaunchArcOverlay::drawBottomGuidePill(nxui::Renderer& r, nxui::Font* subFont,
                                            nxui::Font* badgeFont, bool showEjectHint, float uiT) const {
    if (uiT <= 0.01f || !subFont || !badgeFont) return;

    const float ySlide = 22.f * (1.f - uiT);
    const nxui::Color ink(0.14f, 0.15f, 0.18f, 0.96f * uiT);
    const nxui::Color sepCol(0.32f, 0.34f, 0.38f, 0.72f * uiT);
    const nxui::Color badgeText(0.98f, 0.99f, 1.f, uiT);

    constexpr float sc = 0.88f;
    const char* txtNav = "Navegar";
    const char* txtSel = "Seleccionar";
    const char* txtEj  = "Expulsar";
    const char* txtCls = "Cerrar";
    const float wNav = subFont->measure(txtNav).x * sc;
    const float wSel = subFont->measure(txtSel).x * sc;
    const float wEj  = showEjectHint ? (subFont->measure(txtEj).x * sc) : 0.f;
    const float wCls = subFont->measure(txtCls).x * sc;

    // Layout horizontally centered inside the frosted pill, adapting cleanly when (Y) Expulsar is visible
    float totalW = 42.f + wNav + 24.f + 26.f + wSel + 24.f + 26.f + wCls;
    if (showEjectHint) {
        totalW += 24.f + 26.f + wEj;
    }

    const float pillW = std::clamp(totalW + 68.f, 470.f, 760.f);
    const float pillH = 54.f;
    const nxui::Rect pill{640.f - pillW * 0.5f, 668.f + ySlide, pillW, pillH + 18.f};

    // Subtle soft glow / drop shadow around the bottom tab pill
    r.drawRoundedRect({pill.x - 3.f, pill.y - 2.f, pill.width + 6.f, pill.height + 4.f},
                      nxui::Color(0.f, 0.f, 0.f, 0.18f * uiT), 28.f);
    // Frosted bright white curved bottom pill matching the reference image
    r.drawRoundedRect(pill, nxui::Color(0.96f, 0.97f, 0.98f, 0.90f * uiT), 26.f);
    r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.94f * uiT), 26.f, 1.4f);

    float x = 640.f - totalW * 0.5f;
    const float cy = 694.f + ySlide;
    const float ty = cy - subFont->measure("Ag").y * sc * 0.5f;

    drawDpadStickMiniIcon(r, x, cy, ink);
    x += 42.f;
    r.drawText(txtNav, {x, ty}, subFont, ink, sc);
    x += wNav + 12.f;

    r.drawCircle({x, cy}, 2.4f, sepCol, 10);
    x += 12.f;

    drawSmallButtonCircle(r, x + 10.f, cy, 10.5f, "A", badgeFont, ink, badgeText);
    x += 26.f;
    r.drawText(txtSel, {x, ty}, subFont, ink, sc);
    x += wSel + 12.f;

    if (showEjectHint) {
        r.drawCircle({x, cy}, 2.4f, sepCol, 10);
        x += 12.f;

        drawSmallButtonCircle(r, x + 10.f, cy, 10.5f, "Y", badgeFont,
                              nxui::Color(0.86f, 0.10f, 0.16f, 0.96f * uiT), badgeText);
        x += 26.f;
        r.drawText(txtEj, {x, ty}, subFont, ink, sc);
        x += wEj + 12.f;
    }

    r.drawCircle({x, cy}, 2.4f, sepCol, 10);
    x += 12.f;

    drawSmallButtonCircle(r, x + 10.f, cy, 10.5f, "B", badgeFont, ink, badgeText);
    x += 26.f;
    r.drawText(txtCls, {x, ty}, subFont, ink, sc);
}

void QLaunchArcOverlay::drawTileArrivalFeedback(nxui::Renderer& r, float flash) const {
    const float f = arc::clamp01(flash);
    if (f <= 0.01f) return;

    // Tile 0 canonical rect on classic Switch HOME row: {106, 192, 256, 256}
    const nxui::Rect tile0{106.f, 192.f, 256.f, 256.f};
    const float expand = 10.f + 14.f * (1.f - f);
    r.drawRoundedRectOutline(tile0.expanded(expand),
                             nxui::Color(0.12f, 0.88f, 0.98f, 0.45f * f), 10.f, 4.5f);
    r.drawRoundedRectOutline(tile0.expanded(7.f),
                             nxui::Color(0.95f, 1.00f, 1.00f, 0.88f * f), 6.f, 3.2f);
}

void QLaunchArcOverlay::draw(nxui::Renderer& r,
                             const std::vector<cards::Game>& items,
                             xciflow::CartridgeArtCache& artCache,
                             nxui::Font* titleFont,
                             nxui::Font* subFont,
                             nxui::Font* badgeFont,
                             const DrawParams& params) const {
    const bool mountActive = (params.mountAnim != nullptr && params.mountAnim->active);
    if (mountActive) {
        const MountAnimFrame& mf = *params.mountAnim;

        // Pass A: Overlay chrome + carousel items (shifting smoothly to open a gap for returning cart,
        // and exiting smoothly along the U-arc during OverlayExit)
        if (mf.renderOverlayLayer) {
            const float chromeA = arc::clamp01(mf.overlayChromeAlpha);
            if (chromeA > 0.005f) {
                drawDimAndBlurBackdrop(r, chromeA, params.darkMode);
                drawArcLine(r, chromeA, chromeA);
                drawHeader(r, titleFont, subFont, chromeA);
            }

            const float secVis = arc::clamp01(1.f - mf.secondaryExitT);
            const int n = static_cast<int>(items.size());
            if (n > 0 && secVis > 0.005f) {
                constexpr float halfW = arc::kBaseCartW * 0.5f;
                constexpr float halfH = arc::kBaseCartH * 0.5f;
                constexpr float cornerRad = 13.5f;
                const int center = std::clamp(static_cast<int>(std::lround(params.scroll)), 0, n - 1);
                std::vector<int> drawOrder;
                drawOrder.reserve(10);
                for (int i = std::max(0, center - 4); i <= std::min(n - 1, center + 4); ++i) {
                    // Only hide target cartridge when it is being drawn exclusively in the foreground pass
                    if (mf.drawSelectedCart && i == params.mountTargetIndex) continue;
                    if (std::abs(static_cast<float>(i) - params.scroll) <= 3.85f) {
                        drawOrder.push_back(i);
                    }
                }
                std::sort(drawOrder.begin(), drawOrder.end(), [&](int a, int b) {
                    return std::abs(static_cast<float>(a) - params.scroll) >
                           std::abs(static_cast<float>(b) - params.scroll);
                });

                for (int idx : drawOrder) {
                    float d = static_cast<float>(idx) - params.scroll;
                    // Smoothly open space in the carousel for the returning ejected cartridge
                    if (mf.carouselGapOpen > 0.001f) {
                        if (params.ejectShiftLeft && idx < params.ejectInsertIdx) {
                            d -= mf.carouselGapOpen;
                        } else if (!params.ejectShiftLeft && idx >= params.ejectInsertIdx) {
                            d += mf.carouselGapOpen;
                        }
                    }
                    const ArcPose pose = arc::evaluatePose(d, secVis, /*isClosing=*/true, 1280.f, 720.f);
                    if (pose.alpha <= 0.01f) continue;

                    const auto& g = items[static_cast<std::size_t>(idx)];
                    const Mat4 shMvp = buildScreenQuadMvp(
                        pose.x + 2.f, pose.y + 10.f * pose.scale, pose.rotZDeg, pose.scale);
                    r.drawQuad3D(nullptr, shMvp.m, halfW + 3.f, halfH + 3.f, cornerRad + 3.f,
                                 nxui::Color(0.f, 0.f, 0.f, 0.28f * pose.alpha));

                    const Mat4 mvp = buildScreenQuadMvp(pose.x, pose.y, pose.rotZDeg, pose.scale);
                    float texFade = 0.f;
                    const nxui::Texture* tex = artCache.find(g.id, xciflow::ArtStyle::Cartridge, params.nowSec, texFade);
                    const float shade = 0.86f + 0.14f * pose.focusFactor;
                    if (tex && tex->valid()) {
                        r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad,
                                     nxui::Color(shade, shade, shade, pose.alpha * texFade));
                    } else {
                        r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad,
                                     nxui::Color(0.14f * shade, 0.15f * shade, 0.18f * shade, pose.alpha));
                    }
                }
            }

            if (chromeA > 0.005f) {
                const int pillIdx = (mf.drawSelectedCart && params.mountTargetIndex >= 0 && params.mountTargetIndex < n)
                    ? params.mountTargetIndex
                    : params.focusIndex;
                const cards::Game* focused = (n > 0 && pillIdx >= 0 && pillIdx < n)
                    ? &items[static_cast<std::size_t>(pillIdx)]
                    : nullptr;
                drawTitlePill(r, focused, subFont, params, chromeA);
                drawOnlineBreakdownPill(r, focused, subFont, params, chromeA, false);
                drawBottomGuidePill(r, subFont, badgeFont,
                                    params.hasMountedCartridge && !params.isEjecting, chromeA);
            }
        }

        // Pass B: Unified top-right virtual slot + ejecting & inserting cartridges (clipped cleanly at slot seam)
        slot_render::drawSlotBack(r, mf.slotX, mf.slotY, mf.slotVis, params.darkMode);
        if (mf.drawEjectCart) {
            slot_render::drawCartridgeQuad(r, artCache, params.ejectTargetId,
                                           mf.ejectX, mf.ejectY, mf.ejectRotZ, mf.ejectScale,
                                           mf.ejectAlpha, 0.f,
                                           mf.ejectUseTopClip, mf.ejectClipTopY, params.nowSec);
        }
        if (mf.drawSelectedCart) {
            slot_render::drawCartridgeQuad(r, artCache, params.mountTargetId,
                                           mf.cartX, mf.cartY, mf.cartRotZ, mf.cartScale,
                                           mf.cartAlpha, mf.confirmGlow,
                                           mf.useTopClip, mf.clipTopY, params.nowSec);
        }
        slot_render::drawSlotFrontLip(r, mf.slotX, mf.slotY,
                                      mf.slotVis, mf.slotGlow, mf.slotFlash, mf.errorFlash,
                                      mf.waitingOp, params.darkMode, params.nowSec);
        drawTileArrivalFeedback(r, mf.tileArrivalFlash);
        if (params.insertedBubbleAlpha > 0.005f && !mf.renderOverlayLayer) {
            slot_render::drawInsertedBubble(r, subFont, params.mountTargetName,
                                            mf.slotX, mf.slotY,
                                            params.insertedBubbleAlpha, params.darkMode);
        }
        return;
    }

    const float t = arc::clamp01(params.overlayAnim);
    if (t <= 0.002f) return;

    const float dimT  = arc::easeOutCubic(arc::phase01(t, 0.00f, 0.65f));
    const float lineT = arc::easeOutQuart(arc::phase01(t, 0.06f, 0.78f));
    const float hdrT  = arc::easeOutCubic(arc::phase01(t, 0.20f, 0.84f));
    const float pillT = arc::easeOutCubic(arc::phase01(t, 0.34f, 1.00f));
    const float barT  = arc::easeOutCubic(arc::phase01(t, 0.26f, 0.92f));

    // 1. Uniform dim & progressive GPU blur over the classic HOME Menu
    drawDimAndBlurBackdrop(r, dimT, params.darkMode);

    // 2. Corner-to-corner glowing U-arc curve behind the cartridges
    drawArcLine(r, lineT, dimT);

    // 3. Minimalist top header ("MIS CARTUCHOS / (OVERLAY)")
    drawHeader(r, titleFont, subFont, hdrT);

    // 4. Arched cartridge carousel (back-to-front sorted by distance from center)
    constexpr float halfW = arc::kBaseCartW * 0.5f;
    constexpr float halfH = arc::kBaseCartH * 0.5f;
    constexpr float cornerRad = 13.5f;

    // 4a. USB-disconnecting ghost cartridges gliding softly off-arc
    if (params.exitingItems && !params.exitingItems->empty()) {
        for (const auto& ex : *params.exitingItems) {
            if (ex.progress >= 0.999f) continue;
            const float exAlpha = (1.f - arc::easeInCubic(ex.progress));
            ArcPose pose = arc::evaluatePose(ex.relD, t, params.isClosing, 1280.f, 720.f);
            pose.y += 42.f * arc::easeInCubic(ex.progress);
            pose.scale *= (1.f - 0.16f * ex.progress);
            const float a = pose.alpha * exAlpha;
            if (a <= 0.01f) continue;

            float texFade = 0.f;
            const nxui::Texture* tex = artCache.find(ex.id, xciflow::ArtStyle::Cartridge, params.nowSec, texFade);
            const Mat4 mvp = buildScreenQuadMvp(pose.x, pose.y, pose.rotZDeg, pose.scale);
            if (tex && tex->valid()) {
                r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad,
                             nxui::Color(1.f, 1.f, 1.f, a * texFade));
            }
        }
    }

    const int n = static_cast<int>(items.size());
    if (n > 0) {
        const int center = std::clamp(static_cast<int>(std::lround(params.scroll)), 0, n - 1);
        std::vector<int> drawOrder;
        drawOrder.reserve(10);
        for (int i = std::max(0, center - 4); i <= std::min(n - 1, center + 4); ++i) {
            if (std::abs(static_cast<float>(i) - params.scroll) <= 3.85f) {
                drawOrder.push_back(i);
            }
        }
        std::sort(drawOrder.begin(), drawOrder.end(), [&](int a, int b) {
            return std::abs(static_cast<float>(a) - params.scroll) >
                   std::abs(static_cast<float>(b) - params.scroll);
        });

        for (int idx : drawOrder) {
            const float d = static_cast<float>(idx) - params.scroll;
            ArcPose pose = arc::evaluatePose(d, t, params.isClosing, 1280.f, 720.f);

            // Optional USB hot-plug enter animation
            if (params.enterProgress && idx >= 0 &&
                static_cast<std::size_t>(idx) < params.enterProgress->size()) {
                const float ep = arc::easeOutCubic((*params.enterProgress)[static_cast<std::size_t>(idx)]);
                if (ep < 0.999f) {
                    pose.y -= 36.f * (1.f - ep);
                    pose.scale *= (0.84f + 0.16f * ep);
                    pose.alpha *= ep;
                }
            }

            if (pose.alpha <= 0.01f) continue;

            const auto& g = items[static_cast<std::size_t>(idx)];
            const bool isMounted = (idx == params.mountedIndex);
            const bool isRunning = (idx == params.runningIndex);
            const bool isCenterBusy = (idx == params.focusIndex) && (params.isMounting || params.isEjecting);

            // Subtle levitation / settle pulse while mounting or ejecting
            float extraY = 0.f;
            if (isCenterBusy) {
                extraY = -4.f * std::sin(params.nowSec * 6.5f);
            }

            // 1. Soft rotated drop shadow behind cartridge
            {
                const Mat4 shMvp = buildScreenQuadMvp(
                    pose.x + 2.f, pose.y + extraY + 10.f * pose.scale,
                    pose.rotZDeg, pose.scale);
                r.drawQuad3D(nullptr, shMvp.m, halfW + 3.f, halfH + 3.f, cornerRad + 3.f,
                             nxui::Color(0.f, 0.f, 0.f, (0.30f + 0.12f * pose.focusFactor) * pose.alpha));
            }

            // 2. Center selected cartridge illuminated glow halo & subtle border (matching reference image!)
            const float glow = pose.focusFactor * pose.alpha;
            const Mat4 mvp = buildScreenQuadMvp(pose.x, pose.y + extraY, pose.rotZDeg, pose.scale);

            if (glow > 0.02f) {
                const float pulse = 0.88f + 0.12f * std::sin(params.nowSec * (isCenterBusy ? 7.5f : 2.6f));
                // Warm luminous rosy-white glow matching reference; shifts softly to luminous teal-emerald if mounted
                const nxui::Color glowTint = isMounted
                    ? nxui::Color(0.32f, 0.96f, 0.78f, 1.f)
                    : (isCenterBusy ? nxui::Color(0.38f, 0.86f, 1.00f, 1.f)
                                    : nxui::Color(1.00f, 0.78f, 0.80f, 1.f));

                r.drawQuad3D(nullptr, mvp.m, halfW + 13.f, halfH + 13.f, cornerRad + 11.f,
                             glowTint.withAlpha(0.14f * glow * pulse));
                r.drawQuad3D(nullptr, mvp.m, halfW + 8.f, halfH + 8.f, cornerRad + 7.f,
                             glowTint.withAlpha(0.28f * glow * pulse));
                r.drawQuad3D(nullptr, mvp.m, halfW + 4.f, halfH + 4.f, cornerRad + 4.f,
                             nxui::Color(1.00f, 0.96f, 0.97f, 0.62f * glow));
            } else if (isMounted) {
                // Subtle emerald halo on mounted side cartridge so you can always spot the active XCI
                r.drawQuad3D(nullptr, mvp.m, halfW + 5.f, halfH + 5.f, cornerRad + 4.f,
                             nxui::Color(0.24f, 0.90f, 0.66f, 0.34f * pose.alpha));
            }

            // 3. Cartridge surface texture (asynchronous LRU cache)
            float texFade = 0.f;
            const nxui::Texture* tex = artCache.find(g.id, xciflow::ArtStyle::Cartridge, params.nowSec, texFade);
            // Slight depth-softening on far side cartridges keeps center crisp and prominent
            const float shade = 0.86f + 0.14f * pose.focusFactor;

            if (!tex || !tex->valid() || texFade < 0.99f) {
                r.drawQuad3D(nullptr, mvp.m, halfW, halfH, cornerRad,
                             nxui::Color(0.14f * shade, 0.15f * shade, 0.18f * shade, pose.alpha));
            }
            if (tex && tex->valid()) {
                r.drawQuad3D(tex, mvp.m, halfW, halfH, cornerRad,
                             nxui::Color(shade, shade, shade, pose.alpha * texFade));
            }

            // 4. Crisp illuminated rim outline around focused cartridge (matches Mario Odyssey glow rim in reference)
            if (glow > 0.04f) {
                const nxui::Color rimCol = isMounted
                    ? nxui::Color(0.58f, 1.00f, 0.86f, 0.96f * glow)
                    : nxui::Color(1.00f, 0.96f, 0.97f, 0.94f * glow);
                r.drawQuad3D(nullptr, mvp.m, halfW + 2.5f, halfH + 2.5f, cornerRad + 2.5f,
                             rimCol, 2.8f);
            }

            // 5. OpenPak + Pando dual-network player badge on upper-right of cartridge (never combined total)
            if (params.nextendoPlayers && !params.nextendoPlayers->empty() && pose.alpha > 0.35f) {
                const std::uint64_t nxTid = cards::nextendoTitleId(g);
                if (nxTid != 0) {
                    cards::OnlineTitleCounts oc{};
                    cards::findOnlineCounts(*params.nextendoPlayers, nxTid, oc);
                    int bw = 0, bh = 0;
                    if (const nxui::Texture* bTex = artCache.getNextendoBadge(r.gpu(), r, oc.openpakCount(), oc.pandoCount(), bw, bh)) {
                        const float bHalfH = std::min(13.5f, bh * 0.24f);
                        const float bHalfW = std::min(halfW - 10.f, bHalfH * (static_cast<float>(bw) / std::max(1.f, static_cast<float>(bh))));
                        const float localX = halfW - bHalfW - 8.f;
                        const float localY = halfH - bHalfH - 10.f;
                        const float rad = pose.rotZDeg * arc::kPi / 180.f;
                        const float c = std::cos(rad);
                        const float s = std::sin(rad);
                        const float rx = (localX * c - localY * s) * pose.scale;
                        const float ry = (localX * s + localY * c) * pose.scale;
                        const Mat4 bMvp = buildScreenQuadMvp(pose.x + rx, pose.y + extraY - ry,
                                                             pose.rotZDeg, pose.scale);
                        r.drawQuad3D(bTex, bMvp.m, bHalfW, bHalfH, bHalfH,
                                     nxui::Color(1.f, 1.f, 1.f, pose.alpha * 0.96f));
                    }
                }
            }

            // 6. Subtle mounted/running pill beneath center cartridge (only when mounted or running)
            if ((isMounted || isRunning) && pose.focusFactor > 0.65f && badgeFont) {
                const char* badgeTxt = isRunning ? "EN EJECUCION" : "CARTUCHO MONTADO";
                const nxui::Color bFill = isRunning
                    ? nxui::Color(0.08f, 0.64f, 0.36f, 0.92f * glow)
                    : nxui::Color(0.08f, 0.56f, 0.88f, 0.92f * glow);
                constexpr float bsc = 0.66f;
                const nxui::Vec2 bsz = badgeFont->measure(badgeTxt);
                const float bw = bsz.x * bsc + 20.f;
                const float bh = 22.f;
                const float bx = pose.x - bw * 0.5f;
                const float by = pose.y + extraY + halfH * pose.scale + 10.f;
                r.drawRoundedRect({bx, by, bw, bh}, bFill, 11.f);
                r.drawRoundedRectOutline({bx, by, bw, bh}, nxui::Color(1.f, 1.f, 1.f, 0.55f * glow), 11.f, 1.f);
                r.drawText(badgeTxt, {pose.x - bsz.x * bsc * 0.5f, by + (bh - bsz.y * bsc) * 0.5f},
                           badgeFont, nxui::Color(1.f, 1.f, 1.f, glow), bsc);
            }
        }
    } else if (subFont && hdrT > 0.1f) {
        const char* emptyMsg = params.hasMountedCartridge
            ? "Tu cartucho ya esta insertado  •  Pulsa Y para expulsarlo"
            : "No se encontraron archivos .xci en microSD ni USB";
        const nxui::Vec2 esz = subFont->measure(emptyMsg);
        const nxui::Rect pill{640.f - esz.x * 0.5f - 28.f, 348.f, esz.x + 56.f, 48.f};
        r.drawRoundedRect(pill, nxui::Color(0.10f, 0.12f, 0.16f, 0.80f * hdrT), 24.f);
        r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.25f * hdrT), 24.f, 1.2f);
        r.drawText(emptyMsg, {640.f - esz.x * 0.5f, 362.f}, subFont,
                   nxui::Color(0.95f, 0.97f, 1.f, hdrT), 1.f);
    }

    // 5. Floating translucent title pill directly above the center cartridge
    const cards::Game* focused = (n > 0 && params.focusIndex >= 0 && params.focusIndex < n)
        ? &items[static_cast<std::size_t>(params.focusIndex)]
        : nullptr;
    drawTitlePill(r, focused, subFont, params, pillT);

    // 5b. Active-users breakdown pill (OpenPak | Pando Network) centered directly beneath the selected cartridge
    const bool focusedHasMountBadge = (focused != nullptr) &&
        ((params.mountedIndex >= 0 && params.mountedIndex == params.focusIndex) ||
         (params.runningIndex >= 0 && params.runningIndex == params.focusIndex));
    drawOnlineBreakdownPill(r, focused, subFont, params, pillT, focusedHasMountBadge);

    // 6. Centered frosted bottom control guide pill (shows (Y) Expulsar only when a cartridge is mounted)
    drawBottomGuidePill(r, subFont, badgeFont,
                        params.hasMountedCartridge && !params.isEjecting, barT);
}

} // namespace qlaunchmod
