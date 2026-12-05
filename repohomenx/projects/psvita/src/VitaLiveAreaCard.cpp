#include "VitaLiveAreaCard.hpp"
#include "XciManager.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace psvita {
namespace {

constexpr float kCardW = 820.f;
constexpr float kCardH = 472.f;
constexpr float kCardX = (1280.f - kCardW) * 0.5f;
constexpr float kCardY = (720.f - kCardH) * 0.5f + 12.f;

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

std::string normalizeVer(const std::string& raw) {
    if (raw.empty()) return {};
    if (raw[0] == 'v' || raw[0] == 'V') return "v" + raw.substr(1);
    return "v" + raw;
}

} // namespace

void VitaLiveAreaCard::open(const cards::Game& g, bool isMounted, bool isRunning) {
    m_state = {};
    m_state.open = true;
    m_state.closing = false;
    m_state.anim = 0.f;
    m_state.game = g;
    m_state.isMounted = isMounted;
    m_state.isRunning = isRunning;
    m_state.selectedButton = 0;
}

void VitaLiveAreaCard::syncFlags(bool isMounted, bool isRunning, bool isBusy, const std::string& busyLabel) {
    m_state.isMounted = isMounted;
    m_state.isRunning = isRunning;
    m_state.isBusy = isBusy;
    m_state.busyLabel = busyLabel;
    if (!hasSecondaryAction() && m_state.selectedButton > 0) {
        m_state.selectedButton = 0;
    }
}

void VitaLiveAreaCard::beginClose() {
    if (!m_state.open || m_state.closing) return;
    m_state.closing = true;
}

void VitaLiveAreaCard::closeImmediate() {
    m_state = {};
}

bool VitaLiveAreaCard::update(float dt) {
    if (!m_state.open) return false;
    if (m_state.closing) {
        m_state.anim = std::max(0.f, m_state.anim - dt / 0.16f);
        if (m_state.anim <= 0.001f) {
            m_state.anim = 0.f;
            m_state.open = false;
            m_state.closing = false;
        }
        return true;
    }
    if (m_state.anim < 1.f) {
        m_state.anim = std::min(1.f, m_state.anim + dt / 0.21f);
        return true;
    }
    return m_state.isBusy;
}

bool VitaLiveAreaCard::hasSecondaryAction() const {
    if (m_state.isRunning) return true;
    if (m_state.game.isXci() && m_state.isMounted) return true;
    return false;
}

bool VitaLiveAreaCard::moveSelection(int delta) {
    if (!hasSecondaryAction() || m_state.isBusy) return false;
    const int next = std::clamp(m_state.selectedButton + delta, 0, 1);
    if (next == m_state.selectedButton) return false;
    m_state.selectedButton = next;
    return true;
}

VitaLiveAreaCard::Action VitaLiveAreaCard::activateSelected() const {
    if (!m_state.open || m_state.closing || m_state.isBusy) return Action::None;
    if (m_state.selectedButton == 1 && hasSecondaryAction()) return Action::Secondary;
    return Action::Primary;
}

nxui::Rect VitaLiveAreaCard::primaryBtnRect(float scale, float yShift) const {
    const float w = hasSecondaryAction() ? 270.f : 310.f;
    const float h = 66.f;
    const float cx = hasSecondaryAction() ? (640.f - 146.f) : 640.f;
    const float cy = kCardY + kCardH - 86.f;
    const float sx = 640.f + (cx - 640.f) * scale;
    const float sy = 360.f + (cy - 360.f) * scale + yShift;
    return {sx - w * 0.5f * scale, sy - h * 0.5f * scale, w * scale, h * scale};
}

nxui::Rect VitaLiveAreaCard::secondaryBtnRect(float scale, float yShift) const {
    const float w = 230.f;
    const float h = 66.f;
    const float cx = 640.f + 162.f;
    const float cy = kCardY + kCardH - 86.f;
    const float sx = 640.f + (cx - 640.f) * scale;
    const float sy = 360.f + (cy - 360.f) * scale + yShift;
    return {sx - w * 0.5f * scale, sy - h * 0.5f * scale, w * scale, h * scale};
}

nxui::Rect VitaLiveAreaCard::peelCornerRect(float scale, float yShift) const {
    const float x = 640.f + (kCardX + kCardW - 76.f - 640.f) * scale;
    const float y = 360.f + (kCardY - 360.f) * scale + yShift;
    return {x, y, 76.f * scale, 76.f * scale};
}

VitaLiveAreaCard::Action VitaLiveAreaCard::hitTestTouch(float x, float y) {
    if (!m_state.open || m_state.closing || m_state.isBusy) return Action::None;
    const float ease = easeOutCubic(m_state.anim);
    const float scale = 0.88f + 0.12f * ease;
    const float yShift = (1.f - ease) * 26.f;

    const nxui::Rect card{
        640.f + (kCardX - 640.f) * scale,
        360.f + (kCardY - 360.f) * scale + yShift,
        kCardW * scale,
        kCardH * scale,
    };
    if (!card.contains(x, y) || peelCornerRect(scale, yShift).contains(x, y)) {
        return Action::Back;
    }
    if (primaryBtnRect(scale, yShift).contains(x, y)) {
        m_state.selectedButton = 0;
        return Action::Primary;
    }
    if (hasSecondaryAction() && secondaryBtnRect(scale, yShift).contains(x, y)) {
        m_state.selectedButton = 1;
        return Action::Secondary;
    }
    return Action::None;
}

void VitaLiveAreaCard::draw(nxui::Renderer& r,
                            VitaArtCache& art,
                            nxui::Font* titleFont,
                            nxui::Font* subFont,
                            float nowSec) const {
    if (!m_state.open || !titleFont || !subFont) return;

    const float t = std::clamp(m_state.anim, 0.f, 1.f);
    const float ease = m_state.closing ? (t * t) : easeOutCubic(t);
    const float a = std::clamp(ease, 0.f, 1.f);
    if (a <= 0.005f) return;

    const float scale = 0.86f + 0.14f * ease;
    const float yShift = (1.f - ease) * 26.f;
    auto sx = [&](float px) { return 640.f + (px - 640.f) * scale; };
    auto sy = [&](float py) { return 360.f + (py - 360.f) * scale + yShift; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * scale, rc.height * scale};
    };

    // 1. Soft translucent dim veil over bubble grid
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.01f, 0.04f, 0.10f, 0.56f * a));

    // 2. Dominant game accent color for authentic per-game PS Vita LiveArea sheet tint
    nxui::Color accent{0.10f, 0.56f, 0.96f, 1.f};
    art.findAccentColor(m_state.game.id, accent);

    const nxui::Rect card{kCardX, kCardY, kCardW, kCardH};
    const nxui::Rect cardS = sRect(card);

    // Outer ambient glow + glass sheet body
    r.drawRoundedRect(sRect({kCardX - 8.f, kCardY - 8.f, kCardW + 16.f, kCardH + 16.f}),
                      accent.withAlpha(0.18f * a), 34.f * scale);
    r.drawRoundedRect(cardS, nxui::Color(0.05f + accent.r * 0.14f,
                                         0.09f + accent.g * 0.14f,
                                         0.16f + accent.b * 0.18f, 0.95f * a), 28.f * scale);

    // Upper LiveArea glossy header gradient band
    r.pushClipRect(cardS);
    r.drawGradientRect({cardS.x, cardS.y, cardS.width, 190.f * scale},
                       accent.withAlpha(0.38f * a),
                       nxui::Color(0.04f, 0.08f, 0.16f, 0.05f * a));
    // Subtle decorative Vita diagonal glass sweep
    r.drawTriangle({cardS.x, cardS.y},
                   {cardS.x + cardS.width * 0.62f, cardS.y},
                   {cardS.x, cardS.y + 150.f * scale},
                   nxui::Color(1.f, 1.f, 1.f, 0.07f * a));
    r.popClipRect();

    // Crisp outer glass border
    r.drawRoundedRectOutline(cardS, nxui::Color(0.76f, 0.92f, 1.f, 0.58f * a), 28.f * scale, 2.0f);

    // 3. Signature PlayStation Vita LiveArea top-right peel corner tab (tap or [B] to peel back)
    {
        const nxui::Rect pc = peelCornerRect(scale, yShift);
        const float peel = 44.f * scale;
        const nxui::Vec2 pTR{pc.right(), pc.y};
        const nxui::Vec2 pL{pc.right() - peel, pc.y};
        const nxui::Vec2 pB{pc.right(), pc.y + peel};
        const nxui::Vec2 pFold{pc.right() - peel * 0.88f, pc.y + peel * 0.88f};
        r.drawTriangle(pL, pTR, pB, nxui::Color(0.02f, 0.06f, 0.14f, 0.52f * a));
        r.drawTriangle(pL, pFold, pB, nxui::Color(0.84f, 0.94f, 1.f, 0.42f * a));
        r.drawLine(pL, pB, nxui::Color(1.f, 1.f, 1.f, 0.55f * a), 1.4f);
    }

    // 4. Glossy large circular LiveArea bubble emblem on left
    const float bubR = 84.f * scale;
    const float bubCx = sx(kCardX + 132.f);
    const float bubCy = sy(kCardY + 152.f);
    if (const nxui::Texture* sh = art.softShadowTexture()) {
        const float sr = bubR * 1.26f;
        r.drawTexture(sh, {bubCx - sr, bubCy + 12.f * scale - sr * 0.85f, sr * 2.f, sr * 1.7f},
                      nxui::Color(1.f, 1.f, 1.f, 0.72f * a));
    }
    const nxui::Rect bubRect{bubCx - bubR, bubCy - bubR, bubR * 2.f, bubR * 2.f};
    float texFade = 0.f;
    if (const nxui::Texture* icon = art.find(m_state.game.id, nowSec, texFade)) {
        r.drawTextureRounded(icon, bubRect, bubR, nxui::Color(1.f, 1.f, 1.f, texFade * a));
    } else {
        r.drawCircle({bubCx, bubCy}, bubR, accent.withAlpha(0.75f * a), 48);
    }
    if (const nxui::Texture* dome = art.glassDomeTexture()) {
        r.drawTexture(dome, bubRect, nxui::Color(1.f, 1.f, 1.f, 0.96f * a));
    }
    r.drawRoundedRectOutline(bubRect, nxui::Color(0.92f, 0.98f, 1.f, 0.75f * a), bubR, 2.2f);

    // 5. Title + metadata badges right of bubble
    const float infoX = sx(kCardX + 244.f);
    const float infoW = (kCardW - 294.f) * scale;

    // Title (up to 2 crisp lines)
    std::string title = m_state.game.name.empty() ? "Aplicacion" : m_state.game.name;
    const float titleSc = 0.92f * scale;
    if (titleFont->measure(title).x * titleSc > infoW) {
        while (title.size() > 4 && titleFont->measure(title + "...").x * titleSc > infoW) {
            title.pop_back();
            while (!title.empty() && (static_cast<unsigned char>(title.back()) & 0xC0) == 0x80) title.pop_back();
        }
        title += "...";
    }
    r.drawText(title, {infoX, sy(kCardY + 86.f)}, titleFont, nxui::Color(1.f, 1.f, 1.f, a), titleSc);

    // Author / category subtitle
    std::string subLine;
    if (m_state.game.isXci()) {
        subLine = m_state.game.xciIsUsb ? "Cartucho Virtual XCI (USB)" : "Cartucho Virtual XCI (microSD)";
    } else if (!m_state.game.path.empty()) {
        subLine = "Aplicacion Homebrew (.nro)";
    } else {
        subLine = m_state.game.author.empty() ? "Aplicacion instalada en Nintendo Switch" : m_state.game.author;
    }
    r.drawText(subLine, {infoX, sy(kCardY + 132.f)}, subFont,
               nxui::Color(0.78f, 0.88f, 0.98f, 0.90f * a), 0.84f * scale);

    // Metadata pill row (Version, Update available, DLC, Size, Mounted/Running)
    float pillX = infoX;
    const float pillY = sy(kCardY + 174.f);
    const float pillH = 28.f * scale;
    auto drawPill = [&](const std::string& label, const nxui::Color& bg, const nxui::Color& border) {
        const float sc = 0.72f * scale;
        const nxui::Vec2 sz = subFont->measure(label);
        const float pw = sz.x * sc + 20.f * scale;
        if (pillX + pw > sx(kCardX + kCardW - 36.f)) return;
        const nxui::Rect pr{pillX, pillY, pw, pillH};
        r.drawRoundedRect(pr, bg.withAlpha(bg.a * a), pillH * 0.5f);
        r.drawRoundedRectOutline(pr, border.withAlpha(border.a * a), pillH * 0.5f, 1.2f);
        r.drawText(label, {pr.x + 10.f * scale, pr.y + (pr.height - sz.y * sc) * 0.5f},
                   subFont, nxui::Color(0.98f, 0.99f, 1.f, a), sc);
        pillX += pw + 8.f * scale;
    };

    const std::string ver = normalizeVer(m_state.game.version);
    if (!ver.empty()) {
        drawPill(ver, {0.10f, 0.22f, 0.38f, 0.82f}, {0.52f, 0.82f, 1.f, 0.65f});
    }
    if (m_state.game.xciHasAvailableUpdate && !m_state.game.xciLatestVersion.empty()) {
        drawPill("Update " + m_state.game.xciLatestVersion,
                 {0.58f, 0.34f, 0.04f, 0.90f}, {1.f, 0.76f, 0.28f, 0.90f});
    }
    if (m_state.game.xciHasDlc) {
        drawPill("DLC", {0.26f, 0.16f, 0.52f, 0.88f}, {0.76f, 0.62f, 1.f, 0.80f});
    }
    if (m_state.game.xciSizeBytes > 0) {
        drawPill(cards::XciManager::formatBytes(m_state.game.xciSizeBytes),
                 {0.08f, 0.16f, 0.28f, 0.82f}, {0.50f, 0.68f, 0.86f, 0.55f});
    }
    if (m_state.isRunning) {
        drawPill("EN EJECUCION", {0.06f, 0.50f, 0.32f, 0.92f}, {0.42f, 1.f, 0.74f, 0.90f});
    } else if (m_state.isMounted) {
        drawPill("MONTADO", {0.04f, 0.44f, 0.80f, 0.92f}, {0.52f, 0.90f, 1.f, 0.92f});
    }

    // Divider line separating header and LiveArea Gate area
    r.drawRect(sRect({kCardX + 42.f, kCardY + 266.f, kCardW - 84.f, 1.2f}),
               nxui::Color(0.75f, 0.90f, 1.f, 0.22f * a));

    // Status message above Start button (e.g., mounting progress or ready prompt)
    {
        std::string prompt;
        if (m_state.isBusy) {
            prompt = m_state.busyLabel.empty() ? "Procesando..." : m_state.busyLabel;
        } else if (m_state.isRunning) {
            prompt = "La aplicacion esta suspendida. Pulsa Iniciar para reanudarla.";
        } else if (m_state.game.isXci() && !m_state.isMounted) {
            prompt = "Monta este cartucho virtual XCI para iniciarlo desde LiveArea.";
        } else {
            prompt = "Pulsa Iniciar para abrir en Nintendo Switch.";
        }
        const float sc = 0.82f * scale;
        const nxui::Vec2 psz = subFont->measure(prompt);
        r.drawText(prompt, {sx(640.f) - psz.x * sc * 0.5f, sy(kCardY + 294.f)},
                   subFont, nxui::Color(0.84f, 0.92f, 1.f, 0.90f * a), sc);
    }

    // 6. Iconic PlayStation Vita glossy Start ("Iniciar") pill button
    auto drawVitaButton = [&](const nxui::Rect& rect, const std::string& text,
                              bool selected, bool isPrimary, bool isDanger) {
        const float rad = rect.height * 0.5f;
        const float pulse = selected ? (0.82f + 0.18f * std::sin(nowSec * 4.5f)) : 0.f;
        if (selected) {
            r.drawRoundedRect({rect.x - 5.f, rect.y - 5.f, rect.width + 10.f, rect.height + 10.f},
                              (isDanger ? nxui::Color(1.f, 0.36f, 0.40f, 0.28f * pulse * a)
                                        : nxui::Color(0.32f, 0.82f, 1.f, 0.30f * pulse * a)),
                              rad + 5.f);
        }
        nxui::Color topCol, botCol, borderCol;
        if (isPrimary) {
            topCol = selected ? nxui::Color(0.18f, 0.72f, 1.f, 0.98f * a)
                              : nxui::Color(0.10f, 0.50f, 0.86f, 0.90f * a);
            botCol = selected ? nxui::Color(0.05f, 0.40f, 0.82f, 0.98f * a)
                              : nxui::Color(0.04f, 0.28f, 0.58f, 0.90f * a);
            borderCol = selected ? nxui::Color(0.84f, 0.97f, 1.f, a)
                                 : nxui::Color(0.55f, 0.84f, 1.f, 0.65f * a);
        } else {
            topCol = isDanger
                ? (selected ? nxui::Color(0.84f, 0.24f, 0.28f, 0.96f * a) : nxui::Color(0.46f, 0.14f, 0.18f, 0.86f * a))
                : (selected ? nxui::Color(0.24f, 0.34f, 0.48f, 0.96f * a) : nxui::Color(0.14f, 0.20f, 0.30f, 0.86f * a));
            botCol = isDanger
                ? (selected ? nxui::Color(0.58f, 0.12f, 0.16f, 0.96f * a) : nxui::Color(0.30f, 0.08f, 0.12f, 0.86f * a))
                : (selected ? nxui::Color(0.14f, 0.22f, 0.34f, 0.96f * a) : nxui::Color(0.08f, 0.12f, 0.20f, 0.86f * a));
            borderCol = selected ? nxui::Color(1.f, 0.88f, 0.90f, a)
                                 : nxui::Color(0.65f, 0.76f, 0.88f, 0.55f * a);
        }

        r.drawRoundedRect(rect, botCol, rad);
        // Glossy top-half highlight arc (classic PS Vita gel button look)
        r.drawRoundedRect({rect.x + 6.f, rect.y + 3.f, rect.width - 12.f, rect.height * 0.46f},
                          topCol, rad * 0.65f);
        r.drawRoundedRectOutline(rect, borderCol, rad, selected ? 2.6f : 1.5f);

        const float sc = 0.84f * scale;
        const nxui::Vec2 tsz = titleFont->measure(text);
        r.drawText(text, {rect.x + (rect.width - tsz.x * sc) * 0.5f,
                          rect.y + (rect.height - tsz.y * sc) * 0.5f},
                   titleFont, nxui::Color(1.f, 1.f, 1.f, a), sc);
    };

    std::string primaryLabel = "Iniciar";
    if (m_state.isBusy) primaryLabel = "Espera...";
    else if (m_state.isRunning) primaryLabel = "Reanudar";
    else if (m_state.game.isXci() && !m_state.isMounted) primaryLabel = "Montar XCI";

    drawVitaButton(primaryBtnRect(scale, yShift), primaryLabel,
                   m_state.selectedButton == 0, true, false);

    if (hasSecondaryAction()) {
        const std::string secLabel = m_state.isRunning ? "Cerrar app" : "Desmontar";
        drawVitaButton(secondaryBtnRect(scale, yShift), secLabel,
                       m_state.selectedButton == 1, false, true);
    }

    // Bottom subtle key hint inside LiveArea sheet
    {
        const char* hint = hasSecondaryAction()
            ? "[A] Confirmar   •   [Izq/Der] Elegir   •   [B] Volver a burbujas"
            : "[A] Confirmar   •   [B] Volver a burbujas";
        const float sc = 0.72f * scale;
        const nxui::Vec2 hsz = subFont->measure(hint);
        r.drawText(hint, {sx(640.f) - hsz.x * sc * 0.5f, sy(kCardY + kCardH - 28.f)},
                   subFont, nxui::Color(0.72f, 0.84f, 0.96f, 0.82f * a), sc);
    }
}

} // namespace psvita
