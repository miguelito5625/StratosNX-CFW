/*
 * Copyright (c) Atmosphère-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include <stratosphere.hpp>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include "fsa/fs_mount_utils.hpp"
#include "impl/fs_file_system_proxy_service_object.hpp"
#include "impl/fs_file_system_service_object_adapter.hpp"
#if defined(ATMOSPHERE_OS_HORIZON)
#include "../fssrv/impl/fssrv_allocator_for_service_framework.hpp"
#include <stratosphere/fssrv/fssrv_interface_adapters.hpp>
#endif

namespace ams::fs {

    namespace {

        const char *GetGameCardMountNameSuffix(GameCardPartition which) {
            switch (which) {
                case GameCardPartition::Update: return impl::GameCardFileSystemMountNameUpdateSuffix;
                case GameCardPartition::Normal: return impl::GameCardFileSystemMountNameNormalSuffix;
                case GameCardPartition::Secure: return impl::GameCardFileSystemMountNameSecureSuffix;
                AMS_UNREACHABLE_DEFAULT_CASE();
            }
        }

        class GameCardCommonMountNameGenerator : public fsa::ICommonMountNameGenerator, public impl::Newable {
            private:
                const GameCardHandle m_handle;
                const GameCardPartition m_partition;
            public:
                explicit GameCardCommonMountNameGenerator(GameCardHandle h, GameCardPartition p) : m_handle(h), m_partition(p) { /* ... */ }

                virtual Result GenerateCommonMountName(char *dst, size_t dst_size) override {
                    /* Determine how much space we need. */
                    const size_t needed_size = util::Strnlen(impl::GameCardFileSystemMountName, MountNameLengthMax) + util::Strnlen(GetGameCardMountNameSuffix(m_partition), MountNameLengthMax) + sizeof(GameCardHandle) * 2 + 2;
                    AMS_ABORT_UNLESS(dst_size >= needed_size);

                    /* Generate the name. */
                    const auto size = util::SNPrintf(dst, dst_size, "%s%s%08x:", impl::GameCardFileSystemMountName, GetGameCardMountNameSuffix(m_partition), m_handle);
                    AMS_ASSERT(static_cast<size_t>(size) == needed_size - 1);
                    AMS_UNUSED(size);

                    R_SUCCEED();
                }
        };

    }

    Result GetGameCardHandle(GameCardHandle *out) {
        auto fsp = impl::GetFileSystemProxyServiceObject();

        /* Open a device operator. */
        sf::SharedPointer<fssrv::sf::IDeviceOperator> device_operator;
        AMS_FS_R_TRY(fsp->OpenDeviceOperator(std::addressof(device_operator)));

        /* Get the handle. */
        u32 handle;
        AMS_FS_R_TRY(device_operator->GetGameCardHandle(std::addressof(handle)));

        *out = handle;
        R_SUCCEED();
    }

    Result MountGameCardPartition(const char *name, GameCardHandle handle, GameCardPartition partition) {
        auto mount_impl = [=]() -> Result {
            /* Validate the mount name. */
            R_TRY(impl::CheckMountNameAllowingReserved(name));

            /* Open the gamecard filesystem. */
            auto fsp = impl::GetFileSystemProxyServiceObject();
            sf::SharedPointer<fssrv::sf::IFileSystem> fs;
            R_TRY(fsp->OpenGameCardFileSystem(std::addressof(fs), static_cast<u32>(handle), static_cast<u32>(partition)));

            /* Allocate a new filesystem wrapper. */
            auto fsa = std::make_unique<impl::FileSystemServiceObjectAdapter>(std::move(fs));
            R_UNLESS(fsa != nullptr, fs::ResultAllocationMemoryFailedInGameCardC());

            /* Allocate a new mountname generator. */
            auto generator = std::make_unique<GameCardCommonMountNameGenerator>(handle, partition);
            R_UNLESS(generator != nullptr, fs::ResultAllocationMemoryFailedInGameCardD());

            /* Register. */
            R_RETURN(fsa::Register(name, std::move(fsa), std::move(generator)));
        };

        /* Perform the mount. */
        AMS_FS_R_TRY(AMS_FS_IMPL_ACCESS_LOG_SYSTEM_MOUNT(mount_impl(), name, AMS_FS_IMPL_ACCESS_LOG_FORMAT_MOUNT_GAME_CARD_PARTITION(name, handle, partition)));

        /* Enable access logging. */
        AMS_FS_IMPL_ACCESS_LOG_SYSTEM_FS_ACCESSOR_ENABLE(name);

        R_SUCCEED();
    }

    bool IsGameCardInserted() {
        auto fsp = impl::GetFileSystemProxyServiceObject();

        /* Open a device operator. */
        sf::SharedPointer<fssrv::sf::IDeviceOperator> device_operator;
        AMS_FS_R_ABORT_UNLESS(fsp->OpenDeviceOperator(std::addressof(device_operator)));

        /* Get insertion status. */
        bool inserted;
        AMS_FS_R_ABORT_UNLESS(device_operator->IsGameCardInserted(std::addressof(inserted)));

        return inserted;
    }

    Result GetGameCardCid(void *dst, size_t size) {
        /* Check pre-conditions. */
        AMS_FS_R_UNLESS(size >= sizeof(gc::GameCardIdSet), fs::ResultInvalidSize());

        auto fsp = impl::GetFileSystemProxyServiceObject();

        /* Open a device operator. */
        sf::SharedPointer<fssrv::sf::IDeviceOperator> device_operator;
        AMS_FS_R_TRY(fsp->OpenDeviceOperator(std::addressof(device_operator)));

        /* Get the id set. */
        gc::GameCardIdSet gc_id_set;
        AMS_FS_R_TRY(device_operator->GetGameCardIdSet(sf::OutBuffer(std::addressof(gc_id_set), sizeof(gc_id_set)), static_cast<s64>(sizeof(gc_id_set))));

        /* Copy the id set to output. */
        std::memcpy(dst, std::addressof(gc_id_set), sizeof(gc_id_set));

        R_SUCCEED();
    }

    Result GetGameCardDeviceId(void *dst, size_t size) {
        auto fsp = impl::GetFileSystemProxyServiceObject();

        /* Open a device operator. */
        sf::SharedPointer<fssrv::sf::IDeviceOperator> device_operator;
        AMS_FS_R_TRY(fsp->OpenDeviceOperator(std::addressof(device_operator)));

        /* Get the cid. */
        AMS_FS_R_TRY(device_operator->GetGameCardDeviceId(sf::OutBuffer(dst, size), static_cast<s64>(size)));

        R_SUCCEED();
    }

    Result GetGameCardErrorReportInfo(GameCardErrorReportInfo *out) {
        auto fsp = impl::GetFileSystemProxyServiceObject();

        /* Open a device operator. */
        sf::SharedPointer<fssrv::sf::IDeviceOperator> device_operator;
        AMS_FS_R_TRY(fsp->OpenDeviceOperator(std::addressof(device_operator)));

        /* Get the error report info. */
        AMS_FS_R_TRY(device_operator->GetGameCardErrorReportInfo(out));

        R_SUCCEED();
    }

    namespace {

        #if defined(ATMOSPHERE_OS_HORIZON)
        constinit os::SdkMutex g_fresh_fsp_lock;
        constinit os::SdkMutex g_ncm_diag_log_lock;
        constinit os::SdkMutex g_ncm_log_cfg_lock;
        constinit std::atomic<bool> g_ncm_log_cfg_loaded{false};
        constinit std::atomic<u8>   g_ncm_log_level{1};        /* Default sin archivo: 1 = solo errores criticos */
        constinit std::atomic<bool> g_ncm_log_enabled{true};
        std::shared_ptr<::Service>  g_fresh_fsp_service;

        class OwnedFreshFspFile final : public fsa::IFile, public impl::Newable {
            NON_COPYABLE(OwnedFreshFspFile);
            NON_MOVEABLE(OwnedFreshFspFile);
            private:
                /* Declarar m_session ANTES que m_base garantiza que m_base cierre el sub-objeto
                 * CMIF remoto antes de que serviceClose cierre la sesion fsp-srv padre. */
                std::shared_ptr<::Service> m_session;
                std::unique_ptr<fsa::IFile> m_base;
            public:
                OwnedFreshFspFile(std::shared_ptr<::Service> session, std::unique_ptr<fsa::IFile> base)
                    : m_session(std::move(session)), m_base(std::move(base)) {}
                virtual ~OwnedFreshFspFile() override = default;
            public:
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override final {
                    return m_base->GetDomainObjectId();
                }
            private:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const fs::ReadOption &option) override final {
                    R_RETURN(m_base->Read(out, offset, buffer, size, option));
                }
                virtual Result DoGetSize(s64 *out) override final {
                    R_RETURN(m_base->GetSize(out));
                }
                virtual Result DoFlush() override final {
                    R_RETURN(m_base->Flush());
                }
                virtual Result DoWrite(s64 offset, const void *buffer, size_t size, const fs::WriteOption &option) override final {
                    R_RETURN(m_base->Write(offset, buffer, size, option));
                }
                virtual Result DoSetSize(s64 size) override final {
                    R_RETURN(m_base->SetSize(size));
                }
                virtual Result DoOperateRange(void *dst, size_t dst_size, fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override final {
                    R_RETURN(m_base->OperateRange(dst, dst_size, op_id, offset, size, src, src_size));
                }
        };

        class OwnedFreshFspDirectory final : public fsa::IDirectory, public impl::Newable {
            NON_COPYABLE(OwnedFreshFspDirectory);
            NON_MOVEABLE(OwnedFreshFspDirectory);
            private:
                std::shared_ptr<::Service> m_session;
                std::unique_ptr<fsa::IDirectory> m_base;
            public:
                OwnedFreshFspDirectory(std::shared_ptr<::Service> session, std::unique_ptr<fsa::IDirectory> base)
                    : m_session(std::move(session)), m_base(std::move(base)) {}
                virtual ~OwnedFreshFspDirectory() override = default;
            public:
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override final {
                    return m_base->GetDomainObjectId();
                }
            private:
                virtual Result DoRead(s64 *out_count, DirectoryEntry *out_entries, s64 max_entries) override final {
                    R_RETURN(m_base->Read(out_count, out_entries, max_entries));
                }
                virtual Result DoGetEntryCount(s64 *out) override final {
                    R_RETURN(m_base->GetEntryCount(out));
                }
        };

        class OwnedFreshFspFileSystem final : public fsa::IFileSystem, public impl::Newable {
            NON_COPYABLE(OwnedFreshFspFileSystem);
            NON_MOVEABLE(OwnedFreshFspFileSystem);
            private:
                /* Orden critico de miembros: m_base se destruye PRIMERO (cierra FsFileSystem
                 * en el dominio) y m_session se destruye DESPUES (cierra fsp-srv). */
                std::shared_ptr<::Service> m_session;
                std::unique_ptr<fsa::IFileSystem> m_base;
            public:
                OwnedFreshFspFileSystem(std::shared_ptr<::Service> session, std::unique_ptr<fsa::IFileSystem> base)
                    : m_session(std::move(session)), m_base(std::move(base)) {}
                virtual ~OwnedFreshFspFileSystem() override = default;
            private:
                virtual Result DoCreateFile(const fs::Path &path, s64 size, int flags) override final {
                    R_RETURN(m_base->CreateFile(path, size, flags));
                }
                virtual Result DoDeleteFile(const fs::Path &path) override final {
                    R_RETURN(m_base->DeleteFile(path));
                }
                virtual Result DoCreateDirectory(const fs::Path &path) override final {
                    R_RETURN(m_base->CreateDirectory(path));
                }
                virtual Result DoDeleteDirectory(const fs::Path &path) override final {
                    R_RETURN(m_base->DeleteDirectory(path));
                }
                virtual Result DoDeleteDirectoryRecursively(const fs::Path &path) override final {
                    R_RETURN(m_base->DeleteDirectoryRecursively(path));
                }
                virtual Result DoRenameFile(const fs::Path &old_path, const fs::Path &new_path) override final {
                    R_RETURN(m_base->RenameFile(old_path, new_path));
                }
                virtual Result DoRenameDirectory(const fs::Path &old_path, const fs::Path &new_path) override final {
                    R_RETURN(m_base->RenameDirectory(old_path, new_path));
                }
                virtual Result DoGetEntryType(DirectoryEntryType *out, const fs::Path &path) override final {
                    R_RETURN(m_base->GetEntryType(out, path));
                }
                virtual Result DoOpenFile(std::unique_ptr<fsa::IFile> *out_file, const fs::Path &path, OpenMode mode) override final {
                    std::unique_ptr<fsa::IFile> inner;
                    R_TRY(m_base->OpenFile(std::addressof(inner), path, mode));
                    auto wrapped = std::make_unique<OwnedFreshFspFile>(m_session, std::move(inner));
                    R_UNLESS(wrapped != nullptr, fs::ResultAllocationMemoryFailedNew());
                    *out_file = std::move(wrapped);
                    R_SUCCEED();
                }
                virtual Result DoOpenDirectory(std::unique_ptr<fsa::IDirectory> *out_dir, const fs::Path &path, OpenDirectoryMode mode) override final {
                    std::unique_ptr<fsa::IDirectory> inner;
                    R_TRY(m_base->OpenDirectory(std::addressof(inner), path, mode));
                    auto wrapped = std::make_unique<OwnedFreshFspDirectory>(m_session, std::move(inner));
                    R_UNLESS(wrapped != nullptr, fs::ResultAllocationMemoryFailedNew());
                    *out_dir = std::move(wrapped);
                    R_SUCCEED();
                }
                virtual Result DoCommit() override final {
                    R_RETURN(m_base->Commit());
                }
                virtual Result DoGetFreeSpaceSize(s64 *out, const fs::Path &path) override final {
                    R_RETURN(m_base->GetFreeSpaceSize(out, path));
                }
                virtual Result DoGetTotalSpaceSize(s64 *out, const fs::Path &path) override final {
                    R_RETURN(m_base->GetTotalSpaceSize(out, path));
                }
                virtual Result DoCleanDirectoryRecursively(const fs::Path &path) override final {
                    R_RETURN(m_base->CleanDirectoryRecursively(path));
                }
                virtual Result DoGetFileTimeStampRaw(FileTimeStampRaw *out, const fs::Path &path) override final {
                    R_RETURN(m_base->GetFileTimeStampRaw(out, path));
                }
                virtual Result DoQueryEntry(char *dst, size_t dst_size, const char *src, size_t src_size, fsa::QueryId query, const fs::Path &path) override final {
                    R_RETURN(m_base->QueryEntry(dst, dst_size, src, src_size, query, path));
                }
        };

        bool NcmStrEqCI(const char *a, const char *b) {
            if (!a || !b) return false;
            while (*a && *b) {
                char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + ('a' - 'A')) : *a;
                char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + ('a' - 'A')) : *b;
                if (ca != cb) return false;
                a++;
                b++;
            }
            return (*a == '\0' && *b == '\0');
        }

        void NcmTrimInPlace(char *s) {
            if (!s) return;
            size_t len = std::strlen(s);
            while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
                s[--len] = '\0';
            }
            char *p = s;
            while (*p == ' ' || *p == '\t') p++;
            if (p != s) {
                std::memmove(s, p, std::strlen(p) + 1);
            }
        }

        bool NcmParseBool(const char *val, bool fallback) {
            if (!val || !val[0]) return fallback;
            if (std::strcmp(val, "1") == 0 || NcmStrEqCI(val, "true") || NcmStrEqCI(val, "on") || NcmStrEqCI(val, "yes")) return true;
            if (std::strcmp(val, "0") == 0 || NcmStrEqCI(val, "false") || NcmStrEqCI(val, "off") || NcmStrEqCI(val, "no")) return false;
            return fallback;
        }

        bool IsCriticalNcmLogFmt(const char *fmt) {
            if (!fmt) return false;
            return std::strstr(fmt, "[ERR]") != nullptr ||
                   std::strstr(fmt, "[ERROR]") != nullptr ||
                   std::strstr(fmt, "[FATAL]") != nullptr ||
                   std::strstr(fmt, "[CRIT]") != nullptr ||
                   std::strstr(fmt, "FAILED") != nullptr ||
                   std::strstr(fmt, "FALLO") != nullptr ||
                   std::strstr(fmt, "abortado") != nullptr;
        }

        void EnsureNcmLogConfigLoaded() {
            if (g_ncm_log_cfg_loaded.load(std::memory_order_acquire)) {
                return;
            }
            std::scoped_lock lk(g_ncm_log_cfg_lock);
            if (g_ncm_log_cfg_loaded.load(std::memory_order_relaxed)) {
                return;
            }

            ::FsFileSystem sd{};
            if (R_FAILED(::fsOpenSdCardFileSystem(std::addressof(sd)))) {
                /* SD aun no disponible en arranque temprano: mantener default (nivel 1) y reintentar luego */
                return;
            }

            u8   level      = 1;
            bool enable_ncm = true;

            ::FsFile f{};
            if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd), "/stratosnx.ini", FsOpenMode_Read, std::addressof(f)))) {
                char buf[2048] = {};
                u64 read_bytes = 0;
                if (R_SUCCEEDED(::fsFileRead(std::addressof(f), 0, buf, sizeof(buf) - 1, FsReadOption_None, std::addressof(read_bytes))) && read_bytes > 0) {
                    buf[read_bytes] = '\0';
                    char section[32] = {};
                    char *cursor = buf;
                    if (read_bytes >= 3 && static_cast<u8>(cursor[0]) == 0xEF && static_cast<u8>(cursor[1]) == 0xBB && static_cast<u8>(cursor[2]) == 0xBF) {
                        cursor += 3;
                    }
                    while (*cursor) {
                        char *eol = cursor;
                        while (*eol && *eol != '\n' && *eol != '\r') eol++;
                        const bool had_more = (*eol != '\0');
                        *eol = '\0';

                        char line[256];
                        std::strncpy(line, cursor, sizeof(line) - 1);
                        line[sizeof(line) - 1] = '\0';
                        NcmTrimInPlace(line);

                        if (line[0] != '\0' && line[0] != ';' && line[0] != '#') {
                            if (line[0] == '[') {
                                char *rb = std::strchr(line, ']');
                                if (rb) {
                                    *rb = '\0';
                                    std::strncpy(section, line + 1, sizeof(section) - 1);
                                    section[sizeof(section) - 1] = '\0';
                                    NcmTrimInPlace(section);
                                }
                            } else {
                                char *eq = std::strchr(line, '=');
                                if (eq) {
                                    *eq = '\0';
                                    char *key = line;
                                    char *val = eq + 1;
                                    char *c1 = std::strchr(val, ';');
                                    if (c1) *c1 = '\0';
                                    char *c2 = std::strchr(val, '#');
                                    if (c2) *c2 = '\0';
                                    NcmTrimInPlace(key);
                                    NcmTrimInPlace(val);
                                    if (section[0] == '\0' || NcmStrEqCI(section, "logs")) {
                                        if (NcmStrEqCI(key, "log_level")) {
                                            if (val[0] == '0') level = 0;
                                            else if (val[0] == '1') level = 1;
                                            else if (val[0] >= '2' && val[0] <= '9') level = 2;
                                        } else if (NcmStrEqCI(key, "log_ncm")) {
                                            enable_ncm = NcmParseBool(val, true);
                                        }
                                    }
                                }
                            }
                        }

                        if (!had_more) break;
                        cursor = eol + 1;
                        while (*cursor == '\n' || *cursor == '\r') cursor++;
                    }
                }
                ::fsFileClose(std::addressof(f));
            }
            ::fsFsClose(std::addressof(sd));

            g_ncm_log_level.store(level, std::memory_order_release);
            g_ncm_log_enabled.store(enable_ncm, std::memory_order_release);
            g_ncm_log_cfg_loaded.store(true, std::memory_order_release);
        }

        void NcmDiagLogV(const char *fmt, va_list args) {
            EnsureNcmLogConfigLoaded();
            const u8 level = g_ncm_log_level.load(std::memory_order_acquire);
            if (level == 0 || !g_ncm_log_enabled.load(std::memory_order_acquire)) {
                return;
            }
            if (level == 1 && !IsCriticalNcmLogFmt(fmt)) {
                return;
            }

            char line[320];
            const unsigned long long tick = static_cast<unsigned long long>(os::GetSystemTick().GetInt64Value());
            int prefix_len = std::snprintf(line, sizeof(line) - 2, "[%llu] ", tick);
            if (prefix_len < 0) prefix_len = 0;
            int n = std::vsnprintf(line + prefix_len, sizeof(line) - static_cast<size_t>(prefix_len) - 2, fmt, args);
            if (n <= 0) return;
            int total = prefix_len + n;
            if (total > static_cast<int>(sizeof(line)) - 2) total = static_cast<int>(sizeof(line)) - 2;
            line[total++] = '\n';

            std::scoped_lock lk(g_ncm_diag_log_lock);
            ::FsFileSystem sd{};
            if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd)))) {
                ::FsFile f{};
                bool opened = false;
                for (int attempt = 0; attempt < 4; attempt++) {
                    if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log", FsOpenMode_Write | FsOpenMode_Append, std::addressof(f)))) {
                        opened = true;
                        break;
                    }
                    if (attempt == 0) {
                        /* Creacion diferida si log_level=1 omitio crear el archivo al arrancar */
                        ::fsFsCreateDirectory(std::addressof(sd), "/atmosphere");
                        ::fsFsCreateDirectory(std::addressof(sd), "/atmosphere/logs");
                        ::fsFsCreateFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log", 0, 0);
                    } else {
                        os::SleepThread(TimeSpan::FromMilliSeconds(3));
                    }
                }
                if (opened) {
                    s64 sz = 0;
                    if (R_SUCCEEDED(::fsFileGetSize(std::addressof(f), std::addressof(sz)))) {
                        constexpr s64 MaxLogBytes = 2LL * 1024LL * 1024LL;
                        if (sz >= MaxLogBytes) {
                            ::fsFileClose(std::addressof(f));
                            ::fsFsDeleteFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log.1");
                            ::fsFsRenameFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log", "/atmosphere/logs/vgc_debug.log.1");
                            ::fsFsCreateFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log", 0, 0);
                            if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd), "/atmosphere/logs/vgc_debug.log", FsOpenMode_Write | FsOpenMode_Append, std::addressof(f)))) {
                                sz = 0;
                            } else {
                                opened = false;
                            }
                        }
                        if (opened) {
                            ::fsFileWrite(std::addressof(f), sz, line, static_cast<u64>(total), FsWriteOption_Flush);
                        }
                    }
                    if (opened) {
                        ::fsFileClose(std::addressof(f));
                    }
                }
                ::fsFsClose(std::addressof(sd));
            }
        }

        void NcmDiagLog(const char *fmt, ...) {
            va_list args;
            va_start(args, fmt);
            NcmDiagLogV(fmt, args);
            va_end(args);
        }

        Result CreateScopedFreshFspService(std::shared_ptr<::Service> *out, const char *tag) {
            auto *raw = new (std::nothrow) ::Service{};
            R_UNLESS(raw != nullptr, fs::ResultAllocationMemoryFailedNew());
            std::shared_ptr<::Service> sess(raw, [](::Service *p) {
                if (p != nullptr) {
                    if (::serviceIsActive(p)) {
                        ::serviceClose(p);
                    }
                    delete p;
                }
            });

            const Result sm_rc = ::smGetService(sess.get(), "fsp-srv");
            if (R_FAILED(sm_rc)) {
                NcmDiagLog("[%s][DIAG] CreateScopedFreshFspService smGetService FAILED rc=0x%X", tag, sm_rc.GetValue());
                R_RETURN(sm_rc);
            }
            const Result dom_rc = ::serviceConvertToDomain(sess.get());
            if (R_FAILED(dom_rc)) {
                NcmDiagLog("[%s][DIAG] CreateScopedFreshFspService ConvertToDomain FAILED rc=0x%X", tag, dom_rc.GetValue());
                R_RETURN(dom_rc);
            }
            const u64 pid_placeholder = 0;
            const Result scp_rc = serviceDispatchIn(sess.get(), 1, pid_placeholder, .in_send_pid = true);
            if (R_FAILED(scp_rc)) {
                NcmDiagLog("[%s][DIAG] CreateScopedFreshFspService SetCurrentProcess FAILED rc=0x%X", tag, scp_rc.GetValue());
                R_RETURN(scp_rc);
            }
            *out = std::move(sess);
            R_SUCCEED();
        }

        Result EnsureFreshFspService() {
            if (g_fresh_fsp_service != nullptr) {
                R_SUCCEED();
            }
            std::shared_ptr<::Service> sess;
            R_TRY(CreateScopedFreshFspService(std::addressof(sess), "ncm"));
            const u32 oid = sess->object_id;
            g_fresh_fsp_service = std::move(sess);
            NcmDiagLog("[ncm][DIAG] EnsureFreshFspService OK (obj_id=%u)", oid);
            R_SUCCEED();
        }
        #endif

    }

    void CloseFreshFspService() {
        #if defined(ATMOSPHERE_OS_HORIZON)
        std::shared_ptr<::Service> old_sess;
        u32 oid = 0;
        {
            std::scoped_lock lk(g_fresh_fsp_lock);
            if (g_fresh_fsp_service != nullptr) {
                oid = g_fresh_fsp_service->object_id;
                old_sess = std::move(g_fresh_fsp_service);
            }
        }
        if (old_sess != nullptr) {
            const long remaining = old_sess.use_count() - 1;
            old_sess.reset();
            NcmDiagLog("[ncm][DIAG] CloseFreshFspService OK (obj_id=%u, remaining_refs=%ld)", oid, remaining);
        }
        #endif
    }

    Result GetGameCardHandleViaFreshFsp(GameCardHandle *out) {
        #if defined(ATMOSPHERE_OS_HORIZON)
        std::scoped_lock lk(g_fresh_fsp_lock);
        const Result ensure_rc = EnsureFreshFspService();
        if (R_SUCCEEDED(ensure_rc)) {
            ::FsDeviceOperator dev_op{};
            Result rc = serviceDispatch(g_fresh_fsp_service.get(), 400,
                .out_num_objects = 1,
                .out_objects     = std::addressof(dev_op.s),
            );
            if (R_SUCCEEDED(rc)) {
                u32 handle = 0;
                rc = serviceDispatchOut(std::addressof(dev_op.s), 202, handle);
                ::fsDeviceOperatorClose(std::addressof(dev_op));
                NcmDiagLog("[ncm][DIAG] GetGameCardHandleViaFreshFsp cmd202 rc=0x%X handle=0x%08X", rc.GetValue(), handle);
                if (R_SUCCEEDED(rc)) {
                    *out = handle;
                    R_SUCCEED();
                }
                R_RETURN(rc);
            }
            NcmDiagLog("[ncm][DIAG] GetGameCardHandleViaFreshFsp cmd400 FAILED rc=0x%X", rc.GetValue());
        } else {
            NcmDiagLog("[ncm][DIAG] GetGameCardHandleViaFreshFsp fallback to old fsp (ensure_rc=0x%X)", ensure_rc.GetValue());
        }
        #endif
        R_RETURN(GetGameCardHandle(out));
    }

    Result MountGameCardPartitionViaFreshFsp(const char *name, GameCardHandle handle, GameCardPartition partition) {
        #if defined(ATMOSPHERE_OS_HORIZON)
        auto mount_impl = [=]() -> Result {
            R_TRY(impl::CheckMountNameAllowingReserved(name));

            ::FsFileSystem raw_fs{};
            std::shared_ptr<::Service> sess_ref;
            {
                std::scoped_lock lk(g_fresh_fsp_lock);
                R_TRY(EnsureFreshFspService());
                const struct {
                    u32 handle;
                    u32 partition;
                } in = { static_cast<u32>(handle), static_cast<u32>(partition) };
                const Result open_rc = serviceDispatchIn(g_fresh_fsp_service.get(), 31, in,
                    .out_num_objects = 1,
                    .out_objects     = std::addressof(raw_fs.s),
                );
                NcmDiagLog("[ncm][DIAG] MountGameCardPartitionViaFreshFsp cmd31(h=0x%08X, p=%u) rc=0x%X",
                           static_cast<u32>(handle), static_cast<u32>(partition), open_rc.GetValue());
                R_TRY(open_rc);
                sess_ref = g_fresh_fsp_service;
            }

            auto raw_guard = SCOPE_GUARD { ::fsFsClose(std::addressof(raw_fs)); };
            using ObjectFactory = fssrv::impl::FileSystemObjectFactory;
            auto sf_fs = ObjectFactory::CreateSharedEmplaced<fssrv::sf::IFileSystem, fssrv::impl::RemoteFileSystem>(raw_fs);
            R_UNLESS(sf_fs != nullptr, fs::ResultAllocationMemoryFailedInGameCardC());
            raw_guard.Cancel();

            auto adapter = std::make_unique<impl::FileSystemServiceObjectAdapter>(std::move(sf_fs));
            R_UNLESS(adapter != nullptr, fs::ResultAllocationMemoryFailedInGameCardC());

            auto fsa = std::make_unique<OwnedFreshFspFileSystem>(std::move(sess_ref), std::move(adapter));
            R_UNLESS(fsa != nullptr, fs::ResultAllocationMemoryFailedInGameCardC());

            auto generator = std::make_unique<GameCardCommonMountNameGenerator>(handle, partition);
            R_UNLESS(generator != nullptr, fs::ResultAllocationMemoryFailedInGameCardD());

            R_RETURN(fsa::Register(name, std::move(fsa), std::move(generator)));
        };

        AMS_FS_R_TRY(AMS_FS_IMPL_ACCESS_LOG_SYSTEM_MOUNT(mount_impl(), name, AMS_FS_IMPL_ACCESS_LOG_FORMAT_MOUNT_GAME_CARD_PARTITION(name, handle, partition)));
        AMS_FS_IMPL_ACCESS_LOG_SYSTEM_FS_ACCESSOR_ENABLE(name);
        R_SUCCEED();
        #else
        R_RETURN(MountGameCardPartition(name, handle, partition));
        #endif
    }

    Result GetRightsIdViaFreshFsp(RightsId *out, u8 *out_key_generation, const char *path, ContentAttributes attr) {
        #if defined(ATMOSPHERE_OS_HORIZON)
        AMS_FS_R_UNLESS(out != nullptr,                fs::ResultNullptrArgument());
        AMS_FS_R_UNLESS(out_key_generation != nullptr, fs::ResultNullptrArgument());
        AMS_FS_R_UNLESS(path != nullptr,               fs::ResultNullptrArgument());

        char path_buf[FS_MAX_PATH] = {};
        std::strncpy(path_buf, path, FS_MAX_PATH - 1);

        std::scoped_lock lk(g_fresh_fsp_lock);
        if (R_SUCCEEDED(EnsureFreshFspService())) {
            const u8 in_attr = static_cast<u8>(attr);
            struct {
                u8 key_gen;
                u8 pad[7];
                u8 rights_id[16];
            } out_raw{};
            static_assert(sizeof(out_raw) == 0x18);

            const Result rc = serviceDispatchInOut(g_fresh_fsp_service.get(), 610, in_attr, out_raw,
                .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
                .buffers      = { { path_buf, FS_MAX_PATH } },
            );
            R_TRY(rc);
            *out_key_generation = out_raw.key_gen;
            std::memcpy(out, out_raw.rights_id, sizeof(RightsId));
            R_SUCCEED();
        }
        #endif
        R_RETURN(GetRightsId(out, out_key_generation, path, attr));
    }

    Result GetProgramIdViaFreshFsp(u64 *out_program_id, const char *path, ContentAttributes attr) {
        #if defined(ATMOSPHERE_OS_HORIZON)
        AMS_FS_R_UNLESS(out_program_id != nullptr, fs::ResultNullptrArgument());
        AMS_FS_R_UNLESS(path != nullptr,           fs::ResultNullptrArgument());

        char path_buf[FS_MAX_PATH] = {};
        std::strncpy(path_buf, path, FS_MAX_PATH - 1);

        std::scoped_lock lk(g_fresh_fsp_lock);
        if (R_SUCCEEDED(EnsureFreshFspService())) {
            const u8 in_attr = static_cast<u8>(attr);
            u64 pid = 0;
            const Result rc = serviceDispatchInOut(g_fresh_fsp_service.get(), 618, in_attr, pid,
                .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
                .buffers      = { { path_buf, FS_MAX_PATH } },
            );
            R_TRY(rc);
            *out_program_id = pid;
            R_SUCCEED();
        }
        #endif
        ncm::ProgramId tmp{};
        R_TRY(GetProgramId(std::addressof(tmp), path, attr));
        *out_program_id = tmp.value;
        R_SUCCEED();
    }

    Result MountContentViaFreshFsp(const char *name, const char *path, ContentAttributes attr, ContentType content_type) {
        #if defined(ATMOSPHERE_OS_HORIZON)
        auto mount_impl = [=]() -> Result {
            R_TRY(impl::CheckMountNameAllowingReserved(name));
            R_UNLESS(path != nullptr, fs::ResultInvalidPath());

            char path_buf[FS_MAX_PATH] = {};
            std::strncpy(path_buf, path, FS_MAX_PATH - 1);

            u32 fs_type = static_cast<u32>(::FsFileSystemType_ContentMeta);
            switch (content_type) {
                case ContentType_Control: fs_type = static_cast<u32>(::FsFileSystemType_ContentControl); break;
                case ContentType_Manual:  fs_type = static_cast<u32>(::FsFileSystemType_ContentManual);  break;
                case ContentType_Meta:    fs_type = static_cast<u32>(::FsFileSystemType_ContentMeta);    break;
                case ContentType_Data:    fs_type = static_cast<u32>(::FsFileSystemType_ContentData);    break;
                default: R_THROW(fs::ResultInvalidArgument());
            }

            ::FsFileSystem raw_fs{};
            std::shared_ptr<::Service> sess_ref;
            {
                std::scoped_lock lk(g_fresh_fsp_lock);
                R_TRY(EnsureFreshFspService());
                const struct {
                    u8  attributes;
                    u8  pad[3];
                    u32 fs_type;
                    u64 program_id;
                } in = { static_cast<u8>(attr), {0, 0, 0}, fs_type, ncm::InvalidProgramId.value };

                const Result open_rc = serviceDispatchIn(g_fresh_fsp_service.get(), 10, in,
                    .buffer_attrs    = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
                    .buffers         = { { path_buf, FS_MAX_PATH } },
                    .out_num_objects = 1,
                    .out_objects     = std::addressof(raw_fs.s),
                );
                NcmDiagLog("[ncm][DIAG] MountContentViaFreshFsp cmd10('%s', type=%u) rc=0x%X", path, fs_type, open_rc.GetValue());
                R_TRY(open_rc);
                sess_ref = g_fresh_fsp_service;
            }

            auto raw_guard = SCOPE_GUARD { ::fsFsClose(std::addressof(raw_fs)); };
            using ObjectFactory = fssrv::impl::FileSystemObjectFactory;
            auto sf_fs = ObjectFactory::CreateSharedEmplaced<fssrv::sf::IFileSystem, fssrv::impl::RemoteFileSystem>(raw_fs);
            R_UNLESS(sf_fs != nullptr, fs::ResultAllocationMemoryFailedInContentA());
            raw_guard.Cancel();

            auto adapter = std::make_unique<impl::FileSystemServiceObjectAdapter>(std::move(sf_fs));
            R_UNLESS(adapter != nullptr, fs::ResultAllocationMemoryFailedInContentA());

            auto fsa = std::make_unique<OwnedFreshFspFileSystem>(std::move(sess_ref), std::move(adapter));
            R_UNLESS(fsa != nullptr, fs::ResultAllocationMemoryFailedInContentA());

            R_RETURN(fsa::Register(name, std::move(fsa)));
        };

        AMS_FS_R_TRY(AMS_FS_IMPL_ACCESS_LOG_SYSTEM_MOUNT(mount_impl(), name, AMS_FS_IMPL_ACCESS_LOG_FORMAT_MOUNT_CONTENT_PATH(name, path, content_type)));
        AMS_FS_IMPL_ACCESS_LOG_SYSTEM_FS_ACCESSOR_ENABLE(name);
        R_SUCCEED();
        #else
        R_RETURN(MountContent(name, path, attr, content_type));
        #endif
    }

    namespace impl {

        void VgcLoaderDiagLog(const char *fmt, ...) {
            #if defined(ATMOSPHERE_OS_HORIZON)
            va_list args;
            va_start(args, fmt);
            NcmDiagLogV(fmt, args);
            va_end(args);
            #else
            AMS_UNUSED(fmt);
            #endif
        }

        void VgcNcmDiagLog(const char *fmt, ...) {
            #if defined(ATMOSPHERE_OS_HORIZON)
            va_list args;
            va_start(args, fmt);
            NcmDiagLogV(fmt, args);
            va_end(args);
            #else
            AMS_UNUSED(fmt);
            #endif
        }

        Result OpenCodeFileSystemViaFreshFsp(std::unique_ptr<fsa::IFileSystem> *out, const char *path, ContentAttributes attr, u64 program_id) {
            #if defined(ATMOSPHERE_OS_HORIZON)
            R_UNLESS(out != nullptr,  fs::ResultNullptrArgument());
            R_UNLESS(path != nullptr, fs::ResultInvalidPath());

            char path_buf[FS_MAX_PATH] = {};
            std::strncpy(path_buf, path, FS_MAX_PATH - 1);

            /* Sesion temporal por montaje: se cierra automaticamente en cuanto ScopedCodeMount termina,
             * sin retener ninguna sesion fsp-srv MITM permanente dentro de loader tras lanzar un XCI. */
            std::shared_ptr<::Service> scoped_sess;
            R_TRY(CreateScopedFreshFspService(std::addressof(scoped_sess), "ldr"));

            ::FsFileSystem raw_fs{};
            {
                const struct {
                    u8  attributes;
                    u8  pad[3];
                    u32 fs_type;
                    u64 program_id;
                } in = { static_cast<u8>(attr), {0, 0, 0}, 0u /* FileSystemProxyType_Code */, program_id };

                const Result open_rc = serviceDispatchIn(scoped_sess.get(), 10, in,
                    .buffer_attrs    = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
                    .buffers         = { { path_buf, FS_MAX_PATH } },
                    .out_num_objects = 1,
                    .out_objects     = std::addressof(raw_fs.s),
                );
                NcmDiagLog("[ldr][VGC] OpenCodeFileSystemViaFreshFsp cmd10('%s', pid=0x%016llX, scoped_oid=%u) rc=0x%X",
                           path, static_cast<unsigned long long>(program_id), scoped_sess->object_id, open_rc.GetValue());
                R_TRY(open_rc);
            }

            auto raw_guard = SCOPE_GUARD { ::fsFsClose(std::addressof(raw_fs)); };
            using ObjectFactory = fssrv::impl::FileSystemObjectFactory;
            auto sf_fs = ObjectFactory::CreateSharedEmplaced<fssrv::sf::IFileSystem, fssrv::impl::RemoteFileSystem>(raw_fs);
            R_UNLESS(sf_fs != nullptr, fs::ResultAllocationMemoryFailedInCodeA());
            raw_guard.Cancel();

            auto adapter = std::make_unique<impl::FileSystemServiceObjectAdapter>(std::move(sf_fs));
            R_UNLESS(adapter != nullptr, fs::ResultAllocationMemoryFailedInCodeA());

            auto fsa = std::make_unique<OwnedFreshFspFileSystem>(std::move(scoped_sess), std::move(adapter));
            R_UNLESS(fsa != nullptr, fs::ResultAllocationMemoryFailedInCodeA());

            *out = std::move(fsa);
            R_SUCCEED();
            #else
            AMS_UNUSED(out, path, attr, program_id);
            R_THROW(fs::ResultUnsupportedOperation());
            #endif
        }

        Result OpenCodeFileSystemWithPatchViaFreshFsp(std::unique_ptr<fsa::IFileSystem> *out, u64 program_id) {
            #if defined(ATMOSPHERE_OS_HORIZON)
            R_UNLESS(out != nullptr, fs::ResultNullptrArgument());

            /* Verificar rapidamente si hay un cartucho virtual montado antes de consultar fs.mitm (0 impacto en cartuchos fisicos reales). */
            {
                bool vgc_active = false;
                ::FsFileSystem sd{};
                if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd)))) {
                    ::FsFile mf{};
                    if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd), "/atmosphere/vgc_mounted.bin", FsOpenMode_Read, std::addressof(mf)))) {
                        u32 magic = 0;
                        u64 rb = 0;
                        if (R_SUCCEEDED(::fsFileRead(std::addressof(mf), 0, std::addressof(magic), sizeof(magic), FsReadOption_None, std::addressof(rb))) &&
                            rb == sizeof(magic) && magic == 0x5647434Du) {
                            vgc_active = true;
                        }
                        ::fsFileClose(std::addressof(mf));
                    }
                    ::fsFsClose(std::addressof(sd));
                }
                R_UNLESS(vgc_active, fs::ResultTargetNotFound());
            }

            std::shared_ptr<::Service> scoped_sess;
            R_TRY(CreateScopedFreshFspService(std::addressof(scoped_sess), "ldr"));

            ::FsFileSystem raw_fs{};
            {
                const struct {
                    u32 fs_type;
                    u32 pad;
                    u64 program_id;
                } in = { 0u /* FileSystemProxyType_Code */, 0u, program_id };

                const Result open_rc = serviceDispatchIn(scoped_sess.get(), 7, in,
                    .out_num_objects = 1,
                    .out_objects     = std::addressof(raw_fs.s),
                );
                NcmDiagLog("[ldr][VGC] OpenCodeFileSystemWithPatchViaFreshFsp cmd7(pid=0x%016llX, type=0, scoped_oid=%u) rc=0x%X",
                           static_cast<unsigned long long>(program_id), scoped_sess->object_id, open_rc.GetValue());
                R_TRY(open_rc);
            }

            auto raw_guard = SCOPE_GUARD { ::fsFsClose(std::addressof(raw_fs)); };
            using ObjectFactory = fssrv::impl::FileSystemObjectFactory;
            auto sf_fs = ObjectFactory::CreateSharedEmplaced<fssrv::sf::IFileSystem, fssrv::impl::RemoteFileSystem>(raw_fs);
            R_UNLESS(sf_fs != nullptr, fs::ResultAllocationMemoryFailedInCodeA());
            raw_guard.Cancel();

            auto adapter = std::make_unique<impl::FileSystemServiceObjectAdapter>(std::move(sf_fs));
            R_UNLESS(adapter != nullptr, fs::ResultAllocationMemoryFailedInCodeA());

            auto fsa = std::make_unique<OwnedFreshFspFileSystem>(std::move(scoped_sess), std::move(adapter));
            R_UNLESS(fsa != nullptr, fs::ResultAllocationMemoryFailedInCodeA());

            *out = std::move(fsa);
            R_SUCCEED();
            #else
            AMS_UNUSED(out, program_id);
            R_THROW(fs::ResultUnsupportedOperation());
            #endif
        }

        void NotifyProgramLaunchedNonVgcViaFreshFsp(u64 program_id) {
            #if defined(ATMOSPHERE_OS_HORIZON)
            /* Cero sobrecarga cuando no hay cartucho virtual montado. */
            bool vgc_active = false;
            {
                ::FsFileSystem sd{};
                if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd)))) {
                    ::FsFile mf{};
                    if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd), "/atmosphere/vgc_mounted.bin", FsOpenMode_Read, std::addressof(mf)))) {
                        u32 magic = 0;
                        u64 rb = 0;
                        if (R_SUCCEEDED(::fsFileRead(std::addressof(mf), 0, std::addressof(magic), sizeof(magic), FsReadOption_None, std::addressof(rb))) &&
                            rb == sizeof(magic) && magic == 0x5647434Du) {
                            vgc_active = true;
                        }
                        ::fsFileClose(std::addressof(mf));
                    }
                    ::fsFsClose(std::addressof(sd));
                }
            }
            if (!vgc_active) return;

            std::shared_ptr<::Service> scoped_sess;
            if (R_FAILED(CreateScopedFreshFspService(std::addressof(scoped_sess), "ldr"))) return;

            char path_buf[FS_MAX_PATH] = {};
            std::strncpy(path_buf, "@VgcCtrl:non_vgc", FS_MAX_PATH - 1);
            const struct {
                u8  attributes;
                u8  pad[3];
                u32 fs_type;
                u64 program_id;
            } in = { 0u, {0, 0, 0}, 0u, program_id };
            ::FsFileSystem dummy_fs{};
            const Result rc = serviceDispatchIn(scoped_sess.get(), 10, in,
                .buffer_attrs    = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
                .buffers         = { { path_buf, FS_MAX_PATH } },
                .out_num_objects = 1,
                .out_objects     = std::addressof(dummy_fs.s),
            );
            if (R_SUCCEEDED(rc)) {
                ::fsFsClose(std::addressof(dummy_fs));
            }
            NcmDiagLog("[ldr][VGC] NotifyProgramLaunchedNonVgc(pid=0x%016llX)", static_cast<unsigned long long>(program_id));
            #else
            AMS_UNUSED(program_id);
            #endif
        }

    }

}
