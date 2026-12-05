#include "VitaLiveAreaCard.hpp"
#include "XciManager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace psvita {
namespace {

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kTopBarH = 42.f;
constexpr float kPageH   = 720.f - kTopBarH; // 678px
constexpr float kPageMidX = 640.f;
constexpr float kPageMidY = kTopBarH + kPageH * 0.5f; // 381px

// Camera Z chosen so at z=0 with fovY=40deg, 1 world unit == 1 exact logical pixel (1280x720)!
// 360 / tan(20 deg) = 989.09246
constexpr float kFovYDeg = 40.f;
constexpr float kCamZ    = 989.09246f;

constexpr float kGateW   = 920.f;
constexpr float kGateH   = 302.f;
constexpr float kGateX   = (1280.f - kGateW) * 0.5f;
constexpr float kGateY   = 186.f;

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
        r.m[12] = x; r.m[13] = y; r.m[14] = z;
        return r;
    }

    static Mat4 rotateX(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad), s = std::sin(rad);
        Mat4 r = identity();
        r.m[5]  =  c; r.m[9]  = -s;
        r.m[6]  =  s; r.m[10] =  c;
        return r;
    }

    static Mat4 rotateY(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad), s = std::sin(rad);
        Mat4 r = identity();
        r.m[0]  =  c; r.m[8]  =  s;
        r.m[2]  = -s; r.m[10] =  c;
        return r;
    }

    static Mat4 scale(float sx, float sy, float sz = 1.f) {
        Mat4 r = identity();
        r.m[0] = sx; r.m[5] = sy; r.m[10] = sz;
        return r;
    }
};

inline float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

inline float easeInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f) ? (4.f * t * t * t) : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

std::string normalizeVer(const std::string& raw) {
    if (raw.empty()) return {};
    if (raw[0] == 'v' || raw[0] == 'V') return "v" + raw.substr(1);
    return "v" + raw;
}

std::string fitSingleLine(const std::string& raw, nxui::Font* font, float scale, float maxW) {
    if (!font || raw.empty()) return {};
    if (font->measure(raw).x * scale <= maxW) return raw;
    std::string out = raw;
    while (out.size() > 3) {
        out.pop_back();
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (font->measure(out + "...").x * scale <= maxW) return out + "...";
    }
    return out;
}

} // namespace

void VitaLiveAreaCard::open(const cards::Game& g, bool isMounted, bool isRunning,
                            const std::string& activeUserName,
                            nxui::Vec2 originBubbleCenter, float originBubbleRadius) {
    m_open = true;
    m_closing = false;
    m_anim = 0.f;
    m_originPos = originBubbleCenter;
    m_originRadius = std::max(30.f, originBubbleRadius);
    m_game = g;
    m_isMounted = isMounted;
    m_isRunning = isRunning;
    m_isBusy = false;
    m_busyLabel.clear();
    m_userName = activeUserName;
    m_focusRow = 1;
    m_gateBtnSel = 0;
    m_shortcutSel = 0;
    rebuildShortcuts();
}

void VitaLiveAreaCard::updateOriginPose(nxui::Vec2 originBubbleCenter, float originBubbleRadius) {
    m_originPos = originBubbleCenter;
    m_originRadius = std::max(30.f, originBubbleRadius);
}

void VitaLiveAreaCard::syncFlags(bool isMounted, bool isRunning, bool isBusy,
                                 const std::string& busyLabel, const std::string& activeUserName) {
    const bool changed = (m_isMounted != isMounted || m_isRunning != isRunning);
    m_isMounted = isMounted;
    m_isRunning = isRunning;
    m_isBusy = isBusy;
    m_busyLabel = busyLabel;
    m_userName = activeUserName;
    if (changed) rebuildShortcuts();
    if (!hasSecondaryAction() && m_gateBtnSel > 0) m_gateBtnSel = 0;
    if (!m_shortcuts.empty()) {
        m_shortcutSel = std::clamp(m_shortcutSel, 0, static_cast<int>(m_shortcuts.size()) - 1);
    }
}

void VitaLiveAreaCard::rebuildShortcuts() {
    m_shortcuts.clear();
    if (m_isRunning) {
        m_shortcuts.push_back({"Cerrar", "X", Action::Secondary, {0.86f, 0.22f, 0.28f, 1.f}});
    } else if (m_game.isXci() && m_isMounted) {
        m_shortcuts.push_back({"Desmontar", "E", Action::Secondary, {0.86f, 0.34f, 0.18f, 1.f}});
    } else if (!m_game.isXci() && m_game.path.empty()) {
        m_shortcuts.push_back({"HB (R+A)", "R", Action::TitleOverride, {0.48f, 0.28f, 0.90f, 1.f}});
    }
    m_shortcuts.push_back({"Perfil", "U", Action::PickProfile, {0.14f, 0.62f, 0.94f, 1.f}});
    m_shortcuts.push_back({"Actualizar", "O", Action::Rescan, {0.10f, 0.72f, 0.56f, 1.f}});
    m_shortcuts.push_back({"Ajustes", "S", Action::OpenSettings, {0.26f, 0.44f, 0.74f, 1.f}});
}

void VitaLiveAreaCard::beginClose() {
    if (!m_open || m_closing) return;
    m_closing = true;
}

void VitaLiveAreaCard::closeImmediate() {
    m_open = false;
    m_closing = false;
    m_anim = 0.f;
}

bool VitaLiveAreaCard::update(float dt) {
    if (!m_open) return false;
    if (m_closing) {
        // Exact continuous reverse transition (0.56s: fold corner -> shrink page -> flip 3D sphere back into slot)
        m_anim = std::max(0.f, m_anim - dt / 0.56f);
        if (m_anim <= 0.001f) {
            m_anim = 0.f;
            m_open = false;
            m_closing = false;
        }
        return true;
    }
    if (m_anim < 1.f) {
        // Unified continuous PS Vita opening transition (0.62s)
        m_anim = std::min(1.f, m_anim + dt / 0.62f);
        return true;
    }
    return m_isBusy;
}

bool VitaLiveAreaCard::hasSecondaryAction() const {
    if (m_isRunning) return true;
    if (m_game.isXci() && m_isMounted) return true;
    return false;
}

bool VitaLiveAreaCard::navigate(int dx, int dy) {
    if (!isInteractive()) return false;
    if (dy < 0 && m_focusRow == 1 && !m_shortcuts.empty()) { m_focusRow = 0; return true; }
    if (dy > 0 && m_focusRow == 0) { m_focusRow = 1; return true; }
    if (dx != 0) {
        if (m_focusRow == 0 && !m_shortcuts.empty()) {
            const int n = static_cast<int>(m_shortcuts.size());
            const int next = std::clamp(m_shortcutSel + dx, 0, n - 1);
            if (next != m_shortcutSel) { m_shortcutSel = next; return true; }
        } else if (m_focusRow == 1 && hasSecondaryAction()) {
            const int next = std::clamp(m_gateBtnSel + dx, 0, 1);
            if (next != m_gateBtnSel) { m_gateBtnSel = next; return true; }
        }
    }
    return false;
}

VitaLiveAreaCard::Action VitaLiveAreaCard::activateSelected() const {
    if (!isInteractive()) return Action::None;
    if (m_focusRow == 0 && m_shortcutSel >= 0 && m_shortcutSel < static_cast<int>(m_shortcuts.size())) {
        return m_shortcuts[static_cast<std::size_t>(m_shortcutSel)].action;
    }
    if (m_gateBtnSel == 1 && hasSecondaryAction()) return Action::Secondary;
    return Action::Primary;
}

nxui::Vec2 VitaLiveAreaCard::shortcutCenter(int index, float scale, nxui::Vec2 pageCenter) const {
    const int n = static_cast<int>(m_shortcuts.size());
    constexpr float kStep = 114.f;
    const float localX = 640.f - (static_cast<float>(n - 1) * kStep) * 0.5f + static_cast<float>(index) * kStep;
    const float localY = 96.f;
    return {
        pageCenter.x + (localX - kPageMidX) * scale,
        pageCenter.y + (localY - kPageMidY) * scale,
    };
}

nxui::Rect VitaLiveAreaCard::primaryBtnRect(float scale, nxui::Vec2 pageCenter) const {
    const float w = hasSecondaryAction() ? 276.f : 316.f;
    const float h = 62.f;
    const float cx = hasSecondaryAction() ? (640.f - 144.f) : 640.f;
    const float cy = kGateY + kGateH - 4.f;
    const float sx = pageCenter.x + (cx - kPageMidX) * scale;
    const float sy = pageCenter.y + (cy - kPageMidY) * scale;
    return {sx - w * 0.5f * scale, sy - h * 0.5f * scale, w * scale, h * scale};
}

nxui::Rect VitaLiveAreaCard::secondaryBtnRect(float scale, nxui::Vec2 pageCenter) const {
    const float w = 232.f;
    const float h = 62.f;
    const float cx = 640.f + 156.f;
    const float cy = kGateY + kGateH - 4.f;
    const float sx = pageCenter.x + (cx - kPageMidX) * scale;
    const float sy = pageCenter.y + (cy - kPageMidY) * scale;
    return {sx - w * 0.5f * scale, sy - h * 0.5f * scale, w * scale, h * scale};
}

nxui::Rect VitaLiveAreaCard::peelCornerRect() const {
    return {1188.f, kTopBarH, 92.f, 92.f};
}

VitaLiveAreaCard::Action VitaLiveAreaCard::hitTestTouch(float x, float y) {
    if (!isInteractive()) return Action::None;
    const nxui::Vec2 pc{kPageMidX, kPageMidY};

    if (peelCornerRect().contains(x, y)) return Action::Back;

    for (int i = 0; i < static_cast<int>(m_shortcuts.size()); ++i) {
        const nxui::Vec2 c = shortcutCenter(i, 1.f, pc);
        const float dx = x - c.x, dy = y - c.y;
        if (dx * dx + dy * dy <= 38.f * 38.f) {
            m_focusRow = 0;
            m_shortcutSel = i;
            return m_shortcuts[static_cast<std::size_t>(i)].action;
        }
    }
    if (primaryBtnRect(1.f, pc).contains(x, y)) {
        m_focusRow = 1;
        m_gateBtnSel = 0;
        return Action::Primary;
    }
    if (hasSecondaryAction() && secondaryBtnRect(1.f, pc).contains(x, y)) {
        m_focusRow = 1;
        m_gateBtnSel = 1;
        return Action::Secondary;
    }
    return Action::None;
}

// Pass 1: Emerging rectangular LiveArea sheet behind the 3D sphere, with dramatic physical
// top-right folded corner that progressively unfolds into the full LiveArea screen!
void VitaLiveAreaCard::drawLiveAreaSheet(nxui::Renderer& r,
                                         VitaArtCache& art,
                                         nxui::Font* titleFont,
                                         nxui::Font* subFont,
                                         nxui::Font* badgeFont,
                                         float nowSec) const {
    if (!m_open || !titleFont || !subFont || !badgeFont) return;

    const float t = std::clamp(m_anim, 0.f, 1.f);
    // Sheet begins emerging behind the flipping sphere at t=0.20, reaches full rectangle by t=0.68
    const float pageGrow = easeOutCubic(std::clamp((t - 0.20f) / 0.48f, 0.f, 1.f));
    if (pageGrow <= 0.004f) return;

    // Top-right corner starts dramatically folded over (330px), then unfolds cleanly between t=0.44..1.00!
    const float unfold = easeInOutCubic(std::clamp((t - 0.44f) / 0.56f, 0.f, 1.f));

    const float scale = 0.28f + 0.72f * pageGrow;
    const float sheetAlpha = std::clamp(pageGrow * 1.45f, 0.f, 1.f);

    // Sheet center smoothly glides from the selected bubble's position to full-screen center (640, 381)
    const nxui::Vec2 pc{
        m_originPos.x + (kPageMidX - m_originPos.x) * pageGrow,
        m_originPos.y + (kPageMidY - m_originPos.y) * pageGrow,
    };

    const float sheetW = 1280.f * scale;
    const float sheetH = kPageH * scale;
    const nxui::Rect sheetRect{pc.x - sheetW * 0.5f, pc.y - sheetH * 0.5f, sheetW, sheetH};
    const float cornerRad = (1.f - pageGrow) * 34.f;

    auto sx = [&](float lx) { return pc.x + (lx - kPageMidX) * scale; };
    auto sy = [&](float ly) { return pc.y + (ly - kPageMidY) * scale; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * scale, rc.height * scale};
    };

    nxui::Color accent{0.10f, 0.56f, 0.96f, 1.f};
    art.findAccentColor(m_game.id, accent);

    // Keep sheet strictly below the jet-black top status bar
    r.pushClipRect({0.f, kTopBarH, 1280.f, kPageH});

    // Soft floating elevation shadow behind the rectangular sheet while growing/shrinking
    if (pageGrow < 0.99f) {
        r.drawRoundedRect({sheetRect.x - 10.f, sheetRect.y + 12.f, sheetRect.width + 20.f, sheetRect.height + 16.f},
                          nxui::Color(0.0f, 0.02f, 0.06f, 0.50f * (1.f - pageGrow * 0.4f) * sheetAlpha),
                          cornerRad + 8.f);
    }

    // Clip all interior LiveArea content to the growing rectangular sheet
    r.pushClipRect(sheetRect);

    // 1. Rich per-app LiveArea wallpaper backdrop
    {
        const nxui::Color topBg(0.04f + accent.r * 0.28f,
                                0.08f + accent.g * 0.28f,
                                0.16f + accent.b * 0.34f, 0.97f * sheetAlpha);
        const nxui::Color midBg(0.07f + accent.r * 0.42f,
                                0.13f + accent.g * 0.42f,
                                0.24f + accent.b * 0.48f, 0.98f * sheetAlpha);
        const nxui::Color botBg(0.03f + accent.r * 0.18f,
                                0.06f + accent.g * 0.18f,
                                0.13f + accent.b * 0.24f, 0.98f * sheetAlpha);

        const float splitY = sy(390.f);
        r.drawGradientRect({sheetRect.x, sheetRect.y, sheetRect.width, std::max(1.f, splitY - sheetRect.y)},
                           topBg, midBg);
        r.drawGradientRect({sheetRect.x, splitY - 1.f, sheetRect.width, std::max(1.f, sheetRect.bottom() - splitY + 2.f)},
                           midBg, botBg);

        // Soft glowing LiveArea light bloom & diagonal glossy film sheen
        const float sway = std::sin(nowSec * 0.55f) * 45.f * scale;
        r.drawCircle({sx(640.f) + sway, sy(320.f)}, 380.f * scale, accent.withAlpha(0.16f * sheetAlpha), 40);
        r.drawCircle({sx(640.f) - sway * 0.6f, sy(360.f)}, 240.f * scale,
                     nxui::Color(0.85f, 0.95f, 1.f, 0.09f * sheetAlpha), 36);
        r.drawTriangle({sheetRect.x, sy(262.f)},
                       {sheetRect.right(), sy(102.f)},
                       {sheetRect.right(), sy(322.f)},
                       nxui::Color(1.f, 1.f, 1.f, 0.06f * sheetAlpha));
        r.drawTriangle({sheetRect.x, sy(262.f)},
                       {sheetRect.right(), sy(322.f)},
                       {sheetRect.x, sy(452.f)},
                       nxui::Color(1.f, 1.f, 1.f, 0.05f * sheetAlpha));
    }

    // Interior UI fades in gracefully once the sheet has opened past mid-expansion
    const float uiAlpha = sheetAlpha * smoothstep(0.28f, 0.82f, pageGrow);

    // 2. Top circular LiveArea shortcut bubbles
    if (uiAlpha > 0.01f) {
        for (int i = 0; i < static_cast<int>(m_shortcuts.size()); ++i) {
            const auto& sc = m_shortcuts[static_cast<std::size_t>(i)];
            const bool sel = (m_focusRow == 0 && m_shortcutSel == i);
            const nxui::Vec2 c = shortcutCenter(i, scale, pc);
            const float rad = (sel ? 31.f : 27.f) * scale;

            if (sel) {
                const float pulse = 0.80f + 0.20f * std::sin(nowSec * 4.5f);
                r.drawCircle(c, rad + 9.f * scale, nxui::Color(0.32f, 0.86f, 1.f, 0.30f * pulse * uiAlpha), 28);
                r.drawRoundedRectOutline({c.x - rad - 3.5f * scale, c.y - rad - 3.5f * scale,
                                          (rad + 3.5f * scale) * 2.f, (rad + 3.5f * scale) * 2.f},
                                         nxui::Color(0.76f, 0.96f, 1.f, 0.95f * uiAlpha), rad + 3.5f * scale, 2.4f);
            }
            r.drawCircle({c.x, c.y + 4.f * scale}, rad, nxui::Color(0.01f, 0.03f, 0.08f, 0.40f * uiAlpha), 24);
            r.drawCircle(c, rad, sc.tint.withAlpha((sel ? 0.98f : 0.84f) * uiAlpha), 28);
            if (const nxui::Texture* dome = art.glassDomeTexture()) {
                r.drawTexture(dome, {c.x - rad, c.y - rad, rad * 2.f, rad * 2.f},
                              nxui::Color(1.f, 1.f, 1.f, 0.92f * uiAlpha));
            }

            const float gSc = (sel ? 0.92f : 0.84f) * scale;
            const nxui::Vec2 gsz = titleFont->measure(sc.glyph);
            r.drawText(sc.glyph, {c.x - gsz.x * gSc * 0.5f, c.y - gsz.y * gSc * 0.5f},
                       titleFont, nxui::Color(1.f, 1.f, 1.f, uiAlpha), gSc);

            const float lSc = 0.72f * scale;
            const nxui::Vec2 lsz = subFont->measure(sc.label);
            r.drawText(sc.label, {c.x - lsz.x * lSc * 0.5f + 1.f, c.y + rad + 6.f * scale},
                       subFont, nxui::Color(0.01f, 0.03f, 0.08f, 0.75f * uiAlpha), lSc);
            r.drawText(sc.label, {c.x - lsz.x * lSc * 0.5f, c.y + rad + 5.f * scale},
                       subFont, nxui::Color(1.f, 1.f, 1.f, (sel ? 1.f : 0.85f) * uiAlpha), lSc);
        }

        // 3. Central LiveArea "Gate" Hero Frame
        {
            const nxui::Rect gate = sRect({kGateX, kGateY, kGateW, kGateH});
            r.drawRoundedRect({gate.x - 6.f * scale, gate.y + 8.f * scale, gate.width + 12.f * scale, gate.height + 10.f * scale},
                              nxui::Color(0.01f, 0.03f, 0.08f, 0.52f * uiAlpha), 30.f * scale);
            r.drawRoundedRect(gate, nxui::Color(0.04f + accent.r * 0.14f,
                                                0.08f + accent.g * 0.15f,
                                                0.16f + accent.b * 0.20f, 0.90f * uiAlpha), 26.f * scale);

            r.pushClipRect(gate);
            r.drawGradientRect({gate.x, gate.y, gate.width, 130.f * scale},
                               nxui::Color(1.f, 1.f, 1.f, 0.14f * uiAlpha),
                               nxui::Color(1.f, 1.f, 1.f, 0.0f));
            r.drawCircle({gate.x + 150.f * scale, gate.y + 135.f * scale}, 175.f * scale,
                         accent.withAlpha(0.24f * uiAlpha), 36);
            r.popClipRect();

            r.drawRoundedRectOutline(gate, nxui::Color(0.80f, 0.94f, 1.f, 0.62f * uiAlpha), 26.f * scale, 2.0f);

            const float bubR = 92.f * scale;
            const float bubCx = gate.x + 144.f * scale;
            const float bubCy = gate.y + 136.f * scale;
            if (const nxui::Texture* sh = art.softShadowTexture()) {
                const float sr = bubR * 1.24f;
                r.drawTexture(sh, {bubCx - sr, bubCy + 14.f * scale - sr * 0.85f, sr * 2.f, sr * 1.7f},
                              nxui::Color(1.f, 1.f, 1.f, 0.72f * uiAlpha));
            }
            const nxui::Rect bubRect{bubCx - bubR, bubCy - bubR, bubR * 2.f, bubR * 2.f};
            float texFade = 0.f;
            if (const nxui::Texture* icon = art.find(m_game.id, nowSec, texFade)) {
                r.drawTextureRounded(icon, bubRect, bubR, nxui::Color(1.f, 1.f, 1.f, texFade * uiAlpha));
            } else {
                r.drawCircle({bubCx, bubCy}, bubR, accent.withAlpha(0.80f * uiAlpha), 44);
            }
            if (const nxui::Texture* dome = art.glassDomeTexture()) {
                r.drawTexture(dome, bubRect, nxui::Color(1.f, 1.f, 1.f, 0.92f * uiAlpha));
            }

            const float infoX = gate.x + 268.f * scale;
            const float infoMaxW = (kGateW - 304.f) * scale;
            const float tSc = 1.06f * scale;
            const std::string titleStr = fitSingleLine(
                m_game.name.empty() ? "Aplicacion" : m_game.name, titleFont, tSc, infoMaxW);
            r.drawText(titleStr, {infoX + 1.5f, gate.y + 42.f * scale}, titleFont,
                       nxui::Color(0.01f, 0.03f, 0.08f, 0.78f * uiAlpha), tSc);
            r.drawText(titleStr, {infoX, gate.y + 40.f * scale}, titleFont,
                       nxui::Color(1.f, 1.f, 1.f, uiAlpha), tSc);

            std::string subtitle;
            if (m_game.isXci()) {
                subtitle = m_game.xciIsUsb ? "Cartucho Virtual XCI (USB)" : "Cartucho Virtual XCI (microSD)";
            } else if (!m_game.path.empty()) {
                subtitle = "Homebrew (.nro)  •  Modo Applet";
            } else {
                subtitle = m_game.author.empty() ? "Software de Nintendo Switch" : m_game.author;
            }
            r.drawText(fitSingleLine(subtitle, subFont, 0.88f * scale, infoMaxW), {infoX, gate.y + 88.f * scale},
                       subFont, nxui::Color(0.80f, 0.90f, 1.f, 0.92f * uiAlpha), 0.88f * scale);

            float pillX = infoX;
            const float pillY = gate.y + 128.f * scale;
            const float pillH = 28.f * scale;
            auto drawPill = [&](const std::string& label, const nxui::Color& bg, const nxui::Color& border) {
                const float sc = 0.74f * scale;
                const nxui::Vec2 sz = badgeFont->measure(label);
                const float pw = sz.x * sc + 20.f * scale;
                if (pillX + pw > gate.right() - 28.f * scale) return;
                const nxui::Rect pr{pillX, pillY, pw, pillH};
                r.drawRoundedRect(pr, bg.withAlpha(bg.a * uiAlpha), pillH * 0.5f);
                r.drawRoundedRectOutline(pr, border.withAlpha(border.a * uiAlpha), pillH * 0.5f, 1.2f);
                r.drawText(label, {pr.x + 10.f * scale, pr.y + (pillH - sz.y * sc) * 0.5f},
                           badgeFont, nxui::Color(1.f, 1.f, 1.f, uiAlpha), sc);
                pillX += pw + 8.f * scale;
            };

            const std::string ver = normalizeVer(m_game.version);
            if (!ver.empty()) drawPill(ver, {0.08f, 0.22f, 0.42f, 0.88f}, {0.55f, 0.84f, 1.f, 0.72f});
            if (m_game.xciHasAvailableUpdate && !m_game.xciLatestVersion.empty()) {
                drawPill("Update " + m_game.xciLatestVersion,
                         {0.62f, 0.36f, 0.04f, 0.92f}, {1.f, 0.78f, 0.30f, 0.92f});
            }
            if (m_game.xciHasDlc) drawPill("DLC", {0.30f, 0.16f, 0.58f, 0.90f}, {0.80f, 0.66f, 1.f, 0.85f});
            if (m_game.xciSizeBytes > 0) {
                drawPill(cards::XciManager::formatBytes(m_game.xciSizeBytes),
                         {0.08f, 0.16f, 0.28f, 0.86f}, {0.54f, 0.72f, 0.90f, 0.60f});
            }
            if (m_isRunning) drawPill("EN EJECUCION", {0.06f, 0.54f, 0.34f, 0.95f}, {0.48f, 1.f, 0.76f, 0.94f});
            else if (m_isMounted) drawPill("MONTADO", {0.04f, 0.46f, 0.84f, 0.95f}, {0.56f, 0.92f, 1.f, 0.95f});

            std::string statusLine;
            if (m_isBusy) statusLine = m_busyLabel.empty() ? "Procesando..." : m_busyLabel;
            else if (m_isRunning) statusLine = "Software suspendido en segundo plano. Pulsa Iniciar para volver.";
            else if (m_game.isXci() && !m_isMounted) statusLine = "Pulsa Montar XCI para insertar este cartucho virtual en la consola.";
            else statusLine = "Listo para iniciar en Nintendo Switch.";
            r.drawText(fitSingleLine(statusLine, subFont, 0.82f * scale, infoMaxW), {infoX, gate.y + 178.f * scale},
                       subFont, nxui::Color(0.88f, 0.95f, 1.f, 0.90f * uiAlpha), 0.82f * scale);

            if (m_isBusy) {
                const nxui::Rect bar{infoX, gate.y + 214.f * scale, std::min(360.f * scale, infoMaxW), 8.f * scale};
                r.drawRoundedRect(bar, nxui::Color(0.12f, 0.24f, 0.42f, 0.80f * uiAlpha), 4.f * scale);
                const float slide = std::fmod(nowSec * 1.4f, 1.f);
                const float segW = bar.width * 0.34f;
                const float segX = bar.x + (bar.width - segW) * (0.5f - 0.5f * std::cos(slide * 6.2831853f));
                r.drawRoundedRect({segX, bar.y, segW, bar.height},
                                  nxui::Color(0.42f, 0.90f, 1.f, 0.96f * uiAlpha), 4.f * scale);
            }
        }

        // 4. Overlapping glossy PlayStation Vita "Iniciar" button
        auto drawVitaGateButton = [&](const nxui::Rect& rect, const std::string& text,
                                      bool selected, bool isPrimary, bool isDanger) {
            const float rad = 18.f * scale;
            const float pulse = selected ? (0.82f + 0.18f * std::sin(nowSec * 4.6f)) : 0.f;

            r.drawRoundedRect({rect.x, rect.y + 6.f * scale, rect.width, rect.height},
                              nxui::Color(0.01f, 0.03f, 0.08f, 0.55f * uiAlpha), rad);
            if (selected) {
                r.drawRoundedRect({rect.x - 6.f * scale, rect.y - 6.f * scale,
                                   rect.width + 12.f * scale, rect.height + 12.f * scale},
                                  (isDanger ? nxui::Color(1.f, 0.38f, 0.42f, 0.34f * pulse * uiAlpha)
                                            : nxui::Color(0.32f, 0.88f, 1.f, 0.36f * pulse * uiAlpha)),
                                  rad + 6.f * scale);
            }

            nxui::Color topC, botC, rimC;
            if (isPrimary) {
                topC = selected ? nxui::Color(0.24f, 0.78f, 1.f, 0.98f * uiAlpha)
                                : nxui::Color(0.14f, 0.54f, 0.88f, 0.92f * uiAlpha);
                botC = selected ? nxui::Color(0.05f, 0.42f, 0.86f, 0.98f * uiAlpha)
                                : nxui::Color(0.04f, 0.28f, 0.62f, 0.92f * uiAlpha);
                rimC = selected ? nxui::Color(0.86f, 0.98f, 1.f, uiAlpha)
                                : nxui::Color(0.56f, 0.84f, 1.f, 0.68f * uiAlpha);
            } else {
                topC = isDanger
                    ? (selected ? nxui::Color(0.88f, 0.26f, 0.30f, 0.98f * uiAlpha) : nxui::Color(0.50f, 0.15f, 0.18f, 0.88f * uiAlpha))
                    : (selected ? nxui::Color(0.26f, 0.38f, 0.54f, 0.96f * uiAlpha) : nxui::Color(0.14f, 0.22f, 0.32f, 0.88f * uiAlpha));
                botC = isDanger
                    ? (selected ? nxui::Color(0.60f, 0.12f, 0.16f, 0.98f * uiAlpha) : nxui::Color(0.32f, 0.08f, 0.12f, 0.88f * uiAlpha))
                    : (selected ? nxui::Color(0.14f, 0.22f, 0.36f, 0.96f * uiAlpha) : nxui::Color(0.08f, 0.14f, 0.22f, 0.88f * uiAlpha));
                rimC = selected ? nxui::Color(1.f, 0.90f, 0.92f, uiAlpha)
                                : nxui::Color(0.68f, 0.78f, 0.90f, 0.58f * uiAlpha);
            }

            r.drawRoundedRect(rect, botC, rad);
            r.drawRoundedRect({rect.x + 5.f * scale, rect.y + 3.f * scale,
                               rect.width - 10.f * scale, rect.height * 0.48f},
                              topC, rad * 0.72f);
            r.drawRoundedRectOutline(rect, rimC, rad, selected ? 2.6f : 1.5f);

            const float bsc = 0.92f * scale;
            const nxui::Vec2 tsz = titleFont->measure(text);
            r.drawText(text, {rect.x + (rect.width - tsz.x * bsc) * 0.5f + 1.f,
                              rect.y + (rect.height - tsz.y * bsc) * 0.5f + 1.5f},
                       titleFont, nxui::Color(0.01f, 0.04f, 0.10f, 0.65f * uiAlpha), bsc);
            r.drawText(text, {rect.x + (rect.width - tsz.x * bsc) * 0.5f,
                              rect.y + (rect.height - tsz.y * bsc) * 0.5f},
                       titleFont, nxui::Color(1.f, 1.f, 1.f, uiAlpha), bsc);
        };

        std::string primaryLabel = "Iniciar";
        if (m_isBusy) primaryLabel = "Espera...";
        else if (m_isRunning) primaryLabel = "Reanudar";
        else if (m_game.isXci() && !m_isMounted) primaryLabel = "Montar XCI";

        drawVitaGateButton(primaryBtnRect(scale, pc), primaryLabel,
                           (m_focusRow == 1 && m_gateBtnSel == 0), true, false);
        if (hasSecondaryAction()) {
            drawVitaGateButton(secondaryBtnRect(scale, pc),
                               m_isRunning ? "Cerrar app" : "Desmontar",
                               (m_focusRow == 1 && m_gateBtnSel == 1), false, true);
        }

        // 5. Lower LiveArea info cards
        {
            const float cardH = 112.f;
            const float cardW = 446.f;
            auto drawInfoTile = [&](float lx, const std::string& heading,
                                    const std::string& line1, const std::string& line2) {
                const nxui::Rect tr = sRect({lx, 548.f, cardW, cardH});
                r.drawRoundedRect(tr, nxui::Color(0.03f, 0.08f, 0.18f, 0.72f * uiAlpha), 18.f * scale);
                r.drawRoundedRectOutline(tr, nxui::Color(0.72f, 0.90f, 1.f, 0.34f * uiAlpha), 18.f * scale, 1.2f);
                r.drawText(heading, {tr.x + 20.f * scale, tr.y + 14.f * scale}, badgeFont,
                           nxui::Color(0.58f, 0.88f, 1.f, 0.95f * uiAlpha), 0.82f * scale);
                r.drawText(fitSingleLine(line1, subFont, 0.82f * scale, tr.width - 40.f * scale),
                           {tr.x + 20.f * scale, tr.y + 44.f * scale},
                           subFont, nxui::Color(0.96f, 0.98f, 1.f, 0.95f * uiAlpha), 0.82f * scale);
                r.drawText(fitSingleLine(line2, subFont, 0.74f * scale, tr.width - 40.f * scale),
                           {tr.x + 20.f * scale, tr.y + 74.f * scale},
                           subFont, nxui::Color(0.74f, 0.84f, 0.95f, 0.88f * uiAlpha), 0.74f * scale);
            };

            std::string idLine;
            if (m_game.isXci()) {
                char buf[64]{};
                std::snprintf(buf, sizeof(buf), "Title ID: %016llX",
                              static_cast<unsigned long long>(m_game.xciTitleId));
                idLine = buf;
            } else if (!m_game.path.empty()) {
                idLine = m_game.path;
            } else {
                char buf[64]{};
                std::snprintf(buf, sizeof(buf), "Title ID: %016llX",
                              static_cast<unsigned long long>(m_game.id));
                idLine = buf;
            }
            std::string extraLine = m_game.xciHasAvailableUpdate
                ? ("Actualizacion disponible: " + m_game.xciLatestVersion)
                : (m_game.isXci() ? (m_isMounted ? "Estado: Cartucho montado y listo" : "Estado: Cartucho virtual disponible")
                                  : "Integracion nativa con HomeNX / Atmosphere");
            drawInfoTile(kGateX, "INFORMACION LIVEAREA", idLine, extraLine);

            const std::string profLine = "Perfil activo: " + (m_userName.empty() ? "Predeterminado" : m_userName);
            drawInfoTile(kGateX + kGateW - cardW, "PERFIL Y CONTROLES", profLine,
                         "[A] Confirmar   •   [Arriba] Accesos   •   [B] Cerrar pagina");
        }
    }

    // 6. PHYSICAL TOP-RIGHT FOLDED PAGE CORNER (unfolds smoothly from 340px -> 54px on A, folds back on B!)
    {
        const float breath = (unfold > 0.98f) ? (3.5f * std::sin(nowSec * 2.2f)) : 0.f;
        const float foldSz = (54.f + (1.f - unfold) * 295.f + breath) * scale;
        const nxui::Vec2 tr{sheetRect.right(), sheetRect.y};
        const nxui::Vec2 left{sheetRect.right() - foldSz, sheetRect.y};
        const nxui::Vec2 bot{sheetRect.right(), sheetRect.y + foldSz};
        // Slight inward curve on the folded flap tip as it bends over the LiveArea page
        const float bend = 0.85f + 0.09f * (1.f - unfold);
        const nxui::Vec2 tip{sheetRect.right() - foldSz * bend, sheetRect.y + foldSz * bend};

        // Cutaway pocket behind the folded corner (shows dark/deep background behind the physical sheet)
        r.drawTriangle(left, tr, bot, nxui::Color(0.01f, 0.04f, 0.14f, 0.86f * sheetAlpha));
        // Soft realistic diagonal cast shadow thrown by the folded corner onto the LiveArea sheet
        const float shOff = 14.f * scale + 18.f * (1.f - unfold) * scale;
        r.drawTriangle({left.x - shOff * 0.45f, left.y},
                       {tip.x - shOff, tip.y + shOff},
                       {bot.x, bot.y + shOff * 0.45f},
                       nxui::Color(0.0f, 0.02f, 0.06f, (0.42f + 0.24f * (1.f - unfold)) * sheetAlpha));
        // Glossy silver-white underside of the folded page flap (2-tone shaded crease)
        const nxui::Vec2 midCrease{(left.x + bot.x) * 0.5f, (left.y + bot.y) * 0.5f};
        r.drawTriangle(left, tip, midCrease, nxui::Color(0.92f, 0.97f, 1.f, 0.94f * sheetAlpha));
        r.drawTriangle(midCrease, tip, bot,  nxui::Color(0.76f, 0.87f, 0.98f, 0.90f * sheetAlpha));
        // Crisp crease edge specular highlight
        r.drawLine(left, bot, nxui::Color(1.f, 1.f, 1.f, 0.88f * sheetAlpha), 1.8f);
    }

    r.popClipRect(); // sheetRect

    // Crisp outer glass edge frame while the rectangular LiveArea sheet is expanding/shrinking
    if (pageGrow < 0.99f) {
        r.drawRoundedRectOutline(sheetRect,
                                 nxui::Color(0.84f, 0.95f, 1.f, 0.72f * (1.f - pageGrow * 0.5f) * sheetAlpha),
                                 cornerRad, 2.0f);
    }

    r.popClipRect(); // viewport below status bar
}

// Pass 2: True 3D perspective sphere transformation (sinks on press -> rotates backward & upward
// while enlarging with dynamic specular glint -> dissolves smoothly into transparency; exact reverse on B!)
void VitaLiveAreaCard::drawTransitionSphere3D(nxui::Renderer& r,
                                              VitaArtCache& art,
                                              float nowSec) const {
    if (!m_open) return;
    const float t = std::clamp(m_anim, 0.f, 1.f);
    if (t <= 0.001f || t >= 0.62f) return;

    float texFade = 0.f;
    const nxui::Texture* iconTex = art.find(m_game.id, nowSec, texFade);
    const nxui::Texture* domeTex = art.glassDomeTexture();
    const nxui::Texture* shadowTex = art.softShadowTexture();
    if (!iconTex) return;

    float posX = m_originPos.x;
    float posY = m_originPos.y;
    float posZ = 0.f;
    float rotXDeg = 0.f;
    float rotYDeg = 0.f;
    float scale = 1.f;
    float alpha = 1.f;
    float glint = 0.f;

    if (t <= 0.14f) {
        // Phase 1: Physical 3D sphere press / sink inward
        const float p = easeInOutCubic(t / 0.14f);
        scale = 1.f - 0.11f * p;
        posZ  = -58.f * p;
        rotXDeg = -6.f * p; // slight physical push-in tilt
        glint = 0.16f * p;
    } else {
        // Phase 2: Backward & upward 3D rotation + progressive zoom + dynamic glossy sheen + fade out
        const float u = easeInOutCubic(std::clamp((t - 0.14f) / 0.44f, 0.f, 1.f));
        posX = m_originPos.x + (640.f - m_originPos.x) * u;
        posY = m_originPos.y + (318.f - m_originPos.y) * u;
        posZ = -58.f + 220.f * u;
        rotXDeg = -6.f + 72.f * u;                // pitches smoothly BACKWARD & UPWARD!
        rotYDeg = -18.f * std::sin(u * kPi);      // graceful sculptural 3D roll
        scale = 0.89f + 2.05f * u;                // expands dramatically as it flips
        alpha = 1.f - smoothstep(0.28f, 0.96f, u); // becomes progressively transparent
        glint = std::sin(u * kPi) * 0.95f * alpha;
    }

    if (alpha <= 0.008f) return;

    r.pushClipRect({0.f, kTopBarH, 1280.f, kPageH});

    // Soft grounded shadow fades cleanly as sphere lifts & rotates away
    if (shadowTex && t < 0.36f) {
        const float shA = (1.f - smoothstep(0.10f, 0.34f, t)) * 0.72f;
        const float shR = m_originRadius * scale * 1.24f;
        r.drawTexture(shadowTex,
                      {posX + 5.f - shR, posY + 13.f - shR * 0.84f, shR * 2.f, shR * 1.68f},
                      nxui::Color(1.f, 1.f, 1.f, shA));
    }

    // Build exact 1:1 perspective MVP (world origin = screen center (640, 360), +Y up)
    const Mat4 proj = Mat4::perspective(kFovYDeg, 1280.f / 720.f, 40.f, 4000.f);
    const Mat4 view = Mat4::translate(0.f, 0.f, -kCamZ);
    const float wx = posX - 640.f;
    const float wy = 360.f - posY;

    const Mat4 model = Mat4::multiply(
        Mat4::translate(wx, wy, posZ),
        Mat4::multiply(
            Mat4::rotateX(rotXDeg),
            Mat4::multiply(Mat4::rotateY(rotYDeg), Mat4::scale(scale, scale, 1.f))));
    const Mat4 mvp = Mat4::multiply(proj, Mat4::multiply(view, model));

    // Hardware perspective-correct 3D sphere quad with SDF circular mask!
    const float R = m_originRadius;
    r.drawQuad3D(iconTex, mvp.m, R, R, R, nxui::Color(1.f, 1.f, 1.f, alpha));

    // Dynamic glossy sphere specular reflection sweeping across the spinning surface!
    if (glint > 0.01f) {
        if (domeTex) {
            r.drawQuad3D(domeTex, mvp.m, R, R, R, nxui::Color(0.92f, 0.98f, 1.f, std::min(1.f, glint * 1.15f)));
        }
        // Moving luminous sheen spot gliding upward across the curved glass surface during spin
        const float sweepY = (t - 0.14f) / 0.44f;
        const float glareX = posX - R * scale * 0.18f;
        const float glareY = posY + R * scale * (0.28f - 0.72f * std::clamp(sweepY, 0.f, 1.f));
        const float glareR = R * scale * 0.56f;
        r.drawCircle({glareX, glareY}, glareR,
                     nxui::Color(0.82f, 0.96f, 1.f, 0.34f * glint), 32);
        r.drawCircle({glareX, glareY}, glareR * 0.52f,
                     nxui::Color(1.f, 1.f, 1.f, 0.44f * glint), 24);
    }

    r.popClipRect();
}

} // namespace psvita
