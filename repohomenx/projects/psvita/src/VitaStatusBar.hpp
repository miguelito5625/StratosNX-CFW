#pragma once

#include "VitaArtCache.hpp"
#include "XciManager.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <string>

namespace psvita {

// Top navigation categories (exact 3 tabs):
//   0: Juegos     — XCI cartridges (microSD & USB)
//   1: Apps       — Installed Switch applications & forwarders (XCI excluded)
//   2: Homebrews  — Standalone .nro homebrew applications (Applet mode)
enum class VitaCategory : int {
    Games = 0,
    Apps = 1,
    Homebrews = 2,
    Count = 3,
};

// PlayStation Vita jet-black top status bar:
// - Left: Wi-Fi / Airplane status + 3 sleek category pills (Juegos / Apps / Homebrews)
// - Center: Compact microSD & USB luminous storage pills tinted dynamically by the Wave background,
//   with dedicated USB connect (luminous bar fill) and disconnect animations
// - Right: Crisp 12h clock, charging/discharging green battery with % & lightning bolt,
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
        bool isTvMode = false;
        cards::XciStorageSummary storage{};
        nxui::Color waveAccent{0.18f, 0.72f, 1.f, 1.f};
        nxui::Color waveMid{0.f, 0.52f, 0.93f, 1.f};
        ClockState clock{};
        SystemStatus sys{};
        float nowSec = 0.f;
        float alpha = 1.f;
    };

    // Seeds initial storage state at startup so boot doesn't fire false connect/disconnect animations.
    void seedStorage(const cards::XciStorageSummary& storage);

    // Explicitly replays the USB connection fill animation (e.g. when hot-swapping between two USB drives).
    void triggerUsbConnectAnim();

    void update(float dt, VitaCategory active, const cards::XciStorageSummary& storage);
    void draw(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, nxui::Font* boldFont,
              const DrawParams& p) const;

    // Returns VitaCategory index [0..2] or -1 if no tab hit.
    int hitTestTab(float x, float y) const;
    // Returns true if user tapped the iconic top-right PS Vita Corner Notification Quarter-Sphere.
    bool hitTestNotifOrb(float x, float y) const;

private:
    enum class UsbAnim {
        None = 0,
        Connecting,
        Disconnecting,
    };

    static constexpr int kTabCount = static_cast<int>(VitaCategory::Count);
    static constexpr float kBarH = 42.f;

    static float tabX(int idx);
    static float tabWidth(int idx);
    static float tabsEndX();
    static float computeSdTargetRatio(const cards::XciStorageSummary& st);
    static float computeUsbTargetRatio(const cards::XciStorageSummary& st);

    void drawStoragePills(nxui::Renderer& r, VitaArtCache& art, nxui::Font* font, nxui::Font* boldFont,
                          const DrawParams& p, float availableLeft, float availableRight) const;

    float m_pillX = 62.f;
    float m_pillW = 88.f;

    // Live storage bar interpolation & USB hot-plug animation state
    bool m_storageSeeded = false;
    bool m_prevUsbConnected = false;
    float m_sdDisplayedRatio = 0.f;
    float m_usbDisplayedRatio = 0.f;
    float m_usbDisconnectStartRatio = 0.f;
    UsbAnim m_usbAnim = UsbAnim::None;
    float m_usbAnimTime = 0.f;
};

} // namespace psvita
