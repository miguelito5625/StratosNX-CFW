#include "XciFlowActivity.hpp"
#include "InstalledAppsFilter.hpp"
#include "Settings.hpp"
#include "XciFlowPrefs.hpp"

#include <nxui/Application.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Input.hpp>
#include "bluetooth/BluetoothManager.hpp"
#include <switchu/control_cache.hpp>

#ifdef SWITCHU_MENU
#include "core/DebugLog.hpp"
#include "smi_commands.hpp"
#include <switchu/ns_ext.hpp>
#include <switchu/smi_helpers.hpp>
#include <switchu/smi_protocol.hpp>
#endif

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <strings.h>
#include <unordered_set>

namespace xciflow {
namespace {

constexpr const char* kFrontendFile     = "sdmc:/config/SwitchU/frontend.txt";
constexpr const char* kViewStateFile    = "sdmc:/config/SwitchU/xciflow_state.json";
constexpr const char* kCardsSettings    = "sdmc:/config/CardsNX/settings.json";
constexpr const char* kNxToggleNro      = "sdmc:/switch/NXToggle/NXToggle.nro";

void pinWorkerCore() {
#ifdef __SWITCH__
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1);
#endif
}

std::string pickFontPath(const char* preferred, const char* fallback) {
    std::error_code ec;
    if (preferred && std::filesystem::exists(preferred, ec)) return preferred;
    if (fallback && std::filesystem::exists(fallback, ec)) return fallback;
    if (std::filesystem::exists("sdmc:/switch/SwitchU/fonts/DejaVuSans.ttf", ec))
        return "sdmc:/switch/SwitchU/fonts/DejaVuSans.ttf";
    return "romfs:/fonts/DejaVuSans.ttf";
}

std::string formatUidHex(AccountUid uid) {
    char buf[33]{};
    std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                  static_cast<unsigned long long>(uid.uid[0]),
                  static_cast<unsigned long long>(uid.uid[1]));
    return buf;
}

bool sameUid(AccountUid a, AccountUid b) {
    return a.uid[0] == b.uid[0] && a.uid[1] == b.uid[1];
}

// Replicates official Nintendo Switch qlaunch rule from NACP:
//   startup_user_account == 0 -> no user selection (forwarders, Mario Strikers, utilities)
//   startup_user_account == 1 && (option & 1) != 0 -> optional/in-game selection
//   startup_user_account == 1 && (option & 1) == 0 -> required before launch (e.g. MK8D)
//   startup_user_account == 2 -> required with NSA before launch
bool nacpRequiresInteractiveUser(std::uint8_t account, std::uint8_t option) {
    return account == 2 || (account == 1 && (option & 1u) == 0);
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

// Smooth ease-out descent with a subtle tactile settle (~2% / ~3.5px) upon reaching half-height
inline float easeInsertSettle(float t) {
    t = std::clamp(t, 0.f, 1.f);
    constexpr float s = 0.72f;
    const float u = t - 1.f;
    return 1.f + (s + 1.f) * u * u * u + s * u * u;
}

// Smooth sinusoidal S-curve used as the master timeline for Box Flow's multi-stage
// open-case -> unclip -> arc -> insert choreography so each phase flows naturally.
inline float easeInOutSine(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return 0.5f - 0.5f * std::cos(layout_metrics::kPi * t);
}

inline float smoothRange(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

std::string normalizeVersionTag(const std::string& raw) {
    std::size_t s = 0;
    while (s < raw.size() && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
    std::size_t e = raw.size();
    while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    if (e <= s) return {};
    std::string trimmed = raw.substr(s, e - s);
    if (trimmed[0] == 'v' || trimmed[0] == 'V') {
        trimmed[0] = 'v';
        return trimmed;
    }
    return "v" + trimmed;
}

void enrichInstalledAndNroMetadata(std::vector<cards::Game>& installed, std::vector<cards::Game>& nros) {
    if (!installed.empty()) {
        std::vector<VgcV2VersionQuery> queries(installed.size());
        for (std::size_t i = 0; i < installed.size(); ++i) {
            queries[i].title_id = installed[i].id;
            std::snprintf(queries[i].current_version, sizeof(queries[i].current_version), "%s",
                          installed[i].version.c_str());
            queries[i].latest_version[0] = '\0';
            queries[i].has_available_update = false;
        }
        vgcV2CheckVersionsDbBatch(queries.data(), queries.size());
        for (std::size_t i = 0; i < installed.size(); ++i) {
            installed[i].xciHasAvailableUpdate = queries[i].has_available_update;
            installed[i].xciLatestVersion = queries[i].latest_version;
        }
    }

    std::error_code ec;
    for (auto& app : nros) {
        if (app.xciSizeBytes == 0 && !app.path.empty()) {
            const auto sz = std::filesystem::file_size(app.path, ec);
            if (!ec && sz > 0) app.xciSizeBytes = static_cast<std::uint64_t>(sz);
            ec.clear();
        }
    }
}

} // namespace

XciFlowActivity::XciFlowActivity(std::uint64_t suspendedId, bool appRunning,
                                 bool atBoot, bool fromApplet)
    : m_startSuspended(suspendedId),
      m_startRunning(appRunning),
      m_atBoot(atBoot),
      m_fromApplet(fromApplet) {}

bool XciFlowActivity::onCreate() {
#ifdef __SWITCH__
    const std::uint64_t tStart = armGetSystemTick();
#endif

#ifdef SWITCHU_MENU
    pdmqryInitialize();
    m_launcher.init({
        [this]() { m_audio.play("hide_modal"); },
        [this]() { app().requestExit(); },
        [this]() {
            saveViewState();
            cards::flushWrites();
            return R_SUCCEEDED(fsdevCommitDevice("sdmc"));
        },
    });
    m_launcher.setStartupStatus(m_startSuspended, m_startRunning);
    // NOTE: Do NOT call AppletLauncher::installBundledApps() here!
    // main.cpp already runs it once on StartupBoot, and calling it in onCreate()
    // byte-compared ~68 MB of .nro files on SD causing a ~2.75s freeze on every HOME press.
#endif

    // Keep dynamic GPU image cache bounded so applet memory stays safe on FW 23.0.1
    u64 total = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) && total > 0) {
        nxui::GpuDevice::setImageBudget(std::clamp<u64>(total / 4, 48ull << 20, 96ull << 20));
    }

    const std::string fontMed  = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-500.ttf",
                                              "romfs:/fonts/DejaVuSans.ttf");
    const std::string fontSemi = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-600.ttf", fontMed.c_str());
    const std::string fontBold = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-700.ttf", fontSemi.c_str());

    m_tabFont.load(app().gpu(), app().renderer(), fontSemi, 22);
    m_titleFont.load(app().gpu(), app().renderer(), fontSemi, 32);
    m_subFont.load(app().gpu(), app().renderer(), fontMed, 19);
    m_menuFont.load(app().gpu(), app().renderer(), fontSemi, 21);

    // Fast IPC-only user initialization (< 1 ms; full profiles + avatars load on worker thread)
    initDefaultUserFast();

#ifdef __SWITCH__
    m_nifmReady = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
#endif
    initAmbientGlowTexture();
    m_bannerCache.initGpuResources(app().gpu(), app().renderer());
    m_wiiView.initGpuResources(app().gpu(), app().renderer());

    // Instant cached lists for frame 0 (no synchronous SD/USB scan on the UI thread)
    m_xci.init();
    m_lists[0] = m_xci.loadQuickList(cards::XciFilter::All);

    cards::XciStorageSummary cachedStorage{};
    bool cachedUsbValid = false;
    std::uint32_t cachedUsbGen = 0;
    std::uint64_t cachedSdFp = 0;
    const bool hasStorageCache = m_xci.loadQuickStorageCache(cachedStorage, cachedUsbValid, cachedUsbGen, &cachedSdFp);

    bool curUsbValid = false;
    std::uint32_t curUsbGen = 0;
    cards::XciManager::peekUsbStateHeader(curUsbValid, curUsbGen);
    const std::uint64_t curSdFp = cards::XciManager::computeSdGamesFingerprint();
    const bool hasDirtyFlag = cards::XciManager::hasRescanFlag();
    const bool usbUnchanged = hasStorageCache &&
                              (curUsbValid == cachedUsbValid) &&
                              (!curUsbValid || curUsbGen == cachedUsbGen);
    const bool sdUnchanged  = hasStorageCache && !hasDirtyFlag &&
                              (cachedSdFp != 0) && (curSdFp == cachedSdFp);

    if (usbUnchanged && sdUnchanged) {
        m_storageSummary = cachedStorage;
        m_xci.seedQuickUsbState(curUsbValid, curUsbGen, cachedStorage, curSdFp);
        m_hasUsbBaseline = true;
        // Returning to HOME with a running cartridge/app: skip full USB rescan when
        // neither vgc_usb_state.bin generation nor microSD /games/ changed.
        m_skipAutoXciScan = (!m_atBoot && !m_lists[0].empty());
    } else {
        m_storageSummary = hasStorageCache ? cachedStorage : m_xci.summary();
        m_skipAutoXciScan = false;
    }

    updateLocalClock(false);
    updateSystemStatus(false);
    startStorageRefresh();

    std::vector<cards::Game> cachedGames, cachedHb;
    if (cards::loadLists(cachedGames, cachedHb)) {
        m_rawInstalledGames = std::move(cachedGames);
        m_lists[2] = filterAppletNroApps(cachedHb);
        rebuildFilteredInstalled();
        if (!m_atBoot && !m_rawInstalledGames.empty()) {
            m_skipAutoInstalledRefresh = true;
        }
    }

    // Restore last viewed tab & selection, then sync if a virtual cartridge is mounted
    // (m_xci.init() already read the current mounted state)
    loadViewState();
    loadNextendoDiskCache();
    m_wasWifiConnected = m_sysStatus.wifiConnected;
    syncMountedCartridgeState(/*focusIfMounted=*/m_atBoot || m_category == Category::Cartridges);
    if (!m_atBoot && m_startRunning && m_startSuspended != 0) {
        const int runIdx = findRunningInstalledIndex();
        if (runIdx >= 0) {
            m_sel[1] = runIdx;
            m_scroll[1] = static_cast<float>(runIdx);
        }
    }

    // Start background texture compositor and prefetch visible window immediately
    m_wiiView.syncSelection(activeSel(), static_cast<int>(activeList().size()), false);
    m_artCache.start(&m_xci, fontBold);
    prefetchActiveArt();
    m_bannerCache.start(&m_xci, [this]() { return ensureNextendoNetworkReady(); });
    requestBannerForFocused();
    m_jingles.setEnabled(m_cartridgeSoundsEnabled, m_audio);
    m_jingles.start([this]() { return ensureNextendoNetworkReady(); });
    m_boxArt.start([this]() { return ensureNextendoNetworkReady(); });

    // Load user profiles & avatars asynchronously on core 1 (never stalls HOME return)
    m_usersJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        return cards::listUsers();
    });

    // Fast initial fade-in on return from game so HOME feels instantaneous
    m_introAlpha = m_atBoot ? 0.f : 0.70f;
    app().requestRedraw();

#ifdef SWITCHU_MENU
    const float ms = static_cast<float>(armTicksToNs(armGetSystemTick() - tStart)) / 1e6f;
    DebugLog::log("[xciflow] onCreate ready in %.1f ms (atBoot=%d xci_quick=%zu apps=%zu nro=%zu skip_xci=%d skip_apps=%d)",
                  ms, m_atBoot ? 1 : 0, m_lists[0].size(), m_lists[1].size(), m_lists[2].size(),
                  m_skipAutoXciScan ? 1 : 0, m_skipAutoInstalledRefresh ? 1 : 0);
#endif
    return true;
}

void XciFlowActivity::onDestroy() {
    m_nextendoStop.store(true, std::memory_order_relaxed);
    saveViewState();
    m_dialog.reset();
    m_settings.reset();
    if (bluetooth::IsDiscovering()) bluetooth::StopDiscovery();
    bluetooth::Finalize();
    m_slotParticles.clear();
    m_artCache.stop();
    m_bannerCache.stop();
    m_jingles.stop(m_audio);
    m_boxArt.stop();

    if (m_mountJob.valid()) m_mountJob.wait();
    if (m_ejectJob.valid()) m_ejectJob.wait();
    if (m_xciScanJob.valid()) m_xciScanJob.wait();
    if (m_listsJob.valid()) m_listsJob.wait();
    if (m_storageJob.valid()) m_storageJob.wait();
    if (m_usersJob.valid()) m_usersJob.wait();
    if (m_usbPollJob.valid()) m_usbPollJob.wait();
    if (m_nextendoJob.valid()) m_nextendoJob.wait();

    if (m_netStarted) {
        cards::stopNetwork();
        m_netStarted = false;
    }

    m_users.clear();
    m_wiiView.clearGpuResources();
    m_ambientGlowTex = nxui::Texture{};
    m_xci.shutdown();
    m_audio.stop();
    cards::flushWrites();

#ifdef __SWITCH__
    if (m_nifmReady) {
        nifmExit();
        m_nifmReady = false;
    }
#endif

#ifdef SWITCHU_MENU
    if (!m_startedOk) {
        std::error_code ec;
        std::filesystem::remove(kXciFlowStarting, ec);
    }
    switchu::menu::smi_cmd::menuClosing();
    pdmqryExit();
#endif
}

bool XciFlowActivity::isBusy() const {
    return m_state == FlowState::Mounting ||
           m_state == FlowState::Reverting ||
           m_state == FlowState::Ejecting ||
           m_state == FlowState::Launching;
}

bool XciFlowActivity::hasMountedCartridge() const {
    return (m_state == FlowState::Mounted) ||
           !m_xci.mountedPath().empty() ||
           (m_xci.mountedTitleId() != 0);
}

void XciFlowActivity::clearTransientInputState() {
    m_repeatDir = 0;
    m_repeatTimer = 0.f;
    m_repeatDirY = 0;
    m_repeatTimerY = 0.f;
    m_wiiTouchSwiped = false;
    m_touchOnCarousel = false;
    m_touchDragging = false;
    m_touchOnSettingsBtn = false;
    m_touchOnActionBtn = false;
    m_touchOnViewHint = false;
    m_rDown = false;
    m_rConsumed = false;
}

void XciFlowActivity::setInsertTarget(float target, float fullDuration) {
    target = std::clamp(target, 0.f, 1.f);
    if (std::abs(m_insertTo - target) < 0.001f) return;
    m_insertFrom = m_insertPos;
    m_insertTo = target;
    m_insertTweenT = 0.f;
    const float dist = std::abs(m_insertTo - m_insertFrom);
    m_insertTweenDur = std::max(0.11f, fullDuration * std::clamp(dist, 0.25f, 1.f));
}

void XciFlowActivity::snapSlotState(bool inserted, int cartIdx) {
    m_slotCartIndex = cartIdx;
    const float v = inserted ? 1.f : 0.f;
    m_slotVis = v;
    m_slotGlow = v;
    m_slotImpactFlash = 0.f;
    m_labelAlpha = v;
    m_insertPos = v;
    m_insertFrom = v;
    m_insertTo = v;
    m_insertTweenT = 1.f;
    m_insertTweenDur = 0.30f;
    m_insertImpactFired = inserted;
    if (!inserted) {
        m_slotParticles.clear();
    }
}

nxui::Color XciFlowActivity::resolveSlotAccentTarget() const {
    if (m_category == Category::Cartridges && !m_lists[0].empty()) {
        int idx = (m_slotCartIndex >= 0 && m_slotCartIndex < static_cast<int>(m_lists[0].size()))
            ? m_slotCartIndex
            : std::clamp(activeSel(), 0, static_cast<int>(m_lists[0].size()) - 1);
        const std::uint64_t itemId = m_lists[0][static_cast<std::size_t>(idx)].id;
        nxui::Color extracted;
        if (m_artCache.findAccentColor(itemId, activeArtStyle(), extracted) ||
            m_artCache.findAccentColor(itemId, ArtStyle::Cartridge, extracted)) {
            return nxui::Color(extracted.r, extracted.g, extracted.b, 1.f);
        }
        if (idx == activeSel() && m_glowCurrent.a > 0.08f) {
            return nxui::Color(m_glowCurrent.r, m_glowCurrent.g, m_glowCurrent.b, 1.f);
        }
    }
    return CartridgeSlotView::defaultAccent();
}

void XciFlowActivity::triggerInsertImpact() {
    m_insertImpactFired = true;
    m_slotImpactFlash = 1.f;
    const float screenW = static_cast<float>(app().renderer().width());
    const float screenH = static_cast<float>(app().renderer().height());
    const float sy = screenH / 720.f;
    const LayoutVisualStyle vis = m_layoutManager.evaluateVisualStyle(activeArtStyle());
    if (std::abs(vis.slotCutY - 600.f) <= 0.5f && std::abs(vis.slotScale - 1.f) <= 0.005f) {
        const CartridgeSlotView::Layout L = FlowCarousel::computeSlotLayout(screenW, screenH);
        m_slotParticles.emitBurst(L.centerX, L.cutY, L.cartW, sy, m_slotAccent, 34);
    } else {
        const CartridgeSlotView::Layout L = CartridgeSlotView::computeLayoutAt(
            screenW, screenH, vis.slotCartWidth * sy, vis.slotCutY, vis.slotScale);
        m_slotParticles.emitBurst(L.centerX, L.cutY, L.cartW, sy * vis.slotScale, m_slotAccent, 30);
    }

    // Anti-spam debounce (420 ms) prevents overlapping or repeated insertion clicks
    if ((m_time - m_lastInsertSfxTime) >= 0.42f) {
        m_lastInsertSfxTime = m_time;
        m_audio.play("cart_insert");
    }
    app().requestRedraw();
}

void XciFlowActivity::stepInsertTween(float dt) {
    if (m_insertTweenT >= 1.f) {
        m_insertPos = m_insertTo;
        return;
    }
    m_insertTweenT = std::min(1.f, m_insertTweenT + dt / std::max(0.05f, m_insertTweenDur));
    const float e = isBoxCaseMode()
        ? easeInOutSine(m_insertTweenT)
        : ((m_insertTo > m_insertFrom)
            ? easeInsertSettle(m_insertTweenT)
            : easeOutCubic(m_insertTweenT));
    m_insertPos = m_insertFrom + (m_insertTo - m_insertFrom) * e;
    if (m_insertTweenT >= 1.f) {
        m_insertPos = m_insertTo;
    }
}

nxui::Widget* XciFlowActivity::focusRoot() {
    if (m_dialog && m_dialog->isActive()) return m_dialog.get();
    if (m_settings && m_settings->isActive()) return m_settings.get();
    return nullptr;
}

bool XciFlowActivity::wantsFullRate() const {
    if (m_asleep) return false;
    if ((m_dialog && m_dialog->isActive()) || (m_settings && m_settings->isActive())) return true;
    if (m_introAlpha < 0.99f) return true;
    if (isBusy()) return true;
    if (m_actionCooldown > 0.f) return true;
    if (m_slotParticles.hasActive() || m_slotImpactFlash > 0.004f) return true;
    if (m_topBar.isAnimating()) return true;
    if (m_layoutManager.isTransitioning()) return true;
    if (m_wiiView.isAnimating()) return true;
    if (m_bannerCache.isAnimating()) return true;
    if (m_overlayWarmupTimer > 0.f) return true;
    if (m_tabFont.maintenanceRequested() || m_titleFont.maintenanceRequested() ||
        m_subFont.maintenanceRequested() || m_menuFont.maintenanceRequested()) return true;
    if (m_jingles.isHudVisible()) return true;
    if (m_boxArt.isHudVisible()) return true;
    if (m_toastTimer > 0.f) return true;
    if (m_userPickerOpen && (m_userPickerClosing || m_userPickerAnim < 0.999f)) return true;
    if (!m_usbEnterAnims.empty() || !m_usbExitingCarts.empty()) return true;
    if (m_touchDragging) return true;
    if (std::abs(activeScroll() - static_cast<float>(activeSel())) > 0.002f) return true;
    if (std::abs(m_glowCurrent.r - m_glowTarget.r) +
        std::abs(m_glowCurrent.g - m_glowTarget.g) +
        std::abs(m_glowCurrent.b - m_glowTarget.b) +
        std::abs(m_glowCurrent.a - m_glowTarget.a) > 0.004f)
        return true;

    if (m_slotVis > 0.005f) {
        const nxui::Color accTarget = resolveSlotAccentTarget();
        if (std::abs(m_slotAccent.r - accTarget.r) +
            std::abs(m_slotAccent.g - accTarget.g) +
            std::abs(m_slotAccent.b - accTarget.b) > 0.006f)
            return true;
    }

    const int mountedIdx = findMountedCartridgeIndex();
    const bool wantSlot = (m_category == Category::Cartridges) &&
                          (m_state == FlowState::Mounted) &&
                          (mountedIdx >= 0);
    const float target = wantSlot ? 1.f : 0.f;
    if (m_insertTweenT < 0.999f ||
        std::abs(m_slotVis - target) > 0.002f ||
        std::abs(m_slotGlow - target) > 0.005f ||
        std::abs(m_labelAlpha - target) > 0.002f ||
        std::abs(m_insertPos - target) > 0.002f)
        return true;
    return false;
}

void XciFlowActivity::loadViewState() {
    try {
        std::ifstream in(kViewStateFile);
        if (!in) return;
        const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const XciFlowPrefs prefs = parseXciFlowPrefs(raw, kCatCount);
        m_category = static_cast<Category>(std::clamp(prefs.category, 0, kCatCount - 1));
        m_nextendoEnabled = prefs.nextendoEnabled;
        m_cartridgeSoundsEnabled = prefs.cartridgeSoundsEnabled;
        if (!m_layoutManager.setActiveById(prefs.layoutId, /*animate=*/false)) {
            m_layoutManager.setActiveByIndex(0, /*animate=*/false);
        }
        m_wiiView.setDarkMode(prefs.wiiDarkMode, /*animate=*/false);
        for (int i = 0; i < kCatCount; ++i) {
            const int n = static_cast<int>(m_lists[static_cast<std::size_t>(i)].size());
            const int s = (n > 0) ? std::clamp(prefs.sel[static_cast<std::size_t>(i)], 0, n - 1) : 0;
            m_sel[static_cast<std::size_t>(i)] = s;
            m_scroll[static_cast<std::size_t>(i)] = static_cast<float>(s);
        }
    } catch (...) {}
}

void XciFlowActivity::saveViewState() const {
    try {
        XciFlowPrefs prefs{};
        prefs.category = static_cast<int>(m_category);
        prefs.nextendoEnabled = m_nextendoEnabled;
        prefs.cartridgeSoundsEnabled = m_cartridgeSoundsEnabled;
        prefs.layoutId = m_layoutManager.activeId();
        prefs.wiiDarkMode = m_wiiView.isDarkMode();
        prefs.sel = {m_sel[0], m_sel[1], m_sel[2]};
        cards::writeLater(kViewStateFile, serializeXciFlowPrefs(prefs));
    } catch (...) {}
}

const cards::Game* XciFlowActivity::focusedItem() const {
    const auto& list = activeList();
    if (list.empty()) return nullptr;
    const int idx = std::clamp(activeSel(), 0, static_cast<int>(list.size()) - 1);
    return &list[static_cast<std::size_t>(idx)];
}

void XciFlowActivity::startInitialScans() {
    if (!m_skipAutoXciScan) {
        startXciScan(false);
    }
    if (!m_skipAutoInstalledRefresh) {
        startInstalledRefresh();
    }
}

void XciFlowActivity::startXciScan(bool forceRefresh) {
    if (m_xciScanJob.valid()) return;
    m_xciScanWasForced = forceRefresh;
    m_xciScanJob = std::async(std::launch::async, [this, forceRefresh]() {
        pinWorkerCore();
        m_xci.rescan(forceRefresh);
    });
}

void XciFlowActivity::loadNextendoDiskCache() {
    cards::OnlineCountsSnapshot cached;
    std::uint64_t savedEpoch = 0;
    if (!cards::loadOnlineCache(cached, savedEpoch) || cached.empty()) {
        m_nextendoNextPollAt = m_atBoot ? 6.0f : 3.5f;
        return;
    }

    std::uint64_t nowEpoch = 0;
#ifdef __SWITCH__
    u64 posix = 0;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &posix)) && posix > 0) nowEpoch = posix;
    else if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posix)) && posix > 0) nowEpoch = posix;
#endif
    if (nowEpoch == 0) {
        const std::time_t t = std::time(nullptr);
        if (t > 0) nowEpoch = static_cast<std::uint64_t>(t);
    }

    const std::uint64_t age = (nowEpoch > 0 && savedEpoch > 0 && nowEpoch >= savedEpoch)
        ? (nowEpoch - savedEpoch) : 0ULL;
    if (age <= 900ULL) {
        m_nextendoPlayers = std::move(cached.titles);
        m_nextendoHasData = true;
        m_nextendoNextPollAt = (age < 120ULL)
            ? std::max(8.0f, 150.f - static_cast<float>(age))
            : (m_atBoot ? 6.0f : 3.5f);
    } else {
        m_nextendoNextPollAt = m_atBoot ? 6.0f : 3.5f;
    }
}

bool XciFlowActivity::ensureNextendoNetworkReady() {
    std::lock_guard<std::mutex> lk(m_netMu);
    if (m_netStarted) return true;
    m_netStarted = cards::startNetwork();
    return m_netStarted;
}

void XciFlowActivity::startNextendoPoll() {
    if (m_nextendoJob.valid() || m_nextendoStop.load(std::memory_order_relaxed)) return;
    m_nextendoJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        NextendoBatchResult res;
        if (!m_nextendoStop.load(std::memory_order_relaxed) && ensureNextendoNetworkReady()) {
            res.ok = cards::fetchOnlinePlayers(res.snap, &m_nextendoStop);
        }
        cards::threadDone();
        return res;
    });
}

void XciFlowActivity::updateNextendoPolling() {
    if (m_nextendoJob.valid() &&
        m_nextendoJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        NextendoBatchResult res = m_nextendoJob.get();
        if (res.ok) {
            cards::saveOnlineCache(res.snap);
            m_nextendoPlayers = std::move(res.snap.titles);
            m_nextendoHasData = true;
            m_nextendoNextPollAt = m_time + 150.f;
            app().requestRedraw();
        } else {
            m_nextendoNextPollAt = m_time + 45.f;
        }
    }

    if (m_sysStatus.wifiConnected && !m_wasWifiConnected) {
        if (!m_nextendoHasData) {
            m_nextendoNextPollAt = std::min(m_nextendoNextPollAt, m_time + 2.5f);
        }
        requestBannerForFocused();
    }
    m_wasWifiConnected = m_sysStatus.wifiConnected;

    if (!m_nextendoEnabled || m_asleep || !m_sysStatus.wifiConnected || isBusy()
        || m_nextendoStop.load(std::memory_order_relaxed) || m_nextendoJob.valid()) {
        return;
    }
    if (m_time >= m_nextendoNextPollAt) {
        startNextendoPoll();
    }
}

void XciFlowActivity::startInstalledRefresh() {
    if (m_listsJob.valid()) return;
    m_listsJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        LoadedLists out;
        out.rawGames = cards::listGames();
        out.nroApps = filterAppletNroApps(cards::listHomebrew());
        cards::saveLists(out.rawGames, out.nroApps);
        enrichInstalledAndNroMetadata(out.rawGames, out.nroApps);
        return out;
    });
}

void XciFlowActivity::startStorageRefresh() {
    if (m_storageJob.valid() || m_xciScanJob.valid()) return;
    const cards::XciStorageSummary base = m_storageSummary;
    m_storageJob = std::async(std::launch::async, [base]() {
        pinWorkerCore();
        cards::XciStorageSummary next = base;
        cards::XciManager::refreshSdStorageOnly(next);
        return next;
    });
}

void XciFlowActivity::updateLocalClock(bool requestRedrawOnChange) {
    static constexpr const char* kMonthsEs[12] = {
        "enero", "febrero", "marzo", "abril", "mayo", "junio",
        "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"
    };

    int year = 2026, month = 1, day = 1, hour24 = 0, minute = 0, second = 0;
    bool ok = false;

#ifdef __SWITCH__
    u64 posixTs = 0;
    TimeCalendarTime cal{};
    if ((R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posixTs)) ||
         R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &posixTs))) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(posixTs, &cal, nullptr))) {
        year   = static_cast<int>(cal.year);
        month  = static_cast<int>(cal.month);
        day    = static_cast<int>(cal.day);
        hour24 = static_cast<int>(cal.hour);
        minute = static_cast<int>(cal.minute);
        second = static_cast<int>(cal.second);
        ok = (month >= 1 && month <= 12 && day >= 1 && day <= 31);
    }
#endif

    if (!ok) {
        const std::time_t now = std::time(nullptr);
        std::tm lt{};
        if (localtime_r(&now, &lt)) {
            year   = lt.tm_year + 1900;
            month  = lt.tm_mon + 1;
            day    = lt.tm_mday;
            hour24 = lt.tm_hour;
            minute = lt.tm_min;
            second = lt.tm_sec;
            ok = (month >= 1 && month <= 12 && day >= 1 && day <= 31);
        }
    }
    if (!ok) return;

    const bool isPm = (hour24 >= 12);
    int hour12 = hour24 % 12;
    if (hour12 == 0) hour12 = 12;

    char dateBuf[64]{};
    std::snprintf(dateBuf, sizeof(dateBuf), "%d de %s de %d",
                  day, kMonthsEs[month - 1], year);

    const bool changed = (!m_clock.valid ||
                          m_clock.hour12 != hour12 ||
                          m_clock.minute != minute ||
                          m_clock.second != second ||
                          m_clock.isPm != isPm ||
                          m_clock.spanishDate != dateBuf);
    m_clock.hour12 = hour12;
    m_clock.minute = minute;
    m_clock.second = second;
    m_clock.isPm = isPm;
    m_clock.spanishDate = dateBuf;
    m_clock.valid = true;

    if (changed && requestRedrawOnChange) {
        app().requestRedraw();
    }
}

void XciFlowActivity::updateSystemStatus(bool requestRedrawOnChange) {
    TopCategoryBar::SystemStatus next{};

#ifdef __SWITCH__
    u32 charge = 0;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) {
        next.batteryPercent = std::clamp(static_cast<int>(charge), 0, 100);
    }
    PsmChargerType charger = PsmChargerType_Unconnected;
    if (R_SUCCEEDED(psmGetChargerType(&charger))) {
        next.charging = (charger != PsmChargerType_Unconnected);
    }
    if (m_nifmReady) {
        NifmInternetConnectionType type{};
        u32 strength = 0;
        NifmInternetConnectionStatus status{};
        if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status)) &&
            status == NifmInternetConnectionStatus_Connected) {
            next.wifiConnected = true;
            next.isEthernet = (type == NifmInternetConnectionType_Ethernet);
            next.wifiStrength = std::clamp(static_cast<int>(strength), 0, 3);
        }
    }
    if (!next.wifiConnected) {
        bool airplane = false;
        if (cards::readAirplaneMode(airplane)) {
            next.airplaneMode = airplane;
        }
    }
    next.valid = (next.batteryPercent >= 0) || m_nifmReady;
#endif

    const bool changed = (next.valid != m_sysStatus.valid ||
                          next.batteryPercent != m_sysStatus.batteryPercent ||
                          next.charging != m_sysStatus.charging ||
                          next.wifiConnected != m_sysStatus.wifiConnected ||
                          next.isEthernet != m_sysStatus.isEthernet ||
                          next.airplaneMode != m_sysStatus.airplaneMode ||
                          next.wifiStrength != m_sysStatus.wifiStrength);
    m_sysStatus = next;
    if (changed && requestRedrawOnChange) {
        app().requestRedraw();
    }
}

void XciFlowActivity::initAmbientGlowTexture() {
    constexpr int S = 256;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(S) * S * 4, 255);
    const float half = (S - 1) * 0.5f;

    for (int y = 0; y < S; ++y) {
        const float dy = (static_cast<float>(y) - half) / half;
        for (int x = 0; x < S; ++x) {
            const float dx = (static_cast<float>(x) - half) / half;
            const float d = std::sqrt(dx * dx + dy * dy);
            float a = 0.f;
            if (d < 1.0f) {
                const float u = std::clamp((d - 0.34f) / 0.66f, 0.f, 1.f);
                a = std::pow(1.0f - u, 1.90f);
            }
            const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
            pixels[idx + 0] = 255;
            pixels[idx + 1] = 255;
            pixels[idx + 2] = 255;
            pixels[idx + 3] = static_cast<std::uint8_t>(std::lround(a * 255.f));
        }
    }
    m_ambientGlowTex.loadFromPixels(app().gpu(), app().renderer(), pixels.data(), S, S);
}

void XciFlowActivity::applyCartridgeListUpdate(std::vector<cards::Game> newList,
                                               bool animateUsbDelta,
                                               bool preserveFocus) {
    const std::vector<cards::Game> oldList = std::move(m_lists[0]);
    const int oldSel = m_sel[0];
    const float oldScroll = m_scroll[0];

    std::string prevPath;
    if (preserveFocus && !oldList.empty()) {
        const int idx = std::clamp(oldSel, 0, static_cast<int>(oldList.size()) - 1);
        prevPath = oldList[static_cast<std::size_t>(idx)].xciPath;
    }

    std::unordered_set<std::string> oldUsbPaths;
    std::unordered_set<std::string> newUsbPaths;
    if (animateUsbDelta) {
        oldUsbPaths.reserve(oldList.size());
        for (const auto& g : oldList) {
            if (g.xciIsUsb && !g.xciPath.empty()) oldUsbPaths.insert(toLowerAscii(g.xciPath));
        }
        newUsbPaths.reserve(newList.size());
        for (const auto& g : newList) {
            if (g.xciIsUsb && !g.xciPath.empty()) newUsbPaths.insert(toLowerAscii(g.xciPath));
        }
    }

    int removedUsb = 0;
    if (animateUsbDelta && m_category == Category::Cartridges) {
        for (int i = 0; i < static_cast<int>(oldList.size()); ++i) {
            const auto& g = oldList[static_cast<std::size_t>(i)];
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            if (newUsbPaths.find(key) == newUsbPaths.end()) {
                ++removedUsb;
                m_usbEnterAnims.erase(key);
                const float relD = static_cast<float>(i) - oldScroll;
                if (std::abs(relD) <= 4.6f && m_usbExitingCarts.size() < 10) {
                    const int dist = std::abs(i - oldSel);
                    m_usbExitingCarts.push_back(UsbExitAnim{
                        g.id,
                        relD,
                        std::min(dist, 4) * 0.045f,
                        0.f,
                        0.34f,
                    });
                }
            }
        }
    }

    m_lists[0] = std::move(newList);
    if (!m_lists[0].empty()) {
        int newSel = std::clamp(oldSel, 0, static_cast<int>(m_lists[0].size()) - 1);
        if (!prevPath.empty()) {
            for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
                if (strcasecmp(m_lists[0][i].xciPath.c_str(), prevPath.c_str()) == 0) {
                    newSel = static_cast<int>(i);
                    break;
                }
            }
        }
        m_sel[0] = newSel;
        if (std::abs(m_scroll[0] - static_cast<float>(newSel)) > 2.f)
            m_scroll[0] = static_cast<float>(newSel);
    } else {
        m_sel[0] = 0;
        m_scroll[0] = 0.f;
    }

    int addedUsb = 0;
    if (animateUsbDelta && m_category == Category::Cartridges) {
        for (int i = 0; i < static_cast<int>(m_lists[0].size()); ++i) {
            const auto& g = m_lists[0][static_cast<std::size_t>(i)];
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            if (oldUsbPaths.find(key) == oldUsbPaths.end()) {
                ++addedUsb;
                const int dist = std::abs(i - m_sel[0]);
                if (dist <= 6) {
                    m_usbEnterAnims[key] = UsbEnterAnim{
                        std::min(dist, 5) * 0.055f,
                        0.f,
                        0.38f,
                    };
                }
            }
        }
        if (addedUsb > 0) {
            m_audio.play("toggle_on");
        } else if (removedUsb > 0) {
            m_audio.play("hide_modal");
        }
    }
}

void XciFlowActivity::rebuildFilteredInstalled() {
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    std::uint64_t prevId = 0;
    if (!m_lists[1].empty()) {
        const int idx = std::clamp(m_sel[1], 0, static_cast<int>(m_lists[1].size()) - 1);
        prevId = m_lists[1][static_cast<std::size_t>(idx)].id;
    }

    m_lists[1] = filterInstalledApps(m_rawInstalledGames, mountedTid, m_lists[0]);

    if (m_lists[1].empty()) {
        m_sel[1] = 0;
        m_scroll[1] = 0.f;
    } else {
        int newSel = std::clamp(m_sel[1], 0, static_cast<int>(m_lists[1].size()) - 1);
        if (prevId != 0) {
            for (std::size_t i = 0; i < m_lists[1].size(); ++i) {
                if (m_lists[1][i].id == prevId) {
                    newSel = static_cast<int>(i);
                    break;
                }
            }
        }
        m_sel[1] = newSel;
        if (std::abs(m_scroll[1] - static_cast<float>(newSel)) > 2.f)
            m_scroll[1] = static_cast<float>(newSel);
    }
}

int XciFlowActivity::findMountedCartridgeIndex() const {
    const auto& xcis = m_lists[0];
    for (std::size_t i = 0; i < xcis.size(); ++i) {
        if (m_xci.isMounted(xcis[i])) return static_cast<int>(i);
    }
    return -1;
}

int XciFlowActivity::findRunningInstalledIndex() const {
    if (runningTitleId() == 0) return -1;
    const auto& apps = m_lists[1];
    for (std::size_t i = 0; i < apps.size(); ++i) {
        if (isTitleRunning(apps[i].id)) return static_cast<int>(i);
    }
    return -1;
}

void XciFlowActivity::syncMountedCartridgeState(bool focusIfMounted) {
    const int mountedIdx = findMountedCartridgeIndex();
    const bool anyMounted = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);

    if (anyMounted) {
        if (m_state == FlowState::Idle) m_state = FlowState::Mounted;
        if (!isBusy()) {
            m_slotCartIndex = mountedIdx;
        }
        if (focusIfMounted && mountedIdx >= 0) {
            m_sel[0] = mountedIdx;
            m_scroll[0] = static_cast<float>(mountedIdx);
            if (m_category == Category::Cartridges) {
                snapSlotState(true, mountedIdx);
            } else {
                snapSlotState(false, mountedIdx);
            }
        } else if (!isBusy() && m_category == Category::Cartridges && mountedIdx >= 0) {
            snapSlotState(true, mountedIdx);
        }
    } else if (m_state == FlowState::Mounted) {
        m_state = FlowState::Idle;
        snapSlotState(false, -1);
    }
}

void XciFlowActivity::switchCategory(int delta) {
    if (isBusy()) return;
    const int next = (static_cast<int>(m_category) + delta + kCatCount) % kCatCount;
    setCategory(static_cast<Category>(next));
}

void XciFlowActivity::setCategory(Category cat) {
    if (cat == m_category || isBusy()) return;
    m_category = cat;
    m_jingles.stopPlayback(m_audio);
    m_audio.play("tab_transition");

    if (cat == Category::Cartridges) {
        const int mountedIdx = findMountedCartridgeIndex();
        const bool anyMounted = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);
        if (anyMounted && m_state == FlowState::Idle) m_state = FlowState::Mounted;
        else if (!anyMounted && m_state == FlowState::Mounted) m_state = FlowState::Idle;

        if (m_state == FlowState::Mounted && mountedIdx >= 0) {
            if (m_sel[0] == mountedIdx) {
                m_scroll[0] = static_cast<float>(mountedIdx);
            }
            snapSlotState(true, mountedIdx);
        } else {
            snapSlotState(false, anyMounted ? mountedIdx : -1);
        }
    } else {
        // Clear visual slot state when leaving Cartridges so it never bleeds into other tabs
        snapSlotState(false, findMountedCartridgeIndex());
    }

    m_wiiView.onCategoryChanged(activeSel(), static_cast<int>(activeList().size()));
    prefetchActiveArt();
    requestBannerForFocused();
    app().requestRedraw();
}

ArtStyle XciFlowActivity::activeArtStyle() const {
    if (isWiiChannelMode()) {
        return ArtStyle::WiiChannel;
    }
    if (m_category == Category::Cartridges) {
        return m_layoutManager.activeCartridgeArtStyle();
    }
    return ArtStyle::SquareIcon;
}

ArtStyle XciFlowActivity::renderArtStyle() const {
    if (m_category == Category::Cartridges) {
        return m_layoutManager.renderCartridgeArtStyle();
    }
    return ArtStyle::SquareIcon;
}

bool XciFlowActivity::isBoxCaseMode() const {
    return (m_category == Category::Cartridges) && (activeArtStyle() == ArtStyle::BoxCase);
}

bool XciFlowActivity::isWiiChannelMode() const {
    return m_layoutManager.activeCartridgeArtStyle() == ArtStyle::WiiChannel;
}

float XciFlowActivity::currentWiiMix() const {
    const ArtStyle st = (m_category == Category::Cartridges) ? ArtStyle::Cartridge : ArtStyle::SquareIcon;
    return std::clamp(m_layoutManager.evaluateVisualStyle(st).wiiChannelMix, 0.f, 1.f);
}

void XciFlowActivity::prefetchActiveArt() {
    const auto& list = activeList();
    if (list.empty()) return;
    if (isWiiChannelMode() || currentWiiMix() > 0.01f) {
        const int perPage = m_wiiView.channelsPerPage();
        const int page = m_wiiView.pageForIndex(activeSel());
        const int start = page * perPage;
        // Prefetch entire current page + peek next page for instant 60 FPS page flips
        m_artCache.prefetchRange(list, start, perPage, activeSel(), ArtStyle::WiiChannel);
        if (start + perPage < static_cast<int>(list.size())) {
            m_artCache.prefetchRange(list, start + perPage, perPage, start + perPage, ArtStyle::WiiChannel);
        }
        return;
    }
    const ArtStyle primary = activeArtStyle();
    m_artCache.prefetch(list, activeSel(), primary);
    // In Box Flow mode, also keep the underlying cartridge texture ready for open-box insertion
    if (m_category == Category::Cartridges && primary == ArtStyle::BoxCase) {
        m_artCache.prefetch(list, activeSel(), ArtStyle::Cartridge);
    }
}

void XciFlowActivity::selectIndex(int idx, bool playSfx) {
    const auto& list = activeList();
    if (list.empty()) return;
    const int clamped = std::clamp(idx, 0, static_cast<int>(list.size()) - 1);
    if (clamped == activeSel()) return;
    activeSel() = clamped;
    if (m_category == Category::Cartridges) {
        m_slotParticles.clear();
        m_slotImpactFlash = 0.f;
        if (m_state != FlowState::Mounted && clamped != m_slotCartIndex) {
            m_insertImpactFired = false;
        }
        // Exclusively during cartridge navigation: immediately stop previous jingle and play new one if enabled
        if (m_cartridgeSoundsEnabled) {
            m_jingles.onNavigateToCartridge(
                JingleManager::resolveBaseTitleId(list[static_cast<std::size_t>(clamped)]), m_audio);
        } else {
            m_jingles.stopPlayback(m_audio);
        }
    }
    if (playSfx) m_audio.play("navigation");
    prefetchActiveArt();
    requestBannerForFocused();
    app().requestRedraw();
}

void XciFlowActivity::requestBannerForFocused() {
    const ArtStyle style = activeArtStyle();
    const LayoutVisualStyle activeVis = m_layoutManager.activeLayout().visualStyle(style);
    const LayoutVisualStyle blendVis = m_layoutManager.evaluateVisualStyle(style);
    const bool wantWiiBanner = isWiiChannelMode() && m_wiiView.isChannelOpen();
    if (activeVis.bannerOpacity <= 0.01f && blendVis.bannerOpacity <= 0.01f && !wantWiiBanner) return;

    if (const cards::Game* cur = focusedItem()) {
        m_bannerCache.requestForGame(*cur, m_sysStatus.wifiConnected);
    }
}

void XciFlowActivity::cycleCartridgeLayout() {
    if (isBusy() || m_layoutManager.count() <= 1) return;
    if (m_wiiView.isChannelOpen()) {
        m_wiiView.forceCloseChannel();
    }
    if (!m_layoutManager.cycleNext(/*animate=*/true)) return;
    m_audio.play("tab_transition");
    if (isWiiChannelMode()) {
        m_wiiView.syncSelection(activeSel(), static_cast<int>(activeList().size()), false);
        m_wiiView.triggerEntranceAnim();
    }
    prefetchActiveArt();
    requestBannerForFocused();
    if (isBoxCaseMode() && m_sysStatus.wifiConnected && !m_lists[0].empty()) {
        m_boxArt.syncForCartridges(m_lists[0], m_sel[0], true, false);
    }
    saveViewState();
    showToast(std::string("Vista: ") + m_layoutManager.activeDisplayName(), false, 1.8f);
    app().requestRedraw();
}

void XciFlowActivity::maintainFontCaches(bool force) {
#ifdef __SWITCH__
    const std::uint64_t now = armGetSystemTick();
    const bool cooling = !force && m_lastFontTrimTick != 0 &&
        armTicksToNs(now - m_lastFontTrimTick) < 1'500'000'000ULL;
#else
    const std::uint64_t now = 1;
    const bool cooling = false;
#endif
    bool trimmedAny = false;
    auto checkFont = [&](nxui::Font& f) {
        const float scale2 = f.pixelScale() * f.pixelScale();
        const std::size_t triggerBytes = static_cast<std::size_t>(
            static_cast<float>((2u << 20) + (512u << 10)) * scale2);
        const bool need = force
            ? (f.maintenanceRequested() || f.cacheEntryCount() > 92 || f.cacheBytes() > triggerBytes)
            : (f.maintenanceRequested() || (!cooling && (f.cacheEntryCount() > 118 || f.cacheBytes() > triggerBytes)));
        if (!need) return;
        f.trimCache(84, 2u << 20);
        trimmedAny = true;
    };
    checkFont(m_tabFont);
    checkFont(m_titleFont);
    checkFont(m_subFont);
    checkFont(m_menuFont);
    if (trimmedAny) {
        m_lastFontTrimTick = now;
        app().requestRedraw();
    }
}

void XciFlowActivity::moveWiiGridSelection(int dCol, int dRow) {
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());
    if (n <= 1) return;

    const int cols = m_wiiView.gridCols();
    const int rows = m_wiiView.gridRows();
    const int perPage = std::max(1, cols * rows);
    const int cur = std::clamp(activeSel(), 0, n - 1);
    const int page = cur / perPage;
    const int slot = cur % perPage;
    const int col = slot % cols;
    const int row = slot / cols;
    const int pages = m_wiiView.totalPages(n);

    int next = cur;
    if (dCol < 0) {
        if (col > 0) {
            next = cur - 1;
        } else if (page > 0) {
            const int prevBase = (page - 1) * perPage;
            next = std::min(n - 1, prevBase + row * cols + (cols - 1));
        }
    } else if (dCol > 0) {
        if (col + 1 < cols && cur + 1 < n) {
            next = cur + 1;
        } else if (page + 1 < pages) {
            const int nextBase = (page + 1) * perPage;
            next = std::min(n - 1, nextBase + row * cols);
        }
    } else if (dRow < 0) {
        if (row > 0) {
            next = cur - cols;
        }
    } else if (dRow > 0) {
        if (row + 1 < rows) {
            if (cur + cols < n) {
                next = cur + cols;
            } else if (cur < std::min(n - 1, (page + 1) * perPage - 1)) {
                next = std::min(n - 1, (page + 1) * perPage - 1);
            }
        }
    }

    if (next != cur) {
        selectIndex(next, true);
        m_wiiView.syncSelection(activeSel(), n, true);
    }
}

void XciFlowActivity::flipWiiPage(int deltaPage) {
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());
    if (n <= 0 || deltaPage == 0) return;

    const int perPage = std::max(1, m_wiiView.channelsPerPage());
    const int pages = m_wiiView.totalPages(n);
    const int curPage = m_wiiView.currentPage();
    const int targetPage = std::clamp(curPage + deltaPage, 0, pages - 1);
    if (targetPage == curPage) return;

    const int curSlot = std::clamp(activeSel(), 0, n - 1) % perPage;
    const int nextIdx = std::min(n - 1, targetPage * perPage + curSlot);
    selectIndex(nextIdx, true);
    m_wiiView.syncSelection(activeSel(), n, true);
}

void XciFlowActivity::stepFullScreenChannel(int delta) {
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());
    if (n <= 1 || delta == 0) return;
    const int cur = std::clamp(activeSel(), 0, n - 1);
    const int next = (cur + delta + n) % n;
    if (next == cur) return;
    m_wiiView.notifyChannelStepped(delta);
    selectIndex(next, true);
    m_wiiView.syncSelection(activeSel(), n, false);
    requestBannerForFocused();
}

void XciFlowActivity::setCartridgeSoundsEnabled(bool enabled) {
    m_cartridgeSoundsEnabled = enabled;
    m_jingles.setEnabled(enabled, m_audio);
    if (enabled && m_initialScansStarted && m_sysStatus.wifiConnected && !m_lists[0].empty() && !isBusy()) {
        m_jingles.syncForCartridges(m_lists[0], true, false);
    }
    saveViewState();
    app().requestRedraw();
}

void XciFlowActivity::activateFocusedItem(bool titleOverride) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (const cards::Game* g = focusedItem()) {
        const cards::Game copy = *g;
        if (m_category == Category::Cartridges) {
            if (m_xci.isMounted(copy)) {
                launchMountedCartridge(copy);
            } else if (hasMountedCartridge()) {
                beginEject(copy.xciPath);
            } else {
                beginMount(copy);
            }
        } else if (m_category == Category::InstalledApps) {
            launchInstalledApp(copy, titleOverride);
        } else {
            launchAppletNro(copy);
        }
    }
}

void XciFlowActivity::beginMount(const cards::Game& g) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (!g.xciValid) {
        showToast("Archivo XCI invalido o danado", true);
        return;
    }

    int targetIdx = activeSel();
    for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
        if (strcasecmp(m_lists[0][i].xciPath.c_str(), g.xciPath.c_str()) == 0) {
            targetIdx = static_cast<int>(i);
            break;
        }
    }
    if (targetIdx < 0 || targetIdx >= static_cast<int>(m_lists[0].size())) return;

    clearTransientInputState();
    m_sel[0] = targetIdx;
    m_scroll[0] = static_cast<float>(targetIdx);
    snapSlotState(false, targetIdx);
    m_slotAccent = resolveSlotAccentTarget();
    setInsertTarget(1.f, isBoxCaseMode() ? 1.50f : 0.42f);

    m_state = FlowState::Mounting;
    m_mountingPath = g.xciPath;
    m_mountResultReady = false;
    m_mountResult = {};
    m_jingles.stopPlayback(m_audio);
    m_audio.play("activation");

    const std::string path = g.xciPath;
    const std::uint64_t tid = g.xciTitleId;
    const std::uint64_t pid = g.xciPackageId;
    m_mountJob = std::async(std::launch::async, [this, path, tid, pid]() {
        pinWorkerCore();
        return m_xci.mount(path, {}, tid, pid);
    });
    app().requestRedraw();
}

void XciFlowActivity::beginEject(const std::string& thenMountPath) {
    if (isBusy() || m_actionCooldown > 0.f) return;

    const std::uint64_t running = runningTitleId();
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
        openConfirmClose(running, thenMountPath.empty() ? "desmontar el cartucho" : "cambiar de cartucho",
                         [this, thenMountPath]() { beginEject(thenMountPath); });
        return;
    }

    clearTransientInputState();
    m_slotParticles.clear();
    m_slotImpactFlash = 0.f;
    m_insertImpactFired = false;
    const int mountedIdx = findMountedCartridgeIndex();
    if (thenMountPath.empty()) {
        // Explicit eject (B or Quick Menu): center on the mounted cartridge so it rises visibly
        if (mountedIdx >= 0 && m_category == Category::Cartridges) {
            m_sel[0] = mountedIdx;
            m_slotCartIndex = mountedIdx;
        }
    } else {
        // Swapping Cartridge A -> Cartridge B: keep focus cleanly on B while A unmounts
        m_slotCartIndex = mountedIdx;
    }
    setInsertTarget(0.f, isBoxCaseMode() ? 1.05f : 0.30f);

    m_state = FlowState::Ejecting;
    m_pendingMountPath = thenMountPath;
    m_ejectResultReady = false;
    m_ejectStatus.clear();
    m_jingles.stopPlayback(m_audio);
    m_audio.play("hide_modal");

    m_ejectJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        return m_xci.unmount();
    });
    app().requestRedraw();
}

XciFlowActivity::TitleUserPolicy XciFlowActivity::queryTitleUserPolicy(std::uint64_t titleId) const {
    TitleUserPolicy policy{};
    if (titleId == 0) {
        policy.account = 0;
        policy.option = 0;
        policy.known = true;
        return policy;
    }
    switchu::control_cache::Meta meta{};
    if (switchu::control_cache::readMeta(titleId, meta)) {
        policy.account = meta.startup_user_account;
        policy.option = meta.startup_user_account_option;
        policy.known = true;
        return policy;
    }
#ifdef __SWITCH__
    auto control = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    if (control && R_SUCCEEDED(nsGetApplicationControlData(
            NsApplicationControlSource_Storage, titleId, control.get(), sizeof(NsApplicationControlData), &size))) {
        switchu::control_cache::writeFromControlData(titleId, *control, size);
        if (switchu::control_cache::fillMetaFromControlData(titleId, *control, meta)) {
            policy.account = meta.startup_user_account;
            policy.option = meta.startup_user_account_option;
            policy.known = true;
            return policy;
        }
        policy.account = control->nacp.startup_user_account;
        policy.option = control->nacp.startup_user_account_option;
        policy.known = true;
        return policy;
    }
#endif
    // Fallback when NACP is unavailable: retail 0100... defaults to requiring user; forwarders do not.
    policy.account = ((titleId >> 56) == 0x01) ? 1 : 0;
    policy.option = 0;
    policy.known = false;
    return policy;
}

void XciFlowActivity::resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
                                           std::function<void(AccountUid)> launchWithUid) {
    const TitleUserPolicy policy = queryTitleUserPolicy(titleId);
    const bool needsInteractive = nacpRequiresInteractiveUser(policy.account, policy.option);

#ifdef SWITCHU_MENU
    DebugLog::log("[xciflow] user policy tid=%016lX acc=%u opt=%u known=%d interactive=%d",
                  titleId, static_cast<unsigned>(policy.account),
                  static_cast<unsigned>(policy.option), policy.known ? 1 : 0,
                  needsInteractive ? 1 : 0);
#endif

    // 1. startup_user_account == 0 -> never ask for user (Mario Strikers, Tinfoil, forwarders, utilities).
    if (policy.account == 0) {
        AccountUid emptyUid{};
        launchWithUid(emptyUid);
        return;
    }

#ifdef __SWITCH__
    // 2. Replicate official Switch HOME "Skip Selection Screen" setting:
    //    If only 1 user exists and Skip Selection Screen is ON in System Settings,
    //    accountTrySelectUserWithoutInteraction succeeds and selects it silently.
    AccountUid silentUid{};
    const bool networkRequired = (policy.account == 2);
    if (R_SUCCEEDED(accountTrySelectUserWithoutInteraction(&silentUid, networkRequired)) &&
        accountUidIsValid(&silentUid)) {
        m_selectedUid = silentUid;
        launchWithUid(silentUid);
        return;
    }
#endif

    // 3. startup_user_account == 1 && (option & 1) != 0 -> optional user selection:
    //    Official Switch HOME does not prompt; the title picks/handles users internally.
    if (!needsInteractive) {
        AccountUid emptyUid{};
        launchWithUid(emptyUid);
        return;
    }

    // 4. Required user selection (e.g. MK8D, retail games) with multiple profiles or Skip Selection OFF:
    //    Show the Nintendo Switch style visual User Picker before launching.
    ensureUsersLoaded();
    if (!m_users.empty()) {
        openUserPicker(displayName, std::move(launchWithUid));
        return;
    }

    launchWithUid(defaultUserUid());
}

void XciFlowActivity::ensureUsersLoaded() {
    if (m_usersLoaded) return;
    std::vector<cards::User> loaded;
    if (m_usersJob.valid()) {
        loaded = m_usersJob.get();
    } else {
        loaded = cards::listUsers();
    }
    m_users.clear();
    m_users.reserve(loaded.size());
    for (auto& u : loaded) {
        UserProfile p;
        p.uid.uid[0] = u.uid.uid[0];
        p.uid.uid[1] = u.uid.uid[1];
        p.name = std::move(u.name);
        p.jpeg = std::move(u.picture);
        if (sameUid(p.uid, m_selectedUid)) {
            m_selectedUserName = p.name;
        }
        m_users.push_back(std::move(p));
    }
    if (m_selectedUserName.empty() && !m_users.empty()) {
        if (!accountUidIsValid(&m_selectedUid)) {
            m_selectedUid = m_users.front().uid;
        }
        for (const auto& u : m_users) {
            if (sameUid(u.uid, m_selectedUid)) {
                m_selectedUserName = u.name;
                break;
            }
        }
    }
    m_usersLoaded = true;
}

void XciFlowActivity::ensureUserAvatarTextures() {
    for (auto& u : m_users) {
        if (u.avatarTried) continue;
        u.avatarTried = true;
        if (!u.jpeg.empty()) {
            auto tex = std::make_unique<nxui::Texture>();
            if (tex->loadFromMemory(app().gpu(), app().renderer(), u.jpeg.data(), u.jpeg.size(), 160)) {
                u.avatarTex = std::move(tex);
            }
            u.jpeg.clear();
            u.jpeg.shrink_to_fit();
        }
    }
}

void XciFlowActivity::saveSelectedUserPreference(AccountUid uid) const {
    if (!accountUidIsValid(&uid)) return;
    try {
        nlohmann::json j = nlohmann::json::object();
        {
            std::ifstream in(kCardsSettings);
            if (in) {
                auto parsed = nlohmann::json::parse(in, nullptr, false);
                if (parsed.is_object()) j = std::move(parsed);
            }
        }
        j["user"] = formatUidHex(uid);
        cards::writeLater(kCardsSettings, j.dump(2));
    } catch (...) {}
}

void XciFlowActivity::openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked) {
    maintainFontCaches(true);
    ensureUsersLoaded();
    if (m_users.empty()) {
        if (onPicked) onPicked(defaultUserUid());
        return;
    }
    ensureUserAvatarTextures();
    m_userPickerSubtitle = subtitle;
    m_userPickerOnPick = std::move(onPicked);
    m_userPickerSel = 0;
    for (std::size_t i = 0; i < m_users.size(); ++i) {
        if (sameUid(m_users[i].uid, m_selectedUid)) {
            m_userPickerSel = static_cast<int>(i);
            break;
        }
    }
    m_userPickerOpen = true;
    m_userPickerClosing = false;
    m_userPickerConfirmPending = false;
    m_userPickerAnim = 0.f;
    m_jingles.stopPlayback(m_audio);
    m_audio.play("open_modal");
    app().requestRedraw();
}

void XciFlowActivity::closeUserPicker() {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    m_userPickerClosing = true;
    m_userPickerConfirmPending = false;
    m_audio.play("hide_modal");
    app().requestRedraw();
}

void XciFlowActivity::confirmUserPickerSelection(int idx) {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    if (idx < 0 || idx >= static_cast<int>(m_users.size())) return;
    const auto& picked = m_users[static_cast<std::size_t>(idx)];
    const AccountUid uid = picked.uid;
    m_selectedUid = uid;
    m_selectedUserName = picked.name;
    saveSelectedUserPreference(uid);
    m_userPickerConfirmUid = uid;
    m_userPickerConfirmPending = true;
    m_userPickerClosing = true;
    m_audio.play("activation");
    app().requestRedraw();
}

void XciFlowActivity::launchMountedCartridge(const cards::Game& g) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) {
        showToast("Cartucho montado, pero sin Title ID valido", true);
        return;
    }

#ifdef SWITCHU_MENU
    if (isTitleRunning(tid)) {
        m_state = FlowState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_jingles.stopPlayback(m_audio);
        m_audio.play("launch_game");
        m_launcher.resumeApplication();
        return;
    }
    if (const std::uint64_t open = runningTitleId()) {
        const cards::Game copy = g;
        openConfirmClose(open, copy.name, [this, copy]() { launchMountedCartridge(copy); });
        return;
    }

    const cards::Game copy = g;
    resolveUserAndLaunch(tid, copy.name, [this, copy](AccountUid chosenUid) {
        launchMountedCartridgeWithUser(copy, chosenUid);
    });
#else
    (void)tid;
    showToast("Cartucho montado! Pulsa HOME para iniciarlo", false);
#endif
}

void XciFlowActivity::launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) return;

#ifdef SWITCHU_MENU
    m_state = FlowState::Launching;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_jingles.stopPlayback(m_audio);
    m_audio.play("launch_game");
    saveViewState();
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(tid, uid)) {
        m_state = FlowState::Mounted;
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo iniciar el cartucho montado", true);
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)uid;
#endif
}

void XciFlowActivity::launchInstalledApp(const cards::Game& g, bool titleOverride) {
    if (g.id == 0) return;

#ifdef SWITCHU_MENU
    if (isTitleRunning(g.id) && !titleOverride) {
        m_state = FlowState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_audio.play("launch_game");
        m_launcher.resumeApplication();
        return;
    }
    if (const std::uint64_t open = runningTitleId()) {
        const cards::Game copy = g;
        openConfirmClose(open, copy.name, [this, copy, titleOverride]() {
            launchInstalledApp(copy, titleOverride);
        });
        return;
    }

    // Never prompt user when holding R+A (Title Override -> hbmenu) so R stays held for loader!
    if (titleOverride) {
        launchInstalledAppWithUser(g, defaultUserUid(), true);
        return;
    }

    const cards::Game copy = g;
    resolveUserAndLaunch(copy.id, copy.name, [this, copy](AccountUid chosenUid) {
        launchInstalledAppWithUser(copy, chosenUid, false);
    });
#else
    (void)titleOverride;
    Result rc = appletRequestLaunchApplication(g.id, nullptr);
    if (R_SUCCEEDED(rc)) {
        app().requestExit();
    } else {
        showToast("No se pudo abrir la aplicacion", true);
    }
#endif
}

void XciFlowActivity::launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool /*titleOverride*/) {
#ifdef SWITCHU_MENU
    m_state = FlowState::Launching;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_audio.play("launch_game");
    saveViewState();
    // Ensure user's real sdmc:/hbmenu.nro is restored so Atmosphère R+A Title Override opens hbmenu directly.
    AppletLauncher::restoreHbmenu();
    // Immediate launch without slow transition so holding R stays active when Atmosphere loader reads HID.
    if (!m_launcher.requestLaunch(g.id, uid)) {
        m_state = (findMountedCartridgeIndex() >= 0) ? FlowState::Mounted : FlowState::Idle;
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo abrir la aplicacion", true);
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)g;
    (void)uid;
#endif
}

void XciFlowActivity::launchAppletNro(const cards::Game& g) {
    if (g.path.empty()) return;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_audio.play("activation");
    saveViewState();
#ifdef SWITCHU_MENU
    if (!m_launcher.launchNroApplet(g.path)) {
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo abrir el NRO en modo applet", true);
    }
#else
    std::string args = "\"" + g.path + "\"";
    if (R_SUCCEEDED(envSetNextLoad(g.path.c_str(), args.c_str()))) {
        app().requestExit();
    } else {
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo cargar el NRO", true);
    }
#endif
}

std::uint64_t XciFlowActivity::runningTitleId() const {
#ifdef SWITCHU_MENU
    return m_launcher.isAppRunning() ? m_launcher.suspendedTitleId() : 0;
#else
    return 0;
#endif
}

bool XciFlowActivity::isTitleRunning(std::uint64_t tid) const {
    const std::uint64_t open = runningTitleId();
    return open != 0 && tid != 0 && (open & ~0xFFFULL) == (tid & ~0xFFFULL);
}

void XciFlowActivity::initDefaultUserFast() {
    m_selectedUid = {};
    m_selectedUserName.clear();
#ifdef __SWITCH__
    AccountUid uids[8]{};
    s32 count = 0;
    const bool listed = R_SUCCEEDED(accountListAllUsers(uids, 8, &count)) && count > 0;

    // 1. Honor saved user preference from CardsNX settings.json if present and valid on console.
    try {
        std::ifstream in(kCardsSettings);
        if (in) {
            const auto j = nlohmann::json::parse(in, nullptr, false);
            if (j.is_object() && j.contains("user") && j["user"].is_string()) {
                const std::string s = j["user"].get<std::string>();
                if (s.size() == 32) {
                    AccountUid parsed{};
                    parsed.uid[0] = std::strtoull(s.substr(0, 16).c_str(), nullptr, 16);
                    parsed.uid[1] = std::strtoull(s.substr(16, 16).c_str(), nullptr, 16);
                    if (listed) {
                        for (s32 i = 0; i < count; ++i) {
                            if (sameUid(uids[i], parsed)) {
                                m_selectedUid = parsed;
                                break;
                            }
                        }
                    } else if (accountUidIsValid(&parsed)) {
                        m_selectedUid = parsed;
                    }
                }
            }
        }
    } catch (...) {}

    // 2. Fall back to the last opened user.
    if (!accountUidIsValid(&m_selectedUid)) {
        AccountUid last{};
        if (R_SUCCEEDED(accountGetLastOpenedUser(&last)) && accountUidIsValid(&last)) {
            m_selectedUid = last;
        }
    }

    // 3. Always fall back to the first valid user on the console (critical for LibraryApplet/qlaunch).
    if (!accountUidIsValid(&m_selectedUid) && listed) {
        for (s32 i = 0; i < count; ++i) {
            if (accountUidIsValid(&uids[i])) {
                m_selectedUid = uids[i];
                break;
            }
        }
    }
#endif
}

AccountUid XciFlowActivity::defaultUserUid() const {
#ifdef __SWITCH__
    if (accountUidIsValid(&m_selectedUid)) return m_selectedUid;
    AccountUid uid{};
    if (R_SUCCEEDED(accountGetLastOpenedUser(&uid)) && accountUidIsValid(&uid)) return uid;
    AccountUid uids[8]{};
    s32 count = 0;
    if (R_SUCCEEDED(accountListAllUsers(uids, 8, &count))) {
        for (s32 i = 0; i < count; ++i) {
            if (accountUidIsValid(&uids[i])) return uids[i];
        }
    }
    return uid;
#else
    return m_selectedUid;
#endif
}

void XciFlowActivity::showToast(const std::string& msg, bool isError, float durationSec) {
    m_toastMsg = msg;
    m_toastError = isError;
    m_toastTimer = durationSec;
    app().requestRedraw();
}

void XciFlowActivity::saveFrontendAndPromptReboot(const char* styleId, const char* displayName) {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
    {
        std::ofstream out(kFrontendFile, std::ios::trunc);
        out << styleId << '\n';
    }
    m_overlayTitle = std::string("Tema cambiado a ") + displayName;
    m_overlayItems.clear();
#ifdef SWITCHU_MENU
    m_overlayItems.push_back({"Reiniciar ahora", [this]() {
        closeOverlay();
        m_launcher.reboot();
    }, false});
#endif
    m_overlayItems.push_back({"Aplicar al proximo reinicio", [this]() {
        closeOverlay();
        showToast("Tema guardado. Reinicia la consola para aplicarlo.");
    }, false});
    m_overlaySel = 0;
    maintainFontCaches(true);
    m_overlayWarmupTimer = 0.45f;
    m_overlayOpen = true;
}

void XciFlowActivity::openQuickMenu(int preserveSel, bool playOpenSfx) {
    // Trim font caches proactively so every option label rasterizes cleanly without hitting the 144-entry cap
    maintainFontCaches(true);
    m_overlayWarmupTimer = 0.45f;
    m_overlayTitle = "XCIFlow";
    m_overlayItems.clear();
    const std::string profLabel = m_selectedUserName.empty()
        ? std::string("Cambiar perfil de usuario")
        : ("Perfil: " + m_selectedUserName);
    m_overlayItems.push_back({profLabel, [this]() {
        closeOverlay();
        openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
            m_selectedUid = uid;
            for (const auto& u : m_users) {
                if (sameUid(u.uid, uid)) {
                    m_selectedUserName = u.name;
                    break;
                }
            }
            saveSelectedUserPreference(uid);
            showToast("Perfil activo: " + m_selectedUserName);
        });
    }, false});

    m_overlayItems.push_back({"Re-escanear XCI (microSD y USB)", [this]() {
        closeOverlay();
        startXciScan(true);
        startInstalledRefresh();
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextPollAt = m_time + 0.1f;
        }
        showToast("Escaneando cartuchos y apps...");
    }, false});

    m_overlayItems.push_back({"Sonidos de cartuchos", [this]() {
        const int curRow = m_overlaySel;
        const bool nextState = !m_cartridgeSoundsEnabled;
        setCartridgeSoundsEnabled(nextState);
        m_audio.play(nextState ? "select" : "back");
        openQuickMenu(curRow, false);
    }, false, true, m_cartridgeSoundsEnabled});

    const std::string nxLabel = std::string("Jugadores online (OpenPak/Pando): ") + (m_nextendoEnabled ? "SI" : "NO");
    m_overlayItems.push_back({nxLabel, [this]() {
        const int curRow = m_overlaySel;
        m_nextendoEnabled = !m_nextendoEnabled;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextPollAt = m_time + 0.3f;
        }
        saveViewState();
        m_audio.play("select");
        openQuickMenu(curRow, false);
    }, false});

    if (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0) {
        m_overlayItems.push_back({"Desmontar cartucho actual", [this]() {
            closeOverlay();
            setCategory(Category::Cartridges);
            beginEject();
        }, false});
    }

    m_overlayItems.push_back({"Ajustes de la consola", [this]() {
        closeOverlay();
        openConsoleSettings();
    }, false});

    m_overlayItems.push_back({"Sincronizar controles", [this]() {
        closeOverlay();
        m_jingles.stopPlayback(m_audio);
        launchControllerSync();
    }, false});

    m_overlayItems.push_back({"Cambiar tema a qLaunch Mod", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot("qlaunchmod", "qLaunch Mod");
    }, false});
    m_overlayItems.push_back({"Cambiar tema a PS Vita", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot("psvita", "PS Vita");
    }, false});
    m_overlayItems.push_back({"Cambiar tema a CardsNX", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot("cards", "CardsNX");
    }, false});
    m_overlayItems.push_back({"Cambiar tema a HomeNX", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot("homenx", "HomeNX");
    }, false});
    m_overlayItems.push_back({"Abrir NXToggle", [this]() {
        closeOverlay();
        m_jingles.stopPlayback(m_audio);
        cards::Game toggle;
        toggle.path = kNxToggleNro;
        toggle.name = "NXToggle";
        launchAppletNro(toggle);
    }, false});

#ifdef SWITCHU_MENU
    m_overlayItems.push_back({"Suspender consola", [this]() {
        closeOverlay();
        m_jingles.stopPlayback(m_audio);
        m_launcher.enterSleep();
    }, false});
    m_overlayItems.push_back({"Reiniciar consola", [this]() {
        closeOverlay();
        m_jingles.stopPlayback(m_audio);
        m_launcher.reboot();
    }, false});
    m_overlayItems.push_back({"Apagar consola", [this]() {
        closeOverlay();
        m_jingles.stopPlayback(m_audio);
        m_launcher.shutdown();
    }, true});
#endif

    const int nItems = static_cast<int>(m_overlayItems.size());
    m_overlaySel = (preserveSel >= 0 && nItems > 0) ? std::clamp(preserveSel, 0, nItems - 1) : 0;
    m_overlayOpen = true;
    if (playOpenSfx) {
        m_audio.play("open_modal");
    }
    app().requestRedraw();
}

void XciFlowActivity::launchControllerSync() {
    saveViewState();
    cards::flushWrites();
#ifdef SWITCHU_MENU
    m_launcher.launchControllerPairing();
#else
    m_audio.pause();
    m_launcher.launchControllerPairing();
    m_audio.resume();
    app().requestRedraw();
#endif
}

void XciFlowActivity::ensureConsoleSettings() {
    if (!m_i18nReady) {
        std::error_code ec;
        const std::string i18nDir = std::filesystem::exists("sdmc:/switch/SwitchU/i18n", ec)
            ? std::string("sdmc:/switch/SwitchU/i18n")
            : std::string("romfs:/i18n");
        nxui::I18n::instance().initialize(i18nDir, "en-US");
        m_i18nReady = true;
    }

    if (!m_dialog) {
        m_dialog = std::make_shared<OverlayDialog>();
        m_dialog->setFont(&m_menuFont);
        m_dialog->setSmallFont(&m_subFont);
        m_dialog->setTheme(&m_settingsTheme);
        m_dialog->onNavigateSfx([this]() { m_audio.play("navigation"); });
        m_dialog->onActivateSfx([this]() { m_audio.play("select"); });
        m_dialog->onCloseSfx([this]() { m_audio.play("hide_modal"); });
    }

    if (m_settings) return;

    m_settings = std::make_shared<SettingsScreen>();
    m_settings->setFont(&m_menuFont);
    m_settings->setSmallFont(&m_subFont);
    m_settings->setTheme(&m_settingsTheme);
    m_settings->setUiLanguageOverride("auto");
    m_settings->setClockUse12HourState(true);

    m_settings->onNavigateSfx([this]() { m_audio.play("navigation"); });
    m_settings->onActivateSfx([this]() { m_audio.play("select"); });
    m_settings->onCloseSfx([this]() { m_audio.play("hide_modal"); });
    m_settings->onToggleSfx([this](bool on) { m_audio.play(on ? "select" : "back"); });
    m_settings->onSliderSfx([this](bool) { m_audio.play("navigation"); });
    m_settings->onClosed([this]() { app().requestRedraw(); });

    m_settings->onUiLanguageChange([this](const std::string& tag) {
        if (tag.empty() || tag == "auto") {
            nxui::I18n::instance().setLanguageAuto();
        } else {
            nxui::I18n::instance().setLanguage(tag);
        }
        if (m_settings) {
            m_settings->setUiLanguageOverride(tag.empty() ? "auto" : tag);
            m_settings->refreshTranslations();
        }
        app().requestRedraw();
    });

    m_settings->onNetConnect([this]() {
        if (m_settings) m_settings->hide();
        saveViewState();
        cards::flushWrites();
        m_launcher.launchNetConnect();
    });

    m_settings->onControllerPairing([this]() {
        if (m_settings) m_settings->hide();
        launchControllerSync();
    });

    m_settings->onControllerRemapping([this]() {
        if (m_settings) m_settings->hide();
        saveViewState();
        cards::flushWrites();
#ifdef SWITCHU_MENU
        m_launcher.launchControllerRemapping();
#else
        m_audio.pause();
        m_launcher.launchControllerRemapping();
        m_audio.resume();
        app().requestRedraw();
#endif
    });

    m_settings->onFindControllers([this]() {
        m_launcher.findControllers();
    });

    m_settings->onRescanApps([this]() {
        startXciScan(true);
        startInstalledRefresh();
        showToast("Escaneando cartuchos y apps...");
    });

#ifdef SWITCHU_MENU
    m_settings->onSleepRequest([this]() {
        if (m_settings) m_settings->hide();
        m_launcher.enterSleep();
    });
    m_settings->onShutdownRequest([this]() {
        if (m_settings) m_settings->hide();
        m_launcher.shutdown();
    });
    m_settings->onRebootRequest([this]() {
        if (m_settings) m_settings->hide();
        m_launcher.reboot();
    });
#endif

    m_settings->onDialogRequest([this](const std::string& title,
                                       const std::string& msg,
                                       std::vector<SettingsScreen::DialogButtonDef> buttons) {
        if (!m_dialog) return;
        std::vector<OverlayDialog::ButtonDef> dlgButtons;
        dlgButtons.reserve(buttons.size());
        for (const auto& b : buttons) {
            auto cb = b.onPress;
            dlgButtons.push_back({b.label, [this, cb]() {
                m_audio.play("select");
                if (m_dialog) m_dialog->hide();
                if (cb) cb();
                if (m_settings && m_settings->isActive()) {
                    focusManager().setFocus(m_settings.get());
                }
            }, true});
        }
        m_dialog->show(title, msg, std::move(dlgButtons), 0, [this]() {
            if (m_settings && m_settings->isActive()) {
                focusManager().setFocus(m_settings.get());
            }
        });
        focusManager().setFocus(m_dialog.get());
        app().requestRedraw();
    });

    m_settings->onDateTimeEditorRequest(
        [this](const TabbedOverlayScreen::DateTimeEditorValue& initial,
               TabbedOverlayScreen::DateTimeCommitCb onCommit) {
            if (!m_dialog) return;
            OverlayDialog::DateTimeValue dialogValue;
            dialogValue.year   = initial.year;
            dialogValue.month  = initial.month;
            dialogValue.day    = initial.day;
            dialogValue.hour   = initial.hour;
            dialogValue.minute = initial.minute;
            m_dialog->showDateTimeEditor(
                dialogValue,
                [this, onCommit = std::move(onCommit)](const OverlayDialog::DateTimeValue& value) mutable {
                    TabbedOverlayScreen::DateTimeEditorValue committed;
                    committed.year   = value.year;
                    committed.month  = value.month;
                    committed.day    = value.day;
                    committed.hour   = value.hour;
                    committed.minute = value.minute;
                    const bool saved = !onCommit || onCommit(committed);
                    if (saved) {
                        updateLocalClock(true);
                        if (m_settings && m_settings->isActive()) {
                            focusManager().setFocus(m_settings.get());
                        }
                    }
                    return saved;
                },
                [this]() {
                    if (m_settings && m_settings->isActive()) {
                        focusManager().setFocus(m_settings.get());
                    }
                });
            focusManager().setFocus(m_dialog.get());
            app().requestRedraw();
        });
}

void XciFlowActivity::openConsoleSettings() {
    ensureConsoleSettings();
    if (!m_settings) return;
    clearTransientInputState();
    m_settings->show();
    focusManager().setFocus(m_settings.get());
    m_jingles.stopPlayback(m_audio);
    m_audio.play("open_modal");
    app().requestRedraw();
}

void XciFlowActivity::openConfirmClose(std::uint64_t /*runningTid*/, const std::string& nextName,
                                       std::function<void()> onClosed) {
    m_overlayTitle = "Hay un juego abierto";
    m_overlayItems.clear();
    m_overlayItems.push_back({"Cerrar juego actual y " + nextName, [this, cb = std::move(onClosed)]() {
        closeOverlay();
        m_pendingAfterClose = cb;
#ifdef SWITCHU_MENU
        m_launcher.terminateApplication();
#endif
        showToast("Cerrando juego actual...");
    }, true});
    m_overlayItems.push_back({"Cancelar", [this]() { closeOverlay(); }, false});
    m_overlaySel = 0;
    maintainFontCaches(true);
    m_overlayWarmupTimer = 0.45f;
    m_overlayOpen = true;
    m_jingles.stopPlayback(m_audio);
    m_audio.play("open_modal");
    app().requestRedraw();
}

void XciFlowActivity::openConfirmCloseOnly(std::uint64_t /*runningTid*/, const std::string& appName) {
    std::string shortName = appName.empty() ? std::string("esta aplicación") : appName;
    if (shortName.size() > 26) shortName = shortName.substr(0, 24) + "...";
    m_overlayTitle = "¿Cerrar " + shortName + "?";
    m_overlayItems.clear();
    m_overlayItems.push_back({"Cerrar aplicación", [this, shortName]() {
        closeOverlay();
        m_pendingAfterClose = nullptr;
#ifdef SWITCHU_MENU
        m_launcher.terminateApplication();
#endif
        showToast("Cerrando " + shortName + "...");
    }, true});
    m_overlayItems.push_back({"Cancelar", [this]() { closeOverlay(); }, false});
    m_overlaySel = 0;
    maintainFontCaches(true);
    m_overlayWarmupTimer = 0.45f;
    m_overlayOpen = true;
    m_jingles.stopPlayback(m_audio);
    m_audio.play("open_modal");
    app().requestRedraw();
}

void XciFlowActivity::closeOverlay() {
    m_overlayOpen = false;
    m_overlayItems.clear();
    m_audio.play("hide_modal");
    app().requestRedraw();
}

void XciFlowActivity::updateUserPickerInput() {
    if (m_userPickerClosing) return;
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_users.size());
    if (n <= 0) {
        closeUserPicker();
        return;
    }

    if (in.isDown(B::B)) {
        closeUserPicker();
        return;
    }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) {
        m_userPickerSel = (m_userPickerSel - 1 + n) % n;
        m_audio.play("navigation");
        app().requestRedraw();
    } else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) {
        m_userPickerSel = (m_userPickerSel + 1) % n;
        m_audio.play("navigation");
        app().requestRedraw();
    } else if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        const int cols = std::min(n, 4);
        if (m_userPickerSel >= cols) {
            m_userPickerSel -= cols;
            m_audio.play("navigation");
            app().requestRedraw();
        }
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        const int cols = std::min(n, 4);
        if (m_userPickerSel + cols < n) {
            m_userPickerSel += cols;
            m_audio.play("navigation");
            app().requestRedraw();
        }
    } else if (in.isDown(B::A)) {
        confirmUserPickerSelection(m_userPickerSel);
        return;
    } else if (in.touchUp()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        constexpr float kAvatarSz = 136.f;
        constexpr float kGap = 32.f;
        const int cols = std::min(n, 4);
        const int rows = (n + cols - 1) / cols;
        const float gridW = cols * kAvatarSz + (cols - 1) * kGap;
        const float rowStride = kAvatarSz + 58.f;
        const float boxW = std::max(580.f, gridW + 96.f);
        const float boxH = 156.f + rows * rowStride + 46.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        const nxui::Rect box{boxX, boxY, boxW, boxH};
        if (!box.contains(tx, ty)) {
            closeUserPicker();
            return;
        }
        for (int i = 0; i < n; ++i) {
            const int r = i / cols;
            const int c = i % cols;
            const int rowCount = std::min(cols, n - r * cols);
            const float rowW = rowCount * kAvatarSz + (rowCount - 1) * kGap;
            const float rx = (1280.f - rowW) * 0.5f + c * (kAvatarSz + kGap);
            const float ry = boxY + 132.f + r * rowStride;
            const nxui::Rect hit{rx - 10.f, ry - 10.f, kAvatarSz + 20.f, kAvatarSz + 46.f};
            if (hit.contains(tx, ty)) {
                if (i == m_userPickerSel) {
                    confirmUserPickerSelection(i);
                } else {
                    m_userPickerSel = i;
                    m_audio.play("navigation");
                    app().requestRedraw();
                }
                return;
            }
        }
    }
}

void XciFlowActivity::updateOverlayInput() {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_overlayItems.size());
    if (n <= 0) {
        m_overlayOpen = false;
        return;
    }

    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        closeOverlay();
        return;
    }
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        m_overlaySel = (m_overlaySel - 1 + n) % n;
        m_audio.play("navigation");
        app().requestRedraw();
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        m_overlaySel = (m_overlaySel + 1) % n;
        m_audio.play("navigation");
        app().requestRedraw();
    } else if (in.isDown(B::A)) {
        auto fn = m_overlayItems[static_cast<std::size_t>(m_overlaySel)].run;
        if (fn) fn();
    } else if (in.touchUp()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        const float boxW = 540.f;
        const float rowH = std::min(54.f, 560.f / static_cast<float>(std::max(1, n)));
        const float boxH = 84.f + n * rowH + 16.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        const nxui::Rect box{boxX, boxY, boxW, boxH};
        if (!box.contains(tx, ty)) {
            closeOverlay();
            return;
        }
        const int row = static_cast<int>((ty - (boxY + 74.f)) / rowH);
        if (row >= 0 && row < n) {
            m_overlaySel = row;
            auto fn = m_overlayItems[static_cast<std::size_t>(row)].run;
            if (fn) fn();
        }
    }
}

void XciFlowActivity::handleHomeButton() {
    if (m_dialog && m_dialog->isActive()) {
        m_dialog->hide();
        app().requestRedraw();
        return;
    }
    if (m_settings && m_settings->isActive()) {
        m_settings->hide();
        app().requestRedraw();
        return;
    }
    if (m_userPickerOpen) {
        closeUserPicker();
        return;
    }
    if (m_overlayOpen) {
        closeOverlay();
        return;
    }
#ifdef SWITCHU_MENU
    if (runningTitleId() != 0 && !isBusy()) {
        m_state = FlowState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_launcher.resumeApplication();
        return;
    }
#endif
    if (isWiiChannelMode() && m_wiiView.isChannelOpen() && !isBusy()) {
        m_wiiView.closeChannel(activeSel());
        m_audio.play("hide_modal");
        app().requestRedraw();
        return;
    }
}

void XciFlowActivity::pumpDaemon() {
#ifdef SWITCHU_MENU
    AppletStorage st;
    while (R_SUCCEEDED(appletPopInteractiveInData(&st))) {
        switchu::smi::DaemonNotification n{};
        s64 size = 0;
        appletStorageGetSize(&st, &size);
        if (size >= static_cast<s64>(sizeof(n))) appletStorageRead(&st, 0, &n, sizeof(n));
        appletStorageClose(&st);
        if (n.magic != switchu::smi::kNotifyMagic) continue;
        app().requestRedraw();

        using M = switchu::smi::MenuMessage;
        switch (n.msg) {
            case M::HomeRequest:
                if (!m_asleep) handleHomeButton();
                break;
            case M::ApplicationExited: {
                const bool hadRunning = m_launcher.isAppRunning();
                m_launcher.setAppRunning(false);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(0);
                auto cb = std::move(m_pendingAfterClose);
                m_pendingAfterClose = nullptr;
                if (cb) {
                    cb();
                } else if (hadRunning) {
                    showToast("Aplicación cerrada", false, 2.2f);
                }
                break;
            }
            case M::ApplicationSuspended:
                m_launcher.setAppRunning(true);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(n.app_id);
                break;
            case M::AppRecordsChanged:
                startInstalledRefresh();
                break;
            case M::AppViewFlagsUpdate:
                for (cards::Game& g : m_rawInstalledGames) {
                    if (g.id == n.app_id) g.flags = n.payload;
                }
                rebuildFilteredInstalled();
                break;
            case M::SleepSequence:
                m_asleep = true;
                if (bluetooth::IsDiscovering()) bluetooth::StopDiscovery();
                m_jingles.stopPlayback(m_audio);
                m_audio.pause();
                break;
            case M::WakeUp:
                m_asleep = false;
                m_nextendoNextPollAt = std::max(m_nextendoNextPollAt, m_time + 5.0f);
                m_audio.resume();
                app().requestRedraw();
                break;
            default:
                break;
        }
    }
#endif
}

void XciFlowActivity::onUpdate(float dt) {
    const float clampedDt = std::min(dt, 0.05f);
    m_time += clampedDt;

    pumpDaemon();

#ifdef SWITCHU_MENU
    if (!m_menuReadySent) {
        m_menuReadySent = true;
        switchu::menu::smi_cmd::menuReady();
    }
    if (!m_startedOk && m_time > 3.0f) {
        m_startedOk = true;
        std::error_code ec;
        std::filesystem::remove(kXciFlowStarting, ec);
    }
#endif

    if (m_asleep) return;

    // Deferred audio init & background scans so the first frame presents immediately (< 150 ms)
    if (!m_audioStarted && m_time > 0.20f) {
        m_audioStarted = true;
        m_audio.setMusic(false, 0);
        m_audio.setSounds(true, 80);
        m_audio.start();
    }
    if (!m_initialScansStarted && m_time > 0.30f) {
        m_initialScansStarted = true;
        startInitialScans();
    }

    if (m_audioStarted) m_audio.update();
    if (m_jingles.update(clampedDt, m_audio)) {
        app().requestRedraw();
    }
    if (m_boxArt.update(clampedDt)) {
        app().requestRedraw();
    }
    {
        const auto newlyDownloaded = m_boxArt.takeCompleted();
        if (!newlyDownloaded.empty()) {
            for (const auto& doneArt : newlyDownloaded) {
                for (const cards::Game& g : m_lists[0]) {
                    if (g.id == doneArt.gameId ||
                        BoxArtDownloader::resolveBaseTitleId(g) == doneArt.baseTid) {
                        m_artCache.requeueItem(g, ArtStyle::BoxCase);
                        break;
                    }
                }
            }
            app().requestRedraw();
        }
    }
    if (m_initialScansStarted && m_cartridgeSoundsEnabled &&
        m_sysStatus.wifiConnected && !m_lists[0].empty() && !isBusy()) {
        m_jingles.syncForCartridges(m_lists[0], true, false);
    }
    if (m_initialScansStarted && isBoxCaseMode() &&
        m_sysStatus.wifiConnected && !m_lists[0].empty() && !isBusy()) {
        m_boxArt.syncForCartridges(m_lists[0], m_sel[0], true, false);
    }
    if (m_introAlpha < 1.f) {
        m_introAlpha = std::min(1.f, m_introAlpha + clampedDt * 6.0f);
    }
    if (m_actionCooldown > 0.f) m_actionCooldown = std::max(0.f, m_actionCooldown - clampedDt);
    if (m_toastTimer > 0.f) m_toastTimer = std::max(0.f, m_toastTimer - clampedDt);
    if (m_overlayWarmupTimer > 0.f) m_overlayWarmupTimer = std::max(0.f, m_overlayWarmupTimer - clampedDt);
    maintainFontCaches(false);

    m_clockTimer += clampedDt;
    if (m_clockTimer >= 0.35f) {
        m_clockTimer = 0.f;
        updateLocalClock(true);
    }

    m_sysStatusTimer += clampedDt;
    if (m_sysStatusTimer >= 1.5f) {
        m_sysStatusTimer = 0.f;
        updateSystemStatus(true);
    }

    // Advance User Picker enter/exit zoom + fade animation
    if (m_userPickerOpen) {
        if (m_userPickerClosing) {
            const float dur = m_userPickerConfirmPending ? 0.15f : 0.16f;
            m_userPickerAnim = std::max(0.f, m_userPickerAnim - clampedDt / dur);
            if (m_userPickerAnim <= 0.001f) {
                m_userPickerAnim = 0.f;
                m_userPickerOpen = false;
                m_userPickerClosing = false;
                const bool doConfirm = m_userPickerConfirmPending;
                const AccountUid uid = m_userPickerConfirmUid;
                m_userPickerConfirmPending = false;
                auto cb = std::move(m_userPickerOnPick);
                m_userPickerOnPick = nullptr;
                app().requestRedraw();
                if (doConfirm && cb) cb(uid);
            }
        } else if (m_userPickerAnim < 1.f) {
            m_userPickerAnim = std::min(1.f, m_userPickerAnim + clampedDt / 0.20f);
        }
    }

    // Advance USB connect/disconnect staggered cartridge animations
    if (!m_usbEnterAnims.empty()) {
        for (auto it = m_usbEnterAnims.begin(); it != m_usbEnterAnims.end(); ) {
            it->second.elapsed += clampedDt;
            if (it->second.elapsed >= it->second.delay + it->second.duration) {
                it = m_usbEnterAnims.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!m_usbExitingCarts.empty()) {
        for (auto& ex : m_usbExitingCarts) {
            ex.elapsed += clampedDt;
        }
        m_usbExitingCarts.erase(
            std::remove_if(m_usbExitingCarts.begin(), m_usbExitingCarts.end(),
                           [](const UsbExitAnim& e) { return e.elapsed >= e.delay + e.duration; }),
            m_usbExitingCarts.end());
    }

    // 1. Poll background jobs
    updateNextendoPolling();
    if (m_storageJob.valid() &&
        m_storageJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const cards::XciStorageSummary sdOnly = m_storageJob.get();
        m_storageSummary.sdConnected  = sdOnly.sdConnected;
        m_storageSummary.sdHasSpace   = sdOnly.sdHasSpace;
        m_storageSummary.sdFreeBytes  = sdOnly.sdFreeBytes;
        m_storageSummary.sdTotalBytes = sdOnly.sdTotalBytes;
        m_storageSummary.sdUsedBytes  = sdOnly.sdUsedBytes;
        m_storageSummary.sdUsedRatio  = sdOnly.sdUsedRatio;
        app().requestRedraw();
    }

    if (!m_usersLoaded && m_usersJob.valid() &&
        m_usersJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        ensureUsersLoaded();
    }

    if (m_xciScanJob.valid() &&
        m_xciScanJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_xciScanJob.get();
        m_storageSummary = m_xci.summary();
        applyCartridgeListUpdate(m_xci.games(cards::XciFilter::All),
                                 /*animateUsbDelta=*/m_hasUsbBaseline,
                                 /*preserveFocus=*/true);
        m_hasUsbBaseline = true;
        if (m_xciScanWasForced) {
            m_artCache.invalidateStyle(ArtStyle::Cartridge);
            m_artCache.invalidateStyle(ArtStyle::BoxCase);
            m_artCache.invalidateStyle(ArtStyle::WiiChannel);
        } else {
            // Keep covers already loaded from control_cache; only re-bake placeholders!
            m_artCache.invalidateFallbackCartridges();
        }
        syncMountedCartridgeState(/*focusIfMounted=*/m_state == FlowState::Idle);
        rebuildFilteredInstalled();
        if (m_category == Category::Cartridges) {
            prefetchActiveArt();
        }
        requestBannerForFocused();
        if (m_cartridgeSoundsEnabled && m_sysStatus.wifiConnected && !m_lists[0].empty()) {
            m_jingles.syncForCartridges(m_lists[0], true, m_xciScanWasForced);
        }
        if (isBoxCaseMode() && m_sysStatus.wifiConnected && !m_lists[0].empty()) {
            m_boxArt.syncForCartridges(m_lists[0], m_sel[0], true, m_xciScanWasForced);
        }
        app().requestRedraw();
    }

    if (m_listsJob.valid() &&
        m_listsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LoadedLists loaded = m_listsJob.get();
        m_rawInstalledGames = std::move(loaded.rawGames);
        m_lists[2] = std::move(loaded.nroApps);
        if (!m_lists[2].empty()) {
            m_sel[2] = std::clamp(m_sel[2], 0, static_cast<int>(m_lists[2].size()) - 1);
        } else {
            m_sel[2] = 0;
            m_scroll[2] = 0.f;
        }
        rebuildFilteredInstalled();
        if (m_category != Category::Cartridges) {
            prefetchActiveArt();
            requestBannerForFocused();
        }
        app().requestRedraw();
    }

    // Periodic USB hot-plug poll every 1.2s when idle/mounted
    m_hotplugTimer += clampedDt;
    if (m_initialScansStarted && m_hotplugTimer >= 1.2f && !m_usbPollJob.valid() && !m_xciScanJob.valid() &&
        (m_state == FlowState::Idle || m_state == FlowState::Mounted)) {
        m_hotplugTimer = 0.f;
        m_usbPollJob = std::async(std::launch::async, [this]() {
            pinWorkerCore();
            return m_xci.pollUsbHotplug();
        });
    }
    if (m_usbPollJob.valid() &&
        m_usbPollJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_usbPollJob.get()) {
            m_storageSummary = m_xci.summary();
            applyCartridgeListUpdate(m_xci.games(cards::XciFilter::All),
                                     /*animateUsbDelta=*/true,
                                     /*preserveFocus=*/true);
            m_artCache.invalidateFallbackCartridges();
            syncMountedCartridgeState(false);
            rebuildFilteredInstalled();
            if (m_category == Category::Cartridges) {
                prefetchActiveArt();
                requestBannerForFocused();
            }
            if (m_cartridgeSoundsEnabled && m_sysStatus.wifiConnected && !m_lists[0].empty()) {
                m_jingles.syncForCartridges(m_lists[0], true, false);
            }
            if (isBoxCaseMode() && m_sysStatus.wifiConnected && !m_lists[0].empty()) {
                m_boxArt.syncForCartridges(m_lists[0], m_sel[0], true, false);
            }
            app().requestRedraw();
        }
    }

    // 2. Poll mount / eject futures and advance state machine animations
    m_slotParticles.update(clampedDt);
    if (m_slotImpactFlash > 0.f) {
        m_slotImpactFlash = std::max(0.f, m_slotImpactFlash - clampedDt / 0.36f);
    }

    // Smoothly track the dominant Ambient Glow color for the virtual slot border/particles
    {
        const nxui::Color accTarget = resolveSlotAccentTarget();
        if (m_slotVis <= 0.01f && !m_slotParticles.hasActive()) {
            m_slotAccent = accTarget;
        } else {
            const float ak = 1.f - std::exp(-6.5f * clampedDt);
            m_slotAccent.r += (accTarget.r - m_slotAccent.r) * ak;
            m_slotAccent.g += (accTarget.g - m_slotAccent.g) * ak;
            m_slotAccent.b += (accTarget.b - m_slotAccent.b) * ak;
            m_slotAccent.a = 1.f;
        }
    }

    if (m_state == FlowState::Mounting) {
        const bool boxMode = isBoxCaseMode();
        if (boxMode) {
            stepInsertTween(clampedDt);
            const float visTarget = smoothRange(0.38f, 0.72f, m_insertPos);
            m_slotVis += (visTarget - m_slotVis) * std::min(1.f, clampedDt * 12.f);
            if (visTarget >= 0.995f && m_slotVis > 0.985f) m_slotVis = 1.f;
        } else {
            m_slotVis = std::min(1.f, m_slotVis + clampedDt / 0.18f);
            if (m_slotVis > 0.18f) {
                stepInsertTween(clampedDt);
            }
        }
        const float glowTarget = boxMode
            ? (0.18f + 0.82f * smoothRange(0.60f, 0.96f, m_insertPos))
            : (0.22f + 0.78f * std::clamp(m_insertPos, 0.f, 1.f));
        m_slotGlow += (glowTarget - m_slotGlow) * std::min(1.f, clampedDt * 12.f);

        if (m_mountJob.valid() &&
            m_mountJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            m_mountResult = m_mountJob.get();
            m_mountResultReady = true;
        }
        if (m_mountResultReady) {
            if (!m_mountResult.ok) {
                // Mount failed or cancelled: smoothly revert cartridge out of slot & show error
                m_state = FlowState::Reverting;
                m_slotParticles.clear();
                m_slotImpactFlash = 0.f;
                m_insertImpactFired = false;
                setInsertTarget(0.f, boxMode ? 0.65f : 0.28f);
                m_labelAlpha = 0.f;
                showToast(m_mountResult.status.empty() ? "Error al montar el cartucho XCI"
                                                       : m_mountResult.status, true);
                m_audio.play("hide_modal");
                m_mountingPath.clear();
                app().requestRedraw();
            } else {
                // Fire synchronized impact flash + particle arc burst + tactile SFX at seating peak
                const bool impactReady = boxMode ? (m_insertPos >= 0.90f) : (m_insertTweenT >= 0.74f);
                if (impactReady && !m_insertImpactFired) {
                    const int mountedIdx = findMountedCartridgeIndex();
                    const bool verified = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);
                    if (verified) {
                        triggerInsertImpact();
                    }
                }
                if (m_insertImpactFired) {
                    m_labelAlpha = std::min(1.f, m_labelAlpha + clampedDt / 0.22f);
                } else {
                    m_labelAlpha = 0.f;
                }
                if (m_insertTweenT >= 0.99f) {
                    // Verify real mounted state before locking in the mounted indicator
                    const int mountedIdx = findMountedCartridgeIndex();
                    const bool verified = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);
                    if (verified) {
                        m_state = FlowState::Mounted;
                        if (mountedIdx >= 0) m_slotCartIndex = mountedIdx;
                        m_slotVis = 1.f;
                        m_insertPos = 1.f;
                        m_insertFrom = 1.f;
                        m_insertTo = 1.f;
                        m_insertTweenT = 1.f;
                        m_actionCooldown = 0.20f;
                        if (!m_insertImpactFired) {
                            triggerInsertImpact();
                        }
                        rebuildFilteredInstalled();
                    } else {
                        m_state = FlowState::Reverting;
                        m_slotParticles.clear();
                        m_slotImpactFlash = 0.f;
                        m_insertImpactFired = false;
                        setInsertTarget(0.f, boxMode ? 0.65f : 0.28f);
                        m_labelAlpha = 0.f;
                        showToast("No se pudo confirmar el montaje del cartucho", true);
                        m_audio.play("hide_modal");
                    }
                    m_mountingPath.clear();
                    app().requestRedraw();
                }
            }
        } else {
            m_labelAlpha = 0.f; // Strictly hidden until mount is confirmed
        }
    } else if (m_state == FlowState::Reverting) {
        const bool boxMode = isBoxCaseMode();
        m_labelAlpha = 0.f;
        stepInsertTween(clampedDt);
        if (boxMode) {
            m_slotVis = std::min(m_slotVis, smoothRange(0.24f, 0.64f, m_insertPos));
            m_slotGlow = std::min(m_slotGlow, smoothRange(0.32f, 0.80f, m_insertPos));
            if (m_insertPos <= 0.002f) { m_slotVis = 0.f; m_slotGlow = 0.f; }
        } else {
            m_slotGlow = std::max(0.f, m_slotGlow - clampedDt / 0.20f);
            if (m_insertPos < 0.55f) {
                m_slotVis = std::max(0.f, m_slotVis - clampedDt / 0.20f);
            }
        }
        if (m_insertTweenT >= 1.f && m_insertPos <= 0.002f && m_slotVis <= 0.002f) {
            const int mountedIdx = findMountedCartridgeIndex();
            const bool anyMounted = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);
            m_state = anyMounted ? FlowState::Mounted : FlowState::Idle;
            snapSlotState(false, anyMounted ? mountedIdx : -1);
            m_actionCooldown = 0.18f;
            app().requestRedraw();
        }
    } else if (m_state == FlowState::Ejecting) {
        const bool boxMode = isBoxCaseMode();
        m_labelAlpha = std::max(0.f, m_labelAlpha - clampedDt / (boxMode ? 0.18f : 0.13f));
        stepInsertTween(clampedDt);
        if (boxMode) {
            // Keep slot visible while cartridge smoothly lifts out of it, then fade away as card returns to case
            const float visCap = smoothRange(0.24f, 0.64f, m_insertPos);
            m_slotVis = std::min(m_slotVis, visCap);
            m_slotGlow = std::min(m_slotGlow, smoothRange(0.34f, 0.85f, m_insertPos));
            if (m_insertPos <= 0.002f) { m_slotVis = 0.f; m_slotGlow = 0.f; }
        } else {
            m_slotGlow = std::max(0.f, m_slotGlow - clampedDt / 0.22f);
            if (m_insertPos < 0.45f) {
                m_slotVis = std::max(0.f, m_slotVis - clampedDt / 0.20f);
            }
        }
        if (m_ejectJob.valid() &&
            m_ejectJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            m_ejectStatus = m_ejectJob.get();
            m_ejectResultReady = true;
        }
        if (m_ejectResultReady && m_insertTweenT >= 1.f && m_insertPos <= 0.002f && m_slotVis <= 0.002f) {
            m_xci.refreshMountedState();
            const bool stillMounted = !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0;
            if (stillMounted) {
                m_state = FlowState::Mounted;
                snapSlotState(false, findMountedCartridgeIndex());
                showToast(m_ejectStatus.empty() ? "No se pudo desmontar el cartucho" : m_ejectStatus, true);
                m_pendingMountPath.clear();
                m_actionCooldown = 0.20f;
            } else {
                m_state = FlowState::Idle;
                snapSlotState(false, -1);
                rebuildFilteredInstalled();
                const std::string nextPath = std::move(m_pendingMountPath);
                m_pendingMountPath.clear();
                bool startedNext = false;
                if (!nextPath.empty()) {
                    for (const cards::Game& cand : m_lists[0]) {
                        if (strcasecmp(cand.xciPath.c_str(), nextPath.c_str()) == 0) {
                            m_actionCooldown = 0.f;
                            beginMount(cand);
                            startedNext = true;
                            break;
                        }
                    }
                }
                if (!startedNext) {
                    m_actionCooldown = 0.18f;
                }
            }
            app().requestRedraw();
        }
    } else {
        const bool boxMode = isBoxCaseMode();
        const int mountedIdx = findMountedCartridgeIndex();
        if (m_state == FlowState::Mounted && mountedIdx < 0 &&
            m_xci.mountedPath().empty() && m_xci.mountedTitleId() == 0) {
            m_state = FlowState::Idle;
        }

        if (m_state == FlowState::Mounted && mountedIdx >= 0) {
            m_slotCartIndex = mountedIdx;
        } else if (m_slotVis <= 0.002f && m_insertPos <= 0.002f) {
            m_slotCartIndex = -1;
        }

        const bool keepMountedInserted =
            (m_category == Category::Cartridges) &&
            (m_state == FlowState::Mounted) &&
            (mountedIdx >= 0);

        if (keepMountedInserted) {
            setInsertTarget(1.f, boxMode ? 1.15f : 0.34f);
            stepInsertTween(clampedDt);
            if (boxMode) {
                const float visTarget = smoothRange(0.38f, 0.72f, m_insertPos);
                m_slotVis += (visTarget - m_slotVis) * std::min(1.f, clampedDt * 12.f);
                if (m_insertPos >= 0.995f && m_slotVis > 0.985f) m_slotVis = 1.f;
            } else {
                m_slotVis = std::min(1.f, m_slotVis + clampedDt / 0.20f);
            }
            const float gTarget = boxMode
                ? (0.18f + 0.82f * smoothRange(0.60f, 0.96f, m_insertPos))
                : (0.22f + 0.78f * std::clamp(m_insertPos, 0.f, 1.f));
            m_slotGlow += (gTarget - m_slotGlow) * std::min(1.f, clampedDt * 12.f);
            if (std::abs(m_slotGlow - 1.f) < 0.003f && m_insertPos >= 0.995f) m_slotGlow = 1.f;
            const bool impactReady = boxMode ? (m_insertPos >= 0.90f) : (m_insertTweenT >= 0.74f);
            if (!m_insertImpactFired && m_insertTo > 0.5f && impactReady) {
                triggerInsertImpact();
            }
            const float labelThreshold = boxMode ? 0.87f : 0.60f;
            if (m_insertPos > labelThreshold) {
                m_labelAlpha = std::min(1.f, m_labelAlpha + clampedDt / 0.22f);
            }
        } else {
            setInsertTarget(0.f, boxMode ? 0.68f : 0.19f);
            m_labelAlpha = std::max(0.f, m_labelAlpha - clampedDt / (boxMode ? 0.16f : 0.13f));
            stepInsertTween(clampedDt);
            if (boxMode) {
                m_slotVis = std::min(m_slotVis, smoothRange(0.32f, 0.68f, m_insertPos));
                m_slotGlow = std::min(m_slotGlow, smoothRange(0.38f, 0.86f, m_insertPos));
                if (m_insertPos <= 0.002f) { m_slotVis = 0.f; m_slotGlow = 0.f; }
            } else {
                m_slotGlow = std::max(0.f, m_slotGlow - clampedDt / 0.18f);
                m_slotVis = std::max(0.f, m_slotVis - clampedDt / 0.19f);
            }
            if (m_insertPos < 0.35f) {
                m_insertImpactFired = false;
            }
        }
    }

    // 3. Smooth scroll, category pill, layout transition & banner crossfade interpolation
    m_topBar.update(clampedDt, m_category);
    if (m_layoutManager.update(clampedDt)) {
        app().requestRedraw();
    }
    if (isWiiChannelMode() || currentWiiMix() > 0.005f) {
        if (m_wiiView.update(clampedDt, m_category, activeSel(), static_cast<int>(activeList().size()))) {
            app().requestRedraw();
        }
    }
    if (m_bannerCache.update(clampedDt)) {
        app().requestRedraw();
    }
    if (!m_touchDragging) {
        const float targetScroll = static_cast<float>(activeSel());
        const float k = 1.f - std::exp(-12.5f * clampedDt);
        activeScroll() += (targetScroll - activeScroll()) * k;
        if (std::abs(targetScroll - activeScroll()) < 0.001f) activeScroll() = targetScroll;
    }

    // 4. Upload up to 2 decoded cartridge textures (or 4 compact Wii thumbnails) + 1 banner per frame
    const int uploadBudget = isWiiChannelMode() ? 4 : 2;
    if (m_artCache.pumpUploads(app().gpu(), app().renderer(), m_time, uploadBudget)) {
        app().requestRedraw();
    }
    if (m_bannerCache.pumpUploads(app().gpu(), app().renderer(), m_time)) {
        app().requestRedraw();
    }

    // 4b. Smooth ambient glow color interpolation toward focused item's dominant cover accent
    if (const cards::Game* cur = focusedItem()) {
        const ArtStyle style = activeArtStyle();
        nxui::Color accent;
        if (m_artCache.findAccentColor(cur->id, style, accent) ||
            (m_category == Category::Cartridges &&
             m_artCache.findAccentColor(cur->id, ArtStyle::Cartridge, accent))) {
            m_glowTarget = nxui::Color(accent.r, accent.g, accent.b, 1.f);
        } else if (m_glowTarget.a < 0.01f) {
            m_glowTarget = nxui::Color(0.16f, 0.56f, 0.90f, 0.45f);
        }
    } else {
        m_glowTarget.a = 0.f;
    }
    const float gk = 1.f - std::exp(-5.5f * clampedDt);
    m_glowCurrent.r += (m_glowTarget.r - m_glowCurrent.r) * gk;
    m_glowCurrent.g += (m_glowTarget.g - m_glowCurrent.g) * gk;
    m_glowCurrent.b += (m_glowTarget.b - m_glowCurrent.b) * gk;
    m_glowCurrent.a += (m_glowTarget.a - m_glowCurrent.a) * gk;

    // 5. Handle inputs (dialog -> console settings -> user picker -> overlay -> main carousel)
    nxui::AnimationManager::instance().update(clampedDt);
    if (m_settings && m_settings->isActive()) {
        m_settings->update(clampedDt);
    }
    if (m_dialog && m_dialog->isActive()) {
        m_dialog->update(clampedDt);
    }

    auto& in = app().input();
    in.mergeRightStick();

    if (m_dialog && m_dialog->isActive()) {
        m_dialog->handleTouch(in);
        return;
    }
    if (m_settings && m_settings->isActive()) {
        m_settings->handleTouch(in);
        return;
    }

    if (m_userPickerOpen) {
        updateUserPickerInput();
        return;
    }
    if (m_overlayOpen) {
        updateOverlayInput();
        return;
    }

    if (isBusy()) {
        return;
    }

    if (isWiiChannelMode()) {
        updateWiiChannelInput(clampedDt);
        return;
    }

    using B = nxui::Button;

    // --- Track R hold vs R tap (critical for Atmosphere R+A Title Override -> hbmenu) ---
    if (in.isDown(B::R)) {
        m_rDown = true;
        m_rConsumed = false;
        m_rPressedAt = m_time;
    }

    if (in.isDown(B::A) && in.isHeld(B::R)) {
        m_rConsumed = true;
        if (m_category == Category::InstalledApps) {
            if (const cards::Game* g = focusedItem()) {
                launchInstalledApp(*g, /*titleOverride=*/true);
            }
            return;
        }
    }

    if (in.isDown(B::L)) {
        m_rConsumed = true;
        switchCategory(-1);
        return;
    }

    if (in.isUp(B::R)) {
        const float heldDuration = m_time - m_rPressedAt;
        const bool cleanTap = m_rDown && !m_rConsumed && (heldDuration < 0.40f);
        m_rDown = false;
        m_rConsumed = false;
        if (cleanTap) {
            switchCategory(+1);
            return;
        }
    }

    // Horizontal navigation with smooth key repeat
    int move = 0;
    const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

    if (leftDown) {
        move = -1;
        m_repeatDir = -1;
        m_repeatTimer = 0.28f;
    } else if (rightDown) {
        move = +1;
        m_repeatDir = +1;
        m_repeatTimer = 0.28f;
    } else if ((m_repeatDir < 0 && leftHeld) || (m_repeatDir > 0 && rightHeld)) {
        m_repeatTimer -= clampedDt;
        if (m_repeatTimer <= 0.f) {
            move = m_repeatDir;
            m_repeatTimer = 0.095f;
        }
    } else {
        m_repeatDir = 0;
    }

    if (move != 0) {
        if (m_rDown) m_rConsumed = true;
        selectIndex(activeSel() + move, true);
    }

    if (in.isDown(B::A) && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        activateFocusedItem(/*titleOverride=*/false);
        return;
    }

    if (in.isDown(B::B) && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        if (m_category == Category::Cartridges && hasMountedCartridge()) {
            beginEject();
        } else if (m_category == Category::InstalledApps) {
            if (const cards::Game* g = focusedItem(); g && isTitleRunning(g->id)) {
                openConfirmCloseOnly(g->id, g->name);
            }
        }
        return;
    }

    if (in.isDown(B::X)) {
        if (m_rDown) m_rConsumed = true;
        cycleCartridgeLayout();
        return;
    }

    if (in.isDown(B::Y)) {
        if (m_rDown) m_rConsumed = true;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextPollAt = m_time + 0.1f;
        }
        if (m_category == Category::Cartridges) {
            startXciScan(true);
            showToast("Re-escaneando cartuchos XCI...");
        } else {
            startInstalledRefresh();
            showToast("Actualizando aplicaciones...");
        }
        return;
    }

    if (in.isDown(B::Plus)) {
        if (m_rDown) m_rConsumed = true;
        openQuickMenu();
        return;
    }

    // Touch controls
    const ArtStyle activeStyle = activeArtStyle();
    const LayoutVisualStyle activeVis = m_layoutManager.evaluateVisualStyle(activeStyle);
    auto hitViewHint = [this](float tx, float ty) {
        if (m_viewHintRect.width <= 0.f || m_viewHintRect.height <= 0.f) return false;
        const nxui::Rect pad{m_viewHintRect.x - 8.f, m_viewHintRect.y - 8.f,
                             m_viewHintRect.width + 16.f, m_viewHintRect.height + 16.f};
        return pad.contains(tx, ty);
    };

    if (in.touchDown()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        m_touchOnSettingsBtn = m_topBar.hitTestSettings(tx, ty);
        m_touchOnActionBtn = !m_touchOnSettingsBtn && m_topBar.hitTestAction(tx, ty);
        m_touchOnViewHint = !m_touchOnSettingsBtn && !m_touchOnActionBtn && hitViewHint(tx, ty);
        m_touchOnCarousel = !m_touchOnSettingsBtn && !m_touchOnActionBtn && !m_touchOnViewHint &&
                            (ty > 140.f && ty < 712.f);
        m_touchDragging = false;
        m_touchStartScroll = activeScroll();
        if (m_touchOnSettingsBtn || m_touchOnActionBtn || m_touchOnViewHint) {
            app().requestRedraw();
        }
    }
    if (in.isTouching() && m_touchOnSettingsBtn) {
        if (!m_topBar.hitTestSettings(in.touchX(), in.touchY())) {
            m_touchOnSettingsBtn = false;
            app().requestRedraw();
        }
    }
    if (in.isTouching() && m_touchOnActionBtn) {
        if (!m_topBar.hitTestAction(in.touchX(), in.touchY())) {
            m_touchOnActionBtn = false;
            app().requestRedraw();
        }
    }
    if (in.isTouching() && m_touchOnViewHint) {
        if (!hitViewHint(in.touchX(), in.touchY())) {
            m_touchOnViewHint = false;
            app().requestRedraw();
        }
    }
    if (in.isTouching() && m_touchOnCarousel && !activeList().empty()) {
        const float dx = in.touchX() - in.touchStartX();
        if (!m_touchDragging && std::abs(dx) > 16.f) m_touchDragging = true;
        if (m_touchDragging) {
            const float last = static_cast<float>(activeList().size() - 1);
            const float dragDiv = std::max(80.f, activeVis.dragPixelsPerItem);
            activeScroll() = std::clamp(m_touchStartScroll - dx / dragDiv, -0.35f, last + 0.35f);
            const int near = std::clamp(static_cast<int>(std::lround(activeScroll())), 0, static_cast<int>(last));
            if (near != activeSel()) selectIndex(near, true);
        }
    }
    if (in.touchUp()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        const bool wasSettingsPressed = m_touchOnSettingsBtn;
        const bool wasActionPressed = m_touchOnActionBtn;
        const bool wasViewHintPressed = m_touchOnViewHint;
        m_touchOnSettingsBtn = false;
        m_touchOnActionBtn = false;
        m_touchOnViewHint = false;
        if (wasSettingsPressed) {
            m_touchOnCarousel = false;
            m_touchDragging = false;
            app().requestRedraw();
            if (m_topBar.hitTestSettings(tx, ty)) {
                if (m_rDown) m_rConsumed = true;
                openQuickMenu();
                return;
            }
        } else if (wasActionPressed) {
            m_touchOnCarousel = false;
            m_touchDragging = false;
            app().requestRedraw();
            if (m_topBar.hitTestAction(tx, ty)) {
                if (m_rDown) m_rConsumed = true;
                activateFocusedItem(in.isHeld(B::R));
                return;
            }
        } else if (wasViewHintPressed) {
            m_touchOnCarousel = false;
            m_touchDragging = false;
            app().requestRedraw();
            if (hitViewHint(tx, ty)) {
                if (m_rDown) m_rConsumed = true;
                cycleCartridgeLayout();
                return;
            }
        } else if (m_touchDragging) {
            m_touchDragging = false;
        } else {
            const int tabHit = m_topBar.hitTestTab(tx, ty);
            if (tabHit >= 0) {
                setCategory(static_cast<Category>(tabHit));
            } else if (m_topBar.hitTestSettings(tx, ty)) {
                if (m_rDown) m_rConsumed = true;
                openQuickMenu();
                return;
            } else if (m_topBar.hitTestAction(tx, ty)) {
                if (m_rDown) m_rConsumed = true;
                activateFocusedItem(in.isHeld(B::R));
                return;
            } else if (const int arrowDir = m_carousel.hitTestArrow(tx, ty, activeStyle, m_layoutManager);
                       arrowDir != 0 && !activeList().empty()) {
                selectIndex(activeSel() + arrowDir, true);
            } else if (m_touchOnCarousel && !activeList().empty()) {
                const int hit = m_carousel.hitTest(tx, ty, static_cast<int>(activeList().size()),
                                                   activeScroll(), activeStyle, m_layoutManager);
                if (hit >= 0) {
                    if (hit != activeSel()) {
                        selectIndex(hit, true);
                    } else if (m_actionCooldown <= 0.f) {
                        activateFocusedItem(in.isHeld(B::R));
                    }
                }
            }
        }
        m_touchOnCarousel = false;
    }
}

void XciFlowActivity::updateWiiChannelInput(float dt) {
    auto& in = app().input();
    using B = nxui::Button;
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());

    // Preserve R hold vs R tap (critical for Atmosphere R+A Title Override -> hbmenu)
    if (in.isDown(B::R)) {
        m_rDown = true;
        m_rConsumed = false;
        m_rPressedAt = m_time;
    }

    if (in.isDown(B::A) && in.isHeld(B::R)) {
        m_rConsumed = true;
        if (m_category == Category::InstalledApps) {
            if (const cards::Game* g = focusedItem()) {
                launchInstalledApp(*g, /*titleOverride=*/true);
            }
            return;
        }
    }

    // =========================================================================
    // A. Full-Screen Channel Preview Mode (Opened by pressing A on a grid tile)
    // =========================================================================
    if (m_wiiView.isChannelOpen()) {
        if (in.isDown(B::B)) {
            if (m_rDown) m_rConsumed = true;
            m_wiiView.closeChannel(activeSel());
            m_audio.play("hide_modal");
            app().requestRedraw();
            return;
        }
        if (in.isDown(B::Plus)) {
            if (m_rDown) m_rConsumed = true;
            openQuickMenu();
            return;
        }
        if (in.isDown(B::Minus)) {
            if (m_rDown) m_rConsumed = true;
            const bool dark = m_wiiView.toggleDarkMode();
            saveViewState();
            m_audio.play(dark ? "select" : "back");
            showToast(dark ? "Modo Canales: Oscuro" : "Modo Canales: Claro", false, 1.5f);
            app().requestRedraw();
            return;
        }
        if (!m_wiiView.isChannelInteractive()) {
            return;
        }

        // Lateral (< / >) switching between channels without leaving full-screen
        int step = 0;
        const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL) || in.isDown(B::ZL);
        const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::ZR);
        const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
        const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

        if (leftDown) {
            step = -1;
            m_repeatDir = -1;
            m_repeatTimer = 0.28f;
        } else if (rightDown) {
            step = +1;
            m_repeatDir = +1;
            m_repeatTimer = 0.28f;
        } else if ((m_repeatDir < 0 && leftHeld) || (m_repeatDir > 0 && rightHeld)) {
            m_repeatTimer -= dt;
            if (m_repeatTimer <= 0.f) {
                step = m_repeatDir;
                m_repeatTimer = 0.12f;
            }
        } else {
            m_repeatDir = 0;
        }

        if (in.isDown(B::L)) {
            m_rConsumed = true;
            step = -1;
        }
        if (in.isUp(B::R)) {
            const float heldDuration = m_time - m_rPressedAt;
            const bool cleanTap = m_rDown && !m_rConsumed && (heldDuration < 0.40f);
            m_rDown = false;
            m_rConsumed = false;
            if (cleanTap) step = +1;
        }

        if (step != 0 && n > 1) {
            if (m_rDown) m_rConsumed = true;
            stepFullScreenChannel(step);
            return;
        }

        if (in.isDown(B::A) && m_actionCooldown <= 0.f) {
            if (m_rDown) m_rConsumed = true;
            activateFocusedItem(/*titleOverride=*/false);
            return;
        }

        const int mountedIdx = findMountedCartridgeIndex();
        const int runningInstalledIdx = (m_category == Category::InstalledApps) ? findRunningInstalledIndex() : -1;
        const bool focusedIsMounted = (m_category == Category::Cartridges && mountedIdx >= 0 && mountedIdx == activeSel());
        const bool focusedIsRunning = (m_category == Category::InstalledApps && runningInstalledIdx >= 0 && runningInstalledIdx == activeSel());
        const bool hasSecondary = focusedIsMounted || focusedIsRunning;

        if (in.isDown(B::Y) && m_actionCooldown <= 0.f) {
            if (m_rDown) m_rConsumed = true;
            if (focusedIsMounted) {
                beginEject();
            } else if (focusedIsRunning) {
                if (const cards::Game* g = focusedItem()) {
                    openConfirmCloseOnly(g->id, g->name);
                }
            }
            return;
        }

        // Touch controls inside full-screen channel
        if (in.touchUp()) {
            const auto hit = m_wiiView.hitTestChannel(in.touchX(), in.touchY(), hasSecondary, n);
            switch (hit) {
                case WiiChannelView::ChannelHitKind::Back:
                    m_wiiView.closeChannel(activeSel());
                    m_audio.play("hide_modal");
                    app().requestRedraw();
                    return;
                case WiiChannelView::ChannelHitKind::Primary:
                    if (m_actionCooldown <= 0.f) {
                        activateFocusedItem(in.isHeld(B::R));
                    }
                    return;
                case WiiChannelView::ChannelHitKind::Secondary:
                    if (focusedIsMounted) {
                        beginEject();
                    } else if (focusedIsRunning) {
                        if (const cards::Game* g = focusedItem()) {
                            openConfirmCloseOnly(g->id, g->name);
                        }
                    }
                    return;
                case WiiChannelView::ChannelHitKind::PrevChannel:
                    stepFullScreenChannel(-1);
                    return;
                case WiiChannelView::ChannelHitKind::NextChannel:
                    stepFullScreenChannel(+1);
                    return;
                default:
                    break;
            }
        }
        return;
    }

    // =========================================================================
    // B. Wii 4x3 Channel Grid Menu Mode
    // =========================================================================
    if (in.isDown(B::L)) {
        m_rConsumed = true;
        switchCategory(-1);
        return;
    }

    if (in.isUp(B::R)) {
        const float heldDuration = m_time - m_rPressedAt;
        const bool cleanTap = m_rDown && !m_rConsumed && (heldDuration < 0.40f);
        m_rDown = false;
        m_rConsumed = false;
        if (cleanTap) {
            switchCategory(+1);
            return;
        }
    }

    if (in.isDown(B::ZL)) {
        if (m_rDown) m_rConsumed = true;
        flipWiiPage(-1);
        return;
    }
    if (in.isDown(B::ZR)) {
        if (m_rDown) m_rConsumed = true;
        flipWiiPage(+1);
        return;
    }

    // 2D grid navigation (Left/Right + Up/Down with smooth key repeat)
    int moveX = 0;
    const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

    if (leftDown) {
        moveX = -1;
        m_repeatDir = -1;
        m_repeatTimer = 0.26f;
    } else if (rightDown) {
        moveX = +1;
        m_repeatDir = +1;
        m_repeatTimer = 0.26f;
    } else if ((m_repeatDir < 0 && leftHeld) || (m_repeatDir > 0 && rightHeld)) {
        m_repeatTimer -= dt;
        if (m_repeatTimer <= 0.f) {
            moveX = m_repeatDir;
            m_repeatTimer = 0.105f;
        }
    } else {
        m_repeatDir = 0;
    }

    int moveY = 0;
    const bool upDown   = in.isDown(B::DUp)   || in.isDown(B::LStickU);
    const bool downDown = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool upHeld   = in.isHeld(B::DUp)   || in.isHeld(B::LStickU);
    const bool downHeld = in.isHeld(B::DDown) || in.isHeld(B::LStickD);

    if (upDown) {
        moveY = -1;
        m_repeatDirY = -1;
        m_repeatTimerY = 0.26f;
    } else if (downDown) {
        moveY = +1;
        m_repeatDirY = +1;
        m_repeatTimerY = 0.26f;
    } else if ((m_repeatDirY < 0 && upHeld) || (m_repeatDirY > 0 && downHeld)) {
        m_repeatTimerY -= dt;
        if (m_repeatTimerY <= 0.f) {
            moveY = m_repeatDirY;
            m_repeatTimerY = 0.12f;
        }
    } else {
        m_repeatDirY = 0;
    }

    if (moveX != 0) {
        if (m_rDown) m_rConsumed = true;
        moveWiiGridSelection(moveX, 0);
    } else if (moveY != 0) {
        if (m_rDown) m_rConsumed = true;
        moveWiiGridSelection(0, moveY);
    }

    // Pressing (A) opens the Full-Screen Channel Preview with Wii Zoom-In animation
    if (in.isDown(B::A) && m_actionCooldown <= 0.f && n > 0) {
        if (m_rDown) m_rConsumed = true;
        m_wiiView.openChannel(activeSel());
        m_audio.play("open_modal");
        requestBannerForFocused();
        app().requestRedraw();
        return;
    }

    if (in.isDown(B::B) && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        if (m_category == Category::Cartridges && hasMountedCartridge()) {
            beginEject();
        } else if (m_category == Category::InstalledApps) {
            if (const cards::Game* g = focusedItem(); g && isTitleRunning(g->id)) {
                openConfirmCloseOnly(g->id, g->name);
            }
        }
        return;
    }

    if (in.isDown(B::X)) {
        if (m_rDown) m_rConsumed = true;
        cycleCartridgeLayout();
        return;
    }

    if (in.isDown(B::Minus)) {
        if (m_rDown) m_rConsumed = true;
        const bool dark = m_wiiView.toggleDarkMode();
        saveViewState();
        m_audio.play(dark ? "select" : "back");
        showToast(dark ? "Modo Canales: Oscuro" : "Modo Canales: Claro", false, 1.5f);
        app().requestRedraw();
        return;
    }

    if (in.isDown(B::Y)) {
        if (m_rDown) m_rConsumed = true;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextPollAt = m_time + 0.1f;
        }
        if (m_category == Category::Cartridges) {
            startXciScan(true);
            showToast("Re-escaneando cartuchos XCI...");
        } else {
            startInstalledRefresh();
            showToast("Actualizando aplicaciones...");
        }
        return;
    }

    if (in.isDown(B::Plus)) {
        if (m_rDown) m_rConsumed = true;
        openQuickMenu();
        return;
    }

    // Touch controls & horizontal swipe page-turn on the Wii Channel Grid
    if (in.touchDown()) {
        m_wiiTouchSwiped = false;
    }
    if (in.isTouching() && !m_wiiTouchSwiped && n > 0) {
        const float dx = in.touchX() - in.touchStartX();
        const float startY = in.touchStartY();
        if (startY > 84.f && startY < 584.f && std::abs(dx) > 72.f) {
            m_wiiTouchSwiped = true;
            flipWiiPage(dx < 0.f ? +1 : -1);
            return;
        }
    }
    if (in.touchUp()) {
        if (m_wiiTouchSwiped) {
            m_wiiTouchSwiped = false;
            return;
        }
        const auto hit = m_wiiView.hitTestGrid(in.touchX(), in.touchY(), n);
        switch (hit.kind) {
            case WiiChannelView::GridHitKind::Tab:
                if (hit.index >= 0) setCategory(static_cast<Category>(hit.index));
                return;
            case WiiChannelView::GridHitKind::Settings:
                openQuickMenu();
                return;
            case WiiChannelView::GridHitKind::ModeSwitch:
                cycleCartridgeLayout();
                return;
            case WiiChannelView::GridHitKind::ThemeToggle: {
                const bool dark = m_wiiView.toggleDarkMode();
                saveViewState();
                m_audio.play(dark ? "select" : "back");
                showToast(dark ? "Modo Canales: Oscuro" : "Modo Canales: Claro", false, 1.5f);
                app().requestRedraw();
                return;
            }
            case WiiChannelView::GridHitKind::PagePrev:
                flipWiiPage(-1);
                return;
            case WiiChannelView::GridHitKind::PageNext:
                flipWiiPage(+1);
                return;
            case WiiChannelView::GridHitKind::Channel:
                if (hit.index >= 0 && hit.index < n) {
                    if (hit.index != activeSel()) {
                        selectIndex(hit.index, true);
                        m_wiiView.syncSelection(activeSel(), n, true);
                    } else if (m_actionCooldown <= 0.f) {
                        m_wiiView.openChannel(activeSel());
                        m_audio.play("open_modal");
                        requestBannerForFocused();
                        app().requestRedraw();
                    }
                }
                return;
            default:
                break;
        }
    }
}

void XciFlowActivity::drawBackground(nxui::Renderer& r) {
    // Solid pure black background (#000000)
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 1.f));

    const ArtStyle style = (m_category == Category::Cartridges)
        ? ArtStyle::Cartridge : ArtStyle::SquareIcon;
    const LayoutVisualStyle vis = m_layoutManager.evaluateVisualStyle(style);

    // Full-screen game banner + cinematic scrims (fades smoothly in/out during layout transitions)
    if (vis.bannerOpacity > 0.005f && !activeList().empty()) {
        m_bannerCache.draw(r, vis.bannerOpacity * m_introAlpha, m_time, m_glowCurrent);
    }

    // Subtle radial ambient glow behind active center item, scaled by active layout style
    if (m_ambientGlowTex.valid() && m_glowCurrent.a > 0.005f && vis.ambientGlowOpacity > 0.005f) {
        constexpr float cx = 640.f;
        const float cy = 420.f + 150.f * vis.heroAlignT;
        constexpr float w  = 960.f;
        constexpr float h  = 640.f;
        const float opacity = 0.80f * m_glowCurrent.a * m_introAlpha * vis.ambientGlowOpacity;
        r.drawTexture(&m_ambientGlowTex,
                      {cx - w * 0.5f, cy - h * 0.5f, w, h},
                      nxui::Color(m_glowCurrent.r, m_glowCurrent.g, m_glowCurrent.b, opacity));
    }
}

void XciFlowActivity::drawEmptyState(nxui::Renderer& r) {
    const char* msg = (m_category == Category::Cartridges)
        ? (m_xciScanJob.valid() ? "Escaneando cartuchos .xci en microSD y USB..."
                                : "No se encontraron archivos .xci (/games, /xci, / o USB)")
        : (m_category == Category::InstalledApps)
            ? (m_listsJob.valid() ? "Cargando aplicaciones instaladas..."
                                  : "No hay aplicaciones ni forwarders instalados")
            : (m_listsJob.valid() ? "Buscando archivos .nro en sdmc:/switch/..."
                                  : "No se encontraron archivos .nro en sdmc:/switch/");
    const nxui::Vec2 sz = m_subFont.measure(msg);
    r.drawText(msg, {(1280.f - sz.x) * 0.5f, 380.f}, &m_subFont,
               nxui::Color(0.68f, 0.72f, 0.78f, 0.90f * m_introAlpha), 1.f);
    const char* hint = "Pulsa [Y] para re-escanear  •  [+] Menu";
    const nxui::Vec2 hsz = m_subFont.measure(hint);
    r.drawText(hint, {(1280.f - hsz.x * 0.85f) * 0.5f, 418.f}, &m_subFont,
               nxui::Color(0.45f, 0.50f, 0.58f, 0.85f * m_introAlpha), 0.85f);
}

void XciFlowActivity::drawViewModeHint(nxui::Renderer& r) {
    m_viewHintRect = {};
    if (m_layoutManager.count() <= 1 || m_introAlpha <= 0.02f) return;

    const float alpha = m_introAlpha;
    const ArtStyle style = activeArtStyle();
    const float heroT = std::clamp(m_layoutManager.evaluateVisualStyle(style).heroAlignT, 0.f, 1.f);

    const std::string label = std::string("Vista: ") + m_layoutManager.activeDisplayName();
    constexpr float kTextScale = 0.76f;
    const nxui::Vec2 lsz = m_subFont.measure(label);
    const float textW = lsz.x * kTextScale;

    constexpr float kPillH  = 32.f;
    constexpr float kPillR  = kPillH * 0.5f;
    constexpr float kPadL   = 9.f;
    constexpr float kBadgeD = 20.f;
    constexpr float kGap    = 8.f;
    constexpr float kPadR   = 14.f;
    const float pillW = kPadL + kBadgeD + kGap + textW + kPadR;

    const float pillX = 1280.f - 24.f - pillW;
    // Bottom-right in CoverFlow/BoxFlow; smoothly lifts above the bottom strip in BottomRow
    const float pillY = 674.f + (404.f - 674.f) * heroT;
    const nxui::Rect pill{pillX, pillY, pillW, kPillH};
    m_viewHintRect = pill;

    const bool pressed = m_touchOnViewHint;
    const nxui::Color bgCol = pressed
        ? nxui::Color(0.11f, 0.42f, 0.64f, 0.96f * alpha)
        : nxui::Color(0.055f, 0.082f, 0.125f, 0.88f * alpha);
    const nxui::Color borderCol = pressed
        ? nxui::Color(0.58f, 0.93f, 1.0f, 0.98f * alpha)
        : nxui::Color(0.24f, 0.56f, 0.78f, 0.72f * alpha);

    r.drawRoundedRect(pill, bgCol, kPillR);
    r.drawRoundedRectOutline(pill, borderCol, kPillR, pressed ? 1.8f : 1.3f);

    const float cy = pillY + kPillH * 0.5f;
    const float bx = pillX + kPadL + kBadgeD * 0.5f;
    r.drawCircle({bx, cy}, kBadgeD * 0.5f, nxui::Color(0.95f, 0.97f, 1.0f, 0.96f * alpha), 20);
    const float xScale = 0.64f;
    const nxui::Vec2 xsz = m_tabFont.measure("X");
    r.drawText("X", {bx - xsz.x * xScale * 0.5f, cy - xsz.y * xScale * 0.5f},
               &m_tabFont, nxui::Color(0.05f, 0.08f, 0.14f, alpha), xScale);

    r.drawText(label, {pillX + kPadL + kBadgeD + kGap, cy - lsz.y * kTextScale * 0.5f},
               &m_subFont, nxui::Color(0.90f, 0.95f, 1.0f, 0.95f * alpha), kTextScale);
}

void XciFlowActivity::drawToast(nxui::Renderer& r) {
    if (m_toastTimer <= 0.f || m_toastMsg.empty()) return;
    const float a = std::clamp(m_toastTimer * 2.5f, 0.f, 1.f);
    const nxui::Vec2 sz = m_subFont.measure(m_toastMsg);
    const float padX = 28.f;
    const float w = std::min(900.f, sz.x * 0.9f + padX * 2.f);
    const float h = 40.f;
    const ArtStyle style = (m_category == Category::Cartridges)
        ? ArtStyle::Cartridge : ArtStyle::SquareIcon;
    const float heroT = std::clamp(m_layoutManager.evaluateVisualStyle(style).heroAlignT, 0.f, 1.f);
    const float wiiMix = currentWiiMix();
    // Avoid overlapping bottom cartridge strip or Wii curved bottom tray
    const float toastY = (heroT > 0.35f || wiiMix > 0.35f) ? 94.f : 668.f;
    const nxui::Rect box{(1280.f - w) * 0.5f, toastY, w, h};
    const nxui::Color bg = m_toastError
        ? nxui::Color(0.32f, 0.08f, 0.10f, 0.94f * a)
        : nxui::Color(0.11f, 0.14f, 0.19f, 0.94f * a);
    const nxui::Color border = m_toastError
        ? nxui::Color(0.95f, 0.32f, 0.34f, 0.92f * a)
        : nxui::Color(0.30f, 0.74f, 1.0f, 0.78f * a);
    r.drawRoundedRect(box, bg, 22.f);
    r.drawRoundedRectOutline(box, border, 22.f, 1.8f);
    r.drawText(m_toastMsg, {box.x + (box.width - sz.x * 0.9f) * 0.5f, box.y + (box.height - sz.y * 0.9f) * 0.5f},
               &m_subFont, nxui::Color(0.96f, 0.97f, 1.f, a), 0.9f);
}

void XciFlowActivity::drawUserPicker(nxui::Renderer& r) {
    if (!m_userPickerOpen || m_users.empty()) return;

    const float t = std::clamp(m_userPickerAnim, 0.f, 1.f);
    const float inv = 1.f - t;
    const float ease = m_userPickerClosing ? (t * t) : (1.f - inv * inv * inv);
    const float alpha = std::clamp(ease, 0.f, 1.f);
    if (alpha <= 0.005f) return;

    // Nintendo Switch HOME style modal zoom (0.92 -> 1.0) + gentle vertical settle + backdrop fade
    const float modalScale = 0.92f + 0.08f * ease;
    const float yShift = (1.f - ease) * (m_userPickerClosing ? 10.f : 14.f);
    auto sx = [&](float x) { return 640.f + (x - 640.f) * modalScale; };
    auto sy = [&](float y) { return 360.f + (y - 360.f) * modalScale + yShift; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * modalScale, rc.height * modalScale};
    };

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.78f * alpha));

    const int n = static_cast<int>(m_users.size());
    constexpr float kAvatarSz = 136.f;
    constexpr float kGap = 32.f;
    const int cols = std::min(n, 4);
    const int rows = (n + cols - 1) / cols;
    const float gridW = cols * kAvatarSz + (cols - 1) * kGap;
    const float rowStride = kAvatarSz + 58.f;
    const float boxW = std::max(580.f, gridW + 96.f);
    const float boxH = 156.f + rows * rowStride + 46.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect box{boxX, boxY, boxW, boxH};
    const nxui::Rect boxScaled = sRect(box);
    r.drawRoundedRect(boxScaled, nxui::Color(0.10f, 0.115f, 0.145f, 0.98f * alpha), 24.f * modalScale);
    r.drawRoundedRectOutline(boxScaled, nxui::Color(0.34f, 0.42f, 0.54f, 0.72f * alpha), 24.f * modalScale, 1.8f);

    const std::string title = "Selecciona un usuario";
    const float titleScale = 0.85f * modalScale;
    const nxui::Vec2 tsz = m_titleFont.measure(title);
    r.drawText(title, {sx(boxX + boxW * 0.5f) - tsz.x * titleScale * 0.5f, sy(boxY + 26.f)}, &m_titleFont,
               nxui::Color(0.96f, 0.97f, 1.f, alpha), titleScale);

    if (!m_userPickerSubtitle.empty()) {
        std::string sub = m_userPickerSubtitle;
        if (sub.size() > 46) sub = sub.substr(0, 44) + "...";
        const float subScale = 0.90f * modalScale;
        const nxui::Vec2 ssz = m_subFont.measure(sub);
        r.drawText(sub, {sx(boxX + boxW * 0.5f) - ssz.x * subScale * 0.5f, sy(boxY + 68.f)}, &m_subFont,
                   nxui::Color(0.62f, 0.68f, 0.78f, 0.95f * alpha), subScale);
    }

    r.drawRect(sRect({boxX + 32.f, boxY + 104.f, boxW - 64.f, 1.f}),
               nxui::Color(0.30f, 0.34f, 0.42f, 0.45f * alpha));

    for (int i = 0; i < n; ++i) {
        const auto& u = m_users[static_cast<std::size_t>(i)];
        const bool sel = (i == m_userPickerSel);
        const int row = i / cols;
        const int col = i % cols;
        const int rowCount = std::min(cols, n - row * cols);
        const float rowW = rowCount * kAvatarSz + (rowCount - 1) * kGap;
        const float cx = (1280.f - rowW) * 0.5f + col * (kAvatarSz + kGap) + kAvatarSz * 0.5f;
        const float cy = boxY + 132.f + row * rowStride + kAvatarSz * 0.5f;

        const float sz = sel ? (kAvatarSz * 1.07f) : kAvatarSz;
        const nxui::Rect avRect{cx - sz * 0.5f, cy - sz * 0.5f, sz, sz};
        const nxui::Rect avScaled = sRect(avRect);

        if (sel) {
            r.drawRoundedRect(sRect({avRect.x - 6.f, avRect.y - 6.f, avRect.width + 12.f, avRect.height + 12.f}),
                              nxui::Color(0.16f, 0.64f, 1.f, 0.28f * alpha), 26.f * modalScale);
        }

        if (u.avatarTex && u.avatarTex->valid()) {
            const nxui::Color tint = sel ? nxui::Color(1.f, 1.f, 1.f, alpha)
                                         : nxui::Color(0.84f, 0.86f, 0.90f, 0.92f * alpha);
            r.drawTextureRounded(u.avatarTex.get(), avScaled, 20.f * modalScale, tint);
        } else {
            r.drawRoundedRect(avScaled, nxui::Color(0.18f, 0.21f, 0.27f, alpha), 20.f * modalScale);
            std::string initial = u.name.empty() ? "?" : u.name.substr(0, 1);
            const nxui::Vec2 isz = m_titleFont.measure(initial);
            r.drawText(initial, {sx(cx) - isz.x * modalScale * 0.5f, sy(cy) - isz.y * modalScale * 0.5f},
                       &m_titleFont, nxui::Color(0.90f, 0.94f, 1.f, 0.95f * alpha), modalScale);
        }

        r.drawRoundedRectOutline(avScaled,
                                 sel ? nxui::Color(0.36f, 0.82f, 1.f, alpha)
                                     : nxui::Color(0.38f, 0.42f, 0.50f, 0.55f * alpha),
                                 20.f * modalScale, sel ? 3.5f : 1.6f);

        std::string uname = u.name.empty() ? "Usuario" : u.name;
        if (uname.size() > 14) uname = uname.substr(0, 12) + "..";
        const float nScale = (sel ? 0.92f : 0.84f) * modalScale;
        const nxui::Vec2 nsz = m_subFont.measure(uname);
        r.drawText(uname, {sx(cx) - nsz.x * nScale * 0.5f, sy(avRect.bottom() + 12.f)}, &m_subFont,
                   sel ? nxui::Color(0.98f, 0.99f, 1.f, alpha)
                       : nxui::Color(0.70f, 0.74f, 0.82f, 0.90f * alpha),
                   nScale);
    }

    const char* footer = "[A] Iniciar   •   [B] Cancelar";
    const float footerScale = 0.84f * modalScale;
    const nxui::Vec2 fsz = m_subFont.measure(footer);
    r.drawText(footer, {sx(boxX + boxW * 0.5f) - fsz.x * footerScale * 0.5f, sy(box.bottom() - 36.f)},
               &m_subFont, nxui::Color(0.58f, 0.64f, 0.74f, 0.92f * alpha), footerScale);
}

void XciFlowActivity::drawOverlay(nxui::Renderer& r) {
    if (!m_overlayOpen || m_overlayItems.empty()) return;

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.72f));

    const int n = static_cast<int>(m_overlayItems.size());
    const float boxW = 540.f;
    const float rowH = std::min(54.f, 560.f / static_cast<float>(std::max(1, n)));
    const float boxH = 84.f + n * rowH + 16.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect box{boxX, boxY, boxW, boxH};
    r.drawRoundedRect(box, nxui::Color(0.11f, 0.12f, 0.15f, 0.98f), 20.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.32f, 0.38f, 0.48f, 0.72f), 20.f, 1.6f);

    const nxui::Vec2 tsz = m_menuFont.measure(m_overlayTitle);
    r.drawText(m_overlayTitle, {boxX + (boxW - tsz.x) * 0.5f, boxY + 24.f}, &m_menuFont,
               nxui::Color(0.96f, 0.97f, 1.f, 1.f), 1.f);
    r.drawRect({boxX + 24.f, boxY + 62.f, boxW - 48.f, 1.f}, nxui::Color(0.30f, 0.34f, 0.40f, 0.45f));

    for (int i = 0; i < n; ++i) {
        const bool sel = (i == m_overlaySel);
        const auto& opt = m_overlayItems[static_cast<std::size_t>(i)];
        const nxui::Rect row{boxX + 20.f, boxY + 74.f + i * rowH, boxW - 40.f, rowH - 8.f};
        if (sel) {
            const nxui::Color fill = opt.danger
                ? nxui::Color(0.75f, 0.16f, 0.20f, 0.92f)
                : nxui::Color(0.06f, 0.46f, 0.92f, 0.94f);
            r.drawRoundedRect(row, fill, 12.f);
            r.drawRoundedRectOutline(row, nxui::Color(0.55f, 0.86f, 1.f, 0.85f), 12.f, 1.6f);
        } else {
            r.drawRoundedRect(row, nxui::Color(0.16f, 0.18f, 0.22f, 0.65f), 12.f);
        }

        const nxui::Color col = sel ? nxui::Color(1.f, 1.f, 1.f, 1.f)
                              : (opt.danger ? nxui::Color(1.f, 0.62f, 0.62f, 0.98f)
                                            : nxui::Color(0.94f, 0.96f, 1.00f, 0.98f));
        constexpr float labelScale = 0.86f;
        const nxui::Vec2 lsz = m_menuFont.measure(opt.label);
        r.drawText(opt.label, {row.x + 20.f, row.y + (row.height - lsz.y * labelScale) * 0.5f},
                   &m_menuFont, col, labelScale);

        // Sleek visual ON/OFF toggle switch pill on right side of toggle rows
        if (opt.isToggle) {
            constexpr float kSwW = 46.f;
            constexpr float kSwH = 24.f;
            constexpr float kSwR = kSwH * 0.5f;
            const float swX = row.right() - 18.f - kSwW;
            const float swY = row.y + (row.height - kSwH) * 0.5f;
            const nxui::Rect track{swX, swY, kSwW, kSwH};

            const nxui::Color trackBg = opt.toggleOn
                ? (sel ? nxui::Color(0.22f, 0.90f, 0.62f, 0.98f)
                       : nxui::Color(0.14f, 0.72f, 0.96f, 0.95f))
                : nxui::Color(0.24f, 0.27f, 0.33f, 0.95f);
            const nxui::Color trackBorder = opt.toggleOn
                ? nxui::Color(0.68f, 0.96f, 1.0f, 0.88f)
                : nxui::Color(0.42f, 0.46f, 0.54f, 0.75f);
            r.drawRoundedRect(track, trackBg, kSwR);
            r.drawRoundedRectOutline(track, trackBorder, kSwR, 1.2f);

            const float knobR = 8.5f;
            const float knobCx = opt.toggleOn ? (swX + kSwW - kSwR) : (swX + kSwR);
            const float knobCy = swY + kSwR;
            r.drawCircle({knobCx, knobCy}, knobR, nxui::Color(0.98f, 0.99f, 1.0f, 1.0f), 18);

            const char* stateTxt = opt.toggleOn ? "ON" : "OFF";
            const float stScale = 0.72f;
            const nxui::Vec2 stSz = m_menuFont.measure(stateTxt);
            const nxui::Color stCol = opt.toggleOn
                ? nxui::Color(0.92f, 0.98f, 1.0f, 0.98f)
                : nxui::Color(0.72f, 0.76f, 0.84f, 0.95f);
            r.drawText(stateTxt, {swX - 10.f - stSz.x * stScale, row.y + (row.height - stSz.y * stScale) * 0.5f},
                       &m_menuFont, stCol, stScale);
        }
    }
}

void XciFlowActivity::onRender(nxui::Renderer& r) {
    if (m_asleep) return;

    const auto& list = activeList();
    const int mountedIdx = findMountedCartridgeIndex();
    const int runningInstalledIdx = (m_category == Category::InstalledApps) ? findRunningInstalledIndex() : -1;
    const ArtStyle activeStyle = activeArtStyle();
    const ArtStyle drawStyle = renderArtStyle();
    const LayoutVisualStyle vis = m_layoutManager.evaluateVisualStyle(activeStyle);
    const float wiiMix = std::clamp(vis.wiiChannelMix, 0.f, 1.f);

    // 1. Dark Carousel Modes (CoverFlow / BoxFlow / BottomRow) — smoothly fades out when transitioning to Wii Channels
    if (wiiMix < 0.995f) {
        const float darkAlpha = (wiiMix <= 0.005f)
            ? m_introAlpha
            : (m_introAlpha * std::clamp(1.f - wiiMix * 1.15f, 0.f, 1.f));

        drawBackground(r);

        TopCategoryBar::DrawParams hdr{};
        hdr.active = m_category;
        hdr.totalCount = static_cast<int>(list.size());
        hdr.currentIndex = list.empty()
            ? 0
            : (std::clamp(activeSel(), 0, hdr.totalCount - 1) + 1);
        hdr.storage = m_storageSummary;
        hdr.clock = m_clock;
        hdr.sysStatus = m_sysStatus;
        hdr.nowSec = m_time;
        hdr.alpha = darkAlpha;
        hdr.heroAlignT = list.empty() ? 0.f : vis.heroAlignT;
        hdr.settingsPressed = m_touchOnSettingsBtn;
        hdr.actionPressed = m_touchOnActionBtn;

        if (const cards::Game* cur = focusedItem()) {
            hdr.focused.title = cur->name;
            if (m_category == Category::Cartridges) {
                const bool isCurMounted = (mountedIdx >= 0 && mountedIdx == activeSel());
                hdr.focused.versionTag = normalizeVersionTag(cur->version.empty() ? "v1.0.0" : cur->version);
                hdr.focused.latestVersionTag = cur->xciLatestVersion;
                hdr.focused.hasAvailableUpdate = cur->xciHasAvailableUpdate && !cur->xciLatestVersion.empty();
                hdr.focused.hasDlc = cur->xciHasDlc;
                hdr.focused.useUpdatePrefix = true;
                hdr.focused.sizeBytes = cur->xciSizeBytes;
                hdr.focused.isMounted = isCurMounted;
                std::string mediaTag = cur->xciIsUsb
                    ? (cur->xciUsbLabel.empty() ? std::string("USB") : ("USB: " + cur->xciUsbLabel))
                    : std::string("microSD");
                hdr.focused.subtitle = !cur->author.empty()
                    ? (cur->author + "  •  " + mediaTag)
                    : mediaTag;
                if (isCurMounted) {
                    hdr.focused.actionLabel = "Iniciar";
                } else if (hasMountedCartridge()) {
                    hdr.focused.actionLabel = "Cambiar cartucho";
                } else {
                    hdr.focused.actionLabel = "Insertar cartucho";
                }
            } else if (m_category == Category::InstalledApps) {
                const bool isCurRunning = (runningInstalledIdx >= 0 && runningInstalledIdx == activeSel());
                hdr.focused.versionTag = normalizeVersionTag(cur->version);
                hdr.focused.latestVersionTag = cur->xciLatestVersion;
                hdr.focused.hasAvailableUpdate = cur->xciHasAvailableUpdate && !cur->xciLatestVersion.empty();
                hdr.focused.useUpdatePrefix = true;
                hdr.focused.isRunning = isCurRunning;
                hdr.focused.subtitle = cur->author;
                hdr.focused.actionLabel = isCurRunning ? "Reanudar" : "Iniciar";
            } else {
                hdr.focused.versionTag = normalizeVersionTag(cur->version);
                hdr.focused.useUpdatePrefix = false;
                hdr.focused.sizeBytes = cur->xciSizeBytes;
                hdr.focused.subtitle = cur->author;
                hdr.focused.actionLabel = "Abrir NRO";
            }
            if (m_nextendoEnabled && !m_nextendoPlayers.empty()) {
                const std::uint64_t nxTid = cards::nextendoTitleId(*cur);
                if (nxTid != 0) {
                    cards::OnlineTitleCounts oc{};
                    cards::findOnlineCounts(m_nextendoPlayers, nxTid, oc);
                    hdr.focused.hasNextendo = true;
                    hdr.focused.nextendoPlayers = oc.anyActive() ? 1 : 0;
                    hdr.focused.onlineCounts = oc;
                }
            }
        }

        if (m_category == Category::Cartridges) {
            if (m_state == FlowState::Mounting) {
                hdr.focused.statusNote = "Montando cartucho virtual...";
            } else if (m_state == FlowState::Ejecting) {
                hdr.focused.statusNote = "Desmontando cartucho...";
            }
        }

        if (darkAlpha > 0.01f) {
            m_topBar.draw(r, &m_tabFont, &m_titleFont, &m_subFont, hdr);
        }

        std::vector<float> enterProgress;
        std::vector<FlowCarousel::ExitingItem> exitingItems;
        if (m_category == Category::Cartridges) {
            if (!m_usbEnterAnims.empty() && !list.empty()) {
                enterProgress.assign(list.size(), 1.f);
                for (std::size_t i = 0; i < list.size(); ++i) {
                    if (!list[i].xciIsUsb || list[i].xciPath.empty()) continue;
                    const auto it = m_usbEnterAnims.find(toLowerAscii(list[i].xciPath));
                    if (it != m_usbEnterAnims.end()) {
                        const float p = (it->second.elapsed - it->second.delay) / std::max(0.01f, it->second.duration);
                        enterProgress[i] = std::clamp(p, 0.f, 1.f);
                    }
                }
            }
            if (!m_usbExitingCarts.empty()) {
                exitingItems.reserve(m_usbExitingCarts.size());
                for (const auto& ex : m_usbExitingCarts) {
                    const float p = (ex.elapsed - ex.delay) / std::max(0.01f, ex.duration);
                    exitingItems.push_back(FlowCarousel::ExitingItem{ex.id, ex.relD, std::clamp(p, 0.f, 1.f)});
                }
            }
        }

        if (list.empty() && exitingItems.empty()) {
            if (wiiMix < 0.35f) drawEmptyState(r);
        } else if (darkAlpha > 0.01f) {
            FlowCarousel::RenderParams params;
            params.style = drawStyle;
            params.scroll = activeScroll();
            params.focusIndex = activeSel();
            params.mountedIndex = (m_category == Category::Cartridges) ? mountedIdx : -1;
            params.slotCartIndex = (m_category == Category::Cartridges) ? m_slotCartIndex : -1;
            params.runningIndex = runningInstalledIdx;
            params.slotVis = (m_category == Category::Cartridges) ? m_slotVis : 0.f;
            params.slotGlow = (m_category == Category::Cartridges) ? m_slotGlow : 0.f;
            params.slotImpactFlash = (m_category == Category::Cartridges) ? m_slotImpactFlash : 0.f;
            params.insertDepth = (m_category == Category::Cartridges) ? m_insertPos : 0.f;
            params.labelAlpha = (m_category == Category::Cartridges) ? m_labelAlpha : 0.f;
            params.slotMounting = (m_state == FlowState::Mounting);
            params.slotAccent = m_slotAccent;
            params.nowSec = m_time;
            params.alpha = darkAlpha;
            params.glowTex = m_ambientGlowTex.valid() ? &m_ambientGlowTex : nullptr;
            params.slotFont = &m_subFont;
            params.particles = (m_category == Category::Cartridges) ? &m_slotParticles : nullptr;
            params.enterProgress = enterProgress.empty() ? nullptr : &enterProgress;
            params.exitingItems = exitingItems.empty() ? nullptr : &exitingItems;
            params.nextendoPlayers = (m_nextendoEnabled && !m_nextendoPlayers.empty()) ? &m_nextendoPlayers : nullptr;

            m_carousel.draw(r, list, m_artCache, m_slotView, m_layoutManager, params);
        }

        if (wiiMix < 0.35f) {
            drawViewModeHint(r);
        }
    }

    // 2. Wii Channels Mode ("Modo Canales" 4x3 Grid + Fullscreen Channel Preview)
    if (wiiMix > 0.005f) {
        WiiChannelView::DrawParams wp{};
        wp.activeCategory = m_category;
        wp.selectedIndex = activeSel();
        wp.mountedIndex = (m_category == Category::Cartridges) ? mountedIdx : -1;
        wp.runningIndex = runningInstalledIdx;
        wp.hasMountedAny = hasMountedCartridge();
        wp.isBusy = isBusy();
        if (m_category == Category::Cartridges) {
            if (m_state == FlowState::Mounting) {
                wp.statusNote = "Montando cartucho virtual...";
            } else if (m_state == FlowState::Ejecting) {
                wp.statusNote = "Desmontando cartucho...";
            }
        }
        wp.storage = m_storageSummary;
        wp.clock = m_clock;
        wp.sysStatus = m_sysStatus;
        wp.nextendoPlayers = (m_nextendoEnabled && !m_nextendoPlayers.empty()) ? &m_nextendoPlayers : nullptr;
        wp.nextendoEnabled = m_nextendoEnabled;
        wp.nowSec = m_time;
        wp.viewMix = wiiMix;
        wp.introAlpha = m_introAlpha;

        m_wiiView.draw(r, list, m_artCache, m_bannerCache, &m_tabFont, &m_titleFont, &m_subFont, wp);
    }

    drawToast(r);
    m_jingles.drawDownloadHud(r, &m_tabFont, &m_subFont, m_time, m_introAlpha);
    const float boxHudTopY = std::max(110.f, m_jingles.hudBottomY());
    m_boxArt.drawDownloadHud(r, &m_tabFont, &m_subFont, m_time, m_introAlpha, boxHudTopY);
    drawOverlay(r);
    drawUserPicker(r);
    if (m_settings && m_settings->isActive()) {
        m_settings->render(r);
    }
    if (m_dialog && m_dialog->isActive()) {
        m_dialog->render(r);
    }
}

} // namespace xciflow
