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

// Top navigation categories (exact 3 tabs requested):
//   0: Juegos     — XCI cartridges (microSD & USB)
//   1: Apps       — Installed Switch applications & forwarders (XCI excluded)
//   2: Homebrews  — Standalone .nro homebrew applications (Applet mode)
enum class VitaCategory : int {
    Games = 0,
    Apps = 1,
    Homebrews = 2,
    Count = 3,
};

// Authentic PlayStation Vita jet-black top status bar:
// - Left: Wi-Fi / Airplane status + 3 sleek category pills (Juegos / Apps / Homebrews)
// - Center: Exactly centered white PS Vita Home House icon + tiny circular LiveArea mini-icons
// - Right: Compact SD/USB space, crisp 12h clock, charging/discharging green battery with % & lightning bolt,
//   and the iconic large glossy sky-blue top-right Corner Notification Quarter-Sphere.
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
        VitaCategory category = VitaCategory::Games;
        int currentPage = 0;
        int totalPages = 1;
        int totalItems = 0;
        bool hasMountedCart = false;
        bool hasRunningApp = false;
        bool liveAreaOpen = false;
        std::uint64_t liveAreaItemId = 0;
        std::vector<std::uint64_t> recentBubbleIds;
        bool isTvMode = false;
        cards::XciStorageSummary storage{};
        ClockState clock{};
        SystemStatus sys{};
        float nowSec = 0.f;
        float alpha = 1.f;
    };

    void update(float dt, VitaCategory active);
    void draw(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, const DrawParams& p) const;

    // Returns VitaCategory index [0..2] or -1 if no tab hit.
    int hitTestTab(float x, float y) const;
    // Returns true if user tapped the iconic top-right PS Vita Corner Notification Quarter-Sphere.
    bool hitTestNotifOrb(float x, float y) const;
    // Returns true if user tapped the center Home House icon.
    bool hitTestHomeHouse(float x, float y, std::size_t recentCount) const;

private:
    static constexpr int kTabCount = static_cast<int>(VitaCategory::Count);
    static constexpr float kBarH = 42.f;

    static float tabX(int idx);
    static float tabWidth(int idx);
    static float homeHouseX(std::size_t recentCount);

    float m_pillX = 62.f;
    float m_pillW = 88.f;
};

} // namespace psvita
