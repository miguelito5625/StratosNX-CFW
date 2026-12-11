#include "pv_transfer.h"
#include "pv_storage.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PV_COPY_BUF_SIZE (2 * 1024 * 1024) /* 2 MiB chunk buffer */

static Thread g_worker_thread;
static bool   g_thread_created = false;

void pv_transfer_init(PvTransferState *state) {
    memset(state, 0, sizeof(*state));
    mutexInit(&state->lock);
    state->phase = PV_PHASE_IDLE;
}

void pv_transfer_exit(PvTransferState *state) {
    if (g_thread_created) {
        pv_transfer_request_cancel(state);
        threadWaitForExit(&g_worker_thread);
        threadClose(&g_worker_thread);
        g_thread_created = false;
    }
}

void pv_validate_transfer(const PvAppEntry *app,
                          const PvStoragePane *src_pane,
                          const PvStoragePane *dst_pane,
                          PvValidationReport *out) {
    memset(out, 0, sizeof(*out));
    if (!app || !src_pane || !dst_pane) {
        snprintf(out->blocking_reason, sizeof(out->blocking_reason), "Parametros invalidos.");
        return;
    }

    out->required_bytes  = app->total_bytes + PV_SAFETY_MARGIN;
    out->available_bytes = dst_pane->free_bytes;
    out->max_file_bytes  = app->max_file_bytes;

    /* 1. Destination available */
    out->usb_ready = dst_pane->available && src_pane->available;

    /* 2. Source & destination writable (Move requires deleting source after verifying destination) */
    bool src_writable = src_pane->available && src_pane->writable;
    out->dest_writable = dst_pane->available && dst_pane->writable && src_writable;

    /* 3. Protected app safety check */
    out->not_protected = !pv_is_protected_app(app->entry_name, app->display_name);

    /* 4. Raw SD requirement check when copying USB -> SD on StratosNX overlay */
    bool dst_is_sd = (strncmp(dst_pane->mount_root, "sdraw:", 6) == 0 ||
                      strncmp(dst_pane->mount_root, "sdmc:", 5) == 0);
    if (dst_is_sd && dst_pane->is_stratos_mitm && !dst_pane->raw_sd_active) {
        out->needs_package3_update = true;
    }

    /* 5. Free space check (with 32 MiB safety margin) */
    out->space_ok = dst_pane->available &&
                    (dst_pane->free_bytes >= out->required_bytes);

    /* 6. FAT32 4 GiB per-file check */
    if (dst_pane->available && dst_pane->is_fat32 && app->max_file_bytes > PV_FAT32_MAX_FILE) {
        out->fat32_ok = false;
    } else {
        out->fat32_ok = true;
    }

    /* 7. Conflict detection (avoid false positives from USB overlay on sdmc:) */
    if (dst_pane->available) {
        if (dst_is_sd && !dst_pane->raw_sd_active) {
            out->dest_exists = app->exists_on_other;
        } else {
            char dst_probe[PV_PATH_MAX];
            snprintf(dst_probe, sizeof(dst_probe), "%s/switch/%s", dst_pane->mount_root, app->entry_name);
            struct stat st;
            if (stat(dst_probe, &st) == 0) {
                out->dest_exists = true;
            }
        }
        if (out->dest_exists) {
            snprintf(out->warning_msg, sizeof(out->warning_msg),
                     "Ya existe en destino (%s). Al continuar se sobrescribira.",
                     dst_is_sd ? "microSD" : dst_pane->mount_root);
        }
    }

    /* Blocking reason priority */
    if (!out->usb_ready) {
        if (dst_pane->has_fat32_rejected_usb) {
            snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                     "USB en FAT32 no soportado en StratosNX. Formatea el USB en exFAT.");
        } else {
            snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                     "Conecta una unidad USB compatible (exFAT) antes de transferir.");
        }
    } else if (out->needs_package3_update) {
        snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                 "Actualiza atmosphere/package3 de StratosNX para transferir USB -> microSD.");
    } else if (!out->dest_writable) {
        if (!src_writable) {
            if (src_pane->is_stratos_mitm && strcmp(src_pane->fs_type_str, "NTFS") == 0) {
                snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                         "El origen USB es NTFS (solo lectura): no se puede mover porque no permite borrar el origen.");
            } else {
                snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                         "El almacenamiento origen es solo lectura: no se puede mover.");
            }
        } else if (dst_pane->is_stratos_mitm && strcmp(dst_pane->fs_type_str, "NTFS") == 0) {
            snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                     "La escritura en USB requiere formato exFAT (NTFS es solo lectura).");
        } else {
            snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                     "El almacenamiento destino esta en modo solo lectura.");
        }
    } else if (!out->not_protected) {
        snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                 "App protegida del sistema/CFW: no se permite moverla.");
    } else if (!out->fat32_ok) {
        char max_str[32];
        pv_format_bytes(app->max_file_bytes, max_str, sizeof(max_str));
        snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                 "Un archivo (%s) supera el limite de 4 GB de FAT32 en el destino.", max_str);
    } else if (!out->space_ok) {
        char need_s[32], free_s[32];
        pv_format_bytes(out->required_bytes, need_s, sizeof(need_s));
        pv_format_bytes(out->available_bytes, free_s, sizeof(free_s));
        snprintf(out->blocking_reason, sizeof(out->blocking_reason),
                 "Espacio insuficiente en destino (libre: %s, necesario: %s).", free_s, need_s);
    } else {
        out->can_transfer = true;
    }
}

static bool pv_is_cancelled(PvTransferState *st) {
    mutexLock(&st->lock);
    bool c = st->cancel_requested;
    mutexUnlock(&st->lock);
    return c;
}

static void pv_set_error(PvTransferState *st, const char *msg) {
    mutexLock(&st->lock);
    st->phase = PV_PHASE_ERROR;
    snprintf(st->error_msg, sizeof(st->error_msg), "%.255s", msg);
    snprintf(st->status_msg, sizeof(st->status_msg), "Error en la transferencia");
    mutexUnlock(&st->lock);
}

static void pv_set_status(PvTransferState *st, PvTransferPhase phase, const char *msg) {
    mutexLock(&st->lock);
    st->phase = phase;
    if (msg) snprintf(st->status_msg, sizeof(st->status_msg), "%.255s", msg);
    mutexUnlock(&st->lock);
}

static bool pv_ensure_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) {
        return S_ISDIR(st.st_mode);
    }
    return (mkdir(path, 0777) == 0 || errno == EEXIST);
}

static bool pv_remove_recursive(const char *path, int depth) {
    if (depth > 20) return false;
    struct stat st;
    if (stat(path, &st) != 0) return true;

    if (!S_ISDIR(st.st_mode)) {
        return (unlink(path) == 0);
    }

    DIR *dir = opendir(path);
    if (!dir) return false;

    bool ok = true;
    struct dirent *ent;
    char child[PV_PATH_MAX];
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) { ok = false; continue; }
        if (!pv_remove_recursive(child, depth + 1)) ok = false;
    }
    closedir(dir);

    if (rmdir(path) != 0) ok = false;
    return ok;
}

static bool pv_copy_single_file(PvTransferState *st, const char *src, const char *dst, u8 *buf, size_t buf_sz) {
    const char *base = strrchr(src, '/');
    base = base ? (base + 1) : src;
    mutexLock(&st->lock);
    snprintf(st->current_file, sizeof(st->current_file), "%.255s", base);
    mutexUnlock(&st->lock);

    FILE *fin = fopen(src, "rb");
    if (!fin) {
        int err_no = errno;
        char err[256];
        snprintf(err, sizeof(err), "No se pudo abrir origen: %.180s (err=%d)", base, err_no);
        pv_set_error(st, err);
        return false;
    }

    FILE *fout = fopen(dst, "wb");
    if (!fout) {
        int err_no = errno;
        fclose(fin);
        char err[256];
        snprintf(err, sizeof(err), "No se pudo crear destino: %.180s (err=%d)", base, err_no);
        pv_set_error(st, err);
        return false;
    }

    bool ok = true;
    while (true) {
        if (pv_is_cancelled(st)) {
            ok = false;
            break;
        }
        if ((st->src_side == PV_SIDE_USB || st->dst_side == PV_SIDE_USB) && pv_storage_get_usb_count() == 0) {
            pv_set_error(st, "Unidad USB desconectada durante la copia. Origen intacto.");
            ok = false;
            break;
        }

        size_t r = fread(buf, 1, buf_sz, fin);
        if (r > 0) {
            size_t w = fwrite(buf, 1, r, fout);
            if (w != r) {
                int err_no = errno;
                char err[256];
                snprintf(err, sizeof(err), "Error de escritura en %.160s (err=%d).", base, err_no);
                pv_set_error(st, err);
                ok = false;
                break;
            }
            u64 now = armGetSystemTick();
            mutexLock(&st->lock);
            st->bytes_copied += (u64)w;
            double elapsed_s = (double)(now - st->start_tick) / (double)armGetSystemTickFreq();
            if (elapsed_s > 0.05) {
                st->speed_mbps = ((double)st->bytes_copied / (double)PV_MIB) / elapsed_s;
            }
            mutexUnlock(&st->lock);
        }

        if (r < buf_sz) {
            if (ferror(fin)) {
                char err[256];
                snprintf(err, sizeof(err), "Error de lectura en origen: %.200s", base);
                pv_set_error(st, err);
                ok = false;
            }
            break;
        }
    }

    if (ok) {
        fflush(fout);
        fsync(fileno(fout));
    }
    fclose(fout);
    fclose(fin);

    if (ok) {
        mutexLock(&st->lock);
        st->files_copied++;
        mutexUnlock(&st->lock);
    } else {
        unlink(dst);
    }
    return ok;
}

static bool pv_copy_dir_recursive(PvTransferState *st, const char *src_dir, const char *dst_dir, u8 *buf, size_t buf_sz, int depth) {
    if (depth > 16) {
        pv_set_error(st, "Profundidad maxima de carpetas excedida.");
        return false;
    }
    if (!pv_ensure_dir(dst_dir)) {
        int err_no = errno;
        const char *base = strrchr(dst_dir, '/');
        base = base ? (base + 1) : dst_dir;
        char err[256];
        snprintf(err, sizeof(err), "No se pudo crear carpeta destino: %.160s (err=%d)", base, err_no);
        pv_set_error(st, err);
        return false;
    }

    DIR *dir = opendir(src_dir);
    if (!dir) {
        pv_set_error(st, "No se pudo leer carpeta origen.");
        return false;
    }

    bool ok = true;
    struct dirent *ent;
    char s_child[PV_PATH_MAX];
    char d_child[PV_PATH_MAX];
    while (ok && (ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (pv_is_cancelled(st)) { ok = false; break; }

        int ns = snprintf(s_child, sizeof(s_child), "%s/%s", src_dir, ent->d_name);
        int nd = snprintf(d_child, sizeof(d_child), "%s/%s", dst_dir, ent->d_name);
        if (ns < 0 || (size_t)ns >= sizeof(s_child) || nd < 0 || (size_t)nd >= sizeof(d_child)) {
            pv_set_error(st, "Ruta demasiado larga durante la transferencia.");
            ok = false;
            break;
        }

        struct stat s_st;
        if (stat(s_child, &s_st) != 0) {
            pv_set_error(st, "No se pudo leer metadatos de archivo origen.");
            ok = false;
            break;
        }

        if (S_ISDIR(s_st.st_mode)) {
            ok = pv_copy_dir_recursive(st, s_child, d_child, buf, buf_sz, depth + 1);
        } else if (S_ISREG(s_st.st_mode)) {
            ok = pv_copy_single_file(st, s_child, d_child, buf, buf_sz);
        }
    }

    closedir(dir);
    return ok;
}

static bool pv_verify_recursive(PvTransferState *st, const char *src_path, const char *dst_path, int depth, u32 *v_files, u64 *v_bytes) {
    if (depth > 16) return false;
    if (pv_is_cancelled(st)) return false;

    struct stat s_st, d_st;
    if (stat(src_path, &s_st) != 0 || stat(dst_path, &d_st) != 0) return false;

    if (S_ISREG(s_st.st_mode)) {
        if (!S_ISREG(d_st.st_mode)) return false;
        if (s_st.st_size != d_st.st_size) return false;
        (*v_files)++;
        (*v_bytes) += (u64)d_st.st_size;
        mutexLock(&st->lock);
        st->files_verified = *v_files;
        mutexUnlock(&st->lock);
        return true;
    }

    if (!S_ISDIR(s_st.st_mode) || !S_ISDIR(d_st.st_mode)) return false;

    DIR *dir = opendir(src_path);
    if (!dir) return false;

    bool ok = true;
    struct dirent *ent;
    char s_child[PV_PATH_MAX];
    char d_child[PV_PATH_MAX];
    while (ok && (ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        int ns = snprintf(s_child, sizeof(s_child), "%s/%s", src_path, ent->d_name);
        int nd = snprintf(d_child, sizeof(d_child), "%s/%s", dst_path, ent->d_name);
        if (ns < 0 || (size_t)ns >= sizeof(s_child) || nd < 0 || (size_t)nd >= sizeof(d_child)) {
            ok = false;
            break;
        }
        ok = pv_verify_recursive(st, s_child, d_child, depth + 1, v_files, v_bytes);
    }
    closedir(dir);
    return ok;
}

static void pv_transfer_worker(void *arg) {
    PvTransferState *st = (PvTransferState *)arg;

    pv_set_status(st, PV_PHASE_PREPARING, "Preparando destino...");

    char dst_switch_dir[PV_PATH_MAX];
    const char *slash = strrchr(st->dst_path, '/');
    if (slash && (size_t)(slash - st->dst_path) < sizeof(dst_switch_dir)) {
        size_t len = (size_t)(slash - st->dst_path);
        memcpy(dst_switch_dir, st->dst_path, len);
        dst_switch_dir[len] = '\0';
        if (!pv_ensure_dir(dst_switch_dir)) {
            pv_set_error(st, "No se pudo crear la carpeta /switch en el destino.");
            mutexLock(&st->lock);
            st->active = false;
            mutexUnlock(&st->lock);
            return;
        }
    }

    u8 *buf = (u8 *)malloc(PV_COPY_BUF_SIZE);
    if (!buf) {
        pv_set_error(st, "Memoria insuficiente para el buffer de copia (2 MB).");
        mutexLock(&st->lock);
        st->active = false;
        mutexUnlock(&st->lock);
        return;
    }

    mutexLock(&st->lock);
    st->start_tick = armGetSystemTick();
    st->phase = PV_PHASE_COPYING;
    snprintf(st->status_msg, sizeof(st->status_msg), "Copiando archivos...");
    mutexUnlock(&st->lock);

    bool ok = false;
    if (st->is_directory) {
        ok = pv_copy_dir_recursive(st, st->src_path, st->dst_path, buf, PV_COPY_BUF_SIZE, 0);
    } else {
        ok = pv_copy_single_file(st, st->src_path, st->dst_path, buf, PV_COPY_BUF_SIZE);
    }
    free(buf);

    if (pv_is_cancelled(st)) {
        if (!st->overwrite_existing) {
            pv_remove_recursive(st->dst_path, 0);
        }
        pv_set_status(st, PV_PHASE_CANCELLED, "Transferencia cancelada. Origen intacto.");
        mutexLock(&st->lock);
        st->active = false;
        mutexUnlock(&st->lock);
        return;
    }

    if (!ok) {
        if (!st->overwrite_existing) {
            pv_remove_recursive(st->dst_path, 0);
        }
        mutexLock(&st->lock);
        st->active = false;
        mutexUnlock(&st->lock);
        return;
    }

    pv_set_status(st, PV_PHASE_VERIFYING, "Verificando integridad de archivos...");
    u32 v_files = 0;
    u64 v_bytes = 0;
    bool verified = pv_verify_recursive(st, st->src_path, st->dst_path, 0, &v_files, &v_bytes);
    if (!verified || v_files != st->total_files || v_bytes != st->total_bytes) {
        pv_set_error(st, "Fallo la verificacion de integridad. Origen conservado intacto.");
        mutexLock(&st->lock);
        st->active = false;
        mutexUnlock(&st->lock);
        return;
    }

    /* Clean stale CoW overlay folder if we just restored an app back onto physical microSD */
    if (st->dst_side == PV_SIDE_SD && slash && slash[1] != '\0') {
        char cow_path[PV_PATH_MAX];
        const char *sd_root = pv_storage_has_raw_sd() ? "sdraw:" : "sdmc:";
        snprintf(cow_path, sizeof(cow_path), "%s/atmosphere/vgc_usb_overlay/switch/%s", sd_root, slash + 1);
        pv_remove_recursive(cow_path, 0);
    }

    if (st->mode == PV_TRANSFER_MOVE) {
        pv_set_status(st, PV_PHASE_DELETING_SRC, "Verificado OK. Liberando espacio en origen...");
        if (!pv_remove_recursive(st->src_path, 0)) {
            pv_set_error(st, "Copiado y verificado OK, pero no se pudo borrar el origen (revisa permisos o formato).");
            mutexLock(&st->lock);
            st->active = false;
            mutexUnlock(&st->lock);
            return;
        }
        pv_set_status(st, PV_PHASE_DONE, "Movido y verificado correctamente.");
    } else {
        pv_set_status(st, PV_PHASE_DONE, "Copiado y verificado correctamente.");
    }

    mutexLock(&st->lock);
    st->active = false;
    mutexUnlock(&st->lock);
}

bool pv_transfer_start(PvTransferState *state,
                       const PvAppEntry *app,
                       PvSide src_side,
                       const PvStoragePane *src_pane,
                       const PvStoragePane *dst_pane,
                       PvTransferMode mode,
                       bool overwrite_existing) {
    if (!state || !app || !src_pane || !dst_pane) return false;
    pv_transfer_join_if_done(state);
    if (g_thread_created) return false;

    mutexLock(&state->lock);
    state->active             = true;
    state->cancel_requested   = false;
    state->src_side           = src_side;
    state->dst_side           = (src_side == PV_SIDE_SD) ? PV_SIDE_USB : PV_SIDE_SD;
    state->mode               = mode;
    state->phase              = PV_PHASE_PREPARING;
    state->is_directory       = app->is_directory;
    state->overwrite_existing = overwrite_existing;
    state->total_bytes        = app->total_bytes;
    state->bytes_copied       = 0;
    state->total_files        = app->file_count;
    state->files_copied       = 0;
    state->files_verified     = 0;
    state->speed_mbps         = 0.0;
    state->current_file[0]    = '\0';
    state->error_msg[0]       = '\0';
    snprintf(state->app_name, sizeof(state->app_name), "%.255s", app->display_name);
    snprintf(state->src_path, sizeof(state->src_path), "%s", app->full_path);
    snprintf(state->dst_path, sizeof(state->dst_path), "%s/switch/%s", dst_pane->mount_root, app->entry_name);
    snprintf(state->status_msg, sizeof(state->status_msg), "Iniciando transferencia...");
    mutexUnlock(&state->lock);

    Result rc = threadCreate(&g_worker_thread, pv_transfer_worker, state, NULL, 0x40000, 0x2C, -2);
    if (R_FAILED(rc)) {
        pv_set_error(state, "No se pudo crear el hilo de transferencia.");
        mutexLock(&state->lock);
        state->active = false;
        mutexUnlock(&state->lock);
        return false;
    }

    rc = threadStart(&g_worker_thread);
    if (R_FAILED(rc)) {
        threadClose(&g_worker_thread);
        pv_set_error(state, "No se pudo iniciar el hilo de transferencia.");
        mutexLock(&state->lock);
        state->active = false;
        mutexUnlock(&state->lock);
        return false;
    }

    g_thread_created = true;
    return true;
}

void pv_transfer_request_cancel(PvTransferState *state) {
    if (!state) return;
    mutexLock(&state->lock);
    state->cancel_requested = true;
    mutexUnlock(&state->lock);
}

bool pv_transfer_is_running(PvTransferState *state) {
    if (!state) return false;
    mutexLock(&state->lock);
    bool a = state->active;
    mutexUnlock(&state->lock);
    return a;
}

void pv_transfer_join_if_done(PvTransferState *state) {
    if (!g_thread_created) return;
    if (!pv_transfer_is_running(state)) {
        threadWaitForExit(&g_worker_thread);
        threadClose(&g_worker_thread);
        g_thread_created = false;
    }
}
