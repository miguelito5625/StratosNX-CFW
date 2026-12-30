#pragma once

#include "Audio.hpp"
#include "BannerArtCache.hpp"
#include "BoxArtDownloader.hpp"
#include "CartridgeArt.hpp"
#include "CartridgeSlotView.hpp"
#include "FlowCarousel.hpp"
#include "JingleManager.hpp"
#include "LayoutManager.hpp"
#include "Library.hpp"
#include "TopCategoryBar.hpp"
#include "WiiChannelView.hpp"
#include "XciManager.hpp"

#include <nxui/Activity.hpp>
#include <nxui/Theme.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

#include "launcher/AppletLauncher.hpp"
#include "settings/SettingsScreen.hpp"
#include "widgets/OverlayDialog.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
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
    nxui::Widget* focusRoot() override;

private:
    enum class FlowState {
        Idle,
        Mounting,
        Mounted,
        Reverting,
        Ejecting,
        Launching,
    };

    struct QuickOption {
        std::string label;
        std::function<void()> run;
        bool danger = false;
        bool isToggle = false;
        bool toggleOn = false;
    };

    struct UserProfile {
        AccountUid uid{};
        std::string name;
        std::vector<std::uint8_t> jpeg;
        std::unique_ptr<nxui::Texture> avatarTex;
        bool avatarTried = false;
    };

    struct LoadedLists {
        std::vector<cards::Game> rawGames;
        std::vector<cards::Game> nroApps;
    };

    struct NextendoBatchResult {
        bool ok = false;
        cards::OnlineCountsSnapshot snap;
    };

    struct UsbEnterAnim {
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.38f;
    };

    struct UsbExitAnim {
        std::uint64_t id = 0;
        float relD = 0.f;
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.34f;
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
    void cycleCartridgeLayout();
    void requestBannerForFocused();
    void setCartridgeSoundsEnabled(bool enabled);
    void activateFocusedItem(bool titleOverride = false);
    ArtStyle activeArtStyle() const;
    ArtStyle renderArtStyle() const;
    bool isBoxCaseMode() const;
    bool isWiiChannelMode() const;
    float currentWiiMix() const;
    void prefetchActiveArt();
    void updateWiiChannelInput(float dt);
    void moveWiiGridSelection(int dCol, int dRow);
    void flipWiiPage(int deltaPage);
    void stepFullScreenChannel(int delta);
    void maintainFontCaches(bool force = false);

    // Data loading & XCI operations
    void startInitialScans();
    void startXciScan(bool forceRefresh);
    void startInstalledRefresh();
    void startStorageRefresh();
    void loadNextendoDiskCache();
    bool ensureNextendoNetworkReady();
    void startNextendoPoll();
    void updateNextendoPolling();
    void updateLocalClock(bool requestRedrawOnChange);
    void updateSystemStatus(bool requestRedrawOnChange);
    void initAmbientGlowTexture();
    void applyCartridgeListUpdate(std::vector<cards::Game> newList, bool animateUsbDelta, bool preserveFocus);
    void rebuildFilteredInstalled();
    void syncMountedCartridgeState(bool focusIfMounted);
    int findMountedCartridgeIndex() const;
    int findRunningInstalledIndex() const;
    bool isBusy() const;
    bool hasMountedCartridge() const;
    void clearTransientInputState();
    void setInsertTarget(float target, float fullDuration);
    void snapSlotState(bool inserted, int cartIdx);
    void stepInsertTween(float dt);
    void triggerInsertImpact();
    nxui::Color resolveSlotAccentTarget() const;

    void beginMount(const cards::Game& g);
    void beginEject(const std::string& thenMountPath = {});
    void launchMountedCartridge(const cards::Game& g);
    void launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid);
    void launchInstalledApp(const cards::Game& g, bool titleOverride);
    void launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool titleOverride);
    void launchAppletNro(const cards::Game& g);

    // Original Switch HOME style user selection (NACP startup_user_account / option)
    struct TitleUserPolicy {
        std::uint8_t account = 1;
        std::uint8_t option = 0;
        bool known = false;
    };
    TitleUserPolicy queryTitleUserPolicy(std::uint64_t titleId) const;
    void resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
                              std::function<void(AccountUid)> launchWithUid);
    void ensureUsersLoaded();
    void ensureUserAvatarTextures();
    void openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked);
    void closeUserPicker();
    void confirmUserPickerSelection(int idx);
    void updateUserPickerInput();
    void drawUserPicker(nxui::Renderer& r);
    void saveSelectedUserPreference(AccountUid uid) const;

    // Quick menu (+) & confirmation overlay
    void openQuickMenu(int preserveSel = -1, bool playOpenSfx = true);
    void ensureConsoleSettings();
    void openConsoleSettings();
    void launchControllerSync();
    void openConfirmClose(std::uint64_t runningTid, const std::string& nextName,
                          std::function<void()> onClosed);
    void openConfirmCloseOnly(std::uint64_t runningTid, const std::string& appName);
    void closeOverlay();
    void updateOverlayInput();
    void drawOverlay(nxui::Renderer& r);
    void drawBackground(nxui::Renderer& r);
    void drawToast(nxui::Renderer& r);
    void drawViewModeHint(nxui::Renderer& r);
    void drawEmptyState(nxui::Renderer& r);
    void showToast(const std::string& msg, bool isError = false, float durationSec = 3.2f);

    // View persistence for instant HOME return
    void loadViewState();
    void saveViewState() const;

    // Daemon & platform helpers
    void pumpDaemon();
    void handleHomeButton();
    void initDefaultUserFast();
    std::uint64_t runningTitleId() const;
    bool isTitleRunning(std::uint64_t tid) const;
    AccountUid defaultUserUid() const;
    void saveFrontendAndPromptReboot(const char* styleId, const char* displayName);

    // Startup flags & deferred boot tasks
    std::uint64_t m_startSuspended = 0;
    bool m_startRunning = false;
    bool m_atBoot = true;
    bool m_fromApplet = false;
    bool m_startedOk = false;
    bool m_asleep = false;
    bool m_menuReadySent = false;
    bool m_audioStarted = false;
    bool m_initialScansStarted = false;
    bool m_skipAutoXciScan = false;
    bool m_skipAutoInstalledRefresh = false;

    // UI modules & fonts
    TopCategoryBar m_topBar;
    FlowCarousel m_carousel;
    WiiChannelView m_wiiView;
    CartridgeSlotView m_slotView;
    CartridgeArtCache m_artCache;
    BannerArtCache m_bannerCache;
    LayoutManager m_layoutManager;
    cards::XciManager m_xci;
    cards::Audio m_audio;
    JingleManager m_jingles;
    BoxArtDownloader m_boxArt;

    nxui::Font m_tabFont;
    nxui::Font m_titleFont;
    nxui::Font m_subFont;
    nxui::Font m_menuFont;

    AppletLauncher m_launcher;

    // Console settings overlay (lazy-initialized on demand)
    nxui::Theme m_settingsTheme = nxui::Theme::dark();
    std::shared_ptr<SettingsScreen> m_settings;
    std::shared_ptr<OverlayDialog> m_dialog;
    bool m_i18nReady = false;

    // Category state
    Category m_category = Category::Cartridges;
    std::array<std::vector<cards::Game>, kCatCount> m_lists{};
    std::vector<cards::Game> m_rawInstalledGames;
    std::array<int, kCatCount> m_sel{0, 0, 0};
    std::array<float, kCatCount> m_scroll{0.f, 0.f, 0.f};

    // State machine & animations
    FlowState m_state = FlowState::Idle;
    float m_time = 0.f;
    int   m_slotCartIndex = -1;
    float m_slotVis = 0.f;
    float m_slotGlow = 0.f;
    float m_slotImpactFlash = 0.f;
    float m_labelAlpha = 0.f;
    float m_insertPos = 0.f;
    float m_insertFrom = 0.f;
    float m_insertTo = 0.f;
    float m_insertTweenT = 1.f;
    float m_insertTweenDur = 0.34f;
    bool  m_insertImpactFired = false;
    float m_lastInsertSfxTime = -10.f;
    float m_actionCooldown = 0.f;
    float m_hotplugTimer = 0.f;
    float m_introAlpha = 0.f;
    nxui::Color m_slotAccent = CartridgeSlotView::defaultAccent();
    SlotParticlePool m_slotParticles;

    // Pending cartridge/app transitions
    std::string m_mountingPath;
    std::string m_pendingMountPath;
    std::function<void()> m_pendingAfterClose;

    // Input state (repeat + R tap vs R+A Title Override)
    int m_repeatDir = 0;
    float m_repeatTimer = 0.f;
    int m_repeatDirY = 0;
    float m_repeatTimerY = 0.f;
    bool m_wiiTouchSwiped = false;
    bool m_rDown = false;
    bool m_rConsumed = false;
    float m_rPressedAt = 0.f;

    // Touch drag state
    bool m_touchOnCarousel = false;
    bool m_touchDragging = false;
    bool m_touchOnSettingsBtn = false;
    bool m_touchOnActionBtn = false;
    bool m_touchOnViewHint = false;
    nxui::Rect m_viewHintRect{};
    float m_touchStartScroll = 0.f;

    // Background async jobs
    std::future<void> m_xciScanJob;
    std::future<LoadedLists> m_listsJob;
    std::future<cards::XciStorageSummary> m_storageJob;
    std::future<std::vector<cards::User>> m_usersJob;
    std::future<cards::XciMountResult> m_mountJob;
    std::future<std::string> m_ejectJob;
    std::future<bool> m_usbPollJob;
    std::future<NextendoBatchResult> m_nextendoJob;
    bool m_xciScanWasForced = false;
    bool m_mountResultReady = false;
    cards::XciMountResult m_mountResult{};
    bool m_ejectResultReady = false;
    std::string m_ejectStatus;

    // Live header telemetry (clock + battery/network + microSD/USB storage)
    TopCategoryBar::ClockState m_clock{};
    float m_clockTimer = 0.f;
    bool m_nifmReady = false;
    TopCategoryBar::SystemStatus m_sysStatus{};
    float m_sysStatusTimer = 0.f;
    cards::XciStorageSummary m_storageSummary{};

    // Dynamic ambient radial glow behind active center cartridge
    nxui::Texture m_ambientGlowTex;
    nxui::Color m_glowCurrent{0.16f, 0.56f, 0.90f, 0.f};
    nxui::Color m_glowTarget{0.16f, 0.56f, 0.90f, 0.f};

    // Overlay (Plus quick menu / confirmation dialog)
    bool m_overlayOpen = false;
    std::string m_overlayTitle;
    std::vector<QuickOption> m_overlayItems;
    int m_overlaySel = 0;
    float m_overlayWarmupTimer = 0.f;
    std::uint64_t m_lastFontTrimTick = 0;

    // Visual Nintendo Switch style User Picker overlay (with smooth zoom + fade animation)
    bool m_userPickerOpen = false;
    bool m_userPickerClosing = false;
    bool m_userPickerConfirmPending = false;
    AccountUid m_userPickerConfirmUid{};
    float m_userPickerAnim = 0.f;
    std::string m_userPickerSubtitle;
    std::function<void(AccountUid)> m_userPickerOnPick;
    int m_userPickerSel = 0;
    std::vector<UserProfile> m_users;
    bool m_usersLoaded = false;

    // USB hot-plug cartridge enter/exit animations
    bool m_hasUsbBaseline = false;
    std::unordered_map<std::string, UsbEnterAnim> m_usbEnterAnims;
    std::vector<UsbExitAnim> m_usbExitingCarts;

    // Subtle toast banner
    std::string m_toastMsg;
    bool m_toastError = false;
    float m_toastTimer = 0.f;

    // Active Nintendo Switch user profile (required for games with needs_user=1 like MK8D)
    AccountUid m_selectedUid{};
    std::string m_selectedUserName;

    // OpenPak + Pando Network online player counts & per-cartridge navigation sound preference
    bool m_nextendoEnabled = true;
    bool m_cartridgeSoundsEnabled = true;
    cards::OnlineCountsMap m_nextendoPlayers;
    bool m_nextendoHasData = false;
    float m_nextendoNextPollAt = 6.0f;
    bool m_wasWifiConnected = false;
    std::atomic<bool> m_nextendoStop{false};
    std::mutex m_netMu;
    bool m_netStarted = false;
};

} // namespace xciflow
