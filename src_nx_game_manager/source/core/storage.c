#include "storage.h"
#include "logger.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <usbhsfs.h>

#define NXCONV_PROBE_SD_PATH      "sdmc:/atmosphere/vgc_cache/_nxconv_probe.nca"
#define HOMENX_XCI_RESCAN_FLAG    "sdmc:/config/CardsNX/xci_rescan.flag"

/* Optional StratosNX native USB state file (prevents fighting fs.mitm over usb:hs on StratosNX CFW) */
#define STRATOS_USB_STATE_PATH    "sdmc:/atmosphere/vgc_usb_state.bin"
#define STRATOS_USB_STATE_MAGIC   0x55534256u
#define STRATOS_USB_STATE_VERSION 1u
#define STRATOS_USB_MAX_VOLUMES   8
#define STRATOS_USB_MAX_FILES     64

#define STRATOS_FS_EXFAT          1
#define STRATOS_FS_NTFS           2
#define STRATOS_FS_FAT32          3
#define STRATOS_FS_FAT12_16       4

#pragma pack(push, 1)
typedef struct {
    char     mount_name[16];
    char     label[64];
    uint64_t capacity_bytes;
    uint8_t  fs_type;
    uint8_t  usable;
    uint8_t  pad[6];
} StratosUsbVolInfo;

typedef struct {
    char     path[256];
    char     filename[128];
    uint64_t size_bytes;
    uint8_t  fs_type;
    uint8_t  vol_index;
    uint8_t  pad[6];
} StratosUsbFileEntry;

typedef struct {
    uint32_t          magic;
    uint32_t          version;
    uint32_t          generation;
    uint8_t           usb_service_ready;
    uint8_t           device_connected;
    uint8_t           has_fat32_usb;
    uint8_t           has_usable_usb;
    uint32_t          volume_count;
    uint32_t          file_count;
    char              fat32_device_name[64];
    StratosUsbVolInfo volumes[STRATOS_USB_MAX_VOLUMES];
    StratosUsbFileEntry files[STRATOS_USB_MAX_FILES];
} StratosUsbStateFile;
#pragma pack(pop)

#define MAX_HSFS_DEVICES 16

static Mutex           g_lock;
static bool            g_inited               = false;
static bool            g_raw_sd_mounted       = false;
static bool            g_stratos_usb_mode     = false;
static bool            g_hsfs_inited          = false;
static bool            g_sd_exfat_supported   = true;

static u32             g_stratos_last_gen     = 0xFFFFFFFFu;
static bool            g_stratos_mounted[STRATOS_USB_MAX_VOLUMES] = { false };
static int             g_stratos_active_vol   = -1;
static u64             g_last_poll_tick       = 0;

static UsbHsFsDevice   g_hsfs_devs[MAX_HSFS_DEVICES];
static u32             g_hsfs_count           = 0;
static bool            g_hsfs_changed         = false;

static StorageSnapshot g_snap;
static volatile bool   g_storage_diag_trace   = false;

void storage_set_diag_trace(bool enabled) {
    g_storage_diag_trace = enabled;
}

static void make_fs_path(char out[FS_MAX_PATH], const char *src) {
    memset(out, 0, FS_MAX_PATH);
    snprintf(out, FS_MAX_PATH, "%s", (src && src[0]) ? src : "/");
}

static bool query_statvfs_capacity(const char *root_slash, u64 *out_total, u64 *out_free) {
    struct statvfs sv;
    memset(&sv, 0, sizeof(sv));
    if (statvfs(root_slash, &sv) != 0) {
        return false;
    }
    u64 blk_sz = (sv.f_frsize > 0) ? (u64)sv.f_frsize : (u64)sv.f_bsize;
    if (blk_sz == 0) return false;
    u64 total = (u64)sv.f_blocks * blk_sz;
    u64 avail = (u64)sv.f_bavail * blk_sz;
    if (avail > total) avail = total;
    if (out_total) *out_total = total;
    if (out_free)  *out_free  = avail;
    return (total > 0);
}

static void fill_usage_fields(StorageVolumeInfo *v) {
    if (!v->available || v->total_bytes == 0) {
        v->used_bytes   = 0;
        v->used_percent = 0.0;
        return;
    }
    if (v->free_bytes > v->total_bytes) v->free_bytes = v->total_bytes;
    v->used_bytes   = v->total_bytes - v->free_bytes;
    v->used_percent = ((double)v->used_bytes * 100.0) / (double)v->total_bytes;
    if (v->used_percent < 0.0)   v->used_percent = 0.0;
    if (v->used_percent > 100.0) v->used_percent = 100.0;
}

static bool read_stratos_state(StratosUsbStateFile *out) {
    FILE *f = fopen(STRATOS_USB_STATE_PATH, "rb");
    if (!f) return false;
    size_t rb = fread(out, 1, sizeof(*out), f);
    fclose(f);
    return (rb == sizeof(*out) &&
            out->magic == STRATOS_USB_STATE_MAGIC &&
            out->version == STRATOS_USB_STATE_VERSION);
}

static bool peek_stratos_gen(u32 *out_gen) {
    FILE *f = fopen(STRATOS_USB_STATE_PATH, "rb");
    if (!f) return false;
    u32 hdr[3] = { 0, 0, 0 };
    size_t rb = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (rb == sizeof(hdr) &&
        hdr[0] == STRATOS_USB_STATE_MAGIC &&
        hdr[1] == STRATOS_USB_STATE_VERSION) {
        if (out_gen) *out_gen = hdr[2];
        return true;
    }
    return false;
}

static void unmount_stratos_usb_locked(void) {
    for (int i = 0; i < STRATOS_USB_MAX_VOLUMES; i++) {
        if (g_stratos_mounted[i]) {
            char dev[16];
            snprintf(dev, sizeof(dev), "usb%d", i);
            fsdevUnmountDevice(dev);
            g_stratos_mounted[i] = false;
            LOG_INFO("[STORAGE] Unmounted StratosNX USB devoptab %s:", dev);
        }
    }
    g_stratos_active_vol = -1;
}

static void refresh_sd_locked(void) {
    StorageVolumeInfo sd;
    memset(&sd, 0, sizeof(sd));
    snprintf(sd.mount_root,   sizeof(sd.mount_root),   "%s", g_raw_sd_mounted ? "sdraw:" : "sdmc:");
    snprintf(sd.display_root, sizeof(sd.display_root), "sdmc:");
    snprintf(sd.device_label, sizeof(sd.device_label), "MicroSD Card");
    snprintf(sd.fs_type_str,  sizeof(sd.fs_type_str),  g_sd_exfat_supported ? "SDMC" : "FAT32");
    sd.is_fat32 = !g_sd_exfat_supported;

    char query_path[48];
    snprintf(query_path, sizeof(query_path), "%s/", sd.mount_root);

    u64 tot = 0, fr = 0;
    u64 t0 = armGetSystemTick();
    if (g_storage_diag_trace) LOG_DIAG("[STORAGE] refresh_sd: BEFORE statvfs(\"%s\")", query_path);
    if (query_statvfs_capacity(query_path, &tot, &fr)) {
        sd.available   = true;
        sd.total_bytes = tot;
        sd.free_bytes  = fr;
        if (g_storage_diag_trace) {
            u64 ms = ((armGetSystemTick() - t0) * 1000ULL) / armGetSystemTickFreq();
            LOG_DIAG("[STORAGE] refresh_sd: AFTER statvfs OK (%llu ms, free=%llu / tot=%llu)",
                     (unsigned long long)ms, (unsigned long long)fr, (unsigned long long)tot);
        }
    } else if (g_raw_sd_mounted && query_statvfs_capacity("sdmc:/", &tot, &fr)) {
        sd.available   = true;
        sd.total_bytes = tot;
        sd.free_bytes  = fr;
    } else {
        /* Fallback via libnx FsFileSystem */
        FsFileSystem *fs = fsdevGetDeviceFileSystem(g_raw_sd_mounted ? "sdraw" : "sdmc");
        if (fs) {
            s64 s_tot = 0, s_free = 0;
            if (R_SUCCEEDED(fsFsGetTotalSpace(fs, "/", &s_tot)) &&
                R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &s_free)) && s_tot > 0) {
                sd.available   = true;
                sd.total_bytes = (u64)s_tot;
                sd.free_bytes  = (s_free > 0) ? (u64)s_free : 0;
            }
        }
    }
    fill_usage_fields(&sd);
    g_snap.sd = sd;
}

static void sync_stratos_usb_locked(void) {
    StorageVolumeInfo usb;
    memset(&usb, 0, sizeof(usb));
    snprintf(usb.display_root, sizeof(usb.display_root), "usb:");

    StratosUsbStateFile st;
    memset(&st, 0, sizeof(st));
    if (g_storage_diag_trace) LOG_DIAG("[STORAGE] sync_stratos_usb: BEFORE read_stratos_state");
    if (!read_stratos_state(&st)) {
        if (g_storage_diag_trace) LOG_DIAG("[STORAGE] sync_stratos_usb: read_stratos_state=false");
        unmount_stratos_usb_locked();
        g_snap.usb = usb;
        g_snap.usb_fat32_rejected_stratos = false;
        return;
    }
    if (g_storage_diag_trace) {
        LOG_DIAG("[STORAGE] sync_stratos_usb: state gen=%u conn=%u usable=%u vols=%u",
                 (unsigned)st.generation, (unsigned)st.device_connected,
                 (unsigned)st.has_usable_usb, (unsigned)st.volume_count);
    }

    g_stratos_last_gen = st.generation;
    g_snap.usb_fat32_rejected_stratos = (st.device_connected && !st.has_usable_usb && st.has_fat32_usb);

    if (!st.device_connected || !st.has_usable_usb) {
        unmount_stratos_usb_locked();
        g_snap.usb = usb;
        if (g_snap.usb_fat32_rejected_stratos) {
            LOG_WARN("[STORAGE] StratosNX USB detected FAT32 volume (%s) not mounted by fs.mitm",
                     st.fat32_device_name);
        }
        return;
    }

    /* Remount active usable volume if needed */
    u32 vcnt = st.volume_count;
    if (vcnt > STRATOS_USB_MAX_VOLUMES) vcnt = STRATOS_USB_MAX_VOLUMES;

    int best_vol_idx = -1;
    int best_info_idx = -1;
    u64 best_cap = 0;

    for (u32 i = 0; i < vcnt; i++) {
        const StratosUsbVolInfo *v = &st.volumes[i];
        if (!v->usable || v->mount_name[0] == '\0') continue;
        int vol_idx = (v->mount_name[3] >= '0' && v->mount_name[3] <= '7')
                      ? (v->mount_name[3] - '0') : (int)i;
        if (vol_idx < 0 || vol_idx >= STRATOS_USB_MAX_VOLUMES) continue;

        if (!g_stratos_mounted[vol_idx]) {
            char dev_name[16];
            char fsp_path[FS_MAX_PATH];
            snprintf(dev_name, sizeof(dev_name), "usb%d", vol_idx);
            make_fs_path(fsp_path, "");
            snprintf(fsp_path, sizeof(fsp_path), "@Usb%d:/", vol_idx);

            FsFileSystem usb_fs;
            memset(&usb_fs, 0, sizeof(usb_fs));
            Result rc = fsOpenFileSystemWithId(&usb_fs, 0, FsFileSystemType_ContentData,
                                               fsp_path, FsContentAttributes_None);
            if (R_SUCCEEDED(rc)) {
                if (fsdevMountDevice(dev_name, usb_fs) >= 0) {
                    g_stratos_mounted[vol_idx] = true;
                    LOG_INFO("[STORAGE] Mounted StratosNX USB volume %s: (%s)", dev_name, v->label);
                } else {
                    LOG_ERROR("[STORAGE] fsdevMountDevice(%s) failed", dev_name);
                    fsFsClose(&usb_fs);
                }
            } else {
                LOG_RC_WARN("[STORAGE] fsOpenFileSystemWithId(@Usb)", rc);
            }
        }

        if (g_stratos_mounted[vol_idx] && (best_vol_idx < 0 || v->capacity_bytes > best_cap)) {
            best_vol_idx  = vol_idx;
            best_info_idx = (int)i;
            best_cap      = v->capacity_bytes;
        }
    }

    g_stratos_active_vol = best_vol_idx;
    if (best_vol_idx >= 0 && best_info_idx >= 0) {
        const StratosUsbVolInfo *v = &st.volumes[best_info_idx];
        usb.available = true;
        snprintf(usb.mount_root, sizeof(usb.mount_root), "usb%d:", best_vol_idx);
        snprintf(usb.device_label, sizeof(usb.device_label), "%s",
                 v->label[0] ? v->label : "USB Mass Storage");
        if (v->fs_type == STRATOS_FS_NTFS)       snprintf(usb.fs_type_str, sizeof(usb.fs_type_str), "NTFS");
        else if (v->fs_type == STRATOS_FS_EXFAT) snprintf(usb.fs_type_str, sizeof(usb.fs_type_str), "exFAT");
        else if (v->fs_type == STRATOS_FS_FAT32) {
            snprintf(usb.fs_type_str, sizeof(usb.fs_type_str), "FAT32");
            usb.is_fat32 = true;
        } else {
            snprintf(usb.fs_type_str, sizeof(usb.fs_type_str), "USB");
        }

        char qpath[48];
        snprintf(qpath, sizeof(qpath), "%s/", usb.mount_root);
        u64 tot = 0, fr = 0;
        u64 t0 = armGetSystemTick();
        if (g_storage_diag_trace) LOG_DIAG("[STORAGE] sync_stratos_usb: BEFORE statvfs(\"%s\")", qpath);
        if (query_statvfs_capacity(qpath, &tot, &fr)) {
            usb.total_bytes = tot;
            usb.free_bytes  = fr;
            if (g_storage_diag_trace) {
                u64 ms = ((armGetSystemTick() - t0) * 1000ULL) / armGetSystemTickFreq();
                LOG_DIAG("[STORAGE] sync_stratos_usb: AFTER statvfs OK (%llu ms, free=%llu / tot=%llu)",
                         (unsigned long long)ms, (unsigned long long)fr, (unsigned long long)tot);
            }
        } else {
            if (g_storage_diag_trace) {
                u64 ms = ((armGetSystemTick() - t0) * 1000ULL) / armGetSystemTickFreq();
                LOG_DIAG("[STORAGE] sync_stratos_usb: statvfs FAILED (%llu ms), fallback fsFsGetFreeSpace",
                         (unsigned long long)ms);
            }
            char dev_only[16];
            snprintf(dev_only, sizeof(dev_only), "usb%d", best_vol_idx);
            FsFileSystem *ufs = fsdevGetDeviceFileSystem(dev_only);
            s64 s_tot = 0, s_fr = 0;
            if (ufs &&
                R_SUCCEEDED(fsFsGetTotalSpace(ufs, "/", &s_tot)) &&
                R_SUCCEEDED(fsFsGetFreeSpace(ufs, "/", &s_fr)) && s_tot > 0) {
                usb.total_bytes = (u64)s_tot;
                usb.free_bytes  = (s_fr > 0) ? (u64)s_fr : 0;
            } else {
                usb.total_bytes = v->capacity_bytes;
                usb.free_bytes  = 0;
            }
        }
        fill_usage_fields(&usb);
    }

    g_snap.usb = usb;
}

static void refresh_hsfs_usb_locked(void) {
    StorageVolumeInfo usb;
    memset(&usb, 0, sizeof(usb));
    snprintf(usb.display_root, sizeof(usb.display_root), "usb:");

    if (!g_hsfs_inited || g_hsfs_count == 0) {
        g_snap.usb = usb;
        return;
    }

    /* Select best writable USB device (largest capacity) */
    int best = -1;
    u64 best_total = 0;
    u64 best_free  = 0;

    for (u32 i = 0; i < g_hsfs_count; i++) {
        const UsbHsFsDevice *d = &g_hsfs_devs[i];
        if (!d->name[0]) continue;
        char qpath[64];
        snprintf(qpath, sizeof(qpath), "%s/", d->name);

        u64 tot = 0, fr = 0;
        if (!query_statvfs_capacity(qpath, &tot, &fr)) {
            tot = d->capacity;
            fr  = 0;
        }

        bool is_better = false;
        if (best < 0) {
            is_better = true;
        } else if (g_hsfs_devs[best].write_protect && !d->write_protect) {
            is_better = true;
        } else if (!d->write_protect && tot > best_total) {
            is_better = true;
        }

        if (is_better) {
            best       = (int)i;
            best_total = tot;
            best_free  = fr;
        }
    }

    if (best >= 0) {
        const UsbHsFsDevice *d = &g_hsfs_devs[best];
        usb.available       = true;
        usb.write_protected = d->write_protect;
        usb.is_fat32        = (d->fs_type == UsbHsFsDeviceFileSystemType_FAT32 ||
                               d->fs_type == UsbHsFsDeviceFileSystemType_FAT16 ||
                               d->fs_type == UsbHsFsDeviceFileSystemType_FAT12);
        snprintf(usb.mount_root,  sizeof(usb.mount_root),  "%s", d->name);
        snprintf(usb.fs_type_str, sizeof(usb.fs_type_str), "%s", LIBUSBHSFS_FS_TYPE_STR(d->fs_type));
        if (d->manufacturer[0] && d->product_name[0]) {
            snprintf(usb.device_label, sizeof(usb.device_label), "%s %s", d->manufacturer, d->product_name);
        } else if (d->product_name[0]) {
            snprintf(usb.device_label, sizeof(usb.device_label), "%s", d->product_name);
        } else {
            snprintf(usb.device_label, sizeof(usb.device_label), "USB Storage (%s)", usb.fs_type_str);
        }
        usb.total_bytes = best_total;
        usb.free_bytes  = best_free;
        fill_usage_fields(&usb);
    }

    g_snap.usb = usb;
}

static void hsfs_populate_cb(const UsbHsFsDevice *devices, u32 device_count, void *user_data) {
    (void)user_data;
    mutexLock(&g_lock);
    if (!devices || device_count == 0) {
        if (g_hsfs_count > 0) {
            LOG_INFO("[STORAGE] libusbhsfs: USB device disconnected");
        }
        g_hsfs_count = 0;
    } else {
        u32 n = (device_count > MAX_HSFS_DEVICES) ? MAX_HSFS_DEVICES : device_count;
        memcpy(g_hsfs_devs, devices, n * sizeof(UsbHsFsDevice));
        g_hsfs_count = n;
        for (u32 i = 0; i < n; i++) {
            LOG_INFO("[STORAGE] libusbhsfs mounted: %s fs=%s ro=%d cap=%llu prod=\"%s\"",
                     g_hsfs_devs[i].name,
                     LIBUSBHSFS_FS_TYPE_STR(g_hsfs_devs[i].fs_type),
                     g_hsfs_devs[i].write_protect ? 1 : 0,
                     (unsigned long long)g_hsfs_devs[i].capacity,
                     g_hsfs_devs[i].product_name);
        }
    }
    g_hsfs_changed = true;
    mutexUnlock(&g_lock);
}

bool storage_init(void) {
    if (g_inited) return true;
    mutexInit(&g_lock);
    memset(&g_snap, 0, sizeof(g_snap));
    g_inited = true;

    bool exfat = true;
    if (R_SUCCEEDED(fsIsExFatSupported(&exfat))) {
        g_sd_exfat_supported = exfat;
        LOG_INFO("[STORAGE] fsIsExFatSupported=%d", exfat ? 1 : 0);
    }

    /* Use standard sdmc: directly for /games (un-intercepted reserved dir in StratosNX fs.mitm)
     * so files written here share the exact same FS session semantics as HomeNX / XCI Loader NX. */
    g_raw_sd_mounted = false;

    /* Prefer StratosNX native USB if active so we do not conflict with fs.mitm on usb:hs */
    u32 gen = 0;
    if (peek_stratos_gen(&gen)) {
        g_stratos_usb_mode = true;
        g_snap.usb_backend_stratos = true;
        LOG_INFO("[STORAGE] Detected StratosNX native USB service (gen=%u)", gen);
        mutexLock(&g_lock);
        refresh_sd_locked();
        sync_stratos_usb_locked();
        mutexUnlock(&g_lock);
        return true;
    }

    /* Standard libusbhsfs hot-plug backend */
    usbHsFsSetFileSystemMountFlags(UsbHsFsMountFlags_Default);
    usbHsFsSetPopulateCallback(hsfs_populate_cb, NULL);
    Result rc = usbHsFsInitialize(0);
    if (R_SUCCEEDED(rc)) {
        g_hsfs_inited = true;
        g_snap.usb_backend_hsfs = true;
        LOG_INFO("[STORAGE] libusbhsfs initialized successfully (v%d.%d.%d)",
                 LIBUSBHSFS_VERSION_MAJOR, LIBUSBHSFS_VERSION_MINOR, LIBUSBHSFS_VERSION_MICRO);
        mutexLock(&g_lock);
        u32 cnt = usbHsFsGetMountedDeviceCount();
        if (cnt > 0) {
            u32 n = (cnt > MAX_HSFS_DEVICES) ? MAX_HSFS_DEVICES : cnt;
            g_hsfs_count = usbHsFsListMountedDevices(g_hsfs_devs, n);
            for (u32 i = 0; i < g_hsfs_count; i++) {
                LOG_INFO("[STORAGE] Initial USB volume: %s fs=%s cap=%llu",
                         g_hsfs_devs[i].name,
                         LIBUSBHSFS_FS_TYPE_STR(g_hsfs_devs[i].fs_type),
                         (unsigned long long)g_hsfs_devs[i].capacity);
            }
        }
        refresh_sd_locked();
        refresh_hsfs_usb_locked();
        mutexUnlock(&g_lock);
    } else {
        LOG_RC_WARN("[STORAGE] usbHsFsInitialize(0)", rc);
        mutexLock(&g_lock);
        refresh_sd_locked();
        mutexUnlock(&g_lock);
    }

    return true;
}

void storage_exit(void) {
    if (!g_inited) return;

    mutexLock(&g_lock);
    if (g_stratos_usb_mode) {
        unmount_stratos_usb_locked();
    }
    mutexUnlock(&g_lock);

    if (g_hsfs_inited) {
        usbHsFsSetPopulateCallback(NULL, NULL);
        usbHsFsExit();
        g_hsfs_inited = false;
        LOG_INFO("[STORAGE] libusbhsfs exited cleanly");
    }

    if (g_raw_sd_mounted) {
        fsdevUnmountDevice("sdraw");
        g_raw_sd_mounted = false;
    }

    g_inited = false;
}

void storage_refresh(void) {
    if (!g_inited) return;
    mutexLock(&g_lock);
    refresh_sd_locked();
    if (g_stratos_usb_mode) {
        sync_stratos_usb_locked();
    } else {
        refresh_hsfs_usb_locked();
    }
    mutexUnlock(&g_lock);
}

bool storage_poll_hotplug(void) {
    if (!g_inited) return false;

    if (g_stratos_usb_mode) {
        u64 now  = armGetSystemTick();
        u64 freq = armGetSystemTickFreq();
        if (g_last_poll_tick != 0 && (now - g_last_poll_tick) < (freq * 500ULL / 1000ULL)) {
            return false;
        }
        g_last_poll_tick = now;

        u32 gen = 0;
        if (!peek_stratos_gen(&gen)) return false;

        mutexLock(&g_lock);
        bool changed = (gen != g_stratos_last_gen);
        if (changed) {
            LOG_INFO("[STORAGE] StratosNX USB hot-plug generation changed: %u -> %u",
                     g_stratos_last_gen, gen);
            sync_stratos_usb_locked();
        }
        mutexUnlock(&g_lock);
        return changed;
    }

    mutexLock(&g_lock);
    bool changed = g_hsfs_changed;
    if (changed) {
        g_hsfs_changed = false;
        refresh_hsfs_usb_locked();
    }
    mutexUnlock(&g_lock);
    return changed;
}

void storage_get_snapshot(StorageSnapshot *out) {
    if (!out) return;
    if (!g_inited) {
        memset(out, 0, sizeof(*out));
        return;
    }
    mutexLock(&g_lock);
    *out = g_snap;
    mutexUnlock(&g_lock);
}

u32 storage_get_usb_volumes(StorageVolumeInfo *out_vols, u32 max_vols) {
    if (!out_vols || max_vols == 0 || !g_inited) return 0;
    u32 count = 0;
    mutexLock(&g_lock);

    if (g_stratos_usb_mode) {
        StratosUsbStateFile st;
        memset(&st, 0, sizeof(st));
        if (read_stratos_state(&st) && st.device_connected && st.has_usable_usb) {
            u32 vcnt = st.volume_count;
            if (vcnt > STRATOS_USB_MAX_VOLUMES) vcnt = STRATOS_USB_MAX_VOLUMES;
            for (u32 i = 0; i < vcnt && count < max_vols; i++) {
                const StratosUsbVolInfo *v = &st.volumes[i];
                if (!v->usable || !v->mount_name[0]) continue;
                int vol_idx = (v->mount_name[3] >= '0' && v->mount_name[3] <= '7')
                              ? (v->mount_name[3] - '0') : (int)i;
                if (vol_idx < 0 || vol_idx >= STRATOS_USB_MAX_VOLUMES || !g_stratos_mounted[vol_idx]) continue;

                StorageVolumeInfo *dst = &out_vols[count++];
                memset(dst, 0, sizeof(*dst));
                dst->available = true;
                snprintf(dst->mount_root,   sizeof(dst->mount_root),   "usb%d:", vol_idx);
                snprintf(dst->display_root, sizeof(dst->display_root), "usb%d:", vol_idx);
                snprintf(dst->device_label, sizeof(dst->device_label), "%s",
                         v->label[0] ? v->label : "Unidad USB");
                if (v->fs_type == STRATOS_FS_NTFS)       snprintf(dst->fs_type_str, sizeof(dst->fs_type_str), "NTFS");
                else if (v->fs_type == STRATOS_FS_EXFAT) snprintf(dst->fs_type_str, sizeof(dst->fs_type_str), "exFAT");
                else if (v->fs_type == STRATOS_FS_FAT32) {
                    snprintf(dst->fs_type_str, sizeof(dst->fs_type_str), "FAT32");
                    dst->is_fat32 = true;
                } else {
                    snprintf(dst->fs_type_str, sizeof(dst->fs_type_str), "USB");
                }

                char qpath[48];
                snprintf(qpath, sizeof(qpath), "%s/", dst->mount_root);
                u64 tot = 0, fr = 0;
                if (query_statvfs_capacity(qpath, &tot, &fr)) {
                    dst->total_bytes = tot;
                    dst->free_bytes  = fr;
                } else {
                    dst->total_bytes = v->capacity_bytes;
                    dst->free_bytes  = 0;
                }
                fill_usage_fields(dst);
            }
        }
    } else if (g_hsfs_inited && g_hsfs_count > 0) {
        for (u32 i = 0; i < g_hsfs_count && count < max_vols; i++) {
            const UsbHsFsDevice *d = &g_hsfs_devs[i];
            if (!d->name[0]) continue;
            StorageVolumeInfo *dst = &out_vols[count++];
            memset(dst, 0, sizeof(*dst));
            dst->available       = true;
            dst->write_protected = d->write_protect;
            dst->is_fat32        = (d->fs_type == UsbHsFsDeviceFileSystemType_FAT32 ||
                                    d->fs_type == UsbHsFsDeviceFileSystemType_FAT16 ||
                                    d->fs_type == UsbHsFsDeviceFileSystemType_FAT12);
            snprintf(dst->mount_root,   sizeof(dst->mount_root),   "%s", d->name);
            snprintf(dst->display_root, sizeof(dst->display_root), "%s", d->name);
            snprintf(dst->fs_type_str,  sizeof(dst->fs_type_str),  "%s", LIBUSBHSFS_FS_TYPE_STR(d->fs_type));
            if (d->manufacturer[0] && d->product_name[0]) {
                snprintf(dst->device_label, sizeof(dst->device_label), "%s %s", d->manufacturer, d->product_name);
            } else if (d->product_name[0]) {
                snprintf(dst->device_label, sizeof(dst->device_label), "%s", d->product_name);
            } else {
                snprintf(dst->device_label, sizeof(dst->device_label), "Unidad USB (%s)", dst->fs_type_str);
            }
            char qpath[64];
            snprintf(qpath, sizeof(qpath), "%s/", d->name);
            u64 tot = 0, fr = 0;
            if (query_statvfs_capacity(qpath, &tot, &fr)) {
                dst->total_bytes = tot;
                dst->free_bytes  = fr;
            } else {
                dst->total_bytes = d->capacity;
                dst->free_bytes  = 0;
            }
            fill_usage_fields(dst);
        }
    }

    if (count == 0 && g_snap.usb.available && max_vols > 0) {
        out_vols[0] = g_snap.usb;
        count = 1;
    }

    mutexUnlock(&g_lock);
    return count;
}

bool storage_ensure_games_dir(StorageDest dest, char *out_dir, size_t out_dir_sz,
                              char *out_display_dir, size_t out_disp_sz,
                              bool *out_is_fat32, char *out_err, size_t out_err_sz) {
    StorageSnapshot snap;
    storage_get_snapshot(&snap);

    const StorageVolumeInfo *vol = (dest == STORAGE_DEST_SD) ? &snap.sd : &snap.usb;
    if (!vol->available) {
        if (out_err) {
            snprintf(out_err, out_err_sz, "%s",
                     (dest == STORAGE_DEST_USB) ? "No hay unidad USB conectada."
                                                : "MicroSD no disponible.");
        }
        return false;
    }
    if (vol->write_protected) {
        if (out_err) snprintf(out_err, out_err_sz, "La unidad de destino esta protegida contra escritura.");
        return false;
    }

    char dir_path[128];
    snprintf(dir_path, sizeof(dir_path), "%s/games", vol->mount_root);

    struct stat st;
    if (stat(dir_path, &st) != 0) {
        if (mkdir(dir_path, 0777) != 0 && errno != EEXIST) {
            int e = errno;
            LOG_ERRNO("[STORAGE] mkdir(/games)", e);
            if (out_err) {
                snprintf(out_err, out_err_sz, "No se pudo crear %s/games (errno=%d)", vol->display_root, e);
            }
            return false;
        }
        LOG_INFO("[STORAGE] Created destination directory: %s", dir_path);
    }

    if (out_dir)         snprintf(out_dir, out_dir_sz, "%s", dir_path);
    if (out_display_dir) snprintf(out_display_dir, out_disp_sz, "%s/games", vol->display_root);
    if (out_is_fat32)    *out_is_fat32 = vol->is_fat32;
    return true;
}

void storage_format_size_1dp(u64 bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double kb = 1024.0;
    const double mb = kb * 1024.0;
    const double gb = mb * 1024.0;
    const double tb = gb * 1024.0;

    if ((double)bytes >= tb) {
        snprintf(out, out_sz, "%.1f TB", (double)bytes / tb);
    } else if ((double)bytes >= gb) {
        snprintf(out, out_sz, "%.1f GB", (double)bytes / gb);
    } else if ((double)bytes >= mb) {
        snprintf(out, out_sz, "%.1f MB", (double)bytes / mb);
    } else if ((double)bytes >= kb) {
        snprintf(out, out_sz, "%.0f KB", (double)bytes / kb);
    } else {
        snprintf(out, out_sz, "%llu B", (unsigned long long)bytes);
    }
}

void storage_format_size_2dp(u64 bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double kb = 1024.0;
    const double mb = kb * 1024.0;
    const double gb = mb * 1024.0;
    const double tb = gb * 1024.0;

    if ((double)bytes >= tb) {
        snprintf(out, out_sz, "%.2f TB", (double)bytes / tb);
    } else if ((double)bytes >= gb) {
        snprintf(out, out_sz, "%.2f GB", (double)bytes / gb);
    } else if ((double)bytes >= mb) {
        snprintf(out, out_sz, "%.1f MB", (double)bytes / mb);
    } else {
        snprintf(out, out_sz, "%.1f KB", (double)bytes / kb);
    }
}

void storage_format_capacity_compact(u64 bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double gb = 1024.0 * 1024.0 * 1024.0;
    const double tb = gb * 1024.0;
    if ((double)bytes >= tb) {
        snprintf(out, out_sz, "%.1f TB", (double)bytes / tb);
    } else if ((double)bytes >= 100.0 * gb) {
        /* Clean integer or 1dp when close to standard card size */
        double g = (double)bytes / gb;
        if (g >= 400.0 && g <= 520.0) snprintf(out, out_sz, "%.0f GB", g);
        else snprintf(out, out_sz, "%.1f GB", g);
    } else {
        storage_format_size_1dp(bytes, out, out_sz);
    }
}

void storage_sanitize_filename(const char *title, u64 title_id, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    size_t pos = 0;
    bool prev_space = false;

    if (title && title[0]) {
        for (const unsigned char *p = (const unsigned char *)title; *p && pos + 1 < out_sz && pos < 96; p++) {
            unsigned char c = *p;
            /* Keep printable ASCII letters/digits and basic safe punctuation */
            if (c < 0x20 || c == 0x7F) continue;
            if (c == '/' || c == '\\' || c == ':' || c == '*' ||
                c == '?' || c == '"'  || c == '<' || c == '>' || c == '|') {
                if (!prev_space && pos > 0) {
                    out[pos++] = '_';
                    prev_space = true;
                }
                continue;
            }
            if (c >= 0x80) {
                /* Transliterate common Latin-1 UTF-8 accented letters (0xC3 xx) cleanly */
                if (c == 0xC3 && p[1] != 0) {
                    unsigned char n = p[1];
                    char mapped = 0;
                    if      (n == 0xA1 || n == 0xA0 || n == 0xA2 || n == 0xA4) mapped = 'a';
                    else if (n == 0x81 || n == 0x80 || n == 0x82 || n == 0x84) mapped = 'A';
                    else if (n == 0xA9 || n == 0xA8 || n == 0xAA || n == 0xAB) mapped = 'e';
                    else if (n == 0x89 || n == 0x88 || n == 0x8A || n == 0x8B) mapped = 'E';
                    else if (n == 0xAD || n == 0xAC || n == 0xAE || n == 0xAF) mapped = 'i';
                    else if (n == 0x8D || n == 0x8C || n == 0x8E || n == 0x8F) mapped = 'I';
                    else if (n == 0xB3 || n == 0xB2 || n == 0xB4 || n == 0xB6) mapped = 'o';
                    else if (n == 0x93 || n == 0x92 || n == 0x94 || n == 0x96) mapped = 'O';
                    else if (n == 0xBA || n == 0xB9 || n == 0xBB || n == 0xBC) mapped = 'u';
                    else if (n == 0x9A || n == 0x99 || n == 0x9B || n == 0x9C) mapped = 'U';
                    else if (n == 0xB1) mapped = 'n';
                    else if (n == 0x91) mapped = 'N';
                    else if (n == 0xA7) mapped = 'c';
                    else if (n == 0x87) mapped = 'C';
                    p++;
                    if (mapped) {
                        out[pos++] = mapped;
                        prev_space = false;
                    }
                }
                continue;
            }
            if (c == ' ') {
                if (pos == 0 || prev_space) continue;
                out[pos++] = ' ';
                prev_space = true;
                continue;
            }
            out[pos++] = (char)c;
            prev_space = false;
        }
    }

    while (pos > 0 && (out[pos - 1] == ' ' || out[pos - 1] == '.' || out[pos - 1] == '_')) {
        pos--;
    }
    out[pos] = '\0';

    if (pos == 0) {
        snprintf(out, out_sz, "%016llX", (unsigned long long)title_id);
    }
}

static bool is_orphaned_temp_xci_name(const char *name) {
    if (!name || !name[0]) return false;
    size_t len = strlen(name);
    if (len > 8 && strcasecmp(name + len - 8, ".xci.tmp") == 0) {
        return true;
    }
    /* Match *.xc<1..2 digits>.tmp (FAT32 split partial outputs) */
    if (len > 8 && strcasecmp(name + len - 4, ".tmp") == 0) {
        size_t base_end = len - 4;
        /* Case 1: *.xcD.tmp (base_end >= 5, ".xc" at base_end - 4) */
        if (base_end >= 5 &&
            strncasecmp(name + base_end - 4, ".xc", 3) == 0 &&
            isdigit((unsigned char)name[base_end - 1])) {
            return true;
        }
        /* Case 2: *.xcDD.tmp (base_end >= 6, ".xc" at base_end - 5) */
        if (base_end >= 6 &&
            strncasecmp(name + base_end - 5, ".xc", 3) == 0 &&
            isdigit((unsigned char)name[base_end - 2]) &&
            isdigit((unsigned char)name[base_end - 1])) {
            return true;
        }
    }
    return false;
}

static u32 cleanup_games_dir_temps(const char *mount_root, u64 *io_freed_bytes) {
    if (!mount_root || !mount_root[0]) return 0;
    char dir_path[128];
    snprintf(dir_path, sizeof(dir_path), "%s/games", mount_root);

    DIR *dir = opendir(dir_path);
    if (!dir) return 0;

    u32 removed = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.' &&
            (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0'))) {
            continue;
        }
        if (!is_orphaned_temp_xci_name(ent->d_name)) continue;

        char full_path[640];
        snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, ent->d_name);

        struct stat st;
        u64 fsize = 0;
        if (stat(full_path, &st) == 0) {
            if (!S_ISREG(st.st_mode)) continue;
            if (st.st_size > 0) fsize = (u64)st.st_size;
        }

        if (remove(full_path) == 0) {
            removed++;
            if (io_freed_bytes) *io_freed_bytes += fsize;
            char sz_str[32];
            storage_format_size_2dp(fsize, sz_str, sizeof(sz_str));
            LOG_INFO("[CLEANUP] Removed orphaned temp file: %s (%s freed)", full_path, sz_str);
        } else {
            LOG_ERRNO("[CLEANUP] Failed to remove orphaned temp file", errno);
        }
    }

    closedir(dir);
    return removed;
}

u32 storage_cleanup_orphaned_temps(bool include_sd, bool include_usb, u64 *out_freed_bytes) {
    if (out_freed_bytes) *out_freed_bytes = 0;
    if (!g_inited) return 0;

    u32 total_removed = 0;
    u64 total_freed   = 0;

    if (include_sd) {
        /* 1. Clean orphaned metadata probe NCA if left behind by an abrupt crash */
        struct stat pst;
        if (stat(NXCONV_PROBE_SD_PATH, &pst) == 0 && S_ISREG(pst.st_mode)) {
            u64 psz = (pst.st_size > 0) ? (u64)pst.st_size : 0;
            if (remove(NXCONV_PROBE_SD_PATH) == 0) {
                total_removed++;
                total_freed += psz;
                LOG_INFO("[CLEANUP] Removed orphaned probe NCA: %s (%llu bytes)",
                         NXCONV_PROBE_SD_PATH, (unsigned long long)psz);
            }
        }

        /* 2. Clean orphaned *.xci.tmp / *.xcN.tmp inside MicroSD /games/ */
        StorageSnapshot snap;
        storage_get_snapshot(&snap);
        if (snap.sd.available && !snap.sd.write_protected && snap.sd.mount_root[0]) {
            total_removed += cleanup_games_dir_temps(snap.sd.mount_root, &total_freed);
        }
    }

    if (include_usb) {
        /* 3. Clean orphaned *.xci.tmp / *.xcN.tmp inside /games/ of all mounted writable USB volumes */
        StorageVolumeInfo usb_vols[MAX_HSFS_DEVICES];
        u32 ucnt = storage_get_usb_volumes(usb_vols, MAX_HSFS_DEVICES);
        for (u32 i = 0; i < ucnt; i++) {
            if (!usb_vols[i].available || usb_vols[i].write_protected || !usb_vols[i].mount_root[0]) {
                continue;
            }
            total_removed += cleanup_games_dir_temps(usb_vols[i].mount_root, &total_freed);
        }
    }

    if (total_removed > 0) {
        storage_refresh();
        char sz_str[32];
        storage_format_size_2dp(total_freed, sz_str, sizeof(sz_str));
        LOG_INFO("[CLEANUP] Orphan temp cleanup complete: %u file(s) removed, %s reclaimed",
                 (unsigned)total_removed, sz_str);
    }

    if (out_freed_bytes) *out_freed_bytes = total_freed;
    return total_removed;
}

void storage_notify_xci_catalog_changed(StorageDest dest) {
    if (!g_inited) return;

    if (dest == STORAGE_DEST_USB) {
        mutexLock(&g_lock);
        if (g_stratos_usb_mode) {
            for (int i = 0; i < STRATOS_USB_MAX_VOLUMES; i++) {
                if (!g_stratos_mounted[i]) continue;
                char dev[16];
                snprintf(dev, sizeof(dev), "usb%d", i);
                Result rc = fsdevCommitDevice(dev);
                LOG_INFO("[STORAGE] Committed StratosNX USB volume %s: to refresh vgc_usb_state.bin (rc=0x%08X)",
                         dev, (unsigned)rc);
            }
        }
        mutexUnlock(&g_lock);
    }

    /* Touch HomeNX / SwitchU rescan flag so all HOME themes immediately detect new/removed XCIs */
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/CardsNX", 0777);
    FILE *ff = fopen(HOMENX_XCI_RESCAN_FLAG, "wb");
    if (ff) {
        u64 tick = armGetSystemTick();
        fprintf(ff, "%llu\n", (unsigned long long)tick);
        fflush(ff);
        fclose(ff);
        LOG_INFO("[STORAGE] Wrote HomeNX rescan flag: %s", HOMENX_XCI_RESCAN_FLAG);
    } else {
        LOG_ERRNO("[STORAGE] Failed to write HomeNX rescan flag", errno);
    }

    fsdevCommitDevice("sdmc");
}
