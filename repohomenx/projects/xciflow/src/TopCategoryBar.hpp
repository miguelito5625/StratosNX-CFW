#pragma once

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>
#include <array>
#include <string>

namespace xciflow {

enum class Category : int {
    Cartridges    = 0, // "Cartuchos"
    InstalledApps = 1, // "Apps instaladas"
    AppletNro     = 2, // "Apps NRO"
    Count         = 3,
};

// Top segmented pill bar: [L] | Cartuchos | Apps instaladas | Apps NRO | [R]
// plus the centered focused title directly below.
class TopCategoryBar {
public:
    static constexpr int kTabCount = static_cast<int>(Category::Count);

    void update(float dt, Category active);
    void draw(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
              Category active, const std::string& focusedTitle, const std::string& subtitle,
              float alpha = 1.f);

    // Hit-test for touch input; returns -1 if none, else 0..kTabCount-1.
    int hitTestTab(float x, float y) const;

    bool isAnimating() const;

private:
    float m_activePos = 0.f;
    std::array<nxui::Rect, kTabCount> m_tabRects{};
};

} // namespace xciflow
