#pragma once

#include "VitaArtCache.hpp"
#include "XciManager.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace psvita {

enum class VitaCategory : int {
    All = 0,
    Cartridges = 1,
    InstalledApps = 2,
    Homebrew = 3,
    Count = 4,
};

// Authentic PlayStation Vita top black status bar modeled after the reference PS Vita UI:
// - Pure sleek jet-black bar across y=0..42
// - Left: Wi-Fi / Airplane glyph + compact category filter pills (Inicio / Cartuchos / Apps / Homebrew)
// - Center: Iconic white PS Vita Home House icon + tiny circular LiveArea mini-icons for active/recent items
// - Right: Crisp white 12h clock (9:34 PM), glossy green PS Vita battery bar, and the iconic large
//   glossy blue top-right Corner Notification Quarter-Sphere overlapping below the bar!
class VitaStatusBar {
public:
    struct ClockState {
        int hour12 = 12;
        int minute = 0;
        bool isPm = false;
        bool valid = false;
    };

    struct SystemStatus {
        int batteryPercent = -1;
        bool charging = false;
        bool wifiConnected = false;
        bool isEthernet = false;
        bool airplaneMode = false;
        int wifiStrength = 0;
        bool valid = false;
    };

    struct DrawParams {
        VitaCategory category = VitaCategory::All;
        int currentPage = 0;
        int totalPages = 1;
        int totalItems = 0;
        bool hasMountedCart = false;
        bool hasRunningApp = false;
        bool liveAreaOpen = false;
        std::uint64_t liveAreaItemId = 0;
        std::vector<std::uint64_t> recentBubbleIds; // up to 4 tiny circular icons beside the Home House
        bool isTvMode = false;
        cards::XciStorageSummary storage{};
        ClockState clock{};
        SystemStatus sys{};
        float nowSec = 0.f;
        float alpha = 1.f;
    };

    void update(float dt, VitaCategory active);
    void draw(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, const DrawParams& p) const;

    // Returns VitaCategory index [0..3] or -1 if no tab hit.
    int hitTestTab(float x, float y) const;
    // Returns true if user tapped the iconic top-right PS Vita Corner Notification Quarter-Sphere.
    bool hitTestNotifOrb(float x, float y) const;
    // Returns true if user tapped the center Home House icon (peels back LiveArea to Home).
    bool hitTestHomeHouse(float x, float y) const;

private:
    static constexpr int kTabCount = static_cast<int>(VitaCategory::Count);
    static constexpr float kBarH = 42.f;

    float m_pillPos = 0.f;
};

} // namespace psvita
