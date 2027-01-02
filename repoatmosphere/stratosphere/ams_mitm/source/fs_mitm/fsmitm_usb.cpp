/*
 * fsmitm_usb.cpp — Motor USB Mass Storage (BOT/SCSI) + MBR/GPT/SFD + exFAT + NTFS solo lectura
 * integrado dentro de ams_mitm (fs.mitm) para StarDust XCI Loader (Virtual GameCard).
 *
 * Reglas:
 *  - Soporta discos/memorias USB formateados en NTFS y exFAT (archivos .xci > 4 GB sin cortes).
 *  - Rechaza explicitamente particiones FAT32/FAT16/FAT12 y publica el aviso en vgc_usb_state.bin.
 *  - Solo lectura: desconectar el USB en caliente jamas corrompe el sistema de archivos.
 *  - Depuracion completa en sdmc:/atmosphere/logs/vgc_debug.log bajo prefijo [mitm][USB].
 */
#include "fsmitm_usb.hpp"
#include "fsmitm_vgc.hpp"
#include "fsmitm_sdmon.hpp"
#include "../amsmitm_fs_utils.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace ams::mitm::fs::vgc::usb {

    namespace {

        /* ---------------- Estructuras compartidas de estado (vgc_usb_state.bin) ---------------- */
        #pragma pack(push, 1)
        struct UsbVolumeStateEntry {
            char mount_name[16];
            char label[64];
            u64  capacity_bytes;
            u8   fs_type;
            u8   usable;
            u8   pad[6];
        };

        struct UsbFileStateEntry {
            char path[256];
            char filename[128];
            u64  size_bytes;
            u8   fs_type;
            u8   vol_index;
            u8   pad[6];
        };

        struct UsbStateSnapshot {
            u32 magic;
            u32 version;
            u32 generation;
            u8  usb_service_ready;
            u8  device_connected;
            u8  has_fat32_usb;
            u8  has_usable_usb;
            u32 volume_count;
            u32 file_count;
            char fat32_device_name[64];
            UsbVolumeStateEntry volumes[MaxUsbVolumes];
            UsbFileStateEntry   files[MaxUsbFiles];
        };

        struct UsbExtFilesHeader {
            u32 magic;
            u32 version;
            u32 generation;
            u32 file_count;
        };
        static_assert(sizeof(UsbExtFilesHeader) == 16);

        struct UsbPublishedSnapshots {
            std::unique_ptr<UsbStateSnapshot> snap;
            std::vector<UsbFileStateEntry>    ext_files;
            size_t                            overlay_dir_count = 0;
            std::string                       overlay_dir_list;
        };

        /* Eventos de notificacion nativa de conexion/desconexion USB (vgc_usb_notify.bin) */
        constexpr u32    UsbNotifyMagic   = 0x5553424Eu; /* 'NBSU' */
        constexpr u32    UsbNotifyVersion = 1u;
        constexpr size_t UsbNotifyRingCap = 8;

        enum UsbNotifyEventType : u32 {
            UsbNotifyEvent_None          = 0,
            UsbNotifyEvent_ConnectedOk   = 1,
            UsbNotifyEvent_UnsupportedFs = 2,
            UsbNotifyEvent_AccessError   = 3,
            UsbNotifyEvent_Disconnected  = 4,
        };

        struct UsbNotifyEvent {
            u32  seq;
            u32  event_type;
            s32  device_if_id;
            u8   fs_type;
            u8   space_valid;
            u8   pad[2];
            u64  total_bytes;
            u64  used_bytes;
            u64  free_bytes;
            char device_name[64];
            char fs_name[24];
        };
        static_assert(sizeof(UsbNotifyEvent) == 128);

        struct UsbNotifySnapshot {
            u32 magic;
            u32 version;
            u32 latest_seq;
            u32 count;
            UsbNotifyEvent events[UsbNotifyRingCap];
        };
        static_assert(sizeof(UsbNotifySnapshot) == 16 + 128 * UsbNotifyRingCap);

        struct BotCbw {
            u32 signature; /* 0x43425355 'USBC' */
            u32 tag;
            u32 data_transfer_length;
            u8  flags;     /* 0x80 = IN, 0x00 = OUT */
            u8  lun;
            u8  cb_length;
            u8  cb[16];
        };
        static_assert(sizeof(BotCbw) == 31);

        struct BotCsw {
            u32 signature; /* 0x53425355 'USBS' */
            u32 tag;
            u32 data_residue;
            u8  status;    /* 0 = Passed, 1 = Failed, 2 = Phase Error */
        };
        static_assert(sizeof(BotCsw) == 13);
        #pragma pack(pop)

        /* ---------------- Helpers de lectura little/big endian y cadenas ---------------- */
        inline u16 RdLe16(const u8 *p) { return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8); }
        inline u32 RdLe32(const u8 *p) {
            return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
                   (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
        }
        inline u64 RdLe64(const u8 *p) {
            return static_cast<u64>(RdLe32(p)) | (static_cast<u64>(RdLe32(p + 4)) << 32);
        }
        inline u32 RdBe32(const u8 *p) {
            return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
                   (static_cast<u32>(p[2]) << 8)  | static_cast<u32>(p[3]);
        }
        inline u64 RdBe64(const u8 *p) {
            return (static_cast<u64>(RdBe32(p)) << 32) | static_cast<u64>(RdBe32(p + 4));
        }
        inline void WrLe16(u8 *p, u16 v) {
            p[0] = static_cast<u8>(v & 0xFFu);
            p[1] = static_cast<u8>((v >> 8) & 0xFFu);
        }
        inline void WrLe32(u8 *p, u32 v) {
            p[0] = static_cast<u8>(v & 0xFFu);
            p[1] = static_cast<u8>((v >> 8) & 0xFFu);
            p[2] = static_cast<u8>((v >> 16) & 0xFFu);
            p[3] = static_cast<u8>((v >> 24) & 0xFFu);
        }
        inline void WrLe64(u8 *p, u64 v) {
            WrLe32(p, static_cast<u32>(v & 0xFFFFFFFFULL));
            WrLe32(p + 4, static_cast<u32>(v >> 32));
        }

        size_t Utf8ToUtf16Le(const char *src, u16 *dst, size_t max_chars) {
            if (!src || !dst || max_chars == 0) return 0;
            size_t out = 0;
            const u8 *s = reinterpret_cast<const u8 *>(src);
            while (*s && out < max_chars) {
                u32 cp = 0;
                if (*s < 0x80) {
                    cp = *s++;
                } else if ((*s & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
                    cp = ((static_cast<u32>(s[0] & 0x1F) << 6) | static_cast<u32>(s[1] & 0x3F));
                    s += 2;
                } else if ((*s & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
                    cp = ((static_cast<u32>(s[0] & 0x0F) << 12) | (static_cast<u32>(s[1] & 0x3F) << 6) | static_cast<u32>(s[2] & 0x3F));
                    s += 3;
                } else {
                    cp = '?';
                    s++;
                }
                if (cp > 0xFFFFu) cp = '?';
                dst[out++] = static_cast<u16>(cp);
            }
            return out;
        }

        bool StrCaseEq(const char *a, const char *b) {
            while (*a && *b) {
                if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) {
                    return false;
                }
                ++a;
                ++b;
            }
            return *a == '\0' && *b == '\0';
        }

        bool EndsWithXci(const char *name) {
            if (!name || name[0] == '.') return false;
            const size_t len = std::strlen(name);
            if (len < 5) return false;
            return StrCaseEq(name + len - 4, ".xci");
        }

        void TrimCopy(char *dst, size_t dst_sz, const u8 *src, size_t src_len) {
            if (dst_sz == 0) return;
            size_t start = 0;
            while (start < src_len && (src[start] <= ' ' || src[start] > '~')) start++;
            size_t end = src_len;
            while (end > start && (src[end - 1] <= ' ' || src[end - 1] > '~')) end--;
            size_t out_i = 0;
            for (size_t i = start; i < end && out_i + 1 < dst_sz; i++) {
                dst[out_i++] = (src[i] >= 32 && src[i] <= 126) ? static_cast<char>(src[i]) : ' ';
            }
            dst[out_i] = '\0';
        }

        void TrimUtf8Copy(char *dst, size_t dst_sz, const char *src) {
            if (!dst || dst_sz == 0) return;
            dst[0] = '\0';
            if (!src) return;
            const unsigned char *s = reinterpret_cast<const unsigned char *>(src);
            size_t len = std::strlen(src);
            size_t start = 0;
            while (start < len && s[start] <= 0x20u) start++;
            size_t end = len;
            while (end > start && s[end - 1] <= 0x20u) end--;
            size_t out_i = 0;
            for (size_t i = start; i < end && out_i + 1 < dst_sz; i++) {
                const unsigned char c = s[i];
                dst[out_i++] = (c < 0x20u || c == 0x7Fu) ? ' ' : static_cast<char>(c);
            }
            /* Evitar truncar una secuencia UTF-8 multibyte a la mitad */
            while (out_i > 0 && (static_cast<unsigned char>(dst[out_i - 1]) & 0xC0u) == 0x80u) {
                /* retroceder solo si quedo huerfana al limite exacto del buffer */
                if (out_i + 1 < dst_sz) break;
                out_i--;
            }
            if (out_i > 0 && out_i + 1 == dst_sz && (static_cast<unsigned char>(dst[out_i - 1]) & 0xC0u) == 0xC0u) {
                out_i--;
            }
            dst[out_i] = '\0';
        }

        void Utf16LeToUtf8(const u8 *src, size_t char_count, char *dst, size_t dst_sz) {
            if (dst_sz == 0) return;
            size_t out = 0;
            for (size_t i = 0; i < char_count && out + 4 < dst_sz; i++) {
                const u16 ch = RdLe16(src + i * 2);
                if (ch == 0) break;
                if (ch < 0x80) {
                    dst[out++] = static_cast<char>(ch);
                } else if (ch < 0x800) {
                    dst[out++] = static_cast<char>(0xC0 | (ch >> 6));
                    dst[out++] = static_cast<char>(0x80 | (ch & 0x3F));
                } else {
                    dst[out++] = static_cast<char>(0xE0 | (ch >> 12));
                    dst[out++] = static_cast<char>(0x80 | ((ch >> 6) & 0x3F));
                    dst[out++] = static_cast<char>(0x80 | (ch & 0x3F));
                }
            }
            dst[out] = '\0';
        }

        /* ---------------- Contextos de Dispositivos USB y Volumenes ---------------- */
        constexpr size_t MaxUsbDevices      = 4;
        constexpr size_t UsbDmaBufSize      = 0x20000; /* 128 KB alineado a 0x1000 */
        constexpr size_t MaxXferPerScsi     = 0x10000; /* 64 KB por defecto en USB 2.0 (maxima estabilidad en puentes NVMe/BOT como RTL9210) */
        constexpr size_t MaxXferSuperSpeed  = 0x20000; /* 128 KB solo en SuperSpeed (ep >= 1024 B) si el VID:PID no ha fallado */

        constexpr size_t MaxDowngradedUsbIds = 16;
        struct UsbDowngradedId {
            u16 vid;
            u16 pid;
        };
        UsbDowngradedId g_downgraded_usb_ids[MaxDowngradedUsbIds] = {};
        size_t          g_downgraded_usb_count = 0;

        bool IsUsbIdDowngradedLocked(u16 vid, u16 pid) {
            for (size_t i = 0; i < g_downgraded_usb_count; i++) {
                if (g_downgraded_usb_ids[i].vid == vid && g_downgraded_usb_ids[i].pid == pid) {
                    return true;
                }
            }
            return false;
        }

        void MarkUsbIdDowngradedLocked(u16 vid, u16 pid) {
            if (vid == 0 && pid == 0) return;
            if (IsUsbIdDowngradedLocked(vid, pid)) return;
            if (g_downgraded_usb_count < MaxDowngradedUsbIds) {
                g_downgraded_usb_ids[g_downgraded_usb_count++] = UsbDowngradedId{ vid, pid };
            }
        }

        struct UsbDeviceCtx {
            bool active;
            bool transport_dead;
            s32  if_id;
            u16  vid;
            u16  pid;
            u8   if_num;
            u8   max_lun;
            u8   ep_in_addr;
            u8   ep_out_addr;
            u16  ep_in_max_pkt;
            u16  ep_out_max_pkt;
            u32  max_scsi_xfer;
            u32  csw_tag;
            struct usb_endpoint_descriptor ep_in_desc;
            struct usb_endpoint_descriptor ep_out_desc;
            ::UsbHsClientIfSession if_sess;
            ::UsbHsClientEpSession ep_in;
            ::UsbHsClientEpSession ep_out;
            bool ep_in_open;
            bool ep_out_open;
            bool notified_connected;
            char label[64];
            char notify_label[64];
        };

        struct UsbLunInfo {
            int  dev_index;
            u8   lun;
            u32  block_size;
            u64  block_count;
            char label[64];
        };

        struct ExFatMount {
            u32  bytes_per_sector;
            u32  sectors_per_cluster;
            u64  cluster_size;
            u32  fat_offset_sec;
            u32  fat_length_sec;
            u32  cluster_heap_off_sec;
            u32  cluster_count;
            u32  root_dir_cluster;
            u32  bitmap_first_cluster;
            u64  bitmap_size;
            bool bitmap_loaded;
            u32  alloc_hint;
        };

        struct NtfsMount {
            u32 bytes_per_sector;
            u32 sectors_per_cluster;
            u64 cluster_size;
            u64 total_clusters;
            u64 mft_lcn;
            u32 mft_record_size;
            u32 index_block_size;
            std::vector<FileExtent> mft_extents;
        };

        struct UsbVolume {
            bool      active;
            u32       generation;
            int       dev_index;
            u8        lun;
            u32       block_size;
            u64       block_count;
            u64       part_start_byte;
            u64       part_size_bytes;
            u64       total_space_bytes;
            u64       free_space_bytes;
            bool      space_valid;
            UsbFsType fs_type;
            bool      usable;
            char      mount_name[16];
            char      label[64];
            char      fs_name[24];
            ExFatMount exfat;
            NtfsMount  ntfs;
        };

        /* Cache LRU de bloques de 16 KB (32 slots = 512 KB) para acelerar FAT/MFT/HFS0/IVFC/NCA */
        constexpr size_t BlockCacheSlots = 32;
        constexpr size_t BlockCacheSize  = 0x4000; /* 16 KB */
        struct BlockCacheSlot {
            bool valid;
            int  dev_index;
            u8   lun;
            u32  vol_gen;
            u64  byte_offset; /* alineado a BlockCacheSize */
            u64  lru_tick;
            u8   data[BlockCacheSize];
        };

        /* Entrada de directorio unificada para exFAT y NTFS */
        struct DirItem {
            char name[256];
            bool is_dir;
            u64  size;
            /* exFAT */
            u32  first_cluster;
            bool no_fat_chain;
            /* NTFS */
            u64  mft_index;
        };

        /* Cache LRU de directorios USB (8 slots x max 512 entradas) para acelerar puertos/apps con muchos assets */
        constexpr size_t DirCacheSlots      = 8;
        constexpr size_t DirCacheMaxEntries = 512;
        struct DirCacheSlot {
            bool valid;
            int  vol_idx;
            u32  vol_gen;
            u64  dir_key; /* exFAT: first_cluster, NTFS: mft_index */
            u64  lru_tick;
            std::vector<DirItem> items;
        };

        /* Cache compartida de archivos USB abiertos (evita re-recorrer FAT/MFT y copiar std::vector<FileExtent>) */
        constexpr size_t OpenFileCacheSlots = 24;
        struct OpenFileCacheSlot {
            bool valid;
            char path[512];
            u64  lru_tick;
            std::shared_ptr<const UsbOpenFile> file;
        };

        /* Estado global protegido por g_usb_lock */
        constinit os::SdkMutex g_usb_lock;
        /* Mutex ligero dedicado SOLO al indice de carpetas raiz expuestas al overlay (jamas retenido durante I/O SCSI). */
        constinit os::SdkMutex g_exposed_dirs_lock;
        constinit std::atomic_bool g_qlaunch_ready{false};
        constinit std::atomic_bool g_has_usable_usb{false};
        constinit std::atomic_bool g_has_exposed_usb_dirs{false};
        constinit std::atomic<u32> g_latest_notify_seq{0};
        constinit bool g_usb_watcher_started = false;
        constinit bool g_usb_service_ready   = false;
        constinit u32  g_state_generation    = 0;
        constinit u32  g_next_vol_gen        = 1;
        constinit u64  g_cache_tick          = 0;
        constinit u64  g_open_cache_tick     = 0;
        constinit u64  g_dir_cache_tick      = 0;
        constinit u32  g_notify_seq          = 0;
        constinit u32  g_notify_ring_count   = 0;

        UsbDeviceCtx      g_devices[MaxUsbDevices] = {};
        UsbVolume         g_volumes[MaxUsbVolumes] = {};
        BlockCacheSlot    g_block_cache[BlockCacheSlots] = {};
        OpenFileCacheSlot g_open_file_cache[OpenFileCacheSlots] = {};
        DirCacheSlot      g_dir_cache[DirCacheSlots] = {};
        UsbNotifyEvent    g_notify_ring[UsbNotifyRingCap] = {};
        std::vector<std::string> g_exposed_root_dirs;

        /* Carpetas raiz reservadas del sistema / VGC que NUNCA se exponen en sdmc:/ desde USB */
        bool IsReservedUsbRootDirName(const char *name) {
            if (!name || name[0] == '\0' || name[0] == '.' || name[0] == '$') return true;
            static constexpr const char *Reserved[] = {
                "atmosphere",
                "bootloader",
                "config",
                "emummc",
                "nintendo",
                "games",
                "xci",
                "nsp",
                "warmboot_mariko",
                "saltysd",
                "emuiibo",
                "pegascape",
                "stardust",
                "nx2",
                "sept",
                "system volume information",
                "found.000",
                "msocache",
                "recovery",
            };
            for (const char *r : Reserved) {
                if (StrCaseEq(name, r)) return true;
            }
            return false;
        }

        /* Subcarpetas criticas de /switch que siempre deben residir en la microSD real */
        bool IsSwitchExcludedChildName(const char *name) {
            if (!name || name[0] == '\0') return false;
            static constexpr const char *Excluded[] = {
                ".overlays",
                "switchu",
                "homenx",
                "homenx-loader",
                "cardsnx",
                "nxtoggle",
                "homebrew-manager",
                "xci_loader",
                "xci loader nx",
            };
            for (const char *e : Excluded) {
                if (StrCaseEq(name, e)) return true;
            }
            return false;
        }

        /* Buffers DMA alineados a pagina (0x1000) exigidos por usb:hs */
        alignas(0x1000) u8 g_usb_cbw_buf[0x1000];
        alignas(0x1000) u8 g_usb_dma_buf[UsbDmaBufSize];

        /* Hilo watcher dedicado */
        os::ThreadType g_usb_thread;
        alignas(os::ThreadStackAlignment) u8 g_usb_thread_stack[32_KB];

        /* Monitor ligero de energia (psc:m) para distinguir FullAwake (pantalla activa) de
         * modo reposo (SleepReady) y despertares silenciosos en dock (MinimumAwake, pantalla apagada). */
        constinit std::atomic_bool g_usb_psc_ready{false};
        constinit std::atomic_bool g_usb_full_awake{true};
        constinit std::atomic<u32> g_usb_psc_state{static_cast<u32>(::PscPmState_Awake)};
        constinit std::atomic<u32> g_usb_sleep_epoch{0};
        constinit std::atomic<s64> g_usb_last_wake_tick{0};
        ::PscPmModule g_usb_psc_mod{};
        os::ThreadType g_usb_psc_thread;
        alignas(os::ThreadStackAlignment) u8 g_usb_psc_thread_stack[8_KB];

        struct SleepSavedUsbDevice {
            bool valid;
            u16  vid;
            u16  pid;
            char label[64];
        };
        SleepSavedUsbDevice g_sleep_saved_dev = {};
        constinit std::atomic_bool g_usb_sleep_suspended{false};
        char g_sleep_vgc_xci_path[512] = {};
        s64  g_sleep_wake_grace_deadline_tick = 0;

        /* Ventana de gracia (4.5 s) ante micro-cortes/reinicios del puente USB con un XCI montado */
        struct DropGraceSavedUsbDevice {
            bool valid;
            s32  if_id;
            u16  vid;
            u16  pid;
            bool was_notified;
            char label[64];
        };
        DropGraceSavedUsbDevice    g_drop_grace_dev = {};
        constinit std::atomic_bool g_usb_drop_grace_active{false};
        char g_drop_grace_vgc_xci_path[512] = {};
        s64  g_drop_grace_deadline_tick     = 0;

        void UsbPscThreadFunc(void *) {
            while (true) {
                if (R_SUCCEEDED(::eventWait(std::addressof(g_usb_psc_mod.event), UINT64_MAX))) {
                    ::PscPmState st = ::PscPmState_Awake;
                    u32 flags = 0;
                    if (R_SUCCEEDED(::pscPmModuleGetRequest(std::addressof(g_usb_psc_mod), std::addressof(st), std::addressof(flags)))) {
                        const bool was_awake = g_usb_full_awake.load(std::memory_order_acquire);
                        const bool now_awake = (st == ::PscPmState_Awake);
                        g_usb_psc_state.store(static_cast<u32>(st), std::memory_order_release);
                        g_usb_full_awake.store(now_awake, std::memory_order_release);
                        if (!now_awake) {
                            g_usb_sleep_epoch.fetch_add(1u, std::memory_order_acq_rel);
                        } else if (!was_awake) {
                            g_usb_last_wake_tick.store(os::GetSystemTick().GetInt64Value(), std::memory_order_release);
                        }
                        /* Confirmar de inmediato a PSC sin locks ni I/O para jamas bloquear reposo/despertar */
                        (void)::pscPmModuleAcknowledge(std::addressof(g_usb_psc_mod), st);
                    }
                }
            }
        }

        void StartUsbPscMonitor() {
            if (g_usb_psc_ready.load(std::memory_order_acquire)) return;
            Result rc = ::pscmInitialize();
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][PSC][WARN] pscmInitialize fallo rc=0x%X (continuando sin filtro de reposo)", rc.GetValue());
                return;
            }
            const u32 deps[1] = { static_cast<u32>(::PscPmModuleId_Usb) };
            rc = ::pscmGetPmModule(std::addressof(g_usb_psc_mod), static_cast<::PscPmModuleId>(0x564), deps, 1, true);
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][PSC][WARN] pscmGetPmModule(0x564) fallo rc=0x%X", rc.GetValue());
                ::pscmExit();
                return;
            }
            rc = os::CreateThread(std::addressof(g_usb_psc_thread), UsbPscThreadFunc, nullptr,
                                  g_usb_psc_thread_stack, sizeof(g_usb_psc_thread_stack),
                                  os::DefaultThreadPriority - 4);
            if (R_SUCCEEDED(rc)) {
                os::SetThreadNamePointer(std::addressof(g_usb_psc_thread), "ams.mitm.vgc_psc");
                os::StartThread(std::addressof(g_usb_psc_thread));
                g_usb_psc_ready.store(true, std::memory_order_release);
                VgcLog("[mitm][USB][PSC] Monitor de energia activo (mod=0x564, dep=Usb)");
            } else {
                VgcLog("[mitm][USB][PSC][WARN] CreateThread PSC fallo rc=0x%X", rc.GetValue());
                ::pscPmModuleFinalize(std::addressof(g_usb_psc_mod));
                ::pscPmModuleClose(std::addressof(g_usb_psc_mod));
                ::pscmExit();
            }
        }

        /* ---------------- Utilidades de cache de bloques ---------------- */
        void InvalidateBlockCacheForDevice(int dev_index) {
            for (size_t i = 0; i < BlockCacheSlots; i++) {
                if (g_block_cache[i].valid && g_block_cache[i].dev_index == dev_index) {
                    g_block_cache[i].valid = false;
                }
            }
            for (size_t i = 0; i < OpenFileCacheSlots; i++) {
                if (g_open_file_cache[i].valid && g_open_file_cache[i].file != nullptr) {
                    const int vi = g_open_file_cache[i].file->volume_index;
                    if (vi >= 0 && vi < static_cast<int>(MaxUsbVolumes) && g_volumes[vi].dev_index == dev_index) {
                        g_open_file_cache[i].valid = false;
                        g_open_file_cache[i].path[0] = '\0';
                        g_open_file_cache[i].file.reset();
                    }
                }
            }
            for (size_t i = 0; i < DirCacheSlots; i++) {
                if (g_dir_cache[i].valid) {
                    const int vi = g_dir_cache[i].vol_idx;
                    if (vi >= 0 && vi < static_cast<int>(MaxUsbVolumes) && g_volumes[vi].dev_index == dev_index) {
                        g_dir_cache[i].valid = false;
                        g_dir_cache[i].items.clear();
                    }
                }
            }
        }

        /* ---------------- Transporte USB BOT (Bulk-Only Transport) & SCSI ---------------- */
        Result BotClearEndpointHalt(UsbDeviceCtx &dev, u8 ep_addr) {
            u32 xfer = 0;
            return ::usbHsIfCtrlXfer(std::addressof(dev.if_sess), 0x02, 0x01 /* CLEAR_FEATURE */, 0x00 /* ENDPOINT_HALT */, ep_addr, 0, nullptr, std::addressof(xfer));
        }

        Result BotMassStorageReset(UsbDeviceCtx &dev) {
            u32 xfer = 0;
            Result rc = ::usbHsIfCtrlXfer(std::addressof(dev.if_sess), 0x21, 0xFF, 0, dev.if_num, 0, nullptr, std::addressof(xfer));
            const Result h_in  = BotClearEndpointHalt(dev, dev.ep_in_addr);
            const Result h_out = BotClearEndpointHalt(dev, dev.ep_out_addr);
            if (R_FAILED(rc) && R_FAILED(h_in) && R_FAILED(h_out)) {
                /* Los 3 comandos de control fallaron: el puente USB se desconecto/reinicio fisicamente */
                dev.transport_dead = true;
                return rc;
            }
            os::SleepThread(TimeSpan::FromMilliSeconds(50));
            return rc;
        }

        void RecoverDeviceAfterTimeoutLocked(UsbDeviceCtx &dev) {
            if (!dev.active) return;
            VgcLog("[mitm][USB][WARN] Timeout DMA detectado en %04X:%04X (if_id=%d) -> cerrando/reabriendo endpoints para cancelar URBs",
                   dev.vid, dev.pid, dev.if_id);
            /* Cerrar endpoints cancela cualquier transferencia asincrona en vuelo sobre g_usb_cbw_buf / g_usb_dma_buf */
            if (dev.ep_in_open)  { ::usbHsEpClose(std::addressof(dev.ep_in));  dev.ep_in_open  = false; }
            if (dev.ep_out_open) { ::usbHsEpClose(std::addressof(dev.ep_out)); dev.ep_out_open = false; }
            BotMassStorageReset(dev);
            if (dev.ep_in_desc.bLength != 0 && dev.ep_out_desc.bLength != 0) {
                if (R_SUCCEEDED(::usbHsIfOpenUsbEp(std::addressof(dev.if_sess), std::addressof(dev.ep_in), 1,
                                                   dev.ep_in_desc.wMaxPacketSize, std::addressof(dev.ep_in_desc)))) {
                    dev.ep_in_open = true;
                }
                if (dev.ep_in_open &&
                    R_SUCCEEDED(::usbHsIfOpenUsbEp(std::addressof(dev.if_sess), std::addressof(dev.ep_out), 1,
                                                   dev.ep_out_desc.wMaxPacketSize, std::addressof(dev.ep_out_desc)))) {
                    dev.ep_out_open = true;
                } else if (dev.ep_in_open) {
                    ::usbHsEpClose(std::addressof(dev.ep_in));
                    dev.ep_in_open = false;
                }
            }
        }

        u8 BotGetMaxLun(UsbDeviceCtx &dev) {
            std::memset(g_usb_cbw_buf, 0, sizeof(g_usb_cbw_buf));
            u32 xfer = 0;
            const Result rc = ::usbHsIfCtrlXfer(std::addressof(dev.if_sess), 0xA1, 0xFE, 0, dev.if_num, 1, g_usb_cbw_buf, std::addressof(xfer));
            if (R_SUCCEEDED(rc) && xfer >= 1 && g_usb_cbw_buf[0] < 4) {
                return g_usb_cbw_buf[0];
            }
            /* Muchos pendrives de 1 sola LUN responden STALL a GetMaxLun -> asumir 0 */
            return 0;
        }

        /* Transferencia Bulk con timeout acotado via usbHsEpPostBufferAsync (evita colgar g_usb_lock si el USB cae o colisiona). */
        Result BotEpTransferWithTimeout(::UsbHsClientEpSession *ep, void *buffer, u32 size, u32 *out_transferred, u64 timeout_ns, bool *out_timed_out = nullptr) {
            if (out_transferred) *out_transferred = 0;
            if (out_timed_out)   *out_timed_out   = false;
            if (!ep) return ams::fs::ResultTargetNotFound();

            ::Event *ev = ::usbHsEpGetXferEvent(ep);
            if (!ev || !::eventActive(ev)) {
                return ::usbHsEpPostBuffer(ep, buffer, size, out_transferred);
            }

            /* Drenar cualquier senal residual antes de lanzar la transferencia asincrona */
            if (R_SUCCEEDED(::eventWait(ev, 0))) {
                ::eventClear(ev);
            }

            u32 xfer_id = 0;
            Result rc = ::usbHsEpPostBufferAsync(ep, buffer, size, static_cast<u64>(size), std::addressof(xfer_id));
            if (R_FAILED(rc)) {
                return rc;
            }

            const os::Tick deadline = os::GetSystemTick() + os::ConvertToTick(TimeSpan::FromNanoSeconds(static_cast<s64>(timeout_ns)));
            while (true) {
                const os::Tick now = os::GetSystemTick();
                if (now >= deadline) {
                    if (out_timed_out) *out_timed_out = true;
                    VgcLog("[mitm][USB][ERR] EP transfer timeout (%llums, sz=%u, xferId=%u)",
                           static_cast<unsigned long long>(timeout_ns / 1000000ULL), size, xfer_id);
                    return ams::fs::ResultTargetNotFound();
                }
                const s64 rem_ns = (deadline - now).ToTimeSpan().GetNanoSeconds();
                const u64 wait_ns = rem_ns > 0 ? static_cast<u64>(rem_ns) : 1000000ULL;

                const Result wrc = ::eventWait(ev, wait_ns);
                if (R_FAILED(wrc)) {
                    if (out_timed_out) *out_timed_out = true;
                    VgcLog("[mitm][USB][ERR] EP eventWait fallo/timeout rc=0x%X (sz=%u, xferId=%u)",
                           wrc.GetValue(), size, xfer_id);
                    return ams::fs::ResultTargetNotFound();
                }
                ::eventClear(ev);

                ::UsbHsXferReport reports[8] = {};
                u32 report_cnt = 0;
                const Result rrc = ::usbHsEpGetXferReport(ep, reports, 8, std::addressof(report_cnt));
                if (R_FAILED(rrc)) {
                    return rrc;
                }
                for (u32 i = 0; i < report_cnt; i++) {
                    if (reports[i].xferId == xfer_id) {
                        if (out_transferred) *out_transferred = reports[i].transferredSize;
                        return reports[i].res;
                    }
                }
                /* Si el reporte encontrado no tenia xferId coincidente, seguir esperando hasta deadline */
            }
        }

        constexpr u64 UsbBotCtrlTimeoutNs = 2500000000ULL; /* 2.5 s para CBW / CSW */
        constexpr u64 UsbBotDataTimeoutNs = 4000000000ULL; /* 4.0 s para bloque Data-IN / Data-OUT */

        Result BotSendScsiCommand(UsbDeviceCtx &dev, u8 lun, const u8 *cdb, u8 cdb_len, void *data_in, u32 data_len, u8 *out_csw_status, u32 *out_xfer_len = nullptr) {
            if (!dev.active || dev.transport_dead || !dev.ep_in_open || !dev.ep_out_open || data_len > UsbDmaBufSize) {
                return ams::fs::ResultTargetNotFound();
            }

            const u32 max_pkt = (dev.ep_in_max_pkt > 0) ? dev.ep_in_max_pkt : 512u;

            for (int attempt = 0; attempt < 3; attempt++) {
                const u32 tag = ++dev.csw_tag;
                BotCbw cbw{};
                cbw.signature            = 0x43425355u;
                cbw.tag                  = tag;
                cbw.data_transfer_length = data_len;
                cbw.flags                = (data_len > 0) ? 0x80u : 0x00u;
                cbw.lun                  = lun & 0x0Fu;
                cbw.cb_length            = cdb_len;
                std::memcpy(cbw.cb, cdb, std::min<size_t>(cdb_len, sizeof(cbw.cb)));

                std::memcpy(g_usb_cbw_buf, std::addressof(cbw), sizeof(cbw));
                u32 transferred = 0;
                bool timed_out = false;
                Result rc = BotEpTransferWithTimeout(std::addressof(dev.ep_out), g_usb_cbw_buf, sizeof(cbw), std::addressof(transferred), UsbBotCtrlTimeoutNs, std::addressof(timed_out));
                if (R_FAILED(rc) || transferred != sizeof(cbw)) {
                    VgcLog("[mitm][USB][ERR] CBW cmd=0x%02X fallido rc=0x%X xfer=%u to=%d (intento %d)", cdb[0], rc.GetValue(), transferred, timed_out ? 1 : 0, attempt + 1);
                    if (timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                    BotMassStorageReset(dev);
                    if (dev.transport_dead) return ams::fs::ResultTargetNotFound();
                    continue;
                }

                Result data_rc = ResultSuccess();
                u32 data_transferred = 0;
                bool data_timed_out = false;
                if (data_len > 0) {
                    /* Soportar transferencias divididas por el controlador host sin truncar datos */
                    while (data_transferred < data_len) {
                        u32 chunk_xfer = 0;
                        const u32 want = data_len - data_transferred;
                        data_rc = BotEpTransferWithTimeout(std::addressof(dev.ep_in), g_usb_dma_buf, want, std::addressof(chunk_xfer), UsbBotDataTimeoutNs, std::addressof(data_timed_out));
                        if (R_FAILED(data_rc)) {
                            if (data_timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                            BotClearEndpointHalt(dev, dev.ep_in_addr);
                            /* Aunque la fase de datos haya hecho STALL, la especificacion BOT exige leer el CSW */
                            break;
                        }
                        if (chunk_xfer > 0) {
                            const u32 safe_copy = std::min<u32>(chunk_xfer, want);
                            if (data_in != nullptr) {
                                std::memcpy(static_cast<u8 *>(data_in) + data_transferred, g_usb_dma_buf, safe_copy);
                            }
                            data_transferred += safe_copy;
                        }
                        /* Paquete corto (< max_pkt o 0 bytes) indica fin de fase de datos segun USB BOT */
                        if (chunk_xfer == 0 || (chunk_xfer % max_pkt) != 0) {
                            break;
                        }
                    }
                }

                /* Leer CSW (13 bytes) */
                std::memset(g_usb_cbw_buf, 0, 64);
                u32 csw_xfer = 0;
                bool csw_timed_out = false;
                rc = BotEpTransferWithTimeout(std::addressof(dev.ep_in), g_usb_cbw_buf, sizeof(BotCsw), std::addressof(csw_xfer), UsbBotCtrlTimeoutNs, std::addressof(csw_timed_out));
                if ((R_FAILED(rc) || csw_xfer != sizeof(BotCsw)) && !csw_timed_out) {
                    BotClearEndpointHalt(dev, dev.ep_in_addr);
                    csw_xfer = 0;
                    rc = BotEpTransferWithTimeout(std::addressof(dev.ep_in), g_usb_cbw_buf, sizeof(BotCsw), std::addressof(csw_xfer), UsbBotCtrlTimeoutNs, std::addressof(csw_timed_out));
                }
                if (R_FAILED(rc) || csw_xfer != sizeof(BotCsw)) {
                    VgcLog("[mitm][USB][ERR] CSW cmd=0x%02X fallido rc=0x%X data_rc=0x%X xfer=%u to=%d (intento %d)", cdb[0], rc.GetValue(), data_rc.GetValue(), csw_xfer, csw_timed_out ? 1 : 0, attempt + 1);
                    if (csw_timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                    BotMassStorageReset(dev);
                    if (dev.transport_dead) return ams::fs::ResultTargetNotFound();
                    continue;
                }

                BotCsw csw{};
                std::memcpy(std::addressof(csw), g_usb_cbw_buf, sizeof(csw));
                if (csw.signature != 0x53425355u || csw.tag != tag || csw.status == 2) {
                    VgcLog("[mitm][USB][ERR] CSW invalido sig=0x%08X tag=0x%X/0x%X st=%u -> Reset", csw.signature, csw.tag, tag, csw.status);
                    BotMassStorageReset(dev);
                    if (dev.transport_dead) return ams::fs::ResultTargetNotFound();
                    continue;
                }

                /* Si la fase de datos fallo pero el CSW dice Passed (0), reintentar tras reset para no devolver datos corruptos */
                if (data_len > 0 && R_FAILED(data_rc) && csw.status == 0) {
                    VgcLog("[mitm][USB][ERR] Data-IN cmd=0x%02X fallo rc=0x%X (xfer=%u/%u) con CSW=0 -> Reset",
                           cdb[0], data_rc.GetValue(), data_transferred, data_len);
                    BotMassStorageReset(dev);
                    if (dev.transport_dead) return ams::fs::ResultTargetNotFound();
                    continue;
                }

                if (out_csw_status) *out_csw_status = csw.status;
                if (out_xfer_len)   *out_xfer_len   = data_transferred;
                R_SUCCEED();
            }

            return ams::fs::ResultTargetNotFound();
        }

        Result BotSendScsiWriteCommand(UsbDeviceCtx &dev, u8 lun, const u8 *cdb, u8 cdb_len, const void *data_out, u32 data_len, u8 *out_csw_status) {
            if (!dev.active || !dev.ep_in_open || !dev.ep_out_open || data_len > UsbDmaBufSize) {
                return ams::fs::ResultTargetNotFound();
            }

            for (int attempt = 0; attempt < 3; attempt++) {
                const u32 tag = ++dev.csw_tag;
                BotCbw cbw{};
                cbw.signature            = 0x43425355u;
                cbw.tag                  = tag;
                cbw.data_transfer_length = data_len;
                cbw.flags                = 0x00u; /* Data-OUT (Host -> Device) */
                cbw.lun                  = lun & 0x0Fu;
                cbw.cb_length            = cdb_len;
                std::memcpy(cbw.cb, cdb, std::min<size_t>(cdb_len, sizeof(cbw.cb)));

                std::memcpy(g_usb_cbw_buf, std::addressof(cbw), sizeof(cbw));
                u32 transferred = 0;
                bool timed_out = false;
                Result rc = BotEpTransferWithTimeout(std::addressof(dev.ep_out), g_usb_cbw_buf, sizeof(cbw), std::addressof(transferred), UsbBotCtrlTimeoutNs, std::addressof(timed_out));
                if (R_FAILED(rc) || transferred != sizeof(cbw)) {
                    VgcLog("[mitm][USB][ERR] CBW-OUT cmd=0x%02X fallido rc=0x%X xfer=%u to=%d (intento %d)", cdb[0], rc.GetValue(), transferred, timed_out ? 1 : 0, attempt + 1);
                    if (timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                    BotMassStorageReset(dev);
                    continue;
                }

                Result data_rc = ResultSuccess();
                u32 data_sent = 0;
                bool data_timed_out = false;
                if (data_len > 0 && data_out != nullptr) {
                    std::memcpy(g_usb_dma_buf, data_out, data_len);
                    while (data_sent < data_len) {
                        u32 chunk_xfer = 0;
                        const u32 want = data_len - data_sent;
                        data_rc = BotEpTransferWithTimeout(std::addressof(dev.ep_out), g_usb_dma_buf + data_sent, want, std::addressof(chunk_xfer), UsbBotDataTimeoutNs, std::addressof(data_timed_out));
                        if (R_FAILED(data_rc)) {
                            if (data_timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                            BotClearEndpointHalt(dev, dev.ep_out_addr);
                            break;
                        }
                        if (chunk_xfer == 0) {
                            data_rc = ams::fs::ResultTargetNotFound();
                            break;
                        }
                        data_sent += std::min<u32>(chunk_xfer, want);
                    }
                }

                /* Leer CSW (13 bytes) */
                std::memset(g_usb_cbw_buf, 0, 64);
                u32 csw_xfer = 0;
                bool csw_timed_out = false;
                rc = BotEpTransferWithTimeout(std::addressof(dev.ep_in), g_usb_cbw_buf, sizeof(BotCsw), std::addressof(csw_xfer), UsbBotCtrlTimeoutNs, std::addressof(csw_timed_out));
                if ((R_FAILED(rc) || csw_xfer != sizeof(BotCsw)) && !csw_timed_out) {
                    BotClearEndpointHalt(dev, dev.ep_in_addr);
                    csw_xfer = 0;
                    rc = BotEpTransferWithTimeout(std::addressof(dev.ep_in), g_usb_cbw_buf, sizeof(BotCsw), std::addressof(csw_xfer), UsbBotCtrlTimeoutNs, std::addressof(csw_timed_out));
                }
                if (R_FAILED(rc) || csw_xfer != sizeof(BotCsw)) {
                    VgcLog("[mitm][USB][ERR] CSW-OUT cmd=0x%02X fallido rc=0x%X xfer=%u to=%d (intento %d)", cdb[0], rc.GetValue(), csw_xfer, csw_timed_out ? 1 : 0, attempt + 1);
                    if (csw_timed_out) { RecoverDeviceAfterTimeoutLocked(dev); return ams::fs::ResultTargetNotFound(); }
                    BotMassStorageReset(dev);
                    continue;
                }

                BotCsw csw{};
                std::memcpy(std::addressof(csw), g_usb_cbw_buf, sizeof(csw));
                if (csw.signature != 0x53425355u || csw.tag != tag || csw.status == 2) {
                    VgcLog("[mitm][USB][ERR] CSW-OUT invalido sig=0x%08X tag=0x%X/0x%X st=%u -> Reset", csw.signature, csw.tag, tag, csw.status);
                    BotMassStorageReset(dev);
                    continue;
                }

                if (data_len > 0 && (R_FAILED(data_rc) || data_sent != data_len) && csw.status == 0) {
                    VgcLog("[mitm][USB][ERR] Data-OUT incompleto cmd=0x%02X rc=0x%X sent=%u/%u -> Reset", cdb[0], data_rc.GetValue(), data_sent, data_len);
                    BotMassStorageReset(dev);
                    continue;
                }

                if (out_csw_status) *out_csw_status = csw.status;
                R_SUCCEED();
            }
            return ams::fs::ResultTargetNotFound();
        }

        bool ScsiRequestSense(UsbDeviceCtx &dev, u8 lun, u8 *out_sense_key = nullptr, u8 *out_asc = nullptr);

        bool ScsiWriteBlocks(UsbDeviceCtx &dev, u8 lun, u32 block_size, u64 lba, u32 block_count, const void *src) {
            if (block_count == 0) return true;
            if (block_size == 0 || !src) return false;
            constexpr size_t MaxWriteXferPerScsi = 0x10000; /* 64 KB para escrituras seguras */
            const u32 max_blocks_per_xfer = std::max<u32>(1u, static_cast<u32>(MaxWriteXferPerScsi / block_size));
            const u8 *in = static_cast<const u8 *>(src);
            u64 cur_lba = lba;
            u32 rem = block_count;

            while (rem > 0) {
                const u32 chunk = std::min<u32>(rem, max_blocks_per_xfer);
                const u32 bytes = chunk * block_size;
                bool ok = false;

                for (int retry = 0; retry < 3; retry++) {
                    u8 st = 0xFF;
                    Result rc = ResultSuccess();
                    if (cur_lba + chunk <= 0xFFFFFFFFULL && chunk <= 0xFFFFu) {
                        u8 cdb10[10] = {
                            0x2A, 0,
                            static_cast<u8>((cur_lba >> 24) & 0xFF),
                            static_cast<u8>((cur_lba >> 16) & 0xFF),
                            static_cast<u8>((cur_lba >> 8)  & 0xFF),
                            static_cast<u8>(cur_lba & 0xFF),
                            0,
                            static_cast<u8>((chunk >> 8) & 0xFF),
                            static_cast<u8>(chunk & 0xFF),
                            0
                        };
                        rc = BotSendScsiWriteCommand(dev, lun, cdb10, sizeof(cdb10), in, bytes, std::addressof(st));
                    } else {
                        u8 cdb16[16] = {
                            0x8A, 0,
                            static_cast<u8>((cur_lba >> 56) & 0xFF),
                            static_cast<u8>((cur_lba >> 48) & 0xFF),
                            static_cast<u8>((cur_lba >> 40) & 0xFF),
                            static_cast<u8>((cur_lba >> 32) & 0xFF),
                            static_cast<u8>((cur_lba >> 24) & 0xFF),
                            static_cast<u8>((cur_lba >> 16) & 0xFF),
                            static_cast<u8>((cur_lba >> 8)  & 0xFF),
                            static_cast<u8>(cur_lba & 0xFF),
                            static_cast<u8>((chunk >> 24) & 0xFF),
                            static_cast<u8>((chunk >> 16) & 0xFF),
                            static_cast<u8>((chunk >> 8)  & 0xFF),
                            static_cast<u8>(chunk & 0xFF),
                            0, 0
                        };
                        rc = BotSendScsiWriteCommand(dev, lun, cdb16, sizeof(cdb16), in, bytes, std::addressof(st));
                    }

                    if (R_SUCCEEDED(rc) && st == 0) {
                        ok = true;
                        break;
                    }
                    u8 sk = 0, asc = 0;
                    if (st == 1) ScsiRequestSense(dev, lun, std::addressof(sk), std::addressof(asc));
                    VgcLog("[mitm][USB][WARN] ScsiWriteBlocks fallo lba=%llu blks=%u rc=0x%X st=%u sk=0x%X asc=0x%02X (intento %d)",
                           static_cast<unsigned long long>(cur_lba), chunk, rc.GetValue(), st, sk, asc, retry + 1);
                    os::SleepThread(TimeSpan::FromMilliSeconds(25));
                }

                if (!ok) {
                    VgcLog("[mitm][USB][ERR] ScsiWriteBlocks abortado lba=%llu blks=%u", static_cast<unsigned long long>(cur_lba), chunk);
                    return false;
                }
                cur_lba += chunk;
                in      += bytes;
                rem     -= chunk;
            }
            return true;
        }

        void ScsiSyncCache(UsbDeviceCtx &dev, u8 lun) {
            if (!dev.active || !dev.ep_in_open || !dev.ep_out_open) return;
            u8 cdb10[10] = { 0x35, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
            u8 st = 0xFF;
            (void)BotSendScsiWriteCommand(dev, lun, cdb10, sizeof(cdb10), nullptr, 0, std::addressof(st));
        }

        bool ScsiRequestSense(UsbDeviceCtx &dev, u8 lun, u8 *out_sense_key, u8 *out_asc) {
            u8 cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
            u8 sense[18] = {};
            u8 st = 0xFF;
            if (R_FAILED(BotSendScsiCommand(dev, lun, cdb, sizeof(cdb), sense, sizeof(sense), std::addressof(st))) || st != 0) {
                return false;
            }
            if (out_sense_key) *out_sense_key = sense[2] & 0x0F;
            if (out_asc)       *out_asc       = sense[12];
            return true;
        }

        bool ScsiInquiry(UsbDeviceCtx &dev, u8 lun, char *out_label, size_t label_sz, u8 *out_pdt) {
            u8 cdb[6] = { 0x12, 0, 0, 0, 36, 0 };
            u8 inq[36] = {};
            u8 st = 0xFF;
            if (R_FAILED(BotSendScsiCommand(dev, lun, cdb, sizeof(cdb), inq, sizeof(inq), std::addressof(st))) || st != 0) {
                return false;
            }
            if (out_pdt) *out_pdt = inq[0] & 0x1F;
            char vend[16] = {}, prod[24] = {};
            TrimCopy(vend, sizeof(vend), inq + 8, 8);
            TrimCopy(prod, sizeof(prod), inq + 16, 16);
            if (vend[0] && prod[0]) {
                std::snprintf(out_label, label_sz, "%s %s", vend, prod);
            } else if (prod[0]) {
                std::snprintf(out_label, label_sz, "%s", prod);
            } else if (vend[0]) {
                std::snprintf(out_label, label_sz, "%s", vend);
            } else {
                std::snprintf(out_label, label_sz, "USB %04X:%04X", dev.vid, dev.pid);
            }
            return true;
        }

        bool ScsiWaitUnitReady(UsbDeviceCtx &dev, u8 lun) {
            u8 cdb[6] = { 0x00, 0, 0, 0, 0, 0 };
            for (int i = 0; i < 15; i++) {
                u8 st = 0xFF;
                if (R_SUCCEEDED(BotSendScsiCommand(dev, lun, cdb, sizeof(cdb), nullptr, 0, std::addressof(st)))) {
                    if (st == 0) return true;
                    u8 sk = 0, asc = 0;
                    ScsiRequestSense(dev, lun, std::addressof(sk), std::addressof(asc));
                    if (i == 0 || i == 14) {
                        VgcLog("[mitm][USB] LUN %u TEST UNIT READY st=%u sense_key=0x%X asc=0x%02X (intento %d)", lun, st, sk, asc, i + 1);
                    }
                    /* 0x02 / 0x3A = Medium not present (lector SD vacio) -> salir rapido */
                    if (sk == 0x02 && asc == 0x3A && i >= 2) {
                        return false;
                    }
                }
                os::SleepThread(TimeSpan::FromMilliSeconds(200));
            }
            return false;
        }

        bool ScsiReadCapacity(UsbDeviceCtx &dev, u8 lun, u64 *out_blocks, u32 *out_block_size) {
            /* READ CAPACITY (10) */
            u8 cdb10[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
            u8 cap10[8]  = {};
            u8 st = 0xFF;
            if (R_FAILED(BotSendScsiCommand(dev, lun, cdb10, sizeof(cdb10), cap10, sizeof(cap10), std::addressof(st)))) {
                return false;
            }
            if (st != 0) {
                ScsiRequestSense(dev, lun);
                if (R_FAILED(BotSendScsiCommand(dev, lun, cdb10, sizeof(cdb10), cap10, sizeof(cap10), std::addressof(st))) || st != 0) {
                    return false;
                }
            }
            const u32 last_lba10 = RdBe32(cap10);
            const u32 blk_sz10   = RdBe32(cap10 + 4);

            if (last_lba10 == 0xFFFFFFFFu) {
                /* Disco > 2 TB: READ CAPACITY (16) */
                u8 cdb16[16] = { 0x9E, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
                u8 cap16[32] = {};
                if (R_SUCCEEDED(BotSendScsiCommand(dev, lun, cdb16, sizeof(cdb16), cap16, sizeof(cap16), std::addressof(st))) && st == 0) {
                    const u64 last_lba16 = RdBe64(cap16);
                    const u32 blk_sz16   = RdBe32(cap16 + 8);
                    if (blk_sz16 >= 512 && blk_sz16 <= 4096 && (blk_sz16 & (blk_sz16 - 1)) == 0) {
                        *out_blocks     = last_lba16 + 1;
                        *out_block_size = blk_sz16;
                        return true;
                    }
                }
            }

            if (blk_sz10 >= 512 && blk_sz10 <= 4096 && (blk_sz10 & (blk_sz10 - 1)) == 0 && last_lba10 > 0) {
                *out_blocks     = static_cast<u64>(last_lba10) + 1ULL;
                *out_block_size = blk_sz10;
                return true;
            }
            return false;
        }

        bool ScsiReadBlocks(UsbDeviceCtx &dev, u8 lun, u32 block_size, u64 start_lba, u32 num_blocks, void *dst) {
            u8 *out = static_cast<u8 *>(dst);
            u64 cur_lba = start_lba;
            u32 remain  = num_blocks;

            while (remain > 0) {
                const u32 cur_max_xfer = (dev.max_scsi_xfer >= 0x10000u && dev.max_scsi_xfer <= UsbDmaBufSize)
                                         ? dev.max_scsi_xfer : 0x10000u;
                const u32 max_blocks_per_req = std::max<u32>(1u, cur_max_xfer / block_size);
                const u32 chunk = std::min<u32>(remain, max_blocks_per_req);
                const u32 bytes = chunk * block_size;
                bool chunk_ok = false;
                bool downgrade_64k = false;

                for (int retry = 0; retry < 3; retry++) {
                    u8 st = 0xFF;
                    u32 xfer_len = 0;
                    Result rc = ResultSuccess();

                    if (cur_lba + chunk <= 0xFFFFFFFFULL && chunk <= 0xFFFFu) {
                        u8 cdb10[10] = {
                            0x28, 0,
                            static_cast<u8>((cur_lba >> 24) & 0xFF),
                            static_cast<u8>((cur_lba >> 16) & 0xFF),
                            static_cast<u8>((cur_lba >> 8)  & 0xFF),
                            static_cast<u8>(cur_lba & 0xFF),
                            0,
                            static_cast<u8>((chunk >> 8) & 0xFF),
                            static_cast<u8>(chunk & 0xFF),
                            0
                        };
                        rc = BotSendScsiCommand(dev, lun, cdb10, sizeof(cdb10), out, bytes, std::addressof(st), std::addressof(xfer_len));
                    } else {
                        u8 cdb16[16] = {
                            0x88, 0,
                            static_cast<u8>((cur_lba >> 56) & 0xFF),
                            static_cast<u8>((cur_lba >> 48) & 0xFF),
                            static_cast<u8>((cur_lba >> 40) & 0xFF),
                            static_cast<u8>((cur_lba >> 32) & 0xFF),
                            static_cast<u8>((cur_lba >> 24) & 0xFF),
                            static_cast<u8>((cur_lba >> 16) & 0xFF),
                            static_cast<u8>((cur_lba >> 8)  & 0xFF),
                            static_cast<u8>(cur_lba & 0xFF),
                            static_cast<u8>((chunk >> 24) & 0xFF),
                            static_cast<u8>((chunk >> 16) & 0xFF),
                            static_cast<u8>((chunk >> 8)  & 0xFF),
                            static_cast<u8>(chunk & 0xFF),
                            0, 0
                        };
                        rc = BotSendScsiCommand(dev, lun, cdb16, sizeof(cdb16), out, bytes, std::addressof(st), std::addressof(xfer_len));
                    }

                    if (R_SUCCEEDED(rc) && st == 0 && xfer_len == bytes) {
                        chunk_ok = true;
                        break;
                    }

                    u8 sk = 0, asc = 0;
                    if (st == 1) {
                        ScsiRequestSense(dev, lun, std::addressof(sk), std::addressof(asc));
                    }
                    VgcLog("[mitm][USB][WARN] ScsiReadBlocks fallo lba=%llu blks=%u rc=0x%X st=%u xfer=%u/%u sk=0x%X asc=0x%02X (intento %d)",
                           static_cast<unsigned long long>(cur_lba), chunk, rc.GetValue(), st, xfer_len, bytes, sk, asc, retry + 1);
                    /* Si el puente USB rechaza transferencias > 64 KB, degradar permanentemente a 64 KB para ese VID:PID */
                    if (bytes > 0x10000u && dev.max_scsi_xfer > 0x10000u) {
                        dev.max_scsi_xfer = 0x10000u;
                        MarkUsbIdDowngradedLocked(dev.vid, dev.pid);
                        VgcLog("[mitm][USB][WARN] Degradando MaxXfer SCSI a 64 KB (persistente) para %04X:%04X tras fallo 128 KB", dev.vid, dev.pid);
                        if (!dev.transport_dead) {
                            downgrade_64k = true;
                        }
                        break;
                    }
                    if (dev.transport_dead) {
                        /* El dispositivo se desconecto/reinicio fisicamente: liberar g_usb_lock de inmediato para reconexion */
                        break;
                    }
                    if (retry < 2) {
                        if (sk == 0x02 || sk == 0x06) {
                            os::SleepThread(TimeSpan::FromMilliSeconds(50));
                        }
                    }
                }

                if (downgrade_64k) {
                    continue;
                }
                if (!chunk_ok) {
                    VgcLog("[mitm][USB][ERR] ScsiReadBlocks abortado lba=%llu blks=%u (dead=%d)",
                           static_cast<unsigned long long>(cur_lba), chunk, dev.transport_dead ? 1 : 0);
                    return false;
                }
                cur_lba += chunk;
                out     += bytes;
                remain  -= chunk;
            }
            return true;
        }

        /* Lectura arbitraria por byte en disco USB (usa cache LRU de 16 KB para lecturas pequenas/desalineadas) */
        bool DiskReadBytesLocked(int dev_index, u8 lun, u32 vol_gen, u32 block_size, u64 block_count, u64 byte_offset, void *dst, size_t size) {
            if (size == 0) return true;
            if (dev_index < 0 || dev_index >= static_cast<int>(MaxUsbDevices) || !g_devices[dev_index].active || g_devices[dev_index].transport_dead) {
                return false;
            }
            const u64 disk_bytes = block_count * static_cast<u64>(block_size);
            if (byte_offset > disk_bytes || size > disk_bytes - byte_offset) {
                return false;
            }

            UsbDeviceCtx &dev = g_devices[dev_index];
            u8 *out = static_cast<u8 *>(dst);
            u64 cur = byte_offset;
            size_t rem = size;

            /* Lecturas grandes alineadas (>= 32 KB): directo al buffer de usuario para maxima velocidad en juegos */
            if (rem >= 0x8000 && (cur % block_size) == 0 && (rem % block_size) == 0) {
                return ScsiReadBlocks(dev, lun, block_size, cur / block_size, static_cast<u32>(rem / block_size), out);
            }

            while (rem > 0) {
                /* Si el bloque restante es >= 32 KB y alineado, leer directo */
                if (rem >= 0x8000 && (cur % block_size) == 0) {
                    const u32 aligned_blks = static_cast<u32>(rem / block_size);
                    const size_t aligned_bytes = static_cast<size_t>(aligned_blks) * block_size;
                    if (!ScsiReadBlocks(dev, lun, block_size, cur / block_size, aligned_blks, out)) {
                        return false;
                    }
                    cur += aligned_bytes;
                    out += aligned_bytes;
                    rem -= aligned_bytes;
                    continue;
                }

                const u64 page_off = cur & ~(static_cast<u64>(BlockCacheSize) - 1ULL);
                const size_t in_page = static_cast<size_t>(cur - page_off);
                const size_t to_copy = std::min<size_t>(rem, BlockCacheSize - in_page);

                /* Buscar en cache LRU */
                int hit = -1;
                int victim = 0;
                u64 min_tick = UINT64_MAX;
                for (size_t i = 0; i < BlockCacheSlots; i++) {
                    if (g_block_cache[i].valid &&
                        g_block_cache[i].dev_index == dev_index &&
                        g_block_cache[i].lun == lun &&
                        g_block_cache[i].vol_gen == vol_gen &&
                        g_block_cache[i].byte_offset == page_off) {
                        hit = static_cast<int>(i);
                        break;
                    }
                    if (!g_block_cache[i].valid) {
                        victim = static_cast<int>(i);
                        min_tick = 0;
                    } else if (g_block_cache[i].lru_tick < min_tick) {
                        min_tick = g_block_cache[i].lru_tick;
                        victim = static_cast<int>(i);
                    }
                }

                if (hit < 0) {
                    const u64 start_lba = page_off / block_size;
                    const u64 max_lbas  = (start_lba < block_count) ? (block_count - start_lba) : 0;
                    const u32 read_lbas = static_cast<u32>(std::min<u64>(BlockCacheSize / block_size, max_lbas));
                    if (read_lbas == 0 || !ScsiReadBlocks(dev, lun, block_size, start_lba, read_lbas, g_block_cache[victim].data)) {
                        return false;
                    }
                    g_block_cache[victim].valid       = true;
                    g_block_cache[victim].dev_index   = dev_index;
                    g_block_cache[victim].lun         = lun;
                    g_block_cache[victim].vol_gen     = vol_gen;
                    g_block_cache[victim].byte_offset = page_off;
                    hit = victim;
                }

                g_block_cache[hit].lru_tick = ++g_cache_tick;
                std::memcpy(out, g_block_cache[hit].data + in_page, to_copy);
                cur += to_copy;
                out += to_copy;
                rem -= to_copy;
            }
            return true;
        }

        inline bool VolReadBytesLocked(const UsbVolume &vol, u64 vol_rel_offset, void *dst, size_t size) {
            if (!vol.active || vol_rel_offset > vol.part_size_bytes || size > vol.part_size_bytes - vol_rel_offset) {
                return false;
            }
            return DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                       vol.part_start_byte + vol_rel_offset, dst, size);
        }

        void InvalidateBlockCacheRangeLocked(int dev_index, u8 lun, u32 vol_gen, u64 start_byte, u64 length) {
            if (length == 0) return;
            const u64 end_byte = start_byte + length;
            for (size_t i = 0; i < BlockCacheSlots; i++) {
                auto &s = g_block_cache[i];
                if (!s.valid || s.dev_index != dev_index || s.lun != lun || s.vol_gen != vol_gen) continue;
                if (s.byte_offset < end_byte && (s.byte_offset + BlockCacheSize) > start_byte) {
                    s.valid = false;
                }
            }
        }

        void InvalidateOpenFileCacheForVolLocked(int vol_idx) {
            for (size_t i = 0; i < OpenFileCacheSlots; i++) {
                if (g_open_file_cache[i].valid && g_open_file_cache[i].file != nullptr &&
                    g_open_file_cache[i].file->volume_index == vol_idx) {
                    g_open_file_cache[i].valid = false;
                    g_open_file_cache[i].file.reset();
                }
            }
            for (size_t i = 0; i < DirCacheSlots; i++) {
                if (g_dir_cache[i].valid && g_dir_cache[i].vol_idx == vol_idx) {
                    g_dir_cache[i].valid = false;
                    g_dir_cache[i].items.clear();
                }
            }
        }

        bool DiskWriteBytesLocked(int dev_index, u8 lun, u32 vol_gen, u32 block_size, u64 block_count, u64 byte_offset, const void *src, size_t size) {
            if (size == 0) return true;
            if (dev_index < 0 || dev_index >= static_cast<int>(MaxUsbDevices) || !g_devices[dev_index].active || block_size == 0 || block_size > 4096) {
                return false;
            }
            const u64 disk_bytes = block_count * static_cast<u64>(block_size);
            if (byte_offset > disk_bytes || size > disk_bytes - byte_offset) {
                return false;
            }

            UsbDeviceCtx &dev = g_devices[dev_index];
            const u8 *in = static_cast<const u8 *>(src);
            u64 cur = byte_offset;
            size_t rem = size;

            InvalidateBlockCacheRangeLocked(dev_index, lun, vol_gen, byte_offset, size);

            u8 sec_buf[4096];
            while (rem > 0) {
                const u64 mod = cur % block_size;
                if (mod == 0 && rem >= block_size) {
                    const u32 blks = static_cast<u32>(rem / block_size);
                    const size_t bytes = static_cast<size_t>(blks) * block_size;
                    if (!ScsiWriteBlocks(dev, lun, block_size, cur / block_size, blks, in)) {
                        return false;
                    }
                    cur += bytes;
                    in  += bytes;
                    rem -= bytes;
                } else {
                    const u64 lba = cur / block_size;
                    const size_t off_in_sec = static_cast<size_t>(mod);
                    const size_t chunk = std::min<size_t>(rem, static_cast<size_t>(block_size) - off_in_sec);
                    if (!ScsiReadBlocks(dev, lun, block_size, lba, 1, sec_buf)) {
                        return false;
                    }
                    std::memcpy(sec_buf + off_in_sec, in, chunk);
                    if (!ScsiWriteBlocks(dev, lun, block_size, lba, 1, sec_buf)) {
                        return false;
                    }
                    cur += chunk;
                    in  += chunk;
                    rem -= chunk;
                }
            }
            return true;
        }

        inline bool VolWriteBytesLocked(const UsbVolume &vol, u64 vol_rel_offset, const void *src, size_t size) {
            if (!vol.active || vol_rel_offset > vol.part_size_bytes || size > vol.part_size_bytes - vol_rel_offset) {
                return false;
            }
            return DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                        vol.part_start_byte + vol_rel_offset, src, size);
        }

        void AppendExtentCoalesced(std::vector<FileExtent> &extents, u64 disk_byte_offset, u64 length) {
            if (length == 0) return;
            const u64 next_logical = extents.empty() ? 0 : (extents.back().logical_offset + extents.back().length);
            if (!extents.empty()) {
                auto &last = extents.back();
                if (last.disk_byte_offset == UINT64_MAX && disk_byte_offset == UINT64_MAX) {
                    last.length += length;
                    return;
                }
                if (last.disk_byte_offset != UINT64_MAX && disk_byte_offset != UINT64_MAX &&
                    last.disk_byte_offset + last.length == disk_byte_offset) {
                    last.length += length;
                    return;
                }
            }
            extents.push_back(FileExtent{ next_logical, disk_byte_offset, length });
        }

        bool ReadFromExtentsLocked(const UsbVolume &vol, const std::vector<FileExtent> &extents, u64 file_size, u64 offset, void *dst, size_t size, size_t *out_read = nullptr) {
            if (out_read) *out_read = 0;
            if (offset >= file_size) return (size == 0);
            const size_t to_read_total = static_cast<size_t>(std::min<u64>(size, file_size - offset));
            if (to_read_total == 0) return true;

            u8 *out = static_cast<u8 *>(dst);
            u64 cur = offset;
            size_t rem = to_read_total;

            /* Busqueda binaria sobre la tabla ordenada de extents */
            auto it = std::upper_bound(extents.begin(), extents.end(), cur,
                [](u64 off, const FileExtent &e) { return off < e.logical_offset + e.length; });

            while (rem > 0 && it != extents.end()) {
                if (cur < it->logical_offset) {
                    /* Hueco inesperado -> rellenar con ceros */
                    const size_t z = static_cast<size_t>(std::min<u64>(rem, it->logical_offset - cur));
                    std::memset(out, 0, z);
                    cur += z; out += z; rem -= z;
                    continue;
                }
                const u64 in_ext = cur - it->logical_offset;
                const size_t chunk = static_cast<size_t>(std::min<u64>(rem, it->length - in_ext));
                if (it->disk_byte_offset == UINT64_MAX) {
                    std::memset(out, 0, chunk);
                } else {
                    if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                             it->disk_byte_offset + in_ext, out, chunk)) {
                        return false;
                    }
                }
                cur += chunk; out += chunk; rem -= chunk;
                if (cur >= it->logical_offset + it->length) {
                    ++it;
                }
            }

            if (rem > 0) {
                std::memset(out, 0, rem);
            }
            if (out_read) *out_read = to_read_total;
            return true;
        }

        /* ============================================================================ */
        /*                       MOTOR SOLO LECTURA exFAT                               */
        /* ============================================================================ */

        bool ExFatMountLocked(UsbVolume &vol, const u8 *vbr) {
            const u8 bps_shift = vbr[0x6C];
            const u8 spc_shift = vbr[0x6D];
            if (bps_shift < 9 || bps_shift > 12 || spc_shift > 25 || (bps_shift + spc_shift) > 25) {
                return false;
            }
            ExFatMount &ex = vol.exfat;
            ex.bytes_per_sector     = 1u << bps_shift;
            ex.sectors_per_cluster  = 1u << spc_shift;
            ex.cluster_size         = static_cast<u64>(ex.bytes_per_sector) * ex.sectors_per_cluster;
            ex.fat_offset_sec       = RdLe32(vbr + 0x50);
            ex.fat_length_sec       = RdLe32(vbr + 0x54);
            ex.cluster_heap_off_sec = RdLe32(vbr + 0x58);
            ex.cluster_count        = RdLe32(vbr + 0x5C);
            ex.root_dir_cluster     = RdLe32(vbr + 0x60);

            if (ex.cluster_count == 0 || ex.root_dir_cluster < 2 || ex.root_dir_cluster >= ex.cluster_count + 2) {
                return false;
            }
            return true;
        }

        u64 ExFatClusterDiskOffset(const UsbVolume &vol, u32 cluster) {
            const ExFatMount &ex = vol.exfat;
            return vol.part_start_byte +
                   static_cast<u64>(ex.cluster_heap_off_sec) * ex.bytes_per_sector +
                   static_cast<u64>(cluster - 2) * ex.cluster_size;
        }

        bool ExFatReadFatEntryLocked(const UsbVolume &vol, u32 cluster, u32 *out_next) {
            const ExFatMount &ex = vol.exfat;
            if (cluster < 2 || cluster >= ex.cluster_count + 2) return false;
            const u64 fat_rel = static_cast<u64>(ex.fat_offset_sec) * ex.bytes_per_sector + static_cast<u64>(cluster) * 4ULL;
            u8 raw[4] = {};
            if (!VolReadBytesLocked(vol, fat_rel, raw, 4)) return false;
            *out_next = RdLe32(raw);
            return true;
        }

        bool ExFatBuildExtentsLocked(const UsbVolume &vol, u32 first_cluster, u64 data_length, bool no_fat_chain, std::vector<FileExtent> &out_extents) {
            out_extents.clear();
            if (data_length == 0) return true;
            const ExFatMount &ex = vol.exfat;
            if (first_cluster < 2 || first_cluster >= ex.cluster_count + 2) return false;

            const u64 clusters_needed = (data_length + ex.cluster_size - 1) / ex.cluster_size;
            if (no_fat_chain) {
                if (first_cluster + clusters_needed > static_cast<u64>(ex.cluster_count) + 2ULL) {
                    return false;
                }
                AppendExtentCoalesced(out_extents, ExFatClusterDiskOffset(vol, first_cluster), clusters_needed * ex.cluster_size);
                return true;
            }

            /* Lectura por ventanas de 64 KB de la tabla FAT (16,384 entradas por lectura SCSI directa)
             * para evitar cientos de miles de llamadas de 4 bytes en XCIs grandes fragmentados. */
            const u64 fat_base_byte  = static_cast<u64>(ex.fat_offset_sec) * ex.bytes_per_sector;
            const u64 fat_total_bytes = static_cast<u64>(ex.fat_length_sec) * ex.bytes_per_sector;
            constexpr u64 FatWinBytes = 0x10000ULL; /* 64 KB == MaxXferPerScsi */
            std::vector<u8> fat_win(static_cast<size_t>(FatWinBytes));
            u64    win_rel_start = UINT64_MAX;
            size_t win_valid_len = 0;

            u32 cur = first_cluster;
            u64 count = 0;
            while (count < clusters_needed && cur >= 2 && cur < ex.cluster_count + 2) {
                AppendExtentCoalesced(out_extents, ExFatClusterDiskOffset(vol, cur), ex.cluster_size);
                count++;
                if (count >= clusters_needed) break;

                const u64 rel_off = static_cast<u64>(cur) * 4ULL;
                if (rel_off + 4ULL > fat_total_bytes) return false;

                if (win_rel_start == UINT64_MAX || rel_off < win_rel_start || rel_off + 4ULL > win_rel_start + win_valid_len) {
                    const u64 new_rel = (rel_off / FatWinBytes) * FatWinBytes;
                    const size_t want = static_cast<size_t>(std::min<u64>(FatWinBytes, fat_total_bytes - new_rel));
                    if (want < 4 || !VolReadBytesLocked(vol, fat_base_byte + new_rel, fat_win.data(), want)) {
                        return false;
                    }
                    win_rel_start = new_rel;
                    win_valid_len = want;
                }

                const u32 next = RdLe32(fat_win.data() + static_cast<size_t>(rel_off - win_rel_start));
                if (next == cur || next < 2 || next >= ex.cluster_count + 2) break;
                cur = next;
            }
            return count == clusters_needed;
        }

        bool ExFatListDirLocked(const UsbVolume &vol, u32 dir_cluster, u64 dir_size_hint, bool no_fat_chain, std::vector<DirItem> &out_items) {
            out_items.clear();
            const ExFatMount &ex = vol.exfat;
            if (dir_cluster < 2 || dir_cluster >= ex.cluster_count + 2) return false;

            /* Construir cadena de clusters del directorio (limite de seguridad: 64 MB) */
            std::vector<FileExtent> dir_extents;
            u64 total_dir_bytes = 0;
            if (no_fat_chain && dir_size_hint > 0) {
                const u64 capped = std::min<u64>(dir_size_hint, 64ULL * 1024ULL * 1024ULL);
                if (!ExFatBuildExtentsLocked(vol, dir_cluster, capped, true, dir_extents)) return false;
                total_dir_bytes = capped;
            } else {
                u32 cur = dir_cluster;
                for (u32 guard = 0; guard < 1024 && cur >= 2 && cur < ex.cluster_count + 2; guard++) {
                    AppendExtentCoalesced(dir_extents, ExFatClusterDiskOffset(vol, cur), ex.cluster_size);
                    total_dir_bytes += ex.cluster_size;
                    u32 next = 0;
                    if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                    if (next < 2 || next >= ex.cluster_count + 2 || next == cur) break;
                    cur = next;
                }
            }

            /* Recorrer entradas de 32 bytes (en heap para no inflar el stack de hilos IPC) */
            constexpr size_t ChunkBytes = 4096;
            std::vector<u8> buf_vec(ChunkBytes);
            u8 *buf = buf_vec.data();
            bool in_file = false;
            u8   sec_remain = 0;
            bool cur_is_dir = false;
            bool have_stream = false;
            bool cur_no_fat = false;
            u32  cur_cluster = 0;
            u64  cur_size = 0;
            u8   cur_name_len = 0;
            u8   name_utf16[512] = {};
            size_t name_chars = 0;

            for (u64 off = 0; off < total_dir_bytes; off += ChunkBytes) {
                const size_t to_read = static_cast<size_t>(std::min<u64>(ChunkBytes, total_dir_bytes - off));
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, dir_extents, total_dir_bytes, off, buf, to_read, std::addressof(got)) || got < 32) {
                    break;
                }

                for (size_t p = 0; p + 32 <= got; p += 32) {
                    const u8 *e = buf + p;
                    const u8 type = e[0];
                    if (type == 0x00) {
                        /* Fin del directorio */
                        return true;
                    }
                    if (type == 0x85) {
                        in_file     = true;
                        sec_remain  = e[1];
                        cur_is_dir  = (RdLe16(e + 4) & 0x0010u) != 0;
                        have_stream = false;
                        cur_no_fat  = false;
                        cur_cluster = 0;
                        cur_size    = 0;
                        cur_name_len = 0;
                        name_chars  = 0;
                        continue;
                    }
                    if (!in_file) continue;

                    if (type == 0xC0 && sec_remain > 0) {
                        have_stream  = true;
                        cur_no_fat   = (e[1] & 0x02u) != 0;
                        cur_name_len = e[3];
                        cur_cluster  = RdLe32(e + 20);
                        cur_size     = RdLe64(e + 24);
                        sec_remain--;
                    } else if (type == 0xC1 && sec_remain > 0) {
                        const size_t copy_chars = std::min<size_t>(15, (255 > name_chars) ? (255 - name_chars) : 0);
                        if (copy_chars > 0) {
                            std::memcpy(name_utf16 + name_chars * 2, e + 2, copy_chars * 2);
                            name_chars += copy_chars;
                        }
                        sec_remain--;
                    } else if ((type & 0xC0u) == 0xC0u && sec_remain > 0) {
                        /* Entrada secundaria benigna/vendor (ej. 0xE0): consumir sin descartar el archivo */
                        sec_remain--;
                    } else {
                        in_file = false;
                        continue;
                    }

                    if (sec_remain == 0 && have_stream && cur_name_len > 0) {
                        DirItem item{};
                        const size_t real_chars = std::min<size_t>(cur_name_len, name_chars);
                        Utf16LeToUtf8(name_utf16, real_chars, item.name, sizeof(item.name));
                        item.is_dir        = cur_is_dir;
                        item.size          = cur_size;
                        item.first_cluster = cur_cluster;
                        item.no_fat_chain  = cur_no_fat;
                        if (item.name[0] != '\0') {
                            out_items.push_back(item);
                        }
                        in_file = false;
                    }
                }
            }
            return true;
        }

        /* ============================================================================ */
        /*                       MOTOR SOLO LECTURA NTFS                                */
        /* ============================================================================ */

        bool NtfsApplyUsaFixup(u8 *buf, size_t buf_size) {
            if (buf_size < 0x30) return false;
            const u16 usa_off = RdLe16(buf + 4);
            const u16 usa_cnt = RdLe16(buf + 6);
            if (usa_cnt < 2 || static_cast<size_t>(usa_off) + static_cast<size_t>(usa_cnt) * 2 > buf_size) {
                return false;
            }
            for (u16 i = 1; i < usa_cnt; i++) {
                const size_t sec_end = static_cast<size_t>(i) * 512 - 2;
                if (sec_end + 2 > buf_size) break;
                buf[sec_end]     = buf[usa_off + i * 2];
                buf[sec_end + 1] = buf[usa_off + i * 2 + 1];
            }
            return true;
        }

        bool NtfsDecodeDataRuns(const UsbVolume &vol, const u8 *runs, size_t max_len, std::vector<FileExtent> &out_extents) {
            size_t p = 0;
            s64 cur_lcn = 0;
            while (p < max_len) {
                const u8 hdr = runs[p++];
                if (hdr == 0) break;
                const u8 len_sz = hdr & 0x0Fu;
                const u8 off_sz = (hdr >> 4) & 0x0Fu;
                if (len_sz == 0 || len_sz > 8 || off_sz > 8 || p + len_sz + off_sz > max_len) {
                    return false;
                }

                u64 run_clusters = 0;
                for (u8 i = 0; i < len_sz; i++) {
                    run_clusters |= static_cast<u64>(runs[p + i]) << (i * 8);
                }
                p += len_sz;

                if (off_sz == 0) {
                    /* Run sparse */
                    AppendExtentCoalesced(out_extents, UINT64_MAX, run_clusters * vol.ntfs.cluster_size);
                } else {
                    u64 raw_off = 0;
                    for (u8 i = 0; i < off_sz; i++) {
                        raw_off |= static_cast<u64>(runs[p + i]) << (i * 8);
                    }
                    p += off_sz;
                    /* Extension de signo para delta LCN */
                    if (off_sz < 8 && (raw_off & (1ULL << (off_sz * 8 - 1))) != 0) {
                        raw_off |= (~0ULL << (off_sz * 8));
                    }
                    cur_lcn += static_cast<s64>(raw_off);
                    if (cur_lcn < 0) return false;
                    const u64 disk_off = vol.part_start_byte + static_cast<u64>(cur_lcn) * vol.ntfs.cluster_size;
                    AppendExtentCoalesced(out_extents, disk_off, run_clusters * vol.ntfs.cluster_size);
                }
            }
            return true;
        }

        bool NtfsReadMftRecordRawLocked(const UsbVolume &vol, u64 mft_index, u8 *out_rec, size_t rec_size) {
            if (rec_size < vol.ntfs.mft_record_size) return false;
            const u64 mft_off = mft_index * vol.ntfs.mft_record_size;
            if (!vol.ntfs.mft_extents.empty()) {
                const u64 total_mft = vol.ntfs.mft_extents.back().logical_offset + vol.ntfs.mft_extents.back().length;
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, vol.ntfs.mft_extents, total_mft, mft_off, out_rec, vol.ntfs.mft_record_size, std::addressof(got)) ||
                    got != vol.ntfs.mft_record_size) {
                    return false;
                }
            } else {
                const u64 vol_rel = vol.ntfs.mft_lcn * vol.ntfs.cluster_size + mft_off;
                if (!VolReadBytesLocked(vol, vol_rel, out_rec, vol.ntfs.mft_record_size)) {
                    return false;
                }
            }
            if (RdLe32(out_rec) != 0x454C4946u /* 'FILE' */) {
                return false;
            }
            return NtfsApplyUsaFixup(out_rec, vol.ntfs.mft_record_size);
        }

        struct NtfsAttrRunChunk {
            u64 lowest_vcn;
            std::vector<FileExtent> extents;
        };

        /* Recolecta todos los extents (y tamano) de un atributo NTFS (ej. 0x80 $DATA o 0xA0 $INDEX_ALLOCATION),
         * soportando archivos muy fragmentados con $ATTRIBUTE_LIST (0x20) y archivos residentes pequenos. */
        bool NtfsCollectAttributeDataLocked(const UsbVolume &vol, u64 base_mft_index, u32 target_attr_type, bool unnamed_only,
                                            u64 *out_size, std::vector<FileExtent> &out_extents,
                                            std::vector<u8> *out_resident = nullptr, bool *out_is_resident = nullptr) {
            out_extents.clear();
            if (out_resident) out_resident->clear();
            if (out_is_resident) *out_is_resident = false;
            if (out_size) *out_size = 0;

            std::vector<u8> rec(vol.ntfs.mft_record_size);
            if (!NtfsReadMftRecordRawLocked(vol, base_mft_index, rec.data(), rec.size())) {
                return false;
            }

            std::vector<u64> mft_refs;
            mft_refs.push_back(base_mft_index);

            /* 1. Buscar $ATTRIBUTE_LIST (0x20) por si el atributo esta repartido en registros MFT de extension */
            {
                u32 pos = RdLe16(rec.data() + 0x14);
                while (pos + 16 <= rec.size()) {
                    const u8 *a = rec.data() + pos;
                    const u32 type = RdLe32(a);
                    if (type == 0xFFFFFFFFu) break;
                    const u32 alen = RdLe32(a + 4);
                    if (alen < 16 || pos + alen > rec.size()) break;

                    if (type == 0x20u) {
                        std::vector<u8> alist_buf;
                        if (a[8] == 0) {
                            const u32 vlen = RdLe32(a + 0x10);
                            const u16 voff = RdLe16(a + 0x14);
                            if (voff + vlen <= alen) {
                                alist_buf.assign(a + voff, a + voff + vlen);
                            }
                        } else {
                            const u16 run_off = RdLe16(a + 0x20);
                            const u64 dsz = RdLe64(a + 0x30);
                            if (run_off < alen && dsz > 0 && dsz <= 256 * 1024) {
                                std::vector<FileExtent> al_ext;
                                if (NtfsDecodeDataRuns(vol, a + run_off, alen - run_off, al_ext)) {
                                    alist_buf.resize(static_cast<size_t>(dsz));
                                    size_t got = 0;
                                    if (!ReadFromExtentsLocked(vol, al_ext, dsz, 0, alist_buf.data(), alist_buf.size(), std::addressof(got))) {
                                        alist_buf.clear();
                                    }
                                }
                            }
                        }

                        size_t ap = 0;
                        while (ap + 26 <= alist_buf.size()) {
                            const u32 entry_type = RdLe32(alist_buf.data() + ap);
                            const u16 entry_len  = RdLe16(alist_buf.data() + ap + 4);
                            const u8  entry_nlen = alist_buf[ap + 6];
                            const u64 entry_mft  = RdLe64(alist_buf.data() + ap + 16) & 0x0000FFFFFFFFFFFFULL;
                            if (entry_len < 26 || ap + entry_len > alist_buf.size()) break;
                            if (entry_type == target_attr_type && (!unnamed_only || entry_nlen == 0)) {
                                if (std::find(mft_refs.begin(), mft_refs.end(), entry_mft) == mft_refs.end()) {
                                    mft_refs.push_back(entry_mft);
                                }
                            }
                            ap += entry_len;
                        }
                    }
                    pos += alen;
                }
            }

            /* 2. Leer todos los registros MFT relevantes y recolectar runs por lowest_vcn */
            std::vector<NtfsAttrRunChunk> chunks;
            bool found_any = false;
            u64  total_size = 0;

            for (const u64 ref_idx : mft_refs) {
                if (ref_idx != base_mft_index) {
                    if (!NtfsReadMftRecordRawLocked(vol, ref_idx, rec.data(), rec.size())) {
                        continue;
                    }
                }
                u32 pos = RdLe16(rec.data() + 0x14);
                while (pos + 16 <= rec.size()) {
                    const u8 *a = rec.data() + pos;
                    const u32 type = RdLe32(a);
                    if (type == 0xFFFFFFFFu) break;
                    const u32 alen = RdLe32(a + 4);
                    if (alen < 16 || pos + alen > rec.size()) break;

                    const u8 nlen = a[9];
                    if (type == target_attr_type && (!unnamed_only || nlen == 0)) {
                        const u16 flags = RdLe16(a + 0x0C);
                        if ((flags & 0x4001u) != 0) {
                            /* Comprimido o cifrado EFS no soportado */
                            VgcLog("[mitm][USB][WARN] Atributo NTFS 0x%X comprimido/cifrado (flags=0x%04X)", type, flags);
                            return false;
                        }
                        if (a[8] == 0) {
                            /* Residente */
                            const u32 vlen = RdLe32(a + 0x10);
                            const u16 voff = RdLe16(a + 0x14);
                            if (voff + vlen <= alen) {
                                if (out_resident) out_resident->assign(a + voff, a + voff + vlen);
                                if (out_is_resident) *out_is_resident = true;
                                if (out_size) *out_size = vlen;
                                return true;
                            }
                        } else if (alen >= 0x40) {
                            const u64 lowest_vcn = RdLe64(a + 0x10);
                            const u16 run_off    = RdLe16(a + 0x20);
                            if (lowest_vcn == 0) {
                                total_size = RdLe64(a + 0x30);
                            }
                            if (run_off < alen) {
                                NtfsAttrRunChunk ch{};
                                ch.lowest_vcn = lowest_vcn;
                                if (NtfsDecodeDataRuns(vol, a + run_off, alen - run_off, ch.extents)) {
                                    chunks.push_back(std::move(ch));
                                    found_any = true;
                                }
                            }
                        }
                    }
                    pos += alen;
                }
            }

            if (!found_any) return false;

            std::sort(chunks.begin(), chunks.end(),
                [](const NtfsAttrRunChunk &a, const NtfsAttrRunChunk &b) { return a.lowest_vcn < b.lowest_vcn; });

            for (const auto &ch : chunks) {
                for (const auto &e : ch.extents) {
                    AppendExtentCoalesced(out_extents, e.disk_byte_offset, e.length);
                }
            }
            if (out_size) {
                *out_size = (total_size > 0) ? total_size :
                            (out_extents.empty() ? 0 : out_extents.back().logical_offset + out_extents.back().length);
            }
            return true;
        }

        bool NtfsMountLocked(UsbVolume &vol, const u8 *vbr) {
            NtfsMount &nt = vol.ntfs;
            nt.bytes_per_sector    = RdLe16(vbr + 0x0B);
            nt.sectors_per_cluster = vbr[0x0D];
            if (nt.bytes_per_sector < 512 || nt.bytes_per_sector > 4096 || (nt.bytes_per_sector & (nt.bytes_per_sector - 1)) != 0 ||
                nt.sectors_per_cluster == 0 || (nt.sectors_per_cluster & (nt.sectors_per_cluster - 1)) != 0) {
                return false;
            }
            nt.cluster_size = static_cast<u64>(nt.bytes_per_sector) * nt.sectors_per_cluster;
            nt.mft_lcn      = RdLe64(vbr + 0x30);

            const s8 cpmr = static_cast<s8>(vbr[0x40]);
            const s8 cpib = static_cast<s8>(vbr[0x44]);
            nt.mft_record_size  = (cpmr < 0) ? (1u << (-cpmr)) : static_cast<u32>(cpmr * nt.cluster_size);
            nt.index_block_size = (cpib < 0) ? (1u << (-cpib)) : static_cast<u32>(cpib * nt.cluster_size);

            if (nt.mft_record_size < 1024 || nt.mft_record_size > 4096 ||
                nt.index_block_size < 1024 || nt.index_block_size > 16384) {
                return false;
            }

            const u64 vbr_total_secs = RdLe64(vbr + 0x28);
            const u64 part_secs      = (nt.bytes_per_sector > 0) ? (vol.part_size_bytes / nt.bytes_per_sector) : 0;
            const u64 eff_secs       = (vbr_total_secs > 0 && vbr_total_secs <= part_secs) ? vbr_total_secs : part_secs;
            nt.total_clusters        = (nt.sectors_per_cluster > 0) ? (eff_secs / nt.sectors_per_cluster) : 0;

            /* Cargar tabla de extents del propio $MFT (registro 0) para soportar MFT fragmentada */
            nt.mft_extents.clear();
            u64 mft_size = 0;
            std::vector<FileExtent> mft_ext;
            if (!NtfsCollectAttributeDataLocked(vol, 0, 0x80u, true, std::addressof(mft_size), mft_ext)) {
                VgcLog("[mitm][USB][ERR] NTFS: no se pudo leer $DATA de $MFT (lcn=%llu)", static_cast<unsigned long long>(nt.mft_lcn));
                return false;
            }
            nt.mft_extents = std::move(mft_ext);
            return true;
        }

        bool NtfsReadVolumeLabelLocked(const UsbVolume &vol, char *out_label, size_t out_sz) {
            if (!out_label || out_sz == 0) return false;
            out_label[0] = '\0';
            std::vector<u8> rec(vol.ntfs.mft_record_size);
            /* MFT Record 3 = $Volume, atributo 0x60 = $VOLUME_NAME (UTF-16LE residente) */
            if (!NtfsReadMftRecordRawLocked(vol, 3, rec.data(), rec.size())) return false;

            u32 pos = RdLe16(rec.data() + 0x14);
            while (pos + 16 <= rec.size()) {
                const u8 *a = rec.data() + pos;
                const u32 type = RdLe32(a);
                if (type == 0xFFFFFFFFu) break;
                const u32 alen = RdLe32(a + 4);
                if (alen < 16 || pos + alen > rec.size()) break;
                if (type == 0x60u && a[8] == 0) {
                    const u32 vlen = RdLe32(a + 0x10);
                    const u16 voff = RdLe16(a + 0x14);
                    if (vlen >= 2 && voff + vlen <= alen) {
                        char tmp[128] = {};
                        const size_t nchars = std::min<size_t>(vlen / 2, 32);
                        Utf16LeToUtf8(a + voff, nchars, tmp, sizeof(tmp));
                        TrimUtf8Copy(out_label, out_sz, tmp);
                        return out_label[0] != '\0';
                    }
                }
                pos += alen;
            }
            return false;
        }

        u64 CountSetBitsRange(const u8 *data, size_t len, u64 bit_pos, u64 total_bits) {
            u64 used = 0;
            size_t i = 0;
            const u64 rem_total = (total_bits > bit_pos) ? (total_bits - bit_pos) : 0;
            const size_t full_bytes = static_cast<size_t>(std::min<u64>(len, rem_total / 8ULL));

            while (i + 8 <= full_bytes) {
                u64 w = 0;
                std::memcpy(std::addressof(w), data + i, sizeof(w));
                used += static_cast<u64>(__builtin_popcountll(w));
                i += 8;
            }
            while (i < full_bytes) {
                used += static_cast<u64>(__builtin_popcount(static_cast<unsigned int>(data[i])));
                i++;
            }
            if (i < len && (bit_pos + static_cast<u64>(i) * 8ULL) < total_bits) {
                const u64 tail_bits = total_bits - (bit_pos + static_cast<u64>(i) * 8ULL);
                if (tail_bits > 0 && tail_bits < 8) {
                    const u8 mask = static_cast<u8>((1u << tail_bits) - 1u);
                    used += static_cast<u64>(__builtin_popcount(static_cast<unsigned int>(data[i] & mask)));
                }
            }
            return used;
        }

        bool NtfsGetFreeSpaceLocked(UsbVolume &vol, u64 *out_free) {
            if (!out_free || vol.fs_type != UsbFsType_Ntfs || vol.ntfs.cluster_size == 0) return false;
            const u64 total_bits = vol.ntfs.total_clusters;
            if (total_bits == 0) return false;

            u64 bmp_size = 0;
            std::vector<FileExtent> bmp_ext;
            std::vector<u8> bmp_res;
            /* MFT Record 6 = $Bitmap, atributo 0x80 = $DATA sin nombre */
            if (!NtfsCollectAttributeDataLocked(vol, 6, 0x80u, true, std::addressof(bmp_size), bmp_ext, std::addressof(bmp_res))) {
                return false;
            }

            const u64 need_bytes = (total_bits + 7ULL) / 8ULL;
            const u64 bmp_bytes  = std::min<u64>(bmp_size, need_bytes);
            if (bmp_bytes == 0 || bmp_bytes > 128ULL * 1024ULL * 1024ULL) {
                return false;
            }

            u64 used_clusters = 0;
            if (!bmp_res.empty()) {
                const size_t scan_len = static_cast<size_t>(std::min<u64>(bmp_res.size(), bmp_bytes));
                used_clusters = CountSetBitsRange(bmp_res.data(), scan_len, 0, total_bits);
            } else {
                constexpr size_t ChunkSz = 0x10000; /* 64 KB: lectura SCSI directa sin ensuciar cache LRU */
                std::vector<u8> buf(ChunkSz);
                for (u64 off = 0; off < bmp_bytes; off += ChunkSz) {
                    const size_t chunk = static_cast<size_t>(std::min<u64>(ChunkSz, bmp_bytes - off));
                    size_t got = 0;
                    if (!ReadFromExtentsLocked(vol, bmp_ext, bmp_size, off, buf.data(), chunk, std::addressof(got)) || got == 0) {
                        return false;
                    }
                    used_clusters += CountSetBitsRange(buf.data(), got, off * 8ULL, total_bits);
                }
            }

            const u64 free_clusters = (total_bits > used_clusters) ? (total_bits - used_clusters) : 0;
            *out_free = free_clusters * vol.ntfs.cluster_size;
            vol.total_space_bytes = total_bits * vol.ntfs.cluster_size;
            vol.free_space_bytes  = *out_free;
            vol.space_valid       = true;
            return true;
        }

        void NtfsParseIndexEntries(const u8 *ih, size_t max_bytes, std::vector<DirItem> &out_items) {
            if (max_bytes < 16) return;
            const u32 entries_off = RdLe32(ih);
            const u32 total_size  = std::min<u32>(RdLe32(ih + 4), static_cast<u32>(max_bytes));
            u32 pos = entries_off;

            while (pos + 16 <= total_size) {
                const u8 *ie = ih + pos;
                const u64 mft_ref  = RdLe64(ie) & 0x0000FFFFFFFFFFFFULL;
                const u16 ie_len   = RdLe16(ie + 8);
                const u16 key_len  = RdLe16(ie + 10);
                const u32 ie_flags = RdLe32(ie + 12);

                if ((ie_flags & 0x02u) != 0) break; /* Ultima entrada del nodo */
                if (ie_len < 16 || pos + ie_len > total_size) break;

                if (key_len >= 66 && 16u + key_len <= ie_len) {
                    const u8 *fn = ie + 16;
                    const u32 file_flags = RdLe32(fn + 0x38);
                    const u8  fn_len     = fn[0x40];
                    const u8  fn_ns      = fn[0x41];
                    /* Saltar alias 8.3 DOS (namespace == 2) para evitar duplicados */
                    if (fn_ns != 2 && fn_len > 0 && 0x42u + static_cast<u32>(fn_len) * 2 <= key_len && mft_ref >= 16) {
                        DirItem item{};
                        Utf16LeToUtf8(fn + 0x42, fn_len, item.name, sizeof(item.name));
                        item.is_dir    = (file_flags & 0x10000000u) != 0;
                        item.size      = RdLe64(fn + 0x30);
                        item.mft_index = mft_ref;
                        if (item.name[0] != '\0' && item.name[0] != '$') {
                            out_items.push_back(item);
                        }
                    }
                }
                pos += ie_len;
            }
        }

        bool NtfsListDirLocked(const UsbVolume &vol, u64 dir_mft_index, std::vector<DirItem> &out_items) {
            out_items.clear();
            std::vector<u8> rec(vol.ntfs.mft_record_size);
            if (!NtfsReadMftRecordRawLocked(vol, dir_mft_index, rec.data(), rec.size())) {
                return false;
            }

            /* 1. $INDEX_ROOT (0x90, siempre residente) */
            u32 pos = RdLe16(rec.data() + 0x14);
            while (pos + 16 <= rec.size()) {
                const u8 *a = rec.data() + pos;
                const u32 type = RdLe32(a);
                if (type == 0xFFFFFFFFu) break;
                const u32 alen = RdLe32(a + 4);
                if (alen < 16 || pos + alen > rec.size()) break;
                if (type == 0x90u && a[8] == 0) {
                    const u32 vlen = RdLe32(a + 0x10);
                    const u16 voff = RdLe16(a + 0x14);
                    if (voff + vlen <= alen && vlen >= 32) {
                        NtfsParseIndexEntries(a + voff + 16, vlen - 16, out_items);
                    }
                }
                pos += alen;
            }

            /* 2. $INDEX_ALLOCATION (0xA0, bloques INDX de index_block_size bytes) */
            u64 alloc_size = 0;
            std::vector<FileExtent> alloc_ext;
            if (NtfsCollectAttributeDataLocked(vol, dir_mft_index, 0xA0u, false, std::addressof(alloc_size), alloc_ext) && alloc_size > 0) {
                const u32 ib_sz = vol.ntfs.index_block_size;
                std::vector<u8> ib(ib_sz);
                const u64 capped = std::min<u64>(alloc_size, 16ULL * 1024ULL * 1024ULL);
                for (u64 off = 0; off + ib_sz <= capped; off += ib_sz) {
                    size_t got = 0;
                    if (!ReadFromExtentsLocked(vol, alloc_ext, capped, off, ib.data(), ib_sz, std::addressof(got)) || got != ib_sz) {
                        break;
                    }
                    if (RdLe32(ib.data()) != 0x58444E49u /* 'INDX' */) continue;
                    if (!NtfsApplyUsaFixup(ib.data(), ib_sz)) continue;
                    NtfsParseIndexEntries(ib.data() + 0x18, ib_sz - 0x18, out_items);
                }
            }
            return true;
        }

        /* ============================================================================ */
        /*                 RESOLUCION UNIFICADA DE RUTAS Y ESCANEO XCI                  */
        /* ============================================================================ */

        bool ParseUsbPath(const char *path, int *out_vol_idx, const char **out_rel_path) {
            if (!path) return false;
            const char *p = path;
            if (std::strncmp(p, "@Usb", 4) == 0 || std::strncmp(p, "@usb", 4) == 0) {
                p += 4;
            } else if (std::strncmp(p, "usb", 3) == 0 || std::strncmp(p, "USB", 3) == 0) {
                p += 3;
            } else {
                return false;
            }
            if (*p < '0' || *p > '7') return false;
            const int vol_idx = *p - '0';
            p++;
            if (*p != ':') return false;
            p++;
            while (*p == '/') p++;
            if (out_vol_idx)  *out_vol_idx  = vol_idx;
            if (out_rel_path) *out_rel_path = p;
            return true;
        }

        bool ListDirCachedLocked(const UsbVolume &vol, int vol_idx, u64 dir_key, u64 dir_size_hint, bool no_fat_chain, std::vector<DirItem> &out_items) {
            out_items.clear();
            if (!vol.active || !vol.usable) return false;

            int victim = 0;
            u64 min_tick = UINT64_MAX;
            for (size_t i = 0; i < DirCacheSlots; i++) {
                auto &s = g_dir_cache[i];
                if (s.valid && s.vol_idx == vol_idx && s.vol_gen == vol.generation && s.dir_key == dir_key) {
                    s.lru_tick = ++g_dir_cache_tick;
                    out_items = s.items;
                    return true;
                }
                if (!s.valid) {
                    victim = static_cast<int>(i);
                    min_tick = 0;
                } else if (s.lru_tick < min_tick) {
                    min_tick = s.lru_tick;
                    victim = static_cast<int>(i);
                }
            }

            const bool ok = (vol.fs_type == UsbFsType_ExFat)
                ? ExFatListDirLocked(vol, static_cast<u32>(dir_key), dir_size_hint, no_fat_chain, out_items)
                : NtfsListDirLocked(vol, dir_key, out_items);
            if (!ok) return false;

            if (out_items.size() <= DirCacheMaxEntries) {
                auto &s = g_dir_cache[victim];
                s.valid    = true;
                s.vol_idx  = vol_idx;
                s.vol_gen  = vol.generation;
                s.dir_key  = dir_key;
                s.lru_tick = ++g_dir_cache_tick;
                s.items    = out_items;
            }
            return true;
        }

        struct RelPathSeg { char s[256]; };

        bool SplitRelPathSegments(const char *rel, std::vector<RelPathSeg> &out_segs) {
            out_segs.clear();
            if (!rel) return true;
            const char *cur = rel;
            while (*cur) {
                while (*cur == '/') cur++;
                if (!*cur) break;
                if (out_segs.size() >= 32) return false;
                const char *slash = std::strchr(cur, '/');
                const size_t slen = slash ? static_cast<size_t>(slash - cur) : std::strlen(cur);
                if (slen == 0 || slen >= sizeof(RelPathSeg::s)) return false;
                if ((slen == 1 && cur[0] == '.') || (slen == 2 && cur[0] == '.' && cur[1] == '.')) return false;
                RelPathSeg seg{};
                std::memcpy(seg.s, cur, slen);
                seg.s[slen] = '\0';
                out_segs.push_back(seg);
                cur = slash ? (slash + 1) : (cur + slen);
            }
            return true;
        }

        /* Resuelve cualquier archivo o subdirectorio (hasta 32 niveles) en exFAT o NTFS usando DirCache. */
        bool ResolveEntryInVolumeLocked(const UsbVolume &vol, int vol_idx, const char *rel, DirItem *out_item, bool *out_is_root) {
            if (out_is_root) *out_is_root = false;
            if (!vol.active || !vol.usable) return false;

            std::vector<RelPathSeg> segs;
            if (!SplitRelPathSegments(rel, segs)) return false;
            if (segs.empty()) {
                if (out_is_root) *out_is_root = true;
                if (out_item) {
                    std::memset(out_item, 0, sizeof(*out_item));
                    out_item->is_dir = true;
                    if (vol.fs_type == UsbFsType_ExFat) {
                        out_item->first_cluster = vol.exfat.root_dir_cluster;
                    } else if (vol.fs_type == UsbFsType_Ntfs) {
                        out_item->mft_index = 5;
                    }
                }
                return true;
            }

            if (vol.fs_type == UsbFsType_ExFat) {
                u32 cur_cluster = vol.exfat.root_dir_cluster;
                u64 cur_dir_sz  = 0;
                bool cur_nofat  = false;
                for (size_t s = 0; s < segs.size(); s++) {
                    std::vector<DirItem> items;
                    if (!ListDirCachedLocked(vol, vol_idx, cur_cluster, cur_dir_sz, cur_nofat, items)) return false;
                    bool found = false;
                    for (const auto &it : items) {
                        if (StrCaseEq(it.name, segs[s].s)) {
                            if (s + 1 < segs.size()) {
                                if (!it.is_dir) return false;
                                cur_cluster = it.first_cluster;
                                cur_dir_sz  = it.size;
                                cur_nofat   = it.no_fat_chain;
                            } else {
                                if (out_item) *out_item = it;
                                return true;
                            }
                            found = true;
                            break;
                        }
                    }
                    if (!found) return false;
                }
                return false;
            }

            if (vol.fs_type == UsbFsType_Ntfs) {
                u64 cur_mft = 5;
                for (size_t s = 0; s < segs.size(); s++) {
                    std::vector<DirItem> items;
                    if (!ListDirCachedLocked(vol, vol_idx, cur_mft, 0, false, items)) return false;
                    bool found = false;
                    for (const auto &it : items) {
                        if (StrCaseEq(it.name, segs[s].s)) {
                            if (s + 1 < segs.size()) {
                                if (!it.is_dir) return false;
                                cur_mft = it.mft_index;
                            } else {
                                if (out_item) *out_item = it;
                                return true;
                            }
                            found = true;
                            break;
                        }
                    }
                    if (!found) return false;
                }
                return false;
            }

            return false;
        }

        bool OpenUsbFileInVolumeLocked(int vol_idx, const char *rel, UsbOpenFile *out_file) {
            if (!rel || *rel == '\0' || !out_file) return false;
            if (vol_idx < 0 || vol_idx >= static_cast<int>(MaxUsbVolumes)) return false;
            const UsbVolume &vol = g_volumes[vol_idx];
            if (!vol.active || !vol.usable) return false;

            DirItem it{};
            bool is_root = false;
            if (!ResolveEntryInVolumeLocked(vol, vol_idx, rel, std::addressof(it), std::addressof(is_root)) || is_root || it.is_dir) {
                return false;
            }

            out_file->volume_index      = vol_idx;
            out_file->volume_generation = vol.generation;
            out_file->file_size         = 0;
            out_file->is_resident       = false;
            out_file->extents.clear();
            out_file->resident_data.clear();

            if (vol.fs_type == UsbFsType_ExFat) {
                out_file->file_size = it.size;
                if (it.size == 0) return true;
                const bool ext_ok = ExFatBuildExtentsLocked(vol, it.first_cluster, it.size, it.no_fat_chain, out_file->extents);
                if (!ext_ok) {
                    VgcLog("[mitm][USB][ERR] ExFatBuildExtents fallo para 'usb%d:/%s' (clus=%u sz=%llu nofat=%d)",
                           vol_idx, rel, it.first_cluster, static_cast<unsigned long long>(it.size), it.no_fat_chain ? 1 : 0);
                }
                return ext_ok;
            }

            if (vol.fs_type == UsbFsType_Ntfs) {
                u64 real_size = 0;
                bool is_res = false;
                if (!NtfsCollectAttributeDataLocked(vol, it.mft_index, 0x80u, true,
                                                    std::addressof(real_size), out_file->extents,
                                                    std::addressof(out_file->resident_data), std::addressof(is_res))) {
                    VgcLog("[mitm][USB][ERR] NtfsCollectAttributeData fallo para 'usb%d:/%s' (mft=%llu)",
                           vol_idx, rel, static_cast<unsigned long long>(it.mft_index));
                    return false;
                }
                out_file->is_resident = is_res;
                out_file->file_size   = is_res ? static_cast<u64>(out_file->resident_data.size()) : ((real_size > 0) ? real_size : it.size);
                return true;
            }

            return false;
        }

        bool OpenUsbFileLocked(const char *path, UsbOpenFile *out_file) {
            int vol_idx = -1;
            const char *rel = nullptr;
            if (!ParseUsbPath(path, std::addressof(vol_idx), std::addressof(rel)) || !rel || *rel == '\0') {
                return false;
            }
            return OpenUsbFileInVolumeLocked(vol_idx, rel, out_file);
        }

        /* ---------------- Notificaciones nativas USB (vgc_usb_notify.bin) ---------------- */

        bool ExFatGetFreeSpaceLocked(UsbVolume &vol, u64 *out_free);

        void WriteUsbNotifyFileLocked() {
            auto snap = std::make_unique<UsbNotifySnapshot>();
            if (!snap) return;
            std::memset(snap.get(), 0, sizeof(UsbNotifySnapshot));
            snap->magic      = UsbNotifyMagic;
            snap->version    = UsbNotifyVersion;
            snap->latest_seq = g_notify_seq;
            snap->count      = std::min<u32>(g_notify_ring_count, static_cast<u32>(UsbNotifyRingCap));
            for (u32 i = 0; i < snap->count; i++) {
                snap->events[i] = g_notify_ring[i];
            }

            FsFileSystem sd_fs{};
            if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                const char *tmp_path = "/atmosphere/vgc_usb_notify.tmp";
                const char *dst_path = "/atmosphere/vgc_usb_notify.bin";
                ::fsFsDeleteFile(std::addressof(sd_fs), tmp_path);
                if (R_SUCCEEDED(::fsFsCreateFile(std::addressof(sd_fs), tmp_path, sizeof(UsbNotifySnapshot), 0))) {
                    FsFile f{};
                    if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd_fs), tmp_path, FsOpenMode_Write, std::addressof(f)))) {
                        const Result wrc = ::fsFileWrite(std::addressof(f), 0, snap.get(), sizeof(UsbNotifySnapshot), FsWriteOption_Flush);
                        ::fsFileClose(std::addressof(f));
                        if (R_SUCCEEDED(wrc)) {
                            ::fsFsDeleteFile(std::addressof(sd_fs), dst_path);
                            ::fsFsRenameFile(std::addressof(sd_fs), tmp_path, dst_path);
                        }
                    }
                }
                ::fsFsClose(std::addressof(sd_fs));
            }
        }

        void ResetUsbNotifyFileLocked() {
            g_notify_seq        = 0;
            g_latest_notify_seq.store(0, std::memory_order_release);
            g_notify_ring_count = 0;
            std::memset(g_notify_ring, 0, sizeof(g_notify_ring));
            WriteUsbNotifyFileLocked();
        }

        void PushUsbNotifyEventLocked(UsbNotifyEventType ev_type, s32 if_id, UsbFsType fs_type,
                                      const char *fs_name, const char *dev_name,
                                      bool space_valid, u64 total_b, u64 used_b, u64 free_b) {
            UsbNotifyEvent ev{};
            ev.seq          = ++g_notify_seq;
            g_latest_notify_seq.store(ev.seq, std::memory_order_release);
            ev.event_type   = static_cast<u32>(ev_type);
            ev.device_if_id = if_id;
            ev.fs_type      = static_cast<u8>(fs_type);
            ev.space_valid  = space_valid ? 1 : 0;
            ev.total_bytes  = total_b;
            ev.used_bytes   = used_b;
            ev.free_bytes   = free_b;

            if (dev_name && dev_name[0]) {
                TrimUtf8Copy(ev.device_name, sizeof(ev.device_name), dev_name);
            }
            if (ev.device_name[0] == '\0') {
                std::strncpy(ev.device_name, "Dispositivo USB", sizeof(ev.device_name) - 1);
            }
            if (fs_name && fs_name[0]) {
                TrimUtf8Copy(ev.fs_name, sizeof(ev.fs_name), fs_name);
            }

            if (g_notify_ring_count < UsbNotifyRingCap) {
                g_notify_ring[g_notify_ring_count++] = ev;
            } else {
                for (size_t i = 1; i < UsbNotifyRingCap; i++) {
                    g_notify_ring[i - 1] = g_notify_ring[i];
                }
                g_notify_ring[UsbNotifyRingCap - 1] = ev;
            }

            WriteUsbNotifyFileLocked();

            VgcLog("[mitm][USB][NOTIFY] seq=%u ev=%u if=%d name='%s' fs='%s' space=%u tot=%llu used=%llu free=%llu",
                   ev.seq, ev.event_type, ev.device_if_id, ev.device_name, ev.fs_name, ev.space_valid,
                   static_cast<unsigned long long>(ev.total_bytes),
                   static_cast<unsigned long long>(ev.used_bytes),
                   static_cast<unsigned long long>(ev.free_bytes));
        }

        bool ExFatReadVolumeLabelLocked(const UsbVolume &vol, char *out_label, size_t out_sz) {
            if (!out_label || out_sz == 0) return false;
            out_label[0] = '\0';
            const ExFatMount &ex = vol.exfat;
            if (ex.root_dir_cluster < 2 || ex.root_dir_cluster >= ex.cluster_count + 2) return false;

            std::vector<FileExtent> root_ext;
            u32 cur = ex.root_dir_cluster;
            u64 total_bytes = 0;
            for (u32 guard = 0; guard < 128 && cur >= 2 && cur < ex.cluster_count + 2; guard++) {
                AppendExtentCoalesced(root_ext, ExFatClusterDiskOffset(vol, cur), ex.cluster_size);
                total_bytes += ex.cluster_size;
                u32 next = 0;
                if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                if (next < 2 || next >= ex.cluster_count + 2 || next == cur) break;
                cur = next;
            }

            std::vector<u8> buf(4096);
            for (u64 off = 0; off < total_bytes; off += buf.size()) {
                const size_t to_read = static_cast<size_t>(std::min<u64>(buf.size(), total_bytes - off));
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, root_ext, total_bytes, off, buf.data(), to_read, std::addressof(got)) || got < 32) {
                    break;
                }
                for (size_t p = 0; p + 32 <= got; p += 32) {
                    const u8 *e = buf.data() + p;
                    if (e[0] == 0x00) return false;
                    if (e[0] == 0x83) {
                        const u8 ccnt = e[1];
                        if (ccnt > 0 && ccnt <= 11) {
                            char tmp[64] = {};
                            Utf16LeToUtf8(e + 2, ccnt, tmp, sizeof(tmp));
                            TrimUtf8Copy(out_label, out_sz, tmp);
                            return out_label[0] != '\0';
                        }
                        return false;
                    }
                }
            }
            return false;
        }

        bool FatReadVolumeLabelLocked(const UsbLunInfo &lun, u64 start_lba, const u8 *vbr, UsbFsType fst, char *out_label, size_t out_sz) {
            if (!out_label || out_sz == 0) return false;
            out_label[0] = '\0';

            /* 1. En FAT32, leer primero la entrada ATTR_VOLUME_ID (0x08) del directorio raiz (donde Windows escribe la etiqueta actual) */
            if (fst == UsbFsType_Fat32 && lun.block_size >= 512 && lun.block_size <= 4096) {
                const u16 bps      = RdLe16(vbr + 0x0B);
                const u8  spc      = vbr[0x0D];
                const u16 rsvd     = RdLe16(vbr + 0x0E);
                const u8  num_fats = vbr[0x10];
                const u32 fat_sz   = RdLe32(vbr + 0x24);
                const u32 root_clu = RdLe32(vbr + 0x2C);
                if (bps == lun.block_size && spc > 0 && num_fats > 0 && fat_sz > 0 && root_clu >= 2) {
                    const u64 root_lba = start_lba + static_cast<u64>(rsvd) +
                                         static_cast<u64>(num_fats) * fat_sz +
                                         static_cast<u64>(root_clu - 2) * spc;
                    if (root_lba < lun.block_count) {
                        u8 sec[4096] = {};
                        if (ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, root_lba, 1, sec)) {
                            for (u32 p = 0; p + 32 <= lun.block_size; p += 32) {
                                const u8 *e = sec + p;
                                if (e[0] == 0x00) break;
                                if (e[0] == 0xE5) continue;
                                if ((e[11] & 0x0Fu) == 0x0Fu) continue; /* LFN */
                                if ((e[11] & 0x3Fu) == 0x08u) {
                                    char tmp[16] = {};
                                    TrimCopy(tmp, sizeof(tmp), e, 11);
                                    if (tmp[0] && !StrCaseEq(tmp, "NO NAME")) {
                                        std::strncpy(out_label, tmp, out_sz - 1);
                                        out_label[out_sz - 1] = '\0';
                                        return true;
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            /* 2. Respaldo: etiqueta de 11 bytes en el VBR (0x47 en FAT32, 0x2B en FAT16/12) */
            const size_t off = (fst == UsbFsType_Fat32) ? 0x47u : 0x2Bu;
            char tmp[16] = {};
            TrimCopy(tmp, sizeof(tmp), vbr + off, 11);
            if (tmp[0] && !StrCaseEq(tmp, "NO NAME")) {
                std::strncpy(out_label, tmp, out_sz - 1);
                out_label[out_sz - 1] = '\0';
                return true;
            }
            return false;
        }

        void DetectUnsupportedFsLocked(const UsbLunInfo &lun, u64 start_lba, const u8 *vbr, u8 mbr_type,
                                       char *out_fs_name, size_t fs_sz, char *out_label, size_t label_sz) {
            if (out_fs_name && fs_sz > 0) std::strncpy(out_fs_name, "Desconocido", fs_sz - 1);
            if (out_label && label_sz > 0) out_label[0] = '\0';

            if (vbr && std::memcmp(vbr + 32, "NXSB", 4) == 0) {
                if (out_fs_name && fs_sz > 0) std::strncpy(out_fs_name, "APFS", fs_sz - 1);
                return;
            }

            /* Inspeccionar superbloque en offset +1024 B (ext2/3/4 y HFS+/HFSX) */
            if (lun.block_size >= 512 && lun.block_size <= 4096) {
                u8 blk[4096] = {};
                const u64 sb_lba = start_lba + (1024ULL / lun.block_size);
                const size_t sb_in_blk = static_cast<size_t>(1024ULL % lun.block_size);
                if (sb_lba < lun.block_count && sb_in_blk + 256 <= lun.block_size &&
                    ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, sb_lba, 1, blk)) {
                    const u8 *sb = blk + sb_in_blk;
                    if (RdLe16(sb + 0x38) == 0xEF53u) {
                        const u32 compat    = RdLe32(sb + 0x5C);
                        const u32 incompat  = RdLe32(sb + 0x60);
                        const u32 ro_compat = RdLe32(sb + 0x64);
                        const char *ename = ((incompat & 0x0040u) || (ro_compat & 0x0008u)) ? "ext4"
                                          : ((compat & 0x0004u) ? "ext3" : "ext2");
                        if (out_fs_name && fs_sz > 0) {
                            std::strncpy(out_fs_name, ename, fs_sz - 1);
                            out_fs_name[fs_sz - 1] = '\0';
                        }
                        if (out_label && label_sz > 0) {
                            char elbl[20] = {};
                            TrimCopy(elbl, sizeof(elbl), sb + 0x78, 16);
                            if (elbl[0]) {
                                std::strncpy(out_label, elbl, label_sz - 1);
                                out_label[label_sz - 1] = '\0';
                            }
                        }
                        return;
                    }
                    if ((sb[0] == 'H' && (sb[1] == '+' || sb[1] == 'X')) || (sb[0] == 'B' && sb[1] == 'D')) {
                        if (out_fs_name && fs_sz > 0) {
                            std::strncpy(out_fs_name, "HFS+", fs_sz - 1);
                            out_fs_name[fs_sz - 1] = '\0';
                        }
                        return;
                    }
                }
            }

            if (out_fs_name && fs_sz > 0) {
                if (mbr_type == 0x83)      std::strncpy(out_fs_name, "Linux", fs_sz - 1);
                else if (mbr_type == 0xAF) std::strncpy(out_fs_name, "HFS+", fs_sz - 1);
                else if (mbr_type == 0x82) std::strncpy(out_fs_name, "Linux Swap", fs_sz - 1);
                out_fs_name[fs_sz - 1] = '\0';
            }
        }

        struct DeviceProbeSummary {
            int       usable_vol_indices[MaxUsbVolumes];
            int       usable_count;
            bool      has_access_err;
            UsbFsType access_err_type;
            char      access_err_fs[24];
            char      access_err_label[64];
            bool      has_unsupported;
            u64       unsupported_bytes;
            UsbFsType unsupported_fs_type;
            char      unsupported_fs_name[24];
            char      unsupported_label[64];
            int       ready_luns;
        };

        /* ---------------- Descubrimiento de Particiones (SFD / GPT / MBR) ---------------- */

        UsbFsType ClassifyBootSector(const u8 *vbr, u8 mbr_type) {
            if (std::memcmp(vbr + 3, "EXFAT   ", 8) == 0) {
                return UsbFsType_ExFat;
            }
            if (std::memcmp(vbr + 3, "NTFS    ", 8) == 0) {
                return UsbFsType_Ntfs;
            }
            if (std::memcmp(vbr + 0x52, "FAT32   ", 8) == 0 || mbr_type == 0x0B || mbr_type == 0x0C) {
                return UsbFsType_Fat32;
            }
            if (std::memcmp(vbr + 0x36, "FAT16   ", 8) == 0 || std::memcmp(vbr + 0x36, "FAT12   ", 8) == 0 ||
                mbr_type == 0x01 || mbr_type == 0x04 || mbr_type == 0x06 || mbr_type == 0x0E) {
                return UsbFsType_Fat12_16;
            }
            /* Comprobacion heuristica adicional FAT32 cuando algunos formateadores omiten la firma de texto */
            const u16 bps = RdLe16(vbr + 0x0B);
            const u8  spc = vbr[0x0D];
            const u16 f16 = RdLe16(vbr + 0x16);
            const u32 f32 = RdLe32(vbr + 0x24);
            if (RdLe16(vbr + 510) == 0xAA55 && bps == 512 && spc > 0 && (spc & (spc - 1)) == 0 && f16 == 0 && f32 > 0) {
                return UsbFsType_Fat32;
            }
            return UsbFsType_Unsupported;
        }

        void TryMountPartitionLocked(const UsbLunInfo &lun, u64 start_lba, u64 part_lbas, u8 mbr_type, DeviceProbeSummary &summary) {
            if (part_lbas < 16 || start_lba >= lun.block_count) return;
            if (start_lba + part_lbas > lun.block_count) {
                part_lbas = lun.block_count - start_lba;
            }

            /* Buscar slot libre de volumen */
            int slot = -1;
            for (size_t i = 0; i < MaxUsbVolumes; i++) {
                if (!g_volumes[i].active) {
                    slot = static_cast<int>(i);
                    break;
                }
            }
            if (slot < 0) return;

            u8 vbr[4096] = {};
            if (!ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, start_lba, 1, vbr)) {
                VgcLog("[mitm][USB][ERR] No se pudo leer VBR en LBA %llu", static_cast<unsigned long long>(start_lba));
                return;
            }

            const UsbFsType fst = ClassifyBootSector(vbr, mbr_type);
            const u64 part_bytes = part_lbas * static_cast<u64>(lun.block_size);
            const u64 part_gb_x10 = (part_bytes * 10ULL) / (1024ULL * 1024ULL * 1024ULL);

            UsbVolume &vol = g_volumes[slot];
            vol = {};
            vol.active          = true;
            vol.generation      = g_next_vol_gen++;
            vol.dev_index       = lun.dev_index;
            vol.lun             = lun.lun;
            vol.block_size      = lun.block_size;
            vol.block_count     = lun.block_count;
            vol.part_start_byte = start_lba * static_cast<u64>(lun.block_size);
            vol.part_size_bytes = part_bytes;
            vol.fs_type         = fst;
            vol.usable          = false;
            std::strncpy(vol.label, lun.label, sizeof(vol.label) - 1);

            if (fst == UsbFsType_ExFat) {
                std::strncpy(vol.fs_name, "exFAT", sizeof(vol.fs_name) - 1);
                bool ok = ExFatMountLocked(vol, vbr);
                if (ok) {
                    /* Verificar acceso real al directorio raiz */
                    std::vector<DirItem> probe_root;
                    ok = ExFatListDirLocked(vol, vol.exfat.root_dir_cluster, 0, false, probe_root);
                }
                if (ok) {
                    char vol_lbl[64] = {};
                    if (ExFatReadVolumeLabelLocked(vol, vol_lbl, sizeof(vol_lbl)) && vol_lbl[0]) {
                        std::strncpy(vol.label, vol_lbl, sizeof(vol.label) - 1);
                        vol.label[sizeof(vol.label) - 1] = '\0';
                    }
                    u64 free_b = 0;
                    if (ExFatGetFreeSpaceLocked(vol, std::addressof(free_b))) {
                        vol.total_space_bytes = static_cast<u64>(vol.exfat.cluster_count) * vol.exfat.cluster_size;
                        vol.free_space_bytes  = std::min<u64>(free_b, vol.total_space_bytes);
                        vol.space_valid       = true;
                    } else {
                        vol.total_space_bytes = vol.part_size_bytes;
                        vol.free_space_bytes  = 0;
                        vol.space_valid       = false;
                    }
                    vol.usable = true;
                    std::snprintf(vol.mount_name, sizeof(vol.mount_name), "usb%d:", slot);
                    if (summary.usable_count < static_cast<int>(MaxUsbVolumes)) {
                        summary.usable_vol_indices[summary.usable_count++] = slot;
                    }
                    VgcLog("[mitm][USB][OK] Volumen %s montado (exFAT, %llu.%llu GB, clus=%llu B, free=%llu B, '%s')",
                           vol.mount_name, static_cast<unsigned long long>(part_gb_x10 / 10),
                           static_cast<unsigned long long>(part_gb_x10 % 10),
                           static_cast<unsigned long long>(vol.exfat.cluster_size),
                           static_cast<unsigned long long>(vol.free_space_bytes), vol.label);
                } else {
                    VgcLog("[mitm][USB][ERR] Fallo al inicializar/acceder exFAT en LBA %llu ('%s')",
                           static_cast<unsigned long long>(start_lba), vol.label);
                    if (!summary.has_access_err) {
                        summary.has_access_err  = true;
                        summary.access_err_type = UsbFsType_ExFat;
                        std::strncpy(summary.access_err_fs, "exFAT", sizeof(summary.access_err_fs) - 1);
                        std::strncpy(summary.access_err_label, vol.label, sizeof(summary.access_err_label) - 1);
                    }
                    vol.active = false;
                }
            } else if (fst == UsbFsType_Ntfs) {
                std::strncpy(vol.fs_name, "NTFS", sizeof(vol.fs_name) - 1);
                bool ok = NtfsMountLocked(vol, vbr);
                if (ok) {
                    /* Verificar acceso real al directorio raiz (MFT 5) */
                    std::vector<DirItem> probe_root;
                    ok = NtfsListDirLocked(vol, 5, probe_root);
                }
                if (ok) {
                    char vol_lbl[64] = {};
                    if (NtfsReadVolumeLabelLocked(vol, vol_lbl, sizeof(vol_lbl)) && vol_lbl[0]) {
                        std::strncpy(vol.label, vol_lbl, sizeof(vol.label) - 1);
                        vol.label[sizeof(vol.label) - 1] = '\0';
                    }
                    u64 free_b = 0;
                    if (NtfsGetFreeSpaceLocked(vol, std::addressof(free_b))) {
                        vol.free_space_bytes = std::min<u64>(free_b, vol.total_space_bytes);
                        vol.space_valid      = true;
                    } else {
                        vol.total_space_bytes = vol.part_size_bytes;
                        vol.free_space_bytes  = 0;
                        vol.space_valid       = false;
                    }
                    vol.usable = true;
                    std::snprintf(vol.mount_name, sizeof(vol.mount_name), "usb%d:", slot);
                    if (summary.usable_count < static_cast<int>(MaxUsbVolumes)) {
                        summary.usable_vol_indices[summary.usable_count++] = slot;
                    }
                    VgcLog("[mitm][USB][OK] Volumen %s montado (NTFS, %llu.%llu GB, clus=%llu B, mft_ext=%zu, free=%llu B, '%s')",
                           vol.mount_name, static_cast<unsigned long long>(part_gb_x10 / 10),
                           static_cast<unsigned long long>(part_gb_x10 % 10),
                           static_cast<unsigned long long>(vol.ntfs.cluster_size), vol.ntfs.mft_extents.size(),
                           static_cast<unsigned long long>(vol.free_space_bytes), vol.label);
                } else {
                    VgcLog("[mitm][USB][ERR] Fallo al inicializar/acceder NTFS en LBA %llu ('%s')",
                           static_cast<unsigned long long>(start_lba), vol.label);
                    if (!summary.has_access_err) {
                        summary.has_access_err  = true;
                        summary.access_err_type = UsbFsType_Ntfs;
                        std::strncpy(summary.access_err_fs, "NTFS", sizeof(summary.access_err_fs) - 1);
                        std::strncpy(summary.access_err_label, vol.label, sizeof(summary.access_err_label) - 1);
                    }
                    vol.active = false;
                }
            } else if (fst == UsbFsType_Fat32 || fst == UsbFsType_Fat12_16) {
                const char *fname = (fst == UsbFsType_Fat32) ? "FAT32" : "FAT16/12";
                std::strncpy(vol.fs_name, fname, sizeof(vol.fs_name) - 1);
                char fat_lbl[64] = {};
                if (FatReadVolumeLabelLocked(lun, start_lba, vbr, fst, fat_lbl, sizeof(fat_lbl)) && fat_lbl[0]) {
                    std::strncpy(vol.label, fat_lbl, sizeof(vol.label) - 1);
                    vol.label[sizeof(vol.label) - 1] = '\0';
                }
                /* Registrar volumen como NO usable para compatibilidad con vgc_usb_state.bin */
                vol.mount_name[0] = '\0';
                if (!summary.has_unsupported || part_bytes >= summary.unsupported_bytes) {
                    summary.has_unsupported     = true;
                    summary.unsupported_bytes   = part_bytes;
                    summary.unsupported_fs_type = fst;
                    std::strncpy(summary.unsupported_fs_name, fname, sizeof(summary.unsupported_fs_name) - 1);
                    std::strncpy(summary.unsupported_label, vol.label, sizeof(summary.unsupported_label) - 1);
                }
                VgcLog("[mitm][USB][WARN] Particion %s detectada y RECHAZADA (LBA=%llu, %llu.%llu GB, '%s') -> requiere NTFS o exFAT",
                       fname, static_cast<unsigned long long>(start_lba),
                       static_cast<unsigned long long>(part_gb_x10 / 10),
                       static_cast<unsigned long long>(part_gb_x10 % 10), vol.label);
            } else {
                char ufs_name[24] = {};
                char ulbl[64] = {};
                DetectUnsupportedFsLocked(lun, start_lba, vbr, mbr_type, ufs_name, sizeof(ufs_name), ulbl, sizeof(ulbl));
                const char *eff_lbl = (ulbl[0] != '\0') ? ulbl : lun.label;
                if (!summary.has_unsupported || part_bytes >= summary.unsupported_bytes) {
                    summary.has_unsupported     = true;
                    summary.unsupported_bytes   = part_bytes;
                    summary.unsupported_fs_type = UsbFsType_Unsupported;
                    std::strncpy(summary.unsupported_fs_name, ufs_name, sizeof(summary.unsupported_fs_name) - 1);
                    std::strncpy(summary.unsupported_label, eff_lbl, sizeof(summary.unsupported_label) - 1);
                }
                VgcLog("[mitm][USB][WARN] Particion no soportada (%s, mbr=0x%02X, LBA=%llu, '%s') -> requiere NTFS o exFAT",
                       ufs_name, mbr_type, static_cast<unsigned long long>(start_lba), eff_lbl);
                vol.active = false;
            }
        }

        void ProbeLunPartitionsLocked(const UsbLunInfo &lun, DeviceProbeSummary &summary) {
            u8 lba0[4096] = {};
            if (!ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, 0, 1, lba0)) {
                VgcLog("[mitm][USB][ERR] No se pudo leer LBA 0 de LUN %u", lun.lun);
                return;
            }

            /* 1. Verificar SFD (Super Floppy Drive: volumen directo en LBA 0 sin tabla MBR/GPT) */
            const UsbFsType sfd = ClassifyBootSector(lba0, 0);
            if (sfd == UsbFsType_ExFat || sfd == UsbFsType_Ntfs || sfd == UsbFsType_Fat32 || sfd == UsbFsType_Fat12_16) {
                VgcLog("[mitm][USB] Esquema SFD detectado en '%s' (tipo=%u)", lun.label, static_cast<unsigned>(sfd));
                TryMountPartitionLocked(lun, 0, lun.block_count, 0, summary);
                return;
            }

            if (RdLe16(lba0 + 510) != 0xAA55) {
                char ufs_name[24] = {};
                char ulbl[64] = {};
                DetectUnsupportedFsLocked(lun, 0, lba0, 0, ufs_name, sizeof(ufs_name), ulbl, sizeof(ulbl));
                const u64 disk_bytes = lun.block_count * static_cast<u64>(lun.block_size);
                const char *eff_lbl = (ulbl[0] != '\0') ? ulbl : lun.label;
                if (!summary.has_unsupported || disk_bytes >= summary.unsupported_bytes) {
                    summary.has_unsupported     = true;
                    summary.unsupported_bytes   = disk_bytes;
                    summary.unsupported_fs_type = UsbFsType_Unsupported;
                    std::strncpy(summary.unsupported_fs_name, ufs_name, sizeof(summary.unsupported_fs_name) - 1);
                    std::strncpy(summary.unsupported_label, eff_lbl, sizeof(summary.unsupported_label) - 1);
                }
                VgcLog("[mitm][USB][WARN] LBA 0 sin MBR/SFD compatible en '%s' (detectado='%s')", eff_lbl, ufs_name);
                return;
            }

            /* 2. Comprobar GPT (MBR protector con tipo 0xEE + cabecera 'EFI PART' en LBA 1) */
            bool has_gpt_protective = false;
            for (int i = 0; i < 4; i++) {
                if (lba0[0x1BE + i * 16 + 4] == 0xEE) {
                    has_gpt_protective = true;
                    break;
                }
            }

            if (has_gpt_protective) {
                u8 lba1[4096] = {};
                if (ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, 1, 1, lba1) &&
                    std::memcmp(lba1, "EFI PART", 8) == 0) {
                    const u64 entries_lba = RdLe64(lba1 + 72);
                    const u32 num_entries = std::min<u32>(RdLe32(lba1 + 80), 128);
                    const u32 entry_size  = RdLe32(lba1 + 84);
                    VgcLog("[mitm][USB] Esquema GPT detectado en '%s' (entries_lba=%llu, num=%u, ent_sz=%u)",
                           lun.label, static_cast<unsigned long long>(entries_lba), num_entries, entry_size);

                    if (entry_size >= 128 && entry_size <= 512) {
                        const u32 total_bytes = num_entries * entry_size;
                        const u32 blocks_to_read = (total_bytes + lun.block_size - 1) / lun.block_size;
                        std::vector<u8> gpt_tbl(static_cast<size_t>(blocks_to_read) * lun.block_size);
                        if (ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, entries_lba, blocks_to_read, gpt_tbl.data())) {
                            /* GUIDs a omitir: Cero, EFI System (C12A7328...), Microsoft Reserved (E3C9E316...) */
                            static const u8 GuidZero[16] = {};
                            static const u8 GuidEsp[16]  = {0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B};
                            static const u8 GuidMsr[16]  = {0x16,0xE3,0xC9,0xE3,0x5C,0x0B,0xB8,0x4D,0x81,0x7D,0xF9,0x2D,0xF0,0x02,0x15,0xAE};

                            for (u32 i = 0; i < num_entries; i++) {
                                const u8 *pe = gpt_tbl.data() + i * entry_size;
                                if (std::memcmp(pe, GuidZero, 16) == 0 ||
                                    std::memcmp(pe, GuidEsp, 16) == 0 ||
                                    std::memcmp(pe, GuidMsr, 16) == 0) {
                                    continue;
                                }
                                const u64 first_lba = RdLe64(pe + 32);
                                const u64 last_lba  = RdLe64(pe + 40);
                                if (first_lba > 0 && last_lba > first_lba) {
                                    TryMountPartitionLocked(lun, first_lba, last_lba - first_lba + 1, 0, summary);
                                }
                            }
                            return;
                        }
                    }
                }
            }

            /* 3. Esquema MBR estandar (4 particiones primarias) */
            VgcLog("[mitm][USB] Esquema MBR detectado en '%s'", lun.label);
            for (int i = 0; i < 4; i++) {
                const u8 *pe = lba0 + 0x1BE + i * 16;
                const u8  ptype = pe[4];
                const u32 pstart = RdLe32(pe + 8);
                const u32 pcount = RdLe32(pe + 12);
                if (ptype == 0 || pstart == 0 || pcount == 0) continue;
                if (ptype == 0x05 || ptype == 0x0F) {
                    /* Particion extendida (EBR simple, hasta 4 logicas) */
                    u64 ebr_lba = pstart;
                    for (int l = 0; l < 4; l++) {
                        u8 ebr[4096] = {};
                        if (!ScsiReadBlocks(g_devices[lun.dev_index], lun.lun, lun.block_size, ebr_lba, 1, ebr)) break;
                        const u8  lt  = ebr[0x1BE + 4];
                        const u32 ls  = RdLe32(ebr + 0x1BE + 8);
                        const u32 lc  = RdLe32(ebr + 0x1BE + 12);
                        if (lt != 0 && lc > 0) {
                            TryMountPartitionLocked(lun, ebr_lba + ls, lc, lt, summary);
                        }
                        const u32 next_rel = RdLe32(ebr + 0x1CE + 8);
                        if (next_rel == 0) break;
                        ebr_lba = static_cast<u64>(pstart) + next_rel;
                    }
                } else {
                    TryMountPartitionLocked(lun, pstart, pcount, ptype, summary);
                }
            }
        }

        /* ---------------- Publicacion de vgc_usb_state.bin y vgc_usb_files.bin (256 XCIs) ---------------- */

        void ScanXciDirIntoSnapshotLocked(const UsbVolume &vol, int vol_idx, const char *sub_prefix,
                                          const std::vector<DirItem> &items, UsbStateSnapshot &snap,
                                          std::vector<UsbFileStateEntry> &ext_files) {
            for (const auto &it : items) {
                if (ext_files.size() >= MaxUsbExtFiles) break;
                if (it.is_dir || !EndsWithXci(it.name)) continue;

                /* Resolver tamano real para NTFS si la entrada de indice tenia tamano desactualizado/0 */
                u64 fsz = it.size;
                if (vol.fs_type == UsbFsType_Ntfs && fsz < 0x10000) {
                    std::vector<FileExtent> tmp_ext;
                    NtfsCollectAttributeDataLocked(vol, it.mft_index, 0x80u, true, std::addressof(fsz), tmp_ext);
                }
                if (fsz < 0x10000) continue;

                char full_path[256];
                if (sub_prefix && sub_prefix[0]) {
                    std::snprintf(full_path, sizeof(full_path), "%s/%s/%s", vol.mount_name, sub_prefix, it.name);
                } else {
                    std::snprintf(full_path, sizeof(full_path), "%s/%s", vol.mount_name, it.name);
                }

                /* Evitar duplicados */
                bool dup = false;
                for (const auto &ex : ext_files) {
                    if (StrCaseEq(ex.path, full_path)) { dup = true; break; }
                }
                if (dup) continue;

                UsbFileStateEntry ent{};
                std::strncpy(ent.path, full_path, sizeof(ent.path) - 1);
                std::strncpy(ent.filename, it.name, sizeof(ent.filename) - 1);
                ent.size_bytes = fsz;
                ent.fs_type    = static_cast<u8>(vol.fs_type);
                ent.vol_index  = static_cast<u8>(vol_idx);

                ext_files.push_back(ent);
                if (snap.file_count < MaxUsbFiles) {
                    snap.files[snap.file_count++] = ent;
                }
            }
        }

        /* Construye snapshots de estado en RAM bajo g_usb_lock (CERO E/S microSD mientras se retiene el mutex). */
        UsbPublishedSnapshots BuildUsbStateSnapshotsLocked() {
            UsbPublishedSnapshots pub{};
            pub.snap = std::make_unique<UsbStateSnapshot>();
            if (!pub.snap) return pub;
            UsbStateSnapshot *snap = pub.snap.get();
            std::memset(snap, 0, sizeof(UsbStateSnapshot));
            snap->magic             = UsbStateMagic;
            snap->version           = UsbStateVersion;
            snap->generation        = ++g_state_generation;
            snap->usb_service_ready = g_usb_service_ready ? 1 : 0;

            for (size_t i = 0; i < MaxUsbDevices; i++) {
                if (g_devices[i].active) {
                    snap->device_connected = 1;
                    break;
                }
            }

            std::vector<std::string> new_exposed_dirs;

            for (size_t vi = 0; vi < MaxUsbVolumes; vi++) {
                const UsbVolume &vol = g_volumes[vi];
                if (!vol.active) continue;

                if (snap->volume_count < MaxUsbVolumes) {
                    auto &ve = snap->volumes[snap->volume_count++];
                    std::strncpy(ve.mount_name, vol.mount_name, sizeof(ve.mount_name) - 1);
                    std::strncpy(ve.label, vol.label, sizeof(ve.label) - 1);
                    ve.capacity_bytes = vol.part_size_bytes;
                    ve.fs_type        = static_cast<u8>(vol.fs_type);
                    ve.usable         = vol.usable ? 1 : 0;
                }

                if (vol.fs_type == UsbFsType_Fat32 || vol.fs_type == UsbFsType_Fat12_16) {
                    snap->has_fat32_usb = 1;
                    if (snap->fat32_device_name[0] == '\0') {
                        std::strncpy(snap->fat32_device_name, vol.label, sizeof(snap->fat32_device_name) - 1);
                    }
                    continue;
                }

                if (!vol.usable) continue;
                snap->has_usable_usb = 1;

                /* Escanear raiz, /games y /xci (hasta 2 niveles de subcarpetas) en NTFS/exFAT */
                std::vector<DirItem> root_items;
                bool ok = (vol.fs_type == UsbFsType_ExFat)
                    ? ExFatListDirLocked(vol, vol.exfat.root_dir_cluster, 0, false, root_items)
                    : NtfsListDirLocked(vol, 5, root_items);

                if (ok) {
                    ScanXciDirIntoSnapshotLocked(vol, static_cast<int>(vi), "", root_items, *snap, pub.ext_files);
                    for (const auto &it : root_items) {
                        if (!it.is_dir) continue;
                        if (!IsReservedUsbRootDirName(it.name)) {
                            bool dup_root = false;
                            for (const auto &ex_r : new_exposed_dirs) {
                                if (StrCaseEq(ex_r.c_str(), it.name)) { dup_root = true; break; }
                            }
                            if (!dup_root && new_exposed_dirs.size() < 64) {
                                new_exposed_dirs.emplace_back(it.name);
                            }
                        }
                        if (StrCaseEq(it.name, "games") || StrCaseEq(it.name, "xci")) {
                            std::vector<DirItem> sub_items;
                            bool sub_ok = (vol.fs_type == UsbFsType_ExFat)
                                ? ExFatListDirLocked(vol, it.first_cluster, it.size, it.no_fat_chain, sub_items)
                                : NtfsListDirLocked(vol, it.mft_index, sub_items);
                            if (sub_ok) {
                                ScanXciDirIntoSnapshotLocked(vol, static_cast<int>(vi), it.name, sub_items, *snap, pub.ext_files);
                                /* Nivel 1 de subcarpetas dentro de /games y /xci */
                                for (const auto &sub : sub_items) {
                                    if (!sub.is_dir || sub.name[0] == '.' || pub.ext_files.size() >= MaxUsbExtFiles) continue;
                                    std::vector<DirItem> nested1;
                                    bool n1_ok = (vol.fs_type == UsbFsType_ExFat)
                                        ? ExFatListDirLocked(vol, sub.first_cluster, sub.size, sub.no_fat_chain, nested1)
                                        : NtfsListDirLocked(vol, sub.mft_index, nested1);
                                    if (n1_ok) {
                                        char p1[192];
                                        std::snprintf(p1, sizeof(p1), "%s/%s", it.name, sub.name);
                                        ScanXciDirIntoSnapshotLocked(vol, static_cast<int>(vi), p1, nested1, *snap, pub.ext_files);
                                        /* Nivel 2 de subcarpetas dentro de /games/<sub1>/<sub2> */
                                        for (const auto &sub2 : nested1) {
                                            if (!sub2.is_dir || sub2.name[0] == '.' || pub.ext_files.size() >= MaxUsbExtFiles) continue;
                                            std::vector<DirItem> nested2;
                                            bool n2_ok = (vol.fs_type == UsbFsType_ExFat)
                                                ? ExFatListDirLocked(vol, sub2.first_cluster, sub2.size, sub2.no_fat_chain, nested2)
                                                : NtfsListDirLocked(vol, sub2.mft_index, nested2);
                                            if (n2_ok) {
                                                char p2[224];
                                                std::snprintf(p2, sizeof(p2), "%s/%s/%s", it.name, sub.name, sub2.name);
                                                ScanXciDirIntoSnapshotLocked(vol, static_cast<int>(vi), p2, nested2, *snap, pub.ext_files);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            {
                std::scoped_lock elk(g_exposed_dirs_lock);
                g_exposed_root_dirs = new_exposed_dirs;
            }
            g_has_exposed_usb_dirs.store(!new_exposed_dirs.empty(), std::memory_order_release);
            g_has_usable_usb.store(snap->has_usable_usb != 0, std::memory_order_release);

            pub.overlay_dir_count = new_exposed_dirs.size();
            for (size_t i = 0; i < new_exposed_dirs.size(); i++) {
                if (i > 0) pub.overlay_dir_list += ", ";
                pub.overlay_dir_list += new_exposed_dirs[i];
            }
            return pub;
        }

        /* Persiste vgc_usb_state.bin (V1, 64 XCIs) y vgc_usb_files.bin (VBF2, hasta 256 XCIs) FUERA de g_usb_lock. */
        void WriteUsbStateSnapshotsToSd(const UsbPublishedSnapshots &pub) {
            if (!pub.snap) return;
            const UsbStateSnapshot *snap = pub.snap.get();

            FsFileSystem sd_fs{};
            if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                /* 1. vgc_usb_state.bin (100% compatible con repohomenx / V1) */
                {
                    const char *tmp_path = "/atmosphere/vgc_usb_state.tmp";
                    const char *dst_path = "/atmosphere/vgc_usb_state.bin";
                    ::fsFsDeleteFile(std::addressof(sd_fs), tmp_path);
                    if (R_SUCCEEDED(::fsFsCreateFile(std::addressof(sd_fs), tmp_path, sizeof(UsbStateSnapshot), 0))) {
                        FsFile f{};
                        if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd_fs), tmp_path, FsOpenMode_Write, std::addressof(f)))) {
                            const Result wrc = ::fsFileWrite(std::addressof(f), 0, snap, sizeof(UsbStateSnapshot), FsWriteOption_Flush);
                            ::fsFileClose(std::addressof(f));
                            if (R_SUCCEEDED(wrc)) {
                                ::fsFsDeleteFile(std::addressof(sd_fs), dst_path);
                                ::fsFsRenameFile(std::addressof(sd_fs), tmp_path, dst_path);
                            }
                        }
                    }
                }
                /* 2. vgc_usb_files.bin (lista extendida hasta 256 XCIs) */
                {
                    const u32 cnt = static_cast<u32>(std::min<size_t>(pub.ext_files.size(), MaxUsbExtFiles));
                    UsbExtFilesHeader ehdr{};
                    ehdr.magic      = UsbExtFilesMagic;
                    ehdr.version    = UsbExtFilesVersion;
                    ehdr.generation = snap->generation;
                    ehdr.file_count = cnt;
                    const size_t total_sz = sizeof(UsbExtFilesHeader) + static_cast<size_t>(cnt) * sizeof(UsbFileStateEntry);
                    const char *tmp_path = "/atmosphere/vgc_usb_files.tmp";
                    const char *dst_path = "/atmosphere/vgc_usb_files.bin";
                    ::fsFsDeleteFile(std::addressof(sd_fs), tmp_path);
                    if (R_SUCCEEDED(::fsFsCreateFile(std::addressof(sd_fs), tmp_path, static_cast<s64>(total_sz), 0))) {
                        FsFile f{};
                        if (R_SUCCEEDED(::fsFsOpenFile(std::addressof(sd_fs), tmp_path, FsOpenMode_Write, std::addressof(f)))) {
                            Result wrc = ::fsFileWrite(std::addressof(f), 0, std::addressof(ehdr), sizeof(ehdr),
                                                       (cnt == 0) ? FsWriteOption_Flush : FsWriteOption_None);
                            if (R_SUCCEEDED(wrc) && cnt > 0) {
                                wrc = ::fsFileWrite(std::addressof(f), static_cast<s64>(sizeof(ehdr)), pub.ext_files.data(),
                                                    static_cast<size_t>(cnt) * sizeof(UsbFileStateEntry), FsWriteOption_Flush);
                            }
                            ::fsFileClose(std::addressof(f));
                            if (R_SUCCEEDED(wrc)) {
                                ::fsFsDeleteFile(std::addressof(sd_fs), dst_path);
                                ::fsFsRenameFile(std::addressof(sd_fs), tmp_path, dst_path);
                            }
                        }
                    }
                }
                ::fsFsClose(std::addressof(sd_fs));
            }

            VgcLog("[mitm][USB] Estado publicado (gen=%u, conn=%u, usable=%u, fat32=%u, vols=%u, xcis=%u/%zu, overlay_dirs=%zu)",
                   snap->generation, snap->device_connected, snap->has_usable_usb, snap->has_fat32_usb,
                   snap->volume_count, snap->file_count, pub.ext_files.size(), pub.overlay_dir_count);
            if (!pub.overlay_dir_list.empty()) {
                VgcLog("[mitm][USB][OVERLAY] Carpetas USB expuestas en sdmc:/ -> [%s]", pub.overlay_dir_list.c_str());
            }
        }

        void EvictVgcMountedFilesFromSd() {
            FsFileSystem sd_fs{};
            if (R_SUCCEEDED(::fsOpenSdCardFileSystem(std::addressof(sd_fs)))) {
                ::fsFsDeleteFile(std::addressof(sd_fs), "/atmosphere/vgc_mounted.bin");
                ::fsFsDeleteFile(std::addressof(sd_fs), "/atmosphere/vgc_status.bin");
                ::fsFsClose(std::addressof(sd_fs));
            }
        }

        /* ---------------- Ciclo de vida de conexion / desconexion USB ---------------- */

        void CloseDeviceLocked(int idx, bool suppress_notify = false, bool *out_evict_vgc_sd = nullptr) {
            AMS_UNUSED(out_evict_vgc_sd);
            if (idx < 0 || idx >= static_cast<int>(MaxUsbDevices) || !g_devices[idx].active) return;

            const bool awake_before = g_usb_full_awake.load(std::memory_order_acquire);
            const u32  epoch_before = g_usb_sleep_epoch.load(std::memory_order_acquire);
            const auto tick_before  = os::GetSystemTick();
            const bool sleep_transition = suppress_notify || !awake_before;

            /* Comprobar si el XCI actualmente montado residia en este USB:
             * - Si es entrada a reposo (PSC): preservar el cartucho virtual para reconexion transparente al despertar.
             * - Si es desconexion despierto: iniciar ventana de gracia de 4.5 s por si es un micro-reset del puente USB
             *   (p. ej. RTL9210CN que re-enumera en ~1.3-2.0 s). Solo expulsar si no vuelve al expirar la ventana. */
            bool entered_drop_grace = false;
            MountedState mst{};
            if (GetVirtualMountedState(std::addressof(mst)) && IsUsbPath(mst.xci_path)) {
                int mvol = -1;
                if (ParseUsbPath(mst.xci_path, std::addressof(mvol), nullptr) &&
                    mvol >= 0 && mvol < static_cast<int>(MaxUsbVolumes) &&
                    g_volumes[mvol].active && g_volumes[mvol].dev_index == idx) {
                    if (sleep_transition) {
                        std::strncpy(g_sleep_vgc_xci_path, mst.xci_path, sizeof(g_sleep_vgc_xci_path) - 1);
                        g_sleep_vgc_xci_path[sizeof(g_sleep_vgc_xci_path) - 1] = '\0';
                        g_usb_sleep_suspended.store(true, std::memory_order_release);
                        VgcLog("[mitm][USB] Suspension por reposo con XCI USB montado ('%s') -> conservando cartucho virtual", mst.xci_path);
                    } else {
                        std::strncpy(g_drop_grace_vgc_xci_path, mst.xci_path, sizeof(g_drop_grace_vgc_xci_path) - 1);
                        g_drop_grace_vgc_xci_path[sizeof(g_drop_grace_vgc_xci_path) - 1] = '\0';
                        g_drop_grace_deadline_tick = (os::GetSystemTick() + os::ConvertToTick(TimeSpan::FromMilliSeconds(4500))).GetInt64Value();
                        g_usb_drop_grace_active.store(true, std::memory_order_release);
                        entered_drop_grace = true;
                        VgcLog("[mitm][USB][WARN] Corte USB con XCI montado ('%s') -> esperando reconexion hasta 4.5s antes de expulsar", mst.xci_path);
                    }
                }
            }

            bool any_usable_left = false;
            for (size_t vi = 0; vi < MaxUsbVolumes; vi++) {
                if (g_volumes[vi].active && g_volumes[vi].dev_index == idx) {
                    g_volumes[vi].active = false;
                    g_volumes[vi].usable = false;
                    g_volumes[vi].ntfs.mft_extents.clear();
                } else if (g_volumes[vi].active && g_volumes[vi].usable) {
                    any_usable_left = true;
                }
            }
            if (!any_usable_left) {
                g_has_usable_usb.store(false, std::memory_order_release);
                std::scoped_lock elk(g_exposed_dirs_lock);
                g_exposed_root_dirs.clear();
                g_has_exposed_usb_dirs.store(false, std::memory_order_release);
            }

            InvalidateBlockCacheForDevice(idx);

            UsbDeviceCtx &dev = g_devices[idx];
            const bool was_notified = dev.notified_connected;
            const s32  closed_if_id = dev.if_id;
            const u16  closed_vid   = dev.vid;
            const u16  closed_pid   = dev.pid;
            char disc_label[64] = {};
            std::strncpy(disc_label, dev.notify_label[0] ? dev.notify_label : dev.label, sizeof(disc_label) - 1);

            VgcLog("[mitm][USB] Cerrando dispositivo if_id=%d (%04X:%04X '%s')", dev.if_id, dev.vid, dev.pid, disc_label);
            if (dev.ep_in_open)  { ::usbHsEpClose(std::addressof(dev.ep_in));  dev.ep_in_open  = false; }
            if (dev.ep_out_open) { ::usbHsEpClose(std::addressof(dev.ep_out)); dev.ep_out_open = false; }
            ::usbHsIfClose(std::addressof(dev.if_sess));
            dev.active             = false;
            dev.transport_dead     = false;
            dev.notified_connected = false;
            dev.notify_label[0]    = '\0';

            const bool awake_after = g_usb_full_awake.load(std::memory_order_acquire);
            const u32  epoch_after = g_usb_sleep_epoch.load(std::memory_order_acquire);
            const s64  close_ms    = (os::GetSystemTick() - tick_before).ToTimeSpan().GetMilliSeconds();
            const bool due_to_sleep = suppress_notify || !awake_before || !awake_after ||
                                      (epoch_after != epoch_before) || (close_ms >= 1500);

            if (due_to_sleep) {
                if (entered_drop_grace) {
                    /* Promover ventana de gracia a suspension por reposo */
                    std::strncpy(g_sleep_vgc_xci_path, g_drop_grace_vgc_xci_path, sizeof(g_sleep_vgc_xci_path) - 1);
                    g_sleep_vgc_xci_path[sizeof(g_sleep_vgc_xci_path) - 1] = '\0';
                    g_usb_sleep_suspended.store(true, std::memory_order_release);
                    g_drop_grace_vgc_xci_path[0] = '\0';
                    g_drop_grace_deadline_tick   = 0;
                    g_drop_grace_dev.valid       = false;
                    g_usb_drop_grace_active.store(false, std::memory_order_release);
                }
                if (was_notified && closed_vid != 0) {
                    g_sleep_saved_dev.valid = true;
                    g_sleep_saved_dev.vid   = closed_vid;
                    g_sleep_saved_dev.pid   = closed_pid;
                    std::memset(g_sleep_saved_dev.label, 0, sizeof(g_sleep_saved_dev.label));
                    std::strncpy(g_sleep_saved_dev.label, disc_label, sizeof(g_sleep_saved_dev.label) - 1);
                }
                VgcLog("[mitm][USB] Cierre silencioso por reposo/transicion (if_id=%d, close_ms=%lld, psc=%u) -> sin notificacion",
                       closed_if_id, static_cast<long long>(close_ms), g_usb_psc_state.load(std::memory_order_acquire));
            } else if (entered_drop_grace) {
                /* Diferir el aviso de desconexion hasta saber si el disco vuelve en <= 4.5 s */
                g_drop_grace_dev.valid        = true;
                g_drop_grace_dev.if_id        = closed_if_id;
                g_drop_grace_dev.vid          = closed_vid;
                g_drop_grace_dev.pid          = closed_pid;
                g_drop_grace_dev.was_notified = was_notified;
                std::memset(g_drop_grace_dev.label, 0, sizeof(g_drop_grace_dev.label));
                std::strncpy(g_drop_grace_dev.label, disc_label, sizeof(g_drop_grace_dev.label) - 1);
            } else if (was_notified) {
                g_sleep_saved_dev.valid = false;
                PushUsbNotifyEventLocked(UsbNotifyEvent_Disconnected, closed_if_id, UsbFsType_None,
                                         "", disc_label, false, 0, 0, 0);
            }
        }

        bool AcquireAndMountDeviceLocked(::UsbHsInterface &iface) {
            /* Evitar duplicar una interfaz ya adquirida */
            for (size_t i = 0; i < MaxUsbDevices; i++) {
                if (g_devices[i].active && g_devices[i].if_id == iface.inf.ID) {
                    return false;
                }
            }

            int slot = -1;
            for (size_t i = 0; i < MaxUsbDevices; i++) {
                if (!g_devices[i].active) { slot = static_cast<int>(i); break; }
            }
            if (slot < 0) return false;

            UsbDeviceCtx &dev = g_devices[slot];
            std::memset(std::addressof(dev), 0, sizeof(dev));

            Result rc = ::usbHsAcquireUsbIf(std::addressof(dev.if_sess), std::addressof(iface));
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][ERR] usbHsAcquireUsbIf(id=%d) fallo rc=0x%X", iface.inf.ID, rc.GetValue());
                return false;
            }

            dev.if_id  = ::usbHsIfGetID(std::addressof(dev.if_sess));
            dev.vid    = dev.if_sess.inf.device_desc.idVendor;
            dev.pid    = dev.if_sess.inf.device_desc.idProduct;
            dev.if_num = dev.if_sess.inf.inf.interface_desc.bInterfaceNumber;
            std::snprintf(dev.label, sizeof(dev.label), "USB %04X:%04X", dev.vid, dev.pid);

            /* Buscar endpoints Bulk-IN y Bulk-OUT */
            struct usb_endpoint_descriptor *in_desc  = nullptr;
            struct usb_endpoint_descriptor *out_desc = nullptr;
            for (int i = 0; i < 15; i++) {
                auto &ed = dev.if_sess.inf.inf.input_endpoint_descs[i];
                if (ed.bLength != 0 && (ed.bmAttributes & 0x03) == 0x02 && (ed.bEndpointAddress & 0x80) != 0) {
                    in_desc = std::addressof(ed);
                    break;
                }
            }
            for (int i = 0; i < 15; i++) {
                auto &ed = dev.if_sess.inf.inf.output_endpoint_descs[i];
                if (ed.bLength != 0 && (ed.bmAttributes & 0x03) == 0x02 && (ed.bEndpointAddress & 0x80) == 0) {
                    out_desc = std::addressof(ed);
                    break;
                }
            }
            if (!in_desc || !out_desc) {
                VgcLog("[mitm][USB][ERR] Dispositivo %04X:%04X sin endpoints Bulk IN/OUT", dev.vid, dev.pid);
                ::usbHsIfClose(std::addressof(dev.if_sess));
                return false;
            }

            dev.ep_in_addr     = in_desc->bEndpointAddress;
            dev.ep_out_addr    = out_desc->bEndpointAddress;
            dev.ep_in_max_pkt  = in_desc->wMaxPacketSize;
            dev.ep_out_max_pkt = out_desc->wMaxPacketSize;
            /* Usar 64 KB por defecto en USB 2.0 High-Speed (maxpkt <= 512) o VID:PID previamente degradado;
             * permitir 128 KB solo en SuperSpeed (maxpkt >= 1024) sin fallos previos. */
            const bool allow_128k = (in_desc->wMaxPacketSize >= 1024u) && !IsUsbIdDowngradedLocked(dev.vid, dev.pid);
            dev.max_scsi_xfer  = static_cast<u32>(allow_128k ? MaxXferSuperSpeed : MaxXferPerScsi);
            dev.transport_dead = false;
            dev.ep_in_desc     = *in_desc;
            dev.ep_out_desc    = *out_desc;

            rc = ::usbHsIfOpenUsbEp(std::addressof(dev.if_sess), std::addressof(dev.ep_in), 1, in_desc->wMaxPacketSize, in_desc);
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][ERR] OpenUsbEp IN (0x%02X, maxpkt=%u) fallo rc=0x%X", dev.ep_in_addr, in_desc->wMaxPacketSize, rc.GetValue());
                ::usbHsIfClose(std::addressof(dev.if_sess));
                return false;
            }
            dev.ep_in_open = true;

            rc = ::usbHsIfOpenUsbEp(std::addressof(dev.if_sess), std::addressof(dev.ep_out), 1, out_desc->wMaxPacketSize, out_desc);
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][ERR] OpenUsbEp OUT (0x%02X, maxpkt=%u) fallo rc=0x%X", dev.ep_out_addr, out_desc->wMaxPacketSize, rc.GetValue());
                ::usbHsEpClose(std::addressof(dev.ep_in));
                dev.ep_in_open = false;
                ::usbHsIfClose(std::addressof(dev.if_sess));
                return false;
            }
            dev.ep_out_open = true;
            dev.active      = true;

            dev.max_lun = BotGetMaxLun(dev);
            VgcLog("[mitm][USB] Dispositivo UMS adquirido: id=%d VID=%04X PID=%04X if=%u epIN=0x%02X(%u) epOUT=0x%02X(%u) maxLun=%u",
                   dev.if_id, dev.vid, dev.pid, dev.if_num,
                   dev.ep_in_addr, in_desc->wMaxPacketSize, dev.ep_out_addr, out_desc->wMaxPacketSize, dev.max_lun);

            DeviceProbeSummary summary{};
            for (u8 lun = 0; lun <= dev.max_lun; lun++) {
                u8 pdt = 0xFF;
                char lun_label[64] = {};
                if (!ScsiInquiry(dev, lun, lun_label, sizeof(lun_label), std::addressof(pdt))) {
                    VgcLog("[mitm][USB][WARN] SCSI INQUIRY fallo en LUN %u", lun);
                    continue;
                }
                if (lun == 0 && lun_label[0]) {
                    std::strncpy(dev.label, lun_label, sizeof(dev.label) - 1);
                }
                if (pdt != 0x00 && pdt != 0x0E) {
                    VgcLog("[mitm][USB] LUN %u omitida (tipo SCSI=0x%02X '%s')", lun, pdt, lun_label);
                    continue;
                }
                if (!ScsiWaitUnitReady(dev, lun)) {
                    VgcLog("[mitm][USB][WARN] LUN %u '%s' no esta lista (sin medio)", lun, lun_label);
                    continue;
                }
                u64 blks = 0;
                u32 blk_sz = 0;
                if (!ScsiReadCapacity(dev, lun, std::addressof(blks), std::addressof(blk_sz))) {
                    VgcLog("[mitm][USB][ERR] READ CAPACITY fallo en LUN %u '%s'", lun, lun_label);
                    continue;
                }

                summary.ready_luns++;
                const u64 cap_gb_x10 = (blks * static_cast<u64>(blk_sz) * 10ULL) / (1024ULL * 1024ULL * 1024ULL);
                VgcLog("[mitm][USB] LUN %u '%s' lista: %llu bloques x %u B (%llu.%llu GB)",
                       lun, lun_label, static_cast<unsigned long long>(blks), blk_sz,
                       static_cast<unsigned long long>(cap_gb_x10 / 10),
                       static_cast<unsigned long long>(cap_gb_x10 % 10));

                UsbLunInfo linfo{};
                linfo.dev_index   = slot;
                linfo.lun         = lun;
                linfo.block_size  = blk_sz;
                linfo.block_count = blks;
                std::strncpy(linfo.label, lun_label, sizeof(linfo.label) - 1);
                ProbeLunPartitionsLocked(linfo, summary);
            }

            /* Publicar notificacion nativa del sistema sin duplicados segun el resultado de montaje */
            const bool awake_now = g_usb_full_awake.load(std::memory_order_acquire);
            const s64  wake_tick = g_usb_last_wake_tick.load(std::memory_order_acquire);
            const s64  since_wake_ms = (wake_tick > 0)
                ? (os::GetSystemTick() - os::Tick(wake_tick)).ToTimeSpan().GetMilliSeconds()
                : 999999LL;
            const bool same_as_pre_sleep = g_sleep_saved_dev.valid &&
                                           since_wake_ms >= 0 && since_wake_ms <= 15000 &&
                                           g_sleep_saved_dev.vid == dev.vid &&
                                           g_sleep_saved_dev.pid == dev.pid;
            if (g_sleep_saved_dev.valid && (same_as_pre_sleep || since_wake_ms > 15000)) {
                g_sleep_saved_dev.valid = false;
            }
            const bool same_as_drop_grace = g_usb_drop_grace_active.load(std::memory_order_acquire) &&
                                            g_drop_grace_dev.valid &&
                                            g_drop_grace_dev.vid == dev.vid &&
                                            g_drop_grace_dev.pid == dev.pid;
            const bool suppress_reconnect_toast = !awake_now || same_as_pre_sleep || same_as_drop_grace;

            if (summary.usable_count > 0) {
                dev.notified_connected = true;
                for (int ui = 0; ui < summary.usable_count; ui++) {
                    const int vi = summary.usable_vol_indices[ui];
                    if (vi < 0 || vi >= static_cast<int>(MaxUsbVolumes)) continue;
                    const UsbVolume &v = g_volumes[vi];
                    if (!v.active || !v.usable) continue;
                    if (dev.notify_label[0] == '\0') {
                        std::strncpy(dev.notify_label, v.label, sizeof(dev.notify_label) - 1);
                    }
                    if (suppress_reconnect_toast) {
                        VgcLog("[mitm][USB] Reconexion silenciosa '%s' (%04X:%04X, awake=%d, grace=%d, wake+%lldms) -> omitiendo notificacion repetida",
                               v.label, dev.vid, dev.pid, awake_now ? 1 : 0, same_as_drop_grace ? 1 : 0, static_cast<long long>(since_wake_ms));
                        continue;
                    }
                    const u64 tot_b  = v.space_valid ? v.total_space_bytes : v.part_size_bytes;
                    const u64 free_b = v.space_valid ? std::min<u64>(v.free_space_bytes, tot_b) : 0;
                    const u64 used_b = v.space_valid ? (tot_b - free_b) : 0;
                    PushUsbNotifyEventLocked(UsbNotifyEvent_ConnectedOk, dev.if_id, v.fs_type,
                                             v.fs_name, v.label, v.space_valid, tot_b, used_b, free_b);
                }
            } else if (summary.has_access_err) {
                dev.notified_connected = true;
                std::strncpy(dev.notify_label, summary.access_err_label[0] ? summary.access_err_label : dev.label,
                             sizeof(dev.notify_label) - 1);
                if (!suppress_reconnect_toast) {
                    PushUsbNotifyEventLocked(UsbNotifyEvent_AccessError, dev.if_id, summary.access_err_type,
                                             summary.access_err_fs, dev.notify_label, false, 0, 0, 0);
                }
            } else if (summary.has_unsupported) {
                dev.notified_connected = true;
                std::strncpy(dev.notify_label, summary.unsupported_label[0] ? summary.unsupported_label : dev.label,
                             sizeof(dev.notify_label) - 1);
                if (!suppress_reconnect_toast) {
                    PushUsbNotifyEventLocked(UsbNotifyEvent_UnsupportedFs, dev.if_id, summary.unsupported_fs_type,
                                             summary.unsupported_fs_name, dev.notify_label, false, 0, 0, 0);
                }
            } else if (summary.ready_luns > 0) {
                dev.notified_connected = true;
                std::strncpy(dev.notify_label, dev.label, sizeof(dev.notify_label) - 1);
                if (!suppress_reconnect_toast) {
                    PushUsbNotifyEventLocked(UsbNotifyEvent_UnsupportedFs, dev.if_id, UsbFsType_Unsupported,
                                             "Desconocido", dev.notify_label, false, 0, 0, 0);
                }
            }

            return true;
        }

        std::shared_ptr<const UsbOpenFile> OpenUsbFileCachedLocked(const char *path);

        void UsbWatcherThreadFunc(void *) {
            /* Esperar a que qlaunch haya iniciado para evitar cualquier bloqueo temprano con el servicio usb */
            for (int w = 0; w < 150 && !g_qlaunch_ready.load(); w++) {
                os::SleepThread(TimeSpan::FromMilliSeconds(200));
            }
            os::SleepThread(TimeSpan::FromSeconds(2));

            Result rc = ::usbHsInitialize();
            for (int retry = 0; R_FAILED(rc) && retry < 10; retry++) {
                os::SleepThread(TimeSpan::FromSeconds(1));
                rc = ::usbHsInitialize();
            }
            if (R_FAILED(rc)) {
                VgcLog("[mitm][USB][ERR] usbHsInitialize() fallo definitivamente rc=0x%X", rc.GetValue());
                UsbPublishedSnapshots pub;
                {
                    std::scoped_lock lk(g_usb_lock);
                    g_usb_service_ready = false;
                    pub = BuildUsbStateSnapshotsLocked();
                }
                WriteUsbStateSnapshotsToSd(pub);
                return;
            }

            ::UsbHsInterfaceFilter filter{};
            filter.Flags = UsbHsInterfaceFilterFlags_bInterfaceClass |
                           UsbHsInterfaceFilterFlags_bInterfaceSubClass |
                           UsbHsInterfaceFilterFlags_bInterfaceProtocol;
            filter.bInterfaceClass    = 0x08; /* Mass Storage */
            filter.bInterfaceSubClass = 0x06; /* SCSI Transparent */
            filter.bInterfaceProtocol = 0x50; /* Bulk-Only Transport */

            ::Event avail_ev{};
            const Result ev_rc = ::usbHsCreateInterfaceAvailableEvent(std::addressof(avail_ev), false, 0, std::addressof(filter));
            ::Event *state_ev  = ::usbHsGetInterfaceStateChangeEvent();

            {
                UsbPublishedSnapshots pub;
                {
                    std::scoped_lock lk(g_usb_lock);
                    g_usb_service_ready = true;
                    VgcLog("[mitm][USB] Servicio usb:hs listo (avail_ev_rc=0x%X). Esperando dispositivos USB NTFS/exFAT...", ev_rc.GetValue());
                    ResetUsbNotifyFileLocked();
                    pub = BuildUsbStateSnapshotsLocked();
                }
                WriteUsbStateSnapshotsToSd(pub);
            }

            StartUsbPscMonitor();

            auto ifaces = std::make_unique<::UsbHsInterface[]>(8);
            if (!ifaces) {
                VgcLog("[mitm][USB][ERR] Sin memoria para buffer UsbHsInterface[8]");
                return;
            }
            constexpr size_t IfacesBytes = sizeof(::UsbHsInterface) * 8;
            bool first_scan = true;
            bool was_asleep_loop = false;
            u32 poll_ticks = 0;

            while (true) {
                if (ams::mitm::fs::sdmon::IsHomePriorityActive()) {
                    /* Defer USB hot-plug polling and vgc_usb_state/notify SD writes while QLaunchMod
                     * is starting up on HOME (auto-expires <=3s, typically ~300-400ms until MenuReady). */
                    os::SleepThread(TimeSpan::FromMilliSeconds(100));
                    continue;
                }
                if (!g_usb_full_awake.load(std::memory_order_acquire)) {
                    /* En modo reposo o despertar silencioso (MinimumAwake, pantalla apagada):
                     * cerrar limpiamente cualquier dispositivo USB abierto sin expulsar el VGC USB ni notificar. */
                    g_usb_sleep_suspended.store(true, std::memory_order_release);
                    bool closed_any = false;
                    UsbPublishedSnapshots sleep_pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        if (g_usb_drop_grace_active.load(std::memory_order_acquire)) {
                            if (g_sleep_vgc_xci_path[0] == '\0' && g_drop_grace_vgc_xci_path[0] != '\0') {
                                std::strncpy(g_sleep_vgc_xci_path, g_drop_grace_vgc_xci_path, sizeof(g_sleep_vgc_xci_path) - 1);
                                g_sleep_vgc_xci_path[sizeof(g_sleep_vgc_xci_path) - 1] = '\0';
                            }
                            g_drop_grace_vgc_xci_path[0] = '\0';
                            g_drop_grace_deadline_tick   = 0;
                            g_drop_grace_dev.valid       = false;
                            g_usb_drop_grace_active.store(false, std::memory_order_release);
                        }
                        for (size_t i = 0; i < MaxUsbDevices; i++) {
                            if (g_devices[i].active) {
                                CloseDeviceLocked(static_cast<int>(i), true, nullptr);
                                closed_any = true;
                            }
                        }
                        if (closed_any) {
                            sleep_pub = BuildUsbStateSnapshotsLocked();
                        }
                    }
                    if (closed_any) {
                        WriteUsbStateSnapshotsToSd(sleep_pub);
                    }
                    if (state_ev && R_SUCCEEDED(::eventWait(state_ev, 0))) {
                        ::eventClear(state_ev);
                    }
                    if (R_SUCCEEDED(ev_rc) && R_SUCCEEDED(::eventWait(std::addressof(avail_ev), 0))) {
                        ::eventClear(std::addressof(avail_ev));
                    }
                    was_asleep_loop = true;
                    os::SleepThread(TimeSpan::FromMilliSeconds(500));
                    continue;
                }

                bool check_removed = false;
                bool check_added   = first_scan;
                bool from_event    = false;
                first_scan = false;
                poll_ticks++;

                if (was_asleep_loop) {
                    was_asleep_loop = false;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        if (g_sleep_vgc_xci_path[0] != '\0') {
                            /* Ventana de gracia de 5 s tras despertar para que usb:hs re-enumere el disco USB del XCI montado */
                            g_sleep_wake_grace_deadline_tick = (os::GetSystemTick() + os::ConvertToTick(TimeSpan::FromSeconds(5))).GetInt64Value();
                            g_usb_sleep_suspended.store(true, std::memory_order_release);
                        } else {
                            g_sleep_wake_grace_deadline_tick = 0;
                            g_usb_sleep_suspended.store(false, std::memory_order_release);
                        }
                    }
                    os::SleepThread(TimeSpan::FromMilliSeconds(300));
                    check_removed = true;
                    check_added   = true;
                }

                if (state_ev && R_SUCCEEDED(::eventWait(state_ev, 0))) {
                    ::eventClear(state_ev);
                    check_removed = true;
                }
                if (R_SUCCEEDED(ev_rc) && R_SUCCEEDED(::eventWait(std::addressof(avail_ev), 0))) {
                    ::eventClear(std::addressof(avail_ev));
                    check_added = true;
                    from_event  = true;
                }

                /* Respaldo periodico ligero y cierre inmediato si un dispositivo marco transporte caido */
                bool has_dead_dev = false;
                {
                    std::scoped_lock lk(g_usb_lock);
                    for (size_t i = 0; i < MaxUsbDevices; i++) {
                        if (!g_devices[i].active) continue;
                        if (g_devices[i].transport_dead) {
                            has_dead_dev = true;
                            break;
                        }
                        if ((poll_ticks % 4u) == 0u) {
                            check_removed = true;
                        }
                    }
                }
                if (has_dead_dev) {
                    check_removed = true;
                    check_added   = true;
                }
                if ((poll_ticks % 8u) == 0u ||
                    g_usb_sleep_suspended.load(std::memory_order_acquire) ||
                    g_usb_drop_grace_active.load(std::memory_order_acquire)) {
                    check_added = true;
                }

                bool state_changed = false;
                bool evict_vgc_sd  = false;

                if (check_removed) {
                    s32 acq_cnt = 0;
                    std::memset(ifaces.get(), 0, IfacesBytes);
                    const bool q_ok = R_SUCCEEDED(::usbHsQueryAcquiredInterfaces(ifaces.get(), IfacesBytes, std::addressof(acq_cnt)));
                    if (q_ok || has_dead_dev) {
                        std::scoped_lock lk(g_usb_lock);
                        for (size_t i = 0; i < MaxUsbDevices; i++) {
                            if (!g_devices[i].active) continue;
                            bool still_present = false;
                            if (q_ok && !g_devices[i].transport_dead) {
                                for (s32 k = 0; k < acq_cnt; k++) {
                                    if (ifaces[k].inf.ID == g_devices[i].if_id) {
                                        still_present = true;
                                        break;
                                    }
                                }
                            }
                            if (!still_present) {
                                CloseDeviceLocked(static_cast<int>(i), false, std::addressof(evict_vgc_sd));
                                state_changed = true;
                            }
                        }
                    }
                }

                if (check_added && g_usb_full_awake.load(std::memory_order_acquire)) {
                    const bool fast_reconn = g_usb_drop_grace_active.load(std::memory_order_acquire) ||
                                             g_usb_sleep_suspended.load(std::memory_order_acquire);
                    if (from_event) {
                        /* Breve estabilizacion fisica tras conexion USB */
                        os::SleepThread(TimeSpan::FromMilliSeconds(fast_reconn ? 120 : 250));
                    }
                    if (g_usb_full_awake.load(std::memory_order_acquire)) {
                        s32 avail_cnt = 0;
                        std::memset(ifaces.get(), 0, IfacesBytes);
                        if (R_SUCCEEDED(::usbHsQueryAvailableInterfaces(std::addressof(filter), ifaces.get(), IfacesBytes, std::addressof(avail_cnt))) && avail_cnt > 0) {
                            if (!from_event) {
                                os::SleepThread(TimeSpan::FromMilliSeconds(fast_reconn ? 100 : 250));
                            }
                            if (g_usb_full_awake.load(std::memory_order_acquire)) {
                                std::scoped_lock lk(g_usb_lock);
                                for (s32 k = 0; k < avail_cnt && k < 8; k++) {
                                    if (!g_usb_full_awake.load(std::memory_order_acquire)) break;
                                    if (AcquireAndMountDeviceLocked(ifaces[k])) {
                                        state_changed = true;
                                    }
                                }
                            }
                        }
                    }
                }

                /* Verificar recuperacion o expiracion de la ventana de gracia (4.5 s) por micro-corte USB con XCI montado */
                if (g_usb_drop_grace_active.load(std::memory_order_acquire)) {
                    std::scoped_lock lk(g_usb_lock);
                    MountedState cur_mst{};
                    const bool still_same_mount =
                        (g_drop_grace_vgc_xci_path[0] != '\0') &&
                        GetVirtualMountedState(std::addressof(cur_mst)) &&
                        StrCaseEq(cur_mst.xci_path, g_drop_grace_vgc_xci_path);

                    if (!still_same_mount) {
                        /* El usuario ya expulso o cambio de XCI manualmente durante la ventana de gracia */
                        g_drop_grace_vgc_xci_path[0] = '\0';
                        g_drop_grace_deadline_tick   = 0;
                        g_usb_drop_grace_active.store(false, std::memory_order_release);
                        if (!g_has_usable_usb.load(std::memory_order_acquire) &&
                            g_drop_grace_dev.valid && g_drop_grace_dev.was_notified) {
                            PushUsbNotifyEventLocked(UsbNotifyEvent_Disconnected, g_drop_grace_dev.if_id, UsbFsType_None,
                                                     "", g_drop_grace_dev.label, false, 0, 0, 0);
                            state_changed = true;
                        }
                        g_drop_grace_dev.valid = false;
                    } else if (OpenUsbFileCachedLocked(g_drop_grace_vgc_xci_path) != nullptr) {
                        VgcLog("[mitm][USB][OK] XCI USB recuperado tras micro-corte ('%s') -> reanudando lecturas sin expulsar cartucho",
                               g_drop_grace_vgc_xci_path);
                        g_drop_grace_vgc_xci_path[0] = '\0';
                        g_drop_grace_deadline_tick   = 0;
                        g_drop_grace_dev.valid       = false;
                        g_usb_drop_grace_active.store(false, std::memory_order_release);
                        state_changed = true;
                    } else if (g_drop_grace_deadline_tick != 0 &&
                               os::GetSystemTick().GetInt64Value() >= g_drop_grace_deadline_tick) {
                        VgcLog("[mitm][USB][WARN] Disco USB no volvio tras 4.5s -> expulsando cartucho virtual ('%s')",
                               g_drop_grace_vgc_xci_path);
                        g_drop_grace_vgc_xci_path[0] = '\0';
                        g_drop_grace_deadline_tick   = 0;
                        g_usb_drop_grace_active.store(false, std::memory_order_release);
                        vgc::ClearRamMountedStateFromUsbDrop();
                        evict_vgc_sd  = true;
                        state_changed = true;
                        if (g_drop_grace_dev.valid && g_drop_grace_dev.was_notified) {
                            PushUsbNotifyEventLocked(UsbNotifyEvent_Disconnected, g_drop_grace_dev.if_id, UsbFsType_None,
                                                     "", g_drop_grace_dev.label, false, 0, 0, 0);
                        }
                        g_drop_grace_dev.valid = false;
                    }
                }

                /* Verificar recuperacion o expiracion de la ventana de gracia Sleep/Wake para XCI USB montado */
                if (g_usb_sleep_suspended.load(std::memory_order_acquire)) {
                    std::scoped_lock lk(g_usb_lock);
                    if (g_sleep_vgc_xci_path[0] == '\0') {
                        g_usb_sleep_suspended.store(false, std::memory_order_release);
                        g_sleep_wake_grace_deadline_tick = 0;
                    } else if (OpenUsbFileCachedLocked(g_sleep_vgc_xci_path) != nullptr) {
                        VgcLog("[mitm][USB] XCI USB reconectado tras Sleep/Wake ('%s') -> reanudando lecturas", g_sleep_vgc_xci_path);
                        g_sleep_vgc_xci_path[0] = '\0';
                        g_sleep_wake_grace_deadline_tick = 0;
                        g_usb_sleep_suspended.store(false, std::memory_order_release);
                    } else if (g_sleep_wake_grace_deadline_tick != 0 &&
                               os::GetSystemTick().GetInt64Value() >= g_sleep_wake_grace_deadline_tick) {
                        VgcLog("[mitm][USB][WARN] Disco USB no volvio tras 5s de despertar -> expulsando '%s'", g_sleep_vgc_xci_path);
                        g_sleep_vgc_xci_path[0] = '\0';
                        g_sleep_wake_grace_deadline_tick = 0;
                        g_usb_sleep_suspended.store(false, std::memory_order_release);
                        vgc::ClearRamMountedStateFromUsbDrop();
                        evict_vgc_sd = true;
                    }
                }

                if (evict_vgc_sd) {
                    EvictVgcMountedFilesFromSd();
                }

                if (state_changed && !g_usb_drop_grace_active.load(std::memory_order_acquire)) {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        pub = BuildUsbStateSnapshotsLocked();
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                }

                const bool fast_poll = g_usb_drop_grace_active.load(std::memory_order_acquire) ||
                                       g_usb_sleep_suspended.load(std::memory_order_acquire);
                os::SleepThread(TimeSpan::FromMilliSeconds(fast_poll ? 100 : 250));
            }
        }

        /* ---------------- Adaptador ams::fs::IStorage para archivos USB ---------------- */
        class VgcUsbFileStorage final : public ams::fs::IStorage {
            private:
                std::shared_ptr<const UsbOpenFile> m_file;
                u64 m_base_offset;
                u64 m_size;
            public:
                VgcUsbFileStorage(std::shared_ptr<const UsbOpenFile> file, u64 base_offset, u64 size)
                    : m_file(std::move(file)), m_base_offset(base_offset), m_size(size) {}

                virtual Result Read(s64 offset, void *buffer, size_t size) override {
                    R_UNLESS(offset >= 0 && static_cast<u64>(offset) <= m_size && size <= m_size - static_cast<u64>(offset), ams::fs::ResultOutOfRange());
                    if (size == 0) R_SUCCEED();
                    R_UNLESS(m_file != nullptr, ams::fs::ResultTargetNotFound());
                    size_t got = 0;
                    R_TRY(ReadUsbFile(*m_file, m_base_offset + static_cast<u64>(offset), buffer, size, std::addressof(got)));
                    if (got < size) {
                        std::memset(static_cast<u8 *>(buffer) + got, 0, size - got);
                    }
                    R_SUCCEED();
                }

                virtual Result GetSize(s64 *out_size) override {
                    *out_size = static_cast<s64>(m_size);
                    R_SUCCEED();
                }

                virtual Result Flush() override { R_SUCCEED(); }
                virtual Result SetSize(s64 size) override { AMS_UNUSED(size); return ams::fs::ResultUnsupportedOperation(); }
                virtual Result Write(s64 offset, const void *buffer, size_t size) override {
                    AMS_UNUSED(offset, buffer, size);
                    return ams::fs::ResultUnsupportedOperation();
                }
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

        std::shared_ptr<const UsbOpenFile> OpenUsbFileCachedLocked(const char *path) {
            if (!path || !path[0]) return nullptr;

            int vol_idx = -1;
            const char *rel = nullptr;
            if (!ParseUsbPath(path, std::addressof(vol_idx), std::addressof(rel)) || !rel || *rel == '\0') {
                return nullptr;
            }
            if (vol_idx < 0 || vol_idx >= static_cast<int>(MaxUsbVolumes)) return nullptr;
            const UsbVolume &vol = g_volumes[vol_idx];
            if (!vol.active || !vol.usable) return nullptr;

            /* Normalizar clave canonica ("usbN:/rel") para compartir cache entre "usb0:/..." y "@Usb0:/..." */
            char key[512];
            std::snprintf(key, sizeof(key), "usb%d:/%s", vol_idx, rel);

            int victim = 0;
            u64 min_tick = UINT64_MAX;
            for (size_t i = 0; i < OpenFileCacheSlots; i++) {
                auto &slot = g_open_file_cache[i];
                if (slot.valid && slot.file != nullptr &&
                    slot.file->volume_index == vol_idx &&
                    slot.file->volume_generation == vol.generation &&
                    StrCaseEq(slot.path, key)) {
                    slot.lru_tick = ++g_open_cache_tick;
                    return slot.file;
                }
                if (!slot.valid) {
                    victim = static_cast<int>(i);
                    min_tick = 0;
                } else if (slot.lru_tick < min_tick) {
                    min_tick = slot.lru_tick;
                    victim = static_cast<int>(i);
                }
            }

            auto opened = std::make_shared<UsbOpenFile>();
            if (!opened || !OpenUsbFileLocked(path, opened.get())) {
                return nullptr;
            }

            auto &slot = g_open_file_cache[victim];
            slot.valid    = true;
            slot.lru_tick = ++g_open_cache_tick;
            slot.file     = opened;
            std::strncpy(slot.path, key, sizeof(slot.path) - 1);
            slot.path[sizeof(slot.path) - 1] = '\0';
            VgcLog("[mitm][USB] Archivo cacheado '%s' (sz=%llu, extents=%zu)",
                   key, static_cast<unsigned long long>(opened->file_size), opened->extents.size());
            return slot.file;
        }

        /* ============================================================================ */
        /*                 MOTOR LECTURA/ESCRITURA exFAT + IFileSystem USB              */
        /* ============================================================================ */

        inline u16 ExFatUpCaseChar(u16 ch) {
            if (ch >= 'a' && ch <= 'z') return static_cast<u16>(ch - 32);
            if (ch >= 0x00E0 && ch <= 0x00FE && ch != 0x00F7) return static_cast<u16>(ch - 32);
            return ch;
        }

        u16 ExFatCalcNameHash(const u16 *utf16, size_t len) {
            u16 hash = 0;
            for (size_t i = 0; i < len; i++) {
                const u16 uc = ExFatUpCaseChar(utf16[i]);
                const u8 b0 = static_cast<u8>(uc & 0xFFu);
                const u8 b1 = static_cast<u8>((uc >> 8) & 0xFFu);
                hash = static_cast<u16>(((hash & 1u) ? 0x8000u : 0u) + (hash >> 1) + b0);
                hash = static_cast<u16>(((hash & 1u) ? 0x8000u : 0u) + (hash >> 1) + b1);
            }
            return hash;
        }

        u16 ExFatCalcEntrySetChecksum(const u8 *entries, size_t total_bytes) {
            u16 csum = 0;
            for (size_t i = 0; i < total_bytes; i++) {
                if (i == 2 || i == 3) continue;
                csum = static_cast<u16>(((csum & 1u) ? 0x8000u : 0u) + (csum >> 1) + entries[i]);
            }
            return csum;
        }

        bool ExFatWriteFatEntryLocked(const UsbVolume &vol, u32 cluster, u32 val) {
            const ExFatMount &ex = vol.exfat;
            if (cluster < 2 || cluster >= ex.cluster_count + 2) return false;
            const u64 fat_rel = static_cast<u64>(ex.fat_offset_sec) * ex.bytes_per_sector + static_cast<u64>(cluster) * 4ULL;
            u8 raw[4];
            WrLe32(raw, val);
            return VolWriteBytesLocked(vol, fat_rel, raw, 4);
        }

        bool WriteToExtentsLocked(const UsbVolume &vol, const std::vector<FileExtent> &extents, u64 offset, const void *src, size_t size) {
            if (size == 0) return true;
            const u8 *in = static_cast<const u8 *>(src);
            u64 cur = offset;
            size_t rem = size;

            for (const auto &ext : extents) {
                if (rem == 0) break;
                if (cur >= ext.logical_offset + ext.length) continue;
                if (cur < ext.logical_offset) return false;
                if (ext.disk_byte_offset == UINT64_MAX) return false;

                const u64 in_ext = cur - ext.logical_offset;
                const size_t chunk = static_cast<size_t>(std::min<u64>(rem, ext.length - in_ext));
                if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                          ext.disk_byte_offset + in_ext, in, chunk)) {
                    return false;
                }
                cur += chunk;
                in  += chunk;
                rem -= chunk;
            }
            return rem == 0;
        }

        bool ExFatEnsureBitmapLoadedLocked(UsbVolume &vol) {
            if (vol.fs_type != UsbFsType_ExFat) return false;
            if (vol.exfat.bitmap_loaded) return true;
            const ExFatMount &ex = vol.exfat;

            std::vector<FileExtent> root_ext;
            u32 cur = ex.root_dir_cluster;
            u64 total_bytes = 0;
            for (u32 guard = 0; guard < 1024 && cur >= 2 && cur < ex.cluster_count + 2; guard++) {
                AppendExtentCoalesced(root_ext, ExFatClusterDiskOffset(vol, cur), ex.cluster_size);
                total_bytes += ex.cluster_size;
                u32 next = 0;
                if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                if (next < 2 || next >= ex.cluster_count + 2 || next == cur) break;
                cur = next;
            }

            std::vector<u8> buf(4096);
            for (u64 off = 0; off < total_bytes; off += buf.size()) {
                const size_t to_read = static_cast<size_t>(std::min<u64>(buf.size(), total_bytes - off));
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, root_ext, total_bytes, off, buf.data(), to_read, std::addressof(got)) || got < 32) {
                    break;
                }
                for (size_t p = 0; p + 32 <= got; p += 32) {
                    const u8 *e = buf.data() + p;
                    if (e[0] == 0x00) return false;
                    if (e[0] == 0x81) {
                        const u32 bmp_clu = RdLe32(e + 20);
                        const u64 bmp_sz  = RdLe64(e + 24);
                        if (bmp_clu >= 2 && bmp_clu < ex.cluster_count + 2 && bmp_sz > 0) {
                            vol.exfat.bitmap_first_cluster = bmp_clu;
                            vol.exfat.bitmap_size          = bmp_sz;
                            vol.exfat.bitmap_loaded        = true;
                            vol.exfat.alloc_hint           = 2;
                            return true;
                        }
                    }
                }
            }
            return false;
        }

        bool ExFatGetFreeSpaceLocked(UsbVolume &vol, u64 *out_free) {
            if (!ExFatEnsureBitmapLoadedLocked(vol) || !out_free) return false;
            const ExFatMount &ex = vol.exfat;
            const u64 bmp_disk = ExFatClusterDiskOffset(vol, ex.bitmap_first_cluster);
            const u64 total_bits = ex.cluster_count;
            const u64 bmp_bytes = std::min<u64>(ex.bitmap_size, (total_bits + 7ULL) / 8ULL);

            constexpr size_t ChunkSz = 0x10000; /* 64 KB: lectura SCSI directa y rapida */
            std::vector<u8> buf(ChunkSz);
            u64 used_clusters = 0;
            for (u64 off = 0; off < bmp_bytes; off += ChunkSz) {
                const size_t chunk = static_cast<size_t>(std::min<u64>(ChunkSz, bmp_bytes - off));
                if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                         bmp_disk + off, buf.data(), chunk)) {
                    return false;
                }
                used_clusters += CountSetBitsRange(buf.data(), chunk, off * 8ULL, total_bits);
            }
            const u64 free_clusters = (total_bits > used_clusters) ? (total_bits - used_clusters) : 0;
            *out_free = free_clusters * ex.cluster_size;
            vol.total_space_bytes = total_bits * ex.cluster_size;
            vol.free_space_bytes  = *out_free;
            vol.space_valid       = true;
            return true;
        }

        bool ExFatSetBitmapClustersLocked(UsbVolume &vol, const std::vector<u32> &clusters, bool allocated) {
            if (clusters.empty()) return true;
            if (!ExFatEnsureBitmapLoadedLocked(vol)) return false;
            const ExFatMount &ex = vol.exfat;
            const u64 bmp_disk = ExFatClusterDiskOffset(vol, ex.bitmap_first_cluster);

            /* Agrupar cambios por pagina de 4 KB para minimizar I/O SCSI */
            constexpr u64 PageSz = 4096;
            std::vector<u8> page(PageSz);
            u64 cur_page = UINT64_MAX;
            bool page_dirty = false;

            auto flush_page = [&]() -> bool {
                if (!page_dirty || cur_page == UINT64_MAX) return true;
                const size_t wlen = static_cast<size_t>(std::min<u64>(PageSz, ex.bitmap_size - cur_page));
                if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                          bmp_disk + cur_page, page.data(), wlen)) {
                    return false;
                }
                page_dirty = false;
                return true;
            };

            for (u32 clu : clusters) {
                if (clu < 2 || clu >= ex.cluster_count + 2) continue;
                const u64 bit_idx = static_cast<u64>(clu - 2);
                const u64 byte_idx = bit_idx >> 3;
                const u8  bit_mask = static_cast<u8>(1u << (bit_idx & 7u));
                if (byte_idx >= ex.bitmap_size) continue;

                const u64 pg = (byte_idx / PageSz) * PageSz;
                if (pg != cur_page) {
                    if (!flush_page()) return false;
                    const size_t rlen = static_cast<size_t>(std::min<u64>(PageSz, ex.bitmap_size - pg));
                    if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                             bmp_disk + pg, page.data(), rlen)) {
                        return false;
                    }
                    cur_page = pg;
                }
                if (allocated) page[byte_idx - pg] |= bit_mask;
                else           page[byte_idx - pg] &= static_cast<u8>(~bit_mask);
                page_dirty = true;
            }
            return flush_page();
        }

        bool ExFatAllocClustersLocked(UsbVolume &vol, u32 count, u32 prev_tail_cluster, std::vector<u32> &out_clusters) {
            out_clusters.clear();
            if (count == 0) return true;
            if (!ExFatEnsureBitmapLoadedLocked(vol)) return false;

            const ExFatMount &ex = vol.exfat;
            const u64 bmp_disk = ExFatClusterDiskOffset(vol, ex.bitmap_first_cluster);
            const u64 total_bits = ex.cluster_count;
            const u64 bmp_bytes = std::min<u64>(ex.bitmap_size, (total_bits + 7ULL) / 8ULL);

            constexpr size_t ChunkSz = 16384;
            std::vector<u8> buf(ChunkSz);
            out_clusters.reserve(count);

            u32 start_clu = (ex.alloc_hint >= 2 && ex.alloc_hint < ex.cluster_count + 2) ? ex.alloc_hint : 2;
            for (int pass = 0; pass < 2 && out_clusters.size() < count; pass++) {
                const u64 begin_bit = (pass == 0) ? static_cast<u64>(start_clu - 2) : 0ULL;
                const u64 end_bit   = (pass == 0) ? total_bits : static_cast<u64>(start_clu - 2);
                const u64 begin_byte = begin_bit >> 3;
                const u64 end_byte   = (end_bit + 7ULL) >> 3;

                for (u64 off = begin_byte; off < end_byte && off < bmp_bytes && out_clusters.size() < count; off += ChunkSz) {
                    const size_t chunk = static_cast<size_t>(std::min<u64>(ChunkSz, std::min<u64>(end_byte, bmp_bytes) - off));
                    if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                             bmp_disk + off, buf.data(), chunk)) {
                        out_clusters.clear();
                        return false;
                    }
                    bool chunk_modified = false;
                    for (size_t i = 0; i < chunk && out_clusters.size() < count; i++) {
                        if (buf[i] == 0xFFu) continue;
                        for (int b = 0; b < 8 && out_clusters.size() < count; b++) {
                            const u64 bit_idx = (off + i) * 8ULL + static_cast<u64>(b);
                            if (bit_idx < begin_bit || bit_idx >= end_bit) continue;
                            if (((buf[i] >> b) & 1u) == 0) {
                                buf[i] |= static_cast<u8>(1u << b);
                                chunk_modified = true;
                                out_clusters.push_back(static_cast<u32>(bit_idx + 2ULL));
                            }
                        }
                    }
                    if (chunk_modified) {
                        if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                                  bmp_disk + off, buf.data(), chunk)) {
                            out_clusters.clear();
                            return false;
                        }
                    }
                }
            }

            if (out_clusters.size() < count) {
                /* Espacio insuficiente: revertir los bits asignados parcialmente */
                ExFatSetBitmapClustersLocked(vol, out_clusters, false);
                out_clusters.clear();
                return false;
            }

            /* Encadenar entradas FAT */
            if (prev_tail_cluster >= 2) {
                if (!ExFatWriteFatEntryLocked(vol, prev_tail_cluster, out_clusters[0])) {
                    ExFatSetBitmapClustersLocked(vol, out_clusters, false);
                    out_clusters.clear();
                    return false;
                }
            }
            for (size_t i = 0; i < out_clusters.size(); i++) {
                const u32 next_val = (i + 1 < out_clusters.size()) ? out_clusters[i + 1] : 0xFFFFFFFFu;
                if (!ExFatWriteFatEntryLocked(vol, out_clusters[i], next_val)) {
                    ExFatSetBitmapClustersLocked(vol, out_clusters, false);
                    out_clusters.clear();
                    return false;
                }
            }

            vol.exfat.alloc_hint = (out_clusters.back() + 1 < ex.cluster_count + 2) ? (out_clusters.back() + 1) : 2;
            return true;
        }

        bool ExFatFreeClusterChainLocked(UsbVolume &vol, u32 first_cluster, u64 data_length, bool no_fat_chain) {
            if (first_cluster < 2) return true;
            const ExFatMount &ex = vol.exfat;
            if (first_cluster >= ex.cluster_count + 2) return false;

            std::vector<u32> to_free;
            if (no_fat_chain) {
                const u64 n = (data_length + ex.cluster_size - 1) / ex.cluster_size;
                for (u64 i = 0; i < n && (first_cluster + i) < ex.cluster_count + 2; i++) {
                    to_free.push_back(static_cast<u32>(first_cluster + i));
                }
            } else {
                u32 cur = first_cluster;
                const u32 max_guard = ex.cluster_count;
                for (u32 g = 0; g < max_guard && cur >= 2 && cur < ex.cluster_count + 2; g++) {
                    to_free.push_back(cur);
                    u32 next = 0;
                    if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                    ExFatWriteFatEntryLocked(vol, cur, 0u);
                    if (next == cur || next < 2 || next >= ex.cluster_count + 2) break;
                    cur = next;
                }
            }
            if (!to_free.empty() && to_free[0] < vol.exfat.alloc_hint) {
                vol.exfat.alloc_hint = to_free[0];
            }
            return ExFatSetBitmapClustersLocked(vol, to_free, false);
        }

        struct ExFatEntryDetail {
            DirItem item;
            u64     entry_disk_offset;
            u64     entry_log_off;
            u8      sec_count;
            u32     parent_cluster;
            u64     parent_size;
            bool    parent_no_fat;
        };

        bool ExFatGetDirChainLocked(const UsbVolume &vol, u32 dir_cluster, u64 dir_size_hint, bool no_fat_chain,
                                    std::vector<u32> &out_clusters, std::vector<FileExtent> &out_extents, u64 &out_total_bytes) {
            out_clusters.clear();
            out_extents.clear();
            out_total_bytes = 0;
            const ExFatMount &ex = vol.exfat;
            if (dir_cluster < 2 || dir_cluster >= ex.cluster_count + 2) return false;

            if (no_fat_chain && dir_size_hint > 0) {
                const u64 capped = std::min<u64>(dir_size_hint, 64ULL * 1024ULL * 1024ULL);
                const u64 n = (capped + ex.cluster_size - 1) / ex.cluster_size;
                for (u64 i = 0; i < n && (dir_cluster + i) < ex.cluster_count + 2; i++) {
                    u32 c = static_cast<u32>(dir_cluster + i);
                    out_clusters.push_back(c);
                    AppendExtentCoalesced(out_extents, ExFatClusterDiskOffset(vol, c), ex.cluster_size);
                    out_total_bytes += ex.cluster_size;
                }
                return !out_clusters.empty();
            }

            u32 cur = dir_cluster;
            for (u32 guard = 0; guard < 1024 && cur >= 2 && cur < ex.cluster_count + 2; guard++) {
                out_clusters.push_back(cur);
                AppendExtentCoalesced(out_extents, ExFatClusterDiskOffset(vol, cur), ex.cluster_size);
                out_total_bytes += ex.cluster_size;
                u32 next = 0;
                if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                if (next < 2 || next >= ex.cluster_count + 2 || next == cur) break;
                cur = next;
            }
            return !out_clusters.empty();
        }

        u64 LogicalOffsetToDiskOffset(const std::vector<FileExtent> &extents, u64 logical_off) {
            for (const auto &ext : extents) {
                if (logical_off >= ext.logical_offset && logical_off < ext.logical_offset + ext.length) {
                    return ext.disk_byte_offset + (logical_off - ext.logical_offset);
                }
            }
            return UINT64_MAX;
        }

        bool ExFatFindInDirLocked(const UsbVolume &vol, u32 dir_cluster, u64 dir_size, bool dir_no_fat,
                                  const char *target_name, ExFatEntryDetail *out_detail) {
            std::vector<u32> d_clus;
            std::vector<FileExtent> d_ext;
            u64 total_bytes = 0;
            if (!ExFatGetDirChainLocked(vol, dir_cluster, dir_size, dir_no_fat, d_clus, d_ext, total_bytes)) return false;

            constexpr size_t ChunkBytes = 4096;
            std::vector<u8> buf(ChunkBytes);
            bool in_file = false;
            u8   sec_total = 0;
            u8   sec_remain = 0;
            u64  entry_log_off = 0;
            bool cur_is_dir = false;
            bool have_stream = false;
            bool cur_no_fat = false;
            u32  cur_cluster = 0;
            u64  cur_size = 0;
            u8   cur_name_len = 0;
            u8   name_utf16[512] = {};
            size_t name_chars = 0;

            for (u64 off = 0; off < total_bytes; off += ChunkBytes) {
                const size_t to_read = static_cast<size_t>(std::min<u64>(ChunkBytes, total_bytes - off));
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, d_ext, total_bytes, off, buf.data(), to_read, std::addressof(got)) || got < 32) {
                    break;
                }
                for (size_t p = 0; p + 32 <= got; p += 32) {
                    const u8 *e = buf.data() + p;
                    const u8 type = e[0];
                    if (type == 0x00) return false;
                    if (type == 0x85) {
                        in_file       = true;
                        sec_total     = e[1];
                        sec_remain    = e[1];
                        entry_log_off = off + p;
                        cur_is_dir    = (RdLe16(e + 4) & 0x0010u) != 0;
                        have_stream   = false;
                        cur_no_fat    = false;
                        cur_cluster   = 0;
                        cur_size      = 0;
                        cur_name_len  = 0;
                        name_chars    = 0;
                        continue;
                    }
                    if (!in_file) continue;

                    if (type == 0xC0 && sec_remain > 0) {
                        have_stream  = true;
                        cur_no_fat   = (e[1] & 0x02u) != 0;
                        cur_name_len = e[3];
                        cur_cluster  = RdLe32(e + 20);
                        cur_size     = RdLe64(e + 24);
                        sec_remain--;
                    } else if (type == 0xC1 && sec_remain > 0) {
                        const size_t copy_chars = std::min<size_t>(15, (255 > name_chars) ? (255 - name_chars) : 0);
                        if (copy_chars > 0) {
                            std::memcpy(name_utf16 + name_chars * 2, e + 2, copy_chars * 2);
                            name_chars += copy_chars;
                        }
                        sec_remain--;
                    } else if ((type & 0xC0u) == 0xC0u && sec_remain > 0) {
                        sec_remain--;
                    } else {
                        in_file = false;
                        continue;
                    }

                    if (sec_remain == 0 && have_stream && cur_name_len > 0) {
                        char name_utf8[256] = {};
                        const size_t real_chars = std::min<size_t>(cur_name_len, name_chars);
                        Utf16LeToUtf8(name_utf16, real_chars, name_utf8, sizeof(name_utf8));
                        if (StrCaseEq(name_utf8, target_name)) {
                            if (out_detail) {
                                std::memset(out_detail, 0, sizeof(*out_detail));
                                std::strncpy(out_detail->item.name, name_utf8, sizeof(out_detail->item.name) - 1);
                                out_detail->item.is_dir        = cur_is_dir;
                                out_detail->item.size          = cur_size;
                                out_detail->item.first_cluster = cur_cluster;
                                out_detail->item.no_fat_chain  = cur_no_fat;
                                out_detail->entry_disk_offset  = LogicalOffsetToDiskOffset(d_ext, entry_log_off);
                                out_detail->entry_log_off      = entry_log_off;
                                out_detail->sec_count          = sec_total;
                                out_detail->parent_cluster     = dir_cluster;
                                out_detail->parent_size        = dir_size;
                                out_detail->parent_no_fat      = dir_no_fat;
                            }
                            return true;
                        }
                        in_file = false;
                    }
                }
            }
            return false;
        }

        bool ExFatResolveParentAndLeafLocked(const UsbVolume &vol, const char *rel_path,
                                             u32 *out_parent_cluster, u64 *out_parent_size, bool *out_parent_no_fat,
                                             u64 *out_parent_entry_disk, u8 *out_parent_sec_count,
                                             char *out_leaf, size_t leaf_sz) {
            if (!rel_path || !out_parent_cluster || !out_leaf || leaf_sz == 0) return false;
            const char *p = rel_path;
            while (*p == '/') p++;
            if (*p == '\0') return false;

            u32 cur_clu = vol.exfat.root_dir_cluster;
            u64 cur_sz  = 0;
            bool cur_nf = false;
            u64 cur_ent_disk = UINT64_MAX;
            u8  cur_sec_cnt  = 0;

            while (*p) {
                const char *slash = std::strchr(p, '/');
                char comp[256] = {};
                if (!slash) {
                    std::strncpy(comp, p, sizeof(comp) - 1);
                    size_t clen = std::strlen(comp);
                    while (clen > 0 && comp[clen - 1] == '/') comp[--clen] = '\0';
                    if (comp[0] == '\0') return false;
                    *out_parent_cluster = cur_clu;
                    if (out_parent_size)       *out_parent_size       = cur_sz;
                    if (out_parent_no_fat)     *out_parent_no_fat     = cur_nf;
                    if (out_parent_entry_disk) *out_parent_entry_disk = cur_ent_disk;
                    if (out_parent_sec_count)  *out_parent_sec_count  = cur_sec_cnt;
                    std::strncpy(out_leaf, comp, leaf_sz - 1);
                    out_leaf[leaf_sz - 1] = '\0';
                    return true;
                }
                const size_t clen = std::min<size_t>(static_cast<size_t>(slash - p), sizeof(comp) - 1);
                std::memcpy(comp, p, clen);
                comp[clen] = '\0';
                p = slash + 1;
                while (*p == '/') p++;
                if (*p == '\0') {
                    *out_parent_cluster = cur_clu;
                    if (out_parent_size)       *out_parent_size       = cur_sz;
                    if (out_parent_no_fat)     *out_parent_no_fat     = cur_nf;
                    if (out_parent_entry_disk) *out_parent_entry_disk = cur_ent_disk;
                    if (out_parent_sec_count)  *out_parent_sec_count  = cur_sec_cnt;
                    std::strncpy(out_leaf, comp, leaf_sz - 1);
                    out_leaf[leaf_sz - 1] = '\0';
                    return true;
                }

                ExFatEntryDetail det{};
                if (!ExFatFindInDirLocked(vol, cur_clu, cur_sz, cur_nf, comp, std::addressof(det)) || !det.item.is_dir) {
                    return false;
                }
                cur_clu      = det.item.first_cluster;
                cur_sz       = det.item.size;
                cur_nf       = det.item.no_fat_chain;
                cur_ent_disk = det.entry_disk_offset;
                cur_sec_cnt  = det.sec_count;
            }
            return false;
        }

        bool ExFatUpdateEntryMetaLocked(const UsbVolume &vol, u64 entry_disk_offset, u8 sec_count,
                                        u32 first_cluster, u64 data_size, bool no_fat_chain) {
            if (entry_disk_offset == UINT64_MAX || sec_count < 2 || sec_count > 32) return false;
            const size_t total_bytes = static_cast<size_t>(1 + sec_count) * 32u;
            std::vector<u8> raw(total_bytes);
            if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                     entry_disk_offset, raw.data(), total_bytes)) {
                return false;
            }
            if (raw[0] != 0x85 || raw[32] != 0xC0) return false;

            u8 *stream = raw.data() + 32;
            stream[1] = static_cast<u8>(0x01u | ((no_fat_chain && first_cluster >= 2) ? 0x02u : 0x00u));
            WrLe64(stream + 8,  data_size);
            WrLe32(stream + 20, (data_size > 0 || (RdLe16(raw.data() + 4) & 0x0010u)) ? first_cluster : 0u);
            WrLe64(stream + 24, data_size);

            const u16 csum = ExFatCalcEntrySetChecksum(raw.data(), total_bytes);
            WrLe16(raw.data() + 2, csum);

            return DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                        entry_disk_offset, raw.data(), total_bytes);
        }

        bool ExFatZeroClusterLocked(const UsbVolume &vol, u32 cluster) {
            const u64 disk_off = ExFatClusterDiskOffset(vol, cluster);
            std::vector<u8> zeros(static_cast<size_t>(std::min<u64>(vol.exfat.cluster_size, 65536ULL)), 0);
            u64 rem = vol.exfat.cluster_size;
            u64 cur = disk_off;
            while (rem > 0) {
                const size_t chunk = static_cast<size_t>(std::min<u64>(rem, zeros.size()));
                if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                          cur, zeros.data(), chunk)) {
                    return false;
                }
                cur += chunk;
                rem -= chunk;
            }
            return true;
        }

        bool ExFatCreateEntrySetLocked(UsbVolume &vol, u32 parent_cluster, u64 parent_size, bool parent_no_fat,
                                       u64 parent_entry_disk, u8 parent_sec_count,
                                       const char *leaf_name, bool is_dir, u32 first_cluster, u64 data_size, bool no_fat_chain,
                                       u64 *out_entry_disk, u8 *out_sec_count) {
            u16 utf16[256] = {};
            const size_t name_len = Utf8ToUtf16Le(leaf_name, utf16, 255);
            if (name_len == 0 || name_len > 255) return false;

            const u8 name_entries = static_cast<u8>((name_len + 14) / 15);
            const u8 sec_count    = static_cast<u8>(1 + name_entries);
            const size_t needed_slots = static_cast<size_t>(1 + sec_count);
            const size_t total_bytes  = needed_slots * 32u;

            std::vector<u8> set_buf(total_bytes, 0);
            /* 0x85: File Directory Entry */
            set_buf[0] = 0x85;
            set_buf[1] = sec_count;
            WrLe16(set_buf.data() + 4, is_dir ? 0x0010u : 0x0020u);
            WrLe32(set_buf.data() + 8,  0x58210000u); /* Create timestamp */
            WrLe32(set_buf.data() + 12, 0x58210000u); /* LastModified timestamp */
            WrLe32(set_buf.data() + 16, 0x58210000u); /* LastAccessed timestamp */

            /* 0xC0: Stream Extension */
            u8 *st = set_buf.data() + 32;
            st[0] = 0xC0;
            st[1] = static_cast<u8>(0x01u | ((no_fat_chain && first_cluster >= 2) ? 0x02u : 0x00u));
            st[3] = static_cast<u8>(name_len);
            WrLe16(st + 4, ExFatCalcNameHash(utf16, name_len));
            WrLe64(st + 8,  data_size);
            WrLe32(st + 20, (data_size > 0 || is_dir) ? first_cluster : 0u);
            WrLe64(st + 24, data_size);

            /* 0xC1: File Name entries */
            for (u8 i = 0; i < name_entries; i++) {
                u8 *ne = set_buf.data() + (2 + i) * 32;
                ne[0] = 0xC1;
                ne[1] = 0x00;
                for (size_t k = 0; k < 15; k++) {
                    const size_t idx = static_cast<size_t>(i) * 15 + k;
                    WrLe16(ne + 2 + k * 2, (idx < name_len) ? utf16[idx] : 0u);
                }
            }
            WrLe16(set_buf.data() + 2, ExFatCalcEntrySetChecksum(set_buf.data(), total_bytes));

            /* Buscar espacio libre contiguo dentro de un mismo cluster del directorio padre */
            std::vector<u32> d_clus;
            std::vector<FileExtent> d_ext;
            u64 dir_total_bytes = 0;
            if (!ExFatGetDirChainLocked(vol, parent_cluster, parent_size, parent_no_fat, d_clus, d_ext, dir_total_bytes)) {
                return false;
            }

            const u64 slots_per_cluster = vol.exfat.cluster_size / 32ULL;
            std::vector<u8> cbuf(4096);
            u64 found_disk_off = UINT64_MAX;
            struct TrailingZeroPad {
                u64 disk_off;
                u64 byte_len;
            };
            std::vector<TrailingZeroPad> zero_pads;

            for (size_t ci = 0; ci < d_clus.size() && found_disk_off == UINT64_MAX; ci++) {
                const u64 c_disk = ExFatClusterDiskOffset(vol, d_clus[ci]);
                size_t run = 0;
                u64 run_start_off = 0;
                bool hit_eod_in_cluster = false;
                for (u64 off = 0; off < vol.exfat.cluster_size && !hit_eod_in_cluster; off += cbuf.size()) {
                    const size_t chunk = static_cast<size_t>(std::min<u64>(cbuf.size(), vol.exfat.cluster_size - off));
                    if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                             c_disk + off, cbuf.data(), chunk)) {
                        return false;
                    }
                    for (size_t p = 0; p + 32 <= chunk; p += 32) {
                        const u8 type = cbuf[p];
                        if (type == 0x00) {
                            /* Desde aqui hasta el final del cluster esta libre (End-of-Directory) */
                            const u64 zero_off = off + p;
                            if (run == 0) run_start_off = zero_off;
                            const u64 rem_slots = slots_per_cluster - (run_start_off / 32ULL);
                            if (rem_slots >= needed_slots) {
                                found_disk_off = c_disk + run_start_off;
                            } else {
                                /* No cabe sin cruzar limite de cluster: anotar cola 0x00 para rellenar con 0x05
                                 * antes de continuar en un cluster posterior y evitar truncar el directorio en 0x00. */
                                zero_pads.push_back(TrailingZeroPad{
                                    c_disk + zero_off,
                                    vol.exfat.cluster_size - zero_off
                                });
                            }
                            run = 0;
                            hit_eod_in_cluster = true;
                            break;
                        } else if ((type & 0x80u) == 0) {
                            if (run == 0) run_start_off = off + p;
                            run++;
                            if (run >= needed_slots) {
                                found_disk_off = c_disk + run_start_off;
                                break;
                            }
                        } else {
                            run = 0;
                        }
                    }
                    if (found_disk_off != UINT64_MAX) break;
                }
            }

            /* Si el directorio esta lleno, asignar un nuevo cluster y encadenarlo */
            if (found_disk_off == UINT64_MAX) {
                /* Si el directorio padre tenia no_fat_chain, materializar su cadena FAT antes de crecer */
                if (parent_no_fat && d_clus.size() > 0) {
                    for (size_t i = 0; i + 1 < d_clus.size(); i++) {
                        if (!ExFatWriteFatEntryLocked(vol, d_clus[i], d_clus[i + 1])) return false;
                    }
                }
                std::vector<u32> new_c;
                if (!ExFatAllocClustersLocked(vol, 1, d_clus.back(), new_c) || new_c.empty()) return false;
                if (!ExFatZeroClusterLocked(vol, new_c[0])) {
                    ExFatWriteFatEntryLocked(vol, d_clus.back(), 0xFFFFFFFFu);
                    ExFatFreeClusterChainLocked(vol, new_c[0], vol.exfat.cluster_size, false);
                    return false;
                }
                if (parent_entry_disk != UINT64_MAX && parent_sec_count >= 2) {
                    if (!ExFatUpdateEntryMetaLocked(vol, parent_entry_disk, parent_sec_count,
                                                    parent_cluster, dir_total_bytes + vol.exfat.cluster_size, false)) {
                        ExFatWriteFatEntryLocked(vol, d_clus.back(), 0xFFFFFFFFu);
                        ExFatFreeClusterChainLocked(vol, new_c[0], vol.exfat.cluster_size, false);
                        return false;
                    }
                }
                found_disk_off = ExFatClusterDiskOffset(vol, new_c[0]);
            }

            if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                      found_disk_off, set_buf.data(), total_bytes)) {
                return false;
            }

            /* Reemplazar cualquier marcador 0x00 (End-of-Directory) que haya quedado en clusters
             * anteriores por entradas borradas validas (0x05) para que lectores exFAT continuen
             * hacia el nuevo cluster sin detenerse prematuramente. */
            for (const auto &pad : zero_pads) {
                u64 rem = pad.byte_len;
                u64 cur = pad.disk_off;
                while (rem > 0) {
                    const size_t chunk = static_cast<size_t>(std::min<u64>(rem, cbuf.size()));
                    std::memset(cbuf.data(), 0, chunk);
                    for (size_t k = 0; k + 32 <= chunk; k += 32) {
                        cbuf[k] = 0x05u; /* File Directory Entry borrada (InUse=0, TypeCode=5) */
                    }
                    if (!DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                              cur, cbuf.data(), chunk)) {
                        return false;
                    }
                    cur += chunk;
                    rem -= chunk;
                }
            }

            if (out_entry_disk) *out_entry_disk = found_disk_off;
            if (out_sec_count)  *out_sec_count  = sec_count;
            return true;
        }

        bool ExFatDeleteEntryByDetailLocked(UsbVolume &vol, const ExFatEntryDetail &det, bool free_clusters) {
            if (det.entry_disk_offset == UINT64_MAX || det.sec_count < 2 || det.sec_count > 32) return false;
            if (free_clusters && det.item.first_cluster >= 2) {
                ExFatFreeClusterChainLocked(vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain);
            }
            const size_t total_bytes = static_cast<size_t>(1 + det.sec_count) * 32u;
            std::vector<u8> raw(total_bytes);

            const bool crosses_cluster = (vol.exfat.cluster_size > 0) &&
                ((det.entry_log_off % vol.exfat.cluster_size) + total_bytes > vol.exfat.cluster_size);
            if (crosses_cluster && det.parent_cluster >= 2) {
                std::vector<u32> d_clus;
                std::vector<FileExtent> d_ext;
                u64 dir_total = 0;
                if (!ExFatGetDirChainLocked(vol, det.parent_cluster, det.parent_size, det.parent_no_fat, d_clus, d_ext, dir_total)) {
                    return false;
                }
                size_t got = 0;
                if (!ReadFromExtentsLocked(vol, d_ext, dir_total, det.entry_log_off, raw.data(), total_bytes, std::addressof(got)) ||
                    got != total_bytes) {
                    return false;
                }
                for (size_t i = 0; i < total_bytes; i += 32) {
                    raw[i] &= 0x7Fu; /* Limpiar bit 7 (InUse = 0) segun especificacion exFAT */
                }
                return WriteToExtentsLocked(vol, d_ext, det.entry_log_off, raw.data(), total_bytes);
            }

            if (!DiskReadBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                     det.entry_disk_offset, raw.data(), total_bytes)) {
                return false;
            }
            for (size_t i = 0; i < total_bytes; i += 32) {
                raw[i] &= 0x7Fu; /* Limpiar bit 7 (InUse = 0) segun especificacion exFAT */
            }
            return DiskWriteBytesLocked(vol.dev_index, vol.lun, vol.generation, vol.block_size, vol.block_count,
                                        det.entry_disk_offset, raw.data(), total_bytes);
        }

        class VgcUsbFile final : public ams::fs::fsa::IFile {
            private:
                int                     m_vol_idx;
                u32                     m_vol_gen;
                bool                    m_can_write;
                bool                    m_dirty_meta;
                bool                    m_is_xci;
                bool                    m_xci_state_dirty;
                bool                    m_is_resident;
                u64                     m_entry_disk_off;
                u8                      m_sec_count;
                u32                     m_first_cluster;
                bool                    m_no_fat_chain;
                u64                     m_file_size;
                std::vector<u32>        m_clusters;
                std::vector<FileExtent> m_extents;
                std::vector<u8>         m_resident_data;
                std::string             m_overlay_rel_path;
                u32                     m_reopen_failed_gen;

                bool TryReopenOverlayFileUnlocked(std::unique_lock<os::SdkMutex> &lk) {
                    if (m_can_write || m_overlay_rel_path.empty()) return false;
                    if (!g_usb_service_ready) return false;
                    if (m_reopen_failed_gen != 0 && m_reopen_failed_gen == g_state_generation) {
                        return false;
                    }

                    auto try_reopen_locked = [&]() -> bool {
                        /* Intentar primero en el mismo indice de volumen, luego en cualquier volumen utilizable */
                        auto try_vol = [&](int vi) -> bool {
                            if (vi < 0 || vi >= static_cast<int>(MaxUsbVolumes)) return false;
                            const UsbVolume &v = g_volumes[vi];
                            if (!v.active || !v.usable) return false;
                            UsbOpenFile reopened{};
                            if (!OpenUsbFileInVolumeLocked(vi, m_overlay_rel_path.c_str(), std::addressof(reopened))) {
                                return false;
                            }
                            m_vol_idx           = reopened.volume_index;
                            m_vol_gen           = reopened.volume_generation;
                            m_file_size         = reopened.file_size;
                            m_is_resident       = reopened.is_resident;
                            m_extents           = std::move(reopened.extents);
                            m_resident_data     = std::move(reopened.resident_data);
                            m_reopen_failed_gen = 0;
                            VgcLog("[mitm][USB][OVERLAY] Handle reabierto tras reconexion/Sleep: '/%s' (usb%d gen=%u sz=%llu)",
                                   m_overlay_rel_path.c_str(), m_vol_idx, m_vol_gen, static_cast<unsigned long long>(m_file_size));
                            return true;
                        };
                        if (try_vol(m_vol_idx)) return true;
                        for (int vi = 0; vi < static_cast<int>(MaxUsbVolumes); vi++) {
                            if (vi == m_vol_idx) continue;
                            if (try_vol(vi)) return true;
                        }
                        return false;
                    };

                    if (try_reopen_locked()) return true;

                    /* Ventana breve (hasta 2.5 s) liberando el mutex para permitir re-enumeracion tras Sleep/Wake */
                    for (int attempt = 0; attempt < 25; attempt++) {
                        lk.unlock();
                        os::SleepThread(TimeSpan::FromMilliSeconds(100));
                        lk.lock();
                        if (g_has_usable_usb.load(std::memory_order_acquire) && try_reopen_locked()) {
                            return true;
                        }
                    }

                    m_reopen_failed_gen = (g_state_generation != 0) ? g_state_generation : 1u;
                    return false;
                }

                bool LoadClustersIfNeededLocked(const UsbVolume &vol) {
                    if (!m_clusters.empty() || m_first_cluster < 2) return true;
                    const ExFatMount &ex = vol.exfat;
                    if (m_no_fat_chain) {
                        const u64 n = (m_file_size + ex.cluster_size - 1) / ex.cluster_size;
                        for (u64 i = 0; i < n && (m_first_cluster + i) < ex.cluster_count + 2; i++) {
                            m_clusters.push_back(static_cast<u32>(m_first_cluster + i));
                        }
                    } else {
                        u32 cur = m_first_cluster;
                        for (u32 g = 0; g < ex.cluster_count && cur >= 2 && cur < ex.cluster_count + 2; g++) {
                            m_clusters.push_back(cur);
                            u32 next = 0;
                            if (!ExFatReadFatEntryLocked(vol, cur, std::addressof(next))) break;
                            if (next == cur || next < 2 || next >= ex.cluster_count + 2) break;
                            cur = next;
                        }
                    }
                    return true;
                }

                bool EnsureCapacityLocked(UsbVolume &vol, u64 needed_size) {
                    const ExFatMount &ex = vol.exfat;
                    const u64 need_clus = (needed_size + ex.cluster_size - 1) / ex.cluster_size;
                    LoadClustersIfNeededLocked(vol);
                    if (m_clusters.size() >= need_clus) return true;

                    /* Si tenia no_fat_chain y ya tiene clusters, materializar FAT antes de encadenar mas */
                    if (m_no_fat_chain && !m_clusters.empty()) {
                        for (size_t i = 0; i + 1 < m_clusters.size(); i++) {
                            if (!ExFatWriteFatEntryLocked(vol, m_clusters[i], m_clusters[i + 1])) return false;
                        }
                        m_no_fat_chain = false;
                    }

                    const u32 add_cnt = static_cast<u32>(need_clus - m_clusters.size());
                    const u32 prev_tail = m_clusters.empty() ? 0u : m_clusters.back();
                    std::vector<u32> added;
                    if (!ExFatAllocClustersLocked(vol, add_cnt, prev_tail, added)) return false;

                    if (m_clusters.empty() && !added.empty()) {
                        m_first_cluster = added[0];
                        m_no_fat_chain  = false;
                    }
                    for (u32 c : added) {
                        m_clusters.push_back(c);
                        AppendExtentCoalesced(m_extents, ExFatClusterDiskOffset(vol, c), ex.cluster_size);
                    }
                    m_dirty_meta = true;
                    return true;
                }

                void FlushMetaLocked(UsbVolume &vol) {
                    if (!m_dirty_meta || !m_can_write) return;
                    if (vol.active && vol.usable && vol.generation == m_vol_gen && vol.fs_type == UsbFsType_ExFat) {
                        ExFatUpdateEntryMetaLocked(vol, m_entry_disk_off, m_sec_count, m_first_cluster, m_file_size, m_no_fat_chain);
                        InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                        if (m_is_xci) {
                            m_xci_state_dirty = true;
                        }
                    }
                    m_dirty_meta = false;
                }

            public:
                VgcUsbFile(int vol_idx, u32 vol_gen, bool can_write, u64 entry_disk_off, u8 sec_count,
                           u32 first_cluster, bool no_fat_chain, u64 file_size, std::vector<FileExtent> &&extents,
                           bool is_resident = false, std::vector<u8> &&resident_data = {},
                           const char *overlay_rel_path = nullptr, bool is_xci = false)
                    : m_vol_idx(vol_idx), m_vol_gen(vol_gen), m_can_write(can_write), m_dirty_meta(false),
                      m_is_xci(is_xci), m_xci_state_dirty(false),
                      m_is_resident(is_resident), m_entry_disk_off(entry_disk_off), m_sec_count(sec_count),
                      m_first_cluster(first_cluster), m_no_fat_chain(no_fat_chain),
                      m_file_size(file_size), m_extents(std::move(extents)),
                      m_resident_data(std::move(resident_data)),
                      m_overlay_rel_path(overlay_rel_path ? overlay_rel_path : ""),
                      m_reopen_failed_gen(0) {}

                virtual ~VgcUsbFile() override {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        if (m_vol_idx >= 0 && m_vol_idx < static_cast<int>(MaxUsbVolumes)) {
                            UsbVolume &vol = g_volumes[m_vol_idx];
                            if (m_dirty_meta) {
                                FlushMetaLocked(vol);
                            }
                            if (m_xci_state_dirty && m_file_size >= 0x10000 &&
                                vol.active && vol.usable && vol.generation == m_vol_gen) {
                                if (vol.dev_index >= 0 && vol.dev_index < static_cast<int>(MaxUsbDevices)) {
                                    ScsiSyncCache(g_devices[vol.dev_index], vol.lun);
                                }
                                m_xci_state_dirty = false;
                                pub = BuildUsbStateSnapshotsLocked();
                            }
                        }
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                }

                virtual ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return ams::sf::cmif::InvalidDomainObjectId;
                }

            protected:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &option) override {
                    AMS_UNUSED(option);
                    R_UNLESS(out != nullptr && offset >= 0, ams::fs::ResultInvalidArgument());
                    if (size == 0 || static_cast<u64>(offset) >= m_file_size) {
                        *out = 0;
                        R_SUCCEED();
                    }
                    if (m_is_resident) {
                        const u64 off = static_cast<u64>(offset);
                        const size_t avail = (off < m_resident_data.size()) ? (m_resident_data.size() - static_cast<size_t>(off)) : 0;
                        const size_t to_copy = std::min<size_t>(size, avail);
                        if (to_copy > 0) {
                            std::memcpy(buffer, m_resident_data.data() + off, to_copy);
                        }
                        *out = to_copy;
                        R_SUCCEED();
                    }
                    std::unique_lock<os::SdkMutex> lk(g_usb_lock);
                    auto is_vol_valid = [&]() -> bool {
                        if (m_vol_idx < 0 || m_vol_idx >= static_cast<int>(MaxUsbVolumes)) return false;
                        const UsbVolume &v = g_volumes[m_vol_idx];
                        return v.active && v.usable && v.generation == m_vol_gen;
                    };
                    if (!is_vol_valid()) {
                        R_UNLESS(TryReopenOverlayFileUnlocked(lk), ams::fs::ResultTargetNotFound());
                        if (static_cast<u64>(offset) >= m_file_size) {
                            *out = 0;
                            R_SUCCEED();
                        }
                        if (m_is_resident) {
                            const u64 off = static_cast<u64>(offset);
                            const size_t avail = (off < m_resident_data.size()) ? (m_resident_data.size() - static_cast<size_t>(off)) : 0;
                            const size_t to_copy = std::min<size_t>(size, avail);
                            if (to_copy > 0) {
                                std::memcpy(buffer, m_resident_data.data() + off, to_copy);
                            }
                            *out = to_copy;
                            R_SUCCEED();
                        }
                    }
                    const UsbVolume &vol = g_volumes[m_vol_idx];
                    size_t got = 0;
                    if (!ReadFromExtentsLocked(vol, m_extents, m_file_size, static_cast<u64>(offset), buffer, size, std::addressof(got))) {
                        /* Si la lectura fallo por reinicio SCSI tras Sleep/Wake, reintentar una vez tras reapertura */
                        if (TryReopenOverlayFileUnlocked(lk)) {
                            const UsbVolume &vol2 = g_volumes[m_vol_idx];
                            R_UNLESS(ReadFromExtentsLocked(vol2, m_extents, m_file_size, static_cast<u64>(offset), buffer, size, std::addressof(got)),
                                     ams::fs::ResultTargetNotFound());
                        } else {
                            R_THROW(ams::fs::ResultTargetNotFound());
                        }
                    }
                    *out = got;
                    R_SUCCEED();
                }

                virtual Result DoGetSize(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    *out = static_cast<s64>(m_file_size);
                    R_SUCCEED();
                }

                virtual Result DoFlush() override {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        R_UNLESS(m_vol_idx >= 0 && m_vol_idx < static_cast<int>(MaxUsbVolumes), ams::fs::ResultTargetNotFound());
                        UsbVolume &vol = g_volumes[m_vol_idx];
                        R_UNLESS(vol.active && vol.usable && vol.generation == m_vol_gen, ams::fs::ResultTargetNotFound());
                        FlushMetaLocked(vol);
                        if (vol.dev_index >= 0 && vol.dev_index < static_cast<int>(MaxUsbDevices)) {
                            ScsiSyncCache(g_devices[vol.dev_index], vol.lun);
                        }
                        if (m_xci_state_dirty && m_file_size >= 0x10000) {
                            m_xci_state_dirty = false;
                            pub = BuildUsbStateSnapshotsLocked();
                        }
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                    R_SUCCEED();
                }

                virtual Result DoWrite(s64 offset, const void *buffer, size_t size, const ams::fs::WriteOption &option) override {
                    R_UNLESS(m_can_write, ams::fs::ResultUnsupportedOperation());
                    R_UNLESS(offset >= 0, ams::fs::ResultInvalidArgument());
                    if (size == 0) R_SUCCEED();

                    std::scoped_lock lk(g_usb_lock);
                    R_UNLESS(m_vol_idx >= 0 && m_vol_idx < static_cast<int>(MaxUsbVolumes), ams::fs::ResultTargetNotFound());
                    UsbVolume &vol = g_volumes[m_vol_idx];
                    R_UNLESS(vol.active && vol.usable && vol.generation == m_vol_gen && vol.fs_type == UsbFsType_ExFat,
                             ams::fs::ResultTargetNotFound());

                    const u64 end_off = static_cast<u64>(offset) + static_cast<u64>(size);
                    if (!EnsureCapacityLocked(vol, end_off)) {
                        return ams::fs::ResultNotEnoughFreeSpace();
                    }
                    if (!WriteToExtentsLocked(vol, m_extents, static_cast<u64>(offset), buffer, size)) {
                        return ams::fs::ResultTargetNotFound();
                    }
                    if (end_off > m_file_size) {
                        m_file_size  = end_off;
                        m_dirty_meta = true;
                    }
                    if (option.HasFlushFlag()) {
                        FlushMetaLocked(vol);
                    }
                    R_SUCCEED();
                }

                virtual Result DoSetSize(s64 size) override {
                    R_UNLESS(m_can_write, ams::fs::ResultUnsupportedOperation());
                    R_UNLESS(size >= 0, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    R_UNLESS(m_vol_idx >= 0 && m_vol_idx < static_cast<int>(MaxUsbVolumes), ams::fs::ResultTargetNotFound());
                    UsbVolume &vol = g_volumes[m_vol_idx];
                    R_UNLESS(vol.active && vol.usable && vol.generation == m_vol_gen && vol.fs_type == UsbFsType_ExFat,
                             ams::fs::ResultTargetNotFound());

                    const u64 new_sz = static_cast<u64>(size);
                    if (new_sz > m_file_size) {
                        if (!EnsureCapacityLocked(vol, new_sz)) return ams::fs::ResultNotEnoughFreeSpace();
                    } else if (new_sz == 0 && m_first_cluster >= 2) {
                        ExFatFreeClusterChainLocked(vol, m_first_cluster, m_file_size, m_no_fat_chain);
                        m_first_cluster = 0;
                        m_no_fat_chain  = false;
                        m_clusters.clear();
                        m_extents.clear();
                    }
                    m_file_size  = new_sz;
                    m_dirty_meta = true;
                    FlushMetaLocked(vol);
                    R_SUCCEED();
                }

                virtual Result DoOperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    AMS_UNUSED(offset, size, src, src_size);
                    if (op_id == ams::fs::OperationId::Invalidate) R_SUCCEED();
                    if (op_id == ams::fs::OperationId::QueryRange) {
                        if (dst != nullptr && dst_size > 0) std::memset(dst, 0, dst_size);
                        R_SUCCEED();
                    }
                    return ams::fs::ResultUnsupportedOperation();
                }
        };

        class VgcUsbDirectory final : public ams::fs::fsa::IDirectory {
            private:
                std::vector<DirItem> m_items;
                size_t               m_index;
            public:
                explicit VgcUsbDirectory(std::vector<DirItem> &&items) : m_items(std::move(items)), m_index(0) {}
                virtual ams::sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return ams::sf::cmif::InvalidDomainObjectId;
                }
            protected:
                virtual Result DoRead(s64 *out_count, ams::fs::DirectoryEntry *out_entries, s64 max_entries) override {
                    R_UNLESS(out_count != nullptr && max_entries >= 0, ams::fs::ResultInvalidArgument());
                    s64 n = 0;
                    while (n < max_entries && m_index < m_items.size()) {
                        const auto &it = m_items[m_index++];
                        auto &de = out_entries[n++];
                        std::memset(std::addressof(de), 0, sizeof(de));
                        std::strncpy(de.name, it.name, sizeof(de.name) - 1);
                        de.type      = it.is_dir ? ams::fs::DirectoryEntryType_Directory : ams::fs::DirectoryEntryType_File;
                        de.file_size = it.is_dir ? 0 : static_cast<s64>(it.size);
                    }
                    *out_count = n;
                    R_SUCCEED();
                }
                virtual Result DoGetEntryCount(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    *out = static_cast<s64>(m_items.size() - m_index);
                    R_SUCCEED();
                }
        };

        class VgcUsbFileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                int m_vol_idx;
                u32 m_vol_gen;

                UsbVolume *GetVolLocked() const {
                    if (m_vol_idx < 0 || m_vol_idx >= static_cast<int>(MaxUsbVolumes)) return nullptr;
                    UsbVolume &v = g_volumes[m_vol_idx];
                    if (!v.active || !v.usable || v.generation != m_vol_gen) return nullptr;
                    return std::addressof(v);
                }

            public:
                VgcUsbFileSystem(int vol_idx, u32 vol_gen) : m_vol_idx(vol_idx), m_vol_gen(vol_gen) {}

            protected:
                virtual Result DoCreateFile(const ams::fs::Path &path, s64 size, int flags) override {
                    AMS_UNUSED(flags);
                    R_UNLESS(size >= 0, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                    u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false; u64 p_disk = UINT64_MAX; u8 p_sec = 0;
                    char leaf[256] = {};
                    R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                             std::addressof(p_nf), std::addressof(p_disk), std::addressof(p_sec),
                                                             leaf, sizeof(leaf)),
                             ams::fs::ResultPathNotFound());

                    if (ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, nullptr)) {
                        return ams::fs::ResultPathAlreadyExists();
                    }

                    u32 first_clu = 0;
                    if (size > 0) {
                        const u32 clu_cnt = static_cast<u32>((static_cast<u64>(size) + vol->exfat.cluster_size - 1) / vol->exfat.cluster_size);
                        std::vector<u32> alloc;
                        R_UNLESS(ExFatAllocClustersLocked(*vol, clu_cnt, 0, alloc) && !alloc.empty(), ams::fs::ResultNotEnoughFreeSpace());
                        first_clu = alloc[0];
                    }

                    if (!ExFatCreateEntrySetLocked(*vol, p_clu, p_sz, p_nf, p_disk, p_sec, leaf, false, first_clu, static_cast<u64>(size), false, nullptr, nullptr)) {
                        if (first_clu >= 2) ExFatFreeClusterChainLocked(*vol, first_clu, static_cast<u64>(size), false);
                        VgcLog("[mitm][USB][RW][ERR] DoCreateFile fallo al crear entrada: 'usb%d:%s'", m_vol_idx, path.GetString());
                        return ams::fs::ResultTargetNotFound();
                    }
                    InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                    R_SUCCEED();
                }

                virtual Result DoDeleteFile(const ams::fs::Path &path) override {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        UsbVolume *vol = GetVolLocked();
                        R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                        R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                        u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                        char leaf[256] = {};
                        R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                                 std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                                 ams::fs::ResultPathNotFound());

                        ExFatEntryDetail det{};
                        R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                        R_UNLESS(!det.item.is_dir, ams::fs::ResultPathNotFound());

                        R_UNLESS(ExFatDeleteEntryByDetailLocked(*vol, det, true), ams::fs::ResultTargetNotFound());
                        if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                            ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                        }
                        InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                        if (EndsWithXci(leaf)) {
                            pub = BuildUsbStateSnapshotsLocked();
                        }
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                    VgcLog("[mitm][USB][RW] Archivo eliminado: 'usb%d:%s'", m_vol_idx, path.GetString());
                    R_SUCCEED();
                }

                virtual Result DoCreateDirectory(const ams::fs::Path &path) override {
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                    u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false; u64 p_disk = UINT64_MAX; u8 p_sec = 0;
                    char leaf[256] = {};
                    R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                             std::addressof(p_nf), std::addressof(p_disk), std::addressof(p_sec),
                                                             leaf, sizeof(leaf)),
                             ams::fs::ResultPathNotFound());

                    if (ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, nullptr)) {
                        return ams::fs::ResultPathAlreadyExists();
                    }

                    std::vector<u32> alloc;
                    R_UNLESS(ExFatAllocClustersLocked(*vol, 1, 0, alloc) && !alloc.empty(), ams::fs::ResultNotEnoughFreeSpace());
                    if (!ExFatZeroClusterLocked(*vol, alloc[0]) ||
                        !ExFatCreateEntrySetLocked(*vol, p_clu, p_sz, p_nf, p_disk, p_sec, leaf, true, alloc[0], vol->exfat.cluster_size, false, nullptr, nullptr)) {
                        ExFatFreeClusterChainLocked(*vol, alloc[0], vol->exfat.cluster_size, false);
                        return ams::fs::ResultTargetNotFound();
                    }
                    InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                    /* Si se creo una carpeta en raiz (ej. /switch), exponerla de inmediato al overlay */
                    if (p_clu == vol->exfat.root_dir_cluster && !IsReservedUsbRootDirName(leaf)) {
                        std::scoped_lock elk(g_exposed_dirs_lock);
                        bool exists = false;
                        for (const auto &r : g_exposed_root_dirs) {
                            if (StrCaseEq(r.c_str(), leaf)) { exists = true; break; }
                        }
                        if (!exists && g_exposed_root_dirs.size() < 64) {
                            g_exposed_root_dirs.emplace_back(leaf);
                        }
                        g_has_exposed_usb_dirs.store(!g_exposed_root_dirs.empty(), std::memory_order_release);
                    }
                    R_SUCCEED();
                }

                bool ExFatDeleteSubtreeLocked(UsbVolume &vol, u32 dir_cluster, u64 dir_size, bool no_fat_chain, int depth) {
                    if (depth > 20) return false;
                    std::vector<DirItem> items;
                    if (!ExFatListDirLocked(vol, dir_cluster, dir_size, no_fat_chain, items)) {
                        return false;
                    }
                    for (const auto &it : items) {
                        if (it.name[0] == '\0' || std::strcmp(it.name, ".") == 0 || std::strcmp(it.name, "..") == 0) continue;
                        ExFatEntryDetail det{};
                        if (!ExFatFindInDirLocked(vol, dir_cluster, dir_size, no_fat_chain, it.name, std::addressof(det))) {
                            continue;
                        }
                        if (det.item.is_dir) {
                            if (!ExFatDeleteSubtreeLocked(vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain, depth + 1)) {
                                return false;
                            }
                        }
                        if (!ExFatDeleteEntryByDetailLocked(vol, det, true)) {
                            return false;
                        }
                    }
                    return true;
                }

                virtual Result DoDeleteDirectory(const ams::fs::Path &path) override {
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                    u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                    char leaf[256] = {};
                    R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                             std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                             ams::fs::ResultPathNotFound());

                    ExFatEntryDetail det{};
                    R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                    R_UNLESS(det.item.is_dir, ams::fs::ResultPathNotFound());

                    std::vector<DirItem> children;
                    if (ExFatListDirLocked(*vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain, children) && !children.empty()) {
                        return ams::fs::ResultDirectoryNotEmpty();
                    }

                    R_UNLESS(ExFatDeleteEntryByDetailLocked(*vol, det, true), ams::fs::ResultTargetNotFound());
                    if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                        ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                    }
                    InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                    VgcLog("[mitm][USB][RW] Carpeta eliminada: 'usb%d:%s'", m_vol_idx, path.GetString());
                    R_SUCCEED();
                }

                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &path) override {
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                    u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                    char leaf[256] = {};
                    R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                             std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                             ams::fs::ResultPathNotFound());

                    ExFatEntryDetail det{};
                    R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                    R_UNLESS(det.item.is_dir, ams::fs::ResultPathNotFound());

                    R_UNLESS(ExFatDeleteSubtreeLocked(*vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain, 0),
                             ams::fs::ResultTargetNotFound());
                    R_UNLESS(ExFatDeleteEntryByDetailLocked(*vol, det, true), ams::fs::ResultTargetNotFound());
                    if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                        ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                    }
                    InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                    VgcLog("[mitm][USB][RW] Carpeta eliminada recursivamente: 'usb%d:%s'", m_vol_idx, path.GetString());
                    R_SUCCEED();
                }

                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &path) override {
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                    u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                    char leaf[256] = {};
                    R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                             std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                             ams::fs::ResultPathNotFound());

                    ExFatEntryDetail det{};
                    R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                    R_UNLESS(det.item.is_dir, ams::fs::ResultPathNotFound());

                    R_UNLESS(ExFatDeleteSubtreeLocked(*vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain, 0),
                             ams::fs::ResultTargetNotFound());
                    if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                        ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                    }
                    InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                    R_SUCCEED();
                }

                virtual Result DoRenameFile(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        UsbVolume *vol = GetVolLocked();
                        R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                        R_UNLESS(vol->fs_type == UsbFsType_ExFat, ams::fs::ResultUnsupportedOperation());

                        u32 sp_clu = 0; u64 sp_sz = 0; bool sp_nf = false;
                        char src_leaf[256] = {};
                        R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, old_path.GetString(), std::addressof(sp_clu), std::addressof(sp_sz),
                                                                 std::addressof(sp_nf), nullptr, nullptr, src_leaf, sizeof(src_leaf)),
                                 ams::fs::ResultPathNotFound());

                        ExFatEntryDetail src_det{};
                        R_UNLESS(ExFatFindInDirLocked(*vol, sp_clu, sp_sz, sp_nf, src_leaf, std::addressof(src_det)), ams::fs::ResultPathNotFound());
                        R_UNLESS(!src_det.item.is_dir, ams::fs::ResultPathNotFound());

                        u32 dp_clu = 0; u64 dp_sz = 0; bool dp_nf = false; u64 dp_disk = UINT64_MAX; u8 dp_sec = 0;
                        char dst_leaf[256] = {};
                        R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, new_path.GetString(), std::addressof(dp_clu), std::addressof(dp_sz),
                                                                 std::addressof(dp_nf), std::addressof(dp_disk), std::addressof(dp_sec),
                                                                 dst_leaf, sizeof(dst_leaf)),
                                 ams::fs::ResultPathNotFound());

                        if (ExFatFindInDirLocked(*vol, dp_clu, dp_sz, dp_nf, dst_leaf, nullptr)) {
                            return ams::fs::ResultPathAlreadyExists();
                        }

                        /* Crear nueva entrada apuntando exactamente a la misma cadena de clusters y luego marcar origen como borrado */
                        R_UNLESS(ExFatCreateEntrySetLocked(*vol, dp_clu, dp_sz, dp_nf, dp_disk, dp_sec, dst_leaf, false,
                                                           src_det.item.first_cluster, src_det.item.size, src_det.item.no_fat_chain,
                                                           nullptr, nullptr),
                                 ams::fs::ResultTargetNotFound());

                        R_UNLESS(ExFatDeleteEntryByDetailLocked(*vol, src_det, false), ams::fs::ResultTargetNotFound());
                        if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                            ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                        }
                        InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                        if (EndsWithXci(dst_leaf) || EndsWithXci(src_leaf)) {
                            pub = BuildUsbStateSnapshotsLocked();
                        }
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                    VgcLog("[mitm][USB][RW] Archivo renombrado: 'usb%d:%s' -> 'usb%d:%s'", m_vol_idx, old_path.GetString(), m_vol_idx, new_path.GetString());
                    R_SUCCEED();
                }

                virtual Result DoRenameDirectory(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    AMS_UNUSED(old_path, new_path);
                    return ams::fs::ResultUnsupportedOperation();
                }

                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());

                    const char *rel = path.GetString();
                    while (*rel == '/') rel++;
                    if (*rel == '\0') {
                        *out = ams::fs::DirectoryEntryType_Directory;
                        R_SUCCEED();
                    }

                    if (vol->fs_type == UsbFsType_ExFat) {
                        u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                        char leaf[256] = {};
                        R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, rel, std::addressof(p_clu), std::addressof(p_sz),
                                                                 std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                                 ams::fs::ResultPathNotFound());
                        ExFatEntryDetail det{};
                        R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                        *out = det.item.is_dir ? ams::fs::DirectoryEntryType_Directory : ams::fs::DirectoryEntryType_File;
                        R_SUCCEED();
                    }
                    /* NTFS solo lectura (soporte completo de archivos y subdirectorios a cualquier profundidad) */
                    DirItem nt_it{};
                    bool nt_root = false;
                    if (ResolveEntryInVolumeLocked(*vol, m_vol_idx, rel, std::addressof(nt_it), std::addressof(nt_root))) {
                        *out = (nt_root || nt_it.is_dir) ? ams::fs::DirectoryEntryType_Directory : ams::fs::DirectoryEntryType_File;
                        R_SUCCEED();
                    }
                    return ams::fs::ResultPathNotFound();
                }

                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    R_UNLESS(out_file != nullptr, ams::fs::ResultInvalidArgument());
                    const bool want_write = (mode & (ams::fs::OpenMode_Write | ams::fs::OpenMode_AllowAppend)) != 0;

                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());

                    if (vol->fs_type == UsbFsType_ExFat) {
                        u32 p_clu = 0; u64 p_sz = 0; bool p_nf = false;
                        char leaf[256] = {};
                        R_UNLESS(ExFatResolveParentAndLeafLocked(*vol, path.GetString(), std::addressof(p_clu), std::addressof(p_sz),
                                                                 std::addressof(p_nf), nullptr, nullptr, leaf, sizeof(leaf)),
                                 ams::fs::ResultPathNotFound());
                        ExFatEntryDetail det{};
                        R_UNLESS(ExFatFindInDirLocked(*vol, p_clu, p_sz, p_nf, leaf, std::addressof(det)), ams::fs::ResultPathNotFound());
                        R_UNLESS(!det.item.is_dir, ams::fs::ResultPathNotFound());

                        std::vector<FileExtent> extents;
                        if (det.item.size > 0 && det.item.first_cluster >= 2) {
                            R_UNLESS(ExFatBuildExtentsLocked(*vol, det.item.first_cluster, det.item.size, det.item.no_fat_chain, extents),
                                     ams::fs::ResultTargetNotFound());
                        }
                        auto f = std::make_unique<VgcUsbFile>(m_vol_idx, m_vol_gen, want_write,
                                                              det.entry_disk_offset, det.sec_count,
                                                              det.item.first_cluster, det.item.no_fat_chain,
                                                              det.item.size, std::move(extents),
                                                              false, std::vector<u8>{}, nullptr, EndsWithXci(leaf));
                        R_UNLESS(f != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                        *out_file = std::move(f);
                        R_SUCCEED();
                    }

                    /* NTFS: solo lectura (incluye archivos residentes pequenos y subdirectorios) */
                    R_UNLESS(!want_write, ams::fs::ResultUnsupportedOperation());
                    const char *rel = path.GetString();
                    while (*rel == '/') rel++;
                    UsbOpenFile opened{};
                    R_UNLESS(OpenUsbFileInVolumeLocked(m_vol_idx, rel, std::addressof(opened)), ams::fs::ResultPathNotFound());
                    auto f = std::make_unique<VgcUsbFile>(m_vol_idx, m_vol_gen, false, UINT64_MAX, 0,
                                                          0, false, opened.file_size, std::move(opened.extents),
                                                          opened.is_resident, std::move(opened.resident_data));
                    R_UNLESS(f != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    *out_file = std::move(f);
                    R_SUCCEED();
                }

                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *out_dir, const ams::fs::Path &path, ams::fs::OpenDirectoryMode mode) override {
                    R_UNLESS(out_dir != nullptr, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());

                    const char *rel = path.GetString();
                    while (*rel == '/') rel++;

                    DirItem dir_it{};
                    bool is_root = false;
                    R_UNLESS(ResolveEntryInVolumeLocked(*vol, m_vol_idx, rel, std::addressof(dir_it), std::addressof(is_root)),
                             ams::fs::ResultPathNotFound());
                    R_UNLESS(is_root || dir_it.is_dir, ams::fs::ResultPathNotFound());

                    std::vector<DirItem> raw_items;
                    if (vol->fs_type == UsbFsType_ExFat) {
                        const u32 dir_clu = is_root ? vol->exfat.root_dir_cluster : dir_it.first_cluster;
                        const u64 dir_sz  = is_root ? 0 : dir_it.size;
                        const bool dir_nf = is_root ? false : dir_it.no_fat_chain;
                        R_UNLESS(ListDirCachedLocked(*vol, m_vol_idx, dir_clu, dir_sz, dir_nf, raw_items), ams::fs::ResultTargetNotFound());
                    } else {
                        const u64 dir_mft = is_root ? 5ULL : dir_it.mft_index;
                        R_UNLESS(ListDirCachedLocked(*vol, m_vol_idx, dir_mft, 0, false, raw_items), ams::fs::ResultTargetNotFound());
                    }

                    std::vector<DirItem> filtered;
                    filtered.reserve(raw_items.size());
                    for (auto &it : raw_items) {
                        if (it.is_dir && (mode & ams::fs::OpenDirectoryMode_Directory) == 0) continue;
                        if (!it.is_dir && (mode & ams::fs::OpenDirectoryMode_File) == 0) continue;
                        filtered.push_back(it);
                    }

                    auto d = std::make_unique<VgcUsbDirectory>(std::move(filtered));
                    R_UNLESS(d != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                    *out_dir = std::move(d);
                    R_SUCCEED();
                }

                virtual Result DoCommit() override {
                    UsbPublishedSnapshots pub;
                    {
                        std::scoped_lock lk(g_usb_lock);
                        UsbVolume *vol = GetVolLocked();
                        if (vol) {
                            if (vol->dev_index >= 0 && vol->dev_index < static_cast<int>(MaxUsbDevices)) {
                                ScsiSyncCache(g_devices[vol->dev_index], vol->lun);
                            }
                            InvalidateOpenFileCacheForVolLocked(m_vol_idx);
                            pub = BuildUsbStateSnapshotsLocked();
                        }
                    }
                    WriteUsbStateSnapshotsToSd(pub);
                    R_SUCCEED();
                }

                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    AMS_UNUSED(path);
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    if (vol->fs_type == UsbFsType_ExFat) {
                        u64 free_b = 0;
                        R_UNLESS(ExFatGetFreeSpaceLocked(*vol, std::addressof(free_b)), ams::fs::ResultTargetNotFound());
                        *out = static_cast<s64>(free_b);
                        R_SUCCEED();
                    }
                    if (vol->fs_type == UsbFsType_Ntfs) {
                        if (vol->space_valid) {
                            *out = static_cast<s64>(vol->free_space_bytes);
                            R_SUCCEED();
                        }
                        u64 free_b = 0;
                        if (NtfsGetFreeSpaceLocked(*vol, std::addressof(free_b))) {
                            *out = static_cast<s64>(free_b);
                            R_SUCCEED();
                        }
                    }
                    *out = 0;
                    R_SUCCEED();
                }

                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    AMS_UNUSED(path);
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    std::scoped_lock lk(g_usb_lock);
                    UsbVolume *vol = GetVolLocked();
                    R_UNLESS(vol != nullptr, ams::fs::ResultTargetNotFound());
                    *out = static_cast<s64>((vol->space_valid && vol->total_space_bytes > 0) ? vol->total_space_bytes : vol->part_size_bytes);
                    R_SUCCEED();
                }
        };

    } /* anonymous namespace */

    void NotifyQlaunchReady() {
        g_qlaunch_ready.store(true);
    }

    void StartUsbWatcher() {
        std::scoped_lock lk(g_usb_lock);
        if (g_usb_watcher_started) return;
        if (R_SUCCEEDED(os::CreateThread(std::addressof(g_usb_thread), UsbWatcherThreadFunc, nullptr,
                                         g_usb_thread_stack, sizeof(g_usb_thread_stack), os::DefaultThreadPriority))) {
            os::SetThreadNamePointer(std::addressof(g_usb_thread), "ams.mitm.vgc_usb");
            os::StartThread(std::addressof(g_usb_thread));
            g_usb_watcher_started = true;
        }
    }

    bool IsUsbPath(const char *path) {
        return ParseUsbPath(path, nullptr, nullptr);
    }

    bool HasUsableVolume() {
        return g_has_usable_usb.load(std::memory_order_acquire);
    }

    bool HasExposedUsbDirs() {
        return g_has_usable_usb.load(std::memory_order_acquire) &&
               g_has_exposed_usb_dirs.load(std::memory_order_acquire);
    }

    bool IsUsbSleepSuspended() {
        return g_usb_sleep_suspended.load(std::memory_order_acquire);
    }

    bool IsUsbReconnecting() {
        return g_usb_sleep_suspended.load(std::memory_order_acquire) ||
               g_usb_drop_grace_active.load(std::memory_order_acquire);
    }

    u32 GetLatestUsbNotifySeq() {
        return g_latest_notify_seq.load(std::memory_order_acquire);
    }

    bool IsUsbReservedRootDir(const char *top_dir_name) {
        return IsReservedUsbRootDirName(top_dir_name);
    }

    bool IsUsbExposedRootDir(const char *top_dir_name) {
        if (!top_dir_name || top_dir_name[0] == '\0') return false;
        if (!g_has_usable_usb.load(std::memory_order_acquire)) return false;
        std::scoped_lock lk(g_exposed_dirs_lock);
        for (const auto &r : g_exposed_root_dirs) {
            if (StrCaseEq(r.c_str(), top_dir_name)) return true;
        }
        return false;
    }

    void GetUsbExposedRootDirs(std::vector<std::string> &out_names) {
        out_names.clear();
        if (!g_has_usable_usb.load(std::memory_order_acquire)) return;
        std::scoped_lock lk(g_exposed_dirs_lock);
        out_names = g_exposed_root_dirs;
    }

    bool IsUsbSwitchExcludedChild(const char *child_name) {
        return IsSwitchExcludedChildName(child_name);
    }

    bool UsbOverlayGetEntryType(const char *sd_path, ams::fs::DirectoryEntryType *out_type) {
        if (!sd_path || !out_type || !g_has_usable_usb.load(std::memory_order_acquire)) return false;
        const char *rel = sd_path;
        while (*rel == '/') rel++;
        if (*rel == '\0') {
            *out_type = ams::fs::DirectoryEntryType_Directory;
            return true;
        }

        std::scoped_lock lk(g_usb_lock);
        for (int vi = 0; vi < static_cast<int>(MaxUsbVolumes); vi++) {
            const UsbVolume &vol = g_volumes[vi];
            if (!vol.active || !vol.usable) continue;
            DirItem it{};
            bool is_root = false;
            if (ResolveEntryInVolumeLocked(vol, vi, rel, std::addressof(it), std::addressof(is_root))) {
                *out_type = (is_root || it.is_dir) ? ams::fs::DirectoryEntryType_Directory : ams::fs::DirectoryEntryType_File;
                return true;
            }
        }
        return false;
    }

    bool UsbOverlayGetFileSize(const char *sd_path, u64 *out_size) {
        if (!sd_path || !out_size || !g_has_usable_usb.load(std::memory_order_acquire)) return false;
        const char *rel = sd_path;
        while (*rel == '/') rel++;
        if (*rel == '\0') return false;

        std::scoped_lock lk(g_usb_lock);
        for (int vi = 0; vi < static_cast<int>(MaxUsbVolumes); vi++) {
            const UsbVolume &vol = g_volumes[vi];
            if (!vol.active || !vol.usable) continue;
            DirItem it{};
            bool is_root = false;
            if (ResolveEntryInVolumeLocked(vol, vi, rel, std::addressof(it), std::addressof(is_root)) && !is_root && !it.is_dir) {
                if (vol.fs_type == UsbFsType_Ntfs && it.size == 0) {
                    u64 real_sz = 0;
                    std::vector<FileExtent> tmp_ext;
                    std::vector<u8> tmp_res;
                    bool is_res = false;
                    if (NtfsCollectAttributeDataLocked(vol, it.mft_index, 0x80u, true,
                                                       std::addressof(real_sz), tmp_ext, std::addressof(tmp_res), std::addressof(is_res))) {
                        *out_size = is_res ? static_cast<u64>(tmp_res.size()) : real_sz;
                        return true;
                    }
                }
                *out_size = it.size;
                return true;
            }
        }
        return false;
    }

    Result UsbOverlayOpenFileReadOnly(const char *sd_path, std::unique_ptr<ams::fs::fsa::IFile> *out_file) {
        R_UNLESS(sd_path != nullptr && out_file != nullptr, ams::fs::ResultInvalidArgument());
        R_UNLESS(g_has_usable_usb.load(std::memory_order_acquire), ams::fs::ResultPathNotFound());
        const char *rel = sd_path;
        while (*rel == '/') rel++;
        R_UNLESS(*rel != '\0', ams::fs::ResultPathNotFound());

        std::scoped_lock lk(g_usb_lock);
        for (int vi = 0; vi < static_cast<int>(MaxUsbVolumes); vi++) {
            const UsbVolume &vol = g_volumes[vi];
            if (!vol.active || !vol.usable) continue;
            UsbOpenFile opened{};
            if (OpenUsbFileInVolumeLocked(vi, rel, std::addressof(opened))) {
                auto f = std::make_unique<VgcUsbFile>(opened.volume_index, opened.volume_generation, false, UINT64_MAX, 0,
                                                      0, false, opened.file_size, std::move(opened.extents),
                                                      opened.is_resident, std::move(opened.resident_data), rel);
                R_UNLESS(f != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
                *out_file = std::move(f);
                R_SUCCEED();
            }
        }
        R_THROW(ams::fs::ResultPathNotFound());
    }

    Result UsbOverlayReadDir(const char *sd_path, ams::fs::OpenDirectoryMode mode, std::vector<ams::fs::DirectoryEntry> &out_entries) {
        out_entries.clear();
        R_UNLESS(sd_path != nullptr, ams::fs::ResultInvalidArgument());
        R_UNLESS(g_has_usable_usb.load(std::memory_order_acquire), ams::fs::ResultPathNotFound());

        const char *rel = sd_path;
        while (*rel == '/') rel++;
        const bool is_switch_root = StrCaseEq(rel, "switch");
        const bool need_size = (mode & ams::fs::OpenDirectoryMode_NotRequireFileSize) == 0;

        std::scoped_lock lk(g_usb_lock);
        bool found_any_dir = false;
        for (int vi = 0; vi < static_cast<int>(MaxUsbVolumes); vi++) {
            const UsbVolume &vol = g_volumes[vi];
            if (!vol.active || !vol.usable) continue;

            DirItem dir_it{};
            bool is_root = false;
            if (!ResolveEntryInVolumeLocked(vol, vi, rel, std::addressof(dir_it), std::addressof(is_root))) {
                continue;
            }
            if (!is_root && !dir_it.is_dir) {
                continue;
            }

            std::vector<DirItem> items;
            bool ok = false;
            if (vol.fs_type == UsbFsType_ExFat) {
                const u32 dir_clu = is_root ? vol.exfat.root_dir_cluster : dir_it.first_cluster;
                const u64 dir_sz  = is_root ? 0 : dir_it.size;
                const bool dir_nf = is_root ? false : dir_it.no_fat_chain;
                ok = ListDirCachedLocked(vol, vi, dir_clu, dir_sz, dir_nf, items);
            } else {
                const u64 dir_mft = is_root ? 5ULL : dir_it.mft_index;
                ok = ListDirCachedLocked(vol, vi, dir_mft, 0, false, items);
            }
            if (!ok) continue;

            found_any_dir = true;
            for (const auto &it : items) {
                if (is_switch_root && IsSwitchExcludedChildName(it.name)) continue;
                if (it.is_dir && (mode & ams::fs::OpenDirectoryMode_Directory) == 0) continue;
                if (!it.is_dir && (mode & ams::fs::OpenDirectoryMode_File) == 0) continue;

                bool dup = false;
                for (const auto &existing : out_entries) {
                    if (StrCaseEq(existing.name, it.name)) { dup = true; break; }
                }
                if (dup) continue;

                u64 fsz = it.is_dir ? 0 : it.size;
                if (!it.is_dir && need_size && vol.fs_type == UsbFsType_Ntfs && fsz == 0) {
                    u64 real_sz = 0;
                    std::vector<FileExtent> tmp_ext;
                    std::vector<u8> tmp_res;
                    bool is_res = false;
                    if (NtfsCollectAttributeDataLocked(vol, it.mft_index, 0x80u, true,
                                                       std::addressof(real_sz), tmp_ext, std::addressof(tmp_res), std::addressof(is_res))) {
                        fsz = is_res ? static_cast<u64>(tmp_res.size()) : real_sz;
                    }
                }

                ams::fs::DirectoryEntry de{};
                std::strncpy(de.name, it.name, sizeof(de.name) - 1);
                de.type      = it.is_dir ? ams::fs::DirectoryEntryType_Directory : ams::fs::DirectoryEntryType_File;
                de.file_size = static_cast<s64>(fsz);
                out_entries.push_back(de);
            }
        }

        R_UNLESS(found_any_dir, ams::fs::ResultPathNotFound());
        R_SUCCEED();
    }

    std::shared_ptr<const UsbOpenFile> OpenUsbFileCached(const char *path) {
        if (!path) return nullptr;
        std::scoped_lock lk(g_usb_lock);
        return OpenUsbFileCachedLocked(path);
    }

    bool OpenUsbFile(const char *path, UsbOpenFile *out_file) {
        if (!path || !out_file) return false;
        auto cached = OpenUsbFileCached(path);
        if (!cached) return false;
        *out_file = *cached;
        return true;
    }

    Result ReadUsbFile(const UsbOpenFile &file, u64 offset, void *dst, size_t size, size_t *out_read) {
        if (size == 0 || offset >= file.file_size) {
            if (out_read) *out_read = 0;
            R_SUCCEED();
        }
        if (file.is_resident) {
            const size_t avail = (offset < file.resident_data.size()) ? (file.resident_data.size() - static_cast<size_t>(offset)) : 0;
            const size_t to_copy = std::min<size_t>(size, avail);
            if (to_copy > 0) {
                std::memcpy(dst, file.resident_data.data() + offset, to_copy);
            }
            if (out_read) *out_read = to_copy;
            R_SUCCEED();
        }
        std::scoped_lock lk(g_usb_lock);
        R_UNLESS(file.volume_index >= 0 && file.volume_index < static_cast<int>(MaxUsbVolumes), ams::fs::ResultTargetNotFound());
        const UsbVolume &vol = g_volumes[file.volume_index];
        R_UNLESS(vol.active && vol.usable && vol.generation == file.volume_generation, ams::fs::ResultTargetNotFound());
        if (!ReadFromExtentsLocked(vol, file.extents, file.file_size, offset, dst, size, out_read)) {
            VgcLog("[mitm][USB][ERR] ReadUsbFile fallo off=0x%llX sz=%zu fsz=0x%llX extents=%zu",
                   static_cast<unsigned long long>(offset), size, static_cast<unsigned long long>(file.file_size), file.extents.size());
            R_THROW(ams::fs::ResultTargetNotFound());
        }
        R_SUCCEED();
    }

    bool ReadUsbPathBytes(const char *path, u64 offset, void *dst, size_t size) {
        if (!path || !dst) return false;
        if (size == 0) return true;
        std::scoped_lock lk(g_usb_lock);

        auto f = OpenUsbFileCachedLocked(path);
        if (!f) return false;

        if (f->is_resident) {
            if (offset > f->resident_data.size() || size > f->resident_data.size() - offset) return false;
            std::memcpy(dst, f->resident_data.data() + offset, size);
            return true;
        }

        const UsbVolume &vol = g_volumes[f->volume_index];
        size_t got = 0;
        if (!ReadFromExtentsLocked(vol, f->extents, f->file_size, offset, dst, size, std::addressof(got))) {
            VgcLog("[mitm][USB][ERR] ReadUsbPathBytes('%s', off=0x%llX, sz=%zu) fallo", path, static_cast<unsigned long long>(offset), size);
            return false;
        }
        return got == size;
    }

    Result OpenUsbFileStorage(const char *path, u64 base_offset, u64 sub_size, std::shared_ptr<ams::fs::IStorage> *out_storage) {
        R_UNLESS(path != nullptr && out_storage != nullptr, ams::fs::ResultInvalidArgument());
        auto opened = OpenUsbFileCached(path);
        R_UNLESS(opened != nullptr, ams::fs::ResultPathNotFound());

        u64 effective_size = (sub_size > 0) ? sub_size : (base_offset <= opened->file_size ? opened->file_size - base_offset : 0);
        auto st = std::make_shared<VgcUsbFileStorage>(std::move(opened), base_offset, effective_size);
        R_UNLESS(st != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        *out_storage = std::move(st);
        R_SUCCEED();
    }

    Result OpenUsbVolumeFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(path != nullptr && out_fs != nullptr, ams::fs::ResultInvalidArgument());
        int vol_idx = -1;
        R_UNLESS(ParseUsbPath(path, std::addressof(vol_idx), nullptr), ams::fs::ResultPathNotFound());

        std::scoped_lock lk(g_usb_lock);
        R_UNLESS(vol_idx >= 0 && vol_idx < static_cast<int>(MaxUsbVolumes), ams::fs::ResultTargetNotFound());
        UsbVolume &vol = g_volumes[vol_idx];
        R_UNLESS(vol.active && vol.usable, ams::fs::ResultTargetNotFound());

        if (vol.fs_type == UsbFsType_ExFat) {
            ExFatEnsureBitmapLoadedLocked(vol);
        }

        auto fs_obj = std::make_shared<VgcUsbFileSystem>(vol_idx, vol.generation);
        R_UNLESS(fs_obj != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        *out_fs = std::move(fs_obj);
        R_SUCCEED();
    }

}
