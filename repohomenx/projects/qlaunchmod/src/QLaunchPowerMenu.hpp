#pragma once

#include "TopCategoryBar.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Renderer.hpp>

#include <functional>
#include <string>
#include <vector>

namespace qlaunchmod {

// Dedicated Power Options overlay tailored to the qLaunch Mod visual theme
// (Basic White / Basic Black palette, animated Switch turquoise focus border,
// hairline dividers, custom vector icons, live status header, and smooth transitions).
class QLaunchPowerMenu {
public:
    enum class ActionKind : int {
        Sleep = 0,
        Reboot,
        Shutdown,
        Cancel,
    };

    struct HostBridge {
        std::function<bool()> isDarkMode;
        std::function<void()> onSleep;
        std::function<void()> onReboot;
        std::function<void()> onShutdown;
        std::function<void(const char*)> playSfx;
        std::function<void()> requestRedraw;
    };

    struct StatusInfo {
        int hour24 = 12;
        int minute = 0;
        xciflow::TopCategoryBar::SystemStatus sys{};
    };

    void setHost(HostBridge host) { m_host = std::move(host); }

    void open();
    void close(bool playBackSfx = true);

    bool isOpen() const { return m_open && !m_closing; }
    bool isActive() const { return m_open || m_anim > 0.002f; }

    void update(float dt, const nxui::Input& in);
    void render(nxui::Renderer& r,
                nxui::Font* titleFont,
                nxui::Font* subFont,
                nxui::Font* badgeFont,
                nxui::Font* menuFont,
                const StatusInfo& status,
                float nowSec) const;

private:
    struct Option {
        ActionKind kind = ActionKind::Cancel;
        std::string title;
        std::string subtitle;
        bool danger = false;
    };

    void rebuildOptions();
    void triggerSelection(int idx);

    HostBridge m_host;
    std::vector<Option> m_options;

    bool m_open = false;
    bool m_closing = false;
    float m_anim = 0.f;

    int m_sel = 0;
    float m_focusPos = 0.f; // Smoothly interpolated row index for fluid Switch focus travel
    bool m_hasPendingAction = false;
    ActionKind m_pendingAction = ActionKind::Cancel;

    int m_repeatDir = 0;
    float m_repeatTimer = 0.f;
};

} // namespace qlaunchmod
