#include "fsmitm_vgc.hpp"
#include "fsmitm_sdmon.hpp"
#include "../amsmitm_fs_utils.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdarg>

namespace ams::mitm::fs::vgc {

    namespace {

        /* Estado atomico de handle activo y handshake determinista de expulsion (sin E/S SD en rutas calientes). */
        constinit std::atomic<u32>  g_active_vgc_handle{0};
        constinit std::atomic<u32>  g_ejecting_vgc_handle{0};
        constinit std::atomic<bool> g_vgc_eject_pending{false};
        constinit std::atomic<bool> g_vgc_eject_ack_written{false};
        constinit std::atomic<u32>  g_vgc_eject_ack_count{0};
        constinit std::atomic<u32>  g_vgc_eject_ticks{0};

        /* Cache en RAM de MountedState (refrescada por el hilo watcher cada 25 ms -> cero E/S SD por comando IPC). */
        constinit os::SdkMutex g_mounted_state_lock;
        constinit bool         g_mounted_state_cache_valid = false;
        constinit bool         g_mounted_state_is_mounted  = false;
        MountedState           g_cached_mounted_state{};

        /* Deduplicacion de logs de sondeo en IDeviceOperator 200/202 (evita decenas de flushes SD identicos). */
        constinit std::atomic<u32> g_last_logged_inserted_key{0xFFFFFFFFu};
        constinit std::atomic<u32> g_last_logged_handle_val{0xFFFFFFFFu};

        void ResetDeviceOpLogDedup() {
            g_last_logged_inserted_key.store(0xFFFFFFFFu, std::memory_order_release);
            g_last_logged_handle_val.store(0xFFFFFFFFu, std::memory_order_release);
        }

        bool ReadVirtualMountedStateFromSd(MountedState *out_state) {
            FsFile f;
            sdmon::RecordInternalSdOp(sdmon::OpKind_Read, "/atmosphere/vgc_mounted.bin");
            if (R_FAILED(mitm::fs::OpenSdFile(&f, "/atmosphere/vgc_mounted.bin", FsOpenMode_Read))) {
                return false;
            }

            MountedState st{};
            u64 read_bytes = 0;
            Result rc = fsFileRead(&f, 0, &st, sizeof(st), FsReadOption_None, &read_bytes);
            fsFileClose(&f);

            if (R_SUCCEEDED(rc) && read_bytes == sizeof(st) && st.magic == 0x5647434D) {
                if (out_state) {
                    *out_state = st;
                }
                return true;
            }
            return false;
        }

        void UpdateMountedStateCache(bool mounted, const MountedState *state) {
            std::scoped_lock lk(g_mounted_state_lock);
            g_mounted_state_cache_valid = true;
            g_mounted_state_is_mounted  = mounted;
            if (mounted && state != nullptr) {
                g_cached_mounted_state = *state;
            } else {
                std::memset(std::addressof(g_cached_mounted_state), 0, sizeof(g_cached_mounted_state));
            }
        }

        void WriteEjectAckFlag() {
            FsFileSystem sd_fs{};
            if (R_SUCCEEDED(fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                fsFsDeleteFile(std::addressof(sd_fs), "/atmosphere/vgc_eject_ack.flag");
                if (R_SUCCEEDED(fsFsCreateFile(std::addressof(sd_fs), "/atmosphere/vgc_eject_ack.flag", 4, 0))) {
                    FsFile f{};
                    if (R_SUCCEEDED(fsFsOpenFile(std::addressof(sd_fs), "/atmosphere/vgc_eject_ack.flag", FsOpenMode_Write, std::addressof(f)))) {
                        const char ack[4] = { 'A', 'C', 'K', '\n' };
                        fsFileWrite(std::addressof(f), 0, ack, sizeof(ack), FsWriteOption_Flush);
                        fsFileClose(std::addressof(f));
                    }
                }
                fsFsClose(std::addressof(sd_fs));
            }
        }

        void RemoveEjectAckFlag() {
            FsFileSystem sd_fs{};
            if (R_SUCCEEDED(fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                fsFsDeleteFile(std::addressof(sd_fs), "/atmosphere/vgc_eject_ack.flag");
                fsFsClose(std::addressof(sd_fs));
            }
        }

    }

    bool IsVirtualGameCardActiveFast() {
        return g_active_vgc_handle.load(std::memory_order_acquire) != 0;
    }

    bool IsVgcEjectPending() {
        return g_vgc_eject_pending.load(std::memory_order_acquire);
    }

    void SyncActiveVirtualHandle(u32 handle) {
        if (IsVgcHandleTag(handle) &&
            !g_vgc_eject_pending.load(std::memory_order_acquire) &&
            g_ejecting_vgc_handle.load(std::memory_order_acquire) != handle) {
            g_active_vgc_handle.store(handle, std::memory_order_release);
        }
    }

    void InvalidateMountedStateCache() {
        std::scoped_lock lk(g_mounted_state_lock);
        g_mounted_state_cache_valid = false;
        g_mounted_state_is_mounted  = false;
        std::memset(std::addressof(g_cached_mounted_state), 0, sizeof(g_cached_mounted_state));
    }

    void NotifyGameCardFileSystemClosed(u64 client_pid, u32 bound_handle, u32 partition) {
        const bool is_gc_svc = (client_pid == ncm::SystemProgramId::Ncm.value ||
                                client_pid == ncm::SystemProgramId::Ns.value);
        if (!is_gc_svc) {
            return;
        }
        const bool eject_match = g_vgc_eject_pending.load(std::memory_order_acquire) ||
                                 (bound_handle != 0 && bound_handle == g_ejecting_vgc_handle.load(std::memory_order_acquire));
        if (eject_match) {
            const bool first_ack = !g_vgc_eject_ack_written.exchange(true, std::memory_order_acq_rel);
            if (first_ack) {
                WriteEjectAckFlag();
                VgcLog("[mitm] Expulsion confirmada por cierre GameCard FS (cli=0x%016llX, h=0x%08X, part=%u) -> ACK publicado",
                       static_cast<unsigned long long>(client_pid), bound_handle, partition);
            } else {
                VgcLog("[mitm] Cierre GameCard FS en expulsion (cli=0x%016llX, h=0x%08X, part=%u)",
                       static_cast<unsigned long long>(client_pid), bound_handle, partition);
            }
        } else {
            VgcLog("[mitm] fsp-srv 31 CloseGameCardFileSystem(cli=0x%016llX, h=0x%08X, part=%u)",
                   static_cast<unsigned long long>(client_pid), bound_handle, partition);
        }
    }

    bool IsVirtualGameCardMounted() {
        MountedState state;
        return GetVirtualMountedState(&state);
    }

    bool GetVirtualMountedState(MountedState *out_state) {
        {
            std::scoped_lock lk(g_mounted_state_lock);
            if (g_mounted_state_cache_valid) {
                if (g_mounted_state_is_mounted && out_state != nullptr) {
                    *out_state = g_cached_mounted_state;
                }
                return g_mounted_state_is_mounted;
            }
        }
        return ReadVirtualMountedStateFromSd(out_state);
    }

    /* ------------------------------------------------------------------ */
    /* Utilidades VGC: lectura de XCI, cache RAM de HFS0/cabeceras, log.  */
    /* ------------------------------------------------------------------ */

    namespace {

        constexpr size_t MaxHfs0Files  = 512;
        constexpr size_t MaxHfs0StrTab = 0x8000; /* 32 KB para Super-XCI con 90+ DLC (ej. Smash Bros 198 archivos / 8304 B) */

        struct Hfs0HeaderRaw {
            u32 magic;
            u32 file_count;
            u32 string_table_size;
            u32 reserved;
        };
        struct Hfs0EntryRaw {
            u64 offset;
            u64 size;
            u32 name_offset;
            u32 hashed_size;
            u64 reserved;
            u8  hash[0x20];
        };
        static_assert(sizeof(Hfs0HeaderRaw) == 0x10 && sizeof(Hfs0EntryRaw) == 0x40);

        struct CachedRootPartition {
            char name[16];
            u64  offset;
            u64  size;
        };

        struct CachedHfs0File {
            char name[64];
            u64  abs_offset;
            u64  size;
        };

        struct XciMetaCache {
            bool valid;
            char xci_path[512];
            u64  secure_offset;
            bool has_header;
            u8   header_0x200[0x200];
            bool has_cert;
            u8   cert_0x200[0x200];
            bool has_root_parts;
            u32  root_part_count;
            CachedRootPartition root_parts[8];
            bool has_secure_files;
            std::vector<CachedHfs0File> secure_files;
        };

        constinit os::SdkMutex g_xci_meta_lock;
        XciMetaCache g_xci_meta{};

        const char *StripSdmcPrefix(const char *path) {
            if (std::strncmp(path, "sdmc:", 5) == 0) {
                return path + 5;
            }
            return path;
        }

        void InvalidateXciMetaCache() {
            std::scoped_lock lk(g_xci_meta_lock);
            g_xci_meta.valid            = false;
            g_xci_meta.xci_path[0]      = '\0';
            g_xci_meta.secure_offset    = 0;
            g_xci_meta.has_header       = false;
            g_xci_meta.has_cert         = false;
            g_xci_meta.has_root_parts   = false;
            g_xci_meta.root_part_count  = 0;
            g_xci_meta.has_secure_files = false;
            g_xci_meta.secure_files.clear();
        }

        /* Pobla en RAM cabecera XCI (0x200), certificado (0x7000), particiones Root HFS0 y tabla Secure HFS0
         * usando UNA SOLA apertura de archivo (elimina cientos de OpenSdFile + lecturas repetidas en montaje). */
        void EnsureXciMetaCacheLocked(const char *xci_path, u64 secure_offset_hint) {
            if (!xci_path || xci_path[0] == '\0') {
                return;
            }
            if (g_xci_meta.valid && std::strcmp(g_xci_meta.xci_path, xci_path) == 0) {
                if (secure_offset_hint == 0 || (g_xci_meta.has_secure_files && g_xci_meta.secure_offset == secure_offset_hint)) {
                    return;
                }
            }

            g_xci_meta.valid            = false;
            g_xci_meta.secure_offset    = secure_offset_hint;
            g_xci_meta.has_header       = false;
            g_xci_meta.has_cert         = false;
            g_xci_meta.has_root_parts   = false;
            g_xci_meta.root_part_count  = 0;
            g_xci_meta.has_secure_files = false;
            g_xci_meta.secure_files.clear();
            std::strncpy(g_xci_meta.xci_path, xci_path, sizeof(g_xci_meta.xci_path) - 1);
            g_xci_meta.xci_path[sizeof(g_xci_meta.xci_path) - 1] = '\0';

            const bool is_usb = usb::IsUsbPath(xci_path);
            std::shared_ptr<const usb::UsbOpenFile> usb_file;
            FsFile sd_file{};
            bool sd_open = false;

            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(xci_path);
                if (usb_file == nullptr) {
                    return;
                }
            } else {
                if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(sd_file), StripSdmcPrefix(xci_path), FsOpenMode_Read))) {
                    return;
                }
                sd_open = true;
            }

            auto read_at = [&](u64 off, void *dst, size_t sz) -> bool {
                if (sz == 0) return true;
                if (is_usb) {
                    size_t got = 0;
                    return R_SUCCEEDED(usb::ReadUsbFile(*usb_file, off, dst, sz, std::addressof(got))) && got == sz;
                }
                u64 got = 0;
                return R_SUCCEEDED(fsFileRead(std::addressof(sd_file), static_cast<s64>(off), dst, sz, FsReadOption_None, std::addressof(got))) && got == sz;
            };

            /* 1. Cabecera XCI 0x000..0x200 y certificado 0x7000..0x7200 */
            if (read_at(0, g_xci_meta.header_0x200, sizeof(g_xci_meta.header_0x200))) {
                g_xci_meta.has_header = true;
            }
            if (read_at(0x7000, g_xci_meta.cert_0x200, sizeof(g_xci_meta.cert_0x200))) {
                g_xci_meta.has_cert = true;
            }

            /* 2. Tabla Root HFS0 (update/normal/secure/logo) */
            u64 root_offset = 0xF000;
            if (g_xci_meta.has_header) {
                u64 hdr_root = 0;
                std::memcpy(std::addressof(hdr_root), g_xci_meta.header_0x200 + 0x130, sizeof(hdr_root));
                if (hdr_root >= 0x1000 && hdr_root <= 0x100000) {
                    root_offset = hdr_root;
                }
            }

            Hfs0HeaderRaw root_hdr{};
            bool root_ok = read_at(root_offset, std::addressof(root_hdr), sizeof(root_hdr)) && root_hdr.magic == 0x30534648u;
            if (!root_ok && root_offset != 0x10000) {
                root_offset = 0x10000;
                root_ok = read_at(root_offset, std::addressof(root_hdr), sizeof(root_hdr)) && root_hdr.magic == 0x30534648u;
            }
            if (root_ok && root_hdr.file_count > 0 && root_hdr.file_count <= 8 && root_hdr.string_table_size <= 0x200) {
                u8 root_buf[sizeof(Hfs0HeaderRaw) + 8 * sizeof(Hfs0EntryRaw) + 0x200] = {};
                const size_t meta_sz = sizeof(Hfs0HeaderRaw) + root_hdr.file_count * sizeof(Hfs0EntryRaw) + root_hdr.string_table_size;
                if (read_at(root_offset, root_buf, meta_sz)) {
                    const auto *entries = reinterpret_cast<const Hfs0EntryRaw *>(root_buf + sizeof(Hfs0HeaderRaw));
                    const char *strtab  = reinterpret_cast<const char *>(root_buf + sizeof(Hfs0HeaderRaw) + root_hdr.file_count * sizeof(Hfs0EntryRaw));
                    const u64 data_start = root_offset + meta_sz;
                    for (u32 i = 0; i < root_hdr.file_count && g_xci_meta.root_part_count < 8; i++) {
                        if (entries[i].name_offset >= root_hdr.string_table_size) continue;
                        const char *pname = strtab + entries[i].name_offset;
                        auto &dst = g_xci_meta.root_parts[g_xci_meta.root_part_count++];
                        std::strncpy(dst.name, pname, sizeof(dst.name) - 1);
                        dst.name[sizeof(dst.name) - 1] = '\0';
                        dst.offset = data_start + entries[i].offset;
                        dst.size   = entries[i].size;
                        if (g_xci_meta.secure_offset == 0 && std::strcmp(dst.name, "secure") == 0) {
                            g_xci_meta.secure_offset = dst.offset;
                        }
                    }
                    g_xci_meta.has_root_parts = (g_xci_meta.root_part_count > 0);
                }
            }

            /* 3. Tabla Secure HFS0 (entradas + string_table en UNA lectura contigua) */
            if (g_xci_meta.secure_offset >= 0x200) {
                Hfs0HeaderRaw sec_hdr{};
                if (read_at(g_xci_meta.secure_offset, std::addressof(sec_hdr), sizeof(sec_hdr)) &&
                    sec_hdr.magic == 0x30534648u &&
                    sec_hdr.file_count > 0 && sec_hdr.file_count <= MaxHfs0Files &&
                    sec_hdr.string_table_size > 0 && sec_hdr.string_table_size <= MaxHfs0StrTab) {
                    const size_t entries_bytes = sec_hdr.file_count * sizeof(Hfs0EntryRaw);
                    const size_t bulk_bytes    = entries_bytes + sec_hdr.string_table_size;
                    std::vector<u8> bulk(bulk_bytes + 1, 0);
                    if (read_at(g_xci_meta.secure_offset + sizeof(Hfs0HeaderRaw), bulk.data(), bulk_bytes)) {
                        const auto *entries  = reinterpret_cast<const Hfs0EntryRaw *>(bulk.data());
                        const char *strtab   = reinterpret_cast<const char *>(bulk.data() + entries_bytes);
                        const u64 data_start = g_xci_meta.secure_offset + sizeof(Hfs0HeaderRaw) + bulk_bytes;
                        g_xci_meta.secure_files.reserve(sec_hdr.file_count);
                        for (u32 i = 0; i < sec_hdr.file_count; i++) {
                            if (entries[i].name_offset >= sec_hdr.string_table_size) continue;
                            CachedHfs0File cf{};
                            std::strncpy(cf.name, strtab + entries[i].name_offset, sizeof(cf.name) - 1);
                            cf.name[sizeof(cf.name) - 1] = '\0';
                            cf.abs_offset = data_start + entries[i].offset;
                            cf.size       = entries[i].size;
                            g_xci_meta.secure_files.push_back(cf);
                        }
                        g_xci_meta.has_secure_files = true;
                    }
                }
            }

            if (sd_open) {
                fsFileClose(std::addressof(sd_file));
            }
            g_xci_meta.valid = g_xci_meta.has_header || g_xci_meta.has_root_parts || g_xci_meta.has_secure_files;
        }

        bool ReadCachedXciMetaBytes(const char *xci_path, u64 secure_offset_hint, u64 offset, void *dst, size_t size) {
            if (!xci_path || !dst) return false;
            if (size == 0) return true;
            if ((offset < 0x200 && size <= 0x200 - offset) ||
                (offset >= 0x7000 && offset < 0x7200 && size <= 0x7200 - offset)) {
                std::scoped_lock lk(g_xci_meta_lock);
                EnsureXciMetaCacheLocked(xci_path, secure_offset_hint);
                if (offset < 0x200 && g_xci_meta.has_header) {
                    std::memcpy(dst, g_xci_meta.header_0x200 + offset, size);
                    return true;
                }
                if (offset >= 0x7000 && g_xci_meta.has_cert) {
                    std::memcpy(dst, g_xci_meta.cert_0x200 + (offset - 0x7000), size);
                    return true;
                }
            }
            return ReadXciBytes(xci_path, offset, dst, size);
        }

    }

    bool ReadXciBytes(const char *xci_path, u64 offset, void *dst, size_t size) {
        if (usb::IsUsbPath(xci_path)) {
            return usb::ReadUsbPathBytes(xci_path, offset, dst, size);
        }
        FsFile f;
        if (R_FAILED(mitm::fs::OpenSdFile(&f, StripSdmcPrefix(xci_path), FsOpenMode_Read))) {
            return false;
        }
        u64 read_bytes = 0;
        const Result rc = fsFileRead(&f, static_cast<s64>(offset), dst, size, FsReadOption_None, &read_bytes);
        fsFileClose(&f);
        return R_SUCCEEDED(rc) && read_bytes == size;
    }

    bool FindXciPartition(const char *xci_path, const char *name, u64 *out_offset, u64 *out_size) {
        if (!xci_path || !name || !out_offset || !out_size) {
            return false;
        }
        std::scoped_lock lk(g_xci_meta_lock);
        EnsureXciMetaCacheLocked(xci_path, 0);
        if (g_xci_meta.valid && g_xci_meta.has_root_parts && std::strcmp(g_xci_meta.xci_path, xci_path) == 0) {
            for (u32 i = 0; i < g_xci_meta.root_part_count; i++) {
                if (std::strncmp(g_xci_meta.root_parts[i].name, name, 16) == 0) {
                    *out_offset = g_xci_meta.root_parts[i].offset;
                    *out_size   = g_xci_meta.root_parts[i].size;
                    return true;
                }
            }
            return false;
        }
        return false;
    }

    bool FindFileInHfs0Partition(const char *xci_path, u64 partition_offset, const char *file_name, u64 *out_offset, u64 *out_size) {
        if (!xci_path || !file_name || !out_offset || !out_size) {
            return false;
        }

        /* Ruta rapida O(1) I/O: consultar la tabla Secure HFS0 cacheada en RAM */
        {
            std::scoped_lock lk(g_xci_meta_lock);
            EnsureXciMetaCacheLocked(xci_path, 0);
            if (g_xci_meta.valid && g_xci_meta.has_secure_files &&
                g_xci_meta.secure_offset == partition_offset &&
                std::strcmp(g_xci_meta.xci_path, xci_path) == 0) {
                for (const auto &cf : g_xci_meta.secure_files) {
                    if (std::strcmp(cf.name, file_name) == 0) {
                        *out_offset = cf.abs_offset;
                        *out_size   = cf.size;
                        return true;
                    }
                }
                return false;
            }
        }

        /* Respaldo para particiones no-secure (update/normal/logo): lectura contigua con 1 sola apertura */
        const bool is_usb = usb::IsUsbPath(xci_path);
        std::shared_ptr<const usb::UsbOpenFile> usb_file;
        FsFile sd_file{};
        bool sd_open = false;
        if (is_usb) {
            usb_file = usb::OpenUsbFileCached(xci_path);
            if (usb_file == nullptr) return false;
        } else {
            if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(sd_file), StripSdmcPrefix(xci_path), FsOpenMode_Read))) {
                return false;
            }
            sd_open = true;
        }

        auto read_at = [&](u64 off, void *dst, size_t sz) -> bool {
            if (is_usb) {
                size_t got = 0;
                return R_SUCCEEDED(usb::ReadUsbFile(*usb_file, off, dst, sz, std::addressof(got))) && got == sz;
            }
            u64 got = 0;
            return R_SUCCEEDED(fsFileRead(std::addressof(sd_file), static_cast<s64>(off), dst, sz, FsReadOption_None, std::addressof(got))) && got == sz;
        };

        bool found = false;
        Hfs0HeaderRaw header{};
        if (read_at(partition_offset, std::addressof(header), sizeof(header)) &&
            header.magic == 0x30534648u &&
            header.file_count > 0 && header.file_count <= MaxHfs0Files &&
            header.string_table_size > 0 && header.string_table_size <= MaxHfs0StrTab) {
            const size_t entries_bytes = header.file_count * sizeof(Hfs0EntryRaw);
            const size_t bulk_bytes    = entries_bytes + header.string_table_size;
            std::vector<u8> bulk(bulk_bytes + 1, 0);
            if (read_at(partition_offset + sizeof(Hfs0HeaderRaw), bulk.data(), bulk_bytes)) {
                const auto *entries  = reinterpret_cast<const Hfs0EntryRaw *>(bulk.data());
                const char *strtab   = reinterpret_cast<const char *>(bulk.data() + entries_bytes);
                const u64 data_start = partition_offset + sizeof(Hfs0HeaderRaw) + bulk_bytes;
                for (u32 i = 0; i < header.file_count; i++) {
                    if (entries[i].name_offset >= header.string_table_size) continue;
                    if (std::strcmp(strtab + entries[i].name_offset, file_name) == 0) {
                        *out_offset = data_start + entries[i].offset;
                        *out_size   = entries[i].size;
                        found = true;
                        break;
                    }
                }
            }
        }
        if (sd_open) {
            fsFileClose(std::addressof(sd_file));
        }
        return found;
    }

    bool ResolveVirtualGameCardNcaPath(const char *in_path, fssrv::sf::Path *out_sd_path, bool allow_header_only) {
        if (!in_path || !out_sd_path || std::strncmp(in_path, "@Gc", 3) != 0) {
            return false;
        }

        MountedState state{};
        if (!GetVirtualMountedState(std::addressof(state))) {
            return false;
        }

        const char *colon_slash = std::strstr(in_path, ":/");
        if (!colon_slash) {
            return false;
        }
        const char *rel_name = colon_slash + 2;
        while (*rel_name == '/') {
            rel_name++;
        }
        if (*rel_name == '\0') {
            return false;
        }

        char sd_rel_path[0x200];
        std::snprintf(sd_rel_path, sizeof(sd_rel_path), "/atmosphere/vgc_cache/%s", rel_name);

        /* Comprobar si ya esta pre-cacheado en /atmosphere/vgc_cache/<rel_name> */
        bool cached_ok = false;
        {
            FsFile cf{};
            if (R_SUCCEEDED(mitm::fs::OpenSdFile(std::addressof(cf), sd_rel_path, FsOpenMode_Read))) {
                s64 csize = 0;
                if (R_SUCCEEDED(fsFileGetSize(std::addressof(cf), std::addressof(csize))) && csize > 0) {
                    cached_ok = true;
                }
                fsFileClose(std::addressof(cf));
            }
        }

        /* Si no existe aun en vgc_cache: extraer completo si <= 32 MB, o solo cabecera (16 KB) si allow_header_only */
        if (!cached_ok) {
            u64 file_off = 0;
            u64 file_sz  = 0;
            if (FindFileInHfs0Partition(state.xci_path, state.secure_offset, rel_name, std::addressof(file_off), std::addressof(file_sz)) && file_sz > 0) {
                u64 copy_total = 0;
                if (file_sz <= (32ULL * 1024ULL * 1024ULL)) {
                    copy_total = file_sz;
                } else if (allow_header_only) {
                    copy_total = std::min<u64>(0x4000ULL, file_sz);
                    std::snprintf(sd_rel_path, sizeof(sd_rel_path), "/atmosphere/vgc_cache/%s.hdr", rel_name);
                    /* Reutilizar si ya se extrajo el header previamente */
                    FsFile hf{};
                    if (R_SUCCEEDED(mitm::fs::OpenSdFile(std::addressof(hf), sd_rel_path, FsOpenMode_Read))) {
                        s64 hsize = 0;
                        if (R_SUCCEEDED(fsFileGetSize(std::addressof(hf), std::addressof(hsize))) && hsize >= 0xC00) {
                            cached_ok = true;
                        }
                        fsFileClose(std::addressof(hf));
                    }
                }

                if (!cached_ok && copy_total > 0) {
                    FsFileSystem sd_fs{};
                    if (R_SUCCEEDED(fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                        fsFsDeleteFile(std::addressof(sd_fs), sd_rel_path);
                        if (R_SUCCEEDED(fsFsCreateFile(std::addressof(sd_fs), sd_rel_path, static_cast<s64>(copy_total), 0))) {
                            FsFile out_f{};
                            if (R_SUCCEEDED(fsFsOpenFile(std::addressof(sd_fs), sd_rel_path, FsOpenMode_Write, std::addressof(out_f)))) {
                                u8 chunk[0x4000];
                                u64 copied = 0;
                                bool ok = true;
                                while (copied < copy_total) {
                                    const size_t to_copy = static_cast<size_t>(std::min<u64>(sizeof(chunk), copy_total - copied));
                                    if (!ReadXciBytes(state.xci_path, file_off + copied, chunk, to_copy)) {
                                        ok = false;
                                        break;
                                    }
                                    if (R_FAILED(fsFileWrite(std::addressof(out_f), static_cast<s64>(copied), chunk, to_copy, FsWriteOption_None))) {
                                        ok = false;
                                        break;
                                    }
                                    copied += to_copy;
                                }
                                fsFileFlush(std::addressof(out_f));
                                fsFileClose(std::addressof(out_f));
                                cached_ok = ok;
                            }
                        }
                        fsFsClose(std::addressof(sd_fs));
                    }
                }
            }
        }

        if (!cached_ok) {
            VgcLog("[mitm] ResolveVirtualGameCardNcaPath: '%s' no encontrado en vgc_cache (hdr_only=%d)", in_path, allow_header_only ? 1 : 0);
            return false;
        }

        std::memset(out_sd_path, 0, sizeof(*out_sd_path));
        std::snprintf(out_sd_path->str, sizeof(out_sd_path->str), "@Sdcard:%s", sd_rel_path);
        VgcLog("[mitm] Redirigiendo ruta GameCard '%s' -> '%s'", in_path, out_sd_path->str);
        return true;
    }

    /* ------------------------------------------------------------------ */
    /* Motor NCA nativo VGC: abre y descifra NCAs directamente desde XCI  */
    /* o vgc_cache usando ams::fssystem (spl:fs), sin bloqueo @Sdcard:.   */
    /* ------------------------------------------------------------------ */

    bool IsVgcNcaInterceptPath(const char *path) {
        if (!path || path[0] == '\0') {
            return false;
        }
        if (std::strncmp(path, "@Gc", 3) == 0) {
            return IsVirtualGameCardMounted();
        }
        if (std::strncmp(path, "@Sdcard:/atmosphere/vgc_cache/", 30) == 0) {
            return true;
        }
        return false;
    }

    namespace {

        bool TryParseGcPathHandle(const char *path, u32 *out_handle) {
            if (!path || std::strncmp(path, "@Gc", 3) != 0) return false;
            const char *hex = path + 4; /* saltar "@GcS" */
            u32 val = 0;
            for (int i = 0; i < 8; i++) {
                const char c = hex[i];
                u32 nib = 0;
                if (c >= '0' && c <= '9') nib = static_cast<u32>(c - '0');
                else if (c >= 'a' && c <= 'f') nib = static_cast<u32>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') nib = static_cast<u32>(c - 'A' + 10);
                else return false;
                val = (val << 4) | nib;
            }
            if (hex[8] != ':') return false;
            if (out_handle) *out_handle = val;
            return true;
        }

        Result OpenVgcRawNcaStorage(const char *path, std::shared_ptr<ams::fs::IStorage> *out_storage) {
            R_UNLESS(path != nullptr && out_storage != nullptr, ams::fs::ResultInvalidArgument());

            if (std::strncmp(path, "@Gc", 3) == 0) {
                MountedState state{};
                if (!GetVirtualMountedState(std::addressof(state))) {
                    R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                }

                u32 path_handle = 0;
                const u32 active_handle = GetActiveVirtualHandle(state);
                if (TryParseGcPathHandle(path, std::addressof(path_handle)) &&
                    IsVgcHandleTag(path_handle) && path_handle != active_handle) {
                    VgcLog("[mitm][NCA][WARN] Handle obsoleto en '%s' (activo=0x%08X)", path, active_handle);
                    R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                }

                const char *colon_slash = std::strstr(path, ":/");
                R_UNLESS(colon_slash != nullptr, ams::fs::ResultInvalidPathFormat());
                const char *rel_name = colon_slash + 2;
                while (*rel_name == '/') {
                    rel_name++;
                }
                R_UNLESS(*rel_name != '\0', ams::fs::ResultInvalidPathFormat());

                /* Determinar particion HFS0 del XCI segun el sufijo @Gc[U|N|S|L] */
                u64 part_off = state.secure_offset;
                u64 part_sz  = state.secure_size;
                const char part_tag = path[3];
                if (part_tag == 'U') {
                    R_UNLESS(FindXciPartition(state.xci_path, "update", std::addressof(part_off), std::addressof(part_sz)), ams::fs::ResultTargetNotFound());
                } else if (part_tag == 'N') {
                    R_UNLESS(FindXciPartition(state.xci_path, "normal", std::addressof(part_off), std::addressof(part_sz)), ams::fs::ResultTargetNotFound());
                } else if (part_tag == 'L') {
                    R_UNLESS(FindXciPartition(state.xci_path, "logo", std::addressof(part_off), std::addressof(part_sz)), ams::fs::ResultTargetNotFound());
                }

                u64 file_off = 0;
                u64 file_sz  = 0;
                if (!FindFileInHfs0Partition(state.xci_path, part_off, rel_name, std::addressof(file_off), std::addressof(file_sz)) || file_sz == 0) {
                    VgcLog("[mitm][NCA] '%s' no encontrado en HFS0 (tag=%c, part_off=0x%llX)", rel_name, part_tag, static_cast<unsigned long long>(part_off));
                    R_THROW(ams::fs::ResultPathNotFound());
                }

                SyncActiveVirtualHandle(active_handle);
                auto vgc_storage = std::make_shared<VirtualGameCardStorage>(state.xci_path, file_off, file_sz, active_handle);
                R_UNLESS(vgc_storage != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                *out_storage = std::move(vgc_storage);
                R_SUCCEED();
            }

            if (std::strncmp(path, "@Sdcard:/atmosphere/vgc_cache/", 30) == 0) {
                const char *sd_rel = path + 8; /* "/atmosphere/vgc_cache/..." */
                FsFileSystem sd_fs{};
                R_TRY(fsOpenSdCardFileSystem(std::addressof(sd_fs)));
                auto sd_ifs = std::make_shared<ams::fs::RemoteFileSystem>(sd_fs);
                R_UNLESS(sd_ifs != nullptr, ams::fs::ResultAllocationMemoryFailedInSdCardA());

                ams::fs::Path nca_path;
                R_TRY(nca_path.InitializeWithNormalization(sd_rel));

                auto file_storage = fssystem::AllocateShared<ams::fs::FileStorageBasedFileSystem>();
                R_UNLESS(file_storage != nullptr, ams::fs::ResultAllocationMemoryFailedInNcaFileSystemServiceImplB());
                R_TRY(file_storage->Initialize(std::move(sd_ifs), nca_path, ams::fs::OpenMode_Read));

                *out_storage = std::move(file_storage);
                R_SUCCEED();
            }

            R_THROW(ams::fs::ResultPathNotFound());
        }

        Result ResolveNcaPartitionIndexForProxyType(const fssystem::NcaReader &reader, u32 fs_proxy_type, s32 *out_index) {
            const auto ct = reader.GetContentType();
            switch (fs_proxy_type) {
                case 0: /* FileSystemProxyType_Code */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Program, ams::fs::ResultPreconditionViolation());
                    *out_index = 0;
                    R_SUCCEED();
                case 1: /* FileSystemProxyType_Rom */
                    if (ct == fssystem::NcaHeader::ContentType::Program) {
                        *out_index = 1;
                    } else {
                        *out_index = 0;
                    }
                    R_SUCCEED();
                case 2: /* FileSystemProxyType_Logo */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Program, ams::fs::ResultPreconditionViolation());
                    *out_index = 2;
                    R_SUCCEED();
                case 3: /* FileSystemProxyType_Control */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Control, ams::fs::ResultPreconditionViolation());
                    *out_index = 0;
                    R_SUCCEED();
                case 4: /* FileSystemProxyType_Manual */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Manual, ams::fs::ResultPreconditionViolation());
                    *out_index = 0;
                    R_SUCCEED();
                case 5: /* FileSystemProxyType_Meta */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Meta, ams::fs::ResultPreconditionViolation());
                    *out_index = 0;
                    R_SUCCEED();
                case 6: /* FileSystemProxyType_Data */
                    R_UNLESS(ct == fssystem::NcaHeader::ContentType::Data || ct == fssystem::NcaHeader::ContentType::PublicData, ams::fs::ResultPreconditionViolation());
                    *out_index = 0;
                    R_SUCCEED();
                default:
                    R_THROW(ams::fs::ResultInvalidArgument());
            }
        }

    }

    namespace {

        constexpr size_t MaxCachedTitleKeys = 128;
        struct CachedTitleKeyEntry {
            bool valid;
            u8   rights_id[0x10];
            u8   sealed_key[0x10];
        };
        constinit os::SdkMutex g_titlekey_cache_lock;
        CachedTitleKeyEntry g_titlekey_cache[MaxCachedTitleKeys] = {};

        void ClearTitleKeyCache() {
            std::scoped_lock lk(g_titlekey_cache_lock);
            for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                g_titlekey_cache[i].valid = false;
            }
        }

        bool IsRightsIdZero(const u8 *rid) {
            for (size_t i = 0; i < 0x10; i++) {
                if (rid[i] != 0) return false;
            }
            return true;
        }

        u64 ReadBe64Bytes(const u8 *p) {
            u64 v = 0;
            for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
            return v;
        }

        /* Busca un archivo .tik comun dentro de la particion secure del XCI montado y desenvuelve su TitleKey con spl:es */
        bool TryResolveSealedTitleKeyFromMountedXci(const u8 *rights_id, u8 nca_key_gen, u8 *out_sealed_key) {
            {
                std::scoped_lock lk(g_titlekey_cache_lock);
                for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                    if (g_titlekey_cache[i].valid && std::memcmp(g_titlekey_cache[i].rights_id, rights_id, 0x10) == 0) {
                        std::memcpy(out_sealed_key, g_titlekey_cache[i].sealed_key, 0x10);
                        return true;
                    }
                }
            }

            MountedState state{};
            if (!GetVirtualMountedState(std::addressof(state))) {
                return false;
            }

            /* Obtener candidatos .tik desde la tabla Secure HFS0 cacheada en RAM (0 lecturas HFS0). */
            std::vector<CachedHfs0File> tik_candidates;
            {
                std::scoped_lock lk(g_xci_meta_lock);
                EnsureXciMetaCacheLocked(state.xci_path, state.secure_offset);
                if (!g_xci_meta.valid || !g_xci_meta.has_secure_files ||
                    g_xci_meta.secure_offset != state.secure_offset ||
                    std::strcmp(g_xci_meta.xci_path, state.xci_path) != 0) {
                    return false;
                }
                for (const auto &cf : g_xci_meta.secure_files) {
                    if (cf.size < 0x2C0 || cf.size > 0x10000) continue;
                    const size_t fl = std::strlen(cf.name);
                    if (fl >= 4 && std::strcmp(cf.name + fl - 4, ".tik") == 0) {
                        tik_candidates.push_back(cf);
                    }
                }
            }
            if (tik_candidates.empty()) {
                return false;
            }

            u8 tik[0x2C0] = {};
            bool found_tik = false;
            const bool is_usb = usb::IsUsbPath(state.xci_path);
            std::shared_ptr<const usb::UsbOpenFile> usb_file;
            FsFile sd_file{};
            bool sd_open = false;
            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(state.xci_path);
                if (usb_file == nullptr) return false;
            } else {
                if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(sd_file), StripSdmcPrefix(state.xci_path), FsOpenMode_Read))) {
                    return false;
                }
                sd_open = true;
            }

            for (const auto &cf : tik_candidates) {
                bool read_ok = false;
                if (is_usb) {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(usb::ReadUsbFile(*usb_file, cf.abs_offset, tik, sizeof(tik), std::addressof(got))) && got == sizeof(tik);
                } else {
                    u64 got = 0;
                    read_ok = R_SUCCEEDED(fsFileRead(std::addressof(sd_file), static_cast<s64>(cf.abs_offset), tik, sizeof(tik), FsReadOption_None, std::addressof(got))) && got == sizeof(tik);
                }
                if (!read_ok) continue;
                /* Ticket RSA-2048 estandar: title_key_type en 0x281 (0 = comun), rights_id en 0x2A0..0x2AF */
                if (tik[0x281] == 0 && std::memcmp(tik + 0x2A0, rights_id, 0x10) == 0) {
                    found_tik = true;
                    break;
                }
            }
            if (sd_open) {
                fsFileClose(std::addressof(sd_file));
            }
            if (!found_tik) {
                return false;
            }

            const u8 tk_gen_raw = (tik[0x285] != 0) ? tik[0x285] : nca_key_gen;
            /* Exosphere PrepareEsCommonTitleKeyImpl ya resta 1 internamente (max(0, args.r[3] - 1));
             * pasar siempre la key_generation cruda 1-based (0/1->mk00, 2->mk01, ..., 0x16->mk21). */
            const u32 spl_gen = static_cast<u32>(tk_gen_raw);
            u8 sealed[0x10] = {};
            Result es_rc = ::splEsInitialize();
            if (R_SUCCEEDED(es_rc)) {
                es_rc = ::splEsUnwrapAesWrappedTitlekey(tik + 0x180, spl_gen, sealed);
                ::splEsExit();
            }
            if (R_FAILED(es_rc)) {
                VgcLog("[mitm][NCA][ERR] splEsUnwrapAesWrappedTitlekey(gen=%u) fallo rc=0x%X", spl_gen, es_rc.GetValue());
                return false;
            }

            {
                std::scoped_lock lk(g_titlekey_cache_lock);
                for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                    if (!g_titlekey_cache[i].valid) {
                        g_titlekey_cache[i].valid = true;
                        std::memcpy(g_titlekey_cache[i].rights_id, rights_id, 0x10);
                        std::memcpy(g_titlekey_cache[i].sealed_key, sealed, 0x10);
                        break;
                    }
                }
            }
            std::memcpy(out_sealed_key, sealed, 0x10);
            VgcLog("[mitm][NCA][OK] TitleKey desenvuelta desde .tik del XCI (rid=%016llX%016llX gen=%u)",
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id)),
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id + 8)), spl_gen);
            return true;
        }

    }

    bool HasResolvedTitleKeyForRightsId(const u8 *rights_id_16) {
        if (!rights_id_16) return false;
        std::scoped_lock lk(g_titlekey_cache_lock);
        for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
            if (g_titlekey_cache[i].valid && std::memcmp(g_titlekey_cache[i].rights_id, rights_id_16, 0x10) == 0) {
                return true;
            }
        }
        return false;
    }

    Result OpenVirtualNcaReader(const char *path, std::shared_ptr<fssystem::NcaReader> *out_reader) {
        std::shared_ptr<ams::fs::IStorage> nca_storage;
        R_TRY(OpenVgcRawNcaStorage(path, std::addressof(nca_storage)));

        auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
        R_UNLESS(nca_creator != nullptr, ams::fs::ResultNotInitialized());

        std::shared_ptr<fssystem::NcaReader> reader;
        const Result rc = nca_creator->CreateNcaReader(std::addressof(reader), std::move(nca_storage));
        if (R_FAILED(rc)) {
            VgcLog("[mitm][NCA] CreateNcaReader('%s') FAILED rc=0x%X", path, rc.GetValue());
            R_RETURN(rc);
        }

        u8 rid[0x10] = {};
        reader->GetRightsId(rid, sizeof(rid));
        const bool has_rid  = !IsRightsIdZero(rid);
        const bool has_ikey = reader->HasValidInternalKey();
        if (has_rid) {
            u8 sealed_key[0x10] = {};
            if (TryResolveSealedTitleKeyFromMountedXci(rid, reader->GetKeyGeneration(), sealed_key)) {
                reader->SetExternalDecryptionKey(sealed_key, sizeof(sealed_key));
            } else {
                VgcLog("[mitm][NCA][WARN] '%s' usa RightsId!=0 (%016llX%016llX) sin .tik en XCI (ikey=%d)",
                       path,
                       static_cast<unsigned long long>(ReadBe64Bytes(rid)),
                       static_cast<unsigned long long>(ReadBe64Bytes(rid + 8)),
                       has_ikey ? 1 : 0);
            }
        }

        *out_reader = std::move(reader);
        R_SUCCEED();
    }

    namespace {

        bool SectionHasBktrPatch(const fssystem::NcaReader &reader, s32 fs_index) {
            if (!reader.HasFsInfo(fs_index)) {
                return false;
            }
            fssystem::NcaFsHeaderReader hdr;
            if (R_FAILED(hdr.Initialize(reader, fs_index))) {
                return false;
            }
            const auto &pi = hdr.GetPatchInfo();
            return pi.HasIndirectTable() || pi.HasAesCtrExTable();
        }

        class VgcDiagnosticNcaStorage final : public ams::fs::IStorage {
            private:
                std::shared_ptr<ams::fs::IStorage> m_base;
                char m_label[96];
                s32  m_fs_index;
                std::atomic<u32> m_err_count{0};
            public:
                VgcDiagnosticNcaStorage(std::shared_ptr<ams::fs::IStorage> base, const char *label, s32 fs_index)
                    : m_base(std::move(base)), m_fs_index(fs_index) {
                    if (label != nullptr) {
                        std::strncpy(m_label, label, sizeof(m_label) - 1);
                        m_label[sizeof(m_label) - 1] = '\0';
                    } else {
                        m_label[0] = '\0';
                    }
                }
                virtual Result Read(s64 offset, void *buffer, size_t size) override {
                    const Result rc = m_base->Read(offset, buffer, size);
                    if (AMS_UNLIKELY(R_FAILED(rc))) {
                        const u32 n = m_err_count.fetch_add(1, std::memory_order_relaxed);
                        if (n < 32) {
                            VgcLog("[mitm][NCA][ERR] StorageRead('%s', idx=%d, off=0x%llX, sz=0x%zX) FAILED rc=0x%X",
                                   m_label, m_fs_index, static_cast<unsigned long long>(offset), size, rc.GetValue());
                        }
                    }
                    R_RETURN(rc);
                }
                virtual Result GetSize(s64 *out_size) override {
                    R_RETURN(m_base->GetSize(out_size));
                }
                virtual Result Flush() override {
                    R_RETURN(m_base->Flush());
                }
                virtual Result SetSize(s64 size) override {
                    R_RETURN(m_base->SetSize(size));
                }
                virtual Result Write(s64 offset, const void *buffer, size_t size) override {
                    R_RETURN(m_base->Write(offset, buffer, size));
                }
                virtual Result OperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    R_RETURN(m_base->OperateRange(dst, dst_size, op_id, offset, size, src, src_size));
                }
        };

        Result CreateNcaSectionStorageInternal(
            std::shared_ptr<ams::fs::IStorage> *out_storage,
            fssystem::NcaFsHeaderReader *out_header_reader,
            std::shared_ptr<fssystem::NcaReader> base_reader,
            std::shared_ptr<fssystem::NcaReader> target_reader,
            s32 fs_index,
            const char *log_label)
        {
            auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
            R_UNLESS(nca_creator != nullptr, ams::fs::ResultNotInitialized());

            const bool with_patch = (base_reader != nullptr);
            std::shared_ptr<fssystem::IAsynchronousAccessSplitter> splitter;
            Result st_rc = ResultSuccess();
            if (with_patch) {
                st_rc = nca_creator->CreateWithPatch(out_storage, std::addressof(splitter), out_header_reader, std::move(base_reader), std::move(target_reader), fs_index);
            } else {
                st_rc = nca_creator->Create(out_storage, std::addressof(splitter), out_header_reader, std::move(target_reader), fs_index);
            }
            if (R_FAILED(st_rc)) {
                VgcLog("[mitm][NCA] StorageOnNca %s(idx=%d, patch=%d) FAILED rc=0x%X", log_label, fs_index, with_patch ? 1 : 0, st_rc.GetValue());
                R_RETURN(st_rc);
            }
            VgcLog("[mitm][NCA][OK] StorageOnNca %s(idx=%d, patch=%d, comp=%d, sparse=%d, enc=%u, hash=%u)",
                   log_label, fs_index, with_patch ? 1 : 0,
                   out_header_reader->ExistsCompressionLayer() ? 1 : 0,
                   out_header_reader->ExistsSparseLayer() ? 1 : 0,
                   static_cast<unsigned>(out_header_reader->GetEncryptionType()),
                   static_cast<unsigned>(out_header_reader->GetHashType()));
            *out_storage = std::make_shared<VgcDiagnosticNcaStorage>(std::move(*out_storage), log_label, fs_index);
            R_SUCCEED();
        }

        Result MountFileSystemFromNcaStorage(
            std::shared_ptr<ams::fs::IStorage> storage,
            fssystem::NcaFsHeader::FsType fs_type,
            std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs,
            const char *log_label)
        {
            const auto *creator_intfs = fssystem::GetFileSystemCreatorInterfaces();
            R_UNLESS(creator_intfs != nullptr, ams::fs::ResultNotInitialized());

            Result fs_rc = ResultSuccess();
            switch (fs_type) {
                case fssystem::NcaFsHeader::FsType::PartitionFs:
                    fs_rc = creator_intfs->partition_fs_creator->Create(out_fs, std::move(storage));
                    break;
                case fssystem::NcaFsHeader::FsType::RomFs:
                    fs_rc = creator_intfs->rom_fs_creator->Create(out_fs, std::move(storage));
                    break;
                default:
                    fs_rc = ams::fs::ResultInvalidNcaFileSystemType();
                    break;
            }
            if (R_FAILED(fs_rc)) {
                VgcLog("[mitm][NCA] MountFS('%s', fstype=%u) FAILED rc=0x%X", log_label, static_cast<unsigned>(fs_type), fs_rc.GetValue());
                R_RETURN(fs_rc);
            }
            R_SUCCEED();
        }

    }

    Result OpenVirtualNcaFileSystem(const char *path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        std::shared_ptr<fssystem::NcaReader> nca_reader;
        R_TRY(OpenVirtualNcaReader(path, std::addressof(nca_reader)));

        s32 fs_index = 0;
        R_TRY(ResolveNcaPartitionIndexForProxyType(*nca_reader, file_system_proxy_type, std::addressof(fs_index)));

        /* Si el NCA solicitado por ruta es un Patch BKTR dentro del XCI, emparejar automaticamente con su NCA Base (Program o Manual/HtmlDoc). */
        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (std::strncmp(path, "@Gc", 3) == 0 && SectionHasBktrPatch(*nca_reader, fs_index)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            const bool paired = (nca_reader->GetContentType() == fssystem::NcaHeader::ContentType::Manual)
                ? FindManualNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path))
                : FindProgramNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path));
            if (paired && base_path[0] != '\0' && std::strcmp(base_path, path) != 0) {
                R_TRY(OpenVirtualNcaReader(base_path, std::addressof(base_reader)));
            }
        }

        std::shared_ptr<ams::fs::IStorage> storage;
        fssystem::NcaFsHeaderReader fs_header_reader;
        R_TRY(CreateNcaSectionStorageInternal(std::addressof(storage), std::addressof(fs_header_reader), std::move(base_reader), std::move(nca_reader), fs_index, path));
        R_TRY(MountFileSystemFromNcaStorage(std::move(storage), fs_header_reader.GetFsType(), out_fs, path));
        R_SUCCEED();
    }

    Result OpenVirtualNcaDataStorage(const char *path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::IStorage> *out_storage) {
        std::shared_ptr<fssystem::NcaReader> nca_reader;
        R_TRY(OpenVirtualNcaReader(path, std::addressof(nca_reader)));

        s32 fs_index = 0;
        R_TRY(ResolveNcaPartitionIndexForProxyType(*nca_reader, file_system_proxy_type, std::addressof(fs_index)));

        /* Si el NCA solicitado por ruta es un Patch BKTR dentro del XCI, emparejar automaticamente con su NCA Base (Program o Manual/HtmlDoc). */
        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (std::strncmp(path, "@Gc", 3) == 0 && SectionHasBktrPatch(*nca_reader, fs_index)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            const bool paired = (nca_reader->GetContentType() == fssystem::NcaHeader::ContentType::Manual)
                ? FindManualNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path))
                : FindProgramNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path));
            if (paired && base_path[0] != '\0' && std::strcmp(base_path, path) != 0) {
                R_TRY(OpenVirtualNcaReader(base_path, std::addressof(base_reader)));
            }
        }

        fssystem::NcaFsHeaderReader fs_header_reader;
        R_TRY(CreateNcaSectionStorageInternal(out_storage, std::addressof(fs_header_reader), std::move(base_reader), std::move(nca_reader), fs_index, path));
        R_SUCCEED();
    }

    Result OpenVirtualNcaFileSystemWithOptionalPatch(const char *base_path, const char *patch_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        const bool has_base  = (base_path  != nullptr && base_path[0]  != '\0');
        const bool has_patch = (patch_path != nullptr && patch_path[0] != '\0');
        R_UNLESS(has_base || has_patch, ams::fs::ResultPathNotFound());

        /* Logo (proxy_type=2, seccion 2) reside normalmente en el NCA Base, no en el Patch. */
        if (file_system_proxy_type == 2 && has_base) {
            R_RETURN(OpenVirtualNcaFileSystem(base_path, file_system_proxy_type, out_fs));
        }

        if (!has_patch) {
            R_RETURN(OpenVirtualNcaFileSystem(base_path, file_system_proxy_type, out_fs));
        }

        std::shared_ptr<fssystem::NcaReader> patch_reader;
        R_TRY(OpenVirtualNcaReader(patch_path, std::addressof(patch_reader)));

        s32 fs_index = 0;
        R_TRY(ResolveNcaPartitionIndexForProxyType(*patch_reader, file_system_proxy_type, std::addressof(fs_index)));

        /* Si el Patch no contiene esta seccion (ej. parche solo RomFS sin ExeFS), caer limpiamente al Base. */
        if (!patch_reader->HasFsInfo(fs_index) && has_base) {
            R_RETURN(OpenVirtualNcaFileSystem(base_path, file_system_proxy_type, out_fs));
        }

        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (has_base && SectionHasBktrPatch(*patch_reader, fs_index)) {
            R_TRY(OpenVirtualNcaReader(base_path, std::addressof(base_reader)));
        }

        std::shared_ptr<ams::fs::IStorage> storage;
        fssystem::NcaFsHeaderReader fs_header_reader;
        R_TRY(CreateNcaSectionStorageInternal(std::addressof(storage), std::addressof(fs_header_reader), std::move(base_reader), std::move(patch_reader), fs_index, patch_path));
        R_TRY(MountFileSystemFromNcaStorage(std::move(storage), fs_header_reader.GetFsType(), out_fs, patch_path));
        R_SUCCEED();
    }

    Result OpenVirtualNcaDataStorageWithOptionalPatch(const char *base_path, const char *patch_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::IStorage> *out_storage) {
        const bool has_base  = (base_path  != nullptr && base_path[0]  != '\0');
        const bool has_patch = (patch_path != nullptr && patch_path[0] != '\0');
        R_UNLESS(has_base || has_patch, ams::fs::ResultPathNotFound());

        if (!has_patch) {
            R_RETURN(OpenVirtualNcaDataStorage(base_path, file_system_proxy_type, out_storage));
        }

        std::shared_ptr<fssystem::NcaReader> patch_reader;
        R_TRY(OpenVirtualNcaReader(patch_path, std::addressof(patch_reader)));

        s32 fs_index = 0;
        R_TRY(ResolveNcaPartitionIndexForProxyType(*patch_reader, file_system_proxy_type, std::addressof(fs_index)));

        if (!patch_reader->HasFsInfo(fs_index) && has_base) {
            R_RETURN(OpenVirtualNcaDataStorage(base_path, file_system_proxy_type, out_storage));
        }

        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (has_base && SectionHasBktrPatch(*patch_reader, fs_index)) {
            R_TRY(OpenVirtualNcaReader(base_path, std::addressof(base_reader)));
        }

        fssystem::NcaFsHeaderReader fs_header_reader;
        R_TRY(CreateNcaSectionStorageInternal(out_storage, std::addressof(fs_header_reader), std::move(base_reader), std::move(patch_reader), fs_index, patch_path));
        R_SUCCEED();
    }

    namespace {

        struct CachedXciNcaEntry {
            u64  program_id;
            u64  file_offset;
            u64  file_size;
            u8   content_type;
            u8   distribution_type;
            u8   key_generation;
            bool has_romfs_patch;
            bool has_logo;
            char filename[64];
        };

        /* IStorage ligero en RAM para los primeros 0xC00 bytes de un NCA (cabecera + 4 FsHeaders) durante el indexado:
         * elimina hasta ~200 pares OpenSdFile/Close y reduce 3-4 lecturas por NCA a 1 sola lectura sobre un handle compartido. */
        class NcaHeaderSliceStorage final : public ams::fs::IStorage {
            private:
                u8   m_hdr[0xC00];
                size_t m_hdr_len;
                u64  m_base_offset;
                u64  m_size;
                FsFile *m_sd_file;
                const usb::UsbOpenFile *m_usb_file;
            public:
                NcaHeaderSliceStorage(const u8 *hdr, size_t hdr_len, u64 base_offset, u64 size, FsFile *sd_file, const usb::UsbOpenFile *usb_file)
                    : m_hdr_len(std::min<size_t>(hdr_len, sizeof(m_hdr))), m_base_offset(base_offset), m_size(size), m_sd_file(sd_file), m_usb_file(usb_file) {
                    if (m_hdr_len > 0 && hdr != nullptr) {
                        std::memcpy(m_hdr, hdr, m_hdr_len);
                    }
                }
                virtual Result Read(s64 offset, void *buffer, size_t size) override {
                    R_UNLESS(offset >= 0 && static_cast<u64>(offset) <= m_size && size <= m_size - static_cast<u64>(offset), ams::fs::ResultOutOfRange());
                    if (size == 0) R_SUCCEED();
                    const u64 uoff = static_cast<u64>(offset);
                    if (uoff + size <= m_hdr_len) {
                        std::memcpy(buffer, m_hdr + uoff, size);
                        R_SUCCEED();
                    }
                    if (m_usb_file != nullptr) {
                        size_t got = 0;
                        R_TRY(usb::ReadUsbFile(*m_usb_file, m_base_offset + uoff, buffer, size, std::addressof(got)));
                        if (got < size) std::memset(static_cast<u8 *>(buffer) + got, 0, size - got);
                        R_SUCCEED();
                    }
                    if (m_sd_file != nullptr) {
                        u64 got = 0;
                        R_TRY(fsFileRead(m_sd_file, static_cast<s64>(m_base_offset + uoff), buffer, size, FsReadOption_None, std::addressof(got)));
                        if (got < size) std::memset(static_cast<u8 *>(buffer) + got, 0, size - static_cast<size_t>(got));
                        R_SUCCEED();
                    }
                    R_THROW(ams::fs::ResultTargetNotFound());
                }
                virtual Result GetSize(s64 *out_size) override {
                    *out_size = static_cast<s64>(m_size);
                    R_SUCCEED();
                }
                virtual Result Flush() override { R_SUCCEED(); }
                virtual Result SetSize(s64 size) override { AMS_UNUSED(size); return ams::fs::ResultUnsupportedOperation(); }
                virtual Result Write(s64 offset, const void *buffer, size_t size) override { AMS_UNUSED(offset, buffer, size); return ams::fs::ResultUnsupportedOperation(); }
                virtual Result OperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    AMS_UNUSED(offset, size, src, src_size);
                    if (op_id == ams::fs::OperationId::Invalidate) R_SUCCEED();
                    if (op_id == ams::fs::OperationId::QueryRange) {
                        if (dst != nullptr && dst_size > 0) std::memset(dst, 0, dst_size);
                        R_SUCCEED();
                    }
                    return ams::fs::ResultUnsupportedOperation();
                }
        };

        constinit os::SdkMutex g_nca_index_lock;
        constinit bool g_nca_index_valid = false;
        constinit u32 g_nca_index_handle = 0;
        constinit u64 g_nca_index_secure_offset = 0;
        char g_nca_index_xci_path[512] = {};
        std::vector<CachedXciNcaEntry> g_nca_index_entries;

        bool EndsWithNca(const char *name) {
            const size_t len = std::strlen(name);
            return len >= 4 && std::strcmp(name + len - 4, ".nca") == 0;
        }

        void EnsureMountedXciNcaIndexLocked(const MountedState &state) {
            const u32 active_handle = GetActiveVirtualHandle(state);
            if (g_nca_index_valid &&
                g_nca_index_handle == active_handle &&
                g_nca_index_secure_offset == state.secure_offset &&
                std::strcmp(g_nca_index_xci_path, state.xci_path) == 0) {
                return;
            }

            g_nca_index_valid         = false;
            g_nca_index_handle        = active_handle;
            g_nca_index_entries.clear();
            g_nca_index_secure_offset = state.secure_offset;
            std::strncpy(g_nca_index_xci_path, state.xci_path, sizeof(g_nca_index_xci_path) - 1);
            g_nca_index_xci_path[sizeof(g_nca_index_xci_path) - 1] = '\0';

            auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
            if (nca_creator == nullptr) {
                return;
            }

            /* 1. Obtener lista de NCAs desde la tabla Secure HFS0 cacheada en RAM (sin re-leer HFS0) */
            std::vector<CachedHfs0File> nca_files;
            {
                std::scoped_lock mlk(g_xci_meta_lock);
                EnsureXciMetaCacheLocked(state.xci_path, state.secure_offset);
                if (!g_xci_meta.valid || !g_xci_meta.has_secure_files ||
                    g_xci_meta.secure_offset != state.secure_offset ||
                    std::strcmp(g_xci_meta.xci_path, state.xci_path) != 0) {
                    VgcLog("[mitm][NCA] EnsureIndex: HFS0 secure no disponible en cache");
                    return;
                }
                nca_files.reserve(g_xci_meta.secure_files.size());
                for (const auto &cf : g_xci_meta.secure_files) {
                    if (cf.size >= 0xC00 && EndsWithNca(cf.name)) {
                        nca_files.push_back(cf);
                    }
                }
            }

            /* 2. Abrir UN SOLO handle para leer todas las cabeceras NCA (0xC00 B cada una) */
            const bool is_usb = usb::IsUsbPath(state.xci_path);
            std::shared_ptr<const usb::UsbOpenFile> usb_file;
            FsFile sd_file{};
            bool sd_open = false;
            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(state.xci_path);
                if (usb_file == nullptr) {
                    return;
                }
            } else {
                if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(sd_file), StripSdmcPrefix(state.xci_path), FsOpenMode_Read))) {
                    return;
                }
                sd_open = true;
            }

            g_nca_index_entries.reserve(nca_files.size());
            u32 prog_base_cnt = 0;
            u32 prog_patch_cnt = 0;
            u8 hdr_buf[0xC00];

            for (const auto &ent : nca_files) {
                bool read_ok = false;
                if (is_usb) {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(usb::ReadUsbFile(*usb_file, ent.abs_offset, hdr_buf, sizeof(hdr_buf), std::addressof(got))) && got == sizeof(hdr_buf);
                } else {
                    u64 got = 0;
                    read_ok = R_SUCCEEDED(fsFileRead(std::addressof(sd_file), static_cast<s64>(ent.abs_offset), hdr_buf, sizeof(hdr_buf), FsReadOption_None, std::addressof(got))) && got == sizeof(hdr_buf);
                }
                if (!read_ok) {
                    continue;
                }

                auto hdr_storage = std::make_shared<NcaHeaderSliceStorage>(
                    hdr_buf, sizeof(hdr_buf), ent.abs_offset, ent.size,
                    sd_open ? std::addressof(sd_file) : nullptr,
                    usb_file != nullptr ? usb_file.get() : nullptr);
                if (hdr_storage == nullptr) {
                    continue;
                }
                std::shared_ptr<fssystem::NcaReader> reader;
                if (R_SUCCEEDED(nca_creator->CreateNcaReader(std::addressof(reader), std::move(hdr_storage)))) {
                    CachedXciNcaEntry dst{};
                    dst.program_id        = reader->GetProgramId();
                    dst.file_offset       = ent.abs_offset;
                    dst.file_size         = ent.size;
                    dst.content_type      = static_cast<u8>(reader->GetContentType());
                    dst.distribution_type = static_cast<u8>(reader->GetDistributionType());
                    dst.key_generation    = reader->GetKeyGeneration();
                    dst.has_romfs_patch   = false;
                    dst.has_logo          = reader->HasFsInfo(2);
                    if (reader->GetContentType() == fssystem::NcaHeader::ContentType::Program) {
                        dst.has_romfs_patch = SectionHasBktrPatch(*reader, 1);
                        if (dst.has_romfs_patch) {
                            prog_patch_cnt++;
                        } else {
                            prog_base_cnt++;
                        }
                    } else if (reader->GetContentType() == fssystem::NcaHeader::ContentType::Manual) {
                        dst.has_romfs_patch = SectionHasBktrPatch(*reader, 0);
                    }
                    std::strncpy(dst.filename, ent.name, sizeof(dst.filename) - 1);
                    dst.filename[sizeof(dst.filename) - 1] = '\0';
                    g_nca_index_entries.push_back(dst);
                }
                /* reader (y su referencia a hdr_storage) se destruye aqui antes de cerrar sd_file */
            }

            if (sd_open) {
                fsFileClose(std::addressof(sd_file));
            }

            g_nca_index_valid = true;
            VgcLog("[mitm][NCA] Indice XCI construido: %zu NCAs en '%s' (prog_base=%u, prog_patch=%u)",
                   g_nca_index_entries.size(), state.xci_path, prog_base_cnt, prog_patch_cnt);
        }

    }

    bool FindProgramNcaPairInMountedXci(u64 target_program_id, char *out_base_path, size_t base_size, char *out_patch_path, size_t patch_size) {
        if (out_base_path && base_size > 0)   out_base_path[0]  = '\0';
        if (out_patch_path && patch_size > 0) out_patch_path[0] = '\0';
        if (target_program_id == 0) {
            return false;
        }

        MountedState state{};
        if (!GetVirtualMountedState(std::addressof(state))) {
            return false;
        }

        std::scoped_lock lk(g_nca_index_lock);
        EnsureMountedXciNcaIndexLocked(state);
        if (!g_nca_index_valid) {
            return false;
        }

        const u8 prog_ct = static_cast<u8>(fssystem::NcaHeader::ContentType::Program);
        const CachedXciNcaEntry *best_base  = nullptr;
        const CachedXciNcaEntry *best_patch = nullptr;

        for (const auto &e : g_nca_index_entries) {
            if (e.program_id != target_program_id || e.content_type != prog_ct) {
                continue;
            }
            if (e.has_romfs_patch) {
                if (best_patch == nullptr || e.key_generation >= best_patch->key_generation) {
                    best_patch = std::addressof(e);
                }
            } else {
                if (best_base == nullptr || (e.has_logo && !best_base->has_logo)) {
                    best_base = std::addressof(e);
                }
            }
        }

        const u32 active_handle = GetActiveVirtualHandle(state);
        if (best_base != nullptr && out_base_path != nullptr && base_size >= 32) {
            std::snprintf(out_base_path, base_size, "@GcS%08x:/%s", active_handle, best_base->filename);
        }
        if (best_patch != nullptr && out_patch_path != nullptr && patch_size >= 32) {
            std::snprintf(out_patch_path, patch_size, "@GcS%08x:/%s", active_handle, best_patch->filename);
        }
        return (best_base != nullptr || best_patch != nullptr);
    }

    bool FindManualNcaPairInMountedXci(u64 target_program_id, char *out_base_path, size_t base_size, char *out_patch_path, size_t patch_size) {
        if (out_base_path && base_size > 0)   out_base_path[0]  = '\0';
        if (out_patch_path && patch_size > 0) out_patch_path[0] = '\0';
        if (target_program_id == 0) {
            return false;
        }

        MountedState state{};
        if (!GetVirtualMountedState(std::addressof(state))) {
            return false;
        }

        std::scoped_lock lk(g_nca_index_lock);
        EnsureMountedXciNcaIndexLocked(state);
        if (!g_nca_index_valid) {
            return false;
        }

        const u8 manual_ct = static_cast<u8>(fssystem::NcaHeader::ContentType::Manual);
        const CachedXciNcaEntry *best_base  = nullptr;
        const CachedXciNcaEntry *best_patch = nullptr;

        for (const auto &e : g_nca_index_entries) {
            if (e.program_id != target_program_id || e.content_type != manual_ct) {
                continue;
            }
            if (e.has_romfs_patch) {
                if (best_patch == nullptr || e.key_generation >= best_patch->key_generation) {
                    best_patch = std::addressof(e);
                }
            } else {
                /* Preferir el HtmlDoc Base (dist=1 y mayor tamano) frente al LegalInfo (~200 KB). */
                if (best_base == nullptr ||
                    (e.distribution_type == 1 && best_base->distribution_type != 1) ||
                    (e.distribution_type == best_base->distribution_type && e.file_size > best_base->file_size)) {
                    best_base = std::addressof(e);
                }
            }
        }

        const u32 active_handle = GetActiveVirtualHandle(state);
        if (best_base != nullptr && out_base_path != nullptr && base_size >= 32) {
            std::snprintf(out_base_path, base_size, "@GcS%08x:/%s", active_handle, best_base->filename);
        }
        if (best_patch != nullptr && out_patch_path != nullptr && patch_size >= 32) {
            std::snprintf(out_patch_path, patch_size, "@GcS%08x:/%s", active_handle, best_patch->filename);
        }
        return (best_base != nullptr || best_patch != nullptr);
    }

    bool FindNcaInMountedXci(u64 target_program_id, fssystem::NcaHeader::ContentType target_ct, char *out_gc_path, size_t out_size) {
        if (target_program_id == 0 || out_gc_path == nullptr || out_size < 32) {
            return false;
        }
        MountedState state{};
        if (!GetVirtualMountedState(std::addressof(state))) {
            return false;
        }

        std::scoped_lock lk(g_nca_index_lock);
        EnsureMountedXciNcaIndexLocked(state);
        if (!g_nca_index_valid) {
            return false;
        }

        const u8 want_ct = static_cast<u8>(target_ct);
        const CachedXciNcaEntry *best = nullptr;
        for (const auto &e : g_nca_index_entries) {
            if (e.program_id == target_program_id && e.content_type == want_ct) {
                if (target_ct == fssystem::NcaHeader::ContentType::Program) {
                    /* Preferir Patch NCA si existe, o Base NCA en caso contrario. */
                    if (best == nullptr || (e.has_romfs_patch && !best->has_romfs_patch)) {
                        best = std::addressof(e);
                    }
                } else if (target_ct == fssystem::NcaHeader::ContentType::PublicData ||
                           target_ct == fssystem::NcaHeader::ContentType::Data) {
                    /* Si un Super-XCI contiene varias revisiones del mismo DLC, preferir la de mayor key_generation / tamaño. */
                    if (best == nullptr ||
                        e.key_generation > best->key_generation ||
                        (e.key_generation == best->key_generation && e.file_size > best->file_size)) {
                        best = std::addressof(e);
                    }
                } else {
                    best = std::addressof(e);
                    break;
                }
            }
        }
        if (best != nullptr) {
            std::snprintf(out_gc_path, out_size, "@GcS%08x:/%s", GetActiveVirtualHandle(state), best->filename);
            return true;
        }
        return false;
    }

    bool FindAnyNcaInMountedXci(u64 target_id, char *out_gc_path, size_t out_size) {
        if (target_id == 0 || out_gc_path == nullptr || out_size < 32) {
            return false;
        }
        static constexpr fssystem::NcaHeader::ContentType kOrder[] = {
            fssystem::NcaHeader::ContentType::Program,
            fssystem::NcaHeader::ContentType::PublicData,
            fssystem::NcaHeader::ContentType::Data,
            fssystem::NcaHeader::ContentType::Control,
            fssystem::NcaHeader::ContentType::Meta,
            fssystem::NcaHeader::ContentType::Manual,
        };
        for (const auto ct : kOrder) {
            if (FindNcaInMountedXci(target_id, ct, out_gc_path, out_size)) {
                return true;
            }
        }
        /* Para Patch IDs (...800), el Program NCA del parche lleva el Base Application ID (...000). */
        if ((target_id & 0xFFFULL) == 0x800ULL) {
            const u64 base_id = target_id & ~0xFFFULL;
            if (FindNcaInMountedXci(base_id, fssystem::NcaHeader::ContentType::Program, out_gc_path, out_size) ||
                FindNcaInMountedXci(base_id, fssystem::NcaHeader::ContentType::Control, out_gc_path, out_size) ||
                FindNcaInMountedXci(base_id, fssystem::NcaHeader::ContentType::Meta, out_gc_path, out_size)) {
                return true;
            }
        }
        return false;
    }

    bool FindNcaInMountedXciByProxyType(u64 target_program_id, u32 file_system_proxy_type, char *out_gc_path, size_t out_size) {
        switch (file_system_proxy_type) {
            case 0: /* Code */
            case 1: /* Rom */
                return FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::Program, out_gc_path, out_size);
            case 2: /* Logo: preferir Base NCA */
                {
                    char base_path[0x100] = {};
                    char patch_path[0x100] = {};
                    if (FindProgramNcaPairInMountedXci(target_program_id, base_path, sizeof(base_path), patch_path, sizeof(patch_path))) {
                        const char *pick = (base_path[0] != '\0') ? base_path : patch_path;
                        if (pick[0] != '\0' && out_gc_path != nullptr && out_size >= 32) {
                            std::snprintf(out_gc_path, out_size, "%s", pick);
                            return true;
                        }
                    }
                    return false;
                }
            case 3: /* Control */
                return FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::Control, out_gc_path, out_size);
            case 4: /* Manual */
                return FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::Manual, out_gc_path, out_size);
            case 5: /* Meta */
                return FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::Meta, out_gc_path, out_size);
            case 6: /* Data / PublicData */
                return FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::PublicData, out_gc_path, out_size) ||
                       FindNcaInMountedXci(target_program_id, fssystem::NcaHeader::ContentType::Data, out_gc_path, out_size);
            default:
                return false;
        }
    }

    namespace {
        constinit os::SdkMutex g_vgc_log_lock;
        constinit os::SdkMutex g_vgc_log_cfg_lock;
        constinit std::atomic<bool> g_vgc_log_cfg_loaded{false};
        constinit std::atomic<u8>   g_vgc_log_level{1};        /* Default sin archivo: 1 = solo errores criticos */
        constinit std::atomic<bool> g_vgc_log_fs_mitm{true};

        bool StrEqCI(const char *a, const char *b) {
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

        void TrimIniInPlace(char *s) {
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

        bool ParseIniBool(const char *val, bool fallback) {
            if (!val || !val[0]) return fallback;
            if (std::strcmp(val, "1") == 0 || StrEqCI(val, "true") || StrEqCI(val, "on") || StrEqCI(val, "yes")) return true;
            if (std::strcmp(val, "0") == 0 || StrEqCI(val, "false") || StrEqCI(val, "off") || StrEqCI(val, "no")) return false;
            return fallback;
        }

        bool IsCriticalVgcLogFmt(const char *fmt) {
            if (!fmt) return false;
            return std::strstr(fmt, "[ERR]") != nullptr ||
                   std::strstr(fmt, "[ERROR]") != nullptr ||
                   std::strstr(fmt, "[FATAL]") != nullptr ||
                   std::strstr(fmt, "[CRIT]") != nullptr ||
                   std::strstr(fmt, "FAILED") != nullptr ||
                   std::strstr(fmt, "FALLO") != nullptr ||
                   std::strstr(fmt, "Error de acceso") != nullptr ||
                   std::strstr(fmt, "abortado") != nullptr;
        }

        void EnsureVgcLogConfigLoaded() {
            if (g_vgc_log_cfg_loaded.load(std::memory_order_acquire)) {
                return;
            }
            std::scoped_lock lk(g_vgc_log_cfg_lock);
            if (g_vgc_log_cfg_loaded.load(std::memory_order_relaxed)) {
                return;
            }

            FsFile f{};
            const Result open_rc = mitm::fs::OpenSdFile(std::addressof(f), "/stratosnx.ini", FsOpenMode_Read);
            if (ams::fs::ResultSdCardNotPresent::Includes(open_rc)) {
                /* SD aun no montada en arranque temprano: mantener defaults (nivel 1) y reintentar luego */
                return;
            }

            u8   level       = 1;
            bool enable_mitm = true;

            if (R_SUCCEEDED(open_rc)) {
                char buf[2048] = {};
                u64 read_bytes = 0;
                if (R_SUCCEEDED(fsFileRead(std::addressof(f), 0, buf, sizeof(buf) - 1, FsReadOption_None, std::addressof(read_bytes))) && read_bytes > 0) {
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
                        TrimIniInPlace(line);

                        if (line[0] != '\0' && line[0] != ';' && line[0] != '#') {
                            if (line[0] == '[') {
                                char *rb = std::strchr(line, ']');
                                if (rb) {
                                    *rb = '\0';
                                    std::strncpy(section, line + 1, sizeof(section) - 1);
                                    section[sizeof(section) - 1] = '\0';
                                    TrimIniInPlace(section);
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
                                    TrimIniInPlace(key);
                                    TrimIniInPlace(val);
                                    if (section[0] == '\0' || StrEqCI(section, "logs")) {
                                        if (StrEqCI(key, "log_level")) {
                                            if (val[0] == '0') level = 0;
                                            else if (val[0] == '1') level = 1;
                                            else if (val[0] >= '2' && val[0] <= '9') level = 2;
                                        } else if (StrEqCI(key, "log_fs_mitm")) {
                                            enable_mitm = ParseIniBool(val, true);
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
                fsFileClose(std::addressof(f));
            }

            g_vgc_log_level.store(level, std::memory_order_release);
            g_vgc_log_fs_mitm.store(enable_mitm, std::memory_order_release);
            g_vgc_log_cfg_loaded.store(true, std::memory_order_release);
        }

        bool IsVgcVerboseLogEnabled() {
            EnsureVgcLogConfigLoaded();
            return g_vgc_log_fs_mitm.load(std::memory_order_acquire) &&
                   g_vgc_log_level.load(std::memory_order_acquire) >= 2;
        }
    }

    void VgcLog(const char *fmt, ...) {
        EnsureVgcLogConfigLoaded();
        const u8 level = g_vgc_log_level.load(std::memory_order_acquire);
        if (level == 0 || !g_vgc_log_fs_mitm.load(std::memory_order_acquire)) {
            return;
        }
        if (level == 1 && !IsCriticalVgcLogFmt(fmt)) {
            return;
        }
        if (sdmon::IsHomePriorityActive() && !IsCriticalVgcLogFmt(fmt)) {
            return;
        }

        char line[320];
        const unsigned long long tick = static_cast<unsigned long long>(os::GetSystemTick().GetInt64Value());
        int prefix_len = std::snprintf(line, sizeof(line) - 2, "[%llu] ", tick);
        if (prefix_len < 0) {
            prefix_len = 0;
        }
        int n = 0;
        {
            va_list args;
            va_start(args, fmt);
            n = std::vsnprintf(line + prefix_len, sizeof(line) - static_cast<size_t>(prefix_len) - 2, fmt, args);
            va_end(args);
        }
        if (n <= 0) {
            return;
        }
        int total = prefix_len + n;
        if (total > static_cast<int>(sizeof(line)) - 2) {
            total = static_cast<int>(sizeof(line)) - 2;
        }
        line[total++] = '\n';

        std::scoped_lock lk(g_vgc_log_lock);
        FsFile f;
        bool opened = false;
        for (int attempt = 0; attempt < 4; attempt++) {
            if (R_SUCCEEDED(mitm::fs::OpenSdFile(&f, "/atmosphere/logs/vgc_debug.log", FsOpenMode_Write | FsOpenMode_Append))) {
                opened = true;
                break;
            }
            if (attempt == 0) {
                /* Creacion diferida si log_level=1 omitio crear el archivo al arrancar */
                mitm::fs::CreateSdDirectory("/atmosphere");
                mitm::fs::CreateSdDirectory("/atmosphere/logs");
                mitm::fs::CreateSdFile("/atmosphere/logs/vgc_debug.log", 0, 0);
            } else {
                os::SleepThread(TimeSpan::FromMilliSeconds(3));
            }
        }
        if (!opened) {
            return;
        }
        s64 size = 0;
        if (R_SUCCEEDED(fsFileGetSize(&f, &size))) {
            fsFileWrite(&f, size, line, static_cast<u64>(total), FsWriteOption_Flush);
        }
        fsFileClose(&f);
    }

    VirtualGameCardStorage::VirtualGameCardStorage(const char *path, u64 base_offset, u64 size, u32 bound_handle)
        : m_is_open(false), m_is_usb(false), m_usb_file(), m_base_offset(base_offset), m_size(size), m_bound_handle(bound_handle) {
        if (usb::IsUsbPath(path)) {
            m_is_usb = true;
            m_usb_file = usb::OpenUsbFileCached(path);
            if (m_usb_file != nullptr) {
                m_is_open = true;
            } else {
                VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage fallo al abrir USB '%s' (off=0x%llX sz=0x%llX)",
                       path ? path : "(null)", static_cast<unsigned long long>(base_offset), static_cast<unsigned long long>(size));
            }
            return;
        }
        const char *sd_path = path;
        if (std::strncmp(sd_path, "sdmc:", 5) == 0) {
            sd_path += 5;
        }
        if (R_SUCCEEDED(mitm::fs::OpenSdFile(&m_file, sd_path, FsOpenMode_Read))) {
            m_is_open = true;
        } else {
            VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage fallo al abrir SD '%s'", sd_path ? sd_path : "(null)");
        }
    }

    VirtualGameCardStorage::~VirtualGameCardStorage() {
        if (m_is_open) {
            if (!m_is_usb) {
                fsFileClose(&m_file);
            } else {
                m_usb_file.reset();
            }
            m_is_open = false;
        }
    }

    Result VirtualGameCardStorage::Read(s64 offset, void *buffer, size_t size) {
        if (m_bound_handle != 0) {
            const u32 cur_h = g_active_vgc_handle.load(std::memory_order_acquire);
            if (cur_h != m_bound_handle) {
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
        }
        R_UNLESS(offset >= 0 && static_cast<u64>(offset) <= m_size && size <= m_size - static_cast<u64>(offset), ams::fs::ResultOutOfRange());
        if (size == 0) R_SUCCEED();
        R_UNLESS(m_is_open, ams::fs::ResultTargetNotFound());

        std::scoped_lock lk(m_io_lock);

        u64 target_offset = m_base_offset + static_cast<u64>(offset);
        if (m_is_usb) {
            R_UNLESS(m_usb_file != nullptr, ams::fs::ResultTargetNotFound());
            size_t read_bytes = 0;
            const Result usb_rc = usb::ReadUsbFile(*m_usb_file, target_offset, buffer, size, std::addressof(read_bytes));
            if (R_FAILED(usb_rc)) {
                VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage::Read USB fallo off=0x%llX sz=%zu rc=0x%X",
                       static_cast<unsigned long long>(target_offset), size, usb_rc.GetValue());
                R_RETURN(usb_rc);
            }
            if (read_bytes < size) {
                std::memset(static_cast<u8 *>(buffer) + read_bytes, 0, size - read_bytes);
            }
            R_SUCCEED();
        }
        u64 read_bytes = 0;
        R_TRY(fsFileRead(&m_file, target_offset, buffer, size, FsReadOption_None, &read_bytes));
        /* Soporte para XCI trimeados: si una lectura toca el relleno final recortado (0x200 B), rellenar con ceros */
        if (read_bytes < size) {
            std::memset(static_cast<u8 *>(buffer) + read_bytes, 0, size - static_cast<size_t>(read_bytes));
        }
        R_SUCCEED();
    }

    Result VirtualGameCardStorage::GetSize(s64 *out_size) {
        *out_size = static_cast<s64>(m_size);
        R_SUCCEED();
    }

    Result VirtualGameCardStorage::Flush() {
        R_SUCCEED();
    }

    Result VirtualGameCardStorage::SetSize(s64 size) {
        AMS_UNUSED(size);
        return ams::fs::ResultUnsupportedOperation();
    }

    Result VirtualGameCardStorage::Write(s64 offset, const void *buffer, size_t size) {
        AMS_UNUSED(offset, buffer, size);
        return ams::fs::ResultUnsupportedOperation();
    }

    Result VirtualGameCardStorage::OperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) {
        AMS_UNUSED(offset, size, src, src_size);
        if (op_id == ams::fs::OperationId::Invalidate) {
            R_SUCCEED();
        }
        if (op_id == ams::fs::OperationId::QueryRange) {
            if (dst != nullptr && dst_size > 0) {
                std::memset(dst, 0, dst_size);
            }
            R_SUCCEED();
        }
        return ams::fs::ResultUnsupportedOperation();
    }

    namespace {

        constinit os::SdkMutex g_device_id_cache_lock;
        constinit bool g_device_id_cache_valid = false;
        constinit u64  g_device_id_cache_sec_off = 0;
        constinit u64  g_device_id_cache_sec_sz  = 0;
        char g_device_id_cache_path[512] = {};
        u8   g_device_id_cache_val[16]   = {};

        /* PackageId plantilla compartido por Super-XCIs fusionados con NSCB (colisiona entre juegos en ns). */
        constexpr u64 NscbTemplatePackageId = 0x66A9C5A9C0F45087ULL;

        void InvalidateDeviceIdCache() {
            std::scoped_lock lk(g_device_id_cache_lock);
            g_device_id_cache_valid   = false;
            g_device_id_cache_sec_off = 0;
            g_device_id_cache_sec_sz  = 0;
            g_device_id_cache_path[0] = '\0';
        }

        u64 Fnv1a64Update(u64 h, const void *data, size_t len) {
            const u8 *p = static_cast<const u8 *>(data);
            for (size_t i = 0; i < len; i++) {
                h ^= static_cast<u64>(p[i]);
                h *= 0x100000001B3ULL;
            }
            return h;
        }

        void ComputeUniqueVgcDeviceId(const MountedState &state, u8 out_id[16]) {
            std::scoped_lock lk(g_device_id_cache_lock);
            if (g_device_id_cache_valid &&
                g_device_id_cache_sec_off == state.secure_offset &&
                g_device_id_cache_sec_sz  == state.secure_size &&
                std::strcmp(g_device_id_cache_path, state.xci_path) == 0) {
                std::memcpy(out_id, g_device_id_cache_val, 16);
                return;
            }

            u8 root_hash[0x20] = {};
            const bool got_hash = ReadCachedXciMetaBytes(state.xci_path, state.secure_offset, 0x140, root_hash, sizeof(root_hash));

            u64 h1 = 0xCBF29CE484222325ULL;
            u64 h2 = 0x84222325CBF29CE4ULL;
            h1 = Fnv1a64Update(h1, state.xci_path, std::strlen(state.xci_path));
            h1 = Fnv1a64Update(h1, std::addressof(state.secure_offset), sizeof(state.secure_offset));
            h1 = Fnv1a64Update(h1, std::addressof(state.secure_size), sizeof(state.secure_size));
            if (got_hash) {
                h1 = Fnv1a64Update(h1, root_hash, 16);
                h2 = Fnv1a64Update(h2, root_hash + 16, 16);
            } else {
                h2 = Fnv1a64Update(h2, state.xci_path, std::strlen(state.xci_path));
            }
            h2 = Fnv1a64Update(h2, std::addressof(h1), sizeof(h1));

            for (int i = 0; i < 8; i++) {
                const u8 b1 = static_cast<u8>((h1 >> (i * 8)) & 0xFFu);
                const u8 b2 = static_cast<u8>((h2 >> (i * 8)) & 0xFFu);
                out_id[i]     = got_hash ? static_cast<u8>(root_hash[i] ^ b1) : b1;
                out_id[8 + i] = got_hash ? static_cast<u8>(root_hash[8 + i] ^ b2) : b2;
            }
            /* Evitar todos ceros o coincidencia accidental con el PackageId plantilla de NSCB */
            u64 lo = 0;
            std::memcpy(std::addressof(lo), out_id, sizeof(lo));
            if (lo == 0 || lo == NscbTemplatePackageId) {
                out_id[0] ^= 0x5Au;
                out_id[7] ^= 0xA5u;
            }

            std::memcpy(g_device_id_cache_val, out_id, 16);
            g_device_id_cache_sec_off = state.secure_offset;
            g_device_id_cache_sec_sz  = state.secure_size;
            std::strncpy(g_device_id_cache_path, state.xci_path, sizeof(g_device_id_cache_path) - 1);
            g_device_id_cache_path[sizeof(g_device_id_cache_path) - 1] = '\0';
            g_device_id_cache_valid = true;
        }

        /* Valida que hay un VGC montado y que handle coincide con el handle activo; si handle es un VGC obsoleto, rechaza con error GameCard. */
        Result ValidateActiveVgcHandle(u32 cmd_id, u32 handle, MountedState *out_state) {
            MountedState state{};
            if (!GetVirtualMountedState(std::addressof(state))) {
                if (IsVgcHandleTag(handle)) {
                    VgcLog("[mitm][WARN] IDeviceOperator %u handle obsoleto (sin VGC montado) got=0x%08X", cmd_id, handle);
                    R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                }
                R_RETURN(sm::mitm::ResultShouldForwardToSession());
            }
            const u32 active_handle = GetActiveVirtualHandle(state);
            if (handle != active_handle) {
                VgcLog("[mitm][WARN] IDeviceOperator %u handle MISMATCH got=0x%08X active=0x%08X", cmd_id, handle, active_handle);
                if (IsVgcHandleTag(handle)) {
                    R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                }
                R_RETURN(sm::mitm::ResultShouldForwardToSession());
            }
            if (out_state) {
                *out_state = state;
            }
            R_SUCCEED();
        }

    }

    Result VirtualDeviceOperator::IsGameCardInserted(ams::sf::Out<bool> out) {
        MountedState state{};
        if (GetVirtualMountedState(std::addressof(state))) {
            const u32 active_handle = GetActiveVirtualHandle(state);
            SyncActiveVirtualHandle(active_handle);
            if (g_last_logged_inserted_key.exchange(active_handle, std::memory_order_acq_rel) != active_handle) {
                VgcLog("[mitm] IDeviceOperator 200 IsGameCardInserted -> true (h=0x%08X)", active_handle);
            }
            *out = true;
            R_SUCCEED();
        }
        if (g_vgc_eject_pending.load(std::memory_order_acquire)) {
            const u32 cnt = g_vgc_eject_ack_count.fetch_add(1);
            if (!g_vgc_eject_ack_written.exchange(true, std::memory_order_acq_rel)) {
                WriteEjectAckFlag();
                g_last_logged_inserted_key.store(0u, std::memory_order_release);
                VgcLog("[mitm] IDeviceOperator 200 IsGameCardInserted -> false (VGC ejected, ACK publicado)");
            } else if (cnt < 2) {
                VgcLog("[mitm] IDeviceOperator 200 IsGameCardInserted -> false (VGC ejected #%u)", cnt + 1);
            }
            *out = false;
            R_SUCCEED();
        }
        R_RETURN(sm::mitm::ResultShouldForwardToSession());
    }

    Result VirtualDeviceOperator::GetGameCardHandle(ams::sf::Out<u32> out) {
        MountedState state{};
        if (!GetVirtualMountedState(std::addressof(state))) {
            if (g_vgc_eject_pending.load()) {
                if (g_last_logged_handle_val.exchange(0u, std::memory_order_acq_rel) != 0u) {
                    VgcLog("[mitm] IDeviceOperator 202 GetGameCardHandle -> card not inserted (VGC ejected)");
                }
                R_THROW(ams::fs::ResultGameCardPreconditionViolation());
            }
            R_RETURN(sm::mitm::ResultShouldForwardToSession());
        }
        const u32 active_handle = GetActiveVirtualHandle(state);
        if (g_last_logged_handle_val.exchange(active_handle, std::memory_order_acq_rel) != active_handle) {
            VgcLog("[mitm] IDeviceOperator 202 GetGameCardHandle -> 0x%08X", active_handle);
        }
        *out = active_handle;
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardUpdatePartitionInfo(ams::sf::Out<GameCardUpdatePartitionInfo> out, u32 handle) {
        R_TRY(ValidateActiveVgcHandle(203, handle, nullptr));
        VgcLog("[mitm] IDeviceOperator 203 GetGameCardUpdatePartitionInfo(handle=0x%08X)", handle);

        /* Informacion sintetica: sin actualizacion de sistema pendiente (CUP del sistema 0x0100000000000816, version 0). */
        GameCardUpdatePartitionInfo info{};
        info.cup_version = 0;
        info.reserved    = 0;
        info.cup_id      = 0x0100000000000816ul;
        *out = info;
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardAttribute(ams::sf::Out<u8> out, u32 handle) {
        R_TRY(ValidateActiveVgcHandle(205, handle, nullptr));
        VgcLog("[mitm] IDeviceOperator 205 GetGameCardAttribute(handle=0x%08X) -> 0", handle);
        *out = 0;
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardDeviceCertificate(ams::sf::OutBuffer out, ams::sf::Out<s64> out_size, u32 handle, s64 size) {
        MountedState state{};
        R_TRY(ValidateActiveVgcHandle(206, handle, std::addressof(state)));
        VgcLog("[mitm] IDeviceOperator 206 GetGameCardDeviceCertificate(handle=0x%08X, size=%lld)", handle, static_cast<long long>(size));

        constexpr size_t CertSize = 0x200;
        const size_t copy_size = std::min<size_t>(CertSize, std::min<size_t>(out.GetSize(), size > 0 ? static_cast<size_t>(size) : 0));
        std::memset(out.GetPointer(), 0, out.GetSize());
        if (copy_size > 0) {
            /* El certificado del XCI esta en 0x7000 (CardHeaderCertificate), servido desde cache RAM. */
            ReadCachedXciMetaBytes(state.xci_path, state.secure_offset, 0x7000, out.GetPointer(), copy_size);
        }
        *out_size = static_cast<s64>(CertSize);
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardAsicInfo(ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size) {
        AMS_UNUSED(in, out_size, in_size);
        R_UNLESS(IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 207 GetGameCardAsicInfo(out_size=%lld)", static_cast<long long>(out_size));
        std::memset(out.GetPointer(), 0, out.GetSize());
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardIdSet(ams::sf::OutBuffer out, s64 size) {
        R_UNLESS(IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 208 GetGameCardIdSet(size=%lld)", static_cast<long long>(size));
        std::memset(out.GetPointer(), 0, out.GetSize());
        const u32 synthetic_ids[3] = { 0xC0000000u, 0x00000001u, 0x00000000u };
        const size_t copy_sz = std::min<size_t>(sizeof(synthetic_ids), out.GetSize());
        std::memcpy(out.GetPointer(), synthetic_ids, copy_sz);
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardImageHash(ams::sf::OutBuffer out, u32 handle, s64 size) {
        MountedState state{};
        R_TRY(ValidateActiveVgcHandle(211, handle, std::addressof(state)));
        VgcLog("[mitm] IDeviceOperator 211 GetGameCardImageHash(handle=0x%08X, size=%lld)", handle, static_cast<long long>(size));

        std::memset(out.GetPointer(), 0, out.GetSize());
        constexpr size_t HashSize = 0x20;
        const size_t copy_size = std::min<size_t>(HashSize, out.GetSize());
        if (copy_size > 0) {
            /* Leer el Root HFS0 SHA-256 hash en 0x140 del XCI (servido desde cache RAM). */
            if (!ReadCachedXciMetaBytes(state.xci_path, state.secure_offset, 0x140, out.GetPointer(), copy_size)) {
                std::memset(out.GetPointer(), 0x56, copy_size);
            }
        }
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardDeviceIdForProdCard(ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size) {
        AMS_UNUSED(in, out_size, in_size);
        MountedState state{};
        R_UNLESS(GetVirtualMountedState(std::addressof(state)), sm::mitm::ResultShouldForwardToSession());

        u8 dev_id[16] = {};
        ComputeUniqueVgcDeviceId(state, dev_id);
        std::memset(out.GetPointer(), 0, out.GetSize());
        const size_t copy_size = std::min<size_t>(sizeof(dev_id), out.GetSize());
        if (copy_size > 0) {
            std::memcpy(out.GetPointer(), dev_id, copy_size);
        }
        VgcLog("[mitm] IDeviceOperator 212 GetGameCardDeviceIdForProdCard(out_size=%lld) -> %016llX%016llX",
               static_cast<long long>(out_size),
               static_cast<unsigned long long>(ReadBe64Bytes(dev_id)),
               static_cast<unsigned long long>(ReadBe64Bytes(dev_id + 8)));
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardErrorReportInfo(ams::sf::Out<ams::fs::GameCardErrorReportInfo> out) {
        R_UNLESS(IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 217 GetGameCardErrorReportInfo");
        std::memset(out.GetPointer(), 0, sizeof(ams::fs::GameCardErrorReportInfo));
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardDeviceId(ams::sf::OutBuffer out, s64 size) {
        MountedState state{};
        R_UNLESS(GetVirtualMountedState(std::addressof(state)), sm::mitm::ResultShouldForwardToSession());

        u8 dev_id[16] = {};
        ComputeUniqueVgcDeviceId(state, dev_id);
        std::memset(out.GetPointer(), 0, out.GetSize());
        const size_t copy_size = std::min<size_t>(sizeof(dev_id), out.GetSize());
        if (copy_size > 0) {
            std::memcpy(out.GetPointer(), dev_id, copy_size);
        }
        VgcLog("[mitm] IDeviceOperator 218 GetGameCardDeviceId(size=%lld) -> %016llX%016llX",
               static_cast<long long>(size),
               static_cast<unsigned long long>(ReadBe64Bytes(dev_id)),
               static_cast<unsigned long long>(ReadBe64Bytes(dev_id + 8)));
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::ChallengeCardExistence(ams::sf::OutBuffer out, ams::sf::InBuffer seed, ams::sf::InBuffer value, u32 handle) {
        AMS_UNUSED(seed, value);
        R_TRY(ValidateActiveVgcHandle(219, handle, nullptr));
        VgcLog("[mitm] IDeviceOperator 219 ChallengeCardExistence(handle=0x%08X)", handle);
        std::memset(out.GetPointer(), 0, out.GetSize());
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardCompatibilityType(ams::sf::Out<u8> out, u32 handle) {
        R_TRY(ValidateActiveVgcHandle(220, handle, nullptr));
        VgcLog("[mitm] IDeviceOperator 220 GetGameCardCompatibilityType(handle=0x%08X) -> 0", handle);
        *out = 0;
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardAsicCertificate(ams::sf::OutBuffer out, s64 size) {
        MountedState state{};
        R_UNLESS(GetVirtualMountedState(std::addressof(state)), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 221 GetGameCardAsicCertificate(size=%lld)", static_cast<long long>(size));
        std::memset(out.GetPointer(), 0, out.GetSize());
        const size_t copy_size = std::min<size_t>(0x200, std::min<size_t>(out.GetSize(), size > 0 ? static_cast<size_t>(size) : 0));
        if (copy_size > 0) {
            ReadCachedXciMetaBytes(state.xci_path, state.secure_offset, 0x7000, out.GetPointer(), copy_size);
        }
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardCardHeader(ams::sf::OutBuffer out, s64 size, u32 handle) {
        MountedState state{};
        R_TRY(ValidateActiveVgcHandle(222, handle, std::addressof(state)));
        std::memset(out.GetPointer(), 0, out.GetSize());
        const size_t copy_size = std::min<size_t>(0x200, std::min<size_t>(out.GetSize(), size > 0 ? static_cast<size_t>(size) : 0));
        if (copy_size > 0) {
            /* GameCardCardHeader (0x600 B): 0x000..0x0FF = Signature (XCI 0x000), 0x100..0x1FF = Header ("HEAD", Flags@0x10F, Flags2@0x11D), 0x200..0x5FF = NewCardHeaderCertArea (0x00) */
            ReadCachedXciMetaBytes(state.xci_path, state.secure_offset, 0x0, out.GetPointer(), copy_size);
        }
        u8 *hdr_bytes = reinterpret_cast<u8 *>(out.GetPointer());
        u64 pkg_id = 0;
        if (copy_size >= 0x118) {
            std::memcpy(std::addressof(pkg_id), hdr_bytes + 0x110, sizeof(pkg_id));
            /* Si el XCI usa el PackageId plantilla repetido de NSCB (o 0), sintetizar PackageId unico desde RootHfs0Hash */
            if (pkg_id == 0 || pkg_id == NscbTemplatePackageId) {
                u8 dev_id[16] = {};
                ComputeUniqueVgcDeviceId(state, dev_id);
                std::memcpy(hdr_bytes + 0x110, dev_id, 8);
                std::memcpy(std::addressof(pkg_id), hdr_bytes + 0x110, sizeof(pkg_id));
            }
        }
        const u8 rom_sz = (out.GetSize() > 0x10D) ? hdr_bytes[0x10D] : 0xFF;
        const u8 flags1 = (out.GetSize() > 0x10F) ? hdr_bytes[0x10F] : 0xFF;
        const u8 flags2 = (out.GetSize() > 0x11D) ? hdr_bytes[0x11D] : 0xFF;
        VgcLog("[mitm] IDeviceOperator 222 GetGameCardCardHeader(handle=0x%08X, size=%lld) -> rom=0x%02X flags=0x%02X flags2=0x%02X pkg=0x%016llX",
               handle, static_cast<long long>(size), static_cast<unsigned>(rom_sz),
               static_cast<unsigned>(flags1), static_cast<unsigned>(flags2),
               static_cast<unsigned long long>(pkg_id));
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::SetGameCardSessionCreationDelay(bool a, bool b, u32 delay) {
        R_UNLESS(IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 223 SetGameCardSessionCreationDelay(a=%d, b=%d, delay=%u) -> OK", a ? 1 : 0, b ? 1 : 0, delay);
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::GetGameCardApplicationIdList(ams::sf::Out<u16> out_count, ams::sf::OutBuffer out, s64 size, u32 handle) {
        MountedState state{};
        R_TRY(ValidateActiveVgcHandle(224, handle, std::addressof(state)));
        std::memset(out.GetPointer(), 0, out.GetSize());

        u64 app_ids[16] = {};
        u16 app_cnt = 0;
        {
            std::scoped_lock lk(g_nca_index_lock);
            EnsureMountedXciNcaIndexLocked(state);
            if (g_nca_index_valid) {
                for (const auto &e : g_nca_index_entries) {
                    if (e.program_id >= 0x0100000000010000ULL && (e.program_id & 0xFFFULL) == 0ULL &&
                        (e.content_type == static_cast<u8>(fssystem::NcaHeader::ContentType::Program) ||
                         e.content_type == static_cast<u8>(fssystem::NcaHeader::ContentType::Meta))) {
                        bool dup = false;
                        for (u16 k = 0; k < app_cnt; k++) {
                            if (app_ids[k] == e.program_id) { dup = true; break; }
                        }
                        if (!dup && app_cnt < 16) {
                            app_ids[app_cnt++] = e.program_id;
                        }
                    }
                }
            }
        }

        const size_t cap = std::min<size_t>(out.GetSize(), size > 0 ? static_cast<size_t>(size) : 0) / sizeof(u64);
        const u16 to_copy = static_cast<u16>(std::min<size_t>(app_cnt, cap));
        if (to_copy > 0) {
            std::memcpy(out.GetPointer(), app_ids, to_copy * sizeof(u64));
        }
        *out_count = to_copy;
        VgcLog("[mitm] IDeviceOperator 224 GetGameCardApplicationIdList(handle=0x%08X, size=%lld) -> count=%u first=0x%016llX",
               handle, static_cast<long long>(size), static_cast<unsigned>(to_copy),
               static_cast<unsigned long long>(to_copy > 0 ? app_ids[0] : 0ULL));
        R_SUCCEED();
    }

    Result VirtualDeviceOperator::RegisterGameCardConfigurationData(ams::sf::InBuffer in, s64 size) {
        AMS_UNUSED(in);
        R_UNLESS(IsVirtualGameCardMounted(), sm::mitm::ResultShouldForwardToSession());
        VgcLog("[mitm] IDeviceOperator 225 RegisterGameCardConfigurationData(size=%lld) -> OK", static_cast<long long>(size));
        R_SUCCEED();
    }

    /* ------------------------------------------------------------------ */
    /* Notificador de eventos GameCard (fsp-srv cmd 501) por software     */
    /* ------------------------------------------------------------------ */
    namespace {

        constexpr size_t MaxEventNotifiers = 8;
        constinit os::SdkMutex g_notifier_lock;
        VirtualGameCardEventNotifier *g_notifiers[MaxEventNotifiers] = {};
        bool g_watcher_started = false;
        os::ThreadType g_watcher_thread;
        alignas(os::ThreadStackAlignment) u8 g_watcher_stack[8_KB];
        os::Event g_vgc_reload_event(os::EventClearMode_AutoClear);
        constinit std::atomic<u32> g_vgc_burst_ticks{0};

    }

    void NotifyVgcStateChanged() {
        g_vgc_burst_ticks.store(80u, std::memory_order_release);
        g_vgc_reload_event.Signal();
    }

    namespace {

        struct ShouldMitmEntry {
            u64 program_id;
            u8  allowed;
        };
        constexpr size_t MaxShouldMitmLog = 64;
        constinit os::SdkMutex g_should_mitm_lock;
        ShouldMitmEntry g_should_mitm_log[MaxShouldMitmLog] = {};
        size_t g_should_mitm_count = 0;
        bool g_should_mitm_dumped  = false;

        size_t SignalAllNotifiersAndDrainReal() {
            size_t signaled = 0;
            std::scoped_lock lk(g_notifier_lock);
            for (size_t i = 0; i < MaxEventNotifiers; i++) {
                if (g_notifiers[i] != nullptr) {
                    g_notifiers[i]->DrainRealEvent();
                    g_notifiers[i]->SignalVirtualEvent();
                    signaled++;
                }
            }
            return signaled;
        }

        void VgcEventWatcherThreadFunc(void *) {
            bool prev_mounted = false;
            u32  prev_handle  = 0;
            u64  prev_sec_off = 0;
            char prev_path[512] = {};

            /* Inicializar cache RAM de MountedState en estado vacio para evitar lecturas SD repetitivas. */
            UpdateMountedStateCache(false, nullptr);

            while (true) {
                /* Espera dirigida por evento (@VgcPoke:/) con respaldo lento de 1000 ms en reposo,
                 * manteniendo 25 ms unicamente durante expulsion activa o ventana de rafaga tras un cambio VGC. */
                const bool fast_poll = g_vgc_eject_pending.load(std::memory_order_acquire) ||
                                       (g_vgc_burst_ticks.load(std::memory_order_acquire) > 0);
                const bool poked = g_vgc_reload_event.TimedWait(
                    fast_poll ? TimeSpan::FromMilliSeconds(25) : TimeSpan::FromMilliSeconds(1000));
                if (poked) {
                    g_vgc_burst_ticks.store(60u, std::memory_order_release); /* ~1.5 s de seguimiento rapido */
                } else {
                    if (sdmon::IsHomePriorityActive()) {
                        /* Evitar lecturas SD de /atmosphere/vgc_mounted.bin mientras QLaunchMod arranca en HOME.
                         * Si la ventana HOME queda atascada >= 1500 ms sin @SdMon:home_exit, volcar 1 sola vez
                         * un diagnostico forense [ERR] con FsWriteOption_Flush a vgc_debug.log. */
                        sdmon::PollHomePriorityStallDiag();
                        os::SleepThread(TimeSpan::FromMilliSeconds(50));
                        continue;
                    }
                    u32 bt = g_vgc_burst_ticks.load(std::memory_order_relaxed);
                    if (bt > 0) g_vgc_burst_ticks.store(bt - 1u, std::memory_order_relaxed);
                }

                MountedState st{};
                const bool cur_mounted = ReadVirtualMountedStateFromSd(std::addressof(st));
                const u32  cur_handle  = cur_mounted ? GetActiveVirtualHandle(st) : 0;
                bool changed = false;

                if (cur_mounted != prev_mounted) {
                    changed = true;
                } else if (cur_mounted && (cur_handle != prev_handle || st.secure_offset != prev_sec_off || std::strncmp(st.xci_path, prev_path, sizeof(prev_path)) != 0)) {
                    changed = true;
                }

                if (changed) {
                    const bool was_mounted = prev_mounted;
                    const u32  old_handle  = prev_handle;
                    prev_mounted = cur_mounted;
                    prev_handle  = cur_handle;
                    prev_sec_off = cur_mounted ? st.secure_offset : 0;

                    /* Invalidar siempre indice NCA, cache HFS0/cabecera, TitleKeys, DeviceId y dedup de logs en cualquier transicion */
                    {
                        std::scoped_lock nlk(g_nca_index_lock);
                        g_nca_index_valid = false;
                        g_nca_index_handle = 0;
                        g_nca_index_entries.clear();
                        g_nca_index_xci_path[0] = '\0';
                    }
                    InvalidateXciMetaCache();
                    ClearTitleKeyCache();
                    InvalidateDeviceIdCache();
                    ResetDeviceOpLogDedup();

                    if (cur_mounted && was_mounted) {
                        /* Swap directo sin borrado intermedio: ejecutar Fase 1 (expulsion) y esperar cierre NCM antes de Fase 2 (montaje). */
                        UpdateMountedStateCache(false, nullptr);
                        RemoveEjectAckFlag();
                        g_ejecting_vgc_handle.store(old_handle, std::memory_order_release);
                        g_active_vgc_handle.store(0, std::memory_order_release);
                        g_vgc_eject_ack_written.store(false, std::memory_order_release);
                        g_vgc_eject_ack_count.store(0, std::memory_order_release);
                        g_vgc_eject_ticks.store(0, std::memory_order_release);
                        g_vgc_eject_pending.store(true, std::memory_order_release);

                        const size_t n1 = SignalAllNotifiersAndDrainReal();
                        VgcLog("[mitm] GameCardDetectionEventNotifier: swap directo Fase 1 expulsion (old_h=0x%08X, notifiers=%zu)", old_handle, n1);
                        for (int w = 0; w < 50 && !g_vgc_eject_ack_written.load(std::memory_order_acquire); w++) {
                            os::SleepThread(TimeSpan::FromMilliSeconds(25));
                        }
                        os::SleepThread(TimeSpan::FromMilliSeconds(150));
                    }

                    if (cur_mounted) {
                        std::strncpy(prev_path, st.xci_path, sizeof(prev_path) - 1);
                        prev_path[sizeof(prev_path) - 1] = '\0';
                        g_vgc_eject_pending.store(false, std::memory_order_release);
                        g_ejecting_vgc_handle.store(0, std::memory_order_release);
                        g_vgc_eject_ack_written.store(false, std::memory_order_release);
                        g_vgc_eject_ack_count.store(0, std::memory_order_release);
                        g_vgc_eject_ticks.store(0, std::memory_order_release);
                        RemoveEjectAckFlag();
                        UpdateMountedStateCache(true, std::addressof(st));
                        g_active_vgc_handle.store(cur_handle, std::memory_order_release);
                    } else {
                        prev_path[0] = '\0';
                        UpdateMountedStateCache(false, nullptr);
                        g_active_vgc_handle.store(0, std::memory_order_release);
                        if (was_mounted) {
                            RemoveEjectAckFlag();
                            g_ejecting_vgc_handle.store(old_handle, std::memory_order_release);
                            g_vgc_eject_ack_written.store(false, std::memory_order_release);
                            g_vgc_eject_ack_count.store(0, std::memory_order_release);
                            g_vgc_eject_ticks.store(0, std::memory_order_release);
                            g_vgc_eject_pending.store(true, std::memory_order_release);
                        }
                    }

                    const size_t n_sig = SignalAllNotifiersAndDrainReal();
                    VgcLog("[mitm] GameCardDetectionEventNotifier: cambio detectado (mounted=%d, h=0x%08X, notifiers=%zu, xci='%s') -> senalizando ns/ncm",
                           cur_mounted ? 1 : 0, cur_handle, n_sig, cur_mounted ? prev_path : "(vacio)");
                    if (cur_mounted) {
                        DumpShouldMitmQueries();
                    }
                    g_vgc_burst_ticks.store(80u, std::memory_order_release);
                    continue;
                } else if (!cur_mounted && g_vgc_eject_pending.load(std::memory_order_acquire)) {
                    /* Expirar ventana de expulsion tras 6 s (240 x 25 ms) para permitir cartuchos fisicos reales cuando no hay VGC */
                    if (g_vgc_eject_ticks.fetch_add(1) >= 240u) {
                        g_vgc_eject_pending.store(false, std::memory_order_release);
                        g_ejecting_vgc_handle.store(0, std::memory_order_release);
                        g_vgc_eject_ack_written.store(false, std::memory_order_release);
                        RemoveEjectAckFlag();
                    }
                }

                const bool suppress_real_hw = cur_mounted || g_vgc_eject_pending.load(std::memory_order_acquire);
                std::scoped_lock lk(g_notifier_lock);
                for (size_t i = 0; i < MaxEventNotifiers; i++) {
                    if (g_notifiers[i] != nullptr) {
                        if (suppress_real_hw) {
                            /* Nunca inyectar eventos hardware de ranura vacia (Lotus) durante montaje o expulsion VGC */
                            g_notifiers[i]->DrainRealEvent();
                        } else {
                            g_notifiers[i]->PollRealEvent();
                        }
                    }
                }
            }
        }

        void RegisterEventNotifier(VirtualGameCardEventNotifier *n) {
            std::scoped_lock lk(g_notifier_lock);
            for (size_t i = 0; i < MaxEventNotifiers; i++) {
                if (g_notifiers[i] == nullptr) {
                    g_notifiers[i] = n;
                    break;
                }
            }
            if (!g_watcher_started) {
                if (R_SUCCEEDED(os::CreateThread(std::addressof(g_watcher_thread), VgcEventWatcherThreadFunc, nullptr, g_watcher_stack, sizeof(g_watcher_stack), os::DefaultThreadPriority))) {
                    os::SetThreadNamePointer(std::addressof(g_watcher_thread), "ams.mitm.vgc_ev");
                    os::StartThread(std::addressof(g_watcher_thread));
                    g_watcher_started = true;
                }
            }
        }

        void UnregisterEventNotifier(VirtualGameCardEventNotifier *n) {
            std::scoped_lock lk(g_notifier_lock);
            for (size_t i = 0; i < MaxEventNotifiers; i++) {
                if (g_notifiers[i] == n) {
                    g_notifiers[i] = nullptr;
                    break;
                }
            }
        }

    }

    VirtualGameCardEventNotifier::VirtualGameCardEventNotifier(FsEventNotifier forward_notifier)
        : m_forward_notifier(forward_notifier), m_real_event{}, m_has_real_event(false), m_event(os::EventClearMode_AutoClear, true) {
        if (R_SUCCEEDED(fsEventNotifierGetEventHandle(std::addressof(m_forward_notifier), std::addressof(m_real_event), true))) {
            m_has_real_event = true;
        }
        RegisterEventNotifier(this);
    }

    VirtualGameCardEventNotifier::~VirtualGameCardEventNotifier() {
        UnregisterEventNotifier(this);
        if (m_has_real_event) {
            eventClose(std::addressof(m_real_event));
            m_has_real_event = false;
        }
        fsEventNotifierClose(std::addressof(m_forward_notifier));
    }

    Result VirtualGameCardEventNotifier::GetEventHandle(ams::sf::OutCopyHandle out) {
        VgcLog("[mitm] IEventNotifier 0 GetEventHandle (GameCardDetection) -> SystemEvent virtual");
        out.SetValue(m_event.GetReadableHandle(), false);
        R_SUCCEED();
    }

    void VirtualGameCardEventNotifier::SignalVirtualEvent() {
        m_event.Signal();
    }

    void VirtualGameCardEventNotifier::PollRealEvent() {
        if (m_has_real_event && R_SUCCEEDED(eventWait(std::addressof(m_real_event), 0))) {
            m_event.Signal();
        }
    }

    void VirtualGameCardEventNotifier::DrainRealEvent() {
        if (m_has_real_event && R_SUCCEEDED(eventWait(std::addressof(m_real_event), 0))) {
            /* Evento fisico consumido y descartado mientras VGC controla la ranura virtual */
        }
    }

    void RecordShouldMitmQuery(u64 program_id, bool allowed) {
        std::scoped_lock lk(g_should_mitm_lock);
        for (size_t i = 0; i < g_should_mitm_count; i++) {
            if (g_should_mitm_log[i].program_id == program_id && g_should_mitm_log[i].allowed == (allowed ? 1 : 0)) {
                return;
            }
        }
        if (g_should_mitm_count < MaxShouldMitmLog) {
            g_should_mitm_log[g_should_mitm_count++] = { program_id, static_cast<u8>(allowed ? 1 : 0) };
        }
    }

    void DumpShouldMitmQueries() {
        std::scoped_lock lk(g_should_mitm_lock);
        if (g_should_mitm_dumped) {
            return;
        }
        g_should_mitm_dumped = true;
        size_t allowed_cnt = 0;
        for (size_t i = 0; i < g_should_mitm_count; i++) {
            if (g_should_mitm_log[i].allowed) {
                allowed_cnt++;
            }
        }
        VgcLog("[mitm][DIAG] ShouldMitm registrados: %zu (allow=%zu)", g_should_mitm_count, allowed_cnt);
    }

}

namespace ams::sf::cmif {

    void VgcOnUnhandledMitmCommand(u32 interface_id_for_debug, u32 cmd_id) {
        if (interface_id_for_debug != 0x56474300u && interface_id_for_debug != 0x7DF34ED2u) {
            return;
        }
        if (!ams::mitm::fs::vgc::IsVgcVerboseLogEnabled()) {
            return;
        }
        /* Evitar recursion al abrir /atmosphere/vgc_mounted.bin desde ams_mitm y filtrar ruido comun */
        if (interface_id_for_debug == 0x7DF34ED2u) {
            if (cmd_id == 1 || cmd_id == 18 || cmd_id == 51 || cmd_id == 52 || cmd_id == 53 ||
                cmd_id == 1004 || cmd_id == 1005 || cmd_id == 1006 || cmd_id == 1016 || cmd_id == 1017) {
                return;
            }
        }
        if (!ams::mitm::fs::vgc::IsVirtualGameCardActiveFast() && !ams::mitm::fs::vgc::IsVgcEjectPending()) {
            return;
        }
        ams::mitm::fs::vgc::VgcLog("[mitm][TRACE] %s UNHANDLED cmd_id=%u",
                                   interface_id_for_debug == 0x56474300u ? "IDeviceOperator" : "fsp-srv",
                                   cmd_id);
    }

}
