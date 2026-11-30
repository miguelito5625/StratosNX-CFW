#pragma once

#include "Audio.hpp"
#include "CartridgeArt.hpp"
#include "CartridgeSlotView.hpp"
#include "FlowCarousel.hpp"
#include "Library.hpp"
#include "TopCategoryBar.hpp"
#include "XciManager.hpp"

#include <nxui/Activity.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>

#ifdef SWITCHU_MENU
#include "launcher/AppletLauncher.hpp"
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

namespace xciflow {

// Crash watchdog counter for XCIFlow (same pattern as CardsNX: 2 consecutive early
// crashes fall back to HomeNX's default HOME until the next reboot).
inline constexpr const char* kXciFlowStarting = "sdmc:/config/SwitchU/xciflow_starting";

// Minimalist 3D CoverFlow / WiiFlow HOME theme integrating XCI Loader NX.
// Categories:
//   0: Cartuchos       — physical 3D Switch cartridges (SD + USB XCI/XC0)
//   1: Apps instaladas — installed HOS titles & NSP forwarders (XCI strictly excluded)
//   2: Apps NRO        — standalone .nro homebrew launched strictly in Album/applet mode
class XciFlowActivity final : public nxui::Activity {
public:
    explicit XciFlowActivity(std::uint64_t suspendedId = 0, bool appRunning = false,
                             bool atBoot = true, bool fromApplet = false);
    ~XciFlowActivity() override = default;

    bool onCreate() override;
    void onDestroy() override;
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& r) override;
    bool wantsFullRate() const override;
    bool supportsDeepIdle() const override { return true; }
    nxui::Widget* focusRoot() override { return nullptr; }

private:
    enum class FlowState {
        Idle,
        Mounting,
        Mounted,
        Ejecting,
        Launching,
    };

    struct QuickOption {
        std::string label;
        std::function<void()> run;
        bool danger = false;
    };

    struct LoadedLists {
        std::vector<cards::Game> rawGames;
        std::vector<cards::Game> nroApps;
    };

    // Lists & selection
    static constexpr int kCatCount = static_cast<int>(Category::Count);
    std::vector<cards::Game>& activeList() { return m_lists[static_cast<std::size_t>(m_category)]; }
    const std::vector<cards::Game>& activeList() const { return m_lists[static_cast<std::size_t>(m_category)]; }
    int& activeSel() { return m_sel[static_cast<std::size_t>(m_category)]; }
    int activeSel() const { return m_sel[static_cast<std::size_t>(m_category)]; }
    float& activeScroll() { return m_scroll[static_cast<std::size_t>(m_category)]; }
    float activeScroll() const { return m_scroll[static_cast<std::size_t>(m_category)]; }
    const cards::Game* focusedItem() const;

    void switchCategory(int delta);
    void setCategory(Category cat);
    void selectIndex(int idx, bool playSfx = true);

    // Data loading & XCI operations
    void startInitialScans();
    void startXciScan(bool forceRefresh);
    void startInstalledRefresh();
    void rebuildFilteredInstalled();
    void syncMountedCartridgeState(bool focusIfMounted);
    int findMountedCartridgeIndex() const;

    void beginMount(const cards::Game& g);
    void beginEject(const std::string& thenMountPath = {});
    void launchMountedCartridge(const cards::Game& g);
    void launchInstalledApp(const cards::Game& g, bool titleOverride);
    void launchAppletNro(const cards::Game& g);

    // Quick menu (+) & confirmation overlay
    void openQuickMenu();
    void openUserPicker();
    void openConfirmClose(std::uint64_t runningTid, const std::string& nextName,
                          std::function<void()> onClosed);
    void closeOverlay();
    void updateOverlayInput();
    void drawOverlay(nxui::Renderer& r);
    void drawBackground(nxui::Renderer& r);
    void drawToast(nxui::Renderer& r);
    void drawEmptyState(nxui::Renderer& r);
    void showToast(const std::string& msg, bool isError = false, float durationSec = 3.2f);

    // Daemon & platform helpers
    void pumpDaemon();
    void handleHomeButton();
    void initDefaultUser();
    std::uint64_t runningTitleId() const;
    bool isTitleRunning(std::uint64_t tid) const;
    AccountUid defaultUserUid() const;
    void saveFrontendAndPromptReboot(const char* styleId, const char* displayName);

    // Startup flags
    std::uint64_t m_startSuspended = 0;
    bool m_startRunning = false;
    bool m_atBoot = true;
    bool m_fromApplet = false;
    bool m_startedOk = false;
    bool m_asleep = false;
    bool m_menuReadySent = false;

    // UI modules & fonts
    TopCategoryBar m_topBar;
    FlowCarousel m_carousel;
    CartridgeSlotView m_slotView;
    CartridgeArtCache m_artCache;
    cards::XciManager m_xci;
    cards::Audio m_audio;

    nxui::Font m_tabFont;
    nxui::Font m_titleFont;
    nxui::Font m_subFont;
    nxui::Font m_menuFont;

#ifdef SWITCHU_MENU
    AppletLauncher m_launcher;
#endif

    // Category state
    Category m_category = Category::Cartridges;
    std::array<std::vector<cards::Game>, kCatCount> m_lists{};
    std::vector<cards::Game> m_rawInstalledGames;
    std::array<int, kCatCount> m_sel{0, 0, 0};
    std::array<float, kCatCount> m_scroll{0.f, 0.f, 0.f};

    // State machine & animations
    FlowState m_state = FlowState::Idle;
    float m_time = 0.f;
    float m_slotVis = 0.f;
    float m_insertT = 0.f;
    float m_ledErrorTimer = 0.f;
    float m_hotplugTimer = 0.f;
    float m_introAlpha = 0.f;

    // Pending cartridge/app transitions
    std::string m_mountingPath;
    std::string m_pendingMountPath;
    std::function<void()> m_pendingAfterClose;

    // Input state (repeat + R tap vs R+A Title Override)
    int m_repeatDir = 0;
    float m_repeatTimer = 0.f;
    bool m_rDown = false;
    bool m_rConsumed = false;
    float m_rPressedAt = 0.f;

    // Touch drag state
    bool m_touchOnCarousel = false;
    bool m_touchDragging = false;
    float m_touchStartScroll = 0.f;

    // Background async jobs
    std::future<void> m_xciScanJob;
    std::future<LoadedLists> m_listsJob;
    std::future<cards::XciMountResult> m_mountJob;
    std::future<std::string> m_ejectJob;
    std::future<bool> m_usbPollJob;
    bool m_mountResultReady = false;
    cards::XciMountResult m_mountResult{};
    bool m_ejectResultReady = false;
    std::string m_ejectStatus;

    // Overlay (Plus quick menu / confirmation dialog)
    bool m_overlayOpen = false;
    std::string m_overlayTitle;
    std::vector<QuickOption> m_overlayItems;
    int m_overlaySel = 0;

    // Subtle toast banner
    std::string m_toastMsg;
    bool m_toastError = false;
    float m_toastTimer = 0.f;

    // Active Nintendo Switch user profile (required for games with needs_user=1 like MK8D)
    AccountUid m_selectedUid{};
    std::string m_selectedUserName;
};

} // namespace xciflow
