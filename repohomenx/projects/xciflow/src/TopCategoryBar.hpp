#pragma once

#include "XciManager.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <array>
#include <cstdint>
#include <string>

namespace xciflow {

enum class Category : int {
    Cartridges    = 0, // "Cartuchos"
    InstalledApps = 1, // "Apps instaladas"
    AppletNro     = 2, // "Apps NRO"
    Count         = 3,
};

// Complete top bar and selected-item header for XCI Flow:
// - Top-left: "XCI Flow" branding ("XCI" white, "Flow" cyan accent)
// - Top-center: [L] [Cartuchos | Apps instaladas | Apps NRO] [R] + "X / Y" counter
// - Top-right: microSD & USB storage card with vector icons and cyan progress bars,
//              plus compact 12-hour 7-segment digital clock (AM/PM) and full Spanish date
// - Center above carousel: focused game title + Update (with newer-version warning) & Size badges
class TopCategoryBar {
public:
    static constexpr int kTabCount = static_cast<int>(Category::Count);

    struct ClockState {
        int hour12 = 12;
        int minute = 0;
        int second = 0;
        bool isPm = false;
        bool valid = false;
        std::string spanishDate;
    };

    struct SystemStatus {
        int batteryPercent = -1;     // 0..100, -1 = unknown
        bool charging = false;
        bool wifiConnected = false;
        bool isEthernet = false;
        bool airplaneMode = false;
        int wifiStrength = 0;        // 0..3
        bool valid = false;
    };

    struct FocusedMeta {
        std::string title;
        std::string versionTag;        // e.g. "v1.3.2"
        std::string latestVersionTag;  // e.g. "v4.0.1" when hasAvailableUpdate is true
        bool hasAvailableUpdate = false;
        bool hasDlc = false;
        bool useUpdatePrefix = true;   // true -> "Update v1.3.2", false -> "v1.3.2"
        std::uint64_t sizeBytes = 0;   // > 0 renders glowing cyan storage-size pill
        bool isRunning = false;
        bool hasNextendo = false;
        int nextendoPlayers = 0;       // >= 0 when hasNextendo is true
        std::string statusNote;        // transient status (e.g. "Montando cartucho virtual...")
    };

    struct DrawParams {
        Category active = Category::Cartridges;
        int currentIndex = 0;          // 1-based index (0 if list is empty)
        int totalCount = 0;
        cards::XciStorageSummary storage{};
        ClockState clock{};
        SystemStatus sysStatus{};
        FocusedMeta focused{};
        float nowSec = 0.f;
        float alpha = 1.f;
        bool settingsPressed = false;
    };

    void update(float dt, Category active);
    void draw(nxui::Renderer& r, nxui::Font* tabFont, nxui::Font* titleFont, nxui::Font* subFont,
              const DrawParams& params);

    // Hit-test for touch input; returns -1 if none, else 0..kTabCount-1.
    int hitTestTab(float x, float y) const;
    // Hit-test for the top-left touch Settings button beneath "XCI Flow".
    bool hitTestSettings(float x, float y) const;

    bool isAnimating() const;

private:
    float m_activePos = 0.f;
    std::array<nxui::Rect, kTabCount> m_tabRects{};
    nxui::Rect m_settingsRect{};
};

} // namespace xciflow
