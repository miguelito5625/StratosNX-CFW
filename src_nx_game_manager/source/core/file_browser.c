#include "file_browser.h"
#include "logger.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void file_browser_init(FileBrowserState *fb) {
    if (!fb) return;
    memset(fb, 0, sizeof(*fb));
    fb->at_root = true;
    snprintf(fb->current_display_path, sizeof(fb->current_display_path), "/ (Raíz del sistema)");
}

void file_browser_free(FileBrowserState *fb) {
    if (!fb) return;
    free(fb->entries);
    fb->entries     = NULL;
    fb->entry_count = 0;
    fb->entry_cap   = 0;
}

PkgFileFormat file_browser_detect_format(const char *filename) {
    if (!filename || !filename[0]) return PKG_FMT_UNKNOWN;
    /* Ignore hidden macOS AppleDouble files like "._game.nsp" */
    if (filename[0] == '.' && filename[1] == '_') return PKG_FMT_UNKNOWN;

    const char *dot = strrchr(filename, '.');
    if (!dot || dot == filename) return PKG_FMT_UNKNOWN;

    if (strcasecmp(dot, ".nsp") == 0) return PKG_FMT_NSP;
    if (strcasecmp(dot, ".nsz") == 0) return PKG_FMT_NSZ;
    if (strcasecmp(dot, ".xci") == 0) return PKG_FMT_XCI;
    if (strcasecmp(dot, ".xcz") == 0) return PKG_FMT_XCZ;
    return PKG_FMT_UNKNOWN;
}

const char *file_browser_format_str(PkgFileFormat fmt) {
    switch (fmt) {
        case PKG_FMT_NSP: return "NSP";
        case PKG_FMT_NSZ: return "NSZ";
        case PKG_FMT_XCI: return "XCI";
        case PKG_FMT_XCZ: return "XCZ";
        default:          return "FILE";
    }
}

static bool fb_push_entry(FileBrowserState *fb, const FileBrowserEntry *item) {
    if (fb->entry_count >= fb->entry_cap) {
        u32 ncap = (fb->entry_cap == 0) ? 64 : (fb->entry_cap * 2);
        FileBrowserEntry *nb = (FileBrowserEntry *)realloc(fb->entries, ncap * sizeof(FileBrowserEntry));
        if (!nb) return false;
        fb->entries   = nb;
        fb->entry_cap = ncap;
    }
    fb->entries[fb->entry_count++] = *item;
    return true;
}

static int compare_fb_entries(const void *a, const void *b) {
    const FileBrowserEntry *ea = (const FileBrowserEntry *)a;
    const FileBrowserEntry *eb = (const FileBrowserEntry *)b;

    /* Order: Parent dir (..) -> Directories -> Compatible files */
    int ra = (ea->kind == FB_ENTRY_PARENT_DIR) ? 0 : ((ea->kind == FB_ENTRY_DIR) ? 1 : 2);
    int rb = (eb->kind == FB_ENTRY_PARENT_DIR) ? 0 : ((eb->kind == FB_ENTRY_DIR) ? 1 : 2);
    if (ra != rb) return (ra < rb) ? -1 : 1;
    return strcasecmp(ea->name, eb->name);
}

static void populate_root_entries(FileBrowserState *fb, const StorageSnapshot *st) {
    fb->entry_count = 0;
    fb->at_root     = true;
    fb->rel_path[0] = '\0';
    fb->depth       = 0;
    snprintf(fb->current_display_path, sizeof(fb->current_display_path), "/ (Raíz del sistema)");

    /* 1. MicroSD row */
    FileBrowserEntry sd_row;
    memset(&sd_row, 0, sizeof(sd_row));
    sd_row.kind    = FB_ENTRY_DRIVE_SD;
    sd_row.is_usb  = false;
    sd_row.enabled = (st && st->sd.available);
    snprintf(sd_row.name, sizeof(sd_row.name), "Tarjeta MicroSD (sdmc:/)");
    if (st && st->sd.available) {
        snprintf(sd_row.mount_root,   sizeof(sd_row.mount_root),   "%s", st->sd.mount_root);
        snprintf(sd_row.display_root, sizeof(sd_row.display_root), "sdmc:");
        snprintf(sd_row.fs_type_str,  sizeof(sd_row.fs_type_str),  "%s", st->sd.fs_type_str);
        sd_row.total_bytes  = st->sd.total_bytes;
        sd_row.free_bytes   = st->sd.free_bytes;
        sd_row.used_percent = st->sd.used_percent;

        char f_s[32], t_s[32];
        storage_format_size_1dp(st->sd.free_bytes, f_s, sizeof(f_s));
        storage_format_capacity_compact(st->sd.total_bytes, t_s, sizeof(t_s));
        snprintf(sd_row.subtitle, sizeof(sd_row.subtitle),
                 "Espacio libre: %s / %s (Usado: %.1f%%)  •  Sistema de archivos: sdmc:/",
                 f_s, t_s, st->sd.used_percent);
    } else {
        snprintf(sd_row.mount_root,   sizeof(sd_row.mount_root),   "sdmc:");
        snprintf(sd_row.display_root, sizeof(sd_row.display_root), "sdmc:");
        snprintf(sd_row.subtitle, sizeof(sd_row.subtitle), "Tarjeta MicroSD no disponible");
    }
    fb_push_entry(fb, &sd_row);

    /* 2. USB volume row(s) */
    StorageVolumeInfo usb_vols[BROWSER_MAX_USB_VOLS];
    u32 usb_cnt = storage_get_usb_volumes(usb_vols, BROWSER_MAX_USB_VOLS);

    if (usb_cnt == 0) {
        FileBrowserEntry usb_row;
        memset(&usb_row, 0, sizeof(usb_row));
        usb_row.kind    = FB_ENTRY_DRIVE_USB;
        usb_row.is_usb  = true;
        usb_row.enabled = false;
        snprintf(usb_row.name, sizeof(usb_row.name), "Unidad USB — No conectada");
        snprintf(usb_row.display_root, sizeof(usb_row.display_root), "usb:");
        if (st && st->usb_fat32_rejected_stratos) {
            snprintf(usb_row.subtitle, sizeof(usb_row.subtitle),
                     "Unidad USB FAT32 detectada pero no montada por CFW (usa exFAT/NTFS)");
        } else {
            snprintf(usb_row.subtitle, sizeof(usb_row.subtitle),
                     "Conecta una unidad USB (FAT32 / exFAT / NTFS) para explorar archivos");
        }
        fb_push_entry(fb, &usb_row);
    } else {
        for (u32 i = 0; i < usb_cnt; i++) {
            const StorageVolumeInfo *v = &usb_vols[i];
            FileBrowserEntry usb_row;
            memset(&usb_row, 0, sizeof(usb_row));
            usb_row.kind         = FB_ENTRY_DRIVE_USB;
            usb_row.is_usb       = true;
            usb_row.enabled      = v->available;
            usb_row.total_bytes  = v->total_bytes;
            usb_row.free_bytes   = v->free_bytes;
            usb_row.used_percent = v->used_percent;
            snprintf(usb_row.mount_root,  sizeof(usb_row.mount_root),  "%s", v->mount_root);
            snprintf(usb_row.fs_type_str, sizeof(usb_row.fs_type_str), "%s", v->fs_type_str);

            if (usb_cnt == 1) {
                snprintf(usb_row.display_root, sizeof(usb_row.display_root), "usb:");
                snprintf(usb_row.name, sizeof(usb_row.name), "Unidad USB (usb:/)");
            } else {
                snprintf(usb_row.display_root, sizeof(usb_row.display_root), "%s", v->mount_root);
                snprintf(usb_row.name, sizeof(usb_row.name), "Unidad USB %u (%s/ — %s)",
                         (unsigned)(i + 1), v->mount_root,
                         v->device_label[0] ? v->device_label : v->fs_type_str);
            }

            char f_s[32], t_s[32];
            storage_format_size_1dp(v->free_bytes, f_s, sizeof(f_s));
            storage_format_capacity_compact(v->total_bytes, t_s, sizeof(t_s));
            snprintf(usb_row.subtitle, sizeof(usb_row.subtitle),
                     "Espacio libre: %s / %s (Usado: %.1f%%)  •  Sistema de archivos: %s/ (%s)",
                     f_s, t_s, v->used_percent, usb_row.display_root,
                     v->fs_type_str[0] ? v->fs_type_str : "USB");
            fb_push_entry(fb, &usb_row);
        }
    }

    if (fb->selected_row < 0) fb->selected_row = 0;
    if (fb->selected_row >= (int)fb->entry_count) fb->selected_row = (int)fb->entry_count - 1;
    fb->scroll_top = 0;
}

static void populate_directory_entries(FileBrowserState *fb) {
    fb->entry_count = 0;
    fb->at_root     = false;

    char open_dir[640];
    if (fb->rel_path[0]) {
        snprintf(open_dir, sizeof(open_dir), "%s/%s", fb->active_mount_root, fb->rel_path);
        snprintf(fb->current_display_path, sizeof(fb->current_display_path),
                 "%s/%s/", fb->active_display_root, fb->rel_path);
    } else {
        snprintf(open_dir, sizeof(open_dir), "%s/", fb->active_mount_root);
        snprintf(fb->current_display_path, sizeof(fb->current_display_path),
                 "%s/", fb->active_display_root);
    }

    /* Always include ".. [Directorio superior]" at index 0 */
    FileBrowserEntry up;
    memset(&up, 0, sizeof(up));
    up.kind    = FB_ENTRY_PARENT_DIR;
    up.enabled = true;
    snprintf(up.name, sizeof(up.name), ".. [Directorio superior]");
    snprintf(up.subtitle, sizeof(up.subtitle), "%s",
             fb->rel_path[0] ? "Subir al directorio anterior"
                             : "Volver a la raíz de almacenamientos");
    fb_push_entry(fb, &up);

    DIR *dir = opendir(open_dir);
    if (!dir) {
        int e = errno;
        LOG_ERRNO("[BROWSER] opendir", e);
        LOG_WARN("[BROWSER] Failed to open directory \"%s\"", open_dir);
        fb->selected_row = 0;
        fb->scroll_top   = 0;
        return;
    }

    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        /* Ignore hidden dot directories/AppleDouble files */
        if (de->d_name[0] == '.' && de->d_name[1] == '_') continue;

        char full[640];
        char disp[640];
        if (fb->rel_path[0]) {
            snprintf(full, sizeof(full), "%.31s/%.350s/%.250s", fb->active_mount_root, fb->rel_path, de->d_name);
            snprintf(disp, sizeof(disp), "%.31s/%.350s/%.250s", fb->active_display_root, fb->rel_path, de->d_name);
        } else {
            snprintf(full, sizeof(full), "%.31s/%.255s", fb->active_mount_root, de->d_name);
            snprintf(disp, sizeof(disp), "%.31s/%.255s", fb->active_display_root, de->d_name);
        }

        bool is_dir = false;
        u64 fsize = 0;

        if (de->d_type == DT_DIR) {
            is_dir = true;
        } else {
            struct stat st;
            if (stat(full, &st) == 0) {
                if (S_ISDIR(st.st_mode)) {
                    is_dir = true;
                } else {
                    fsize = (st.st_size > 0) ? (u64)st.st_size : 0;
                }
            } else {
                continue;
            }
        }

        if (is_dir) {
            FileBrowserEntry item;
            memset(&item, 0, sizeof(item));
            item.kind    = FB_ENTRY_DIR;
            item.enabled = true;
            snprintf(item.name,         sizeof(item.name),         "%s", de->d_name);
            snprintf(item.full_path,    sizeof(item.full_path),    "%s", full);
            snprintf(item.display_path, sizeof(item.display_path), "%s", disp);
            snprintf(item.subtitle,     sizeof(item.subtitle),     "Carpeta");
            fb_push_entry(fb, &item);
        } else {
            /* Strict filter: ONLY show compatible Super XCI source formats (.nsp, .nsz, .xci, .xcz) */
            PkgFileFormat fmt = file_browser_detect_format(de->d_name);
            if (fmt == PKG_FMT_UNKNOWN) continue;

            if (fsize == 0) {
                struct stat st;
                if (stat(full, &st) == 0 && st.st_size > 0) fsize = (u64)st.st_size;
            }

            FileBrowserEntry item;
            memset(&item, 0, sizeof(item));
            item.kind       = FB_ENTRY_FILE;
            item.enabled    = true;
            item.format     = fmt;
            item.size_bytes = fsize;
            snprintf(item.name,         sizeof(item.name),         "%s", de->d_name);
            snprintf(item.full_path,    sizeof(item.full_path),    "%s", full);
            snprintf(item.display_path, sizeof(item.display_path), "%s", disp);
            fb_push_entry(fb, &item);
        }
    }

    closedir(dir);

    if (fb->entry_count > 1) {
        qsort(fb->entries, fb->entry_count, sizeof(FileBrowserEntry), compare_fb_entries);
    }

    if (fb->selected_row < 0) fb->selected_row = 0;
    if (fb->selected_row >= (int)fb->entry_count) fb->selected_row = (int)fb->entry_count - 1;
    if (fb->scroll_top < 0) fb->scroll_top = 0;
}

void file_browser_open_root(FileBrowserState *fb, const StorageSnapshot *st) {
    if (!fb) return;
    fb->selected_row = 0;
    fb->scroll_top   = 0;
    populate_root_entries(fb, st);
}

void file_browser_refresh(FileBrowserState *fb, const StorageSnapshot *st) {
    if (!fb) return;
    if (fb->at_root) {
        populate_root_entries(fb, st);
    } else {
        /* If browsing USB and USB was disconnected, fall back cleanly to root */
        if (fb->active_is_usb && st && !st->usb.available) {
            LOG_WARN("[BROWSER] Active USB drive disconnected; returning to storage root");
            file_browser_open_root(fb, st);
            return;
        }
        populate_directory_entries(fb);
    }
}

bool file_browser_enter_entry(FileBrowserState *fb, int idx, const StorageSnapshot *st) {
    if (!fb || idx < 0 || idx >= (int)fb->entry_count) return false;
    const FileBrowserEntry *e = &fb->entries[idx];
    if (!e->enabled) return false;

    if (e->kind == FB_ENTRY_PARENT_DIR) {
        return file_browser_go_up(fb, st);
    }

    if (e->kind == FB_ENTRY_DRIVE_SD || e->kind == FB_ENTRY_DRIVE_USB) {
        if (fb->depth < BROWSER_MAX_DEPTH) {
            fb->parent_sel_stack[fb->depth]    = fb->selected_row;
            fb->parent_scroll_stack[fb->depth] = fb->scroll_top;
            fb->depth++;
        }
        fb->active_is_usb = e->is_usb;
        snprintf(fb->active_mount_root,   sizeof(fb->active_mount_root),   "%s", e->mount_root);
        snprintf(fb->active_display_root, sizeof(fb->active_display_root), "%s", e->display_root);
        fb->rel_path[0]  = '\0';
        fb->selected_row = 0;
        fb->scroll_top   = 0;
        populate_directory_entries(fb);
        LOG_INFO("[BROWSER] Entered storage root: %s (display=%s/) -> %u items",
                 fb->active_mount_root, fb->active_display_root,
                 (unsigned)(fb->entry_count > 0 ? fb->entry_count - 1 : 0));
        return true;
    }

    if (e->kind == FB_ENTRY_DIR) {
        if (fb->depth < BROWSER_MAX_DEPTH) {
            fb->parent_sel_stack[fb->depth]    = fb->selected_row;
            fb->parent_scroll_stack[fb->depth] = fb->scroll_top;
            fb->depth++;
        }
        char next_rel[512];
        if (fb->rel_path[0]) {
            snprintf(next_rel, sizeof(next_rel), "%.250s/%.250s", fb->rel_path, e->name);
        } else {
            snprintf(next_rel, sizeof(next_rel), "%.500s", e->name);
        }
        snprintf(fb->rel_path, sizeof(fb->rel_path), "%s", next_rel);
        fb->selected_row = 0;
        fb->scroll_top   = 0;
        populate_directory_entries(fb);
        return true;
    }

    return false;
}

bool file_browser_go_up(FileBrowserState *fb, const StorageSnapshot *st) {
    if (!fb || fb->at_root) return false;

    int restore_sel    = 0;
    int restore_scroll = 0;
    if (fb->depth > 0) {
        fb->depth--;
        restore_sel    = fb->parent_sel_stack[fb->depth];
        restore_scroll = fb->parent_scroll_stack[fb->depth];
    }

    if (!fb->rel_path[0]) {
        /* At drive root -> go back to storage root */
        fb->selected_row = restore_sel;
        fb->scroll_top   = restore_scroll;
        populate_root_entries(fb, st);
        return true;
    }

    char *last_slash = strrchr(fb->rel_path, '/');
    if (last_slash) {
        *last_slash = '\0';
    } else {
        fb->rel_path[0] = '\0';
    }
    fb->selected_row = restore_sel;
    fb->scroll_top   = restore_scroll;
    populate_directory_entries(fb);
    return true;
}

bool file_browser_is_selected(const FileBrowserState *fb, const char *full_path) {
    if (!fb || !full_path || !full_path[0]) return false;
    for (u32 i = 0; i < fb->selection.count; i++) {
        if (strcmp(fb->selection.items[i].full_path, full_path) == 0) {
            return true;
        }
    }
    return false;
}

bool file_browser_toggle_file(FileBrowserState *fb, int entry_idx, bool *out_now_selected,
                              char *out_err, size_t err_sz) {
    if (out_now_selected) *out_now_selected = false;
    if (out_err && err_sz > 0) out_err[0] = '\0';
    if (!fb || entry_idx < 0 || entry_idx >= (int)fb->entry_count) return false;

    const FileBrowserEntry *e = &fb->entries[entry_idx];
    if (e->kind != FB_ENTRY_FILE) return false;

    /* Check if already selected -> remove */
    for (u32 i = 0; i < fb->selection.count; i++) {
        if (strcmp(fb->selection.items[i].full_path, e->full_path) == 0) {
            u64 removed_sz = fb->selection.items[i].size_bytes;
            if (fb->selection.total_bytes >= removed_sz) fb->selection.total_bytes -= removed_sz;
            else fb->selection.total_bytes = 0;

            for (u32 j = i + 1; j < fb->selection.count; j++) {
                fb->selection.items[j - 1] = fb->selection.items[j];
            }
            fb->selection.count--;
            LOG_INFO("[BROWSER] Deselected file: \"%s\" (total selected=%u)",
                     e->display_path, (unsigned)fb->selection.count);
            if (out_now_selected) *out_now_selected = false;
            return true;
        }
    }

    /* Otherwise add */
    if (fb->selection.count >= BROWSER_MAX_SELECTED) {
        if (out_err) {
            snprintf(out_err, err_sz, "Límite alcanzado: máximo %u archivos seleccionados.",
                     (unsigned)BROWSER_MAX_SELECTED);
        }
        return false;
    }

    SelectedSourceFile *dst = &fb->selection.items[fb->selection.count++];
    memset(dst, 0, sizeof(*dst));
    snprintf(dst->full_path,    sizeof(dst->full_path),    "%s", e->full_path);
    snprintf(dst->display_path, sizeof(dst->display_path), "%s", e->display_path);
    snprintf(dst->filename,     sizeof(dst->filename),     "%s", e->name);
    dst->size_bytes = e->size_bytes;
    dst->format     = e->format;
    fb->selection.total_bytes += e->size_bytes;

    LOG_INFO("[BROWSER] Selected file: \"%s\" (%s, %llu bytes, total selected=%u)",
             e->display_path, file_browser_format_str(e->format),
             (unsigned long long)e->size_bytes, (unsigned)fb->selection.count);
    if (out_now_selected) *out_now_selected = true;
    return true;
}

void file_browser_clear_selection(FileBrowserState *fb) {
    if (!fb) return;
    memset(&fb->selection, 0, sizeof(fb->selection));
}
