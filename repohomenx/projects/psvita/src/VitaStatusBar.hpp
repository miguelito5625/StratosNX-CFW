#pragma once

#include "XciManager.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <string>

namespace psvita {

enum class VitaCategory : int {
    All = 0,
    Cartridges = 1,
    InstalledApps = 2,
    Homebrew = 3,
    Count = 4,
};

// Authentic PlayStation Vita top status bar:
// - Sleek dark translucent bar across y=0..42
// - Left: Wi-Fi / Airplane status + category pills (Inicio / XCI / Apps / NRO)
// - Right: Storage free space, live 12h clock, battery gauge, and iconic glowing top-right Notification Orb.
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
        bool isTvMode = false;
        cards::XciStorageSummary storage{};
        ClockState clock{};
        SystemStatus sys{};
        float nowSec = 0.f;
        float alpha = 1.f;
    };

    void update(float dt, VitaCategory active);
    void draw(nxui::Renderer& r, nxui::Font* font, const DrawParams& p) const;

    // Returns VitaCategory index [0..3] or -1 if no tab hit.
    int hitTestTab(float x, float y) const;
    // Returns true if user tapped the iconic top-right PS Vita Notification Orb.
    bool hitTestNotifOrb(float x, float y) const;

private:
    static constexpr int kTabCount = static_cast<int>(VitaCategory::Count);
    static constexpr float kBarH = 42.f;

    float m_pillPos = 0.f;
};

} // namespace psvita
