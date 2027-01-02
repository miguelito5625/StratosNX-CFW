#include "fsmitm_vgc.hpp"
#include "fsmitm_sdmon.hpp"
#include "../amsmitm_fs_utils.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdarg>

namespace ams::mitm::fs::vgc {

    /* ------------------------------------------------------------------ */
    /* Lector unificado de SD con soporte para archivo unico, splits      */
    /* FAT32 (.xc0/.xc1 insensible a mayusculas) y carpetas Archive 00/01 */
    /* ------------------------------------------------------------------ */
    struct SplitSdFileImpl {
        static constexpr size_t MaxParts = 16;
        struct Part {
            char sd_path[544];
            u64  size;
            u64  cum_off;
        };

        os::SdkMutex m_lock;
        std::vector<Part> m_parts;
        u64    m_total_size      = 0;
        bool   m_is_split        = false;
        FsFile m_cur_file{};
        int    m_cur_idx         = -1;
        bool   m_has_cur         = false;

        ~SplitSdFileImpl() {
            CloseCurrentLocked();
        }

        void CloseCurrentLocked() {
            if (m_has_cur) {
                fsFileClose(std::addressof(m_cur_file));
                m_has_cur = false;
                m_cur_idx = -1;
            }
        }

        static const char *StripSdmc(const char *path) {
            if (!path) return "";
            if (std::strncmp(path, "sdmc:", 5) == 0) return path + 5;
            return path;
        }

        static bool EndsWithCI(const char *s, const char *suffix) {
            if (!s || !suffix) return false;
            const size_t sl = std::strlen(s);
            const size_t fl = std::strlen(suffix);
            if (sl < fl) return false;
            for (size_t i = 0; i < fl; i++) {
                if (std::tolower(static_cast<unsigned char>(s[sl - fl + i])) !=
                    std::tolower(static_cast<unsigned char>(suffix[i]))) {
                    return false;
                }
            }
            return true;
        }

        static bool ProbeSdFileSize(const char *sd_path, u64 *out_size) {
            FsFile f{};
            if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(f), sd_path, FsOpenMode_Read))) {
                return false;
            }
            s64 sz = 0;
            const Result rc = fsFileGetSize(std::addressof(f), std::addressof(sz));
            fsFileClose(std::addressof(f));
            if (R_SUCCEEDED(rc) && sz >= 0) {
                if (out_size) *out_size = static_cast<u64>(sz);
                return true;
            }
            return false;
        }

        static bool ProbeSplitPartCI(const char *prefix, size_t idx, char *out_path, size_t out_sz, u64 *out_size) {
            std::snprintf(out_path, out_sz, "%s.xc%zu", prefix, idx);
            if (ProbeSdFileSize(out_path, out_size)) return true;
            std::snprintf(out_path, out_sz, "%s.XC%zu", prefix, idx);
            if (ProbeSdFileSize(out_path, out_size)) return true;
            return false;
        }

        bool Open(const char *raw_path) {
            std::scoped_lock lk(m_lock);
            CloseCurrentLocked();
            m_parts.clear();
            m_total_size = 0;
            m_is_split   = false;
            if (!raw_path || raw_path[0] == '\0') return false;

            char base[520] = {};
            std::strncpy(base, StripSdmc(raw_path), sizeof(base) - 1);
            size_t blen = std::strlen(base);
            while (blen > 1 && base[blen - 1] == '/') {
                base[--blen] = '\0';
            }

            /* 1. Carpeta split con bit Archive (ej. /games/Juego.xci/00, 01, ... o NCA split en /Nintendo/Contents/registered) */
            char test_path[544] = {};
            u64 part0_sz = 0;
            std::snprintf(test_path, sizeof(test_path), "%s/00", base);
            if (ProbeSdFileSize(test_path, std::addressof(part0_sz)) && part0_sz > 0) {
                m_is_split = true;
                u64 cum = 0;
                for (size_t i = 0; i < MaxParts; i++) {
                    u64 psz = 0;
                    std::snprintf(test_path, sizeof(test_path), "%s/%02zu", base, i);
                    if (!ProbeSdFileSize(test_path, std::addressof(psz)) || psz == 0) break;
                    if (cum > UINT64_MAX - psz) return false;
                    Part p{};
                    std::strncpy(p.sd_path, test_path, sizeof(p.sd_path) - 1);
                    p.sd_path[sizeof(p.sd_path) - 1] = '\0';
                    p.size    = psz;
                    p.cum_off = cum;
                    m_parts.push_back(p);
                    cum += psz;
                }
                m_total_size = cum;
                return !m_parts.empty();
            }

            /* 2. Splits FAT32 .xc0/.xc1... (insensible a mayusculas) */
            bool want_xc_split = false;
            char prefix[520] = {};
            if (blen > 4 && EndsWithCI(base, ".xc0")) {
                want_xc_split = true;
                std::snprintf(prefix, sizeof(prefix), "%.*s", static_cast<int>(blen - 4), base);
            } else if (blen > 4 && EndsWithCI(base, ".xci")) {
                std::snprintf(prefix, sizeof(prefix), "%.*s", static_cast<int>(blen - 4), base);
                if (ProbeSplitPartCI(prefix, 0, test_path, sizeof(test_path), nullptr)) {
                    want_xc_split = true;
                }
            }

            if (want_xc_split) {
                m_is_split = true;
                u64 cum = 0;
                for (size_t i = 0; i < MaxParts; i++) {
                    u64 psz = 0;
                    if (!ProbeSplitPartCI(prefix, i, test_path, sizeof(test_path), std::addressof(psz)) || psz == 0) break;
                    if (cum > UINT64_MAX - psz) return false;
                    Part p{};
                    std::strncpy(p.sd_path, test_path, sizeof(p.sd_path) - 1);
                    p.sd_path[sizeof(p.sd_path) - 1] = '\0';
                    p.size    = psz;
                    p.cum_off = cum;
                    m_parts.push_back(p);
                    cum += psz;
                }
                m_total_size = cum;
                return !m_parts.empty();
            }

            /* 3. Archivo unico en microSD */
            FsFile f{};
            if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(f), base, FsOpenMode_Read))) {
                return false;
            }
            s64 sz = 0;
            if (R_FAILED(fsFileGetSize(std::addressof(f), std::addressof(sz))) || sz < 0) {
                fsFileClose(std::addressof(f));
                return false;
            }
            Part p{};
            std::strncpy(p.sd_path, base, sizeof(p.sd_path) - 1);
            p.sd_path[sizeof(p.sd_path) - 1] = '\0';
            p.size    = static_cast<u64>(sz);
            p.cum_off = 0;
            m_parts.push_back(p);
            m_total_size = static_cast<u64>(sz);
            m_cur_file   = f;
            m_cur_idx    = 0;
            m_has_cur    = true;
            return true;
        }

        bool EnsurePartOpenLocked(int idx) {
            if (idx < 0 || static_cast<size_t>(idx) >= m_parts.size()) return false;
            if (m_has_cur && m_cur_idx == idx) return true;
            CloseCurrentLocked();
            if (R_FAILED(mitm::fs::OpenSdFile(std::addressof(m_cur_file), m_parts[idx].sd_path, FsOpenMode_Read))) {
                return false;
            }
            m_cur_idx = idx;
            m_has_cur = true;
            return true;
        }

        Result Read(u64 offset, void *dst, size_t size, size_t *out_read) {
            if (out_read) *out_read = 0;
            if (size == 0) R_SUCCEED();
            std::scoped_lock lk(m_lock);
            if (m_parts.empty()) R_THROW(ams::fs::ResultTargetNotFound());
            if (offset >= m_total_size) R_SUCCEED();

            const size_t avail_total = static_cast<size_t>(std::min<u64>(size, m_total_size - offset));
            u8 *out = static_cast<u8 *>(dst);
            u64 cur = offset;
            size_t rem = avail_total;
            size_t total_got = 0;

            while (rem > 0) {
                int pidx = -1;
                for (size_t i = 0; i < m_parts.size(); i++) {
                    if (cur >= m_parts[i].cum_off && cur < m_parts[i].cum_off + m_parts[i].size) {
                        pidx = static_cast<int>(i);
                        break;
                    }
                }
                if (pidx < 0) break;
                if (!EnsurePartOpenLocked(pidx)) R_THROW(ams::fs::ResultTargetNotFound());

                const u64 in_off = cur - m_parts[pidx].cum_off;
                const u64 in_avail = m_parts[pidx].size - in_off;
                const size_t chunk = static_cast<size_t>(std::min<u64>(rem, in_avail));
                u64 got = 0;
                R_TRY(fsFileRead(std::addressof(m_cur_file), static_cast<s64>(in_off), out, chunk, FsReadOption_None, std::addressof(got)));
                total_got += static_cast<size_t>(got);
                cur       += got;
                out       += got;
                rem       -= static_cast<size_t>(got);
                if (got < chunk) break;
            }
            if (out_read) *out_read = total_got;
            R_SUCCEED();
        }
    };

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
            u64  xci_base_offset; /* 0 (HEAD en 0x100) o 0x1000 (Key Area, HEAD en 0x1100) */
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

        void InvalidateXciMetaCache() {
            std::scoped_lock lk(g_xci_meta_lock);
            g_xci_meta.valid            = false;
            g_xci_meta.xci_path[0]      = '\0';
            g_xci_meta.xci_base_offset  = 0;
            g_xci_meta.secure_offset    = 0;
            g_xci_meta.has_header       = false;
            g_xci_meta.has_cert         = false;
            g_xci_meta.has_root_parts   = false;
            g_xci_meta.root_part_count  = 0;
            g_xci_meta.has_secure_files = false;
            g_xci_meta.secure_files.clear();
        }

        /* Pobla en RAM cabecera XCI (0x200), certificado (0x7000), particiones Root HFS0 y tabla Secure HFS0
         * soportando archivo unico, splits FAT32 (.xc0/.xc1), carpetas Archive (00/01), Key Area 0x1000 y USB. */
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
            g_xci_meta.xci_base_offset  = 0;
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
            SplitSdFileImpl sd_split;
            u64 total_xci_sz = 0;

            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(xci_path);
                if (usb_file == nullptr) {
                    return;
                }
                total_xci_sz = usb_file->file_size;
            } else {
                if (!sd_split.Open(xci_path)) {
                    return;
                }
                total_xci_sz = sd_split.m_total_size;
            }

            auto read_at = [&](u64 off, void *dst, size_t sz) -> bool {
                if (sz == 0) return true;
                if (is_usb) {
                    size_t got = 0;
                    return R_SUCCEEDED(usb::ReadUsbFile(*usb_file, off, dst, sz, std::addressof(got))) && got == sz;
                }
                size_t got = 0;
                return R_SUCCEEDED(sd_split.Read(off, dst, sz, std::addressof(got))) && got == sz;
            };

            /* 1. Cabecera XCI 0x000..0x200 (o 0x1000..0x1200 si lleva Key Area) y certificado (+0x7000) */
            if (read_at(0, g_xci_meta.header_0x200, sizeof(g_xci_meta.header_0x200))) {
                if (std::memcmp(g_xci_meta.header_0x200 + 0x100, "HEAD", 4) == 0) {
                    g_xci_meta.has_header = true;
                    g_xci_meta.xci_base_offset = 0;
                } else if (total_xci_sz >= 0x1200) {
                    u8 ka_hdr[0x200] = {};
                    if (read_at(0x1000, ka_hdr, sizeof(ka_hdr)) && std::memcmp(ka_hdr + 0x100, "HEAD", 4) == 0) {
                        std::memcpy(g_xci_meta.header_0x200, ka_hdr, sizeof(ka_hdr));
                        g_xci_meta.has_header = true;
                        g_xci_meta.xci_base_offset = 0x1000;
                    }
                }
            }
            if (read_at(g_xci_meta.xci_base_offset + 0x7000, g_xci_meta.cert_0x200, sizeof(g_xci_meta.cert_0x200))) {
                g_xci_meta.has_cert = true;
            }

            /* 2. Tabla Root HFS0 (update/normal/secure/logo), limites alineados con vgc_core.c */
            u64 root_offset = g_xci_meta.xci_base_offset + 0xF000;
            if (g_xci_meta.has_header) {
                u64 hdr_root = 0;
                std::memcpy(std::addressof(hdr_root), g_xci_meta.header_0x200 + 0x130, sizeof(hdr_root));
                if (hdr_root >= 0x200 && hdr_root <= total_xci_sz - g_xci_meta.xci_base_offset) {
                    root_offset = g_xci_meta.xci_base_offset + hdr_root;
                }
            }

            Hfs0HeaderRaw root_hdr{};
            bool root_ok = read_at(root_offset, std::addressof(root_hdr), sizeof(root_hdr)) && root_hdr.magic == 0x30534648u;
            if (!root_ok && root_offset != g_xci_meta.xci_base_offset + 0x10000) {
                root_offset = g_xci_meta.xci_base_offset + 0x10000;
                root_ok = read_at(root_offset, std::addressof(root_hdr), sizeof(root_hdr)) && root_hdr.magic == 0x30534648u;
            }
            if (root_ok && root_hdr.file_count > 0 && root_hdr.file_count <= 8 && root_hdr.string_table_size > 0 && root_hdr.string_table_size <= 0x400) {
                const size_t meta_sz = sizeof(Hfs0HeaderRaw) + root_hdr.file_count * sizeof(Hfs0EntryRaw) + root_hdr.string_table_size;
                std::vector<u8> root_buf(meta_sz + 1, 0);
                if (read_at(root_offset, root_buf.data(), meta_sz)) {
                    const auto *entries = reinterpret_cast<const Hfs0EntryRaw *>(root_buf.data() + sizeof(Hfs0HeaderRaw));
                    const char *strtab  = reinterpret_cast<const char *>(root_buf.data() + sizeof(Hfs0HeaderRaw) + root_hdr.file_count * sizeof(Hfs0EntryRaw));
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
        SplitSdFileImpl sd_split;
        if (!sd_split.Open(xci_path)) {
            return false;
        }
        size_t got = 0;
        const Result rc = sd_split.Read(offset, dst, size, std::addressof(got));
        return R_SUCCEEDED(rc) && got == size;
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

        /* Respaldo para particiones no-secure (update/normal/logo): lectura contigua con soporte splits/USB */
        const bool is_usb = usb::IsUsbPath(xci_path);
        std::shared_ptr<const usb::UsbOpenFile> usb_file;
        SplitSdFileImpl sd_split;
        if (is_usb) {
            usb_file = usb::OpenUsbFileCached(xci_path);
            if (usb_file == nullptr) return false;
        } else {
            if (!sd_split.Open(xci_path)) return false;
        }

        auto read_at = [&](u64 off, void *dst, size_t sz) -> bool {
            if (is_usb) {
                size_t got = 0;
                return R_SUCCEEDED(usb::ReadUsbFile(*usb_file, off, dst, sz, std::addressof(got))) && got == sz;
            }
            size_t got = 0;
            return R_SUCCEEDED(sd_split.Read(off, dst, sz, std::addressof(got))) && got == sz;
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
        return found;
    }

    /* ------------------------------------------------------------------ */
    /* Sistema de archivos HFS0 tolerante para OpenGameCardFileSystem     */
    /* (sin rechazar hashes HFS0 modificados y soportando splits/trim).   */
    /* ------------------------------------------------------------------ */
    namespace {

        struct VgcHfs0Entry {
            char name[256];
            u64  offset;
            u64  size;
        };

        class VgcHfs0File final : public ams::fs::fsa::IFile {
            private:
                std::shared_ptr<ams::fs::IStorage> m_storage;
                u64 m_offset;
                u64 m_size;
            public:
                VgcHfs0File(std::shared_ptr<ams::fs::IStorage> st, u64 offset, u64 size)
                    : m_storage(std::move(st)), m_offset(offset), m_size(size) {}
                virtual ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return ams::sf::cmif::InvalidDomainObjectId;
                }
            private:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &option) override {
                    AMS_UNUSED(option);
                    R_UNLESS(out != nullptr, ams::fs::ResultNullptrArgument());
                    R_UNLESS(offset >= 0, ams::fs::ResultInvalidOffset());
                    if (size == 0 || static_cast<u64>(offset) >= m_size) {
                        *out = 0;
                        R_SUCCEED();
                    }
                    const size_t to_read = static_cast<size_t>(std::min<u64>(size, m_size - static_cast<u64>(offset)));
                    R_TRY(m_storage->Read(static_cast<s64>(m_offset + static_cast<u64>(offset)), buffer, to_read));
                    *out = to_read;
                    R_SUCCEED();
                }
                virtual Result DoGetSize(s64 *out) override {
                    *out = static_cast<s64>(m_size);
                    R_SUCCEED();
                }
                virtual Result DoFlush() override { R_SUCCEED(); }
                virtual Result DoWrite(s64, const void *, size_t, const ams::fs::WriteOption &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoSetSize(s64) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoOperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    R_RETURN(m_storage->OperateRange(dst, dst_size, op_id, static_cast<s64>(m_offset) + offset, size, src, src_size));
                }
        };

        class VgcHfs0Directory final : public ams::fs::fsa::IDirectory {
            private:
                std::shared_ptr<const std::vector<VgcHfs0Entry>> m_entries;
                ams::fs::OpenDirectoryMode m_mode;
                size_t m_cursor;
            public:
                VgcHfs0Directory(std::shared_ptr<const std::vector<VgcHfs0Entry>> entries, ams::fs::OpenDirectoryMode mode)
                    : m_entries(std::move(entries)), m_mode(mode), m_cursor(0) {}
                virtual ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return ams::sf::cmif::InvalidDomainObjectId;
                }
            private:
                virtual Result DoRead(s64 *out_count, ams::fs::DirectoryEntry *out_entries, s64 max_entries) override {
                    R_UNLESS(out_count != nullptr, ams::fs::ResultNullptrArgument());
                    if (max_entries <= 0 || (static_cast<u32>(m_mode) & ams::fs::OpenDirectoryMode_File) == 0) {
                        *out_count = 0;
                        R_SUCCEED();
                    }
                    s64 written = 0;
                    while (written < max_entries && m_cursor < m_entries->size()) {
                        const auto &src = (*m_entries)[m_cursor++];
                        auto &dst = out_entries[written++];
                        std::memset(std::addressof(dst), 0, sizeof(dst));
                        std::strncpy(dst.name, src.name, sizeof(dst.name) - 1);
                        dst.type      = ams::fs::DirectoryEntryType_File;
                        dst.file_size = static_cast<s64>(src.size);
                    }
                    *out_count = written;
                    R_SUCCEED();
                }
                virtual Result DoGetEntryCount(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultNullptrArgument());
                    if ((static_cast<u32>(m_mode) & ams::fs::OpenDirectoryMode_File) == 0) {
                        *out = 0;
                    } else {
                        *out = static_cast<s64>(m_entries->size());
                    }
                    R_SUCCEED();
                }
        };

        class VgcHfs0FileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                std::shared_ptr<ams::fs::IStorage> m_storage;
                std::shared_ptr<std::vector<VgcHfs0Entry>> m_entries;
            public:
                Result Initialize(std::shared_ptr<ams::fs::IStorage> storage) {
                    R_UNLESS(storage != nullptr, ams::fs::ResultNullptrArgument());
                    s64 total_sz = 0;
                    R_TRY(storage->GetSize(std::addressof(total_sz)));
                    R_UNLESS(total_sz >= static_cast<s64>(sizeof(Hfs0HeaderRaw)), ams::fs::ResultInvalidSha256PartitionHashTarget());

                    Hfs0HeaderRaw hdr{};
                    R_TRY(storage->Read(0, std::addressof(hdr), sizeof(hdr)));
                    R_UNLESS(hdr.magic == 0x30534648u, ams::fs::ResultInvalidSha256PartitionMetaDataSize());
                    R_UNLESS(hdr.file_count <= MaxHfs0Files && hdr.string_table_size <= MaxHfs0StrTab, ams::fs::ResultInvalidSha256PartitionMetaDataSize());

                    auto list = std::make_shared<std::vector<VgcHfs0Entry>>();
                    R_UNLESS(list != nullptr, ams::fs::ResultAllocationMemoryFailedNew());

                    if (hdr.file_count > 0 && hdr.string_table_size > 0) {
                        const size_t entries_bytes = hdr.file_count * sizeof(Hfs0EntryRaw);
                        const size_t bulk_bytes    = entries_bytes + hdr.string_table_size;
                        const u64 data_start       = sizeof(Hfs0HeaderRaw) + bulk_bytes;
                        R_UNLESS(data_start <= static_cast<u64>(total_sz), ams::fs::ResultOutOfRange());

                        std::vector<u8> bulk(bulk_bytes + 1, 0);
                        R_TRY(storage->Read(sizeof(Hfs0HeaderRaw), bulk.data(), bulk_bytes));
                        const auto *raw_entries = reinterpret_cast<const Hfs0EntryRaw *>(bulk.data());
                        const char *strtab      = reinterpret_cast<const char *>(bulk.data() + entries_bytes);

                        list->reserve(hdr.file_count);
                        for (u32 i = 0; i < hdr.file_count; i++) {
                            if (raw_entries[i].name_offset >= hdr.string_table_size) continue;
                            const u64 abs_off = data_start + raw_entries[i].offset;
                            if (abs_off > static_cast<u64>(total_sz)) continue;
                            VgcHfs0Entry e{};
                            std::strncpy(e.name, strtab + raw_entries[i].name_offset, sizeof(e.name) - 1);
                            e.offset = abs_off;
                            e.size   = raw_entries[i].size;
                            list->push_back(e);
                        }
                    }

                    m_storage = std::move(storage);
                    m_entries = std::move(list);
                    R_SUCCEED();
                }
            private:
                static const char *NormalizeRel(const char *p) {
                    if (!p) return "";
                    while (*p == '/') p++;
                    return p;
                }
                const VgcHfs0Entry *FindEntry(const char *rel) const {
                    for (const auto &e : *m_entries) {
                        if (std::strcmp(e.name, rel) == 0) return std::addressof(e);
                    }
                    return nullptr;
                }
                virtual Result DoCreateFile(const ams::fs::Path &, s64, int) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteFile(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCreateDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameFile(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameDirectory(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCommit() override { R_SUCCEED(); }
                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &) override { *out = 0; R_SUCCEED(); }
                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &) override { R_RETURN(m_storage->GetSize(out)); }
                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    const char *rel = NormalizeRel(path.GetString());
                    if (rel[0] == '\0') {
                        *out = ams::fs::DirectoryEntryType_Directory;
                        R_SUCCEED();
                    }
                    R_UNLESS(FindEntry(rel) != nullptr, ams::fs::ResultPathNotFound());
                    *out = ams::fs::DirectoryEntryType_File;
                    R_SUCCEED();
                }
                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    AMS_UNUSED(mode);
                    const char *rel = NormalizeRel(path.GetString());
                    const auto *ent = FindEntry(rel);
                    R_UNLESS(ent != nullptr, ams::fs::ResultPathNotFound());
                    *out_file = std::make_unique<VgcHfs0File>(m_storage, ent->offset, ent->size);
                    R_UNLESS(*out_file != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    R_SUCCEED();
                }
                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *out_dir, const ams::fs::Path &path, ams::fs::OpenDirectoryMode mode) override {
                    const char *rel = NormalizeRel(path.GetString());
                    R_UNLESS(rel[0] == '\0', ams::fs::ResultPathNotFound());
                    *out_dir = std::make_unique<VgcHfs0Directory>(m_entries, mode);
                    R_UNLESS(*out_dir != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    R_SUCCEED();
                }
        };

    }

    Result OpenGameCardHfs0FileSystem(const char *xci_path, u64 base_offset, u64 part_size, u32 active_handle, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(xci_path != nullptr && out_fs != nullptr, ams::fs::ResultInvalidArgument());
        auto vgc_storage = std::make_shared<VirtualGameCardStorage>(xci_path, base_offset, part_size, active_handle);
        R_UNLESS(vgc_storage != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        auto hfs0 = std::make_shared<VgcHfs0FileSystem>();
        R_UNLESS(hfs0 != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        R_TRY(hfs0->Initialize(std::move(vgc_storage)));
        *out_fs = std::move(hfs0);
        R_SUCCEED();
    }

    /* ------------------------------------------------------------------ */
    /* Motor NCA nativo VGC: abre y descifra NCAs directamente desde XCI  */
    /* o vgc_cache usando ams::fssystem (spl:fs), sin bloqueo @Sdcard:.   */
    /* ------------------------------------------------------------------ */

    bool IsVgcNcaInterceptPath(const char *path) {
        if (!path || path[0] == '\0') {
            return false;
        }
        if (std::strncmp(path, "@Gc", 3) == 0 || std::strncmp(path, "@SdExtPatch:", 12) == 0) {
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

        /* Storage sobre fsOpenContentStorageFileSystem(FsContentStorageId_SdCard):
         * Horizon OS descifra NAX0 y maneja carpetas Archive split de forma 100% transparente. */
        class SdContentNcaStorage final : public ams::fs::IStorage {
            private:
                FsFileSystem m_cs_fs{};
                FsFile       m_file{};
                bool         m_fs_open   = false;
                bool         m_file_open = false;
                u64          m_size      = 0;
                u32          m_bound_handle = 0;
                os::SdkMutex m_io_lock;
            public:
                SdContentNcaStorage() = default;
                virtual ~SdContentNcaStorage() override {
                    if (m_file_open) {
                        ::fsFileClose(std::addressof(m_file));
                        m_file_open = false;
                    }
                    if (m_fs_open) {
                        ::fsFsClose(std::addressof(m_cs_fs));
                        m_fs_open = false;
                    }
                }
                Result Open(const char *rel_path, u32 bound_handle) {
                    R_UNLESS(rel_path != nullptr && rel_path[0] == '/', ams::fs::ResultInvalidPathFormat());
                    R_TRY(::fsOpenContentStorageFileSystem(std::addressof(m_cs_fs), FsContentStorageId_SdCard));
                    m_fs_open = true;
                    R_TRY(::fsFsOpenFile(std::addressof(m_cs_fs), rel_path, FsOpenMode_Read, std::addressof(m_file)));
                    m_file_open = true;
                    s64 sz = 0;
                    R_TRY(::fsFileGetSize(std::addressof(m_file), std::addressof(sz)));
                    R_UNLESS(sz >= 0xC00, ams::fs::ResultPathNotFound());
                    m_size = static_cast<u64>(sz);
                    m_bound_handle = bound_handle;
                    R_SUCCEED();
                }
                virtual Result Read(s64 offset, void *buffer, size_t size) override {
                    R_UNLESS(m_file_open, ams::fs::ResultTargetNotFound());
                    R_UNLESS(offset >= 0 && static_cast<u64>(offset) <= m_size, ams::fs::ResultOutOfRange());
                    if (size == 0) R_SUCCEED();
                    if (m_bound_handle != 0 && g_active_vgc_handle.load(std::memory_order_acquire) != m_bound_handle) {
                        R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                    }
                    std::scoped_lock lk(m_io_lock);
                    u64 got = 0;
                    R_TRY(::fsFileRead(std::addressof(m_file), offset, buffer, size, FsReadOption_None, std::addressof(got)));
                    if (got < size) {
                        std::memset(static_cast<u8 *>(buffer) + got, 0, size - static_cast<size_t>(got));
                    }
                    R_SUCCEED();
                }
                virtual Result Write(s64, const void *, size_t) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result Flush() override { R_SUCCEED(); }
                virtual Result SetSize(s64) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result GetSize(s64 *out_size) override {
                    R_UNLESS(out_size != nullptr, ams::fs::ResultNullptrArgument());
                    *out_size = static_cast<s64>(m_size);
                    R_SUCCEED();
                }
                virtual Result OperateRange(void *dst, size_t dst_size, ams::fs::OperationId, s64, s64, const void *, size_t) override {
                    if (dst != nullptr && dst_size > 0) std::memset(dst, 0, dst_size);
                    R_SUCCEED();
                }
        };

        Result OpenVgcRawNcaStorage(const char *path, std::shared_ptr<ams::fs::IStorage> *out_storage) {
            R_UNLESS(path != nullptr && out_storage != nullptr, ams::fs::ResultInvalidArgument());

            if (std::strncmp(path, "@SdExtPatch:", 12) == 0) {
                MountedState state{};
                if (!GetVirtualMountedState(std::addressof(state))) {
                    R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                }
                const char *rel_content_path = path + 12;
                const u32 active_handle = GetActiveVirtualHandle(state);
                auto sd_cs_storage = std::make_shared<SdContentNcaStorage>();
                R_UNLESS(sd_cs_storage != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                R_TRY(sd_cs_storage->Open(rel_content_path, active_handle));
                *out_storage = std::move(sd_cs_storage);
                R_SUCCEED();
            }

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

        constexpr size_t MaxCachedTitleKeys = 512;
        struct CachedTitleKeyEntry {
            bool valid;
            u64  lru_tick;
            u8   rights_id[0x10];
            u8   sealed_key[0x10];
        };
        constinit os::SdkMutex g_titlekey_cache_lock;
        constinit os::SdkMutex g_spl_es_lock;
        constinit u64          g_titlekey_lru_tick = 0;
        CachedTitleKeyEntry g_titlekey_cache[MaxCachedTitleKeys] = {};

        void ClearTitleKeyCache() {
            std::scoped_lock lk(g_titlekey_cache_lock);
            for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                g_titlekey_cache[i].valid    = false;
                g_titlekey_cache[i].lru_tick = 0;
            }
        }

        void CacheTitleKey(const u8 *rights_id, const u8 *sealed) {
            std::scoped_lock lk(g_titlekey_cache_lock);
            size_t victim = 0;
            u64 min_tick  = UINT64_MAX;
            for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                if (g_titlekey_cache[i].valid && std::memcmp(g_titlekey_cache[i].rights_id, rights_id, 0x10) == 0) {
                    std::memcpy(g_titlekey_cache[i].sealed_key, sealed, 0x10);
                    g_titlekey_cache[i].lru_tick = ++g_titlekey_lru_tick;
                    return;
                }
                if (!g_titlekey_cache[i].valid) {
                    victim   = i;
                    min_tick = 0;
                } else if (g_titlekey_cache[i].lru_tick < min_tick) {
                    min_tick = g_titlekey_cache[i].lru_tick;
                    victim   = i;
                }
            }
            g_titlekey_cache[victim].valid    = true;
            g_titlekey_cache[victim].lru_tick = ++g_titlekey_lru_tick;
            std::memcpy(g_titlekey_cache[victim].rights_id, rights_id, 0x10);
            std::memcpy(g_titlekey_cache[victim].sealed_key, sealed, 0x10);
        }

        bool LookupCachedTitleKey(const u8 *rights_id, u8 *out_sealed_key) {
            std::scoped_lock lk(g_titlekey_cache_lock);
            for (size_t i = 0; i < MaxCachedTitleKeys; i++) {
                if (g_titlekey_cache[i].valid && std::memcmp(g_titlekey_cache[i].rights_id, rights_id, 0x10) == 0) {
                    g_titlekey_cache[i].lru_tick = ++g_titlekey_lru_tick;
                    if (out_sealed_key) {
                        std::memcpy(out_sealed_key, g_titlekey_cache[i].sealed_key, 0x10);
                    }
                    return true;
                }
            }
            return false;
        }

        bool UnwrapCommonTitleKeySafe(const u8 *wrapped_16, u32 spl_gen, u8 out_sealed[0x10]) {
            std::scoped_lock lk(g_spl_es_lock);
            Result es_rc = ::splEsInitialize();
            if (R_SUCCEEDED(es_rc)) {
                es_rc = ::splEsUnwrapAesWrappedTitlekey(wrapped_16, spl_gen, out_sealed);
                ::splEsExit();
            }
            if (R_FAILED(es_rc)) {
                VgcLog("[mitm][NCA][ERR] splEsUnwrapAesWrappedTitlekey(gen=%u) fallo rc=0x%X", spl_gen, es_rc.GetValue());
                return false;
            }
            return true;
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

        /* Consulta un ticket comun ya instalado en Horizon OS (es cmd 16) para parches externos en SD (@SdExtPatch:). */
        bool TryResolveSealedTitleKeyFromEs(const u8 *rights_id, u8 nca_key_gen, u8 *out_sealed_key) {
            if (LookupCachedTitleKey(rights_id, out_sealed_key)) {
                return true;
            }
            ::Service es_srv{};
            Result rc = ::smGetService(std::addressof(es_srv), "es");
            if (R_FAILED(rc)) {
                return false;
            }
            struct {
                u8 rid[0x10];
            } in_rid{};
            std::memcpy(in_rid.rid, rights_id, 0x10);
            u64 actual_sz = 0;
            u8 tik[0x400] = {};
            rc = serviceDispatchInOut(std::addressof(es_srv), 16, in_rid, actual_sz,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers      = { { tik, sizeof(tik) } },
            );
            ::serviceClose(std::addressof(es_srv));
            if (R_FAILED(rc) || actual_sz < 0x2C0 || tik[0x281] != 0) {
                return false;
            }
            const u8 tk_gen_raw = (tik[0x285] != 0) ? tik[0x285] : nca_key_gen;
            u8 sealed[0x10] = {};
            if (!UnwrapCommonTitleKeySafe(tik + 0x180, static_cast<u32>(tk_gen_raw), sealed)) {
                return false;
            }
            CacheTitleKey(rights_id, sealed);
            std::memcpy(out_sealed_key, sealed, 0x10);
            VgcLog("[mitm][NCA][OK] TitleKey externa desenvuelta desde es (rid=%016llX%016llX gen=%u)",
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id)),
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id + 8)), static_cast<unsigned>(tk_gen_raw));
            return true;
        }

        /* Busca un archivo .tik comun dentro de la particion secure del XCI montado y desenvuelve su TitleKey con spl:es */
        bool TryResolveSealedTitleKeyFromMountedXci(const u8 *rights_id, u8 nca_key_gen, u8 *out_sealed_key) {
            if (LookupCachedTitleKey(rights_id, out_sealed_key)) {
                return true;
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
            SplitSdFileImpl sd_split;
            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(state.xci_path);
                if (usb_file == nullptr) return false;
            } else {
                if (!sd_split.Open(state.xci_path)) return false;
            }

            for (const auto &cf : tik_candidates) {
                bool read_ok = false;
                if (is_usb) {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(usb::ReadUsbFile(*usb_file, cf.abs_offset, tik, sizeof(tik), std::addressof(got))) && got == sizeof(tik);
                } else {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(sd_split.Read(cf.abs_offset, tik, sizeof(tik), std::addressof(got))) && got == sizeof(tik);
                }
                if (!read_ok) continue;
                /* Ticket RSA-2048 estandar: title_key_type en 0x281 (0 = comun), rights_id en 0x2A0..0x2AF */
                if (tik[0x281] == 0 && std::memcmp(tik + 0x2A0, rights_id, 0x10) == 0) {
                    found_tik = true;
                    break;
                }
            }
            if (!found_tik) {
                return false;
            }

            const u8 tk_gen_raw = (tik[0x285] != 0) ? tik[0x285] : nca_key_gen;
            /* Exosphere PrepareEsCommonTitleKeyImpl ya resta 1 internamente (max(0, args.r[3] - 1));
             * pasar siempre la key_generation cruda 1-based (0/1->mk00, 2->mk01, ..., 0x16->mk21). */
            const u32 spl_gen = static_cast<u32>(tk_gen_raw);
            u8 sealed[0x10] = {};
            if (!UnwrapCommonTitleKeySafe(tik + 0x180, spl_gen, sealed)) {
                return false;
            }

            CacheTitleKey(rights_id, sealed);
            std::memcpy(out_sealed_key, sealed, 0x10);
            VgcLog("[mitm][NCA][OK] TitleKey desenvuelta desde .tik del XCI (rid=%016llX%016llX gen=%u)",
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id)),
                   static_cast<unsigned long long>(ReadBe64Bytes(rights_id + 8)), spl_gen);
            return true;
        }

    }

    bool HasResolvedTitleKeyForRightsId(const u8 *rights_id_16) {
        if (!rights_id_16) return false;
        return LookupCachedTitleKey(rights_id_16, nullptr);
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
            const bool is_ext_patch = (std::strncmp(path, "@SdExtPatch:", 12) == 0);
            bool resolved = is_ext_patch
                ? TryResolveSealedTitleKeyFromEs(rid, reader->GetKeyGeneration(), sealed_key)
                : TryResolveSealedTitleKeyFromMountedXci(rid, reader->GetKeyGeneration(), sealed_key);
            if (!resolved && is_ext_patch) {
                resolved = TryResolveSealedTitleKeyFromMountedXci(rid, reader->GetKeyGeneration(), sealed_key);
            }
            if (resolved) {
                reader->SetExternalDecryptionKey(sealed_key, sizeof(sealed_key));
            } else {
                VgcLog("[mitm][NCA][WARN] '%s' usa RightsId!=0 (%016llX%016llX) sin .tik (ikey=%d)",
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

        const bool is_virtual_path = (std::strncmp(path, "@Gc", 3) == 0 || std::strncmp(path, "@SdExtPatch:", 12) == 0);

        /* Si el NCA solicitado (ej. Patch) no contiene la seccion (p.ej. Logo=2 o ExeFS), caer al NCA Base del XCI. */
        if (is_virtual_path && !nca_reader->HasFsInfo(fs_index)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            const bool paired = (nca_reader->GetContentType() == fssystem::NcaHeader::ContentType::Manual)
                ? FindManualNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path))
                : FindProgramNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path));
            if (paired && base_path[0] != '\0' && std::strcmp(base_path, path) != 0) {
                R_RETURN(OpenVirtualNcaFileSystem(base_path, file_system_proxy_type, out_fs));
            }
        }

        /* Si el NCA solicitado por ruta es un Patch BKTR dentro del XCI/SD, emparejar automaticamente con su NCA Base. */
        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (is_virtual_path && SectionHasBktrPatch(*nca_reader, fs_index)) {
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

        const bool is_virtual_path = (std::strncmp(path, "@Gc", 3) == 0 || std::strncmp(path, "@SdExtPatch:", 12) == 0);

        if (is_virtual_path && !nca_reader->HasFsInfo(fs_index)) {
            char base_path[0x100] = {};
            char patch_path[0x100] = {};
            const bool paired = (nca_reader->GetContentType() == fssystem::NcaHeader::ContentType::Manual)
                ? FindManualNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path))
                : FindProgramNcaPairInMountedXci(nca_reader->GetProgramId(), base_path, sizeof(base_path), patch_path, sizeof(patch_path));
            if (paired && base_path[0] != '\0' && std::strcmp(base_path, path) != 0) {
                R_RETURN(OpenVirtualNcaDataStorage(base_path, file_system_proxy_type, out_storage));
            }
        }

        /* Si el NCA solicitado por ruta es un Patch BKTR dentro del XCI/SD, emparejar automaticamente con su NCA Base. */
        std::shared_ptr<fssystem::NcaReader> base_reader;
        if (is_virtual_path && SectionHasBktrPatch(*nca_reader, fs_index)) {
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
            u32  cnmt_version;
            u8   content_type;
            u8   distribution_type;
            u8   key_generation;
            u8   cnmt_meta_type;    /* 0=desconocido, 0x80=Application, 0x81=Patch, 0x82=AddOnContent */
            u8   cnmt_content_type; /* ncm::ContentType: 1=Program, 2=Data, 3=Control, 4=HtmlDoc, 5=LegalInfo */
            bool has_romfs_patch;
            bool has_logo;
            char content_id_hex[33];
            char filename[64];
        };

        /* Seguimiento de programas lanzados desde almacenamiento instalado (SD/NAND) para evitar colision con XCI montado. */
        constexpr size_t MaxNonVgcPrograms = 16;
        constinit os::SdkMutex g_non_vgc_lock;
        constinit std::atomic<u32> g_non_vgc_count{0};
        constinit u64 g_non_vgc_pids[MaxNonVgcPrograms] = {};
        constinit size_t g_non_vgc_cursor = 0;

        /* Registro de parches externos en microSD (@SdCardContent: -> @SdExtPatch:) activos sobre un Base XCI montado. */
        constexpr size_t MaxExtPatches = 8;
        struct ExternalPatchEntry {
            bool active;
            u64  program_id;
            u32  vgc_handle;
            char sd_nca_path[512];
        };
        constinit os::SdkMutex g_ext_patch_lock;
        ExternalPatchEntry g_ext_patches[MaxExtPatches] = {};

        void ClearExternalPatches() {
            std::scoped_lock lk(g_ext_patch_lock);
            for (size_t i = 0; i < MaxExtPatches; i++) {
                g_ext_patches[i].active = false;
                g_ext_patches[i].program_id = 0;
                g_ext_patches[i].vgc_handle = 0;
                g_ext_patches[i].sd_nca_path[0] = '\0';
            }
        }

        void RemoveExternalPatchForProgram(u64 program_id) {
            std::scoped_lock lk(g_ext_patch_lock);
            for (size_t i = 0; i < MaxExtPatches; i++) {
                if (g_ext_patches[i].active && g_ext_patches[i].program_id == program_id) {
                    g_ext_patches[i].active = false;
                    g_ext_patches[i].program_id = 0;
                    g_ext_patches[i].vgc_handle = 0;
                    g_ext_patches[i].sd_nca_path[0] = '\0';
                }
            }
        }

        void RegisterExternalPatch(u64 program_id, u32 vgc_handle, const char *sd_nca_path) {
            if (program_id == 0 || vgc_handle == 0 || !sd_nca_path || !sd_nca_path[0]) return;
            std::scoped_lock lk(g_ext_patch_lock);
            size_t slot = MaxExtPatches;
            for (size_t i = 0; i < MaxExtPatches; i++) {
                if (g_ext_patches[i].active && g_ext_patches[i].program_id == program_id) {
                    slot = i;
                    break;
                }
                if (!g_ext_patches[i].active && slot == MaxExtPatches) {
                    slot = i;
                }
            }
            if (slot == MaxExtPatches) slot = 0;
            g_ext_patches[slot].active     = true;
            g_ext_patches[slot].program_id = program_id;
            g_ext_patches[slot].vgc_handle = vgc_handle;
            std::strncpy(g_ext_patches[slot].sd_nca_path, sd_nca_path, sizeof(g_ext_patches[slot].sd_nca_path) - 1);
            g_ext_patches[slot].sd_nca_path[sizeof(g_ext_patches[slot].sd_nca_path) - 1] = '\0';
        }

        bool LookupExternalPatch(u64 program_id, u32 vgc_handle, char *out_path, size_t out_sz) {
            if (program_id == 0 || vgc_handle == 0 || !out_path || out_sz < 24) return false;
            std::scoped_lock lk(g_ext_patch_lock);
            for (size_t i = 0; i < MaxExtPatches; i++) {
                if (g_ext_patches[i].active &&
                    g_ext_patches[i].program_id == program_id &&
                    g_ext_patches[i].vgc_handle == vgc_handle &&
                    g_ext_patches[i].sd_nca_path[0] != '\0') {
                    std::snprintf(out_path, out_sz, "@SdExtPatch:%s", g_ext_patches[i].sd_nca_path);
                    return true;
                }
            }
            return false;
        }

        void FormatContentIdHexLower(char out[33], const ncm::ContentId &cid) {
            static constexpr char kHex[] = "0123456789abcdef";
            u8 raw[16] = {};
            static_assert(sizeof(ncm::ContentId) == sizeof(raw));
            std::memcpy(raw, std::addressof(cid), sizeof(raw));
            for (size_t i = 0; i < 16; i++) {
                out[i * 2]     = kHex[(raw[i] >> 4) & 0xF];
                out[i * 2 + 1] = kHex[raw[i] & 0xF];
            }
            out[32] = '\0';
        }

        void ExtractContentIdHexPrefix(char out[33], const char *filename) {
            out[0] = '\0';
            if (!filename) return;
            for (size_t i = 0; i < 32; i++) {
                const char c = filename[i];
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
                    out[i] = c;
                } else if (c >= 'A' && c <= 'F') {
                    out[i] = static_cast<char>(c + ('a' - 'A'));
                } else {
                    out[0] = '\0';
                    return;
                }
            }
            out[32] = '\0';
        }

        /* IStorage ligero en RAM para los primeros 0xC00 bytes de un NCA (cabecera + 4 FsHeaders) durante el indexado:
         * soporta splits SD, archivo unico y USB en 1 sola lectura por NCA. */
        class NcaHeaderSliceStorage final : public ams::fs::IStorage {
            private:
                u8   m_hdr[0xC00];
                size_t m_hdr_len;
                u64  m_base_offset;
                u64  m_size;
                SplitSdFileImpl *m_sd_split;
                const usb::UsbOpenFile *m_usb_file;
            public:
                NcaHeaderSliceStorage(const u8 *hdr, size_t hdr_len, u64 base_offset, u64 size, SplitSdFileImpl *sd_split, const usb::UsbOpenFile *usb_file)
                    : m_hdr_len(std::min<size_t>(hdr_len, sizeof(m_hdr))), m_base_offset(base_offset), m_size(size), m_sd_split(sd_split), m_usb_file(usb_file) {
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
                    if (m_sd_split != nullptr) {
                        size_t got = 0;
                        R_TRY(m_sd_split->Read(m_base_offset + uoff, buffer, size, std::addressof(got)));
                        if (got < size) std::memset(static_cast<u8 *>(buffer) + got, 0, size - got);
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

        /* Parsea los .cnmt.nca (Application, Patch y opcionalmente DLC si <= 32) para anotar en cada NCA del indice
         * su version exacta CNMT, tipo de meta (App/Patch/DLC) y tipo de contenido (Program/Control/HtmlDoc/LegalInfo/Data). */
        void AnnotateIndexFromCnmtsLocked(const MountedState &state) {
            auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
            const auto *creator_intfs = fssystem::GetFileSystemCreatorInterfaces();
            if (nca_creator == nullptr || creator_intfs == nullptr || creator_intfs->partition_fs_creator == nullptr) {
                return;
            }

            std::vector<size_t> cnmt_indices;
            size_t total_meta_cnt = 0;
            for (size_t i = 0; i < g_nca_index_entries.size(); i++) {
                if (g_nca_index_entries[i].content_type == static_cast<u8>(fssystem::NcaHeader::ContentType::Meta)) {
                    total_meta_cnt++;
                }
            }
            const bool parse_dlc_cnmts = (total_meta_cnt <= 32);
            for (size_t i = 0; i < g_nca_index_entries.size() && cnmt_indices.size() < 48; i++) {
                const auto &e = g_nca_index_entries[i];
                if (e.content_type != static_cast<u8>(fssystem::NcaHeader::ContentType::Meta)) continue;
                const u64 low = e.program_id & 0xFFFULL;
                if (low == 0x000ULL || low == 0x800ULL || parse_dlc_cnmts) {
                    cnmt_indices.push_back(i);
                }
            }
            if (cnmt_indices.empty()) return;

            u32 parsed_cnmts = 0;
            for (size_t idx : cnmt_indices) {
                const auto &meta_ent = g_nca_index_entries[idx];
                auto raw_st = std::make_shared<VirtualGameCardStorage>(state.xci_path, meta_ent.file_offset, meta_ent.file_size, 0);
                if (!raw_st) continue;

                std::shared_ptr<fssystem::NcaReader> reader;
                if (R_FAILED(nca_creator->CreateNcaReader(std::addressof(reader), std::move(raw_st)))) continue;

                u8 rid[0x10] = {};
                reader->GetRightsId(rid, sizeof(rid));
                if (!IsRightsIdZero(rid)) {
                    u8 sealed[0x10] = {};
                    if (TryResolveSealedTitleKeyFromMountedXci(rid, reader->GetKeyGeneration(), sealed)) {
                        reader->SetExternalDecryptionKey(sealed, sizeof(sealed));
                    }
                }

                if (!reader->HasFsInfo(0)) continue;
                std::shared_ptr<ams::fs::IStorage> sec_st;
                std::shared_ptr<fssystem::IAsynchronousAccessSplitter> splitter;
                fssystem::NcaFsHeaderReader fs_hdr;
                if (R_FAILED(nca_creator->Create(std::addressof(sec_st), std::addressof(splitter), std::addressof(fs_hdr), std::move(reader), 0))) continue;
                if (fs_hdr.GetFsType() != fssystem::NcaFsHeader::FsType::PartitionFs) continue;

                std::shared_ptr<ams::fs::fsa::IFileSystem> pfs;
                if (R_FAILED(creator_intfs->partition_fs_creator->Create(std::addressof(pfs), std::move(sec_st)))) continue;

                std::unique_ptr<ams::fs::fsa::IDirectory> root_dir;
                if (R_FAILED(pfs->OpenDirectory(std::addressof(root_dir), ams::fs::MakeConstantPath("/"), ams::fs::OpenDirectoryMode_File))) continue;

                ams::fs::DirectoryEntry dent{};
                s64 cnt = 0;
                char cnmt_name[0x100] = {};
                while (R_SUCCEEDED(root_dir->Read(std::addressof(cnt), std::addressof(dent), 1)) && cnt == 1) {
                    const size_t nl = std::strlen(dent.name);
                    if (nl > 5 && std::strcmp(dent.name + nl - 5, ".cnmt") == 0) {
                        std::snprintf(cnmt_name, sizeof(cnmt_name), "/%s", dent.name);
                        break;
                    }
                }
                if (cnmt_name[0] == '\0') continue;

                ams::fs::Path cnmt_path;
                if (R_FAILED(cnmt_path.InitializeWithNormalization(cnmt_name))) continue;
                std::unique_ptr<ams::fs::fsa::IFile> cf;
                if (R_FAILED(pfs->OpenFile(std::addressof(cf), cnmt_path, ams::fs::OpenMode_Read))) continue;
                s64 csz = 0;
                if (R_FAILED(cf->GetSize(std::addressof(csz))) || csz < static_cast<s64>(sizeof(ncm::PackagedContentMetaHeader)) || csz > 0x10000) continue;

                std::vector<u8> buf(static_cast<size_t>(csz));
                size_t got = 0;
                if (R_FAILED(cf->Read(std::addressof(got), 0, buf.data(), buf.size(), ams::fs::ReadOption::None)) || got < sizeof(ncm::PackagedContentMetaHeader)) continue;

                const auto *hdr = reinterpret_cast<const ncm::PackagedContentMetaHeader *>(buf.data());
                const size_t info_off = sizeof(ncm::PackagedContentMetaHeader) + hdr->extended_header_size;
                const size_t info_sz  = static_cast<size_t>(hdr->content_count) * sizeof(ncm::PackagedContentInfo);
                if (info_off > buf.size() || info_sz > buf.size() - info_off) continue;

                const u8 mtype = static_cast<u8>(hdr->type);
                const u32 mver = hdr->version;
                /* Etiquetar el propio .cnmt.nca */
                if (mver >= g_nca_index_entries[idx].cnmt_version || g_nca_index_entries[idx].cnmt_meta_type == 0) {
                    g_nca_index_entries[idx].cnmt_meta_type    = mtype;
                    g_nca_index_entries[idx].cnmt_version      = mver;
                    g_nca_index_entries[idx].cnmt_content_type = static_cast<u8>(ncm::ContentType::Meta);
                }

                const auto *infos = reinterpret_cast<const ncm::PackagedContentInfo *>(buf.data() + info_off);
                for (u16 k = 0; k < hdr->content_count; k++) {
                    char hex_id[33] = {};
                    FormatContentIdHexLower(hex_id, infos[k].GetId());
                    for (auto &ent : g_nca_index_entries) {
                        if (ent.content_id_hex[0] != '\0' && std::memcmp(ent.content_id_hex, hex_id, 32) == 0) {
                            if (ent.cnmt_meta_type == 0 || mver >= ent.cnmt_version) {
                                ent.cnmt_meta_type    = mtype;
                                ent.cnmt_version      = mver;
                                ent.cnmt_content_type = static_cast<u8>(infos[k].GetType());
                            }
                            break;
                        }
                    }
                }
                parsed_cnmts++;
            }
            if (parsed_cnmts > 0) {
                VgcLog("[mitm][NCA] CNMTs indexados: %u (de %zu Meta NCAs)", parsed_cnmts, total_meta_cnt);
            }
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

            /* 2. Leer cabeceras NCA (0xC00 B cada una) usando SplitSdFileImpl (soporta splits/Archive) o USB */
            const bool is_usb = usb::IsUsbPath(state.xci_path);
            std::shared_ptr<const usb::UsbOpenFile> usb_file;
            SplitSdFileImpl sd_split;
            if (is_usb) {
                usb_file = usb::OpenUsbFileCached(state.xci_path);
                if (usb_file == nullptr) {
                    return;
                }
            } else {
                if (!sd_split.Open(state.xci_path)) {
                    return;
                }
            }

            g_nca_index_entries.reserve(nca_files.size());
            u32 prog_base_cnt = 0;
            u32 prog_patch_cnt = 0;
            std::vector<u8> hdr_buf(0xC00);

            for (const auto &ent : nca_files) {
                bool read_ok = false;
                if (is_usb) {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(usb::ReadUsbFile(*usb_file, ent.abs_offset, hdr_buf.data(), hdr_buf.size(), std::addressof(got))) && got == hdr_buf.size();
                } else {
                    size_t got = 0;
                    read_ok = R_SUCCEEDED(sd_split.Read(ent.abs_offset, hdr_buf.data(), hdr_buf.size(), std::addressof(got))) && got == hdr_buf.size();
                }
                if (!read_ok) {
                    continue;
                }

                auto hdr_storage = std::make_shared<NcaHeaderSliceStorage>(
                    hdr_buf.data(), hdr_buf.size(), ent.abs_offset, ent.size,
                    !is_usb ? std::addressof(sd_split) : nullptr,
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
                    dst.cnmt_version      = 0;
                    dst.content_type      = static_cast<u8>(reader->GetContentType());
                    dst.distribution_type = static_cast<u8>(reader->GetDistributionType());
                    dst.key_generation    = reader->GetKeyGeneration();
                    dst.cnmt_meta_type    = 0;
                    dst.cnmt_content_type = 0;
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
                    ExtractContentIdHexPrefix(dst.content_id_hex, ent.name);
                    std::strncpy(dst.filename, ent.name, sizeof(dst.filename) - 1);
                    dst.filename[sizeof(dst.filename) - 1] = '\0';
                    g_nca_index_entries.push_back(dst);
                }
            }

            /* Cerrar el handle temporal antes de abrir CNMTs */
            sd_split.CloseCurrentLocked();
            usb_file.reset();

            /* 3. Enriquecer el indice leyendo los .cnmt.nca para seleccion exacta de versiones en Super-XCIs */
            AnnotateIndexFromCnmtsLocked(state);

            g_nca_index_valid = true;
            VgcLog("[mitm][NCA] Indice XCI construido: %zu NCAs en '%s' (prog_base=%u, prog_patch=%u)",
                   g_nca_index_entries.size(), state.xci_path, prog_base_cnt, prog_patch_cnt);
        }

    }

    void MarkProgramLaunchedNonVgc(u64 program_id) {
        if (program_id == 0) return;
        RemoveExternalPatchForProgram(program_id);
        std::scoped_lock lk(g_non_vgc_lock);
        for (size_t i = 0; i < MaxNonVgcPrograms; i++) {
            if (g_non_vgc_pids[i] == program_id) return;
        }
        size_t slot = MaxNonVgcPrograms;
        for (size_t i = 0; i < MaxNonVgcPrograms; i++) {
            if (g_non_vgc_pids[i] == 0) {
                slot = i;
                break;
            }
        }
        if (slot == MaxNonVgcPrograms) {
            slot = g_non_vgc_cursor;
            g_non_vgc_cursor = (g_non_vgc_cursor + 1) % MaxNonVgcPrograms;
        } else {
            g_non_vgc_count.fetch_add(1, std::memory_order_release);
        }
        g_non_vgc_pids[slot] = program_id;
    }

    void ClearProgramLaunchedNonVgc(u64 program_id) {
        if (program_id == 0) return;
        if (g_non_vgc_count.load(std::memory_order_acquire) == 0) return;
        std::scoped_lock lk(g_non_vgc_lock);
        for (size_t i = 0; i < MaxNonVgcPrograms; i++) {
            if (g_non_vgc_pids[i] == program_id) {
                g_non_vgc_pids[i] = 0;
                u32 prev = g_non_vgc_count.load(std::memory_order_relaxed);
                if (prev > 0) g_non_vgc_count.store(prev - 1, std::memory_order_release);
                break;
            }
        }
    }

    bool IsProgramLaunchedNonVgc(u64 program_id) {
        if (program_id == 0 || g_non_vgc_count.load(std::memory_order_acquire) == 0) return false;
        std::scoped_lock lk(g_non_vgc_lock);
        for (size_t i = 0; i < MaxNonVgcPrograms; i++) {
            if (g_non_vgc_pids[i] == program_id) return true;
        }
        return false;
    }

    Result TryOpenExternalPatchFileSystemForMountedXci(const char *sd_content_path, u64 program_id, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(sd_content_path != nullptr && out_fs != nullptr && program_id != 0, ams::fs::ResultInvalidArgument());
        R_UNLESS(file_system_proxy_type == 0 /* Code */, ams::fs::ResultInvalidArgument());

        const char *rel = nullptr;
        if (std::strncmp(sd_content_path, "@VgcExtPatch:/", 14) == 0) {
            rel = sd_content_path + 13; /* empieza por "/" (ej. "/registered/000000XX/xxxx.nca") */
        } else if (std::strncmp(sd_content_path, "@SdCardContent:/", 16) == 0) {
            rel = sd_content_path + 15;
        } else {
            R_THROW(ams::fs::ResultPathNotFound());
        }

        MountedState state{};
        R_UNLESS(GetVirtualMountedState(std::addressof(state)), ams::fs::ResultTargetNotFound());
        const u32 active_handle = GetActiveVirtualHandle(state);

        /* Confirmar que el XCI montado contiene un Program Base para este program_id */
        char base_path[0x100] = {};
        char xci_patch_path[0x100] = {};
        RemoveExternalPatchForProgram(program_id);
        R_UNLESS(FindProgramNcaPairInMountedXci(program_id, base_path, sizeof(base_path), xci_patch_path, sizeof(xci_patch_path)), ams::fs::ResultPathNotFound());
        R_UNLESS(base_path[0] != '\0', ams::fs::ResultPathNotFound());

        /* Abrir Patch NCA via FsContentStorageId_SdCard (Horizon descifra NAX0 y soporta Archive split) */
        char ext_spec[544] = {};
        std::snprintf(ext_spec, sizeof(ext_spec), "@SdExtPatch:%s", rel);

        /* Abrir Patch NCA externo y verificar tanto ExeFS (seccion 0) como RomFS compuesto (seccion 1) antes de comprometerlo */
        std::shared_ptr<fssystem::NcaReader> patch_reader;
        const Result r_rc = OpenVirtualNcaReader(ext_spec, std::addressof(patch_reader));
        if (R_FAILED(r_rc)) {
            VgcLog("[mitm][NCA][WARN] Patch SD externo '%s' fallo OpenVirtualNcaReader (rc=0x%X) -> usando NCA del XCI",
                   rel, r_rc.GetValue());
            R_RETURN(r_rc);
        }
        R_UNLESS(patch_reader->GetContentType() == fssystem::NcaHeader::ContentType::Program, ams::fs::ResultPreconditionViolation());

        if (patch_reader->HasFsInfo(1)) {
            std::shared_ptr<ams::fs::IStorage> rom_probe;
            const Result rom_rc = OpenVirtualNcaDataStorageWithOptionalPatch(base_path, ext_spec, 1 /* Rom */, std::addressof(rom_probe));
            if (R_FAILED(rom_rc)) {
                VgcLog("[mitm][NCA][WARN] Patch SD externo '%s' no pudo componer RomFS sobre Base XCI (rc=0x%X) -> usando NCA del XCI",
                       rel, rom_rc.GetValue());
                R_RETURN(rom_rc);
            }
        }

        std::shared_ptr<ams::fs::fsa::IFileSystem> exefs;
        R_TRY(OpenVirtualNcaFileSystemWithOptionalPatch(base_path, ext_spec, 0 /* Code */, std::addressof(exefs)));

        RegisterExternalPatch(program_id, active_handle, rel);
        ClearProgramLaunchedNonVgc(program_id);
        VgcLog("[mitm][NCA][OK] Patch externo SD (NAX0) activo sobre Base XCI: pid=0x%016llX base='%s' ext='%s'",
               static_cast<unsigned long long>(program_id), base_path, rel);
        *out_fs = std::move(exefs);
        R_SUCCEED();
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
            if (e.cnmt_content_type == static_cast<u8>(ncm::ContentType::DeltaFragment)) {
                continue;
            }
            const bool is_patch = (e.cnmt_meta_type == static_cast<u8>(ncm::ContentMetaType::Patch)) ||
                                  (e.cnmt_meta_type == 0 && e.has_romfs_patch);
            if (is_patch) {
                if (best_patch == nullptr ||
                    e.cnmt_version > best_patch->cnmt_version ||
                    (e.cnmt_version == best_patch->cnmt_version && e.key_generation >= best_patch->key_generation)) {
                    best_patch = std::addressof(e);
                }
            } else {
                if (best_base == nullptr ||
                    e.cnmt_version > best_base->cnmt_version ||
                    (e.cnmt_version == best_base->cnmt_version && e.has_logo && !best_base->has_logo)) {
                    best_base = std::addressof(e);
                }
            }
        }

        const u32 active_handle = GetActiveVirtualHandle(state);
        if (best_base != nullptr && out_base_path != nullptr && base_size >= 32) {
            std::snprintf(out_base_path, base_size, "@GcS%08x:/%s", active_handle, best_base->filename);
        }
        /* Priorizar Patch externo instalado en microSD si fue validado y registrado para este titulo y montaje */
        bool has_ext_patch = false;
        if (best_base != nullptr && out_patch_path != nullptr && patch_size >= 32) {
            has_ext_patch = LookupExternalPatch(target_program_id, active_handle, out_patch_path, patch_size);
        }
        if (!has_ext_patch && best_patch != nullptr && out_patch_path != nullptr && patch_size >= 32) {
            std::snprintf(out_patch_path, patch_size, "@GcS%08x:/%s", active_handle, best_patch->filename);
        }
        return (best_base != nullptr || best_patch != nullptr || has_ext_patch);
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
            const bool is_patch = (e.cnmt_meta_type == static_cast<u8>(ncm::ContentMetaType::Patch)) ||
                                  (e.cnmt_meta_type == 0 && e.has_romfs_patch);
            const bool is_html  = (e.cnmt_content_type == static_cast<u8>(ncm::ContentType::HtmlDocument));
            if (is_patch) {
                const bool prev_html = (best_patch != nullptr && best_patch->cnmt_content_type == static_cast<u8>(ncm::ContentType::HtmlDocument));
                if (best_patch == nullptr ||
                    (is_html && !prev_html) ||
                    (is_html == prev_html && e.cnmt_version > best_patch->cnmt_version) ||
                    (is_html == prev_html && e.cnmt_version == best_patch->cnmt_version && e.key_generation >= best_patch->key_generation)) {
                    best_patch = std::addressof(e);
                }
            } else {
                const bool prev_html = (best_base != nullptr && best_base->cnmt_content_type == static_cast<u8>(ncm::ContentType::HtmlDocument));
                if (best_base == nullptr ||
                    (is_html && !prev_html) ||
                    (is_html == prev_html && e.cnmt_version > best_base->cnmt_version) ||
                    (is_html == prev_html && e.cnmt_version == best_base->cnmt_version &&
                     ((e.distribution_type == 1 && best_base->distribution_type != 1) ||
                      (e.distribution_type == best_base->distribution_type && e.file_size > best_base->file_size)))) {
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
            if (e.cnmt_content_type == static_cast<u8>(ncm::ContentType::DeltaFragment)) {
                continue;
            }
            if (e.program_id == target_program_id && e.content_type == want_ct) {
                if (best == nullptr) {
                    best = std::addressof(e);
                    continue;
                }
                if (target_ct == fssystem::NcaHeader::ContentType::Program) {
                    const bool e_patch = (e.cnmt_meta_type == static_cast<u8>(ncm::ContentMetaType::Patch)) || (e.cnmt_meta_type == 0 && e.has_romfs_patch);
                    const bool b_patch = (best->cnmt_meta_type == static_cast<u8>(ncm::ContentMetaType::Patch)) || (best->cnmt_meta_type == 0 && best->has_romfs_patch);
                    if ((e_patch && !b_patch) ||
                        (e_patch == b_patch && e.cnmt_version > best->cnmt_version) ||
                        (e_patch == b_patch && e.cnmt_version == best->cnmt_version && e.key_generation > best->key_generation)) {
                        best = std::addressof(e);
                    }
                } else {
                    /* Para Control, Meta, Manual y DLC/Data: elegir siempre la mayor version CNMT (desempate por key_gen y tamano). */
                    if (e.cnmt_version > best->cnmt_version ||
                        (e.cnmt_version == best->cnmt_version && e.key_generation > best->key_generation) ||
                        (e.cnmt_version == best->cnmt_version && e.key_generation == best->key_generation && e.file_size > best->file_size)) {
                        best = std::addressof(e);
                    }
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
            constexpr s64 MaxVgcLogBytes = 2 * 1024 * 1024; /* Rotacion automatica a 2 MB */
            if (size >= MaxVgcLogBytes) {
                fsFileClose(&f);
                FsFileSystem sd_fs{};
                if (R_SUCCEEDED(fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                    fsFsDeleteFile(std::addressof(sd_fs), "/atmosphere/logs/vgc_debug.log.1");
                    fsFsRenameFile(std::addressof(sd_fs), "/atmosphere/logs/vgc_debug.log", "/atmosphere/logs/vgc_debug.log.1");
                    fsFsCreateFile(std::addressof(sd_fs), "/atmosphere/logs/vgc_debug.log", 0, 0);
                    fsFsClose(std::addressof(sd_fs));
                }
                if (R_SUCCEEDED(mitm::fs::OpenSdFile(&f, "/atmosphere/logs/vgc_debug.log", FsOpenMode_Write | FsOpenMode_Append))) {
                    fsFileWrite(&f, 0, line, static_cast<u64>(total), FsWriteOption_Flush);
                    fsFileClose(&f);
                }
                return;
            }
            fsFileWrite(&f, size, line, static_cast<u64>(total), FsWriteOption_Flush);
        }
        fsFileClose(&f);
    }

    VirtualGameCardStorage::VirtualGameCardStorage(const char *path, u64 base_offset, u64 size, u32 bound_handle)
        : m_sd_split(), m_is_open(false), m_is_usb(false), m_usb_file(), m_base_offset(base_offset), m_size(size), m_bound_handle(bound_handle) {
        std::memset(m_path, 0, sizeof(m_path));
        if (path != nullptr) {
            std::strncpy(m_path, path, sizeof(m_path) - 1);
        }
        if (usb::IsUsbPath(m_path)) {
            m_is_usb = true;
            m_usb_file = usb::OpenUsbFileCached(m_path);
            if (m_usb_file != nullptr) {
                m_is_open = true;
            } else {
                VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage fallo al abrir USB '%s' (off=0x%llX sz=0x%llX)",
                       m_path[0] ? m_path : "(null)", static_cast<unsigned long long>(base_offset), static_cast<unsigned long long>(size));
            }
            return;
        }
        auto sp = std::make_shared<SplitSdFileImpl>();
        if (sp != nullptr && sp->Open(m_path)) {
            m_sd_split = std::move(sp);
            m_is_open  = true;
        } else {
            VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage fallo al abrir SD '%s'", m_path[0] ? m_path : "(null)");
        }
    }

    VirtualGameCardStorage::~VirtualGameCardStorage() {
        if (m_is_open) {
            m_sd_split.reset();
            m_usb_file.reset();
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
            size_t read_bytes = 0;
            Result usb_rc = (m_usb_file != nullptr)
                ? usb::ReadUsbFile(*m_usb_file, target_offset, buffer, size, std::addressof(read_bytes))
                : ams::fs::ResultTargetNotFound();

            /* Reapertura transparente tras despertar de Sleep Mode o micro-reset del puente USB (espera hasta 4.5-5s) */
            if (R_FAILED(usb_rc) && m_path[0] != '\0') {
                for (int w = 0; w < 45; w++) {
                    if (m_bound_handle != 0 && g_active_vgc_handle.load(std::memory_order_acquire) != m_bound_handle) {
                        R_THROW(ams::fs::ResultGameCardPreconditionViolation());
                    }
                    if (usb::HasUsableVolume()) {
                        auto reopened = usb::OpenUsbFileCached(m_path);
                        if (reopened != nullptr) {
                            m_usb_file = std::move(reopened);
                            read_bytes = 0;
                            usb_rc = usb::ReadUsbFile(*m_usb_file, target_offset, buffer, size, std::addressof(read_bytes));
                            if (R_SUCCEEDED(usb_rc)) {
                                VgcLog("[mitm][VGC] Reapertura USB transparente OK tras reanudacion ('%s', w=%d)", m_path, w);
                                break;
                            }
                        }
                    }
                    const bool reconnecting = usb::IsUsbReconnecting();
                    if (!reconnecting && !usb::HasUsableVolume() && w >= 4) {
                        break;
                    }
                    if (!reconnecting && w >= 10) {
                        break;
                    }
                    os::SleepThread(TimeSpan::FromMilliSeconds(150));
                }
            }

            if (R_FAILED(usb_rc)) {
                const u32 n = m_err_log_count.fetch_add(1, std::memory_order_relaxed);
                if (n < 16) {
                    VgcLog("[mitm][VGC][ERR] VirtualGameCardStorage::Read USB fallo off=0x%llX sz=%zu rc=0x%X (#%u)",
                           static_cast<unsigned long long>(target_offset), size, usb_rc.GetValue(), n + 1);
                }
                R_RETURN(usb_rc);
            }
            if (read_bytes < size) {
                std::memset(static_cast<u8 *>(buffer) + read_bytes, 0, size - read_bytes);
            }
            R_SUCCEED();
        }
        R_UNLESS(m_sd_split != nullptr, ams::fs::ResultTargetNotFound());
        size_t read_bytes = 0;
        R_TRY(m_sd_split->Read(target_offset, buffer, size, std::addressof(read_bytes)));
        /* Soporte para XCI trimeados: si una lectura toca el relleno final recortado (0x200 B), rellenar con ceros */
        if (read_bytes < size) {
            std::memset(static_cast<u8 *>(buffer) + read_bytes, 0, size - read_bytes);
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
    /* Canal de control en RAM (@VgcCtrl:/) y sonda directa (@VgcProbe:/) */
    /* ------------------------------------------------------------------ */
    namespace {

        constexpr u32 VgcCtrlSeqMagic = 0x51434756u; /* 'VGCQ' */

        #pragma pack(push, 1)
        struct VgcCtrlSeqWire {
            u32 magic;
            u32 cmd_seq;
            u32 status_seq;
            u32 usb_notify_seq;
            u32 mounted_seq;
            u32 active_handle;
        };
        #pragma pack(pop)
        static_assert(sizeof(VgcCtrlSeqWire) == 24);

        constinit os::SdkMutex     g_vgc_ctrl_lock;
        constinit u8               g_vgc_ctrl_cmd_buf[1024]    = {};
        constinit size_t           g_vgc_ctrl_cmd_len          = 0;
        constinit u8               g_vgc_ctrl_status_buf[1024] = {};
        constinit size_t           g_vgc_ctrl_status_len       = 0;
        MountedState               g_vgc_ctrl_mounted          = {};
        constinit bool             g_vgc_ctrl_mounted_has      = false;
        constinit bool             g_vgc_ctrl_mounted_dirty    = false;
        constinit std::atomic<u32> g_vgc_ctrl_cmd_seq{0};
        constinit std::atomic<u32> g_vgc_ctrl_status_seq{0};
        constinit std::atomic<u32> g_vgc_ctrl_mounted_seq{0};

        enum class VgcCtrlSlot {
            Seq,
            Cmd,
            Status,
            Mounted,
        };

        class VgcCtrlFile final : public ams::fs::fsa::IFile {
            private:
                VgcCtrlSlot m_slot;
                bool        m_writable;
                u8          m_write_staging[1024];
                size_t      m_write_len;
                bool        m_write_dirty;
            public:
                VgcCtrlFile(VgcCtrlSlot slot, bool writable)
                    : m_slot(slot), m_writable(writable), m_write_staging{}, m_write_len(0), m_write_dirty(false) {}
                virtual ~VgcCtrlFile() override {
                    if (m_writable && m_write_dirty) {
                        CommitStaging();
                    }
                }
                virtual ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return ams::sf::cmif::InvalidDomainObjectId;
                }
            private:
                void CommitStaging() {
                    m_write_dirty = false;
                    bool wake_watcher = false;
                    {
                        std::scoped_lock lk(g_vgc_ctrl_lock);
                        switch (m_slot) {
                            case VgcCtrlSlot::Cmd:
                                if (m_write_len > 0 && m_write_len <= sizeof(g_vgc_ctrl_cmd_buf)) {
                                    std::memcpy(g_vgc_ctrl_cmd_buf, m_write_staging, m_write_len);
                                    g_vgc_ctrl_cmd_len = m_write_len;
                                    g_vgc_ctrl_cmd_seq.fetch_add(1, std::memory_order_acq_rel);
                                }
                                break;
                            case VgcCtrlSlot::Status:
                                if (m_write_len > 0 && m_write_len <= sizeof(g_vgc_ctrl_status_buf)) {
                                    std::memcpy(g_vgc_ctrl_status_buf, m_write_staging, m_write_len);
                                    g_vgc_ctrl_status_len = m_write_len;
                                    g_vgc_ctrl_status_seq.fetch_add(1, std::memory_order_acq_rel);
                                }
                                break;
                            case VgcCtrlSlot::Mounted:
                                if (m_write_len == sizeof(MountedState)) {
                                    MountedState tmp{};
                                    std::memcpy(std::addressof(tmp), m_write_staging, sizeof(tmp));
                                    if (tmp.magic == 0x5647434Du) {
                                        tmp.xci_path[sizeof(tmp.xci_path) - 1] = '\0';
                                        g_vgc_ctrl_mounted       = tmp;
                                        g_vgc_ctrl_mounted_has   = true;
                                        g_vgc_ctrl_mounted_dirty = true;
                                        g_vgc_ctrl_mounted_seq.fetch_add(1, std::memory_order_acq_rel);
                                        wake_watcher = true;
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                    }
                    if (wake_watcher) {
                        NotifyVgcStateChanged();
                    }
                }
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultNullptrArgument());
                    R_UNLESS(offset >= 0, ams::fs::ResultInvalidOffset());
                    if (m_slot == VgcCtrlSlot::Seq) {
                        VgcCtrlSeqWire w{};
                        w.magic          = VgcCtrlSeqMagic;
                        w.cmd_seq        = g_vgc_ctrl_cmd_seq.load(std::memory_order_acquire);
                        w.status_seq     = g_vgc_ctrl_status_seq.load(std::memory_order_acquire);
                        w.usb_notify_seq = usb::GetLatestUsbNotifySeq();
                        w.mounted_seq    = g_vgc_ctrl_mounted_seq.load(std::memory_order_acquire);
                        w.active_handle  = g_active_vgc_handle.load(std::memory_order_acquire);
                        const size_t uoff = static_cast<size_t>(offset);
                        if (uoff >= sizeof(w)) { *out = 0; R_SUCCEED(); }
                        const size_t n = std::min<size_t>(size, sizeof(w) - uoff);
                        std::memcpy(buffer, reinterpret_cast<const u8 *>(std::addressof(w)) + uoff, n);
                        *out = n;
                        R_SUCCEED();
                    }
                    std::scoped_lock lk(g_vgc_ctrl_lock);
                    const u8 *src = nullptr;
                    size_t src_len = 0;
                    if (m_slot == VgcCtrlSlot::Cmd) {
                        src     = g_vgc_ctrl_cmd_buf;
                        src_len = g_vgc_ctrl_cmd_len;
                    } else if (m_slot == VgcCtrlSlot::Status) {
                        src     = g_vgc_ctrl_status_buf;
                        src_len = g_vgc_ctrl_status_len;
                    } else if (m_slot == VgcCtrlSlot::Mounted) {
                        src     = reinterpret_cast<const u8 *>(std::addressof(g_vgc_ctrl_mounted));
                        src_len = g_vgc_ctrl_mounted_has ? sizeof(MountedState) : 0;
                    }
                    const size_t uoff = static_cast<size_t>(offset);
                    if (src == nullptr || uoff >= src_len) { *out = 0; R_SUCCEED(); }
                    const size_t n = std::min<size_t>(size, src_len - uoff);
                    std::memcpy(buffer, src + uoff, n);
                    *out = n;
                    R_SUCCEED();
                }
                virtual Result DoGetSize(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultNullptrArgument());
                    if (m_slot == VgcCtrlSlot::Seq) {
                        *out = static_cast<s64>(sizeof(VgcCtrlSeqWire));
                        R_SUCCEED();
                    }
                    std::scoped_lock lk(g_vgc_ctrl_lock);
                    if (m_slot == VgcCtrlSlot::Cmd)     { *out = static_cast<s64>(g_vgc_ctrl_cmd_len); R_SUCCEED(); }
                    if (m_slot == VgcCtrlSlot::Status)  { *out = static_cast<s64>(g_vgc_ctrl_status_len); R_SUCCEED(); }
                    if (m_slot == VgcCtrlSlot::Mounted) { *out = g_vgc_ctrl_mounted_has ? static_cast<s64>(sizeof(MountedState)) : 0; R_SUCCEED(); }
                    *out = 0;
                    R_SUCCEED();
                }
                virtual Result DoWrite(s64 offset, const void *buffer, size_t size, const ams::fs::WriteOption &option) override {
                    R_UNLESS(m_writable && m_slot != VgcCtrlSlot::Seq, ams::fs::ResultUnsupportedOperation());
                    R_UNLESS(offset >= 0 && static_cast<u64>(offset) <= sizeof(m_write_staging) && size <= sizeof(m_write_staging) - static_cast<u64>(offset), ams::fs::ResultOutOfRange());
                    if (size > 0) {
                        std::memcpy(m_write_staging + static_cast<size_t>(offset), buffer, size);
                        const size_t end = static_cast<size_t>(offset) + size;
                        if (end > m_write_len) m_write_len = end;
                        m_write_dirty = true;
                    }
                    if (option.HasFlushFlag()) {
                        CommitStaging();
                    }
                    R_SUCCEED();
                }
                virtual Result DoFlush() override {
                    if (m_writable && m_write_dirty) {
                        CommitStaging();
                    }
                    R_SUCCEED();
                }
                virtual Result DoSetSize(s64 size) override {
                    R_UNLESS(m_writable && m_slot != VgcCtrlSlot::Seq, ams::fs::ResultUnsupportedOperation());
                    if (size == 0) {
                        m_write_len   = 0;
                        m_write_dirty = false;
                        bool wake_watcher = false;
                        {
                            std::scoped_lock lk(g_vgc_ctrl_lock);
                            if (m_slot == VgcCtrlSlot::Cmd)     { g_vgc_ctrl_cmd_len = 0; }
                            if (m_slot == VgcCtrlSlot::Status)  { g_vgc_ctrl_status_len = 0; }
                            if (m_slot == VgcCtrlSlot::Mounted) {
                                g_vgc_ctrl_mounted_has   = false;
                                g_vgc_ctrl_mounted_dirty = true;
                                std::memset(std::addressof(g_vgc_ctrl_mounted), 0, sizeof(g_vgc_ctrl_mounted));
                                g_vgc_ctrl_mounted_seq.fetch_add(1, std::memory_order_acq_rel);
                                wake_watcher = true;
                            }
                        }
                        if (wake_watcher) NotifyVgcStateChanged();
                    }
                    R_SUCCEED();
                }
                virtual Result DoOperateRange(void *, size_t, ams::fs::OperationId, s64, s64, const void *, size_t) override {
                    R_THROW(ams::fs::ResultUnsupportedOperation());
                }
        };

        class VgcCtrlVirtualFileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                static bool MatchSlot(const char *p, VgcCtrlSlot *out_slot) {
                    if (!p) return false;
                    while (*p == '/') p++;
                    if (std::strcmp(p, "seq.bin") == 0)     { *out_slot = VgcCtrlSlot::Seq;     return true; }
                    if (std::strcmp(p, "cmd.bin") == 0)     { *out_slot = VgcCtrlSlot::Cmd;     return true; }
                    if (std::strcmp(p, "status.bin") == 0)  { *out_slot = VgcCtrlSlot::Status;  return true; }
                    if (std::strcmp(p, "mounted.bin") == 0) { *out_slot = VgcCtrlSlot::Mounted; return true; }
                    return false;
                }
                virtual Result DoCreateFile(const ams::fs::Path &, s64, int) override { R_SUCCEED(); }
                virtual Result DoDeleteFile(const ams::fs::Path &path) override {
                    VgcCtrlSlot slot{};
                    R_UNLESS(MatchSlot(path.GetString(), std::addressof(slot)), ams::fs::ResultPathNotFound());
                    bool wake_watcher = false;
                    {
                        std::scoped_lock lk(g_vgc_ctrl_lock);
                        if (slot == VgcCtrlSlot::Cmd) {
                            g_vgc_ctrl_cmd_len = 0;
                        } else if (slot == VgcCtrlSlot::Status) {
                            g_vgc_ctrl_status_len = 0;
                        } else if (slot == VgcCtrlSlot::Mounted) {
                            g_vgc_ctrl_mounted_has   = false;
                            g_vgc_ctrl_mounted_dirty = true;
                            std::memset(std::addressof(g_vgc_ctrl_mounted), 0, sizeof(g_vgc_ctrl_mounted));
                            g_vgc_ctrl_mounted_seq.fetch_add(1, std::memory_order_acq_rel);
                            wake_watcher = true;
                        }
                    }
                    if (wake_watcher) NotifyVgcStateChanged();
                    R_SUCCEED();
                }
                virtual Result DoCreateDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameFile(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameDirectory(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCommit() override { R_SUCCEED(); }
                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &) override { *out = 4096; R_SUCCEED(); }
                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &) override { *out = 4096; R_SUCCEED(); }
                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    VgcCtrlSlot slot{};
                    R_UNLESS(MatchSlot(path.GetString(), std::addressof(slot)), ams::fs::ResultPathNotFound());
                    *out = ams::fs::DirectoryEntryType_File;
                    R_SUCCEED();
                }
                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    VgcCtrlSlot slot{};
                    R_UNLESS(MatchSlot(path.GetString(), std::addressof(slot)), ams::fs::ResultPathNotFound());
                    const bool writable = (static_cast<u32>(mode) & static_cast<u32>(ams::fs::OpenMode_Write)) != 0;
                    if (writable && slot == VgcCtrlSlot::Seq) {
                        R_THROW(ams::fs::ResultInvalidOpenMode());
                    }
                    *out_file = std::make_unique<VgcCtrlFile>(slot, writable);
                    R_UNLESS(*out_file != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    R_SUCCEED();
                }
                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *, const ams::fs::Path &, ams::fs::OpenDirectoryMode) override {
                    R_THROW(ams::fs::ResultUnsupportedOperation());
                }
        };

        bool ParseVgcProbePath(const char *probe_path, u64 *out_off, u64 *out_sz, char *out_xci, size_t out_xci_sz) {
            if (!probe_path || std::strncmp(probe_path, "@VgcProbe:/", 11) != 0) return false;
            const char *p = probe_path + 11;
            const char *c1 = std::strchr(p, ':');
            if (!c1 || c1 == p) return false;
            const char *c2 = std::strchr(c1 + 1, ':');
            if (!c2 || c2 == c1 + 1) return false;
            const char *xci = c2 + 1;
            if (*xci == '\0') return false;

            auto parse_hex64 = [](const char *s, const char *end, u64 *out) -> bool {
                u64 v = 0;
                if (s >= end || (end - s) > 16) return false;
                for (const char *q = s; q < end; q++) {
                    u64 d = 0;
                    if (*q >= '0' && *q <= '9') d = static_cast<u64>(*q - '0');
                    else if (*q >= 'a' && *q <= 'f') d = static_cast<u64>(*q - 'a' + 10);
                    else if (*q >= 'A' && *q <= 'F') d = static_cast<u64>(*q - 'A' + 10);
                    else return false;
                    v = (v << 4) | d;
                }
                *out = v;
                return true;
            };
            u64 off = 0, sz = 0;
            if (!parse_hex64(p, c1, std::addressof(off)) || !parse_hex64(c1 + 1, c2, std::addressof(sz))) return false;
            if (sz < 0xC00) return false;
            if (out_off) *out_off = off;
            if (out_sz)  *out_sz  = sz;
            if (out_xci && out_xci_sz > 0) {
                std::strncpy(out_xci, xci, out_xci_sz - 1);
                out_xci[out_xci_sz - 1] = '\0';
            }
            return true;
        }

    }

    bool IsVgcCtrlPath(const char *path) {
        return path != nullptr && std::strncmp(path, "@VgcCtrl:", 9) == 0;
    }

    bool TryHandleVgcCtrlPath(const char *path, u64 program_id, Result *out_rc) {
        if (!path || !out_rc) return false;
        if (std::strcmp(path, "@VgcCtrl:non_vgc") == 0) {
            MarkProgramLaunchedNonVgc(program_id);
            *out_rc = ams::fs::ResultPathNotFound();
            return true;
        }
        if (std::strcmp(path, "@VgcCtrl:clear_non_vgc") == 0) {
            ClearProgramLaunchedNonVgc(program_id);
            *out_rc = ams::fs::ResultPathNotFound();
            return true;
        }
        return false;
    }

    Result OpenVgcCtrlFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(path != nullptr && out_fs != nullptr, ams::fs::ResultInvalidArgument());
        auto vfs = std::make_shared<VgcCtrlVirtualFileSystem>();
        R_UNLESS(vfs != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        *out_fs = std::move(vfs);
        R_SUCCEED();
    }

    void ClearRamMountedStateFromUsbDrop() {
        {
            std::scoped_lock lk(g_vgc_ctrl_lock);
            g_vgc_ctrl_mounted_has   = false;
            g_vgc_ctrl_mounted_dirty = true;
            std::memset(std::addressof(g_vgc_ctrl_mounted), 0, sizeof(g_vgc_ctrl_mounted));
            g_vgc_ctrl_status_len    = 0;
            g_vgc_ctrl_mounted_seq.fetch_add(1, std::memory_order_acq_rel);
        }
        InvalidateMountedStateCache();
        NotifyVgcStateChanged();
    }

    bool IsVgcProbePath(const char *path) {
        return path != nullptr && std::strncmp(path, "@VgcProbe:/", 11) == 0;
    }

    Result GetVgcProbeProgramId(const char *probe_path, u64 *out_program_id) {
        R_UNLESS(out_program_id != nullptr, ams::fs::ResultNullptrArgument());
        u64 off = 0, sz = 0;
        char xci_path[512] = {};
        R_UNLESS(ParseVgcProbePath(probe_path, std::addressof(off), std::addressof(sz), xci_path, sizeof(xci_path)), ams::fs::ResultInvalidPathFormat());

        auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
        R_UNLESS(nca_creator != nullptr, ams::fs::ResultNotInitialized());

        auto raw_st = std::make_shared<VirtualGameCardStorage>(xci_path, off, sz, 0);
        R_UNLESS(raw_st != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        std::shared_ptr<fssystem::NcaReader> reader;
        R_TRY(nca_creator->CreateNcaReader(std::addressof(reader), std::move(raw_st)));
        *out_program_id = reader->GetProgramId();
        R_SUCCEED();
    }

    Result OpenVgcProbeNcaFileSystem(const char *probe_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(out_fs != nullptr, ams::fs::ResultNullptrArgument());
        u64 off = 0, sz = 0;
        char xci_path[512] = {};
        R_UNLESS(ParseVgcProbePath(probe_path, std::addressof(off), std::addressof(sz), xci_path, sizeof(xci_path)), ams::fs::ResultInvalidPathFormat());

        auto *nca_creator = fssystem::GetVgcStorageOnNcaCreator();
        R_UNLESS(nca_creator != nullptr, ams::fs::ResultNotInitialized());

        auto raw_st = std::make_shared<VirtualGameCardStorage>(xci_path, off, sz, 0);
        R_UNLESS(raw_st != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        std::shared_ptr<fssystem::NcaReader> reader;
        R_TRY(nca_creator->CreateNcaReader(std::addressof(reader), std::move(raw_st)));

        s32 fs_index = 0;
        R_TRY(ResolveNcaPartitionIndexForProxyType(*reader, file_system_proxy_type, std::addressof(fs_index)));

        std::shared_ptr<ams::fs::IStorage> storage;
        fssystem::NcaFsHeaderReader fs_hdr;
        R_TRY(CreateNcaSectionStorageInternal(std::addressof(storage), std::addressof(fs_hdr), nullptr, std::move(reader), fs_index, "@VgcProbe"));
        R_TRY(MountFileSystemFromNcaStorage(std::move(storage), fs_hdr.GetFsType(), out_fs, "@VgcProbe"));
        R_SUCCEED();
    }

    /* ------------------------------------------------------------------ */
    /* Notificador de eventos GameCard (fsp-srv cmd 501) por software     */
    /* ------------------------------------------------------------------ */
    namespace {

        constexpr size_t MaxEventNotifiers = 16;
        constinit os::SdkMutex g_notifier_lock;
        VirtualGameCardEventNotifier *g_notifiers[MaxEventNotifiers] = {};
        bool g_watcher_started = false;
        os::ThreadType g_watcher_thread;
        alignas(os::ThreadStackAlignment) u8 g_watcher_stack[16_KB];
        os::Event g_vgc_reload_event(os::EventClearMode_AutoClear);
        constinit std::atomic<u32> g_vgc_burst_ticks{0};
        constinit std::atomic<s64> g_vgc_last_ram_ctrl_tick{0};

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
            u32  sd_poll_div    = 0;

            /* Inicializar cache RAM de MountedState en estado vacio para evitar lecturas SD repetitivas. */
            UpdateMountedStateCache(false, nullptr);

            while (true) {
                /* Espera dirigida por evento (@VgcCtrl:/ o @VgcPoke:/) con respaldo lento de 3000 ms en reposo
                 * (0 lecturas SD durante juego activo; 25 ms unicamente en expulsion o rafaga tras cambio VGC). */
                const bool fast_poll = g_vgc_eject_pending.load(std::memory_order_acquire) ||
                                       (g_vgc_burst_ticks.load(std::memory_order_acquire) > 0);
                const bool poked = g_vgc_reload_event.TimedWait(
                    fast_poll ? TimeSpan::FromMilliSeconds(25) : TimeSpan::FromMilliSeconds(3000));
                if (poked) {
                    g_vgc_burst_ticks.store(60u, std::memory_order_release); /* ~1.5 s de seguimiento rapido */
                } else {
                    if (sdmon::IsHomePriorityActive()) {
                        sdmon::PollHomePriorityStallDiag();
                        os::SleepThread(TimeSpan::FromMilliSeconds(50));
                        continue;
                    }
                    u32 bt = g_vgc_burst_ticks.load(std::memory_order_relaxed);
                    if (bt > 0) g_vgc_burst_ticks.store(bt - 1u, std::memory_order_relaxed);
                }

                MountedState st{};
                bool cur_mounted = false;
                bool used_ram_ctrl = false;
                {
                    std::scoped_lock clk(g_vgc_ctrl_lock);
                    if (g_vgc_ctrl_mounted_dirty) {
                        g_vgc_ctrl_mounted_dirty = false;
                        cur_mounted = g_vgc_ctrl_mounted_has;
                        if (cur_mounted) st = g_vgc_ctrl_mounted;
                        used_ram_ctrl = true;
                        g_vgc_last_ram_ctrl_tick.store(os::GetSystemTick().GetInt64Value(), std::memory_order_release);
                    }
                }
                if (!used_ram_ctrl) {
                    /* Evitar lecturas SD repetitivas cada 25 ms durante la ventana activa tras una actualizacion RAM
                     * (elimina contencion SD con ns/ncm y evita sobrescribir RAM con SD aun en rename). */
                    sd_poll_div++;
                    const s64 last_ram_tick = g_vgc_last_ram_ctrl_tick.load(std::memory_order_acquire);
                    const bool recent_ram_update = (last_ram_tick != 0) &&
                        ((os::GetSystemTick() - os::Tick(last_ram_tick)).ToTimeSpan() < TimeSpan::FromSeconds(2));
                    const bool do_sd_fallback = (poked && !recent_ram_update) ||
                                                (!fast_poll) ||
                                                (!recent_ram_update && (sd_poll_div % 20u) == 0u);
                    if (do_sd_fallback) {
                        /* Respaldo SD para clientes externos (CardsNX/HomeNX) y sincronizacion inicial */
                        cur_mounted = ReadVirtualMountedStateFromSd(std::addressof(st));
                        std::scoped_lock clk(g_vgc_ctrl_lock);
                        if (!g_vgc_ctrl_mounted_dirty) {
                            g_vgc_ctrl_mounted_has = cur_mounted;
                            if (cur_mounted) {
                                g_vgc_ctrl_mounted = st;
                            } else {
                                std::memset(std::addressof(g_vgc_ctrl_mounted), 0, sizeof(g_vgc_ctrl_mounted));
                            }
                        }
                    } else {
                        std::scoped_lock clk(g_vgc_ctrl_lock);
                        cur_mounted = g_vgc_ctrl_mounted_has;
                        if (cur_mounted) st = g_vgc_ctrl_mounted;
                    }
                }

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

                    /* Invalidar siempre indice NCA, cache HFS0/cabecera, TitleKeys, ExternalPatches, DeviceId y dedup */
                    {
                        std::scoped_lock nlk(g_nca_index_lock);
                        g_nca_index_valid = false;
                        g_nca_index_handle = 0;
                        g_nca_index_entries.clear();
                        g_nca_index_xci_path[0] = '\0';
                    }
                    ClearExternalPatches();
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
            bool registered = false;
            {
                std::scoped_lock lk(g_notifier_lock);
                for (size_t i = 0; i < MaxEventNotifiers; i++) {
                    if (g_notifiers[i] == nullptr) {
                        g_notifiers[i] = n;
                        registered = true;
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
            if (!registered) {
                VgcLog("[mitm][VGC][ERR] MaxEventNotifiers (%zu) lleno; notificador GameCard descartado", MaxEventNotifiers);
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
