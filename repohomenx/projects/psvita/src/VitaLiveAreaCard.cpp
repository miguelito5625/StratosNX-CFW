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

// Exact HTML timing constants (seconds)
constexpr float kOpenFlightDur    = 0.56f; // 560ms 2-spin 3D flight to center
constexpr float kOpenRippleDur    = 0.42f; // 420ms tap-ripple
constexpr float kOpenSheetDelay   = 0.42f; // 420ms LiveArea sheet fade-in start
constexpr float kOpenSheetDur     = 0.34f; // 340ms LiveArea sheet scale 0.86 -> 1.0
constexpr float kOpenTotalDur     = kOpenSheetDelay + kOpenSheetDur; // 0.76s

constexpr float kCloseFoldDur     = 0.22f; // 220ms folding-back on B
constexpr float kClosePeelDur     = 0.36f; // 360ms peeling-close on corner tap
constexpr float kCloseDelayFold   = 0.14f; // 140ms delay before reverse 3D flight on B
constexpr float kCloseDelayPeel   = 0.26f; // 260ms delay before reverse 3D flight on peel
constexpr float kCloseFlightDur   = 0.52f; // 520ms reverse 2-spin 3D flight back into grid
constexpr float kReturnScatterDur = 0.54f; // 540ms returning peripheral bubbles with bounce

// Camera Z chosen so at z=0 with fovY=40deg, 1 world unit == 1 exact logical pixel (1280x720)!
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

    static Mat4 rotateZ(float deg) {
        const float rad = deg * kPi / 180.f;
        const float c = std::cos(rad), s = std::sin(rad);
        Mat4 r = identity();
        r.m[0] =  c; r.m[4] = -s;
        r.m[1] =  s; r.m[5] =  c;
        return r;
    }

    static Mat4 scale(float sx, float sy, float sz = 1.f) {
        Mat4 r = identity();
        r.m[0] = sx; r.m[5] = sy; r.m[10] = sz;
        return r;
    }
};

// Exact CSS cubic-bezier(x1, y1, x2, y2) evaluator (Newton-Raphson)
float evalCubicBezier(float x, float x1, float y1, float x2, float y2) {
    if (x <= 0.f) return 0.f;
    if (x >= 1.f) return 1.f;
    const float cx = 3.f * x1;
    const float bx = 3.f * (x2 - x1) - cx;
    const float ax = 1.f - cx - bx;
    const float cy = 3.f * y1;
    const float by = 3.f * (y2 - y1) - cy;
    const float ay = 1.f - cy - by;

    float t = x;
    for (int i = 0; i < 6; ++i) {
        const float sx = ((ax * t + bx) * t + cx) * t - x;
        const float dx = (3.f * ax * t + 2.f * bx) * t + cx;
        if (std::abs(dx) < 1e-6f) break;
        t = std::clamp(t - sx / dx, 0.f, 1.f);
    }
    return ((ay * t + by) * t + cy) * t;
}

inline float easeVitaOut(float t) {
    // Matches HTML cubic-bezier(0.22, 1, 0.36, 1)
    return evalCubicBezier(std::clamp(t, 0.f, 1.f), 0.22f, 1.0f, 0.36f, 1.0f);
}

inline float easeVitaBounceReturn(float t) {
    // Matches HTML .returning cubic-bezier(0.22, 1.18, 0.36, 1)
    return evalCubicBezier(std::clamp(t, 0.f, 1.f), 0.22f, 1.18f, 0.36f, 1.0f);
}

inline float easeInQuad(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t;
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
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
    m_phase = Phase::Opening;
    m_phaseTime = 0.f;
    m_closeViaPeel = false;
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

void VitaLiveAreaCard::beginClose(bool viaPeel) {
    // Strictly avoid interrupting mid-open/mid-close (matching HTML isAnimating lock)
    if (m_phase != Phase::Open) return;
    m_phase = Phase::Closing;
    m_phaseTime = 0.f;
    m_closeViaPeel = viaPeel;
}

void VitaLiveAreaCard::closeImmediate() {
    m_phase = Phase::Closed;
    m_phaseTime = 0.f;
    m_closeViaPeel = false;
}

float VitaLiveAreaCard::transitionT() const {
    if (m_phase == Phase::Closed) return 0.f;
    if (m_phase == Phase::Open) return 1.f;
    if (m_phase == Phase::Opening) {
        return std::clamp(m_phaseTime / kOpenFlightDur, 0.f, 1.f);
    }
    const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
    if (m_phaseTime <= delay) return 1.f;
    return 1.f - std::clamp((m_phaseTime - delay) / kCloseFlightDur, 0.f, 1.f);
}

float VitaLiveAreaCard::bubbleScatterProgress() const {
    if (m_phase == Phase::Closed) return 0.f;
    if (m_phase == Phase::Open) return 1.f;
    if (m_phase == Phase::Opening) {
        // Matches HTML .bubble-item.dispersed (0.44s cubic-bezier(0.22, 1, 0.36, 1))
        return easeVitaOut(std::clamp(m_phaseTime / 0.44f, 0.f, 1.f));
    }
    // Closing: stays dispersed during sheet fold/peel delay, then returns with gentle elastic bounce!
    const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
    if (m_phaseTime <= delay) return 1.f;
    const float u = std::clamp((m_phaseTime - delay) / kReturnScatterDur, 0.f, 1.f);
    return 1.f - easeVitaBounceReturn(u);
}

float VitaLiveAreaCard::bubbleScatterAlpha() const {
    if (m_phase == Phase::Closed) return 1.f;
    if (m_phase == Phase::Open) return 0.f;
    if (m_phase == Phase::Opening) {
        // Matches HTML opacity 0.38s ease
        const float u = std::clamp(m_phaseTime / 0.38f, 0.f, 1.f);
        return 1.f - (u * u * (3.f - 2.f * u));
    }
    const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
    if (m_phaseTime <= delay) return 0.f;
    // Matches HTML returning opacity 0.42s ease
    const float u = std::clamp((m_phaseTime - delay) / 0.42f, 0.f, 1.f);
    return u * u * (3.f - 2.f * u);
}

bool VitaLiveAreaCard::waveZoomActive() const {
    if (m_phase == Phase::Opening || m_phase == Phase::Open) return true;
    if (m_phase == Phase::Closing) {
        const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
        return m_phaseTime < delay;
    }
    return false;
}

bool VitaLiveAreaCard::update(float dt) {
    if (m_phase == Phase::Closed) return false;
    if (m_phase == Phase::Opening) {
        m_phaseTime += dt;
        if (m_phaseTime >= kOpenTotalDur) {
            m_phase = Phase::Open;
            m_phaseTime = 0.f;
        }
        return true;
    }
    if (m_phase == Phase::Closing) {
        m_phaseTime += dt;
        const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
        const float total = delay + std::max(kCloseFlightDur, kReturnScatterDur);
        if (m_phaseTime >= total) {
            m_phase = Phase::Closed;
            m_phaseTime = 0.f;
            m_closeViaPeel = false;
        }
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

    if (peelCornerRect().contains(x, y)) return Action::BackPeel;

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

// Pass 1: LiveArea sheet matching HTML .livearea-sheet open/folding-back/peeling-close transitions
void VitaLiveAreaCard::drawLiveAreaSheet(nxui::Renderer& r,
                                         VitaArtCache& art,
                                         nxui::Font* titleFont,
                                         nxui::Font* subFont,
                                         nxui::Font* badgeFont,
                                         float nowSec) const {
    if (m_phase == Phase::Closed || !titleFont || !subFont || !badgeFont) return;

    float scale = 1.f;
    float sheetAlpha = 1.f;
    nxui::Vec2 pc{kPageMidX, kPageMidY};
    float peelProgress = 0.f;

    if (m_phase == Phase::Opening) {
        // Matches HTML: visible class added at 420ms -> scale 0.86 -> 1.0 (340ms), opacity 0 -> 1 (280ms)
        if (m_phaseTime <= kOpenSheetDelay) return;
        const float dt = m_phaseTime - kOpenSheetDelay;
        const float sEase = easeVitaOut(std::clamp(dt / kOpenSheetDur, 0.f, 1.f));
        const float aEase = std::clamp(dt / 0.28f, 0.f, 1.f);
        scale = 0.86f + 0.14f * sEase;
        sheetAlpha = aEase * aEase * (3.f - 2.f * aEase);
    } else if (m_phase == Phase::Closing) {
        if (m_closeViaPeel) {
            // Matches HTML .peeling-close: 360ms translate(-34%, +38%) scale(0.56) opacity 0
            if (m_phaseTime >= kClosePeelDur) return;
            const float p = easeVitaOut(std::clamp(m_phaseTime / kClosePeelDur, 0.f, 1.f));
            const float pa = std::clamp(m_phaseTime / 0.32f, 0.f, 1.f);
            scale = 1.f - 0.44f * p;
            pc.x -= 1280.f * 0.34f * p;
            pc.y += kPageH * 0.38f * p;
            sheetAlpha = 1.f - pa;
            peelProgress = p;
        } else {
            // Matches HTML .folding-back (button B): 220ms ease-in scale(0.84), opacity 200ms -> 0
            if (m_phaseTime >= kCloseFoldDur) return;
            const float p = easeInQuad(std::clamp(m_phaseTime / kCloseFoldDur, 0.f, 1.f));
            const float pa = easeInQuad(std::clamp(m_phaseTime / 0.20f, 0.f, 1.f));
            scale = 1.f - 0.16f * p;
            sheetAlpha = 1.f - pa;
        }
    }

    if (sheetAlpha <= 0.008f) return;

    const float sheetW = 1280.f * scale;
    const float sheetH = kPageH * scale;
    const nxui::Rect sheetRect{pc.x - sheetW * 0.5f, pc.y - sheetH * 0.5f, sheetW, sheetH};
    const float cornerRad = (scale < 0.995f) ? 22.f * scale : 0.f;

    auto sx = [&](float lx) { return pc.x + (lx - kPageMidX) * scale; };
    auto sy = [&](float ly) { return pc.y + (ly - kPageMidY) * scale; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * scale, rc.height * scale};
    };

    nxui::Color accent{0.10f, 0.56f, 0.96f, 1.f};
    art.findAccentColor(m_game.id, accent);

    r.pushClipRect({0.f, kTopBarH, 1280.f, kPageH});

    if (scale < 0.995f) {
        r.drawRoundedRect({sheetRect.x - 10.f, sheetRect.y + 12.f, sheetRect.width + 20.f, sheetRect.height + 16.f},
                          nxui::Color(0.0f, 0.02f, 0.06f, 0.52f * sheetAlpha), cornerRad + 8.f);
    }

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

    const float uiAlpha = sheetAlpha;

    // 2. Top circular LiveArea shortcut bubbles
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
        } else if (m_nextendo.enabled && cards::nextendoTitleId(m_game) != 0) {
            const float nxH = 28.f * scale;
            const float nxY = gate.y + 210.f * scale;
            std::string mainTxt;
            std::string metaTxt;
            nxui::Color pillBg(0.05f, 0.12f, 0.22f, 0.78f);
            nxui::Color pillRim(0.48f, 0.72f, 0.90f, 0.46f);
            nxui::Color dotCol(0.56f, 0.70f, 0.84f, 1.f);
            bool pulseDot = false;

            if (m_nextendo.supported && m_nextendo.players >= 0) {
                mainTxt = m_nextendo.counts.supported()
                    ? cards::formatOnlinePlayersLabel(m_nextendo.counts)
                    : ((m_nextendo.players == 1)
                        ? std::string("1 jugador activo online")
                        : (std::to_string(m_nextendo.players) + " jugadores activos online"));
                if (m_nextendo.players > 0) {
                    pillBg  = {0.03f, 0.19f, 0.16f, 0.88f};
                    pillRim = {0.34f, 0.96f, 0.66f, 0.86f};
                    dotCol  = {0.22f, 0.98f, 0.58f, 1.f};
                    pulseDot = true;
                } else {
                    pillBg  = {0.05f, 0.14f, 0.22f, 0.82f};
                    pillRim = {0.44f, 0.76f, 0.92f, 0.58f};
                    dotCol  = {0.42f, 0.78f, 0.94f, 1.f};
                }
                if (m_nextendo.fetching) {
                    metaTxt = "Actualizando...";
                } else if (m_nextendo.updatedAgoSec >= 0.f) {
                    const int sec = static_cast<int>(m_nextendo.updatedAgoSec);
                    if (sec < 5) metaTxt = "En vivo";
                    else if (sec < 60) metaTxt = "Hace " + std::to_string(sec) + " s";
                    else metaTxt = "Hace " + std::to_string(sec / 60) + " min";
                }
            } else if (m_nextendo.fetching) {
                mainTxt = "Consultando OpenPak y Pando...";
                pillBg  = {0.05f, 0.15f, 0.26f, 0.80f};
                pillRim = {0.42f, 0.82f, 1.f, 0.62f};
                dotCol  = {0.38f, 0.86f, 1.f, 1.f};
                pulseDot = true;
            } else if (!m_nextendo.wifiConnected) {
                mainTxt = "OpenPak / Pando: sin conexion a Internet";
            } else if (m_nextendo.hasData) {
                mainTxt = "OpenPak / Pando: sin jugadores ni soporte";
            } else {
                mainTxt = "OpenPak / Pando: esperando sincronizacion...";
            }

            const float sc = 0.74f * scale;
            const std::string fitMain = fitSingleLine(mainTxt, badgeFont, sc, infoMaxW - 140.f * scale);
            const nxui::Vec2 msz = badgeFont->measure(fitMain);
            const float pw = std::min(infoMaxW, 28.f * scale + msz.x * sc + 14.f * scale);
            const nxui::Rect nxPill{infoX, nxY, pw, nxH};
            r.drawRoundedRect(nxPill, pillBg.withAlpha(pillBg.a * uiAlpha), nxH * 0.5f);
            r.drawRoundedRectOutline(nxPill, pillRim.withAlpha(pillRim.a * uiAlpha), nxH * 0.5f, 1.25f);

            const nxui::Vec2 dc{nxPill.x + 14.f * scale, nxPill.y + nxH * 0.5f};
            if (pulseDot) {
                const float breathe = 0.5f + 0.5f * std::sin(nowSec * 3.2f);
                r.drawCircle(dc, (4.4f + 3.2f * breathe) * scale,
                             dotCol.withAlpha(0.32f * (1.f - breathe) * uiAlpha), 18);
            }
            r.drawCircle(dc, 4.3f * scale, dotCol.withAlpha(uiAlpha), 18);
            r.drawText(fitMain, {nxPill.x + 25.f * scale, nxPill.y + (nxH - msz.y * sc) * 0.5f - 0.5f * scale},
                       badgeFont, nxui::Color(0.96f, 0.99f, 1.f, uiAlpha), sc);

            if (!metaTxt.empty()) {
                const float metaX = nxPill.right() + 12.f * scale;
                const float avail = gate.right() - 26.f * scale - metaX;
                if (avail > 54.f * scale) {
                    const float msc = 0.72f * scale;
                    const std::string fitMeta = fitSingleLine(metaTxt, subFont, msc, avail);
                    const nxui::Vec2 tsz = subFont->measure(fitMeta);
                    r.drawText(fitMeta, {metaX, nxPill.y + (nxH - tsz.y * msc) * 0.5f},
                               subFont, nxui::Color(0.76f, 0.88f, 0.98f, 0.85f * uiAlpha), msc);
                }
            }
        }
    }

    // 4. Glossy PlayStation Vita "Iniciar" button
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
                     "[A] Confirmar   •   [Arriba] Accesos   •   [B] Volver");
    }

    // 6. Signature PS Vita top-right Peel-to-Close folded corner (matching HTML .peel-flap / .peel-underlay)
    {
        const float breath = 3.2f * std::sin(nowSec * 2.2f);
        const float foldSz = (58.f + peelProgress * 150.f + breath) * scale;
        const nxui::Vec2 tr{sheetRect.right(), sheetRect.y};
        const nxui::Vec2 left{sheetRect.right() - foldSz, sheetRect.y};
        const nxui::Vec2 bot{sheetRect.right(), sheetRect.y + foldSz};
        const nxui::Vec2 tip{sheetRect.right() - foldSz * 0.86f, sheetRect.y + foldSz * 0.86f};

        r.drawTriangle(left, tr, bot, nxui::Color(0.01f, 0.04f, 0.14f, 0.84f * sheetAlpha));
        const float shOff = (14.f + 12.f * peelProgress) * scale;
        r.drawTriangle({left.x - shOff * 0.45f, left.y},
                       {tip.x - shOff, tip.y + shOff},
                       {bot.x, bot.y + shOff * 0.45f},
                       nxui::Color(0.0f, 0.02f, 0.06f, 0.44f * sheetAlpha));
        const nxui::Vec2 midCrease{(left.x + bot.x) * 0.5f, (left.y + bot.y) * 0.5f};
        r.drawTriangle(left, tip, midCrease, nxui::Color(0.92f, 0.97f, 1.f, 0.94f * sheetAlpha));
        r.drawTriangle(midCrease, tip, bot,  nxui::Color(0.76f, 0.87f, 0.98f, 0.90f * sheetAlpha));
        r.drawLine(left, bot, nxui::Color(1.f, 1.f, 1.f, 0.88f * sheetAlpha), 1.8f);
    }

    r.popClipRect(); // sheetRect

    if (scale < 0.995f) {
        r.drawRoundedRectOutline(sheetRect,
                                 nxui::Color(0.84f, 0.95f, 1.f, 0.65f * sheetAlpha),
                                 cornerRad, 1.8f);
    }

    r.popClipRect(); // viewport below status bar
}

// Pass 2: Exact HTML 3D flying sphere (2 full 360deg Y-spins = 720deg on A, exact reverse -720deg -> 0deg on B)
//         + cyan tap ripple on A + glowing back halo + PS Vita blue back face + sweeping specular glint!
void VitaLiveAreaCard::drawTransitionSphere3D(nxui::Renderer& r,
                                              VitaArtCache& art,
                                              float nowSec) const {
    if (m_phase != Phase::Opening && m_phase != Phase::Closing) return;

    r.pushClipRect({0.f, kTopBarH, 1280.f, kPageH});

    // 1. Cyan tap-ripple at origin bubble on Opening (0..420ms, scale 0.75 -> 2.25, opacity 0.95 -> 0)
    if (m_phase == Phase::Opening && m_phaseTime < kOpenRippleDur) {
        const float rp = easeVitaOut(std::clamp(m_phaseTime / kOpenRippleDur, 0.f, 1.f));
        const float ripScale = lerpf(0.75f, 2.25f, rp);
        const float ripAlpha = (1.f - rp) * 0.95f;
        const float ripR = m_originRadius * ripScale;
        if (ripAlpha > 0.01f) {
            r.drawCircle(m_originPos, ripR, nxui::Color(0.0f, 0.76f, 1.f, 0.18f * ripAlpha), 40);
            r.drawCircle(m_originPos, ripR * 0.62f, nxui::Color(1.f, 1.f, 1.f, 0.34f * ripAlpha), 36);
            r.drawRoundedRectOutline(
                {m_originPos.x - ripR, m_originPos.y - ripR, ripR * 2.f, ripR * 2.f},
                nxui::Color(175.f / 255.f, 242.f / 255.f, 1.f, ripAlpha),
                ripR, 3.2f);
        }
    }

    // 2. Evaluate exact 4-keyframe 3D flight trajectory matching HTML launchBubble3D() & closeLiveArea()
    const float deltaX = 640.f - m_originPos.x;
    const float deltaY = 360.f - m_originPos.y;

    bool activeFlight = false;
    float posX = m_originPos.x;
    float posY = m_originPos.y;
    float posZ = 0.f;
    float scale = 1.f;
    float rotYDeg = 0.f;
    float rotXDeg = 0.f;
    float rotZDeg = 0.f;
    float alpha = 1.f;
    float flightClock = 0.f;

    if (m_phase == Phase::Opening && m_phaseTime <= kOpenFlightDur) {
        activeFlight = true;
        flightClock = m_phaseTime;
        const float u = easeVitaOut(std::clamp(m_phaseTime / kOpenFlightDur, 0.f, 1.f));

        // HTML launchBubble3D keyframes: 0.00 -> 0.28 -> 0.72 -> 1.00
        if (u <= 0.28f) {
            const float s = u / 0.28f;
            posX    = m_originPos.x + deltaX * lerpf(0.00f, 0.25f, s);
            posY    = m_originPos.y + deltaY * lerpf(0.00f, 0.25f, s);
            posZ    = lerpf(0.f,   90.f,  s);
            scale   = lerpf(1.00f, 1.38f, s);
            rotYDeg = lerpf(0.f,   220.f, s);
            rotXDeg = lerpf(0.f,   12.f,  s);
            rotZDeg = lerpf(0.f,   -8.f,  s);
            alpha   = 1.f;
        } else if (u <= 0.72f) {
            const float s = (u - 0.28f) / 0.44f;
            posX    = m_originPos.x + deltaX * lerpf(0.25f, 0.78f, s);
            posY    = m_originPos.y + deltaY * lerpf(0.25f, 0.78f, s);
            posZ    = lerpf(90.f,  240.f, s);
            scale   = lerpf(1.38f, 2.85f, s);
            rotYDeg = lerpf(220.f, 560.f, s);
            rotXDeg = lerpf(12.f,  -8.f,  s);
            rotZDeg = lerpf(-8.f,  6.f,   s);
            alpha   = 1.f;
        } else {
            const float s = (u - 0.72f) / 0.28f;
            posX    = m_originPos.x + deltaX * lerpf(0.78f, 1.00f, s);
            posY    = m_originPos.y + deltaY * lerpf(0.78f, 1.00f, s);
            posZ    = lerpf(240.f, 340.f, s);
            scale   = lerpf(2.85f, 3.95f, s);
            rotYDeg = lerpf(560.f, 720.f, s);
            rotXDeg = lerpf(-8.f,  0.f,   s);
            rotZDeg = lerpf(6.f,   0.f,   s);
            alpha   = lerpf(1.0f,  0.0f,  s);
        }
    } else if (m_phase == Phase::Closing) {
        const float delay = m_closeViaPeel ? kCloseDelayPeel : kCloseDelayFold;
        if (m_phaseTime >= delay && m_phaseTime <= delay + kCloseFlightDur) {
            activeFlight = true;
            flightClock = m_phaseTime - delay;
            const float u = easeVitaOut(std::clamp(flightClock / kCloseFlightDur, 0.f, 1.f));

            // HTML reverseFlight keyframes: 0.00 -> 0.25 -> 0.82 -> 1.00
            if (u <= 0.25f) {
                const float s = u / 0.25f;
                posX    = m_originPos.x + deltaX * lerpf(1.00f, 0.65f, s);
                posY    = m_originPos.y + deltaY * lerpf(1.00f, 0.65f, s);
                posZ    = lerpf(320.f,  190.f, s);
                scale   = lerpf(3.50f,  2.25f, s);
                rotYDeg = lerpf(-720.f, -460.f, s);
                rotXDeg = lerpf(0.f,    -10.f, s);
                rotZDeg = lerpf(0.f,    -6.f,  s);
                alpha   = lerpf(0.0f,   1.0f,  s);
            } else if (u <= 0.82f) {
                const float s = (u - 0.25f) / 0.57f;
                posX    = m_originPos.x + deltaX * lerpf(0.65f, 0.12f, s);
                posY    = m_originPos.y + deltaY * lerpf(0.65f, 0.12f, s);
                posZ    = lerpf(190.f,  40.f,  s);
                scale   = lerpf(2.25f,  1.08f, s);
                rotYDeg = lerpf(-460.f, -90.f, s);
                rotXDeg = lerpf(-10.f,  6.f,   s);
                rotZDeg = lerpf(-6.f,   3.f,   s);
                alpha   = 1.f;
            } else {
                const float s = (u - 0.82f) / 0.18f;
                posX    = m_originPos.x + deltaX * lerpf(0.12f, 0.00f, s);
                posY    = m_originPos.y + deltaY * lerpf(0.12f, 0.00f, s);
                posZ    = lerpf(40.f,   0.f,   s);
                scale   = lerpf(1.08f,  1.00f, s);
                rotYDeg = lerpf(-90.f,  0.f,   s);
                rotXDeg = lerpf(6.f,    0.f,   s);
                rotZDeg = lerpf(3.f,    0.f,   s);
                alpha   = 1.f;
            }
        }
    }

    if (!activeFlight || alpha <= 0.008f) {
        r.popClipRect();
        return;
    }

    float texFade = 0.f;
    const nxui::Texture* frontTex = art.find(m_game.id, nowSec, texFade);
    const nxui::Texture* backTex  = art.sphereBackTexture();
    const nxui::Texture* domeTex  = art.glassDomeTexture();
    if (!frontTex) {
        r.popClipRect();
        return;
    }

    // Perspective projection factor matching camera at kCamZ so the cyan halo behind the 3D sphere scales identically
    const float perspMul = kCamZ / std::max(120.f, kCamZ - posZ);
    const float screenR = m_originRadius * scale * perspMul;
    const float projX = 640.f + (posX - 640.f) * perspMul;
    const float projY = 360.f + (posY - 360.f) * perspMul;

    // 3. Glowing cyan halo behind the spinning 3D sphere (matching HTML .flying-halo)
    r.drawCircle({projX, projY}, screenR * 1.48f,
                 nxui::Color(0.0f, 150.f / 255.f, 1.f, 0.22f * alpha), 44);
    r.drawCircle({projX, projY}, screenR * 1.24f,
                 nxui::Color(130.f / 255.f, 235.f / 255.f, 1.f, 0.36f * alpha), 40);

    // 4. Determine visible face from rotY (front game artwork vs blue PS Vita back emblem)
    const float cosY = std::cos(rotYDeg * kPi / 180.f);
    const bool showingBack = (cosY < 0.f) && (backTex != nullptr);
    const nxui::Texture* activeTex = showingBack ? backTex : frontTex;
    // Flip Y by +180deg when showing the back face so the "PS" emblem reads forward cleanly (not mirrored!)
    const float renderRotY = showingBack ? (rotYDeg + 180.f) : rotYDeg;

    const Mat4 proj = Mat4::perspective(kFovYDeg, 1280.f / 720.f, 40.f, 4000.f);
    const Mat4 view = Mat4::translate(0.f, 0.f, -kCamZ);
    const float wx = posX - 640.f;
    const float wy = 360.f - posY;

    // CSS transform order: translate3d * scale * rotateY * rotateX * rotateZ
    const Mat4 rotMat = Mat4::multiply(
        Mat4::rotateY(renderRotY),
        Mat4::multiply(Mat4::rotateX(rotXDeg), Mat4::rotateZ(rotZDeg)));
    const Mat4 model = Mat4::multiply(
        Mat4::translate(wx, wy, posZ),
        Mat4::multiply(Mat4::scale(scale, scale, 1.f), rotMat));
    const Mat4 mvp = Mat4::multiply(proj, Mat4::multiply(view, model));

    const float R = m_originRadius;
    r.drawQuad3D(activeTex, mvp.m, R, R, R, nxui::Color(1.f, 1.f, 1.f, alpha));

    // Glossy glass dome + sweeping diagonal glint (matching HTML .sphere-glint 0.52s sweep)
    if (domeTex) {
        const float glintCycle = std::fmod(flightClock, 0.52f) / 0.52f;
        const float glintPulse = std::sin(glintCycle * kPi);
        r.drawQuad3D(domeTex, mvp.m, R, R, R,
                     nxui::Color(0.94f, 0.99f, 1.f, std::min(1.f, (0.55f + 0.45f * glintPulse) * alpha)));

        // Subtle sweeping white specular glare across the spinning sphere
        const float sweepX = projX + (glintCycle * 2.f - 1.f) * screenR * 0.72f * std::abs(cosY);
        const float sweepY = projY - screenR * 0.16f;
        r.drawCircle({sweepX, sweepY}, screenR * 0.38f,
                     nxui::Color(1.f, 1.f, 1.f, 0.24f * glintPulse * std::abs(cosY) * alpha), 24);
    }

    r.popClipRect();
}

} // namespace psvita
