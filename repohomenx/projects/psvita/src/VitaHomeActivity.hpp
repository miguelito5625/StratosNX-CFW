#pragma once

#include "Library.hpp"
#include "VitaArtCache.hpp"
#include "VitaAudio.hpp"
#include "VitaBubbleGrid.hpp"
#include "VitaLiveAreaCard.hpp"
#include "VitaStatusBar.hpp"
#include "VitaWaveBackground.hpp"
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
#include <vector>

namespace psvita {

// Crash watchdog counter for PS Vita theme (same safety pattern as CardsNX & XCIFlow:
// 2 consecutive early crashes fall back to HomeNX's default HOME until the next reboot).
inline constexpr const char* kPsVitaStarting = "sdmc:/config/SwitchU/psvita_starting";

// PlayStation Vita LiveArea HOME theme for HomeNX on Nintendo Switch.
// Completely independent of HomeNX, CardsNX and XCIFlow while reusing HomeNX's
// AppletLauncher, SettingsScreen, Library, XciManager, and control_cache infrastructure.
class VitaHomeActivity final : public nxui::Activity {
public:
    explicit VitaHomeActivity(std::uint64_t suspendedId = 0, bool appRunning = false,
                              bool atBoot = true, bool fromApplet = false);
    ~VitaHomeActivity() override = default;

    bool onCreate() override;
    void onDestroy() override;
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& r) override;
    bool wantsFullRate() const override;
    bool supportsDeepIdle() const override { return false; }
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

    struct UsbEnterAnim {
        float delay = 0.f;
        float elapsed = 0.f;
        float duration = 0.34f;
        bool sfxPlayed = false;
    };

    struct TitleUserPolicy {
        std::uint8_t account = 1;
        std::uint8_t option = 0;
        bool known = false;
    };

    struct NextendoBatchResult {
        bool ok = false;
        std::map<std::uint64_t, int> counts;
    };

    struct NextendoSingleResult {
        std::uint64_t titleId = 0;
        bool ok = false;
        bool supported = false;
        int players = -1;
    };

    static constexpr int kCatCount = static_cast<int>(VitaCategory::Count);

    std::vector<cards::Game>& activeList() { return m_lists[static_cast<std::size_t>(m_category)]; }
    const std::vector<cards::Game>& activeList() const { return m_lists[static_cast<std::size_t>(m_category)]; }
    int& activeSel() { return m_sel[static_cast<std::size_t>(m_category)]; }
    int activeSel() const { return m_sel[static_cast<std::size_t>(m_category)]; }
    float& activePageScroll() { return m_pageScroll[static_cast<std::size_t>(m_category)]; }
    float activePageScroll() const { return m_pageScroll[static_cast<std::size_t>(m_category)]; }
    const cards::Game* focusedItem() const;

    // Catalog building & navigation
    void applyXciListUpdate(std::vector<cards::Game> newList, bool animateUsbDelta, bool preserveFocus);
    void rebuildAllLists(bool preserveFocus);
    void switchCategory(int delta);
    void setCategory(VitaCategory cat);
    void selectIndex(int idx, bool playSfx = true, bool pageChangedSfx = false);
    void jumpPage(int delta);
    void pushRecentLiveAreaId(std::uint64_t id);
    void activateBubble(const cards::Game& g, bool titleOverride = false);

    // Async scans & telemetry
    void startInitialScans();
    void startXciScan(bool forceRefresh);
    void startInstalledRefresh();
    void startStorageRefresh();
    void loadNextendoDiskCache();
    bool ensureNextendoNetworkReady();
    void startNextendoGridPoll();
    void startNextendoLivePoll(std::uint64_t titleId);
    void updateNextendoPolling();
    VitaLiveAreaCard::NextendoStatus buildLiveAreaNextendoStatus(const cards::Game& g) const;
    void updateLocalClock();
    void updateSystemStatus();
    void updateOperationMode();
    int findMountedIndexIn(const std::vector<cards::Game>& list) const;
    int findRunningIndexIn(const std::vector<cards::Game>& list) const;
    bool isBusy() const { return m_opState != OpState::Idle; }
    bool hasMountedCartridge() const;

    // XCI & app launch flow
    void beginMount(const cards::Game& g);
    void beginEject(const std::string& thenMountPath = {});
    void launchMountedCartridge(const cards::Game& g);
    void launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid);
    void launchInstalledApp(const cards::Game& g, bool titleOverride);
    void launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool titleOverride);
    void launchAppletNro(const cards::Game& g);

    // User profile selection (Switch NACP policy compliant)
    TitleUserPolicy queryTitleUserPolicy(std::uint64_t titleId) const;
    void resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
                              std::function<void(AccountUid)> launchWithUid);
    void initDefaultUserFast();
    void ensureUsersLoaded();
    void ensureUserAvatarTextures();
    AccountUid defaultUserUid() const;
    void saveSelectedUserPreference(AccountUid uid) const;
    void openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked);
    void closeUserPicker();
    void confirmUserPickerSelection(int idx);
    void updateUserPickerInput();
    void drawUserPicker(nxui::Renderer& r);

    // LiveArea Card input & actions
    void handleLiveAreaAction(VitaLiveAreaCard::Action action);
    void updateLiveAreaInput();

    // Quick Menu (+), Console Settings & Dialogs
    void openQuickMenu();
    void openThemeSwitchMenu();
    void openConfirmClose(std::uint64_t runningTid, const std::string& nextName,
                          std::function<void()> onClosed);
    void openConfirmCloseOnly(std::uint64_t runningTid, const std::string& appName);
    void closeOverlay();
    void updateOverlayInput();
    void drawOverlay(nxui::Renderer& r);
    void ensureConsoleSettings();
    void openConsoleSettings();
    void launchControllerSync();
    void saveFrontendAndPromptReboot(const char* styleId, const char* displayName);

    // Drawing helpers
    void drawBottomGuide(nxui::Renderer& r);
    void drawEmptyState(nxui::Renderer& r);
    void drawToast(nxui::Renderer& r);
    void showToast(const std::string& msg, bool isError = false, float durationSec = 2.8f);

    // State persistence & daemon events
    void loadViewState();
    void saveViewState() const;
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
    bool m_initialScansStarted = false;
    bool m_skipAutoXciScan = false;
    bool m_skipAutoInstalledRefresh = false;
    bool m_isTvMode = false;

    // PS Vita visual & audio modules
    VitaWaveBackground m_waveBg;
    VitaStatusBar m_statusBar;
    VitaBubbleGrid m_bubbleGrid;
    VitaLiveAreaCard m_liveArea;
    VitaArtCache m_artCache;
    VitaAudio m_audio;

    // Shared HomeNX data & system bridges
    cards::XciManager m_xci;
    AppletLauncher m_launcher;

    nxui::Font m_titleFont;
    nxui::Font m_subFont;
    nxui::Font m_badgeFont;
    nxui::Font m_menuFont;

    // Console settings overlay (lazy-initialized on demand)
    nxui::Theme m_settingsTheme = nxui::Theme::dark();
    std::shared_ptr<SettingsScreen> m_settings;
    std::shared_ptr<OverlayDialog> m_dialog;
    bool m_i18nReady = false;

    // Raw & categorized item lists
    std::vector<cards::Game> m_xciGames;
    std::vector<cards::Game> m_rawInstalledGames;
    std::vector<cards::Game> m_installedApps;
    std::vector<cards::Game> m_nroApps;

    VitaCategory m_category = VitaCategory::Games;
    std::array<std::vector<cards::Game>, kCatCount> m_lists{};
    std::array<int, kCatCount> m_sel{0, 0, 0};
    std::array<float, kCatCount> m_pageScroll{0.f, 0.f, 0.f};
    std::array<float, kCatCount> m_pageScrollVel{0.f, 0.f, 0.f};
    float m_edgeBounceY = 0.f;
    float m_edgeBounceVel = 0.f;
    float m_preferredX = 0.f;
    std::vector<std::uint64_t> m_recentLiveIds;

    // Sequential randomized USB hot-plug Zoom-In / Zoom-Out animations
    bool m_hasUsbBaseline = false;
    std::unordered_map<std::string, UsbEnterAnim> m_usbEnterAnims;
    std::vector<VitaBubbleGrid::UsbExitBubble> m_usbExitingBubbles;
    float m_lastUsbPopSfxTime = -10.f;

    // Theme preferences persisted in psvita_state.json
    int m_wavePaletteIdx = 0;
    bool m_musicEnabled = true;
    bool m_nextendoEnabled = true;

    // Nextendo online player tracking (shared disk cache + async grid & LiveArea polling)
    std::map<std::uint64_t, int> m_nextendoPlayers;
    bool m_nextendoHasData = false;
    float m_nextendoLastUpdateTime = -1000.f;
    float m_nextendoNextGridPollAt = 6.0f;
    float m_nextendoNextLivePollAt = 0.f;
    std::uint64_t m_nextendoLiveLastTid = 0;
    float m_nextendoLiveLastUpdateTime = -1000.f;
    bool m_wasWifiConnected = false;
    std::atomic<bool> m_nextendoStop{false};
    std::mutex m_netMu;
    bool m_netStarted = false;

    // State machine & timers
    OpState m_opState = OpState::Idle;
    float m_time = 0.f;
    float m_introAlpha = 0.f;
    float m_actionCooldown = 0.f;
    float m_hotplugTimer = 0.f;
    float m_clockTimer = 0.f;
    float m_sysStatusTimer = 0.f;
    bool m_nifmReady = false;

    std::string m_pendingMountPath;
    std::function<void()> m_pendingAfterClose;

    // Input repeat & R+A Title Override handling
    int m_repeatDx = 0;
    int m_repeatDy = 0;
    float m_repeatTimer = 0.f;
    bool m_rDown = false;
    bool m_rConsumed = false;
    float m_rPressedAt = 0.f;

    // Touchscreen vertical swipe state (authentic PS Vita vertical page swipe)
    bool m_touchOnGrid = false;
    bool m_touchSwiping = false;
    float m_touchStartPageScroll = 0.f;

    // Background async jobs
    std::future<void> m_xciScanJob;
    std::future<LoadedLists> m_listsJob;
    std::future<cards::XciStorageSummary> m_storageJob;
    std::future<std::vector<cards::User>> m_usersJob;
    std::future<cards::XciMountResult> m_mountJob;
    std::future<std::string> m_ejectJob;
    std::future<bool> m_usbPollJob;
    std::future<NextendoBatchResult> m_nextendoGridJob;
    std::future<NextendoSingleResult> m_nextendoLiveJob;
    bool m_xciScanWasForced = false;

    // Telemetry
    VitaStatusBar::ClockState m_clock{};
    VitaStatusBar::SystemStatus m_sysStatus{};
    cards::XciStorageSummary m_storageSummary{};

    // Overlay quick menu / confirmation dialog
    bool m_overlayOpen = false;
    std::string m_overlayTitle;
    std::vector<QuickOption> m_overlayItems;
    int m_overlaySel = 0;

    // User Picker modal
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

    // Toast banner
    std::string m_toastMsg;
    bool m_toastError = false;
    float m_toastTimer = 0.f;

    // Active Switch user profile
    AccountUid m_selectedUid{};
    std::string m_selectedUserName;
};

} // namespace psvita
