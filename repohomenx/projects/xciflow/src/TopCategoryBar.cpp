#include "TopCategoryBar.hpp"
#include <algorithm>
#include <cmath>

namespace xciflow {
namespace {

constexpr const char* kTabLabels[TopCategoryBar::kTabCount] = {
    "Cartuchos",
    "Apps instaladas",
    "Apps NRO",
};

constexpr float kBarY     = 28.f;
constexpr float kBarH     = 52.f;
constexpr float kTabW     = 196.f;
constexpr float kBarW     = kTabW * TopCategoryBar::kTabCount;
constexpr float kBarX     = (1280.f - kBarW) * 0.5f;
constexpr float kBadgeW   = 32.f;
constexpr float kBadgeH   = 28.f;
constexpr float kBadgeGap = 20.f;

void drawShoulderBadge(nxui::Renderer& r, nxui::Font* font, float cx, float cy,
                       const char* text, float alpha) {
    const nxui::Rect box{cx - kBadgeW * 0.5f, cy - kBadgeH * 0.5f, kBadgeW, kBadgeH};
    r.drawRoundedRect(box, nxui::Color(0.11f, 0.12f, 0.15f, 0.85f * alpha), 7.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.75f, 0.80f, 0.88f, 0.72f * alpha), 7.f, 1.8f);
    if (font) {
        const float scale = 0.72f;
        const nxui::Vec2 sz = font->measure(text);
        const float tx = cx - sz.x * scale * 0.5f;
        const float ty = cy - sz.y * scale * 0.5f;
        r.drawText(text, {tx, ty}, font, nxui::Color(0.92f, 0.94f, 0.98f, 0.92f * alpha), scale);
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
                          Category active, const std::string& focusedTitle, const std::string& subtitle,
                          float alpha) {
    if (alpha <= 0.01f) return;

    const float barCenterY = kBarY + kBarH * 0.5f;

    // [L] and [R] shoulder indicators flanking the segmented pill
    drawShoulderBadge(r, tabFont, kBarX - kBadgeGap - kBadgeW * 0.5f, barCenterY, "L", alpha);
    drawShoulderBadge(r, tabFont, kBarX + kBarW + kBadgeGap + kBadgeW * 0.5f, barCenterY, "R", alpha);

    // Outer dark pill container
    const nxui::Rect pill{kBarX, kBarY, kBarW, kBarH};
    r.drawRoundedRect(pill, nxui::Color(0.14f, 0.15f, 0.18f, 0.92f * alpha), kBarH * 0.5f);
    r.drawRoundedRectOutline(pill, nxui::Color(0.32f, 0.36f, 0.42f, 0.45f * alpha), kBarH * 0.5f, 1.3f);

    // Sliding active blue pill with luminous cyan-blue outer glow
    const float activeX = kBarX + m_activePos * kTabW;
    const nxui::Rect activeRect{activeX + 3.f, kBarY + 3.f, kTabW - 6.f, kBarH - 6.f};
    const float activeRad = activeRect.height * 0.5f;

    // Soft layered glow around active tab
    r.drawRoundedRect({activeRect.x - 4.f, activeRect.y - 4.f, activeRect.width + 8.f, activeRect.height + 8.f},
                      nxui::Color(0.16f, 0.62f, 1.0f, 0.22f * alpha), activeRad + 4.f);
    r.drawRoundedRect({activeRect.x - 1.5f, activeRect.y - 1.5f, activeRect.width + 3.f, activeRect.height + 3.f},
                      nxui::Color(0.30f, 0.78f, 1.0f, 0.34f * alpha), activeRad + 1.5f);

    // Main blue fill + crisp bright border
    r.drawRoundedRect(activeRect, nxui::Color(0.05f, 0.46f, 0.92f, 0.98f * alpha), activeRad);
    r.drawRoundedRectOutline(activeRect, nxui::Color(0.42f, 0.84f, 1.0f, 0.95f * alpha), activeRad, 2.2f);

    // Tab labels & touch hit boxes
    for (int i = 0; i < kTabCount; ++i) {
        const nxui::Rect tr{kBarX + i * kTabW, kBarY, kTabW, kBarH};
        m_tabRects[static_cast<std::size_t>(i)] = tr;
        if (!tabFont) continue;

        const bool isActive = (i == static_cast<int>(active));
        const float dist = std::clamp(1.f - std::abs(m_activePos - static_cast<float>(i)), 0.f, 1.f);
        const float c = 0.64f + 0.36f * dist;
        const nxui::Color textCol(c, c + 0.02f * dist, c + 0.04f * dist, (isActive ? 1.f : 0.88f) * alpha);

        const float scale = 0.82f;
        const nxui::Vec2 sz = tabFont->measure(kTabLabels[i]);
        const float tx = tr.x + (tr.width - sz.x * scale) * 0.5f;
        const float ty = tr.y + (tr.height - sz.y * scale) * 0.5f;
        r.drawText(kTabLabels[i], {tx, ty}, tabFont, textCol, scale);
    }

    // Focused item title centered directly beneath the pill
    if (titleFont && !focusedTitle.empty()) {
        std::string display = focusedTitle;
        const float maxW = 1040.f;
        const float scale = 1.0f;
        nxui::Vec2 sz = titleFont->measure(display);
        if (sz.x * scale > maxW && display.size() > 16) {
            while (display.size() > 8 && titleFont->measure(display + "...").x * scale > maxW) {
                display.pop_back();
            }
            display += "...";
            sz = titleFont->measure(display);
        }
        const float tx = (1280.f - sz.x * scale) * 0.5f;
        const float ty = 114.f;
        // Subtle drop shadow for crisp contrast
        r.drawText(display, {tx, ty + 2.f}, titleFont, nxui::Color(0.f, 0.f, 0.f, 0.45f * alpha), scale);
        r.drawText(display, {tx, ty}, titleFont, nxui::Color(0.96f, 0.97f, 0.99f, alpha), scale);
    }

    // Optional subtle status/mounted subtitle beneath the title
    if (subFont && !subtitle.empty()) {
        const float scale = 0.74f;
        const nxui::Vec2 sz = subFont->measure(subtitle);
        const float tx = (1280.f - sz.x * scale) * 0.5f;
        const float ty = 160.f;
        r.drawText(subtitle, {tx, ty}, subFont, nxui::Color(0.45f, 0.82f, 0.96f, 0.88f * alpha), scale);
    }
}

int TopCategoryBar::hitTestTab(float x, float y) const {
    for (int i = 0; i < kTabCount; ++i) {
        if (m_tabRects[static_cast<std::size_t>(i)].contains(x, y)) return i;
    }
    return -1;
}

} // namespace xciflow
