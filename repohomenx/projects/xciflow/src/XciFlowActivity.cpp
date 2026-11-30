#include "XciFlowActivity.hpp"
#include "InstalledAppsFilter.hpp"

#include <nxui/Application.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Input.hpp>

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

constexpr const char* kFrontendFile = "sdmc:/config/SwitchU/frontend.txt";
constexpr const char* kNxToggleNro  = "sdmc:/switch/NXToggle/NXToggle.nro";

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

} // namespace

XciFlowActivity::XciFlowActivity(std::uint64_t suspendedId, bool appRunning,
                                 bool atBoot, bool fromApplet)
    : m_startSuspended(suspendedId),
      m_startRunning(appRunning),
      m_atBoot(atBoot),
      m_fromApplet(fromApplet) {}

bool XciFlowActivity::onCreate() {
#ifdef SWITCHU_MENU
    pdmqryInitialize();
    m_launcher.init({
        [this]() { m_audio.play("hide_modal"); },
        [this]() { app().requestExit(); },
        []() { return R_SUCCEEDED(fsdevCommitDevice("sdmc")); },
    });
    m_launcher.setStartupStatus(m_startSuspended, m_startRunning);
    AppletLauncher::installBundledApps();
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

    // Initialize XCI Loader NX bridge and load instant quick list
    initDefaultUser();
    m_xci.init();
    m_lists[0] = m_xci.loadQuickList(cards::XciFilter::All);

    // Load cached installed titles & .nro apps immediately for instant first frame
    std::vector<cards::Game> cachedGames, cachedHb;
    if (cards::loadLists(cachedGames, cachedHb)) {
        m_rawInstalledGames = std::move(cachedGames);
        m_lists[2] = filterAppletNroApps(cachedHb);
        rebuildFilteredInstalled();
    }

    // Start async texture compositor & SFX
    m_artCache.start(&m_xci, fontBold);
    m_audio.setMusic(false, 0);
    m_audio.setSounds(true, 80);
    m_audio.start();

    // Detect if a virtual cartridge is already mounted when HomeNX starts
    m_xci.refreshMountedState();
    syncMountedCartridgeState(/*focusIfMounted=*/true);

    // Kick off non-blocking background refresh of XCI (SD + USB) and HOS lists
    startInitialScans();

    m_artCache.prefetch(activeList(), activeSel(),
                        m_category == Category::Cartridges ? ArtStyle::Cartridge : ArtStyle::SquareIcon);

    app().requestRedraw();
    return true;
}

void XciFlowActivity::onDestroy() {
    m_artCache.stop();

    if (m_mountJob.valid()) m_mountJob.wait();
    if (m_ejectJob.valid()) m_ejectJob.wait();
    if (m_xciScanJob.valid()) m_xciScanJob.wait();
    if (m_listsJob.valid()) m_listsJob.wait();
    if (m_usbPollJob.valid()) m_usbPollJob.wait();

    m_xci.shutdown();
    m_audio.stop();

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

    // Focus the target cartridge cleanly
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

    // If the currently mounted cartridge is suspended in memory, ask to close it first.
    const std::uint64_t running = runningTitleId();
    const std::uint64_t mountedTid = m_xci.mountedTitleId();
    if (running != 0 && mountedTid != 0 && (running & ~0xFFFULL) == (mountedTid & ~0xFFFULL)) {
        openConfirmClose(running, thenMountPath.empty() ? "desmontar el cartucho" : "cambiar de cartucho",
                         [this, thenMountPath]() { beginEject(thenMountPath); });
        return;
    }

    // Center on mounted cartridge so the user sees the physical ejection animation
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
    m_state = FlowState::Launching;
    m_audio.play("launch_game");
    AppletLauncher::restoreHbmenu();
    if (!m_launcher.requestLaunch(tid, defaultUserUid())) {
        m_state = FlowState::Mounted;
        showToast("No se pudo iniciar el cartucho montado", true);
        return;
    }
    m_launcher.closeForLaunch();
#else
    (void)tid;
    showToast("Cartucho montado! Pulsa HOME para iniciarlo", false);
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

    m_state = FlowState::Launching;
    m_audio.play("launch_game");
    // Ensure user's real sdmc:/hbmenu.nro is restored so Atmosphère R+A Title Override opens hbmenu directly.
    AppletLauncher::restoreHbmenu();
    // Immediate launch without slow transition so holding R stays active when Atmosphere loader reads HID.
    if (!m_launcher.requestLaunch(g.id, defaultUserUid())) {
        m_state = (findMountedCartridgeIndex() >= 0) ? FlowState::Mounted : FlowState::Idle;
        showToast("No se pudo abrir la aplicacion", true);
        return;
    }
    m_launcher.closeForLaunch();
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

void XciFlowActivity::launchAppletNro(const cards::Game& g) {
    if (g.path.empty()) return;
    m_audio.play("activation");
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

void XciFlowActivity::initDefaultUser() {
    m_selectedUid = {};
    m_selectedUserName.clear();
#ifdef __SWITCH__
    AccountUid uids[8]{};
    s32 count = 0;
    const bool listed = R_SUCCEEDED(accountListAllUsers(uids, 8, &count)) && count > 0;

    // 1. Honor saved user preference from CardsNX settings.json if present and valid on console.
    try {
        std::ifstream in("sdmc:/config/CardsNX/settings.json");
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
                            if (uids[i].uid[0] == parsed.uid[0] && uids[i].uid[1] == parsed.uid[1]) {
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

    // Resolve human-readable profile name for the quick menu.
    if (accountUidIsValid(&m_selectedUid)) {
        const auto users = cards::listUsers();
        for (const auto& u : users) {
            if (u.uid.uid[0] == m_selectedUid.uid[0] && u.uid.uid[1] == m_selectedUid.uid[1]) {
                m_selectedUserName = u.name;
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

void XciFlowActivity::openUserPicker() {
    const auto users = cards::listUsers();
    if (users.empty()) {
        showToast("No se encontraron perfiles de usuario", true);
        return;
    }
    m_overlayTitle = "Seleccionar perfil";
    m_overlayItems.clear();
    m_overlaySel = 0;
    for (std::size_t i = 0; i < users.size(); ++i) {
        const auto u = users[i];
        const bool isCurrent = (u.uid.uid[0] == m_selectedUid.uid[0] && u.uid.uid[1] == m_selectedUid.uid[1]);
        if (isCurrent) m_overlaySel = static_cast<int>(i);
        const std::string label = isCurrent ? (u.name + "  (activo)") : u.name;
        m_overlayItems.push_back({label, [this, u]() {
            m_selectedUid.uid[0] = u.uid.uid[0];
            m_selectedUid.uid[1] = u.uid.uid[1];
            m_selectedUserName = u.name;
            closeOverlay();
            showToast("Perfil activo: " + u.name);
        }, false});
    }
    m_overlayOpen = true;
    app().requestRedraw();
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
    if (!m_selectedUserName.empty()) {
        m_overlayItems.push_back({"Perfil: " + m_selectedUserName, [this]() {
            openUserPicker();
        }, false});
    }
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
    if (!m_menuReadySent && m_time > 0.05f) {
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

    m_audio.update();
    if (m_introAlpha < 1.f) {
        m_introAlpha = std::min(1.f, m_introAlpha + clampedDt * 4.5f);
    }
    if (m_ledErrorTimer > 0.f) m_ledErrorTimer = std::max(0.f, m_ledErrorTimer - clampedDt);
    if (m_toastTimer > 0.f) m_toastTimer = std::max(0.f, m_toastTimer - clampedDt);

    // 1. Poll background jobs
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
        m_artCache.invalidateStyle(ArtStyle::Cartridge);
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
    if (m_hotplugTimer >= 1.8f && !m_usbPollJob.valid() && !m_xciScanJob.valid() &&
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
            m_artCache.invalidateStyle(ArtStyle::Cartridge);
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
        // Smoothly show/hide bottom reader slot depending on whether focused item is the mounted cartridge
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

    // 5. Handle inputs (overlay first, then main carousel)
    auto& in = app().input();
    in.mergeRightStick();

    if (m_overlayOpen) {
        updateOverlayInput();
        return;
    }

    // Lock navigation inputs while Mounting / Ejecting / Launching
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

    // Check R+A combo BEFORE anything else when in Apps instaladas
    if (in.isDown(B::A) && in.isHeld(B::R)) {
        m_rConsumed = true;
        if (m_category == Category::InstalledApps) {
            if (const cards::Game* g = focusedItem()) {
                launchInstalledApp(*g, /*titleOverride=*/true);
            }
            return;
        }
    }

    // L switches immediately to previous category (no conflict with Title Override)
    if (in.isDown(B::L)) {
        m_rConsumed = true;
        switchCategory(-1);
        return;
    }

    // R switches to next category ONLY on clean short release (never when held for R+A!)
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

    // Action A (normal press, or R+A outside InstalledApps)
    if (in.isDown(B::A)) {
        if (m_rDown) m_rConsumed = true;
        if (const cards::Game* g = focusedItem()) {
            const cards::Game copy = *g;
            if (m_category == Category::Cartridges) {
                if (m_xci.isMounted(copy)) {
                    launchMountedCartridge(copy);
                } else if (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0) {
                    // Auto-eject currently mounted cartridge, then mount the newly chosen one (A2)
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

    // Action B: eject mounted cartridge when in Cartuchos
    if (in.isDown(B::B)) {
        if (m_rDown) m_rConsumed = true;
        if (m_category == Category::Cartridges &&
            (m_state == FlowState::Mounted || !m_xci.mountedPath().empty() || m_xci.mountedTitleId() != 0)) {
            beginEject();
        }
        return;
    }

    // X: quick rescan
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

    // Plus (+): minimalist quick menu (A3)
    if (in.isDown(B::Plus)) {
        if (m_rDown) m_rConsumed = true;
        openQuickMenu();
        return;
    }

    // Touch controls: tap tabs, drag carousel, tap centered item
    if (in.touchDown()) {
        const float tx = in.touchX();
        const float ty = in.touchY();
        m_touchOnCarousel = (ty > 140.f && ty < 680.f);
        m_touchDragging = false;
        m_touchStartScroll = activeScroll();
        (void)tx;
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
    // Clean minimalist dark slate gradient matching reference captures
    r.drawGradientRect({0.f, 0.f, 1280.f, 720.f},
                       nxui::Color(0.115f, 0.125f, 0.145f, 1.f),
                       nxui::Color(0.055f, 0.060f, 0.072f, 1.f));
    // Very subtle radial studio spotlight behind the center carousel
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

void XciFlowActivity::drawOverlay(nxui::Renderer& r) {
    if (!m_overlayOpen || m_overlayItems.empty()) return;

    // Dim backdrop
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

    // Prepare focused title and optional subtle subtitle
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

    // 3D Carousel (Cartridges or Square Icons)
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
}

} // namespace xciflow
