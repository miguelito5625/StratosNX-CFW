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
#include <atomic>
#include "../amsmitm_fs_utils.hpp"
#include "../amsmitm_initialization.hpp"
#include "fs_shim.h"
#include "fs_mitm_service.hpp"
#include "fsmitm_boot0storage.hpp"
#include "fsmitm_calibration_binary_storage.hpp"
#include "fsmitm_layered_romfs_storage.hpp"
#include "fsmitm_save_utils.hpp"
#include "fsmitm_readonly_layered_filesystem.hpp"
#include "fsmitm_vgc.hpp"
#include "fsmitm_usb.hpp"
#include "fsmitm_usb_switch_fs.hpp"
#include "fsmitm_sdmon.hpp"

namespace ams::mitm::fs {

    using namespace ams::fs;

    namespace {

        constexpr const ams::fs::Path AtmosphereHblWebContentDirPath = fs::MakeConstantPath("/atmosphere/hbl_html/");
        constexpr const char ProgramWebContentDir[] = "/manual_html/";

        constinit os::SdkMutex g_boot0_detect_lock;
        constinit bool g_detected_boot0_kind = false;
        constinit bool g_is_boot0_custom_public_key = false;

        constinit fssrv::impl::ProgramIndexMapInfoManager g_program_index_map_info_manager;

        bool IsBoot0CustomPublicKey(::FsStorage &storage) {
            if (AMS_UNLIKELY(!g_detected_boot0_kind)) {
                std::scoped_lock lk(g_boot0_detect_lock);

                if (AMS_LIKELY(!g_detected_boot0_kind)) {
                    g_is_boot0_custom_public_key = DetectBoot0CustomPublicKey(storage);
                    g_detected_boot0_kind = true;
                }
            }

            return g_is_boot0_custom_public_key;
        }

        bool GetSettingsItemBooleanValue(const char *name, const char *key) {
            u8 tmp = 0;
            AMS_ABORT_UNLESS(settings::fwdbg::GetSettingsItemValue(std::addressof(tmp), sizeof(tmp), name, key) == sizeof(tmp));
            return (tmp != 0);
        }

        template<typename... Arguments>
        constexpr ALWAYS_INLINE auto MakeSharedFileSystem(Arguments &&... args) {
            return sf::CreateSharedObjectEmplaced<ams::fssrv::sf::IFileSystem, ams::fssrv::impl::FileSystemInterfaceAdapter>(std::forward<Arguments>(args)...);
        }

        template<typename... Arguments>
        constexpr ALWAYS_INLINE auto MakeSharedStorage(Arguments &&... args) {
            return sf::CreateSharedObjectEmplaced<ams::fssrv::sf::IStorage, ams::fssrv::impl::StorageInterfaceAdapter>(std::forward<Arguments>(args)...);
        }
        
        template<typename... Arguments>
        constexpr ALWAYS_INLINE auto MakeSharedStorageForBatchRead(Arguments &&... args) {
            return sf::CreateSharedObjectEmplaced<ams::fssrv::sf::IStorageForBatchRead, ams::fssrv::impl::StorageInterfaceAdapterForBatchRead>(std::forward<Arguments>(args)...);
        }

        Result OpenHblWebContentFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> &out, ncm::ProgramId program_id) {
            /* Verify eligibility. */
            bool is_hbl;
            R_UNLESS(R_SUCCEEDED(ams::pm::info::IsHblProgramId(std::addressof(is_hbl), program_id)), sm::mitm::ResultShouldForwardToSession());
            R_UNLESS(is_hbl,                                                     sm::mitm::ResultShouldForwardToSession());

            /* Hbl html directory must exist. */
            {
                FsDir d;
                R_UNLESS(R_SUCCEEDED(mitm::fs::OpenSdDirectory(std::addressof(d), AtmosphereHblWebContentDirPath.GetString(), fs::OpenDirectoryMode_Directory)), sm::mitm::ResultShouldForwardToSession());
                fsDirClose(std::addressof(d));
            }

            /* Open the SD card using fs.mitm's session. */
            FsFileSystem sd_fs;
            R_TRY(fsOpenSdCardFileSystem(std::addressof(sd_fs)));
            const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(sd_fs.s))};
            std::unique_ptr<fs::fsa::IFileSystem> sd_ifs = std::make_unique<fs::RemoteFileSystem>(sd_fs);

            auto subdir_fs = std::make_unique<fssystem::SubDirectoryFileSystem>(std::move(sd_ifs));
            R_TRY(subdir_fs->Initialize(AtmosphereHblWebContentDirPath));

            out.SetValue(MakeSharedFileSystem(std::make_shared<fs::ReadOnlyFileSystem>(std::move(subdir_fs)), false), target_object_id);
            R_SUCCEED();
        }

        Result OpenProgramSpecificWebContentFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> &out, ncm::ProgramId program_id, FsFileSystemType filesystem_type, Service *fwd, const fssrv::sf::Path *path, bool with_id, bool with_attributes) {
            /* Directory must exist. */
            R_UNLESS(HasSdManualHtmlContent(program_id), sm::mitm::ResultShouldForwardToSession());

            /* Open the SD card using fs.mitm's session. */
            FsFileSystem sd_fs;
            R_TRY(fsOpenSdCardFileSystem(std::addressof(sd_fs)));
            const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(sd_fs.s))};
            std::unique_ptr<fs::fsa::IFileSystem> sd_ifs = std::make_unique<fs::RemoteFileSystem>(sd_fs);

            /* Format the subdirectory path. */
            char program_web_content_raw_path[0x100];
            FormatAtmosphereSdPath(program_web_content_raw_path, sizeof(program_web_content_raw_path), program_id, ProgramWebContentDir);

            ams::fs::Path program_web_content_path;
            R_TRY(program_web_content_path.SetShallowBuffer(program_web_content_raw_path));

            /* Make a new filesystem. */
            {
                auto subdir_fs = std::make_unique<fssystem::SubDirectoryFileSystem>(std::move(sd_ifs));
                R_TRY(subdir_fs->Initialize(program_web_content_path));

                std::shared_ptr<fs::fsa::IFileSystem> new_fs = nullptr;

                /* Try to open the existing fs. */
                FsFileSystem base_fs;
                bool opened_base_fs = false;
                if (with_attributes) {
                    opened_base_fs = R_SUCCEEDED(fsOpenFileSystemWithIdFwd(fwd, std::addressof(base_fs), path->str, FsContentAttributes_None, static_cast<u64>(program_id), filesystem_type));
                } else if (with_id) {
                    opened_base_fs = R_SUCCEEDED(fsOpenFileSystemWithIdObsoleteFwd(fwd, std::addressof(base_fs), path->str, static_cast<u64>(program_id), filesystem_type));
                } else {
                    opened_base_fs = R_SUCCEEDED(fsOpenFileSystemWithPatchFwd(fwd, std::addressof(base_fs), static_cast<u64>(program_id), filesystem_type));
                }

                if (opened_base_fs) {
                    /* Create a layered adapter. */
                    new_fs = std::make_shared<ReadOnlyLayeredFileSystem>(std::move(subdir_fs), std::make_unique<fs::RemoteFileSystem>(base_fs));
                } else {
                    /* Without an existing FS, just make a read only adapter to the subdirectory. */
                    new_fs = std::make_shared<fs::ReadOnlyFileSystem>(std::move(subdir_fs));
                }

                out.SetValue(MakeSharedFileSystem(std::move(new_fs), false), target_object_id);
            }

            R_SUCCEED();
        }

        Result OpenWebContentFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> &out, ncm::ProgramId client_program_id, ncm::ProgramId program_id, FsFileSystemType filesystem_type, Service *fwd, const fssrv::sf::Path *path, bool with_id, bool with_attributes, bool try_program_specific) {
            /* Check first that we're a web applet opening web content. */
            R_UNLESS(ncm::IsWebAppletId(client_program_id),             sm::mitm::ResultShouldForwardToSession());
            R_UNLESS(filesystem_type == FsFileSystemType_ContentManual, sm::mitm::ResultShouldForwardToSession());

            /* Try to mount the HBL web filesystem. If this succeeds then we're done. */
            R_SUCCEED_IF(R_SUCCEEDED(OpenHblWebContentFileSystem(out, program_id)));

            /* If program specific override shouldn't be attempted, fall back. */
            R_UNLESS(try_program_specific, sm::mitm::ResultShouldForwardToSession());

            /* If we're not opening a HBL filesystem, just try to open a generic one. */
            R_RETURN(OpenProgramSpecificWebContentFileSystem(out, program_id, filesystem_type, fwd, path, with_id, with_attributes));
        }

    }

    bool HasSdManualHtmlContent(ncm::ProgramId program_id) {
        /* Directory must exist. */
        FsDir d;
        if (R_SUCCEEDED(OpenAtmosphereSdDirectory(std::addressof(d), program_id, ProgramWebContentDir, fs::OpenDirectoryMode_Directory))) {
            ::fsDirClose(std::addressof(d));
            return true;
        } else {
            return false;
        }
    }

    namespace {

        /* Dos pools completamente aislados de DomainObjectId altos (0x3800..0x3FFF < MaxDomainObjects=0x4000):
         *  - Pool VGC/NCA/USB: 0x3800..0x3BFF (1024 IDs, mutex independiente)
         *  - Pool Cola SD:     0x3C00..0x3FFF (1024 IDs, mutex independiente)
         * Ambos quedan >= 0x3800 para que EntryManager::FreeEntry nunca los cruce con IDs bajos de fs real ni Ns,
         * mientras evitan contencion o comparticion de bitmap entre montajes XCI/VGC y handles SD de apps/homebrew. */
        constexpr u32 VgcVirtualDomainIdBase  = 0x3800;
        constexpr u32 VgcVirtualDomainIdCount = 1024;
        constexpr u32 SdqVirtualDomainIdBase  = 0x3C00;
        constexpr u32 SdqVirtualDomainIdCount = 1024;
        static_assert(VgcVirtualDomainIdCount % 64 == 0);
        static_assert(SdqVirtualDomainIdCount % 64 == 0);
        static_assert(VgcVirtualDomainIdBase + VgcVirtualDomainIdCount == SdqVirtualDomainIdBase);
        static_assert(SdqVirtualDomainIdBase + SdqVirtualDomainIdCount <= 0x4000);

        constinit os::SdkMutex     g_vgc_dom_id_lock;
        constinit u64              g_vgc_dom_id_bitmap[VgcVirtualDomainIdCount / 64] = {};
        constinit u32              g_vgc_dom_id_cursor = 0;
        constinit std::atomic<u32> g_vgc_dom_id_active{0};

        constinit os::SdkMutex     g_sdq_dom_id_lock;
        constinit u64              g_sdq_dom_id_bitmap[SdqVirtualDomainIdCount / 64] = {};
        constinit u32              g_sdq_dom_id_cursor = 0;
        constinit std::atomic<u32> g_sdq_dom_id_active{0};
        constinit std::atomic_bool g_dom_counters_registered{false};

        constinit std::atomic<u32> g_gcfs_ns_last_handle{0};
        constinit std::atomic<u32> g_gcfs_ns_open_seq{0};

        void EnsureVirtualDomainCountersRegistered() {
            if (AMS_UNLIKELY(!g_dom_counters_registered.load(std::memory_order_acquire))) {
                bool expected = false;
                if (g_dom_counters_registered.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                    sdmon::SetVirtualDomainCounters(std::addressof(g_vgc_dom_id_active), std::addressof(g_sdq_dom_id_active));
                }
            }
        }

        u32 AllocateVirtualDomainId(bool use_sdq_pool) {
            EnsureVirtualDomainCountersRegistered();
            if (use_sdq_pool) {
                std::scoped_lock lk(g_sdq_dom_id_lock);
                for (u32 n = 0; n < SdqVirtualDomainIdCount; n++) {
                    const u32 slot = (g_sdq_dom_id_cursor + n) % SdqVirtualDomainIdCount;
                    const u32 word = slot / 64;
                    const u64 mask = 1ULL << (slot % 64);
                    if ((g_sdq_dom_id_bitmap[word] & mask) == 0) {
                        g_sdq_dom_id_bitmap[word] |= mask;
                        g_sdq_dom_id_cursor = (slot + 1) % SdqVirtualDomainIdCount;
                        g_sdq_dom_id_active.fetch_add(1, std::memory_order_relaxed);
                        return SdqVirtualDomainIdBase + slot;
                    }
                }
                return 0;
            }
            std::scoped_lock lk(g_vgc_dom_id_lock);
            for (u32 n = 0; n < VgcVirtualDomainIdCount; n++) {
                const u32 slot = (g_vgc_dom_id_cursor + n) % VgcVirtualDomainIdCount;
                const u32 word = slot / 64;
                const u64 mask = 1ULL << (slot % 64);
                if ((g_vgc_dom_id_bitmap[word] & mask) == 0) {
                    g_vgc_dom_id_bitmap[word] |= mask;
                    g_vgc_dom_id_cursor = (slot + 1) % VgcVirtualDomainIdCount;
                    g_vgc_dom_id_active.fetch_add(1, std::memory_order_relaxed);
                    return VgcVirtualDomainIdBase + slot;
                }
            }
            return 0;
        }

        void FreeVirtualDomainId(u32 id) {
            if (id >= SdqVirtualDomainIdBase && id < SdqVirtualDomainIdBase + SdqVirtualDomainIdCount) {
                const u32 slot = id - SdqVirtualDomainIdBase;
                std::scoped_lock lk(g_sdq_dom_id_lock);
                const u64 mask = 1ULL << (slot % 64);
                if ((g_sdq_dom_id_bitmap[slot / 64] & mask) != 0) {
                    g_sdq_dom_id_bitmap[slot / 64] &= ~mask;
                    g_sdq_dom_id_active.fetch_sub(1, std::memory_order_relaxed);
                }
                return;
            }
            if (id >= VgcVirtualDomainIdBase && id < VgcVirtualDomainIdBase + VgcVirtualDomainIdCount) {
                const u32 slot = id - VgcVirtualDomainIdBase;
                std::scoped_lock lk(g_vgc_dom_id_lock);
                const u64 mask = 1ULL << (slot % 64);
                if ((g_vgc_dom_id_bitmap[slot / 64] & mask) != 0) {
                    g_vgc_dom_id_bitmap[slot / 64] &= ~mask;
                    g_vgc_dom_id_active.fetch_sub(1, std::memory_order_relaxed);
                }
            }
        }

        u32 AllocateVgcVirtualDomainId() {
            return AllocateVirtualDomainId(false);
        }

        void FreeVgcVirtualDomainId(u32 id) {
            FreeVirtualDomainId(id);
        }

        /* Wrapper de IFile / IDirectory / IFileSystem que asigna DomainObjectId altos (0x3800..0x3FFF) a cada
         * sub-objeto abierto (evitando ReserveIds() sobre IDs bajos) y soporta trazado selectivo GCFS (trace_mode:
         * 0 = sin traza, 1 = montaje/NCM sin spam DirRead, 2 = traza completa en lanzamiento Ns). */
        class VgcVirtualDomainFile final : public ams::fs::fsa::IFile {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::unique_ptr<ams::fs::fsa::IFile> m_base;
                u32 m_vid;
                u32 m_trace_mode;
                u64 m_cli_pid;
                u32 m_read_logs;
                char m_path[96];
            public:
                VgcVirtualDomainFile(std::unique_ptr<ams::fs::fsa::IFile> base, u32 trace_mode, u64 cli_pid, const char *path, std::shared_ptr<::Service> fwd_keepalive = nullptr, bool use_sdq_pool = false)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_vid(AllocateVirtualDomainId(use_sdq_pool)), m_trace_mode(trace_mode), m_cli_pid(cli_pid), m_read_logs(0) {
                    std::strncpy(m_path, path ? path : "", sizeof(m_path) - 1);
                    m_path[sizeof(m_path) - 1] = '\0';
                }
                virtual ~VgcVirtualDomainFile() override {
                    m_base.reset();
                    m_fwd_keepalive.reset();
                    FreeVgcVirtualDomainId(m_vid);
                }
            public:
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return (m_vid != 0) ? sf::cmif::DomainObjectId{m_vid} : sf::cmif::InvalidDomainObjectId;
                }
            private:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &option) override {
                    const Result rc = m_base->Read(out, offset, buffer, size, option);
                    if (m_trace_mode != 0 && (m_read_logs < (m_trace_mode >= 2 ? 4u : 2u) || R_FAILED(rc))) {
                        m_read_logs++;
                        const size_t got = (R_SUCCEEDED(rc) && out != nullptr) ? *out : 0;
                        u32 first4 = 0;
                        if (R_SUCCEEDED(rc) && buffer != nullptr && got >= 4) {
                            std::memcpy(std::addressof(first4), buffer, sizeof(first4));
                        }
                        vgc::VgcLog("[mitm][GCFS] FileRead(cli=0x%llX, '%s', off=0x%llX, sz=%zu) -> rc=0x%X got=%zu head=0x%08X",
                                    static_cast<unsigned long long>(m_cli_pid), m_path,
                                    static_cast<unsigned long long>(offset), size,
                                    rc.GetValue(), got, first4);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoGetSize(s64 *out) override {
                    const Result rc = m_base->GetSize(out);
                    if (m_trace_mode != 0) {
                        vgc::VgcLog("[mitm][GCFS] FileGetSize(cli=0x%llX, '%s') -> rc=0x%X sz=%lld",
                                    static_cast<unsigned long long>(m_cli_pid), m_path,
                                    rc.GetValue(), (R_SUCCEEDED(rc) && out != nullptr) ? static_cast<long long>(*out) : -1LL);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoFlush() override {
                    R_RETURN(m_base->Flush());
                }
                virtual Result DoWrite(s64 offset, const void *buffer, size_t size, const ams::fs::WriteOption &option) override {
                    R_RETURN(m_base->Write(offset, buffer, size, option));
                }
                virtual Result DoSetSize(s64 size) override {
                    R_RETURN(m_base->SetSize(size));
                }
                virtual Result DoOperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    const Result rc = m_base->OperateRange(dst, dst_size, op_id, offset, size, src, src_size);
                    if (m_trace_mode != 0 && R_FAILED(rc)) {
                        vgc::VgcLog("[mitm][GCFS] FileOpRange(cli=0x%llX, '%s', op=%u, off=0x%llX, sz=0x%llX) -> rc=0x%X",
                                    static_cast<unsigned long long>(m_cli_pid), m_path,
                                    static_cast<unsigned>(op_id),
                                    static_cast<unsigned long long>(offset),
                                    static_cast<unsigned long long>(size), rc.GetValue());
                    }
                    R_RETURN(rc);
                }
        };

        class VgcVirtualDomainDirectory final : public ams::fs::fsa::IDirectory {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::unique_ptr<ams::fs::fsa::IDirectory> m_base;
                u32 m_vid;
                u32 m_trace_mode;
                u64 m_cli_pid;
                char m_path[96];
            public:
                VgcVirtualDomainDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> base, u32 trace_mode, u64 cli_pid, const char *path, std::shared_ptr<::Service> fwd_keepalive = nullptr, bool use_sdq_pool = false)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_vid(AllocateVirtualDomainId(use_sdq_pool)), m_trace_mode(trace_mode), m_cli_pid(cli_pid) {
                    std::strncpy(m_path, path ? path : "", sizeof(m_path) - 1);
                    m_path[sizeof(m_path) - 1] = '\0';
                }
                virtual ~VgcVirtualDomainDirectory() override {
                    m_base.reset();
                    m_fwd_keepalive.reset();
                    FreeVgcVirtualDomainId(m_vid);
                }
            public:
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return (m_vid != 0) ? sf::cmif::DomainObjectId{m_vid} : sf::cmif::InvalidDomainObjectId;
                }
            private:
                virtual Result DoRead(s64 *out_count, ams::fs::DirectoryEntry *out_entries, s64 max_entries) override {
                    const Result rc = m_base->Read(out_count, out_entries, max_entries);
                    if (m_trace_mode >= 2 || (m_trace_mode != 0 && R_FAILED(rc))) {
                        const s64 cnt = (R_SUCCEEDED(rc) && out_count != nullptr) ? *out_count : -1;
                        const char *first_name = (cnt > 0 && out_entries != nullptr) ? out_entries[0].name : "";
                        vgc::VgcLog("[mitm][GCFS] DirRead(cli=0x%llX, '%s', max=%lld) -> rc=0x%X cnt=%lld first='%s'",
                                    static_cast<unsigned long long>(m_cli_pid), m_path,
                                    static_cast<long long>(max_entries), rc.GetValue(),
                                    static_cast<long long>(cnt), first_name);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoGetEntryCount(s64 *out) override {
                    const Result rc = m_base->GetEntryCount(out);
                    if (m_trace_mode >= 2 || (m_trace_mode != 0 && R_FAILED(rc))) {
                        vgc::VgcLog("[mitm][GCFS] DirCount(cli=0x%llX, '%s') -> rc=0x%X cnt=%lld",
                                    static_cast<unsigned long long>(m_cli_pid), m_path,
                                    rc.GetValue(), (R_SUCCEEDED(rc) && out != nullptr) ? static_cast<long long>(*out) : -1LL);
                    }
                    R_RETURN(rc);
                }
        };

        class VgcVirtualDomainFileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::shared_ptr<ams::fs::fsa::IFileSystem> m_base;
                u32 m_trace_mode;
                u64 m_cli_pid;
                bool m_use_sdq_pool;
            public:
                VgcVirtualDomainFileSystem(std::shared_ptr<ams::fs::fsa::IFileSystem> base, u32 trace_mode, u64 cli_pid, std::shared_ptr<::Service> fwd_keepalive = nullptr, bool use_sdq_pool = false)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_trace_mode(trace_mode), m_cli_pid(cli_pid), m_use_sdq_pool(use_sdq_pool) {}
            private:
                virtual Result DoCreateFile(const ams::fs::Path &path, s64 size, int flags) override {
                    R_RETURN(m_base->CreateFile(path, size, flags));
                }
                virtual Result DoDeleteFile(const ams::fs::Path &path) override {
                    R_RETURN(m_base->DeleteFile(path));
                }
                virtual Result DoCreateDirectory(const ams::fs::Path &path) override {
                    R_RETURN(m_base->CreateDirectory(path));
                }
                virtual Result DoDeleteDirectory(const ams::fs::Path &path) override {
                    R_RETURN(m_base->DeleteDirectory(path));
                }
                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &path) override {
                    R_RETURN(m_base->DeleteDirectoryRecursively(path));
                }
                virtual Result DoRenameFile(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    R_RETURN(m_base->RenameFile(old_path, new_path));
                }
                virtual Result DoRenameDirectory(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    R_RETURN(m_base->RenameDirectory(old_path, new_path));
                }
                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    const Result rc = m_base->GetEntryType(out, path);
                    if (m_trace_mode != 0) {
                        vgc::VgcLog("[mitm][GCFS] GetEntryType(cli=0x%llX, '%s') -> rc=0x%X type=%d",
                                    static_cast<unsigned long long>(m_cli_pid), path.GetString(),
                                    rc.GetValue(), (R_SUCCEEDED(rc) && out != nullptr) ? static_cast<int>(*out) : -1);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    std::unique_ptr<ams::fs::fsa::IFile> inner;
                    const Result rc = m_base->OpenFile(std::addressof(inner), path, mode);
                    if (m_trace_mode != 0) {
                        vgc::VgcLog("[mitm][GCFS] OpenFile(cli=0x%llX, '%s', mode=0x%X) -> rc=0x%X",
                                    static_cast<unsigned long long>(m_cli_pid), path.GetString(),
                                    static_cast<unsigned>(mode), rc.GetValue());
                    }
                    if (R_SUCCEEDED(rc) && out_file != nullptr) {
                        *out_file = std::make_unique<VgcVirtualDomainFile>(std::move(inner), m_trace_mode, m_cli_pid, path.GetString(), m_fwd_keepalive, m_use_sdq_pool);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *out_dir, const ams::fs::Path &path, ams::fs::OpenDirectoryMode mode) override {
                    std::unique_ptr<ams::fs::fsa::IDirectory> inner;
                    const Result rc = m_base->OpenDirectory(std::addressof(inner), path, mode);
                    if (m_trace_mode >= 2 || (m_trace_mode != 0 && R_FAILED(rc))) {
                        vgc::VgcLog("[mitm][GCFS] OpenDir(cli=0x%llX, '%s', mode=0x%X) -> rc=0x%X",
                                    static_cast<unsigned long long>(m_cli_pid), path.GetString(),
                                    static_cast<unsigned>(mode), rc.GetValue());
                    }
                    if (R_SUCCEEDED(rc) && out_dir != nullptr) {
                        *out_dir = std::make_unique<VgcVirtualDomainDirectory>(std::move(inner), m_trace_mode, m_cli_pid, path.GetString(), m_fwd_keepalive, m_use_sdq_pool);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoCommit() override {
                    R_RETURN(m_base->Commit());
                }
                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    R_RETURN(m_base->GetFreeSpaceSize(out, path));
                }
                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    R_RETURN(m_base->GetTotalSpaceSize(out, path));
                }
                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &path) override {
                    R_RETURN(m_base->CleanDirectoryRecursively(path));
                }
                virtual Result DoGetFileTimeStampRaw(ams::fs::FileTimeStampRaw *out, const ams::fs::Path &path) override {
                    R_RETURN(m_base->GetFileTimeStampRaw(out, path));
                }
                virtual Result DoQueryEntry(char *dst, size_t dst_size, const char *src, size_t src_size, ams::fs::fsa::QueryId query, const ams::fs::Path &path) override {
                    const Result rc = m_base->QueryEntry(dst, dst_size, src, src_size, query, path);
                    if (m_trace_mode != 0) {
                        vgc::VgcLog("[mitm][GCFS] QueryEntry(cli=0x%llX, '%s', q=%u) -> rc=0x%X",
                                    static_cast<unsigned long long>(m_cli_pid), path.GetString(),
                                    static_cast<unsigned>(query), rc.GetValue());
                    }
                    R_RETURN(rc);
                }
        };

        /* Mantiene vivo un objeto remoto "ancla" o reserva de ID virtual alto mientras viva el objeto virtual. */
        template<typename T, typename Closer>
        std::shared_ptr<T> AttachRemoteAnchor(std::shared_ptr<T> obj, Closer closer) {
            T *raw = obj.get();
            std::shared_ptr<void> holder(nullptr, [obj = std::move(obj), closer = std::move(closer)](void *) mutable {
                obj.reset();
                closer();
            });
            return std::shared_ptr<T>(holder, raw);
        }

        void SetAnchoredVirtualFileSystemWithCloseHook(
            sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> &out,
            Service *fwd,
            std::shared_ptr<fs::fsa::IFileSystem> vfs,
            bool prefer_virtual_id,
            u64 close_cli_pid,
            u32 close_handle,
            u32 close_partition,
            u32 trace_mode = 0,
            std::shared_ptr<::Service> fwd_keepalive = nullptr,
            bool use_sdq_pool = false)
        {
            AMS_UNUSED(fwd, prefer_virtual_id);
            /* Envolver SIEMPRE con VgcVirtualDomainFileSystem para que IFile/IDirectory hijos reciban IDs altos
             * (VGC: 0x3800..0x3BFF, Cola SD: 0x3C00..0x3FFF) mediante m_is_mitm_interface=true y jamas colisionen
             * con fs real ni disparen ReserveIds(). */
            std::shared_ptr<fs::fsa::IFileSystem> dom_vfs =
                std::make_shared<VgcVirtualDomainFileSystem>(std::move(vfs), trace_mode, close_cli_pid, std::move(fwd_keepalive), use_sdq_pool);
            const u32 vid = AllocateVirtualDomainId(use_sdq_pool);
            if (vid != 0) {
                const sf::cmif::DomainObjectId target_object_id{vid};
                auto attached = AttachRemoteAnchor(std::move(dom_vfs), [vid, close_cli_pid, close_handle, close_partition]() {
                    FreeVirtualDomainId(vid);
                    if (close_handle != 0) {
                        vgc::NotifyGameCardFileSystemClosed(close_cli_pid, close_handle, close_partition);
                    }
                });
                out.SetValue(MakeSharedFileSystem(std::move(attached), false, true /* is_mitm_interface */), target_object_id);
                return;
            }
            if (close_handle != 0) {
                auto attached = AttachRemoteAnchor(std::move(dom_vfs), [close_cli_pid, close_handle, close_partition]() {
                    vgc::NotifyGameCardFileSystemClosed(close_cli_pid, close_handle, close_partition);
                });
                out.SetValue(MakeSharedFileSystem(std::move(attached), false, true));
                return;
            }
            out.SetValue(MakeSharedFileSystem(std::move(dom_vfs), false, true));
        }

        void SetAnchoredVirtualFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> &out, Service *fwd, std::shared_ptr<fs::fsa::IFileSystem> vfs, bool prefer_virtual_id = false, std::shared_ptr<::Service> fwd_keepalive = nullptr, bool use_sdq_pool = false) {
            SetAnchoredVirtualFileSystemWithCloseHook(out, fwd, std::move(vfs), prefer_virtual_id, 0, 0, 0, 0, std::move(fwd_keepalive), use_sdq_pool);
        }

        void SetAnchoredVirtualStorage(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> &out, Service *fwd, std::shared_ptr<fs::IStorage> vst, bool prefer_virtual_id = false) {
            AMS_UNUSED(fwd, prefer_virtual_id);
            const u32 vid = AllocateVgcVirtualDomainId();
            if (vid != 0) {
                const sf::cmif::DomainObjectId target_object_id{vid};
                auto attached = AttachRemoteAnchor(std::move(vst), [vid]() { FreeVgcVirtualDomainId(vid); });
                out.SetValue(MakeSharedStorage(std::move(attached)), target_object_id);
                return;
            }
            out.SetValue(MakeSharedStorage(std::move(vst)));
        }

        void SetAnchoredVirtualStorageForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> &out, Service *fwd, std::shared_ptr<fs::IStorageForBatchRead> vst, bool prefer_virtual_id = false) {
            AMS_UNUSED(fwd, prefer_virtual_id);
            const u32 vid = AllocateVgcVirtualDomainId();
            if (vid != 0) {
                const sf::cmif::DomainObjectId target_object_id{vid};
                auto attached = AttachRemoteAnchor(std::move(vst), [vid]() { FreeVgcVirtualDomainId(vid); });
                out.SetValue(MakeSharedStorageForBatchRead(std::move(attached)), target_object_id);
                return;
            }
            out.SetValue(MakeSharedStorageForBatchRead(std::move(vst)));
        }

        /* Solo titulos comerciales reales (01..., no HBL, no forwarders 05..., no applets del sistema)
         * lanzados efectivamente desde VGC (no desde SD/NAND instalado) pueden residir en un XCI montado. */
        bool CanClientProgramLiveInMountedXci(const sm::MitmProcessInfo &client_info) {
            const u64 pid = client_info.program_id.value;
            if (client_info.override_status.IsHbl()) return false;
            if ((pid >> 56) == 0x05u) return false;
            if (!ncm::IsApplicationId(client_info.program_id)) return false;
            if (vgc::IsProgramLaunchedNonVgc(pid)) return false;
            return true;
        }

    }

    Result FsMitmService::OpenDataFileSystemByCurrentProcess(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out) {
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            char gc_path[0x100];
            if (vgc::FindNcaInMountedXci(m_client_info.program_id.value, fssystem::NcaHeader::ContentType::Program, gc_path, sizeof(gc_path))) {
                std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
                const Result rc = vgc::OpenVirtualNcaFileSystem(gc_path, 1 /* Rom */, std::addressof(nca_fs));
                vgc::VgcLog("[mitm] fsp-srv 2 OpenDataFileSystemByCurrentProcess(cli=0x%016llX, '%s') -> rc=0x%X (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value), gc_path, rc.GetValue());
                R_TRY(rc);
                SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::OpenFileSystemWithPatch(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id, u32 file_system_proxy_type) {
        const Result web_rc = OpenWebContentFileSystem(out, m_client_info.program_id, program_id, static_cast<FsFileSystemType>(file_system_proxy_type), m_forward_service.get(), nullptr, false, false, m_client_info.override_status.IsProgramSpecific());
        if (!sm::mitm::ResultShouldForwardToSession::Includes(web_rc)) {
            R_RETURN(web_rc);
        }

        if (file_system_proxy_type <= 2) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (vgc::FindProgramNcaPairInMountedXci(program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
                const Result rc = vgc::OpenVirtualNcaFileSystemWithOptionalPatch(base_path, patch_path, file_system_proxy_type, std::addressof(nca_fs));
                vgc::VgcLog("[mitm] fsp-srv 7 OpenFileSystemWithPatch(cli=0x%016llX, pid=0x%016llX, type=%u, base='%s', patch='%s') -> rc=0x%X (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value),
                            file_system_proxy_type, base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue());
                R_TRY(rc);
                if (file_system_proxy_type == 0 && m_client_info.program_id == ncm::SystemProgramId::Loader) {
                    vgc::ClearProgramLaunchedNonVgc(program_id.value);
                }
                SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        } else {
            char gc_path[0x100];
            if (vgc::FindNcaInMountedXciByProxyType(program_id.value, file_system_proxy_type, gc_path, sizeof(gc_path))) {
                std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
                const Result rc = vgc::OpenVirtualNcaFileSystem(gc_path, file_system_proxy_type, std::addressof(nca_fs));
                vgc::VgcLog("[mitm] fsp-srv 7 OpenFileSystemWithPatch(cli=0x%016llX, pid=0x%016llX, type=%u, '%s') -> rc=0x%X (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value),
                            file_system_proxy_type, gc_path, rc.GetValue());
                R_TRY(rc);
                SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::OpenFileSystemWithIdObsolete(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, ncm::ProgramId program_id, u32 file_system_proxy_type) {
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
            const Result rc = vgc::OpenVirtualNcaFileSystem(path.str, file_system_proxy_type, std::addressof(nca_fs));
            vgc::VgcLog("[mitm] fsp-srv 8 OpenFileSystemWithIdObsolete(cli=0x%016llX, '%s', pid=0x%016llX, type=%u) -> rc=0x%X (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str,
                        static_cast<unsigned long long>(program_id.value), file_system_proxy_type, rc.GetValue());
            R_TRY(rc);
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
            R_SUCCEED();
        }
        R_RETURN(OpenWebContentFileSystem(out, m_client_info.program_id, program_id, static_cast<FsFileSystemType>(file_system_proxy_type), m_forward_service.get(), std::addressof(path), true, false, m_client_info.override_status.IsProgramSpecific()));
    }

    Result FsMitmService::OpenDataFileSystemByProgramId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id) {
        char base_path[0x100] = {};
        char patch_path[0x100] = {};
        if (vgc::FindProgramNcaPairInMountedXci(program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
            std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
            const Result rc = vgc::OpenVirtualNcaFileSystemWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(nca_fs));
            vgc::VgcLog("[mitm] fsp-srv 9 OpenDataFileSystemByProgramId(cli=0x%016llX, pid=0x%016llX, base='%s', patch='%s') -> rc=0x%X (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value),
                        static_cast<unsigned long long>(program_id.value),
                        base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue());
            R_TRY(rc);
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
            R_SUCCEED();
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }
    
    Result FsMitmService::OpenFileSystemWithId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, u8 content_attributes, ncm::ProgramId program_id, u32 file_system_proxy_type) {
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
            const Result rc = vgc::OpenVirtualNcaFileSystem(path.str, file_system_proxy_type, std::addressof(nca_fs));
            vgc::VgcLog("[mitm] fsp-srv 10 OpenFileSystemWithId(cli=0x%016llX, '%s', pid=0x%016llX, type=%u) -> rc=0x%X (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str,
                        static_cast<unsigned long long>(program_id.value), file_system_proxy_type, rc.GetValue());
            R_TRY(rc);
            if (file_system_proxy_type == 0 && m_client_info.program_id == ncm::SystemProgramId::Loader && program_id.value != 0) {
                vgc::ClearProgramLaunchedNonVgc(program_id.value);
            }
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
            R_SUCCEED();
        }
        /* Composicion hibrida: Loader solicita ExeFS de un Patch instalado en SD (@VgcExtPatch:/...) sobre Base XCI montado.
         * Prefijo exclusivo @VgcExtPatch:/ para NUNCA reenviar a fsp-srv real si falla (evita desajuste ExeFS SD vs RomFS XCI). */
        if (std::strncmp(path.str, "@VgcExtPatch:/", 14) == 0) {
            if (m_client_info.program_id != ncm::SystemProgramId::Loader ||
                file_system_proxy_type != 0 ||
                !vgc::IsVirtualGameCardMounted()) {
                R_THROW(ams::fs::ResultPathNotFound());
            }
            std::shared_ptr<fs::fsa::IFileSystem> ext_fs;
            R_TRY(vgc::TryOpenExternalPatchFileSystemForMountedXci(path.str, program_id.value, file_system_proxy_type, std::addressof(ext_fs)));
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(ext_fs), false);
            R_SUCCEED();
        }
        if (vgc::IsVgcCtrlPath(path.str)) {
            Result ctrl_rc = ResultSuccess();
            if (vgc::TryHandleVgcCtrlPath(path.str, program_id.value, std::addressof(ctrl_rc))) {
                R_RETURN(ctrl_rc);
            }
            std::shared_ptr<fs::fsa::IFileSystem> ctrl_fs;
            R_TRY(vgc::OpenVgcCtrlFileSystem(path.str, std::addressof(ctrl_fs)));
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(ctrl_fs), true);
            R_SUCCEED();
        }
        if (vgc::IsVgcProbePath(path.str)) {
            std::shared_ptr<fs::fsa::IFileSystem> probe_fs;
            R_TRY(vgc::OpenVgcProbeNcaFileSystem(path.str, file_system_proxy_type, std::addressof(probe_fs)));
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(probe_fs), true);
            R_SUCCEED();
        }
        if (std::strcmp(path.str, "@VgcPoke:/") == 0 || std::strcmp(path.str, "@VgcPoke:") == 0) {
            vgc::NotifyVgcStateChanged();
            R_THROW(ams::fs::ResultPathNotFound());
        }
        if (sdmon::IsSdMonPath(path.str)) {
            Result ctrl_rc = ResultSuccess();
            if (sdmon::TryHandleControlPath(path.str, program_id.value, std::addressof(ctrl_rc))) {
                R_RETURN(ctrl_rc);
            }
            std::shared_ptr<fs::fsa::IFileSystem> mon_fs;
            R_TRY(sdmon::OpenSdMonFileSystem(path.str, std::addressof(mon_fs)));
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(mon_fs), true);
            R_SUCCEED();
        }
        if (std::strcmp(path.str, "@SdRaw:/") == 0 || std::strcmp(path.str, "@SdRaw:") == 0) {
            FsFileSystem raw_sd{};
            std::shared_ptr<::Service> fwd_keepalive;
            if (m_forward_service != nullptr) {
                R_TRY(fsOpenSdCardFileSystemFwd(m_forward_service.get(), std::addressof(raw_sd)));
                fwd_keepalive = m_forward_service;
            } else {
                R_TRY(fsOpenSdCardFileSystem(std::addressof(raw_sd)));
            }
            auto raw_fs = std::make_shared<RemoteFileSystem>(raw_sd);
            R_UNLESS(raw_fs != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
            vgc::VgcLog("[mitm] fsp-srv 10 OpenFileSystemWithId(cli=0x%016llX, '%s') -> OK (RAW-SD)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str);
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(raw_fs), true, std::move(fwd_keepalive));
            R_SUCCEED();
        }
        if (vgc::usb::IsUsbPath(path.str)) {
            std::shared_ptr<fs::fsa::IFileSystem> usb_fs;
            const Result rc = vgc::usb::OpenUsbVolumeFileSystem(path.str, std::addressof(usb_fs));
            vgc::VgcLog("[mitm] fsp-srv 10 OpenFileSystemWithId(cli=0x%016llX, '%s') -> rc=0x%X (VGC-USB-FS)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str, rc.GetValue());
            R_TRY(rc);
            SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(usb_fs), true);
            R_SUCCEED();
        }
        AMS_UNUSED(content_attributes);
        R_RETURN(OpenWebContentFileSystem(out, m_client_info.program_id, program_id, static_cast<FsFileSystemType>(file_system_proxy_type), m_forward_service.get(), std::addressof(path), true, true, m_client_info.override_status.IsProgramSpecific()));
    }

    Result FsMitmService::OpenSdCardFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out) {
        /* 1. Redireccion estandar de /Nintendo para ns en emuMMC (intacta). */
        if (m_client_info.program_id == ncm::SystemProgramId::Ns && emummc::IsActive()) {
            sdmon::RecordSdMount(ncm::SystemProgramId::Ns.value, false, false);
            /* Create a new SD card filesystem. */
            FsFileSystem sd_fs;
            R_TRY(fsOpenSdCardFileSystemFwd(m_forward_service.get(), std::addressof(sd_fs)));
            const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(sd_fs.s))};

            /* Return output filesystem. */
            auto redir_fs = std::make_shared<fssystem::DirectoryRedirectionFileSystem>(std::make_unique<RemoteFileSystem>(sd_fs));
            R_TRY(redir_fs->InitializeWithFixedPath("/Nintendo", emummc::GetNintendoDirPath()));

            out.SetValue(MakeSharedFileSystem(std::move(redir_fs), false), target_object_id);
            R_SUCCEED();
        }

        /* 2. Overlay transparente USB -> sdmc:/switch (y carpetas de datos de ports en raiz USB)
         * SOLO cuando exista un USB utilizable con carpetas expuestas, excluyendo:
         * - qlaunch (SwitchU daemon + ECS), sysmodulos del sistema y PhotoViewer (HomeNX menu / qlaunchmod)
         * - Gestores SD/USB dedicados (Tinfoil 050000BADDAD0000, XCI Loader V2 055843494C440000) que no viven
         *   en el overlay USB y sufren contencion si se proxean a traves de fs.mitm.
         * En modo diagnostico (@SdMon:on o /stratosnx_sdmon.flag en SD de pruebas), envuelve clientes no-qlaunch
         * con MonitoredFileSystem (en RAM) para medir in_flight, ops/s y ultima ruta en vivo. */
        const u64 cli_pid = m_client_info.program_id.value;
        const bool is_system_home_or_applet =
            (m_client_info.program_id == ncm::SystemAppletId::Qlaunch) ||
            (m_client_info.program_id == ncm::SystemAppletId::PhotoViewer) ||
            (m_client_info.program_id == ncm::SystemAppletId::MaintenanceMenu);
        const bool skip_usb_overlay =
            is_system_home_or_applet ||
            (cli_pid == 0x050000BADDAD0000ULL) || /* Tinfoil */
            (cli_pid == 0x055843494C440000ULL);   /* XCI Loader NX V2 forwarder */

        bool want_usb_overlay =
            !skip_usb_overlay &&
            vgc::usb::HasExposedUsbDirs() &&
            (m_client_info.override_status.IsHbl() ||
             ncm::IsApplicationId(m_client_info.program_id) ||
             ((cli_pid >> 56) == 0x05u));

        /* Permitir desactivar opcionalmente en system_settings.ini ([atmosphere] enable_usb_switch_overlay = u8!0x0) */
        if (want_usb_overlay) {
            u8 enabled_opt = 1;
            if (settings::fwdbg::GetSettingsItemValue(std::addressof(enabled_opt), sizeof(enabled_opt), "atmosphere", "enable_usb_switch_overlay") == sizeof(enabled_opt) &&
                enabled_opt == 0) {
                want_usb_overlay = false;
            }
        }

        /* Cola de concurrencia microSD con prioridades (max 2 ops simultaneas, max 1 escritura/commit,
         * ventana de prioridad HOME y reserva de hilos para Horizon OS) para TODA aplicacion o homebrew
         * de usuario: HBMenu, Tinfoil (050000BADDAD0000), forwarders 05..., HBL por titulo prestado/R y
         * cualquier NRO. Qlaunch, PhotoViewer (QLaunchMod) y servicios del sistema conservan paso directo
         * prioritario (Prioridad 0) sin cola ni overlay USB. */
        const bool is_user_app_or_hbl =
            !is_system_home_or_applet &&
            !ncm::IsSystemProgramId(m_client_info.program_id) &&
            (m_client_info.override_status.IsHbl() ||
             ncm::IsApplicationId(m_client_info.program_id) ||
             ((cli_pid >> 56) == 0x05u));
        const bool want_sd_queue = is_user_app_or_hbl;

        const bool want_deep_mon =
            sdmon::IsDeepTraceEnabled() &&
            !is_system_home_or_applet &&
            m_client_info.program_id != ncm::SystemProgramId::Ns;

        sdmon::RecordSdMount(cli_pid, want_usb_overlay, want_deep_mon);

        R_UNLESS(want_usb_overlay || want_deep_mon || want_sd_queue, sm::mitm::ResultShouldForwardToSession());

        /* Abrir SD usando la sesion forward propia del cliente (m_forward_service) en lugar de compartir la sesion
         * global g_fsSrv de ams_mitm; mantener viva m_forward_service hasta cerrar sd_fs, y envolver con
         * DomainObjectId virtual alto (0x3800..0x3FFF) para evitar colisiones de IDs de dominio IPC. */
        FsFileSystem sd_fs;
        std::shared_ptr<::Service> fwd_keepalive;
        if (m_forward_service != nullptr) {
            R_TRY(fsOpenSdCardFileSystemFwd(m_forward_service.get(), std::addressof(sd_fs)));
            fwd_keepalive = m_forward_service;
        } else {
            R_TRY(fsOpenSdCardFileSystem(std::addressof(sd_fs)));
        }

        std::shared_ptr<fs::fsa::IFileSystem> target_fs;
        if (want_usb_overlay) {
            target_fs = CreateUsbSwitchOverlayFileSystem(std::make_unique<RemoteFileSystem>(sd_fs), fwd_keepalive);
        } else {
            target_fs = std::make_shared<RemoteFileSystem>(sd_fs);
        }
        R_UNLESS(target_fs != nullptr, ams::fs::ResultAllocationMemoryFailedNew());

        /* Monitorear y encolar (max 2 ops concurrentes en FIFO) todos los handles SD de apps/homebrew,
         * usando el pool de IDs virtuales dedicado de Cola SD (0x3C00..0x3FFF, aislado de VGC/XCI). */
        target_fs = sdmon::CreateMonitoredFileSystem(std::move(target_fs), cli_pid, want_usb_overlay, want_deep_mon, want_sd_queue, fwd_keepalive);
        R_UNLESS(target_fs != nullptr, ams::fs::ResultAllocationMemoryFailedNew());

        SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(target_fs), true, std::move(fwd_keepalive), true /* use_sdq_pool */);
        R_SUCCEED();
    }

    namespace {

        /* Determina si un cliente debe ver el Virtual GameCard (XCI montado).
         * Se permite a servicios del sistema (ns/ncm/am/loader/...), applets del sistema (qlaunch/PhotoViewer),
         * herramientas StratosNX (sysmodule VGC, ovlloader, XCI Loader V2, HBL) y juegos comerciales (01...).
         * Se excluyen forwarders homebrew ajenos (05..., ej. Tinfoil, DBI, Sphaira, Goldleaf, RetroArch)
         * para evitar que escaneen el cartucho virtual USB/SD y colisionen con fs.mitm/USB al pulsar HOME. */
        bool ShouldExposeVirtualGameCardToClient(const sm::MitmProcessInfo &client_info) {
            const u64 pid = client_info.program_id.value;
            if (ncm::IsSystemProgramId(client_info.program_id) ||
                client_info.override_status.IsHbl() ||
                pid == 0x055843494C440000ULL || /* XCI Loader NX V2 forwarder */
                pid == 0x4200000000000562ULL || /* Sysmodulo VGC */
                pid == 0x420000000007E51AULL) { /* nx-ovlloader / XCI-Loader-Overlay */
                return true;
            }
            /* Forwarders homebrew ajenos (prefijo 0x05): pasar directo al hardware real */
            if ((pid >> 56) == 0x05u) {
                return false;
            }
            return true;
        }

        /* Resuelve offset/tamaño de una particion del XCI virtual. */
        bool ResolveVgcPartition(const vgc::MountedState &state, const char *name, bool is_secure, u64 *out_offset, u64 *out_size) {
            if (is_secure) {
                *out_offset = state.secure_offset;
                *out_size   = state.secure_size;
                return true;
            }
            return vgc::FindXciPartition(state.xci_path, name, out_offset, out_size);
        }

    }

    Result FsMitmService::OpenGameCardStorage(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 handle, u32 partition) {
        R_UNLESS(ShouldExposeVirtualGameCardToClient(m_client_info), sm::mitm::ResultShouldForwardToSession());
        vgc::MountedState state{};
        if (!vgc::GetVirtualMountedState(std::addressof(state))) {
            if (vgc::IsVgcHandleTag(handle)) {
                vgc::VgcLog("[mitm][WARN] fsp-srv 30 OpenGameCardStorage handle obsoleto (sin VGC montado) cli=0x%016llX got=0x%08X",
                            static_cast<unsigned long long>(m_client_info.program_id.value), handle);
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
            R_RETURN(sm::mitm::ResultShouldForwardToSession());
        }
        const u32 active_handle = vgc::GetActiveVirtualHandle(state);
        if (handle != active_handle) {
            vgc::VgcLog("[mitm][WARN] fsp-srv 30 OpenGameCardStorage handle MISMATCH cli=0x%016llX got=0x%08X active=0x%08X part=%u",
                        static_cast<unsigned long long>(m_client_info.program_id.value), handle, active_handle, partition);
            if (vgc::IsVgcHandleTag(handle)) {
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
            R_RETURN(sm::mitm::ResultShouldForwardToSession());
        }

        /* GameCardPartitionRaw: 0 = Normal (readable), 1 = Secure (readable), 2 = Root (imagen completa). */
        u64 base_offset = 0;
        u64 part_size   = state.secure_offset + state.secure_size;
        if (partition == 0) {
            R_UNLESS(ResolveVgcPartition(state, "normal", false, std::addressof(base_offset), std::addressof(part_size)), ams::fs::ResultTargetNotFound());
        } else if (partition == 1) {
            R_UNLESS(ResolveVgcPartition(state, "secure", true, std::addressof(base_offset), std::addressof(part_size)), ams::fs::ResultTargetNotFound());
        }
        vgc::SyncActiveVirtualHandle(active_handle);
        vgc::VgcLog("[mitm] fsp-srv 30 OpenGameCardStorage(handle=0x%08X, raw_partition=%u) off=0x%llX size=0x%llX", handle, partition, static_cast<unsigned long long>(base_offset), static_cast<unsigned long long>(part_size));

        std::shared_ptr<vgc::VirtualGameCardStorage> vgc_storage = std::make_shared<vgc::VirtualGameCardStorage>(state.xci_path, base_offset, part_size, active_handle);
        SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(vgc_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
        R_SUCCEED();
    }

    Result FsMitmService::OpenGameCardFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u32 handle, u32 partition) {
        R_UNLESS(ShouldExposeVirtualGameCardToClient(m_client_info), sm::mitm::ResultShouldForwardToSession());
        vgc::MountedState state{};
        if (!vgc::GetVirtualMountedState(std::addressof(state))) {
            if (vgc::IsVgcHandleTag(handle)) {
                vgc::VgcLog("[mitm][WARN] fsp-srv 31 OpenGameCardFileSystem handle obsoleto (sin VGC montado) cli=0x%016llX got=0x%08X",
                            static_cast<unsigned long long>(m_client_info.program_id.value), handle);
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
            R_RETURN(sm::mitm::ResultShouldForwardToSession());
        }
        const u32 active_handle = vgc::GetActiveVirtualHandle(state);
        if (handle != active_handle) {
            vgc::VgcLog("[mitm][WARN] fsp-srv 31 OpenGameCardFileSystem handle MISMATCH cli=0x%016llX got=0x%08X active=0x%08X part=%u",
                        static_cast<unsigned long long>(m_client_info.program_id.value), handle, active_handle, partition);
            if (vgc::IsVgcHandleTag(handle)) {
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
            R_RETURN(sm::mitm::ResultShouldForwardToSession());
        }

        /* GameCardPartition: 0 = Update, 1 = Normal, 2 = Secure, 3 = Logo. Cada una es un HFS0 dentro del HFS0 raiz del XCI. */
        const char *name = nullptr;
        switch (partition) {
            case 0: name = "update"; break;
            case 1: name = "normal"; break;
            case 2: name = "secure"; break;
            case 3: name = "logo";   break;
            default: R_THROW(ams::fs::ResultInvalidArgument());
        }

        u64 base_offset = 0;
        u64 part_size   = 0;
        const bool found = ResolveVgcPartition(state, name, partition == 2, std::addressof(base_offset), std::addressof(part_size));
        vgc::VgcLog("[mitm] fsp-srv 31 OpenGameCardFileSystem(cli=0x%016llX, handle=0x%08X, part=%u '%s') found=%d off=0x%llX sz=0x%llX",
                    static_cast<unsigned long long>(m_client_info.program_id.value), handle, partition, name, found ? 1 : 0,
                    static_cast<unsigned long long>(base_offset), static_cast<unsigned long long>(part_size));
        R_UNLESS(found, ams::fs::ResultTargetNotFound());

        vgc::SyncActiveVirtualHandle(active_handle);
        std::shared_ptr<ams::fs::fsa::IFileSystem> pfs;
        const Result init_rc = vgc::OpenGameCardHfs0FileSystem(state.xci_path, base_offset, part_size, active_handle, std::addressof(pfs));
        if (R_FAILED(init_rc)) {
            vgc::VgcLog("[mitm] fsp-srv 31 HFS0 Initialize FAILED rc=0x%X", init_rc.GetValue());
            R_RETURN(init_rc);
        }

        /* Trazado GCFS desactivado por defecto (trace_mode=0) para evitar cientos de flushes SD durante montaje;
         * VgcVirtualDomainFileSystem se mantiene siempre activo para asignar DomainObjectId altos (0x3800..0x3FFF). */
        const u32 trace_mode = 0;

        SetAnchoredVirtualFileSystemWithCloseHook(
            out, m_forward_service.get(), std::move(pfs),
            true,
            m_client_info.program_id.value, active_handle, partition, trace_mode);
        R_SUCCEED();
    }
    Result FsMitmService::OpenSaveDataFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 space_id, const fs::SaveDataAttribute &attribute) {
        /* We only want to intercept saves for games, right now. */
        const bool is_game_or_hbl = m_client_info.override_status.IsHbl() || ncm::IsApplicationId(m_client_info.program_id);
        R_UNLESS(is_game_or_hbl, sm::mitm::ResultShouldForwardToSession());

        /* Only redirect if the appropriate system setting is set. */
        R_UNLESS(GetSettingsItemBooleanValue("atmosphere", "fsmitm_redirect_saves_to_sd"), sm::mitm::ResultShouldForwardToSession());

        /* Only redirect if the specific title being accessed has a redirect save flag. */
        R_UNLESS(cfg::HasContentSpecificFlag(m_client_info.program_id, "redirect_save"), sm::mitm::ResultShouldForwardToSession());

        /* Only redirect account savedata. */
        R_UNLESS(attribute.type == fs::SaveDataType::Account, sm::mitm::ResultShouldForwardToSession());

        /* Get enum type for space id. */
        auto _space_id = static_cast<FsSaveDataSpaceId>(space_id);

        /* Verify we can open the save. */
        static_assert(sizeof(fs::SaveDataAttribute) == sizeof(::FsSaveDataAttribute));
        FsFileSystem save_fs;
        R_UNLESS(R_SUCCEEDED(fsOpenSaveDataFileSystemFwd(m_forward_service.get(), std::addressof(save_fs), _space_id, reinterpret_cast<const FsSaveDataAttribute *>(std::addressof(attribute)))), sm::mitm::ResultShouldForwardToSession());
        std::unique_ptr<fs::fsa::IFileSystem> save_ifs = std::make_unique<fs::RemoteFileSystem>(save_fs);

        /* Mount the SD card using fs.mitm's session. */
        FsFileSystem sd_fs;
        R_TRY(fsOpenSdCardFileSystem(std::addressof(sd_fs)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(sd_fs.s))};
        std::shared_ptr<fs::fsa::IFileSystem> sd_ifs = std::make_shared<fs::RemoteFileSystem>(sd_fs);

        /* Verify that we can open the save directory, and that it exists. */
        const ncm::ProgramId application_id = attribute.program_id == ncm::InvalidProgramId ? m_client_info.program_id : attribute.program_id;

        char save_dir_raw_path[0x100];
        R_TRY(mitm::fs::SaveUtil::GetDirectorySaveDataPath(save_dir_raw_path, sizeof(save_dir_raw_path), application_id, _space_id, attribute));

        ams::fs::Path save_dir_path;
        R_TRY(save_dir_path.SetShallowBuffer(save_dir_raw_path));

        /* Check if this is the first time we're making the save. */
        bool is_new_save = false;
        {
            fs::DirectoryEntryType ent;
            R_TRY_CATCH(sd_ifs->GetEntryType(std::addressof(ent), save_dir_path)) {
                R_CATCH(fs::ResultPathNotFound) { is_new_save = true; }
                R_CATCH_ALL() { /* ... */ }
            } R_END_TRY_CATCH;
        }

        /* Ensure the directory exists. */
        R_TRY(fssystem::EnsureDirectory(sd_ifs.get(), save_dir_path));

        /* Create directory savedata filesystem. */
        auto subdir_fs = std::make_unique<fssystem::SubDirectoryFileSystem>(sd_ifs);
        R_TRY(subdir_fs->Initialize(save_dir_path));

        std::shared_ptr<fssystem::DirectorySaveDataFileSystem> dirsave_ifs = std::make_shared<fssystem::DirectorySaveDataFileSystem>(std::move(subdir_fs));

        /* Ensure correct directory savedata filesystem state. */
        R_TRY(dirsave_ifs->Initialize(true, true, true));

        /* If it's the first time we're making the save, copy existing savedata over. */
        if (is_new_save) {
            /* TODO: Check error? */
            fs::DirectoryEntry work_entry;
            constexpr const fs::Path root_path = fs::MakeConstantPath("/");

            u8 savedata_copy_buffer[2_KB];
            R_DISCARD(fssystem::CopyDirectoryRecursively(dirsave_ifs.get(), save_ifs.get(), root_path, root_path, std::addressof(work_entry), savedata_copy_buffer, sizeof(savedata_copy_buffer)));
        }

        /* Set output. */
        out.SetValue(MakeSharedFileSystem(std::move(dirsave_ifs), false), target_object_id);
        R_SUCCEED();
    }

    Result FsMitmService::OpenBisStorage(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 bis_partition_id) {
        const ::FsBisPartitionId _bis_partition_id = static_cast<::FsBisPartitionId>(bis_partition_id);

        /* Try to open a storage for the partition. */
        FsStorage bis_storage;
        R_TRY(fsOpenBisStorageFwd(m_forward_service.get(), std::addressof(bis_storage), _bis_partition_id));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(bis_storage.s))};

        const bool is_sysmodule = ncm::IsSystemProgramId(m_client_info.program_id);
        const bool is_hbl = m_client_info.override_status.IsHbl();
        const bool can_write_bis = is_sysmodule || (is_hbl && GetSettingsItemBooleanValue("atmosphere", "enable_hbl_bis_write"));

        /* Allow HBL to write to boot1 (safe firm) + package2. */
        /* This is needed to not break compatibility with ChoiDujourNX, which does not check for write access before beginning an update. */
        /* TODO: get fixed so that this can be turned off without causing bricks :/ */
        const bool is_package2 = (FsBisPartitionId_BootConfigAndPackage2Part1 <= _bis_partition_id && _bis_partition_id <= FsBisPartitionId_BootConfigAndPackage2Part6);
        const bool is_boot1    = _bis_partition_id == FsBisPartitionId_BootPartition2Root;
        const bool can_write_bis_for_choi_support = is_hbl && (is_package2 || is_boot1);

        /* Set output storage. */
        if (_bis_partition_id == FsBisPartitionId_BootPartition1Root) {
            if (IsBoot0CustomPublicKey(bis_storage)) {
                out.SetValue(MakeSharedStorage(std::make_shared<CustomPublicKeyBoot0Storage>(bis_storage, m_client_info, spl::GetSocType())), target_object_id);
            } else {
                out.SetValue(MakeSharedStorage(std::make_shared<Boot0Storage>(bis_storage, m_client_info)), target_object_id);
            }
        } else if (_bis_partition_id == FsBisPartitionId_CalibrationBinary) {
            out.SetValue(MakeSharedStorage(std::make_shared<CalibrationBinaryStorage>(bis_storage, m_client_info)), target_object_id);
        } else {
            if (can_write_bis || can_write_bis_for_choi_support) {
                /* We can write, so create a writable storage. */
                out.SetValue(MakeSharedStorage(std::make_shared<RemoteStorage>(bis_storage)), target_object_id);
            } else {
                /* We can only read, so create a readable storage. */
                std::unique_ptr<ams::fs::IStorage> unique_bis = std::make_unique<RemoteStorage>(bis_storage);
                out.SetValue(MakeSharedStorage(std::make_shared<ReadOnlyStorageAdapter>(std::move(unique_bis))), target_object_id);
            }
        }

        R_SUCCEED();
    }

    Result FsMitmService::OpenDataStorageByCurrentProcess(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out) {
        /* Ruta VGC: servir RomFS directamente desde el Program NCA (combinando Base + Patch BKTR si es Super-XCI). */
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (vgc::FindProgramNcaPairInMountedXci(m_client_info.program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(m_client_info.program_id);
                vgc::VgcLog("[mitm] fsp-srv 200 OpenDataStorageByCurrentProcess(cli=0x%016llX, base='%s', patch='%s') -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                if (apply_layered) {
                    rom_storage = GetLayeredRomfsStorageFromVirtualStorage(m_client_info.program_id, std::move(rom_storage), true);
                }
                SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(rom_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(),     sm::mitm::ResultShouldForwardToSession());

        /* Only mitm if there is actually an override romfs. */
        R_UNLESS(mitm::fs::HasSdRomfsContent(m_client_info.program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the process romfs. */
        FsStorage data_storage;
        R_TRY(fsOpenDataStorageByCurrentProcessFwd(m_forward_service.get(), std::addressof(data_storage)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the process romfs. */
        out.SetValue(MakeSharedStorage(GetLayeredRomfsStorage(m_client_info.program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }
    
    Result FsMitmService::OpenDataStorageByProgramId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::ProgramId program_id) {
        if (!vgc::IsProgramLaunchedNonVgc(program_id.value)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (vgc::FindProgramNcaPairInMountedXci(program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(program_id);
                vgc::VgcLog("[mitm] fsp-srv 201 OpenDataStorageByProgramId(cli=0x%016llX, pid=0x%016llX, base='%s', patch='%s') -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value),
                            base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                if (apply_layered) {
                    rom_storage = GetLayeredRomfsStorageFromVirtualStorage(program_id, std::move(rom_storage), true);
                }
                SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(rom_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(),     sm::mitm::ResultShouldForwardToSession());

        /* Only mitm if there is actually an override romfs for the target program. */
        R_UNLESS(mitm::fs::HasSdRomfsContent(program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the program romfs. */
        FsStorage data_storage;
        R_TRY(fsOpenDataStorageByProgramIdFwd(m_forward_service.get(), std::addressof(data_storage), static_cast<u64>(program_id)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the program romfs. */
        out.SetValue(MakeSharedStorage(GetLayeredRomfsStorage(program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }

    Result FsMitmService::OpenDataStorageByDataId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::DataId data_id, u8 storage_id) {
        const auto sid = static_cast<ncm::StorageId>(storage_id);
        /* nn::fs::QueryMountAddOnContentCacheSize / MountAddOnContent llaman cmd 202 con StorageId::None (0)
         * (o StorageId::Any (6) / StorageId::GameCard (2)) para resolver DLCs via lr/ncm.
         * Si el proceso cliente fue lanzado desde almacenamiento instalado (SD/NAND), no sobreescribir DLCs con el XCI. */
        const bool client_non_vgc = vgc::IsProgramLaunchedNonVgc(m_client_info.program_id.value);
        const bool check_vgc = (sid == ncm::StorageId::GameCard) ||
                               (!client_non_vgc &&
                                vgc::IsVirtualGameCardActiveFast() &&
                                (sid == ncm::StorageId::None || sid == ncm::StorageId::Any) &&
                                data_id.value >= 0x0100000000010000ULL);
        if (check_vgc) {
            char gc_path[0x100];
            if (vgc::FindNcaInMountedXciByProxyType(data_id.value, 6 /* Data/PublicData */, gc_path, sizeof(gc_path))) {
                std::shared_ptr<fs::IStorage> data_st;
                const Result rc = vgc::OpenVirtualNcaDataStorage(gc_path, 6 /* Data */, std::addressof(data_st));
                const ncm::ProgramId data_pid = {data_id.value};
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(data_pid);
                vgc::VgcLog("[mitm] fsp-srv 202 OpenDataStorageByDataId(cli=0x%016llX, did=0x%016llX, sid=%u, '%s') -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(data_id.value), static_cast<unsigned>(storage_id), gc_path, rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                if (apply_layered) {
                    data_st = GetLayeredRomfsStorageFromVirtualStorage(data_pid, std::move(data_st), false);
                }
                SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(data_st), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            } else if (sid == ncm::StorageId::GameCard && vgc::IsVirtualGameCardActiveFast()) {
                vgc::VgcLog("[mitm][WARN] fsp-srv 202 OpenDataStorageByDataId MISS(cli=0x%016llX, did=0x%016llX, sid=GameCard)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(data_id.value));
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(), sm::mitm::ResultShouldForwardToSession());

        /* TODO: Decide how to handle DataId vs ProgramId for this API. */
        const ncm::ProgramId program_or_data_id = {data_id.value};

        /* Only mitm if there is actually an override romfs. */
        R_UNLESS(mitm::fs::HasSdRomfsContent(program_or_data_id),                  sm::mitm::ResultShouldForwardToSession());

        /* Try to open the data id. */
        FsStorage data_storage;
        R_TRY(fsOpenDataStorageByDataIdFwd(m_forward_service.get(), std::addressof(data_storage), static_cast<u64>(program_or_data_id), static_cast<NcmStorageId>(storage_id)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the data id. */
        out.SetValue(MakeSharedStorage(GetLayeredRomfsStorage(program_or_data_id, data_storage, false)), target_object_id);
        R_SUCCEED();
    }

    Result FsMitmService::OpenDataFileSystemWithProgramIndex(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 program_index) {
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            ncm::ProgramId target_pid = g_program_index_map_info_manager.GetProgramId(m_client_info.program_id, program_index);
            if (target_pid == ncm::InvalidProgramId && program_index == 0) {
                target_pid = m_client_info.program_id;
            }
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (target_pid != ncm::InvalidProgramId && vgc::FindProgramNcaPairInMountedXci(target_pid.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::fsa::IFileSystem> nca_fs;
                const Result rc = vgc::OpenVirtualNcaFileSystemWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(nca_fs));
                vgc::VgcLog("[mitm] fsp-srv 204 OpenDataFileSystemWithProgramIndex(cli=0x%016llX, idx=%u, pid=0x%016llX) -> rc=0x%X (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value), static_cast<unsigned>(program_index),
                            static_cast<unsigned long long>(target_pid.value), rc.GetValue());
                R_TRY(rc);
                SetAnchoredVirtualFileSystem(out, m_forward_service.get(), std::move(nca_fs), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::OpenDataStorageWithProgramIndex(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u8 program_index) {
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            ncm::ProgramId target_pid = g_program_index_map_info_manager.GetProgramId(m_client_info.program_id, program_index);
            if (target_pid == ncm::InvalidProgramId && program_index == 0) {
                target_pid = m_client_info.program_id;
            }
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (target_pid != ncm::InvalidProgramId && vgc::FindProgramNcaPairInMountedXci(target_pid.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(target_pid);
                vgc::VgcLog("[mitm] fsp-srv 205 OpenDataStorageWithProgramIndex(cli=0x%016llX, idx=%u, pid=0x%016llX) -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value), static_cast<unsigned>(program_index),
                            static_cast<unsigned long long>(target_pid.value), rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                if (apply_layered) {
                    rom_storage = GetLayeredRomfsStorageFromVirtualStorage(target_pid, std::move(rom_storage), true);
                }
                SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(rom_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(), sm::mitm::ResultShouldForwardToSession());

        /* Get the relevant program id. */
        const ncm::ProgramId program_id = g_program_index_map_info_manager.GetProgramId(m_client_info.program_id, program_index);

        /* If we don't know about the program or don't have content, forward. */
        R_UNLESS(program_id != ncm::InvalidProgramId,     sm::mitm::ResultShouldForwardToSession());
        R_UNLESS(mitm::fs::HasSdRomfsContent(program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the process romfs. */
        FsStorage data_storage;
        R_TRY(fsOpenDataStorageWithProgramIndexFwd(m_forward_service.get(), std::addressof(data_storage), program_index));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the process romfs. */
        out.SetValue(MakeSharedStorage(GetLayeredRomfsStorage(program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }
    
    Result FsMitmService::OpenDataStorageByPath(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type) {
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fs::IStorage> nca_storage;
            const Result rc = vgc::OpenVirtualNcaDataStorage(path.str, file_system_proxy_type, std::addressof(nca_storage));
            vgc::VgcLog("[mitm] fsp-srv 206 OpenDataStorageByPath(cli=0x%016llX, '%s', type=%u) -> rc=0x%X (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str, file_system_proxy_type, rc.GetValue());
            R_TRY(rc);
            SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(nca_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
            R_SUCCEED();
        }
        if (vgc::usb::IsUsbPath(path.str)) {
            std::shared_ptr<fs::IStorage> usb_storage;
            const Result rc = vgc::usb::OpenUsbFileStorage(path.str, 0, 0, std::addressof(usb_storage));
            vgc::VgcLog("[mitm] fsp-srv 206 OpenDataStorageByPath(cli=0x%016llX, '%s') -> rc=0x%X (VGC-USB)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str, rc.GetValue());
            R_TRY(rc);
            SetAnchoredVirtualStorage(out, m_forward_service.get(), std::move(usb_storage), true);
            R_SUCCEED();
        }
        /* Reenviar de forma segura cualquier ruta no-@Gc/@Usb al servicio fs real (evita devolver R_SUCCEED con out nulo) */
        AMS_UNUSED(out, path, content_attributes, file_system_proxy_type);
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }
    
    Result FsMitmService::OpenDataStorageByCurrentProcessForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out) {
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (vgc::FindProgramNcaPairInMountedXci(m_client_info.program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(m_client_info.program_id);
                vgc::VgcLog("[mitm] fsp-srv 210 OpenDataStorageByCurrentProcessForBatchRead(cli=0x%016llX, base='%s', patch='%s') -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                std::shared_ptr<fs::IStorageForBatchRead> batch_storage = apply_layered
                    ? GetLayeredRomfsStorageForBatchReadFromVirtualStorage(m_client_info.program_id, std::move(rom_storage), true)
                    : std::static_pointer_cast<fs::IStorageForBatchRead>(std::make_shared<vgc::VgcBatchReadStorageAdapter>(std::move(rom_storage)));
                SetAnchoredVirtualStorageForBatchRead(out, m_forward_service.get(), std::move(batch_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(),     sm::mitm::ResultShouldForwardToSession());

        /* Only mitm if there is actually an override romfs. */
        R_UNLESS(mitm::fs::HasSdRomfsContent(m_client_info.program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the process romfs. */
        FsStorageForBatchRead data_storage;
        R_TRY(fsOpenDataStorageByCurrentProcessForBatchReadFwd(m_forward_service.get(), std::addressof(data_storage)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the program romfs (batch read variant). */
        out.SetValue(MakeSharedStorageForBatchRead(GetLayeredRomfsStorageForBatchRead(m_client_info.program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }
    
    Result FsMitmService::OpenDataStorageByProgramIdForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, ncm::ProgramId program_id) {
        if (!vgc::IsProgramLaunchedNonVgc(program_id.value)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (vgc::FindProgramNcaPairInMountedXci(program_id.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(program_id);
                vgc::VgcLog("[mitm] fsp-srv 211 OpenDataStorageByProgramIdForBatchRead(cli=0x%016llX, pid=0x%016llX, base='%s', patch='%s') -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value),
                            base_path[0] ? base_path : "(none)", patch_path[0] ? patch_path : "(none)", rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                std::shared_ptr<fs::IStorageForBatchRead> batch_storage = apply_layered
                    ? GetLayeredRomfsStorageForBatchReadFromVirtualStorage(program_id, std::move(rom_storage), true)
                    : std::static_pointer_cast<fs::IStorageForBatchRead>(std::make_shared<vgc::VgcBatchReadStorageAdapter>(std::move(rom_storage)));
                SetAnchoredVirtualStorageForBatchRead(out, m_forward_service.get(), std::move(batch_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(),     sm::mitm::ResultShouldForwardToSession());

        /* Only mitm if there is actually an override romfs for the target program. */
        R_UNLESS(mitm::fs::HasSdRomfsContent(program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the program romfs. */
        FsStorageForBatchRead data_storage;
        R_TRY(fsOpenDataStorageByProgramIdForBatchReadFwd(m_forward_service.get(), std::addressof(data_storage), static_cast<u64>(program_id)));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the program romfs (batch read variant). */
        out.SetValue(MakeSharedStorageForBatchRead(GetLayeredRomfsStorageForBatchRead(program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }
    
    Result FsMitmService::OpenDataStorageWithProgramIndexForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, u8 program_index) {
        if (CanClientProgramLiveInMountedXci(m_client_info)) {
            ncm::ProgramId target_pid = g_program_index_map_info_manager.GetProgramId(m_client_info.program_id, program_index);
            if (target_pid == ncm::InvalidProgramId && program_index == 0) {
                target_pid = m_client_info.program_id;
            }
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            if (target_pid != ncm::InvalidProgramId && vgc::FindProgramNcaPairInMountedXci(target_pid.value, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                std::shared_ptr<fs::IStorage> rom_storage;
                const Result rc = vgc::OpenVirtualNcaDataStorageWithOptionalPatch(base_path, patch_path, 1 /* Rom */, std::addressof(rom_storage));
                const bool apply_layered = R_SUCCEEDED(rc) && m_client_info.override_status.IsProgramSpecific() && mitm::fs::HasSdRomfsContent(target_pid);
                vgc::VgcLog("[mitm] fsp-srv 212 OpenDataStorageWithProgramIndexForBatchRead(cli=0x%016llX, idx=%u, pid=0x%016llX) -> rc=0x%X (%s)",
                            static_cast<unsigned long long>(m_client_info.program_id.value), static_cast<unsigned>(program_index),
                            static_cast<unsigned long long>(target_pid.value), rc.GetValue(),
                            apply_layered ? "VGC+LAYEREDFS" : "VGC-NATIVE");
                R_TRY(rc);
                std::shared_ptr<fs::IStorageForBatchRead> batch_storage = apply_layered
                    ? GetLayeredRomfsStorageForBatchReadFromVirtualStorage(target_pid, std::move(rom_storage), true)
                    : std::static_pointer_cast<fs::IStorageForBatchRead>(std::make_shared<vgc::VgcBatchReadStorageAdapter>(std::move(rom_storage)));
                SetAnchoredVirtualStorageForBatchRead(out, m_forward_service.get(), std::move(batch_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
                R_SUCCEED();
            }
        }

        /* Only mitm if we should override contents for the current process. */
        R_UNLESS(m_client_info.override_status.IsProgramSpecific(), sm::mitm::ResultShouldForwardToSession());

        /* Get the relevant program id. */
        const ncm::ProgramId program_id = g_program_index_map_info_manager.GetProgramId(m_client_info.program_id, program_index);

        /* If we don't know about the program or don't have content, forward. */
        R_UNLESS(program_id != ncm::InvalidProgramId,     sm::mitm::ResultShouldForwardToSession());
        R_UNLESS(mitm::fs::HasSdRomfsContent(program_id), sm::mitm::ResultShouldForwardToSession());

        /* Try to open the process romfs. */
        FsStorageForBatchRead data_storage;
        R_TRY(fsOpenDataStorageWithProgramIndexForBatchReadFwd(m_forward_service.get(), std::addressof(data_storage), program_index));
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(data_storage.s))};

        /* Get a layered storage for the program romfs (batch read variant). */
        out.SetValue(MakeSharedStorageForBatchRead(GetLayeredRomfsStorageForBatchRead(program_id, data_storage, true)), target_object_id);
        R_SUCCEED();
    }
    
    Result FsMitmService::OpenDataStorageByPathForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type) {
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fs::IStorage> nca_storage;
            const Result rc = vgc::OpenVirtualNcaDataStorage(path.str, file_system_proxy_type, std::addressof(nca_storage));
            vgc::VgcLog("[mitm] fsp-srv 213 OpenDataStorageByPathForBatchRead(cli=0x%016llX, '%s', type=%u) -> rc=0x%X (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str, file_system_proxy_type, rc.GetValue());
            R_TRY(rc);
            auto batch_storage = std::make_shared<vgc::VgcBatchReadStorageAdapter>(std::move(nca_storage));
            SetAnchoredVirtualStorageForBatchRead(out, m_forward_service.get(), std::move(batch_storage), !ncm::IsSystemProgramId(m_client_info.program_id));
            R_SUCCEED();
        }
        /* Reenviar de forma segura cualquier ruta no-@Gc al servicio fs real (evita devolver R_SUCCEED con out nulo) */
        AMS_UNUSED(out, path, content_attributes, file_system_proxy_type);
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }
    
    Result FsMitmService::OpenDeviceOperator(sf::Out<sf::SharedPointer<ams::mitm::fs::vgc::IVgcDeviceOperator>> out) {
        R_UNLESS(ShouldExposeVirtualGameCardToClient(m_client_info), sm::mitm::ResultShouldForwardToSession());
        /* Envolver siempre para Ns, Ncm y Am desde el arranque (IVgcDeviceOperator reenvia todo a fs real si no hay XCI montado). */
        const bool is_gamecard_manager = (m_client_info.program_id == ncm::SystemProgramId::Ns ||
                                          m_client_info.program_id == ncm::SystemProgramId::Ncm ||
                                          m_client_info.program_id.value == 0x010000000000001Eul);
        R_UNLESS(is_gamecard_manager || vgc::IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());

        /* Abrimos el IDeviceOperator real: su DomainObjectId se comparte con nuestro objeto MITM, */
        /* y cualquier comando que no virtualicemos (SD, MMC, ...) se reenvia automaticamente a el. */
        FsDeviceOperator fwd_op{};
        R_UNLESS(R_SUCCEEDED(fsOpenDeviceOperatorFwd(m_forward_service.get(), std::addressof(fwd_op))), sm::mitm::ResultShouldForwardToSession());
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(fwd_op.s))};

        vgc::VgcLog("[mitm] fsp-srv 400 OpenDeviceOperator (cliente program_id=0x%016llX) -> VirtualDeviceOperator", static_cast<unsigned long long>(m_client_info.program_id.value));

        auto vgc_op = sf::CreateSharedObjectEmplaced<vgc::IVgcDeviceOperator, vgc::VirtualDeviceOperator>(fwd_op);
        out.SetValue(std::move(vgc_op), target_object_id);
        R_SUCCEED();
    }

    Result FsMitmService::OpenGameCardDetectionEventNotifier(sf::Out<sf::SharedPointer<ams::fssrv::sf::IEventNotifier>> out) {
        R_UNLESS(ShouldExposeVirtualGameCardToClient(m_client_info), sm::mitm::ResultShouldForwardToSession());
        const bool is_gamecard_manager = (m_client_info.program_id == ncm::SystemProgramId::Ns ||
                                          m_client_info.program_id == ncm::SystemProgramId::Ncm ||
                                          m_client_info.program_id.value == 0x010000000000001Eul);
        R_UNLESS(is_gamecard_manager || vgc::IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());

        FsEventNotifier fwd_notifier{};
        R_UNLESS(R_SUCCEEDED(fsOpenGameCardDetectionEventNotifierFwd(m_forward_service.get(), std::addressof(fwd_notifier))), sm::mitm::ResultShouldForwardToSession());
        const sf::cmif::DomainObjectId target_object_id{serviceGetObjectId(std::addressof(fwd_notifier.s))};

        vgc::VgcLog("[mitm] fsp-srv 501 OpenGameCardDetectionEventNotifier (cliente program_id=0x%016llX) -> VirtualGameCardEventNotifier", static_cast<unsigned long long>(m_client_info.program_id.value));

        auto notifier = sf::CreateSharedObjectEmplaced<ams::fssrv::sf::IEventNotifier, vgc::VirtualGameCardEventNotifier>(fwd_notifier);
        out.SetValue(std::move(notifier), target_object_id);
        R_SUCCEED();
    }

    Result FsMitmService::GetRightsId(sf::Out<ams::fs::RightsId> out, ncm::ProgramId program_id, ncm::StorageId storage_id) {
        const bool check_vgc = (storage_id == ncm::StorageId::GameCard) ||
                               (vgc::IsVirtualGameCardActiveFast() &&
                                (storage_id == ncm::StorageId::None || storage_id == ncm::StorageId::Any) &&
                                program_id.value >= 0x0100000000010000ULL);
        if (check_vgc) {
            char gc_path[0x100];
            if (vgc::FindAnyNcaInMountedXci(program_id.value, gc_path, sizeof(gc_path))) {
                std::shared_ptr<fssystem::NcaReader> reader;
                const Result rc = vgc::OpenVirtualNcaReader(gc_path, std::addressof(reader));
                R_TRY(rc);
                ams::fs::RightsId rid{};
                reader->GetRightsId(rid.data, sizeof(rid.data));
                const bool zeroed_by_tik = vgc::HasResolvedTitleKeyForRightsId(rid.data);
                if (zeroed_by_tik) {
                    std::memset(rid.data, 0, sizeof(rid.data));
                }
                u64 rid_hi = 0, rid_lo = 0;
                for (int i = 0; i < 8; i++) { rid_hi = (rid_hi << 8) | rid.data[i]; rid_lo = (rid_lo << 8) | rid.data[8 + i]; }
                vgc::VgcLog("[mitm] fsp-srv 606 GetRightsId(cli=0x%016llX, pid=0x%016llX, sid=%u, '%s') -> rc=0x0 rid=%016llX%016llX tik=%d (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value),
                            static_cast<unsigned>(storage_id),
                            gc_path,
                            static_cast<unsigned long long>(rid_hi),
                            static_cast<unsigned long long>(rid_lo),
                            zeroed_by_tik ? 1 : 0);
                *out = rid;
                R_SUCCEED();
            } else if (storage_id == ncm::StorageId::GameCard && vgc::IsVirtualGameCardActiveFast()) {
                vgc::VgcLog("[mitm][WARN] fsp-srv 606 GetRightsId MISS(cli=0x%016llX, pid=0x%016llX, sid=GameCard)",
                            static_cast<unsigned long long>(m_client_info.program_id.value),
                            static_cast<unsigned long long>(program_id.value));
            }
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::GetRightsIdAndKeyGenerationByPath(sf::Out<u8> out_key_generation, sf::Out<ams::mitm::fs::vgc::AlignedRightsId> out_rights_id, const fssrv::sf::Path &path, u8 content_attributes) {
        AMS_UNUSED(content_attributes);
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fssystem::NcaReader> reader;
            const Result rc = vgc::OpenVirtualNcaReader(path.str, std::addressof(reader));
            if (R_FAILED(rc)) {
                vgc::VgcLog("[mitm] fsp-srv 610 GetRightsId(cli=0x%016llX, '%s') -> FAILED rc=0x%X (VGC-NATIVE)",
                            static_cast<unsigned long long>(m_client_info.program_id.value), path.str, rc.GetValue());
                R_RETURN(rc);
            }
            const u8 kgen = reader->GetKeyGeneration();
            u8 rid_bytes[0x10] = {};
            reader->GetRightsId(rid_bytes, sizeof(rid_bytes));
            const bool zeroed_by_tik = vgc::HasResolvedTitleKeyForRightsId(rid_bytes);
            if (zeroed_by_tik) {
                std::memset(rid_bytes, 0, sizeof(rid_bytes));
            }
            u64 rid_hi = 0, rid_lo = 0;
            for (int i = 0; i < 8; i++) { rid_hi = (rid_hi << 8) | rid_bytes[i]; rid_lo = (rid_lo << 8) | rid_bytes[8 + i]; }
            vgc::VgcLog("[mitm] fsp-srv 610 GetRightsId(cli=0x%016llX, '%s') -> rc=0x0 kgen=%u rid=%016llX%016llX tik=%d (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str,
                        static_cast<unsigned>(kgen),
                        static_cast<unsigned long long>(rid_hi),
                        static_cast<unsigned long long>(rid_lo),
                        zeroed_by_tik ? 1 : 0);
            *out_key_generation = kgen;
            vgc::AlignedRightsId aligned{};
            std::memcpy(std::addressof(aligned), rid_bytes, sizeof(aligned));
            *out_rights_id = aligned;
            R_SUCCEED();
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::GetProgramId(sf::Out<ncm::ProgramId> out_program_id, const fssrv::sf::Path &path, u8 content_attributes) {
        AMS_UNUSED(content_attributes);
        if (vgc::IsVgcProbePath(path.str)) {
            u64 pid = 0;
            R_TRY(vgc::GetVgcProbeProgramId(path.str, std::addressof(pid)));
            *out_program_id = ncm::ProgramId{pid};
            R_SUCCEED();
        }
        if (vgc::IsVgcNcaInterceptPath(path.str)) {
            std::shared_ptr<fssystem::NcaReader> reader;
            const Result rc = vgc::OpenVirtualNcaReader(path.str, std::addressof(reader));
            const u64 pid = R_SUCCEEDED(rc) ? reader->GetProgramId() : 0;
            vgc::VgcLog("[mitm] fsp-srv 618 GetProgramId(cli=0x%016llX, '%s') -> rc=0x%X pid=0x%016llX (VGC-NATIVE)",
                        static_cast<unsigned long long>(m_client_info.program_id.value), path.str, rc.GetValue(), static_cast<unsigned long long>(pid));
            R_TRY(rc);
            *out_program_id = ncm::ProgramId{pid};
            R_SUCCEED();
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result FsMitmService::RegisterProgramIndexMapInfo(const sf::InBuffer &info_buffer, s32 info_count) {
        /* Try to register with FS. */
        R_TRY(fsRegisterProgramIndexMapInfoFwd(m_forward_service.get(), info_buffer.GetPointer(), info_buffer.GetSize(), info_count));

        /* Register with ourselves. */
        R_ABORT_UNLESS(g_program_index_map_info_manager.Reset(reinterpret_cast<const fs::ProgramIndexMapInfo *>(info_buffer.GetPointer()), info_count));

        R_SUCCEED();
    }

    Result FsMitmService::RegisterUpdatePartition() {
        R_UNLESS(vgc::IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        vgc::VgcLog("[mitm] fsp-srv 1007 RegisterUpdatePartition(cli=0x%016llX) -> OK (VGC)",
                    static_cast<unsigned long long>(m_client_info.program_id.value));
        R_SUCCEED();
    }

    Result FsMitmService::OpenRegisteredUpdatePartition(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out) {
        vgc::MountedState state{};
        R_UNLESS(vgc::GetVirtualMountedState(std::addressof(state)), sm::mitm::ResultShouldForwardToSession());
        const u32 active_handle = vgc::GetActiveVirtualHandle(state);
        vgc::VgcLog("[mitm] fsp-srv 1008 OpenRegisteredUpdatePartition(cli=0x%016llX, h=0x%08X) -> update HFS0",
                    static_cast<unsigned long long>(m_client_info.program_id.value), active_handle);
        R_RETURN(this->OpenGameCardFileSystem(out, active_handle, 0));
    }

}
