#include "QLaunchModActivity.hpp"
#include "QLaunchSlotRenderer.hpp"
#include "InstalledAppsFilter.hpp"
#include "Settings.hpp"
#include <switchu/control_cache.hpp>
#include <switchu/frontend_style.hpp>

#include <nxui/Application.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Input.hpp>
#include "bluetooth/BluetoothManager.hpp"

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

namespace qlaunchmod {
namespace {

constexpr const char* kViewStateFile = "sdmc:/config/SwitchU/qlaunchmod_state.json";
constexpr const char* kCardsSettings = "sdmc:/config/CardsNX/settings.json";
constexpr const char* kNxToggleNro   = "sdmc:/switch/NXToggle/NXToggle.nro";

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

std::string trimLowerAscii(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return toLowerAscii(s.substr(a, b - a));
}

bool isValidEncodedImage(const std::uint8_t* data, std::size_t size) {
    if (!data || size <= 64) return false;
    const bool isJpeg = (data[0] == 0xFF && data[1] == 0xD8);
    const bool isPng  = (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G');
    return isJpeg || isPng;
}

// Synchronizes cached icons (control_cache/<TitleID>.jpg) for installed Homebrew NSP forwarders:
// 1) If a matching .nro exists on microSD with a valid embedded ASET icon (e.g. an updated port
//    like Conker: Live & Reloaded whose .nro icon was updated after the forwarder was installed),
//    keeps control_cache synced to the live .nro icon so qLaunch Mod matches hbmenu.
// 2) Otherwise (when a forwarder NSP itself was reinstalled under the same Title ID / version 0
//    with a newer icon), refreshes control_cache from HOS nsGetApplicationControlData().
std::vector<std::uint64_t> syncHomebrewForwarderIcons(const std::vector<cards::Game>& installed,
                                                      const std::vector<cards::Game>& nros,
                                                      bool refreshFromNs) {
    std::vector<std::uint64_t> refreshed;

    std::unordered_map<std::string, const cards::Game*> nroByNameAuthor;
    std::unordered_map<std::string, const cards::Game*> nroByUniqueName;
    nroByNameAuthor.reserve(nros.size());
    nroByUniqueName.reserve(nros.size());

    for (const auto& hb : nros) {
        if (hb.path.empty()) continue;
        const std::string n = trimLowerAscii(hb.name);
        if (n.empty()) continue;
        const std::string a = trimLowerAscii(hb.author);
        if (!a.empty()) {
            nroByNameAuthor.emplace(n + "\n" + a, &hb);
        }
        auto it = nroByUniqueName.find(n);
        if (it == nroByUniqueName.end()) {
            nroByUniqueName.emplace(n, &hb);
        } else {
            it->second = nullptr; // ambiguous name
        }
    }

#ifdef __SWITCH__
    std::unique_ptr<NsApplicationControlData> control;
#endif

    for (const auto& g : installed) {
        if (!g.homebrew || g.id == 0 || !g.path.empty() || g.isXci()) continue;

        const std::string n = trimLowerAscii(g.name);
        const std::string a = trimLowerAscii(g.author);
        const cards::Game* matchedNro = nullptr;
        if (!n.empty() && !a.empty()) {
            auto it = nroByNameAuthor.find(n + "\n" + a);
            if (it != nroByNameAuthor.end()) matchedNro = it->second;
        }
        if (!matchedNro && !n.empty()) {
            auto it = nroByUniqueName.find(n);
            if (it != nroByUniqueName.end() && it->second != nullptr) matchedNro = it->second;
        }

        if (matchedNro) {
            const std::vector<std::uint8_t> nroIcon = cards::gameIcon(*matchedNro);
            if (isValidEncodedImage(nroIcon.data(), nroIcon.size())) {
                const std::vector<std::uint8_t> curIcon = switchu::control_cache::readIcon(g.id);
                if (curIcon != nroIcon) {
                    if (switchu::control_cache::writeIcon(g.id, nroIcon.data(), nroIcon.size())) {
                        refreshed.push_back(g.id);
                    }
                }
                continue;
            }
        }

#ifdef __SWITCH__
        if (refreshFromNs) {
            if (!control) control = std::make_unique<NsApplicationControlData>();
            u64 size = 0;
            if (control &&
                R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, g.id,
                                                        control.get(), sizeof(NsApplicationControlData), &size)) &&
                size > sizeof(NacpStruct)) {
                const std::size_t iconSize = static_cast<std::size_t>(size - sizeof(NacpStruct));
                if (isValidEncodedImage(control->icon, iconSize)) {
                    const std::vector<std::uint8_t> curIcon = switchu::control_cache::readIcon(g.id);
                    if (curIcon.size() != iconSize ||
                        std::memcmp(curIcon.data(), control->icon, iconSize) != 0) {
                        if (switchu::control_cache::writeFromControlData(g.id, *control, size)) {
                            refreshed.push_back(g.id);
                        }
                    }
                }
            }
        }
#else
        (void)refreshFromNs;
#endif
    }

    return refreshed;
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

QLaunchModActivity::QLaunchModActivity(std::uint64_t suspendedId, bool appRunning,
                                       bool atBoot, bool fromApplet)
    : m_startSuspended(suspendedId),
      m_startRunning(appRunning),
      m_atBoot(atBoot),
      m_fromApplet(fromApplet) {}

bool QLaunchModActivity::onCreate() {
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
#endif

    // Bound dynamic GPU image cache for FW 23.x applet pool headroom
    u64 total = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) && total > 0) {
        nxui::GpuDevice::setImageBudget(std::clamp<u64>(total / 4, 48ull << 20, 96ull << 20));
    }

    const std::string fontMed  = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-500.ttf",
                                              "romfs:/fonts/DejaVuSans.ttf");
    const std::string fontSemi = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-600.ttf", fontMed.c_str());
    const std::string fontBold = pickFontPath("sdmc:/switch/SwitchU/cards/fonts/Inter-700.ttf", fontSemi.c_str());

    m_titleFont.load(app().gpu(), app().renderer(), fontSemi, 30);
    m_subFont.load(app().gpu(), app().renderer(), fontMed, 20);
    m_badgeFont.load(app().gpu(), app().renderer(), fontBold, 17);
    m_menuFont.load(app().gpu(), app().renderer(), fontSemi, 21);

    initDefaultUserFast();

#ifdef __SWITCH__
    m_nifmReady = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
#endif

    // Defer loading the 4 circular PNG action icons off the UI thread (vector
    // fallbacks render cleanly on frame 0 with zero synchronous SD PNG reads).
    const bool appSuspended = (!m_atBoot && (m_startRunning || m_startSuspended != 0));

    // Instant cached catalog for frame 0 (zero synchronous USB/SD directory walk while an app is suspended)
    m_xci.init();
    m_allCartridges = m_xci.loadQuickList(cards::XciFilter::All);
    rebuildOverlayCartridgeList(false);

    cards::XciStorageSummary cachedStorage{};
    bool cachedUsbValid = false;
    std::uint32_t cachedUsbGen = 0;
    std::uint64_t cachedSdFp = 0;
    const bool hasStorageCache = m_xci.loadQuickStorageCache(cachedStorage, cachedUsbValid, cachedUsbGen, &cachedSdFp);

    if (appSuspended && hasStorageCache) {
        m_storageSummary = cachedStorage;
        m_xci.seedQuickUsbState(cachedUsbValid, cachedUsbGen, cachedStorage, cachedSdFp);
        m_hasUsbBaseline = true;
        m_skipAutoXciScan = !m_allCartridges.empty();
    } else {
        bool curUsbValid = false;
        std::uint32_t curUsbGen = 0;
        cards::XciManager::peekUsbStateHeader(curUsbValid, curUsbGen);
        const std::uint64_t curSdFp = appSuspended ? cachedSdFp : cards::XciManager::computeSdGamesFingerprint();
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
            m_skipAutoXciScan = (!m_atBoot && !m_allCartridges.empty());
        } else {
            m_storageSummary = hasStorageCache ? cachedStorage : m_xci.summary();
            m_skipAutoXciScan = appSuspended && !m_allCartridges.empty();
        }
    }

    updateLocalClock(false);
    updateSystemStatus(false);
    if (!appSuspended) {
        startStorageRefresh();
    }

    std::vector<cards::Game> cachedGames, cachedHb;
    if (cards::loadLists(cachedGames, cachedHb)) {
        m_rawInstalledGames = std::move(cachedGames);
        m_lists[2] = xciflow::filterAppletNroApps(cachedHb);
        rebuildFilteredInstalled();
        if ((!m_atBoot && !m_fromApplet && !m_rawInstalledGames.empty()) ||
            (appSuspended && !m_rawInstalledGames.empty())) {
            m_skipAutoInstalledRefresh = true;
        }
    } else {
        rebuildHomeRowTiles();
    }

    loadViewState();
    loadNextendoDiskCache();
    m_wasWifiConnected = m_sysStatus.wifiConnected;

    // Start on the classic HOME Menu without opening the overlay automatically;
    // set overlay state BEFORE prefetchArt() so closed overlay cartridges are not
    // queued from SD until the user actually opens the overlay with Y.
    m_overlayOpenTarget = false;
    m_overlayAnim = 0.f;
    m_overlayAnimDur = 0.42f;
    m_pillCrossfade = 1.f;
    m_homeFocusZone = m_homeTiles.empty() ? HomeFocusZone::Actions : HomeFocusZone::Games;
    m_homeTileSel = 0;
    m_homeTileScroll = 0.f;
    if (runningTitleId() != 0 && !m_homeTiles.empty()) {
        for (std::size_t i = 0; i < m_homeTiles.size(); ++i) {
            if (m_homeTiles[i].isRunning) {
                m_homeTileSel = static_cast<int>(i);
                const float maxScroll = static_cast<float>(std::max(0, static_cast<int>(m_homeTiles.size()) - 4));
                m_homeTileScroll = std::clamp(static_cast<float>(m_homeTileSel) - 1.f, 0.f, maxScroll);
                break;
            }
        }
    }
    m_homeActionSel = 0;

    m_artCache.start(&m_xci, fontBold);
    prefetchArt();
    m_jingles.setEnabled(m_cartridgeSoundsEnabled, m_audio);
    if (!appSuspended) {
        ensureJinglesStarted();
    }

    m_usersJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        return cards::listUsers();
    });

    app().requestRedraw();

#ifdef SWITCHU_MENU
    const float ms = static_cast<float>(armTicksToNs(armGetSystemTick() - tStart)) / 1e6f;
    DebugLog::log("[qlaunchmod] onCreate ready in %.1f ms (atBoot=%d appSus=%d xci=%zu apps=%zu nro=%zu)",
                  ms, m_atBoot ? 1 : 0, appSuspended ? 1 : 0, m_lists[0].size(), m_lists[1].size(), m_lists[2].size());
#endif
    return true;
}

void QLaunchModActivity::onDestroy() {
    m_nextendoStop.store(true, std::memory_order_relaxed);
    saveViewState();
    if (bluetooth::IsDiscovering()) bluetooth::StopDiscovery();
    bluetooth::Finalize();
    m_artCache.stop();
    m_jingles.stop(m_audio);

    if (m_mountJob.valid()) m_mountJob.wait();
    if (m_ejectJob.valid()) m_ejectJob.wait();
    if (m_xciScanJob.valid()) m_xciScanJob.wait();
    if (m_listsJob.valid()) m_listsJob.wait();
    if (m_storageJob.valid()) m_storageJob.wait();
    if (m_backdropIconsJob.valid()) m_backdropIconsJob.wait();
    if (m_usersJob.valid()) m_usersJob.wait();
    if (m_usbPollJob.valid()) m_usbPollJob.wait();
    if (m_nextendoJob.valid()) m_nextendoJob.wait();

    if (m_netStarted) {
        cards::stopNetwork();
        m_netStarted = false;
    }

    m_users.clear();
    m_backdrop.clearResources();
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
        std::filesystem::remove(kQLaunchModStarting, ec);
    }
    switchu::menu::smi_cmd::menuClosing();
    pdmqryExit();
#endif
}

nxui::Widget* QLaunchModActivity::focusRoot() {
    return nullptr;
}

bool QLaunchModActivity::wantsFullRate() const {
    if (m_asleep) return false;
    if (m_qSettings.isActive() || m_powerMenu.isActive()) return true;
    if (m_userPickerOpen || m_closeDlgOpen || m_modalOpen || m_modalWarmupTimer > 0.f) return true;
    if (isBusy() || m_toastTimer > 0.f || m_insertedBubbleTimer > 0.f) return true;
    if (!m_usbEnterAnims.empty() || !m_usbExitingCarts.empty()) return true;

    const float targetAnim = m_overlayOpenTarget ? 1.f : 0.f;
    if (std::abs(m_overlayAnim - targetAnim) > 0.002f) return true;
    if (m_pillCrossfade < 0.995f) return true;

    if (m_overlayOpenTarget) {
        if (std::abs(activeScroll() - static_cast<float>(activeSel())) > 0.004f) return true;
        if (m_touchDragging) return true;
        // Gentle focus halo breathing while overlay is active
        return true;
    } else {
        if (std::abs(m_homeTileScroll - static_cast<float>(std::max(0, m_homeTileSel - 1))) > 0.01f) return true;
        return true; // Switch focus outline pulse
    }
}

const cards::Game* QLaunchModActivity::focusedOverlayItem() const {
    const auto& list = activeList();
    if (list.empty()) return nullptr;
    const int idx = std::clamp(activeSel(), 0, static_cast<int>(list.size()) - 1);
    return &list[static_cast<std::size_t>(idx)];
}

xciflow::ArtStyle QLaunchModActivity::activeArtStyle() const {
    return (m_category == OverlayCategory::Cartridges)
        ? xciflow::ArtStyle::Cartridge
        : xciflow::ArtStyle::SquareIcon;
}

void QLaunchModActivity::openArcOverlay(OverlayCategory cat, bool playSfx) {
    if (m_mountAnim.active()) return;
    m_insertedBubbleTimer = 0.f;
    if (m_category != cat) {
        m_category = cat;
        m_pillCrossfade = 0.25f;
    }
    rebuildOverlayCartridgeList(true);
    m_overlayOpenTarget = true;
    m_overlayAnimDur = 0.42f;
    clearTransientInputState();
    if (runningTitleId() == 0) {
        ensureJinglesStarted();
    }
    prefetchArt();
    if (playSfx) m_audio.play("overlay_open");
    app().requestRedraw();
}

void QLaunchModActivity::closeArcOverlay(bool playSfx) {
    if (m_mountAnim.active() || !m_overlayOpenTarget) return;
    m_overlayOpenTarget = false;
    m_overlayAnimDur = 0.34f;
    clearTransientInputState();
    m_jingles.stopPlayback(m_audio);
    if (playSfx) m_audio.play("overlay_close");
    app().requestRedraw();
}

void QLaunchModActivity::switchCategory(int delta) {
    if (delta == 0) return;
    const int next = (static_cast<int>(m_category) + delta + kCatCount) % kCatCount;
    setCategory(static_cast<OverlayCategory>(next), true);
}

void QLaunchModActivity::setCategory(OverlayCategory cat, bool playSfx) {
    if (m_category == cat) return;
    m_category = cat;
    m_pillCrossfade = 0.f;
    m_jingles.stopPlayback(m_audio);
    if (playSfx) m_audio.play("tab");
    prefetchArt();
    saveViewState();
    app().requestRedraw();
}

void QLaunchModActivity::selectOverlayIndex(int idx, bool playSfx, bool allowLimitSfx) {
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());
    if (n <= 0) return;
    const int clamped = std::clamp(idx, 0, n - 1);
    if (clamped == activeSel()) {
        if (allowLimitSfx) m_audio.play("limit");
        return;
    }
    activeSel() = clamped;
    m_pillCrossfade = 0.35f;
    if (m_category == OverlayCategory::Cartridges && m_cartridgeSoundsEnabled) {
        m_jingles.onNavigateToCartridge(
            xciflow::JingleManager::resolveBaseTitleId(list[static_cast<std::size_t>(clamped)]),
            m_audio);
    } else {
        m_jingles.stopPlayback(m_audio);
    }
    if (playSfx) m_audio.play("arc_move");
    prefetchArt();
    app().requestRedraw();
}

void QLaunchModActivity::setCartridgeSoundsEnabled(bool enabled) {
    m_cartridgeSoundsEnabled = enabled;
    m_jingles.setEnabled(enabled, m_audio);
    if (enabled && m_initialScansStarted && m_sysStatus.wifiConnected && !m_allCartridges.empty() && !isBusy()) {
        m_jingles.syncForCartridges(m_allCartridges, true, false);
    }
    saveViewState();
    app().requestRedraw();
}

void QLaunchModActivity::toggleDarkMode() {
    m_darkMode = !m_darkMode;
    m_audio.play(m_darkMode ? "toggle_on" : "toggle_off");
    saveViewState();
    showToast(m_darkMode ? "Fondo HOME: Oscuro" : "Fondo HOME: Claro", false, 1.8f);
    app().requestRedraw();
}

void QLaunchModActivity::activateFocusedOverlayItem(bool titleOverride) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    const cards::Game* g = focusedOverlayItem();
    if (!g) return;
    const cards::Game copy = *g;
    if (m_category == OverlayCategory::Cartridges) {
        if (m_xci.isMounted(copy)) {
            launchMountedCartridge(copy);
        } else {
            // If a different mounted cartridge is currently running, confirm closing it first
            // before launching the uninterrupted mount & insertion choreography.
            if (hasMountedCartridge()) {
                const std::uint64_t running = runningTitleId();
                const std::uint64_t mountedTid = m_xci.mountedTitleId();
                if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
                    openConfirmClose(running, "cambiar de cartucho", [this, copy]() { beginMount(copy); });
                    return;
                }
            }
            beginMount(copy);
        }
    } else if (m_category == OverlayCategory::InstalledApps) {
        launchInstalledApp(copy, titleOverride);
    } else {
        launchAppletNro(copy);
    }
}

void QLaunchModActivity::activateHomeTile(int idx, bool titleOverride) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (idx < 0 || idx >= static_cast<int>(m_homeTiles.size())) return;
    const HomeTileEntry entry = m_homeTiles[static_cast<std::size_t>(idx)];
    if (entry.isMounted) {
        launchMountedCartridge(entry.game);
    } else if (entry.isXciShortcut) {
        // Focus that cartridge in the arched overlay and open smoothly
        for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
            if (strcasecmp(m_lists[0][i].xciPath.c_str(), entry.game.xciPath.c_str()) == 0) {
                m_sel[0] = static_cast<int>(i);
                m_scroll[0] = static_cast<float>(i);
                break;
            }
        }
        openArcOverlay(OverlayCategory::Cartridges, true);
    } else if (!entry.game.path.empty()) {
        launchAppletNro(entry.game);
    } else {
        launchInstalledApp(entry.game, titleOverride);
    }
}

void QLaunchModActivity::activateHomeAction(int idx) {
    switch (idx) {
        case 0: // Mis Cartuchos (XCI)
            openArcOverlay(OverlayCategory::Cartridges, true);
            break;
        case 1: // Album
            m_audio.play("album_open");
            saveViewState();
            cards::flushWrites();
            m_launcher.launchAlbum();
            break;
        case 2: // Controles
            m_audio.play("controller_open");
            launchControllerSync();
            break;
        case 3: // Configuracion
            openConsoleSettings();
            break;
        case 4: // Modo de espera / Energia
            openPowerMenu();
            break;
        default:
            break;
    }
}

void QLaunchModActivity::ensureJinglesStarted() {
    if (m_jinglesStarted) return;
    m_jinglesStarted = true;
    m_jingles.setEnabled(m_cartridgeSoundsEnabled, m_audio);
    m_jingles.start([this]() { return ensureNextendoNetworkReady(); });
}

void QLaunchModActivity::startInitialScans() {
    if (runningTitleId() != 0) {
        m_deferredResumeScans = true;
        return;
    }
    if (!m_skipAutoXciScan) {
        startXciScan(false);
    }
    if (!m_skipAutoInstalledRefresh) {
        startInstalledRefresh(/*syncForwarderIcons=*/m_atBoot, /*refreshFromNs=*/m_atBoot);
    }
}

void QLaunchModActivity::startXciScan(bool forceRefresh) {
    if (m_xciScanJob.valid()) return;
    m_xciScanWasForced = forceRefresh;
    m_xciScanJob = std::async(std::launch::async, [this, forceRefresh]() {
        pinWorkerCore();
        m_xci.rescan(forceRefresh);
    });
}

void QLaunchModActivity::startInstalledRefresh(bool syncForwarderIcons, bool refreshFromNs) {
    if (m_listsJob.valid()) return;
    m_listsJob = std::async(std::launch::async, [syncForwarderIcons, refreshFromNs]() {
        pinWorkerCore();
        LoadedLists out;
        out.rawGames = cards::listGames();
        out.nroApps = xciflow::filterAppletNroApps(cards::listHomebrew());
        cards::saveLists(out.rawGames, out.nroApps);
        if (syncForwarderIcons) {
            out.refreshedIconIds = syncHomebrewForwarderIcons(out.rawGames, out.nroApps, refreshFromNs);
        }
        enrichInstalledAndNroMetadata(out.rawGames, out.nroApps);
        return out;
    });
}

void QLaunchModActivity::startStorageRefresh() {
    if (m_storageJob.valid() || m_xciScanJob.valid()) return;
    const cards::XciStorageSummary base = m_storageSummary;
    m_storageJob = std::async(std::launch::async, [base]() {
        pinWorkerCore();
        cards::XciStorageSummary next = base;
        cards::XciManager::refreshSdStorageOnly(next);
        return next;
    });
}

void QLaunchModActivity::rebuildOverlayCartridgeList(bool preserveFocus) {
    std::string prevPath;
    if (preserveFocus && !m_lists[0].empty()) {
        const int idx = std::clamp(m_sel[0], 0, static_cast<int>(m_lists[0].size()) - 1);
        prevPath = m_lists[0][static_cast<std::size_t>(idx)].xciPath;
    }

    // Exclude the currently mounted/inserted cartridge from the overlay carousel
    // so the user cannot pick the already-inserted cartridge again.
    std::vector<cards::Game> filtered;
    filtered.reserve(m_allCartridges.size());
    for (const auto& g : m_allCartridges) {
        if (m_xci.isMounted(g)) continue;
        filtered.push_back(g);
    }

    const int oldSel = m_sel[0];
    m_lists[0] = std::move(filtered);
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
        if (std::abs(m_scroll[0] - static_cast<float>(newSel)) > 2.f) {
            m_scroll[0] = static_cast<float>(newSel);
        }
    } else {
        m_sel[0] = 0;
        m_scroll[0] = 0.f;
    }
}

void QLaunchModActivity::applyCartridgeListUpdate(std::vector<cards::Game> newList,
                                                  bool animateUsbDelta,
                                                  bool preserveFocus) {
    const std::vector<cards::Game> oldFull = m_allCartridges;
    const std::vector<cards::Game> oldOverlay = m_lists[0];
    const int oldSel = m_sel[0];
    const float oldScroll = m_scroll[0];

    std::unordered_set<std::string> oldUsbPaths;
    std::unordered_set<std::string> newUsbPaths;
    if (animateUsbDelta) {
        for (const auto& g : oldFull) {
            if (g.xciIsUsb && !g.xciPath.empty()) oldUsbPaths.insert(toLowerAscii(g.xciPath));
        }
        for (const auto& g : newList) {
            if (g.xciIsUsb && !g.xciPath.empty()) newUsbPaths.insert(toLowerAscii(g.xciPath));
        }
    }

    int removedUsb = 0;
    if (animateUsbDelta && m_overlayOpenTarget && m_category == OverlayCategory::Cartridges) {
        for (int i = 0; i < static_cast<int>(oldOverlay.size()); ++i) {
            const auto& g = oldOverlay[static_cast<std::size_t>(i)];
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            if (newUsbPaths.find(key) == newUsbPaths.end()) {
                ++removedUsb;
                m_usbEnterAnims.erase(key);
                const float relD = static_cast<float>(i) - oldScroll;
                if (std::abs(relD) <= 4.2f && m_usbExitingCarts.size() < 8) {
                    m_usbExitingCarts.push_back(UsbExitAnim{
                        g.id, relD, std::min(std::abs(i - oldSel), 3) * 0.045f, 0.f, 0.32f
                    });
                }
            }
        }
    }

    m_allCartridges = std::move(newList);
    rebuildOverlayCartridgeList(preserveFocus);

    int addedUsb = 0;
    if (animateUsbDelta && m_overlayOpenTarget && m_category == OverlayCategory::Cartridges) {
        for (int i = 0; i < static_cast<int>(m_lists[0].size()); ++i) {
            const auto& g = m_lists[0][static_cast<std::size_t>(i)];
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            if (oldUsbPaths.find(key) == oldUsbPaths.end()) {
                ++addedUsb;
                m_usbEnterAnims[key] = UsbEnterAnim{
                    std::min(std::abs(i - m_sel[0]), 3) * 0.05f, 0.f, 0.36f
                };
            }
        }
    }

    if (addedUsb > 0) {
        showToast("USB conectado (" + std::to_string(addedUsb) + " cartuchos)", false, 2.4f);
    } else if (removedUsb > 0) {
        showToast("USB desconectado", false, 2.2f);
    }

    rebuildHomeRowTiles();
}

void QLaunchModActivity::rebuildFilteredInstalled() {
    m_lists[1] = xciflow::filterInstalledApps(m_rawInstalledGames, m_xci.mountedTitleId(), m_allCartridges);
    if (!m_lists[1].empty()) {
        m_sel[1] = std::clamp(m_sel[1], 0, static_cast<int>(m_lists[1].size()) - 1);
    } else {
        m_sel[1] = 0;
        m_scroll[1] = 0.f;
    }
    rebuildHomeRowTiles();
}

void QLaunchModActivity::rebuildHomeRowTiles() {
    m_homeTiles.clear();
    const std::uint64_t runTid = runningTitleId();
    const cards::Game* mountedCart = findMountedCartridge();

    std::unordered_set<std::uint64_t> seenIds;
    if (mountedCart) {
        HomeTileEntry e;
        e.game = *mountedCart;
        e.isXciShortcut = true;
        e.isMounted = true;
        e.isRunning = isTitleRunning(mountedCart->xciTitleId ? mountedCart->xciTitleId : m_xci.mountedTitleId());
        m_homeTiles.push_back(std::move(e));
        seenIds.insert(mountedCart->id);
    }

    for (const auto& app : m_lists[1]) {
        if (seenIds.count(app.id)) continue;
        HomeTileEntry e;
        e.game = app;
        e.isRunning = (runTid != 0 && app.id != 0 && (runTid & ~0xFFFULL) == (app.id & ~0xFFFULL));
        m_homeTiles.push_back(std::move(e));
        seenIds.insert(app.id);
    }

    // Ensure classic Switch HOME row behind the overlay always has rich artwork tiles even on minimal installs
    if (m_homeTiles.size() < 4 && !m_lists[0].empty()) {
        for (const auto& xc : m_lists[0]) {
            if (seenIds.count(xc.id)) continue;
            HomeTileEntry e;
            e.game = xc;
            e.isXciShortcut = true;
            e.isMounted = false;
            m_homeTiles.push_back(std::move(e));
            seenIds.insert(xc.id);
            if (m_homeTiles.size() >= 4) break;
        }
    }

    if (!m_homeTiles.empty()) {
        m_homeTileSel = std::clamp(m_homeTileSel, 0, static_cast<int>(m_homeTiles.size()) - 1);
    } else {
        m_homeTileSel = 0;
        m_homeTileScroll = 0.f;
    }
}

void QLaunchModActivity::prefetchArt() {
    // 1. Prefetch active overlay items ONLY when the overlay is open or animating open
    // (avoids queueing SD vgc_cache/covers reads while on the base HOME row).
    if (m_overlayOpenTarget || m_overlayAnim > 0.05f) {
        const auto& list = activeList();
        if (!list.empty()) {
            m_artCache.prefetch(list, activeSel(), activeArtStyle());
        }
    }
    // 1b. Always keep the single currently mounted cartridge's Cartridge art loaded so the
    // persistent top-right virtual slot displays its cover immediately on HOME (even before
    // pressing Y to open the full overlay) without preloading the rest of the catalog.
    if (const cards::Game* mc = findMountedCartridge()) {
        m_artCache.prefetchRange({*mc}, 0, 1, 0, xciflow::ArtStyle::Cartridge);
    }
    // 2. Prefetch square icons for visible tiles on the classic Switch HOME row
    if (!m_homeTiles.empty()) {
        std::vector<cards::Game> rowGames;
        rowGames.reserve(m_homeTiles.size());
        for (const auto& t : m_homeTiles) rowGames.push_back(t.game);
        const int focusRow = std::clamp(m_homeTileSel, 0, static_cast<int>(rowGames.size()) - 1);
        m_artCache.prefetchRange(rowGames, std::max(0, focusRow - 2), 7, focusRow, xciflow::ArtStyle::SquareIcon);
    }
}

void QLaunchModActivity::maintainFontCaches(bool force) {
#ifdef __SWITCH__
    const std::uint64_t now = armGetSystemTick();
    const bool cooling = !force && m_lastFontTrimTick != 0 &&
        armTicksToNs(now - m_lastFontTrimTick) < 1'500'000'000ULL;
#else
    const std::uint64_t now = 1;
    const bool cooling = false;
#endif
    bool trimmed = false;
    auto check = [&](nxui::Font& f) {
        const float s2 = f.pixelScale() * f.pixelScale();
        const std::size_t trigger = static_cast<std::size_t>(
            static_cast<float>((2u << 20) + (512u << 10)) * s2);
        const bool need = force
            ? (f.maintenanceRequested() || f.cacheEntryCount() > 90 || f.cacheBytes() > trigger)
            : (f.maintenanceRequested() || (!cooling && (f.cacheEntryCount() > 116 || f.cacheBytes() > trigger)));
        if (!need) return;
        f.trimCache(80, 2u << 20);
        trimmed = true;
    };
    check(m_titleFont);
    check(m_subFont);
    check(m_badgeFont);
    check(m_menuFont);
    if (trimmed) {
        m_lastFontTrimTick = now;
        app().requestRedraw();
    }
}

void QLaunchModActivity::loadNextendoDiskCache() {
    std::map<std::uint64_t, int> cached;
    std::uint64_t savedEpoch = 0;
    if (!cards::loadNextendoCache(cached, savedEpoch)) return;
    std::uint64_t nowEpoch = 0;
#ifdef __SWITCH__
    u64 ts = 0;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &ts)) ||
        R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &ts))) {
        nowEpoch = ts;
    }
#else
    nowEpoch = static_cast<std::uint64_t>(std::time(nullptr));
#endif
    const std::uint64_t age = (nowEpoch > 0 && savedEpoch > 0 && nowEpoch >= savedEpoch)
        ? (nowEpoch - savedEpoch) : 0ULL;
    if (age <= 900ULL) {
        m_nextendoPlayers = std::move(cached);
        m_nextendoHasData = true;
        m_nextendoNextPollAt = (age < 120ULL)
            ? std::max(8.f, 150.f - static_cast<float>(age))
            : (m_atBoot ? 6.f : 3.5f);
    }
}

bool QLaunchModActivity::ensureNextendoNetworkReady() {
    std::lock_guard<std::mutex> lk(m_netMu);
    if (m_netStarted) return true;
    m_netStarted = cards::startNetwork();
    return m_netStarted;
}

void QLaunchModActivity::startNextendoPoll() {
    if (m_nextendoJob.valid() || m_nextendoStop.load(std::memory_order_relaxed)) return;
    m_nextendoJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        NextendoBatchResult res;
        if (!m_nextendoStop.load(std::memory_order_relaxed) && ensureNextendoNetworkReady()) {
            res.ok = cards::nextendoOnline(res.counts, &m_nextendoStop);
        }
        cards::threadDone();
        return res;
    });
}

void QLaunchModActivity::updateNextendoPolling() {
    if (m_nextendoJob.valid() &&
        m_nextendoJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        NextendoBatchResult res = m_nextendoJob.get();
        if (res.ok) {
            m_nextendoPlayers = std::move(res.counts);
            m_nextendoHasData = true;
            cards::saveNextendoCache(m_nextendoPlayers);
            m_nextendoNextPollAt = m_time + 150.f;
            app().requestRedraw();
        } else {
            m_nextendoNextPollAt = m_time + 45.f;
        }
    }
    if (m_sysStatus.wifiConnected && !m_wasWifiConnected && !m_nextendoHasData) {
        m_nextendoNextPollAt = std::min(m_nextendoNextPollAt, m_time + 2.5f);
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

void QLaunchModActivity::updateLocalClock(bool requestRedrawOnChange) {
    int h24 = m_hour24, mn = m_minute;
    bool ok = false;
#ifdef __SWITCH__
    u64 posixTs = 0;
    TimeCalendarTime cal{};
    if ((R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posixTs)) ||
         R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &posixTs))) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(posixTs, &cal, nullptr))) {
        h24 = static_cast<int>(cal.hour);
        mn  = static_cast<int>(cal.minute);
        ok = true;
    }
#endif
    if (!ok) {
        const std::time_t now = std::time(nullptr);
        std::tm lt{};
        if (localtime_r(&now, &lt)) {
            h24 = lt.tm_hour;
            mn  = lt.tm_min;
            ok = true;
        }
    }
    if (!ok) return;
    const bool changed = (h24 != m_hour24 || mn != m_minute);
    m_hour24 = h24;
    m_minute = mn;
    if (changed && requestRedrawOnChange) app().requestRedraw();
}

void QLaunchModActivity::updateSystemStatus(bool requestRedrawOnChange) {
    xciflow::TopCategoryBar::SystemStatus next{};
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
                          next.wifiStrength != m_sysStatus.wifiStrength ||
                          next.airplaneMode != m_sysStatus.airplaneMode);
    m_sysStatus = next;
    if (changed && requestRedrawOnChange) app().requestRedraw();
}

const cards::Game* QLaunchModActivity::findMountedCartridge() const {
    for (const auto& g : m_allCartridges) {
        if (m_xci.isMounted(g)) return &g;
    }
    return nullptr;
}

int QLaunchModActivity::findMountedCartridgeIndex() const {
    for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
        if (m_xci.isMounted(m_lists[0][i])) return static_cast<int>(i);
    }
    return -1;
}

int QLaunchModActivity::findRunningIndexIn(const std::vector<cards::Game>& list) const {
    const std::uint64_t open = runningTitleId();
    if (open == 0) return -1;
    const std::uint64_t openBase = open & ~0xFFFULL;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const std::uint64_t tid = list[i].isXci() ? list[i].xciTitleId : list[i].id;
        if (tid != 0 && (tid & ~0xFFFULL) == openBase) return static_cast<int>(i);
    }
    return -1;
}

bool QLaunchModActivity::hasMountedCartridge() const {
    return !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0;
}

void QLaunchModActivity::computeEjectCarouselLanding(const cards::Game& mountedCart,
                                                     int& outInsertIdx,
                                                     float& outReturnD,
                                                     bool& outShiftLeft) const {
    // Count how many cartridges precede mountedCart in m_allCartridges to obtain its
    // exact re-insertion index in m_lists[0] once it is no longer excluded.
    int insertIdx = 0;
    bool found = false;
    for (const auto& item : m_allCartridges) {
        if ((!mountedCart.xciPath.empty() &&
             strcasecmp(item.xciPath.c_str(), mountedCart.xciPath.c_str()) == 0) ||
            (mountedCart.id != 0 && item.id == mountedCart.id)) {
            found = true;
            break;
        }
        ++insertIdx;
    }

    const int curCount = static_cast<int>(m_lists[0].size());
    if (!found) insertIdx = curCount;
    insertIdx = std::clamp(insertIdx, 0, curCount);

    if (curCount <= 0) {
        outInsertIdx = 0;
        outReturnD = 0.f;
        outShiftLeft = false;
        return;
    }

    const int curSel = std::clamp(m_sel[0], 0, curCount - 1);
    outInsertIdx = insertIdx;
    if (insertIdx <= curSel) {
        // Items < insertIdx shift left (-1); focused item curSel stays anchored at d = 0
        // and becomes index (curSel + 1) after rebuildOverlayCartridgeList(true).
        outShiftLeft = true;
        outReturnD = static_cast<float>(insertIdx - (curSel + 1));
    } else {
        // Items >= insertIdx shift right (+1); focused item curSel stays anchored at d = 0.
        outShiftLeft = false;
        outReturnD = static_cast<float>(insertIdx - curSel);
    }
}

float QLaunchModActivity::insertedBubbleAlpha() const {
    if (m_insertedBubbleTimer <= 0.f) return 0.f;
    const float elapsed = kInsertedBubbleDur - m_insertedBubbleTimer;
    if (elapsed < 0.24f) {
        return arc::easeOutCubic(arc::clamp01(elapsed / 0.24f));
    }
    if (m_insertedBubbleTimer < 0.60f) {
        return 1.f - arc::easeInCubic(arc::clamp01(1.f - m_insertedBubbleTimer / 0.60f));
    }
    return 1.f;
}

void QLaunchModActivity::clearTransientInputState() {
    m_repeatDir = 0;
    m_repeatTimer = 0.f;
    m_rDown = false;
    m_rConsumed = false;
    m_touchOnArc = false;
    m_touchDragging = false;
}

void QLaunchModActivity::beginMount(const cards::Game& g) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (!g.xciValid) {
        m_audio.play("error");
        showToast("Archivo XCI invalido o danado", true);
        return;
    }

    // Locate the exact cartridge index in the filtered overlay carousel m_lists[0]
    int targetIdx = activeSel();
    for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
        if (strcasecmp(m_lists[0][i].xciPath.c_str(), g.xciPath.c_str()) == 0) {
            targetIdx = static_cast<int>(i);
            break;
        }
    }
    if (targetIdx < 0 || targetIdx >= static_cast<int>(m_lists[0].size())) return;

    clearTransientInputState();
    m_insertedBubbleTimer = 0.f;
    m_category = OverlayCategory::Cartridges;
    m_sel[0] = targetIdx;
    m_scroll[0] = static_cast<float>(targetIdx);

    const bool needUnmountFirst = hasMountedCartridge();
    const cards::Game* prevMounted = findMountedCartridge();
    const std::uint64_t prevId = prevMounted ? prevMounted->id : 0;
    int ejectInsertIdx = 0;
    float ejectReturnD = 1.f;
    bool ejectShiftLeft = false;
    if (needUnmountFirst && prevMounted) {
        m_artCache.prefetchRange({*prevMounted}, 0, 1, 0, xciflow::ArtStyle::Cartridge);
        computeEjectCarouselLanding(*prevMounted, ejectInsertIdx, ejectReturnD, ejectShiftLeft);
    }

    m_opState = OpState::Mounting;
    m_mountTargetName = g.name;
    m_mountResult = {};
    mount_anim::startMount(m_mountAnim, targetIdx, g.id, needUnmountFirst, prevId,
                           ejectInsertIdx, ejectReturnD, ejectShiftLeft);
    // Pre-decode the SquareIcon cover on core 1 during the choreography so
    // Tile 0 reveals the crisp official artwork immediately upon lock-in.
    m_artCache.requeueItem(g, xciflow::ArtStyle::SquareIcon);

    m_jingles.stopPlayback(m_audio);
    m_audio.play("select");

    // Run optional unmount of previous non-running cartridge + mount of new XCI asynchronously
    // on core 1 so the top-right eject -> insert choreography runs smoothly at 60 FPS.
    const std::string path = g.xciPath;
    const std::uint64_t tid = g.xciTitleId;
    const std::uint64_t pid = g.xciPackageId;
    m_mountJob = std::async(std::launch::async, [this, needUnmountFirst, path, tid, pid]() {
        pinWorkerCore();
        if (needUnmountFirst) {
            m_xci.unmount();
        }
        return m_xci.mount(path, {}, tid, pid);
    });
    app().requestRedraw();
}

void QLaunchModActivity::beginEject(const std::string& thenMountPath) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (!hasMountedCartridge()) return;

    const std::uint64_t running = runningTitleId();
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
        openConfirmClose(running, thenMountPath.empty() ? "desmontar el cartucho" : "cambiar de cartucho",
                         [this, thenMountPath]() { beginEject(thenMountPath); });
        return;
    }

    clearTransientInputState();
    m_insertedBubbleTimer = 0.f;
    const cards::Game* prevMounted = findMountedCartridge();
    const std::uint64_t prevId = prevMounted ? prevMounted->id : 0;
    if (prevMounted) {
        m_artCache.prefetchRange({*prevMounted}, 0, 1, 0, xciflow::ArtStyle::Cartridge);
    }

    const bool wasOverlayOpen = m_overlayOpenTarget;
    m_opState = OpState::Ejecting;
    m_ejectResultStatus.clear();
    m_pendingMountPath = thenMountPath;
    m_jingles.stopPlayback(m_audio);

    if (wasOverlayOpen) {
        // Unified Case C: keep overlay open on Cartridges, slide cart out of top-right slot,
        // fade the now-empty slot out, and return the cartridge smoothly into the carousel.
        m_category = OverlayCategory::Cartridges;
        m_overlayAnim = 1.f;
        if (!m_lists[0].empty()) {
            m_sel[0] = std::clamp(m_sel[0], 0, static_cast<int>(m_lists[0].size()) - 1);
            m_scroll[0] = static_cast<float>(m_sel[0]);
        } else {
            m_sel[0] = 0;
            m_scroll[0] = 0.f;
        }
        int ejectInsertIdx = 0;
        float ejectReturnD = 0.f;
        bool ejectShiftLeft = false;
        if (prevMounted) {
            computeEjectCarouselLanding(*prevMounted, ejectInsertIdx, ejectReturnD, ejectShiftLeft);
        }
        mount_anim::startEjectToOverlay(m_mountAnim, prevId, ejectInsertIdx, ejectReturnD, ejectShiftLeft);
    } else {
        // Case D: eject directly from base HOME (+ menu / Settings)
        mount_anim::startEjectFromHome(m_mountAnim, prevId);
    }
    m_audio.play("cart_eject");

    m_ejectJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        std::string st = m_xci.unmount();
        m_xci.refreshMountedState();
        return st;
    });
    app().requestRedraw();
}

QLaunchModActivity::TitleUserPolicy QLaunchModActivity::queryTitleUserPolicy(std::uint64_t titleId) const {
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
    policy.account = ((titleId >> 56) == 0x01) ? 1 : 0;
    policy.option = 0;
    policy.known = false;
    return policy;
}

void QLaunchModActivity::resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
                                              std::function<void(AccountUid)> launchWithUid) {
    const TitleUserPolicy policy = queryTitleUserPolicy(titleId);
    const bool needsInteractive = nacpRequiresInteractiveUser(policy.account, policy.option);

    if (policy.account == 0) {
        AccountUid emptyUid{};
        launchWithUid(emptyUid);
        return;
    }

#ifdef __SWITCH__
    AccountUid silentUid{};
    const bool networkRequired = (policy.account == 2);
    if (R_SUCCEEDED(accountTrySelectUserWithoutInteraction(&silentUid, networkRequired)) &&
        accountUidIsValid(&silentUid)) {
        m_selectedUid = silentUid;
        launchWithUid(silentUid);
        return;
    }
#endif

    if (!needsInteractive) {
        AccountUid emptyUid{};
        launchWithUid(emptyUid);
        return;
    }

    ensureUsersLoaded();
    if (!m_users.empty()) {
        openUserPicker(displayName, std::move(launchWithUid));
        return;
    }
    launchWithUid(defaultUserUid());
}

void QLaunchModActivity::initDefaultUserFast() {
    m_selectedUid = {};
    m_selectedUserName.clear();
#ifdef __SWITCH__
    AccountUid uids[8]{};
    s32 count = 0;
    const bool listed = R_SUCCEEDED(accountListAllUsers(uids, 8, &count)) && count > 0;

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
                            if (sameUid(uids[i], parsed)) { m_selectedUid = parsed; break; }
                        }
                    } else if (accountUidIsValid(&parsed)) {
                        m_selectedUid = parsed;
                    }
                }
            }
        }
    } catch (...) {}

    if (!accountUidIsValid(&m_selectedUid)) {
        AccountUid last{};
        if (R_SUCCEEDED(accountGetLastOpenedUser(&last)) && accountUidIsValid(&last)) {
            m_selectedUid = last;
        }
    }
    if (!accountUidIsValid(&m_selectedUid) && listed) {
        for (s32 i = 0; i < count; ++i) {
            if (accountUidIsValid(&uids[i])) { m_selectedUid = uids[i]; break; }
        }
    }
#endif
}

void QLaunchModActivity::ensureUsersLoaded() {
    if (m_usersLoaded) return;
    std::vector<cards::User> loaded = m_usersJob.valid() ? m_usersJob.get() : cards::listUsers();
    m_users.clear();
    m_users.reserve(loaded.size());
    for (auto& u : loaded) {
        UserProfile p;
        p.uid.uid[0] = u.uid.uid[0];
        p.uid.uid[1] = u.uid.uid[1];
        p.name = std::move(u.name);
        p.jpeg = std::move(u.picture);
        if (sameUid(p.uid, m_selectedUid)) m_selectedUserName = p.name;
        m_users.push_back(std::move(p));
    }
    if (m_selectedUserName.empty() && !m_users.empty()) {
        if (!accountUidIsValid(&m_selectedUid)) m_selectedUid = m_users.front().uid;
        for (const auto& u : m_users) {
            if (sameUid(u.uid, m_selectedUid)) { m_selectedUserName = u.name; break; }
        }
    }
    m_usersLoaded = true;
    ensureUserAvatarTextures();
}

void QLaunchModActivity::ensureUserAvatarTextures() {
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

const nxui::Texture* QLaunchModActivity::activeUserAvatarTex() const {
    for (const auto& u : m_users) {
        if (sameUid(u.uid, m_selectedUid) && u.avatarTex && u.avatarTex->valid()) {
            return u.avatarTex.get();
        }
    }
    if (!m_users.empty() && m_users.front().avatarTex && m_users.front().avatarTex->valid()) {
        return m_users.front().avatarTex.get();
    }
    return nullptr;
}

AccountUid QLaunchModActivity::defaultUserUid() const {
    if (accountUidIsValid(&m_selectedUid)) return m_selectedUid;
    if (!m_users.empty() && accountUidIsValid(&m_users.front().uid)) return m_users.front().uid;
    AccountUid fallback{};
#ifdef __SWITCH__
    AccountUid uids[8]{};
    s32 count = 0;
    if (R_SUCCEEDED(accountListAllUsers(uids, 8, &count)) && count > 0 && accountUidIsValid(&uids[0])) {
        fallback = uids[0];
    }
#endif
    return fallback;
}

void QLaunchModActivity::saveSelectedUserPreference(AccountUid uid) const {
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

void QLaunchModActivity::beginLaunchTransition(const cards::Game& g,
                                               std::uint64_t launchTid,
                                               AccountUid uid,
                                               bool isResume,
                                               bool isCartridge) {
    if (m_launchAnim.active()) return;

    // Locate the exact live screen rectangle of the launched tile so the bounce &
    // container expansion animate cleanly from its on-screen origin.
    int tileIdx = -1;
    const std::uint64_t targetBase = launchTid & ~0xFFFULL;
    for (int i = 0; i < static_cast<int>(m_homeTiles.size()); ++i) {
        const auto& t = m_homeTiles[static_cast<std::size_t>(i)];
        if (isCartridge && t.isMounted) {
            tileIdx = i;
            break;
        }
        const std::uint64_t tTid = t.game.isXci() ? t.game.xciTitleId : t.game.id;
        if ((g.id != 0 && t.game.id == g.id) ||
            (targetBase != 0 && tTid != 0 && (tTid & ~0xFFFULL) == targetBase)) {
            tileIdx = i;
            break;
        }
    }

    nxui::Rect src = QLaunchHomeBackdrop::gameTileRect(0, 0.f);
    int hiddenIdx = -1;
    if (!m_overlayOpenTarget && tileIdx >= 0) {
        src = QLaunchHomeBackdrop::gameTileRect(tileIdx, m_homeTileScroll);
        hiddenIdx = tileIdx;
    } else if (m_overlayOpenTarget) {
        src = {640.f - arc::kBaseIconSize * 0.5f,
               arc::kCenterY - arc::kBaseIconSize * 0.5f,
               arc::kBaseIconSize, arc::kBaseIconSize};
    }

    clearTransientInputState();
    m_insertedBubbleTimer = 0.f;
    m_opState = OpState::Launching;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_jingles.stopPlayback(m_audio);
    m_launchUid = uid;
    m_launchTitleName = g.name;
    m_artCache.prefetchRange({g}, 0, 1, 0, xciflow::ArtStyle::SquareIcon);

    launch_anim::start(m_launchAnim, src.x, src.y, src.width, src.height,
                       hiddenIdx, g.id, launchTid, isResume, isCartridge);
    m_audio.play(isResume ? "resume_game" : "launch_game");
    app().requestRedraw();
}

void QLaunchModActivity::executeLaunchHandoff() {
    const std::uint64_t tid = m_launchAnim.launchTitleId;
    const bool isResume = m_launchAnim.isResume;
    const bool isCart = m_launchAnim.isCartridge;
    const AccountUid uid = m_launchUid;

#ifdef SWITCHU_MENU
    saveViewState();
    cards::flushWrites();
    if (isResume) {
        m_launcher.resumeApplication();
        return;
    }
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(tid, uid)) {
        launch_anim::reset(m_launchAnim);
        m_opState = OpState::Idle;
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast(isCart ? "No se pudo iniciar el cartucho montado"
                         : "No se pudo abrir la aplicacion", true);
        app().requestRedraw();
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)uid;
    if (!isResume && tid != 0) {
        Result rc = appletRequestLaunchApplication(tid, nullptr);
        if (R_SUCCEEDED(rc)) {
            app().requestExit();
            return;
        }
    }
    launch_anim::reset(m_launchAnim);
    m_opState = OpState::Idle;
    m_nextendoStop.store(false, std::memory_order_relaxed);
    showToast(isCart ? "Cartucho montado! Pulsa HOME para iniciarlo"
                     : "No se pudo abrir la aplicacion", !isCart);
    app().requestRedraw();
#endif
}

void QLaunchModActivity::drawLaunchTransition(nxui::Renderer& r) {
    if (!m_launchAnim.active()) return;
    const LaunchAnimFrame lf = launch_anim::evaluate(m_launchAnim);
    if (!lf.active) return;

    if (lf.fullyBlack) {
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 1.f));
        return;
    }

    // 1. Fade the rest of the HOME menu smoothly to black with a subtle directional sweep veil
    if (lf.menuFadeAlpha > 0.004f) {
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, lf.menuFadeAlpha));
    }

    if (lf.sweepAlpha > 0.005f) {
        const float swA = 0.44f * lf.sweepAlpha * (1.f - lf.menuFadeAlpha * 0.5f);
        if (swA > 0.004f) {
            const float bandHalf = lf.sweepWidth * 0.5f;
            const float bandCx = lf.sweepFrontX - lf.sweepDir * bandHalf;
            const auto swMvp = slot_render::buildQuadMvp(bandCx, 360.f, 0.f, 1.f);
            if (lf.sweepDir > 0.f) {
                const float solidW = std::clamp(lf.sweepFrontX - lf.sweepWidth, 0.f, 1280.f);
                if (solidW > 1.f) {
                    r.drawRect({0.f, 0.f, solidW, 720.f}, nxui::Color(0.f, 0.f, 0.f, swA));
                }
                r.drawQuad3D(nullptr, swMvp.m, bandHalf, 360.f, 0.f,
                             nxui::Color(0.f, 0.f, 0.f, swA),
                             nxui::Color(0.f, 0.f, 0.f, 0.f));
            } else {
                const float solidStart = std::clamp(lf.sweepFrontX + lf.sweepWidth, 0.f, 1280.f);
                if (solidStart < 1279.f) {
                    r.drawRect({solidStart, 0.f, 1280.f - solidStart, 720.f}, nxui::Color(0.f, 0.f, 0.f, swA));
                }
                r.drawQuad3D(nullptr, swMvp.m, bandHalf, 360.f, 0.f,
                             nxui::Color(0.f, 0.f, 0.f, 0.f),
                             nxui::Color(0.f, 0.f, 0.f, swA));
            }
        }
    }

    // Subtle vertical vignette tightening as the transition progresses
    if (lf.menuFadeAlpha > 0.02f) {
        const float vigA = 0.28f * lf.menuFadeAlpha * (1.f - lf.menuFadeAlpha * 0.45f);
        if (vigA > 0.004f) {
            r.drawGradientRect({0.f, 0.f, 1280.f, 140.f},
                               nxui::Color(0.f, 0.f, 0.f, vigA),
                               nxui::Color(0.f, 0.f, 0.f, 0.f));
            r.drawGradientRect({0.f, 580.f, 1280.f, 140.f},
                               nxui::Color(0.f, 0.f, 0.f, 0.f),
                               nxui::Color(0.f, 0.f, 0.f, vigA));
        }
    }

    // 2. Expanding container transform morphing smoothly from tile bounds to fullscreen #000000
    if (lf.drawContainer) {
        const nxui::Rect contRc{lf.contX, lf.contY, lf.contW, lf.contH};
        if (lf.contW < 1265.f && lf.contFillAlpha > 0.01f) {
            r.drawRoundedRect({contRc.x, contRc.y + 8.f, contRc.width, contRc.height},
                              nxui::Color(0.f, 0.f, 0.f, 0.34f * (1.f - lf.menuFadeAlpha * 0.6f)),
                              lf.contRadius + 4.f);
        }
        r.drawRoundedRect(contRc, nxui::Color(0.f, 0.f, 0.f, lf.contFillAlpha), lf.contRadius);
    }

    // 3. Expanding Switch cyan launch ripple + focus selection frame
    const nxui::Rect iconRc{lf.iconCx - lf.iconSize * 0.5f,
                            lf.iconCy - lf.iconSize * 0.5f,
                            lf.iconSize, lf.iconSize};
    const nxui::Color switchCyan = m_darkMode
        ? nxui::Color(0.08f, 0.90f, 0.86f, 1.f)
        : nxui::Color(0.02f, 0.78f, 0.90f, 1.f);

    if (lf.ringAlpha > 0.01f) {
        r.drawRoundedRectOutline(iconRc.expanded(lf.ringExpand),
                                 switchCyan.withAlpha(0.42f * lf.ringAlpha),
                                 lf.iconRadius + 10.f, 3.8f);
    }
    if (lf.borderAlpha > 0.01f) {
        r.drawRoundedRectOutline(iconRc.expanded(std::max(2.f, lf.borderExpand - 3.f)),
                                 nxui::Color(1.f, 1.f, 1.f, lf.borderAlpha),
                                 lf.iconRadius + 3.f, 3.f);
        r.drawRoundedRectOutline(iconRc.expanded(lf.borderExpand),
                                 switchCyan.withAlpha(lf.borderAlpha),
                                 lf.iconRadius + 5.f, 4.5f);
    }

    // 4. Zooming square game icon (strictly 1:1 uniform scale) dissolving into the black container
    if (lf.drawIcon && lf.iconAlpha > 0.005f) {
        float texFade = 1.f;
        const nxui::Texture* tex = m_artCache.find(m_launchAnim.artId, xciflow::ArtStyle::SquareIcon, m_time, texFade);
        if (tex && tex->valid()) {
            r.drawTextureRounded(tex, iconRc, lf.iconRadius,
                                 nxui::Color(1.f, 1.f, 1.f, lf.iconAlpha * std::max(0.25f, texFade)));
        } else {
            r.drawRoundedRect(iconRc,
                              m_darkMode ? nxui::Color(0.20f, 0.22f, 0.26f, lf.iconAlpha)
                                         : nxui::Color(0.80f, 0.82f, 0.85f, lf.iconAlpha),
                              lf.iconRadius);
        }

        // Tactile press highlight sheen at the peak of the Switch bounce
        if (lf.iconFlash > 0.004f) {
            r.drawRoundedRect(iconRc, nxui::Color(1.f, 1.f, 1.f, lf.iconFlash * lf.iconAlpha), lf.iconRadius);
        }
    }
}

void QLaunchModActivity::launchMountedCartridge(const cards::Game& g) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) {
        showToast("Cartucho montado, pero sin Title ID valido", true);
        return;
    }
#ifdef SWITCHU_MENU
    if (isTitleRunning(tid)) {
        beginLaunchTransition(g, tid, AccountUid{}, /*isResume=*/true, /*isCartridge=*/true);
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
    beginLaunchTransition(g, tid, AccountUid{}, /*isResume=*/false, /*isCartridge=*/true);
#endif
}

void QLaunchModActivity::launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) return;
    beginLaunchTransition(g, tid, uid, /*isResume=*/false, /*isCartridge=*/true);
}

void QLaunchModActivity::launchInstalledApp(const cards::Game& g, bool titleOverride) {
    if (g.id == 0) return;
#ifdef SWITCHU_MENU
    if (isTitleRunning(g.id) && !titleOverride) {
        beginLaunchTransition(g, g.id, AccountUid{}, /*isResume=*/true, /*isCartridge=*/false);
        return;
    }
    if (const std::uint64_t open = runningTitleId()) {
        const cards::Game copy = g;
        openConfirmClose(open, copy.name, [this, copy, titleOverride]() {
            launchInstalledApp(copy, titleOverride);
        });
        return;
    }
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
    beginLaunchTransition(g, g.id, AccountUid{}, /*isResume=*/false, /*isCartridge=*/false);
#endif
}

void QLaunchModActivity::launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool titleOverride) {
#ifdef SWITCHU_MENU
    if (titleOverride) {
        // Keep R+A Title Override immediate so Atmosphere hbloader observes the held R button
        m_opState = OpState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_audio.play("launch_game");
        saveViewState();
        cards::flushWrites();
        AppletLauncher::restoreHbmenu();
        if (!m_launcher.requestLaunch(g.id, uid)) {
            m_opState = OpState::Idle;
            m_nextendoStop.store(false, std::memory_order_relaxed);
            showToast("No se pudo abrir la aplicacion", true);
            return;
        }
        m_launcher.closeForLaunch();
        return;
    }
    beginLaunchTransition(g, g.id, uid, /*isResume=*/false, /*isCartridge=*/false);
#else
    (void)titleOverride;
    beginLaunchTransition(g, g.id, uid, /*isResume=*/false, /*isCartridge=*/false);
#endif
}

void QLaunchModActivity::launchAppletNro(const cards::Game& g) {
    if (g.path.empty()) return;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_jingles.stopPlayback(m_audio);
    m_audio.play("launch_game");
    saveViewState();
    cards::flushWrites();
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

void QLaunchModActivity::openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked) {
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
    m_audio.play("profile_open");
    app().requestRedraw();
}

void QLaunchModActivity::closeUserPicker() {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    m_userPickerClosing = true;
    m_userPickerConfirmPending = false;
    m_audio.play("back");
    app().requestRedraw();
}

void QLaunchModActivity::confirmUserPickerSelection(int idx) {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    if (idx < 0 || idx >= static_cast<int>(m_users.size())) return;
    const auto& picked = m_users[static_cast<std::size_t>(idx)];
    m_selectedUid = picked.uid;
    m_selectedUserName = picked.name;
    saveSelectedUserPreference(picked.uid);
    m_userPickerConfirmUid = picked.uid;
    m_userPickerConfirmPending = true;
    m_userPickerClosing = true;
    m_audio.play("select");
    app().requestRedraw();
}

void QLaunchModActivity::updateUserPickerInput() {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    const auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_users.size());
    if (n <= 0) { closeUserPicker(); return; }

    if (in.isDown(B::B)) { closeUserPicker(); return; }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) {
        m_userPickerSel = (m_userPickerSel - 1 + n) % n;
        m_audio.play("settings_move");
        app().requestRedraw();
    } else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) {
        m_userPickerSel = (m_userPickerSel + 1) % n;
        m_audio.play("settings_move");
        app().requestRedraw();
    } else if (in.isDown(B::A)) {
        confirmUserPickerSelection(m_userPickerSel);
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        constexpr float kAv = 132.f;
        constexpr float kGap = 30.f;
        const int cols = std::min(n, 4);
        const int rows = (n + cols - 1) / cols;
        const float gridW = cols * kAv + (cols - 1) * kGap;
        const float rowStride = kAv + 56.f;
        const float boxW = std::max(560.f, gridW + 96.f);
        const float boxH = 152.f + rows * rowStride + 46.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        if (tx < boxX || tx > boxX + boxW || ty < boxY || ty > boxY + boxH) {
            closeUserPicker();
            return;
        }
        for (int i = 0; i < n; ++i) {
            const int row = i / cols;
            const int col = i % cols;
            const int rowCount = std::min(cols, n - row * cols);
            const float rowW = rowCount * kAv + (rowCount - 1) * kGap;
            const float cx = (1280.f - rowW) * 0.5f + col * (kAv + kGap) + kAv * 0.5f;
            const float cy = boxY + 130.f + row * rowStride + kAv * 0.5f;
            if (std::abs(tx - cx) <= kAv * 0.56f && std::abs(ty - cy) <= kAv * 0.56f) {
                confirmUserPickerSelection(i);
                return;
            }
        }
    }
}

void QLaunchModActivity::showToast(const std::string& msg, bool isError, float durationSec) {
    m_toastMsg = msg;
    m_toastError = isError;
    m_toastTimer = durationSec;
    app().requestRedraw();
}

void QLaunchModActivity::saveFrontendAndPromptReboot(const char* styleId, const char* displayName) {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
    {
        std::ofstream out(switchu::frontend::kFrontendPath, std::ios::trunc);
        out << styleId << '\n';
    }
    m_modalTitle = std::string("Tema cambiado a ") + displayName;
    m_modalItems.clear();
#ifdef SWITCHU_MENU
    m_modalItems.push_back({"Reiniciar ahora", [this]() {
        closeModal();
        m_launcher.reboot();
    }, false});
#endif
    m_modalItems.push_back({"Aplicar al proximo reinicio", [this]() {
        closeModal();
        showToast("Tema guardado. Reinicia la consola para aplicarlo.");
    }, false});
    m_modalSel = 0;
    maintainFontCaches(true);
    m_modalWarmupTimer = 0.40f;
    m_modalOpen = true;
    app().requestRedraw();
}

void QLaunchModActivity::openThemeSwitchMenu() {
    maintainFontCaches(true);
    m_modalWarmupTimer = 0.40f;
    m_modalTitle = "Cambiar Tema HOME";
    m_modalItems.clear();
    m_modalItems.push_back({"XCIFlow (Carrusel 3D)", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot(switchu::frontend::kIdXciFlow, "XCIFlow");
    }, false});
    m_modalItems.push_back({"PS Vita (LiveArea)", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot(switchu::frontend::kIdPsVita, "PS Vita");
    }, false});
    m_modalItems.push_back({"CardsNX (Tarjetas)", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot(switchu::frontend::kIdCards, "CardsNX");
    }, false});
    m_modalItems.push_back({"HomeNX (Clasico)", [this]() {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot(switchu::frontend::kIdHomeNx, "HomeNX");
    }, false});
    m_modalItems.push_back({"Abrir NXToggle", [this]() {
        closeModal();
        m_jingles.stopPlayback(m_audio);
        cards::Game toggle;
        toggle.path = kNxToggleNro;
        toggle.name = "NXToggle";
        launchAppletNro(toggle);
    }, false});
    m_modalItems.push_back({"Volver", [this]() { closeModal(); }, false});
    m_modalSel = 0;
    m_modalOpen = true;
    m_audio.play("dialog_open");
    app().requestRedraw();
}

void QLaunchModActivity::ensurePowerMenu() {
    if (m_powerMenuReady) return;
    m_powerMenuReady = true;

    QLaunchPowerMenu::HostBridge host{};
    host.isDarkMode = [this]() { return m_darkMode; };
    host.onSleep = [this]() {
        m_jingles.stopPlayback(m_audio);
#ifdef SWITCHU_MENU
        m_launcher.enterSleep();
#else
        showToast("Modo de espera disponible desde el menu HOME", false);
#endif
    };
    host.onReboot = [this]() {
        m_jingles.stopPlayback(m_audio);
#ifdef SWITCHU_MENU
        m_launcher.reboot();
#else
        showToast("Reinicio disponible desde el menu HOME", false);
#endif
    };
    host.onShutdown = [this]() {
        m_jingles.stopPlayback(m_audio);
#ifdef SWITCHU_MENU
        m_launcher.shutdown();
#else
        showToast("Apagado disponible desde el menu HOME", false);
#endif
    };
    host.playSfx = [this](const char* sfx) { m_audio.play(sfx); };
    host.requestRedraw = [this]() { app().requestRedraw(); };
    m_powerMenu.setHost(std::move(host));
}

void QLaunchModActivity::openPowerMenu() {
    maintainFontCaches(true);
    ensurePowerMenu();
    if (m_modalOpen) {
        m_modalOpen = false;
        m_modalItems.clear();
    }
    clearTransientInputState();
    m_insertedBubbleTimer = 0.f;
    m_jingles.stopPlayback(m_audio);
    m_powerMenu.open();
    app().requestRedraw();
}

void QLaunchModActivity::openQuickMenu(int preserveSel, bool playOpenSfx) {
    maintainFontCaches(true);
    m_modalWarmupTimer = 0.45f;
    m_modalTitle = "qLaunch Mod";
    m_modalItems.clear();

    m_modalItems.push_back({m_overlayOpenTarget ? "Cerrar overlay de cartuchos" : "Abrir overlay de cartuchos",
        [this]() {
            closeModal();
            if (m_overlayOpenTarget) closeArcOverlay(true);
            else openArcOverlay(OverlayCategory::Cartridges, true);
        }, false});

    const char* catName = (m_category == OverlayCategory::Cartridges)
        ? "Cartuchos XCI"
        : ((m_category == OverlayCategory::InstalledApps) ? "Apps instaladas" : "Apps NRO");
    m_modalItems.push_back({std::string("Categoria overlay: ") + catName, [this]() {
        const int row = m_modalSel;
        switchCategory(+1);
        openQuickMenu(row, false);
    }, false});

    m_modalItems.push_back({std::string("Fondo HOME: ") + (m_darkMode ? "Oscuro" : "Claro"), [this]() {
        const int row = m_modalSel;
        m_darkMode = !m_darkMode;
        saveViewState();
        m_audio.play(m_darkMode ? "toggle_on" : "toggle_off");
        openQuickMenu(row, false);
    }, false});

    m_modalItems.push_back({"Re-escanear XCI (microSD y USB)", [this]() {
        closeModal();
        startXciScan(true);
        startInstalledRefresh();
        showToast("Escaneando cartuchos y aplicaciones...");
    }, false});

    if (hasMountedCartridge()) {
        m_modalItems.push_back({"Expulsar cartucho XCI actual", [this]() {
            closeModal();
            beginEject();
        }, false});
    }

    m_modalItems.push_back({"Sonidos de cartuchos", [this]() {
        const int row = m_modalSel;
        const bool next = !m_cartridgeSoundsEnabled;
        setCartridgeSoundsEnabled(next);
        m_audio.play(next ? "toggle_on" : "toggle_off");
        openQuickMenu(row, false);
    }, false, true, m_cartridgeSoundsEnabled});

    m_modalItems.push_back({"Jugadores Nextendo", [this]() {
        const int row = m_modalSel;
        m_nextendoEnabled = !m_nextendoEnabled;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) m_nextendoNextPollAt = m_time + 0.3f;
        saveViewState();
        m_audio.play(m_nextendoEnabled ? "toggle_on" : "toggle_off");
        openQuickMenu(row, false);
    }, false, true, m_nextendoEnabled});

    const std::string profLabel = m_selectedUserName.empty()
        ? std::string("Cambiar perfil de usuario")
        : ("Perfil: " + m_selectedUserName);
    m_modalItems.push_back({profLabel, [this]() {
        closeModal();
        openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
            m_selectedUid = uid;
            for (const auto& u : m_users) {
                if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
            }
            saveSelectedUserPreference(uid);
            showToast("Perfil activo: " + m_selectedUserName);
        });
    }, false});

    m_modalItems.push_back({"Ajustes de la consola", [this]() {
        closeModal();
        openConsoleSettings();
    }, false});

    m_modalItems.push_back({"Cambiar tema HOME...", [this]() {
        openThemeSwitchMenu();
    }, false});

#ifdef SWITCHU_MENU
    m_modalItems.push_back({"Opciones de energia...", [this]() {
        openPowerMenu();
    }, true});
#endif

    const int n = static_cast<int>(m_modalItems.size());
    m_modalSel = (preserveSel >= 0 && n > 0) ? std::clamp(preserveSel, 0, n - 1) : 0;
    m_modalOpen = true;
    if (playOpenSfx) m_audio.play("dialog_open");
    app().requestRedraw();
}

void QLaunchModActivity::openCloseDialog(std::uint64_t runningTid,
                                         const std::string& line1,
                                         const std::string& line2,
                                         std::function<void()> onConfirmClose) {
    maintainFontCaches(true);
    ensureUsersLoaded();

    // Resolve the running software's art cache key & ensure its 256x256 SquareIcon is prefetched
    std::uint64_t artId = runningTid;
    const std::uint64_t baseTid = runningTid & ~0xFFFULL;
    const cards::Game* matched = nullptr;
    for (const auto& t : m_homeTiles) {
        const std::uint64_t tid = t.game.isXci() ? t.game.xciTitleId : t.game.id;
        if (tid != 0 && (tid & ~0xFFFULL) == baseTid) { matched = &t.game; break; }
    }
    if (!matched) {
        for (const auto& g : m_allCartridges) {
            if (g.xciTitleId != 0 && (g.xciTitleId & ~0xFFFULL) == baseTid) { matched = &g; break; }
        }
    }
    if (!matched) {
        for (const auto& g : m_lists[1]) {
            if (g.id != 0 && (g.id & ~0xFFFULL) == baseTid) { matched = &g; break; }
        }
    }
    if (matched) {
        artId = matched->id;
        m_artCache.prefetchRange({*matched}, 0, 1, 0, xciflow::ArtStyle::SquareIcon);
    } else if (runningTid != 0) {
        cards::Game probe{};
        probe.id = runningTid;
        m_artCache.prefetchRange({probe}, 0, 1, 0, xciflow::ArtStyle::SquareIcon);
    }

    m_closeDlgArtId = artId;
    m_closeDlgLine1 = line1;
    m_closeDlgLine2 = line2;
    m_closeDlgOnConfirm = std::move(onConfirmClose);
    m_closeDlgSel = 1; // Default focus on "Cerrar" (matches official Switch qlaunch)
    m_closeDlgOpen = true;
    m_closeDlgClosing = false;
    m_closeDlgConfirmPending = false;
    m_closeDlgAnim = 0.f;
    m_jingles.stopPlayback(m_audio);
    m_audio.play("dialog_open");
    app().requestRedraw();
}

void QLaunchModActivity::closeCloseDialog(bool confirmed) {
    if (!m_closeDlgOpen || m_closeDlgClosing) return;
    m_closeDlgClosing = true;
    m_closeDlgConfirmPending = confirmed;
    m_audio.play(confirmed ? "select" : "back");
    app().requestRedraw();
}

void QLaunchModActivity::updateCloseDialogInput() {
    if (!m_closeDlgOpen || m_closeDlgClosing) return;
    const auto& in = app().input();
    using B = nxui::Button;

    if (in.isDown(B::B) || in.isDown(B::X)) {
        closeCloseDialog(false);
        return;
    }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) {
        if (m_closeDlgSel != 0) {
            m_closeDlgSel = 0;
            m_audio.play("settings_move");
            app().requestRedraw();
        } else {
            m_audio.play("list_limit");
        }
    } else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) {
        if (m_closeDlgSel != 1) {
            m_closeDlgSel = 1;
            m_audio.play("settings_move");
            app().requestRedraw();
        } else {
            m_audio.play("list_limit");
        }
    } else if (in.isDown(B::A)) {
        closeCloseDialog(m_closeDlgSel == 1);
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        constexpr float boxX = 255.f, boxY = 185.f, boxW = 770.f, boxH = 350.f;
        constexpr float btnY = boxY + 278.f;
        if (tx < boxX || tx > boxX + boxW || ty < boxY || ty > boxY + boxH) {
            closeCloseDialog(false);
            return;
        }
        if (ty >= btnY && ty <= boxY + boxH) {
            const bool isCloseBtn = (tx >= 640.f);
            m_closeDlgSel = isCloseBtn ? 1 : 0;
            closeCloseDialog(isCloseBtn);
        }
    }
}

void QLaunchModActivity::drawCloseDialog(nxui::Renderer& r) {
    if (!m_closeDlgOpen) return;
    const float t = arc::clamp01(m_closeDlgAnim);
    const float ease = m_closeDlgClosing ? (t * t) : arc::easeOutCubic(t);
    if (ease <= 0.005f) return;

    const float modalScale = 0.94f + 0.06f * ease;
    auto sx = [&](float x) { return 640.f + (x - 640.f) * modalScale; };
    auto sy = [&](float y) { return 360.f + (y - 360.f) * modalScale; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * modalScale, rc.height * modalScale};
    };

    // 1. Official Switch neutral dimmed backdrop scrim
    r.drawRect({0.f, 0.f, 1280.f, 720.f},
               nxui::Color(0.f, 0.f, 0.f, (m_darkMode ? 0.56f : 0.44f) * ease));

    // 2. Centered Nintendo Switch qlaunch modal box (770x350)
    constexpr float boxW = 770.f;
    constexpr float boxH = 350.f;
    constexpr float boxX = (1280.f - boxW) * 0.5f; // 255
    constexpr float boxY = (720.f - boxH) * 0.5f;  // 185
    constexpr float btnH = 72.f;
    constexpr float divY = boxY + boxH - btnH;     // 463
    constexpr float halfW = boxW * 0.5f;           // 385

    const nxui::Color cardBg = m_darkMode
        ? nxui::Color(0.196f, 0.200f, 0.212f, 0.99f * ease)
        : nxui::Color(0.955f, 0.957f, 0.962f, 0.99f * ease);
    const nxui::Color focusBtnBg = m_darkMode
        ? nxui::Color(0.245f, 0.255f, 0.275f, ease)
        : nxui::Color(1.00f, 1.00f, 1.00f, ease);
    const nxui::Color dividerCol = m_darkMode
        ? nxui::Color(0.32f, 0.33f, 0.36f, 0.85f * ease)
        : nxui::Color(0.84f, 0.85f, 0.87f, 0.95f * ease);
    const nxui::Color bodyInk = m_darkMode
        ? nxui::Color(0.95f, 0.96f, 0.98f, ease)
        : nxui::Color(0.16f, 0.17f, 0.19f, ease);
    const nxui::Color btnInk = m_darkMode
        ? nxui::Color(0.22f, 0.88f, 0.84f, ease)
        : nxui::Color(0.16f, 0.34f, 0.82f, ease);

    const nxui::Rect cardRect = sRect({boxX, boxY, boxW, boxH});
    r.drawRoundedRect({cardRect.x, cardRect.y + 8.f * modalScale, cardRect.width, cardRect.height},
                      nxui::Color(0.f, 0.f, 0.f, 0.26f * ease), 6.f * modalScale);
    r.drawRoundedRect(cardRect, cardBg, 5.f * modalScale);

    // 3. Running game square cover on the left + overlapping circular user profile badge at bottom-center
    const nxui::Rect artRect = sRect({boxX + 64.f, boxY + 52.f, 170.f, 170.f});
    float texFade = 0.f;
    const nxui::Texture* gameTex = m_artCache.find(m_closeDlgArtId, xciflow::ArtStyle::SquareIcon, m_time, texFade);
    if (gameTex && gameTex->valid()) {
        r.drawTextureRounded(gameTex, artRect, 2.f * modalScale,
                             nxui::Color(1.f, 1.f, 1.f, ease * std::max(0.25f, texFade)));
    } else {
        r.drawRoundedRect(artRect, m_darkMode ? nxui::Color(0.26f, 0.28f, 0.32f, ease)
                                              : nxui::Color(0.84f, 0.85f, 0.88f, ease), 2.f * modalScale);
    }
    r.drawRoundedRectOutline(artRect, nxui::Color(0.f, 0.f, 0.f, (m_darkMode ? 0.30f : 0.12f) * ease),
                             2.f * modalScale, 1.f);

    // Overlapping circular profile icon at bottom-center of cover (exact Nintendo Switch detail!)
    {
        const float avCx = artRect.x + artRect.width * 0.5f;
        const float avCy = artRect.bottom() - 8.f * modalScale;
        const float avR  = 23.f * modalScale;
        r.drawCircle({avCx, avCy + 2.f * modalScale}, avR + 3.f * modalScale,
                     nxui::Color(0.f, 0.f, 0.f, 0.22f * ease), 28);
        r.drawCircle({avCx, avCy}, avR + 3.2f * modalScale, nxui::Color(1.f, 1.f, 1.f, ease), 28);
        const nxui::Texture* avTex = activeUserAvatarTex();
        const nxui::Rect avRc{avCx - avR, avCy - avR, avR * 2.f, avR * 2.f};
        if (avTex && avTex->valid()) {
            r.drawTextureRounded(avTex, avRc, avR, nxui::Color(1.f, 1.f, 1.f, ease));
        } else {
            r.drawCircle({avCx, avCy}, avR, nxui::Color(0.88f, 0.16f, 0.20f, ease), 24);
            std::string init = m_selectedUserName.empty() ? "U" : m_selectedUserName.substr(0, 1);
            const float isc = 0.95f * modalScale;
            const nxui::Vec2 isz = m_badgeFont.measure(init);
            r.drawText(init, {avCx - isz.x * isc * 0.5f, avCy - isz.y * isc * 0.5f},
                       &m_badgeFont, nxui::Color(1.f, 1.f, 1.f, ease), isc);
        }
    }

    // 4. Question text aligned to the right of the cover art (matching reference spacing)
    {
        const float textX = sx(boxX + 278.f);
        const float maxTextW = (boxW - 278.f - 34.f) * modalScale;
        const float w1 = m_subFont.measure(m_closeDlgLine1).x;
        const float w2 = m_closeDlgLine2.empty() ? 0.f : m_subFont.measure(m_closeDlgLine2).x;
        const float rawW = std::max(w1, w2);
        float textSc = 1.18f * modalScale;
        if (rawW * textSc > maxTextW && rawW > 1.f) {
            textSc = maxTextW / rawW;
        }
        const float lineH = m_subFont.measure("Ag").y * textSc * 1.42f;
        const bool hasLine2 = !m_closeDlgLine2.empty();
        const float baseY = sy(boxY + 137.f) - (hasLine2 ? lineH * 0.52f : lineH * 0.22f);
        r.drawText(m_closeDlgLine1, {textX, baseY}, &m_subFont, bodyInk, textSc);
        if (hasLine2) {
            r.drawText(m_closeDlgLine2, {textX, baseY + lineH}, &m_subFont, bodyInk, textSc);
        }
    }

    // 5. Hairline horizontal & center-vertical dividers separating the two equal bottom buttons
    r.drawRect(sRect({boxX, divY, boxW, 1.5f}), dividerCol);
    r.drawRect(sRect({boxX + halfW - 0.75f, divY, 1.5f, btnH}), dividerCol);

    // 6. Left ("Cancelar") & Right ("Cerrar") buttons with pulsing Nintendo Switch cyan border
    const nxui::Rect leftBtn  = sRect({boxX, divY, halfW, btnH});
    const nxui::Rect rightBtn = sRect({boxX + halfW, divY, halfW, btnH});
    const nxui::Rect& activeBtn = (m_closeDlgSel == 0) ? leftBtn : rightBtn;

    r.drawRoundedRect(activeBtn, focusBtnBg, 4.f * modalScale);

    const float pulse = 0.5f + 0.5f * std::sin(m_time * 5.2f);
    const nxui::Color cyanBorder(
        0.04f + 0.14f * pulse,
        0.82f + 0.14f * pulse,
        0.88f + 0.08f * pulse,
        ease);
    // Subtle outer glow + crisp animated Switch turquoise selection frame
    r.drawRoundedRectOutline(activeBtn.expanded(3.5f * modalScale),
                             cyanBorder.withAlpha(0.28f * ease), 6.f * modalScale, 4.5f * modalScale);
    r.drawRoundedRectOutline(activeBtn.expanded(1.f * modalScale),
                             cyanBorder, 4.f * modalScale, 4.2f * modalScale);

    const float btnSc = 1.18f * modalScale;
    const char* leftTxt  = "Cancelar";
    const char* rightTxt = "Cerrar";
    const nxui::Vec2 lsz = m_subFont.measure(leftTxt);
    const nxui::Vec2 rsz = m_subFont.measure(rightTxt);
    r.drawText(leftTxt,
               {leftBtn.x + (leftBtn.width - lsz.x * btnSc) * 0.5f,
                leftBtn.y + (leftBtn.height - lsz.y * btnSc) * 0.5f},
               &m_subFont, btnInk, btnSc);
    r.drawText(rightTxt,
               {rightBtn.x + (rightBtn.width - rsz.x * btnSc) * 0.5f,
                rightBtn.y + (rightBtn.height - rsz.y * btnSc) * 0.5f},
               &m_subFont, btnInk, btnSc);
}

void QLaunchModActivity::openConfirmClose(std::uint64_t runningTid, const std::string& /*nextName*/,
                                          std::function<void()> onClosed) {
    openCloseDialog(runningTid,
                    "¿Quieres cerrar el programa",
                    "que estás usando para continuar?",
                    [this, cb = std::move(onClosed)]() {
#ifdef SWITCHU_MENU
                        m_pendingAfterClose = cb;
                        m_launcher.terminateApplication();
#else
                        if (cb) cb();
#endif
                    });
}

void QLaunchModActivity::openConfirmCloseOnly(std::uint64_t runningTid, const std::string& /*appName*/) {
    openCloseDialog(runningTid,
                    "¿Quieres cerrar el programa",
                    "que estás usando?",
                    [this]() {
#ifdef SWITCHU_MENU
                        m_pendingAfterClose = nullptr;
                        m_launcher.terminateApplication();
#endif
                    });
}

void QLaunchModActivity::closeModal() {
    if (!m_modalOpen) return;
    m_modalOpen = false;
    m_modalItems.clear();
    m_audio.play("back");
    app().requestRedraw();
}

void QLaunchModActivity::updateModalInput() {
    if (!m_modalOpen) return;
    const auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_modalItems.size());
    if (n <= 0) { closeModal(); return; }

    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        closeModal();
        return;
    }
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        m_modalSel = (m_modalSel - 1 + n) % n;
        m_audio.play("settings_move");
        app().requestRedraw();
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        m_modalSel = (m_modalSel + 1) % n;
        m_audio.play("settings_move");
        app().requestRedraw();
    } else if (in.isDown(B::A)) {
        m_audio.play("select");
        auto fn = m_modalItems[static_cast<std::size_t>(m_modalSel)].run;
        if (fn) fn();
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        const float boxW = 540.f;
        const float rowH = std::min(50.f, 540.f / static_cast<float>(std::max(1, n)));
        const float boxH = 82.f + n * rowH + 14.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        if (tx < boxX || tx > boxX + boxW || ty < boxY || ty > boxY + boxH) {
            closeModal();
            return;
        }
        const int row = static_cast<int>((ty - (boxY + 72.f)) / rowH);
        if (row >= 0 && row < n) {
            m_modalSel = row;
            auto fn = m_modalItems[static_cast<std::size_t>(row)].run;
            if (fn) fn();
        }
    }
}

void QLaunchModActivity::launchControllerSync() {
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

void QLaunchModActivity::ensureConsoleSettings() {
    if (m_qSettingsReady) return;
    m_qSettingsReady = true;

    auto formatStorage = [](bool connected, std::uint64_t freeB, std::uint64_t totalB) -> std::string {
        if (!connected || totalB == 0) return "No conectado";
        char buf[64]{};
        const double freeGb = static_cast<double>(freeB) / (1024.0 * 1024.0 * 1024.0);
        const double totalGb = static_cast<double>(totalB) / (1024.0 * 1024.0 * 1024.0);
        std::snprintf(buf, sizeof(buf), "%.1f GB libres / %.1f GB", freeGb, totalGb);
        return buf;
    };

    QLaunchSettingsScreen::HostBridge host{};
    host.isDarkMode = [this]() { return m_darkMode; };
    host.setDarkMode = [this](bool dark) {
        m_darkMode = dark;
        saveViewState();
        app().requestRedraw();
    };
    host.isSoundsEnabled = [this]() { return m_uiSoundsEnabled; };
    host.setSoundsEnabled = [this](bool on) {
        m_uiSoundsEnabled = on;
        m_audio.setSounds(m_uiSoundsEnabled, m_uiSoundVolume);
        saveViewState();
    };
    host.getSoundVolume = [this]() { return m_uiSoundVolume; };
    host.setSoundVolume = [this](int vol) {
        m_uiSoundVolume = std::clamp(vol, 0, 100);
        m_audio.setSounds(m_uiSoundsEnabled, m_uiSoundVolume);
        saveViewState();
    };
    host.isCartridgeSoundsEnabled = [this]() { return m_cartridgeSoundsEnabled; };
    host.setCartridgeSoundsEnabled = [this](bool on) { setCartridgeSoundsEnabled(on); };
    host.isNextendoEnabled = [this]() { return m_nextendoEnabled; };
    host.setNextendoEnabled = [this](bool on) {
        m_nextendoEnabled = on;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) m_nextendoNextPollAt = m_time + 0.3f;
        saveViewState();
    };
    host.hasMountedCartridge = [this]() { return hasMountedCartridge(); };
    host.mountedCartridgeName = [this]() -> std::string {
        if (const cards::Game* mc = findMountedCartridge()) return mc->name;
        return hasMountedCartridge() ? "Cartucho virtual" : "Ninguno";
    };
    host.sdStorageSummary = [this, formatStorage]() {
        return formatStorage(m_storageSummary.sdConnected, m_storageSummary.sdFreeBytes, m_storageSummary.sdTotalBytes);
    };
    host.usbStorageSummary = [this, formatStorage]() {
        return formatStorage(m_storageSummary.usbConnected, m_storageSummary.usbFreeBytes, m_storageSummary.usbTotalBytes);
    };
    host.onEjectCartridge = [this]() { beginEject(); };
    host.onRescanXci = [this]() {
        startXciScan(true);
        startInstalledRefresh();
    };
    host.onSelectTheme = [this](const char* styleId, const char* displayName) {
        m_jingles.stopPlayback(m_audio);
        saveFrontendAndPromptReboot(styleId, displayName);
    };
    host.onOpenNxToggle = [this]() {
        m_jingles.stopPlayback(m_audio);
        cards::Game toggle;
        toggle.path = kNxToggleNro;
        toggle.name = "NXToggle";
        launchAppletNro(toggle);
    };
    host.activeUserName = [this]() { return m_selectedUserName; };
    host.onChangeProfile = [this]() {
        openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
            m_selectedUid = uid;
            for (const auto& u : m_users) {
                if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
            }
            saveSelectedUserPreference(uid);
            showToast("Perfil activo: " + m_selectedUserName);
        });
    };
    host.onNetConnect = [this]() {
        saveViewState();
        cards::flushWrites();
        m_launcher.launchNetConnect();
    };
    host.onControllerPairing = [this]() { launchControllerSync(); };
    host.onFindControllers = [this]() { m_launcher.findControllers(); };
    host.onControllerRemapping = [this]() {
        saveViewState();
        cards::flushWrites();
        m_launcher.launchControllerRemapping();
    };
    host.onSleep = [this]() {
#ifdef SWITCHU_MENU
        m_jingles.stopPlayback(m_audio);
        m_launcher.enterSleep();
#endif
    };
    host.onReboot = [this]() {
#ifdef SWITCHU_MENU
        m_jingles.stopPlayback(m_audio);
        m_launcher.reboot();
#endif
    };
    host.onShutdown = [this]() {
#ifdef SWITCHU_MENU
        m_jingles.stopPlayback(m_audio);
        m_launcher.shutdown();
#endif
    };
    host.playSfx = [this](const char* sfx) { m_audio.play(sfx); };
    host.showToast = [this](const std::string& msg, bool err) { showToast(msg, err); };
    host.requestRedraw = [this]() { app().requestRedraw(); };

    m_qSettings.setHost(std::move(host));
}

void QLaunchModActivity::openConsoleSettings() {
    maintainFontCaches(true);
    ensureConsoleSettings();
    clearTransientInputState();
    m_insertedBubbleTimer = 0.f;
    m_jingles.stopPlayback(m_audio);
    m_qSettings.open();
    app().requestRedraw();
}

std::uint64_t QLaunchModActivity::runningTitleId() const {
#ifdef SWITCHU_MENU
    return m_launcher.isAppRunning() ? m_launcher.suspendedTitleId() : 0;
#else
    return 0;
#endif
}

bool QLaunchModActivity::isTitleRunning(std::uint64_t tid) const {
    const std::uint64_t open = runningTitleId();
    return open != 0 && tid != 0 && (open & ~0xFFFULL) == (tid & ~0xFFFULL);
}

void QLaunchModActivity::loadViewState() {
    try {
        std::ifstream in(kViewStateFile);
        if (!in) return;
        const auto j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return;
        if (j.contains("darkMode") && j["darkMode"].is_boolean()) {
            m_darkMode = j["darkMode"].get<bool>();
        }
        if (j.contains("uiSounds") && j["uiSounds"].is_boolean()) {
            m_uiSoundsEnabled = j["uiSounds"].get<bool>();
        }
        if (j.contains("uiSoundVolume") && j["uiSoundVolume"].is_number_integer()) {
            m_uiSoundVolume = std::clamp(j["uiSoundVolume"].get<int>(), 0, 100);
        }
        if (j.contains("cartridgeSounds") && j["cartridgeSounds"].is_boolean()) {
            m_cartridgeSoundsEnabled = j["cartridgeSounds"].get<bool>();
        }
        if (j.contains("nextendo") && j["nextendo"].is_boolean()) {
            m_nextendoEnabled = j["nextendo"].get<bool>();
        }
        if (j.contains("sel") && j["sel"].is_array() && j["sel"].size() == static_cast<std::size_t>(kCatCount)) {
            for (int c = 0; c < kCatCount; ++c) {
                const int maxIdx = std::max(0, static_cast<int>(m_lists[static_cast<std::size_t>(c)].size()) - 1);
                m_sel[static_cast<std::size_t>(c)] = std::clamp(j["sel"][static_cast<std::size_t>(c)].get<int>(), 0, maxIdx);
                m_scroll[static_cast<std::size_t>(c)] = static_cast<float>(m_sel[static_cast<std::size_t>(c)]);
            }
        }
    } catch (...) {}
}

void QLaunchModActivity::saveViewState() const {
    try {
        nlohmann::json j = {
            {"darkMode", m_darkMode},
            {"uiSounds", m_uiSoundsEnabled},
            {"uiSoundVolume", m_uiSoundVolume},
            {"cartridgeSounds", m_cartridgeSoundsEnabled},
            {"nextendo", m_nextendoEnabled},
            {"sel", {m_sel[0], m_sel[1], m_sel[2]}},
        };
        cards::writeLater(kViewStateFile, j.dump(2));
    } catch (...) {}
}

void QLaunchModActivity::handleHomeButton() {
    if (m_mountAnim.active() || m_launchAnim.active()) return; // Keep eject/insert/launch choreography atomic
    if (m_qSettings.isOpen()) { m_qSettings.close(true); app().requestRedraw(); return; }
    if (m_powerMenu.isOpen()) { m_powerMenu.close(true); app().requestRedraw(); return; }
    if (m_userPickerOpen) { closeUserPicker(); return; }
    if (m_closeDlgOpen) { closeCloseDialog(false); return; }
    if (m_modalOpen) { closeModal(); return; }
#ifdef SWITCHU_MENU
    if (runningTitleId() != 0 && !isBusy()) {
        m_opState = OpState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_launcher.resumeApplication();
        return;
    }
#endif
    if (m_overlayOpenTarget) {
        closeArcOverlay(true);
    } else {
        openArcOverlay(OverlayCategory::Cartridges, true);
    }
}

void QLaunchModActivity::pumpDaemon() {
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
                const bool had = m_launcher.isAppRunning();
                m_launcher.setAppRunning(false);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(0);
                rebuildHomeRowTiles();
                auto cb = std::move(m_pendingAfterClose);
                m_pendingAfterClose = nullptr;
                if (cb) cb();
                else if (had) showToast("Aplicacion cerrada", false, 2.2f);
                if (m_deferredResumeScans) {
                    m_deferredResumeScans = false;
                    startStorageRefresh();
                    startInitialScans();
                }
                break;
            }
            case M::ApplicationSuspended:
                m_launcher.setAppRunning(true);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(n.app_id);
                rebuildHomeRowTiles();
                for (std::size_t i = 0; i < m_homeTiles.size(); ++i) {
                    if (m_homeTiles[i].isRunning) {
                        m_homeFocusZone = HomeFocusZone::Games;
                        m_homeTileSel = static_cast<int>(i);
                        const float maxScroll = static_cast<float>(std::max(0, static_cast<int>(m_homeTiles.size()) - 4));
                        m_homeTileScroll = std::clamp(static_cast<float>(m_homeTileSel) - 1.f, 0.f, maxScroll);
                        break;
                    }
                }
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
                m_nextendoNextPollAt = std::max(m_nextendoNextPollAt, m_time + 5.f);
                m_audio.resume();
                app().requestRedraw();
                break;
            default:
                break;
        }
    }
#endif
}

void QLaunchModActivity::updateArcOverlayInput(float dt) {
    const auto& in = app().input();
    using B = nxui::Button;

    // R+A Title Override for installed apps
    if (in.isDown(B::R)) {
        m_rDown = true;
        m_rConsumed = false;
    }
    if (in.isDown(B::A) && in.isHeld(B::R) && m_category == OverlayCategory::InstalledApps) {
        m_rConsumed = true;
        activateFocusedOverlayItem(/*titleOverride=*/true);
        return;
    }
    if (in.isUp(B::R)) {
        const bool wasTap = m_rDown && !m_rConsumed;
        m_rDown = false;
        m_rConsumed = false;
        if (wasTap && !isBusy()) {
            switchCategory(+1);
            return;
        }
    }
    if (in.isDown(B::L) && !isBusy()) {
        switchCategory(-1);
        return;
    }

    if (in.isDown(B::Plus)) {
        openQuickMenu(-1, true);
        return;
    }
    if (in.isDown(B::Minus)) {
        toggleDarkMode();
        return;
    }
    if (in.isDown(B::B) && !isBusy()) {
        closeArcOverlay(true);
        return;
    }

    // Y unmounts active virtual XCI cartridge when mounted, or rescans XCI (SD & USB) when none mounted
    if (in.isDown(B::Y) && !isBusy() && m_actionCooldown <= 0.f) {
        if (hasMountedCartridge()) {
            beginEject();
            return;
        }
        startXciScan(false);
        showToast("Re-escaneando cartuchos XCI (microSD y USB)...");
        return;
    }

    // X closes focused running software
    if (in.isDown(B::X) && !isBusy()) {
        if (const cards::Game* g = focusedOverlayItem()) {
            const std::uint64_t tid = g->isXci() ? g->xciTitleId : g->id;
            if (tid != 0 && g->path.empty() && isTitleRunning(tid)) {
                openConfirmCloseOnly(tid, g->name);
                return;
            }
        }
    }

    if (in.isDown(B::A) && !isBusy() && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        activateFocusedOverlayItem(false);
        return;
    }

    // Horizontal navigation along the curved arc with smooth repeat
    const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

    if (leftDown) {
        selectOverlayIndex(activeSel() - 1, true, true);
        m_repeatDir = -1;
        m_repeatTimer = 0.28f;
    } else if (rightDown) {
        selectOverlayIndex(activeSel() + 1, true, true);
        m_repeatDir = +1;
        m_repeatTimer = 0.28f;
    } else if ((m_repeatDir < 0 && leftHeld) || (m_repeatDir > 0 && rightHeld)) {
        m_repeatTimer -= dt;
        if (m_repeatTimer <= 0.f) {
            selectOverlayIndex(activeSel() + m_repeatDir, true, false);
            m_repeatTimer = 0.085f;
        }
    } else {
        m_repeatDir = 0;
    }

    // Touchscreen support on the arched carousel
    const auto& list = activeList();
    const int n = static_cast<int>(list.size());
    if (in.touchDown()) {
        m_touchOnArc = (in.touchY() >= 110.f && in.touchY() <= 645.f);
        m_touchDragging = false;
        m_touchStartScroll = activeScroll();
    } else if (in.isTouching() && m_touchOnArc && n > 1) {
        const float dx = in.touchDeltaX();
        if (std::abs(dx) > 14.f) m_touchDragging = true;
        if (m_touchDragging) {
            const float target = std::clamp(m_touchStartScroll - dx / 185.f, 0.f, static_cast<float>(n - 1));
            activeScroll() = target;
            const int nearest = std::clamp(static_cast<int>(std::lround(target)), 0, n - 1);
            if (nearest != activeSel()) {
                activeSel() = nearest;
                m_audio.play("arc_move");
                prefetchArt();
            }
            app().requestRedraw();
        }
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        if (!m_touchDragging) {
            if (QLaunchArcOverlay::hitTestClosePill(tx, ty)) {
                closeArcOverlay(true);
            } else if (QLaunchArcOverlay::hitTestTitlePill(tx, ty) && !list.empty()) {
                activateFocusedOverlayItem(false);
            } else {
                const int hit = QLaunchArcOverlay::hitTestArcItem(
                    tx, ty, n, activeScroll(), activeArtStyle(), m_overlayAnim, !m_overlayOpenTarget);
                if (hit >= 0) {
                    if (hit == activeSel()) activateFocusedOverlayItem(false);
                    else selectOverlayIndex(hit, true);
                }
            }
        }
        m_touchOnArc = false;
        m_touchDragging = false;
    }
}

void QLaunchModActivity::updateHomeBaseInput(float dt) {
    const auto& in = app().input();
    using B = nxui::Button;

    if (in.isDown(B::Plus)) {
        openQuickMenu(-1, true);
        return;
    }
    if (in.isDown(B::Minus)) {
        toggleDarkMode();
        return;
    }
    if (in.isDown(B::Y)) {
        openArcOverlay(OverlayCategory::Cartridges, true);
        return;
    }

    // Zone vertical movement (Profile <-> Games <-> Circular Actions)
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        if (m_homeFocusZone == HomeFocusZone::Actions) {
            m_homeFocusZone = m_homeTiles.empty() ? HomeFocusZone::Profile : HomeFocusZone::Games;
            m_audio.play("home_move");
        } else if (m_homeFocusZone == HomeFocusZone::Games) {
            m_homeFocusZone = HomeFocusZone::Profile;
            m_audio.play("btn_move");
        } else {
            m_audio.play("limit");
        }
        app().requestRedraw();
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        if (m_homeFocusZone == HomeFocusZone::Profile) {
            m_homeFocusZone = m_homeTiles.empty() ? HomeFocusZone::Actions : HomeFocusZone::Games;
            m_audio.play("home_move");
        } else if (m_homeFocusZone == HomeFocusZone::Games) {
            m_homeFocusZone = HomeFocusZone::Actions;
            m_audio.play("btn_move");
        } else {
            m_audio.play("limit");
        }
        app().requestRedraw();
    }

    // Horizontal navigation inside active zone
    const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

    auto stepHorizontal = [&](int dir, bool allowLimitSfx) {
        if (m_homeFocusZone == HomeFocusZone::Games && !m_homeTiles.empty()) {
            const int n = static_cast<int>(m_homeTiles.size());
            const int next = std::clamp(m_homeTileSel + dir, 0, n - 1);
            if (next != m_homeTileSel) {
                m_homeTileSel = next;
                m_audio.play("home_move");
                prefetchArt();
                app().requestRedraw();
            } else if (allowLimitSfx) {
                m_audio.play("limit");
            }
        } else if (m_homeFocusZone == HomeFocusZone::Actions) {
            const int next = std::clamp(m_homeActionSel + dir, 0, QLaunchHomeBackdrop::kActionCount - 1);
            if (next != m_homeActionSel) {
                m_homeActionSel = next;
                m_audio.play("btn_move");
                app().requestRedraw();
            } else if (allowLimitSfx) {
                m_audio.play("list_limit");
            }
        }
    };

    if (leftDown) {
        stepHorizontal(-1, true);
        m_repeatDir = -1;
        m_repeatTimer = 0.28f;
    } else if (rightDown) {
        stepHorizontal(+1, true);
        m_repeatDir = +1;
        m_repeatTimer = 0.28f;
    } else if ((m_repeatDir < 0 && leftHeld) || (m_repeatDir > 0 && rightHeld)) {
        m_repeatTimer -= dt;
        if (m_repeatTimer <= 0.f) {
            stepHorizontal(m_repeatDir, false);
            m_repeatTimer = 0.10f;
        }
    } else {
        m_repeatDir = 0;
    }

    if (in.isDown(B::X) && m_homeFocusZone == HomeFocusZone::Games && !m_homeTiles.empty()) {
        const auto& t = m_homeTiles[static_cast<std::size_t>(m_homeTileSel)];
        const std::uint64_t tid = t.game.isXci() ? t.game.xciTitleId : t.game.id;
        if (tid != 0 && isTitleRunning(tid)) {
            openConfirmCloseOnly(tid, t.game.name);
            return;
        }
    }

    if (in.isDown(B::A) && !isBusy() && m_actionCooldown <= 0.f) {
        if (m_homeFocusZone == HomeFocusZone::Profile) {
            openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
                m_selectedUid = uid;
                for (const auto& u : m_users) {
                    if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
                }
                saveSelectedUserPreference(uid);
                showToast("Perfil activo: " + m_selectedUserName);
            });
        } else if (m_homeFocusZone == HomeFocusZone::Games) {
            activateHomeTile(m_homeTileSel, in.isHeld(B::R));
        } else {
            activateHomeAction(m_homeActionSel);
        }
        return;
    }

    // Touch interactions on classic Switch HOME base
    if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        if (QLaunchHomeBackdrop::hitTestProfile(tx, ty)) {
            m_homeFocusZone = HomeFocusZone::Profile;
            openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
                m_selectedUid = uid;
                for (const auto& u : m_users) {
                    if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
                }
                saveSelectedUserPreference(uid);
            });
        } else if (hasMountedCartridge() && QLaunchHomeBackdrop::hitTestSlotCartridge(tx, ty)) {
            openArcOverlay(OverlayCategory::Cartridges, true);
        } else if (const int act = QLaunchHomeBackdrop::hitTestActionCircle(tx, ty); act >= 0) {
            m_homeFocusZone = HomeFocusZone::Actions;
            m_homeActionSel = act;
            activateHomeAction(act);
        } else if (const int tile = QLaunchHomeBackdrop::hitTestGameTile(
                       tx, ty, static_cast<int>(m_homeTiles.size()), m_homeTileScroll);
                   tile >= 0) {
            if (m_homeFocusZone == HomeFocusZone::Games && tile == m_homeTileSel) {
                activateHomeTile(tile, false);
            } else {
                m_homeFocusZone = HomeFocusZone::Games;
                m_homeTileSel = tile;
                m_audio.play("home_move");
                prefetchArt();
            }
        }
    }
}

void QLaunchModActivity::onUpdate(float dt) {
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
        if (std::filesystem::exists(kQLaunchModStarting, ec)) {
            ec.clear();
            std::filesystem::remove(kQLaunchModStarting, ec);
        }
    }
#endif

    if (m_asleep) return;

    const bool appSuspendedNow = (runningTitleId() != 0);

    // Serialize lightweight backdrop PNG icon reads AFTER m_usersJob finishes (never parallel on frame 0)
    if (!m_backdropIconsStarted && (m_usersLoaded || m_time > 0.35f) && !m_backdropIconsJob.valid()) {
        m_backdropIconsStarted = true;
        m_backdropIconsJob = std::async(std::launch::async, []() {
            pinWorkerCore();
            return QLaunchHomeBackdrop::readActionIconFiles();
        });
    }
    if (m_backdropIconsJob.valid() &&
        m_backdropIconsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto icons = m_backdropIconsJob.get();
        m_backdrop.uploadActionIcons(app().gpu(), app().renderer(), icons);
        app().requestRedraw();
    }

    const float audioDelay = appSuspendedNow ? 0.45f : 0.20f;
    if (!m_audioStarted && m_time > audioDelay) {
        m_audioStarted = true;
        // Load authentic Nintendo Switch HOME Menu SFX pack exclusively for qLaunch Mod
#ifdef SWITCHU_MENU
        m_audio.setSfxSearchDirs({
            "sdmc:/switch/SwitchU/sounds/qlaunchmod/sfx",
        });
#else
        m_audio.setSfxSearchDirs({
            "sdmc:/switch/SwitchU/sounds/qlaunchmod/sfx",
            "romfs:/sounds/qlaunchmod/sfx",
        });
#endif
        m_audio.setMusic(false, 0);
        m_audio.setSounds(m_uiSoundsEnabled, m_uiSoundVolume);
        m_audio.start();
    }
    if (!m_initialScansStarted && m_time > 0.30f) {
        m_initialScansStarted = true;
        startInitialScans();
    }

    if (m_audioStarted) m_audio.update();
    if (m_jinglesStarted && m_jingles.update(clampedDt, m_audio)) app().requestRedraw();
    if (m_jinglesStarted && m_initialScansStarted && !appSuspendedNow && m_overlayOpenTarget &&
        m_cartridgeSoundsEnabled && m_sysStatus.wifiConnected && !m_allCartridges.empty() && !isBusy()) {
        m_jingles.syncForCartridges(m_allCartridges, true, false);
    }

    if (m_actionCooldown > 0.f) m_actionCooldown = std::max(0.f, m_actionCooldown - clampedDt);
    if (m_toastTimer > 0.f) m_toastTimer = std::max(0.f, m_toastTimer - clampedDt);
    if (m_insertedBubbleTimer > 0.f) m_insertedBubbleTimer = std::max(0.f, m_insertedBubbleTimer - clampedDt);
    if (m_modalWarmupTimer > 0.f) m_modalWarmupTimer = std::max(0.f, m_modalWarmupTimer - clampedDt);
    if (m_pillCrossfade < 1.f) m_pillCrossfade = std::min(1.f, m_pillCrossfade + clampedDt * 5.2f);
    maintainFontCaches(false);

    // Advance smooth overlay open/close animation (only when insertion choreography is not driving it)
    if (!m_mountAnim.active()) {
        const float animTarget = m_overlayOpenTarget ? 1.f : 0.f;
        if (std::abs(m_overlayAnim - animTarget) > 0.0005f) {
            const float step = clampedDt / std::max(0.10f, m_overlayAnimDur);
            if (m_overlayAnim < animTarget) {
                m_overlayAnim = std::min(animTarget, m_overlayAnim + step);
            } else {
                m_overlayAnim = std::max(animTarget, m_overlayAnim - step);
            }
            app().requestRedraw();
        } else {
            m_overlayAnim = animTarget;
        }
    }

    // Smooth exponential scroll for arched carousel
    if (!m_touchDragging && !m_mountAnim.active()) {
        const float targetScroll = static_cast<float>(activeSel());
        const float k = 1.f - std::exp(-12.5f * clampedDt);
        activeScroll() += (targetScroll - activeScroll()) * k;
        if (std::abs(activeScroll() - targetScroll) < 0.001f) activeScroll() = targetScroll;
    }

    // Smooth horizontal scroll for base HOME row tiles
    {
        const int nTiles = static_cast<int>(m_homeTiles.size());
        const float maxScroll = static_cast<float>(std::max(0, nTiles - 4));
        const float desired = std::clamp(static_cast<float>(m_homeTileSel) - 1.f, 0.f, maxScroll);
        const float k = 1.f - std::exp(-11.f * clampedDt);
        m_homeTileScroll += (desired - m_homeTileScroll) * k;
        if (std::abs(m_homeTileScroll - desired) < 0.002f) m_homeTileScroll = desired;
    }

    // Pump async GPU texture uploads (up to 3 per frame for snappy cover reveal)
    if (m_artCache.pumpUploads(app().gpu(), app().renderer(), m_time, 3)) {
        app().requestRedraw();
    }

    // Update clock & system status periodically
    m_clockTimer += clampedDt;
    if (m_clockTimer >= 0.50f) {
        m_clockTimer = 0.f;
        updateLocalClock(true);
    }
    m_sysStatusTimer += clampedDt;
    if (m_sysStatusTimer >= 1.5f) {
        m_sysStatusTimer = 0.f;
        updateSystemStatus(true);
    }

    // Advance Nintendo Switch Close Software dialog animation
    if (m_closeDlgOpen) {
        if (m_closeDlgClosing) {
            const float dur = m_closeDlgConfirmPending ? 0.13f : 0.15f;
            m_closeDlgAnim = std::max(0.f, m_closeDlgAnim - clampedDt / dur);
            if (m_closeDlgAnim <= 0.001f) {
                m_closeDlgAnim = 0.f;
                m_closeDlgOpen = false;
                m_closeDlgClosing = false;
                const bool doConfirm = m_closeDlgConfirmPending;
                m_closeDlgConfirmPending = false;
                auto cb = std::move(m_closeDlgOnConfirm);
                m_closeDlgOnConfirm = nullptr;
                app().requestRedraw();
                if (doConfirm && cb) cb();
            }
        } else if (m_closeDlgAnim < 1.f) {
            m_closeDlgAnim = std::min(1.f, m_closeDlgAnim + clampedDt / 0.18f);
        }
    }

    // Advance user picker animation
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

    // Advance USB enter/exit animations
    for (auto it = m_usbEnterAnims.begin(); it != m_usbEnterAnims.end(); ) {
        it->second.elapsed += clampedDt;
        if (it->second.elapsed >= it->second.delay + it->second.duration) it = m_usbEnterAnims.erase(it);
        else ++it;
    }
    if (!m_usbExitingCarts.empty()) {
        for (auto& ex : m_usbExitingCarts) ex.elapsed += clampedDt;
        m_usbExitingCarts.erase(
            std::remove_if(m_usbExitingCarts.begin(), m_usbExitingCarts.end(),
                           [](const UsbExitAnim& e) { return e.elapsed >= e.delay + e.duration; }),
            m_usbExitingCarts.end());
    }

    // Poll async background jobs
    updateNextendoPolling();
    if (m_storageJob.valid() &&
        m_storageJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto sdOnly = m_storageJob.get();
        m_storageSummary.sdConnected = sdOnly.sdConnected;
        m_storageSummary.sdFreeBytes = sdOnly.sdFreeBytes;
        m_storageSummary.sdTotalBytes = sdOnly.sdTotalBytes;
        app().requestRedraw();
    }
    if (!m_usersLoaded && m_usersJob.valid() &&
        m_usersJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        ensureUsersLoaded();
        app().requestRedraw();
    }
    if (m_xciScanJob.valid() &&
        m_xciScanJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_xciScanJob.get();
        m_storageSummary = m_xci.summary();
        applyCartridgeListUpdate(m_xci.games(cards::XciFilter::All), m_hasUsbBaseline, true);
        m_hasUsbBaseline = true;
        if (m_xciScanWasForced) {
            m_artCache.invalidateStyle(xciflow::ArtStyle::Cartridge);
            m_artCache.invalidateStyle(xciflow::ArtStyle::SquareIcon);
        } else {
            m_artCache.invalidateFallbackCartridges();
        }
        rebuildFilteredInstalled();
        prefetchArt();
        if (m_cartridgeSoundsEnabled && m_sysStatus.wifiConnected && !m_allCartridges.empty()) {
            m_jingles.syncForCartridges(m_allCartridges, true, m_xciScanWasForced);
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
        prefetchArt();
        const cards::Game* mountedCart = findMountedCartridge();
        for (const std::uint64_t refreshedTid : loaded.refreshedIconIds) {
            for (const auto& g : m_lists[1]) {
                if (g.id == refreshedTid) {
                    m_artCache.requeueItem(g, xciflow::ArtStyle::SquareIcon);
                    break;
                }
            }
            if (mountedCart != nullptr &&
                (mountedCart->id == refreshedTid ||
                 (mountedCart->xciTitleId != 0 &&
                  (mountedCart->xciTitleId & ~0xFFFULL) == (refreshedTid & ~0xFFFULL)))) {
                m_artCache.requeueItem(*mountedCart, xciflow::ArtStyle::Cartridge);
            }
        }
        app().requestRedraw();
    }

    // Periodic USB hot-plug polling every 1.2s (paused while an app is minimized to avoid SD/exFAT contention)
    m_hotplugTimer += clampedDt;
    if (m_initialScansStarted && !appSuspendedNow && m_hotplugTimer >= 1.2f && !m_usbPollJob.valid() &&
        !m_xciScanJob.valid() && !isBusy()) {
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
            applyCartridgeListUpdate(m_xci.games(cards::XciFilter::All), true, true);
            m_artCache.invalidateFallbackCartridges();
            rebuildFilteredInstalled();
            prefetchArt();
            if (m_cartridgeSoundsEnabled && m_sysStatus.wifiConnected && !m_allCartridges.empty()) {
                m_jingles.syncForCartridges(m_allCartridges, true, false);
            }
            app().requestRedraw();
        }
    }

    // Poll XCI mount / eject jobs & advance top-right virtual slot eject/insert choreography
    if (m_opState == OpState::Mounting && m_mountJob.valid() &&
        m_mountJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_mountResult = m_mountJob.get();
        if (m_mountAnim.active()) {
            m_mountAnim.opResultReady = true;
            m_mountAnim.opSucceeded = m_mountResult.ok;
        } else {
            m_opState = OpState::Idle;
            m_actionCooldown = 0.22f;
            if (m_mountResult.ok) {
                m_audio.play("cart_insert");
                rebuildOverlayCartridgeList(false);
                rebuildFilteredInstalled();
                m_artCache.invalidateFallbackCartridges();
                prefetchArt();
                m_homeFocusZone = HomeFocusZone::Games;
                m_homeTileSel = 0;
                closeArcOverlay(false);
                showToast("Cartucho montado • Listo para jugar", false, 2.4f);
            } else {
                m_audio.play("error");
                showToast(m_mountResult.status.empty() ? "Error al montar el cartucho XCI" : m_mountResult.status, true, 3.2f);
            }
        }
        app().requestRedraw();
    }

    if (m_opState == OpState::Ejecting && m_ejectJob.valid() &&
        m_ejectJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_ejectResultStatus = m_ejectJob.get();
        const bool ejectOk = !hasMountedCartridge();
        if (m_mountAnim.active()) {
            m_mountAnim.opResultReady = true;
            m_mountAnim.opSucceeded = ejectOk;
        } else {
            m_opState = OpState::Idle;
            m_actionCooldown = 0.20f;
            rebuildOverlayCartridgeList(false);
            rebuildFilteredInstalled();
            prefetchArt();
            const std::string nextPath = std::move(m_pendingMountPath);
            m_pendingMountPath.clear();
            if (!ejectOk) {
                m_audio.play("error");
                showToast(m_ejectResultStatus.empty() ? "No se pudo expulsar el cartucho" : m_ejectResultStatus, true, 3.0f);
            } else if (!nextPath.empty()) {
                for (const auto& g : m_lists[0]) {
                    if (strcasecmp(g.xciPath.c_str(), nextPath.c_str()) == 0) {
                        beginMount(g);
                        break;
                    }
                }
            } else {
                showToast("Cartucho expulsado", false, 2.0f);
            }
        }
        app().requestRedraw();
    }

    if (m_mountAnim.active()) {
        const bool wasEjectOnly = m_mountAnim.isEjectOnly();
        const bool keptOverlayOpen = m_mountAnim.keepsOverlayOpen();
        const MountAnimStepEvents ev = mount_anim::step(m_mountAnim, clampedDt);
        if (ev.enteredEjectSlide) {
            m_audio.play("cart_eject");
        }
        if (ev.enteredInsertSlide) {
            m_audio.play("cart_insert_start");
        }
        if (ev.enteredInsertImpact) {
            m_audio.play("cart_insert");
            m_insertedBubbleTimer = kInsertedBubbleDur;
            rebuildOverlayCartridgeList(false);
            rebuildFilteredInstalled();
            m_artCache.invalidateFallbackCartridges();
            prefetchArt();
            m_homeFocusZone = HomeFocusZone::Games;
            m_homeTileSel = 0;
            m_homeTileScroll = 0.f;
            m_overlayOpenTarget = false;
            m_overlayAnim = 0.f;
        }
        if (ev.enteredErrorRevert) {
            m_audio.play("error");
        }
        if (ev.finishedSuccess) {
            m_opState = OpState::Idle;
            m_actionCooldown = 0.20f;
            if (wasEjectOnly) {
                rebuildOverlayCartridgeList(/*preserveFocus=*/keptOverlayOpen);
                if (keptOverlayOpen) {
                    m_scroll[0] = static_cast<float>(m_sel[0]);
                    m_overlayOpenTarget = true;
                    m_overlayAnim = 1.f;
                } else {
                    m_overlayOpenTarget = false;
                    m_overlayAnim = 0.f;
                }
                rebuildFilteredInstalled();
                prefetchArt();
                const std::string nextPath = std::move(m_pendingMountPath);
                m_pendingMountPath.clear();
                if (!nextPath.empty()) {
                    for (const auto& g : m_lists[0]) {
                        if (strcasecmp(g.xciPath.c_str(), nextPath.c_str()) == 0) {
                            beginMount(g);
                            break;
                        }
                    }
                } else if (!keptOverlayOpen) {
                    showToast("Cartucho expulsado", false, 2.0f);
                }
            } else {
                // Insert completed: cartridge stays persistently half-inserted in top-right slot
                // while the floating "Cartucho insertado" bubble fades out smoothly on HOME.
                m_overlayOpenTarget = false;
                m_overlayAnim = 0.f;
            }
        } else if (ev.finishedError) {
            m_opState = OpState::Idle;
            m_actionCooldown = 0.20f;
            m_pendingMountPath.clear();
            m_insertedBubbleTimer = 0.f;
            m_overlayOpenTarget = keptOverlayOpen;
            m_overlayAnim = keptOverlayOpen ? 1.f : 0.f;
            rebuildOverlayCartridgeList(keptOverlayOpen);
            if (keptOverlayOpen) {
                m_scroll[0] = static_cast<float>(m_sel[0]);
            }
            rebuildFilteredInstalled();
            if (wasEjectOnly) {
                showToast(m_ejectResultStatus.empty() ? "No se pudo expulsar el cartucho" : m_ejectResultStatus, true, 3.0f);
            } else {
                showToast(m_mountResult.status.empty() ? "Error al montar el cartucho XCI" : m_mountResult.status, true, 3.2f);
            }
        }
        app().requestRedraw();
    }

    // Advance authentic Switch HOME launch transition (bounce -> origin expansion -> black sweep -> handoff)
    if (m_launchAnim.active()) {
        const LaunchAnimStepEvents lev = launch_anim::step(m_launchAnim, clampedDt);
        if (lev.triggerHandoff) {
            executeLaunchHandoff();
        } else if (lev.safetyTimeout) {
            m_opState = OpState::Idle;
            m_nextendoStop.store(false, std::memory_order_relaxed);
        }
        app().requestRedraw();
        return;
    }

    // Authentic Nintendo Switch System Settings & Power Menu overlays take priority when open
    if (m_qSettings.isActive()) {
        m_qSettings.update(clampedDt, app().input());
        return;
    }
    if (m_powerMenu.isActive()) {
        m_powerMenu.update(clampedDt, app().input());
        return;
    }

    if (m_userPickerOpen) {
        updateUserPickerInput();
        return;
    }
    if (m_closeDlgOpen) {
        updateCloseDialogInput();
        return;
    }
    if (m_modalOpen) {
        updateModalInput();
        return;
    }

    // Block all overlay/HOME navigation & close input while the mount/insertion choreography runs
    if (m_mountAnim.active()) {
        return;
    }

    if (m_overlayOpenTarget) {
        updateArcOverlayInput(clampedDt);
    } else {
        updateHomeBaseInput(clampedDt);
    }
}

void QLaunchModActivity::drawToast(nxui::Renderer& r) {
    if (m_toastTimer <= 0.f || m_toastMsg.empty()) return;
    const float alpha = std::clamp(m_toastTimer * 2.5f, 0.f, 1.f);
    constexpr float sc = 0.88f;
    const nxui::Vec2 sz = m_subFont.measure(m_toastMsg);
    const float w = std::min(880.f, sz.x * sc + 44.f);
    const float h = 40.f;
    const nxui::Rect pill{640.f - w * 0.5f, 118.f, w, h};
    const nxui::Color bg = m_toastError
        ? nxui::Color(0.76f, 0.14f, 0.18f, 0.92f * alpha)
        : nxui::Color(0.11f, 0.13f, 0.17f, 0.90f * alpha);
    r.drawRoundedRect(pill, bg, 20.f);
    r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.25f * alpha), 20.f, 1.2f);
    r.drawText(m_toastMsg, {640.f - sz.x * sc * 0.5f, pill.y + (h - sz.y * sc) * 0.5f},
               &m_subFont, nxui::Color(1.f, 1.f, 1.f, alpha), sc);
}

void QLaunchModActivity::drawUserPicker(nxui::Renderer& r) {
    if (!m_userPickerOpen || m_users.empty()) return;
    const float t = arc::clamp01(m_userPickerAnim);
    const float ease = m_userPickerClosing ? (t * t) : arc::easeOutCubic(t);
    if (ease <= 0.005f) return;

    const float modalScale = 0.92f + 0.08f * ease;
    const float yShift = (1.f - ease) * 14.f;
    auto sx = [&](float x) { return 640.f + (x - 640.f) * modalScale; };
    auto sy = [&](float y) { return 360.f + (y - 360.f) * modalScale + yShift; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * modalScale, rc.height * modalScale};
    };

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.76f * ease));

    const int n = static_cast<int>(m_users.size());
    constexpr float kAv = 132.f;
    constexpr float kGap = 30.f;
    const int cols = std::min(n, 4);
    const int rows = (n + cols - 1) / cols;
    const float gridW = cols * kAv + (cols - 1) * kGap;
    const float rowStride = kAv + 56.f;
    const float boxW = std::max(560.f, gridW + 96.f);
    const float boxH = 152.f + rows * rowStride + 46.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect boxScaled = sRect({boxX, boxY, boxW, boxH});
    r.drawRoundedRect(boxScaled, nxui::Color(0.11f, 0.12f, 0.15f, 0.98f * ease), 24.f * modalScale);
    r.drawRoundedRectOutline(boxScaled, nxui::Color(0.36f, 0.44f, 0.56f, 0.70f * ease), 24.f * modalScale, 1.6f);

    const std::string title = "Selecciona un usuario";
    const float titleSc = 0.85f * modalScale;
    const nxui::Vec2 tsz = m_titleFont.measure(title);
    r.drawText(title, {sx(640.f) - tsz.x * titleSc * 0.5f, sy(boxY + 26.f)},
               &m_titleFont, nxui::Color(0.96f, 0.97f, 1.f, ease), titleSc);

    if (!m_userPickerSubtitle.empty()) {
        std::string sub = m_userPickerSubtitle;
        if (sub.size() > 44) sub = sub.substr(0, 42) + "..";
        const float subSc = 0.88f * modalScale;
        const nxui::Vec2 ssz = m_subFont.measure(sub);
        r.drawText(sub, {sx(640.f) - ssz.x * subSc * 0.5f, sy(boxY + 66.f)},
                   &m_subFont, nxui::Color(0.64f, 0.70f, 0.80f, 0.94f * ease), subSc);
    }

    for (int i = 0; i < n; ++i) {
        const auto& u = m_users[static_cast<std::size_t>(i)];
        const bool sel = (i == m_userPickerSel);
        const int row = i / cols;
        const int col = i % cols;
        const int rowCount = std::min(cols, n - row * cols);
        const float rowW = rowCount * kAv + (rowCount - 1) * kGap;
        const float cx = (1280.f - rowW) * 0.5f + col * (kAv + kGap) + kAv * 0.5f;
        const float cy = boxY + 130.f + row * rowStride + kAv * 0.5f;
        const float sz = sel ? (kAv * 1.07f) : kAv;
        const nxui::Rect avScaled = sRect({cx - sz * 0.5f, cy - sz * 0.5f, sz, sz});

        if (u.avatarTex && u.avatarTex->valid()) {
            r.drawTextureRounded(u.avatarTex.get(), avScaled, 20.f * modalScale,
                                 nxui::Color(1.f, 1.f, 1.f, (sel ? 1.f : 0.86f) * ease));
        } else {
            r.drawRoundedRect(avScaled, nxui::Color(0.18f, 0.21f, 0.27f, ease), 20.f * modalScale);
        }
        r.drawRoundedRectOutline(avScaled,
                                 sel ? nxui::Color(0.32f, 0.84f, 1.f, ease)
                                     : nxui::Color(0.40f, 0.44f, 0.52f, 0.55f * ease),
                                 20.f * modalScale, sel ? 3.5f : 1.5f);

        std::string uname = u.name.empty() ? "Usuario" : u.name;
        if (uname.size() > 14) uname = uname.substr(0, 12) + "..";
        const float nSc = (sel ? 0.90f : 0.84f) * modalScale;
        const nxui::Vec2 nsz = m_subFont.measure(uname);
        r.drawText(uname, {sx(cx) - nsz.x * nSc * 0.5f, sy(cy + sz * 0.5f + 12.f)},
                   &m_subFont, nxui::Color(0.96f, 0.98f, 1.f, (sel ? 1.f : 0.78f) * ease), nSc);
    }
}

void QLaunchModActivity::drawModal(nxui::Renderer& r) {
    if (!m_modalOpen || m_modalItems.empty()) return;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.72f));

    const int n = static_cast<int>(m_modalItems.size());
    const float boxW = 540.f;
    const float rowH = std::min(50.f, 540.f / static_cast<float>(std::max(1, n)));
    const float boxH = 82.f + n * rowH + 14.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect box{boxX, boxY, boxW, boxH};
    r.drawRoundedRect(box, nxui::Color(0.11f, 0.12f, 0.15f, 0.98f), 20.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.34f, 0.40f, 0.50f, 0.72f), 20.f, 1.6f);

    const nxui::Vec2 tsz = m_menuFont.measure(m_modalTitle);
    r.drawText(m_modalTitle, {boxX + (boxW - tsz.x) * 0.5f, boxY + 22.f},
               &m_menuFont, nxui::Color(0.96f, 0.97f, 1.f, 1.f), 1.f);
    r.drawRect({boxX + 24.f, boxY + 60.f, boxW - 48.f, 1.f}, nxui::Color(0.30f, 0.34f, 0.40f, 0.45f));

    for (int i = 0; i < n; ++i) {
        const bool sel = (i == m_modalSel);
        const auto& opt = m_modalItems[static_cast<std::size_t>(i)];
        const nxui::Rect row{boxX + 20.f, boxY + 72.f + i * rowH, boxW - 40.f, rowH - 8.f};
        if (sel) {
            const nxui::Color fill = opt.danger
                ? nxui::Color(0.75f, 0.16f, 0.20f, 0.94f)
                : nxui::Color(0.06f, 0.48f, 0.92f, 0.95f);
            r.drawRoundedRect(row, fill, 12.f);
            r.drawRoundedRectOutline(row, nxui::Color(0.56f, 0.88f, 1.f, 0.85f), 12.f, 1.6f);
        } else {
            r.drawRoundedRect(row, nxui::Color(0.16f, 0.18f, 0.22f, 0.68f), 12.f);
        }

        const nxui::Color col = sel ? nxui::Color::white()
            : (opt.danger ? nxui::Color(1.f, 0.62f, 0.62f, 0.98f)
                          : nxui::Color(0.94f, 0.96f, 1.f, 0.98f));
        constexpr float labelSc = 0.86f;
        const nxui::Vec2 lsz = m_menuFont.measure(opt.label);
        r.drawText(opt.label, {row.x + 20.f, row.y + (row.height - lsz.y * labelSc) * 0.5f},
                   &m_menuFont, col, labelSc);

        if (opt.isToggle) {
            constexpr float kSwW = 46.f, kSwH = 24.f, kSwR = 12.f;
            const float swX = row.right() - 18.f - kSwW;
            const float swY = row.y + (row.height - kSwH) * 0.5f;
            const nxui::Color trackBg = opt.toggleOn
                ? nxui::Color(0.18f, 0.82f, 0.60f, 0.98f)
                : nxui::Color(0.24f, 0.27f, 0.33f, 0.95f);
            r.drawRoundedRect({swX, swY, kSwW, kSwH}, trackBg, kSwR);
            const float knobCx = opt.toggleOn ? (swX + kSwW - kSwR) : (swX + kSwR);
            r.drawCircle({knobCx, swY + kSwR}, 8.5f, nxui::Color::white(), 18);
        }
    }
}

void QLaunchModActivity::onRender(nxui::Renderer& r) {
    if (m_asleep) return;

    const LaunchAnimFrame launchFrame = launch_anim::evaluate(m_launchAnim);
    if (launchFrame.active && launchFrame.fullyBlack) {
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 1.f));
        return;
    }

    const MountAnimFrame mountFrame = mount_anim::evaluate(m_mountAnim);
    const cards::Game* mountedCart = findMountedCartridge();
    const float bubbleAlpha = insertedBubbleAlpha();

    // 1. Classic Nintendo Switch HOME Menu Base Layer (always live underneath!)
    QLaunchHomeBackdrop::DrawParams bg{};
    bg.darkMode = m_darkMode;
    bg.nowSec = m_time;
    bg.overlayAnim = mountFrame.active ? mountFrame.overlayChromeAlpha : m_overlayAnim;
    bg.focusZone = m_homeFocusZone;
    bg.focusedTile = m_homeTileSel;
    bg.tileScroll = m_homeTileScroll;
    bg.focusedAction = m_homeActionSel;
    bg.mountedTitleId = m_xci.mountedTitleId();
    bg.runningTitleId = runningTitleId();
    bg.userAvatar = activeUserAvatarTex();
    bg.userName = m_selectedUserName;
    bg.hour24 = m_hour24;
    bg.minute = m_minute;
    bg.sysStatus = m_sysStatus;
    bg.showBaseControlHints = !mountFrame.active && !launchFrame.active;
    bg.suppressBaseFocus = (mountFrame.active && m_mountAnim.phase != MountAnimPhase::InsertImpact) || launchFrame.active;
    bg.focusedTileIsRunning = (!mountFrame.active && !launchFrame.active &&
                               m_homeFocusZone == HomeFocusZone::Games &&
                               m_homeTileSel >= 0 &&
                               m_homeTileSel < static_cast<int>(m_homeTiles.size()) &&
                               m_homeTiles[static_cast<std::size_t>(m_homeTileSel)].isRunning);
    bg.showPersistentSlot = (!mountFrame.active && hasMountedCartridge() && mountedCart != nullptr);
    bg.mountedCartArtId = mountedCart ? mountedCart->id : 0;
    bg.mountedCartName = mountedCart ? mountedCart->name : std::string();
    bg.insertedBubbleAlpha = (m_overlayAnim <= 0.05f && !launchFrame.active) ? bubbleAlpha : 0.f;
    bg.hiddenTileIndex = launchFrame.active ? m_launchAnim.hiddenTileIndex : -1;
    m_backdrop.draw(r, m_homeTiles, m_artCache, &m_titleFont, &m_subFont, &m_badgeFont, bg);

    // 2. Animated Minimalist Arched Cartridge Overlay (or 4-Stage Mount & Insertion Choreography)
    if (m_overlayAnim > 0.002f || mountFrame.active) {
        const auto& list = activeList();
        std::vector<float> enterProgress;
        std::vector<QLaunchArcOverlay::ExitingItem> exitingItems;

        if (!mountFrame.active && m_category == OverlayCategory::Cartridges) {
            if (!m_usbEnterAnims.empty() && !list.empty()) {
                enterProgress.assign(list.size(), 1.f);
                for (std::size_t i = 0; i < list.size(); ++i) {
                    if (!list[i].xciIsUsb || list[i].xciPath.empty()) continue;
                    const auto it = m_usbEnterAnims.find(toLowerAscii(list[i].xciPath));
                    if (it != m_usbEnterAnims.end()) {
                        const float p = (it->second.elapsed - it->second.delay) /
                                        std::max(0.01f, it->second.duration);
                        enterProgress[i] = arc::clamp01(p);
                    }
                }
            }
            if (!m_usbExitingCarts.empty()) {
                exitingItems.reserve(m_usbExitingCarts.size());
                for (const auto& ex : m_usbExitingCarts) {
                    const float p = (ex.elapsed - ex.delay) / std::max(0.01f, ex.duration);
                    exitingItems.push_back({ex.id, ex.relD, arc::clamp01(p)});
                }
            }
        }

        QLaunchArcOverlay::DrawParams op{};
        op.category = m_category;
        op.artStyle = activeArtStyle();
        op.scroll = activeScroll();
        op.focusIndex = activeSel();
        op.mountedIndex = (m_category == OverlayCategory::Cartridges) ? findMountedCartridgeIndex() : -1;
        op.runningIndex = findRunningIndexIn(list);
        op.isMounting = (m_opState == OpState::Mounting);
        op.isEjecting = (m_opState == OpState::Ejecting);
        op.darkMode = m_darkMode;
        op.overlayAnim = m_overlayAnim;
        op.isClosing = !m_overlayOpenTarget;
        op.nowSec = m_time;
        op.pillCrossfade = m_pillCrossfade;
        op.enterProgress = enterProgress.empty() ? nullptr : &enterProgress;
        op.exitingItems = exitingItems.empty() ? nullptr : &exitingItems;
        op.nextendoPlayers = (m_nextendoEnabled && !m_nextendoPlayers.empty()) ? &m_nextendoPlayers : nullptr;
        op.mountAnim = mountFrame.active ? &mountFrame : nullptr;
        op.mountTargetIndex = m_mountAnim.targetIndex;
        op.mountTargetId = m_mountAnim.targetGameId;
        op.mountTargetName = m_mountTargetName;
        op.ejectTargetId = m_mountAnim.ejectGameId;
        op.ejectInsertIdx = m_mountAnim.ejectInsertIdx;
        op.ejectShiftLeft = m_mountAnim.ejectShiftLeft;
        op.hasMountedCartridge = hasMountedCartridge();
        op.insertedBubbleAlpha = (m_mountAnim.phase == MountAnimPhase::InsertImpact) ? bubbleAlpha : 0.f;

        m_arcOverlay.draw(r, list, m_artCache, &m_titleFont, &m_subFont, &m_badgeFont, op);
    }

    // 3. Authentic Switch Settings, Power Menu, Notifications, Modals, Close Software Dialog, User Picker
    if (m_qSettings.isActive()) {
        m_qSettings.render(r, &m_titleFont, &m_subFont, &m_badgeFont, &m_menuFont, m_time);
    }
    drawToast(r);
    m_jingles.drawDownloadHud(r, &m_badgeFont, &m_subFont, m_time, 1.f);
    drawModal(r);
    if (m_powerMenu.isActive()) {
        QLaunchPowerMenu::StatusInfo ps{};
        ps.hour24 = m_hour24;
        ps.minute = m_minute;
        ps.sys = m_sysStatus;
        m_powerMenu.render(r, &m_titleFont, &m_subFont, &m_badgeFont, &m_menuFont, ps, m_time);
    }
    drawCloseDialog(r);
    drawUserPicker(r);

    // 4. Fullscreen Switch HOME launch transition (rendered above everything as menu sweeps to black)
    if (launchFrame.active) {
        drawLaunchTransition(r);
    }
}

} // namespace qlaunchmod
