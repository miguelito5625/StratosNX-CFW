#include "pv_storage.h"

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

static Mutex g_usb_mutex;
static UsbHsFsDevice g_usb_devices[PV_MAX_USB_DEVICES];
static u32 g_usb_count = 0;
static bool g_usb_changed = false;
static bool g_usb_inited = false;

static const char *g_protected_names[] = {
    "portvault",
    "portvault nx",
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

static void pv_usb_populate_cb(const UsbHsFsDevice *devices, u32 device_count, void *user_data) {
    (void)user_data;
    mutexLock(&g_usb_mutex);
    if (!devices || device_count == 0) {
        g_usb_count = 0;
    } else {
        u32 n = device_count > PV_MAX_USB_DEVICES ? PV_MAX_USB_DEVICES : device_count;
        memcpy(g_usb_devices, devices, n * sizeof(UsbHsFsDevice));
        g_usb_count = n;
    }
    g_usb_changed = true;
    mutexUnlock(&g_usb_mutex);
}

bool pv_storage_init(void) {
    mutexInit(&g_usb_mutex);
    g_usb_count = 0;
    g_usb_changed = true;

    usbHsFsSetPopulateCallback(pv_usb_populate_cb, NULL);
    Result rc = usbHsFsInitialize(0);
    if (R_FAILED(rc)) {
        g_usb_inited = false;
        return false;
    }
    g_usb_inited = true;

    /* Initial snapshot in case devices are already mounted */
    u32 cnt = usbHsFsGetMountedDeviceCount();
    if (cnt > 0) {
        mutexLock(&g_usb_mutex);
        u32 n = cnt > PV_MAX_USB_DEVICES ? PV_MAX_USB_DEVICES : cnt;
        g_usb_count = usbHsFsListMountedDevices(g_usb_devices, n);
        g_usb_changed = true;
        mutexUnlock(&g_usb_mutex);
    }
    return true;
}

void pv_storage_exit(void) {
    if (g_usb_inited) {
        usbHsFsSetPopulateCallback(NULL, NULL);
        usbHsFsExit();
        g_usb_inited = false;
    }
}

bool pv_storage_poll_usb_changed(void) {
    mutexLock(&g_usb_mutex);
    bool changed = g_usb_changed;
    g_usb_changed = false;
    mutexUnlock(&g_usb_mutex);
    return changed;
}

u32 pv_storage_get_usb_count(void) {
    mutexLock(&g_usb_mutex);
    u32 cnt = g_usb_count;
    mutexUnlock(&g_usb_mutex);
    return cnt;
}

bool pv_storage_get_usb_device(u32 index, UsbHsFsDevice *out) {
    if (!out) return false;
    mutexLock(&g_usb_mutex);
    bool ok = false;
    if (index < g_usb_count) {
        *out = g_usb_devices[index];
        ok = true;
    }
    mutexUnlock(&g_usb_mutex);
    return ok;
}

bool pv_storage_eject_usb(u32 index) {
    UsbHsFsDevice dev;
    if (!pv_storage_get_usb_device(index, &dev)) return false;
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

    /* Box-average downscale to PV_ICON_DIM x PV_ICON_DIM RGBA8888 */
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
            /* SDL_PIXELFORMAT_ABGR8888 (little endian RGBA bytes) */
            out_rgba[dy * PV_ICON_DIM + dx] = (0xFFu << 24) | ((u32)B << 16) | ((u32)G << 8) | (u32)R;
        }
    }

    free(rgb_buf);
    return true;
}

typedef struct __attribute__((packed)) {
    u32 magic;       /* "ASET" */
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

    /* Read NACP */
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
                        snprintf(entry->version, sizeof(entry->version), "%s", nacp->display_version);
                    }
                }
                free(nacp);
            }
        }
    }

    /* Read embedded JPEG icon (max 256 KB sanity cap) */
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

static void pv_scan_dir_recursive(const char *dir_path, int depth, u64 *total_bytes, u64 *max_file_bytes, u32 *file_count, char *found_nro, size_t found_nro_size, const char *preferred_folder_name) {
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
            pv_scan_dir_recursive(child, depth + 1, total_bytes, max_file_bytes, file_count, found_nro, found_nro_size, preferred_folder_name);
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

static void pv_scan_switch_root(PvStoragePane *pane, PvFilterMode filter) {
    pane->app_count = 0;
    pane->hidden_small_count = 0;
    pane->hidden_protected_count = 0;
    if (!pane->available) return;

    u64 min_bytes = pv_filter_min_bytes(filter);

    char switch_dir[PV_PATH_MAX];
    snprintf(switch_dir, sizeof(switch_dir), "%s/switch", pane->mount_root);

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

        struct stat st;
        if (stat(full, &st) != 0) continue;

        bool is_dir = S_ISDIR(st.st_mode);
        bool is_file_nro = (S_ISREG(st.st_mode) && pv_has_nro_ext(ent->d_name));
        if (!is_dir && !is_file_nro) continue;

        /* Quick check against protected folder/file names before deep scan */
        if (pv_is_protected_app(ent->d_name, NULL)) {
            pane->hidden_protected_count++;
            continue;
        }

        PvAppEntry item;
        memset(&item, 0, sizeof(item));
        snprintf(item.entry_name, sizeof(item.entry_name), "%s", ent->d_name);
        snprintf(item.display_name, sizeof(item.display_name), "%s", ent->d_name);
        snprintf(item.full_path, sizeof(item.full_path), "%s", full);
        item.is_directory = is_dir;

        if (is_dir) {
            pv_scan_dir_recursive(full, 0, &item.total_bytes, &item.max_file_bytes, &item.file_count,
                                  item.nro_path, sizeof(item.nro_path), ent->d_name);
            /* Must contain at least one .nro to be treated as a homebrew app */
            if (item.nro_path[0] == '\0') continue;
        } else {
            item.total_bytes = (u64)st.st_size;
            item.max_file_bytes = (u64)st.st_size;
            item.file_count = 1;
            snprintf(item.nro_path, sizeof(item.nro_path), "%s", full);
            /* Strip .nro from default display name */
            size_t dlen = strlen(item.display_name);
            if (dlen > 4) item.display_name[dlen - 4] = '\0';
        }

        /* Size threshold filter (default >= 120 MB) */
        if (item.total_bytes < min_bytes) {
            pane->hidden_small_count++;
            continue;
        }

        /* Parse NRO NACP + Icon */
        pv_parse_nro_metadata(item.nro_path, &item);

        /* Second protected check using NACP display title */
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

void pv_storage_scan_sd(PvStoragePane *sd_pane, PvFilterMode filter) {
    memset(sd_pane, 0, sizeof(*sd_pane));
    sd_pane->available = true;
    sd_pane->writable = true;
    sd_pane->is_fat32 = true; /* Conservative: assume Switch microSD is FAT32 */
    snprintf(sd_pane->mount_root, sizeof(sd_pane->mount_root), "sdmc:");
    snprintf(sd_pane->label, sizeof(sd_pane->label), "microSD (/switch)");
    snprintf(sd_pane->fs_type_str, sizeof(sd_pane->fs_type_str), "SDMC");

    struct statvfs vfs;
    if (statvfs("sdmc:/", &vfs) == 0) {
        sd_pane->total_bytes = (u64)vfs.f_blocks * (u64)vfs.f_frsize;
        sd_pane->free_bytes  = (u64)vfs.f_bavail * (u64)vfs.f_frsize;
    }

    pv_scan_switch_root(sd_pane, filter);
}

void pv_storage_scan_usb(PvStoragePane *usb_pane, u32 usb_idx, PvFilterMode filter) {
    memset(usb_pane, 0, sizeof(*usb_pane));

    UsbHsFsDevice dev;
    if (!pv_storage_get_usb_device(usb_idx, &dev)) {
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
        snprintf(usb_pane->label, sizeof(usb_pane->label), "%s (%s)", dev.product_name, dev.name);
    } else if (dev.manufacturer[0] != '\0') {
        snprintf(usb_pane->label, sizeof(usb_pane->label), "%s (%s)", dev.manufacturer, dev.name);
    } else {
        snprintf(usb_pane->label, sizeof(usb_pane->label), "Unidad USB (%s)", dev.name);
    }

    char root_slash[80];
    snprintf(root_slash, sizeof(root_slash), "%s/", dev.name);
    struct statvfs vfs;
    if (statvfs(root_slash, &vfs) == 0) {
        usb_pane->total_bytes = (u64)vfs.f_blocks * (u64)vfs.f_frsize;
        usb_pane->free_bytes  = (u64)vfs.f_bavail * (u64)vfs.f_frsize;
    }

    pv_scan_switch_root(usb_pane, filter);
}

void pv_storage_cross_check(PvStoragePane *sd_pane, PvStoragePane *usb_pane) {
    if (!sd_pane || !usb_pane) return;

    for (u32 i = 0; i < sd_pane->app_count; i++) {
        sd_pane->apps[i].exists_on_other = false;
        if (!usb_pane->available) continue;
        char probe[PV_PATH_MAX];
        snprintf(probe, sizeof(probe), "%s/switch/%s", usb_pane->mount_root, sd_pane->apps[i].entry_name);
        struct stat st;
        if (stat(probe, &st) == 0) {
            sd_pane->apps[i].exists_on_other = true;
        }
    }

    for (u32 i = 0; i < usb_pane->app_count; i++) {
        usb_pane->apps[i].exists_on_other = false;
        if (!sd_pane->available) continue;
        char probe[PV_PATH_MAX];
        snprintf(probe, sizeof(probe), "%s/switch/%s", sd_pane->mount_root, usb_pane->apps[i].entry_name);
        struct stat st;
        if (stat(probe, &st) == 0) {
            usb_pane->apps[i].exists_on_other = true;
        }
    }
}
