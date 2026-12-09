#include "pv_storage.h"
#include "../../src_xci_loader/common/vgc_usb_state.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <setjmp.h>
#include <jpeglib.h>
#include <usbhsfs.h>

/* ---- StratosNX fs.mitm native USB + @SdRaw state ---- */
static Mutex           g_storage_lock;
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
        char fsp_path[32];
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

bool pv_storage_init(void) {
    mutexInit(&g_storage_lock);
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

    /* 1. Try opening raw physical microSD (@SdRaw:/) via StratosNX fs.mitm to bypass USB overlay */
    FsFileSystem raw_sd;
    memset(&raw_sd, 0, sizeof(raw_sd));
    if (R_SUCCEEDED(fsOpenFileSystemWithId(&raw_sd, 0, FsFileSystemType_ContentData,
                                           "@SdRaw:/", FsContentAttributes_None))) {
        if (fsdevMountDevice("sdraw", raw_sd) >= 0) {
            g_raw_sd_mounted = true;
        } else {
            fsFsClose(&raw_sd);
        }
    }

    /* 2. Detect StratosNX native USB service (vgc_usb_state.bin) — never fight fs.mitm over usb:hs! */
    u32 gen = 0;
    if (peek_stratos_usb_gen(&gen)) {
        g_stratos_mode = true;
        mutexLock(&g_storage_lock);
        sync_stratos_usb_devoptabs_locked();
        mutexUnlock(&g_storage_lock);
        return true;
    }

    /* 3. Fallback to libusbhsfs only when StratosNX fs.mitm USB service is not present */
    usbHsFsSetPopulateCallback(pv_hsfs_populate_cb, NULL);
    Result rc = usbHsFsInitialize(0);
    if (R_SUCCEEDED(rc)) {
        g_hsfs_inited = true;
        u32 cnt = usbHsFsGetMountedDeviceCount();
        if (cnt > 0) {
            mutexLock(&g_storage_lock);
            u32 n = cnt > PV_MAX_USB_DEVICES ? PV_MAX_USB_DEVICES : cnt;
            g_hsfs_count = usbHsFsListMountedDevices(g_hsfs_devices, n);
            mutexUnlock(&g_storage_lock);
        }
        return true;
    }
    return false;
}

void pv_storage_exit(void) {
    mutexLock(&g_storage_lock);
    unmount_stratos_usb_devoptabs_locked();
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

static void pv_set_scan_progress(PvScanStatus *prog, const char *stage, const char *item, bool inc) {
    if (!prog) return;
    mutexLock(&prog->lock);
    if (stage) snprintf(prog->stage_label, sizeof(prog->stage_label), "%.127s", stage);
    if (item)  snprintf(prog->current_item, sizeof(prog->current_item), "%.127s", item);
    if (inc)   prog->scanned_entries++;
    mutexUnlock(&prog->lock);
}

/* Detect whether a file on sdmc: is actually projected by StratosNX UsbSwitchOverlayFileSystem
 * (used as fallback guard when running on an older package3 without @SdRaw:/).
 * In fsmitm_usb_switch_fs.cpp, USB-overlaid files return SyntheticEpoch 1704067200 & is_valid=0. */
static bool pv_is_sdmc_file_usb_overlaid(const char *full_sdmc_path) {
    if (!full_sdmc_path || strncmp(full_sdmc_path, "sdmc:", 5) != 0) return false;
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
    if (!sd_fs) return false;

    const char *rel = full_sdmc_path + 5;
    if (rel[0] != '/') return false;

    FsTimeStampRaw ts;
    memset(&ts, 0, sizeof(ts));
    if (R_SUCCEEDED(fsFsGetFileTimeStampRaw(sd_fs, rel, &ts))) {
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

/* ---- JPEG icon decoding via libjpeg ---- */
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

    cinfo.out_color_space = JCS_RGB;
    cinfo.scale_num = 1;
    cinfo.scale_denom = 1;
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

static void pv_parse_nro_metadata(const char *nro_path, PvAppEntry *entry) {
    FILE *f = fopen(nro_path, "rb");
    if (!f) return;

    u8 hdr[0x20];
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f);
        return;
    }

    if (memcmp(hdr + 0x10, "NRO0", 4) != 0) {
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
    if (fread(&aset, 1, sizeof(aset), f) != sizeof(aset)) {
        fclose(f);
        return;
    }

    if (memcmp(&aset.magic, "ASET", 4) != 0) {
        fclose(f);
        return;
    }

    if (aset.nacp_size >= sizeof(NacpStruct) && aset.nacp_size <= 0x10000) {
        if (fseeko(f, (off_t)nro_size + (off_t)aset.nacp_offset, SEEK_SET) == 0) {
            NacpStruct *nacp = (NacpStruct *)calloc(1, sizeof(NacpStruct));
            if (nacp) {
                if (fread(nacp, 1, sizeof(NacpStruct), f) == sizeof(NacpStruct)) {
                    NacpLanguageEntry *lang = NULL;
                    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0] != '\0') {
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

static void pv_scan_dir_recursive(const char *dir_path, int depth, u64 *total_bytes, u64 *max_file_bytes,
                                  u32 *file_count, char *found_nro, size_t found_nro_size,
                                  const char *preferred_folder_name) {
    if (depth > 16) return;
    DIR *dir = opendir(dir_path);
    if (!dir) return;

    struct dirent *ent;
    char child[PV_PATH_MAX];
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;

        int n = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) continue;

        struct stat st;
        if (stat(child, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            pv_scan_dir_recursive(child, depth + 1, total_bytes, max_file_bytes, file_count,
                                  found_nro, found_nro_size, preferred_folder_name);
        } else if (S_ISREG(st.st_mode)) {
            u64 sz = (u64)st.st_size;
            *total_bytes += sz;
            if (sz > *max_file_bytes) *max_file_bytes = sz;
            (*file_count)++;

            if (depth <= 1 && pv_has_nro_ext(ent->d_name)) {
                if (found_nro[0] == '\0') {
                    snprintf(found_nro, found_nro_size, "%s", child);
                } else if (preferred_folder_name && pv_contains_icase(ent->d_name, preferred_folder_name)) {
                    snprintf(found_nro, found_nro_size, "%s", child);
                }
            }
        }
    }
    closedir(dir);
}

static int pv_cmp_apps_desc(const void *a, const void *b) {
    const PvAppEntry *ea = (const PvAppEntry *)a;
    const PvAppEntry *eb = (const PvAppEntry *)b;
    if (eb->total_bytes > ea->total_bytes) return 1;
    if (eb->total_bytes < ea->total_bytes) return -1;
    return strcasecmp(ea->display_name, eb->display_name);
}

static void pv_query_space_safe(const char *mount_root, const char *dev_name, u64 fallback_cap,
                                u64 *out_total, u64 *out_free) {
    *out_total = 0;
    *out_free = 0;

    char root_slash[80];
    snprintf(root_slash, sizeof(root_slash), "%s/", mount_root);
    struct statvfs vfs;
    if (statvfs(root_slash, &vfs) == 0 && vfs.f_blocks > 0 && vfs.f_frsize > 0) {
        *out_total = (u64)vfs.f_blocks * (u64)vfs.f_frsize;
        *out_free  = (u64)vfs.f_bavail * (u64)vfs.f_frsize;
        return;
    }

    if (dev_name && dev_name[0]) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem(dev_name);
        if (fs) {
            s64 t_sz = 0, f_sz = 0;
            if (R_SUCCEEDED(fsFsGetTotalSpace(fs, "/", &t_sz)) &&
                R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &f_sz)) && t_sz > 0) {
                *out_total = (u64)t_sz;
                *out_free  = (f_sz > 0 && (u64)f_sz <= *out_total) ? (u64)f_sz : 0;
                return;
            }
        }
    }

    if (fallback_cap > 0) {
        *out_total = fallback_cap;
    }
}

static void pv_scan_switch_root(PvStoragePane *pane, PvFilterMode filter, bool filter_usb_overlay,
                                const char *stage_name, PvScanStatus *progress) {
    pane->app_count = 0;
    pane->hidden_small_count = 0;
    pane->hidden_protected_count = 0;
    if (!pane->available) return;

    u64 min_bytes = pv_filter_min_bytes(filter);

    char switch_dir[PV_PATH_MAX];
    snprintf(switch_dir, sizeof(switch_dir), "%s/switch", pane->mount_root);
    pv_set_scan_progress(progress, stage_name, switch_dir, false);

    DIR *dir = opendir(switch_dir);
    if (!dir) return;

    struct dirent *ent;
    char full[PV_PATH_MAX];
    while ((ent = readdir(dir)) != NULL && pane->app_count < PV_MAX_APPS) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (ent->d_name[0] == '.') {
            pane->hidden_protected_count++;
            continue;
        }

        int n = snprintf(full, sizeof(full), "%s/%s", switch_dir, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;

        char item_lbl[128];
        snprintf(item_lbl, sizeof(item_lbl), "/switch/%.110s", ent->d_name);
        pv_set_scan_progress(progress, stage_name, item_lbl, true);

        struct stat st;
        if (stat(full, &st) != 0) continue;

        bool is_dir = S_ISDIR(st.st_mode);
        bool is_file_nro = (S_ISREG(st.st_mode) && pv_has_nro_ext(ent->d_name));
        if (!is_dir && !is_file_nro) continue;

        if (pv_is_protected_app(ent->d_name, NULL)) {
            pane->hidden_protected_count++;
            continue;
        }

        PvAppEntry item;
        memset(&item, 0, sizeof(item));
        snprintf(item.entry_name, sizeof(item.entry_name), "%.255s", ent->d_name);
        snprintf(item.display_name, sizeof(item.display_name), "%.255s", ent->d_name);
        snprintf(item.full_path, sizeof(item.full_path), "%s", full);
        item.is_directory = is_dir;

        if (is_dir) {
            pv_scan_dir_recursive(full, 0, &item.total_bytes, &item.max_file_bytes, &item.file_count,
                                  item.nro_path, sizeof(item.nro_path), ent->d_name);
            if (item.nro_path[0] == '\0') continue;
        } else {
            item.total_bytes = (u64)st.st_size;
            item.max_file_bytes = (u64)st.st_size;
            item.file_count = 1;
            snprintf(item.nro_path, sizeof(item.nro_path), "%s", full);
            size_t dlen = strlen(item.display_name);
            if (dlen > 4) item.display_name[dlen - 4] = '\0';
        }

        /* Fallback guard: when scanning sdmc: without @SdRaw:/, exclude entries that only exist on USB overlay */
        if (filter_usb_overlay && pv_is_sdmc_file_usb_overlaid(item.nro_path)) {
            continue;
        }

        if (item.total_bytes < min_bytes) {
            pane->hidden_small_count++;
            continue;
        }

        pv_parse_nro_metadata(item.nro_path, &item);

        if (pv_is_protected_app(item.entry_name, item.display_name)) {
            pane->hidden_protected_count++;
            continue;
        }

        pane->apps[pane->app_count++] = item;
    }

    closedir(dir);

    if (pane->app_count > 1) {
        qsort(pane->apps, pane->app_count, sizeof(PvAppEntry), pv_cmp_apps_desc);
    }
}

void pv_storage_scan_sd(PvStoragePane *sd_pane, PvFilterMode filter, PvScanStatus *progress) {
    memset(sd_pane, 0, sizeof(*sd_pane));
    sd_pane->available = true;
    sd_pane->writable = true;
    sd_pane->is_fat32 = true;
    sd_pane->is_stratos_mitm = g_stratos_mode;
    sd_pane->raw_sd_active = g_raw_sd_mounted;

    const char *dev_name = g_raw_sd_mounted ? "sdraw" : "sdmc";
    snprintf(sd_pane->mount_root, sizeof(sd_pane->mount_root), "%s:", dev_name);
    snprintf(sd_pane->label, sizeof(sd_pane->label), "microSD (/switch)");
    snprintf(sd_pane->fs_type_str, sizeof(sd_pane->fs_type_str), g_raw_sd_mounted ? "SD-RAW" : "SDMC");

    pv_query_space_safe(sd_pane->mount_root, dev_name, 0, &sd_pane->total_bytes, &sd_pane->free_bytes);

    /* If @SdRaw:/ is unavailable (older package3), filter out USB-overlaid entries via synthetic timestamp */
    bool need_overlay_filter = (!g_raw_sd_mounted && g_stratos_mode);
    pv_scan_switch_root(sd_pane, filter, need_overlay_filter, "Escaneando microSD...", progress);
}

void pv_storage_scan_usb(PvStoragePane *usb_pane, u32 usb_idx, PvFilterMode filter, PvScanStatus *progress) {
    memset(usb_pane, 0, sizeof(*usb_pane));
    usb_pane->is_stratos_mitm = g_stratos_mode;

    if (g_stratos_mode) {
        pv_set_scan_progress(progress, "Detectando almacenamiento USB (StratosNX)...", "Sincronizando volumenes...", false);

        mutexLock(&g_storage_lock);
        sync_stratos_usb_devoptabs_locked();
        bool valid = g_stratos_usb_valid;
        u32 usable_cnt = g_stratos_usable_count;
        bool has_fat32 = (valid && g_stratos_usb.has_fat32_usb != 0);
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
            usb_pane->available = false;
            usb_pane->has_fat32_rejected_usb = has_fat32;
            snprintf(usb_pane->fat32_usb_name, sizeof(usb_pane->fat32_usb_name), "%.63s", fat32_name);
            snprintf(usb_pane->label, sizeof(usb_pane->label),
                     has_fat32 ? "USB en FAT32 (no soportado)" : "USB no conectado");
            return;
        }

        int vol_num = (vol.mount_name[3] >= '0' && vol.mount_name[3] <= '7') ? (vol.mount_name[3] - '0') : 0;
        char dev_name[16];
        snprintf(dev_name, sizeof(dev_name), "usb%d", vol_num);

        usb_pane->available = true;
        usb_pane->writable  = (vol.fs_type == VGC_USB_FS_EXFAT);
        usb_pane->is_fat32  = false;
        snprintf(usb_pane->mount_root, sizeof(usb_pane->mount_root), "usb%d:", vol_num);
        snprintf(usb_pane->fs_type_str, sizeof(usb_pane->fs_type_str), "%s", vgcUsbFsTypeToString(vol.fs_type));

        if (vol.label[0] != '\0') {
            snprintf(usb_pane->label, sizeof(usb_pane->label), "%.80s (usb%d:)", vol.label, vol_num);
        } else {
            snprintf(usb_pane->label, sizeof(usb_pane->label), "Unidad USB (usb%d:)", vol_num);
        }

        pv_query_space_safe(usb_pane->mount_root, dev_name, vol.capacity_bytes,
                            &usb_pane->total_bytes, &usb_pane->free_bytes);

        char stage[128];
        snprintf(stage, sizeof(stage), "Escaneando USB (%s [%s])...", usb_pane->mount_root, usb_pane->fs_type_str);
        pv_scan_switch_root(usb_pane, filter, false, stage, progress);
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
        usb_pane->available = false;
        snprintf(usb_pane->label, sizeof(usb_pane->label), "USB no conectado");
        return;
    }

    usb_pane->available = true;
    usb_pane->writable = (!dev.write_protect) && ((dev.flags & UsbHsFsMountFlags_ReadOnly) == 0);
    usb_pane->is_fat32 = (dev.fs_type == UsbHsFsDeviceFileSystemType_FAT32 ||
                          dev.fs_type == UsbHsFsDeviceFileSystemType_FAT16 ||
                          dev.fs_type == UsbHsFsDeviceFileSystemType_FAT12);

    snprintf(usb_pane->mount_root, sizeof(usb_pane->mount_root), "%s", dev.name);
    snprintf(usb_pane->fs_type_str, sizeof(usb_pane->fs_type_str), "%s", LIBUSBHSFS_FS_TYPE_STR(dev.fs_type));

    if (dev.product_name[0] != '\0') {
        snprintf(usb_pane->label, sizeof(usb_pane->label), "%.80s (%s)", dev.product_name, dev.name);
    } else if (dev.manufacturer[0] != '\0') {
        snprintf(usb_pane->label, sizeof(usb_pane->label), "%.80s (%s)", dev.manufacturer, dev.name);
    } else {
        snprintf(usb_pane->label, sizeof(usb_pane->label), "Unidad USB (%s)", dev.name);
    }

    pv_query_space_safe(usb_pane->mount_root, NULL, dev.capacity, &usb_pane->total_bytes, &usb_pane->free_bytes);

    char stage[128];
    snprintf(stage, sizeof(stage), "Escaneando USB (%s [%s])...", usb_pane->mount_root, usb_pane->fs_type_str);
    pv_scan_switch_root(usb_pane, filter, false, stage, progress);
}

void pv_storage_cross_check(PvStoragePane *sd_pane, PvStoragePane *usb_pane) {
    if (!sd_pane || !usb_pane) return;

    for (u32 i = 0; i < sd_pane->app_count; i++) {
        sd_pane->apps[i].exists_on_other = false;
        if (!usb_pane->available) continue;
        for (u32 j = 0; j < usb_pane->app_count; j++) {
            if (strcasecmp(sd_pane->apps[i].entry_name, usb_pane->apps[j].entry_name) == 0) {
                sd_pane->apps[i].exists_on_other = true;
                break;
            }
        }
        if (!sd_pane->apps[i].exists_on_other) {
            char probe[PV_PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/switch/%s", usb_pane->mount_root, sd_pane->apps[i].entry_name);
            struct stat st;
            if (stat(probe, &st) == 0) sd_pane->apps[i].exists_on_other = true;
        }
    }

    for (u32 i = 0; i < usb_pane->app_count; i++) {
        usb_pane->apps[i].exists_on_other = false;
        if (!sd_pane->available) continue;
        for (u32 j = 0; j < sd_pane->app_count; j++) {
            if (strcasecmp(usb_pane->apps[i].entry_name, sd_pane->apps[j].entry_name) == 0) {
                usb_pane->apps[i].exists_on_other = true;
                break;
            }
        }
        if (!usb_pane->apps[i].exists_on_other && sd_pane->raw_sd_active) {
            char probe[PV_PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/switch/%s", sd_pane->mount_root, usb_pane->apps[i].entry_name);
            struct stat st;
            if (stat(probe, &st) == 0) usb_pane->apps[i].exists_on_other = true;
        }
    }
}
