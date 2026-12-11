#include "sw_storage.h"
#include "../../src_xci_loader/common/vgc_usb_state.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <setjmp.h>
#include <jpeglib.h>
#include <usbhsfs.h>

#define SW_FS_BATCH_SIZE    64
#define SW_MAX_DIR_QUEUE    16384
#define SW_META_CACHE_MAGIC 0x434D5753u /* 'SWMC' */
#define SW_META_CACHE_VER   1u
#define SW_META_CACHE_MAX   384

static Mutex           g_lock;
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

/* Fallback libusbhsfs */
static UsbHsFsDevice   g_hsfs_devices[16];
static u32             g_hsfs_count = 0;
static bool            g_hsfs_changed = false;
static bool            g_hsfs_inited = false;

/* Delete worker thread */
static Thread          g_del_thread;
static bool            g_del_thread_created = false;

/* Persistent NACP + Icon metadata cache (never caches folder sizes/file counts!) */
typedef struct {
    u32 magic;
    u32 version;
    u32 count;
    u32 reserved;
} SwMetaCacheHeader;

typedef struct {
    u64  path_hash;
    u64  nro_file_size;
    char display_name[SW_NAME_MAX];
    char author[128];
    char version[32];
    u8   has_icon;
    u8   pad[7];
    u32  icon_rgba[SW_ICON_DIM * SW_ICON_DIM];
} SwMetaCacheEntry;

static Mutex             g_meta_cache_lock;
static SwMetaCacheEntry *g_meta_cache = NULL;
static u32               g_meta_cache_count = 0;
static u32               g_meta_cache_cap = 0;
static bool              g_meta_cache_dirty = false;

static const char *g_system_warn_names[] = {
    "hbmenu",
    "daybreak",
    "haze",
    "reboot_to_payload",
    "hekate",
    "atmosphere",
    "sphaira",
    "xci loader",
    "xci_loader",
    "portvault",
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
    NULL
};

static void make_fs_path(char out[FS_MAX_PATH], const char *src) {
    memset(out, 0, FS_MAX_PATH);
    if (!src || !src[0]) {
        out[0] = '/';
        return;
    }
    snprintf(out, FS_MAX_PATH, "%s", src);
}

static bool contains_icase(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool is_self_app(const char *entry_name, const char *nacp_title) {
    if (entry_name && contains_icase(entry_name, "switchsweep")) return true;
    if (nacp_title && contains_icase(nacp_title, "switchsweep")) return true;
    return false;
}

static bool is_system_app(const char *entry_name, const char *nacp_title) {
    for (int i = 0; g_system_warn_names[i] != NULL; i++) {
        if (entry_name && contains_icase(entry_name, g_system_warn_names[i])) return true;
        if (nacp_title && contains_icase(nacp_title, g_system_warn_names[i])) return true;
    }
    return false;
}

/* ---- Persistent NACP/icon cache helpers ---- */
static u64 hash_nro_key(const char *nro_path) {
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

static void meta_cache_load(void) {
    char path[256];
    snprintf(path, sizeof(path), "%s/config/SwitchSweepNX/meta_cache.bin",
             g_raw_sd_mounted ? "sdraw:" : "sdmc:");

    FILE *f = fopen(path, "rb");
    if (!f) return;

    SwMetaCacheHeader hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != SW_META_CACHE_MAGIC ||
        hdr.version != SW_META_CACHE_VER ||
        hdr.count == 0 ||
        hdr.count > SW_META_CACHE_MAX) {
        fclose(f);
        return;
    }

    SwMetaCacheEntry *entries = (SwMetaCacheEntry *)malloc(hdr.count * sizeof(SwMetaCacheEntry));
    if (!entries) {
        fclose(f);
        return;
    }

    size_t got = fread(entries, sizeof(SwMetaCacheEntry), hdr.count, f);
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

static bool meta_cache_lookup(const char *nro_path, u64 nro_size, SwAppEntry *dst) {
    if (!nro_path || nro_size == 0 || !dst) return false;
    u64 key = hash_nro_key(nro_path);

    mutexLock(&g_meta_cache_lock);
    for (u32 i = 0; i < g_meta_cache_count; i++) {
        const SwMetaCacheEntry *e = &g_meta_cache[i];
        if (e->path_hash == key && e->nro_file_size == nro_size) {
            if (e->display_name[0] != '\0') {
                snprintf(dst->display_name, sizeof(dst->display_name), "%.255s", e->display_name);
            }
            snprintf(dst->author, sizeof(dst->author), "%.127s", e->author);
            snprintf(dst->version, sizeof(dst->version), "%.31s", e->version);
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

static void meta_cache_store(const char *nro_path, u64 nro_size, const SwAppEntry *src) {
    if (!nro_path || nro_size == 0 || !src) return;
    u64 key = hash_nro_key(nro_path);

    mutexLock(&g_meta_cache_lock);
    for (u32 i = 0; i < g_meta_cache_count; i++) {
        if (g_meta_cache[i].path_hash == key) {
            SwMetaCacheEntry *e = &g_meta_cache[i];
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

    if (g_meta_cache_count >= SW_META_CACHE_MAX) {
        memmove(&g_meta_cache[0], &g_meta_cache[1], (SW_META_CACHE_MAX - 1) * sizeof(SwMetaCacheEntry));
        g_meta_cache_count = SW_META_CACHE_MAX - 1;
    }

    if (g_meta_cache_count >= g_meta_cache_cap) {
        u32 new_cap = (g_meta_cache_cap == 0) ? 48 : (g_meta_cache_cap * 2);
        if (new_cap > SW_META_CACHE_MAX) new_cap = SW_META_CACHE_MAX;
        SwMetaCacheEntry *nb = (SwMetaCacheEntry *)realloc(g_meta_cache, new_cap * sizeof(SwMetaCacheEntry));
        if (!nb) {
            mutexUnlock(&g_meta_cache_lock);
            return;
        }
        g_meta_cache = nb;
        g_meta_cache_cap = new_cap;
    }

    SwMetaCacheEntry *e = &g_meta_cache[g_meta_cache_count++];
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

void sw_storage_flush_meta_cache(void) {
    mutexLock(&g_meta_cache_lock);
    if (!g_meta_cache_dirty || !g_meta_cache || g_meta_cache_count == 0) {
        mutexUnlock(&g_meta_cache_lock);
        return;
    }
    u32 cnt = g_meta_cache_count;
    SwMetaCacheEntry *snap = (SwMetaCacheEntry *)malloc(cnt * sizeof(SwMetaCacheEntry));
    if (!snap) {
        mutexUnlock(&g_meta_cache_lock);
        return;
    }
    memcpy(snap, g_meta_cache, cnt * sizeof(SwMetaCacheEntry));
    g_meta_cache_dirty = false;
    mutexUnlock(&g_meta_cache_lock);

    const char *root = g_raw_sd_mounted ? "sdraw:" : "sdmc:";
    char d1[128], d2[160], tmp_p[256], dst_p[256];
    snprintf(d1, sizeof(d1), "%s/config", root);
    snprintf(d2, sizeof(d2), "%s/config/SwitchSweepNX", root);
    snprintf(tmp_p, sizeof(tmp_p), "%s/config/SwitchSweepNX/meta_cache.tmp", root);
    snprintf(dst_p, sizeof(dst_p), "%s/config/SwitchSweepNX/meta_cache.bin", root);

    mkdir(d1, 0777);
    mkdir(d2, 0777);

    FILE *f = fopen(tmp_p, "wb");
    if (f) {
        SwMetaCacheHeader hdr = { SW_META_CACHE_MAGIC, SW_META_CACHE_VER, cnt, 0 };
        bool ok = (fwrite(&hdr, 1, sizeof(hdr), f) == sizeof(hdr)) &&
                  (fwrite(snap, sizeof(SwMetaCacheEntry), cnt, f) == cnt);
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

static void unmount_stratos_usb_locked(void) {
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

static void sync_stratos_usb_locked(void) {
    VgcUsbStateFile fresh;
    memset(&fresh, 0, sizeof(fresh));
    if (!read_stratos_usb_state(&fresh)) {
        g_stratos_usb_valid = false;
        unmount_stratos_usb_locked();
        return;
    }

    g_stratos_usb = fresh;
    g_stratos_usb_valid = true;
    g_stratos_last_gen = fresh.generation;

    if (!fresh.device_connected || !fresh.has_usable_usb) {
        unmount_stratos_usb_locked();
        return;
    }

    if (g_stratos_dev_gen == fresh.generation && g_stratos_usable_count > 0) {
        return;
    }

    unmount_stratos_usb_locked();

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
        if (R_SUCCEEDED(fsOpenFileSystemWithId(&usb_fs, 0, FsFileSystemType_ContentData,
                                               fsp_path, FsContentAttributes_None))) {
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

static void hsfs_cb(const UsbHsFsDevice *devices, u32 device_count, void *user_data) {
    (void)user_data;
    mutexLock(&g_lock);
    if (!devices || device_count == 0) {
        g_hsfs_count = 0;
    } else {
        u32 n = device_count > 16 ? 16 : device_count;
        memcpy(g_hsfs_devices, devices, n * sizeof(UsbHsFsDevice));
        g_hsfs_count = n;
    }
    g_hsfs_changed = true;
    mutexUnlock(&g_lock);
}

void sw_storage_init_early(void) {
    if (g_early_inited) return;
    mutexInit(&g_lock);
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

bool sw_storage_is_inited(void) {
    if (!g_early_inited) return false;
    mutexLock(&g_lock);
    bool v = g_backends_inited;
    mutexUnlock(&g_lock);
    return v;
}

bool sw_storage_init_backends(void) {
    sw_storage_init_early();

    mutexLock(&g_lock);
    if (g_backends_inited) {
        mutexUnlock(&g_lock);
        return true;
    }
    mutexUnlock(&g_lock);

    /* 1. Mount @SdRaw:/ to read/delete strictly on physical microSD without USB overlay bleed */
    char raw_path[FS_MAX_PATH];
    make_fs_path(raw_path, "@SdRaw:/");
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

    /* 2. Load persistent NACP + icon cache in one sequential read */
    meta_cache_load();

    /* 3. Detect StratosNX native USB service */
    u32 gen = 0;
    if (peek_stratos_usb_gen(&gen)) {
        mutexLock(&g_lock);
        g_stratos_mode = true;
        sync_stratos_usb_locked();
        g_backends_inited = true;
        mutexUnlock(&g_lock);
        return true;
    }

    /* 4. Fallback libusbhsfs */
    usbHsFsSetPopulateCallback(hsfs_cb, NULL);
    Result rc = usbHsFsInitialize(0);
    mutexLock(&g_lock);
    if (R_SUCCEEDED(rc)) {
        g_hsfs_inited = true;
        u32 cnt = usbHsFsGetMountedDeviceCount();
        if (cnt > 0) {
            u32 n = cnt > 16 ? 16 : cnt;
            g_hsfs_count = usbHsFsListMountedDevices(g_hsfs_devices, n);
        }
    }
    g_backends_inited = true;
    mutexUnlock(&g_lock);
    return R_SUCCEEDED(rc);
}

void sw_storage_exit(void) {
    if (!g_early_inited) return;

    sw_storage_flush_meta_cache();

    mutexLock(&g_meta_cache_lock);
    free(g_meta_cache);
    g_meta_cache = NULL;
    g_meta_cache_count = 0;
    g_meta_cache_cap = 0;
    g_meta_cache_dirty = false;
    mutexUnlock(&g_meta_cache_lock);

    mutexLock(&g_lock);
    unmount_stratos_usb_locked();
    g_backends_inited = false;
    mutexUnlock(&g_lock);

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

void sw_storage_sync_mounts(void) {
    if (!g_stratos_mode) return;
    mutexLock(&g_lock);
    sync_stratos_usb_locked();
    mutexUnlock(&g_lock);
}

bool sw_storage_poll_usb_changed(void) {
    if (!sw_storage_is_inited()) return false;

    if (g_stratos_mode) {
        u64 now = armGetSystemTick();
        u64 freq = armGetSystemTickFreq();
        if (g_last_poll_tick != 0 && (now - g_last_poll_tick) < (freq * 750ULL / 1000ULL)) {
            return false;
        }
        g_last_poll_tick = now;

        u32 gen = 0;
        if (!peek_stratos_usb_gen(&gen)) return false;

        mutexLock(&g_lock);
        bool changed = (gen != g_stratos_last_gen);
        mutexUnlock(&g_lock);
        return changed;
    }

    mutexLock(&g_lock);
    bool changed = g_hsfs_changed;
    g_hsfs_changed = false;
    mutexUnlock(&g_lock);
    return changed;
}

bool sw_storage_has_raw_sd(void) {
    return g_raw_sd_mounted;
}

void sw_format_bytes(u64 bytes, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    if (bytes >= SW_GIB) {
        snprintf(out, out_size, "%.2f GB", (double)bytes / (double)SW_GIB);
    } else if (bytes >= SW_MIB) {
        snprintf(out, out_size, "%.1f MB", (double)bytes / (double)SW_MIB);
    } else if (bytes >= 1024ULL) {
        snprintf(out, out_size, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(out, out_size, "%llu B", (unsigned long long)bytes);
    }
}

static void set_side_prog(SwScanStatus *prog, SwLocation loc, const char *stage, const char *item,
                          bool set_total, u32 total, bool inc) {
    if (!prog) return;
    mutexLock(&prog->lock);
    if (loc == SW_LOC_SD) {
        if (stage) snprintf(prog->sd_stage, sizeof(prog->sd_stage), "%.127s", stage);
        if (item)  snprintf(prog->sd_item, sizeof(prog->sd_item), "%.127s", item);
        if (set_total) prog->sd_total = total;
        if (inc) prog->sd_scanned++;
    } else {
        if (stage) snprintf(prog->usb_stage, sizeof(prog->usb_stage), "%.127s", stage);
        if (item)  snprintf(prog->usb_item, sizeof(prog->usb_item), "%.127s", item);
        if (set_total) prog->usb_total = total;
        if (inc) prog->usb_scanned++;
    }
    mutexUnlock(&prog->lock);
}

static bool is_sdmc_file_usb_overlaid(const char *full_sdmc_path) {
    if (!full_sdmc_path || strncmp(full_sdmc_path, "sdmc:", 5) != 0) return false;
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
    if (!sd_fs) return false;
    const char *rel = full_sdmc_path + 5;
    if (rel[0] != '/') return false;

    char fs_path[FS_MAX_PATH];
    make_fs_path(fs_path, rel);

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

/* ---- Fast 1/4-scale JPEG icon decode ---- */
struct sw_jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf setjmp_buf;
};

static void sw_jpeg_error_exit(j_common_ptr cinfo) {
    struct sw_jpeg_err *err = (struct sw_jpeg_err *)cinfo->err;
    longjmp(err->setjmp_buf, 1);
}

static bool decode_jpeg_icon64(const u8 *data, size_t size, u32 *out_rgba) {
    if (!data || size < 16 || !out_rgba) return false;

    struct jpeg_decompress_struct cinfo;
    struct sw_jpeg_err jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = sw_jpeg_error_exit;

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

    if (cinfo.image_width >= SW_ICON_DIM * 4 && cinfo.image_height >= SW_ICON_DIM * 4) {
        cinfo.scale_denom = 4;
    } else if (cinfo.image_width >= SW_ICON_DIM * 2 && cinfo.image_height >= SW_ICON_DIM * 2) {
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

    if (w == SW_ICON_DIM && h == SW_ICON_DIM) {
        for (u32 i = 0; i < SW_ICON_DIM * SW_ICON_DIM; i++) {
            const u8 *p = rgb_buf + (size_t)i * 3;
            out_rgba[i] = (0xFFu << 24) | ((u32)p[2] << 16) | ((u32)p[1] << 8) | (u32)p[0];
        }
    } else {
        for (u32 dy = 0; dy < SW_ICON_DIM; dy++) {
            u32 sy0 = (dy * h) / SW_ICON_DIM;
            u32 sy1 = ((dy + 1) * h) / SW_ICON_DIM;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > h) sy1 = h;
            for (u32 dx = 0; dx < SW_ICON_DIM; dx++) {
                u32 sx0 = (dx * w) / SW_ICON_DIM;
                u32 sx1 = ((dx + 1) * w) / SW_ICON_DIM;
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
                out_rgba[dy * SW_ICON_DIM + dx] =
                    (0xFFu << 24) | ((u32)(b / cnt) << 16) | ((u32)(g / cnt) << 8) | (u32)(r / cnt);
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
} SwAsetHeader;

static void extract_nacp_fields(const NacpStruct *nacp, SwAppEntry *entry) {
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
static void parse_nro_meta_direct(const char *nro_path, SwAppEntry *entry) {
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
        make_fs_path(fs_path, colon + 1);
        FsFile f;
        if (R_FAILED(fsFsOpenFile(fs, fs_path, FsOpenMode_Read, &f))) return;

        u8 hdr[0x20];
        u64 got = 0;
        if (R_FAILED(fsFileRead(&f, 0, hdr, sizeof(hdr), FsReadOption_None, &got)) ||
            got != sizeof(hdr) || memcmp(hdr + 0x10, "NRO0", 4) != 0) {
            fsFileClose(&f);
            return;
        }

        u32 nro_size = 0;
        memcpy(&nro_size, hdr + 0x18, sizeof(u32));

        SwAsetHeader aset;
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
                    extract_nacp_fields(nacp, entry);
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
                    entry->has_icon = decode_jpeg_icon64(jpg, (size_t)aset.icon_size, entry->icon_rgba);
                }
                free(jpg);
            }
        }

        fsFileClose(&f);
        return;
    }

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

    SwAsetHeader aset;
    if (fread(&aset, 1, sizeof(aset), f) != sizeof(aset) || memcmp(&aset.magic, "ASET", 4) != 0) {
        fclose(f);
        return;
    }

    if (aset.nacp_size >= sizeof(NacpStruct) && aset.nacp_size <= 0x10000) {
        if (fseeko(f, (off_t)nro_size + (off_t)aset.nacp_offset, SEEK_SET) == 0) {
            NacpStruct *nacp = (NacpStruct *)calloc(1, sizeof(NacpStruct));
            if (nacp) {
                if (fread(nacp, 1, sizeof(NacpStruct), f) == sizeof(NacpStruct)) {
                    extract_nacp_fields(nacp, entry);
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
                    entry->has_icon = decode_jpeg_icon64(jpg, (size_t)aset.icon_size, entry->icon_rgba);
                }
                free(jpg);
            }
        }
    }

    fclose(f);
}

static bool has_nro_ext(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    return (len > 4 && strcasecmp(name + len - 4, ".nro") == 0);
}

/* ---- Iterative BFS queue ---- */
typedef struct {
    char path[FS_MAX_PATH];
    int  depth;
} SwDirNode;

typedef struct {
    SwDirNode *items;
    size_t     head;
    size_t     tail;
    size_t     cap;
} SwDirQueue;

static bool dir_queue_push(SwDirQueue *q, const char *path, int depth) {
    if (q->tail >= SW_MAX_DIR_QUEUE) return false;
    if (q->tail >= q->cap) {
        size_t new_cap = (q->cap == 0) ? 128 : (q->cap * 2);
        if (new_cap > SW_MAX_DIR_QUEUE) new_cap = SW_MAX_DIR_QUEUE;
        SwDirNode *nb = (SwDirNode *)realloc(q->items, new_cap * sizeof(SwDirNode));
        if (!nb) return false;
        q->items = nb;
        q->cap = new_cap;
    }
    SwDirNode *nd = &q->items[q->tail++];
    snprintf(nd->path, sizeof(nd->path), "%s", path);
    nd->depth = depth;
    return true;
}

/* Ultra-fast native FsFileSystem batched BFS scanner with early .nro pruning */
static bool scan_dir_fs_bfs(FsFileSystem *fs,
                            const char *mount_root,
                            const char *rel_root,
                            bool filter_usb_overlay,
                            u64 *total_bytes,
                            u32 *file_count,
                            char *found_nro,
                            size_t found_nro_sz,
                            u64 *found_nro_bytes,
                            const char *pref_name,
                            FsDirectoryEntry *batch_buf,
                            size_t batch_cap,
                            SwDirQueue *q) {
    q->head = 0;
    q->tail = 0;
    dir_queue_push(q, rel_root, 0);

    bool overlay_checked = false;

    while (q->head < q->tail) {
        SwDirNode cur = q->items[q->head++];

        if (cur.depth >= 2) {
            if (found_nro[0] == '\0') {
                return false;
            }
            if (filter_usb_overlay && !overlay_checked) {
                overlay_checked = true;
                if (is_sdmc_file_usb_overlaid(found_nro)) {
                    found_nro[0] = '\0';
                    return false;
                }
            }
        }

        char fs_path[FS_MAX_PATH];
        make_fs_path(fs_path, cur.path);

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
                            dir_queue_push(q, child_rel, cur.depth + 1);
                        }
                    }
                } else if (de->type == FsDirEntryType_File) {
                    u64 sz = (de->file_size > 0) ? (u64)de->file_size : 0ULL;
                    *total_bytes += sz;
                    (*file_count)++;

                    if (cur.depth <= 1 && has_nro_ext(de->name)) {
                        if (found_nro[0] == '\0' || (pref_name && contains_icase(de->name, pref_name))) {
                            snprintf(found_nro, found_nro_sz, "%s%s/%s", mount_root, cur.path, de->name);
                            if (found_nro_bytes) *found_nro_bytes = sz;
                        }
                    }
                }
            }
        }

        fsDirClose(&dir);
    }

    if (found_nro[0] == '\0') return false;
    if (filter_usb_overlay && !overlay_checked && is_sdmc_file_usb_overlaid(found_nro)) {
        found_nro[0] = '\0';
        return false;
    }
    return true;
}

static bool scan_dir_posix_bfs(const char *full_root,
                               u64 *total_bytes,
                               u32 *file_count,
                               char *found_nro,
                               size_t found_nro_sz,
                               u64 *found_nro_bytes,
                               const char *pref_name,
                               SwDirQueue *q) {
    q->head = 0;
    q->tail = 0;
    dir_queue_push(q, full_root, 0);

    while (q->head < q->tail) {
        SwDirNode cur = q->items[q->head++];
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
                if (cur.depth < 16) dir_queue_push(q, child, cur.depth + 1);
            } else if (is_reg) {
                *total_bytes += sz;
                (*file_count)++;
                if (cur.depth <= 1 && has_nro_ext(ent->d_name)) {
                    if (found_nro[0] == '\0' || (pref_name && contains_icase(ent->d_name, pref_name))) {
                        snprintf(found_nro, found_nro_sz, "%s", child);
                        if (found_nro_bytes) *found_nro_bytes = sz;
                    }
                }
            }
        }
        closedir(dir);
    }

    return (found_nro[0] != '\0');
}

static void query_space_safe(const char *mount_root, const char *dev_name, u64 fallback_cap,
                             u64 *out_total, u64 *out_free) {
    *out_total = 0;
    *out_free = 0;

    if (dev_name && dev_name[0]) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem(dev_name);
        if (fs) {
            char root_p[FS_MAX_PATH];
            make_fs_path(root_p, "/");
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

    if (fallback_cap > 0) *out_total = fallback_cap;
}

typedef struct {
    char name[SW_NAME_MAX];
    bool is_dir;
    u64  file_size;
} SwTopEntry;

static void scan_switch_folder_into(SwSideCatalog *out,
                                    const char *dev_name,
                                    const char *mount_root,
                                    const char *fs_type_str,
                                    SwLocation loc,
                                    bool writable,
                                    bool filter_usb_overlay,
                                    bool bypass_meta_cache,
                                    const char *stage_name,
                                    SwScanStatus *progress) {
    FsFileSystem *fs = (dev_name && dev_name[0]) ? fsdevGetDeviceFileSystem(dev_name) : NULL;
    set_side_prog(progress, loc, stage_name, "/switch", false, 0, false);

    SwTopEntry *top_list = (SwTopEntry *)calloc(SW_MAX_APPS, sizeof(SwTopEntry));
    if (!top_list) return;
    u32 top_count = 0;

    FsDirectoryEntry *batch_buf = NULL;
    if (fs) {
        batch_buf = (FsDirectoryEntry *)malloc(SW_FS_BATCH_SIZE * sizeof(FsDirectoryEntry));
        if (!batch_buf) {
            free(top_list);
            return;
        }

        char sw_path[FS_MAX_PATH];
        make_fs_path(sw_path, "/switch");
        FsDir top_dir;
        if (R_SUCCEEDED(fsFsOpenDirectory(fs, sw_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &top_dir))) {
            while (top_count < SW_MAX_APPS) {
                s64 read_cnt = 0;
                Result rc = fsDirRead(&top_dir, &read_cnt, SW_FS_BATCH_SIZE, batch_buf);
                if (R_FAILED(rc) || read_cnt <= 0) break;
                for (s64 i = 0; i < read_cnt && top_count < SW_MAX_APPS; i++) {
                    const FsDirectoryEntry *de = &batch_buf[i];
                    if (de->name[0] == '\0') continue;
                    SwTopEntry *te = &top_list[top_count++];
                    snprintf(te->name, sizeof(te->name), "%.255s", de->name);
                    te->is_dir    = (de->type == FsDirEntryType_Dir);
                    te->file_size = (!te->is_dir && de->file_size > 0) ? (u64)de->file_size : 0ULL;
                }
            }
            fsDirClose(&top_dir);
        }
    } else {
        char switch_dir[128];
        snprintf(switch_dir, sizeof(switch_dir), "%s/switch", mount_root);
        DIR *dir = opendir(switch_dir);
        if (dir) {
            struct dirent *ent;
            while ((ent = readdir(dir)) != NULL && top_count < SW_MAX_APPS) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                SwTopEntry *te = &top_list[top_count];
                snprintf(te->name, sizeof(te->name), "%.255s", ent->d_name);
                if (ent->d_type == DT_DIR) {
                    te->is_dir = true;
                    te->file_size = 0;
                    top_count++;
                } else {
                    char full[SW_PATH_MAX];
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

    if (progress) {
        mutexLock(&progress->lock);
        if (loc == SW_LOC_SD) progress->sd_total += top_count;
        else                  progress->usb_total += top_count;
        mutexUnlock(&progress->lock);
    }

    SwDirQueue q = { NULL, 0, 0, 0 };

    for (u32 i = 0; i < top_count && out->app_count < SW_MAX_APPS; i++) {
        const SwTopEntry *te = &top_list[i];

        char item_lbl[128];
        snprintf(item_lbl, sizeof(item_lbl), "/switch/%.110s", te->name);
        set_side_prog(progress, loc, stage_name, item_lbl, false, 0, true);

        if (te->name[0] == '.') continue;

        bool is_dir = te->is_dir;
        bool is_file_nro = (!is_dir && has_nro_ext(te->name));
        if (!is_dir && !is_file_nro) continue;

        SwAppEntry item;
        memset(&item, 0, sizeof(item));
        snprintf(item.entry_name, sizeof(item.entry_name), "%.255s", te->name);
        snprintf(item.display_name, sizeof(item.display_name), "%.255s", te->name);
        snprintf(item.full_path, sizeof(item.full_path), "%s/switch/%s", mount_root, te->name);
        snprintf(item.mount_root, sizeof(item.mount_root), "%.31s", mount_root);
        snprintf(item.fs_type_str, sizeof(item.fs_type_str), "%.15s", fs_type_str);
        item.location     = loc;
        item.writable     = writable;
        item.is_directory = is_dir;

        if (is_dir) {
            bool ok = false;
            if (fs) {
                char rel_root[FS_MAX_PATH];
                int n = snprintf(rel_root, sizeof(rel_root), "/switch/%s", te->name);
                if (n > 0 && (size_t)n < sizeof(rel_root)) {
                    ok = scan_dir_fs_bfs(fs, mount_root, rel_root, filter_usb_overlay,
                                         &item.total_bytes, &item.file_count,
                                         item.nro_path, sizeof(item.nro_path), &item.nro_file_size,
                                         te->name, batch_buf, SW_FS_BATCH_SIZE, &q);
                }
            } else {
                ok = scan_dir_posix_bfs(item.full_path,
                                        &item.total_bytes, &item.file_count,
                                        item.nro_path, sizeof(item.nro_path), &item.nro_file_size,
                                        te->name, &q);
            }
            if (!ok || item.nro_path[0] == '\0') continue;
        } else {
            item.total_bytes   = te->file_size;
            item.nro_file_size = te->file_size;
            item.file_count    = 1;
            snprintf(item.nro_path, sizeof(item.nro_path), "%s", item.full_path);
            size_t dlen = strlen(item.display_name);
            if (dlen > 4) item.display_name[dlen - 4] = '\0';

            if (filter_usb_overlay && is_sdmc_file_usb_overlaid(item.nro_path)) {
                continue;
            }
        }

        bool hit = false;
        if (!bypass_meta_cache) {
            hit = meta_cache_lookup(item.nro_path, item.nro_file_size, &item);
        }
        if (!hit) {
            parse_nro_meta_direct(item.nro_path, &item);
            meta_cache_store(item.nro_path, item.nro_file_size, &item);
        }

        item.is_self           = is_self_app(item.entry_name, item.display_name);
        item.is_system_warning = (!item.is_self) && is_system_app(item.entry_name, item.display_name);

        out->apps[out->app_count++] = item;
    }

    free(q.items);
    free(batch_buf);
    free(top_list);
}

void sw_storage_scan_sd(SwSideCatalog *sd_out, bool bypass_meta_cache, SwScanStatus *progress) {
    memset(sd_out, 0, sizeof(*sd_out));
    sd_out->raw_sd_active = g_raw_sd_mounted;
    sd_out->stratos_mode  = g_stratos_mode;

    const char *sd_dev  = g_raw_sd_mounted ? "sdraw" : "sdmc";
    const char *sd_root = g_raw_sd_mounted ? "sdraw:" : "sdmc:";

    set_side_prog(progress, SW_LOC_SD, "Escaneando microSD...", "Consultando espacio libre...", true, 0, false);
    query_space_safe(sd_root, sd_dev, 0, &sd_out->total_bytes, &sd_out->free_bytes);

    bool need_overlay_filter = (!g_raw_sd_mounted && g_stratos_mode);
    scan_switch_folder_into(sd_out, sd_dev, sd_root, "SDMC", SW_LOC_SD, true,
                            need_overlay_filter, bypass_meta_cache,
                            "Escaneando apps en microSD...", progress);
}

void sw_storage_scan_usb(SwSideCatalog *usb_out, bool bypass_meta_cache, SwScanStatus *progress) {
    memset(usb_out, 0, sizeof(*usb_out));
    usb_out->stratos_mode = g_stratos_mode;

    set_side_prog(progress, SW_LOC_USB, "Detectando almacenamiento USB...", "", true, 0, false);

    if (g_stratos_mode) {
        mutexLock(&g_lock);
        bool valid = g_stratos_usb_valid;
        u32 usable_cnt = g_stratos_usable_count;
        VgcUsbVolumeInfo vols[VGC_USB_MAX_VOLUMES];
        u32 v_out = 0;
        if (valid) {
            usb_out->has_fat32_rejected = (g_stratos_usb.has_fat32_usb != 0);
            snprintf(usb_out->fat32_usb_name, sizeof(usb_out->fat32_usb_name), "%.63s", g_stratos_usb.fat32_device_name);
            for (u32 i = 0; i < usable_cnt && v_out < VGC_USB_MAX_VOLUMES; i++) {
                u32 raw_idx = g_stratos_usable_map[i];
                if (raw_idx < VGC_USB_MAX_VOLUMES) {
                    vols[v_out++] = g_stratos_usb.volumes[raw_idx];
                }
            }
        }
        mutexUnlock(&g_lock);

        for (u32 i = 0; i < v_out; i++) {
            const VgcUsbVolumeInfo *v = &vols[i];
            int vol_num = (v->mount_name[3] >= '0' && v->mount_name[3] <= '7') ? (v->mount_name[3] - '0') : (int)i;
            char dev_name[16], mroot[32], stage[128];
            snprintf(dev_name, sizeof(dev_name), "usb%d", vol_num);
            snprintf(mroot, sizeof(mroot), "usb%d:", vol_num);
            const char *fs_str = vgcUsbFsTypeToString(v->fs_type);
            bool wr = (v->fs_type == VGC_USB_FS_EXFAT);

            snprintf(stage, sizeof(stage), "Escaneando apps en USB (%s [%s])...", mroot, fs_str);
            set_side_prog(progress, SW_LOC_USB, stage, "Consultando espacio libre...", false, 0, false);

            u64 vt = 0, vf = 0;
            query_space_safe(mroot, dev_name, v->capacity_bytes, &vt, &vf);
            usb_out->total_bytes += vt;
            usb_out->free_bytes  += vf;
            if (!usb_out->usb_available) {
                usb_out->usb_available = true;
                usb_out->usb_writable  = wr;
                snprintf(usb_out->usb_fs_str, sizeof(usb_out->usb_fs_str), "%s", fs_str);
                snprintf(usb_out->usb_label, sizeof(usb_out->usb_label), "%.80s (%s)",
                         v->label[0] ? v->label : "Unidad USB", mroot);
            }

            scan_switch_folder_into(usb_out, dev_name, mroot, fs_str, SW_LOC_USB, wr,
                                    false, bypass_meta_cache, stage, progress);
        }
        return;
    }

    /* Fallback libusbhsfs */
    UsbHsFsDevice devs[16];
    u32 cnt = 0;
    mutexLock(&g_lock);
    cnt = g_hsfs_count;
    if (cnt > 16) cnt = 16;
    if (cnt > 0) memcpy(devs, g_hsfs_devices, cnt * sizeof(UsbHsFsDevice));
    mutexUnlock(&g_lock);

    for (u32 i = 0; i < cnt; i++) {
        bool wr = (!devs[i].write_protect) && ((devs[i].flags & UsbHsFsMountFlags_ReadOnly) == 0);
        const char *fs_str = LIBUSBHSFS_FS_TYPE_STR(devs[i].fs_type);
        char stage[128];
        snprintf(stage, sizeof(stage), "Escaneando apps en USB (%s [%s])...", devs[i].name, fs_str);
        set_side_prog(progress, SW_LOC_USB, stage, "Consultando espacio libre...", false, 0, false);

        u64 vt = 0, vf = 0;
        query_space_safe(devs[i].name, NULL, devs[i].capacity, &vt, &vf);
        usb_out->total_bytes += vt;
        usb_out->free_bytes  += vf;
        if (!usb_out->usb_available) {
            usb_out->usb_available = true;
            usb_out->usb_writable  = wr;
            snprintf(usb_out->usb_fs_str, sizeof(usb_out->usb_fs_str), "%s", fs_str);
            snprintf(usb_out->usb_label, sizeof(usb_out->usb_label), "%.80s (%s)",
                     devs[i].product_name[0] ? devs[i].product_name : "Unidad USB", devs[i].name);
        }

        scan_switch_folder_into(usb_out, NULL, devs[i].name, fs_str, SW_LOC_USB, wr,
                                false, bypass_meta_cache, stage, progress);
    }
}

void sw_storage_merge_catalogs(SwCatalog *dst, const SwSideCatalog *sd_cat, const SwSideCatalog *usb_cat) {
    memset(dst, 0, sizeof(*dst));
    if (sd_cat) {
        dst->raw_sd_active  = sd_cat->raw_sd_active;
        dst->stratos_mode   = sd_cat->stratos_mode;
        dst->sd_total_bytes = sd_cat->total_bytes;
        dst->sd_free_bytes  = sd_cat->free_bytes;
        for (u32 i = 0; i < sd_cat->app_count && dst->total_count < SW_MAX_APPS; i++) {
            dst->apps[dst->total_count++] = sd_cat->apps[i];
            dst->sd_count++;
        }
    }
    if (usb_cat) {
        dst->usb_available      = usb_cat->usb_available;
        dst->usb_writable       = usb_cat->usb_writable;
        dst->has_fat32_rejected = usb_cat->has_fat32_rejected;
        snprintf(dst->fat32_usb_name, sizeof(dst->fat32_usb_name), "%.63s", usb_cat->fat32_usb_name);
        snprintf(dst->usb_label, sizeof(dst->usb_label), "%.127s", usb_cat->usb_label);
        snprintf(dst->usb_fs_str, sizeof(dst->usb_fs_str), "%.15s", usb_cat->usb_fs_str);
        dst->usb_total_bytes = usb_cat->total_bytes;
        dst->usb_free_bytes  = usb_cat->free_bytes;
        for (u32 i = 0; i < usb_cat->app_count && dst->total_count < SW_MAX_APPS; i++) {
            dst->apps[dst->total_count++] = usb_cat->apps[i];
            dst->usb_count++;
        }
    }
}

/* ---- Background Deletion Engine ---- */

void sw_delete_init(SwDeleteState *st) {
    memset(st, 0, sizeof(*st));
    mutexInit(&st->lock);
}

void sw_delete_exit(SwDeleteState *st) {
    (void)st;
    if (g_del_thread_created) {
        threadWaitForExit(&g_del_thread);
        threadClose(&g_del_thread);
        g_del_thread_created = false;
    }
}

static bool remove_recursive_tracked(SwDeleteState *st, const char *path, int depth) {
    if (depth > 20) return false;
    struct stat stbuf;
    if (stat(path, &stbuf) != 0) return true;

    if (!S_ISDIR(stbuf.st_mode)) {
        const char *base = strrchr(path, '/');
        base = base ? (base + 1) : path;
        u64 sz = (u64)stbuf.st_size;
        mutexLock(&st->lock);
        snprintf(st->current_file, sizeof(st->current_file), "%.255s", base);
        mutexUnlock(&st->lock);

        if (unlink(path) != 0) return false;

        mutexLock(&st->lock);
        st->files_deleted++;
        st->bytes_freed += sz;
        mutexUnlock(&st->lock);
        return true;
    }

    DIR *dir = opendir(path);
    if (!dir) return false;

    bool ok = true;
    struct dirent *ent;
    char child[SW_PATH_MAX];
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) { ok = false; continue; }
        if (!remove_recursive_tracked(st, child, depth + 1)) ok = false;
    }
    closedir(dir);

    if (rmdir(path) != 0) ok = false;
    return ok;
}

static void remove_silent_recursive(const char *path, int depth) {
    if (depth > 16) return;
    struct stat stbuf;
    if (stat(path, &stbuf) != 0) return;
    if (!S_ISDIR(stbuf.st_mode)) { unlink(path); return; }
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *ent;
    char child[SW_PATH_MAX];
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (n > 0 && (size_t)n < sizeof(child)) remove_silent_recursive(child, depth + 1);
    }
    closedir(dir);
    rmdir(path);
}

static void delete_worker(void *arg) {
    SwDeleteState *st = (SwDeleteState *)arg;

    bool ok = remove_recursive_tracked(st, st->target_path, 0);

    /* Also clean orphan CoW overlay data on microSD if we just deleted a USB app */
    if (ok && st->location == SW_LOC_USB && st->entry_name[0] != '\0') {
        char cow_path[SW_PATH_MAX];
        const char *sd_root = g_raw_sd_mounted ? "sdraw:" : "sdmc:";
        snprintf(cow_path, sizeof(cow_path), "%s/atmosphere/vgc_usb_overlay/switch/%s", sd_root, st->entry_name);
        remove_silent_recursive(cow_path, 0);
    }

    mutexLock(&st->lock);
    st->success = ok;
    if (!ok) {
        snprintf(st->error_msg, sizeof(st->error_msg),
                 "No se pudieron eliminar todos los archivos. Verifica si el almacenamiento es escribible o actualiza package3.");
    }
    st->active = false;
    st->completed = true;
    mutexUnlock(&st->lock);
}

bool sw_delete_start(SwDeleteState *st, const SwAppEntry *app) {
    if (!st || !app) return false;
    sw_delete_join_if_done(st);
    if (g_del_thread_created) return false;

    mutexLock(&st->lock);
    st->active        = true;
    st->completed     = false;
    st->success       = false;
    st->location      = app->location;
    st->total_files   = app->file_count;
    st->files_deleted = 0;
    st->bytes_freed   = 0;
    st->current_file[0] = '\0';
    st->error_msg[0]    = '\0';
    snprintf(st->app_name, sizeof(st->app_name), "%.255s", app->display_name);
    snprintf(st->entry_name, sizeof(st->entry_name), "%.255s", app->entry_name);
    snprintf(st->target_path, sizeof(st->target_path), "%s", app->full_path);
    mutexUnlock(&st->lock);

    Result rc = threadCreate(&g_del_thread, delete_worker, st, NULL, 0x40000, 0x2C, -2);
    if (R_FAILED(rc)) {
        mutexLock(&st->lock);
        st->active = false;
        st->completed = true;
        st->success = false;
        snprintf(st->error_msg, sizeof(st->error_msg), "No se pudo crear el hilo de eliminacion.");
        mutexUnlock(&st->lock);
        return false;
    }

    rc = threadStart(&g_del_thread);
    if (R_FAILED(rc)) {
        threadClose(&g_del_thread);
        mutexLock(&st->lock);
        st->active = false;
        st->completed = true;
        st->success = false;
        snprintf(st->error_msg, sizeof(st->error_msg), "No se pudo iniciar el hilo de eliminacion.");
        mutexUnlock(&st->lock);
        return false;
    }

    g_del_thread_created = true;
    return true;
}

bool sw_delete_is_running(SwDeleteState *st) {
    if (!st) return false;
    mutexLock(&st->lock);
    bool a = st->active;
    mutexUnlock(&st->lock);
    return a;
}

void sw_delete_join_if_done(SwDeleteState *st) {
    if (!g_del_thread_created) return;
    if (!sw_delete_is_running(st)) {
        threadWaitForExit(&g_del_thread);
        threadClose(&g_del_thread);
        g_del_thread_created = false;
    }
}
