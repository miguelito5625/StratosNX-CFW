#include "XciFlowActivity.hpp"
#include "InstalledAppsFilter.hpp"
#include "Settings.hpp"

#include <nxui/Application.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Input.hpp>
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
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <strings.h>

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

    // Instant cached lists for frame 0 (no synchronous SD/USB scan on the UI thread)
    m_xci.init();
    m_lists[0] = m_xci.loadQuickList(cards::XciFilter::All);

    std::vector<cards::Game> cachedGames, cachedHb;
    if (cards::loadLists(cachedGames, cachedHb)) {
        m_rawInstalledGames = std::move(cachedGames);
        m_lists[2] = filterAppletNroApps(cachedHb);
        rebuildFilteredInstalled();
    }

    // Restore last viewed tab & selection, then sync if a virtual cartridge is mounted
    // (m_xci.init() already read the current mounted state)
    loadViewState();
    syncMountedCartridgeState(/*focusIfMounted=*/m_atBoot || m_category == Category::Cartridges);

    // Start background texture compositor and prefetch visible window immediately
    m_artCache.start(&m_xci, fontBold);
    m_artCache.prefetch(activeList(), activeSel(),
                        m_category == Category::Cartridges ? ArtStyle::Cartridge : ArtStyle::SquareIcon);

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
    DebugLog::log("[xciflow] onCreate ready in %.1f ms (atBoot=%d xci_quick=%zu apps=%zu nro=%zu)",
                  ms, m_atBoot ? 1 : 0, m_lists[0].size(), m_lists[1].size(), m_lists[2].size());
#endif
    return true;
}

void XciFlowActivity::onDestroy() {
    saveViewState();
    m_artCache.stop();

    if (m_mountJob.valid()) m_mountJob.wait();
    if (m_ejectJob.valid()) m_ejectJob.wait();
    if (m_xciScanJob.valid()) m_xciScanJob.wait();
    if (m_listsJob.valid()) m_listsJob.wait();
    if (m_usersJob.valid()) m_usersJob.wait();
    if (m_usbPollJob.valid()) m_usbPollJob.wait();

    m_users.clear();
    m_xci.shutdown();
    m_audio.stop();
    cards::flushWrites();

#ifdef SWITCHU_MENU
    if (!m_startedOk) {
        std::error_code ec;
        std::filesystem::remove(kXciFlowStarting, ec);
    }
    switchu::menu::smi_cmd::menuClosing();
    pdmqryExit();
#endif
}

bool XciFlowActivity::wantsFullRate() const {
    if (m_asleep) return false;
    if (m_introAlpha < 0.99f) return true;
    if (m_state == FlowState::Mounting || m_state == FlowState::Ejecting || m_state == FlowState::Launching)
        return true;
    if (m_topBar.isAnimating()) return true;
    if (m_ledErrorTimer > 0.f || m_toastTimer > 0.f) return true;
    if (m_touchDragging) return true;
    if (std::abs(activeScroll() - static_cast<float>(activeSel())) > 0.002f) return true;

    const bool wantSlot = (m_category == Category::Cartridges) &&
                          (m_state == FlowState::Mounted) &&
                          (activeSel() == findMountedCartridgeIndex());
    const float targetSlot = wantSlot ? 1.f : 0.f;
    if (std::abs(m_slotVis - targetSlot) > 0.002f || std::abs(m_insertT - targetSlot) > 0.002f)
        return true;
    return false;
}

void XciFlowActivity::loadViewState() {
    try {
        std::ifstream in(kViewStateFile);
        if (!in) return;
        const auto j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return;
        const int cat = std::clamp(j.value("category", 0), 0, kCatCount - 1);
        m_category = static_cast<Category>(cat);
        if (j.contains("sel") && j["sel"].is_array()) {
            for (int i = 0; i < kCatCount && i < static_cast<int>(j["sel"].size()); ++i) {
                const int n = static_cast<int>(m_lists[static_cast<std::size_t>(i)].size());
                const int s = (n > 0) ? std::clamp(j["sel"][static_cast<std::size_t>(i)].get<int>(), 0, n - 1) : 0;
                m_sel[static_cast<std::size_t>(i)] = s;
                m_scroll[static_cast<std::size_t>(i)] = static_cast<float>(s);
            }
        }
    } catch (...) {}
}

void XciFlowActivity::saveViewState() const {
    try {
        nlohmann::json j = {
            {"category", static_cast<int>(m_category)},
            {"sel", {m_sel[0], m_sel[1], m_sel[2]}},
        };
        cards::writeLater(kViewStateFile, j.dump());
    } catch (...) {}
}

const cards::Game* XciFlowActivity::focusedItem() const {
    const auto& list = activeList();
    if (list.empty()) return nullptr;
    const int idx = std::clamp(activeSel(), 0, static_cast<int>(list.size()) - 1);
    return &list[static_cast<std::size_t>(idx)];
}

void XciFlowActivity::startInitialScans() {
    startXciScan(false);
    startInstalledRefresh();
}

void XciFlowActivity::startXciScan(bool forceRefresh) {
    if (m_xciScanJob.valid()) return;
    m_xciScanWasForced = forceRefresh;
    m_xciScanJob = std::async(std::launch::async, [this, forceRefresh]() {
        pinWorkerCore();
        m_xci.rescan(forceRefresh);
    });
}

void XciFlowActivity::startInstalledRefresh() {
    if (m_listsJob.valid()) return;
    m_listsJob = std::async(std::launch::async, []() {
        pinWorkerCore();
        LoadedLists out;
        out.rawGames = cards::listGames();
        out.nroApps = filterAppletNroApps(cards::listHomebrew());
        cards::saveLists(out.rawGames, out.nroApps);
        return out;
    });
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

void XciFlowActivity::syncMountedCartridgeState(bool focusIfMounted) {
    const int mountedIdx = findMountedCartridgeIndex();
    const bool anyMounted = (mountedIdx >= 0) || !m_xci.mountedPath().empty() || (m_xci.mountedTitleId() != 0);

    if (anyMounted) {
        if (m_state == FlowState::Idle) m_state = FlowState::Mounted;
        if (focusIfMounted && mountedIdx >= 0) {
            m_sel[0] = mountedIdx;
            m_scroll[0] = static_cast<float>(mountedIdx);
            m_slotVis = 1.f;
            m_insertT = 1.f;
        }
    } else if (m_state == FlowState::Mounted) {
        m_state = FlowState::Idle;
    }
}

void XciFlowActivity::switchCategory(int delta) {
    if (m_state == FlowState::Mounting || m_state == FlowState::Ejecting || m_state == FlowState::Launching)
        return;
    const int next = (static_cast<int>(m_category) + delta + kCatCount) % kCatCount;
    setCategory(static_cast<Category>(next));
}

void XciFlowActivity::setCategory(Category cat) {
    if (cat == m_category) return;
    m_category = cat;
    m_audio.play("tab_transition");
    m_artCache.prefetch(activeList(), activeSel(),
                        m_category == Category::Cartridges ? ArtStyle::Cartridge : ArtStyle::SquareIcon);
    app().requestRedraw();
}

void XciFlowActivity::selectIndex(int idx, bool playSfx) {
    const auto& list = activeList();
    if (list.empty()) return;
    const int clamped = std::clamp(idx, 0, static_cast<int>(list.size()) - 1);
    if (clamped == activeSel()) return;
    activeSel() = clamped;
    if (playSfx) m_audio.play("navigation");
    m_artCache.prefetch(list, clamped,
                        m_category == Category::Cartridges ? ArtStyle::Cartridge : ArtStyle::SquareIcon);
    app().requestRedraw();
}

void XciFlowActivity::beginMount(const cards::Game& g) {
    if (m_state == FlowState::Mounting || m_state == FlowState::Ejecting || m_state == FlowState::Launching)
        return;
    if (!g.xciValid) {
        m_ledErrorTimer = 1.2f;
        showToast("Archivo XCI invalido o danado", true);
        return;
    }

    for (std::size_t i = 0; i < m_lists[0].size(); ++i) {
        if (strcasecmp(m_lists[0][i].xciPath.c_str(), g.xciPath.c_str()) == 0) {
            m_sel[0] = static_cast<int>(i);
            break;
        }
    }

    m_state = FlowState::Mounting;
    m_mountingPath = g.xciPath;
    m_mountResultReady = false;
    m_mountResult = {};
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
    if (m_state == FlowState::Mounting || m_state == FlowState::Ejecting || m_state == FlowState::Launching)
        return;

    const std::uint64_t running = runningTitleId();
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
        openConfirmClose(running, thenMountPath.empty() ? "desmontar el cartucho" : "cambiar de cartucho",
                         [this, thenMountPath]() { beginEject(thenMountPath); });
        return;
    }

    const int mountedIdx = findMountedCartridgeIndex();
    if (mountedIdx >= 0 && m_category == Category::Cartridges) {
        m_sel[0] = mountedIdx;
    }

    m_state = FlowState::Ejecting;
    m_pendingMountPath = thenMountPath;
    m_ejectResultReady = false;
    m_ejectStatus.clear();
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
    m_audio.play("open_modal");
    app().requestRedraw();
}

void XciFlowActivity::closeUserPicker() {
    m_userPickerOpen = false;
    m_userPickerOnPick = nullptr;
    m_audio.play("hide_modal");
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
    m_audio.play("launch_game");
    saveViewState();
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(tid, uid)) {
        m_state = FlowState::Mounted;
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
    m_audio.play("launch_game");
    saveViewState();
    // Ensure user's real sdmc:/hbmenu.nro is restored so Atmosphère R+A Title Override opens hbmenu directly.
    AppletLauncher::restoreHbmenu();
    // Immediate launch without slow transition so holding R stays active when Atmosphere loader reads HID.
    if (!m_launcher.requestLaunch(g.id, uid)) {
        m_state = (findMountedCartridgeIndex() >= 0) ? FlowState::Mounted : FlowState::Idle;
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
    m_audio.play("activation");
    saveViewState();
#ifdef SWITCHU_MENU
    if (!m_launcher.launchNroApplet(g.path)) {
        showToast("No se pudo abrir el NRO en modo applet", true);
    }
#else
    std::string args = "\"" + g.path + "\"";
    if (R_SUCCEEDED(envSetNextLoad(g.path.c_str(), args.c_str()))) {
        app().requestExit();
    } else {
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
    m_overlayOpen = true;
}

void XciFlowActivity::openQuickMenu() {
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
        showToast("Escaneando cartuchos y apps...");
    }, false});

    if (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0) {
        m_overlayItems.push_back({"Desmontar cartucho actual", [this]() {
            closeOverlay();
            setCategory(Category::Cartridges);
            beginEject();
        }, false});
    }

    m_overlayItems.push_back({"Cambiar tema a CardsNX", [this]() {
        saveFrontendAndPromptReboot("cards", "CardsNX");
    }, false});
    m_overlayItems.push_back({"Cambiar tema a HomeNX", [this]() {
        saveFrontendAndPromptReboot("homenx", "HomeNX");
    }, false});
    m_overlayItems.push_back({"Abrir NXToggle", [this]() {
        closeOverlay();
        cards::Game toggle;
        toggle.path = kNxToggleNro;
        toggle.name = "NXToggle";
        launchAppletNro(toggle);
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

    m_overlaySel = 0;
    m_overlayOpen = true;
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
    m_overlayOpen = true;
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
        const auto& picked = m_users[static_cast<std::size_t>(m_userPickerSel)];
        const AccountUid uid = picked.uid;
        m_selectedUid = uid;
        m_selectedUserName = picked.name;
        saveSelectedUserPreference(uid);
        auto cb = std::move(m_userPickerOnPick);
        m_userPickerOpen = false;
        m_userPickerOnPick = nullptr;
        m_audio.play("activation");
        if (cb) cb(uid);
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
                    const auto& picked = m_users[static_cast<std::size_t>(i)];
                    const AccountUid uid = picked.uid;
                    m_selectedUid = uid;
                    m_selectedUserName = picked.name;
                    saveSelectedUserPreference(uid);
                    auto cb = std::move(m_userPickerOnPick);
                    m_userPickerOpen = false;
                    m_userPickerOnPick = nullptr;
                    m_audio.play("activation");
                    if (cb) cb(uid);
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
        const float rowH = 54.f;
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
    if (m_userPickerOpen) {
        closeUserPicker();
        return;
    }
    if (m_overlayOpen) {
        closeOverlay();
        return;
    }
#ifdef SWITCHU_MENU
    if (runningTitleId() != 0 && m_state != FlowState::Mounting && m_state != FlowState::Ejecting) {
        m_state = FlowState::Launching;
        m_launcher.resumeApplication();
    }
#endif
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
                m_launcher.setAppRunning(false);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(0);
                auto cb = std::move(m_pendingAfterClose);
                m_pendingAfterClose = nullptr;
                if (cb) cb();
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
                m_audio.pause();
                break;
            case M::WakeUp:
                m_asleep = false;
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
    if (m_introAlpha < 1.f) {
        m_introAlpha = std::min(1.f, m_introAlpha + clampedDt * 6.0f);
    }
    if (m_ledErrorTimer > 0.f) m_ledErrorTimer = std::max(0.f, m_ledErrorTimer - clampedDt);
    if (m_toastTimer > 0.f) m_toastTimer = std::max(0.f, m_toastTimer - clampedDt);

    // 1. Poll background jobs
    if (!m_usersLoaded && m_usersJob.valid() &&
        m_usersJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        ensureUsersLoaded();
    }

    if (m_xciScanJob.valid() &&
        m_xciScanJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_xciScanJob.get();
        std::string prevPath;
        if (!m_lists[0].empty()) {
            const int idx = std::clamp(m_sel[0], 0, static_cast<int>(m_lists[0].size()) - 1);
            prevPath = m_lists[0][static_cast<std::size_t>(idx)].xciPath;
        }
        m_lists[0] = m_xci.games(cards::XciFilter::All);
        if (!m_lists[0].empty()) {
            int newSel = std::clamp(m_sel[0], 0, static_cast<int>(m_lists[0].size()) - 1);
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
        if (m_xciScanWasForced) {
            m_artCache.invalidateStyle(ArtStyle::Cartridge);
        } else {
            // Keep covers already loaded from control_cache; only re-bake placeholders!
            m_artCache.invalidateFallbackCartridges();
        }
        syncMountedCartridgeState(/*focusIfMounted=*/m_state == FlowState::Idle);
        rebuildFilteredInstalled();
        if (m_category == Category::Cartridges) {
            m_artCache.prefetch(m_lists[0], m_sel[0], ArtStyle::Cartridge);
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
            m_artCache.prefetch(activeList(), activeSel(), ArtStyle::SquareIcon);
        }
        app().requestRedraw();
    }

    // Periodic USB hot-plug poll every 1.8s when idle/mounted
    m_hotplugTimer += clampedDt;
    if (m_initialScansStarted && m_hotplugTimer >= 1.8f && !m_usbPollJob.valid() && !m_xciScanJob.valid() &&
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
            m_lists[0] = m_xci.games(cards::XciFilter::All);
            m_artCache.invalidateFallbackCartridges();
            syncMountedCartridgeState(false);
            rebuildFilteredInstalled();
            if (m_category == Category::Cartridges) {
                m_artCache.prefetch(m_lists[0], m_sel[0], ArtStyle::Cartridge);
            }
            app().requestRedraw();
        }
    }

    // 2. Poll mount / eject futures and advance state machine animations
    if (m_state == FlowState::Mounting) {
        m_slotVis = std::min(1.f, m_slotVis + clampedDt / 0.22f);
        if (m_slotVis > 0.35f) {
            m_insertT = std::min(1.f, m_insertT + clampedDt / 0.34f);
        }
        if (m_mountJob.valid() &&
            m_mountJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            m_mountResult = m_mountJob.get();
            m_mountResultReady = true;
        }
        if (m_mountResultReady && m_insertT >= 0.99f) {
            if (m_mountResult.ok) {
                m_state = FlowState::Mounted;
                m_slotVis = 1.f;
                m_insertT = 1.f;
                rebuildFilteredInstalled();
                m_audio.play("toggle_on");
            } else {
                m_state = FlowState::Idle;
                m_ledErrorTimer = 1.4f;
                showToast(m_mountResult.status.empty() ? "Error al montar el cartucho XCI"
                                                       : m_mountResult.status, true);
                m_audio.play("hide_modal");
            }
            m_mountingPath.clear();
            app().requestRedraw();
        }
    } else if (m_state == FlowState::Ejecting) {
        m_insertT = std::max(0.f, m_insertT - clampedDt / 0.28f);
        if (m_insertT < 0.35f) {
            m_slotVis = std::max(0.f, m_slotVis - clampedDt / 0.22f);
        }
        if (m_ejectJob.valid() &&
            m_ejectJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            m_ejectStatus = m_ejectJob.get();
            m_ejectResultReady = true;
        }
        if (m_ejectResultReady && m_insertT <= 0.01f && m_slotVis <= 0.01f) {
            m_insertT = 0.f;
            m_slotVis = 0.f;
            m_xci.refreshMountedState();
            const bool stillMounted = !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0;
            if (stillMounted) {
                m_state = FlowState::Mounted;
                m_ledErrorTimer = 1.2f;
                showToast(m_ejectStatus.empty() ? "No se pudo desmontar el cartucho" : m_ejectStatus, true);
                m_pendingMountPath.clear();
            } else {
                m_state = FlowState::Idle;
                rebuildFilteredInstalled();
                const std::string nextPath = std::move(m_pendingMountPath);
                m_pendingMountPath.clear();
                if (!nextPath.empty()) {
                    for (const cards::Game& cand : m_lists[0]) {
                        if (strcasecmp(cand.xciPath.c_str(), nextPath.c_str()) == 0) {
                            beginMount(cand);
                            break;
                        }
                    }
                }
            }
            app().requestRedraw();
        }
    } else {
        const bool showMountedSlot = (m_category == Category::Cartridges) &&
                                     (m_state == FlowState::Mounted) &&
                                     (activeSel() == findMountedCartridgeIndex());
        const float target = showMountedSlot ? 1.f : 0.f;
        const float speed = showMountedSlot ? (clampedDt / 0.24f) : (clampedDt / 0.22f);
        if (m_slotVis < target) m_slotVis = std::min(target, m_slotVis + speed);
        else if (m_slotVis > target) m_slotVis = std::max(target, m_slotVis - speed);

        if (m_insertT < target) m_insertT = std::min(target, m_insertT + speed);
        else if (m_insertT > target) m_insertT = std::max(target, m_insertT - speed);
    }

    // 3. Smooth scroll & category pill interpolation
    m_topBar.update(clampedDt, m_category);
    if (!m_touchDragging) {
        const float targetScroll = static_cast<float>(activeSel());
        const float k = 1.f - std::exp(-12.5f * clampedDt);
        activeScroll() += (targetScroll - activeScroll()) * k;
        if (std::abs(targetScroll - activeScroll()) < 0.001f) activeScroll() = targetScroll;
    }

    // 4. Upload up to 2 decoded textures per frame on GPU thread
    if (m_artCache.pumpUploads(app().gpu(), app().renderer(), m_time, 2)) {
        app().requestRedraw();
    }

    // 5. Handle inputs (user picker -> overlay -> main carousel)
    auto& in = app().input();
    in.mergeRightStick();

    if (m_userPickerOpen) {
        updateUserPickerInput();
        return;
    }
    if (m_overlayOpen) {
        updateOverlayInput();
        return;
    }

    if (m_state == FlowState::Mounting || m_state == FlowState::Ejecting || m_state == FlowState::Launching) {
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

    if (in.isDown(B::A)) {
        if (m_rDown) m_rConsumed = true;
        if (const cards::Game* g = focusedItem()) {
            const cards::Game copy = *g;
            if (m_category == Category::Cartridges) {
                if (m_xci.isMounted(copy)) {
                    launchMountedCartridge(copy);
                } else if (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0) {
                    beginEject(copy.xciPath);
                } else {
                    beginMount(copy);
                }
            } else if (m_category == Category::InstalledApps) {
                launchInstalledApp(copy, /*titleOverride=*/false);
            } else {
                launchAppletNro(copy);
            }
        }
        return;
    }

    if (in.isDown(B::B)) {
        if (m_rDown) m_rConsumed = true;
        if (m_category == Category::Cartridges &&
            (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0)) {
            beginEject();
        }
        return;
    }

    if (in.isDown(B::X)) {
        if (m_rDown) m_rConsumed = true;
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
    if (in.touchDown()) {
        const float ty = in.touchY();
        m_touchOnCarousel = (ty > 140.f && ty < 680.f);
        m_touchDragging = false;
        m_touchStartScroll = activeScroll();
    }
    if (in.isTouching() && m_touchOnCarousel && !activeList().empty()) {
        const float dx = in.touchX() - in.touchStartX();
        if (!m_touchDragging && std::abs(dx) > 16.f) m_touchDragging = true;
        if (m_touchDragging) {
            const float last = static_cast<float>(activeList().size() - 1);
            activeScroll() = std::clamp(m_touchStartScroll - dx / 220.f, -0.35f, last + 0.35f);
            const int near = std::clamp(static_cast<int>(std::lround(activeScroll())), 0, static_cast<int>(last));
            if (near != activeSel()) selectIndex(near, true);
        }
    }
    if (in.touchUp()) {
        if (m_touchDragging) {
            m_touchDragging = false;
        } else {
            const float tx = in.touchX();
            const float ty = in.touchY();
            const int tabHit = m_topBar.hitTestTab(tx, ty);
            if (tabHit >= 0) {
                setCategory(static_cast<Category>(tabHit));
            } else if (m_touchOnCarousel && !activeList().empty()) {
                const ArtStyle style = (m_category == Category::Cartridges)
                    ? ArtStyle::Cartridge : ArtStyle::SquareIcon;
                const int hit = m_carousel.hitTest(tx, ty, static_cast<int>(activeList().size()),
                                                   activeScroll(), style);
                if (hit >= 0) {
                    if (hit != activeSel()) {
                        selectIndex(hit, true);
                    } else if (const cards::Game* g = focusedItem()) {
                        const cards::Game copy = *g;
                        if (m_category == Category::Cartridges) {
                            if (m_xci.isMounted(copy)) launchMountedCartridge(copy);
                            else if (m_state == FlowState::Mounted) beginEject(copy.xciPath);
                            else beginMount(copy);
                        } else if (m_category == Category::InstalledApps) {
                            launchInstalledApp(copy, in.isHeld(B::R));
                        } else {
                            launchAppletNro(copy);
                        }
                    }
                }
            }
        }
        m_touchOnCarousel = false;
    }
}

void XciFlowActivity::drawBackground(nxui::Renderer& r) {
    r.drawGradientRect({0.f, 0.f, 1280.f, 720.f},
                       nxui::Color(0.115f, 0.125f, 0.145f, 1.f),
                       nxui::Color(0.055f, 0.060f, 0.072f, 1.f));
    r.drawCircle({640.f, 340.f}, 420.f, nxui::Color(0.20f, 0.24f, 0.30f, 0.06f), 48);
    r.drawCircle({640.f, 340.f}, 240.f, nxui::Color(0.24f, 0.28f, 0.36f, 0.05f), 40);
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
    const char* hint = "Pulsa [X] para re-escanear  •  [+] Menu";
    const nxui::Vec2 hsz = m_subFont.measure(hint);
    r.drawText(hint, {(1280.f - hsz.x * 0.85f) * 0.5f, 418.f}, &m_subFont,
               nxui::Color(0.45f, 0.50f, 0.58f, 0.85f * m_introAlpha), 0.85f);
}

void XciFlowActivity::drawToast(nxui::Renderer& r) {
    if (m_toastTimer <= 0.f || m_toastMsg.empty()) return;
    const float a = std::clamp(m_toastTimer * 2.5f, 0.f, 1.f);
    const nxui::Vec2 sz = m_subFont.measure(m_toastMsg);
    const float padX = 28.f;
    const float w = std::min(900.f, sz.x * 0.9f + padX * 2.f);
    const float h = 44.f;
    const nxui::Rect box{(1280.f - w) * 0.5f, 650.f, w, h};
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

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.78f));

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
    r.drawRoundedRect(box, nxui::Color(0.10f, 0.115f, 0.145f, 0.98f), 24.f);
    r.drawRoundedRectOutline(box, nxui::Color(0.34f, 0.42f, 0.54f, 0.72f), 24.f, 1.8f);

    const std::string title = "Selecciona un usuario";
    const nxui::Vec2 tsz = m_titleFont.measure(title);
    r.drawText(title, {boxX + (boxW - tsz.x * 0.85f) * 0.5f, boxY + 26.f}, &m_titleFont,
               nxui::Color(0.96f, 0.97f, 1.f, 1.f), 0.85f);

    if (!m_userPickerSubtitle.empty()) {
        std::string sub = m_userPickerSubtitle;
        if (sub.size() > 46) sub = sub.substr(0, 44) + "...";
        const nxui::Vec2 ssz = m_subFont.measure(sub);
        r.drawText(sub, {boxX + (boxW - ssz.x * 0.90f) * 0.5f, boxY + 68.f}, &m_subFont,
                   nxui::Color(0.62f, 0.68f, 0.78f, 0.95f), 0.90f);
    }

    r.drawRect({boxX + 32.f, boxY + 104.f, boxW - 64.f, 1.f}, nxui::Color(0.30f, 0.34f, 0.42f, 0.45f));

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

        if (sel) {
            r.drawRoundedRect({avRect.x - 6.f, avRect.y - 6.f, avRect.width + 12.f, avRect.height + 12.f},
                              nxui::Color(0.16f, 0.64f, 1.f, 0.28f), 26.f);
        }

        if (u.avatarTex && u.avatarTex->valid()) {
            r.drawTextureRounded(u.avatarTex.get(), avRect, 20.f,
                                 sel ? nxui::Color::white() : nxui::Color(0.84f, 0.86f, 0.90f, 0.92f));
        } else {
            r.drawRoundedRect(avRect, nxui::Color(0.18f, 0.21f, 0.27f, 1.f), 20.f);
            std::string initial = u.name.empty() ? "?" : u.name.substr(0, 1);
            const nxui::Vec2 isz = m_titleFont.measure(initial);
            r.drawText(initial, {cx - isz.x * 0.5f, cy - isz.y * 0.5f}, &m_titleFont,
                       nxui::Color(0.90f, 0.94f, 1.f, 0.95f), 1.f);
        }

        r.drawRoundedRectOutline(avRect,
                                 sel ? nxui::Color(0.36f, 0.82f, 1.f, 1.f)
                                     : nxui::Color(0.38f, 0.42f, 0.50f, 0.55f),
                                 20.f, sel ? 3.5f : 1.6f);

        std::string uname = u.name.empty() ? "Usuario" : u.name;
        if (uname.size() > 14) uname = uname.substr(0, 12) + "..";
        const float nScale = sel ? 0.92f : 0.84f;
        const nxui::Vec2 nsz = m_subFont.measure(uname);
        r.drawText(uname, {cx - nsz.x * nScale * 0.5f, avRect.bottom() + 12.f}, &m_subFont,
                   sel ? nxui::Color(0.98f, 0.99f, 1.f, 1.f) : nxui::Color(0.70f, 0.74f, 0.82f, 0.90f),
                   nScale);
    }

    const char* footer = "[A] Iniciar   •   [B] Cancelar";
    const nxui::Vec2 fsz = m_subFont.measure(footer);
    r.drawText(footer, {boxX + (boxW - fsz.x * 0.84f) * 0.5f, box.bottom() - 36.f}, &m_subFont,
               nxui::Color(0.58f, 0.64f, 0.74f, 0.92f), 0.84f);
}

void XciFlowActivity::drawOverlay(nxui::Renderer& r) {
    if (!m_overlayOpen || m_overlayItems.empty()) return;

    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, 0.72f));

    const int n = static_cast<int>(m_overlayItems.size());
    const float boxW = 540.f;
    const float rowH = 54.f;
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
                              : (opt.danger ? nxui::Color(1.f, 0.56f, 0.56f, 0.95f)
                                            : nxui::Color(0.86f, 0.89f, 0.94f, 0.94f));
        const nxui::Vec2 lsz = m_subFont.measure(opt.label);
        r.drawText(opt.label, {row.x + 20.f, row.y + (row.height - lsz.y * 0.92f) * 0.5f},
                   &m_subFont, col, 0.92f);
    }
}

void XciFlowActivity::onRender(nxui::Renderer& r) {
    if (m_asleep) return;

    drawBackground(r);

    std::string title;
    std::string subtitle;
    const int mountedIdx = findMountedCartridgeIndex();
    if (const cards::Game* cur = focusedItem()) {
        title = cur->name;
    }

    if (m_category == Category::Cartridges) {
        if (m_state == FlowState::Mounting) {
            subtitle = "Montando cartucho virtual...";
        } else if (m_state == FlowState::Ejecting) {
            subtitle = "Desmontando cartucho...";
        } else if (m_state == FlowState::Mounted && mountedIdx >= 0 && mountedIdx != activeSel()) {
            subtitle = "Montado: " + m_lists[0][static_cast<std::size_t>(mountedIdx)].name;
        }
    }

    m_topBar.draw(r, &m_tabFont, &m_titleFont, &m_subFont, m_category, title, subtitle, m_introAlpha);

    const auto& list = activeList();
    if (list.empty()) {
        drawEmptyState(r);
    } else {
        FlowCarousel::RenderParams params;
        params.style = (m_category == Category::Cartridges) ? ArtStyle::Cartridge : ArtStyle::SquareIcon;
        params.scroll = activeScroll();
        params.focusIndex = activeSel();
        params.mountedIndex = (m_category == Category::Cartridges) ? mountedIdx : -1;
        params.slotVis = (m_category == Category::Cartridges) ? m_slotVis : 0.f;
        params.insertT = (m_category == Category::Cartridges) ? m_insertT : 0.f;
        params.nowSec = m_time;
        params.alpha = m_introAlpha;

        if (m_ledErrorTimer > 0.f) {
            params.ledMode = SlotLedMode::Error;
        } else if (m_state == FlowState::Mounting) {
            params.ledMode = SlotLedMode::Mounting;
        } else if (m_state == FlowState::Ejecting) {
            params.ledMode = SlotLedMode::Ejecting;
        } else if (m_state == FlowState::Mounted) {
            params.ledMode = SlotLedMode::Mounted;
        } else {
            params.ledMode = SlotLedMode::Off;
        }

        m_carousel.draw(r, list, m_artCache, m_slotView, params);
    }

    drawToast(r);
    drawOverlay(r);
    drawUserPicker(r);
}

} // namespace xciflow
