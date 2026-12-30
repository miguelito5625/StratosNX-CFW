#pragma once

#include "Audio.hpp"
#include "CartridgeArt.hpp"
#include "JingleManager.hpp"
#include "Library.hpp"
#include "QLaunchArcOverlay.hpp"
#include "QLaunchHomeBackdrop.hpp"
#include "QLaunchLaunchAnim.hpp"
#include "QLaunchMountAnim.hpp"
#include "QLaunchPowerMenu.hpp"
#include "QLaunchSettingsScreen.hpp"
#include "TopCategoryBar.hpp"
#include "XciManager.hpp"

#include <nxui/Activity.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

#include "launcher/AppletLauncher.hpp"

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

namespace qlaunchmod {

// Crash watchdog counter for qLaunch Mod (2 consecutive early crashes fall back
// safely to HomeNX's default HOME until the next reboot).
inline constexpr const char* kQLaunchModStarting = "sdmc:/config/SwitchU/qlaunchmod_starting";

// Classic Switch qlaunch HOME Menu with minimalist animated arched cartridge overlay.
// Full functional parity with XCIFlow for XCI mounting/unmounting/launching, installed
// apps, NRO homebrew, NACP user selection, USB hot-plug, Nextendo, and theme switching.
class QLaunchModActivity final : public nxui::Activity {
public:
    explicit QLaunchModActivity(std::uint64_t suspendedId = 0, bool appRunning = false,
                                bool atBoot = true, bool fromApplet = false);
    ~QLaunchModActivity() override = default;

    bool onCreate() override;
    void onDestroy() override;
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& r) override;
    bool wantsFullRate() const override;
    bool supportsDeepIdle() const override { return true; }
    nxui::Widget* focusRoot() override;

private:
    enum class OpState {
        Idle,
        Mounting,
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
        std::vector<std::uint64_t> refreshedIconIds;
    };

    struct NextendoBatchResult {
        bool ok = false;
        std::map<std::uint64_t, int> counts;
    };

    struct UsbEnterAnim {
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.36f;
    };

    struct UsbExitAnim {
        std::uint64_t id = 0;
        float relD = 0.f;
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.32f;
    };

    struct TitleUserPolicy {
        std::uint8_t account = 1;
        std::uint8_t option = 0;
        bool known = false;
    };

    static constexpr int kCatCount = static_cast<int>(OverlayCategory::Count);

    std::vector<cards::Game>& activeList() { return m_lists[static_cast<std::size_t>(m_category)]; }
    const std::vector<cards::Game>& activeList() const { return m_lists[static_cast<std::size_t>(m_category)]; }
    int& activeSel() { return m_sel[static_cast<std::size_t>(m_category)]; }
    int activeSel() const { return m_sel[static_cast<std::size_t>(m_category)]; }
    float& activeScroll() { return m_scroll[static_cast<std::size_t>(m_category)]; }
    float activeScroll() const { return m_scroll[static_cast<std::size_t>(m_category)]; }
    const cards::Game* focusedOverlayItem() const;
    xciflow::ArtStyle activeArtStyle() const;

    // Overlay open/close & navigation
    void openArcOverlay(OverlayCategory cat, bool playSfx = true);
    void closeArcOverlay(bool playSfx = true);
    void switchCategory(int delta);
    void setCategory(OverlayCategory cat, bool playSfx = true);
    void selectOverlayIndex(int idx, bool playSfx = true, bool allowLimitSfx = false);
    void activateFocusedOverlayItem(bool titleOverride = false);
    void activateHomeTile(int idx, bool titleOverride = false);
    void activateHomeAction(int idx);
    void setCartridgeSoundsEnabled(bool enabled);
    void toggleDarkMode();

    // Lists, prefetching, telemetry
    void startInitialScans();
    void startXciScan(bool forceRefresh);
    void startInstalledRefresh(bool syncForwarderIcons = false, bool refreshFromNs = true);
    void startStorageRefresh();
    void ensureJinglesStarted();
    void applyCartridgeListUpdate(std::vector<cards::Game> newList, bool animateUsbDelta, bool preserveFocus);
    void rebuildOverlayCartridgeList(bool preserveFocus);
    void rebuildFilteredInstalled();
    void rebuildHomeRowTiles();
    void prefetchArt();
    void maintainFontCaches(bool force = false);

    void loadNextendoDiskCache();
    bool ensureNextendoNetworkReady();
    void startNextendoPoll();
    void updateNextendoPolling();
    void updateLocalClock(bool requestRedrawOnChange);
    void updateSystemStatus(bool requestRedrawOnChange);

    const cards::Game* findMountedCartridge() const;
    int findMountedCartridgeIndex() const;
    int findRunningIndexIn(const std::vector<cards::Game>& list) const;
    void computeEjectCarouselLanding(const cards::Game& mountedCart,
                                     int& outInsertIdx,
                                     float& outReturnD,
                                     bool& outShiftLeft) const;
    float insertedBubbleAlpha() const;
    bool isBusy() const { return m_opState != OpState::Idle || m_mountAnim.active() || m_launchAnim.active(); }
    bool hasMountedCartridge() const;
    void clearTransientInputState();

    // XCI mount/unmount & launching
    void beginMount(const cards::Game& g);
    void beginEject(const std::string& thenMountPath = {});
    void beginLaunchTransition(const cards::Game& g, std::uint64_t launchTid, AccountUid uid,
                               bool isResume, bool isCartridge);
    void executeLaunchHandoff();
    void drawLaunchTransition(nxui::Renderer& r);
    void launchMountedCartridge(const cards::Game& g);
    void launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid);
    void launchInstalledApp(const cards::Game& g, bool titleOverride);
    void launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool titleOverride);
    void launchAppletNro(const cards::Game& g);

    // User profile selection (official NACP policy)
    TitleUserPolicy queryTitleUserPolicy(std::uint64_t titleId) const;
    void resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
                              std::function<void(AccountUid)> launchWithUid);
    void initDefaultUserFast();
    void ensureUsersLoaded();
    void ensureUserAvatarTextures();
    const nxui::Texture* activeUserAvatarTex() const;
    AccountUid defaultUserUid() const;
    void saveSelectedUserPreference(AccountUid uid) const;
    void openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked);
    void closeUserPicker();
    void confirmUserPickerSelection(int idx);
    void updateUserPickerInput();
    void drawUserPicker(nxui::Renderer& r);

    // Modals: Quick Menu (+), Theme Switcher, Power Menu, Confirm Close, Settings
    void openQuickMenu(int preserveSel = -1, bool playOpenSfx = true);
    void openThemeSwitchMenu();
    void openPowerMenu();
    void openConfirmClose(std::uint64_t runningTid, const std::string& nextName,
                          std::function<void()> onClosed);
    void openConfirmCloseOnly(std::uint64_t runningTid, const std::string& appName);
    void openCloseDialog(std::uint64_t runningTid, const std::string& line1, const std::string& line2,
                         std::function<void()> onConfirmClose);
    void closeCloseDialog(bool confirmed);
    void updateCloseDialogInput();
    void drawCloseDialog(nxui::Renderer& r);
    void closeModal();
    void updateModalInput();
    void drawModal(nxui::Renderer& r);
    void ensurePowerMenu();
    void ensureConsoleSettings();
    void openConsoleSettings();
    void launchControllerSync();
    void saveFrontendAndPromptReboot(const char* styleId, const char* displayName);

    // Input handlers
    void updateArcOverlayInput(float dt);
    void updateHomeBaseInput(float dt);

    // Toast & persistence
    void showToast(const std::string& msg, bool isError = false, float durationSec = 2.8f);
    void drawToast(nxui::Renderer& r);
    void loadViewState();
    void saveViewState() const;

    // Daemon helpers
    void pumpDaemon();
    void handleHomeButton();
    std::uint64_t runningTitleId() const;
    bool isTitleRunning(std::uint64_t tid) const;

    // Startup flags
    std::uint64_t m_startSuspended = 0;
    bool m_startRunning = false;
    bool m_atBoot = true;
    bool m_fromApplet = false;
    bool m_startedOk = false;
    bool m_asleep = false;
    bool m_menuReadySent = false;
    bool m_audioStarted = false;
    bool m_jinglesStarted = false;
    bool m_backdropIconsStarted = false;
    bool m_initialScansStarted = false;
    bool m_skipAutoXciScan = false;
    bool m_skipAutoInstalledRefresh = false;
    bool m_deferredResumeScans = false;

    // Visual & platform modules
    QLaunchHomeBackdrop m_backdrop;
    QLaunchArcOverlay m_arcOverlay;
    xciflow::CartridgeArtCache m_artCache;
    cards::XciManager m_xci;
    cards::Audio m_audio;
    xciflow::JingleManager m_jingles;
    AppletLauncher m_launcher;

    nxui::Font m_titleFont;
    nxui::Font m_subFont;
    nxui::Font m_badgeFont;
    nxui::Font m_menuFont;

    // Authentic Nintendo Switch System Settings & Power Options screens (exclusive to qLaunch Mod)
    QLaunchSettingsScreen m_qSettings;
    bool m_qSettingsReady = false;
    QLaunchPowerMenu m_powerMenu;
    bool m_powerMenuReady = false;
    bool m_uiSoundsEnabled = true;
    int m_uiSoundVolume = 85;

    // Lists
    OverlayCategory m_category = OverlayCategory::Cartridges;
    std::vector<cards::Game> m_allCartridges; // Full scanned XCI list (including mounted)
    std::array<std::vector<cards::Game>, kCatCount> m_lists{}; // m_lists[0] excludes currently mounted XCI
    std::vector<cards::Game> m_rawInstalledGames;
    std::vector<HomeTileEntry> m_homeTiles;
    std::array<int, kCatCount> m_sel{0, 0, 0};
    std::array<float, kCatCount> m_scroll{0.f, 0.f, 0.f};

    // Base HOME focus state (active when overlay is closed)
    HomeFocusZone m_homeFocusZone = HomeFocusZone::Actions;
    int m_homeTileSel = 0;
    float m_homeTileScroll = 0.f;
    int m_homeActionSel = 0;
    bool m_darkMode = false;

    // Overlay open/close animation state
    bool m_overlayOpenTarget = false;
    float m_overlayAnim = 0.f;
    float m_overlayAnimDur = 0.48f;
    float m_pillCrossfade = 1.f;
    float m_time = 0.f;
    float m_actionCooldown = 0.f;
    float m_hotplugTimer = 0.f;

    // Operation state machine & top-right virtual slot eject/swap/insert choreography
    static constexpr float kInsertedBubbleDur = 3.6f;
    OpState m_opState = OpState::Idle;
    MountAnimState m_mountAnim{};
    LaunchAnimState m_launchAnim{};
    AccountUid m_launchUid{};
    std::string m_launchTitleName;
    std::string m_mountTargetName;
    float m_insertedBubbleTimer = 0.f;
    cards::XciMountResult m_mountResult{};
    std::string m_ejectResultStatus;
    std::string m_pendingMountPath;
    std::function<void()> m_pendingAfterClose;

    // Input repeat & touch state
    int m_repeatDir = 0;
    float m_repeatTimer = 0.f;
    bool m_rDown = false;
    bool m_rConsumed = false;
    bool m_touchOnArc = false;
    bool m_touchDragging = false;
    float m_touchStartScroll = 0.f;

    // Background async jobs
    std::future<void> m_xciScanJob;
    std::future<LoadedLists> m_listsJob;
    std::future<cards::XciStorageSummary> m_storageJob;
    std::future<std::vector<QLaunchHomeBackdrop::LoadedActionIcon>> m_backdropIconsJob;
    std::future<std::vector<cards::User>> m_usersJob;
    std::future<cards::XciMountResult> m_mountJob;
    std::future<std::string> m_ejectJob;
    std::future<bool> m_usbPollJob;
    std::future<NextendoBatchResult> m_nextendoJob;
    bool m_xciScanWasForced = false;

    // Live clock & status
    int m_hour24 = 14;
    int m_minute = 16;
    float m_clockTimer = 0.f;
    bool m_nifmReady = false;
    xciflow::TopCategoryBar::SystemStatus m_sysStatus{};
    float m_sysStatusTimer = 0.f;
    cards::XciStorageSummary m_storageSummary{};

    // Modal (Quick Menu / Theme Switch / Power)
    bool m_modalOpen = false;
    std::string m_modalTitle;
    std::vector<QuickOption> m_modalItems;
    int m_modalSel = 0;
    float m_modalWarmupTimer = 0.f;
    std::uint64_t m_lastFontTrimTick = 0;

    // Authentic Nintendo Switch qlaunch "Close Software" confirmation dialog (pressed X on running app)
    bool m_closeDlgOpen = false;
    bool m_closeDlgClosing = false;
    bool m_closeDlgConfirmPending = false;
    float m_closeDlgAnim = 0.f;
    int m_closeDlgSel = 1; // 0 = Cancelar, 1 = Cerrar (Switch default)
    std::uint64_t m_closeDlgArtId = 0;
    std::string m_closeDlgLine1;
    std::string m_closeDlgLine2;
    std::function<void()> m_closeDlgOnConfirm;

    // Visual Nintendo Switch style User Picker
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

    // USB hot-plug enter/exit animations
    bool m_hasUsbBaseline = false;
    std::unordered_map<std::string, UsbEnterAnim> m_usbEnterAnims;
    std::vector<UsbExitAnim> m_usbExitingCarts;

    // Toast notification
    std::string m_toastMsg;
    bool m_toastError = false;
    float m_toastTimer = 0.f;

    // Active Nintendo Switch user profile
    AccountUid m_selectedUid{};
    std::string m_selectedUserName;

    // Nextendo online player counts & per-cartridge navigation jingle preference
    bool m_nextendoEnabled = true;
    bool m_cartridgeSoundsEnabled = true;
    std::map<std::uint64_t, int> m_nextendoPlayers;
    bool m_nextendoHasData = false;
    float m_nextendoNextPollAt = 6.0f;
    bool m_wasWifiConnected = false;
    std::atomic<bool> m_nextendoStop{false};
    std::mutex m_netMu;
    bool m_netStarted = false;
};

} // namespace qlaunchmod
