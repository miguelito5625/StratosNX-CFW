#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "vgc_sdmon.h"

namespace vgc_ovl {

constexpr std::size_t kMaxGames = 256;
constexpr std::uint64_t kSysmoduleProgramId = 0x4200000000000562ULL;
constexpr std::uint64_t kMk8dBaseTitleId    = 0x0100152000022000ULL;

struct GameEntry {
    char          path[512]{};
    char          title[128]{};
    char          version[24]{};
    std::uint64_t size_bytes    = 0;
    std::uint64_t title_id      = 0;
    std::uint64_t package_id    = 0;
    std::uint64_t cache_key     = 0;
    std::uint64_t secure_offset = 0;
    std::uint64_t secure_size   = 0;
    std::uint8_t  is_usb        = 0;
    std::uint8_t  usb_fs_type   = 0; // VgcUsbFsType
    std::uint8_t  is_split      = 0;
    std::uint8_t  valid_xci     = 0;
    std::uint8_t  has_real_nacp = 0;
};

struct MountedInfo {
    bool          active         = false;
    std::uint32_t virtual_handle = 0;
    std::uint64_t title_id       = 0;
    char          xci_path[512]{};
    char          display_name[128]{};
    bool          is_usb         = false;
    bool          is_split       = false;
};

struct RuntimeStatus {
    bool          sysmodule_running      = false;
    bool          boot_flag_present      = false;
    bool          app_running            = false;
    std::uint64_t running_app_tid        = 0;
    bool          running_is_mounted_gc  = false;
    bool          running_is_mk8d        = false;
    bool          usb_state_valid        = false;
    bool          usb_connected          = false;
    bool          usb_usable             = false;
    bool          usb_fat32_only         = false;
    std::uint32_t usb_generation         = 0;
    char          usb_fs_label[16]{};
    char          fat32_device_name[64]{};
};

struct CatalogSnapshot {
    std::vector<GameEntry> games;
    int                    sd_count  = 0;
    int                    usb_count = 0;
    MountedInfo            mounted{};
    RuntimeStatus          status{};
};

struct ActionResult {
    bool        ok = false;
    bool        blocked = false;
    std::string message;
};

using ProgressCallback = std::function<void(const std::string&)>;

class Backend {
public:
    // Fast snapshot of live kernel/sysmodule/mounted/app status (zero persistent SD handles).
    static void refreshLiveStatus(MountedInfo& outMounted, RuntimeStatus& outStatus,
                                  const std::vector<GameEntry>* knownGames = nullptr);

    // Quick 12-byte peek of vgc_usb_state.bin generation to detect USB hot-plug on overlay show.
    static bool peekUsbGeneration(bool& outValid, std::uint32_t& outGen);

    // Zero-SD-I/O live query of fs.mitm's RAM SD monitor ("@SdMon:/", "@SdMon:on", "@SdMon:off", "@SdMon:reset").
    static bool querySdMonitor(VgcSdMonSnapshot& outSnap, const char* commandPath = "@SdMon:/");

    // Scans SD (/games, /xci, /) and USB (vgc_usb_state.bin) using index.bin + 440B .vgcc headers.
    static CatalogSnapshot scanCatalog(bool forceRefresh, const ProgressCallback& progress = nullptr);

    // Mounts a game using exact StratosNX FastMount (cmd=4) protocol + HOS verification.
    static ActionResult mountGame(const GameEntry& game, const ProgressCallback& progress = nullptr);

    // Ejects the currently mounted virtual cartridge via sysmodule Unmount (cmd=2).
    static ActionResult ejectGame(const ProgressCallback& progress = nullptr);

    // Helpers
    static bool        isGameMounted(const GameEntry& g, const MountedInfo& m);
    static bool        isTargetMk8d(const GameEntry& g);
    static std::string formatSizeCompact(std::uint64_t bytes);
    static std::string cleanDisplayNameFromPath(const char* path, std::uint64_t* outTid = nullptr);
};

} // namespace vgc_ovl
