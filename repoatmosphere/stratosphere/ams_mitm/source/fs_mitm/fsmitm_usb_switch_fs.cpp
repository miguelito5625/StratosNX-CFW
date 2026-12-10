/*
 * fsmitm_usb_switch_fs.cpp — Capa UnionFS / Overlay transparente microSD + USB (cero-copia para ports)
 *
 * Prioridad de capas para rutas elegibles (ej. /switch/<Port>/... o /<PortDataDir>/...):
 *   1. microSD real (m_sd_fs): todas las apps y carpetas que ya residen en microSD tienen prioridad absoluta.
 *   2. Overlay CoW en microSD (/atmosphere/vgc_usb_overlay/...): almacena unicamente escrituras/configs/saves
 *      pequenos generados por ports ubicados en USB, evitando escribir/corromper el USB y permitiendo que
 *      incluso discos NTFS (solo lectura) guarden partidas y configuraciones sin errores.
 *   3. USB (fsmitm_usb): lectura directa cero-copia de .nro, RomFS y archivos de datos pesados (GBs).
 *
 * Cuando no hay ningun USB montado, todas las llamadas se reenvian en O(1) (1 carga atomica) a m_sd_fs.
 */
#include "fsmitm_usb_switch_fs.hpp"
#include "fsmitm_usb.hpp"
#include "fsmitm_vgc.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ams::mitm::fs {

    namespace {

        constexpr const char CowRootPrefix[]      = "/atmosphere/vgc_usb_overlay";
        constexpr const char WhiteoutNamePrefix[] = ".vgcwh.";
        constexpr u64        MaxCowCopyFileSize   = 64ULL * 1024ULL * 1024ULL; /* 64 MB max para Copy-on-Write */
        constexpr size_t     CowCopyChunkSize     = 64u * 1024u;               /* 64 KB en heap */

        bool StrCaseEqLocal(const char *a, const char *b) {
            if (!a || !b) return false;
            while (*a && *b) {
                if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) {
                    return false;
                }
                ++a;
                ++b;
            }
            return *a == '\0' && *b == '\0';
        }

        bool StartsWithWhiteout(const char *name) {
            return name != nullptr && std::strncmp(name, WhiteoutNamePrefix, sizeof(WhiteoutNamePrefix) - 1) == 0;
        }

        Result MakeNormalizedFsPath(ams::fs::Path *out, const char *raw) {
            R_TRY(out->Initialize(raw));
            R_RETURN(out->Normalize(ams::fs::PathFlags{}));
        }

        /* Extrae el primer y segundo segmento de una ruta normalizada ("/seg1/seg2/..."). */
        void ExtractTopSegments(const char *path, char *seg1, size_t seg1_sz, char *seg2, size_t seg2_sz) {
            if (seg1 && seg1_sz > 0) seg1[0] = '\0';
            if (seg2 && seg2_sz > 0) seg2[0] = '\0';
            if (!path) return;
            const char *p = path;
            while (*p == '/') p++;
            if (*p == '\0') return;

            const char *s1_end = std::strchr(p, '/');
            const size_t len1 = s1_end ? static_cast<size_t>(s1_end - p) : std::strlen(p);
            if (seg1 && seg1_sz > 1 && len1 > 0) {
                const size_t n = std::min(len1, seg1_sz - 1);
                std::memcpy(seg1, p, n);
                seg1[n] = '\0';
            }
            if (!s1_end) return;

            p = s1_end;
            while (*p == '/') p++;
            if (*p == '\0') return;

            const char *s2_end = std::strchr(p, '/');
            const size_t len2 = s2_end ? static_cast<size_t>(s2_end - p) : std::strlen(p);
            if (seg2 && seg2_sz > 1 && len2 > 0) {
                const size_t n = std::min(len2, seg2_sz - 1);
                std::memcpy(seg2, p, n);
                seg2[n] = '\0';
            }
        }

        bool BuildCowPathString(const char *sd_path, char *out, size_t out_sz) {
            if (!sd_path || !out || out_sz < 64) return false;
            const char *p = sd_path;
            while (*p == '/') p++;
            int n = 0;
            if (*p == '\0') {
                n = std::snprintf(out, out_sz, "%s", CowRootPrefix);
            } else {
                n = std::snprintf(out, out_sz, "%s/%s", CowRootPrefix, p);
            }
            return n > 0 && static_cast<size_t>(n) < out_sz;
        }

        /* Construye la ruta del marcador whiteout: "/atmosphere/vgc_usb_overlay/<parent>/.vgcwh.<leaf>" */
        bool BuildWhiteoutPathString(const char *sd_path, char *out, size_t out_sz) {
            if (!sd_path || !out || out_sz < 80) return false;
            const char *p = sd_path;
            while (*p == '/') p++;
            size_t len = std::strlen(p);
            while (len > 0 && p[len - 1] == '/') len--;
            if (len == 0) return false;

            const char *last_slash = nullptr;
            for (size_t i = 0; i < len; i++) {
                if (p[i] == '/') last_slash = p + i;
            }
            int n = 0;
            if (!last_slash) {
                n = std::snprintf(out, out_sz, "%s/%s%.*s",
                                  CowRootPrefix, WhiteoutNamePrefix, static_cast<int>(len), p);
            } else {
                const size_t parent_len = static_cast<size_t>(last_slash - p);
                const char *leaf = last_slash + 1;
                const size_t leaf_len = len - parent_len - 1;
                if (leaf_len == 0) return false;
                n = std::snprintf(out, out_sz, "%s/%.*s/%s%.*s",
                                  CowRootPrefix, static_cast<int>(parent_len), p,
                                  WhiteoutNamePrefix, static_cast<int>(leaf_len), leaf);
            }
            return n > 0 && static_cast<size_t>(n) < out_sz;
        }

        class UsbOverlayMergedDirectory final : public ams::fs::fsa::IDirectory {
            private:
                std::vector<ams::fs::DirectoryEntry> m_entries;
                size_t m_index;
            public:
                explicit UsbOverlayMergedDirectory(std::vector<ams::fs::DirectoryEntry> &&entries)
                    : m_entries(std::move(entries)), m_index(0) {}

                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return sf::cmif::InvalidDomainObjectId;
                }
            protected:
                virtual Result DoRead(s64 *out_count, ams::fs::DirectoryEntry *out_entries, s64 max_entries) override {
                    R_UNLESS(out_count != nullptr && max_entries >= 0, ams::fs::ResultInvalidArgument());
                    s64 n = 0;
                    while (n < max_entries && m_index < m_entries.size()) {
                        out_entries[n++] = m_entries[m_index++];
                    }
                    *out_count = n;
                    R_SUCCEED();
                }

                virtual Result DoGetEntryCount(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    *out = static_cast<s64>(m_entries.size() - m_index);
                    R_SUCCEED();
                }
        };

        class UsbSwitchOverlayFileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                /* Declarar m_fwd_keepalive ANTES de m_sd_fs para que m_sd_fs (RemoteFileSystem)
                 * se cierre siempre ANTES de liberar la sesion forward m_forward_service. */
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::unique_ptr<ams::fs::fsa::IFileSystem> m_sd_fs;

                /* Fast-path: determina si la ruta puede involucrar contenido en USB. */
                bool ShouldConsultUsb(const char *path_str, bool *out_is_root = nullptr) const {
                    if (out_is_root) *out_is_root = false;
                    if (!vgc::usb::HasUsableVolume()) return false;
                    if (!path_str || path_str[0] == '\0') return false;

                    if (path_str[0] == '/' && path_str[1] == '\0') {
                        if (out_is_root) *out_is_root = true;
                        return false;
                    }

                    char seg1[128] = {};
                    char seg2[128] = {};
                    ExtractTopSegments(path_str, seg1, sizeof(seg1), seg2, sizeof(seg2));
                    if (seg1[0] == '\0') {
                        if (out_is_root) *out_is_root = true;
                        return false;
                    }

                    /* Descarte lock-free de rutas reservadas del sistema (/atmosphere, /config, /Nintendo, /games, etc.)
                     * y subcarpetas criticas de /switch (SwitchU, HomeNX, CardsNX, .overlays, XCI Loader NX). */
                    if (vgc::usb::IsUsbReservedRootDir(seg1)) {
                        return false;
                    }
                    if (StrCaseEqLocal(seg1, "switch") && seg2[0] != '\0' && vgc::usb::IsUsbSwitchExcludedChild(seg2)) {
                        return false;
                    }

                    /* Solo consultar USB si el directorio raiz figura en el indice en RAM de carpetas no reservadas del USB. */
                    if (!vgc::usb::IsUsbExposedRootDir(seg1)) {
                        return false;
                    }

                    return true;
                }

                bool SdEntryExists(const char *raw_path, ams::fs::DirectoryEntryType *out_type = nullptr) const {
                    ams::fs::Path p;
                    if (R_FAILED(MakeNormalizedFsPath(std::addressof(p), raw_path))) return false;
                    ams::fs::DirectoryEntryType t{};
                    if (R_FAILED(m_sd_fs->GetEntryType(std::addressof(t), p))) return false;
                    if (out_type) *out_type = t;
                    return true;
                }

                /* Determina si una ruta elegible pertenece a un port/carpeta respaldado por USB
                 * (es decir, su carpeta raiz de port existe en USB y NO existe en la microSD real). */
                bool IsUsbBackedTarget(const char *path_str) const {
                    char seg1[128] = {};
                    char seg2[128] = {};
                    ExtractTopSegments(path_str, seg1, sizeof(seg1), seg2, sizeof(seg2));
                    if (seg1[0] == '\0') return false;

                    char anchor[300] = {};
                    if (StrCaseEqLocal(seg1, "switch")) {
                        if (seg2[0] == '\0') {
                            /* La propia carpeta /switch pertenece a la microSD real */
                            return false;
                        }
                        std::snprintf(anchor, sizeof(anchor), "/switch/%s", seg2);
                    } else {
                        std::snprintf(anchor, sizeof(anchor), "/%s", seg1);
                    }

                    /* Si el ancla ya existe en la microSD real, la microSD es propietaria de escrituras. */
                    if (SdEntryExists(anchor)) {
                        return false;
                    }

                    /* Si el ancla existe en USB, pertenece al overlay USB (escrituras redirigidas a CoW SD). */
                    ams::fs::DirectoryEntryType usb_type{};
                    return vgc::usb::UsbOverlayGetEntryType(anchor, std::addressof(usb_type));
                }

                bool HasWhiteout(const char *path_str) const {
                    char wh[512] = {};
                    if (!BuildWhiteoutPathString(path_str, wh, sizeof(wh))) return false;
                    return SdEntryExists(wh);
                }

                void ClearWhiteout(const char *path_str) {
                    char wh[512] = {};
                    if (!BuildWhiteoutPathString(path_str, wh, sizeof(wh))) return;
                    ams::fs::Path p;
                    if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(p), wh))) {
                        R_DISCARD(m_sd_fs->DeleteFile(p));
                    }
                }

                void EnsureDirTreeOnSd(const char *dir_path) {
                    if (!dir_path || dir_path[0] != '/') return;
                    char cur[512] = {};
                    size_t len = std::strlen(dir_path);
                    if (len >= sizeof(cur)) return;

                    size_t pos = 1;
                    while (pos <= len) {
                        if (pos == len || dir_path[pos] == '/') {
                            if (pos > 1) {
                                std::memcpy(cur, dir_path, pos);
                                cur[pos] = '\0';
                                ams::fs::Path p;
                                if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(p), cur))) {
                                    ams::fs::DirectoryEntryType et{};
                                    if (R_FAILED(m_sd_fs->GetEntryType(std::addressof(et), p))) {
                                        R_DISCARD(m_sd_fs->CreateDirectory(p));
                                    }
                                }
                            }
                        }
                        pos++;
                    }
                }

                void EnsureCowParentDirs(const char *cow_path) {
                    if (!cow_path) return;
                    const char *last = std::strrchr(cow_path, '/');
                    if (!last || last == cow_path) return;
                    const size_t plen = static_cast<size_t>(last - cow_path);
                    if (plen >= 512) return;
                    char parent[512];
                    std::memcpy(parent, cow_path, plen);
                    parent[plen] = '\0';
                    EnsureDirTreeOnSd(parent);
                }

                Result CreateWhiteout(const char *path_str) {
                    char wh[512] = {};
                    R_UNLESS(BuildWhiteoutPathString(path_str, wh, sizeof(wh)), ams::fs::ResultTooLongPath());
                    EnsureCowParentDirs(wh);
                    ams::fs::Path p;
                    R_TRY(MakeNormalizedFsPath(std::addressof(p), wh));
                    ams::fs::DirectoryEntryType et{};
                    if (R_SUCCEEDED(m_sd_fs->GetEntryType(std::addressof(et), p))) {
                        R_SUCCEED();
                    }
                    R_RETURN(m_sd_fs->CreateFile(p, 0, 0));
                }

                /* Copia bajo demanda un archivo pequeno (<= 64 MB) desde USB hacia el overlay CoW en microSD. */
                Result CopyUsbFileToCow(const char *sd_path, const char *cow_path) {
                    std::unique_ptr<ams::fs::fsa::IFile> src;
                    R_TRY(vgc::usb::UsbOverlayOpenFileReadOnly(sd_path, std::addressof(src)));

                    s64 fsz = 0;
                    R_TRY(src->GetSize(std::addressof(fsz)));
                    R_UNLESS(fsz >= 0 && static_cast<u64>(fsz) <= MaxCowCopyFileSize, ams::fs::ResultUnsupportedOperation());

                    EnsureCowParentDirs(cow_path);
                    ams::fs::Path dst_p;
                    R_TRY(MakeNormalizedFsPath(std::addressof(dst_p), cow_path));

                    /* Crear archivo limpio en CoW overlay */
                    R_DISCARD(m_sd_fs->DeleteFile(dst_p));
                    R_TRY(m_sd_fs->CreateFile(dst_p, fsz, 0));

                    if (fsz > 0) {
                        std::unique_ptr<ams::fs::fsa::IFile> dst;
                        R_TRY(m_sd_fs->OpenFile(std::addressof(dst), dst_p, ams::fs::OpenMode_Write));

                        auto buf = std::make_unique<u8[]>(CowCopyChunkSize);
                        R_UNLESS(buf != nullptr, ams::fs::ResultAllocationMemoryFailedNew());

                        s64 off = 0;
                        while (off < fsz) {
                            const size_t chunk = static_cast<size_t>(std::min<s64>(CowCopyChunkSize, fsz - off));
                            size_t got = 0;
                            R_TRY(src->Read(std::addressof(got), off, buf.get(), chunk, ams::fs::ReadOption::None));
                            if (got == 0) break;
                            R_TRY(dst->Write(off, buf.get(), got, ams::fs::WriteOption::None));
                            off += static_cast<s64>(got);
                        }
                        R_TRY(dst->Flush());
                    }

                    vgc::VgcLog("[mitm][USB][COW] Archivo pequeno copiado a overlay CoW: '%s' (%lld B)",
                                sd_path, static_cast<long long>(fsz));
                    R_SUCCEED();
                }

                static bool ContainsNameCI(const std::vector<ams::fs::DirectoryEntry> &list, const char *name) {
                    for (const auto &e : list) {
                        if (StrCaseEqLocal(e.name, name)) return true;
                    }
                    return false;
                }

                static bool ContainsStringCI(const std::vector<std::string> &list, const char *name) {
                    for (const auto &s : list) {
                        if (StrCaseEqLocal(s.c_str(), name)) return true;
                    }
                    return false;
                }

                void AppendEntriesFromDir(ams::fs::fsa::IDirectory &dir,
                                          std::vector<ams::fs::DirectoryEntry> &out,
                                          std::vector<std::string> *out_whiteouts,
                                          ams::fs::OpenDirectoryMode filter_mode,
                                          bool apply_filter) const {
                    constexpr s64 Batch = 32;
                    auto tmp = std::make_unique<ams::fs::DirectoryEntry[]>(Batch);
                    if (!tmp) return;

                    while (true) {
                        s64 cnt = 0;
                        if (R_FAILED(dir.Read(std::addressof(cnt), tmp.get(), Batch)) || cnt <= 0) {
                            break;
                        }
                        for (s64 i = 0; i < cnt; i++) {
                            const auto &de = tmp[i];
                            if (StartsWithWhiteout(de.name)) {
                                if (out_whiteouts) {
                                    const char *orig = de.name + (sizeof(WhiteoutNamePrefix) - 1);
                                    if (*orig != '\0') {
                                        out_whiteouts->emplace_back(orig);
                                    }
                                }
                                continue;
                            }
                            if (apply_filter) {
                                const bool is_dir = (de.type == ams::fs::DirectoryEntryType_Directory);
                                if (is_dir && (filter_mode & ams::fs::OpenDirectoryMode_Directory) == 0) continue;
                                if (!is_dir && (filter_mode & ams::fs::OpenDirectoryMode_File) == 0) continue;
                            }
                            if (!ContainsNameCI(out, de.name)) {
                                out.push_back(de);
                            }
                        }
                    }
                }

            public:
                UsbSwitchOverlayFileSystem(std::unique_ptr<ams::fs::fsa::IFileSystem> sd_fs,
                                           std::shared_ptr<::Service> fwd_keepalive)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_sd_fs(std::move(sd_fs)) {}

                virtual ~UsbSwitchOverlayFileSystem() override = default;

            protected:
                virtual Result DoCreateFile(const ams::fs::Path &path, s64 size, int flags) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        R_UNLESS(BuildCowPathString(ps, cow_str, sizeof(cow_str)), ams::fs::ResultTooLongPath());
                        ClearWhiteout(ps);
                        EnsureCowParentDirs(cow_str);
                        ams::fs::Path cow_p;
                        R_TRY(MakeNormalizedFsPath(std::addressof(cow_p), cow_str));
                        R_RETURN(m_sd_fs->CreateFile(cow_p, size, flags));
                    }
                    R_RETURN(m_sd_fs->CreateFile(path, size, flags));
                }

                virtual Result DoDeleteFile(const ams::fs::Path &path) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        bool deleted_any = false;
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str))) {
                                if (R_SUCCEEDED(m_sd_fs->DeleteFile(cow_p))) {
                                    deleted_any = true;
                                }
                            }
                        }
                        ams::fs::DirectoryEntryType usb_t{};
                        if (vgc::usb::UsbOverlayGetEntryType(ps, std::addressof(usb_t)) &&
                            usb_t == ams::fs::DirectoryEntryType_File) {
                            R_TRY(CreateWhiteout(ps));
                            deleted_any = true;
                        }
                        R_UNLESS(deleted_any, ams::fs::ResultPathNotFound());
                        R_SUCCEED();
                    }
                    R_RETURN(m_sd_fs->DeleteFile(path));
                }

                virtual Result DoCreateDirectory(const ams::fs::Path &path) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        R_UNLESS(BuildCowPathString(ps, cow_str, sizeof(cow_str)), ams::fs::ResultTooLongPath());
                        const bool was_wh = HasWhiteout(ps);
                        if (!was_wh) {
                            if (SdEntryExists(cow_str)) {
                                R_THROW(ams::fs::ResultPathAlreadyExists());
                            }
                            ams::fs::DirectoryEntryType usb_t{};
                            if (vgc::usb::UsbOverlayGetEntryType(ps, std::addressof(usb_t))) {
                                R_THROW(ams::fs::ResultPathAlreadyExists());
                            }
                        }
                        ClearWhiteout(ps);
                        EnsureCowParentDirs(cow_str);
                        ams::fs::Path cow_p;
                        R_TRY(MakeNormalizedFsPath(std::addressof(cow_p), cow_str));
                        R_RETURN(m_sd_fs->CreateDirectory(cow_p));
                    }
                    R_RETURN(m_sd_fs->CreateDirectory(path));
                }

                virtual Result DoDeleteDirectory(const ams::fs::Path &path) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        bool deleted_any = false;
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str))) {
                                if (R_SUCCEEDED(m_sd_fs->DeleteDirectory(cow_p))) {
                                    deleted_any = true;
                                }
                            }
                        }
                        ams::fs::DirectoryEntryType usb_t{};
                        if (vgc::usb::UsbOverlayGetEntryType(ps, std::addressof(usb_t)) &&
                            usb_t == ams::fs::DirectoryEntryType_Directory) {
                            R_TRY(CreateWhiteout(ps));
                            deleted_any = true;
                        }
                        R_UNLESS(deleted_any, ams::fs::ResultPathNotFound());
                        R_SUCCEED();
                    }
                    R_RETURN(m_sd_fs->DeleteDirectory(path));
                }

                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &path) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        bool deleted_any = false;
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str))) {
                                if (R_SUCCEEDED(m_sd_fs->DeleteDirectoryRecursively(cow_p))) {
                                    deleted_any = true;
                                }
                            }
                        }
                        ams::fs::DirectoryEntryType usb_t{};
                        if (vgc::usb::UsbOverlayGetEntryType(ps, std::addressof(usb_t)) &&
                            usb_t == ams::fs::DirectoryEntryType_Directory) {
                            R_TRY(CreateWhiteout(ps));
                            deleted_any = true;
                        }
                        R_UNLESS(deleted_any, ams::fs::ResultPathNotFound());
                        R_SUCCEED();
                    }
                    R_RETURN(m_sd_fs->DeleteDirectoryRecursively(path));
                }

                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &path) override {
                    const char *ps = path.GetString();
                    if (ShouldConsultUsb(ps) && IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str))) {
                                R_DISCARD(m_sd_fs->CleanDirectoryRecursively(cow_p));
                            }
                        }
                        R_SUCCEED();
                    }
                    R_RETURN(m_sd_fs->CleanDirectoryRecursively(path));
                }

                virtual Result DoRenameFile(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    const char *ops = old_path.GetString();
                    const char *nps = new_path.GetString();
                    const bool old_usb = ShouldConsultUsb(ops) && IsUsbBackedTarget(ops);
                    const bool new_usb = ShouldConsultUsb(nps) && IsUsbBackedTarget(nps);

                    if (!old_usb && !new_usb) {
                        R_RETURN(m_sd_fs->RenameFile(old_path, new_path));
                    }

                    char old_cow[512] = {};
                    char new_cow[512] = {};
                    if (old_usb) {
                        R_UNLESS(BuildCowPathString(ops, old_cow, sizeof(old_cow)), ams::fs::ResultTooLongPath());
                    }
                    if (new_usb) {
                        R_UNLESS(BuildCowPathString(nps, new_cow, sizeof(new_cow)), ams::fs::ResultTooLongPath());
                        ClearWhiteout(nps);
                        EnsureCowParentDirs(new_cow);
                    }

                    /* Caso principal (guardado atomico: .tmp -> .sav dentro del overlay CoW) */
                    if (old_usb && !SdEntryExists(old_cow)) {
                        /* Si el origen solo estaba en USB, copiar a CoW antes de renombrar */
                        R_TRY(CopyUsbFileToCow(ops, old_cow));
                    }

                    ams::fs::Path src_p, dst_p;
                    R_TRY(MakeNormalizedFsPath(std::addressof(src_p), old_usb ? old_cow : ops));
                    R_TRY(MakeNormalizedFsPath(std::addressof(dst_p), new_usb ? new_cow : nps));
                    R_TRY(m_sd_fs->RenameFile(src_p, dst_p));

                    if (old_usb) {
                        ams::fs::DirectoryEntryType usb_t{};
                        if (vgc::usb::UsbOverlayGetEntryType(ops, std::addressof(usb_t))) {
                            R_DISCARD(CreateWhiteout(ops));
                        }
                    }
                    R_SUCCEED();
                }

                virtual Result DoRenameDirectory(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    const char *ops = old_path.GetString();
                    const char *nps = new_path.GetString();
                    const bool old_usb = ShouldConsultUsb(ops) && IsUsbBackedTarget(ops);
                    const bool new_usb = ShouldConsultUsb(nps) && IsUsbBackedTarget(nps);

                    if (!old_usb && !new_usb) {
                        R_RETURN(m_sd_fs->RenameDirectory(old_path, new_path));
                    }

                    char old_cow[512] = {};
                    char new_cow[512] = {};
                    if (old_usb) R_UNLESS(BuildCowPathString(ops, old_cow, sizeof(old_cow)), ams::fs::ResultTooLongPath());
                    if (new_usb) {
                        R_UNLESS(BuildCowPathString(nps, new_cow, sizeof(new_cow)), ams::fs::ResultTooLongPath());
                        ClearWhiteout(nps);
                        EnsureCowParentDirs(new_cow);
                    }

                    ams::fs::Path src_p, dst_p;
                    R_TRY(MakeNormalizedFsPath(std::addressof(src_p), old_usb ? old_cow : ops));
                    R_TRY(MakeNormalizedFsPath(std::addressof(dst_p), new_usb ? new_cow : nps));
                    R_RETURN(m_sd_fs->RenameDirectory(src_p, dst_p));
                }

                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    const char *ps = path.GetString();
                    if (!ShouldConsultUsb(ps)) {
                        R_RETURN(m_sd_fs->GetEntryType(out, path));
                    }

                    /* 1. microSD real */
                    if (R_SUCCEEDED(m_sd_fs->GetEntryType(out, path))) {
                        R_SUCCEED();
                    }

                    /* 2. Overlay CoW y whiteout (solo para arboles respaldados por USB) */
                    if (IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str)) &&
                                R_SUCCEEDED(m_sd_fs->GetEntryType(out, cow_p))) {
                                R_SUCCEED();
                            }
                        }
                        if (HasWhiteout(ps)) {
                            R_THROW(ams::fs::ResultPathNotFound());
                        }
                    }

                    /* 3. USB directo */
                    if (vgc::usb::UsbOverlayGetEntryType(ps, out)) {
                        R_SUCCEED();
                    }

                    R_THROW(ams::fs::ResultPathNotFound());
                }

                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    const char *ps = path.GetString();
                    if (!ShouldConsultUsb(ps)) {
                        R_RETURN(m_sd_fs->OpenFile(out_file, path, mode));
                    }

                    /* 1. microSD real tiene prioridad absoluta */
                    {
                        const Result sd_rc = m_sd_fs->OpenFile(out_file, path, mode);
                        if (R_SUCCEEDED(sd_rc)) {
                            R_SUCCEED();
                        }
                        if (!ams::fs::ResultPathNotFound::Includes(sd_rc)) {
                            R_RETURN(sd_rc);
                        }
                    }

                    const bool want_write = (mode & (ams::fs::OpenMode_Write | ams::fs::OpenMode_AllowAppend)) != 0;

                    /* 2. Si pertenece a un port/carpeta USB, revisar CoW overlay y whiteout */
                    if (IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str))) {
                                const Result cow_rc = m_sd_fs->OpenFile(out_file, cow_p, mode);
                                if (R_SUCCEEDED(cow_rc)) {
                                    R_SUCCEED();
                                }
                                if (!ams::fs::ResultPathNotFound::Includes(cow_rc)) {
                                    R_RETURN(cow_rc);
                                }
                            }
                        }
                        if (HasWhiteout(ps)) {
                            R_THROW(ams::fs::ResultPathNotFound());
                        }

                        if (!want_write) {
                            /* Lectura directa cero-copia desde USB */
                            R_RETURN(vgc::usb::UsbOverlayOpenFileReadOnly(ps, out_file));
                        }

                        /* Apertura en escritura sobre un archivo existente en USB:
                         * - Si <= 64 MB: Copy-on-Write a overlay CoW en SD para editar configs/saves en sitio.
                         * - Si > 64 MB y pide lectura+escritura: abrir R/O desde USB para no copiar GBs a la SD. */
                        u64 usb_sz = 0;
                        R_UNLESS(vgc::usb::UsbOverlayGetFileSize(ps, std::addressof(usb_sz)), ams::fs::ResultPathNotFound());

                        if (usb_sz <= MaxCowCopyFileSize && BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            R_TRY(CopyUsbFileToCow(ps, cow_str));
                            ams::fs::Path cow_p;
                            R_TRY(MakeNormalizedFsPath(std::addressof(cow_p), cow_str));
                            R_RETURN(m_sd_fs->OpenFile(out_file, cow_p, mode));
                        }

                        if ((mode & ams::fs::OpenMode_Read) != 0) {
                            vgc::VgcLog("[mitm][USB][OVERLAY] Apertura R/W en archivo grande (%llu B) -> sirviendo R/O directo desde USB: '%s'",
                                        static_cast<unsigned long long>(usb_sz), ps);
                            R_RETURN(vgc::usb::UsbOverlayOpenFileReadOnly(ps, out_file));
                        }

                        R_THROW(ams::fs::ResultUnsupportedOperation());
                    }

                    /* 3. Archivo suelto en USB (ej. /switch/port.nro directamente bajo /switch/) */
                    if (!want_write) {
                        R_RETURN(vgc::usb::UsbOverlayOpenFileReadOnly(ps, out_file));
                    }

                    R_THROW(ams::fs::ResultPathNotFound());
                }

                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *out_dir, const ams::fs::Path &path, ams::fs::OpenDirectoryMode mode) override {
                    R_UNLESS(out_dir != nullptr, ams::fs::ResultInvalidArgument());
                    const char *ps = path.GetString();

                    bool is_root = false;
                    const bool consult_usb = ShouldConsultUsb(ps, std::addressof(is_root));

                    /* Caso A: Directorio raiz "/" cuando hay USB montado -> inyectar carpetas raiz no reservadas del USB */
                    if (is_root && vgc::usb::HasUsableVolume()) {
                        std::unique_ptr<ams::fs::fsa::IDirectory> sd_dir;
                        R_TRY(m_sd_fs->OpenDirectory(std::addressof(sd_dir), path, mode));

                        if ((mode & ams::fs::OpenDirectoryMode_Directory) == 0) {
                            *out_dir = std::move(sd_dir);
                            R_SUCCEED();
                        }

                        std::vector<std::string> usb_roots;
                        vgc::usb::GetUsbExposedRootDirs(usb_roots);
                        if (usb_roots.empty()) {
                            *out_dir = std::move(sd_dir);
                            R_SUCCEED();
                        }

                        std::vector<ams::fs::DirectoryEntry> merged;
                        AppendEntriesFromDir(*sd_dir, merged, nullptr, mode, false);
                        for (const auto &rname : usb_roots) {
                            if (!ContainsNameCI(merged, rname.c_str())) {
                                ams::fs::DirectoryEntry de{};
                                std::strncpy(de.name, rname.c_str(), sizeof(de.name) - 1);
                                de.type      = ams::fs::DirectoryEntryType_Directory;
                                de.file_size = 0;
                                merged.push_back(de);
                            }
                        }

                        auto d = std::make_unique<UsbOverlayMergedDirectory>(std::move(merged));
                        R_UNLESS(d != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                        *out_dir = std::move(d);
                        R_SUCCEED();
                    }

                    /* Caso B: Ruta puramente SD -> reenvio directo sin sobrecarga */
                    if (!consult_usb) {
                        R_RETURN(m_sd_fs->OpenDirectory(out_dir, path, mode));
                    }

                    /* Caso C: Fusionar microSD real + CoW overlay + USB (respetando whiteouts y deduplicando) */
                    std::vector<ams::fs::DirectoryEntry> merged;
                    std::vector<std::string> whiteouts;
                    bool found_any = false;

                    /* 1. microSD real */
                    {
                        std::unique_ptr<ams::fs::fsa::IDirectory> sd_dir;
                        if (R_SUCCEEDED(m_sd_fs->OpenDirectory(std::addressof(sd_dir), path, mode))) {
                            found_any = true;
                            AppendEntriesFromDir(*sd_dir, merged, nullptr, mode, false);
                        }
                    }

                    /* 2. CoW overlay */
                    const bool usb_backed = IsUsbBackedTarget(ps);
                    if (usb_backed) {
                        if (HasWhiteout(ps)) {
                            R_THROW(ams::fs::ResultPathNotFound());
                        }
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            std::unique_ptr<ams::fs::fsa::IDirectory> cow_dir;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str)) &&
                                R_SUCCEEDED(m_sd_fs->OpenDirectory(std::addressof(cow_dir), cow_p, ams::fs::OpenDirectoryMode_All))) {
                                found_any = true;
                                AppendEntriesFromDir(*cow_dir, merged, std::addressof(whiteouts), mode, true);
                            }
                        }
                    }

                    /* 3. USB directo */
                    {
                        std::vector<ams::fs::DirectoryEntry> usb_entries;
                        if (R_SUCCEEDED(vgc::usb::UsbOverlayReadDir(ps, mode, usb_entries))) {
                            found_any = true;
                            for (const auto &ue : usb_entries) {
                                if (!whiteouts.empty() && ContainsStringCI(whiteouts, ue.name)) {
                                    continue;
                                }
                                if (!ContainsNameCI(merged, ue.name)) {
                                    merged.push_back(ue);
                                }
                            }
                        }
                    }

                    R_UNLESS(found_any, ams::fs::ResultPathNotFound());

                    auto d = std::make_unique<UsbOverlayMergedDirectory>(std::move(merged));
                    R_UNLESS(d != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    *out_dir = std::move(d);
                    R_SUCCEED();
                }

                virtual Result DoCommit() override {
                    R_RETURN(m_sd_fs->Commit());
                }

                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    R_RETURN(m_sd_fs->GetFreeSpaceSize(out, path));
                }

                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    R_RETURN(m_sd_fs->GetTotalSpaceSize(out, path));
                }

                virtual Result DoGetFileTimeStampRaw(ams::fs::FileTimeStampRaw *out, const ams::fs::Path &path) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    const char *ps = path.GetString();
                    if (!ShouldConsultUsb(ps)) {
                        R_RETURN(m_sd_fs->GetFileTimeStampRaw(out, path));
                    }

                    if (R_SUCCEEDED(m_sd_fs->GetFileTimeStampRaw(out, path))) {
                        R_SUCCEED();
                    }

                    if (IsUsbBackedTarget(ps)) {
                        char cow_str[512] = {};
                        if (BuildCowPathString(ps, cow_str, sizeof(cow_str))) {
                            ams::fs::Path cow_p;
                            if (R_SUCCEEDED(MakeNormalizedFsPath(std::addressof(cow_p), cow_str)) &&
                                R_SUCCEEDED(m_sd_fs->GetFileTimeStampRaw(out, cow_p))) {
                                R_SUCCEED();
                            }
                        }
                        if (HasWhiteout(ps)) {
                            R_THROW(ams::fs::ResultPathNotFound());
                        }
                    }

                    ams::fs::DirectoryEntryType usb_t{};
                    if (vgc::usb::UsbOverlayGetEntryType(ps, std::addressof(usb_t))) {
                        constexpr s64 SyntheticEpoch = 1704067200LL; /* 2024-01-01 00:00:00 UTC */
                        std::memset(out, 0, sizeof(*out));
                        out->create        = SyntheticEpoch;
                        out->modify        = SyntheticEpoch;
                        out->access        = SyntheticEpoch;
                        out->is_local_time = false;
                        R_SUCCEED();
                    }

                    R_THROW(ams::fs::ResultPathNotFound());
                }

                virtual Result DoQueryEntry(char *dst, size_t dst_size, const char *src, size_t src_size, ams::fs::fsa::QueryId query, const ams::fs::Path &path) override {
                    R_RETURN(m_sd_fs->QueryEntry(dst, dst_size, src, src_size, query, path));
                }
        };

    } /* anonymous namespace */

    std::shared_ptr<ams::fs::fsa::IFileSystem> CreateUsbSwitchOverlayFileSystem(
        std::unique_ptr<ams::fs::fsa::IFileSystem> sd_fs,
        std::shared_ptr<::Service> fwd_keepalive)
    {
        return std::make_shared<UsbSwitchOverlayFileSystem>(std::move(sd_fs), std::move(fwd_keepalive));
    }

}
