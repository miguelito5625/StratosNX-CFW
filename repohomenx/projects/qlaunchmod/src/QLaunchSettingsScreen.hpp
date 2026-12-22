#pragma once

#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace qlaunchmod {

// Authentic Nintendo Switch "Configuración de la consola" (System Settings) overlay
// exclusively for qLaunch Mod. Features classic two-column layout (scrollable left
// sidebar with turquoise accent indicator + right detail panel with hairline dividers,
// toggles, selectors, sliders, descriptions), top gear header, bottom handheld guide bar,
// smooth open/close transitions, gamepad & touch controls, and original Switch HOME SFX.
class QLaunchSettingsScreen {
public:
    struct HostBridge {
        // Live theme & qLaunch Mod state getters/setters
        std::function<bool()> isDarkMode;
        std::function<void(bool)> setDarkMode;

        std::function<bool()> isSoundsEnabled;
        std::function<void(bool)> setSoundsEnabled;
        std::function<int()> getSoundVolume;
        std::function<void(int)> setSoundVolume;

        std::function<bool()> isCartridgeSoundsEnabled;
        std::function<void(bool)> setCartridgeSoundsEnabled;

        std::function<bool()> isNextendoEnabled;
        std::function<void(bool)> setNextendoEnabled;

        // XCI Cartridge management
        std::function<bool()> hasMountedCartridge;
        std::function<std::string()> mountedCartridgeName;
        std::function<std::string()> sdStorageSummary;
        std::function<std::string()> usbStorageSummary;
        std::function<void()> onEjectCartridge;
        std::function<void()> onRescanXci;

        // Theme switching (applies & prompts reboot)
        std::function<void(const char*, const char*)> onSelectTheme;
        std::function<void()> onOpenNxToggle;

        // User profile
        std::function<std::string()> activeUserName;
        std::function<void()> onChangeProfile;

        // System applets & power actions
        std::function<void()> onNetConnect;
        std::function<void()> onControllerPairing;
        std::function<void()> onFindControllers;
        std::function<void()> onControllerRemapping;
        std::function<void()> onSleep;
        std::function<void()> onReboot;
        std::function<void()> onShutdown;

        // Audio & notifications
        std::function<void(const char*)> playSfx;
        std::function<void(const std::string&, bool)> showToast;
        std::function<void()> requestRedraw;
    };

    void setHost(HostBridge host) { m_host = std::move(host); }

    void open();
    void close(bool playBackSfx = true);
    bool isOpen() const { return m_open; }
    bool isActive() const { return m_open || m_anim > 0.002f; }

    void update(float dt, const nxui::Input& in);
    void render(nxui::Renderer& r,
                nxui::Font* titleFont,
                nxui::Font* subFont,
                nxui::Font* badgeFont,
                nxui::Font* menuFont,
                float nowSec) const;

private:
    enum class Pane {
        Sidebar = 0,
        Detail = 1,
    };

    enum class RowType {
        Section,
        Toggle,
        Selector,
        Slider,
        Action,
        Info,
    };

    struct Row {
        RowType type = RowType::Action;
        std::string label;
        std::string description;
        std::string valueText;
        std::vector<std::string> options;
        bool boolVal = false;
        int intVal = 0;
        float floatVal = 0.5f;
        bool danger = false;
        std::function<void(Row&)> onChange;
        std::function<void()> onTrigger;
    };

    struct Category {
        std::string name;
        std::vector<Row> rows;
    };

    void rebuildCategories();
    void rebuildCurrentCategory();
    int firstSelectableRow(const Category& cat) const;
    int nextSelectableRow(const Category& cat, int from, int dir) const;
    float rowHeight(const Row& row) const;
    float rowYOffset(const Category& cat, int rowIdx) const;
    void ensureSidebarScrollVisible();
    void ensureDetailScrollVisible();
    void triggerRowActivate(Row& row);
    void adjustRowHorizontal(Row& row, int dir);

    HostBridge m_host{};
    bool m_open = false;
    bool m_closing = false;
    float m_anim = 0.f;

    Pane m_pane = Pane::Sidebar;
    int m_catSel = 0;
    int m_rowSel = 0;
    float m_sidebarScroll = 0.f;
    float m_sidebarScrollTarget = 0.f;
    float m_detailScroll = 0.f;
    float m_detailScrollTarget = 0.f;

    int m_repeatDirV = 0;
    float m_repeatTimerV = 0.f;
    int m_repeatDirH = 0;
    float m_repeatTimerH = 0.f;

    std::vector<Category> m_cats;
};

} // namespace qlaunchmod
