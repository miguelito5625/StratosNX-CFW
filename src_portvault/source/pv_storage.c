#include "pv_storage.h"
#include "../../src_xci_loader/common/vgc_usb_state.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <setjmp.h>
#include <jpeglib.h>
#include <usbhsfs.h>

#define PV_FS_BATCH_SIZE    64
#define PV_MAX_DIR_QUEUE    16384
#define PV_META_CACHE_MAGIC 0x434D5650u /* 'PVMC' */
#define PV_META_CACHE_VER   1u
#define PV_META_CACHE_MAX   256

/* ---- StratosNX fs.mitm native USB + @SdRaw state ---- */
static Mutex           g_storage_lock;
static bool            g_early_inited = false;
static bool            g_backends_inited = false;
static bool            g_stratos_mode = false;
static bool            g_raw_sd_mounted = false;
static VgcUsbStateFile g_stratos_usb;
static bool            g_stratos_usb_valid = false;
static u32             g_stratos_last_gen = 0xFFFFFFFFu;
static bool            g_stratos_dev_mounted[VGC_USB_MAX_VOLUMES] = { false };
static u32             g_stratos_dev_gen = 0xFFFFFFFFu;
static u32             g_stratos_usable_map[VGC_USB_MAX_VOLUMES];
static u32             g_stratos_usable_count = 0;
static u64             g_last_poll_tick = 0;

/* ---- Fallback libusbhsfs state (only used when StratosNX fs.mitm is NOT present) ---- */
static UsbHsFsDevice   g_hsfs_devices[PV_MAX_USB_DEVICES];
static u32             g_hsfs_count = 0;
static bool            g_hsfs_changed = false;
static bool            g_hsfs_inited = false;

/* ---- Persistent NACP + Icon metadata cache (never caches folder sizes/file counts!) ---- */
typedef struct {
    u32 magic;
    u32 version;
    u32 count;
    u32 reserved;
} PvMetaCacheHeader;

typedef struct {
    u64  path_hash;
    u64  nro_file_size;
    char display_name[PV_NAME_MAX];
    char author[128];
    char version[32];
    u8   has_icon;
    u8   pad[7];
    u32  icon_rgba[PV_ICON_DIM * PV_ICON_DIM];
} PvMetaCacheEntry;

static Mutex             g_meta_cache_lock;
static PvMetaCacheEntry *g_meta_cache = NULL;
static u32               g_meta_cache_count = 0;
static u32               g_meta_cache_cap = 0;
static bool              g_meta_cache_dirty = false;

static const char *g_protected_names[] = {
    "portvault",
    "portvault nx",
    "switchsweep",
    "switchsweep nx",
    "hbmenu",
    "daybreak",
    "haze",
    "reboot_to_payload",
    "hekate",
    "atmosphere",
    "sphaira",
    "xci loader",
    "xci_loader",
    "cardsnx",
    "homenx",
    "switchu",
    "dbi",
    "tinfoil",
    "goldleaf",
    "awoo",
    "jksv",
    "edizon",
    "breeze",
    "sys-clk",
    "reversenx",
    "nxthemes",
    "nxtoggle",
    "linkalho",
    "ftpd",
    "nxmtp",
    "nx-shell",
    "90dns",
    "appstore",
    "amiigo",
    "homebrew-manager",
    "fastmodmanager",
    "fakenews",
    "nightfall",
    "sharenx",
    "ldnmitm",
    "prelude",
    ".overlays",
    "web",
    NULL
};

/* ---- Safe FS path helper (libnx requires FS_MAX_PATH buffer for IPC calls) ---- */
static void pv_make_fs_path(char out[FS_MAX_PATH], const char *src) {
    memset(out, 0, FS_MAX_PATH);
    if (!src || !src[0]) {
        out[0] = '/';
        return;
    }
    snprintf(out, FS_MAX_PATH, "%s", src);
}

/* ---- FNV-1a 64-bit case-insensitive hash starting at "/switch/" for cross-device cache hits ---- */
static u64 pv_hash_nro_key(const char *nro_path) {
    if (!nro_path) return 0;
    const char *p = strchr(nro_path, ':');
    p = p ? (p + 1) : nro_path;
    u64 h = 14695981039346656037ULL;
    while (*p) {
        u8 c = (u8)tolower((unsigned char)*p++);
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

static void pv_meta_cache_load(void) {
    char path[256];
    snprintf(path, sizeof(path), "%s/config/PortVaultNX/meta_cache.bin",
             g_raw_sd_mounted ? "sdraw:" : "sdmc:");

    FILE *f = fopen(path, "rb");
    if (!f) return;

    PvMetaCacheHeader hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != PV_META_CACHE_MAGIC ||
        hdr.version != PV_META_CACHE_VER ||
        hdr.count == 0 ||
        hdr.count > PV_META_CACHE_MAX) {
        fclose(f);
        return;
    }

    PvMetaCacheEntry *entries = (PvMetaCacheEntry *)malloc(hdr.count * sizeof(PvMetaCacheEntry));
    if (!entries) {
        fclose(f);
        return;
    }

    size_t got = fread(entries, sizeof(PvMetaCacheEntry), hdr.count, f);
    fclose(f);

    if (got == hdr.count) {
        mutexLock(&g_meta_cache_lock);
        free(g_meta_cache);
        g_meta_cache       = entries;
        g_meta_cache_count = hdr.count;
        g_meta_cache_cap   = hdr.count;
        g_meta_cache_dirty = false;
        mutexUnlock(&g_meta_cache_lock);
    } else {
        free(entries);
    }
}

static bool pv_meta_cache_lookup(const char *nro_path, u64 nro_size, PvRawAppEntry *raw, PvAppEntry *dst) {
    if (!nro_path || nro_size == 0) return false;
    u64 key = pv_hash_nro_key(nro_path);

    mutexLock(&g_meta_cache_lock);
    for (u32 i = 0; i < g_meta_cache_count; i++) {
        const PvMetaCacheEntry *e = &g_meta_cache[i];
        if (e->path_hash == key && e->nro_file_size == nro_size) {
            if (e->display_name[0] != '\0') {
                snprintf(raw->display_name, sizeof(raw->display_name), "%.255s", e->display_name);
                snprintf(dst->display_name, sizeof(dst->display_name), "%.255s", e->display_name);
            }
            snprintf(raw->author, sizeof(raw->author), "%.127s", e->author);
            snprintf(raw->version, sizeof(raw->version), "%.31s", e->version);
            snprintf(dst->author, sizeof(dst->author), "%.127s", e->author);
            snprintf(dst->version, sizeof(dst->version), "%.31s", e->version);
            raw->meta_loaded = true;

            dst->has_icon = (e->has_icon != 0);
            if (dst->has_icon) {
                memcpy(dst->icon_rgba, e->icon_rgba, sizeof(dst->icon_rgba));
            }
            mutexUnlock(&g_meta_cache_lock);
            return true;
        }
    }
    mutexUnlock(&g_meta_cache_lock);
    return false;
}

static void pv_meta_cache_store(const char *nro_path, u64 nro_size, const PvAppEntry *src) {
    if (!nro_path || nro_size == 0 || !src) return;
    u64 key = pv_hash_nro_key(nro_path);

    mutexLock(&g_meta_cache_lock);
    for (u32 i = 0; i < g_meta_cache_count; i++) {
        if (g_meta_cache[i].path_hash == key) {
            PvMetaCacheEntry *e = &g_meta_cache[i];
            e->nro_file_size = nro_size;
            snprintf(e->display_name, sizeof(e->display_name), "%.255s", src->display_name);
            snprintf(e->author, sizeof(e->author), "%.127s", src->author);
            snprintf(e->version, sizeof(e->version), "%.31s", src->version);
            e->has_icon = src->has_icon ? 1 : 0;
            if (src->has_icon) {
                memcpy(e->icon_rgba, src->icon_rgba, sizeof(e->icon_rgba));
            }
            g_meta_cache_dirty = true;
            mutexUnlock(&g_meta_cache_lock);
            return;
        }
    }

    if (g_meta_cache_count >= PV_META_CACHE_MAX) {
        /* Overwrite oldest entry (slot 0) to keep bounded size */
        memmove(&g_meta_cache[0], &g_meta_cache[1], (PV_META_CACHE_MAX - 1) * sizeof(PvMetaCacheEntry));
        g_meta_cache_count = PV_META_CACHE_MAX - 1;
    }

    if (g_meta_cache_count >= g_meta_cache_cap) {
        u32 new_cap = (g_meta_cache_cap == 0) ? 32 : (g_meta_cache_cap * 2);
        if (new_cap > PV_META_CACHE_MAX) new_cap = PV_META_CACHE_MAX;
        PvMetaCacheEntry *nb = (PvMetaCacheEntry *)realloc(g_meta_cache, new_cap * sizeof(PvMetaCacheEntry));
        if (!nb) {
            mutexUnlock(&g_meta_cache_lock);
            return;
        }
        g_meta_cache = nb;
        g_meta_cache_cap = new_cap;
    }

    PvMetaCacheEntry *e = &g_meta_cache[g_meta_cache_count++];
    memset(e, 0, sizeof(*e));
    e->path_hash     = key;
    e->nro_file_size = nro_size;
    snprintf(e->display_name, sizeof(e->display_name), "%.255s", src->display_name);
    snprintf(e->author, sizeof(e->author), "%.127s", src->author);
    snprintf(e->version, sizeof(e->version), "%.31s", src->version);
    e->has_icon = src->has_icon ? 1 : 0;
    if (src->has_icon) {
        memcpy(e->icon_rgba, src->icon_rgba, sizeof(e->icon_rgba));
    }
    g_meta_cache_dirty = true;
    mutexUnlock(&g_meta_cache_lock);
}

void pv_storage_flush_meta_cache(void) {
    mutexLock(&g_meta_cache_lock);
    if (!g_meta_cache_dirty || !g_meta_cache || g_meta_cache_count == 0) {
        mutexUnlock(&g_meta_cache_lock);
        return;
    }
    u32 cnt = g_meta_cache_count;
    PvMetaCacheEntry *snap = (PvMetaCacheEntry *)malloc(cnt * sizeof(PvMetaCacheEntry));
    if (!snap) {
        mutexUnlock(&g_meta_cache_lock);
        return;
    }
    memcpy(snap, g_meta_cache, cnt * sizeof(PvMetaCacheEntry));
    g_meta_cache_dirty = false;
    mutexUnlock(&g_meta_cache_lock);

    const char *root = g_raw_sd_mounted ? "sdraw:" : "sdmc:";
    char d1[128], d2[160], tmp_p[256], dst_p[256];
    snprintf(d1, sizeof(d1), "%s/config", root);
    snprintf(d2, sizeof(d2), "%s/config/PortVaultNX", root);
    snprintf(tmp_p, sizeof(tmp_p), "%s/config/PortVaultNX/meta_cache.tmp", root);
    snprintf(dst_p, sizeof(dst_p), "%s/config/PortVaultNX/meta_cache.bin", root);

    mkdir(d1, 0777);
    mkdir(d2, 0777);

    FILE *f = fopen(tmp_p, "wb");
    if (f) {
        PvMetaCacheHeader hdr = { PV_META_CACHE_MAGIC, PV_META_CACHE_VER, cnt, 0 };
        bool ok = (fwrite(&hdr, 1, sizeof(hdr), f) == sizeof(hdr)) &&
                  (fwrite(snap, sizeof(PvMetaCacheEntry), cnt, f) == cnt);
        fclose(f);
        if (ok) {
            remove(dst_p);
            rename(tmp_p, dst_p);
        } else {
            remove(tmp_p);
        }
    }
    free(snap);
}

static bool read_stratos_usb_state(VgcUsbStateFile *out) {
    if (!out) return false;
    FILE *f = fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return false;
    size_t rb = fread(out, 1, sizeof(VgcUsbStateFile), f);
    fclose(f);
    return (rb == sizeof(VgcUsbStateFile) &&
            out->magic == VGC_USB_STATE_MAGIC &&
            out->version == VGC_USB_STATE_VERSION);
}

static bool peek_stratos_usb_gen(u32 *out_gen) {
    FILE *f = fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return false;
    u32 hdr[3] = { 0, 0, 0 };
    size_t rb = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (rb == sizeof(hdr) && hdr[0] == VGC_USB_STATE_MAGIC && hdr[1] == VGC_USB_STATE_VERSION) {
        if (out_gen) *out_gen = hdr[2];
        return true;
    }
    return false;
}

static void unmount_stratos_usb_devoptabs_locked(void) {
    for (int i = 0; i < VGC_USB_MAX_VOLUMES; i++) {
        if (g_stratos_dev_mounted[i]) {
            char dev_name[16];
            snprintf(dev_name, sizeof(dev_name), "usb%d", i);
            fsdevUnmountDevice(dev_name);
            g_stratos_dev_mounted[i] = false;
        }
    }
    g_stratos_usable_count = 0;
    g_stratos_dev_gen = 0xFFFFFFFFu;
}

static void sync_stratos_usb_devoptabs_locked(void) {
    VgcUsbStateFile fresh;
    memset(&fresh, 0, sizeof(fresh));
    if (!read_stratos_usb_state(&fresh)) {
        g_stratos_usb_valid = false;
        unmount_stratos_usb_devoptabs_locked();
        return;
    }

    g_stratos_usb = fresh;
    g_stratos_usb_valid = true;
    g_stratos_last_gen = fresh.generation;

    if (!fresh.device_connected || !fresh.has_usable_usb) {
        unmount_stratos_usb_devoptabs_locked();
        return;
    }

    if (g_stratos_dev_gen == fresh.generation && g_stratos_usable_count > 0) {
        return;
    }

    unmount_stratos_usb_devoptabs_locked();

    u32 vcnt = fresh.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;

    for (u32 i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &fresh.volumes[i];
        if (!v->usable || v->mount_name[0] == '\0') continue;
        if (v->fs_type != VGC_USB_FS_EXFAT && v->fs_type != VGC_USB_FS_NTFS) continue;

        int vol_idx = (v->mount_name[3] >= '0' && v->mount_name[3] <= '7') ? (v->mount_name[3] - '0') : (int)i;
        if (vol_idx < 0 || vol_idx >= VGC_USB_MAX_VOLUMES) continue;

        char dev_name[16];
        char fsp_path[FS_MAX_PATH];
        memset(fsp_path, 0, sizeof(fsp_path));
        snprintf(dev_name, sizeof(dev_name), "usb%d", vol_idx);
        snprintf(fsp_path, sizeof(fsp_path), "@Usb%d:/", vol_idx);

        FsFileSystem usb_fs;
        memset(&usb_fs, 0, sizeof(usb_fs));
        Result rc = fsOpenFileSystemWithId(&usb_fs, 0, FsFileSystemType_ContentData,
                                           fsp_path, FsContentAttributes_None);
        if (R_SUCCEEDED(rc)) {
            if (fsdevMountDevice(dev_name, usb_fs) >= 0) {
                g_stratos_dev_mounted[vol_idx] = true;
                g_stratos_usable_map[g_stratos_usable_count++] = i;
            } else {
                fsFsClose(&usb_fs);
            }
        }
    }

    g_stratos_dev_gen = fresh.generation;
}

static void pv_hsfs_populate_cb(const UsbHsFsDevice *devices, u32 device_count, void *user_data) {
    (void)user_data;
    mutexLock(&g_storage_lock);
    if (!devices || device_count == 0) {
        g_hsfs_count = 0;
    } else {
        u32 n = device_count > PV_MAX_USB_DEVICES ? PV_MAX_USB_DEVICES : device_count;
        memcpy(g_hsfs_devices, devices, n * sizeof(UsbHsFsDevice));
        g_hsfs_count = n;
    }
    g_hsfs_changed = true;
    mutexUnlock(&g_storage_lock);
}

void pv_storage_init_early(void) {
    if (g_early_inited) return;
    mutexInit(&g_storage_lock);
    mutexInit(&g_meta_cache_lock);
    g_early_inited = true;
    g_backends_inited = false;
    g_stratos_mode = false;
    g_raw_sd_mounted = false;
    g_stratos_usb_valid = false;
    g_stratos_last_gen = 0xFFFFFFFFu;
    g_stratos_dev_gen = 0xFFFFFFFFu;
    g_stratos_usable_count = 0;
    g_hsfs_count = 0;
    g_hsfs_changed = false;
    g_hsfs_inited = false;
    g_last_poll_tick = 0;
}

bool pv_storage_is_inited(void) {
    mutexLock(&g_storage_lock);
    bool v = g_backends_inited;
    mutexUnlock(&g_storage_lock);
    return v;
}

bool pv_storage_init_backends(void) {
    pv_storage_init_early();

    mutexLock(&g_storage_lock);
    if (g_backends_inited) {
        mutexUnlock(&g_storage_lock);
        return true;
    }
    mutexUnlock(&g_storage_lock);

    /* 1. Open raw physical microSD (@SdRaw:/) via StratosNX fs.mitm to bypass USB overlay */
    char raw_path[FS_MAX_PATH];
    pv_make_fs_path(raw_path, "@SdRaw:/");
    FsFileSystem raw_sd;
    memset(&raw_sd, 0, sizeof(raw_sd));
    if (R_SUCCEEDED(fsOpenFileSystemWithId(&raw_sd, 0, FsFileSystemType_ContentData,
                                           raw_path, FsContentAttributes_None))) {
        if (fsdevMountDevice("sdraw", raw_sd) >= 0) {
            g_raw_sd_mounted = true;
        } else {
            fsFsClose(&raw_sd);
        }
    }

    /* 2. Load persistent NACP/icon cache in a single fast sequential read */
    pv_meta_cache_load();

    /* 3. Detect StratosNX native USB service (vgc_usb_state.bin) — never fight fs.mitm over usb:hs! */
    u32 gen = 0;
    if (peek_stratos_usb_gen(&gen)) {
        mutexLock(&g_storage_lock);
        g_stratos_mode = true;
        sync_stratos_usb_devoptabs_locked();
        g_backends_inited = true;
        mutexUnlock(&g_storage_lock);
        return true;
    }

    /* 4. Fallback to libusbhsfs only when StratosNX fs.mitm USB service is not present */
    usbHsFsSetPopulateCallback(pv_hsfs_populate_cb, NULL);
    Result rc = usbHsFsInitialize(0);
    mutexLock(&g_storage_lock);
    if (R_SUCCEEDED(rc)) {
        g_hsfs_inited = true;
        u32 cnt = usbHsFsGetMountedDeviceCount();
        if (cnt > 0) {
            u32 n = cnt > PV_MAX_USB_DEVICES ? PV_MAX_USB_DEVICES : cnt;
            g_hsfs_count = usbHsFsListMountedDevices(g_hsfs_devices, n);
        }
    }
    g_backends_inited = true;
    mutexUnlock(&g_storage_lock);
    return R_SUCCEEDED(rc);
}

void pv_storage_exit(void) {
    if (!g_early_inited) return;

    pv_storage_flush_meta_cache();

    mutexLock(&g_meta_cache_lock);
    free(g_meta_cache);
    g_meta_cache = NULL;
    g_meta_cache_count = 0;
    g_meta_cache_cap = 0;
    g_meta_cache_dirty = false;
    mutexUnlock(&g_meta_cache_lock);

    mutexLock(&g_storage_lock);
    unmount_stratos_usb_devoptabs_locked();
    g_backends_inited = false;
    mutexUnlock(&g_storage_lock);

    if (g_raw_sd_mounted) {
        fsdevUnmountDevice("sdraw");
        g_raw_sd_mounted = false;
    }
    if (g_hsfs_inited) {
        usbHsFsSetPopulateCallback(NULL, NULL);
        usbHsFsExit();
        g_hsfs_inited = false;
    }
}

void pv_storage_sync_mounts(void) {
    if (!g_stratos_mode) return;
    mutexLock(&g_storage_lock);
    sync_stratos_usb_devoptabs_locked();
    mutexUnlock(&g_storage_lock);
}

bool pv_storage_poll_usb_changed(void) {
    if (!pv_storage_is_inited()) return false;

    if (g_stratos_mode) {
        u64 now = armGetSystemTick();
        u64 freq = armGetSystemTickFreq();
        if (g_last_poll_tick != 0 && (now - g_last_poll_tick) < (freq * 750ULL / 1000ULL)) {
            return false;
        }
        g_last_poll_tick = now;

        u32 gen = 0;
        if (!peek_stratos_usb_gen(&gen)) return false;

        mutexLock(&g_storage_lock);
        bool changed = (gen != g_stratos_last_gen);
        mutexUnlock(&g_storage_lock);
        return changed;
    }

    mutexLock(&g_storage_lock);
    bool changed = g_hsfs_changed;
    g_hsfs_changed = false;
    mutexUnlock(&g_storage_lock);
    return changed;
}

bool pv_storage_is_stratos_mode(void) {
    return g_stratos_mode;
}

bool pv_storage_has_raw_sd(void) {
    return g_raw_sd_mounted;
}

u32 pv_storage_get_usb_count(void) {
    if (!g_early_inited) return 0;
    mutexLock(&g_storage_lock);
    u32 cnt = g_stratos_mode ? g_stratos_usable_count : g_hsfs_count;
    mutexUnlock(&g_storage_lock);
    return cnt;
}

bool pv_storage_eject_usb(u32 index) {
    if (g_stratos_mode) {
        mutexLock(&g_storage_lock);
        unmount_stratos_usb_devoptabs_locked();
        mutexUnlock(&g_storage_lock);
        return true;
    }
    UsbHsFsDevice dev;
    bool ok = false;
    mutexLock(&g_storage_lock);
    if (index < g_hsfs_count) {
        dev = g_hsfs_devices[index];
        ok = true;
    }
    mutexUnlock(&g_storage_lock);
    if (!ok) return false;
    return usbHsFsUnmountDevice(&dev, true);
}

static bool pv_contains_icase(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

bool pv_is_protected_app(const char *entry_name, const char *nacp_title) {
    if (entry_name && entry_name[0] == '.') return true;
    for (int i = 0; g_protected_names[i] != NULL; i++) {
        const char *pat = g_protected_names[i];
        if (entry_name && pv_contains_icase(entry_name, pat)) return true;
        if (nacp_title && pv_contains_icase(nacp_title, pat)) return true;
    }
    return false;
}

void pv_format_bytes(u64 bytes, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    if (bytes >= PV_GIB) {
        snprintf(out, out_size, "%.2f GB", (double)bytes / (double)PV_GIB);
    } else if (bytes >= PV_MIB) {
        snprintf(out, out_size, "%.1f MB", (double)bytes / (double)PV_MIB);
    } else if (bytes >= 1024ULL) {
        snprintf(out, out_size, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(out, out_size, "%llu B", (unsigned long long)bytes);
    }
}

static void pv_set_side_progress(PvScanStatus *prog, PvSide side, const char *stage, const char *item,
                                 bool set_total, u32 total, bool inc_scanned) {
    if (!prog) return;
    mutexLock(&prog->lock);
    if (side == PV_SIDE_SD) {
        if (stage) snprintf(prog->sd_stage, sizeof(prog->sd_stage), "%.127s", stage);
        if (item)  snprintf(prog->sd_item, sizeof(prog->sd_item), "%.127s", item);
        if (set_total) prog->sd_total = total;
        if (inc_scanned) prog->sd_scanned++;
    } else {
        if (stage) snprintf(prog->usb_stage, sizeof(prog->usb_stage), "%.127s", stage);
        if (item)  snprintf(prog->usb_item, sizeof(prog->usb_item), "%.127s", item);
        if (set_total) prog->usb_total = total;
        if (inc_scanned) prog->usb_scanned++;
    }
    mutexUnlock(&prog->lock);
}

/* Detect whether a file on sdmc: is projected by StratosNX UsbSwitchOverlayFileSystem
 * (fallback guard when running on an older package3 without @SdRaw:/). */
static bool pv_is_sdmc_file_usb_overlaid(const char *full_sdmc_path) {
    if (!full_sdmc_path || strncmp(full_sdmc_path, "sdmc:", 5) != 0) return false;
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
    if (!sd_fs) return false;

    const char *rel = full_sdmc_path + 5;
    if (rel[0] != '/') return false;

    char fs_path[FS_MAX_PATH];
    pv_make_fs_path(fs_path, rel);

    FsTimeStampRaw ts;
    memset(&ts, 0, sizeof(ts));
    if (R_SUCCEEDED(fsFsGetFileTimeStampRaw(sd_fs, fs_path, &ts))) {
        const u64 kSyntheticEpoch = 1704067200ULL;
        if (ts.created == kSyntheticEpoch &&
            ts.modified == kSyntheticEpoch &&
            ts.accessed == kSyntheticEpoch &&
            ts.is_valid == 0) {
            return true;
        }
    }
    return false;
}

/* ---- Fast 1/4-scale JPEG icon decoding via libjpeg ---- */
struct pv_jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf setjmp_buf;
};

static void pv_jpeg_error_exit(j_common_ptr cinfo) {
    struct pv_jpeg_err *err = (struct pv_jpeg_err *)cinfo->err;
    longjmp(err->setjmp_buf, 1);
}

static bool pv_decode_jpeg_to_icon64(const u8 *data, size_t size, u32 *out_rgba) {
    if (!data || size < 16 || !out_rgba) return false;

    struct jpeg_decompress_struct cinfo;
    struct pv_jpeg_err jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = pv_jpeg_error_exit;

    u8 *rgb_buf = NULL;
    if (setjmp(jerr.setjmp_buf)) {
        jpeg_destroy_decompress(&cinfo);
        free(rgb_buf);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (const unsigned char *)data, (unsigned long)size);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    cinfo.out_color_space     = JCS_RGB;
    cinfo.dct_method          = JDCT_FASTEST;
    cinfo.do_fancy_upsampling = FALSE;
    cinfo.scale_num           = 1;

    /* Standard Switch NRO icons are 256x256 -> scale_denom=4 decodes directly to 64x64 (~10x faster!) */
    if (cinfo.image_width >= PV_ICON_DIM * 4 && cinfo.image_height >= PV_ICON_DIM * 4) {
        cinfo.scale_denom = 4;
    } else if (cinfo.image_width >= PV_ICON_DIM * 2 && cinfo.image_height >= PV_ICON_DIM * 2) {
        cinfo.scale_denom = 2;
    } else {
        cinfo.scale_denom = 1;
    }

    jpeg_start_decompress(&cinfo);

    u32 w = cinfo.output_width;
    u32 h = cinfo.output_height;
    if (w == 0 || h == 0 || w > 1024 || h > 1024) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    size_t row_stride = (size_t)w * 3;
    rgb_buf = (u8 *)malloc(row_stride * h);
    if (!rgb_buf) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    while (cinfo.output_scanline < h) {
        u8 *rowptr = rgb_buf + (size_t)cinfo.output_scanline * row_stride;
        jpeg_read_scanlines(&cinfo, &rowptr, 1);
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    if (w == PV_ICON_DIM && h == PV_ICON_DIM) {
        /* Fast 1:1 RGBA pack without resampling overhead */
        for (u32 i = 0; i < PV_ICON_DIM * PV_ICON_DIM; i++) {
            const u8 *p = rgb_buf + (size_t)i * 3;
            out_rgba[i] = (0xFFu << 24) | ((u32)p[2] << 16) | ((u32)p[1] << 8) | (u32)p[0];
        }
    } else {
        for (u32 dy = 0; dy < PV_ICON_DIM; dy++) {
            u32 sy0 = (dy * h) / PV_ICON_DIM;
            u32 sy1 = ((dy + 1) * h) / PV_ICON_DIM;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > h) sy1 = h;

            for (u32 dx = 0; dx < PV_ICON_DIM; dx++) {
                u32 sx0 = (dx * w) / PV_ICON_DIM;
                u32 sx1 = ((dx + 1) * w) / PV_ICON_DIM;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sx1 > w) sx1 = w;

                u32 r = 0, g = 0, b = 0, cnt = 0;
                for (u32 sy = sy0; sy < sy1; sy++) {
                    const u8 *row = rgb_buf + (size_t)sy * row_stride;
                    for (u32 sx = sx0; sx < sx1; sx++) {
                        r += row[sx * 3 + 0];
                        g += row[sx * 3 + 1];
                        b += row[sx * 3 + 2];
                        cnt++;
                    }
                }
                if (cnt == 0) cnt = 1;
                u8 R = (u8)(r / cnt);
                u8 G = (u8)(g / cnt);
                u8 B = (u8)(b / cnt);
                out_rgba[dy * PV_ICON_DIM + dx] = (0xFFu << 24) | ((u32)B << 16) | ((u32)G << 8) | (u32)R;
            }
        }
    }

    free(rgb_buf);
    return true;
}

typedef struct __attribute__((packed)) {
    u32 magic;
    u32 version;
    u64 icon_offset;
    u64 icon_size;
    u64 nacp_offset;
    u64 nacp_size;
    u64 romfs_offset;
    u64 romfs_size;
} PvAsetHeader;

static void pv_extract_nacp_fields(const NacpStruct *nacp, PvAppEntry *entry) {
    NacpLanguageEntry *lang = NULL;
    if (R_SUCCEEDED(nacpGetLanguageEntry((NacpStruct *)nacp, &lang)) && lang && lang->name[0] != '\0') {
        snprintf(entry->display_name, sizeof(entry->display_name), "%.255s", lang->name);
        snprintf(entry->author, sizeof(entry->author), "%.127s", lang->author);
    } else {
        for (int i = 0; i < 16; i++) {
            if (nacp->lang[i].name[0] != '\0') {
                snprintf(entry->display_name, sizeof(entry->display_name), "%.255s", nacp->lang[i].name);
                snprintf(entry->author, sizeof(entry->author), "%.127s", nacp->lang[i].author);
                break;
            }
        }
    }
    if (nacp->display_version[0] != '\0') {
        snprintf(entry->version, sizeof(entry->version), "%.31s", nacp->display_version);
    }
}

/* Native FsFile NRO metadata parser (zero stdio buffering/seek overhead) with fopen fallback */
static void pv_parse_nro_metadata(const char *nro_path, PvAppEntry *entry) {
    const char *colon = strchr(nro_path, ':');
    FsFileSystem *fs = NULL;
    if (colon && (size_t)(colon - nro_path) < 16 && colon[1] == '/') {
        char dev[16];
        size_t dlen = (size_t)(colon - nro_path);
        memcpy(dev, nro_path, dlen);
        dev[dlen] = '\0';
        fs = fsdevGetDeviceFileSystem(dev);
    }

    if (fs) {
        char fs_path[FS_MAX_PATH];
        pv_make_fs_path(fs_path, colon + 1);
        FsFile f;
        if (R_FAILED(fsFsOpenFile(fs, fs_path, FsOpenMode_Read, &f))) return;

        u8 hdr[0x20];
        u64 got = 0;
        if (R_FAILED(fsFileRead(&f, 0, hdr, sizeof(hdr), FsReadOption_None, &got)) || got != sizeof(hdr)) {
            fsFileClose(&f);
            return;
        }
        if (memcmp(hdr + 0x10, "NRO0", 4) != 0) {
            fsFileClose(&f);
            return;
        }

        u32 nro_size = 0;
        memcpy(&nro_size, hdr + 0x18, sizeof(u32));

        PvAsetHeader aset;
        if (R_FAILED(fsFileRead(&f, (s64)nro_size, &aset, sizeof(aset), FsReadOption_None, &got)) ||
            got != sizeof(aset) || memcmp(&aset.magic, "ASET", 4) != 0) {
            fsFileClose(&f);
            return;
        }

        if (aset.nacp_size >= sizeof(NacpStruct) && aset.nacp_size <= 0x10000) {
            NacpStruct *nacp = (NacpStruct *)calloc(1, sizeof(NacpStruct));
            if (nacp) {
                if (R_SUCCEEDED(fsFileRead(&f, (s64)nro_size + (s64)aset.nacp_offset,
                                           nacp, sizeof(NacpStruct), FsReadOption_None, &got)) &&
                    got == sizeof(NacpStruct)) {
                    pv_extract_nacp_fields(nacp, entry);
                }
                free(nacp);
            }
        }

        if (aset.icon_size > 16 && aset.icon_size <= 256 * 1024) {
            u8 *jpg = (u8 *)malloc((size_t)aset.icon_size);
            if (jpg) {
                if (R_SUCCEEDED(fsFileRead(&f, (s64)nro_size + (s64)aset.icon_offset,
                                           jpg, (u64)aset.icon_size, FsReadOption_None, &got)) &&
                    got == (u64)aset.icon_size) {
                    entry->has_icon = pv_decode_jpeg_to_icon64(jpg, (size_t)aset.icon_size, entry->icon_rgba);
                }
                free(jpg);
            }
        }

        fsFileClose(&f);
        return;
    }

    /* POSIX fallback (e.g. libusbhsfs ums0:) */
    FILE *f = fopen(nro_path, "rb");
    if (!f) return;
    setvbuf(f, NULL, _IONBF, 0);

    u8 hdr[0x20];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || memcmp(hdr + 0x10, "NRO0", 4) != 0) {
        fclose(f);
        return;
    }

    u32 nro_size = 0;
    memcpy(&nro_size, hdr + 0x18, sizeof(u32));
    if (fseeko(f, (off_t)nro_size, SEEK_SET) != 0) {
        fclose(f);
        return;
    }

    PvAsetHeader aset;
    if (fread(&aset, 1, sizeof(aset), f) != sizeof(aset) || memcmp(&aset.magic, "ASET", 4) != 0) {
        fclose(f);
        return;
    }

    if (aset.nacp_size >= sizeof(NacpStruct) && aset.nacp_size <= 0x10000) {
        if (fseeko(f, (off_t)nro_size + (off_t)aset.nacp_offset, SEEK_SET) == 0) {
            NacpStruct *nacp = (NacpStruct *)calloc(1, sizeof(NacpStruct));
            if (nacp) {
                if (fread(nacp, 1, sizeof(NacpStruct), f) == sizeof(NacpStruct)) {
                    pv_extract_nacp_fields(nacp, entry);
                }
                free(nacp);
            }
        }
    }

    if (aset.icon_size > 16 && aset.icon_size <= 256 * 1024) {
        if (fseeko(f, (off_t)nro_size + (off_t)aset.icon_offset, SEEK_SET) == 0) {
            u8 *jpg = (u8 *)malloc((size_t)aset.icon_size);
            if (jpg) {
                if (fread(jpg, 1, (size_t)aset.icon_size, f) == (size_t)aset.icon_size) {
                    entry->has_icon = pv_decode_jpeg_to_icon64(jpg, (size_t)aset.icon_size, entry->icon_rgba);
                }
                free(jpg);
            }
        }
    }

    fclose(f);
}

static bool pv_has_nro_ext(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    return (len > 4 && strcasecmp(name + len - 4, ".nro") == 0);
}

/* ---- Iterative BFS queue for zero-stack-overflow, 1-handle-at-a-time traversal ---- */
typedef struct {
    char path[FS_MAX_PATH];
    int  depth;
} PvDirNode;

typedef struct {
    PvDirNode *items;
    size_t     head;
    size_t     tail;
    size_t     cap;
} PvDirQueue;

static bool pv_dir_queue_push(PvDirQueue *q, const char *path, int depth) {
    if (q->tail >= PV_MAX_DIR_QUEUE) return false;
    if (q->tail >= q->cap) {
        size_t new_cap = (q->cap == 0) ? 128 : (q->cap * 2);
        if (new_cap > PV_MAX_DIR_QUEUE) new_cap = PV_MAX_DIR_QUEUE;
        PvDirNode *nb = (PvDirNode *)realloc(q->items, new_cap * sizeof(PvDirNode));
        if (!nb) return false;
        q->items = nb;
        q->cap = new_cap;
    }
    PvDirNode *nd = &q->items[q->tail++];
    snprintf(nd->path, sizeof(nd->path), "%s", path);
    nd->depth = depth;
    return true;
}

/* Ultra-fast native FsFileSystem batched BFS scanner:
 * - Reads 64 FsDirectoryEntry items per single IPC call (type + exact 64-bit file_size included!)
 * - ZERO stat() calls, ZERO fsFsOpenFile() calls, ZERO ExFatBuildExtentsLocked() calls
 * - At most 1 FsDir open at any moment
 * - BFS early-prunes any folder that has no .nro at depth 0 or 1 (never scans deep non-app folders!) */
static bool pv_scan_dir_fs_bfs(FsFileSystem *fs,
                               const char *mount_root,
                               const char *rel_root,
                               bool filter_usb_overlay,
                               u64 *total_bytes,
                               u64 *max_file_bytes,
                               u32 *file_count,
                               char *found_nro,
                               size_t found_nro_size,
                               u64 *found_nro_bytes,
                               const char *preferred_folder_name,
                               FsDirectoryEntry *batch_buf,
                               size_t batch_cap,
                               PvDirQueue *q) {
    q->head = 0;
    q->tail = 0;
    pv_dir_queue_push(q, rel_root, 0);

    bool overlay_checked = false;

    while (q->head < q->tail) {
        PvDirNode cur = q->items[q->head++];

        /* BFS guarantees all depth 0 and depth 1 dirs are scanned before any depth >= 2 dir.
         * If no .nro was found in depth 0..1, this folder is not a Homebrew app -> abort immediately! */
        if (cur.depth >= 2) {
            if (found_nro[0] == '\0') {
                return false;
            }
            if (filter_usb_overlay && !overlay_checked) {
                overlay_checked = true;
                if (pv_is_sdmc_file_usb_overlaid(found_nro)) {
                    found_nro[0] = '\0';
                    return false;
                }
            }
        }

        char fs_path[FS_MAX_PATH];
        pv_make_fs_path(fs_path, cur.path);

        FsDir dir;
        if (R_FAILED(fsFsOpenDirectory(fs, fs_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir))) {
            continue;
        }

        while (true) {
            s64 read_cnt = 0;
            Result rc = fsDirRead(&dir, &read_cnt, batch_cap, batch_buf);
            if (R_FAILED(rc) || read_cnt <= 0) break;

            for (s64 i = 0; i < read_cnt; i++) {
                const FsDirectoryEntry *de = &batch_buf[i];
                if (de->name[0] == '\0') continue;

                if (de->type == FsDirEntryType_Dir) {
                    if (cur.depth < 16) {
                        char child_rel[FS_MAX_PATH];
                        int n = snprintf(child_rel, sizeof(child_rel), "%s/%s", cur.path, de->name);
                        if (n > 0 && (size_t)n < sizeof(child_rel)) {
                            pv_dir_queue_push(q, child_rel, cur.depth + 1);
                        }
                    }
                } else if (de->type == FsDirEntryType_File) {
                    u64 sz = (de->file_size > 0) ? (u64)de->file_size : 0ULL;
                    *total_bytes += sz;
                    if (sz > *max_file_bytes) *max_file_bytes = sz;
                    (*file_count)++;

                    if (cur.depth <= 1 && pv_has_nro_ext(de->name)) {
                        bool take = (found_nro[0] == '\0') ||
                                    (preferred_folder_name && pv_contains_icase(de->name, preferred_folder_name));
                        if (take) {
                            snprintf(found_nro, found_nro_size, "%s%s/%s", mount_root, cur.path, de->name);
                            if (found_nro_bytes) *found_nro_bytes = sz;
                        }
                    }
                }
            }
        }

        fsDirClose(&dir);
    }

    if (found_nro[0] == '\0') return false;
    if (filter_usb_overlay && !overlay_checked && pv_is_sdmc_file_usb_overlaid(found_nro)) {
        found_nro[0] = '\0';
        return false;
    }
    return true;
}

/* POSIX fallback BFS scanner (only used for libusbhsfs ums0: when StratosNX fs.mitm is not present) */
static bool pv_scan_dir_posix_bfs(const char *full_root,
                                  u64 *total_bytes,
                                  u64 *max_file_bytes,
                                  u32 *file_count,
                                  char *found_nro,
                                  size_t found_nro_size,
                                  u64 *found_nro_bytes,
                                  const char *preferred_folder_name,
                                  PvDirQueue *q) {
    q->head = 0;
    q->tail = 0;
    pv_dir_queue_push(q, full_root, 0);

    while (q->head < q->tail) {
        PvDirNode cur = q->items[q->head++];
        if (cur.depth >= 2 && found_nro[0] == '\0') {
            return false;
        }

        DIR *dir = opendir(cur.path);
        if (!dir) continue;

        struct dirent *ent;
        char child[FS_MAX_PATH];
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            int n = snprintf(child, sizeof(child), "%s/%s", cur.path, ent->d_name);
            if (n < 0 || (size_t)n >= sizeof(child)) continue;

            bool is_dir = false;
            bool is_reg = false;
            u64  sz = 0;

            if (ent->d_type == DT_DIR) {
                is_dir = true;
            } else {
                struct stat st;
                if (stat(child, &st) != 0) continue;
                is_dir = S_ISDIR(st.st_mode);
                is_reg = S_ISREG(st.st_mode);
                sz = is_reg ? (u64)st.st_size : 0ULL;
            }

            if (is_dir) {
                if (cur.depth < 16) {
                    pv_dir_queue_push(q, child, cur.depth + 1);
                }
            } else if (is_reg) {
                *total_bytes += sz;
                if (sz > *max_file_bytes) *max_file_bytes = sz;
                (*file_count)++;

                if (cur.depth <= 1 && pv_has_nro_ext(ent->d_name)) {
                    bool take = (found_nro[0] == '\0') ||
                                (preferred_folder_name && pv_contains_icase(ent->d_name, preferred_folder_name));
                    if (take) {
                        snprintf(found_nro, found_nro_size, "%s", child);
                        if (found_nro_bytes) *found_nro_bytes = sz;
                    }
                }
            }
        }
        closedir(dir);
    }

    return (found_nro[0] != '\0');
}

static void pv_query_space_safe(const char *mount_root, const char *dev_name, u64 fallback_cap,
                                u64 *out_total, u64 *out_free) {
    *out_total = 0;
    *out_free = 0;

    /* Fast path: query FsFileSystem directly (skips POSIX statvfs wrapper overhead) */
    if (dev_name && dev_name[0]) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem(dev_name);
        if (fs) {
            char root_p[FS_MAX_PATH];
            pv_make_fs_path(root_p, "/");
            s64 t_sz = 0, f_sz = 0;
            if (R_SUCCEEDED(fsFsGetTotalSpace(fs, root_p, &t_sz)) &&
                R_SUCCEEDED(fsFsGetFreeSpace(fs, root_p, &f_sz)) && t_sz > 0) {
                *out_total = (u64)t_sz;
                *out_free  = (f_sz > 0 && (u64)f_sz <= *out_total) ? (u64)f_sz : 0;
                return;
            }
        }
    }

    char root_slash[80];
    snprintf(root_slash, sizeof(root_slash), "%s/", mount_root);
    struct statvfs vfs;
    if (statvfs(root_slash, &vfs) == 0 && vfs.f_blocks > 0 && vfs.f_frsize > 0) {
        *out_total = (u64)vfs.f_blocks * (u64)vfs.f_frsize;
        *out_free  = (u64)vfs.f_bavail * (u64)vfs.f_frsize;
        return;
    }

    if (fallback_cap > 0) {
        *out_total = fallback_cap;
    }
}

typedef struct {
    char name[PV_NAME_MAX];
    bool is_dir;
    u64  file_size;
} PvTopEntry;

static void pv_scan_switch_root_catalog(PvRawCatalog *cat,
                                        PvSide side,
                                        const char *dev_name,
                                        bool filter_usb_overlay,
                                        const char *stage_name,
                                        PvScanStatus *progress) {
    cat->raw_app_count = 0;
    cat->base_protected_count = 0;
    cat->top_name_count = 0;
    if (!cat->available) return;

    FsFileSystem *fs = (dev_name && dev_name[0]) ? fsdevGetDeviceFileSystem(dev_name) : NULL;
    pv_set_side_progress(progress, side, stage_name, "/switch", true, 0, false);

    PvTopEntry *top_list = (PvTopEntry *)calloc(PV_MAX_APPS, sizeof(PvTopEntry));
    if (!top_list) return;
    u32 top_count = 0;

    FsDirectoryEntry *batch_buf = NULL;
    if (fs) {
        batch_buf = (FsDirectoryEntry *)malloc(PV_FS_BATCH_SIZE * sizeof(FsDirectoryEntry));
        if (!batch_buf) {
            free(top_list);
            return;
        }

        char sw_path[FS_MAX_PATH];
        pv_make_fs_path(sw_path, "/switch");
        FsDir top_dir;
        if (R_SUCCEEDED(fsFsOpenDirectory(fs, sw_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &top_dir))) {
            while (top_count < PV_MAX_APPS) {
                s64 read_cnt = 0;
                Result rc = fsDirRead(&top_dir, &read_cnt, PV_FS_BATCH_SIZE, batch_buf);
                if (R_FAILED(rc) || read_cnt <= 0) break;
                for (s64 i = 0; i < read_cnt && top_count < PV_MAX_APPS; i++) {
                    const FsDirectoryEntry *de = &batch_buf[i];
                    if (de->name[0] == '\0') continue;
                    PvTopEntry *te = &top_list[top_count++];
                    snprintf(te->name, sizeof(te->name), "%.255s", de->name);
                    te->is_dir    = (de->type == FsDirEntryType_Dir);
                    te->file_size = (!te->is_dir && de->file_size > 0) ? (u64)de->file_size : 0ULL;
                }
            }
            fsDirClose(&top_dir);
        }
    } else {
        char switch_dir[128];
        snprintf(switch_dir, sizeof(switch_dir), "%s/switch", cat->mount_root);
        DIR *dir = opendir(switch_dir);
        if (dir) {
            struct dirent *ent;
            while ((ent = readdir(dir)) != NULL && top_count < PV_MAX_APPS) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                PvTopEntry *te = &top_list[top_count];
                snprintf(te->name, sizeof(te->name), "%.255s", ent->d_name);
                if (ent->d_type == DT_DIR) {
                    te->is_dir = true;
                    te->file_size = 0;
                    top_count++;
                } else {
                    char full[PV_PATH_MAX];
                    int fn = snprintf(full, sizeof(full), "%s/%s", switch_dir, ent->d_name);
                    if (fn < 0 || (size_t)fn >= sizeof(full)) continue;
                    struct stat st;
                    if (stat(full, &st) == 0) {
                        te->is_dir = S_ISDIR(st.st_mode);
                        te->file_size = S_ISREG(st.st_mode) ? (u64)st.st_size : 0ULL;
                        top_count++;
                    }
                }
            }
            closedir(dir);
        }
    }

    /* Record all top-level names for 0-I/O cross-checking */
    for (u32 i = 0; i < top_count && cat->top_name_count < PV_MAX_APPS; i++) {
        snprintf(cat->top_names[cat->top_name_count++], PV_NAME_MAX, "%.255s", top_list[i].name);
    }

    pv_set_side_progress(progress, side, stage_name, "", true, top_count, false);

    PvDirQueue q = { NULL, 0, 0, 0 };

    for (u32 i = 0; i < top_count && cat->raw_app_count < PV_MAX_APPS; i++) {
        const PvTopEntry *te = &top_list[i];

        char item_lbl[128];
        snprintf(item_lbl, sizeof(item_lbl), "/switch/%.110s", te->name);
        pv_set_side_progress(progress, side, stage_name, item_lbl, false, 0, true);

        if (te->name[0] == '.') {
            cat->base_protected_count++;
            continue;
        }

        bool is_dir = te->is_dir;
        bool is_file_nro = (!is_dir && pv_has_nro_ext(te->name));
        if (!is_dir && !is_file_nro) continue;

        if (pv_is_protected_app(te->name, NULL)) {
            cat->base_protected_count++;
            continue;
        }

        PvRawAppEntry item;
        memset(&item, 0, sizeof(item));
        snprintf(item.entry_name, sizeof(item.entry_name), "%.255s", te->name);
        snprintf(item.display_name, sizeof(item.display_name), "%.255s", te->name);
        snprintf(item.full_path, sizeof(item.full_path), "%s/switch/%s", cat->mount_root, te->name);
        item.is_directory = is_dir;

        if (is_dir) {
            bool ok = false;
            if (fs) {
                char rel_root[FS_MAX_PATH];
                int n = snprintf(rel_root, sizeof(rel_root), "/switch/%s", te->name);
                if (n > 0 && (size_t)n < sizeof(rel_root)) {
                    ok = pv_scan_dir_fs_bfs(fs, cat->mount_root, rel_root, filter_usb_overlay,
                                            &item.total_bytes, &item.max_file_bytes, &item.file_count,
                                            item.nro_path, sizeof(item.nro_path), &item.nro_file_size,
                                            te->name, batch_buf, PV_FS_BATCH_SIZE, &q);
                }
            } else {
                ok = pv_scan_dir_posix_bfs(item.full_path,
                                           &item.total_bytes, &item.max_file_bytes, &item.file_count,
                                           item.nro_path, sizeof(item.nro_path), &item.nro_file_size,
                                           te->name, &q);
            }
            if (!ok || item.nro_path[0] == '\0') continue;
        } else {
            item.total_bytes    = te->file_size;
            item.max_file_bytes = te->file_size;
            item.nro_file_size  = te->file_size;
            item.file_count     = 1;
            snprintf(item.nro_path, sizeof(item.nro_path), "%s", item.full_path);
            size_t dlen = strlen(item.display_name);
            if (dlen > 4) item.display_name[dlen - 4] = '\0';

            if (filter_usb_overlay && pv_is_sdmc_file_usb_overlaid(item.nro_path)) {
                continue;
            }
        }

        cat->apps[cat->raw_app_count++] = item;
    }

    free(q.items);
    free(batch_buf);
    free(top_list);
}

void pv_storage_scan_sd_catalog(PvRawCatalog *sd_cat, PvScanStatus *progress) {
    memset(sd_cat, 0, sizeof(*sd_cat));
    sd_cat->available       = true;
    sd_cat->writable        = true;
    sd_cat->is_fat32        = true;
    sd_cat->is_stratos_mitm = g_stratos_mode;
    sd_cat->raw_sd_active   = g_raw_sd_mounted;

    const char *dev_name = g_raw_sd_mounted ? "sdraw" : "sdmc";
    snprintf(sd_cat->mount_root, sizeof(sd_cat->mount_root), "%s:", dev_name);
    snprintf(sd_cat->label, sizeof(sd_cat->label), "microSD (/switch)");
    snprintf(sd_cat->fs_type_str, sizeof(sd_cat->fs_type_str), g_raw_sd_mounted ? "SD-RAW" : "SDMC");

    pv_set_side_progress(progress, PV_SIDE_SD, "Escaneando microSD...", "Consultando espacio libre...", false, 0, false);
    pv_query_space_safe(sd_cat->mount_root, dev_name, 0, &sd_cat->total_bytes, &sd_cat->free_bytes);

    bool need_overlay_filter = (!g_raw_sd_mounted && g_stratos_mode);
    pv_scan_switch_root_catalog(sd_cat, PV_SIDE_SD, dev_name, need_overlay_filter, "Escaneando microSD...", progress);
}

void pv_storage_scan_usb_catalog(PvRawCatalog *usb_cat, u32 usb_idx, PvScanStatus *progress) {
    memset(usb_cat, 0, sizeof(*usb_cat));
    usb_cat->is_stratos_mitm = g_stratos_mode;

    if (g_stratos_mode) {
        mutexLock(&g_storage_lock);
        bool valid      = g_stratos_usb_valid;
        u32 usable_cnt  = g_stratos_usable_count;
        bool has_fat32  = (valid && g_stratos_usb.has_fat32_usb != 0);
        char fat32_name[64];
        snprintf(fat32_name, sizeof(fat32_name), "%.63s", valid ? g_stratos_usb.fat32_device_name : "");

        VgcUsbVolumeInfo vol;
        memset(&vol, 0, sizeof(vol));
        bool has_vol = false;
        if (valid && usable_cnt > 0) {
            if (usb_idx >= usable_cnt) usb_idx = 0;
            u32 raw_idx = g_stratos_usable_map[usb_idx];
            if (raw_idx < VGC_USB_MAX_VOLUMES) {
                vol = g_stratos_usb.volumes[raw_idx];
                has_vol = true;
            }
        }
        mutexUnlock(&g_storage_lock);

        if (!has_vol) {
            usb_cat->available = false;
            usb_cat->has_fat32_rejected_usb = has_fat32;
            snprintf(usb_cat->fat32_usb_name, sizeof(usb_cat->fat32_usb_name), "%.63s", fat32_name);
            snprintf(usb_cat->label, sizeof(usb_cat->label),
                     has_fat32 ? "USB en FAT32 (no soportado)" : "USB no conectado");
            return;
        }

        int vol_num = (vol.mount_name[3] >= '0' && vol.mount_name[3] <= '7') ? (vol.mount_name[3] - '0') : 0;
        char dev_name[16];
        snprintf(dev_name, sizeof(dev_name), "usb%d", vol_num);

        usb_cat->available = true;
        usb_cat->writable  = (vol.fs_type == VGC_USB_FS_EXFAT);
        usb_cat->is_fat32  = false;
        snprintf(usb_cat->mount_root, sizeof(usb_cat->mount_root), "usb%d:", vol_num);
        snprintf(usb_cat->fs_type_str, sizeof(usb_cat->fs_type_str), "%s", vgcUsbFsTypeToString(vol.fs_type));

        if (vol.label[0] != '\0') {
            snprintf(usb_cat->label, sizeof(usb_cat->label), "%.80s (usb%d:)", vol.label, vol_num);
        } else {
            snprintf(usb_cat->label, sizeof(usb_cat->label), "Unidad USB (usb%d:)", vol_num);
        }

        char stage[128];
        snprintf(stage, sizeof(stage), "Escaneando USB (%s [%s])...", usb_cat->mount_root, usb_cat->fs_type_str);
        pv_set_side_progress(progress, PV_SIDE_USB, stage, "Consultando espacio libre...", false, 0, false);

        pv_query_space_safe(usb_cat->mount_root, dev_name, vol.capacity_bytes,
                            &usb_cat->total_bytes, &usb_cat->free_bytes);

        pv_scan_switch_root_catalog(usb_cat, PV_SIDE_USB, dev_name, false, stage, progress);
        return;
    }

    /* Fallback libusbhsfs mode */
    UsbHsFsDevice dev;
    bool ok = false;
    mutexLock(&g_storage_lock);
    if (g_hsfs_count > 0) {
        if (usb_idx >= g_hsfs_count) usb_idx = 0;
        dev = g_hsfs_devices[usb_idx];
        ok = true;
    }
    mutexUnlock(&g_storage_lock);

    if (!ok) {
        usb_cat->available = false;
        snprintf(usb_cat->label, sizeof(usb_cat->label), "USB no conectado");
        return;
    }

    usb_cat->available = true;
    usb_cat->writable = (!dev.write_protect) && ((dev.flags & UsbHsFsMountFlags_ReadOnly) == 0);
    usb_cat->is_fat32 = (dev.fs_type == UsbHsFsDeviceFileSystemType_FAT32 ||
                         dev.fs_type == UsbHsFsDeviceFileSystemType_FAT16 ||
                         dev.fs_type == UsbHsFsDeviceFileSystemType_FAT12);

    snprintf(usb_cat->mount_root, sizeof(usb_cat->mount_root), "%s", dev.name);
    snprintf(usb_cat->fs_type_str, sizeof(usb_cat->fs_type_str), "%s", LIBUSBHSFS_FS_TYPE_STR(dev.fs_type));

    if (dev.product_name[0] != '\0') {
        snprintf(usb_cat->label, sizeof(usb_cat->label), "%.80s (%s)", dev.product_name, dev.name);
    } else if (dev.manufacturer[0] != '\0') {
        snprintf(usb_cat->label, sizeof(usb_cat->label), "%.80s (%s)", dev.manufacturer, dev.name);
    } else {
        snprintf(usb_cat->label, sizeof(usb_cat->label), "Unidad USB (%s)", dev.name);
    }

    char stage[128];
    snprintf(stage, sizeof(stage), "Escaneando USB (%s [%s])...", usb_cat->mount_root, usb_cat->fs_type_str);
    pv_set_side_progress(progress, PV_SIDE_USB, stage, "Consultando espacio libre...", false, 0, false);

    pv_query_space_safe(usb_cat->mount_root, NULL, dev.capacity, &usb_cat->total_bytes, &usb_cat->free_bytes);
    pv_scan_switch_root_catalog(usb_cat, PV_SIDE_USB, NULL, false, stage, progress);
}

static int pv_cmp_apps_desc(const void *a, const void *b) {
    const PvAppEntry *ea = (const PvAppEntry *)a;
    const PvAppEntry *eb = (const PvAppEntry *)b;
    if (eb->total_bytes > ea->total_bytes) return 1;
    if (eb->total_bytes < ea->total_bytes) return -1;
    return strcasecmp(ea->display_name, eb->display_name);
}

void pv_storage_apply_filter(PvRawCatalog *cat, PvStoragePane *out_pane,
                             PvFilterMode filter, bool bypass_meta_cache) {
    memset(out_pane, 0, sizeof(*out_pane));
    if (!cat) return;

    out_pane->available              = cat->available;
    out_pane->writable               = cat->writable;
    out_pane->is_fat32               = cat->is_fat32;
    out_pane->is_stratos_mitm        = cat->is_stratos_mitm;
    out_pane->raw_sd_active          = cat->raw_sd_active;
    out_pane->has_fat32_rejected_usb = cat->has_fat32_rejected_usb;
    snprintf(out_pane->fat32_usb_name, sizeof(out_pane->fat32_usb_name), "%.63s", cat->fat32_usb_name);
    snprintf(out_pane->mount_root, sizeof(out_pane->mount_root), "%.63s", cat->mount_root);
    snprintf(out_pane->label, sizeof(out_pane->label), "%.127s", cat->label);
    snprintf(out_pane->fs_type_str, sizeof(out_pane->fs_type_str), "%.15s", cat->fs_type_str);
    out_pane->total_bytes            = cat->total_bytes;
    out_pane->free_bytes             = cat->free_bytes;
    out_pane->hidden_protected_count = cat->base_protected_count;

    if (!cat->available) return;

    u64 min_bytes = pv_filter_min_bytes(filter);

    for (u32 i = 0; i < cat->raw_app_count && out_pane->app_count < PV_MAX_APPS; i++) {
        PvRawAppEntry *r = &cat->apps[i];
        if (r->is_protected) {
            out_pane->hidden_protected_count++;
            continue;
        }
        if (r->total_bytes < min_bytes) {
            out_pane->hidden_small_count++;
            continue;
        }

        PvAppEntry *dst = &out_pane->apps[out_pane->app_count];
        memset(dst, 0, sizeof(*dst));
        snprintf(dst->display_name, sizeof(dst->display_name), "%.255s", r->display_name);
        snprintf(dst->author, sizeof(dst->author), "%.127s", r->author);
        snprintf(dst->version, sizeof(dst->version), "%.31s", r->version);
        snprintf(dst->entry_name, sizeof(dst->entry_name), "%.255s", r->entry_name);
        snprintf(dst->full_path, sizeof(dst->full_path), "%s", r->full_path);
        snprintf(dst->nro_path, sizeof(dst->nro_path), "%s", r->nro_path);
        dst->is_directory   = r->is_directory;
        dst->nro_file_size  = r->nro_file_size;
        dst->total_bytes    = r->total_bytes;
        dst->max_file_bytes = r->max_file_bytes;
        dst->file_count     = r->file_count;

        bool hit = false;
        if (!bypass_meta_cache) {
            hit = pv_meta_cache_lookup(r->nro_path, r->nro_file_size, r, dst);
        }
        if (!hit) {
            pv_parse_nro_metadata(r->nro_path, dst);
            snprintf(r->display_name, sizeof(r->display_name), "%.255s", dst->display_name);
            snprintf(r->author, sizeof(r->author), "%.127s", dst->author);
            snprintf(r->version, sizeof(r->version), "%.31s", dst->version);
            r->meta_loaded = true;
            pv_meta_cache_store(r->nro_path, r->nro_file_size, dst);
        }

        if (pv_is_protected_app(r->entry_name, dst->display_name)) {
            r->is_protected = true;
            out_pane->hidden_protected_count++;
            continue;
        }

        out_pane->app_count++;
    }

    if (out_pane->app_count > 1) {
        qsort(out_pane->apps, out_pane->app_count, sizeof(PvAppEntry), pv_cmp_apps_desc);
    }
}

static bool pv_catalog_has_top_name(const PvRawCatalog *cat, const char *name) {
    if (!cat || !cat->available || !name) return false;
    for (u32 i = 0; i < cat->top_name_count; i++) {
        if (strcasecmp(cat->top_names[i], name) == 0) return true;
    }
    return false;
}

void pv_storage_cross_check_catalogs(PvStoragePane *sd_pane, const PvRawCatalog *sd_cat,
                                     PvStoragePane *usb_pane, const PvRawCatalog *usb_cat) {
    if (!sd_pane || !usb_pane) return;

    for (u32 i = 0; i < sd_pane->app_count; i++) {
        sd_pane->apps[i].exists_on_other = false;
        if (!usb_pane->available) continue;
        if (usb_cat && pv_catalog_has_top_name(usb_cat, sd_pane->apps[i].entry_name)) {
            sd_pane->apps[i].exists_on_other = true;
        } else if (!usb_cat || usb_cat->top_name_count >= PV_MAX_APPS) {
            char probe[PV_PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/switch/%s", usb_pane->mount_root, sd_pane->apps[i].entry_name);
            struct stat st;
            if (stat(probe, &st) == 0) sd_pane->apps[i].exists_on_other = true;
        }
    }

    for (u32 i = 0; i < usb_pane->app_count; i++) {
        usb_pane->apps[i].exists_on_other = false;
        if (!sd_pane->available) continue;
        if (sd_cat && pv_catalog_has_top_name(sd_cat, usb_pane->apps[i].entry_name)) {
            usb_pane->apps[i].exists_on_other = true;
        } else if ((!sd_cat || sd_cat->top_name_count >= PV_MAX_APPS) && sd_pane->raw_sd_active) {
            char probe[PV_PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/switch/%s", sd_pane->mount_root, usb_pane->apps[i].entry_name);
            struct stat st;
            if (stat(probe, &st) == 0) usb_pane->apps[i].exists_on_other = true;
        }
    }
}
