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

static Mutex           g_lock;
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

        char dev_name[16], fsp_path[32];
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

bool sw_storage_init(void) {
    mutexInit(&g_lock);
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

    /* Mount @SdRaw:/ to read/delete strictly on physical microSD without USB overlay bleed */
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

    u32 gen = 0;
    if (peek_stratos_usb_gen(&gen)) {
        g_stratos_mode = true;
        mutexLock(&g_lock);
        sync_stratos_usb_locked();
        mutexUnlock(&g_lock);
        return true;
    }

    usbHsFsSetPopulateCallback(hsfs_cb, NULL);
    if (R_SUCCEEDED(usbHsFsInitialize(0))) {
        g_hsfs_inited = true;
        u32 cnt = usbHsFsGetMountedDeviceCount();
        if (cnt > 0) {
            mutexLock(&g_lock);
            u32 n = cnt > 16 ? 16 : cnt;
            g_hsfs_count = usbHsFsListMountedDevices(g_hsfs_devices, n);
            mutexUnlock(&g_lock);
        }
        return true;
    }
    return false;
}

void sw_storage_exit(void) {
    mutexLock(&g_lock);
    unmount_stratos_usb_locked();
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

static void set_scan_prog(SwScanStatus *prog, const char *stage, const char *item, bool inc) {
    if (!prog) return;
    mutexLock(&prog->lock);
    if (stage) snprintf(prog->stage_label, sizeof(prog->stage_label), "%.127s", stage);
    if (item)  snprintf(prog->current_item, sizeof(prog->current_item), "%.127s", item);
    if (inc)   prog->scanned_entries++;
    mutexUnlock(&prog->lock);
}

static bool is_sdmc_file_usb_overlaid(const char *full_sdmc_path) {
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

/* ---- JPEG icon decode ---- */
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

static void parse_nro_meta(const char *nro_path, SwAppEntry *entry) {
    FILE *f = fopen(nro_path, "rb");
    if (!f) return;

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

static void scan_dir_recursive(const char *dir_path, int depth, u64 *total_bytes, u32 *file_count,
                               char *found_nro, size_t found_nro_sz, const char *pref_name) {
    if (depth > 16) return;
    DIR *dir = opendir(dir_path);
    if (!dir) return;

    struct dirent *ent;
    char child[SW_PATH_MAX];
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        int n = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) continue;

        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_dir_recursive(child, depth + 1, total_bytes, file_count, found_nro, found_nro_sz, pref_name);
        } else if (S_ISREG(st.st_mode)) {
            *total_bytes += (u64)st.st_size;
            (*file_count)++;
            if (depth <= 1 && has_nro_ext(ent->d_name)) {
                if (found_nro[0] == '\0' || (pref_name && contains_icase(ent->d_name, pref_name))) {
                    snprintf(found_nro, found_nro_sz, "%s", child);
                }
            }
        }
    }
    closedir(dir);
}

static void query_space_safe(const char *mount_root, const char *dev_name, u64 fallback_cap,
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

    if (fallback_cap > 0) *out_total = fallback_cap;
}

static void scan_switch_folder(SwCatalog *cat, const char *mount_root, const char *fs_type_str,
                               SwLocation loc, bool writable, bool filter_usb_overlay,
                               const char *stage_name, SwScanStatus *progress) {
    char switch_dir[SW_PATH_MAX];
    snprintf(switch_dir, sizeof(switch_dir), "%s/switch", mount_root);
    set_scan_prog(progress, stage_name, switch_dir, false);

    DIR *dir = opendir(switch_dir);
    if (!dir) return;

    struct dirent *ent;
    char full[SW_PATH_MAX];
    while ((ent = readdir(dir)) != NULL && cat->total_count < SW_MAX_APPS) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (ent->d_name[0] == '.') continue; /* Skip hidden folders like .overlays */

        int n = snprintf(full, sizeof(full), "%s/%s", switch_dir, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;

        char item_lbl[128];
        snprintf(item_lbl, sizeof(item_lbl), "/switch/%.110s", ent->d_name);
        set_scan_prog(progress, stage_name, item_lbl, true);

        struct stat st;
        if (stat(full, &st) != 0) continue;

        bool is_dir = S_ISDIR(st.st_mode);
        bool is_file_nro = (S_ISREG(st.st_mode) && has_nro_ext(ent->d_name));
        if (!is_dir && !is_file_nro) continue;

        SwAppEntry item;
        memset(&item, 0, sizeof(item));
        snprintf(item.entry_name, sizeof(item.entry_name), "%.255s", ent->d_name);
        snprintf(item.display_name, sizeof(item.display_name), "%.255s", ent->d_name);
        snprintf(item.full_path, sizeof(item.full_path), "%s", full);
        snprintf(item.mount_root, sizeof(item.mount_root), "%.31s", mount_root);
        snprintf(item.fs_type_str, sizeof(item.fs_type_str), "%.15s", fs_type_str);
        item.location = loc;
        item.writable = writable;
        item.is_directory = is_dir;

        if (is_dir) {
            scan_dir_recursive(full, 0, &item.total_bytes, &item.file_count,
                               item.nro_path, sizeof(item.nro_path), ent->d_name);
            if (item.nro_path[0] == '\0') continue; /* Not a homebrew app folder */
        } else {
            item.total_bytes = (u64)st.st_size;
            item.file_count = 1;
            snprintf(item.nro_path, sizeof(item.nro_path), "%s", full);
            size_t dlen = strlen(item.display_name);
            if (dlen > 4) item.display_name[dlen - 4] = '\0';
        }

        /* Exclude entries projected from USB overlay when scanning sdmc: without @SdRaw:/ */
        if (filter_usb_overlay && is_sdmc_file_usb_overlaid(item.nro_path)) {
            continue;
        }

        parse_nro_meta(item.nro_path, &item);
        item.is_self = is_self_app(item.entry_name, item.display_name);
        item.is_system_warning = (!item.is_self) && is_system_app(item.entry_name, item.display_name);

        cat->apps[cat->total_count++] = item;
        if (loc == SW_LOC_SD) cat->sd_count++;
        else cat->usb_count++;
    }

    closedir(dir);
}

void sw_storage_scan_all(SwCatalog *cat, SwScanStatus *progress) {
    memset(cat, 0, sizeof(*cat));
    cat->raw_sd_active = g_raw_sd_mounted;
    cat->stratos_mode = g_stratos_mode;

    /* 1. Scan physical microSD */
    const char *sd_dev  = g_raw_sd_mounted ? "sdraw" : "sdmc";
    const char *sd_root = g_raw_sd_mounted ? "sdraw:" : "sdmc:";
    query_space_safe(sd_root, sd_dev, 0, &cat->sd_total_bytes, &cat->sd_free_bytes);

    bool need_overlay_filter = (!g_raw_sd_mounted && g_stratos_mode);
    scan_switch_folder(cat, sd_root, "SDMC", SW_LOC_SD, true, need_overlay_filter,
                       "Escaneando apps en microSD...", progress);

    /* 2. Scan USB storage */
    if (g_stratos_mode) {
        set_scan_prog(progress, "Detectando almacenamiento USB...", "Sincronizando volumenes...", false);

        mutexLock(&g_lock);
        sync_stratos_usb_locked();
        bool valid = g_stratos_usb_valid;
        u32 usable_cnt = g_stratos_usable_count;
        VgcUsbVolumeInfo vols[VGC_USB_MAX_VOLUMES];
        u32 v_out = 0;
        if (valid) {
            cat->has_fat32_rejected = (g_stratos_usb.has_fat32_usb != 0);
            snprintf(cat->fat32_usb_name, sizeof(cat->fat32_usb_name), "%.63s", g_stratos_usb.fat32_device_name);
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

            u64 vt = 0, vf = 0;
            query_space_safe(mroot, dev_name, v->capacity_bytes, &vt, &vf);
            cat->usb_total_bytes += vt;
            cat->usb_free_bytes  += vf;
            if (!cat->usb_available) {
                cat->usb_available = true;
                cat->usb_writable  = wr;
                snprintf(cat->usb_fs_str, sizeof(cat->usb_fs_str), "%s", fs_str);
                snprintf(cat->usb_label, sizeof(cat->usb_label), "%.80s (%s)",
                         v->label[0] ? v->label : "Unidad USB", mroot);
            }

            snprintf(stage, sizeof(stage), "Escaneando apps en USB (%s [%s])...", mroot, fs_str);
            scan_switch_folder(cat, mroot, fs_str, SW_LOC_USB, wr, false, stage, progress);
        }
    } else {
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
            u64 vt = 0, vf = 0;
            query_space_safe(devs[i].name, NULL, devs[i].capacity, &vt, &vf);
            cat->usb_total_bytes += vt;
            cat->usb_free_bytes  += vf;
            if (!cat->usb_available) {
                cat->usb_available = true;
                cat->usb_writable  = wr;
                snprintf(cat->usb_fs_str, sizeof(cat->usb_fs_str), "%s", fs_str);
                snprintf(cat->usb_label, sizeof(cat->usb_label), "%.80s (%s)",
                         devs[i].product_name[0] ? devs[i].product_name : "Unidad USB", devs[i].name);
            }
            char stage[128];
            snprintf(stage, sizeof(stage), "Escaneando apps en USB (%s [%s])...", devs[i].name, fs_str);
            scan_switch_folder(cat, devs[i].name, fs_str, SW_LOC_USB, wr, false, stage, progress);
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
