#include "xci_builder.h"
#include "logger.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define XCI_MAGIC_HEAD          0x44414548u /* "HEAD" */
#define HFS0_MAGIC              0x30534648u /* "HFS0" */
#define XCI_SECTOR_SIZE         0x200ULL
#define XCI_ROOT_HFS0_OFFSET    0xF000ULL
#define XCI_ROOT_HFS0_SIZE      0x200ULL
#define XCI_UPDATE_HFS0_OFFSET  0xF200ULL
#define XCI_NORMAL_HFS0_OFFSET  0xF400ULL
#define XCI_SECURE_HFS0_OFFSET  0x10000ULL
#define XCI_SPLIT_PART_SIZE     0xFFFF0000ULL /* 4 GiB - 64 KiB (FAT32 safe, 512B/64KB aligned) */
#define XCI_MAX_SPLIT_PARTS     16
#define XCI_IO_BUF_SIZE         (2U * 1024U * 1024U) /* 2 MiB streaming buffer */
#define XCI_MAX_SECURE_FILES    (TITLE_MAX_NCAS + TITLE_MAX_RIGHTS * 2)

#define TICKET_RSA2048_SIZE     0x2C0u
#define TICKET_SLOT_SIZE        0x400u
#define TICKET_LIST_ENTRY_SIZE  0x20u
#define SYS_SAVE_COMMON_TIK     0x80000000000000E1ULL

#pragma pack(push, 1)
typedef struct {
    u8  signature[0x100];      /* 0x000 */
    u32 magic;                 /* 0x100: "HEAD" */
    u32 secure_area_block;     /* 0x104: 0x10000 / 0x200 = 0x80 */
    u32 backup_area_block;     /* 0x108: 0xFFFFFFFF */
    u8  title_kek_index;       /* 0x10C */
    u8  card_size_id;          /* 0x10D: 0xFA=1GB..0xE2=32GB */
    u8  header_version;        /* 0x10E */
    u8  flags;                 /* 0x10F */
    u64 package_id;            /* 0x110: 8 bytes */
    u32 valid_data_end_block;  /* 0x118: 4 bytes (units of 0x200) */
    u32 reserved_11c;          /* 0x11C */
    u8  reversed_iv[16];       /* 0x120 */
    u64 root_hfs0_offset;      /* 0x130 */
    u64 root_hfs0_size;        /* 0x138 */
    u8  root_hfs0_hash[32];    /* 0x140 */
    u8  initial_data_hash[32]; /* 0x160 */
    u32 sel_sec;               /* 0x180 */
    u32 sel_t1_key;            /* 0x184 */
    u32 sel_key;               /* 0x188 */
    u32 lim_area;              /* 0x18C */
    u8  reserved_190[0x70];    /* 0x190..0x1FF */
} XciHeaderRaw;

typedef struct {
    u32 magic;                 /* "HFS0" */
    u32 num_files;
    u32 string_table_size;
    u32 reserved;
} Hfs0HeaderRaw;

typedef struct {
    u64 data_offset;
    u64 data_size;
    u32 string_table_offset;
    u32 hashed_size;
    u64 reserved;
    u8  sha256[32];
} Hfs0EntryRaw;
#pragma pack(pop)

_Static_assert(sizeof(XciHeaderRaw) == 0x200, "XciHeaderRaw must be 0x200 bytes");
_Static_assert(sizeof(Hfs0HeaderRaw) == 0x10, "Hfs0HeaderRaw must be 0x10 bytes");
_Static_assert(sizeof(Hfs0EntryRaw) == 0x40,  "Hfs0EntryRaw must be 0x40 bytes");

typedef struct {
    bool         is_mem_blob;
    char         hfs0_name[64];
    u64          size;
    u64          rel_offset;   /* Relative to secure HFS0 data start */
    u64          abs_offset;   /* Absolute offset in XCI */
    u32          hashed_size;
    u8           sha256[32];
    /* If NCA: */
    NcmStorageId storage_id;
    NcmContentId content_id;
    /* If memory blob (.tik / .cert): */
    u8          *blob;
} SecureFileItem;

/* ---- Split-aware sequential writer (writes to .xci.tmp / .xcN.tmp and renames atomically at end) ---- */
typedef struct {
    bool is_split;
    char base_no_ext[512];
    char part_paths[XCI_MAX_SPLIT_PARTS][544];
    u64  part_sizes[XCI_MAX_SPLIT_PARTS];
    u32  part_count;
    u32  cur_part_idx;
    u64  cur_part_written;
    u64  total_written;
    FILE *fp;
} XciSplitWriter;

static u64 align_up_512(u64 v) {
    return (v + 0x1FFULL) & ~0x1FFULL;
}

static u8 pick_card_size_id(u64 total_size) {
    if (total_size <= 0x3B800000ULL)  return 0xFA; /* 1 GB */
    if (total_size <= 0x77000000ULL)  return 0xF8; /* 2 GB */
    if (total_size <= 0xEE000000ULL)  return 0xF0; /* 4 GB */
    if (total_size <= 0x1DC000000ULL) return 0xE0; /* 8 GB */
    if (total_size <= 0x3B8000000ULL) return 0xE1; /* 16 GB */
    return 0xE2;                                   /* 32 GB */
}

static void format_part_path(const char *base_no_ext, bool is_split, u32 part_idx, bool is_temp,
                             char *out, size_t out_sz) {
    const char *suf = is_temp ? ".tmp" : "";
    if (!is_split) {
        snprintf(out, out_sz, "%s.xci%s", base_no_ext, suf);
    } else {
        snprintf(out, out_sz, "%s.xc%u%s", base_no_ext, (unsigned)part_idx, suf);
    }
}

static void remove_temp_outputs(const char *base_no_ext) {
    if (!base_no_ext || !base_no_ext[0]) return;
    char p[544];
    snprintf(p, sizeof(p), "%s.xci.tmp", base_no_ext);
    remove(p);
    for (u32 i = 0; i < XCI_MAX_SPLIT_PARTS; i++) {
        snprintf(p, sizeof(p), "%s.xc%u.tmp", base_no_ext, (unsigned)i);
        remove(p);
    }
}

static void remove_existing_outputs(const char *base_no_ext) {
    char p[544];
    remove_temp_outputs(base_no_ext);
    snprintf(p, sizeof(p), "%s.xci", base_no_ext);
    remove(p);
    for (u32 i = 0; i < XCI_MAX_SPLIT_PARTS; i++) {
        snprintf(p, sizeof(p), "%s.xc%u", base_no_ext, (unsigned)i);
        if (remove(p) != 0 && errno == ENOENT && i > 0) break;
    }
}

static bool split_writer_open_part(XciSplitWriter *w, u32 part_idx, bool preallocated_single) {
    if (part_idx >= XCI_MAX_SPLIT_PARTS) return false;
    if (w->fp) {
        fflush(w->fp);
        fclose(w->fp);
        w->fp = NULL;
    }
    format_part_path(w->base_no_ext, w->is_split, part_idx, true,
                     w->part_paths[part_idx], sizeof(w->part_paths[part_idx]));
    w->fp = fopen(w->part_paths[part_idx], preallocated_single ? "r+b" : "wb");
    if (!w->fp) {
        LOG_ERRNO("[XCI] fopen output part", errno);
        return false;
    }
    /* Larger stdio buffer helps throughput on SD/USB */
    setvbuf(w->fp, NULL, _IOFBF, 256 * 1024);
    w->cur_part_idx     = part_idx;
    w->cur_part_written = 0;
    if (part_idx + 1 > w->part_count) {
        w->part_count = part_idx + 1;
    }
    return true;
}

static bool split_writer_write(XciSplitWriter *w, const void *buf, size_t len) {
    const u8 *p = (const u8 *)buf;
    size_t rem = len;
    while (rem > 0) {
        if (!w->fp) return false;
        size_t chunk = rem;
        if (w->is_split) {
            if (w->cur_part_written >= XCI_SPLIT_PART_SIZE) {
                w->part_sizes[w->cur_part_idx] = w->cur_part_written;
                if (!split_writer_open_part(w, w->cur_part_idx + 1, false)) {
                    return false;
                }
            }
            u64 avail = XCI_SPLIT_PART_SIZE - w->cur_part_written;
            if ((u64)chunk > avail) chunk = (size_t)avail;
        }
        size_t wr = fwrite(p, 1, chunk, w->fp);
        if (wr != chunk) {
            LOG_ERRNO("[XCI] fwrite output", errno);
            return false;
        }
        w->cur_part_written += wr;
        w->total_written    += wr;
        w->part_sizes[w->cur_part_idx] = w->cur_part_written;
        p   += wr;
        rem -= wr;
    }
    return true;
}

static bool split_writer_write_zeros(XciSplitWriter *w, u64 count) {
    static u8 zeros[4096];
    while (count > 0) {
        size_t chunk = (count > sizeof(zeros)) ? sizeof(zeros) : (size_t)count;
        if (!split_writer_write(w, zeros, chunk)) return false;
        count -= chunk;
    }
    return true;
}

static void split_writer_close(XciSplitWriter *w) {
    if (w->fp) {
        fflush(w->fp);
        fclose(w->fp);
        w->fp = NULL;
    }
}

static void split_writer_delete_all(XciSplitWriter *w) {
    split_writer_close(w);
    for (u32 i = 0; i < w->part_count; i++) {
        if (w->part_paths[i][0]) {
            if (remove(w->part_paths[i]) == 0) {
                LOG_INFO("[XCI] Removed partial file: %s", w->part_paths[i]);
            }
        }
    }
    remove_temp_outputs(w->base_no_ext);
}

/* Atomically commits verified .tmp parts to their final .xci / .xcN names */
static bool split_writer_finalize_rename(XciSplitWriter *w) {
    split_writer_close(w);
    for (u32 i = 0; i < w->part_count; i++) {
        char final_path[544];
        format_part_path(w->base_no_ext, w->is_split, i, false, final_path, sizeof(final_path));
        remove(final_path);
        if (rename(w->part_paths[i], final_path) != 0) {
            LOG_ERRNO("[XCI] rename temp -> final", errno);
            /* Roll back any parts already renamed plus remaining .tmp parts */
            for (u32 j = 0; j < i; j++) {
                char rollback_p[544];
                format_part_path(w->base_no_ext, w->is_split, j, false, rollback_p, sizeof(rollback_p));
                remove(rollback_p);
            }
            split_writer_delete_all(w);
            return false;
        }
        snprintf(w->part_paths[i], sizeof(w->part_paths[i]), "%s", final_path);
    }
    return true;
}

/* Split-aware absolute reader for Step 4 post-write integrity verification */
static bool split_read_at(const XciSplitWriter *w, u64 abs_off, void *dst, size_t len) {
    u8 *out = (u8 *)dst;
    size_t rem = len;
    u64 cur = abs_off;

    while (rem > 0) {
        u64 base = 0;
        int pidx = -1;
        for (u32 i = 0; i < w->part_count; i++) {
            if (cur >= base && cur < base + w->part_sizes[i]) {
                pidx = (int)i;
                break;
            }
            base += w->part_sizes[i];
        }
        if (pidx < 0) return false;

        u64 in_off = cur - base;
        u64 avail  = w->part_sizes[pidx] - in_off;
        size_t to_read = (rem < avail) ? rem : (size_t)avail;

        FILE *f = fopen(w->part_paths[pidx], "rb");
        if (!f) return false;
        if (fseeko(f, (off_t)in_off, SEEK_SET) != 0) {
            fclose(f);
            return false;
        }
        size_t rb = fread(out, 1, to_read, f);
        fclose(f);
        if (rb != to_read) return false;

        cur += rb;
        out += rb;
        rem -= rb;
    }
    return true;
}

/* ---- Ticket & Certificate Extraction (Method 1: es IPC, Method 2: system save 0x80000000000000E1) ---- */
static bool es_fetch_common_tik_cert_ipc(const FsRightsId *rid,
                                         u8 **out_tik, size_t *out_tik_sz,
                                         u8 **out_cert, size_t *out_cert_sz) {
    *out_tik     = NULL;
    *out_tik_sz  = 0;
    *out_cert    = NULL;
    *out_cert_sz = 0;

    Service es_srv;
    memset(&es_srv, 0, sizeof(es_srv));
    Result rc = smGetService(&es_srv, "es");
    if (R_FAILED(rc)) {
        LOG_RC_WARN("[XCI][ES] smGetService(\"es\")", rc);
        return false;
    }

    bool ok = false;

    /* Cmd 22: GetCommonTicketAndCertificateSize (4.0.0+) */
    struct {
        u64 tik_size;
        u64 cert_size;
    } sizes = { 0, 0 };

    rc = serviceDispatchInOut(&es_srv, 22, *rid, sizes);
    if (R_SUCCEEDED(rc) && sizes.tik_size >= TICKET_RSA2048_SIZE && sizes.tik_size <= 0x4000 &&
        sizes.cert_size > 0 && sizes.cert_size <= 0x8000) {
        u8 *tik_buf  = (u8 *)calloc(1, (size_t)sizes.tik_size);
        u8 *cert_buf = (sizes.cert_size > 0) ? (u8 *)calloc(1, (size_t)sizes.cert_size) : NULL;
        if (tik_buf && (sizes.cert_size == 0 || cert_buf != NULL)) {
            struct {
                u64 tik_written;
                u64 cert_written;
            } out_written = { 0, 0 };

            /* Cmd 23: GetCommonTicketAndCertificateData */
            rc = serviceDispatchInOut(&es_srv, 23, *rid, out_written,
                .buffer_attrs = {
                    SfBufferAttr_HipcMapAlias | SfBufferAttr_Out,
                    SfBufferAttr_HipcMapAlias | SfBufferAttr_Out,
                },
                .buffers = {
                    { tik_buf,  (size_t)sizes.tik_size },
                    { cert_buf, (size_t)sizes.cert_size },
                }
            );
            if (R_SUCCEEDED(rc) && out_written.tik_written >= TICKET_RSA2048_SIZE &&
                tik_buf[0x281] == 0 && memcmp(tik_buf + 0x2A0, rid->c, 16) == 0) {
                *out_tik    = tik_buf;
                *out_tik_sz = (size_t)out_written.tik_written;
                if (cert_buf && out_written.cert_written > 0) {
                    *out_cert    = cert_buf;
                    *out_cert_sz = (size_t)out_written.cert_written;
                } else {
                    free(cert_buf);
                }
                ok = true;
            } else {
                free(tik_buf);
                free(cert_buf);
            }
        } else {
            free(tik_buf);
            free(cert_buf);
        }
    }

    /* Fallback: Cmd 14 (GetCommonTicketSize) + Cmd 16 (GetCommonTicketData) */
    if (!ok) {
        u64 tsz = 0;
        rc = serviceDispatchInOut(&es_srv, 14, *rid, tsz);
        if (R_SUCCEEDED(rc) && tsz >= TICKET_RSA2048_SIZE && tsz <= 0x4000) {
            u8 *tik_buf = (u8 *)calloc(1, (size_t)tsz);
            if (tik_buf) {
                u64 written = 0;
                rc = serviceDispatchInOut(&es_srv, 16, *rid, written,
                    .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                    .buffers = { { tik_buf, (size_t)tsz } }
                );
                if (R_SUCCEEDED(rc) && written >= TICKET_RSA2048_SIZE &&
                    tik_buf[0x281] == 0 && memcmp(tik_buf + 0x2A0, rid->c, 16) == 0) {
                    *out_tik    = tik_buf;
                    *out_tik_sz = (size_t)written;
                    ok = true;
                } else {
                    free(tik_buf);
                }
            }
        }
    }

    serviceClose(&es_srv);
    return ok;
}

static bool sys_save_fetch_common_tik(const FsRightsId *rid, u8 **out_tik, size_t *out_tik_sz) {
    *out_tik    = NULL;
    *out_tik_sz = 0;

    FsFileSystem save_fs;
    memset(&save_fs, 0, sizeof(save_fs));
    AccountUid zero_uid;
    memset(&zero_uid, 0, sizeof(zero_uid));
    FsSaveDataAttribute attr;
    memset(&attr, 0, sizeof(attr));
    attr.uid                = zero_uid;
    attr.system_save_data_id = SYS_SAVE_COMMON_TIK;
    attr.save_data_type     = FsSaveDataType_System;

    Result rc = fsOpenSaveDataFileSystemBySystemSaveDataId(&save_fs, FsSaveDataSpaceId_System, &attr);
    if (R_FAILED(rc)) {
        LOG_RC_WARN("[XCI][ES-SAVE] fsOpenSaveDataFileSystemBySystemSaveDataId(00E1)", rc);
        return false;
    }

    char list_path[FS_MAX_PATH];
    char tik_path[FS_MAX_PATH];
    memset(list_path, 0, sizeof(list_path));
    memset(tik_path,  0, sizeof(tik_path));
    snprintf(list_path, sizeof(list_path), "/ticket_list.bin");
    snprintf(tik_path,  sizeof(tik_path),  "/ticket.bin");

    FsFile f_list, f_tik;
    memset(&f_list, 0, sizeof(f_list));
    memset(&f_tik,  0, sizeof(f_tik));

    bool found = false;
    if (R_SUCCEEDED(fsFsOpenFile(&save_fs, list_path, FsOpenMode_Read, &f_list))) {
        s64 list_sz = 0;
        if (R_SUCCEEDED(fsFileGetSize(&f_list, &list_sz)) && list_sz >= (s64)TICKET_LIST_ENTRY_SIZE) {
            u64 num_entries = (u64)list_sz / TICKET_LIST_ENTRY_SIZE;
            u8 entry[TICKET_LIST_ENTRY_SIZE];
            s64 matched_idx = -1;

            for (u64 i = 0; i < num_entries; i++) {
                u64 got = 0;
                if (R_FAILED(fsFileRead(&f_list, (s64)(i * TICKET_LIST_ENTRY_SIZE),
                                        entry, sizeof(entry), FsReadOption_None, &got)) ||
                    got != sizeof(entry)) {
                    break;
                }
                /* Empty sentinel record (all 0xFF) ends the active list */
                if (entry[0] == 0xFF && entry[1] == 0xFF && entry[15] == 0xFF) break;
                if (memcmp(entry, rid->c, 16) == 0) {
                    matched_idx = (s64)i;
                    break;
                }
            }

            if (matched_idx >= 0 && R_SUCCEEDED(fsFsOpenFile(&save_fs, tik_path, FsOpenMode_Read, &f_tik))) {
                u8 *tik_buf = (u8 *)calloc(1, TICKET_RSA2048_SIZE);
                if (tik_buf) {
                    u64 got = 0;
                    if (R_SUCCEEDED(fsFileRead(&f_tik, matched_idx * (s64)TICKET_SLOT_SIZE,
                                               tik_buf, TICKET_RSA2048_SIZE, FsReadOption_None, &got)) &&
                        got == TICKET_RSA2048_SIZE &&
                        tik_buf[0x281] == 0 &&
                        memcmp(tik_buf + 0x2A0, rid->c, 16) == 0) {
                        *out_tik    = tik_buf;
                        *out_tik_sz = TICKET_RSA2048_SIZE;
                        found = true;
                    } else {
                        free(tik_buf);
                    }
                }
                fsFileClose(&f_tik);
            }
        }
        fsFileClose(&f_list);
    }

    fsFsClose(&save_fs);
    return found;
}

static bool probe_sd_single_file_prealloc(const char *mount_root, const char *games_rel_xci, u64 total_size) {
    /* Only called for MicroSD when total_size > 4 GiB - 64 KiB.
     * On FAT32, Horizon OS rejects fsFsCreateFile(>4 GiB) immediately without writing clusters.
     * On exFAT, it succeeds quickly and pre-allocates contiguous space for faster writes! */
    const char *dev = (strncmp(mount_root, "sdraw:", 6) == 0) ? "sdraw" : "sdmc";
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem(dev);
    if (!sd_fs) return false;

    char fs_path[FS_MAX_PATH];
    memset(fs_path, 0, sizeof(fs_path));
    snprintf(fs_path, sizeof(fs_path), "%s", games_rel_xci);

    fsFsDeleteFile(sd_fs, fs_path);
    Result rc = fsFsCreateFile(sd_fs, fs_path, (s64)total_size, 0);
    if (R_SUCCEEDED(rc)) {
        LOG_INFO("[XCI] MicroSD supports >4GB single file (exFAT): preallocated %llu bytes",
                 (unsigned long long)total_size);
        return true;
    }

    LOG_INFO("[XCI] MicroSD rejected single >4GB file (Result=0x%08X) -> enabling FAT32 4GB split (.xc0/.xc1)",
             (unsigned)rc);
    fsFsDeleteFile(sd_fs, fs_path);
    return false;
}

static bool is_cancel_requested(XciBuilderJob *job) {
    mutexLock(&job->lock);
    bool c = job->snap.cancel_requested;
    mutexUnlock(&job->lock);
    return c;
}

static void set_job_error(XciBuilderJob *job, int failed_step, const char *msg) {
    LOG_ERROR("[XCI] Job failed at step %d: %s", failed_step, msg ? msg : "unknown error");
    mutexLock(&job->lock);
    if (failed_step >= 0 && failed_step < 4) {
        job->snap.steps[failed_step] = XCI_STEP_ERROR;
    }
    job->snap.state = XCI_JOB_ERROR;
    snprintf(job->snap.error_msg, sizeof(job->snap.error_msg), "%s", msg ? msg : "Error desconocido");
    mutexUnlock(&job->lock);
}

static void xci_worker_thread(void *arg) {
    XciBuilderJob *job = (XciBuilderJob *)arg;

    u64         app_id = 0;
    StorageDest dest   = STORAGE_DEST_SD;
    char        game_name[256];
    mutexLock(&job->lock);
    app_id = job->snap.application_id;
    dest   = job->snap.dest;
    snprintf(game_name, sizeof(game_name), "%s", job->snap.game_name);
    job->snap.steps[0] = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    u64 start_tick = armGetSystemTick();
    u64 tick_freq  = armGetSystemTickFreq();

    LOG_INFO("[XCI] === Starting XCI conversion: \"%s\" (0x%016llX) -> %s ===",
             game_name, (unsigned long long)app_id,
             (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB");

    GameContentList contents;
    memset(&contents, 0, sizeof(contents));

    SecureFileItem *sec_files = (SecureFileItem *)calloc(XCI_MAX_SECURE_FILES, sizeof(SecureFileItem));
    u32 sec_count = 0;
    u8 *io_buf = NULL;
    u8 *sec_hfs0_hdr = NULL;
    XciSplitWriter writer;
    memset(&writer, 0, sizeof(writer));

    NcmContentStorage cs_nand, cs_sd;
    bool open_nand = false, open_sd = false;

    if (!sec_files) {
        set_job_error(job, 0, "Memoria insuficiente para planificar particion Secure.");
        goto cleanup;
    }

    /* ================= STEP 0: Verify contents, tickets, destination & free space ================= */
    if (!titles_collect_contents(app_id, &contents) || contents.nca_count == 0) {
        set_job_error(job, 0, "No se encontraron contenidos NCA instalados para este juego.");
        goto cleanup;
    }

    if (is_cancel_requested(job)) goto cancelled;

    /* Populate Secure file list with NCAs */
    for (u32 i = 0; i < contents.nca_count && sec_count < XCI_MAX_SECURE_FILES; i++) {
        SecureFileItem *sf = &sec_files[sec_count++];
        sf->is_mem_blob = false;
        sf->storage_id  = contents.ncas[i].storage_id;
        sf->content_id  = contents.ncas[i].content_id;
        sf->size        = contents.ncas[i].size;
        sf->hashed_size = (sf->size < XCI_SECTOR_SIZE) ? (u32)sf->size : (u32)XCI_SECTOR_SIZE;
        snprintf(sf->hfs0_name, sizeof(sf->hfs0_name), "%s", contents.ncas[i].hfs0_name);
    }

    /* Extract common .tik and .cert for every unique non-zero RightsId */
    u32 tik_added = 0;
    for (u32 r = 0; r < contents.rights_count; r++) {
        if (is_cancel_requested(job)) goto cancelled;
        const FsRightsId *rid = &contents.unique_rights[r];
        char rid_hex[33];
        titles_hex16_lower(rid->c, rid_hex);

        u8 *tik_buf = NULL, *cert_buf = NULL;
        size_t tik_sz = 0, cert_sz = 0;
        bool got_tik = es_fetch_common_tik_cert_ipc(rid, &tik_buf, &tik_sz, &cert_buf, &cert_sz);
        if (!got_tik) {
            got_tik = sys_save_fetch_common_tik(rid, &tik_buf, &tik_sz);
        }

        if (got_tik && tik_buf && tik_sz > 0 && sec_count < XCI_MAX_SECURE_FILES) {
            SecureFileItem *sf = &sec_files[sec_count++];
            sf->is_mem_blob = true;
            sf->blob        = tik_buf;
            sf->size        = (u64)tik_sz;
            sf->hashed_size = (sf->size < XCI_SECTOR_SIZE) ? (u32)sf->size : (u32)XCI_SECTOR_SIZE;
            snprintf(sf->hfs0_name, sizeof(sf->hfs0_name), "%s.tik", rid_hex);
            tik_added++;
            LOG_INFO("[XCI][TIK] Included common ticket %s (%zu bytes)", sf->hfs0_name, tik_sz);

            if (cert_buf && cert_sz > 0 && sec_count < XCI_MAX_SECURE_FILES) {
                SecureFileItem *cf = &sec_files[sec_count++];
                cf->is_mem_blob = true;
                cf->blob        = cert_buf;
                cf->size        = (u64)cert_sz;
                cf->hashed_size = (cf->size < XCI_SECTOR_SIZE) ? (u32)cf->size : (u32)XCI_SECTOR_SIZE;
                snprintf(cf->hfs0_name, sizeof(cf->hfs0_name), "%s.cert", rid_hex);
                LOG_INFO("[XCI][TIK] Included certificate chain %s (%zu bytes)", cf->hfs0_name, cert_sz);
            } else {
                free(cert_buf);
            }
        } else {
            free(tik_buf);
            free(cert_buf);
            LOG_WARN("[XCI][TIK] Common ticket not found for RightsId %s (may be personalized or ticketless)",
                     rid_hex);
        }
    }

    /* Calculate exact Secure HFS0 header size & total XCI size */
    size_t raw_strtab_len = 0;
    for (u32 i = 0; i < sec_count; i++) {
        raw_strtab_len += strlen(sec_files[i].hfs0_name) + 1;
    }
    u64 sec_hdr_raw  = sizeof(Hfs0HeaderRaw) + (u64)sec_count * sizeof(Hfs0EntryRaw) + (u64)raw_strtab_len;
    u64 sec_hdr_size = align_up_512(sec_hdr_raw);
    u32 sec_strtab_aligned = (u32)(sec_hdr_size - sizeof(Hfs0HeaderRaw) - (u64)sec_count * sizeof(Hfs0EntryRaw));

    u64 sec_data_base_abs = XCI_SECURE_HFS0_OFFSET + sec_hdr_size;
    u64 cur_rel_off = 0;
    for (u32 i = 0; i < sec_count; i++) {
        sec_files[i].rel_offset = cur_rel_off;
        sec_files[i].abs_offset = sec_data_base_abs + cur_rel_off;
        cur_rel_off += align_up_512(sec_files[i].size);
    }
    u64 sec_part_size  = sec_hdr_size + cur_rel_off;
    u64 total_xci_size = XCI_SECURE_HFS0_OFFSET + sec_part_size;

    /* Ensure /games/ folder and verify free space */
    char games_dir[160], disp_dir[160], dir_err[256];
    bool dest_is_fat32 = false;
    storage_refresh();
    if (!storage_ensure_games_dir(dest, games_dir, sizeof(games_dir),
                                  disp_dir, sizeof(disp_dir),
                                  &dest_is_fat32, dir_err, sizeof(dir_err))) {
        set_job_error(job, 0, dir_err);
        goto cleanup;
    }

    StorageSnapshot st_snap;
    storage_get_snapshot(&st_snap);
    const StorageVolumeInfo *vol = (dest == STORAGE_DEST_SD) ? &st_snap.sd : &st_snap.usb;

    const u64 safety_margin = 4ULL * 1024ULL * 1024ULL;
    if (!vol->available || vol->free_bytes < total_xci_size + safety_margin) {
        char req_s[32], free_s[32], msg[256];
        storage_format_size_2dp(total_xci_size, req_s, sizeof(req_s));
        storage_format_size_2dp(vol->free_bytes, free_s, sizeof(free_s));
        snprintf(msg, sizeof(msg), "Espacio insuficiente en %s: libres %s, requeridos %s.",
                 (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB", free_s, req_s);
        set_job_error(job, 0, msg);
        goto cleanup;
    }

    char clean_name[128];
    storage_sanitize_filename(game_name, app_id, clean_name, sizeof(clean_name));

    char base_no_ext[512];
    snprintf(base_no_ext, sizeof(base_no_ext), "%s/%s", games_dir, clean_name);
    remove_existing_outputs(base_no_ext);
    snprintf(writer.base_no_ext, sizeof(writer.base_no_ext), "%s", base_no_ext);

    bool use_split = false;
    bool preallocated_single = false;
    if (total_xci_size > XCI_SPLIT_PART_SIZE) {
        if (dest_is_fat32) {
            use_split = true;
            LOG_INFO("[XCI] Destination is FAT32 and XCI size (%llu B) > 4 GiB -> enabling split (.xc0/.xc1)",
                     (unsigned long long)total_xci_size);
        } else if (dest == STORAGE_DEST_SD) {
            char rel_xci[256];
            snprintf(rel_xci, sizeof(rel_xci), "/games/%s.xci.tmp", clean_name);
            if (probe_sd_single_file_prealloc(vol->mount_root, rel_xci, total_xci_size)) {
                preallocated_single = true;
            } else {
                use_split = true;
            }
        }
    }

    char final_out_path[512];
    char final_disp_path[512];
    if (use_split) {
        snprintf(final_out_path,  sizeof(final_out_path),  "%.507s.xc0", base_no_ext);
        snprintf(final_disp_path, sizeof(final_disp_path), "%.160s/%.340s.xc0", disp_dir, clean_name);
    } else {
        snprintf(final_out_path,  sizeof(final_out_path),  "%.507s.xci", base_no_ext);
        snprintf(final_disp_path, sizeof(final_disp_path), "%.160s/%.340s.xci", disp_dir, clean_name);
    }

    LOG_INFO("[XCI] Output plan: path=\"%s\" size=%llu B files=%u tickets=%u split=%d",
             final_out_path, (unsigned long long)total_xci_size,
             (unsigned)sec_count, (unsigned)tik_added, use_split ? 1 : 0);

    mutexLock(&job->lock);
    job->snap.steps[0]         = XCI_STEP_DONE;
    job->snap.steps[1]         = XCI_STEP_ACTIVE;
    job->snap.total_bytes      = total_xci_size;
    job->snap.is_split         = use_split;
    job->snap.tickets_included = tik_added;
    job->snap.total_file_count = sec_count;
    snprintf(job->snap.output_path,  sizeof(job->snap.output_path),  "%s", final_out_path);
    snprintf(job->snap.display_path, sizeof(job->snap.display_path), "%s", final_disp_path);
    mutexUnlock(&job->lock);

    if (is_cancel_requested(job)) goto cancelled;

    /* ================= STEP 1: Create HFS0 container structure & reserve headers ================= */
    sec_hfs0_hdr = (u8 *)calloc(1, (size_t)sec_hdr_size);
    if (!sec_hfs0_hdr) {
        set_job_error(job, 1, "Sin memoria para la cabecera Secure HFS0.");
        goto cleanup;
    }

    writer.is_split = use_split;
    snprintf(writer.base_no_ext, sizeof(writer.base_no_ext), "%s", base_no_ext);
    if (!split_writer_open_part(&writer, 0, preallocated_single)) {
        set_job_error(job, 1, "No se pudo crear el archivo .xci de destino.");
        goto cleanup;
    }

    /* Reserve XCI header + padding + Root/Update/Normal/Secure HFS0 header region (finalized after dump) */
    if (!split_writer_write_zeros(&writer, sec_data_base_abs)) {
        set_job_error(job, 1, "Error escribiendo cabecera inicial del contenedor XCI.");
        goto cleanup;
    }

    mutexLock(&job->lock);
    job->snap.bytes_dumped     = writer.total_written;
    job->snap.progress_percent = ((double)writer.total_written * 100.0) / (double)total_xci_size;
    job->snap.steps[1]         = XCI_STEP_DONE;
    job->snap.steps[2]         = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    if (is_cancel_requested(job)) goto cancelled;

    /* ================= STEP 2: Stream Secure partition (NCAs + Tickets + Certs) ================= */
    io_buf = (u8 *)malloc(XCI_IO_BUF_SIZE);
    if (!io_buf) {
        set_job_error(job, 2, "Sin memoria para el buffer de volcado (2 MB).");
        goto cleanup;
    }

    /* Open needed NcmContentStorage handles */
    for (u32 i = 0; i < sec_count; i++) {
        if (sec_files[i].is_mem_blob) continue;
        if (sec_files[i].storage_id == NcmStorageId_BuiltInUser && !open_nand) {
            Result rc = ncmOpenContentStorage(&cs_nand, NcmStorageId_BuiltInUser);
            if (R_FAILED(rc)) {
                LOG_RC_ERR("[XCI] ncmOpenContentStorage(BuiltInUser)", rc);
                set_job_error(job, 2, "No se pudo abrir el almacenamiento de contenidos NAND.");
                goto cleanup;
            }
            open_nand = true;
        } else if (sec_files[i].storage_id == NcmStorageId_SdCard && !open_sd) {
            Result rc = ncmOpenContentStorage(&cs_sd, NcmStorageId_SdCard);
            if (R_FAILED(rc)) {
                LOG_RC_ERR("[XCI] ncmOpenContentStorage(SdCard)", rc);
                set_job_error(job, 2, "No se pudo abrir el almacenamiento de contenidos MicroSD.");
                goto cleanup;
            }
            open_sd = true;
        }
    }

    double smoothed_mbps = 0.0;
    u64 last_ui_tick = armGetSystemTick();
    u64 last_ui_bytes = writer.total_written;

    for (u32 i = 0; i < sec_count; i++) {
        if (is_cancel_requested(job)) goto cancelled;
        SecureFileItem *sf = &sec_files[i];

        /* Format readable uppercase short NCA ID for Modal B status line */
        char nca_disp[48];
        if (!sf->is_mem_blob) {
            char hex32[33];
            titles_hex16_lower(sf->content_id.c, hex32);
            for (int c = 0; c < 16; c++) {
                nca_disp[c] = (hex32[c] >= 'a' && hex32[c] <= 'f') ? (char)(hex32[c] - 32) : hex32[c];
            }
            nca_disp[16] = '\0';
        } else {
            snprintf(nca_disp, sizeof(nca_disp), "%.20s", sf->hfs0_name);
        }

        mutexLock(&job->lock);
        job->snap.current_file_idx = i + 1;
        snprintf(job->snap.current_nca_id, sizeof(job->snap.current_nca_id), "%s", nca_disp);
        mutexUnlock(&job->lock);

        if (sf->is_mem_blob) {
            sha256CalculateHash(sf->sha256, sf->blob, sf->hashed_size);
            if (!split_writer_write(&writer, sf->blob, (size_t)sf->size)) {
                set_job_error(job, 2, "Error escribiendo ticket/certificado en la particion Secure.");
                goto cleanup;
            }
        } else {
            NcmContentStorage *cs = (sf->storage_id == NcmStorageId_BuiltInUser) ? &cs_nand : &cs_sd;
            Sha256Context full_sha;
            sha256ContextCreate(&full_sha);

            u64 off = 0;
            while (off < sf->size) {
                if (is_cancel_requested(job)) goto cancelled;

                size_t chunk = (sf->size - off > XCI_IO_BUF_SIZE)
                               ? XCI_IO_BUF_SIZE : (size_t)(sf->size - off);
                Result rc = ncmContentStorageReadContentIdFile(cs, io_buf, chunk, &sf->content_id, (s64)off);
                if (R_FAILED(rc)) {
                    LOG_RC_ERR("[XCI] ncmContentStorageReadContentIdFile", rc);
                    char msg[256];
                    snprintf(msg, sizeof(msg), "Error leyendo NCA %s (Result: 0x%08X)", nca_disp, (unsigned)rc);
                    set_job_error(job, 2, msg);
                    goto cleanup;
                }

                if (off == 0) {
                    sha256CalculateHash(sf->sha256, io_buf, sf->hashed_size);
                }
                sha256ContextUpdate(&full_sha, io_buf, chunk);

                if (!split_writer_write(&writer, io_buf, chunk)) {
                    set_job_error(job, 2, "Error de escritura en disco al volcar particion Secure.");
                    goto cleanup;
                }

                off += chunk;

                /* Update live UI metrics every ~150 ms */
                u64 now_tick = armGetSystemTick();
                double dt = (double)(now_tick - last_ui_tick) / (double)tick_freq;
                if (dt >= 0.15 || off >= sf->size) {
                    u64 delta_b = writer.total_written - last_ui_bytes;
                    double inst_mbps = (dt > 0.001) ? ((double)delta_b / (1024.0 * 1024.0) / dt) : smoothed_mbps;
                    if (smoothed_mbps <= 0.01) smoothed_mbps = inst_mbps;
                    else smoothed_mbps = smoothed_mbps * 0.72 + inst_mbps * 0.28;

                    double pct = ((double)writer.total_written * 100.0) / (double)total_xci_size;
                    if (pct > 99.9) pct = 99.9;

                    u64 rem_bytes = (total_xci_size > writer.total_written)
                                    ? (total_xci_size - writer.total_written) : 0;
                    u32 eta_s = 0;
                    if (smoothed_mbps > 0.1) {
                        eta_s = (u32)((double)rem_bytes / (smoothed_mbps * 1024.0 * 1024.0));
                    }
                    u32 elap_s = (u32)((now_tick - start_tick) / tick_freq);

                    mutexLock(&job->lock);
                    job->snap.bytes_dumped     = writer.total_written;
                    job->snap.progress_percent = pct;
                    job->snap.speed_mbps       = smoothed_mbps;
                    job->snap.eta_seconds      = eta_s;
                    job->snap.elapsed_seconds  = elap_s;
                    job->snap.split_part_count = writer.part_count;
                    mutexUnlock(&job->lock);

                    last_ui_tick  = now_tick;
                    last_ui_bytes = writer.total_written;
                }
            }

            u8 nca_sha256[SHA256_HASH_SIZE];
            sha256ContextGetHash(&full_sha, nca_sha256);
            if (memcmp(nca_sha256, sf->content_id.c, 16) != 0) {
                LOG_WARN("[XCI] NCA %s full SHA-256 differs from ContentId (likely modified/converted NCA)",
                         sf->hfs0_name);
            }
        }

        /* Pad each file in Secure partition to 0x200 sector boundary */
        u64 pad_len = align_up_512(sf->size) - sf->size;
        if (pad_len > 0 && !split_writer_write_zeros(&writer, pad_len)) {
            set_job_error(job, 2, "Error escribiendo padding de alineacion en Secure HFS0.");
            goto cleanup;
        }
    }

    split_writer_close(&writer);

    if (is_cancel_requested(job)) goto cancelled;

    /* ---- Build final cryptographic HFS0 & XCI headers and write them into part 0 ---- */
    {
        /* 1. Secure HFS0 header */
        Hfs0HeaderRaw *sh = (Hfs0HeaderRaw *)sec_hfs0_hdr;
        sh->magic             = HFS0_MAGIC;
        sh->num_files         = sec_count;
        sh->string_table_size = sec_strtab_aligned;
        sh->reserved          = 0;

        Hfs0EntryRaw *se = (Hfs0EntryRaw *)(sec_hfs0_hdr + sizeof(Hfs0HeaderRaw));
        char *strtab     = (char *)(sec_hfs0_hdr + sizeof(Hfs0HeaderRaw) + (size_t)sec_count * sizeof(Hfs0EntryRaw));
        u32 str_off = 0;
        for (u32 i = 0; i < sec_count; i++) {
            se[i].data_offset         = sec_files[i].rel_offset;
            se[i].data_size           = sec_files[i].size;
            se[i].string_table_offset = str_off;
            se[i].hashed_size         = sec_files[i].hashed_size;
            se[i].reserved            = 0;
            memcpy(se[i].sha256, sec_files[i].sha256, 32);

            size_t nlen = strlen(sec_files[i].hfs0_name) + 1;
            memcpy(strtab + str_off, sec_files[i].hfs0_name, nlen);
            str_off += (u32)nlen;
        }

        u8 sec_hdr_hash[32];
        sha256CalculateHash(sec_hdr_hash, sec_hfs0_hdr, (size_t)sec_hdr_size);

        /* 2. Empty valid update & normal HFS0 headers (0x200 bytes each) */
        u8 empty_hfs0[0x200];
        memset(empty_hfs0, 0, sizeof(empty_hfs0));
        Hfs0HeaderRaw *eh = (Hfs0HeaderRaw *)empty_hfs0;
        eh->magic             = HFS0_MAGIC;
        eh->num_files         = 0;
        eh->string_table_size = 0x200 - sizeof(Hfs0HeaderRaw);
        eh->reserved          = 0;

        u8 empty_hfs0_hash[32];
        sha256CalculateHash(empty_hfs0_hash, empty_hfs0, sizeof(empty_hfs0));

        /* 3. Root HFS0 header (0x200 bytes at 0xF000) containing update, normal, secure */
        u8 root_hfs0[0x200];
        memset(root_hfs0, 0, sizeof(root_hfs0));
        Hfs0HeaderRaw *rh = (Hfs0HeaderRaw *)root_hfs0;
        rh->magic             = HFS0_MAGIC;
        rh->num_files         = 3;
        rh->string_table_size = 0x200 - sizeof(Hfs0HeaderRaw) - 3 * sizeof(Hfs0EntryRaw);
        rh->reserved          = 0;

        Hfs0EntryRaw *re = (Hfs0EntryRaw *)(root_hfs0 + sizeof(Hfs0HeaderRaw));
        char *rstr       = (char *)(root_hfs0 + sizeof(Hfs0HeaderRaw) + 3 * sizeof(Hfs0EntryRaw));
        /* "update\0normal\0secure\0" */
        memcpy(rstr + 0,  "update", 7);
        memcpy(rstr + 7,  "normal", 7);
        memcpy(rstr + 14, "secure", 7);

        /* Root data starts at 0xF000 + 0x200 = 0xF200 */
        re[0].data_offset         = XCI_UPDATE_HFS0_OFFSET - (XCI_ROOT_HFS0_OFFSET + XCI_ROOT_HFS0_SIZE); /* 0x0 */
        re[0].data_size           = 0x200ULL;
        re[0].string_table_offset = 0;
        re[0].hashed_size         = 0x200u;
        memcpy(re[0].sha256, empty_hfs0_hash, 32);

        re[1].data_offset         = XCI_NORMAL_HFS0_OFFSET - (XCI_ROOT_HFS0_OFFSET + XCI_ROOT_HFS0_SIZE); /* 0x200 */
        re[1].data_size           = 0x200ULL;
        re[1].string_table_offset = 7;
        re[1].hashed_size         = 0x200u;
        memcpy(re[1].sha256, empty_hfs0_hash, 32);

        re[2].data_offset         = XCI_SECURE_HFS0_OFFSET - (XCI_ROOT_HFS0_OFFSET + XCI_ROOT_HFS0_SIZE); /* 0xE00 */
        re[2].data_size           = sec_part_size;
        re[2].string_table_offset = 14;
        re[2].hashed_size         = (u32)sec_hdr_size;
        memcpy(re[2].sha256, sec_hdr_hash, 32);

        u8 root_hfs0_hash[32];
        sha256CalculateHash(root_hfs0_hash, root_hfs0, sizeof(root_hfs0));

        /* 4. XCI Header ("HEAD", 0x200 bytes at 0x0000) */
        XciHeaderRaw xhdr;
        memset(&xhdr, 0, sizeof(xhdr));
        xhdr.magic                = XCI_MAGIC_HEAD;
        xhdr.secure_area_block    = (u32)(XCI_SECURE_HFS0_OFFSET / XCI_SECTOR_SIZE);
        xhdr.backup_area_block    = 0xFFFFFFFFu;
        xhdr.title_kek_index      = 0;
        xhdr.card_size_id         = pick_card_size_id(total_xci_size);
        xhdr.header_version       = 0;
        xhdr.flags                = 0;
        xhdr.package_id           = app_id;
        xhdr.valid_data_end_block = (u32)((total_xci_size / XCI_SECTOR_SIZE) - 1ULL);
        xhdr.root_hfs0_offset     = XCI_ROOT_HFS0_OFFSET;
        xhdr.root_hfs0_size       = XCI_ROOT_HFS0_SIZE;
        memcpy(xhdr.root_hfs0_hash, root_hfs0_hash, 32);
        u8 zero_init[0x200];
        memset(zero_init, 0, sizeof(zero_init));
        sha256CalculateHash(xhdr.initial_data_hash, zero_init, sizeof(zero_init));
        xhdr.sel_sec    = 1;
        xhdr.sel_t1_key = 2;
        xhdr.sel_key    = 0;
        xhdr.lim_area   = (u32)(XCI_SECURE_HFS0_OFFSET / XCI_SECTOR_SIZE) - 1u;

        /* Patch all finalized headers into part 0 */
        FILE *f0 = fopen(writer.part_paths[0], "r+b");
        if (!f0) {
            LOG_ERRNO("[XCI] fopen(r+b) to finalize headers", errno);
            set_job_error(job, 2, "Error reabriendo archivo .xci para sellar cabeceras.");
            goto cleanup;
        }
        bool hdr_ok = true;
        if (fseeko(f0, 0, SEEK_SET) != 0 || fwrite(&xhdr, 1, sizeof(xhdr), f0) != sizeof(xhdr)) hdr_ok = false;
        if (hdr_ok && (fseeko(f0, (off_t)XCI_ROOT_HFS0_OFFSET, SEEK_SET) != 0 ||
                       fwrite(root_hfs0, 1, sizeof(root_hfs0), f0) != sizeof(root_hfs0))) hdr_ok = false;
        if (hdr_ok && (fseeko(f0, (off_t)XCI_UPDATE_HFS0_OFFSET, SEEK_SET) != 0 ||
                       fwrite(empty_hfs0, 1, sizeof(empty_hfs0), f0) != sizeof(empty_hfs0))) hdr_ok = false;
        if (hdr_ok && (fseeko(f0, (off_t)XCI_NORMAL_HFS0_OFFSET, SEEK_SET) != 0 ||
                       fwrite(empty_hfs0, 1, sizeof(empty_hfs0), f0) != sizeof(empty_hfs0))) hdr_ok = false;
        if (hdr_ok && (fseeko(f0, (off_t)XCI_SECURE_HFS0_OFFSET, SEEK_SET) != 0 ||
                       fwrite(sec_hfs0_hdr, 1, (size_t)sec_hdr_size, f0) != (size_t)sec_hdr_size)) hdr_ok = false;
        fflush(f0);
        fclose(f0);

        if (!hdr_ok) {
            set_job_error(job, 2, "Error escribiendo las cabeceras finales HEAD/HFS0.");
            goto cleanup;
        }
    }

    mutexLock(&job->lock);
    job->snap.bytes_dumped     = total_xci_size;
    job->snap.progress_percent = 100.0;
    job->snap.eta_seconds      = 0;
    job->snap.steps[2]         = XCI_STEP_DONE;
    job->snap.steps[3]         = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    if (is_cancel_requested(job)) goto cancelled;

    /* ================= STEP 3: Post-write integrity & metadata hash verification ================= */
    LOG_INFO("[XCI] Verifying written XCI container integrity and HFS0 hashes...");
    {
        /* 1. Verify exact on-disk byte total across all parts */
        u64 disk_total = 0;
        for (u32 p = 0; p < writer.part_count; p++) {
            struct stat st;
            if (stat(writer.part_paths[p], &st) != 0 || st.st_size < 0) {
                set_job_error(job, 3, "Fallo de verificacion: no se pudo leer el tamano del archivo generado.");
                goto cleanup;
            }
            disk_total += (u64)st.st_size;
        }
        if (disk_total != total_xci_size) {
            set_job_error(job, 3, "Fallo de verificacion: el tamano en disco no coincide con la cabecera XCI.");
            goto cleanup;
        }

        /* 2. Read back XCI header and Root HFS0 and verify SHA-256 */
        XciHeaderRaw chk_hdr;
        u8 chk_root[0x200];
        if (!split_read_at(&writer, 0, &chk_hdr, sizeof(chk_hdr)) ||
            chk_hdr.magic != XCI_MAGIC_HEAD ||
            chk_hdr.root_hfs0_offset != XCI_ROOT_HFS0_OFFSET ||
            chk_hdr.package_id != app_id) {
            set_job_error(job, 3, "Fallo de verificacion: cabecera XCI HEAD invalida en disco.");
            goto cleanup;
        }
        if (!split_read_at(&writer, XCI_ROOT_HFS0_OFFSET, chk_root, sizeof(chk_root))) {
            set_job_error(job, 3, "Fallo de verificacion: no se pudo leer Root HFS0.");
            goto cleanup;
        }
        u8 chk_root_sha[32];
        sha256CalculateHash(chk_root_sha, chk_root, sizeof(chk_root));
        if (memcmp(chk_root_sha, chk_hdr.root_hfs0_hash, 32) != 0) {
            set_job_error(job, 3, "Fallo de verificacion: SHA-256 de Root HFS0 corrupto.");
            goto cleanup;
        }

        /* 3. Read back Secure HFS0 header and verify against Root HFS0 entry 2 */
        u8 *chk_sec = (u8 *)malloc((size_t)sec_hdr_size);
        if (!chk_sec || !split_read_at(&writer, XCI_SECURE_HFS0_OFFSET, chk_sec, (size_t)sec_hdr_size)) {
            free(chk_sec);
            set_job_error(job, 3, "Fallo de verificacion: no se pudo leer Secure HFS0.");
            goto cleanup;
        }
        u8 chk_sec_sha[32];
        sha256CalculateHash(chk_sec_sha, chk_sec, (size_t)sec_hdr_size);
        const Hfs0EntryRaw *root_entries = (const Hfs0EntryRaw *)(chk_root + sizeof(Hfs0HeaderRaw));
        bool sec_hash_ok = (memcmp(chk_sec_sha, root_entries[2].sha256, 32) == 0);
        free(chk_sec);
        if (!sec_hash_ok) {
            set_job_error(job, 3, "Fallo de verificacion: SHA-256 de Secure HFS0 corrupto.");
            goto cleanup;
        }

        /* 4. Read back and verify the hashed header block of EVERY file inside Secure HFS0 */
        u8 verify_blk[0x200];
        for (u32 i = 0; i < sec_count; i++) {
            if (is_cancel_requested(job)) goto cancelled;
            if (!split_read_at(&writer, sec_files[i].abs_offset, verify_blk, sec_files[i].hashed_size)) {
                set_job_error(job, 3, "Fallo de verificacion leyendo entrada NCA/ticket del archivo XCI.");
                goto cleanup;
            }
            u8 blk_sha[32];
            sha256CalculateHash(blk_sha, verify_blk, sec_files[i].hashed_size);
            if (memcmp(blk_sha, sec_files[i].sha256, 32) != 0) {
                LOG_ERROR("[XCI] Hash mismatch verifying entry %u (%s)", (unsigned)i, sec_files[i].hfs0_name);
                set_job_error(job, 3, "Fallo de verificacion: hash SHA-256 de contenido no coincide.");
                goto cleanup;
            }
        }
    }

    /* Promote verified .tmp part(s) to their final .xci / .xcN filename(s) */
    if (!split_writer_finalize_rename(&writer)) {
        set_job_error(job, 3, "No se pudo renombrar el archivo temporal (.tmp) al archivo .xci final.");
        goto cleanup;
    }

    storage_notify_xci_catalog_changed(dest);

    u32 total_elapsed = (u32)((armGetSystemTick() - start_tick) / tick_freq);
    LOG_INFO("[XCI] === Conversion COMPLETED OK: \"%s\" (%llu bytes, parts=%u, elapsed=%us, hash=100%%) ===",
             final_out_path, (unsigned long long)total_xci_size,
             (unsigned)writer.part_count, (unsigned)total_elapsed);

    mutexLock(&job->lock);
    job->snap.steps[3]         = XCI_STEP_DONE;
    job->snap.hash_verified_ok = true;
    job->snap.elapsed_seconds  = total_elapsed;
    job->snap.split_part_count = writer.part_count;
    job->snap.state            = XCI_JOB_DONE;
    mutexUnlock(&job->lock);
    goto cleanup;

cancelled:
    LOG_WARN("[XCI] Conversion cancelled by user; cleaning up partial output files...");
    split_writer_delete_all(&writer);
    mutexLock(&job->lock);
    job->snap.state = XCI_JOB_CANCELLED;
    mutexUnlock(&job->lock);

cleanup:
    mutexLock(&job->lock);
    bool had_err = (job->snap.state == XCI_JOB_ERROR);
    mutexUnlock(&job->lock);
    if (had_err) {
        split_writer_delete_all(&writer);
    } else {
        split_writer_close(&writer);
    }
    if (open_nand) ncmContentStorageClose(&cs_nand);
    if (open_sd)   ncmContentStorageClose(&cs_sd);
    free(io_buf);
    free(sec_hfs0_hdr);
    if (sec_files) {
        for (u32 i = 0; i < sec_count; i++) {
            free(sec_files[i].blob);
        }
        free(sec_files);
    }
    titles_content_list_free(&contents);
}

void xci_builder_init(XciBuilderJob *job) {
    if (!job) return;
    memset(job, 0, sizeof(*job));
    mutexInit(&job->lock);
    job->inited = true;
}

void xci_builder_exit(XciBuilderJob *job) {
    if (!job || !job->inited) return;
    xci_builder_request_cancel(job);
    if (job->thread_active) {
        threadWaitForExit(&job->thread);
        threadClose(&job->thread);
        job->thread_active = false;
    }
    job->inited = false;
}

bool xci_builder_start(XciBuilderJob *job, const InstalledGame *game, StorageDest dest) {
    if (!job || !job->inited || !game) return false;
    if (game->is_host_override) {
        LOG_WARN("[XCI] Blocked conversion of host R-override game 0x%016llX (\"%s\")",
                 (unsigned long long)game->application_id, game->name);
        return false;
    }
    xci_builder_join_if_finished(job);
    if (job->thread_active) return false;

    mutexLock(&job->lock);
    memset(&job->snap, 0, sizeof(job->snap));
    job->snap.state                = XCI_JOB_RUNNING;
    job->snap.dest                 = dest;
    job->snap.application_id       = game->application_id;
    job->snap.game_installed_bytes = game->total_bytes;
    job->snap.total_bytes          = game->xci_required_bytes;
    snprintf(job->snap.game_name,  sizeof(job->snap.game_name),  "%s", game->name);
    snprintf(job->snap.dest_label, sizeof(job->snap.dest_label), "%s",
             (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB");

    char clean_name[128];
    storage_sanitize_filename(game->name, game->application_id, clean_name, sizeof(clean_name));
    snprintf(job->snap.display_path, sizeof(job->snap.display_path), "%s:/games/%s.xci",
             (dest == STORAGE_DEST_SD) ? "sdmc" : "usb", clean_name);
    mutexUnlock(&job->lock);

    Result rc = threadCreate(&job->thread, xci_worker_thread, job, NULL, 0x40000, 0x2C, -2);
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[XCI] threadCreate", rc);
        set_job_error(job, 0, "No se pudo crear el hilo secundario de conversion.");
        return false;
    }
    rc = threadStart(&job->thread);
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[XCI] threadStart", rc);
        threadClose(&job->thread);
        set_job_error(job, 0, "No se pudo iniciar el hilo de conversion.");
        return false;
    }

    job->thread_active = true;
    return true;
}

void xci_builder_request_cancel(XciBuilderJob *job) {
    if (!job || !job->inited) return;
    mutexLock(&job->lock);
    if (job->snap.state == XCI_JOB_RUNNING) {
        job->snap.cancel_requested = true;
    }
    mutexUnlock(&job->lock);
}

void xci_builder_get_snapshot(XciBuilderJob *job, XciJobSnapshot *out) {
    if (!job || !job->inited || !out) return;
    mutexLock(&job->lock);
    *out = job->snap;
    mutexUnlock(&job->lock);
}

void xci_builder_join_if_finished(XciBuilderJob *job) {
    if (!job || !job->inited || !job->thread_active) return;
    mutexLock(&job->lock);
    XciJobState st = job->snap.state;
    mutexUnlock(&job->lock);
    if (st != XCI_JOB_RUNNING) {
        threadWaitForExit(&job->thread);
        threadClose(&job->thread);
        job->thread_active = false;
    }
}
