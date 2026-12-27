#include "ecs.hpp"
#include <switchu/smi_protocol.hpp>
#include <switchu/file_log.hpp>

#include <stratosphere.hpp>
#include <stratosphere/fssrv/interface_adapters/fssrv_filesystem_interface_adapter.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

namespace ams::os {
    void Initialize();
}

namespace switchu::daemon {

namespace {

struct EcsServerOptions {
    static constexpr size_t PointerBufferSize = 0x800;
    static constexpr size_t MaxDomains = 0x40;
    static constexpr size_t MaxDomainObjects = 0x100;
    static constexpr bool CanDeferInvokeRequest = false;
    static constexpr bool CanManageMitmServers = false;
};

using EcsServerManager = ::ams::sf::hipc::ServerManager<0, EcsServerOptions, 8>;

/* 5 MiB StandardAllocator heap (libstratosphere backs all daemon malloc/__libnx_alloc calls,
 * including Quick-HOME 640x420 RGBA4444 double-buffered framebuffer + linear shadow ~1.7 MiB). */
constexpr size_t kAmsHeapSize = 5 * 1024 * 1024;
constexpr size_t kManagerThreadStackSize = 0x8000;
constexpr s32 kManagerThreadPriority = 10;

/* 13 MiB page-aligned BSS pool in Applet Pool (0 bytes on disk in exefs.nsp).
 * Caches /switch/SwitchU/bin/menu (main ~11.4 MiB + main.npdm ~1 KiB) once at boot
 * so EVERY HOME press serves loader 100% from RAM with 0 microSD / exFAT I/O. */
constexpr size_t kMenuRamCacheCapacity = 13 * 1024 * 1024;
constexpr size_t kMenuRamCacheMaxFiles = 16;

struct RamCacheEntry {
    char   name[64];
    size_t offset;
    size_t size;
};

alignas(::ams::os::MemoryPageSize) uint8_t g_amsHeap[kAmsHeapSize] = {};
alignas(::ams::os::MemoryPageSize) uint8_t g_menuRamPool[kMenuRamCacheCapacity] = {};
alignas(::ams::os::ThreadStackAlignment) uint8_t g_managerThreadStack[kManagerThreadStackSize] = {};

RamCacheEntry g_menuRamEntries[kMenuRamCacheMaxFiles] = {};
size_t g_menuRamFileCount = 0;
size_t g_menuRamUsedBytes = 0;
bool   g_menuRamAttempted = false;
bool   g_menuRamReady     = false;
std::mutex g_menuRamMutex;

EcsServerManager g_manager;
::ams::os::ThreadType g_managerThread = {};
std::once_flag g_runtimeOnce;
std::atomic<bool> g_allocatorReady{false};
std::atomic<bool> g_runtimeReady{false};

bool isMenuExefsPath(const char* path) {
    return path != nullptr && std::strcmp(path, "/switch/SwitchU/bin/menu") == 0;
}

const RamCacheEntry* findRamEntry(const char* fs_path) {
    if (!fs_path) return nullptr;
    const char* name = fs_path;
    while (*name == '/') ++name;
    if (*name == '\0') return nullptr;
    for (size_t i = 0; i < g_menuRamFileCount; ++i) {
        if (std::strcmp(g_menuRamEntries[i].name, name) == 0) {
            return &g_menuRamEntries[i];
        }
    }
    return nullptr;
}

bool ensureMenuRamCacheLoaded(const char* exefs_path) {
    if (!isMenuExefsPath(exefs_path))
        return false;

    std::lock_guard<std::mutex> lk(g_menuRamMutex);
    if (g_menuRamAttempted)
        return g_menuRamReady;
    g_menuRamAttempted = true;
    g_menuRamReady = false;
    g_menuRamFileCount = 0;
    g_menuRamUsedBytes = 0;

    FsFileSystem sd_fs = {};
    Result rc = fsOpenSdCardFileSystem(&sd_fs);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[ecs][ram] fsOpenSdCard FAIL: 0x%X (fallback to SD)", rc);
        return false;
    }

    FsDir dir = {};
    rc = fsFsOpenDirectory(&sd_fs, exefs_path, FsDirOpenMode_ReadFiles, &dir);
    if (R_FAILED(rc)) {
        fsFsClose(&sd_fs);
        switchu::FileLog::log("[ecs][ram] OpenDir '%s' FAIL: 0x%X (fallback to SD)", exefs_path, rc);
        return false;
    }

    FsDirectoryEntry dir_entries[kMenuRamCacheMaxFiles] = {};
    s64 read_entries = 0;
    rc = fsDirRead(&dir, &read_entries, kMenuRamCacheMaxFiles, dir_entries);
    fsDirClose(&dir);
    if (R_FAILED(rc) || read_entries <= 0) {
        fsFsClose(&sd_fs);
        switchu::FileLog::log("[ecs][ram] DirRead FAIL: 0x%X count=%lld (fallback to SD)",
                              rc, static_cast<long long>(read_entries));
        return false;
    }

    bool has_main = false;
    bool has_npdm = false;
    size_t cursor = 0;

    for (s64 i = 0; i < read_entries && g_menuRamFileCount < kMenuRamCacheMaxFiles; ++i) {
        if (dir_entries[i].type != FsDirEntryType_File)
            continue;

        const char* fname = dir_entries[i].name;
        if (!fname[0] || std::strlen(fname) >= sizeof(g_menuRamEntries[0].name))
            continue;

        char full_path[256] = {};
        std::snprintf(full_path, sizeof(full_path), "%s/%s", exefs_path, fname);

        FsFile f = {};
        rc = fsFsOpenFile(&sd_fs, full_path, FsOpenMode_Read, &f);
        if (R_FAILED(rc)) {
            fsFsClose(&sd_fs);
            switchu::FileLog::log("[ecs][ram] OpenFile '%s' FAIL: 0x%X (fallback to SD)", full_path, rc);
            return false;
        }

        s64 fsize = 0;
        rc = fsFileGetSize(&f, &fsize);
        if (R_FAILED(rc) || fsize < 0) {
            fsFileClose(&f);
            fsFsClose(&sd_fs);
            switchu::FileLog::log("[ecs][ram] GetSize '%s' FAIL: 0x%X", full_path, rc);
            return false;
        }

        const size_t aligned_off = (cursor + 15u) & ~size_t{15u};
        const size_t usize = static_cast<size_t>(fsize);
        if (aligned_off + usize > kMenuRamCacheCapacity) {
            fsFileClose(&f);
            fsFsClose(&sd_fs);
            switchu::FileLog::log("[ecs][ram] '%s' (%zu B) exceeds 16 MiB RAM cache (fallback to SD)",
                                  full_path, usize);
            return false;
        }

        size_t done = 0;
        while (done < usize) {
            const size_t chunk = std::min<size_t>(512u * 1024u, usize - done);
            u64 got = 0;
            rc = fsFileRead(&f, static_cast<s64>(done), g_menuRamPool + aligned_off + done,
                            chunk, FsReadOption_None, &got);
            if (R_FAILED(rc) || got == 0) {
                fsFileClose(&f);
                fsFsClose(&sd_fs);
                switchu::FileLog::log("[ecs][ram] Read '%s' FAIL: 0x%X at %zu/%zu",
                                      full_path, rc, done, usize);
                return false;
            }
            done += static_cast<size_t>(got);
        }
        fsFileClose(&f);

        auto& ent = g_menuRamEntries[g_menuRamFileCount++];
        std::strncpy(ent.name, fname, sizeof(ent.name) - 1);
        ent.name[sizeof(ent.name) - 1] = '\0';
        ent.offset = aligned_off;
        ent.size   = usize;
        cursor = aligned_off + usize;

        if (std::strcmp(fname, "main") == 0)      has_main = true;
        if (std::strcmp(fname, "main.npdm") == 0) has_npdm = true;
    }

    fsFsClose(&sd_fs);

    if (!has_main || !has_npdm) {
        g_menuRamFileCount = 0;
        g_menuRamUsedBytes = 0;
        switchu::FileLog::log("[ecs][ram] missing main/main.npdm in '%s' (fallback to SD)", exefs_path);
        return false;
    }

    g_menuRamUsedBytes = cursor;
    g_menuRamReady = true;
    switchu::FileLog::log("[ecs][ram] cached %s in RAM (%zu files, %zu bytes) — 0 SD I/O on HOME",
                          exefs_path, g_menuRamFileCount, g_menuRamUsedBytes);
    return true;
}

class RamExefsFile final : public ::ams::fs::fsa::IFile {
private:
    const uint8_t* m_data;
    size_t         m_size;
public:
    RamExefsFile(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}
    virtual ~RamExefsFile() override = default;
    virtual ::ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
        return ::ams::sf::cmif::InvalidDomainObjectId;
    }
private:
    virtual ::ams::Result DoRead(size_t* out, s64 offset, void* buffer, size_t size,
                                 const ::ams::fs::ReadOption&) override {
        if (offset < 0 || static_cast<size_t>(offset) >= m_size) {
            *out = 0;
            R_SUCCEED();
        }
        const size_t avail = m_size - static_cast<size_t>(offset);
        const size_t n = std::min(size, avail);
        if (n > 0) {
            std::memcpy(buffer, m_data + offset, n);
        }
        *out = n;
        R_SUCCEED();
    }
    virtual ::ams::Result DoGetSize(s64* out) override {
        *out = static_cast<s64>(m_size);
        R_SUCCEED();
    }
    virtual ::ams::Result DoFlush() override { R_SUCCEED(); }
    virtual ::ams::Result DoWrite(s64, const void*, size_t, const ::ams::fs::WriteOption&) override {
        R_THROW(::ams::fs::ResultUnsupportedOperation());
    }
    virtual ::ams::Result DoSetSize(s64) override {
        R_THROW(::ams::fs::ResultUnsupportedOperation());
    }
    virtual ::ams::Result DoOperateRange(void*, size_t, ::ams::fs::OperationId, s64, s64,
                                         const void*, size_t) override {
        R_THROW(::ams::fs::ResultUnsupportedOperation());
    }
};

class RamExefsDirectory final : public ::ams::fs::fsa::IDirectory {
private:
    size_t m_index = 0;
public:
    RamExefsDirectory() = default;
    virtual ~RamExefsDirectory() override = default;
    virtual ::ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
        return ::ams::sf::cmif::InvalidDomainObjectId;
    }
private:
    virtual ::ams::Result DoRead(s64* out_count, ::ams::fs::DirectoryEntry* out_entries,
                                 s64 max_entries) override {
        s64 n = 0;
        while (n < max_entries && m_index < g_menuRamFileCount) {
            const auto& src = g_menuRamEntries[m_index++];
            ::ams::fs::DirectoryEntry de{};
            std::strncpy(de.name, src.name, sizeof(de.name) - 1);
            de.type      = ::ams::fs::DirectoryEntryType_File;
            de.file_size = static_cast<s64>(src.size);
            out_entries[n++] = de;
        }
        *out_count = n;
        R_SUCCEED();
    }
    virtual ::ams::Result DoGetEntryCount(s64* out) override {
        *out = static_cast<s64>(g_menuRamFileCount - m_index);
        R_SUCCEED();
    }
};

class RamExefsFileSystem final : public ::ams::fs::fsa::IFileSystem {
public:
    RamExefsFileSystem() = default;
    virtual ~RamExefsFileSystem() override = default;
private:
    virtual ::ams::Result DoCreateFile(const ::ams::fs::Path&, s64, int) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoDeleteFile(const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoCreateDirectory(const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoDeleteDirectory(const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoDeleteDirectoryRecursively(const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoRenameFile(const ::ams::fs::Path&, const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoRenameDirectory(const ::ams::fs::Path&, const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoCleanDirectoryRecursively(const ::ams::fs::Path&) override { R_THROW(::ams::fs::ResultUnsupportedOperation()); }
    virtual ::ams::Result DoCommit() override { R_SUCCEED(); }
    virtual ::ams::Result DoGetEntryType(::ams::fs::DirectoryEntryType* out, const ::ams::fs::Path& path) override {
        const char* p = path.GetString();
        if (std::strcmp(p, "/") == 0) {
            *out = ::ams::fs::DirectoryEntryType_Directory;
            R_SUCCEED();
        }
        if (findRamEntry(p) != nullptr) {
            *out = ::ams::fs::DirectoryEntryType_File;
            R_SUCCEED();
        }
        R_THROW(::ams::fs::ResultPathNotFound());
    }
    virtual ::ams::Result DoOpenFile(std::unique_ptr<::ams::fs::fsa::IFile>* out_file,
                                     const ::ams::fs::Path& path, ::ams::fs::OpenMode) override {
        const RamCacheEntry* ent = findRamEntry(path.GetString());
        if (!ent) {
            R_THROW(::ams::fs::ResultPathNotFound());
        }
        *out_file = std::make_unique<RamExefsFile>(g_menuRamPool + ent->offset, ent->size);
        R_SUCCEED();
    }
    virtual ::ams::Result DoOpenDirectory(std::unique_ptr<::ams::fs::fsa::IDirectory>* out_dir,
                                          const ::ams::fs::Path& path, ::ams::fs::OpenDirectoryMode) override {
        if (std::strcmp(path.GetString(), "/") != 0) {
            R_THROW(::ams::fs::ResultPathNotFound());
        }
        *out_dir = std::make_unique<RamExefsDirectory>();
        R_SUCCEED();
    }
};

void managerThreadEntry(void*) {
    switchu::FileLog::log("[ecs] stratosphere manager thread started");
    g_manager.LoopProcess();
    switchu::FileLog::log("[ecs] stratosphere manager thread exiting");
}

Result initializeRuntime() {
    Result rc = 0;
    std::call_once(g_runtimeOnce, [&] {
        initializeExternalContentAllocator();

        auto amsRc = ::ams::os::CreateThread(&g_managerThread, managerThreadEntry, nullptr,
                                             g_managerThreadStack, sizeof(g_managerThreadStack),
                                             kManagerThreadPriority);
        rc = amsRc.GetValue();
        if (R_FAILED(rc)) {
            switchu::FileLog::log("[ecs] stratosphere CreateThread FAIL: 0x%X", rc);
            return;
        }

        ::ams::os::StartThread(&g_managerThread);
        g_runtimeReady.store(true);
        switchu::FileLog::log("[ecs] stratosphere runtime ready");
    });

    return g_runtimeReady.load() ? 0 : rc;
}

Result ldrAtmosRegisterExternalCode(uint64_t program_id, Handle* out_h) {
    return serviceDispatchIn(ldrShellGetServiceSession(),
        smi::kLdrAtmosRegisterExternalCode, program_id,
        .out_handle_attrs = { SfOutHandleAttr_HipcMove },
        .out_handles = out_h,
    );
}

Result ldrAtmosUnregisterExternalCode(uint64_t program_id) {
    return serviceDispatchIn(ldrShellGetServiceSession(),
        smi::kLdrAtmosUnregisterExternalCode, program_id);
}

}

void initializeExternalContentAllocator() {
    bool expected = false;
    if (g_allocatorReady.compare_exchange_strong(expected, true)) {
        ::ams::init::InitializeAllocator(g_amsHeap, sizeof(g_amsHeap));
        ::ams::os::Initialize();
        ::ams::os::SetThreadNamePointer(::ams::os::GetCurrentThread(), "SwitchU.daemon.Main");
    }
}

Result registerExternalContent(uint64_t program_id, const char* exefs_path) {
    Result rc = initializeRuntime();
    if (R_FAILED(rc))
        return rc;

    /* Fast path: serve /switch/SwitchU/bin/menu entirely from RAM (0 SD/exFAT I/O on HOME!). */
    const bool use_ram = ensureMenuRamCacheLoaded(exefs_path);

    Handle move_h = INVALID_HANDLE;
    rc = ldrAtmosRegisterExternalCode(program_id, &move_h);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[ecs] RegisterExternalCode FAIL: 0x%X", rc);
        return rc;
    }
    switchu::FileLog::log("[ecs] RegisterExternalCode ok program=0x%016lX server=0x%X ram=%d",
                          program_id, move_h, use_ram ? 1 : 0);

    std::shared_ptr<::ams::fs::fsa::IFileSystem> target_fs;
    if (use_ram) {
        target_fs = std::make_shared<RamExefsFileSystem>();
    } else {
        FsFileSystem sd_fs = {};
        rc = fsOpenSdCardFileSystem(&sd_fs);
        if (R_FAILED(rc)) {
            ldrAtmosUnregisterExternalCode(program_id);
            svcCloseHandle(move_h);
            switchu::FileLog::log("[ecs] fsOpenSdCard FAIL: 0x%X", rc);
            return rc;
        }

        auto remote_sd_fs = std::make_shared<::ams::fs::RemoteFileSystem>(sd_fs);
        auto subdir_fs = std::make_shared<::ams::fssystem::SubDirectoryFileSystem>(std::move(remote_sd_fs));

        ::ams::fs::Path exefs_fs_path;
        auto amsRc = exefs_fs_path.Initialize(exefs_path, std::strlen(exefs_path));
        if (amsRc.IsSuccess())
            amsRc = exefs_fs_path.Normalize(::ams::fs::PathFlags{});
        if (amsRc.IsSuccess())
            amsRc = subdir_fs->Initialize(exefs_fs_path);

        if (amsRc.IsFailure()) {
            rc = amsRc.GetValue();
            ldrAtmosUnregisterExternalCode(program_id);
            svcCloseHandle(move_h);
            switchu::FileLog::log("[ecs] SubDirectoryFileSystem init FAIL: 0x%X path=%s", rc, exefs_path);
            return rc;
        }
        target_fs = std::move(subdir_fs);
    }

    auto fs_object = ::ams::sf::CreateSharedObjectEmplaced<
        ::ams::fssrv::sf::IFileSystem,
        ::ams::fssrv::impl::FileSystemInterfaceAdapter>(std::move(target_fs), false);

    auto amsRc = g_manager.RegisterSession(move_h, ::ams::sf::cmif::ServiceObjectHolder(std::move(fs_object)));
    if (amsRc.IsFailure()) {
        rc = amsRc.GetValue();
        ldrAtmosUnregisterExternalCode(program_id);
        svcCloseHandle(move_h);
        switchu::FileLog::log("[ecs] RegisterSession FAIL: 0x%X", rc);
        return rc;
    }

    switchu::FileLog::log("[ecs] registered %s -> 0x%016lX via %s",
                          exefs_path, program_id, use_ram ? "ram-cache" : "sd-stratosphere");
    return 0;
}

Result unregisterExternalContent(uint64_t program_id) {
    Result rc = ldrAtmosUnregisterExternalCode(program_id);
    if (R_FAILED(rc))
        switchu::FileLog::log("[ecs] Unregister FAIL: 0x%X", rc);
    else
        switchu::FileLog::log("[ecs] unregistered 0x%016lX", program_id);
    return rc;
}

}
