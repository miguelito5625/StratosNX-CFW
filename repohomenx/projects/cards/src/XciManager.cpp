#include "XciManager.hpp"
#include "vgc/vgc_debug.h"
#include "Settings.hpp"

#include <nlohmann/json.hpp>
#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <strings.h>

namespace cards {
namespace {

constexpr const char* kQuickListPath = "sdmc:/config/CardsNX/xci_list.json";

struct ProgressTrampoline {
    const XciManager::ProgressCb* cb = nullptr;
    static void invoke(const char* msg, void* userdata) {
        auto* self = static_cast<ProgressTrampoline*>(userdata);
        if (self && self->cb && *self->cb && msg) (*self->cb)(msg);
    }
};

} // namespace

XciManager::XciManager() {
    vgcV2CatalogInit(&m_catalog);
}

XciManager::~XciManager() {
    shutdown();
}

void XciManager::init() {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (m_initialized) return;
    vgcV2CatalogInit(&m_catalog);
    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    refreshMountedStateLocked();
    m_initialized = true;
}

void XciManager::shutdown() {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_initialized) return;
    vgcV2CatalogFree(&m_catalog);
    m_scanned = false;
    m_initialized = false;
}

bool XciManager::isValidAppTitleId(std::uint64_t tid) {
    return tid >= 0x0100000000010000ULL && tid <= 0x01FFFFFFFFFFF000ULL;
}

int XciManager::findIndexLocked(const std::string& xciPath) const {
    if (xciPath.empty()) return -1;
    for (int i = 0; i < m_catalog.count; ++i) {
        if (strcasecmp(m_catalog.games[i].path, xciPath.c_str()) == 0) return i;
    }
    return -1;
}

void XciManager::refreshMountedStateLocked() {
    VgcV2MountedState mst{};
    const bool ok = vgcV2ReadMountedState(&mst);
    std::lock_guard<std::mutex> mlk(m_mountedMutex);
    if (ok) {
        m_mountedTitleId = mst.title_id;
        m_mountedPath = mst.xci_path;
    } else {
        m_mountedTitleId = 0;
        m_mountedPath.clear();
    }
}

void XciManager::refreshMountedState() {
    refreshMountedStateLocked();
}

Game XciManager::entryToGame(const VgcV2GameEntry& e, int order) {
    Game g;
    g.xciPath = e.path;
    g.id = xciId(g.xciPath);
    g.xciTitleId = isValidAppTitleId(e.title_id) ? (e.title_id & ~0xFFFULL) : 0ULL;
    g.xciPackageId = e.package_id;
    g.name = e.title_name[0] ? e.title_name : e.filename;
    g.author = e.publisher[0] ? e.publisher : "Nintendo Switch";
    g.version = e.update_version[0] ? e.update_version : (e.version[0] ? e.version : "v1.0.0");
    g.xciSizeBytes = e.display_total_bytes ? e.display_total_bytes : e.size_bytes;
    g.xciCartCode = e.cart_code;
    g.xciUsbLabel = e.usb_vol_label;
    g.xciLatestVersion = e.latest_version;
    g.xciNcaCount = e.nca_count;
    g.xciPartitionCount = e.partition_count;
    g.xciDlcCount = e.dlc_count;
    g.xciUsbFsType = e.usb_fs_type;
    g.xciRomSizeCode = e.rom_size_code;
    g.xciIsUsb = e.is_usb;
    g.xciIsSplit = e.is_split;
    g.xciValid = e.valid_xci;
    g.xciHasUpdate = e.has_installed_update;
    g.xciHasAvailableUpdate = e.has_available_update;
    g.xciHasDlc = e.has_dlc;
    g.xciParseError = e.parse_error;
    g.homebrew = false;
    g.order = order;
    return g;
}

std::vector<Game> XciManager::loadQuickList(XciFilter filter) const {
    std::vector<Game> out;
    try {
        std::ifstream in(kQuickListPath);
        if (!in) return out;
        const auto j = nlohmann::json::parse(in);
        if (!j.is_array()) return out;
        int order = 0;
        for (const auto& item : j) {
            Game g;
            g.xciPath = item.value("xciPath", std::string());
            if (g.xciPath.empty()) continue;
            g.xciIsUsb = item.value("isUsb", false);
            if (filter == XciFilter::Sd && g.xciIsUsb) continue;
            if (filter == XciFilter::Usb && !g.xciIsUsb) continue;
            g.id = xciId(g.xciPath);
            g.xciTitleId = item.value("titleId", std::uint64_t{0});
            g.xciPackageId = item.value("packageId", std::uint64_t{0});
            g.name = item.value("name", std::string());
            g.author = item.value("author", std::string("Nintendo Switch"));
            g.version = item.value("version", std::string("v1.0.0"));
            g.xciSizeBytes = item.value("size", std::uint64_t{0});
            g.xciCartCode = item.value("cartCode", std::string());
            g.xciUsbLabel = item.value("usbLabel", std::string());
            g.xciLatestVersion = item.value("latestVer", std::string());
            g.xciNcaCount = item.value("ncaCount", std::uint32_t{0});
            g.xciPartitionCount = item.value("partCount", std::uint32_t{0});
            g.xciDlcCount = item.value("dlcCount", std::uint32_t{0});
            g.xciUsbFsType = static_cast<std::uint8_t>(item.value("usbFs", 0));
            g.xciRomSizeCode = static_cast<std::uint8_t>(item.value("romSize", 0));
            g.xciIsSplit = item.value("isSplit", false);
            g.xciValid = item.value("valid", true);
            g.xciHasUpdate = item.value("hasUpd", false);
            g.xciHasAvailableUpdate = item.value("hasAvailUpd", false);
            g.xciHasDlc = item.value("hasDlc", false);
            g.homebrew = false;
            g.order = order++;
            out.push_back(std::move(g));
        }
    } catch (...) {
    }
    return out;
}

void XciManager::saveQuickList() const {
    nlohmann::json arr = nlohmann::json::array();
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (int i = 0; i < m_catalog.count; ++i) {
            const Game g = entryToGame(m_catalog.games[i], i);
            arr.push_back({
                {"xciPath", g.xciPath},
                {"titleId", g.xciTitleId},
                {"packageId", g.xciPackageId},
                {"name", g.name},
                {"author", g.author},
                {"version", g.version},
                {"size", g.xciSizeBytes},
                {"cartCode", g.xciCartCode},
                {"usbLabel", g.xciUsbLabel},
                {"latestVer", g.xciLatestVersion},
                {"ncaCount", g.xciNcaCount},
                {"partCount", g.xciPartitionCount},
                {"dlcCount", g.xciDlcCount},
                {"usbFs", g.xciUsbFsType},
                {"romSize", g.xciRomSizeCode},
                {"isUsb", g.xciIsUsb},
                {"isSplit", g.xciIsSplit},
                {"valid", g.xciValid},
                {"hasUpd", g.xciHasUpdate},
                {"hasAvailUpd", g.xciHasAvailableUpdate},
                {"hasDlc", g.xciHasDlc},
            });
        }
    }
    writeLater(kQuickListPath, arr.dump());
}

void XciManager::rescan(bool forceRefreshCache, const ProgressCb& cb) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_initialized) {
            vgcV2CatalogInit(&m_catalog);
            vgcInitLogging(VGC_UNIFIED_LOG_PATH);
            m_initialized = true;
        }
        ProgressTrampoline tramp{cb ? &cb : nullptr};
        vgcV2CatalogRescan(&m_catalog, forceRefreshCache, cb ? &ProgressTrampoline::invoke : nullptr, &tramp);
        refreshMountedStateLocked();
        m_scanned = true;
        vgcLog("[CardsNX-XCI] Catalogo listo: %d XCI (%d microSD, %d USB, usb_ok=%d).",
               m_catalog.count, m_catalog.sd_count, m_catalog.usb_count,
               vgcV2CanAccessUsb(&m_catalog) ? 1 : 0);
    }
    saveQuickList();
}

bool XciManager::pollUsbHotplug(const ProgressCb& cb) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_initialized || !m_scanned) return false;
        int dummySel = 0;
        ProgressTrampoline tramp{cb ? &cb : nullptr};
        changed = vgcV2CatalogPollUsbHotplug(&m_catalog, &dummySel, cb ? &ProgressTrampoline::invoke : nullptr, &tramp);
        if (changed) refreshMountedStateLocked();
    }
    if (changed) saveQuickList();
    return changed;
}

void XciManager::refreshStorageStats() {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_initialized) return;
    vgcV2RefreshStorageStats(&m_catalog);
}

std::vector<Game> XciManager::games(XciFilter filter) const {
    std::lock_guard<std::mutex> lk(m_mutex);
    std::vector<Game> out;
    out.reserve(static_cast<std::size_t>(std::max(0, m_catalog.count)));
    for (int i = 0; i < m_catalog.count; ++i) {
        const VgcV2GameEntry& e = m_catalog.games[i];
        if (filter == XciFilter::Sd && e.is_usb) continue;
        if (filter == XciFilter::Usb && !e.is_usb) continue;
        out.push_back(entryToGame(e, i));
    }
    return out;
}

XciStorageSummary XciManager::summary() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    XciStorageSummary s;
    s.sdConnected = m_catalog.sd_storage.connected;
    s.sdHasSpace = m_catalog.sd_storage.has_space_info;
    s.sdFreeBytes = m_catalog.sd_storage.free_bytes;
    s.sdTotalBytes = m_catalog.sd_storage.total_bytes;
    s.sdUsedBytes = m_catalog.sd_storage.used_bytes;
    s.sdUsedRatio = m_catalog.sd_storage.used_ratio;

    s.usbConnected = vgcV2CanAccessUsb(&m_catalog);
    s.usbHasSpace = m_catalog.usb_storage.has_space_info;
    s.usbFreeBytes = m_catalog.usb_storage.free_bytes;
    s.usbTotalBytes = m_catalog.usb_storage.total_bytes;
    s.usbUsedBytes = m_catalog.usb_storage.used_bytes;
    s.usbUsedRatio = m_catalog.usb_storage.used_ratio;
    s.usbFat32Only = m_catalog.usb_state_valid && m_catalog.usb_state.has_fat32_usb && !m_catalog.usb_state.has_usable_usb;
    s.fat32DeviceName = m_catalog.usb_state.fat32_device_name;

    s.sdCount = m_catalog.sd_count;
    s.usbCount = m_catalog.usb_count;
    s.totalCount = m_catalog.count;
    return s;
}

bool XciManager::canAccessUsb() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return vgcV2CanAccessUsb(&m_catalog);
}

bool XciManager::isPathMounted(const std::string& xciPath, std::uint64_t titleId) const {
    std::lock_guard<std::mutex> lk(m_mountedMutex);
    if (!m_mountedPath.empty()) {
        return !xciPath.empty() && strcasecmp(xciPath.c_str(), m_mountedPath.c_str()) == 0;
    }
    if (isValidAppTitleId(m_mountedTitleId) && isValidAppTitleId(titleId)) {
        return (m_mountedTitleId & ~0xFFFULL) == (titleId & ~0xFFFULL);
    }
    return false;
}

bool XciManager::isMounted(const Game& g) const {
    if (!g.isXci()) return false;
    return isPathMounted(g.xciPath, g.xciTitleId);
}

std::string XciManager::mountedPath() const {
    std::lock_guard<std::mutex> lk(m_mountedMutex);
    return m_mountedPath;
}

std::uint64_t XciManager::mountedTitleId() const {
    std::lock_guard<std::mutex> lk(m_mountedMutex);
    return m_mountedTitleId;
}

bool XciManager::copyCoverRgba(const std::string& xciPath, std::vector<std::uint8_t>& outRgba, int& outW, int& outH) const {
    std::lock_guard<std::mutex> lk(m_mutex);
    const int idx = findIndexLocked(xciPath);
    if (idx < 0) return false;
    const VgcV2GameEntry& e = m_catalog.games[idx];
    if (!e.has_real_cover || !e.cover_rgba) return false;
    const std::size_t bytes = static_cast<std::size_t>(VGC_V2_COVER_SIZE) * VGC_V2_COVER_SIZE * sizeof(std::uint32_t);
    outRgba.resize(bytes);
    std::memcpy(outRgba.data(), e.cover_rgba, bytes);
    outW = VGC_V2_COVER_SIZE;
    outH = VGC_V2_COVER_SIZE;
    return true;
}

XciMountResult XciManager::mount(const std::string& xciPath, const ProgressCb& cb,
                                 std::uint64_t fallbackTitleId, std::uint64_t fallbackPackageId) {
    XciMountResult res;
    VgcV2GameEntry entry{};
    bool found = false;
    {
        std::unique_lock<std::mutex> lk(m_mutex, std::try_to_lock);
        if (lk.owns_lock()) {
            const int idx = findIndexLocked(xciPath);
            if (idx >= 0) {
                entry = m_catalog.games[idx];
                found = true;
            }
        }
    }
    if (!found) {
        if (xciPath.empty()) {
            res.ok = false;
            res.status = "XCI file not found in catalog. Try rescanning.";
            return res;
        }
        std::snprintf(entry.path, sizeof(entry.path), "%s", xciPath.c_str());
        entry.title_id = fallbackTitleId;
        entry.package_id = fallbackPackageId;
        entry.valid_xci = true;
    }

    // Run mount completely outside m_mutex so the UI render thread never blocks on isMounted()/etc.
    auto tmpCat = std::make_unique<VgcV2Catalog>();
    std::memset(tmpCat.get(), 0, sizeof(VgcV2Catalog));
    ProgressTrampoline tramp{cb ? &cb : nullptr};
    res.ok = vgcV2MountGame(tmpCat.get(), &entry, cb ? &ProgressTrampoline::invoke : nullptr, &tramp);
    res.status = tmpCat->status_msg;
    refreshMountedStateLocked();

    if (res.ok) {
        std::uint64_t tid = isValidAppTitleId(entry.title_id) ? (entry.title_id & ~0xFFFULL) : 0ULL;
        const std::uint64_t curMountedTid = mountedTitleId();
        if (!tid && isValidAppTitleId(curMountedTid)) tid = curMountedTid & ~0xFFFULL;
#ifdef __SWITCH__
        if (!tid) {
            NcmContentMetaDatabase gcDb{};
            if (R_SUCCEEDED(ncmInitialize())) {
                if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&gcDb, NcmStorageId_GameCard))) {
                    NcmApplicationContentMetaKey keys[8]{};
                    s32 total = 0, written = 0;
                    if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&gcDb, &total, &written, keys, 8,
                                                                          NcmContentMetaType_Application)) && written > 0) {
                        std::uint64_t cand = keys[0].application_id & ~0xFFFULL;
                        if (!cand) cand = keys[0].key.id & ~0xFFFULL;
                        if (isValidAppTitleId(cand)) tid = cand;
                    }
                    ncmContentMetaDatabaseClose(&gcDb);
                }
                ncmExit();
            }
        }
#endif
        res.launchTitleId = tid;
        vgcLog("[CardsNX-XCI][MOUNT] OK path='%s' launch_tid=0x%016llX",
               xciPath.c_str(), static_cast<unsigned long long>(tid));
    }
    return res;
}

std::string XciManager::unmount() {
    // Run unmount outside m_mutex so the UI thread remains responsive.
    auto tmpCat = std::make_unique<VgcV2Catalog>();
    std::memset(tmpCat.get(), 0, sizeof(VgcV2Catalog));
    vgcV2UnmountGame(tmpCat.get());
    refreshMountedStateLocked();
    return tmpCat->status_msg[0] ? std::string(tmpCat->status_msg) : std::string("Virtual cartridge ejected");
}

bool XciManager::prepareMove(const std::string& xciPath, VgcV2MovePlan& outPlan, std::string& errTitle, std::string& errMsg) {
    std::lock_guard<std::mutex> lk(m_mutex);
    refreshMountedStateLocked();
    const int idx = findIndexLocked(xciPath);
    if (idx < 0) {
        errTitle = "XCI not found";
        errMsg = "Rescan microSD and USB before moving this game.";
        return false;
    }
    char tbuf[128]{};
    char mbuf[256]{};
    const std::uint64_t mTid = mountedTitleId();
    const std::string mPath = mountedPath();
    const bool ok = vgcV2PrepareMovePlan(&m_catalog, &m_catalog.games[idx], mTid, mPath.c_str(),
                                         &outPlan, tbuf, sizeof(tbuf), mbuf, sizeof(mbuf));
    if (!ok) {
        errTitle = tbuf;
        errMsg = mbuf;
    }
    return ok;
}

void XciManager::executeMove(VgcV2MoveJob& job) {
    // Runs without holding m_mutex so the UI stays responsive and can query progress/cancel.
    vgcV2ExecuteMoveJob(&job);
}

void XciManager::applyMoved(const std::string& oldPath, const VgcV2MovePlan& plan) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        const int idx = findIndexLocked(oldPath);
        if (idx >= 0) vgcV2ApplyMovedGame(&m_catalog, idx, &plan);
    }
    saveQuickList();
}

std::string XciManager::formatBytes(std::uint64_t bytes) {
    char buf[48]{};
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    if (bytes >= static_cast<std::uint64_t>(kGiB)) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / kGiB);
    } else {
        double mb = static_cast<double>(bytes) / kMiB;
        if (mb < 1.0 && bytes > 0) mb = 1.0;
        std::snprintf(buf, sizeof(buf), "%.0f MB", mb);
    }
    return buf;
}

const char* XciManager::filterName(XciFilter filter) {
    switch (filter) {
        case XciFilter::Sd:  return "microSD";
        case XciFilter::Usb: return "USB";
        case XciFilter::All:
        default:             return "All";
    }
}

const char* XciManager::usbFsName(std::uint8_t fsType) {
    return vgcUsbFsTypeToString(fsType);
}

const char* XciManager::cardSizeName(std::uint8_t romSizeCode) {
    return vgcCardSizeIdToString(romSizeCode);
}

} // namespace cards
