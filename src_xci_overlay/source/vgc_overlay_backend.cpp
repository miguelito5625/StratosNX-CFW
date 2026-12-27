#include "vgc_overlay_backend.hpp"

#include "vgc_core.h"
#include "vgc_debug.h"
#include "vgc_usb_state.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <strings.h>
#include <sys/stat.h>

namespace vgc_ovl {
namespace {

constexpr const char* kMountedStatePath   = "sdmc:/atmosphere/vgc_mounted.bin";
constexpr const char* kCmdPath            = "sdmc:/atmosphere/vgc_cmd.bin";
constexpr const char* kCmdTmpPath         = "sdmc:/atmosphere/vgc_cmd.tmp";
constexpr const char* kStatusPath         = "sdmc:/atmosphere/vgc_status.bin";
constexpr const char* kBootFlagPath       = "sdmc:/atmosphere/vgc_boot_ok.flag";
constexpr const char* kIndexDir           = "sdmc:/config/xci_overlay";
constexpr const char* kIndexPath          = "sdmc:/config/xci_overlay/index.bin";
constexpr const char* kIndexTmpPath       = "sdmc:/config/xci_overlay/index.tmp";

constexpr std::uint32_t kMountedMagic     = 0x5647434Du; // 'VGCM'
constexpr std::uint32_t kCommandMagic     = 0x56474343u; // 'VGCC'
constexpr std::uint32_t kStatusMagic      = 0x56474353u; // 'VGCS'
constexpr std::uint32_t kCoverCacheMagic  = 0x56474342u; // 'VGCB'
constexpr std::uint32_t kIndexMagic       = 0x494F4756u; // 'VGOI'
constexpr std::uint32_t kIndexVersion     = 3u;

#pragma pack(push, 1)
struct VgcMountedState {
    std::uint32_t magic;
    std::uint32_t virtual_handle;
    std::uint64_t secure_offset;
    std::uint64_t secure_size;
    std::uint64_t title_id;
    char          xci_path[512];
};

struct VgcCommandPacket {
    std::uint32_t magic;
    std::uint32_t command; // 1=Mount, 2=Unmount, 3=Ping, 4=FastMount
    char          target_path[512];
};

struct VgcFastCommandPacket {
    std::uint32_t magic;
    std::uint32_t command; // 4=FastMount
    char          target_path[512];
    std::uint64_t secure_offset;
    std::uint64_t secure_size;
    std::uint64_t title_id;
    char          title_name[128];
};

struct VgcStatusPacket {
    std::uint32_t magic;
    std::uint32_t status; // 1=Mounted, 2=Unmounted, 0=Error
    std::uint64_t secure_offset;
    std::uint64_t secure_size;
    std::uint64_t title_id;
    char          xci_path[512];
};

// First 440 bytes of sdmc:/atmosphere/vgc_cache/covers/K<key>.vgcc (skips 256 KB RGBA bitmap!)
struct VgcCoverCacheHeader {
    std::uint32_t magic;
    std::uint64_t package_id; // stores cache_key
    std::uint64_t title_id;
    std::uint8_t  has_real_cover;
    std::uint8_t  has_real_nacp;
    std::uint16_t reserved;
    char          title_name[256];
    char          publisher[128];
    char          version[32];
};

struct IndexFileHeader {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t count;
    std::uint32_t reserved;
};

struct IndexRecord {
    char          path[512];
    char          title[128];
    char          version[24];
    std::uint64_t size_bytes;
    std::uint64_t title_id;
    std::uint64_t package_id;
    std::uint64_t cache_key;
    std::uint64_t secure_offset;
    std::uint64_t secure_size;
    std::uint8_t  valid_xci;
    std::uint8_t  has_real_nacp;
    std::uint8_t  pad[6];
};
#pragma pack(pop)

static_assert(sizeof(VgcMountedState) == 544, "VgcMountedState size mismatch");
static_assert(sizeof(VgcCommandPacket) == 520, "VgcCommandPacket size mismatch");
static_assert(sizeof(VgcFastCommandPacket) == 672, "VgcFastCommandPacket size mismatch");
static_assert(sizeof(VgcStatusPacket) == 544, "VgcStatusPacket size mismatch");
static_assert(sizeof(VgcCoverCacheHeader) == 440, "VgcCoverCacheHeader size mismatch");

// Transient RAII mount for sdmc: guarantees zero SD handles remain open when overlay is idle/hidden.
class ScopedSdmcMount {
public:
    ScopedSdmcMount() {
        std::lock_guard<std::mutex> lk(s_mutex);
        if (s_refCount == 0) {
#ifdef __SWITCH__
            m_mountedOk = (fsdevMountSdmc() == 0);
#else
            m_mountedOk = true;
#endif
        } else {
            m_mountedOk = true;
        }
        if (m_mountedOk) {
            ++s_refCount;
        }
    }

    ~ScopedSdmcMount() {
        if (!m_mountedOk) return;
        std::lock_guard<std::mutex> lk(s_mutex);
        if (s_refCount > 0) {
            --s_refCount;
            if (s_refCount == 0) {
#ifdef __SWITCH__
                fsdevUnmountDevice("sdmc");
#endif
            }
        }
    }

    ScopedSdmcMount(const ScopedSdmcMount&) = delete;
    ScopedSdmcMount& operator=(const ScopedSdmcMount&) = delete;

    bool ok() const { return m_mountedOk; }

private:
    bool m_mountedOk = false;
    static std::mutex s_mutex;
    static int s_refCount;
};

std::mutex ScopedSdmcMount::s_mutex;
int ScopedSdmcMount::s_refCount = 0;

// libtesla's __appInit() closes sm after bootstrapping core services, so any transient
// service (pminfo, ncm, ns) acquired later MUST briefly open an sm session.
class ScopedSmSession {
public:
    ScopedSmSession() {
#ifdef __SWITCH__
        m_ok = R_SUCCEEDED(smInitialize());
#else
        m_ok = true;
#endif
    }
    ~ScopedSmSession() {
#ifdef __SWITCH__
        if (m_ok) smExit();
#endif
    }
    ScopedSmSession(const ScopedSmSession&) = delete;
    ScopedSmSession& operator=(const ScopedSmSession&) = delete;
    bool ok() const { return m_ok; }
private:
    bool m_ok = false;
};

bool isValidAppTitleId(std::uint64_t tid) {
    return tid >= 0x0100000000010000ULL && tid <= 0x01FFFFFFFFFFF000ULL;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool containsAsciiCI(const char* haystack, const char* needle) {
    if (!haystack || !needle || !needle[0]) return false;
    const std::size_t nlen = std::strlen(needle);
    for (const char* p = haystack; *p; ++p) {
        std::size_t j = 0;
        while (j < nlen && p[j] &&
               std::tolower(static_cast<unsigned char>(p[j])) ==
               std::tolower(static_cast<unsigned char>(needle[j]))) {
            ++j;
        }
        if (j == nlen) return true;
    }
    return false;
}

void cleanUtf8Title(char* dst, std::size_t dstSz, const char* src) {
    if (!dst || dstSz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    std::size_t di = 0;
    const auto* s = reinterpret_cast<const unsigned char*>(src);
    while (*s && di + 1 < dstSz) {
        if (*s < 0x80) {
            if (*s >= 32 && *s <= 126) {
                dst[di++] = static_cast<char>(*s);
            } else if (*s == '\n' || *s == '\r' || *s == '\t') {
                dst[di++] = ' ';
            }
            ++s;
        } else if (s[0] == 0xE2 && s[1] == 0x84 && s[2] == 0xA2) {
            s += 3; // TM
        } else if (s[0] == 0xC2 && (s[1] == 0xAE || s[1] == 0xA9)) {
            s += 2; // (R), (C)
        } else if (s[0] == 0xE2 && s[1] == 0x80 && (s[2] == 0x98 || s[2] == 0x99)) {
            dst[di++] = '\'';
            s += 3;
        } else if (s[0] == 0xE2 && s[1] == 0x80 && (s[2] == 0x9C || s[2] == 0x9D)) {
            dst[di++] = '"';
            s += 3;
        } else if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
            if (di + 2 < dstSz) {
                dst[di++] = static_cast<char>(s[0]);
                dst[di++] = static_cast<char>(s[1]);
            }
            s += 2;
        } else if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
            if (di + 3 < dstSz) {
                dst[di++] = static_cast<char>(s[0]);
                dst[di++] = static_cast<char>(s[1]);
                dst[di++] = static_cast<char>(s[2]);
            }
            s += 3;
        } else {
            ++s;
        }
    }
    while (di > 0 && dst[di - 1] == ' ') --di;
    dst[di] = '\0';
}

bool isLikelyGarbledCachedTitle(const char* s) {
    if (!s || !s[0]) return false;
    int noise = 0;
    for (const auto* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        switch (*p) {
            case '{': case '}': case '$': case '^': case ';':
            case '=': case '?': case '@': case '\\': case '|':
            case '~': case '`':
                if (++noise >= 4) return true;
                break;
            default:
                break;
        }
    }
    return false;
}

void formatCleanVersionTag(char* dst, std::size_t dstSz, const char* raw) {
    if (!dst || dstSz == 0) return;
    char cleaned[32]{};
    cleanUtf8Title(cleaned, sizeof(cleaned), raw ? raw : "");
    const char* s = cleaned;
    while (*s == ' ') ++s;
    if ((s[0] == 'v' || s[0] == 'V') &&
        (s[1] == 'e' || s[1] == 'E') &&
        (s[2] == 'r' || s[2] == 'R')) {
        s += 3;
        if (*s == '.') ++s;
        while (*s == ' ') ++s;
    }
    if (*s == 'v' || *s == 'V') {
        ++s;
        while (*s == ' ') ++s;
    }
    if (!s[0]) {
        dst[0] = '\0';
    } else {
        std::snprintf(dst, dstSz, "v%.20s", s);
    }
}

bool readMountedFile(VgcMountedState& out) {
    FILE* f = std::fopen(kMountedStatePath, "rb");
    if (!f) return false;
    const std::size_t rb = std::fread(&out, 1, sizeof(out), f);
    std::fclose(f);
    if (rb != sizeof(out) || out.magic != kMountedMagic) return false;
    out.xci_path[sizeof(out.xci_path) - 1] = '\0';
    return true;
}

bool readStatusFile(VgcStatusPacket& out) {
    FILE* f = std::fopen(kStatusPath, "rb");
    if (!f) return false;
    const std::size_t rb = std::fread(&out, 1, sizeof(out), f);
    std::fclose(f);
    if (rb != sizeof(out) || out.magic != kStatusMagic) return false;
    out.xci_path[sizeof(out.xci_path) - 1] = '\0';
    return true;
}

bool writeCmdAtomic(const void* pkt, std::size_t size) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (FILE* tf = std::fopen(kCmdTmpPath, "wb")) {
            const std::size_t wr = std::fwrite(pkt, 1, size, tf);
            std::fflush(tf);
            std::fclose(tf);
            if (wr == size) {
                std::remove(kCmdPath);
                if (std::rename(kCmdTmpPath, kCmdPath) == 0) {
                    return true;
                }
            }
            std::remove(kCmdTmpPath);
        }
        if (FILE* cf = std::fopen(kCmdPath, "wb")) {
            const std::size_t wr = std::fwrite(pkt, 1, size, cf);
            std::fflush(cf);
            std::fclose(cf);
            if (wr == size) {
                return true;
            }
        }
#ifdef __SWITCH__
        svcSleepThread(15000000ULL);
#endif
    }
    return false;
}

bool readCoverCacheHeader(std::uint64_t cacheKey, GameEntry& g) {
    if (cacheKey == 0) return false;
    char path[256];
    std::snprintf(path, sizeof(path), "sdmc:/atmosphere/vgc_cache/covers/K%016llX.vgcc",
                  static_cast<unsigned long long>(cacheKey));
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    VgcCoverCacheHeader hdr{};
    const std::size_t rb = std::fread(&hdr, 1, sizeof(hdr), f);
    std::fclose(f);

    if (rb != sizeof(hdr) || hdr.magic != kCoverCacheMagic || hdr.package_id != cacheKey) {
        return false;
    }

    hdr.title_name[sizeof(hdr.title_name) - 1] = '\0';
    hdr.version[sizeof(hdr.version) - 1] = '\0';

    if (isValidAppTitleId(hdr.title_id)) {
        g.title_id = hdr.title_id;
    }

    char cleanName[sizeof(g.title)]{};
    if (hdr.title_name[0] != '\0') {
        cleanUtf8Title(cleanName, sizeof(cleanName), hdr.title_name);
    }

    if (hdr.has_real_nacp != 0 && cleanName[0] != '\0' && !isLikelyGarbledCachedTitle(cleanName)) {
        std::snprintf(g.title, sizeof(g.title), "%s", cleanName);
        g.has_real_nacp = 1;
    }

    if (hdr.version[0] != '\0') {
        formatCleanVersionTag(g.version, sizeof(g.version), hdr.version);
    }
    return true;
}

std::vector<IndexRecord> loadIndexFile() {
    std::vector<IndexRecord> out;
    FILE* f = std::fopen(kIndexPath, "rb");
    if (!f) return out;

    IndexFileHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != kIndexMagic || hdr.version != kIndexVersion ||
        hdr.count == 0 || hdr.count > kMaxGames * 2) {
        std::fclose(f);
        return out;
    }

    out.resize(hdr.count);
    const std::size_t rd = std::fread(out.data(), sizeof(IndexRecord), hdr.count, f);
    std::fclose(f);
    if (rd != hdr.count) {
        out.clear();
        return out;
    }
    for (auto& r : out) {
        r.path[sizeof(r.path) - 1] = '\0';
        r.title[sizeof(r.title) - 1] = '\0';
        r.version[sizeof(r.version) - 1] = '\0';
    }
    return out;
}

void saveIndexFile(const std::vector<GameEntry>& games) {
    mkdir("sdmc:/config", 0777);
    mkdir(kIndexDir, 0777);

    const std::uint32_t cnt = static_cast<std::uint32_t>(std::min(games.size(), kMaxGames));
    IndexFileHeader hdr{};
    hdr.magic   = kIndexMagic;
    hdr.version = kIndexVersion;
    hdr.count   = cnt;

    FILE* f = std::fopen(kIndexTmpPath, "wb");
    if (!f) return;

    bool ok = (std::fwrite(&hdr, 1, sizeof(hdr), f) == sizeof(hdr));
    for (std::uint32_t i = 0; ok && i < cnt; ++i) {
        const GameEntry& g = games[i];
        IndexRecord r{};
        std::snprintf(r.path, sizeof(r.path), "%s", g.path);
        std::snprintf(r.title, sizeof(r.title), "%s", g.title);
        std::snprintf(r.version, sizeof(r.version), "%s", g.version);
        r.size_bytes    = g.size_bytes;
        r.title_id      = g.title_id;
        r.package_id    = g.package_id;
        r.cache_key     = g.cache_key;
        r.secure_offset = g.secure_offset;
        r.secure_size   = g.secure_size;
        r.valid_xci     = g.valid_xci;
        r.has_real_nacp = g.has_real_nacp;
        if (std::fwrite(&r, 1, sizeof(r), f) != sizeof(r)) {
            ok = false;
        }
    }
    std::fflush(f);
    std::fclose(f);

    if (ok) {
        std::remove(kIndexPath);
        if (std::rename(kIndexTmpPath, kIndexPath) != 0) {
            std::remove(kIndexTmpPath);
        }
    } else {
        std::remove(kIndexTmpPath);
    }
}

std::uint64_t computeSdFileSize(const char* path, bool isSplit) {
    if (!path || !path[0]) return 0;
    if (isSplit) {
        const std::size_t plen = std::strlen(path);
        if (plen > 4) {
            char prefix[512];
            std::snprintf(prefix, sizeof(prefix), "%.*s", static_cast<int>(plen - 4), path);
            std::uint64_t total = 0;
            for (std::uint32_t i = 0; i < VGC_MAX_SPLIT_FILES; ++i) {
                char partPath[528];
                std::snprintf(partPath, sizeof(partPath), "%s.xc%u", prefix, static_cast<unsigned>(i));
                struct stat st{};
                if (stat(partPath, &st) != 0 || st.st_size < 0) break;
                total += static_cast<std::uint64_t>(st.st_size);
            }
            if (total > 0) return total;
        }
    }
    struct stat st{};
    if (stat(path, &st) == 0 && st.st_size >= 0) {
        return static_cast<std::uint64_t>(st.st_size);
    }
    return 0;
}

struct DiscoveredFile {
    char          path[512]{};
    std::uint64_t size_bytes  = 0;
    std::uint8_t  is_usb      = 0;
    std::uint8_t  usb_fs_type = 0;
    std::uint8_t  is_split    = 0;
};

bool hasDiscoveredPath(const std::vector<DiscoveredFile>& list, const char* path) {
    for (const auto& d : list) {
        if (strcasecmp(d.path, path) == 0) return true;
    }
    return false;
}

void scanSdDirRecursive(const char* dirPath, int maxDepth, std::vector<DiscoveredFile>& out) {
    if (out.size() >= kMaxGames) return;
    DIR* d = opendir(dirPath);
    if (!d) return;

    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr && out.size() < kMaxGames) {
        if (ent->d_name[0] == '.') continue;

        char full[512];
        if (std::strcmp(dirPath, "sdmc:/") == 0) {
            std::snprintf(full, sizeof(full), "sdmc:/%s", ent->d_name);
        } else {
            std::snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name);
        }

        const std::size_t len = std::strlen(ent->d_name);
        const bool isXci = (len > 4 && strcasecmp(ent->d_name + len - 4, ".xci") == 0);
        const bool isXc0 = (len > 4 && strcasecmp(ent->d_name + len - 4, ".xc0") == 0);

        if (isXci || isXc0) {
            struct stat st{};
            if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (hasDiscoveredPath(out, full)) continue;

            DiscoveredFile df{};
            std::snprintf(df.path, sizeof(df.path), "%s", full);
            df.is_usb      = 0;
            df.usb_fs_type = VGC_USB_FS_NONE;
            df.is_split    = isXc0 ? 1 : 0;
            df.size_bytes  = computeSdFileSize(full, isXc0);
            out.push_back(df);
        } else if (maxDepth > 0) {
            struct stat st{};
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                scanSdDirRecursive(full, maxDepth - 1, out);
            }
        }
    }
    closedir(d);
}

bool readUsbStateHeap(std::unique_ptr<VgcUsbStateFile>& out) {
    FILE* f = std::fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return false;
    auto st = std::make_unique<VgcUsbStateFile>();
    std::memset(st.get(), 0, sizeof(VgcUsbStateFile));
    const std::size_t rb = std::fread(st.get(), 1, sizeof(VgcUsbStateFile), f);
    std::fclose(f);
    if (rb != sizeof(VgcUsbStateFile) ||
        st->magic != VGC_USB_STATE_MAGIC ||
        st->version != VGC_USB_STATE_VERSION) {
        return false;
    }
    out = std::move(st);
    return true;
}

void fillUsbRuntimeStatus(const VgcUsbStateFile* usb, RuntimeStatus& st) {
    if (!usb) {
        st.usb_state_valid   = false;
        st.usb_connected     = false;
        st.usb_usable        = false;
        st.usb_fat32_only    = false;
        st.usb_generation    = 0;
        st.usb_fs_label[0]   = '\0';
        st.fat32_device_name[0] = '\0';
        return;
    }
    st.usb_state_valid = true;
    st.usb_connected   = (usb->device_connected != 0);
    st.usb_usable      = (usb->has_usable_usb != 0);
    st.usb_fat32_only  = (usb->has_fat32_usb != 0 && usb->has_usable_usb == 0);
    st.usb_generation  = usb->generation;
    cleanUtf8Title(st.fat32_device_name, sizeof(st.fat32_device_name), usb->fat32_device_name);

    st.usb_fs_label[0] = '\0';
    const std::uint32_t vcnt = std::min<std::uint32_t>(usb->volume_count, VGC_USB_MAX_VOLUMES);
    for (std::uint32_t i = 0; i < vcnt; ++i) {
        const auto& v = usb->volumes[i];
        if (v.usable && (v.fs_type == VGC_USB_FS_EXFAT || v.fs_type == VGC_USB_FS_NTFS)) {
            std::snprintf(st.usb_fs_label, sizeof(st.usb_fs_label), "%s", vgcUsbFsTypeToString(v.fs_type));
            break;
        }
    }
}

void requestFsMitmUsbRescan(const VgcUsbStateFile* usb) {
#ifdef __SWITCH__
    if (!usb || !usb->device_connected || !usb->has_usable_usb) return;
    const std::uint32_t vcnt = std::min<std::uint32_t>(usb->volume_count, VGC_USB_MAX_VOLUMES);
    bool committed[VGC_USB_MAX_VOLUMES]{};

    for (std::uint32_t i = 0; i < vcnt; ++i) {
        const auto& v = usb->volumes[i];
        if (!v.usable || v.mount_name[0] == '\0') continue;
        if (v.fs_type != VGC_USB_FS_EXFAT && v.fs_type != VGC_USB_FS_NTFS) continue;

        int volIdx = (v.mount_name[3] >= '0' && v.mount_name[3] <= '7') ? (v.mount_name[3] - '0') : static_cast<int>(i);
        if (volIdx < 0 || volIdx >= static_cast<int>(VGC_USB_MAX_VOLUMES) || committed[volIdx]) continue;

        char fspPath[FS_MAX_PATH]{};
        std::snprintf(fspPath, sizeof(fspPath), "@Usb%d:/", volIdx);

        FsFileSystem usbFs{};
        if (R_SUCCEEDED(fsOpenFileSystemWithId(&usbFs, 0, FsFileSystemType_ContentData,
                                               fspPath, FsContentAttributes_None))) {
            fsFsCommit(&usbFs);
            fsFsClose(&usbFs);
            committed[volIdx] = true;
        }
    }
#else
    (void)usb;
#endif
}

bool querySysmoduleAlive() {
#ifdef __SWITCH__
    if (!hosversionAtLeast(5, 0, 0)) return false;
    u64 pid = 0;
    const Result rc = pmdmntGetProcessId(&pid, kSysmoduleProgramId);
    return R_SUCCEEDED(rc) && pid != 0 && pid < 0x100000ULL;
#else
    return false;
#endif
}

bool checkGameCardHasAppTid(std::uint64_t baseTid) {
#ifdef __SWITCH__
    if (!isValidAppTitleId(baseTid)) return false;
    ScopedSmSession sm;
    if (!sm.ok() || R_FAILED(ncmInitialize())) return false;
    bool found = false;
    NcmContentMetaDatabase gcDb{};
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&gcDb, NcmStorageId_GameCard))) {
        NcmApplicationContentMetaKey keys[16]{};
        s32 total = 0, written = 0;
        if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&gcDb, &total, &written, keys, 16,
                                                              NcmContentMetaType_Application))) {
            for (s32 i = 0; i < written; ++i) {
                std::uint64_t appId = keys[i].application_id & ~0xFFFULL;
                if (appId == 0) appId = keys[i].key.id & ~0xFFFULL;
                if (appId == baseTid) {
                    found = true;
                    break;
                }
            }
        }
        ncmContentMetaDatabaseClose(&gcDb);
    }
    ncmExit();
    return found;
#else
    (void)baseTid;
    return false;
#endif
}

void queryRunningApp(const MountedInfo& mounted, RuntimeStatus& outStatus) {
    outStatus.app_running           = false;
    outStatus.running_app_tid       = 0;
    outStatus.running_is_mounted_gc = false;
    outStatus.running_is_mk8d       = false;

#ifdef __SWITCH__
    u64 pid = 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid)) || pid == 0) {
        return;
    }
    outStatus.app_running = true;

    u64 tid = 0;
    {
        ScopedSmSession sm;
        if (sm.ok() && R_SUCCEEDED(pminfoInitialize())) {
            pminfoGetProgramId(&tid, pid);
            pminfoExit();
        }
    }

    const std::uint64_t baseTid = isValidAppTitleId(tid) ? (tid & ~0xFFFULL) : tid;
    outStatus.running_app_tid = baseTid;
    outStatus.running_is_mk8d = (baseTid == kMk8dBaseTitleId);

    if (mounted.active) {
        if (isValidAppTitleId(mounted.title_id) && isValidAppTitleId(baseTid) &&
            (mounted.title_id & ~0xFFFULL) == baseTid) {
            outStatus.running_is_mounted_gc = true;
        } else if (isValidAppTitleId(baseTid) && checkGameCardHasAppTid(baseTid)) {
            outStatus.running_is_mounted_gc = true;
        }
    }
#else
    (void)mounted;
#endif
}

bool waitForHorizonMountComplete(const char* expectedPath, std::uint32_t expectedHandle, std::uint64_t expectedTid) {
#ifdef __SWITCH__
    Result ncmRc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    Result nsRc  = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    {
        ScopedSmSession sm;
        if (sm.ok()) {
            ncmRc = ncmInitialize();
            nsRc  = nsInitialize();
        }
    }

    FsDeviceOperator devop{};
    const Result devopRc = fsOpenDeviceOperator(&devop);

    auto gcKeys   = std::make_unique<NcmApplicationContentMetaKey[]>(32);
    auto nsStatus = std::make_unique<NsApplicationContentMetaStatus[]>(64);
    auto nsRecs   = std::make_unique<NsApplicationRecord[]>(256);

    std::uint64_t targetTid = isValidAppTitleId(expectedTid) ? (expectedTid & ~0xFFFULL) : 0ULL;
    bool fsDevopOk = R_FAILED(devopRc);
    bool ncmGcOk   = R_FAILED(ncmRc);
    bool nsGcOk    = R_FAILED(nsRc);
    int  ncmReadyIter = -1;
    std::uint32_t waitedMs = 0;

    // Wait up to 16.0 s (400 x 40 ms) so fs.mitm + ncm + ns complete GameCard activation cleanly.
    for (int i = 0; i < 400; ++i) {
        if ((i % 10) == 0) {
            VgcMountedState cur{};
            if (!readMountedFile(cur) ||
                (expectedPath && expectedPath[0] && strcasecmp(cur.xci_path, expectedPath) != 0)) {
                break;
            }
            if (expectedHandle == 0 && cur.virtual_handle != 0) {
                expectedHandle = cur.virtual_handle;
            }
        }

        if (R_SUCCEEDED(devopRc)) {
            bool inserted = false;
            FsGameCardHandle gh{};
            if (R_SUCCEEDED(fsDeviceOperatorIsGameCardInserted(&devop, &inserted)) && inserted &&
                R_SUCCEEDED(fsDeviceOperatorGetGameCardHandle(&devop, &gh))) {
                fsDevopOk = (expectedHandle == 0 || gh.value == expectedHandle);
            } else {
                fsDevopOk = false;
            }
        }

        if (fsDevopOk && R_SUCCEEDED(ncmRc)) {
            NcmContentMetaDatabase gcDb{};
            if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&gcDb, NcmStorageId_GameCard))) {
                s32 total = 0, written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&gcDb, &total, &written,
                                                                      gcKeys.get(), 32,
                                                                      NcmContentMetaType_Application)) &&
                    written > 0) {
                    bool matched = false;
                    for (s32 k = 0; k < written; ++k) {
                        std::uint64_t appId = gcKeys[k].application_id & ~0xFFFULL;
                        if (appId == 0) appId = gcKeys[k].key.id & ~0xFFFULL;
                        if (targetTid == 0) {
                            if (isValidAppTitleId(appId)) targetTid = appId;
                            matched = true;
                            break;
                        } else if (appId == targetTid) {
                            matched = true;
                            break;
                        }
                    }
                    ncmGcOk = matched;
                } else {
                    ncmGcOk = false;
                }
                ncmContentMetaDatabaseClose(&gcDb);
            } else {
                ncmGcOk = false;
            }
            if (ncmGcOk && ncmReadyIter < 0) {
                ncmReadyIter = i;
            }
        }

        if (fsDevopOk && ncmGcOk && R_SUCCEEDED(nsRc)) {
            if (targetTid == 0) {
                nsGcOk = true;
            } else {
                s32 outCnt = 0;
                nsGcOk = false;
                if (R_SUCCEEDED(nsListApplicationContentMetaStatus(targetTid, 0, nsStatus.get(), 64, &outCnt)) &&
                    outCnt > 0) {
                    for (s32 s = 0; s < outCnt; ++s) {
                        if (nsStatus[s].storageID == NcmStorageId_GameCard) {
                            nsGcOk = true;
                            break;
                        }
                    }
                }
                if (!nsGcOk && ncmReadyIter >= 0 && (i - ncmReadyIter) >= 6) {
                    s32 recCnt = 0;
                    if (R_SUCCEEDED(nsListApplicationRecord(nsRecs.get(), 256, 0, &recCnt)) && recCnt > 0) {
                        for (s32 r = 0; r < recCnt; ++r) {
                            if (nsRecs[r].application_id == targetTid) {
                                nsGcOk = true;
                                break;
                            }
                        }
                    }
                }
                if (!nsGcOk && ncmReadyIter >= 0 && (i - ncmReadyIter) >= 50) {
                    nsGcOk = true;
                }
            }
        }

        if (fsDevopOk && ncmGcOk && nsGcOk) {
            break;
        }
        svcSleepThread(40000000ULL);
        waitedMs += 40;
    }

    if (R_SUCCEEDED(devopRc)) fsDeviceOperatorClose(&devop);
    if (R_SUCCEEDED(nsRc))    nsExit();
    if (R_SUCCEEDED(ncmRc))   ncmExit();

    if (fsDevopOk && ncmGcOk) {
        vgcLog("[XCI-OVL][MOUNT-VERIFY] OK waited=%ums ncm_rc=0x%X ns_rc=0x%X ns_ok=%d h=0x%08X tid=0x%016llX",
               static_cast<unsigned>(waitedMs), static_cast<unsigned>(ncmRc),
               static_cast<unsigned>(nsRc), nsGcOk ? 1 : 0,
               static_cast<unsigned>(expectedHandle), static_cast<unsigned long long>(targetTid));
        svcSleepThread(120000000ULL); // brief settle for HOME icon update
        return true;
    }
    vgcLog("[XCI-OVL][MOUNT-VERIFY][WARN] Incompleto waited=%ums fs_devop=%d ncm_gc=%d(rc=0x%X) ns_gc=%d(rc=0x%X) h=0x%08X tid=0x%016llX",
           static_cast<unsigned>(waitedMs), fsDevopOk ? 1 : 0,
           ncmGcOk ? 1 : 0, static_cast<unsigned>(ncmRc),
           nsGcOk ? 1 : 0, static_cast<unsigned>(nsRc),
           static_cast<unsigned>(expectedHandle), static_cast<unsigned long long>(targetTid));
    return false;
#else
    (void)expectedPath;
    (void)expectedHandle;
    (void)expectedTid;
    return true;
#endif
}

void resolveMountedDisplayName(MountedInfo& m, const std::vector<GameEntry>* knownGames) {
    if (!m.active) {
        m.display_name[0] = '\0';
        return;
    }
    if (knownGames) {
        for (const auto& g : *knownGames) {
            if (Backend::isGameMounted(g, m)) {
                std::snprintf(m.display_name, sizeof(m.display_name), "%s", g.title);
                m.is_usb   = (g.is_usb != 0);
                m.is_split = (g.is_split != 0);
                return;
            }
        }
    }
    const std::string fallback = Backend::cleanDisplayNameFromPath(m.xci_path);
    std::snprintf(m.display_name, sizeof(m.display_name), "%s", fallback.c_str());
    m.is_usb = vgcIsUsbPath(m.xci_path);
    const std::size_t plen = std::strlen(m.xci_path);
    m.is_split = (!m.is_usb && plen > 4 && strcasecmp(m.xci_path + plen - 4, ".xc0") == 0);
}

} // namespace

std::string Backend::cleanDisplayNameFromPath(const char* path, std::uint64_t* outTid) {
    if (outTid) *outTid = 0;
    if (!path || !path[0]) return "Desconocido";

    const char* fn = path;
    if (const char* s = std::strrchr(path, '/')) fn = s + 1;
    if (const char* s = std::strrchr(fn, '\\')) fn = s + 1;

    // Extract [0100XXXXXXXXXXXX] if present
    if (outTid) {
        const char* p = fn;
        while (*p) {
            if (*p == '[') {
                ++p;
                std::uint64_t val = 0;
                int digits = 0;
                while (digits < 16 && p[digits]) {
                    const int hv = hexVal(p[digits]);
                    if (hv < 0) break;
                    val = (val << 4) | static_cast<std::uint64_t>(hv);
                    ++digits;
                }
                if (digits == 16 && p[16] == ']' && isValidAppTitleId(val)) {
                    *outTid = val & ~0xFFFULL;
                    break;
                }
            } else {
                ++p;
            }
        }
    }

    std::string raw(fn);
    if (raw.size() > 4 &&
        (strcasecmp(raw.c_str() + raw.size() - 4, ".xci") == 0 ||
         strcasecmp(raw.c_str() + raw.size() - 4, ".xc0") == 0)) {
        raw.resize(raw.size() - 4);
    }

    // Strip bracket metadata tags like [0100...][v1245184][UPD] for clean display
    std::string stripped;
    stripped.reserve(raw.size());
    bool inBracket = false;
    for (char c : raw) {
        if (c == '[') {
            inBracket = true;
            continue;
        }
        if (c == ']') {
            inBracket = false;
            continue;
        }
        if (!inBracket) stripped.push_back(c);
    }

    auto trimSpaces = [](std::string& s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '-' || s.front() == '_')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == '-' || s.back() == '_')) s.pop_back();
    };
    trimSpaces(stripped);

    std::string chosen = stripped.empty() ? raw : stripped;
    if (chosen.find(' ') == std::string::npos && chosen.find('_') != std::string::npos) {
        std::replace(chosen.begin(), chosen.end(), '_', ' ');
    }

    // Collapse multiple spaces
    std::string compact;
    compact.reserve(chosen.size());
    bool prevSpace = false;
    for (char c : chosen) {
        if (c == ' ') {
            if (!prevSpace) compact.push_back(' ');
            prevSpace = true;
        } else {
            compact.push_back(c);
            prevSpace = false;
        }
    }

    char cleanBuf[128]{};
    cleanUtf8Title(cleanBuf, sizeof(cleanBuf), compact.c_str());
    return cleanBuf[0] ? std::string(cleanBuf) : std::string("Sin nombre");
}

std::string Backend::formatSizeCompact(std::uint64_t bytes) {
    char buf[24]{};
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    if (bytes >= static_cast<std::uint64_t>(kGiB)) {
        const double gb = static_cast<double>(bytes) / kGiB;
        if (gb >= 10.0) {
            std::snprintf(buf, sizeof(buf), "%.1fG", gb);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2fG", gb);
        }
    } else if (bytes > 0) {
        double mb = static_cast<double>(bytes) / kMiB;
        if (mb < 1.0) mb = 1.0;
        std::snprintf(buf, sizeof(buf), "%.0fM", mb);
    } else {
        return "?";
    }
    return buf;
}

bool Backend::isGameMounted(const GameEntry& g, const MountedInfo& m) {
    if (!m.active) return false;
    if (m.xci_path[0] != '\0') {
        return g.path[0] != '\0' && strcasecmp(g.path, m.xci_path) == 0;
    }
    if (isValidAppTitleId(m.title_id) && isValidAppTitleId(g.title_id)) {
        return (g.title_id & ~0xFFFULL) == (m.title_id & ~0xFFFULL);
    }
    return false;
}

bool Backend::isTargetMk8d(const GameEntry& g) {
    if ((g.title_id & ~0xFFFULL) == kMk8dBaseTitleId) return true;
    return containsAsciiCI(g.path, "0100152000022000");
}

bool Backend::peekUsbGeneration(bool& outValid, std::uint32_t& outGen) {
    outValid = false;
    outGen   = 0;
    ScopedSdmcMount sd;
    if (!sd.ok()) return false;

    FILE* f = std::fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return true;
    std::uint32_t hdr[3]{};
    const std::size_t rb = std::fread(hdr, 1, sizeof(hdr), f);
    std::fclose(f);
    if (rb == sizeof(hdr) && hdr[0] == VGC_USB_STATE_MAGIC && hdr[1] == VGC_USB_STATE_VERSION) {
        outValid = true;
        outGen   = hdr[2];
    }
    return true;
}

void Backend::refreshLiveStatus(MountedInfo& outMounted, RuntimeStatus& outStatus,
                                const std::vector<GameEntry>* knownGames) {
    outMounted = {};
    outStatus  = {};
    outStatus.sysmodule_running = querySysmoduleAlive();

    {
        ScopedSdmcMount sd;
        if (sd.ok()) {
            if (FILE* bf = std::fopen(kBootFlagPath, "rb")) {
                std::fclose(bf);
                outStatus.boot_flag_present = true;
            }

            VgcMountedState mst{};
            if (readMountedFile(mst)) {
                outMounted.active         = true;
                outMounted.virtual_handle = mst.virtual_handle;
                outMounted.title_id       = mst.title_id;
                std::snprintf(outMounted.xci_path, sizeof(outMounted.xci_path), "%s", mst.xci_path);
                resolveMountedDisplayName(outMounted, knownGames);
            }

            std::unique_ptr<VgcUsbStateFile> usb;
            if (readUsbStateHeap(usb)) {
                fillUsbRuntimeStatus(usb.get(), outStatus);
            }
        }
    }

    queryRunningApp(outMounted, outStatus);
}

CatalogSnapshot Backend::scanCatalog(bool forceRefresh, const ProgressCallback& progress) {
    CatalogSnapshot snap{};
    snap.status.sysmodule_running = querySysmoduleAlive();

    {
        ScopedSdmcMount sd;
        if (!sd.ok()) {
            return snap;
        }

        if (FILE* bf = std::fopen(kBootFlagPath, "rb")) {
            std::fclose(bf);
            snap.status.boot_flag_present = true;
        }

        if (progress) progress("Escaneando microSD y USB...");

        std::vector<IndexRecord> prevIndex = loadIndexFile();
        std::vector<DiscoveredFile> discovered;
        discovered.reserve(32);

        // 1. Scan microSD (same directories/depths as XCI Loader NX V2)
        scanSdDirRecursive("sdmc:/games", 1, discovered);
        scanSdDirRecursive("sdmc:/xci",   1, discovered);
        scanSdDirRecursive("sdmc:/",      0, discovered);

        // 2. Read USB state published by fs.mitm
        std::unique_ptr<VgcUsbStateFile> usb;
        if (readUsbStateHeap(usb) && forceRefresh) {
            if (progress) progress("Actualizando USB (fs.mitm)...");
            requestFsMitmUsbRescan(usb.get());
            usb.reset();
            readUsbStateHeap(usb);
        }
        fillUsbRuntimeStatus(usb.get(), snap.status);

        if (usb && usb->has_usable_usb) {
            const std::uint32_t fcnt = std::min<std::uint32_t>(usb->file_count, VGC_USB_MAX_FILES);
            for (std::uint32_t i = 0; i < fcnt && discovered.size() < kMaxGames; ++i) {
                const auto& fe = usb->files[i];
                if (fe.fs_type != VGC_USB_FS_EXFAT && fe.fs_type != VGC_USB_FS_NTFS) continue;
                const std::size_t flen = std::strlen(fe.filename);
                if (flen <= 4 || strcasecmp(fe.filename + flen - 4, ".xci") != 0) continue;
                if (hasDiscoveredPath(discovered, fe.path)) continue;

                DiscoveredFile df{};
                std::snprintf(df.path, sizeof(df.path), "%s", fe.path);
                df.size_bytes  = fe.size_bytes;
                df.is_usb      = 1;
                df.usb_fs_type = fe.fs_type;
                df.is_split    = 0;
                discovered.push_back(df);
            }
        }
        usb.reset(); // Release ~26.5 KB immediately before parsing headers!

        // 3. Resolve metadata using index.bin + 440B .vgcc header (and lightweight vgcOpen only on cache miss)
        snap.games.reserve(discovered.size());
        bool indexDirty = (discovered.size() != prevIndex.size()) || forceRefresh;
        bool usbDroppedDuringScan = false;
        std::unique_ptr<VgcContext> vgcCtx;

        vgcInitLogging(VGC_UNIFIED_LOG_PATH);
        vgcLog("[XCI-OVL][SCAN] Inicio scanCatalog(force=%d): discovered=%zu (usb_usable=%d gen=%u)",
               forceRefresh ? 1 : 0, discovered.size(),
               snap.status.usb_usable ? 1 : 0, static_cast<unsigned>(snap.status.usb_generation));

        for (std::size_t i = 0; i < discovered.size(); ++i) {
            const auto& df = discovered[i];
            if (df.is_usb && usbDroppedDuringScan) {
                continue;
            }
            GameEntry g{};
            std::snprintf(g.path, sizeof(g.path), "%s", df.path);
            g.size_bytes  = df.size_bytes;
            g.is_usb      = df.is_usb;
            g.usb_fs_type = df.usb_fs_type;
            g.is_split    = df.is_split;

            std::uint64_t fnTid = 0;
            const std::string fallbackName = cleanDisplayNameFromPath(df.path, &fnTid);
            std::snprintf(g.title, sizeof(g.title), "%s", fallbackName.c_str());
            g.title_id = fnTid;

            const IndexRecord* hit = nullptr;
            if (!forceRefresh) {
                for (const auto& rec : prevIndex) {
                    if (rec.size_bytes == df.size_bytes && strcasecmp(rec.path, df.path) == 0) {
                        hit = &rec;
                        break;
                    }
                }
            }

            if (hit && hit->valid_xci) {
                if (hit->title[0] != '\0') {
                    std::snprintf(g.title, sizeof(g.title), "%s", hit->title);
                }
                std::snprintf(g.version, sizeof(g.version), "%s", hit->version);
                g.title_id      = hit->title_id ? hit->title_id : fnTid;
                g.package_id    = hit->package_id;
                g.cache_key     = hit->cache_key;
                g.secure_offset = hit->secure_offset;
                g.secure_size   = hit->secure_size;
                g.valid_xci     = hit->valid_xci;
                g.has_real_nacp = hit->has_real_nacp;

                // Opportunistic upgrade if XCI Loader NX populated .vgcc since our last scan
                if (!g.has_real_nacp && g.cache_key != 0) {
                    if (readCoverCacheHeader(g.cache_key, g) && g.has_real_nacp) {
                        indexDirty = true;
                    }
                }
            } else {
                indexDirty = true;
                if (progress) {
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "Leyendo XCI (%zu/%zu)...", i + 1, discovered.size());
                    progress(msg);
                }
                if (!vgcCtx) {
                    vgcCtx = std::make_unique<VgcContext>();
                }
                const VgcResult openRc = vgcOpen(vgcCtx.get(), df.path);
                if (openRc == VGC_OK) {
                    g.size_bytes = vgcCtx->total_xci_size;
                    g.package_id = vgcCtx->header.package_id;
                    if (!isValidAppTitleId(g.title_id)) {
                        g.title_id = g.package_id;
                    }
                    std::uint64_t secOff = 0, secSz = 0;
                    if (vgcGetPartitionInfo(vgcCtx.get(), VGC_PARTITION_SECURE, &secOff, &secSz) == VGC_OK) {
                        g.secure_offset = secOff;
                        g.secure_size   = secSz;
                        g.valid_xci     = 1;
                    }
                    g.cache_key = vgcComputeContentCacheKey(vgcCtx.get());
                    vgcClose(vgcCtx.get());

                    if (g.cache_key != 0) {
                        readCoverCacheHeader(g.cache_key, g);
                    }
#ifdef __SWITCH__
                    if (df.is_usb) {
                        svcSleepThread(5000000ULL); // 5 ms breathing room between consecutive USB header opens
                    }
#endif
                } else {
                    g.valid_xci = 0;
                    if (df.is_usb) {
                        // Verify if the USB device dropped during scan so we stop hammering dead USB paths
                        std::unique_ptr<VgcUsbStateFile> curUsb;
                        if (!readUsbStateHeap(curUsb) || !curUsb->has_usable_usb) {
                            usbDroppedDuringScan = true;
                            fillUsbRuntimeStatus(curUsb.get(), snap.status);
                            vgcLog("[XCI-OVL][SCAN][WARN] USB desconectado durante escaneo en '%s' (rc=%d); abortando resto USB.",
                                   df.path, static_cast<int>(openRc));
                            continue;
                        }
                    }
                }
            }

            if (g.is_usb) ++snap.usb_count;
            else          ++snap.sd_count;
            snap.games.push_back(g);
        }
        vgcCtx.reset();

        // Disambiguate games sharing identical NACP title (e.g. MK8D v4.0.1 vs MK8D v3.0.3 CTGPDX)
        for (std::size_t i = 0; i < snap.games.size(); ++i) {
            bool dup = false;
            for (std::size_t j = 0; j < snap.games.size(); ++j) {
                if (i != j && strcasecmp(snap.games[i].title, snap.games[j].title) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup) continue;
            auto& g = snap.games[i];
            std::string suffix;
            if (containsAsciiCI(g.path, "ctgpdx") || containsAsciiCI(g.path, "v1245184")) {
                suffix = g.version[0] ? (std::string(" (CTGPDX ") + g.version + ")") : " (CTGPDX)";
            } else if (g.version[0]) {
                suffix = std::string(" (") + g.version + ")";
            }
            if (!suffix.empty() && std::strstr(g.title, suffix.c_str()) == nullptr) {
                std::string combined = std::string(g.title) + suffix;
                std::snprintf(g.title, sizeof(g.title), "%s", combined.c_str());
            }
        }

        std::sort(snap.games.begin(), snap.games.end(), [](const GameEntry& a, const GameEntry& b) {
            return strcasecmp(a.title, b.title) < 0;
        });

        if (indexDirty && !usbDroppedDuringScan) {
            saveIndexFile(snap.games);
        }
        vgcLog("[XCI-OVL][SCAN] Fin scanCatalog: sd=%d usb=%d usb_dropped=%d",
               snap.sd_count, snap.usb_count, usbDroppedDuringScan ? 1 : 0);

        // 4. Read mounted state
        VgcMountedState mst{};
        if (readMountedFile(mst)) {
            snap.mounted.active         = true;
            snap.mounted.virtual_handle = mst.virtual_handle;
            snap.mounted.title_id       = mst.title_id;
            std::snprintf(snap.mounted.xci_path, sizeof(snap.mounted.xci_path), "%s", mst.xci_path);
            resolveMountedDisplayName(snap.mounted, &snap.games);
        }
    }

    queryRunningApp(snap.mounted, snap.status);
    return snap;
}

ActionResult Backend::mountGame(const GameEntry& game, const ProgressCallback& progress) {
    ActionResult res{};

    if (!querySysmoduleAlive()) {
        res.ok      = false;
        res.blocked = true;
        res.message = "Sysm\xC3\xB3""dulo VGC (0562) no responde";
        return res;
    }

    MountedInfo curMounted{};
    RuntimeStatus curStatus{};
    refreshLiveStatus(curMounted, curStatus);

    if (curStatus.running_is_mounted_gc) {
        res.ok      = false;
        res.blocked = true;
        res.message = "Cierra el juego del cartucho activo primero";
        return res;
    }
    if (curStatus.running_is_mk8d && isTargetMk8d(game)) {
        res.ok      = false;
        res.blocked = true;
        res.message = "Cierra Mario Kart 8 antes de cambiarlo";
        return res;
    }

    ScopedSdmcMount sd;
    if (!sd.ok()) {
        res.ok      = false;
        res.message = "No se pudo montar sdmc:";
        return res;
    }

    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-OVL] Solicitando montaje: %s", game.path);

    if (progress) progress("Validando cabecera XCI...");

    auto ctx = std::make_unique<VgcContext>();
    VgcResult openRes = vgcOpen(ctx.get(), game.path);

#ifdef __SWITCH__
    // If a USB drive momentarily reset/re-enumerated (e.g. RTL9210 idle reset), wait up to 4.5s and retry once.
    if (openRes != VGC_OK && game.is_usb) {
        vgcLog("[XCI-OVL][WARN] vgcOpen USB fallo (%d) para '%s'; esperando posible reconexion USB...",
               static_cast<int>(openRes), game.path);
        if (progress) progress("Esperando reconexi\xC3\xB3""n USB...");
        for (int waitIter = 0; waitIter < 45; ++waitIter) {
            svcSleepThread(100000000ULL); // 100 ms
            std::unique_ptr<VgcUsbStateFile> uSt;
            if (readUsbStateHeap(uSt) && uSt->has_usable_usb) {
                svcSleepThread(150000000ULL); // 150 ms settle
                openRes = vgcOpen(ctx.get(), game.path);
                if (openRes == VGC_OK) {
                    vgcLog("[XCI-OVL][OK] Reintento vgcOpen USB exitoso tras %d ms.", (waitIter + 1) * 100);
                    break;
                }
            }
        }
    }
#endif

    if (openRes != VGC_OK) {
        vgcLog("[XCI-OVL][ERROR] vgcOpen('%s') fallo (%d)", game.path, static_cast<int>(openRes));
        res.ok = false;
        if (game.is_usb) {
            std::unique_ptr<VgcUsbStateFile> uSt;
            const bool usbGone = (!readUsbStateHeap(uSt) || !uSt->has_usable_usb);
            res.message = usbGone
                ? "USB desconectado: reconecta y pulsa [X]"
                : "Error al leer XCI en USB";
        } else {
            res.message = "Error al abrir archivo XCI";
        }
        return res;
    }

    std::uint64_t secOff = 0, secSz = 0;
    const VgcResult partRes = vgcGetPartitionInfo(ctx.get(), VGC_PARTITION_SECURE, &secOff, &secSz);
    const std::uint64_t pkgId = ctx->header.package_id;
    vgcClose(ctx.get());
    ctx.reset();

    if (partRes != VGC_OK) {
        res.ok      = false;
        res.message = "XCI sin partici\xC3\xB3""n secure v\xC3\xA1""lida";
        return res;
    }

    if (progress) progress("Montando cartucho virtual...");

    std::remove(kStatusPath);

    VgcFastCommandPacket pkt{};
    pkt.magic         = kCommandMagic;
    pkt.command       = 4; // FastMount
    std::snprintf(pkt.target_path, sizeof(pkt.target_path), "%s", game.path);
    pkt.secure_offset = secOff;
    pkt.secure_size   = secSz;
    pkt.title_id      = game.title_id ? game.title_id : pkgId;
    std::snprintf(pkt.title_name, sizeof(pkt.title_name), "%s", game.title);

    if (!writeCmdAtomic(&pkt, sizeof(pkt))) {
        vgcLog("[XCI-OVL][ERROR] No se pudo escribir vgc_cmd.bin");
        res.ok      = false;
        res.message = "Error al enviar comando al sysm\xC3\xB3""dulo";
        return res;
    }

    bool confirmed   = false;
    bool mountFailed = false;
#ifdef __SWITCH__
    // Wait up to 15 s (600 x 25 ms) for sysmodule ACK (covers clean prior ejection + swap)
    for (int i = 0; i < 600; ++i) {
        svcSleepThread(25000000ULL);
        VgcStatusPacket sp{};
        if (readStatusFile(sp) && strcasecmp(sp.xci_path, game.path) == 0) {
            if (sp.status == 1) {
                confirmed = true;
                break;
            } else if (sp.status == 0) {
                mountFailed = true;
                break;
            }
        }
    }
#else
    confirmed = true;
#endif

    if (mountFailed) {
        vgcLog("[XCI-OVL][ERROR] Sysmodulo rechazo montaje para '%s'", game.path);
        res.ok      = false;
        res.message = "El sysm\xC3\xB3""dulo no pudo montar el XCI";
        return res;
    }

    std::uint32_t activeHandle = 0;
    VgcMountedState curSt{};
    if (readMountedFile(curSt) && strcasecmp(curSt.xci_path, game.path) == 0) {
        activeHandle = curSt.virtual_handle;
        confirmed    = true;
    }

    if (!confirmed) {
        vgcLog("[XCI-OVL][ERROR] Timeout esperando respuesta del sysmodulo para '%s'", game.path);
        res.ok      = false;
        res.message = "El sysm\xC3\xB3""dulo no respondi\xC3\xB3 a tiempo";
        return res;
    }

    if (progress) progress("Sincronizando con Horizon OS...");

    const std::uint64_t expectedTid = isValidAppTitleId(pkt.title_id) ? (pkt.title_id & ~0xFFFULL) : 0ULL;
    const bool hosReady = waitForHorizonMountComplete(game.path, activeHandle, expectedTid);

    VgcMountedState finalSt{};
    if (!readMountedFile(finalSt) || strcasecmp(finalSt.xci_path, game.path) != 0) {
        vgcLog("[XCI-OVL][ERROR] El montaje desaparecio antes de terminar (posible desconexion USB): '%s'", game.path);
        res.ok      = false;
        res.message = game.is_usb ? "USB desconectado durante el montaje" : "Cartucho expulsado durante el montaje";
        return res;
    }

    if (!hosReady) {
        vgcLog("[XCI-OVL][WARN] HOS no confirmo NCM GameCard dentro del timeout para '%s' (h=0x%08X)",
               game.title, static_cast<unsigned>(activeHandle));
    }

    vgcLog("[XCI-OVL][OK] Montado '%s' (h=0x%08X, hos_ready=%d)",
           game.title, static_cast<unsigned>(activeHandle), hosReady ? 1 : 0);
    res.ok      = true;
    res.message = std::string("Montado: ") + game.title;
    return res;
}

ActionResult Backend::ejectGame(const ProgressCallback& progress) {
    ActionResult res{};

    if (!querySysmoduleAlive()) {
        res.ok      = false;
        res.blocked = true;
        res.message = "Sysm\xC3\xB3""dulo VGC (0562) no responde";
        return res;
    }

    MountedInfo curMounted{};
    RuntimeStatus curStatus{};
    refreshLiveStatus(curMounted, curStatus);

    if (!curMounted.active) {
        res.ok      = true;
        res.message = "Ranura virtual ya vac\xC3\xAD""a";
        return res;
    }

    if (curStatus.running_is_mounted_gc) {
        res.ok      = false;
        res.blocked = true;
        res.message = "Cierra el juego del cartucho activo primero";
        return res;
    }

    ScopedSdmcMount sd;
    if (!sd.ok()) {
        res.ok      = false;
        res.message = "No se pudo montar sdmc:";
        return res;
    }

    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-OVL] Solicitando expulsion del cartucho virtual.");

    if (progress) progress("Expulsando cartucho virtual...");

    std::remove(kStatusPath);

    VgcCommandPacket pkt{};
    pkt.magic   = kCommandMagic;
    pkt.command = 2; // Unmount

    if (!writeCmdAtomic(&pkt, sizeof(pkt))) {
        vgcLog("[XCI-OVL][ERROR] No se pudo escribir comando Unmount en vgc_cmd.bin");
        res.ok      = false;
        res.message = "Error al enviar expulsi\xC3\xB3""n al sysm\xC3\xB3""dulo";
        return res;
    }

    bool ack = false;
#ifdef __SWITCH__
    for (int i = 0; i < 125; ++i) { // up to 5 s (125 x 40 ms)
        svcSleepThread(40000000ULL);
        VgcStatusPacket sp{};
        if (readStatusFile(sp) && sp.status == 2) {
            ack = true;
            break;
        }
    }
#else
    ack = true;
#endif

    if (!ack) {
        VgcMountedState check{};
        if (!readMountedFile(check)) {
            ack = true;
        }
    }

    if (!ack) {
        vgcLog("[XCI-OVL][ERROR] Timeout esperando confirmacion de expulsion");
        res.ok      = false;
        res.message = "El sysm\xC3\xB3""dulo no confirm\xC3\xB3 la expulsi\xC3\xB3""n";
        return res;
    }

    vgcLog("[XCI-OVL][OK] Cartucho virtual expulsado.");
    res.ok      = true;
    res.message = "Cartucho virtual expulsado";
    return res;
}

bool Backend::querySdMonitor(VgcSdMonSnapshot& outSnap, const char* commandPath) {
    std::memset(&outSnap, 0, sizeof(outSnap));
#ifdef __SWITCH__
    const char* path = (commandPath && commandPath[0]) ? commandPath : "@SdMon:/";
    FsFileSystem monFs{};
    if (R_FAILED(fsOpenFileSystemWithId(&monFs, 0, FsFileSystemType_ContentData,
                                        path, FsContentAttributes_None))) {
        return false;
    }
    FsFile f{};
    bool ok = false;
    if (R_SUCCEEDED(fsFsOpenFile(&monFs, "/snapshot.bin", FsOpenMode_Read, &f))) {
        u64 rb = 0;
        if (R_SUCCEEDED(fsFileRead(&f, 0, &outSnap, sizeof(outSnap), FsReadOption_None, &rb)) &&
            rb == sizeof(outSnap) &&
            outSnap.magic == VGC_SDMON_MAGIC &&
            outSnap.version == VGC_SDMON_VERSION) {
            ok = true;
        }
        fsFileClose(&f);
    }
    fsFsClose(&monFs);
    return ok;
#else
    (void)commandPath;
    return false;
#endif
}

} // namespace vgc_ovl
