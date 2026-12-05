#include "VitaLiveAreaCard.hpp"
#include "XciManager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace psvita {
namespace {

constexpr float kTopBarH = 42.f;
constexpr float kPageH   = 720.f - kTopBarH; // 678px full-screen LiveArea below status bar

// Central PlayStation Vita LiveArea Gate geometry
constexpr float kGateW   = 920.f;
constexpr float kGateH   = 302.f;
constexpr float kGateX   = (1280.f - kGateW) * 0.5f;
constexpr float kGateY   = 186.f;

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
                            const std::string& activeUserName) {
    m_open = true;
    m_closing = false;
    m_anim = 0.f;
    m_game = g;
    m_isMounted = isMounted;
    m_isRunning = isRunning;
    m_isBusy = false;
    m_busyLabel.clear();
    m_userName = activeUserName;
    m_focusRow = 1; // Focus starts directly on the iconic "Iniciar" button!
    m_gateBtnSel = 0;
    m_shortcutSel = 0;
    rebuildShortcuts();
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
    // 1. Contextual app shortcut bubble (like Vita's top LiveArea action icons)
    if (m_isRunning) {
        m_shortcuts.push_back({"Cerrar", "X", Action::Secondary, {0.86f, 0.22f, 0.28f, 1.f}});
    } else if (m_game.isXci() && m_isMounted) {
        m_shortcuts.push_back({"Desmontar", "E", Action::Secondary, {0.86f, 0.34f, 0.18f, 1.f}});
    } else if (!m_game.isXci() && m_game.path.empty()) {
        m_shortcuts.push_back({"HB (R+A)", "R", Action::TitleOverride, {0.48f, 0.28f, 0.90f, 1.f}});
    }

    // 2. User Profile selector bubble
    m_shortcuts.push_back({"Perfil", "U", Action::PickProfile, {0.14f, 0.62f, 0.94f, 1.f}});

    // 3. Rescan / Refresh LiveArea bubble (classic PS Vita refresh icon!)
    m_shortcuts.push_back({"Actualizar", "O", Action::Rescan, {0.10f, 0.72f, 0.56f, 1.f}});

    // 4. Console Settings bubble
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

float VitaLiveAreaCard::peelProgress() const {
    if (!m_open) return 0.f;
    return m_closing ? easeInOutCubic(m_anim) : easeOutCubic(m_anim);
}

bool VitaLiveAreaCard::update(float dt) {
    if (!m_open) return false;
    if (m_closing) {
        // Smooth reverse film peel-up (~0.30s)
        m_anim = std::max(0.f, m_anim - dt / 0.30f);
        if (m_anim <= 0.001f) {
            m_anim = 0.f;
            m_open = false;
            m_closing = false;
        }
        return true;
    }
    if (m_anim < 1.f) {
        // Silky top-down film unfold (~0.38s)
        m_anim = std::min(1.f, m_anim + dt / 0.38f);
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
    if (!m_open || m_closing || m_isBusy) return false;

    if (dy < 0 && m_focusRow == 1 && !m_shortcuts.empty()) {
        m_focusRow = 0;
        return true;
    }
    if (dy > 0 && m_focusRow == 0) {
        m_focusRow = 1;
        return true;
    }
    if (dx != 0) {
        if (m_focusRow == 0 && !m_shortcuts.empty()) {
            const int n = static_cast<int>(m_shortcuts.size());
            const int next = std::clamp(m_shortcutSel + dx, 0, n - 1);
            if (next != m_shortcutSel) {
                m_shortcutSel = next;
                return true;
            }
        } else if (m_focusRow == 1 && hasSecondaryAction()) {
            const int next = std::clamp(m_gateBtnSel + dx, 0, 1);
            if (next != m_gateBtnSel) {
                m_gateBtnSel = next;
                return true;
            }
        }
    }
    return false;
}

VitaLiveAreaCard::Action VitaLiveAreaCard::activateSelected() const {
    if (!m_open || m_closing || m_isBusy) return Action::None;
    if (m_focusRow == 0 && m_shortcutSel >= 0 && m_shortcutSel < static_cast<int>(m_shortcuts.size())) {
        return m_shortcuts[static_cast<std::size_t>(m_shortcutSel)].action;
    }
    if (m_gateBtnSel == 1 && hasSecondaryAction()) return Action::Secondary;
    return Action::Primary;
}

nxui::Vec2 VitaLiveAreaCard::shortcutCenter(int index, float contentOffsetY) const {
    const int n = static_cast<int>(m_shortcuts.size());
    constexpr float kStep = 114.f;
    const float startX = 640.f - (static_cast<float>(n - 1) * kStep) * 0.5f;
    return {startX + static_cast<float>(index) * kStep, 96.f + contentOffsetY};
}

nxui::Rect VitaLiveAreaCard::primaryBtnRect(float contentOffsetY) const {
    const float w = hasSecondaryAction() ? 276.f : 316.f;
    const float h = 62.f;
    const float cx = hasSecondaryAction() ? (640.f - 144.f) : 640.f;
    const float cy = kGateY + kGateH - 4.f + contentOffsetY; // overlaps lower frame edge like real Vita LiveArea!
    return {cx - w * 0.5f, cy - h * 0.5f, w, h};
}

nxui::Rect VitaLiveAreaCard::secondaryBtnRect(float contentOffsetY) const {
    const float w = 232.f;
    const float h = 62.f;
    const float cx = 640.f + 156.f;
    const float cy = kGateY + kGateH - 4.f + contentOffsetY;
    return {cx - w * 0.5f, cy - h * 0.5f, w, h};
}

nxui::Rect VitaLiveAreaCard::peelCornerRect() const {
    return {1188.f, kTopBarH, 92.f, 92.f};
}

VitaLiveAreaCard::Action VitaLiveAreaCard::hitTestTouch(float x, float y) {
    if (!m_open || m_closing || m_isBusy) return Action::None;
    const float e = peelProgress();
    const float contentOffY = -(1.f - e) * 60.f;

    if (peelCornerRect().contains(x, y)) return Action::Back;

    for (int i = 0; i < static_cast<int>(m_shortcuts.size()); ++i) {
        const nxui::Vec2 c = shortcutCenter(i, contentOffY);
        const float dx = x - c.x, dy = y - c.y;
        if (dx * dx + dy * dy <= 38.f * 38.f) {
            m_focusRow = 0;
            m_shortcutSel = i;
            return m_shortcuts[static_cast<std::size_t>(i)].action;
        }
    }
    if (primaryBtnRect(contentOffY).contains(x, y)) {
        m_focusRow = 1;
        m_gateBtnSel = 0;
        return Action::Primary;
    }
    if (hasSecondaryAction() && secondaryBtnRect(contentOffY).contains(x, y)) {
        m_focusRow = 1;
        m_gateBtnSel = 1;
        return Action::Secondary;
    }
    return Action::None;
}

void VitaLiveAreaCard::draw(nxui::Renderer& r,
                            VitaArtCache& art,
                            nxui::Font* titleFont,
                            nxui::Font* subFont,
                            nxui::Font* badgeFont,
                            float nowSec) const {
    if (!m_open || !titleFont || !subFont || !badgeFont) return;

    const float e = peelProgress();
    if (e <= 0.002f) return;

    // Top-down film reveal geometry: unrolls smoothly from y=42 down to y=720
    const float revealH = kPageH * e;
    const float revealY = kTopBarH + revealH;
    const float contentOffY = -(1.f - e) * 68.f; // subtle silk parallax slide while unfolding
    const float sheetAlpha = std::clamp(e * 2.2f, 0.f, 1.f);

    nxui::Color accent{0.10f, 0.56f, 0.96f, 1.f};
    art.findAccentColor(m_game.id, accent);

    // 1. Cast shadow projected ONTO the receding bubble screen just below the unfolding film edge!
    const float foldStrength = std::sin(std::clamp(e, 0.f, 1.f) * 3.14159265f);
    if (foldStrength > 0.01f && revealY < 720.f) {
        const float shH = 54.f * foldStrength;
        r.drawGradientRect({0.f, revealY - 2.f, 1280.f, shH},
                           nxui::Color(0.0f, 0.02f, 0.06f, 0.68f * foldStrength),
                           nxui::Color(0.0f, 0.02f, 0.06f, 0.0f));
    }

    // 2. Clip entire full-screen LiveArea page to the unfurled film region [y = 42 .. revealY]
    r.pushClipRect({0.f, kTopBarH, 1280.f, std::max(1.f, revealH)});

    // 2a. Rich per-app LiveArea wallpaper backdrop (gradient tinted by game's dominant cover color!)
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

        const float splitY = 390.f + contentOffY * 0.4f;
        r.drawGradientRect({0.f, kTopBarH, 1280.f, splitY - kTopBarH}, topBg, midBg);
        r.drawGradientRect({0.f, splitY - 1.f, 1280.f, 720.f - splitY + 2.f}, midBg, botBg);

        // Soft glowing LiveArea light beams & sweeping glass ribbon across backdrop
        const float sway = std::sin(nowSec * 0.55f) * 45.f;
        r.drawCircle({640.f + sway, 320.f + contentOffY}, 380.f, accent.withAlpha(0.16f * sheetAlpha), 40);
        r.drawCircle({640.f - sway * 0.6f, 360.f + contentOffY}, 240.f, nxui::Color(0.85f, 0.95f, 1.f, 0.09f * sheetAlpha), 36);

        // Diagonal glossy LiveArea film sheen band
        r.drawTriangle({0.f, kTopBarH + 220.f + contentOffY},
                       {1280.f, kTopBarH + 60.f + contentOffY},
                       {1280.f, kTopBarH + 280.f + contentOffY},
                       nxui::Color(1.f, 1.f, 1.f, 0.06f * sheetAlpha));
        r.drawTriangle({0.f, kTopBarH + 220.f + contentOffY},
                       {1280.f, kTopBarH + 280.f + contentOffY},
                       {0.f, kTopBarH + 410.f + contentOffY},
                       nxui::Color(1.f, 1.f, 1.f, 0.05f * sheetAlpha));
    }

    // 2b. Top circular LiveArea shortcut bubbles (authentic PS Vita top action row!)
    for (int i = 0; i < static_cast<int>(m_shortcuts.size()); ++i) {
        const auto& sc = m_shortcuts[static_cast<std::size_t>(i)];
        const bool sel = (m_focusRow == 0 && m_shortcutSel == i);
        const nxui::Vec2 c = shortcutCenter(i, contentOffY);
        const float rad = sel ? 31.f : 27.f;

        if (sel) {
            const float pulse = 0.80f + 0.20f * std::sin(nowSec * 4.5f);
            r.drawCircle(c, rad + 9.f, nxui::Color(0.32f, 0.86f, 1.f, 0.30f * pulse * sheetAlpha), 28);
            r.drawRoundedRectOutline({c.x - rad - 3.5f, c.y - rad - 3.5f, (rad + 3.5f) * 2.f, (rad + 3.5f) * 2.f},
                                     nxui::Color(0.76f, 0.96f, 1.f, 0.95f * sheetAlpha), rad + 3.5f, 2.5f);
        }
        // Glossy circular shortcut sphere
        r.drawCircle({c.x, c.y + 4.f}, rad, nxui::Color(0.01f, 0.03f, 0.08f, 0.40f * sheetAlpha), 26);
        r.drawCircle(c, rad, sc.tint.withAlpha((sel ? 0.98f : 0.84f) * sheetAlpha), 28);
        if (const nxui::Texture* dome = art.glassDomeTexture()) {
            r.drawTexture(dome, {c.x - rad, c.y - rad, rad * 2.f, rad * 2.f},
                          nxui::Color(1.f, 1.f, 1.f, 0.92f * sheetAlpha));
        }

        // Crisp icon glyph inside shortcut sphere
        const float gSc = sel ? 0.92f : 0.84f;
        const nxui::Vec2 gsz = titleFont->measure(sc.glyph);
        r.drawText(sc.glyph, {c.x - gsz.x * gSc * 0.5f, c.y - gsz.y * gSc * 0.5f},
                   titleFont, nxui::Color(1.f, 1.f, 1.f, sheetAlpha), gSc);

        // Short label beneath shortcut sphere
        const float lSc = 0.72f;
        const nxui::Vec2 lsz = subFont->measure(sc.label);
        r.drawText(sc.label, {c.x - lsz.x * lSc * 0.5f + 1.f, c.y + rad + 6.f},
                   subFont, nxui::Color(0.01f, 0.03f, 0.08f, 0.75f * sheetAlpha), lSc);
        r.drawText(sc.label, {c.x - lsz.x * lSc * 0.5f, c.y + rad + 5.f},
                   subFont, nxui::Color(1.f, 1.f, 1.f, (sel ? 1.f : 0.85f) * sheetAlpha), lSc);
    }

    // 2c. Iconic PlayStation Vita LiveArea Central "Gate" Hero Frame
    {
        const nxui::Rect gate{kGateX, kGateY + contentOffY, kGateW, kGateH};
        // Ambient shadow & luminous outer aura
        r.drawRoundedRect({gate.x - 6.f, gate.y + 8.f, gate.width + 12.f, gate.height + 10.f},
                          nxui::Color(0.01f, 0.03f, 0.08f, 0.52f * sheetAlpha), 30.f);
        r.drawRoundedRect(gate, nxui::Color(0.04f + accent.r * 0.14f,
                                            0.08f + accent.g * 0.15f,
                                            0.16f + accent.b * 0.20f, 0.90f * sheetAlpha), 26.f);

        // Inner glossy top sheen inside the Gate banner
        r.pushClipRect(gate);
        r.drawGradientRect({gate.x, gate.y, gate.width, 130.f},
                           nxui::Color(1.f, 1.f, 1.f, 0.14f * sheetAlpha),
                           nxui::Color(1.f, 1.f, 1.f, 0.0f));
        r.drawCircle({gate.x + 150.f, gate.y + 135.f}, 175.f, accent.withAlpha(0.24f * sheetAlpha), 36);
        r.popClipRect();

        r.drawRoundedRectOutline(gate, nxui::Color(0.80f, 0.94f, 1.f, 0.62f * sheetAlpha), 26.f, 2.2f);

        // Large 3D glossy circular app bubble on the left of the Gate
        const float bubR = 92.f;
        const float bubCx = gate.x + 144.f;
        const float bubCy = gate.y + 136.f;
        if (const nxui::Texture* sh = art.softShadowTexture()) {
            const float sr = bubR * 1.24f;
            r.drawTexture(sh, {bubCx - sr, bubCy + 14.f - sr * 0.85f, sr * 2.f, sr * 1.7f},
                          nxui::Color(1.f, 1.f, 1.f, 0.72f * sheetAlpha));
        }
        const nxui::Rect bubRect{bubCx - bubR, bubCy - bubR, bubR * 2.f, bubR * 2.f};
        float texFade = 0.f;
        if (const nxui::Texture* icon = art.find(m_game.id, nowSec, texFade)) {
            r.drawTextureRounded(icon, bubRect, bubR, nxui::Color(1.f, 1.f, 1.f, texFade * sheetAlpha));
        } else {
            r.drawCircle({bubCx, bubCy}, bubR, accent.withAlpha(0.80f * sheetAlpha), 48);
        }
        if (const nxui::Texture* dome = art.glassDomeTexture()) {
            r.drawTexture(dome, bubRect, nxui::Color(1.f, 1.f, 1.f, 0.96f * sheetAlpha));
        }

        // Right-side title, publisher/source, metadata pills, and live prompt inside Gate
        const float infoX = gate.x + 268.f;
        const float infoMaxW = gate.width - 304.f;
        const std::string titleStr = fitSingleLine(
            m_game.name.empty() ? "Aplicacion" : m_game.name, titleFont, 1.06f, infoMaxW);
        r.drawText(titleStr, {infoX + 1.5f, gate.y + 42.f}, titleFont,
                   nxui::Color(0.01f, 0.03f, 0.08f, 0.78f * sheetAlpha), 1.06f);
        r.drawText(titleStr, {infoX, gate.y + 40.f}, titleFont,
                   nxui::Color(1.f, 1.f, 1.f, sheetAlpha), 1.06f);

        std::string subtitle;
        if (m_game.isXci()) {
            subtitle = m_game.xciIsUsb ? "Cartucho Virtual XCI (USB)" : "Cartucho Virtual XCI (microSD)";
        } else if (!m_game.path.empty()) {
            subtitle = "Homebrew (.nro)  •  Modo Applet";
        } else {
            subtitle = m_game.author.empty() ? "Software de Nintendo Switch" : m_game.author;
        }
        r.drawText(fitSingleLine(subtitle, subFont, 0.88f, infoMaxW), {infoX, gate.y + 88.f},
                   subFont, nxui::Color(0.80f, 0.90f, 1.f, 0.92f * sheetAlpha), 0.88f);

        // Metadata badges row
        float pillX = infoX;
        const float pillY = gate.y + 128.f;
        const float pillH = 28.f;
        auto drawPill = [&](const std::string& label, const nxui::Color& bg, const nxui::Color& border) {
            const float sc = 0.74f;
            const nxui::Vec2 sz = badgeFont->measure(label);
            const float pw = sz.x * sc + 20.f;
            if (pillX + pw > gate.right() - 28.f) return;
            const nxui::Rect pr{pillX, pillY, pw, pillH};
            r.drawRoundedRect(pr, bg.withAlpha(bg.a * sheetAlpha), pillH * 0.5f);
            r.drawRoundedRectOutline(pr, border.withAlpha(border.a * sheetAlpha), pillH * 0.5f, 1.2f);
            r.drawText(label, {pr.x + 10.f, pr.y + (pillH - sz.y * sc) * 0.5f},
                       badgeFont, nxui::Color(1.f, 1.f, 1.f, sheetAlpha), sc);
            pillX += pw + 8.f;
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

        // Live state message inside Gate
        std::string statusLine;
        if (m_isBusy) statusLine = m_busyLabel.empty() ? "Procesando..." : m_busyLabel;
        else if (m_isRunning) statusLine = "Software suspendido en segundo plano. Pulsa Iniciar para volver.";
        else if (m_game.isXci() && !m_isMounted) statusLine = "Pulsa Montar XCI para insertar este cartucho virtual en la consola.";
        else statusLine = "Listo para iniciar en Nintendo Switch.";
        r.drawText(fitSingleLine(statusLine, subFont, 0.82f, infoMaxW), {infoX, gate.y + 178.f},
                   subFont, nxui::Color(0.88f, 0.95f, 1.f, 0.90f * sheetAlpha), 0.82f);

        // Animated progress sheen bar while mounting/ejecting
        if (m_isBusy) {
            const nxui::Rect bar{infoX, gate.y + 214.f, std::min(360.f, infoMaxW), 8.f};
            r.drawRoundedRect(bar, nxui::Color(0.12f, 0.24f, 0.42f, 0.80f * sheetAlpha), 4.f);
            const float slide = std::fmod(nowSec * 1.4f, 1.f);
            const float segW = bar.width * 0.34f;
            const float segX = bar.x + (bar.width - segW) * (0.5f - 0.5f * std::cos(slide * 6.2831853f));
            r.drawRoundedRect({segX, bar.y, segW, bar.height},
                              nxui::Color(0.42f, 0.90f, 1.f, 0.96f * sheetAlpha), 4.f);
        }
    }

    // 2d. Iconic Overlapping PlayStation Vita Glossy "Iniciar" (Start) Button!
    auto drawVitaGateButton = [&](const nxui::Rect& rect, const std::string& text,
                                  bool selected, bool isPrimary, bool isDanger) {
        const float rad = 18.f; // Authentic Vita Start button: bold rounded gel pill
        const float pulse = selected ? (0.82f + 0.18f * std::sin(nowSec * 4.6f)) : 0.f;

        // Drop shadow beneath overlapping button
        r.drawRoundedRect({rect.x, rect.y + 6.f, rect.width, rect.height},
                          nxui::Color(0.01f, 0.03f, 0.08f, 0.55f * sheetAlpha), rad);

        if (selected) {
            r.drawRoundedRect({rect.x - 6.f, rect.y - 6.f, rect.width + 12.f, rect.height + 12.f},
                              (isDanger ? nxui::Color(1.f, 0.38f, 0.42f, 0.34f * pulse * sheetAlpha)
                                        : nxui::Color(0.32f, 0.88f, 1.f, 0.36f * pulse * sheetAlpha)),
                              rad + 6.f);
        }

        nxui::Color topC, botC, rimC;
        if (isPrimary) {
            topC = selected ? nxui::Color(0.24f, 0.78f, 1.f, 0.98f * sheetAlpha)
                            : nxui::Color(0.14f, 0.54f, 0.88f, 0.92f * sheetAlpha);
            botC = selected ? nxui::Color(0.05f, 0.42f, 0.86f, 0.98f * sheetAlpha)
                            : nxui::Color(0.04f, 0.28f, 0.62f, 0.92f * sheetAlpha);
            rimC = selected ? nxui::Color(0.86f, 0.98f, 1.f, sheetAlpha)
                            : nxui::Color(0.56f, 0.84f, 1.f, 0.68f * sheetAlpha);
        } else {
            topC = isDanger
                ? (selected ? nxui::Color(0.88f, 0.26f, 0.30f, 0.98f * sheetAlpha) : nxui::Color(0.50f, 0.15f, 0.18f, 0.88f * sheetAlpha))
                : (selected ? nxui::Color(0.26f, 0.38f, 0.54f, 0.96f * sheetAlpha) : nxui::Color(0.14f, 0.22f, 0.32f, 0.88f * sheetAlpha));
            botC = isDanger
                ? (selected ? nxui::Color(0.60f, 0.12f, 0.16f, 0.98f * sheetAlpha) : nxui::Color(0.32f, 0.08f, 0.12f, 0.88f * sheetAlpha))
                : (selected ? nxui::Color(0.14f, 0.22f, 0.36f, 0.96f * sheetAlpha) : nxui::Color(0.08f, 0.14f, 0.22f, 0.88f * sheetAlpha));
            rimC = selected ? nxui::Color(1.f, 0.90f, 0.92f, sheetAlpha)
                            : nxui::Color(0.68f, 0.78f, 0.90f, 0.58f * sheetAlpha);
        }

        r.drawRoundedRect(rect, botC, rad);
        // Glossy gel top reflection
        r.drawRoundedRect({rect.x + 5.f, rect.y + 3.f, rect.width - 10.f, rect.height * 0.48f},
                          topC, rad * 0.72f);
        r.drawRoundedRectOutline(rect, rimC, rad, selected ? 2.8f : 1.6f);

        const float sc = 0.92f;
        const nxui::Vec2 tsz = titleFont->measure(text);
        r.drawText(text, {rect.x + (rect.width - tsz.x * sc) * 0.5f + 1.f,
                          rect.y + (rect.height - tsz.y * sc) * 0.5f + 1.5f},
                   titleFont, nxui::Color(0.01f, 0.04f, 0.10f, 0.65f * sheetAlpha), sc);
        r.drawText(text, {rect.x + (rect.width - tsz.x * sc) * 0.5f,
                          rect.y + (rect.height - tsz.y * sc) * 0.5f},
                   titleFont, nxui::Color(1.f, 1.f, 1.f, sheetAlpha), sc);
    };

    std::string primaryLabel = "Iniciar";
    if (m_isBusy) primaryLabel = "Espera...";
    else if (m_isRunning) primaryLabel = "Reanudar";
    else if (m_game.isXci() && !m_isMounted) primaryLabel = "Montar XCI";

    drawVitaGateButton(primaryBtnRect(contentOffY), primaryLabel,
                       (m_focusRow == 1 && m_gateBtnSel == 0), true, false);
    if (hasSecondaryAction()) {
        drawVitaGateButton(secondaryBtnRect(contentOffY),
                           m_isRunning ? "Cerrar app" : "Desmontar",
                           (m_focusRow == 1 && m_gateBtnSel == 1), false, true);
    }

    // 2e. Lower PlayStation Vita LiveArea Activity / Details Cards (authentic two-column LiveArea strip)
    {
        const float cardY = 548.f + contentOffY;
        const float cardH = 112.f;
        const float cardW = 446.f;
        const float leftX = kGateX;
        const float rightX = kGateX + kGateW - cardW;

        auto drawInfoTile = [&](float x, const std::string& heading,
                                const std::string& line1, const std::string& line2) {
            const nxui::Rect tr{x, cardY, cardW, cardH};
            r.drawRoundedRect(tr, nxui::Color(0.03f, 0.08f, 0.18f, 0.72f * sheetAlpha), 18.f);
            r.drawRoundedRectOutline(tr, nxui::Color(0.72f, 0.90f, 1.f, 0.34f * sheetAlpha), 18.f, 1.3f);
            r.drawText(heading, {x + 20.f, cardY + 14.f}, badgeFont,
                       nxui::Color(0.58f, 0.88f, 1.f, 0.95f * sheetAlpha), 0.82f);
            r.drawText(fitSingleLine(line1, subFont, 0.82f, cardW - 40.f), {x + 20.f, cardY + 44.f},
                       subFont, nxui::Color(0.96f, 0.98f, 1.f, 0.95f * sheetAlpha), 0.82f);
            r.drawText(fitSingleLine(line2, subFont, 0.74f, cardW - 40.f), {x + 20.f, cardY + 74.f},
                       subFont, nxui::Color(0.74f, 0.84f, 0.95f, 0.88f * sheetAlpha), 0.74f);
        };

        std::string idLine = "Origen: ";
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
        drawInfoTile(leftX, "INFORMACION LIVEAREA", idLine, extraLine);

        const std::string profLine = "Perfil activo: " + (m_userName.empty() ? "Predeterminado" : m_userName);
        drawInfoTile(rightX, "PERFIL Y CONTROLES", profLine,
                     "[A] Confirmar   •   [Arriba] Accesos   •   [B] Despegar y volver");
    }

    // 2f. Signature PlayStation Vita Top-Right Curled Peel-Back Corner Tab (tappable or [B])
    {
        const float peelPulse = 4.f * std::sin(nowSec * 2.2f);
        const float foldSz = 58.f + peelPulse;
        const nxui::Vec2 tr{1280.f, kTopBarH};
        const nxui::Vec2 left{1280.f - foldSz, kTopBarH};
        const nxui::Vec2 bot{1280.f, kTopBarH + foldSz};
        const nxui::Vec2 tip{1280.f - foldSz * 0.86f, kTopBarH + foldSz * 0.86f};

        // Dark pocket revealed behind curled corner (hints at the Home bubble screen behind!)
        r.drawTriangle(left, tr, bot, nxui::Color(0.01f, 0.04f, 0.12f, 0.72f * sheetAlpha));
        // Soft shadow cast by the curled corner flap
        r.drawTriangle(left, {tip.x - 7.f, tip.y + 8.f}, bot, nxui::Color(0.0f, 0.02f, 0.06f, 0.40f * sheetAlpha));
        // Glossy metallic silver-white curled corner underside
        r.drawTriangle(left, tip, bot, nxui::Color(0.84f, 0.93f, 1.f, 0.86f * sheetAlpha));
        r.drawLine(left, bot, nxui::Color(1.f, 1.f, 1.f, 0.80f * sheetAlpha), 1.6f);
    }

    // 2g. Gleaming translucent curled film bottom edge while unfolding / peeling back!
    if (foldStrength > 0.01f) {
        const float curlH = 26.f * foldStrength;
        r.drawGradientRect({0.f, revealY - curlH, 1280.f, curlH},
                           nxui::Color(0.75f, 0.94f, 1.f, 0.0f),
                           nxui::Color(0.92f, 0.98f, 1.f, 0.62f * foldStrength));
        r.drawRect({0.f, revealY - 2.5f, 1280.f, 2.5f},
                   nxui::Color(1.f, 1.f, 1.f, 0.88f * foldStrength));
    }

    r.popClipRect();
}

} // namespace psvita
