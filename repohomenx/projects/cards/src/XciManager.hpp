#pragma once

#include "Library.hpp"
#include "vgc/vgc_v2_data.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace cards {

enum class XciFilter {
    All = 0,
    Sd  = 1,
    Usb = 2,
};

struct XciStorageSummary {
    bool sdConnected = false;
    bool sdHasSpace = false;
    std::uint64_t sdFreeBytes = 0;
    std::uint64_t sdTotalBytes = 0;
    std::uint64_t sdUsedBytes = 0;
    float sdUsedRatio = 0.f;

    bool usbConnected = false;
    bool usbHasSpace = false;
    bool usbFat32Only = false;
    std::uint64_t usbFreeBytes = 0;
    std::uint64_t usbTotalBytes = 0;
    std::uint64_t usbUsedBytes = 0;
    float usbUsedRatio = 0.f;
    std::string fat32DeviceName;

    int sdCount = 0;
    int usbCount = 0;
    int totalCount = 0;
};

struct XciMountResult {
    bool ok = false;
    std::uint64_t launchTitleId = 0;
    std::string status;
};

// Thread-safe bridge between CardsActivity and the StratosNX XCI Loader (VGC) core.
// Reuses vgc_core, vgc_debug, vgc_usb_state, and vgc_v2_data verbatim so CardsNX
// has full parity with XCI Loader NX (SD + USB NTFS/exFAT scan, hot-plug, VGCB
// cover/NACP cache, Update/DLC detection, sysmodule mount/eject, and safe SD<->USB move).
class XciManager {
public:
    using ProgressCb = std::function<void(const std::string&)>;

    XciManager();
    ~XciManager();

    XciManager(const XciManager&) = delete;
    XciManager& operator=(const XciManager&) = delete;

    void init();
    void shutdown();

    // Quick startup list from sdmc:/config/CardsNX/xci_list.json so HOME opens instantaneously.
    std::vector<Game> loadQuickList(XciFilter filter) const;
    void saveQuickList() const;

    // Fast microSD-only helpers (ZERO USB I/O) to avoid freezing HOME return when a game is running.
    static bool peekUsbStateHeader(bool& outFileExists, std::uint32_t& outGen);
    static std::uint64_t computeSdGamesFingerprint();
    static bool hasRescanFlag();
    static void clearRescanFlag();
    bool loadQuickStorageCache(XciStorageSummary& outSummary, bool& outUsbValid, std::uint32_t& outUsbGen,
                               std::uint64_t* outSdFingerprint = nullptr) const;
    void seedQuickUsbState(bool usbValid, std::uint32_t usbGen, const XciStorageSummary& cachedSummary,
                           std::uint64_t sdFingerprint = 0);
    static void refreshSdStorageOnly(XciStorageSummary& ioSummary);

    // Full SD (/games, /xci, /) + USB (vgc_usb_state.bin) scan. Safe on worker thread.
    void rescan(bool forceRefreshCache, const ProgressCb& cb = {});

    // Non-blocking 12-byte generation poll of vgc_usb_state.bin; rescans if changed.
    bool pollUsbHotplug(const ProgressCb& cb = {});

    void refreshStorageStats();
    void refreshMountedState();

    std::vector<Game> games(XciFilter filter) const;
    XciStorageSummary summary() const;
    bool canAccessUsb() const;

    bool isMounted(const Game& g) const;
    bool isPathMounted(const std::string& xciPath, std::uint64_t titleId = 0) const;
    std::string mountedPath() const;
    std::uint64_t mountedTitleId() const;

    // Copies the 256x256 RGBA8888 cover decoded from Control NCA / VGCB cache / .jpg.
    bool copyCoverRgba(const std::string& xciPath, std::vector<std::uint8_t>& outRgba, int& outW, int& outH) const;

    // Mounts the XCI through sysmodule 4200000000000562 + fs.mitm and verifies HOS GameCard registration.
    XciMountResult mount(const std::string& xciPath, const ProgressCb& cb = {},
                         std::uint64_t fallbackTitleId = 0, std::uint64_t fallbackPackageId = 0);

    // Cleanly ejects the virtual cartridge through sysmodule + fs.mitm.
    std::string unmount();

    // Safe bidirectional SD <-> USB exFAT move (validates USB, mounted, space+50MB, FAT32 4GB, collisions).
    bool prepareMove(const std::string& xciPath, VgcV2MovePlan& outPlan, std::string& errTitle, std::string& errMsg);
    void executeMove(VgcV2MoveJob& job);
    void applyMoved(const std::string& oldPath, const VgcV2MovePlan& plan);

    static std::string formatBytes(std::uint64_t bytes);
    static const char* filterName(XciFilter filter);
    static const char* usbFsName(std::uint8_t fsType);
    static const char* cardSizeName(std::uint8_t romSizeCode);

private:
    static Game entryToGame(const VgcV2GameEntry& e, int order);
    static bool isValidAppTitleId(std::uint64_t tid);
    int findIndexLocked(const std::string& xciPath) const;
    void refreshMountedStateLocked();

    mutable std::mutex m_mutex;
    mutable std::mutex m_mountedMutex;
    VgcV2Catalog m_catalog{};
    bool m_initialized = false;
    bool m_scanned = false;
    std::atomic<bool> m_lastUsbValid{false};
    std::atomic<std::uint32_t> m_lastUsbGen{0};
    std::atomic<std::uint64_t> m_lastSdFingerprint{0};
    std::atomic<std::uint32_t> m_sdPollCounter{0};
    std::uint64_t m_mountedTitleId = 0;
    std::string m_mountedPath;
};

} // namespace cards
