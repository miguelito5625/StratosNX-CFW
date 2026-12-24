#include "VitaHomeActivity.hpp"
#include "InstalledAppsFilter.hpp"
#include "Settings.hpp"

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
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <strings.h>
#include <unordered_set>

namespace psvita {
namespace {

constexpr const char* kFrontendFile  = "sdmc:/config/SwitchU/frontend.txt";
constexpr const char* kStateFile     = "sdmc:/config/SwitchU/psvita_state.json";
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

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

} // namespace

VitaHomeActivity::VitaHomeActivity(std::uint64_t suspendedId, bool appRunning,
                                   bool atBoot, bool fromApplet)
    : m_startSuspended(suspendedId),
      m_startRunning(appRunning),
      m_atBoot(atBoot),
      m_fromApplet(fromApplet) {}

bool VitaHomeActivity::onCreate() {
#ifdef __SWITCH__
    const std::uint64_t tStart = armGetSystemTick();
#endif

#ifdef SWITCHU_MENU
    pdmqryInitialize();
    m_launcher.init({
        [this]() { m_audio.play("cancel"); },
        [this]() { app().requestExit(); },
        [this]() {
            saveViewState();
            cards::flushWrites();
            return R_SUCCEEDED(fsdevCommitDevice("sdmc"));
        },
    });
    m_launcher.setStartupStatus(m_startSuspended, m_startRunning);
#endif

    // Bounded GPU image cache for safe applet memory on FW 23.0.1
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

    updateOperationMode();
    m_artCache.initSharedTextures(app().gpu(), app().renderer());

    // Instant cached catalog load (zero synchronous USB I/O on UI thread)
    m_xci.init();
    m_xciGames = m_xci.loadQuickList(cards::XciFilter::All);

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
        m_skipAutoXciScan = (!m_atBoot && !m_xciGames.empty());
    } else {
        m_storageSummary = hasStorageCache ? cachedStorage : m_xci.summary();
        m_skipAutoXciScan = false;
    }

    updateLocalClock();
    updateSystemStatus();
    m_statusBar.seedStorage(m_storageSummary);
    startStorageRefresh();

    std::vector<cards::Game> cachedGames, cachedHb;
    if (cards::loadLists(cachedGames, cachedHb)) {
        m_rawInstalledGames = std::move(cachedGames);
        m_nroApps = xciflow::filterAppletNroApps(cachedHb);
        if (!m_atBoot && !m_rawInstalledGames.empty()) {
            m_skipAutoInstalledRefresh = true;
        }
    }

    loadViewState();
    loadNextendoDiskCache();
    m_wasWifiConnected = m_sysStatus.wifiConnected;
    m_waveBg.setPalette(m_wavePaletteIdx, true);
    rebuildAllLists(/*preserveFocus=*/false);

    // If returning from a running game, ensure it is focused cleanly
    if (!m_atBoot && m_startRunning && m_startSuspended != 0) {
        const int runIdx = findRunningIndexIn(activeList());
        if (runIdx >= 0) {
            activeSel() = runIdx;
            activePageScroll() = static_cast<float>(VitaBubbleGrid::pageOf(runIdx));
        }
    }

    m_artCache.start(&m_xci, fontBold);
    m_artCache.prefetch(activeList(), activeSel(), 18);

    if (const cards::Game* cur = focusedItem()) {
        m_bubbleGrid.notifySelectionChanged(cur->id);
    }

    m_usersJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        return cards::listUsers();
    });

    m_introAlpha = m_atBoot ? 0.f : 0.75f;
    app().requestRedraw();

#ifdef SWITCHU_MENU
    const float ms = static_cast<float>(armTicksToNs(armGetSystemTick() - tStart)) / 1e6f;
    DebugLog::log("[psvita] onCreate ready in %.1f ms (atBoot=%d juegos=%zu apps=%zu homebrews=%zu tv=%d)",
                  ms, m_atBoot ? 1 : 0, m_xciGames.size(),
                  m_installedApps.size(), m_nroApps.size(), m_isTvMode ? 1 : 0);
#endif
    return true;
}

void VitaHomeActivity::onDestroy() {
    m_nextendoStop.store(true, std::memory_order_relaxed);
    saveViewState();
    m_dialog.reset();
    m_settings.reset();
    if (bluetooth::IsDiscovering()) bluetooth::StopDiscovery();
    bluetooth::Finalize();
    m_artCache.stop();

    if (m_mountJob.valid()) m_mountJob.wait();
    if (m_ejectJob.valid()) m_ejectJob.wait();
    if (m_xciScanJob.valid()) m_xciScanJob.wait();
    if (m_listsJob.valid()) m_listsJob.wait();
    if (m_storageJob.valid()) m_storageJob.wait();
    if (m_usersJob.valid()) m_usersJob.wait();
    if (m_usbPollJob.valid()) m_usbPollJob.wait();
    if (m_nextendoGridJob.valid()) m_nextendoGridJob.wait();
    if (m_nextendoLiveJob.valid()) m_nextendoLiveJob.wait();

    if (m_netStarted) {
        cards::stopNetwork();
        m_netStarted = false;
    }

    m_users.clear();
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
        std::filesystem::remove(kPsVitaStarting, ec);
    }
    switchu::menu::smi_cmd::menuClosing();
    pdmqryExit();
#endif
}

nxui::Widget* VitaHomeActivity::focusRoot() {
    if (m_dialog && m_dialog->isActive()) return m_dialog.get();
    if (m_settings && m_settings->isActive()) return m_settings.get();
    return nullptr;
}

bool VitaHomeActivity::wantsFullRate() const {
    return !m_asleep;
}

void VitaHomeActivity::updateOperationMode() {
#ifdef __SWITCH__
    m_isTvMode = (appletGetOperationMode() == AppletOperationMode_Console);
#else
    m_isTvMode = false;
#endif
}

void VitaHomeActivity::loadViewState() {
    try {
        std::ifstream in(kStateFile);
        if (!in) return;
        const auto j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return;
        const int cat = std::clamp(j.value("category", 0), 0, kCatCount - 1);
        m_category = static_cast<VitaCategory>(cat);
        m_wavePaletteIdx = std::clamp(j.value("palette", 0), 0, VitaWaveBackground::kPaletteCount - 1);
        m_musicEnabled = j.value("music", true);
        m_nextendoEnabled = j.value("nextendo", true);
        if (j.contains("sel") && j["sel"].is_array()) {
            for (int i = 0; i < kCatCount && i < static_cast<int>(j["sel"].size()); ++i) {
                m_sel[static_cast<std::size_t>(i)] = std::max(0, j["sel"][static_cast<std::size_t>(i)].get<int>());
            }
        }
    } catch (...) {}
}

void VitaHomeActivity::saveViewState() const {
    try {
        nlohmann::json j = {
            {"category", static_cast<int>(m_category)},
            {"palette", m_wavePaletteIdx},
            {"music", m_musicEnabled},
            {"nextendo", m_nextendoEnabled},
            {"sel", {m_sel[0], m_sel[1], m_sel[2]}},
        };
        cards::writeLater(kStateFile, j.dump());
    } catch (...) {}
}

const cards::Game* VitaHomeActivity::focusedItem() const {
    const auto& list = activeList();
    if (list.empty()) return nullptr;
    const int idx = std::clamp(activeSel(), 0, static_cast<int>(list.size()) - 1);
    return &list[static_cast<std::size_t>(idx)];
}

void VitaHomeActivity::applyXciListUpdate(std::vector<cards::Game> newList,
                                          bool animateUsbDelta,
                                          bool preserveFocus) {
    // 1. Deduplicate incoming XCI entries by normalized xciPath (prevents duplicates on repeated USB plug/unplug)
    std::vector<cards::Game> dedup;
    dedup.reserve(newList.size());
    std::unordered_set<std::string> seenPaths;
    seenPaths.reserve(newList.size());
    for (auto& g : newList) {
        const std::string key = toLowerAscii(g.xciPath);
        if (!key.empty()) {
            if (!seenPaths.insert(key).second) continue;
        }
        dedup.push_back(std::move(g));
    }

    const std::vector<cards::Game> oldList = m_xciGames;

    std::unordered_set<std::string> oldUsbPaths;
    std::unordered_set<std::string> newUsbPaths;
    oldUsbPaths.reserve(oldList.size());
    newUsbPaths.reserve(dedup.size());
    for (const auto& g : oldList) {
        if (g.xciIsUsb && !g.xciPath.empty()) oldUsbPaths.insert(toLowerAscii(g.xciPath));
    }
    for (const auto& g : dedup) {
        if (g.xciIsUsb && !g.xciPath.empty()) newUsbPaths.insert(toLowerAscii(g.xciPath));
    }

    // Seed RNG cleanly for randomized sequential appearance/disappearance order
#ifdef __SWITCH__
    std::mt19937 rng(static_cast<std::uint32_t>(armGetSystemTick() ^ 0xA511E9B3ULL));
#else
    std::mt19937 rng(static_cast<std::uint32_t>(std::time(nullptr)));
#endif

    // 2. USB DISCONNECTED: identify USB-only bubbles that disappeared, shuffle randomly, stagger Zoom-Out
    if (animateUsbDelta) {
        std::vector<VitaBubbleGrid::UsbExitBubble> removedBatch;
        for (int i = 0; i < static_cast<int>(oldList.size()); ++i) {
            const auto& g = oldList[static_cast<std::size_t>(i)];
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            if (newUsbPaths.find(key) == newUsbPaths.end()) {
                m_usbEnterAnims.erase(key); // cancel any pending enter animation for this path
                VitaBubbleGrid::UsbExitBubble ex;
                ex.pathKey = key;
                ex.id = g.id;
                ex.name = g.name;
                ex.pageIdx = VitaBubbleGrid::pageOf(i);
                ex.slotIdx = VitaBubbleGrid::slotOf(i);
                ex.duration = 0.28f;
                removedBatch.push_back(std::move(ex));
            }
        }
        if (!removedBatch.empty()) {
            std::shuffle(removedBatch.begin(), removedBatch.end(), rng);
            // Keep exiting list bounded and deduplicated
            for (std::size_t rank = 0; rank < removedBatch.size(); ++rank) {
                const std::string& k = removedBatch[rank].pathKey;
                m_usbExitingBubbles.erase(
                    std::remove_if(m_usbExitingBubbles.begin(), m_usbExitingBubbles.end(),
                                   [&](const VitaBubbleGrid::UsbExitBubble& e) { return e.pathKey == k; }),
                    m_usbExitingBubbles.end());
                removedBatch[rank].delay = static_cast<float>(rank) * 0.075f;
                m_usbExitingBubbles.push_back(std::move(removedBatch[rank]));
            }
        }
    }

    // 3. USB CONNECTED: identify newly added USB-only bubbles, shuffle randomly, stagger Zoom-In
    if (animateUsbDelta) {
        std::vector<std::string> addedKeys;
        for (const auto& g : dedup) {
            if (!g.xciIsUsb || g.xciPath.empty()) continue;
            const std::string key = toLowerAscii(g.xciPath);
            // If this USB file was mid-exit from a rapid unplug/replug, cancel its exit cleanly!
            m_usbExitingBubbles.erase(
                std::remove_if(m_usbExitingBubbles.begin(), m_usbExitingBubbles.end(),
                               [&](const VitaBubbleGrid::UsbExitBubble& e) { return e.pathKey == key; }),
                m_usbExitingBubbles.end());
            if (oldUsbPaths.find(key) == oldUsbPaths.end()) {
                addedKeys.push_back(key);
            }
        }
        if (!addedKeys.empty()) {
            std::shuffle(addedKeys.begin(), addedKeys.end(), rng);
            for (std::size_t rank = 0; rank < addedKeys.size(); ++rank) {
                m_usbEnterAnims[addedKeys[rank]] = UsbEnterAnim{
                    static_cast<float>(rank) * 0.085f, // sequential staggered delay
                    0.f,
                    0.34f,
                    false,
                };
            }
        }
    }

    m_xciGames = std::move(dedup);
    rebuildAllLists(preserveFocus);
}

void VitaHomeActivity::rebuildAllLists(bool preserveFocus) {
    std::array<std::uint64_t, kCatCount> prevIds{};
    if (preserveFocus) {
        for (int c = 0; c < kCatCount; ++c) {
            const auto& lst = m_lists[static_cast<std::size_t>(c)];
            if (!lst.empty()) {
                const int s = std::clamp(m_sel[static_cast<std::size_t>(c)], 0, static_cast<int>(lst.size()) - 1);
                prevIds[static_cast<std::size_t>(c)] = lst[static_cast<std::size_t>(s)].id;
            }
        }
    }

    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    m_installedApps = xciflow::filterInstalledApps(m_rawInstalledGames, mountedTid, m_xciGames);

    // Exact 3 top categories:
    //   0: Juegos (XCI SD + USB)
    //   1: Apps (installed HOS apps & forwarders)
    //   2: Homebrews (standalone .nro apps)
    m_lists[0] = m_xciGames;
    m_lists[1] = m_installedApps;
    m_lists[2] = m_nroApps;

    for (int c = 0; c < kCatCount; ++c) {
        auto& lst = m_lists[static_cast<std::size_t>(c)];
        if (lst.empty()) {
            m_sel[static_cast<std::size_t>(c)] = 0;
            m_pageScroll[static_cast<std::size_t>(c)] = 0.f;
            continue;
        }
        int newSel = std::clamp(m_sel[static_cast<std::size_t>(c)], 0, static_cast<int>(lst.size()) - 1);
        if (preserveFocus && prevIds[static_cast<std::size_t>(c)] != 0) {
            for (std::size_t i = 0; i < lst.size(); ++i) {
                if (lst[i].id == prevIds[static_cast<std::size_t>(c)]) {
                    newSel = static_cast<int>(i);
                    break;
                }
            }
        }
        m_sel[static_cast<std::size_t>(c)] = newSel;
        const float targetPage = static_cast<float>(VitaBubbleGrid::pageOf(newSel));
        if (!preserveFocus || std::abs(m_pageScroll[static_cast<std::size_t>(c)] - targetPage) > 1.5f) {
            m_pageScroll[static_cast<std::size_t>(c)] = targetPage;
        }
    }
}

void VitaHomeActivity::switchCategory(int delta) {
    if (isBusy()) return;
    const int next = (static_cast<int>(m_category) + delta + kCatCount) % kCatCount;
    setCategory(static_cast<VitaCategory>(next));
}

void VitaHomeActivity::setCategory(VitaCategory cat) {
    if (cat == m_category || isBusy()) return;
    m_category = cat;
    m_preferredX = 0.f;
    m_audio.play("page");
    m_artCache.prefetch(activeList(), activeSel(), 18);
    app().requestRedraw();
}

void VitaHomeActivity::selectIndex(int idx, bool playSfx, bool pageChangedSfx) {
    const auto& list = activeList();
    if (list.empty()) return;
    const int clamped = std::clamp(idx, 0, static_cast<int>(list.size()) - 1);
    if (clamped == activeSel()) return;
    const int oldPage = VitaBubbleGrid::pageOf(activeSel());
    activeSel() = clamped;
    const int newPage = VitaBubbleGrid::pageOf(clamped);
    m_bubbleGrid.notifySelectionChanged(list[static_cast<std::size_t>(clamped)].id);
    if (playSfx) {
        m_audio.play((pageChangedSfx || newPage != oldPage) ? "page" : "move");
    }
    m_artCache.prefetch(list, clamped, 18);
    app().requestRedraw();
}

void VitaHomeActivity::jumpPage(int delta) {
    const auto& list = activeList();
    if (list.empty()) return;
    const int pages = VitaBubbleGrid::totalPages(static_cast<int>(list.size()));
    const int curPage = VitaBubbleGrid::pageOf(activeSel());
    const int nextPage = std::clamp(curPage + delta, 0, pages - 1);
    if (nextPage == curPage) return;
    const int slot = VitaBubbleGrid::slotOf(activeSel());
    const int target = std::min(static_cast<int>(list.size()) - 1, nextPage * VitaBubbleGrid::kPerPage + slot);
    m_preferredX = VitaBubbleGrid::slotCenter(VitaBubbleGrid::slotOf(target), m_isTvMode).x;
    selectIndex(target, true, true);
}

void VitaHomeActivity::activateBubble(const cards::Game& g, bool titleOverride) {
    if (isBusy() || m_actionCooldown > 0.f || m_liveArea.isOpen()) return;

    // Strict R+A Title Override bypasses LiveArea immediately so R stays held for Atmosphère loader
    if (titleOverride && !g.isXci() && g.path.empty()) {
        launchInstalledApp(g, /*titleOverride=*/true);
        return;
    }

    // Compute exact current screen position & radius of the selected bubble for 1:1 continuous 3D transition!
    nxui::Vec2 originCenter{640.f, 362.f};
    float originRadius = VitaBubbleGrid::kRestRadius * 1.135f;
    m_bubbleGrid.queryBubblePose(activeSel(), g.id, activePageScroll(), m_edgeBounceY,
                                 m_time, m_isTvMode, originCenter, originRadius);

    const bool mounted = g.isXci() && m_xci.isMounted(g);
    const std::uint64_t checkTid = g.isXci() ? g.xciTitleId : g.id;
    const bool running = (checkTid != 0 && g.path.empty()) && isTitleRunning(checkTid);
    m_liveArea.open(g, mounted, running, m_selectedUserName, originCenter, originRadius);
    m_liveArea.syncNextendo(buildLiveAreaNextendoStatus(g));
    if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
        const std::uint64_t nxTid = cards::nextendoTitleId(g);
        if (nxTid != 0) {
            const float staleAge = (m_nextendoLiveLastTid == nxTid && m_nextendoLiveLastUpdateTime > -900.f)
                ? (m_time - m_nextendoLiveLastUpdateTime)
                : (m_time - m_nextendoLastUpdateTime);
            m_nextendoNextLivePollAt = (!m_nextendoHasData || staleAge > 25.f)
                ? (m_time + 0.40f)
                : (m_time + 30.f);
        }
    }
    m_audio.play("peel_open");
    app().requestRedraw();
}

bool VitaHomeActivity::hasMountedCartridge() const {
    return !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0;
}

int VitaHomeActivity::findMountedIndexIn(const std::vector<cards::Game>& list) const {
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].isXci() && m_xci.isMounted(list[i])) return static_cast<int>(i);
    }
    return -1;
}

int VitaHomeActivity::findRunningIndexIn(const std::vector<cards::Game>& list) const {
    if (runningTitleId() == 0) return -1;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& g = list[i];
        if (!g.path.empty() || isSystemBubbleId(g.id)) continue;
        const std::uint64_t tid = g.isXci() ? g.xciTitleId : g.id;
        if (tid != 0 && isTitleRunning(tid)) return static_cast<int>(i);
    }
    return -1;
}

void VitaHomeActivity::startInitialScans() {
    if (!m_skipAutoXciScan) startXciScan(false);
    if (!m_skipAutoInstalledRefresh) startInstalledRefresh();
}

void VitaHomeActivity::startXciScan(bool forceRefresh) {
    if (m_xciScanJob.valid()) return;
    m_xciScanWasForced = forceRefresh;
    m_xciScanJob = std::async(std::launch::async, [this, forceRefresh]() {
        pinWorkerCore();
        m_xci.rescan(forceRefresh);
    });
}

void VitaHomeActivity::startInstalledRefresh() {
    if (m_listsJob.valid()) return;
    m_listsJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        LoadedLists out;
        out.rawGames = cards::listGames();
        out.nroApps = xciflow::filterAppletNroApps(cards::listHomebrew());
        cards::saveLists(out.rawGames, out.nroApps);
        enrichInstalledAndNroMetadata(out.rawGames, out.nroApps);
        return out;
    });
}

void VitaHomeActivity::startStorageRefresh() {
    if (m_storageJob.valid() || m_xciScanJob.valid()) return;
    const cards::XciStorageSummary base = m_storageSummary;
    m_storageJob = std::async(std::launch::async, [base]() {
        pinWorkerCore();
        cards::XciStorageSummary next = base;
        cards::XciManager::refreshSdStorageOnly(next);
        return next;
    });
}

void VitaHomeActivity::loadNextendoDiskCache() {
    std::map<std::uint64_t, int> cached;
    std::uint64_t savedEpoch = 0;
    if (!cards::loadNextendoCache(cached, savedEpoch) || cached.empty()) {
        m_nextendoNextGridPollAt = m_atBoot ? 6.0f : 3.5f;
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
    if (age <= 900ULL) { // accept cached counts up to 15 min old for immediate display
        m_nextendoPlayers = std::move(cached);
        m_nextendoHasData = true;
        m_nextendoLastUpdateTime = m_time - static_cast<float>(age);
        m_nextendoNextGridPollAt = (age < 120ULL)
            ? std::max(8.0f, 150.f - static_cast<float>(age))
            : (m_atBoot ? 6.0f : 3.5f);
    } else {
        m_nextendoNextGridPollAt = m_atBoot ? 6.0f : 3.5f;
    }
}

bool VitaHomeActivity::ensureNextendoNetworkReady() {
    std::lock_guard<std::mutex> lk(m_netMu);
    if (m_netStarted) return true;
    m_netStarted = cards::startNetwork();
    return m_netStarted;
}

void VitaHomeActivity::startNextendoGridPoll() {
    if (m_nextendoGridJob.valid() || m_nextendoLiveJob.valid() || m_nextendoStop.load(std::memory_order_relaxed)) {
        return;
    }
    m_nextendoGridJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        NextendoBatchResult res;
        if (!m_nextendoStop.load(std::memory_order_relaxed) && ensureNextendoNetworkReady()) {
            res.ok = cards::nextendoOnline(res.counts, &m_nextendoStop);
        }
        cards::threadDone();
        return res;
    });
}

void VitaHomeActivity::startNextendoLivePoll(std::uint64_t titleId) {
    if (titleId == 0 || m_nextendoGridJob.valid() || m_nextendoLiveJob.valid()
        || m_nextendoStop.load(std::memory_order_relaxed)) {
        return;
    }
    m_nextendoLiveJob = std::async(std::launch::async, [this, titleId]() {
        pinWorkerCore();
        NextendoSingleResult res;
        res.titleId = titleId;
        if (!m_nextendoStop.load(std::memory_order_relaxed) && ensureNextendoNetworkReady()) {
            res.ok = cards::nextendoOnlineForTitle(titleId, res.players, res.supported, &m_nextendoStop);
        }
        cards::threadDone();
        return res;
    });
}

void VitaHomeActivity::updateNextendoPolling() {
    if (m_nextendoGridJob.valid() &&
        m_nextendoGridJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        NextendoBatchResult res = m_nextendoGridJob.get();
        if (res.ok) {
            m_nextendoPlayers = std::move(res.counts);
            m_nextendoHasData = true;
            m_nextendoLastUpdateTime = m_time;
            if (m_liveArea.isOpen()) {
                const std::uint64_t openTid = cards::nextendoTitleId(m_liveArea.game());
                if (openTid != 0) {
                    m_nextendoLiveLastTid = openTid;
                    m_nextendoLiveLastUpdateTime = m_time;
                }
            }
            cards::saveNextendoCache(m_nextendoPlayers);
            m_nextendoNextGridPollAt = m_time + 150.f;
        } else {
            m_nextendoNextGridPollAt = m_time + 45.f;
        }
    }

    if (m_nextendoLiveJob.valid() &&
        m_nextendoLiveJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const NextendoSingleResult res = m_nextendoLiveJob.get();
        if (res.ok && res.titleId != 0) {
            if (res.supported && res.players >= 0) {
                const std::uint64_t base = res.titleId & ~0xFFFULL;
                bool updatedExisting = false;
                for (auto& [k, v] : m_nextendoPlayers) {
                    if (k == res.titleId || (k & ~0xFFFULL) == base) {
                        v = res.players;
                        updatedExisting = true;
                    }
                }
                if (!updatedExisting) m_nextendoPlayers[res.titleId] = res.players;
                m_nextendoHasData = true;
                cards::saveNextendoCache(m_nextendoPlayers);
            }
            m_nextendoLiveLastTid = res.titleId;
            m_nextendoLiveLastUpdateTime = m_time;
            m_nextendoNextLivePollAt = m_time + 30.f;
        } else {
            m_nextendoNextLivePollAt = m_time + 20.f;
        }
    }

    if (m_sysStatus.wifiConnected && !m_wasWifiConnected) {
        if (!m_nextendoHasData) m_nextendoNextGridPollAt = std::min(m_nextendoNextGridPollAt, m_time + 2.5f);
        if (m_liveArea.isOpen()) m_nextendoNextLivePollAt = std::min(m_nextendoNextLivePollAt, m_time + 1.5f);
    }
    m_wasWifiConnected = m_sysStatus.wifiConnected;

    if (!m_nextendoEnabled || m_asleep || !m_sysStatus.wifiConnected || isBusy()
        || m_nextendoStop.load(std::memory_order_relaxed)
        || m_nextendoGridJob.valid() || m_nextendoLiveJob.valid()) {
        return;
    }

    if (m_liveArea.isOpen() && !m_liveArea.isClosing()) {
        const std::uint64_t tid = cards::nextendoTitleId(m_liveArea.game());
        if (tid != 0 && m_time >= m_nextendoNextLivePollAt) {
            startNextendoLivePoll(tid);
        }
    } else if (m_time >= m_nextendoNextGridPollAt) {
        startNextendoGridPoll();
    }
}

VitaLiveAreaCard::NextendoStatus VitaHomeActivity::buildLiveAreaNextendoStatus(const cards::Game& g) const {
    VitaLiveAreaCard::NextendoStatus st{};
    st.enabled = m_nextendoEnabled;
    st.wifiConnected = m_sysStatus.wifiConnected;
    st.fetching = m_nextendoGridJob.valid() || m_nextendoLiveJob.valid();
    st.hasData = m_nextendoHasData;
    const std::uint64_t tid = cards::nextendoTitleId(g);
    if (tid != 0) {
        int count = -1;
        if (cards::findNextendoPlayers(m_nextendoPlayers, tid, count)) {
            st.supported = true;
            st.players = count;
        }
        float refTime = m_nextendoLastUpdateTime;
        if (m_nextendoLiveLastTid == tid && m_nextendoLiveLastUpdateTime > refTime) {
            refTime = m_nextendoLiveLastUpdateTime;
        }
        if (refTime > -900.f) {
            st.updatedAgoSec = std::max(0.f, m_time - refTime);
        }
    }
    return st;
}

void VitaHomeActivity::updateLocalClock() {
    int hour24 = 0, minute = 0;
    bool ok = false;
#ifdef __SWITCH__
    u64 posixTs = 0;
    TimeCalendarTime cal{};
    if ((R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posixTs)) ||
         R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &posixTs))) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(posixTs, &cal, nullptr))) {
        hour24 = static_cast<int>(cal.hour);
        minute = static_cast<int>(cal.minute);
        ok = true;
    }
#endif
    if (!ok) {
        const std::time_t now = std::time(nullptr);
        std::tm lt{};
        if (localtime_r(&now, &lt)) {
            hour24 = lt.tm_hour;
            minute = lt.tm_min;
            ok = true;
        }
    }
    if (!ok) return;
    const bool isPm = (hour24 >= 12);
    int hour12 = hour24 % 12;
    if (hour12 == 0) hour12 = 12;
    m_clock.hour12 = hour12;
    m_clock.minute = minute;
    m_clock.isPm = isPm;
    m_clock.valid = true;
}

void VitaHomeActivity::updateSystemStatus() {
    VitaStatusBar::SystemStatus next{};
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
    m_sysStatus = next;
}

void VitaHomeActivity::beginMount(const cards::Game& g) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    if (!g.xciValid) {
        showToast("Archivo XCI invalido o danado", true);
        return;
    }
    if (hasMountedCartridge() && !m_xci.isMounted(g)) {
        beginEject(g.xciPath);
        return;
    }

    m_opState = OpState::Mounting;
    m_audio.play("select");
    const std::string path = g.xciPath;
    const std::uint64_t tid = g.xciTitleId;
    const std::uint64_t pid = g.xciPackageId;
    m_mountJob = std::async(std::launch::async, [this, path, tid, pid]() {
        pinWorkerCore();
        return m_xci.mount(path, {}, tid, pid);
    });
}

void VitaHomeActivity::beginEject(const std::string& thenMountPath) {
    if (isBusy() || m_actionCooldown > 0.f) return;
    const std::uint64_t running = runningTitleId();
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
        openConfirmClose(running, thenMountPath.empty() ? "desmontar el cartucho" : "cambiar de cartucho",
                         [this, thenMountPath]() { beginEject(thenMountPath); });
        return;
    }

    m_opState = OpState::Ejecting;
    m_pendingMountPath = thenMountPath;
    m_audio.play("cancel");
    m_ejectJob = std::async(std::launch::async, [this]() {
        pinWorkerCore();
        return m_xci.unmount();
    });
}

void VitaHomeActivity::launchMountedCartridge(const cards::Game& g) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) {
        showToast("Cartucho montado, pero sin Title ID valido", true);
        return;
    }
#ifdef SWITCHU_MENU
    if (isTitleRunning(tid)) {
        m_opState = OpState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_audio.play("launch");
        m_audio.fadeOut(180);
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
    showToast("Cartucho montado. Pulsa HOME para iniciarlo.", false);
#endif
}

void VitaHomeActivity::launchMountedCartridgeWithUser(const cards::Game& g, AccountUid uid) {
    const std::uint64_t tid = g.xciTitleId ? g.xciTitleId : m_xci.mountedTitleId();
    if (!tid) return;
#ifdef SWITCHU_MENU
    m_opState = OpState::Launching;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_audio.play("launch");
    m_audio.fadeOut(180);
    saveViewState();
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(tid, uid)) {
        m_opState = OpState::Idle;
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo iniciar el cartucho montado", true);
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)uid;
#endif
}

void VitaHomeActivity::launchInstalledApp(const cards::Game& g, bool titleOverride) {
    if (g.id == 0) return;
#ifdef SWITCHU_MENU
    if (isTitleRunning(g.id) && !titleOverride) {
        m_opState = OpState::Launching;
        m_nextendoStop.store(true, std::memory_order_relaxed);
        m_audio.play("launch");
        m_audio.fadeOut(180);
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
    if (R_SUCCEEDED(rc)) app().requestExit();
    else showToast("No se pudo abrir la aplicacion", true);
#endif
}

void VitaHomeActivity::launchInstalledAppWithUser(const cards::Game& g, AccountUid uid, bool /*titleOverride*/) {
#ifdef SWITCHU_MENU
    m_opState = OpState::Launching;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_audio.play("launch");
    m_audio.fadeOut(180);
    saveViewState();
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(g.id, uid)) {
        m_opState = OpState::Idle;
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo abrir la aplicacion", true);
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)g; (void)uid;
#endif
}

void VitaHomeActivity::launchAppletNro(const cards::Game& g) {
    if (g.path.empty()) return;
    m_nextendoStop.store(true, std::memory_order_relaxed);
    m_audio.play("launch");
    m_audio.fadeOut(160);
    saveViewState();
#ifdef SWITCHU_MENU
    if (!m_launcher.launchNroApplet(g.path)) {
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo abrir el NRO en modo applet", true);
    }
#else
    std::string args = "\"" + g.path + "\"";
    if (R_SUCCEEDED(envSetNextLoad(g.path.c_str(), args.c_str()))) app().requestExit();
    else {
        m_nextendoStop.store(false, std::memory_order_relaxed);
        showToast("No se pudo cargar el NRO", true);
    }
#endif
}

VitaHomeActivity::TitleUserPolicy VitaHomeActivity::queryTitleUserPolicy(std::uint64_t titleId) const {
    TitleUserPolicy policy{};
    if (titleId == 0) {
        policy.account = 0; policy.option = 0; policy.known = true;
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

void VitaHomeActivity::resolveUserAndLaunch(std::uint64_t titleId, const std::string& displayName,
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
    if (R_SUCCEEDED(accountTrySelectUserWithoutInteraction(&silentUid, policy.account == 2)) &&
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

void VitaHomeActivity::initDefaultUserFast() {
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

void VitaHomeActivity::ensureUsersLoaded() {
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
}

void VitaHomeActivity::ensureUserAvatarTextures() {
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

AccountUid VitaHomeActivity::defaultUserUid() const {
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

void VitaHomeActivity::saveSelectedUserPreference(AccountUid uid) const {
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

void VitaHomeActivity::openUserPicker(const std::string& subtitle, std::function<void(AccountUid)> onPicked) {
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
        if (sameUid(m_users[i].uid, m_selectedUid)) { m_userPickerSel = static_cast<int>(i); break; }
    }
    m_userPickerOpen = true;
    m_userPickerClosing = false;
    m_userPickerConfirmPending = false;
    m_userPickerAnim = 0.f;
    m_audio.play("peel_open");
}

void VitaHomeActivity::closeUserPicker() {
    if (!m_userPickerOpen || m_userPickerClosing) return;
    m_userPickerClosing = true;
    m_userPickerConfirmPending = false;
    m_audio.play("cancel");
}

void VitaHomeActivity::confirmUserPickerSelection(int idx) {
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
}

void VitaHomeActivity::handleLiveAreaAction(VitaLiveAreaCard::Action action) {
    if (action == VitaLiveAreaCard::Action::None) return;
    if (action == VitaLiveAreaCard::Action::Back || action == VitaLiveAreaCard::Action::BackPeel) {
        if (!m_liveArea.isInteractive()) return;
        m_liveArea.beginClose(action == VitaLiveAreaCard::Action::BackPeel);
        m_audio.play("peel_close");
        return;
    }

    const cards::Game g = m_liveArea.game();
    const bool mounted = g.isXci() && m_xci.isMounted(g);
    const std::uint64_t tid = g.isXci() ? g.xciTitleId : g.id;
    const bool running = (tid != 0 && g.path.empty()) && isTitleRunning(tid);

    if (action == VitaLiveAreaCard::Action::Primary) {
        if (g.isXci()) {
            if (mounted) {
                launchMountedCartridge(g);
            } else {
                beginMount(g);
            }
        } else if (!g.path.empty()) {
            m_liveArea.closeImmediate();
            launchAppletNro(g);
        } else {
            launchInstalledApp(g, /*titleOverride=*/false);
        }
    } else if (action == VitaLiveAreaCard::Action::Secondary) {
        if (running) {
            openConfirmCloseOnly(tid, g.name);
        } else if (g.isXci() && mounted) {
            beginEject();
        }
    } else if (action == VitaLiveAreaCard::Action::TitleOverride) {
        if (!g.isXci() && g.path.empty()) {
            launchInstalledApp(g, /*titleOverride=*/true);
        }
    } else if (action == VitaLiveAreaCard::Action::PickProfile) {
        openUserPicker("Perfil para " + g.name, [this](AccountUid uid) {
            m_selectedUid = uid;
            for (const auto& u : m_users) {
                if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
            }
            saveSelectedUserPreference(uid);
            showToast("Perfil activo: " + m_selectedUserName);
        });
    } else if (action == VitaLiveAreaCard::Action::Rescan) {
        startXciScan(true);
        startInstalledRefresh();
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextLivePollAt = m_time + 0.1f;
            m_nextendoNextGridPollAt = m_time + 0.1f;
        }
        m_audio.play("select");
        showToast("Actualizando datos LiveArea...");
    } else if (action == VitaLiveAreaCard::Action::OpenSettings) {
        openConsoleSettings();
    }
}

void VitaHomeActivity::updateLiveAreaInput() {
    if (m_liveArea.isClosing() || isBusy()) return;
    auto& in = app().input();
    using B = nxui::Button;

    if (in.isDown(B::B)) {
        handleLiveAreaAction(VitaLiveAreaCard::Action::Back);
        return;
    }
    if (in.isDown(B::Plus) || in.isDown(B::Minus)) {
        openQuickMenu();
        return;
    }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) {
        if (m_liveArea.navigate(-1, 0)) m_audio.play("move");
    } else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) {
        if (m_liveArea.navigate(+1, 0)) m_audio.play("move");
    } else if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        if (m_liveArea.navigate(0, -1)) m_audio.play("move");
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        if (m_liveArea.navigate(0, +1)) m_audio.play("move");
    } else if (in.isDown(B::A)) {
        handleLiveAreaAction(m_liveArea.activateSelected());
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        if (m_statusBar.hitTestNotifOrb(tx, ty)) {
            openQuickMenu();
            return;
        }
        const auto act = m_liveArea.hitTestTouch(tx, ty);
        if (act != VitaLiveAreaCard::Action::None) {
            handleLiveAreaAction(act);
        }
    }
}

void VitaHomeActivity::showToast(const std::string& msg, bool isError, float durationSec) {
    m_toastMsg = msg;
    m_toastError = isError;
    m_toastTimer = durationSec;
}

void VitaHomeActivity::saveFrontendAndPromptReboot(const char* styleId, const char* displayName) {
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
        showToast("Tema guardado. Reinicia para aplicarlo.");
    }, false});
    m_overlaySel = 0;
    m_overlayOpen = true;
}

void VitaHomeActivity::openThemeSwitchMenu() {
    m_overlayTitle = "Cambiar Tema HOME";
    m_overlayItems.clear();
    m_overlayItems.push_back({"qLaunch Mod (Overlay)", [this]() {
        saveFrontendAndPromptReboot("qlaunchmod", "qLaunch Mod");
    }, false});
    m_overlayItems.push_back({"XCIFlow (Carrusel 3D)", [this]() {
        saveFrontendAndPromptReboot("xciflow", "XCIFlow");
    }, false});
    m_overlayItems.push_back({"CardsNX (Tarjetas)", [this]() {
        saveFrontendAndPromptReboot("cards", "CardsNX");
    }, false});
    m_overlayItems.push_back({"HomeNX (Clasico)", [this]() {
        saveFrontendAndPromptReboot("homenx", "HomeNX");
    }, false});
    m_overlayItems.push_back({"Abrir NXToggle", [this]() {
        closeOverlay();
        cards::Game toggle;
        toggle.path = kNxToggleNro;
        toggle.name = "NXToggle";
        launchAppletNro(toggle);
    }, false});
    m_overlayItems.push_back({"Volver", [this]() { closeOverlay(); }, false});
    m_overlaySel = 0;
    m_overlayOpen = true;
    m_audio.play("peel_open");
}

void VitaHomeActivity::openQuickMenu() {
    m_overlayTitle = "PS Vita LiveArea";
    m_overlayItems.clear();

    const std::string waveLabel = std::string("Fondo de ondas: ") + VitaWaveBackground::paletteName(m_wavePaletteIdx);
    m_overlayItems.push_back({waveLabel, [this]() {
        m_wavePaletteIdx = (m_wavePaletteIdx + 1) % VitaWaveBackground::kPaletteCount;
        m_waveBg.setPalette(m_wavePaletteIdx, false);
        saveViewState();
        m_audio.play("select");
        openQuickMenu(); // refresh label live
    }, false});

    const std::string musicLabel = std::string("Musica ambiental PS Vita: ") + (m_musicEnabled ? "SI" : "NO");
    m_overlayItems.push_back({musicLabel, [this]() {
        m_musicEnabled = !m_musicEnabled;
        m_audio.setMusicEnabled(m_musicEnabled, 36);
        saveViewState();
        m_audio.play("select");
        openQuickMenu();
    }, false});

    const std::string nxLabel = std::string("Jugadores Nextendo: ") + (m_nextendoEnabled ? "SI" : "NO");
    m_overlayItems.push_back({nxLabel, [this]() {
        m_nextendoEnabled = !m_nextendoEnabled;
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextGridPollAt = m_time + 0.3f;
            m_nextendoNextLivePollAt = m_time + 0.3f;
        }
        saveViewState();
        m_audio.play("select");
        openQuickMenu();
    }, false});

    const std::string profLabel = m_selectedUserName.empty()
        ? std::string("Cambiar perfil de usuario")
        : ("Perfil: " + m_selectedUserName);
    m_overlayItems.push_back({profLabel, [this]() {
        closeOverlay();
        openUserPicker("Perfil predeterminado", [this](AccountUid uid) {
            m_selectedUid = uid;
            for (const auto& u : m_users) {
                if (sameUid(u.uid, uid)) { m_selectedUserName = u.name; break; }
            }
            saveSelectedUserPreference(uid);
            showToast("Perfil activo: " + m_selectedUserName);
        });
    }, false});

    m_overlayItems.push_back({"Re-escanear XCI y aplicaciones", [this]() {
        closeOverlay();
        startXciScan(true);
        startInstalledRefresh();
        showToast("Escaneando cartuchos y aplicaciones...");
    }, false});

    if (hasMountedCartridge()) {
        m_overlayItems.push_back({"Desmontar cartucho XCI actual", [this]() {
            closeOverlay();
            beginEject();
        }, false});
    }

    m_overlayItems.push_back({"Ajustes de la consola", [this]() {
        closeOverlay();
        openConsoleSettings();
    }, false});

    m_overlayItems.push_back({"Sincronizar controles", [this]() {
        closeOverlay();
        launchControllerSync();
    }, false});

    m_overlayItems.push_back({"Cambiar tema HOME...", [this]() {
        openThemeSwitchMenu();
    }, false});

#ifdef SWITCHU_MENU
    m_overlayItems.push_back({"Suspender consola", [this]() {
        closeOverlay();
        m_launcher.enterSleep();
    }, false});
    m_overlayItems.push_back({"Reiniciar consola", [this]() {
        closeOverlay();
        m_launcher.reboot();
    }, false});
    m_overlayItems.push_back({"Apagar consola", [this]() {
        closeOverlay();
        m_launcher.shutdown();
    }, true});
#endif

    m_overlaySel = std::clamp(m_overlaySel, 0, static_cast<int>(m_overlayItems.size()) - 1);
    if (!m_overlayOpen) {
        m_overlayOpen = true;
        m_audio.play("peel_open");
    }
}

void VitaHomeActivity::openConfirmClose(std::uint64_t /*runningTid*/, const std::string& nextName,
                                        std::function<void()> onClosed) {
    m_overlayTitle = "Hay una aplicacion abierta";
    m_overlayItems.clear();
    m_overlayItems.push_back({"Cerrar juego actual y " + nextName, [this, cb = std::move(onClosed)]() {
        closeOverlay();
        m_pendingAfterClose = cb;
#ifdef SWITCHU_MENU
        m_launcher.terminateApplication();
#endif
        showToast("Cerrando aplicacion actual...");
    }, true});
    m_overlayItems.push_back({"Cancelar", [this]() { closeOverlay(); }, false});
    m_overlaySel = 0;
    m_overlayOpen = true;
    m_audio.play("peel_open");
}

void VitaHomeActivity::openConfirmCloseOnly(std::uint64_t /*runningTid*/, const std::string& appName) {
    std::string shortName = appName.empty() ? std::string("esta aplicacion") : appName;
    if (shortName.size() > 26) shortName = shortName.substr(0, 24) + "...";
    m_overlayTitle = "Cerrar " + shortName + "?";
    m_overlayItems.clear();
    m_overlayItems.push_back({"Cerrar aplicacion", [this, shortName]() {
        closeOverlay();
        m_liveArea.closeImmediate();
        m_pendingAfterClose = nullptr;
#ifdef SWITCHU_MENU
        m_launcher.terminateApplication();
#endif
        showToast("Cerrando " + shortName + "...");
    }, true});
    m_overlayItems.push_back({"Cancelar", [this]() { closeOverlay(); }, false});
    m_overlaySel = 0;
    m_overlayOpen = true;
    m_audio.play("peel_open");
}

void VitaHomeActivity::closeOverlay() {
    m_overlayOpen = false;
    m_overlayItems.clear();
    m_audio.play("cancel");
}

void VitaHomeActivity::launchControllerSync() {
    saveViewState();
    cards::flushWrites();
#ifdef SWITCHU_MENU
    m_launcher.launchControllerPairing();
#else
    m_audio.pause();
    m_launcher.launchControllerPairing();
    m_audio.resume();
#endif
}

void VitaHomeActivity::ensureConsoleSettings() {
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
        m_dialog->onNavigateSfx([this]() { m_audio.play("move"); });
        m_dialog->onActivateSfx([this]() { m_audio.play("select"); });
        m_dialog->onCloseSfx([this]() { m_audio.play("cancel"); });
    }
    if (m_settings) return;

    m_settings = std::make_shared<SettingsScreen>();
    m_settings->setFont(&m_menuFont);
    m_settings->setSmallFont(&m_subFont);
    m_settings->setTheme(&m_settingsTheme);
    m_settings->setUiLanguageOverride("auto");
    m_settings->setClockUse12HourState(true);

    m_settings->onNavigateSfx([this]() { m_audio.play("move"); });
    m_settings->onActivateSfx([this]() { m_audio.play("select"); });
    m_settings->onCloseSfx([this]() { m_audio.play("cancel"); });
    m_settings->onToggleSfx([this](bool on) { m_audio.play(on ? "select" : "cancel"); });
    m_settings->onSliderSfx([this](bool) { m_audio.play("move"); });
    m_settings->onClosed([this]() { app().requestRedraw(); });

    m_settings->onUiLanguageChange([this](const std::string& tag) {
        if (tag.empty() || tag == "auto") nxui::I18n::instance().setLanguageAuto();
        else nxui::I18n::instance().setLanguage(tag);
        if (m_settings) {
            m_settings->setUiLanguageOverride(tag.empty() ? "auto" : tag);
            m_settings->refreshTranslations();
        }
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
        m_launcher.launchControllerRemapping();
    });
    m_settings->onFindControllers([this]() { m_launcher.findControllers(); });
    m_settings->onRescanApps([this]() {
        startXciScan(true);
        startInstalledRefresh();
        showToast("Escaneando cartuchos y aplicaciones...");
    });
#ifdef SWITCHU_MENU
    m_settings->onSleepRequest([this]() { if (m_settings) m_settings->hide(); m_launcher.enterSleep(); });
    m_settings->onShutdownRequest([this]() { if (m_settings) m_settings->hide(); m_launcher.shutdown(); });
    m_settings->onRebootRequest([this]() { if (m_settings) m_settings->hide(); m_launcher.reboot(); });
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
                if (m_settings && m_settings->isActive()) focusManager().setFocus(m_settings.get());
            }, true});
        }
        m_dialog->show(title, msg, std::move(dlgButtons), 0, [this]() {
            if (m_settings && m_settings->isActive()) focusManager().setFocus(m_settings.get());
        });
        focusManager().setFocus(m_dialog.get());
    });
    m_settings->onDateTimeEditorRequest(
        [this](const TabbedOverlayScreen::DateTimeEditorValue& initial,
               TabbedOverlayScreen::DateTimeCommitCb onCommit) {
            if (!m_dialog) return;
            OverlayDialog::DateTimeValue dv;
            dv.year = initial.year; dv.month = initial.month; dv.day = initial.day;
            dv.hour = initial.hour; dv.minute = initial.minute;
            m_dialog->showDateTimeEditor(
                dv,
                [this, onCommit = std::move(onCommit)](const OverlayDialog::DateTimeValue& v) mutable {
                    TabbedOverlayScreen::DateTimeEditorValue c;
                    c.year = v.year; c.month = v.month; c.day = v.day;
                    c.hour = v.hour; c.minute = v.minute;
                    const bool saved = !onCommit || onCommit(c);
                    if (saved) {
                        updateLocalClock();
                        if (m_settings && m_settings->isActive()) focusManager().setFocus(m_settings.get());
                    }
                    return saved;
                },
                [this]() {
                    if (m_settings && m_settings->isActive()) focusManager().setFocus(m_settings.get());
                });
            focusManager().setFocus(m_dialog.get());
        });
}

void VitaHomeActivity::openConsoleSettings() {
    ensureConsoleSettings();
    if (!m_settings) return;
    m_settings->show();
    focusManager().setFocus(m_settings.get());
    m_audio.play("peel_open");
}

std::uint64_t VitaHomeActivity::runningTitleId() const {
#ifdef SWITCHU_MENU
    return m_launcher.isAppRunning() ? m_launcher.suspendedTitleId() : 0;
#else
    return 0;
#endif
}

bool VitaHomeActivity::isTitleRunning(std::uint64_t tid) const {
    const std::uint64_t open = runningTitleId();
    return open != 0 && tid != 0 && (open & ~0xFFFULL) == (tid & ~0xFFFULL);
}

void VitaHomeActivity::handleHomeButton() {
    if (m_dialog && m_dialog->isActive()) { m_dialog->hide(); return; }
    if (m_settings && m_settings->isActive()) { m_settings->hide(); return; }
    if (m_userPickerOpen) { closeUserPicker(); return; }
    if (m_overlayOpen) { closeOverlay(); return; }
    if (m_liveArea.isOpen()) {
        if (m_liveArea.isInteractive()) {
            m_liveArea.beginClose(false);
            m_audio.play("peel_close");
        }
        return;
    }
#ifdef SWITCHU_MENU
    if (runningTitleId() != 0 && !isBusy()) {
        m_opState = OpState::Launching;
        m_audio.play("launch");
        m_launcher.resumeApplication();
    }
#endif
}

void VitaHomeActivity::pumpDaemon() {
#ifdef SWITCHU_MENU
    AppletStorage st;
    while (R_SUCCEEDED(appletPopInteractiveInData(&st))) {
        switchu::smi::DaemonNotification n{};
        s64 size = 0;
        appletStorageGetSize(&st, &size);
        if (size >= static_cast<s64>(sizeof(n))) appletStorageRead(&st, 0, &n, sizeof(n));
        appletStorageClose(&st);
        if (n.magic != switchu::smi::kNotifyMagic) continue;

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
                if (cb) cb();
                else if (hadRunning) showToast("Aplicacion cerrada", false, 2.2f);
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
                rebuildAllLists(true);
                break;
            case M::SleepSequence:
                m_asleep = true;
                if (bluetooth::IsDiscovering()) bluetooth::StopDiscovery();
                m_audio.pause();
                break;
            case M::WakeUp:
                m_asleep = false;
                updateOperationMode();
                m_nextendoNextGridPollAt = std::max(m_nextendoNextGridPollAt, m_time + 5.0f);
                m_nextendoNextLivePollAt = std::max(m_nextendoNextLivePollAt, m_time + 5.0f);
                m_audio.resume();
                break;
            default:
                break;
        }
    }
#endif
}

void VitaHomeActivity::updateUserPickerInput() {
    if (m_userPickerClosing) return;
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_users.size());
    if (n <= 0) { closeUserPicker(); return; }

    if (in.isDown(B::B)) { closeUserPicker(); return; }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) {
        m_userPickerSel = (m_userPickerSel - 1 + n) % n;
        m_audio.play("move");
    } else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) {
        m_userPickerSel = (m_userPickerSel + 1) % n;
        m_audio.play("move");
    } else if (in.isDown(B::A)) {
        confirmUserPickerSelection(m_userPickerSel);
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        constexpr float kAv = 128.f, kGap = 32.f;
        const int cols = std::min(n, 4);
        const int rows = (n + cols - 1) / cols;
        const float gridW = cols * kAv + (cols - 1) * kGap;
        const float rowStride = kAv + 56.f;
        const float boxW = std::max(560.f, gridW + 96.f);
        const float boxH = 152.f + rows * rowStride + 46.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        const nxui::Rect box{boxX, boxY, boxW, boxH};
        if (!box.contains(tx, ty)) { closeUserPicker(); return; }
        for (int i = 0; i < n; ++i) {
            const int r = i / cols, c = i % cols;
            const int rowCount = std::min(cols, n - r * cols);
            const float rowW = rowCount * kAv + (rowCount - 1) * kGap;
            const float rx = (1280.f - rowW) * 0.5f + c * (kAv + kGap);
            const float ry = boxY + 128.f + r * rowStride;
            if (nxui::Rect{rx - 10.f, ry - 10.f, kAv + 20.f, kAv + 44.f}.contains(tx, ty)) {
                if (i == m_userPickerSel) confirmUserPickerSelection(i);
                else { m_userPickerSel = i; m_audio.play("move"); }
                return;
            }
        }
    }
}

void VitaHomeActivity::updateOverlayInput() {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_overlayItems.size());
    if (n <= 0) { m_overlayOpen = false; return; }

    if (in.isDown(B::B) || in.isDown(B::Plus)) { closeOverlay(); return; }
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) {
        m_overlaySel = (m_overlaySel - 1 + n) % n;
        m_audio.play("move");
    } else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) {
        m_overlaySel = (m_overlaySel + 1) % n;
        m_audio.play("move");
    } else if (in.isDown(B::A)) {
        auto fn = m_overlayItems[static_cast<std::size_t>(m_overlaySel)].run;
        if (fn) fn();
    } else if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        const float boxW = 540.f;
        const float rowH = std::min(50.f, 540.f / static_cast<float>(std::max(1, n)));
        const float boxH = 82.f + n * rowH + 16.f;
        const float boxX = (1280.f - boxW) * 0.5f;
        const float boxY = (720.f - boxH) * 0.5f;
        if (!nxui::Rect{boxX, boxY, boxW, boxH}.contains(tx, ty)) { closeOverlay(); return; }
        const int row = static_cast<int>((ty - (boxY + 72.f)) / rowH);
        if (row >= 0 && row < n) {
            m_overlaySel = row;
            auto fn = m_overlayItems[static_cast<std::size_t>(row)].run;
            if (fn) fn();
        }
    }
}

void VitaHomeActivity::onUpdate(float dt) {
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
        std::filesystem::remove(kPsVitaStarting, ec);
    }
#endif

    if (m_asleep) return;

    // Deferred audio & scans so frame 0 renders immediately
    if (!m_audioStarted && m_time > 0.20f) {
        m_audioStarted = true;
        m_audio.setMusicEnabled(m_musicEnabled, 36);
        m_audio.setSoundsEnabled(true, 82);
        m_audio.start();
    }
    if (!m_initialScansStarted && m_time > 0.30f) {
        m_initialScansStarted = true;
        startInitialScans();
    }
    if (m_audioStarted) m_audio.update();

    if (m_introAlpha < 1.f) m_introAlpha = std::min(1.f, m_introAlpha + clampedDt * 5.5f);
    if (m_actionCooldown > 0.f) m_actionCooldown = std::max(0.f, m_actionCooldown - clampedDt);
    if (m_toastTimer > 0.f) m_toastTimer = std::max(0.f, m_toastTimer - clampedDt);

    m_clockTimer += clampedDt;
    if (m_clockTimer >= 1.0f) { m_clockTimer = 0.f; updateLocalClock(); }

    m_sysStatusTimer += clampedDt;
    if (m_sysStatusTimer >= 1.5f) {
        m_sysStatusTimer = 0.f;
        updateSystemStatus();
        updateOperationMode();
    }

    // Feed focus position, dominant cover accent color & vertical scroll momentum into dynamic wave background
    {
        nxui::Vec2 focusPos{640.f, 360.f};
        nxui::Color accent{0.20f, 0.72f, 1.f, 1.f};
        if (const cards::Game* cur = focusedItem()) {
            focusPos = VitaBubbleGrid::slotCenter(VitaBubbleGrid::slotOf(activeSel()), m_isTvMode);
            m_artCache.findAccentColor(cur->id, accent);
        }
        m_waveBg.setFocusReactive(focusPos, accent, m_pageScrollVel[static_cast<std::size_t>(m_category)]);
    }

    // Advance background waves, status bar, bubble springs & LiveArea sheet
    m_waveBg.setLiveAreaOpen(m_liveArea.waveZoomActive());
    m_waveBg.update(clampedDt);
    m_statusBar.update(clampedDt, m_category, m_storageSummary);
    m_bubbleGrid.update(clampedDt, activeSel(), activeList());
    m_liveArea.update(clampedDt);

    // Damped harmonic spring for silky PS Vita vertical page transitions with inertia & gentle settle
    const std::size_t catIdx = static_cast<std::size_t>(m_category);
    if (!m_touchSwiping) {
        const float targetPage = static_cast<float>(VitaBubbleGrid::pageOf(activeSel()));
        float& pos = m_pageScroll[catIdx];
        float& vel = m_pageScrollVel[catIdx];
        constexpr float kPageStiff = 148.f;
        constexpr float kPageDamp  = 19.5f;
        const float force = (targetPage - pos) * kPageStiff - vel * kPageDamp;
        vel += force * clampedDt;
        pos += vel * clampedDt;
        if (std::abs(targetPage - pos) < 0.0012f && std::abs(vel) < 0.005f) {
            pos = targetPage;
            vel = 0.f;
        }
    } else {
        m_pageScrollVel[catIdx] = 0.f;
    }

    // Elastic rubber-band bounce spring when nudging top/bottom page limits
    {
        constexpr float kBounceStiff = 260.f;
        constexpr float kBounceDamp  = 18.f;
        const float bf = -m_edgeBounceY * kBounceStiff - m_edgeBounceVel * kBounceDamp;
        m_edgeBounceVel += bf * clampedDt;
        m_edgeBounceY += m_edgeBounceVel * clampedDt;
        if (std::abs(m_edgeBounceY) < 0.05f && std::abs(m_edgeBounceVel) < 0.2f) {
            m_edgeBounceY = 0.f;
            m_edgeBounceVel = 0.f;
        }
    }

    // Advance User Picker animation
    if (m_userPickerOpen) {
        if (m_userPickerClosing) {
            m_userPickerAnim = std::max(0.f, m_userPickerAnim - clampedDt / 0.16f);
            if (m_userPickerAnim <= 0.001f) {
                m_userPickerAnim = 0.f;
                m_userPickerOpen = false;
                m_userPickerClosing = false;
                const bool confirm = m_userPickerConfirmPending;
                const AccountUid uid = m_userPickerConfirmUid;
                m_userPickerConfirmPending = false;
                auto cb = std::move(m_userPickerOnPick);
                m_userPickerOnPick = nullptr;
                if (confirm && cb) cb(uid);
            }
        } else if (m_userPickerAnim < 1.f) {
            m_userPickerAnim = std::min(1.f, m_userPickerAnim + clampedDt / 0.20f);
        }
    }

    // Keep LiveArea origin bubble pose synced so closing (B) always lands pixel-perfectly on its grid slot!
    if (m_liveArea.isOpen()) {
        nxui::Vec2 originCenter{640.f, 362.f};
        float originRadius = VitaBubbleGrid::kRestRadius * 1.135f;
        m_bubbleGrid.queryBubblePose(activeSel(), m_liveArea.game().id, activePageScroll(), m_edgeBounceY,
                                     m_time, m_isTvMode, originCenter, originRadius);
        m_liveArea.updateOriginPose(originCenter, originRadius);
    }

    // Advance sequential randomized USB Zoom-In / Zoom-Out animations (completely non-blocking!)
    if (!m_usbEnterAnims.empty()) {
        for (auto it = m_usbEnterAnims.begin(); it != m_usbEnterAnims.end();) {
            it->second.elapsed += clampedDt;
            if (!it->second.sfxPlayed && it->second.elapsed >= it->second.delay) {
                it->second.sfxPlayed = true;
                if ((m_time - m_lastUsbPopSfxTime) >= 0.068f && m_category == VitaCategory::Games) {
                    m_lastUsbPopSfxTime = m_time;
                    m_audio.play("move");
                }
            }
            if (it->second.elapsed >= it->second.delay + it->second.duration) {
                it = m_usbEnterAnims.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!m_usbExitingBubbles.empty()) {
        for (auto& ex : m_usbExitingBubbles) {
            ex.elapsed += clampedDt;
            if (!ex.sfxPlayed && ex.elapsed >= ex.delay) {
                ex.sfxPlayed = true;
                if ((m_time - m_lastUsbPopSfxTime) >= 0.068f && m_category == VitaCategory::Games) {
                    m_lastUsbPopSfxTime = m_time;
                    m_audio.play("bounce");
                }
            }
        }
        m_usbExitingBubbles.erase(
            std::remove_if(m_usbExitingBubbles.begin(), m_usbExitingBubbles.end(),
                           [](const VitaBubbleGrid::UsbExitBubble& e) {
                               return e.elapsed >= e.delay + e.duration;
                           }),
            m_usbExitingBubbles.end());
    }

    // Poll async background jobs
    if (m_storageJob.valid() &&
        m_storageJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const cards::XciStorageSummary sd = m_storageJob.get();
        m_storageSummary.sdConnected = sd.sdConnected;
        m_storageSummary.sdHasSpace = sd.sdHasSpace;
        m_storageSummary.sdFreeBytes = sd.sdFreeBytes;
        m_storageSummary.sdTotalBytes = sd.sdTotalBytes;
        m_storageSummary.sdUsedBytes = sd.sdUsedBytes;
        m_storageSummary.sdUsedRatio = sd.sdUsedRatio;
    }

    if (!m_usersLoaded && m_usersJob.valid() &&
        m_usersJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        ensureUsersLoaded();
    }

    if (m_xciScanJob.valid() &&
        m_xciScanJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_xciScanJob.get();
        m_storageSummary = m_xci.summary();
        applyXciListUpdate(m_xci.games(cards::XciFilter::All),
                           /*animateUsbDelta=*/m_hasUsbBaseline,
                           /*preserveFocus=*/true);
        m_hasUsbBaseline = true;
        if (m_xciScanWasForced) m_artCache.invalidateXci();
        else m_artCache.invalidateFallbackXci();
        m_artCache.prefetch(activeList(), activeSel(), 18);
    }

    if (m_listsJob.valid() &&
        m_listsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LoadedLists loaded = m_listsJob.get();
        m_rawInstalledGames = std::move(loaded.rawGames);
        m_nroApps = std::move(loaded.nroApps);
        rebuildAllLists(true);
        m_artCache.prefetch(activeList(), activeSel(), 18);
    }

    // Periodic USB hot-plug poll (0.65s lock-free 12-byte header check, non-blocking)
    m_hotplugTimer += clampedDt;
    if (m_initialScansStarted && m_hotplugTimer >= 0.65f &&
        !m_usbPollJob.valid() && !m_xciScanJob.valid() && m_opState == OpState::Idle) {
        m_hotplugTimer = 0.f;
        m_usbPollJob = std::async(std::launch::async, [this]() {
            pinWorkerCore();
            return m_xci.pollUsbHotplug();
        });
    }
    if (m_usbPollJob.valid() &&
        m_usbPollJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_usbPollJob.get()) {
            const bool prevUsbConn = m_storageSummary.usbConnected;
            m_storageSummary = m_xci.summary();
            if (!prevUsbConn && m_storageSummary.usbConnected) {
                m_audio.play("mount");
            } else if (prevUsbConn && !m_storageSummary.usbConnected) {
                m_audio.play("cancel");
            } else if (prevUsbConn && m_storageSummary.usbConnected) {
                // USB drive swapped while connected: replay the luminous fill animation
                m_statusBar.triggerUsbConnectAnim();
                m_audio.play("mount");
            }
            applyXciListUpdate(m_xci.games(cards::XciFilter::All),
                               /*animateUsbDelta=*/true,
                               /*preserveFocus=*/true);
            m_hasUsbBaseline = true;
            m_artCache.invalidateFallbackXci();
            m_artCache.prefetch(activeList(), activeSel(), 18);
        }
    }

    // Poll XCI Mount / Eject async jobs
    if (m_opState == OpState::Mounting && m_mountJob.valid() &&
        m_mountJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const cards::XciMountResult res = m_mountJob.get();
        m_opState = OpState::Idle;
        m_actionCooldown = 0.18f;
        if (res.ok) {
            m_audio.play("mount");
            rebuildAllLists(true);
            showToast("Cartucho virtual XCI montado");
        } else {
            m_audio.play("cancel");
            showToast(res.status.empty() ? "Error al montar el cartucho XCI" : res.status, true);
        }
    }
    if (m_opState == OpState::Ejecting && m_ejectJob.valid() &&
        m_ejectJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::string status = m_ejectJob.get();
        m_xci.refreshMountedState();
        m_opState = OpState::Idle;
        rebuildAllLists(true);
        if (hasMountedCartridge()) {
            showToast(status.empty() ? "No se pudo desmontar el cartucho" : status, true);
            m_pendingMountPath.clear();
        } else {
            const std::string nextPath = std::move(m_pendingMountPath);
            m_pendingMountPath.clear();
            bool startedNext = false;
            if (!nextPath.empty()) {
                for (const auto& cand : m_xciGames) {
                    if (strcasecmp(cand.xciPath.c_str(), nextPath.c_str()) == 0) {
                        beginMount(cand);
                        startedNext = true;
                        break;
                    }
                }
            }
            if (!startedNext) {
                showToast("Cartucho desmontado");
                m_actionCooldown = 0.18f;
            }
        }
    }

    // Keep open LiveArea card synchronized with live mount/run/busy status
    updateNextendoPolling();
    if (m_liveArea.isOpen()) {
        const auto& lg = m_liveArea.game();
        const bool mounted = lg.isXci() && m_xci.isMounted(lg);
        const std::uint64_t tid = lg.isXci() ? lg.xciTitleId : lg.id;
        const bool running = (tid != 0 && lg.path.empty()) && isTitleRunning(tid);
        std::string busyLabel;
        if (m_opState == OpState::Mounting) busyLabel = "Montando cartucho virtual XCI...";
        else if (m_opState == OpState::Ejecting) busyLabel = "Desmontando cartucho XCI...";
        else if (m_opState == OpState::Launching) busyLabel = "Iniciando aplicacion...";
        m_liveArea.syncFlags(mounted, running, isBusy(), busyLabel, m_selectedUserName);
        m_liveArea.syncNextendo(buildLiveAreaNextendoStatus(lg));
    }

    // Pump up to 2 decoded bubble textures onto GPU per frame
    m_artCache.pumpUploads(app().gpu(), app().renderer(), m_time, 2);

    // Update nxui animations (required for SettingsScreen cursor & OverlayDialog!)
    nxui::AnimationManager::instance().update(clampedDt);
    if (m_settings && m_settings->isActive()) m_settings->update(clampedDt);
    if (m_dialog && m_dialog->isActive()) m_dialog->update(clampedDt);

    // Input dispatch hierarchy: Dialog -> Settings -> UserPicker -> Overlay -> LiveAreaCard -> BubbleGrid
    auto& in = app().input();
    in.mergeRightStick();

    if (m_dialog && m_dialog->isActive()) { m_dialog->handleTouch(in); return; }
    if (m_settings && m_settings->isActive()) { m_settings->handleTouch(in); return; }
    if (m_userPickerOpen) { updateUserPickerInput(); return; }
    if (m_overlayOpen) { updateOverlayInput(); return; }
    if (m_liveArea.isOpen()) { updateLiveAreaInput(); return; }
    if (isBusy()) return;

    using B = nxui::Button;

    // Preserve Atmosphère R+A Title Override cleanly while allowing clean R tap to switch category
    if (in.isDown(B::R)) {
        m_rDown = true;
        m_rConsumed = false;
        m_rPressedAt = m_time;
    }
    if (in.isDown(B::A) && in.isHeld(B::R)) {
        m_rConsumed = true;
        if (const cards::Game* g = focusedItem()) {
            if (!g->isXci() && g->path.empty() && !isSystemBubbleId(g->id)) {
                activateBubble(*g, /*titleOverride=*/true);
                return;
            }
        }
    }
    if (in.isDown(B::L)) { m_rConsumed = true; switchCategory(-1); return; }
    if (in.isUp(B::R)) {
        const bool cleanTap = m_rDown && !m_rConsumed && ((m_time - m_rPressedAt) < 0.40f);
        m_rDown = false;
        m_rConsumed = false;
        if (cleanTap) { switchCategory(+1); return; }
    }

    if (in.isDown(B::ZL)) { jumpPage(-1); return; }
    if (in.isDown(B::ZR)) { jumpPage(+1); return; }

    // 2D Bubble grid navigation with smooth repeat
    int dx = 0, dy = 0;
    const bool lDown = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool uDown = in.isDown(B::DUp)    || in.isDown(B::LStickU);
    const bool dDown = in.isDown(B::DDown)  || in.isDown(B::LStickD);
    const bool lHeld = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);
    const bool uHeld = in.isHeld(B::DUp)    || in.isHeld(B::LStickU);
    const bool dHeld = in.isHeld(B::DDown)  || in.isHeld(B::LStickD);

    if (lDown)      { dx = -1; m_repeatDx = -1; m_repeatDy = 0; m_repeatTimer = 0.27f; }
    else if (rDown) { dx = +1; m_repeatDx = +1; m_repeatDy = 0; m_repeatTimer = 0.27f; }
    else if (uDown) { dy = -1; m_repeatDx = 0; m_repeatDy = -1; m_repeatTimer = 0.27f; }
    else if (dDown) { dy = +1; m_repeatDx = 0; m_repeatDy = +1; m_repeatTimer = 0.27f; }
    else if ((m_repeatDx < 0 && lHeld) || (m_repeatDx > 0 && rHeld) ||
             (m_repeatDy < 0 && uHeld) || (m_repeatDy > 0 && dHeld)) {
        m_repeatTimer -= clampedDt;
        if (m_repeatTimer <= 0.f) {
            dx = m_repeatDx;
            dy = m_repeatDy;
            m_repeatTimer = 0.105f;
        }
    } else {
        m_repeatDx = 0;
        m_repeatDy = 0;
    }

    if ((dx != 0 || dy != 0) && !activeList().empty()) {
        if (m_rDown) m_rConsumed = true;
        bool pageChanged = false;
        const int next = VitaBubbleGrid::navigate(activeSel(), static_cast<int>(activeList().size()),
                                                  dx, dy, m_preferredX, pageChanged);
        if (next != activeSel()) {
            selectIndex(next, true, pageChanged);
        } else if (dy != 0) {
            // Subtle elastic rubber-band bounce at first/last page limits (authentic PS Vita feel!)
            m_edgeBounceVel = (dy < 0) ? 230.f : -230.f;
            m_audio.play("bounce");
        }
    }

    if (in.isDown(B::A) && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        if (const cards::Game* g = focusedItem()) {
            activateBubble(*g, false);
        }
        return;
    }

    if (in.isDown(B::Y)) {
        if (m_rDown) m_rConsumed = true;
        m_wavePaletteIdx = (m_wavePaletteIdx + 1) % VitaWaveBackground::kPaletteCount;
        m_waveBg.setPalette(m_wavePaletteIdx, false);
        saveViewState();
        m_audio.play("select");
        showToast(std::string("Fondo PS Vita: ") + VitaWaveBackground::paletteName(m_wavePaletteIdx));
        return;
    }

    if (in.isDown(B::X)) {
        if (m_rDown) m_rConsumed = true;
        if (const cards::Game* g = focusedItem()) {
            const std::uint64_t tid = g->isXci() ? g->xciTitleId : g->id;
            if (tid != 0 && g->path.empty() && !isSystemBubbleId(g->id) && isTitleRunning(tid)) {
                openConfirmCloseOnly(tid, g->name);
                return;
            }
        }
        startXciScan(true);
        startInstalledRefresh();
        if (m_nextendoEnabled && m_sysStatus.wifiConnected) {
            m_nextendoNextGridPollAt = m_time + 0.1f;
        }
        m_audio.play("select");
        showToast("Re-escaneando cartuchos y aplicaciones...");
        return;
    }

    if (in.isDown(B::B) && m_actionCooldown <= 0.f) {
        if (m_rDown) m_rConsumed = true;
        if (const cards::Game* g = focusedItem(); g && g->isXci() && m_xci.isMounted(*g)) {
            beginEject();
        }
        return;
    }

    if (in.isDown(B::Plus) || in.isDown(B::Minus)) {
        if (m_rDown) m_rConsumed = true;
        openQuickMenu();
        return;
    }

    // Authentic PS Vita touchscreen controls (vertical page swipe + bubble tap + status bar/dots tap)
    if (in.touchDown()) {
        const float ty = in.touchY();
        m_touchOnGrid = (ty > 46.f && ty < 680.f);
        m_touchSwiping = false;
        m_touchStartPageScroll = activePageScroll();
    }
    if (in.isTouching() && m_touchOnGrid && !activeList().empty()) {
        const float dyTouch = in.touchY() - in.touchStartY();
        const int pages = VitaBubbleGrid::totalPages(static_cast<int>(activeList().size()));
        if (pages > 1 && !m_touchSwiping && std::abs(dyTouch) > 22.f) {
            m_touchSwiping = true;
        }
        if (m_touchSwiping) {
            activePageScroll() = std::clamp(m_touchStartPageScroll - dyTouch / 440.f,
                                            -0.25f, static_cast<float>(pages - 1) + 0.25f);
        }
    }
    if (in.touchUp()) {
        if (m_touchSwiping) {
            m_touchSwiping = false;
            const int pages = VitaBubbleGrid::totalPages(static_cast<int>(activeList().size()));
            const int snapPage = std::clamp(static_cast<int>(std::lround(activePageScroll())), 0, pages - 1);
            if (snapPage != VitaBubbleGrid::pageOf(activeSel())) {
                const int target = std::min(static_cast<int>(activeList().size()) - 1,
                                            snapPage * VitaBubbleGrid::kPerPage);
                selectIndex(target, true, true);
            }
        } else {
            const float tx = in.touchX(), ty = in.touchY();
            if (m_statusBar.hitTestNotifOrb(tx, ty)) {
                openQuickMenu();
            } else if (const int tab = m_statusBar.hitTestTab(tx, ty); tab >= 0) {
                setCategory(static_cast<VitaCategory>(tab));
            } else if (VitaBubbleGrid::hitTestRightArrow(tx, ty)) {
                switchCategory(+1);
            } else if (!activeList().empty()) {
                const int pages = VitaBubbleGrid::totalPages(static_cast<int>(activeList().size()));
                const int dot = VitaBubbleGrid::hitTestPageDot(tx, ty, pages);
                if (dot >= 0) {
                    const int target = std::min(static_cast<int>(activeList().size()) - 1,
                                                dot * VitaBubbleGrid::kPerPage);
                    selectIndex(target, true, true);
                } else {
                    const int hit = VitaBubbleGrid::hitTestBubble(
                        tx, ty, static_cast<int>(activeList().size()), activePageScroll(), m_isTvMode);
                    if (hit >= 0) {
                        if (hit == activeSel()) {
                            activateBubble(activeList()[static_cast<std::size_t>(hit)], in.isHeld(B::R));
                        } else {
                            selectIndex(hit, true, false);
                        }
                    }
                }
            }
        }
        m_touchOnGrid = false;
    }
}

void VitaHomeActivity::drawBottomGuide(nxui::Renderer& r) {
    const float a = m_introAlpha * std::clamp(1.f - m_liveArea.transitionT() * 3.5f, 0.f, 1.f);
    if (a <= 0.02f) return;

    const char* guide = "[A] LiveArea   •   [Y] Color ondas   •   [ZL/ZR] Pagina   •   [L/R] Categoria   •   [+] Menu";
    const float sc = 0.68f;
    const nxui::Vec2 sz = m_subFont.measure(guide);
    const float tx = (1280.f - sz.x * sc) * 0.5f;
    const float ty = 692.f;
    r.drawText(guide, {tx + 1.f, ty + 1.2f}, &m_subFont,
               nxui::Color(0.01f, 0.04f, 0.12f, 0.55f * a), sc);
    r.drawText(guide, {tx, ty}, &m_subFont,
               nxui::Color(0.92f, 0.97f, 1.f, 0.72f * a), sc);
}

void VitaHomeActivity::drawEmptyState(nxui::Renderer& r) {
    const char* msg = (m_category == VitaCategory::Games)
        ? (m_xciScanJob.valid() ? "Escaneando juegos .xci en microSD y USB..."
                                : "No se encontraron juegos .xci (/games, /xci, / o USB)")
        : (m_category == VitaCategory::Homebrews)
            ? "No se encontraron homebrews .nro en sdmc:/switch/"
            : "No hay aplicaciones instaladas";
    const nxui::Vec2 sz = m_subFont.measure(msg);
    const float pw = sz.x + 48.f;
    const nxui::Rect card{(1280.f - pw) * 0.5f, 330.f, pw, 72.f};
    r.drawRoundedRect(card, nxui::Color(0.03f, 0.08f, 0.18f, 0.72f * m_introAlpha), 20.f);
    r.drawRoundedRectOutline(card, nxui::Color(0.65f, 0.88f, 1.f, 0.40f * m_introAlpha), 20.f, 1.4f);
    r.drawText(msg, {card.x + 24.f, card.y + (card.height - sz.y) * 0.5f},
               &m_subFont, nxui::Color(0.94f, 0.98f, 1.f, m_introAlpha), 1.f);
}

void VitaHomeActivity::drawToast(nxui::Renderer& r) {
    if (m_toastTimer <= 0.f || m_toastMsg.empty()) return;
    const float a = std::clamp(m_toastTimer * 2.5f, 0.f, 1.f);
    const float sc = 0.86f;
    const nxui::Vec2 sz = m_subFont.measure(m_toastMsg);
    const float w = std::min(880.f, sz.x * sc + 48.f);
    const float h = 38.f;
    const nxui::Rect box{(1280.f - w) * 0.5f, 54.f, w, h};
    const nxui::Color bg = m_toastError
        ? nxui::Color(0.42f, 0.08f, 0.12f, 0.92f * a)
        : nxui::Color(0.04f, 0.16f, 0.34f, 0.92f * a);
    const nxui::Color border = m_toastError
        ? nxui::Color(1.f, 0.42f, 0.44f, 0.92f * a)
        : nxui::Color(0.50f, 0.88f, 1.f, 0.88f * a);
    r.drawRoundedRect(box, bg, 19.f);
    r.drawRoundedRectOutline(box, border, 19.f, 1.6f);
    r.drawText(m_toastMsg, {box.x + (w - sz.x * sc) * 0.5f, box.y + (h - sz.y * sc) * 0.5f},
               &m_subFont, nxui::Color(0.98f, 0.99f, 1.f, a), sc);
}

void VitaHomeActivity::drawUserPicker(nxui::Renderer& r) {
    if (!m_userPickerOpen || m_users.empty()) return;
    const float t = std::clamp(m_userPickerAnim, 0.f, 1.f);
    const float inv = 1.f - t;
    const float ease = m_userPickerClosing ? (t * t) : (1.f - inv * inv * inv);
    const float a = std::clamp(ease, 0.f, 1.f);
    if (a <= 0.005f) return;

    const float modalScale = 0.92f + 0.08f * ease;
    auto sx = [&](float x) { return 640.f + (x - 640.f) * modalScale; };
    auto sy = [&](float y) { return 360.f + (y - 360.f) * modalScale; };
    auto sRect = [&](const nxui::Rect& rc) {
        return nxui::Rect{sx(rc.x), sy(rc.y), rc.width * modalScale, rc.height * modalScale};
    };

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.01f, 0.04f, 0.10f, 0.72f * a));

    const int n = static_cast<int>(m_users.size());
    constexpr float kAv = 128.f, kGap = 32.f;
    const int cols = std::min(n, 4);
    const int rows = (n + cols - 1) / cols;
    const float gridW = cols * kAv + (cols - 1) * kGap;
    const float rowStride = kAv + 56.f;
    const float boxW = std::max(560.f, gridW + 96.f);
    const float boxH = 152.f + rows * rowStride + 46.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect boxScaled = sRect({boxX, boxY, boxW, boxH});
    r.drawRoundedRect(boxScaled, nxui::Color(0.04f, 0.10f, 0.22f, 0.96f * a), 26.f * modalScale);
    r.drawRoundedRectOutline(boxScaled, nxui::Color(0.55f, 0.86f, 1.f, 0.72f * a), 26.f * modalScale, 1.8f);

    const std::string title = "Selecciona un usuario";
    const float tSc = 0.88f * modalScale;
    const nxui::Vec2 tsz = m_titleFont.measure(title);
    r.drawText(title, {sx(boxX + boxW * 0.5f) - tsz.x * tSc * 0.5f, sy(boxY + 24.f)},
               &m_titleFont, nxui::Color(1.f, 1.f, 1.f, a), tSc);

    if (!m_userPickerSubtitle.empty()) {
        std::string sub = m_userPickerSubtitle;
        if (sub.size() > 44) sub = sub.substr(0, 42) + "...";
        const float sSc = 0.86f * modalScale;
        const nxui::Vec2 ssz = m_subFont.measure(sub);
        r.drawText(sub, {sx(boxX + boxW * 0.5f) - ssz.x * sSc * 0.5f, sy(boxY + 66.f)},
                   &m_subFont, nxui::Color(0.72f, 0.86f, 0.98f, 0.92f * a), sSc);
    }

    for (int i = 0; i < n; ++i) {
        const auto& u = m_users[static_cast<std::size_t>(i)];
        const bool sel = (i == m_userPickerSel);
        const int row = i / cols, col = i % cols;
        const int rowCount = std::min(cols, n - row * cols);
        const float rowW = rowCount * kAv + (rowCount - 1) * kGap;
        const float cx = (1280.f - rowW) * 0.5f + col * (kAv + kGap) + kAv * 0.5f;
        const float cy = boxY + 128.f + row * rowStride + kAv * 0.5f;
        const float sz = sel ? (kAv * 1.10f) : kAv;
        const nxui::Rect avScaled = sRect({cx - sz * 0.5f, cy - sz * 0.5f, sz, sz});
        const float rad = avScaled.width * 0.5f;

        if (sel) {
            r.drawCircle({avScaled.x + rad, avScaled.y + rad}, rad + 8.f,
                         nxui::Color(0.32f, 0.84f, 1.f, 0.28f * a), 40);
        }
        if (u.avatarTex && u.avatarTex->valid()) {
            r.drawTextureRounded(u.avatarTex.get(), avScaled, rad, nxui::Color(1.f, 1.f, 1.f, a));
        } else {
            r.drawCircle({avScaled.x + rad, avScaled.y + rad}, rad,
                         nxui::Color(0.14f, 0.34f, 0.62f, a), 40);
        }
        if (const nxui::Texture* dome = m_artCache.glassDomeTexture()) {
            r.drawTexture(dome, avScaled, nxui::Color(1.f, 1.f, 1.f, 0.85f * a));
        }
        r.drawRoundedRectOutline(avScaled,
                                 sel ? nxui::Color(0.76f, 0.96f, 1.f, a)
                                     : nxui::Color(0.52f, 0.72f, 0.90f, 0.55f * a),
                                 rad, sel ? 3.2f : 1.6f);

        std::string uname = u.name.empty() ? "Usuario" : u.name;
        if (uname.size() > 14) uname = uname.substr(0, 12) + "..";
        const float nSc = (sel ? 0.90f : 0.82f) * modalScale;
        const nxui::Vec2 nsz = m_subFont.measure(uname);
        r.drawText(uname, {sx(cx) - nsz.x * nSc * 0.5f, sy(cy + sz * 0.5f + 12.f)},
                   &m_subFont, sel ? nxui::Color(1.f, 1.f, 1.f, a) : nxui::Color(0.76f, 0.86f, 0.96f, 0.90f * a), nSc);
    }

    const char* footer = "[A] Confirmar   •   [B] Cancelar";
    const float fSc = 0.80f * modalScale;
    const nxui::Vec2 fsz = m_subFont.measure(footer);
    r.drawText(footer, {sx(boxX + boxW * 0.5f) - fsz.x * fSc * 0.5f, sy(boxY + boxH - 36.f)},
               &m_subFont, nxui::Color(0.68f, 0.82f, 0.96f, 0.90f * a), fSc);
}

void VitaHomeActivity::drawOverlay(nxui::Renderer& r) {
    if (!m_overlayOpen || m_overlayItems.empty()) return;

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.01f, 0.04f, 0.10f, 0.68f));

    const int n = static_cast<int>(m_overlayItems.size());
    const float boxW = 540.f;
    const float rowH = std::min(50.f, 540.f / static_cast<float>(std::max(1, n)));
    const float boxH = 82.f + n * rowH + 16.f;
    const float boxX = (1280.f - boxW) * 0.5f;
    const float boxY = (720.f - boxH) * 0.5f;

    const nxui::Rect box{boxX, boxY, boxW, boxH};
    r.drawRoundedRect(box, nxui::Color(0.04f, 0.10f, 0.22f, 0.96f), 24.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.56f, 0.88f, 1.f, 0.72f), 24.f, 1.8f);

    const nxui::Vec2 tsz = m_menuFont.measure(m_overlayTitle);
    r.drawText(m_overlayTitle, {boxX + (boxW - tsz.x) * 0.5f, boxY + 22.f},
               &m_menuFont, nxui::Color(1.f, 1.f, 1.f, 1.f), 1.f);
    r.drawRect({boxX + 26.f, boxY + 60.f, boxW - 52.f, 1.f}, nxui::Color(0.55f, 0.82f, 1.f, 0.32f));

    for (int i = 0; i < n; ++i) {
        const bool sel = (i == m_overlaySel);
        const auto& opt = m_overlayItems[static_cast<std::size_t>(i)];
        const nxui::Rect row{boxX + 20.f, boxY + 72.f + i * rowH, boxW - 40.f, rowH - 7.f};
        if (sel) {
            const nxui::Color fill = opt.danger
                ? nxui::Color(0.76f, 0.18f, 0.22f, 0.94f)
                : nxui::Color(0.08f, 0.52f, 0.94f, 0.94f);
            r.drawRoundedRect(row, fill, 14.f);
            r.drawRoundedRectOutline(row, nxui::Color(0.74f, 0.94f, 1.f, 0.92f), 14.f, 1.6f);
        } else {
            r.drawRoundedRect(row, nxui::Color(0.09f, 0.17f, 0.30f, 0.65f), 14.f);
        }

        const nxui::Color col = sel ? nxui::Color(1.f, 1.f, 1.f, 1.f)
                              : (opt.danger ? nxui::Color(1.f, 0.62f, 0.64f, 0.95f)
                                            : nxui::Color(0.88f, 0.94f, 1.f, 0.94f));
        const float sc = 0.88f;
        const nxui::Vec2 lsz = m_subFont.measure(opt.label);
        r.drawText(opt.label, {row.x + 18.f, row.y + (row.height - lsz.y * sc) * 0.5f},
                   &m_subFont, col, sc);
    }
}

void VitaHomeActivity::onRender(nxui::Renderer& r) {
    if (m_asleep) return;

    const float transT = m_liveArea.transitionT();

    // 1. Dynamic PlayStation Vita silk-wave background
    m_waveBg.draw(r, activePageScroll(), m_introAlpha);

    // Build lightweight map of active USB Zoom-In progresses for Jogos (Juegos) tab
    std::unordered_map<std::string, float> usbEnterMap;
    if (m_category == VitaCategory::Games && !m_usbEnterAnims.empty()) {
        usbEnterMap.reserve(m_usbEnterAnims.size());
        for (const auto& [k, anim] : m_usbEnterAnims) {
            const float p = (anim.elapsed - anim.delay) / std::max(0.01f, anim.duration);
            usbEnterMap.emplace(k, std::clamp(p, 0.f, 1.f));
        }
    }

    // 2. Staggered 3-4-3 LiveArea circular bubble grid (scatters radially + blurs out as LiveArea opens)
    const auto& list = activeList();
    const bool hasExitingHere = (m_category == VitaCategory::Games) && !m_usbExitingBubbles.empty();
    if (list.empty() && !hasExitingHere) {
        drawEmptyState(r);
    } else {
        VitaBubbleGrid::RenderParams gp{};
        gp.focusIndex = activeSel();
        gp.pageScroll = activePageScroll();
        gp.edgeBounceY = m_edgeBounceY;
        gp.mountedIndex = findMountedIndexIn(list);
        gp.runningIndex = findRunningIndexIn(list);
        gp.nowSec = m_time;
        gp.alpha = m_introAlpha;
        gp.liveAreaTransition = transT;
        gp.scatterProgress = m_liveArea.bubbleScatterProgress();
        gp.scatterAlpha = m_liveArea.bubbleScatterAlpha();
        gp.hideSelectedBubble = m_liveArea.isSelectedBubbleHidden();
        gp.scatterOrigin = m_liveArea.originCenter();
        gp.transitionItemId = m_liveArea.isOpen() ? m_liveArea.game().id : 0;
        gp.isTvMode = m_isTvMode;
        gp.usbEnterProgress = usbEnterMap.empty() ? nullptr : &usbEnterMap;
        gp.usbExiting = hasExitingHere ? &m_usbExitingBubbles : nullptr;
        gp.nextendoPlayers = (m_nextendoEnabled && !m_nextendoPlayers.empty()) ? &m_nextendoPlayers : nullptr;
        m_bubbleGrid.draw(r, list, m_artCache, &m_subFont, &m_badgeFont, gp);
    }

    drawBottomGuide(r);

    // 3. Pass 1 of LiveArea continuous transition: rectangular LiveArea page emerges behind the 3D sphere
    //    with its top-right physical folded corner unfolding smoothly (and folding back on B!)
    if (m_liveArea.isOpen()) {
        m_liveArea.drawLiveAreaSheet(r, m_artCache, &m_titleFont, &m_subFont, &m_badgeFont, m_time);
    }

    // 4. Pass 2 of LiveArea continuous transition: selected 3D sphere sinks, rotates backward & upward
    //    with dynamic specular sheen & dissolves into transparency (and spins back forward/down into slot on B!)
    if (m_liveArea.isOpen()) {
        m_liveArea.drawTransitionSphere3D(r, m_artCache, m_time);
    }

    // 5. Pure black PlayStation Vita top status bar + centered Wave-tinted storage pills + corner orb ALWAYS on top!
    {
        VitaStatusBar::DrawParams sp{};
        sp.category = m_category;
        sp.currentPage = VitaBubbleGrid::pageOf(activeSel());
        sp.totalPages = VitaBubbleGrid::totalPages(static_cast<int>(list.size()));
        sp.totalItems = static_cast<int>(list.size());
        sp.hasMountedCart = hasMountedCartridge();
        sp.hasRunningApp = (runningTitleId() != 0);
        sp.isTvMode = m_isTvMode;
        sp.storage = m_storageSummary;
        sp.waveAccent = m_waveBg.accentColor();
        sp.waveMid = m_waveBg.midColor();
        sp.clock = m_clock;
        sp.sys = m_sysStatus;
        sp.nowSec = m_time;
        sp.alpha = m_introAlpha;
        m_statusBar.draw(r, m_artCache, &m_subFont, &m_badgeFont, sp);
    }

    // 6. System modals & overlays
    drawToast(r);
    drawOverlay(r);
    drawUserPicker(r);
    if (m_settings && m_settings->isActive()) m_settings->render(r);
    if (m_dialog && m_dialog->isActive()) m_dialog->render(r);
}

} // namespace psvita
