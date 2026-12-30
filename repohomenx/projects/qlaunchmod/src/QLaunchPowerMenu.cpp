#include "QLaunchPowerMenu.hpp"
#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace qlaunchmod {
namespace {

constexpr float kBoxW        = 660.f;
constexpr float kHeaderH     = 76.f;
constexpr float kBodyPadTop  = 16.f;
constexpr float kBodyPadBot  = 16.f;
constexpr float kRowH        = 74.f;
constexpr float kFooterH     = 56.f;
constexpr float kSidePad     = 24.f;

float totalPanelHeight(int optionCount) {
    return kHeaderH + kBodyPadTop + static_cast<float>(optionCount) * kRowH + kBodyPadBot + kFooterH;
}

void drawPowerSymbol(nxui::Renderer& r, float cx, float cy, float rad, float thick, const nxui::Color& col) {
    constexpr int segs = 22;
    const float a0 = -arc::kPi * 0.27f;
    const float a1 =  arc::kPi * 1.27f;
    for (int s = 0; s < segs; ++s) {
        const float t0 = a0 + (a1 - a0) * (static_cast<float>(s) / segs);
        const float t1 = a0 + (a1 - a0) * (static_cast<float>(s + 1) / segs);
        r.drawLine({cx + std::cos(t0) * rad, cy + std::sin(t0) * rad},
                   {cx + std::cos(t1) * rad, cy + std::sin(t1) * rad},
                   col, thick);
    }
    r.drawLine({cx, cy - rad * 1.20f}, {cx, cy - rad * 0.12f}, col, thick * 1.06f);
}

void drawSleepMoonIcon(nxui::Renderer& r, float cx, float cy, float rad,
                       const nxui::Color& col, const nxui::Color& cutout) {
    // Crisp crescent moon + tiny sleep star
    r.drawCircle({cx - 1.f, cy + 0.5f}, rad, col, 26);
    r.drawCircle({cx + rad * 0.42f, cy - rad * 0.28f}, rad * 0.84f, cutout, 24);
    r.drawCircle({cx + rad * 0.62f, cy - rad * 0.52f}, 2.1f, col, 10);
}

void drawRebootIcon(nxui::Renderer& r, float cx, float cy, float rad, float thick, const nxui::Color& col) {
    // Clean circular arrow matching Nintendo Switch iconography
    constexpr int segs = 22;
    const float a0 = -arc::kPi * 0.18f;
    const float a1 =  arc::kPi * 1.42f;
    for (int s = 0; s < segs; ++s) {
        const float t0 = a0 + (a1 - a0) * (static_cast<float>(s) / segs);
        const float t1 = a0 + (a1 - a0) * (static_cast<float>(s + 1) / segs);
        r.drawLine({cx + std::cos(t0) * rad, cy + std::sin(t0) * rad},
                   {cx + std::cos(t1) * rad, cy + std::sin(t1) * rad},
                   col, thick);
    }
    // Arrowhead at end of arc (pointing clockwise near top-right)
    const float tipX = cx + std::cos(a0) * rad;
    const float tipY = cy + std::sin(a0) * rad;
    r.drawTriangle({tipX + 4.5f, tipY + 1.5f},
                   {tipX - 5.5f, tipY - 5.5f},
                   {tipX - 4.5f, tipY + 4.5f},
                   col);
}

void drawCancelIcon(nxui::Renderer& r, float cx, float cy, float rad, float thick, const nxui::Color& col) {
    const float d = rad * 0.62f;
    r.drawLine({cx - d, cy - d}, {cx + d, cy + d}, col, thick);
    r.drawLine({cx + d, cy - d}, {cx - d, cy + d}, col, thick);
}

void drawChevronRight(nxui::Renderer& r, float cx, float cy, float sz, const nxui::Color& col) {
    r.drawLine({cx - sz * 0.35f, cy - sz * 0.55f}, {cx + sz * 0.35f, cy}, col, 2.4f);
    r.drawLine({cx + sz * 0.35f, cy}, {cx - sz * 0.35f, cy + sz * 0.55f}, col, 2.4f);
}

void drawMiniBattery(nxui::Renderer& r, float x, float y, int pct, bool charging,
                     const nxui::Color& ink, const nxui::Color& bg) {
    constexpr float bw = 28.f;
    constexpr float bh = 15.f;
    r.drawRoundedRectOutline({x, y, bw, bh}, ink, 2.6f, 1.8f);
    r.drawRoundedRect({x + bw + 1.f, y + 4.f, 2.8f, 7.f}, ink, 1.2f);
    const float frac = std::clamp(static_cast<float>(pct >= 0 ? pct : 85) / 100.f, 0.06f, 1.f);
    const float fillW = std::max(2.5f, (bw - 6.f) * frac);
    const nxui::Color fillCol = charging
        ? nxui::Color(0.16f, 0.78f, 0.42f, ink.a)
        : ((pct >= 0 && pct <= 18) ? nxui::Color(0.92f, 0.22f, 0.24f, ink.a) : ink);
    r.drawRoundedRect({x + 3.f, y + 3.f, fillW, bh - 6.f}, fillCol, 1.2f);
    if (charging) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        r.drawTriangle({cx + 0.8f, cy - 4.8f}, {cx - 4.0f, cy + 0.8f}, {cx + 0.8f, cy + 0.8f}, bg);
        r.drawTriangle({cx - 0.8f, cy + 4.8f}, {cx + 4.0f, cy - 0.8f}, {cx - 0.8f, cy - 0.8f}, bg);
    }
}

void drawMiniHandheld(nxui::Renderer& r, float x, float y,
                      const nxui::Color& ink, const nxui::Color& cut) {
    constexpr float jcW = 10.f;
    constexpr float scrW = 28.f;
    constexpr float h = 21.f;
    r.drawRoundedRect({x, y, jcW + 3.f, h}, ink, 4.5f);
    r.drawRect({x + jcW - 1.f, y, 4.f, h}, ink);
    r.drawRect({x + jcW + 1.5f, y, scrW, h}, ink);
    r.drawRoundedRect({x + jcW + 4.f, y + 2.5f, scrW - 5.f, h - 5.f}, cut, 1.2f);
    const float rx = x + jcW + scrW + 1.f;
    r.drawRoundedRect({rx - 2.5f, y, jcW + 2.5f, h}, ink, 4.5f);
    r.drawRect({rx - 2.5f, y, 4.f, h}, ink);
    r.drawCircle({x + 5.0f, y + 6.5f}, 1.8f, cut, 10);
    r.drawCircle({rx + 5.0f, y + 14.0f}, 1.8f, cut, 10);
}

void drawPromptBadge(nxui::Renderer& r, float cx, float cy, float rad, const char* letter,
                     nxui::Font* font, const nxui::Color& fill, const nxui::Color& textCol) {
    r.drawCircle({cx, cy}, rad, fill, 20);
    if (font && letter) {
        const float sc = (rad * 1.15f) / std::max(12.f, font->measure("A").y);
        const nxui::Vec2 sz = font->measure(letter);
        r.drawText(letter, {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 0.5f}, font, textCol, sc);
    }
}

} // namespace

void QLaunchPowerMenu::rebuildOptions() {
    m_options.clear();
    m_options.reserve(4);
    m_options.push_back({
        ActionKind::Sleep,
        "Modo de espera",
        "Suspende la consola conservando tu sesion actual",
        false,
    });
    m_options.push_back({
        ActionKind::Reboot,
        "Reiniciar consola",
        "Reinicia el sistema y vuelve a cargar StratosNX",
        false,
    });
    m_options.push_back({
        ActionKind::Shutdown,
        "Apagar consola",
        "Cierra el sistema y apaga la consola por completo",
        true,
    });
    m_options.push_back({
        ActionKind::Cancel,
        "Cancelar",
        "Volver al menu HOME",
        false,
    });
}

void QLaunchPowerMenu::open() {
    rebuildOptions();
    m_sel = 0;
    m_focusPos = 0.f;
    m_open = true;
    m_closing = false;
    m_hasPendingAction = false;
    m_pendingAction = ActionKind::Cancel;
    m_repeatDir = 0;
    m_repeatTimer = 0.f;
    if (m_host.playSfx) m_host.playSfx("dialog_open");
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchPowerMenu::close(bool playBackSfx) {
    if (!m_open || m_closing) return;
    m_closing = true;
    m_hasPendingAction = false;
    m_repeatDir = 0;
    if (playBackSfx && m_host.playSfx) m_host.playSfx("back");
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchPowerMenu::triggerSelection(int idx) {
    if (!m_open || m_closing) return;
    if (idx < 0 || idx >= static_cast<int>(m_options.size())) return;
    const ActionKind kind = m_options[static_cast<std::size_t>(idx)].kind;
    if (kind == ActionKind::Cancel) {
        close(true);
        return;
    }
    m_sel = idx;
    m_pendingAction = kind;
    m_hasPendingAction = true;
    m_closing = true;
    m_repeatDir = 0;
    if (m_host.playSfx) m_host.playSfx("select");
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchPowerMenu::update(float dt, const nxui::Input& in) {
    if (!m_open && m_anim <= 0.002f) return;

    const float clampedDt = std::min(dt, 0.05f);

    // 1. Advance smooth open / close transition
    if (m_closing) {
        const float dur = m_hasPendingAction ? 0.13f : 0.15f;
        m_anim = std::max(0.f, m_anim - clampedDt / dur);
        if (m_anim <= 0.001f) {
            m_anim = 0.f;
            m_open = false;
            m_closing = false;
            const bool fire = m_hasPendingAction;
            const ActionKind act = m_pendingAction;
            m_hasPendingAction = false;
            if (m_host.requestRedraw) m_host.requestRedraw();
            if (fire) {
                switch (act) {
                    case ActionKind::Sleep:
                        if (m_host.onSleep) m_host.onSleep();
                        break;
                    case ActionKind::Reboot:
                        if (m_host.onReboot) m_host.onReboot();
                        break;
                    case ActionKind::Shutdown:
                        if (m_host.onShutdown) m_host.onShutdown();
                        break;
                    case ActionKind::Cancel:
                    default:
                        break;
                }
            }
            return;
        }
        if (m_host.requestRedraw) m_host.requestRedraw();
        return;
    } else if (m_anim < 1.f) {
        m_anim = std::min(1.f, m_anim + clampedDt / 0.20f);
        if (m_host.requestRedraw) m_host.requestRedraw();
    }

    // Smooth exponential focus border glide between rows
    const float targetPos = static_cast<float>(m_sel);
    const float k = 1.f - std::exp(-20.f * clampedDt);
    m_focusPos += (targetPos - m_focusPos) * k;
    if (std::abs(m_focusPos - targetPos) < 0.002f) m_focusPos = targetPos;

    const int n = static_cast<int>(m_options.size());
    if (n <= 0) {
        close(false);
        return;
    }

    using B = nxui::Button;
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        close(true);
        return;
    }

    const bool upDown   = in.isDown(B::DUp)   || in.isDown(B::LStickU);
    const bool downDown = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool upHeld   = in.isHeld(B::DUp)   || in.isHeld(B::LStickU);
    const bool downHeld = in.isHeld(B::DDown) || in.isHeld(B::LStickD);

    auto stepVertical = [&](int dir, bool allowLimitSfx) {
        const int next = std::clamp(m_sel + dir, 0, n - 1);
        if (next != m_sel) {
            m_sel = next;
            if (m_host.playSfx) m_host.playSfx("settings_move");
            if (m_host.requestRedraw) m_host.requestRedraw();
        } else if (allowLimitSfx && m_host.playSfx) {
            m_host.playSfx("list_limit");
        }
    };

    if (upDown) {
        stepVertical(-1, true);
        m_repeatDir = -1;
        m_repeatTimer = 0.28f;
    } else if (downDown) {
        stepVertical(+1, true);
        m_repeatDir = +1;
        m_repeatTimer = 0.28f;
    } else if ((m_repeatDir < 0 && upHeld) || (m_repeatDir > 0 && downHeld)) {
        m_repeatTimer -= clampedDt;
        if (m_repeatTimer <= 0.f) {
            stepVertical(m_repeatDir, false);
            m_repeatTimer = 0.095f;
        }
    } else {
        m_repeatDir = 0;
    }

    if (in.isDown(B::A)) {
        triggerSelection(m_sel);
        return;
    }

    // Touchscreen interaction
    if (in.touchUp()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        const float boxH = totalPanelHeight(n);
        const float boxX = (1280.f - kBoxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;

        if (tx < boxX || tx > boxX + kBoxW || ty < boxY || ty > boxY + boxH) {
            close(true);
            return;
        }

        const float footerY = boxY + boxH - kFooterH;
        if (ty >= footerY && tx >= boxX + kBoxW * 0.45f) {
            close(true);
            return;
        }

        const float bodyY = boxY + kHeaderH + kBodyPadTop;
        if (ty >= bodyY && ty < bodyY + static_cast<float>(n) * kRowH) {
            const int row = static_cast<int>((ty - bodyY) / kRowH);
            if (row >= 0 && row < n) {
                m_sel = row;
                triggerSelection(row);
            }
        }
    }
}

void QLaunchPowerMenu::render(nxui::Renderer& r,
                              nxui::Font* titleFont,
                              nxui::Font* subFont,
                              nxui::Font* badgeFont,
                              nxui::Font* menuFont,
                              const StatusInfo& status,
                              float nowSec) const {
    if (!isActive() || m_options.empty()) return;

    const float t = arc::clamp01(m_anim);
    const float ease = m_closing ? (t * t) : arc::easeOutCubic(t);
    if (ease <= 0.005f) return;

    const bool dark = (m_host.isDarkMode && m_host.isDarkMode());

    // 1. Subtle blurred & dimmed live HOME backdrop (keeps qLaunch Mod context gracefully visible)
    if (r.gpu().offscreenReady() && ease > 0.04f) {
        r.captureToOffscreen(false);
        const float blurRadius = 1.15f * ease;
        if (blurRadius > 0.12f) {
            r.applyBlur(blurRadius, 1);
            r.drawOffscreen(0, {0.f, 0.f, 1280.f, 720.f},
                            nxui::Color::white().withAlpha(std::clamp(ease * 0.90f, 0.f, 0.90f)));
        }
    }
    r.drawRect({0.f, 0.f, 1280.f, 720.f},
               nxui::Color(0.f, 0.f, 0.f, (dark ? 0.58f : 0.44f) * ease));

    // 2. Panel transform: gentle Nintendo Switch scale & vertical settle
    const int n = static_cast<int>(m_options.size());
    const float boxH = totalPanelHeight(n);
    const float boxX = (1280.f - kBoxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const float sc = 0.94f + 0.06f * ease;
    const float yShift = (1.f - ease) * 18.f;
    auto tx = [&](float x) { return 640.f + (x - 640.f) * sc; };
    auto ty = [&](float y) { return 360.f + (y - 360.f) * sc + yShift; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{tx(rc.x), ty(rc.y), rc.width * sc, rc.height * sc};
    };

    // Exact qLaunch Mod theme palette (Basic White / Basic Black)
    const nxui::Color panelBg = dark
        ? nxui::Color(0.176f, 0.178f, 0.188f, 0.985f * ease)
        : nxui::Color(0.945f, 0.947f, 0.952f, 0.985f * ease);
    const nxui::Color bandBg = dark
        ? nxui::Color(0.150f, 0.154f, 0.164f, 0.985f * ease)
        : nxui::Color(0.916f, 0.918f, 0.924f, 0.985f * ease);
    const nxui::Color panelEdge = dark
        ? nxui::Color(1.f, 1.f, 1.f, 0.11f * ease)
        : nxui::Color(1.f, 1.f, 1.f, 0.92f * ease);
    const nxui::Color cardFocus = dark
        ? nxui::Color(0.236f, 0.244f, 0.262f, ease)
        : nxui::Color(1.000f, 1.000f, 1.000f, ease);
    const nxui::Color ink = dark
        ? nxui::Color(0.95f, 0.96f, 0.98f, ease)
        : nxui::Color(0.16f, 0.17f, 0.19f, ease);
    const nxui::Color mutedInk = dark
        ? nxui::Color(0.64f, 0.67f, 0.72f, ease)
        : nxui::Color(0.42f, 0.44f, 0.48f, ease);
    const nxui::Color divider = dark
        ? nxui::Color(0.30f, 0.31f, 0.34f, 0.88f * ease)
        : nxui::Color(0.80f, 0.81f, 0.83f, 0.95f * ease);
    const nxui::Color headerLine = dark
        ? nxui::Color(0.85f, 0.87f, 0.90f, 0.28f * ease)
        : nxui::Color(0.18f, 0.19f, 0.21f, 0.38f * ease);
    const nxui::Color barAccent = dark
        ? nxui::Color(0.06f, 0.88f, 0.84f, ease)
        : nxui::Color(0.00f, 0.72f, 0.82f, ease);
    const nxui::Color accentText = dark
        ? nxui::Color(0.08f, 0.88f, 0.84f, ease)
        : nxui::Color(0.14f, 0.36f, 0.82f, ease);
    const nxui::Color dangerCol = dark
        ? nxui::Color(0.95f, 0.30f, 0.32f, ease)
        : nxui::Color(0.86f, 0.18f, 0.22f, ease);

    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.2f);
    const nxui::Color focusBorder(
        0.04f + 0.14f * pulse,
        0.80f + 0.16f * pulse,
        0.86f + 0.10f * pulse,
        ease);

    // 3. Panel elevation shadow & rounded card surface
    const nxui::Rect panelRc = sRect({boxX, boxY, kBoxW, boxH});
    const float panelRad = 14.f * sc;
    r.drawRoundedRect({panelRc.x, panelRc.y + 12.f * sc, panelRc.width, panelRc.height},
                      nxui::Color(0.f, 0.f, 0.f, (dark ? 0.42f : 0.22f) * ease), panelRad + 2.f);
    r.drawRoundedRect(panelRc, panelBg, panelRad);

    // Header & footer tinted bands clipped vertically while preserving exact rounded panel corners
    r.pushClipRect({panelRc.x, panelRc.y, panelRc.width, kHeaderH * sc});
    r.drawRoundedRect(panelRc, bandBg, panelRad);
    r.popClipRect();

    r.pushClipRect({panelRc.x, panelRc.bottom() - kFooterH * sc, panelRc.width, kFooterH * sc});
    r.drawRoundedRect(panelRc, bandBg, panelRad);
    r.popClipRect();

    r.drawRoundedRectOutline(panelRc, panelEdge, panelRad, 1.4f);

    // 4. Header: Switch power badge + "Opciones de energía" + live clock/battery telemetry
    {
        const float hdrCy = boxY + kHeaderH * 0.5f;
        const float badgeCx = tx(boxX + 46.f);
        const float badgeCy = ty(hdrCy);
        const float badgeR  = 19.f * sc;
        const nxui::Color hdrCircleBg = dark
            ? nxui::Color(0.26f, 0.27f, 0.30f, ease)
            : nxui::Color(0.99f, 0.99f, 1.00f, ease);
        r.drawCircle({badgeCx, badgeCy}, badgeR, hdrCircleBg, 28);
        r.drawCircle({badgeCx, badgeCy}, badgeR - 0.5f,
                     barAccent.withAlpha(0.18f * ease), 24);
        drawPowerSymbol(r, badgeCx, badgeCy + 0.5f * sc, 9.2f * sc, 2.5f * sc, barAccent);

        if (titleFont) {
            constexpr float titleSc = 0.84f;
            const char* heading = "Opciones de energia";
            const nxui::Vec2 hsz = titleFont->measure(heading);
            r.drawText(heading,
                       {tx(boxX + 78.f), ty(hdrCy) - hsz.y * titleSc * sc * 0.5f},
                       titleFont, ink, titleSc * sc);
        }

        // Right-aligned live battery & clock status readout inside header
        float rx = boxX + kBoxW - 28.f;
        if (badgeFont && status.sys.batteryPercent >= 0) {
            char batTxt[12]{};
            std::snprintf(batTxt, sizeof(batTxt), "%d%%", status.sys.batteryPercent);
            constexpr float pctSc = 0.78f;
            const nxui::Vec2 psz = badgeFont->measure(batTxt);
            rx -= psz.x * pctSc;
            r.drawText(batTxt,
                       {tx(rx), ty(hdrCy) - psz.y * pctSc * sc * 0.5f},
                       badgeFont, mutedInk, pctSc * sc);
            rx -= 36.f;
            drawMiniBattery(r, tx(rx), ty(hdrCy - 7.5f),
                            status.sys.batteryPercent, status.sys.charging, mutedInk, bandBg);
            rx -= 16.f;
        }
        if (subFont) {
            char timeBuf[16]{};
            std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d",
                          std::clamp(status.hour24, 0, 23), std::clamp(status.minute, 0, 59));
            constexpr float tSc = 0.92f;
            const nxui::Vec2 tsz = subFont->measure(timeBuf);
            rx -= tsz.x * tSc;
            r.drawText(timeBuf,
                       {tx(rx), ty(hdrCy) - tsz.y * tSc * sc * 0.5f},
                       subFont, mutedInk, tSc * sc);
        }

        // Header horizontal hairline
        r.drawRect(sRect({boxX + 20.f, boxY + kHeaderH, kBoxW - 40.f, 1.5f}), headerLine);
    }

    // 5. Option Rows with hairline dividers & smooth gliding Switch turquoise focus card
    const float bodyY = boxY + kHeaderH + kBodyPadTop;
    const float rowW  = kBoxW - kSidePad * 2.f;

    // 5a. Draw smooth gliding focus highlight behind the focused row's content
    {
        const float focusRowY = bodyY + m_focusPos * kRowH + 4.f;
        const nxui::Rect focusRc = sRect({boxX + kSidePad, focusRowY, rowW, kRowH - 8.f});
        const float fRad = 8.f * sc;

        r.drawRoundedRect({focusRc.x, focusRc.y + 3.f * sc, focusRc.width, focusRc.height},
                          nxui::Color(0.f, 0.f, 0.f, (dark ? 0.26f : 0.10f) * ease), fRad);
        r.drawRoundedRect(focusRc, cardFocus, fRad);
        r.drawRoundedRectOutline(focusRc.expanded(3.f * sc),
                                 focusBorder.withAlpha(0.26f * ease), fRad + 2.5f * sc, 4.2f * sc);
        r.drawRoundedRectOutline(focusRc.expanded(0.5f * sc),
                                 focusBorder, fRad, 3.6f * sc);

        // Classic Switch left vertical accent pill (coral-red when focused on Shutdown)
        const bool selDanger = (m_sel >= 0 && m_sel < n && m_options[static_cast<std::size_t>(m_sel)].danger);
        const nxui::Color pillCol = selDanger ? dangerCol : barAccent;
        r.drawRoundedRect({focusRc.x + 10.f * sc, focusRc.y + 15.f * sc, 4.5f * sc, focusRc.height - 30.f * sc},
                          pillCol, 2.2f * sc);
    }

    // 5b. Draw each row's divider, custom vector icon badge, typography, and right chevron
    for (int i = 0; i < n; ++i) {
        const auto& opt = m_options[static_cast<std::size_t>(i)];
        const bool isFocused = (i == m_sel);
        const float rowTop = bodyY + static_cast<float>(i) * kRowH;
        const nxui::Rect rowRc = sRect({boxX + kSidePad, rowTop + 4.f, rowW, kRowH - 8.f});

        // Crisp Switch hairline separator between non-adjacent unfocused rows
        if (i < n - 1 && !isFocused && (i + 1 != m_sel)) {
            r.drawRect(sRect({boxX + kSidePad + 16.f, rowTop + kRowH - 0.75f, rowW - 32.f, 1.f}), divider);
        }

        // Icon circle badge on the left of each option
        const float iconCx = rowRc.x + 48.f * sc;
        const float iconCy = rowRc.y + rowRc.height * 0.5f;
        const float iconBgR = 20.f * sc;

        nxui::Color iconBg{};
        nxui::Color iconFg{};
        if (opt.danger) {
            iconBg = isFocused
                ? dangerCol.withAlpha((dark ? 0.22f : 0.14f) * ease)
                : (dark ? nxui::Color(0.24f, 0.20f, 0.21f, ease) : nxui::Color(0.95f, 0.89f, 0.90f, ease));
            iconFg = dangerCol;
        } else if (opt.kind == ActionKind::Cancel) {
            iconBg = dark
                ? nxui::Color(0.25f, 0.26f, 0.29f, (isFocused ? 0.95f : 0.75f) * ease)
                : nxui::Color(0.88f, 0.89f, 0.91f, ease);
            iconFg = isFocused ? ink : mutedInk;
        } else {
            iconBg = isFocused
                ? barAccent.withAlpha((dark ? 0.22f : 0.15f) * ease)
                : (dark ? nxui::Color(0.23f, 0.24f, 0.27f, ease) : nxui::Color(0.89f, 0.90f, 0.92f, ease));
            iconFg = isFocused ? accentText : ink.withAlpha(0.86f * ease);
        }

        r.drawCircle({iconCx, iconCy}, iconBgR, iconBg, 28);
        switch (opt.kind) {
            case ActionKind::Sleep:
                drawSleepMoonIcon(r, iconCx, iconCy, 9.5f * sc, iconFg, iconBg);
                break;
            case ActionKind::Reboot:
                drawRebootIcon(r, iconCx, iconCy, 9.2f * sc, 2.5f * sc, iconFg);
                break;
            case ActionKind::Shutdown:
                drawPowerSymbol(r, iconCx, iconCy + 0.5f * sc, 9.2f * sc, 2.5f * sc, iconFg);
                break;
            case ActionKind::Cancel:
            default:
                drawCancelIcon(r, iconCx, iconCy, 9.0f * sc, 2.5f * sc, iconFg);
                break;
        }

        // Option title & subtitle
        const float textX = rowRc.x + 84.f * sc;
        const nxui::Color titleCol = opt.danger ? dangerCol : (isFocused ? ink : ink.withAlpha(0.92f * ease));
        const nxui::Color subCol = isFocused
            ? (dark ? nxui::Color(0.74f, 0.77f, 0.82f, ease) : nxui::Color(0.36f, 0.38f, 0.42f, ease))
            : mutedInk;

        if (menuFont) {
            constexpr float lblSc = 0.96f;
            r.drawText(opt.title, {textX, rowRc.y + 12.f * sc}, menuFont, titleCol, lblSc * sc);
        }
        if (subFont && !opt.subtitle.empty()) {
            constexpr float subSc = 0.79f;
            r.drawText(opt.subtitle, {textX, rowRc.y + 40.f * sc}, subFont, subCol, subSc * sc);
        }

        // Subtle right chevron on focused option
        if (isFocused && opt.kind != ActionKind::Cancel) {
            const nxui::Color chevCol = opt.danger ? dangerCol : accentText;
            drawChevronRight(r, rowRc.right() - 24.f * sc, iconCy, 11.f * sc, chevCol);
        }
    }

    // 6. Footer control strip: horizontal hairline + mini Switch icon + (B) Volver / (A) Seleccionar
    {
        const float footerY = boxY + boxH - kFooterH;
        const float footerCy = footerY + kFooterH * 0.5f;
        r.drawRect(sRect({boxX + 20.f, footerY, kBoxW - 40.f, 1.5f}), headerLine);

        drawMiniHandheld(r, tx(boxX + 30.f), ty(footerCy - 10.5f), mutedInk, bandBg);

        if (subFont && badgeFont) {
            constexpr float hintSc = 0.86f;
            float rx = boxX + kBoxW - 28.f;

            const char* aLbl = "Seleccionar";
            const nxui::Vec2 aSz = subFont->measure(aLbl);
            rx -= aSz.x * hintSc;
            r.drawText(aLbl, {tx(rx), ty(footerCy) - aSz.y * hintSc * sc * 0.5f},
                       subFont, ink, hintSc * sc);
            rx -= 18.f;
            drawPromptBadge(r, tx(rx), ty(footerCy), 10.5f * sc, "A", badgeFont, ink, bandBg);
            rx -= 30.f;

            const char* bLbl = "Volver";
            const nxui::Vec2 bSz = subFont->measure(bLbl);
            rx -= bSz.x * hintSc;
            r.drawText(bLbl, {tx(rx), ty(footerCy) - bSz.y * hintSc * sc * 0.5f},
                       subFont, ink, hintSc * sc);
            rx -= 18.f;
            drawPromptBadge(r, tx(rx), ty(footerCy), 10.5f * sc, "B", badgeFont, ink, bandBg);
        }
    }
}

} // namespace qlaunchmod
