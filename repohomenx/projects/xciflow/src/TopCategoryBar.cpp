#include "TopCategoryBar.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace xciflow {
namespace {

constexpr const char* kTabLabels[TopCategoryBar::kTabCount] = {
    "Cartuchos",
    "Apps instaladas",
    "Apps NRO",
};

// Top-center segmented pill geometry (1280x720 logical space)
constexpr float kBarY     = 20.f;
constexpr float kBarH     = 44.f;
constexpr float kTabW     = 158.f;
constexpr float kBarW     = kTabW * TopCategoryBar::kTabCount; // 474 px
constexpr float kBarX     = (1280.f - kBarW) * 0.5f;           // 403 px
constexpr float kBadgeW   = 28.f;
constexpr float kBadgeH   = 24.f;
constexpr float kBadgeGap = 18.f;

// Top-right storage card geometry
constexpr float kCardW    = 296.f;
constexpr float kCardH    = 84.f;
constexpr float kCardX    = 1280.f - kCardW - 20.f;            // 964 px
constexpr float kCardY    = 14.f;
constexpr float kCardR    = 12.f;

void popUtf8Char(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0u) != 0x80u) break;
    }
}

std::string formatPillSize(std::uint64_t bytes) {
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

std::string formatStorageRowLabel(const char* prefix, bool connected, bool hasSpace,
                                  std::uint64_t usedBytes, std::uint64_t totalBytes) {
    char buf[64]{};
    if (!connected) {
        std::snprintf(buf, sizeof(buf), "%s: Desconectado", prefix);
        return buf;
    }
    if (!hasSpace || totalBytes == 0) {
        std::snprintf(buf, sizeof(buf), "%s: Conectado", prefix);
        return buf;
    }
    constexpr std::uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (totalBytes >= kGiB) {
        unsigned long long totGb  = static_cast<unsigned long long>((totalBytes + kGiB / 2ULL) / kGiB);
        unsigned long long usedGb = static_cast<unsigned long long>((usedBytes  + kGiB / 2ULL) / kGiB);
        if (totGb == 0) totGb = 1;
        if (usedGb > totGb) usedGb = totGb;
        std::snprintf(buf, sizeof(buf), "%s: %llu GB de %llu GB", prefix, usedGb, totGb);
    } else {
        unsigned long long totMb  = static_cast<unsigned long long>((totalBytes + kMiB / 2ULL) / kMiB);
        unsigned long long usedMb = static_cast<unsigned long long>((usedBytes  + kMiB / 2ULL) / kMiB);
        if (totMb == 0) totMb = 1;
        if (usedMb > totMb) usedMb = totMb;
        std::snprintf(buf, sizeof(buf), "%s: %llu MB de %llu MB", prefix, usedMb, totMb);
    }
    return buf;
}

void drawShoulderBadge(nxui::Renderer& r, nxui::Font* font, float cx, float cy,
                       const char* text, float alpha) {
    const nxui::Rect box{cx - kBadgeW * 0.5f, cy - kBadgeH * 0.5f, kBadgeW, kBadgeH};
    r.drawRoundedRect(box, nxui::Color(0.06f, 0.08f, 0.11f, 0.94f * alpha), 6.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.44f, 0.50f, 0.58f, 0.78f * alpha), 6.f, 1.4f);
    if (font) {
        const float scale = 0.66f;
        const nxui::Vec2 sz = font->measure(text);
        const float tx = cx - sz.x * scale * 0.5f;
        const float ty = cy - sz.y * scale * 0.5f;
        r.drawText(text, {tx, ty}, font, nxui::Color(0.88f, 0.92f, 0.97f, 0.94f * alpha), scale);
    }
}

void drawGearIcon(nxui::Renderer& r, float cx, float cy, const nxui::Color& col, const nxui::Color& holeCol) {
    // 8 teeth via 4 crossed spokes (0, 45, 90, 135 deg)
    constexpr float kToothR = 7.6f;
    constexpr float kDiagR  = kToothR * 0.70710678f;
    r.drawLine({cx - kToothR, cy}, {cx + kToothR, cy}, col, 2.4f);
    r.drawLine({cx, cy - kToothR}, {cx, cy + kToothR}, col, 2.4f);
    r.drawLine({cx - kDiagR, cy - kDiagR}, {cx + kDiagR, cy + kDiagR}, col, 2.4f);
    r.drawLine({cx - kDiagR, cy + kDiagR}, {cx + kDiagR, cy - kDiagR}, col, 2.4f);

    r.drawCircle({cx, cy}, 5.4f, col, 18);
    r.drawCircle({cx, cy}, 2.4f, holeCol, 14);
}

void drawSettingsButton(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                        bool pressed, float alpha, nxui::Rect& outRect) {
    nxui::Font* labelFont = subFont ? subFont : tabFont;
    constexpr const char* kLabel = "Abrir configuración";
    const float textScale = subFont ? 0.75f : 0.64f;
    const nxui::Vec2 tsz = labelFont ? labelFont->measure(kLabel) : nxui::Vec2{128.f, 16.f};
    const float textW = tsz.x * textScale;

    constexpr float kBtnX    = 26.f;
    constexpr float kBtnY    = 66.f;
    constexpr float kBtnH    = 34.f;
    constexpr float kBtnR    = kBtnH * 0.5f;
    constexpr float kPadL    = 13.f;
    constexpr float kGearW   = 16.f;
    constexpr float kGap1    = 8.f;
    constexpr float kGap2    = 9.f;
    constexpr float kPlusSz  = 18.f;
    constexpr float kPadR    = 10.f;

    const float btnW = kPadL + kGearW + kGap1 + textW + kGap2 + kPlusSz + kPadR;
    const nxui::Rect pill{kBtnX, kBtnY, btnW, kBtnH};
    outRect = pill;

    const nxui::Color bgCol = pressed
        ? nxui::Color(0.11f, 0.42f, 0.64f, 0.98f * alpha)
        : nxui::Color(0.055f, 0.082f, 0.125f, 0.95f * alpha);
    const nxui::Color borderCol = pressed
        ? nxui::Color(0.58f, 0.93f, 1.0f, 0.98f * alpha)
        : nxui::Color(0.24f, 0.56f, 0.78f, 0.78f * alpha);
    const nxui::Color gearCol = pressed
        ? nxui::Color(1.0f, 1.0f, 1.0f, alpha)
        : nxui::Color(0.24f, 0.80f, 1.0f, alpha);
    const nxui::Color textCol = pressed
        ? nxui::Color(1.0f, 1.0f, 1.0f, alpha)
        : nxui::Color(0.90f, 0.95f, 1.0f, 0.96f * alpha);

    if (pressed) {
        r.drawRoundedRect({pill.x - 4.f, pill.y - 4.f, pill.width + 8.f, pill.height + 8.f},
                          nxui::Color(0.12f, 0.76f, 1.0f, 0.28f * alpha), kBtnR + 4.f);
    }
    r.drawRoundedRect(pill, bgCol, kBtnR);
    r.drawRoundedRectOutline(pill, borderCol, kBtnR, pressed ? 1.8f : 1.3f);

    const float cy = kBtnY + kBtnH * 0.5f;
    const float gearCx = kBtnX + kPadL + kGearW * 0.5f;
    drawGearIcon(r, gearCx, cy, gearCol, bgCol);

    if (labelFont) {
        const float tx = kBtnX + kPadL + kGearW + kGap1;
        const float ty = kBtnY + (kBtnH - tsz.y * textScale) * 0.5f;
        r.drawText(kLabel, {tx, ty}, labelFont, textCol, textScale);
    }

    // Compact "+" badge mirroring the physical Start (+) button
    const float plusX = kBtnX + btnW - kPadR - kPlusSz;
    const float plusY = cy - kPlusSz * 0.5f;
    const nxui::Rect plusBox{plusX, plusY, kPlusSz, kPlusSz};
    r.drawRoundedRect(plusBox,
                      pressed ? nxui::Color(0.18f, 0.64f, 0.92f, 0.95f * alpha)
                              : nxui::Color(0.08f, 0.12f, 0.18f, 0.95f * alpha),
                      kPlusSz * 0.5f);
    r.drawRoundedRectOutline(plusBox,
                             pressed ? nxui::Color(0.84f, 0.98f, 1.0f, 0.95f * alpha)
                                     : nxui::Color(0.36f, 0.52f, 0.66f, 0.80f * alpha),
                             kPlusSz * 0.5f, 1.1f);
    const float pcx = plusX + kPlusSz * 0.5f;
    const nxui::Color plusCol = pressed
        ? nxui::Color(1.0f, 1.0f, 1.0f, alpha)
        : nxui::Color(0.76f, 0.90f, 1.0f, 0.94f * alpha);
    r.drawLine({pcx - 4.0f, cy}, {pcx + 4.0f, cy}, plusCol, 1.7f);
    r.drawLine({pcx, cy - 4.0f}, {pcx, cy + 4.0f}, plusCol, 1.7f);
}

void drawMicroSdIcon(nxui::Renderer& r, float cx, float cy, const nxui::Color& col, const nxui::Color& cutoutCol) {
    const float w = 14.f;
    const float h = 18.f;
    const float x0 = cx - w * 0.5f;
    const float y0 = cy - h * 0.5f;

    // Main card body + clipped top-right corner
    r.drawRoundedRect({x0, y0, w, h}, col, 2.2f);
    r.drawTriangle({x0 + w - 4.5f, y0 - 0.5f},
                   {x0 + w + 0.5f, y0 - 0.5f},
                   {x0 + w + 0.5f, y0 + 4.5f},
                   cutoutCol);
    // Side notch on right edge
    r.drawRect({x0 + w - 2.0f, y0 + 8.0f, 2.5f, 3.0f}, cutoutCol);
    // 3 tiny top contact slits
    for (int i = 0; i < 3; ++i) {
        r.drawRect({x0 + 2.4f + i * 2.6f, y0 + 2.0f, 1.3f, 4.0f}, cutoutCol);
    }
}

void drawUsbIcon(nxui::Renderer& r, float cx, float cy, const nxui::Color& col) {
    // Bottom circle + central vertical shaft + top arrowhead
    r.drawCircle({cx, cy + 7.2f}, 2.4f, col, 16);
    r.drawLine({cx, cy + 6.0f}, {cx, cy - 6.6f}, col, 1.8f);
    r.drawTriangle({cx, cy - 10.2f}, {cx - 3.0f, cy - 5.8f}, {cx + 3.0f, cy - 5.8f}, col);

    // Left branch -> small circle
    r.drawLine({cx, cy + 3.0f}, {cx - 5.0f, cy - 0.2f}, col, 1.6f);
    r.drawLine({cx - 5.0f, cy - 0.2f}, {cx - 5.0f, cy - 3.6f}, col, 1.6f);
    r.drawCircle({cx - 5.0f, cy - 4.2f}, 1.7f, col, 14);

    // Right branch -> small square
    r.drawLine({cx, cy + 1.4f}, {cx + 5.0f, cy - 1.8f}, col, 1.6f);
    r.drawLine({cx + 5.0f, cy - 1.8f}, {cx + 5.0f, cy - 4.6f}, col, 1.6f);
    r.drawRoundedRect({cx + 3.3f, cy - 7.0f, 3.4f, 3.4f}, col, 0.5f);
}

void drawStorageCard(nxui::Renderer& r, nxui::Font* subFont, const cards::XciStorageSummary& st, float alpha) {
    const nxui::Rect card{kCardX, kCardY, kCardW, kCardH};
    const nxui::Color cardBg(0.052f, 0.074f, 0.110f, 0.96f * alpha);
    r.drawRoundedRect(card, cardBg, kCardR);
    r.drawRoundedRectOutline(card, nxui::Color(0.24f, 0.38f, 0.52f, 0.78f * alpha), kCardR, 1.3f);

    const float rowH = kCardH * 0.5f;
    r.drawLine({kCardX + 12.f, kCardY + rowH}, {kCardX + kCardW - 12.f, kCardY + rowH},
               nxui::Color(0.18f, 0.27f, 0.38f, 0.55f * alpha), 1.f);

    const float iconCx   = kCardX + 24.f;
    const float contentX = kCardX + 44.f;
    const float barW     = kCardW - 58.f;
    const float barH     = 7.0f;
    const float barR     = barH * 0.5f;

    const nxui::Color iconOn(0.20f, 0.78f, 1.0f, alpha);
    const nxui::Color iconOff(0.40f, 0.46f, 0.54f, 0.85f * alpha);
    const nxui::Color textOn(0.88f, 0.93f, 0.98f, 0.96f * alpha);
    const nxui::Color textOff(0.50f, 0.56f, 0.64f, 0.90f * alpha);
    const nxui::Color trackOn(0.13f, 0.18f, 0.25f, 0.95f * alpha);
    const nxui::Color trackOff(0.11f, 0.14f, 0.19f, 0.85f * alpha);
    const nxui::Color fillCol(0.18f, 0.78f, 1.0f, alpha);
    const nxui::Color glowCol(0.14f, 0.74f, 1.0f, 0.28f * alpha);

    // Row 1: microSD
    {
        const float ry = kCardY;
        const bool sdConn = st.sdConnected;
        const bool sdOk = sdConn && st.sdHasSpace && st.sdTotalBytes > 0;
        const std::uint64_t sdUsed = st.sdUsedBytes > 0 ? st.sdUsedBytes
            : (st.sdTotalBytes > st.sdFreeBytes ? st.sdTotalBytes - st.sdFreeBytes : 0ULL);
        const float sdRatio = sdOk
            ? std::clamp(st.sdUsedRatio > 0.f ? st.sdUsedRatio
                                              : static_cast<float>(static_cast<double>(sdUsed) /
                                                                   static_cast<double>(st.sdTotalBytes)),
                         0.f, 1.f)
            : 0.f;

        drawMicroSdIcon(r, iconCx, ry + rowH * 0.5f, sdConn ? iconOn : iconOff, cardBg);

        if (subFont) {
            const std::string lbl = formatStorageRowLabel("microSD", sdConn, st.sdHasSpace, sdUsed, st.sdTotalBytes);
            r.drawText(lbl, {contentX, ry + 6.f}, subFont, sdConn ? textOn : textOff, 0.72f);
        }

        const float by = ry + 27.f;
        r.drawRoundedRect({contentX, by, barW, barH}, sdConn ? trackOn : trackOff, barR);
        if (sdOk && sdRatio > 0.002f) {
            const float fw = std::clamp(barW * sdRatio, barH, barW);
            r.drawRoundedRect({contentX - 1.5f, by - 1.5f, fw + 3.f, barH + 3.f}, glowCol, barR + 1.5f);
            r.drawRoundedRect({contentX, by, fw, barH}, fillCol, barR);
        }
    }

    // Row 2: USB
    {
        const float ry = kCardY + rowH;
        const bool usbConn = st.usbConnected;
        const bool usbOk = usbConn && st.usbHasSpace && st.usbTotalBytes > 0;
        const std::uint64_t usbUsed = st.usbUsedBytes > 0 ? st.usbUsedBytes
            : (st.usbTotalBytes > st.usbFreeBytes ? st.usbTotalBytes - st.usbFreeBytes : 0ULL);
        const float usbRatio = usbOk
            ? std::clamp(st.usbUsedRatio > 0.f ? st.usbUsedRatio
                                               : static_cast<float>(static_cast<double>(usbUsed) /
                                                                    static_cast<double>(st.usbTotalBytes)),
                         0.f, 1.f)
            : 0.f;

        drawUsbIcon(r, iconCx, ry + rowH * 0.5f, usbConn ? iconOn : iconOff);

        if (subFont) {
            const std::string lbl = formatStorageRowLabel("USB", usbConn, st.usbHasSpace, usbUsed, st.usbTotalBytes);
            r.drawText(lbl, {contentX, ry + 6.f}, subFont, usbConn ? textOn : textOff, 0.72f);
        }

        const float by = ry + 27.f;
        r.drawRoundedRect({contentX, by, barW, barH}, usbConn ? trackOn : trackOff, barR);
        if (usbOk && usbRatio > 0.002f) {
            const float fw = std::clamp(barW * usbRatio, barH, barW);
            r.drawRoundedRect({contentX - 1.5f, by - 1.5f, fw + 3.f, barH + 3.f}, glowCol, barR + 1.5f);
            r.drawRoundedRect({contentX, by, fw, barH}, fillCol, barR);
        }
    }
}

void drawSevenSegBarH(nxui::Renderer& r, float x0, float yMid, float len, float thick, const nxui::Color& col) {
    const float ht = thick * 0.5f;
    const float bev = std::min(ht, len * 0.35f);
    if (len > bev * 2.f) {
        r.drawRect({x0 + bev, yMid - ht, len - bev * 2.f, thick}, col);
    }
    r.drawTriangle({x0, yMid}, {x0 + bev, yMid - ht}, {x0 + bev, yMid + ht}, col);
    r.drawTriangle({x0 + len, yMid}, {x0 + len - bev, yMid - ht}, {x0 + len - bev, yMid + ht}, col);
}

void drawSevenSegBarV(nxui::Renderer& r, float xMid, float y0, float len, float thick, const nxui::Color& col) {
    const float ht = thick * 0.5f;
    const float bev = std::min(ht, len * 0.35f);
    if (len > bev * 2.f) {
        r.drawRect({xMid - ht, y0 + bev, thick, len - bev * 2.f}, col);
    }
    r.drawTriangle({xMid, y0}, {xMid - ht, y0 + bev}, {xMid + ht, y0 + bev}, col);
    r.drawTriangle({xMid, y0 + len}, {xMid - ht, y0 + len - bev}, {xMid + ht, y0 + len - bev}, col);
}

void drawSevenSegDigit(nxui::Renderer& r, float x, float y, float w, float h, float thick,
                       int digit, const nxui::Color& colOn, const nxui::Color& colOff) {
    // Bits: 0=A(top), 1=B(top-R), 2=C(bot-R), 3=D(bot), 4=E(bot-L), 5=F(top-L), 6=G(mid)
    static constexpr std::uint8_t kSegLut[10] = {
        0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
    };
    const std::uint8_t mask = (digit >= 0 && digit <= 9) ? kSegLut[digit] : 0;
    const float gap = thick * 0.34f;
    const float hLen = w - thick - gap * 2.f;
    const float vLen = (h - thick) * 0.5f - gap * 2.f;
    const float hx = x + thick * 0.5f + gap;
    const float midY = y + h * 0.5f;
    const float leftX = x + thick * 0.5f;
    const float rightX = x + w - thick * 0.5f;

    drawSevenSegBarH(r, hx, y + thick * 0.5f,     hLen, thick, (mask & 0x01u) ? colOn : colOff);
    drawSevenSegBarV(r, rightX, y + thick * 0.5f + gap, vLen, thick, (mask & 0x02u) ? colOn : colOff);
    drawSevenSegBarV(r, rightX, midY + gap,       vLen, thick, (mask & 0x04u) ? colOn : colOff);
    drawSevenSegBarH(r, hx, y + h - thick * 0.5f, hLen, thick, (mask & 0x08u) ? colOn : colOff);
    drawSevenSegBarV(r, leftX,  midY + gap,       vLen, thick, (mask & 0x10u) ? colOn : colOff);
    drawSevenSegBarV(r, leftX,  y + thick * 0.5f + gap, vLen, thick, (mask & 0x20u) ? colOn : colOff);
    drawSevenSegBarH(r, hx, midY,                 hLen, thick, (mask & 0x40u) ? colOn : colOff);
}

void drawWifiArc(nxui::Renderer& r, float cx, float cy, float radius, float thickness, const nxui::Color& col) {
    constexpr int kSegs = 10;
    constexpr float kDegToRad = 3.14159265f / 180.f;
    constexpr float kStart = -135.f * kDegToRad;
    constexpr float kEnd   = -45.f * kDegToRad;
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = kStart + (kEnd - kStart) * (static_cast<float>(i) / kSegs);
        const float a1 = kStart + (kEnd - kStart) * (static_cast<float>(i + 1) / kSegs);
        r.drawLine({cx + std::cos(a0) * radius, cy + std::sin(a0) * radius},
                   {cx + std::cos(a1) * radius, cy + std::sin(a1) * radius},
                   col, thickness);
    }
}

void drawNetworkIcon(nxui::Renderer& r, float cx, float cy,
                     const TopCategoryBar::SystemStatus& sys, float alpha) {
    const nxui::Color whiteOn(0.95f, 0.97f, 1.0f, 0.96f * alpha);
    const nxui::Color whiteDim(0.95f, 0.97f, 1.0f, 0.24f * alpha);

    if (sys.airplaneMode) {
        // Minimalist white airplane silhouette
        r.drawLine({cx - 8.f, cy}, {cx + 8.f, cy}, whiteOn, 2.2f);
        r.drawTriangle({cx + 2.5f, cy}, {cx - 2.5f, cy - 7.5f}, {cx - 0.5f, cy}, whiteOn);
        r.drawTriangle({cx + 2.5f, cy}, {cx - 2.5f, cy + 7.5f}, {cx - 0.5f, cy}, whiteOn);
        r.drawTriangle({cx - 5.5f, cy}, {cx - 8.0f, cy - 3.6f}, {cx - 7.0f, cy}, whiteOn);
        r.drawTriangle({cx - 5.5f, cy}, {cx - 8.0f, cy + 3.6f}, {cx - 7.0f, cy}, whiteOn);
        return;
    }

    if (sys.wifiConnected && sys.isEthernet) {
        // Minimalist white wired/LAN icon
        r.drawRoundedRectOutline({cx - 7.f, cy - 6.f, 14.f, 9.5f}, whiteOn, 2.f, 1.6f);
        r.drawLine({cx, cy + 3.5f}, {cx, cy + 7.f}, whiteOn, 1.8f);
        r.drawLine({cx - 5.5f, cy + 7.f}, {cx + 5.5f, cy + 7.f}, whiteOn, 1.8f);
        return;
    }

    const float originY = cy + 6.5f;
    static constexpr float kRadii[3] = {5.5f, 9.2f, 13.0f};
    if (sys.wifiConnected) {
        const int activeBars = std::clamp(sys.wifiStrength, 1, 3);
        r.drawCircle({cx, originY}, 1.7f, whiteOn, 12);
        for (int i = 0; i < 3; ++i) {
            drawWifiArc(r, cx, originY, kRadii[i], 1.7f, (i < activeBars) ? whiteOn : whiteDim);
        }
    } else {
        const nxui::Color dimOff(0.95f, 0.97f, 1.0f, 0.30f * alpha);
        r.drawCircle({cx, originY}, 1.7f, dimOff, 12);
        for (int i = 0; i < 3; ++i) {
            drawWifiArc(r, cx, originY, kRadii[i], 1.6f, dimOff);
        }
        r.drawLine({cx - 7.5f, cy + 6.5f}, {cx + 7.5f, cy - 6.5f}, whiteOn, 1.7f);
    }
}

void drawBatteryIcon(nxui::Renderer& r, float x0, float cy, int percent, bool charging, float alpha) {
    constexpr float bw = 24.f;
    constexpr float bh = 13.f;
    const float y0 = cy - bh * 0.5f;
    const nxui::Color borderCol(0.95f, 0.97f, 1.0f, 0.94f * alpha);

    r.drawRoundedRectOutline({x0, y0, bw, bh}, borderCol, 2.6f, 1.5f);
    r.drawRoundedRect({x0 + bw + 0.5f, cy - 2.8f, 2.4f, 5.6f}, borderCol, 1.0f);

    if (percent >= 0) {
        const float frac = std::clamp(static_cast<float>(percent) / 100.f, 0.f, 1.f);
        const float maxInnerW = bw - 5.f;
        const float fw = maxInnerW * frac;
        if (fw >= 1.f) {
            nxui::Color fillCol(0.96f, 0.98f, 1.0f, 0.96f * alpha);
            if (charging) {
                fillCol = nxui::Color(0.36f, 0.95f, 0.60f, 0.98f * alpha);
            } else if (percent <= 15) {
                fillCol = nxui::Color(0.98f, 0.34f, 0.34f, 0.98f * alpha);
            }
            r.drawRoundedRect({x0 + 2.5f, cy - 4.0f, fw, 8.0f}, fillCol, 1.2f);
        }
    }

    if (charging) {
        // Minimalist crisp charging bolt centered across the battery
        const float bx = x0 + bw * 0.5f;
        const nxui::Color boltCol(1.0f, 1.0f, 1.0f, alpha);
        const nxui::Color boltEdge(0.05f, 0.10f, 0.14f, 0.75f * alpha);
        r.drawLine({bx + 1.5f, cy - 5.5f}, {bx - 2.2f, cy + 0.4f}, boltEdge, 2.8f);
        r.drawLine({bx - 2.2f, cy + 0.4f}, {bx + 1.8f, cy + 0.4f}, boltEdge, 2.8f);
        r.drawLine({bx + 1.8f, cy + 0.4f}, {bx - 1.5f, cy + 5.5f}, boltEdge, 2.8f);

        r.drawLine({bx + 1.5f, cy - 5.5f}, {bx - 2.2f, cy + 0.4f}, boltCol, 1.6f);
        r.drawLine({bx - 2.2f, cy + 0.4f}, {bx + 1.8f, cy + 0.4f}, boltCol, 1.6f);
        r.drawLine({bx + 1.8f, cy + 0.4f}, {bx - 1.5f, cy + 5.5f}, boltCol, 1.6f);
    }
}

void drawClockAndDate(nxui::Renderer& r, nxui::Font* subFont,
                      const TopCategoryBar::ClockState& clk,
                      const TopCategoryBar::SystemStatus& sys, float alpha) {
    if (!clk.valid) return;

    const float rightEdge = kCardX + kCardW - 4.f; // Aligned cleanly with right edge of storage card
    const float clockY = kCardY + kCardH + 16.f;   // 114 px

    // Compact 7-segment digits + AM/PM
    const float dw = 16.5f;
    const float dh = 28.f;
    const float thick = 3.2f;
    const float dgap = 5.5f;
    const float cgap = 10.f;
    const float digitsW = dw * 4.f + dgap * 2.f + cgap;

    const char* ampm = clk.isPm ? "PM" : "AM";
    const float ampmScale = 0.78f;
    const nxui::Vec2 ampmSz = subFont ? subFont->measure(ampm) : nxui::Vec2{26.f, 16.f};
    const float ampmW = ampmSz.x * ampmScale;
    const float ampmGap = 7.f;

    const float digitsX = rightEdge - ampmW - ampmGap - digitsW;
    const float clockCy = clockY + dh * 0.5f;

    // Minimalist white Network + Battery % + Battery icon aligned horizontally to the left of the clock
    if (sys.valid) {
        float cursorX = digitsX - 14.f;
        if (sys.batteryPercent >= 0) {
            constexpr float kBatTotalW = 26.5f;
            const float batX = cursorX - kBatTotalW;
            drawBatteryIcon(r, batX, clockCy, sys.batteryPercent, sys.charging, alpha);
            cursorX = batX - 7.f;

            if (subFont) {
                char pctBuf[16]{};
                std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", std::clamp(sys.batteryPercent, 0, 100));
                constexpr float pctScale = 0.74f;
                const nxui::Vec2 psz = subFont->measure(pctBuf);
                const float pctW = psz.x * pctScale;
                const float pctX = cursorX - pctW;
                const float pctY = clockCy - psz.y * pctScale * 0.5f;
                r.drawText(pctBuf, {pctX, pctY}, subFont,
                           nxui::Color(0.95f, 0.97f, 1.0f, 0.95f * alpha), pctScale);
                cursorX = pctX - 13.f;
            }
        }
        drawNetworkIcon(r, cursorX - 9.f, clockCy, sys, alpha);
    }

    const nxui::Color segOn(0.40f, 0.84f, 0.98f, 0.98f * alpha);
    const nxui::Color segOff(0.11f, 0.21f, 0.28f, 0.44f * alpha);
    const nxui::Color colonCol = ((clk.second & 1) == 0)
        ? segOn
        : nxui::Color(0.20f, 0.42f, 0.52f, 0.55f * alpha);

    const int h1 = (clk.hour12 / 10) % 10;
    const int h2 = clk.hour12 % 10;
    const int m1 = (clk.minute / 10) % 10;
    const int m2 = clk.minute % 10;

    drawSevenSegDigit(r, digitsX,             clockY, dw, dh, thick, h1, segOn, segOff);
    drawSevenSegDigit(r, digitsX + dw + dgap, clockY, dw, dh, thick, h2, segOn, segOff);

    const float colonCx = digitsX + dw * 2.f + dgap + cgap * 0.5f;
    const float dotSz = 3.4f;
    r.drawRoundedRect({colonCx - dotSz * 0.5f, clockY + dh * 0.28f - dotSz * 0.5f, dotSz, dotSz}, colonCol, 0.8f);
    r.drawRoundedRect({colonCx - dotSz * 0.5f, clockY + dh * 0.72f - dotSz * 0.5f, dotSz, dotSz}, colonCol, 0.8f);

    const float mx0 = digitsX + dw * 2.f + dgap + cgap;
    drawSevenSegDigit(r, mx0,             clockY, dw, dh, thick, m1, segOn, segOff);
    drawSevenSegDigit(r, mx0 + dw + dgap, clockY, dw, dh, thick, m2, segOn, segOff);

    if (subFont) {
        const float ampmX = rightEdge - ampmW;
        const float ampmY = clockY + dh - ampmSz.y * ampmScale + 1.f;
        r.drawText(ampm, {ampmX, ampmY}, subFont, nxui::Color(0.46f, 0.84f, 0.98f, 0.95f * alpha), ampmScale);

        if (!clk.spanishDate.empty()) {
            const float dateScale = 0.72f;
            const nxui::Vec2 dsz = subFont->measure(clk.spanishDate);
            const float dateX = rightEdge - dsz.x * dateScale;
            const float dateY = clockY + dh + 7.f;
            r.drawText(clk.spanishDate, {dateX, dateY}, subFont,
                       nxui::Color(0.66f, 0.70f, 0.76f, 0.92f * alpha), dateScale);
        }
    }
}

void drawDriveIcon(nxui::Renderer& r, float x0, float cy, float alpha) {
    // Compact white drive/storage icon inside the cyan size capsule (matches reference & XCI Loader NX)
    const float dy0 = cy - 5.2f;
    const nxui::Color lid(0.86f, 0.97f, 1.0f, 0.92f * alpha);
    const nxui::Color body(1.0f, 1.0f, 1.0f, alpha);
    const nxui::Color led(0.08f, 0.66f, 0.96f, alpha);

    r.drawRoundedRect({x0 + 1.5f, dy0, 12.f, 3.8f}, lid, 1.4f);
    r.drawRoundedRect({x0, dy0 + 3.4f, 15.f, 7.2f}, body, 2.0f);
    r.drawCircle({x0 + 11.4f, dy0 + 7.0f}, 1.3f, led, 12);
}

void drawWarningTriangleIcon(nxui::Renderer& r, float cx, float cy, const nxui::Color& triCol, float alpha) {
    const float tTop = cy - 6.4f;
    const float tBot = cy + 5.8f;
    const float hw = 7.2f;
    r.drawTriangle({cx, tTop}, {cx - hw, tBot}, {cx + hw, tBot}, triCol);
    const nxui::Color white(1.f, 1.f, 1.f, alpha);
    r.drawLine({cx, cy - 2.4f}, {cx, cy + 1.4f}, white, 1.8f);
    r.drawCircle({cx, cy + 3.7f}, 1.05f, white, 10);
}

void drawUpRightArrow(nxui::Renderer& r, float x0, float cy, float w, const nxui::Color& col) {
    const float ax0 = x0 + 1.f;
    const float ay0 = cy + 4.2f;
    const float ax1 = x0 + w - 1.f;
    const float ay1 = cy - 4.2f;
    r.drawLine({ax0, ay0}, {ax1, ay1}, col, 1.8f);
    r.drawLine({ax1, ay1}, {ax1 - 4.6f, ay1}, col, 1.8f);
    r.drawLine({ax1, ay1}, {ax1, ay1 + 4.6f}, col, 1.8f);
}

void drawCheckmarkIcon(nxui::Renderer& r, float cx, float cy, const nxui::Color& col) {
    r.drawLine({cx - 4.6f, cy + 0.4f}, {cx - 1.2f, cy + 3.9f}, col, 2.0f);
    r.drawLine({cx - 1.2f, cy + 3.9f}, {cx + 4.8f, cy - 3.8f}, col, 2.0f);
}

inline float lerpVal(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float smoothRange(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

void drawHeroActionButton(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                          float x, float y, const std::string& label,
                          bool pressed, float alpha, nxui::Rect& outRect) {
    if (alpha <= 0.01f || label.empty()) {
        outRect = {};
        return;
    }
    nxui::Font* textFont = tabFont ? tabFont : subFont;
    const float textScale = tabFont ? 0.88f : 0.96f;
    const nxui::Vec2 tsz = textFont ? textFont->measure(label) : nxui::Vec2{76.f, 20.f};
    const float textW = tsz.x * textScale;

    constexpr float kBtnH   = 46.f;
    constexpr float kBtnR   = kBtnH * 0.5f;
    constexpr float kPadL   = 11.f;
    constexpr float kBadgeD = 26.f;
    constexpr float kGap1   = 13.f;
    constexpr float kGap2   = 18.f;
    constexpr float kChevW  = 8.f;
    constexpr float kPadR   = 18.f;

    const float btnW = std::max(182.f, kPadL + kBadgeD + kGap1 + textW + kGap2 + kChevW + kPadR);
    const nxui::Rect pill{x, y, btnW, kBtnH};
    outRect = pill;

    const float cy = y + kBtnH * 0.5f;
    const nxui::Color glowOuter(0.10f, 0.72f, 1.0f, (pressed ? 0.34f : 0.20f) * alpha);
    const nxui::Color glowInner(0.22f, 0.84f, 1.0f, (pressed ? 0.44f : 0.28f) * alpha);
    const nxui::Color bgCol = pressed
        ? nxui::Color(0.11f, 0.44f, 0.68f, 0.96f * alpha)
        : nxui::Color(0.035f, 0.062f, 0.110f, 0.84f * alpha);
    const nxui::Color borderCol = pressed
        ? nxui::Color(0.68f, 0.96f, 1.0f, 0.98f * alpha)
        : nxui::Color(0.26f, 0.80f, 1.0f, 0.94f * alpha);

    r.drawRoundedRect({pill.x - 5.f, pill.y - 5.f, pill.width + 10.f, pill.height + 10.f}, glowOuter, kBtnR + 5.f);
    r.drawRoundedRect({pill.x - 2.f, pill.y - 2.f, pill.width + 4.f, pill.height + 4.f}, glowInner, kBtnR + 2.f);
    r.drawRoundedRect(pill, bgCol, kBtnR);
    r.drawRoundedRectOutline(pill, borderCol, kBtnR, pressed ? 2.2f : 1.9f);

    // Crisp white circular (A) controller button badge
    const float badgeCx = x + kPadL + kBadgeD * 0.5f;
    r.drawCircle({badgeCx, cy}, kBadgeD * 0.5f, nxui::Color(0.96f, 0.98f, 1.0f, alpha), 24);
    if (textFont) {
        const float aScale = tabFont ? 0.74f : 0.80f;
        const nxui::Vec2 asz = textFont->measure("A");
        r.drawText("A", {badgeCx - asz.x * aScale * 0.5f, cy - asz.y * aScale * 0.5f},
                   textFont, nxui::Color(0.05f, 0.08f, 0.14f, alpha), aScale);

        const float tx = x + kPadL + kBadgeD + kGap1;
        const float ty = cy - tsz.y * textScale * 0.5f;
        r.drawText(label, {tx, ty}, textFont, nxui::Color(0.98f, 0.99f, 1.0f, alpha), textScale);
    }

    // Minimalist right chevron ">"
    const float chevX = x + btnW - kPadR - kChevW * 0.5f;
    const nxui::Color chevCol(0.76f, 0.92f, 1.0f, 0.94f * alpha);
    r.drawLine({chevX - 3.5f, cy - 6.0f}, {chevX + 3.5f, cy}, chevCol, 2.0f);
    r.drawLine({chevX - 3.5f, cy + 6.0f}, {chevX + 3.5f, cy}, chevCol, 2.0f);
    r.drawCircle({chevX + 3.5f, cy}, 1.0f, chevCol, 8);
}

void drawFocusedMetaBadges(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* subFont,
                           const TopCategoryBar::FocusedMeta& meta, float nowSec,
                           float alpha, float heroAlignT, float& outBottomY) {
    constexpr float kHeroX = 52.f;
    const float pillH = 30.f;
    const float pillR = pillH * 0.5f;
    const float pillY = lerpVal(150.f, 236.f, heroAlignT);
    const float pillCy = pillY + pillH * 0.5f;
    const float gap = 12.f;
    const float textScale = 0.78f;
    outBottomY = pillY;
    if (!subFont) return;

    // Transient status pill (e.g. "Montando cartucho virtual...") replaces metadata row while busy
    if (!meta.statusNote.empty()) {
        const nxui::Vec2 ssz = subFont->measure(meta.statusNote);
        const float w = ssz.x * textScale + 32.f;
        const float x = lerpVal((1280.f - w) * 0.5f, kHeroX, heroAlignT);
        const nxui::Rect pill{x, pillY, w, pillH};
        r.drawRoundedRect(pill, nxui::Color(0.06f, 0.14f, 0.22f, 0.94f * alpha), pillR);
        r.drawRoundedRectOutline(pill, nxui::Color(0.24f, 0.76f, 1.0f, 0.85f * alpha), pillR, 1.4f);
        r.drawText(meta.statusNote,
                   {x + (w - ssz.x * textScale) * 0.5f, pillY + (pillH - ssz.y * textScale) * 0.5f},
                   subFont, nxui::Color(0.74f, 0.93f, 1.0f, alpha), textScale);
        outBottomY = pillY + pillH;
        return;
    }

    const bool showVer = !meta.versionTag.empty();
    const bool hasUpdAlert = showVer && meta.hasAvailableUpdate && !meta.latestVersionTag.empty();
    const bool showDlc = meta.hasDlc;
    const bool showSize = (meta.sizeBytes > 0);
    const bool showRunning = meta.isRunning;
    const bool showMountedHero = meta.isMounted && (heroAlignT > 0.05f);
    const bool showNextendo = meta.hasNextendo && meta.nextendoPlayers >= 0;

    if (!showVer && !showDlc && !showSize && !showRunning && !showMountedHero && !showNextendo) return;

    // 1. Measure Update / Version badge
    std::string updLabel;
    float updW = 0.f;
    float updTextW = 0.f;
    float latestTextW = 0.f;
    constexpr float kWarnIcoW = 15.f;
    constexpr float kWarnGap  = 7.f;
    constexpr float kArrW     = 10.f;
    constexpr float kArrGap   = 6.f;
    nxui::Font* boldFont = tabFont ? tabFont : subFont;
    const float boldScale = tabFont ? 0.68f : 0.80f;

    if (showVer) {
        updLabel = meta.useUpdatePrefix ? ("Update " + meta.versionTag) : meta.versionTag;
        updTextW = subFont->measure(updLabel).x * textScale;
        if (hasUpdAlert) {
            latestTextW = boldFont->measure(meta.latestVersionTag).x * boldScale;
            const float innerW = kWarnIcoW + kWarnGap + updTextW + kArrGap + kArrW + kArrGap + latestTextW;
            updW = std::clamp(innerW + 28.f, 176.f, 380.f);
        } else {
            updW = std::clamp(updTextW + 30.f, 108.f, 240.f);
        }
    }

    // 1b. Measure DLC ✓ badge (only if file contains DLC)
    float dlcW = 0.f;
    float dlcTextW = 0.f;
    constexpr float kCkGap = 6.f;
    constexpr float kCkW   = 10.5f;
    if (showDlc) {
        dlcTextW = boldFont->measure("DLC").x * boldScale;
        dlcW = dlcTextW + kCkGap + kCkW + 26.f;
    }

    // 2. Measure Size badge
    std::string sizeLabel;
    float sizeW = 0.f;
    float sizeTextW = 0.f;
    constexpr float kDriveIcoW = 15.f;
    constexpr float kDriveGap  = 7.f;
    if (showSize) {
        sizeLabel = formatPillSize(meta.sizeBytes);
        sizeTextW = boldFont->measure(sizeLabel).x * boldScale;
        sizeW = kDriveIcoW + kDriveGap + sizeTextW + 28.f;
    }

    // 3. Measure Running badge (InstalledApps when app is currently open)
    const std::string runLabel = "En ejecución";
    float runW = 0.f;
    float runTextW = 0.f;
    constexpr float kDotR = 4.5f;
    constexpr float kDotGap = 8.f;
    if (showRunning) {
        runTextW = subFont->measure(runLabel).x * textScale;
        runW = kDotR * 2.f + kDotGap + runTextW + 28.f;
    }

    // 3b. Measure Mounted badge (shown inline in hero layouts where recessed slot is hidden)
    const std::string mntLabel = "Insertado";
    float mntW = 0.f;
    float mntTextW = 0.f;
    if (showMountedHero) {
        mntTextW = subFont->measure(mntLabel).x * textScale;
        mntW = kDotR * 2.f + kDotGap + mntTextW + 26.f;
    }

    float totalW = 0.f;
    int count = 0;
    if (showVer)         { totalW += updW;  ++count; }
    if (showDlc)         { totalW += dlcW;  ++count; }
    if (showSize)        { totalW += sizeW; ++count; }
    if (showRunning)     { totalW += runW;  ++count; }
    if (showMountedHero) { totalW += mntW;  ++count; }
    if (count > 1) totalW += gap * static_cast<float>(count - 1);

    float curX = lerpVal((1280.f - totalW) * 0.5f, kHeroX, heroAlignT);
    const float pulse = 0.88f + 0.12f * std::sin(nowSec * 3.0f);
    if (count > 0) outBottomY = pillY + pillH;

    // Draw Badge 1: Update / Version (or Amber Update-Available warning just like XCI Loader NX)
    if (showVer) {
        const nxui::Rect pill{curX, pillY, updW, pillH};
        if (hasUpdAlert) {
            r.drawRoundedRect({pill.x - 4.f, pill.y - 4.f, pill.width + 8.f, pill.height + 8.f},
                              nxui::Color(0.98f, 0.68f, 0.19f, 0.22f * pulse * alpha), pillR + 4.f);
            r.drawRoundedRect(pill, nxui::Color(0.24f, 0.17f, 0.08f, 0.96f * alpha), pillR);
            r.drawRoundedRectOutline(pill, nxui::Color(0.97f, 0.71f, 0.27f, 0.92f * alpha), pillR, 1.5f);

            const float innerW = kWarnIcoW + kWarnGap + updTextW + kArrGap + kArrW + kArrGap + latestTextW;
            float x = curX + (updW - innerW) * 0.5f;

            drawWarningTriangleIcon(r, x + kWarnIcoW * 0.5f, pillCy,
                                    nxui::Color(1.0f, 0.73f, 0.23f, alpha), alpha);
            x += kWarnIcoW + kWarnGap;

            const nxui::Vec2 usz = subFont->measure(updLabel);
            r.drawText(updLabel, {x, pillY + (pillH - usz.y * textScale) * 0.5f},
                       subFont, nxui::Color(1.0f, 0.91f, 0.73f, alpha), textScale);
            x += updTextW + kArrGap;

            const nxui::Color goldCol(1.0f, 0.78f, 0.35f, alpha);
            drawUpRightArrow(r, x, pillCy, kArrW, goldCol);
            x += kArrW + kArrGap;

            const nxui::Vec2 lsz = boldFont->measure(meta.latestVersionTag);
            r.drawText(meta.latestVersionTag, {x, pillY + (pillH - lsz.y * boldScale) * 0.5f},
                       boldFont, goldCol, boldScale);
        } else {
            r.drawRoundedRect(pill, nxui::Color(0.085f, 0.105f, 0.145f, 0.96f * alpha), pillR);
            r.drawRoundedRectOutline(pill, nxui::Color(0.38f, 0.44f, 0.54f, 0.78f * alpha), pillR, 1.4f);

            const nxui::Vec2 usz = subFont->measure(updLabel);
            r.drawText(updLabel,
                       {curX + (updW - usz.x * textScale) * 0.5f, pillY + (pillH - usz.y * textScale) * 0.5f},
                       subFont, nxui::Color(0.86f, 0.90f, 0.95f, alpha), textScale);
        }
        curX += updW + gap;
    }

    // Draw Badge 1b: Conditional "DLC ✓" pill (right between Update and Size badges)
    if (showDlc) {
        const nxui::Rect pill{curX, pillY, dlcW, pillH};
        r.drawRoundedRect({pill.x - 4.0f, pill.y - 4.0f, pill.width + 8.f, pill.height + 8.f},
                          nxui::Color(0.09f, 0.80f, 1.0f, 0.22f * pulse * alpha), pillR + 4.0f);
        r.drawRoundedRect(pill, nxui::Color(0.08f, 0.72f, 1.0f, 0.98f * alpha), pillR);
        r.drawRoundedRectOutline(pill, nxui::Color(0.66f, 0.95f, 1.0f, 0.95f * alpha), pillR, 1.5f);

        const float innerW = dlcTextW + kCkGap + kCkW;
        const float x0 = curX + (dlcW - innerW) * 0.5f;
        const nxui::Vec2 dsz = boldFont->measure("DLC");
        r.drawText("DLC", {x0, pillY + (pillH - dsz.y * boldScale) * 0.5f},
                   boldFont, nxui::Color(1.0f, 1.0f, 1.0f, alpha), boldScale);
        drawCheckmarkIcon(r, x0 + dlcTextW + kCkGap + kCkW * 0.5f, pillCy,
                          nxui::Color(1.0f, 1.0f, 1.0f, alpha));
        curX += dlcW + gap;
    }

    // Draw Badge 2: Glowing cyan-blue size capsule with storage drive icon
    if (showSize) {
        const nxui::Rect pill{curX, pillY, sizeW, pillH};
        r.drawRoundedRect({pill.x - 4.5f, pill.y - 4.5f, pill.width + 9.f, pill.height + 9.f},
                          nxui::Color(0.10f, 0.76f, 1.0f, 0.22f * pulse * alpha), pillR + 4.5f);
        r.drawRoundedRect({pill.x - 1.5f, pill.y - 1.5f, pill.width + 3.f, pill.height + 3.f},
                          nxui::Color(0.24f, 0.85f, 1.0f, 0.34f * pulse * alpha), pillR + 1.5f);
        r.drawRoundedRect(pill, nxui::Color(0.11f, 0.67f, 0.98f, 0.98f * alpha), pillR);
        r.drawRoundedRectOutline(pill, nxui::Color(0.64f, 0.94f, 1.0f, 0.95f * alpha), pillR, 1.5f);

        const float innerW = kDriveIcoW + kDriveGap + sizeTextW;
        const float x0 = curX + (sizeW - innerW) * 0.5f;
        drawDriveIcon(r, x0, pillCy, alpha);

        const nxui::Vec2 ssz = boldFont->measure(sizeLabel);
        r.drawText(sizeLabel,
                   {x0 + kDriveIcoW + kDriveGap, pillY + (pillH - ssz.y * boldScale) * 0.5f},
                   boldFont, nxui::Color(1.0f, 1.0f, 1.0f, alpha), boldScale);
        curX += sizeW + gap;
    }

    // Draw Badge 3 (only if an installed app is currently running)
    if (showRunning) {
        const nxui::Rect pill{curX, pillY, runW, pillH};
        r.drawRoundedRect({pill.x - 3.5f, pill.y - 3.5f, pill.width + 7.f, pill.height + 7.f},
                          nxui::Color(0.12f, 0.88f, 0.48f, 0.20f * alpha), pillR + 3.5f);
        r.drawRoundedRect(pill, nxui::Color(0.06f, 0.24f, 0.14f, 0.95f * alpha), pillR);
        r.drawRoundedRectOutline(pill, nxui::Color(0.24f, 0.98f, 0.58f, 0.92f * alpha), pillR, 1.5f);

        const float innerW = kDotR * 2.f + kDotGap + runTextW;
        const float x0 = curX + (runW - innerW) * 0.5f;
        r.drawCircle({x0 + kDotR, pillCy}, kDotR + 2.5f, nxui::Color(0.24f, 1.0f, 0.58f, 0.28f * alpha), 16);
        r.drawCircle({x0 + kDotR, pillCy}, kDotR, nxui::Color(0.30f, 1.0f, 0.62f, alpha), 16);

        const nxui::Vec2 rsz = subFont->measure(runLabel);
        r.drawText(runLabel, {x0 + kDotR * 2.f + kDotGap, pillY + (pillH - rsz.y * textScale) * 0.5f},
                   subFont, nxui::Color(0.94f, 1.0f, 0.96f, alpha), textScale);
        curX += runW + gap;
    }

    // Draw Badge 3b: Mounted cartridge pill in hero banner layouts
    if (showMountedHero) {
        const float ma = alpha * smoothRange(0.05f, 0.65f, heroAlignT);
        const nxui::Rect pill{curX, pillY, mntW, pillH};
        r.drawRoundedRect({pill.x - 3.5f, pill.y - 3.5f, pill.width + 7.f, pill.height + 7.f},
                          nxui::Color(0.10f, 0.78f, 1.0f, 0.22f * pulse * ma), pillR + 3.5f);
        r.drawRoundedRect(pill, nxui::Color(0.05f, 0.18f, 0.28f, 0.94f * ma), pillR);
        r.drawRoundedRectOutline(pill, nxui::Color(0.28f, 0.86f, 1.0f, 0.94f * ma), pillR, 1.5f);

        const float innerW = kDotR * 2.f + kDotGap + mntTextW;
        const float x0 = curX + (mntW - innerW) * 0.5f;
        r.drawCircle({x0 + kDotR, pillCy}, kDotR + 2.5f, nxui::Color(0.24f, 0.88f, 1.0f, 0.30f * ma), 16);
        r.drawCircle({x0 + kDotR, pillCy}, kDotR, nxui::Color(0.32f, 0.92f, 1.0f, ma), 16);

        const nxui::Vec2 msz = subFont->measure(mntLabel);
        r.drawText(mntLabel, {x0 + kDotR * 2.f + kDotGap, pillY + (pillH - msz.y * textScale) * 0.5f},
                   subFont, nxui::Color(0.94f, 0.98f, 1.0f, ma), textScale);
    }

    // Second row directly below Update/Size: Nextendo active players pill for selected title
    if (showNextendo) {
        std::string countStr;
        if (meta.nextendoPlayers >= 1000) {
            char buf[24]{};
            std::snprintf(buf, sizeof(buf), "%d,%03d", meta.nextendoPlayers / 1000, meta.nextendoPlayers % 1000);
            countStr = buf;
        } else {
            countStr = std::to_string(meta.nextendoPlayers);
        }
        const std::string nxLabel = (meta.nextendoPlayers == 1)
            ? "1 jugador activo en Nextendo"
            : (countStr + " jugadores activos en Nextendo");

        const float nxScale = 0.76f;
        const float nxH = 27.f;
        const float nxR = nxH * 0.5f;
        const bool hasRowAbove = showVer || showDlc || showSize || showRunning || showMountedHero;
        const float nxY = hasRowAbove ? (pillY + pillH + 8.f) : pillY;
        const float nxCy = nxY + nxH * 0.5f;
        constexpr float kNxDotR = 4.2f;
        constexpr float kNxDotGap = 8.f;

        const nxui::Vec2 nsz = subFont->measure(nxLabel);
        const float innerW = kNxDotR * 2.f + kNxDotGap + nsz.x * nxScale;
        const float nxW = innerW + 28.f;
        const float nxX = lerpVal((1280.f - nxW) * 0.5f, kHeroX, heroAlignT);
        const nxui::Rect nxPill{nxX, nxY, nxW, nxH};
        outBottomY = nxY + nxH;
        const bool active = (meta.nextendoPlayers > 0);

        if (active) {
            r.drawRoundedRect({nxPill.x - 4.0f, nxPill.y - 4.0f, nxPill.width + 8.f, nxPill.height + 8.f},
                              nxui::Color(0.14f, 0.88f, 0.48f, 0.16f * pulse * alpha), nxR + 4.0f);
            r.drawRoundedRect({nxPill.x - 1.5f, nxPill.y - 1.5f, nxPill.width + 3.f, nxPill.height + 3.f},
                              nxui::Color(0.24f, 0.94f, 0.54f, 0.24f * pulse * alpha), nxR + 1.5f);
            r.drawRoundedRect(nxPill, nxui::Color(0.06f, 0.16f, 0.11f, 0.92f * alpha), nxR);
            r.drawRoundedRectOutline(nxPill, nxui::Color(0.30f, 0.92f, 0.56f, 0.90f * alpha), nxR, 1.5f);
        } else {
            r.drawRoundedRect(nxPill, nxui::Color(0.07f, 0.10f, 0.14f, 0.90f * alpha), nxR);
            r.drawRoundedRectOutline(nxPill, nxui::Color(0.38f, 0.52f, 0.60f, 0.72f * alpha), nxR, 1.3f);
        }

        const float x0 = nxX + (nxW - innerW) * 0.5f;
        if (active) {
            r.drawCircle({x0 + kNxDotR, nxCy}, kNxDotR + 2.6f,
                         nxui::Color(0.24f, 1.0f, 0.58f, 0.30f * pulse * alpha), 16);
            r.drawCircle({x0 + kNxDotR, nxCy}, kNxDotR,
                         nxui::Color(0.26f, 0.98f, 0.56f, alpha), 16);
        } else {
            r.drawCircle({x0 + kNxDotR, nxCy}, kNxDotR,
                         nxui::Color(0.42f, 0.66f, 0.78f, 0.92f * alpha), 16);
        }

        r.drawText(nxLabel, {x0 + kNxDotR * 2.f + kNxDotGap, nxY + (nxH - nsz.y * nxScale) * 0.5f},
                   subFont,
                   active ? nxui::Color(0.94f, 0.99f, 0.96f, alpha)
                          : nxui::Color(0.76f, 0.84f, 0.90f, 0.94f * alpha),
                   nxScale);
    }
}

} // namespace

void TopCategoryBar::update(float dt, Category active) {
    const float target = static_cast<float>(static_cast<int>(active));
    const float k = 1.f - std::exp(-16.f * std::min(dt, 0.05f));
    m_activePos += (target - m_activePos) * k;
    if (std::abs(target - m_activePos) < 0.001f) m_activePos = target;
}

bool TopCategoryBar::isAnimating() const {
    return std::abs(m_activePos - std::round(m_activePos)) > 0.002f;
}

void TopCategoryBar::draw(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
                          const DrawParams& params) {
    const float alpha = params.alpha;
    if (alpha <= 0.01f) return;

    const float barCenterY = kBarY + kBarH * 0.5f;

    // 1. Top-left branding: "XCI" in white + "Flow" in sky/cyan accent
    if (titleFont) {
        const float brandScale = 0.84f;
        const std::string leftPart = "XCI ";
        const std::string rightPart = "Flow";
        const nxui::Vec2 lsz = titleFont->measure(leftPart);
        const float bx = 26.f;
        const float by = barCenterY - lsz.y * brandScale * 0.5f;
        r.drawText(leftPart, {bx, by}, titleFont, nxui::Color(0.96f, 0.98f, 1.0f, alpha), brandScale);
        r.drawText(rightPart, {bx + lsz.x * brandScale, by}, titleFont,
                   nxui::Color(0.20f, 0.72f, 1.0f, alpha), brandScale);
    }

    // 1b. Touch button directly beneath "XCI Flow" to open the same quick menu as Start (+)
    drawSettingsButton(r, tabFont, subFont, params.settingsPressed, alpha, m_settingsRect);

    // 2. Top-center bumpers [L] [R] & segmented category pill
    drawShoulderBadge(r, tabFont, kBarX - kBadgeGap - kBadgeW * 0.5f, barCenterY, "L", alpha);
    drawShoulderBadge(r, tabFont, kBarX + kBarW + kBadgeGap + kBadgeW * 0.5f, barCenterY, "R", alpha);

    const nxui::Rect pill{kBarX, kBarY, kBarW, kBarH};
    r.drawRoundedRect(pill, nxui::Color(0.055f, 0.075f, 0.110f, 0.96f * alpha), kBarH * 0.5f);
    r.drawRoundedRectOutline(pill, nxui::Color(0.26f, 0.34f, 0.44f, 0.72f * alpha), kBarH * 0.5f, 1.3f);

    // Subtle vertical dividers between inactive tabs
    const int activeIdx = static_cast<int>(params.active);
    for (int d = 1; d < kTabCount; ++d) {
        if (activeIdx == d - 1 || activeIdx == d) continue;
        const float dx = kBarX + static_cast<float>(d) * kTabW;
        r.drawLine({dx, barCenterY - 9.f}, {dx, barCenterY + 9.f},
                   nxui::Color(0.25f, 0.32f, 0.41f, 0.55f * alpha), 1.0f);
    }

    // Sliding active cyan-blue pill with subtle outer glow
    const float activeX = kBarX + m_activePos * kTabW;
    const nxui::Rect activeRect{activeX + 3.f, kBarY + 3.f, kTabW - 6.f, kBarH - 6.f};
    const float activeRad = activeRect.height * 0.5f;

    r.drawRoundedRect({activeRect.x - 4.f, activeRect.y - 4.f, activeRect.width + 8.f, activeRect.height + 8.f},
                      nxui::Color(0.10f, 0.72f, 1.0f, 0.18f * alpha), activeRad + 4.f);
    r.drawRoundedRect({activeRect.x - 1.5f, activeRect.y - 1.5f, activeRect.width + 3.f, activeRect.height + 3.f},
                      nxui::Color(0.24f, 0.82f, 1.0f, 0.32f * alpha), activeRad + 1.5f);
    r.drawRoundedRect(activeRect, nxui::Color(0.11f, 0.68f, 0.98f, 0.98f * alpha), activeRad);
    r.drawRoundedRectOutline(activeRect, nxui::Color(0.56f, 0.92f, 1.0f, 0.95f * alpha), activeRad, 1.8f);

    for (int i = 0; i < kTabCount; ++i) {
        const nxui::Rect tr{kBarX + static_cast<float>(i) * kTabW, kBarY, kTabW, kBarH};
        m_tabRects[static_cast<std::size_t>(i)] = tr;
        if (!tabFont) continue;

        const bool isActive = (i == activeIdx);
        const float dist = std::clamp(1.f - std::abs(m_activePos - static_cast<float>(i)), 0.f, 1.f);
        const float c = 0.70f + 0.30f * dist;
        const nxui::Color textCol(c, c + 0.02f * dist, c + 0.03f * dist, (isActive ? 1.f : 0.90f) * alpha);

        const float scale = 0.75f;
        const nxui::Vec2 sz = tabFont->measure(kTabLabels[i]);
        const float tx = tr.x + (tr.width - sz.x * scale) * 0.5f;
        const float ty = tr.y + (tr.height - sz.y * scale) * 0.5f;
        r.drawText(kTabLabels[i], {tx, ty}, tabFont, textCol, scale);
    }

    // 3. Item counter centered directly below the segmented pill (e.g. "9 / 20")
    if (subFont) {
        char curBuf[16]{};
        char totBuf[24]{};
        std::snprintf(curBuf, sizeof(curBuf), "%d", params.currentIndex);
        std::snprintf(totBuf, sizeof(totBuf), " / %d", params.totalCount);

        nxui::Font* curFont = tabFont ? tabFont : subFont;
        const float curScale = tabFont ? 0.78f : 0.92f;
        const float totScale = 0.86f;
        const nxui::Vec2 csz = curFont->measure(curBuf);
        const nxui::Vec2 tsz = subFont->measure(totBuf);
        const float totalW = csz.x * curScale + tsz.x * totScale;
        const float x0 = (1280.f - totalW) * 0.5f;
        const float baseY = kBarY + kBarH + 10.f;

        r.drawText(curBuf, {x0, baseY}, curFont, nxui::Color(0.96f, 0.98f, 1.0f, alpha), curScale);
        r.drawText(totBuf, {x0 + csz.x * curScale, baseY + (csz.y * curScale - tsz.y * totScale) * 0.5f},
                   subFont, nxui::Color(0.56f, 0.60f, 0.66f, 0.92f * alpha), totScale);
    }

    // 4. Top-right storage card + status icons + compact 12h 7-segment digital clock + Spanish date
    drawStorageCard(r, subFont, params.storage, alpha);
    drawClockAndDate(r, subFont, params.clock, params.sysStatus, alpha);

    // 5. Selected game title (smoothly transitions between centered top header and left hero title)
    const float heroT = std::clamp(params.heroAlignT, 0.f, 1.f);
    constexpr float kHeroX = 52.f;

    if (titleFont && !params.focused.title.empty()) {
        std::string display = params.focused.title;
        const float maxW = lerpVal(700.f, 650.f, heroT);
        nxui::Vec2 rawSz = titleFont->measure(display);
        const float heroTargetScale = (rawSz.x > 1.f)
            ? std::clamp(650.f / rawSz.x, 0.94f, 1.24f)
            : 1.24f;
        const float scale = lerpVal(0.94f, heroTargetScale, heroT);
        nxui::Vec2 sz = rawSz;
        if (sz.x * scale > maxW && display.size() > 10) {
            while (display.size() > 6 && titleFont->measure(display + "...").x * scale > maxW) {
                popUtf8Char(display);
            }
            display += "...";
            sz = titleFont->measure(display);
        }
        const float centerX = (1280.f - sz.x * scale) * 0.5f;
        const float tx = lerpVal(centerX, kHeroX, heroT);
        const float ty = lerpVal(109.f, 176.f, heroT);
        if (heroT > 0.02f) {
            r.drawText(display, {tx + 2.f, ty + 2.5f}, titleFont,
                       nxui::Color(0.01f, 0.02f, 0.04f, 0.68f * heroT * alpha), scale);
        }
        r.drawText(display, {tx, ty}, titleFont, nxui::Color(0.98f, 0.99f, 1.0f, alpha), scale);
    }

    // 6. Metadata badges row directly beneath the title
    float metaBottomY = lerpVal(150.f, 236.f, heroT);
    drawFocusedMetaBadges(r, tabFont, subFont, params.focused, params.nowSec, alpha, heroT, metaBottomY);

    // 7. Banner hero real metadata subtitle & interactive (A) primary action pill
    m_actionVisible = false;
    m_actionRect = {};
    if (heroT > 0.04f && !params.focused.title.empty()) {
        const float heroAlpha = smoothRange(0.20f, 1.0f, heroT) * alpha;
        const float slideX = (1.f - smoothRange(0.15f, 1.0f, heroT)) * -14.f;
        float curY = std::max(276.f, metaBottomY + 14.f);

        if (subFont && !params.focused.subtitle.empty() && !params.focused.hasNextendo && params.focused.statusNote.empty()) {
            std::string subDisp = params.focused.subtitle;
            const float subScale = 0.88f;
            if (subFont->measure(subDisp).x * subScale > 560.f && subDisp.size() > 10) {
                while (subDisp.size() > 6 && subFont->measure(subDisp + "...").x * subScale > 560.f) {
                    popUtf8Char(subDisp);
                }
                subDisp += "...";
            }
            r.drawText(subDisp, {kHeroX + slideX + 1.5f, curY + 1.5f}, subFont,
                       nxui::Color(0.01f, 0.02f, 0.04f, 0.65f * heroAlpha), subScale);
            r.drawText(subDisp, {kHeroX + slideX, curY}, subFont,
                       nxui::Color(0.86f, 0.90f, 0.96f, 0.92f * heroAlpha), subScale);
            curY += 32.f;
        } else if (params.focused.hasNextendo || !params.focused.statusNote.empty()) {
            curY += 6.f;
        }

        if (!params.focused.actionLabel.empty() && params.focused.statusNote.empty()) {
            const float btnY = std::min(curY + 8.f, 368.f);
            drawHeroActionButton(r, tabFont, subFont, kHeroX + slideX, btnY,
                                 params.focused.actionLabel, params.actionPressed, heroAlpha, m_actionRect);
            m_actionVisible = (heroT >= 0.45f && heroAlpha > 0.25f && m_actionRect.width > 0.f);
        }
    }
}

int TopCategoryBar::hitTestTab(float x, float y) const {
    for (int i = 0; i < kTabCount; ++i) {
        if (m_tabRects[static_cast<std::size_t>(i)].contains(x, y)) return i;
    }
    return -1;
}

bool TopCategoryBar::hitTestSettings(float x, float y) const {
    if (m_settingsRect.width <= 0.f || m_settingsRect.height <= 0.f) return false;
    const nxui::Rect hit{
        m_settingsRect.x - 8.f,
        m_settingsRect.y - 8.f,
        m_settingsRect.width + 16.f,
        m_settingsRect.height + 16.f,
    };
    return hit.contains(x, y);
}

bool TopCategoryBar::hitTestAction(float x, float y) const {
    if (!m_actionVisible || m_actionRect.width <= 0.f || m_actionRect.height <= 0.f) return false;
    const nxui::Rect hit{
        m_actionRect.x - 6.f,
        m_actionRect.y - 6.f,
        m_actionRect.width + 12.f,
        m_actionRect.height + 12.f,
    };
    return hit.contains(x, y);
}

} // namespace xciflow
