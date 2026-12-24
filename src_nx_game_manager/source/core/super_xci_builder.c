#include "super_xci_builder.h"
#include "logger.h"
#include "zstd_wrapper.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SXCI_MAGIC_HEAD          0x44414548u /* "HEAD" */
#define SXCI_HFS0_MAGIC          0x30534648u /* "HFS0" */
#define SXCI_SECTOR_SIZE         0x200ULL
#define SXCI_ROOT_HFS0_OFFSET    0xF000ULL
#define SXCI_ROOT_HFS0_SIZE      0x200ULL
#define SXCI_UPDATE_HFS0_OFFSET  0xF200ULL
#define SXCI_NORMAL_HFS0_OFFSET  0xF400ULL
#define SXCI_SECURE_HFS0_OFFSET  0x10000ULL
#define SXCI_SPLIT_PART_SIZE     0xFFFF0000ULL /* 4 GiB - 64 KiB */
#define SXCI_MAX_SPLIT_PARTS     16
#define SXCI_IO_BUF_SIZE         (2U * 1024U * 1024U)
#define SXCI_NCZ_IN_BUF_SIZE     (256U * 1024U)
#define SXCI_NCZ_OUT_BUF_SIZE    (512U * 1024U)
#define ZSTD_FRAME_MAGIC_LE      0xFD2FB528u

#pragma pack(push, 1)
typedef struct {
    u8  signature[0x100];
    u32 magic;
    u32 secure_area_block;
    u32 backup_area_block;
    u8  title_kek_index;
    u8  card_size_id;
    u8  header_version;
    u8  flags;
    u64 package_id;
    u32 valid_data_end_block;
    u32 reserved_11c;
    u8  reversed_iv[16];
    u64 root_hfs0_offset;
    u64 root_hfs0_size;
    u8  root_hfs0_hash[32];
    u8  initial_data_hash[32];
    u32 sel_sec;
    u32 sel_t1_key;
    u32 sel_key;
    u32 lim_area;
    u8  reserved_190[0x70];
} SxciHeaderRaw;

typedef struct {
    u32 magic;
    u32 num_files;
    u32 string_table_size;
    u32 reserved;
} SxciHfs0HeaderRaw;

typedef struct {
    u64 data_offset;
    u64 data_size;
    u32 string_table_offset;
    u32 hashed_size;
    u64 reserved;
    u8  sha256[32];
} SxciHfs0EntryRaw;

typedef struct {
    u64 offset;
    u64 size;
    u64 crypto_type;
    u64 padding;
    u8  crypto_key[16];
    u8  crypto_counter[16];
} SxciNczSection;

typedef struct {
    char magic[8];
    u8   version;
    u8   type;
    u8   unused;
    u8   block_size_exp;
    u32  num_blocks;
    u64  decompressed_size;
} SxciNczBlockHeader;
#pragma pack(pop)

typedef struct {
    const SuperXciSourceEntry *src;
    u64  rel_offset;
    u64  abs_offset;
    u32  hashed_size;
    u8   sha256[32];
} SxciPlanItem;

typedef struct {
    bool is_split;
    char base_no_ext[512];
    char part_paths[SXCI_MAX_SPLIT_PARTS][544];
    u64  part_sizes[SXCI_MAX_SPLIT_PARTS];
    u32  part_count;
    u32  cur_part_idx;
    u64  cur_part_written;
    u64  total_written;
    FILE *fp;
} SxciSplitWriter;

static u64 align_up_512(u64 v) {
    return (v + 0x1FFULL) & ~0x1FFULL;
}

static u8 pick_card_size_id(u64 total_size) {
    if (total_size <= 0x3B800000ULL)  return 0xFA;
    if (total_size <= 0x77000000ULL)  return 0xF8;
    if (total_size <= 0xEE000000ULL)  return 0xF0;
    if (total_size <= 0x1DC000000ULL) return 0xE0;
    if (total_size <= 0x3B8000000ULL) return 0xE1;
    return 0xE2;
}

static void sxci_format_part_path(const char *base_no_ext, bool is_split, u32 idx, bool is_temp,
                                  char *out, size_t out_sz) {
    const char *suf = is_temp ? ".tmp" : "";
    if (!is_split) snprintf(out, out_sz, "%s.xci%s", base_no_ext, suf);
    else           snprintf(out, out_sz, "%s.xc%u%s", base_no_ext, (unsigned)idx, suf);
}

static void sxci_remove_temp_outputs(const char *base_no_ext) {
    if (!base_no_ext || !base_no_ext[0]) return;
    char p[544];
    snprintf(p, sizeof(p), "%s.xci.tmp", base_no_ext);
    remove(p);
    for (u32 i = 0; i < SXCI_MAX_SPLIT_PARTS; i++) {
        snprintf(p, sizeof(p), "%s.xc%u.tmp", base_no_ext, (unsigned)i);
        remove(p);
    }
}

static void sxci_remove_existing_outputs(const char *base_no_ext) {
    char p[544];
    sxci_remove_temp_outputs(base_no_ext);
    snprintf(p, sizeof(p), "%s.xci", base_no_ext);
    remove(p);
    for (u32 i = 0; i < SXCI_MAX_SPLIT_PARTS; i++) {
        snprintf(p, sizeof(p), "%s.xc%u", base_no_ext, (unsigned)i);
        if (remove(p) != 0 && errno == ENOENT && i > 0) break;
    }
}

static bool sxci_writer_open_part(SxciSplitWriter *w, u32 part_idx, bool preallocated_single) {
    if (part_idx >= SXCI_MAX_SPLIT_PARTS) return false;
    if (w->fp) {
        fflush(w->fp);
        fclose(w->fp);
        w->fp = NULL;
    }
    sxci_format_part_path(w->base_no_ext, w->is_split, part_idx, true,
                          w->part_paths[part_idx], sizeof(w->part_paths[part_idx]));
    w->fp = fopen(w->part_paths[part_idx], preallocated_single ? "r+b" : "wb");
    if (!w->fp) {
        LOG_ERRNO("[SUPERXCI] fopen output part", errno);
        return false;
    }
    setvbuf(w->fp, NULL, _IOFBF, 256 * 1024);
    w->cur_part_idx     = part_idx;
    w->cur_part_written = 0;
    if (part_idx + 1 > w->part_count) w->part_count = part_idx + 1;
    return true;
}

static bool sxci_writer_write(SxciSplitWriter *w, const void *buf, size_t len) {
    const u8 *p = (const u8 *)buf;
    size_t rem = len;
    while (rem > 0) {
        if (!w->fp) return false;
        size_t chunk = rem;
        if (w->is_split) {
            if (w->cur_part_written >= SXCI_SPLIT_PART_SIZE) {
                w->part_sizes[w->cur_part_idx] = w->cur_part_written;
                if (!sxci_writer_open_part(w, w->cur_part_idx + 1, false)) return false;
            }
            u64 avail = SXCI_SPLIT_PART_SIZE - w->cur_part_written;
            if ((u64)chunk > avail) chunk = (size_t)avail;
        }
        size_t wr = fwrite(p, 1, chunk, w->fp);
        if (wr != chunk) {
            LOG_ERRNO("[SUPERXCI] fwrite output", errno);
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

static bool sxci_writer_write_zeros(SxciSplitWriter *w, u64 count) {
    static u8 zeros[4096];
    while (count > 0) {
        size_t chunk = (count > sizeof(zeros)) ? sizeof(zeros) : (size_t)count;
        if (!sxci_writer_write(w, zeros, chunk)) return false;
        count -= chunk;
    }
    return true;
}

static void sxci_writer_close(SxciSplitWriter *w) {
    if (w->fp) {
        fflush(w->fp);
        fclose(w->fp);
        w->fp = NULL;
    }
}

static void sxci_writer_delete_all(SxciSplitWriter *w) {
    sxci_writer_close(w);
    for (u32 i = 0; i < w->part_count; i++) {
        if (w->part_paths[i][0]) {
            if (remove(w->part_paths[i]) == 0) {
                LOG_INFO("[SUPERXCI] Removed partial file: %s", w->part_paths[i]);
            }
        }
    }
    sxci_remove_temp_outputs(w->base_no_ext);
}

static bool sxci_writer_finalize_rename(SxciSplitWriter *w) {
    sxci_writer_close(w);
    for (u32 i = 0; i < w->part_count; i++) {
        char final_path[544];
        sxci_format_part_path(w->base_no_ext, w->is_split, i, false, final_path, sizeof(final_path));
        remove(final_path);
        if (rename(w->part_paths[i], final_path) != 0) {
            LOG_ERRNO("[SUPERXCI] rename temp -> final", errno);
            for (u32 j = 0; j < i; j++) {
                char rollback_p[544];
                sxci_format_part_path(w->base_no_ext, w->is_split, j, false, rollback_p, sizeof(rollback_p));
                remove(rollback_p);
            }
            sxci_writer_delete_all(w);
            return false;
        }
        snprintf(w->part_paths[i], sizeof(w->part_paths[i]), "%s", final_path);
    }
    return true;
}

static bool sxci_read_at(const SxciSplitWriter *w, u64 abs_off, void *dst, size_t len) {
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

static bool sxci_probe_sd_prealloc(const char *mount_root, const char *rel_xci, u64 total_size) {
    const char *dev = (strncmp(mount_root, "sdraw:", 6) == 0) ? "sdraw" : "sdmc";
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem(dev);
    if (!sd_fs) return false;

    char fs_path[FS_MAX_PATH];
    memset(fs_path, 0, sizeof(fs_path));
    snprintf(fs_path, sizeof(fs_path), "%s", rel_xci);

    fsFsDeleteFile(sd_fs, fs_path);
    Result rc = fsFsCreateFile(sd_fs, fs_path, (s64)total_size, 0);
    if (R_SUCCEEDED(rc)) return true;

    fsFsDeleteFile(sd_fs, fs_path);
    return false;
}

static bool sxci_is_cancel_requested(SuperXciBuilderJob *job) {
    mutexLock(&job->lock);
    bool c = job->snap.cancel_requested;
    mutexUnlock(&job->lock);
    return c;
}

static void sxci_set_error(SuperXciBuilderJob *job, int failed_step, const char *msg) {
    LOG_ERROR("[SUPERXCI] Batch job failed at step %d: %s", failed_step, msg ? msg : "unknown error");
    mutexLock(&job->lock);
    if (failed_step >= 0 && failed_step < 4) job->snap.steps[failed_step] = XCI_STEP_ERROR;
    job->snap.state = XCI_JOB_ERROR;
    snprintf(job->snap.error_msg, sizeof(job->snap.error_msg), "%s", msg ? msg : "Error desconocido");
    mutexUnlock(&job->lock);
}

/* ---- Hardware-accelerated AES-128-CTR re-encryption for NCZ sections (crypto_type 3 & 4) ---- */
static void make_nca_ctr(u8 ctr_out[16], const u8 sec_counter[16], u64 block_index) {
    memcpy(ctr_out, sec_counter, 8);
    for (int i = 0; i < 8; i++) {
        ctr_out[15 - i] = (u8)((block_index >> (i * 8)) & 0xFFu);
    }
}

static void aes_ctr_crypt_range_inplace(const SxciNczSection *sec, u64 nca_pos, u8 *data, size_t len) {
    if (!sec || !data || len == 0) return;

    u8 ctr[16];
    Aes128CtrContext ctx;
    make_nca_ctr(ctr, sec->crypto_counter, nca_pos >> 4);
    aes128CtrContextCreate(&ctx, sec->crypto_key, ctr);

    /* 1. Unaligned prefix (< 16 bytes) */
    size_t sub = (size_t)(nca_pos & 0xFULL);
    if (sub != 0) {
        size_t take = 16u - sub;
        if (take > len) take = len;
        u8 tmp[16];
        memset(tmp, 0, sizeof(tmp));
        memcpy(tmp + sub, data, take);
        aes128CtrCrypt(&ctx, tmp, tmp, 16);
        memcpy(data, tmp + sub, take);
        data    += take;
        nca_pos += take;
        len     -= take;
    }

    /* 2. Aligned bulk (>= 16 bytes) */
    size_t aligned = len & ~0xFULL;
    if (aligned > 0) {
        make_nca_ctr(ctr, sec->crypto_counter, nca_pos >> 4);
        aes128CtrContextResetCtr(&ctx, ctr);
        aes128CtrCrypt(&ctx, data, data, aligned);
        data    += aligned;
        nca_pos += aligned;
        len     -= aligned;
    }

    /* 3. Trailing remainder (< 16 bytes) */
    if (len > 0) {
        make_nca_ctr(ctr, sec->crypto_counter, nca_pos >> 4);
        aes128CtrContextResetCtr(&ctx, ctr);
        u8 tmp[16];
        memset(tmp, 0, sizeof(tmp));
        memcpy(tmp, data, len);
        aes128CtrCrypt(&ctx, tmp, tmp, 16);
        memcpy(data, tmp, len);
    }
}

static void reencrypt_ncz_chunk_inplace(const SxciNczSection *secs, u64 sec_count,
                                        u64 *io_sec_idx, u64 nca_pos, u8 *buf, size_t len) {
    u64 sidx = *io_sec_idx;
    u8 *ptr  = buf;
    size_t rem = len;

    while (rem > 0) {
        while (sidx < sec_count && nca_pos >= secs[sidx].offset + secs[sidx].size) {
            sidx++;
        }
        if (sidx >= sec_count || nca_pos < secs[sidx].offset) {
            u64 take = rem;
            if (sidx < sec_count && secs[sidx].offset - nca_pos < take) {
                take = secs[sidx].offset - nca_pos;
            }
            nca_pos += take;
            ptr     += take;
            rem     -= (size_t)take;
            continue;
        }
        u64 sec_end = secs[sidx].offset + secs[sidx].size;
        u64 take = (sec_end - nca_pos < (u64)rem) ? (sec_end - nca_pos) : (u64)rem;
        if (secs[sidx].crypto_type == 3ULL || secs[sidx].crypto_type == 4ULL) {
            aes_ctr_crypt_range_inplace(&secs[sidx], nca_pos, ptr, (size_t)take);
        }
        nca_pos += take;
        ptr     += take;
        rem     -= (size_t)take;
    }
    *io_sec_idx = sidx;
}

typedef struct {
    SuperXciBuilderJob *job;
    u64                 tick_freq;
    u64                 batch_start_tick;
    u64                 last_ui_tick;
    u64                 last_ui_bytes;
    double              smoothed_mbps;
    u64                 cur_game_total;
    u64                 prev_games_bytes;
} ProgressTracker;

static void tracker_update(ProgressTracker *tr, u64 cur_game_written, bool force) {
    u64 now = armGetSystemTick();
    double dt = (double)(now - tr->last_ui_tick) / (double)tr->tick_freq;
    if (!force && dt < 0.15) return;

    u64 cum_bytes = tr->prev_games_bytes + cur_game_written;
    u64 delta_b = (cum_bytes >= tr->last_ui_bytes) ? (cum_bytes - tr->last_ui_bytes) : 0;
    double inst = (dt > 0.001) ? ((double)delta_b / (1024.0 * 1024.0) / dt) : tr->smoothed_mbps;
    if (tr->smoothed_mbps <= 0.01) tr->smoothed_mbps = inst;
    else                           tr->smoothed_mbps = tr->smoothed_mbps * 0.72 + inst * 0.28;

    double pct = (tr->cur_game_total > 0)
                 ? (((double)cur_game_written * 100.0) / (double)tr->cur_game_total) : 0.0;
    if (pct > 99.9) pct = 99.9;

    u64 rem_game = (tr->cur_game_total > cur_game_written) ? (tr->cur_game_total - cur_game_written) : 0;
    u32 eta_s = 0;
    if (tr->smoothed_mbps > 0.1) {
        eta_s = (u32)((double)rem_game / (tr->smoothed_mbps * 1024.0 * 1024.0));
    }
    u32 elap_s = (u32)((now - tr->batch_start_tick) / tr->tick_freq);

    mutexLock(&tr->job->lock);
    tr->job->snap.bytes_dumped     = cur_game_written;
    tr->job->snap.batch_bytes_done = cum_bytes;
    tr->job->snap.progress_percent = pct;
    tr->job->snap.speed_mbps       = tr->smoothed_mbps;
    tr->job->snap.eta_seconds      = eta_s;
    tr->job->snap.elapsed_seconds  = elap_s;
    mutexUnlock(&tr->job->lock);

    tr->last_ui_tick  = now;
    tr->last_ui_bytes = cum_bytes;
}

/* Streams a compressed .ncz entry directly to SxciSplitWriter as a fully restored .nca */
static bool stream_ncz_entry(FILE *src_fp, const SxciPlanItem *plan,
                             SxciSplitWriter *writer, NxZstdStream *zst,
                             ProgressTracker *tr, bool *out_cancelled,
                             char *out_err, size_t err_sz) {
    *out_cancelled = false;
    const SuperXciSourceEntry *se = plan->src;

    if (se->raw_size <= 0x4010ULL) {
        snprintf(out_err, err_sz, "Archivo NCZ truncado: %s", se->output_name);
        return false;
    }

    if (fseeko(src_fp, (off_t)se->abs_offset, SEEK_SET) != 0) {
        snprintf(out_err, err_sz, "Error buscando inicio de NCZ: %s", se->output_name);
        return false;
    }

    /* 1. Copy uncompressed first 0x4000 bytes verbatim (NCA header + section headers) */
    u8 *hdr16k = (u8 *)malloc(0x4000);
    if (!hdr16k) {
        snprintf(out_err, err_sz, "Sin memoria para cabecera NCZ (16 KB).");
        return false;
    }
    if (fread(hdr16k, 1, 0x4000, src_fp) != 0x4000) {
        free(hdr16k);
        snprintf(out_err, err_sz, "Error leyendo cabecera NCA de 16 KB en NCZ.");
        return false;
    }

    Sha256Context full_sha;
    sha256ContextCreate(&full_sha);
    sha256ContextUpdate(&full_sha, hdr16k, 0x4000);
    sha256CalculateHash((u8 *)plan->sha256, hdr16k, plan->hashed_size);

    if (!sxci_writer_write(writer, hdr16k, 0x4000)) {
        free(hdr16k);
        snprintf(out_err, err_sz, "Error escribiendo cabecera NCA descomprimida.");
        return false;
    }
    free(hdr16k);

    /* 2. Read NCZSECTN table at +0x4000 */
    u8 sect_hdr[16];
    if (fread(sect_hdr, 1, sizeof(sect_hdr), src_fp) != sizeof(sect_hdr) ||
        memcmp(sect_hdr, "NCZSECTN", 8) != 0) {
        snprintf(out_err, err_sz, "Cabecera NCZSECTN invalida en %s.", se->output_name);
        return false;
    }

    u64 sec_count = 0;
    memcpy(&sec_count, sect_hdr + 8, sizeof(u64));
    if (sec_count == 0 || sec_count > 65536ULL) {
        snprintf(out_err, err_sz, "Cantidad de secciones NCZ invalida (%llu).", (unsigned long long)sec_count);
        return false;
    }

    SxciNczSection *secs = (SxciNczSection *)malloc((size_t)sec_count * sizeof(SxciNczSection));
    if (!secs) {
        snprintf(out_err, err_sz, "Sin memoria para tabla NCZSECTN (%llu secciones).", (unsigned long long)sec_count);
        return false;
    }
    if (fread(secs, sizeof(SxciNczSection), (size_t)sec_count, src_fp) != (size_t)sec_count) {
        free(secs);
        snprintf(out_err, err_sz, "Error leyendo tabla NCZSECTN en %s.", se->output_name);
        return false;
    }

    u64 after_sect_off = se->abs_offset + 0x4000ULL + 16ULL + sec_count * sizeof(SxciNczSection);
    u64 entry_end_off  = se->abs_offset + se->raw_size;
    u64 nca_pos        = 0x4000ULL;
    u64 cur_sec_idx    = 0;

    /* 3. Peek next 8 bytes to distinguish NCZBLOCK (block-compressed) vs solid Zstd stream */
    u8 peek8[8];
    if (fread(peek8, 1, 8, src_fp) != 8) {
        free(secs);
        snprintf(out_err, err_sz, "Error leyendo encabezado de datos NCZ.");
        return false;
    }

    bool ok = true;

    if (memcmp(peek8, "NCZBLOCK", 8) == 0) {
        /* ---- Block-compressed NCZ v2 ---- */
        SxciNczBlockHeader bh;
        memcpy(bh.magic, peek8, 8);
        if (fread(((u8 *)&bh) + 8, 1, sizeof(bh) - 8, src_fp) != sizeof(bh) - 8) {
            free(secs);
            snprintf(out_err, err_sz, "Error leyendo cabecera NCZBLOCK.");
            return false;
        }
        if (bh.block_size_exp < 14 || bh.block_size_exp > 24 || bh.num_blocks == 0 || bh.num_blocks > 1048576u) {
            free(secs);
            snprintf(out_err, err_sz, "Parametros NCZBLOCK no soportados (exp=%u, blocks=%u).",
                     (unsigned)bh.block_size_exp, (unsigned)bh.num_blocks);
            return false;
        }

        u64 block_size = 1ULL << bh.block_size_exp;
        u32 *comp_sizes = (u32 *)malloc((size_t)bh.num_blocks * sizeof(u32));
        u8  *comp_buf   = (u8 *)malloc((size_t)block_size + 65536u);
        u8  *uncomp_buf = (u8 *)malloc((size_t)block_size);
        if (!comp_sizes || !comp_buf || !uncomp_buf) {
            free(comp_sizes); free(comp_buf); free(uncomp_buf); free(secs);
            snprintf(out_err, err_sz, "Sin memoria para buffers NCZBLOCK (%llu KB).",
                     (unsigned long long)(block_size / 1024ULL));
            return false;
        }

        if (fread(comp_sizes, sizeof(u32), bh.num_blocks, src_fp) != bh.num_blocks) {
            free(comp_sizes); free(comp_buf); free(uncomp_buf); free(secs);
            snprintf(out_err, err_sz, "Error leyendo tabla de tamanos NCZBLOCK.");
            return false;
        }

        u64 rem_uncomp = bh.decompressed_size;
        for (u32 b = 0; b < bh.num_blocks; b++) {
            if (sxci_is_cancel_requested(tr->job)) {
                *out_cancelled = true;
                ok = false;
                break;
            }
            u64 exp_out = (rem_uncomp < block_size) ? rem_uncomp : block_size;
            u32 csz     = comp_sizes[b];
            if (csz > block_size + 65536u || fread(comp_buf, 1, csz, src_fp) != csz) {
                snprintf(out_err, err_sz, "Error leyendo bloque NCZBLOCK %u/%u.", (unsigned)b, (unsigned)bh.num_blocks);
                ok = false;
                break;
            }

            size_t produced = 0;
            u32 magic_le = 0;
            if (csz >= 4) memcpy(&magic_le, comp_buf, 4);

            if ((u64)csz < exp_out && magic_le == ZSTD_FRAME_MAGIC_LE) {
                const char *zerr = NULL;
                produced = nx_zstd_decompress_block(zst, uncomp_buf, (size_t)exp_out, comp_buf, csz, &zerr);
                if (produced == (size_t)-1 || produced != (size_t)exp_out) {
                    snprintf(out_err, err_sz, "Error Zstd en bloque %u: %s",
                             (unsigned)b, zerr ? zerr : "tamano inesperado");
                    ok = false;
                    break;
                }
            } else {
                if ((u64)csz != exp_out) {
                    snprintf(out_err, err_sz, "Tamano de bloque raw NCZBLOCK invalido (%u != %llu).",
                             (unsigned)csz, (unsigned long long)exp_out);
                    ok = false;
                    break;
                }
                memcpy(uncomp_buf, comp_buf, csz);
                produced = csz;
            }

            reencrypt_ncz_chunk_inplace(secs, sec_count, &cur_sec_idx, nca_pos, uncomp_buf, produced);
            sha256ContextUpdate(&full_sha, uncomp_buf, produced);

            if (!sxci_writer_write(writer, uncomp_buf, produced)) {
                snprintf(out_err, err_sz, "Error escribiendo bloque NCZ descomprimido.");
                ok = false;
                break;
            }

            nca_pos    += produced;
            rem_uncomp -= produced;
            tracker_update(tr, writer->total_written, false);
        }

        free(comp_sizes);
        free(comp_buf);
        free(uncomp_buf);
    } else {
        /* ---- Solid Zstandard Stream ---- */
        if (fseeko(src_fp, (off_t)after_sect_off, SEEK_SET) != 0) {
            free(secs);
            snprintf(out_err, err_sz, "Error reposicionando stream Zstd en NCZ.");
            return false;
        }
        nx_zstd_stream_reset(zst);

        u8 *in_buf  = (u8 *)malloc(SXCI_NCZ_IN_BUF_SIZE);
        u8 *out_buf = (u8 *)malloc(SXCI_NCZ_OUT_BUF_SIZE);
        if (!in_buf || !out_buf) {
            free(in_buf); free(out_buf); free(secs);
            snprintf(out_err, err_sz, "Sin memoria para buffers Zstd streaming.");
            return false;
        }

        u64 src_pos = after_sect_off;
        size_t in_pos = 0, in_size = 0;

        while (nca_pos < se->uncompressed_size) {
            if (sxci_is_cancel_requested(tr->job)) {
                *out_cancelled = true;
                ok = false;
                break;
            }

            if (in_pos >= in_size) {
                if (src_pos >= entry_end_off) break;
                u64 avail = entry_end_off - src_pos;
                size_t to_read = (avail > SXCI_NCZ_IN_BUF_SIZE) ? SXCI_NCZ_IN_BUF_SIZE : (size_t)avail;
                size_t got = fread(in_buf, 1, to_read, src_fp);
                if (got == 0) {
                    snprintf(out_err, err_sz, "Fin inesperado leyendo stream NCZ Zstd.");
                    ok = false;
                    break;
                }
                src_pos += got;
                in_pos   = 0;
                in_size  = got;
            }

            size_t out_pos = 0;
            bool frame_done = false;
            const char *zerr = NULL;
            if (!nx_zstd_stream_decompress(zst, in_buf, in_size, &in_pos,
                                           out_buf, SXCI_NCZ_OUT_BUF_SIZE, &out_pos,
                                           &frame_done, &zerr)) {
                snprintf(out_err, err_sz, "Error descomprimiendo Zstd NCZ: %s", zerr ? zerr : "corrupto");
                ok = false;
                break;
            }

            if (out_pos > 0) {
                if (nca_pos + out_pos > se->uncompressed_size) {
                    out_pos = (size_t)(se->uncompressed_size - nca_pos);
                }
                reencrypt_ncz_chunk_inplace(secs, sec_count, &cur_sec_idx, nca_pos, out_buf, out_pos);
                sha256ContextUpdate(&full_sha, out_buf, out_pos);

                if (!sxci_writer_write(writer, out_buf, out_pos)) {
                    snprintf(out_err, err_sz, "Error escribiendo datos NCZ descomprimidos.");
                    ok = false;
                    break;
                }
                nca_pos += out_pos;
                tracker_update(tr, writer->total_written, false);
            }

            if (frame_done && nca_pos >= se->uncompressed_size) break;
        }

        free(in_buf);
        free(out_buf);
    }

    free(secs);

    if (!ok) return false;

    if (nca_pos != se->uncompressed_size) {
        LOG_ERROR("[SUPERXCI] NCZ size mismatch for %s: wrote %llu != expected %llu",
                  se->output_name, (unsigned long long)nca_pos, (unsigned long long)se->uncompressed_size);
        snprintf(out_err, err_sz, "Tamano descomprimido NCZ no coincide en %s.", se->output_name);
        return false;
    }

    /* Cryptographic check: compare full SHA-256 against ContentId prefix in filename */
    u8 nca_sha[SHA256_HASH_SIZE];
    sha256ContextGetHash(&full_sha, nca_sha);
    char sha_hex[33];
    titles_hex16_lower(nca_sha, sha_hex);
    if (strncasecmp(sha_hex, se->output_name, 32) == 0) {
        LOG_INFO("[SUPERXCI] NCZ -> NCA verified 100%% SHA-256: %s (%llu bytes)",
                 se->output_name, (unsigned long long)nca_pos);
    } else {
        LOG_WARN("[SUPERXCI] NCZ -> NCA SHA-256 differs from filename (%s vs %s) — modified NCA or custom crypto",
                 sha_hex, se->output_name);
    }

    return true;
}

static bool build_single_super_xci(SuperXciBuilderJob *job,
                                   const SuperXciGroup *g,
                                   u32 batch_idx_1based,
                                   u32 batch_total,
                                   const char *games_dir,
                                   const char *disp_dir,
                                   const char *mount_root,
                                   bool dest_is_fat32,
                                   StorageDest dest,
                                   NxZstdStream *zst,
                                   u8 *io_buf,
                                   ProgressTracker *tr,
                                   bool *out_cancelled) {
    *out_cancelled = false;

    /* Guard: NEVER build without Base */
    if (!g->has_base || g->blocked_no_base || g->entry_count == 0) {
        LOG_WARN("[SUPERXCI] Skipping invalid/no-Base group 0x%016llX", (unsigned long long)g->base_title_id);
        return true;
    }

    u32 n = g->entry_count;
    SxciPlanItem *plan = (SxciPlanItem *)calloc(n, sizeof(SxciPlanItem));
    if (!plan) {
        sxci_set_error(job, 0, "Sin memoria para planificar particion Secure.");
        return false;
    }

    size_t raw_strtab_len = 0;
    for (u32 i = 0; i < n; i++) {
        raw_strtab_len += strlen(g->entries[i].output_name) + 1;
    }
    u64 sec_hdr_raw        = sizeof(SxciHfs0HeaderRaw) + (u64)n * sizeof(SxciHfs0EntryRaw) + (u64)raw_strtab_len;
    u64 sec_hdr_size       = align_up_512(sec_hdr_raw);
    u32 sec_strtab_aligned = (u32)(sec_hdr_size - sizeof(SxciHfs0HeaderRaw) - (u64)n * sizeof(SxciHfs0EntryRaw));

    u64 sec_data_base_abs = SXCI_SECURE_HFS0_OFFSET + sec_hdr_size;
    u64 cur_rel = 0;
    for (u32 i = 0; i < n; i++) {
        plan[i].src         = &g->entries[i];
        plan[i].rel_offset  = cur_rel;
        plan[i].abs_offset  = sec_data_base_abs + cur_rel;
        plan[i].hashed_size = (g->entries[i].uncompressed_size < SXCI_SECTOR_SIZE)
                              ? (u32)g->entries[i].uncompressed_size : (u32)SXCI_SECTOR_SIZE;
        cur_rel += align_up_512(g->entries[i].uncompressed_size);
    }
    u64 sec_part_size  = sec_hdr_size + cur_rel;
    u64 total_xci_size = SXCI_SECURE_HFS0_OFFSET + sec_part_size;

    char clean_name[128];
    storage_sanitize_filename(g->game_name, g->base_title_id, clean_name, sizeof(clean_name));

    char base_no_ext[512];
    snprintf(base_no_ext, sizeof(base_no_ext), "%s/%s", games_dir, clean_name);
    sxci_remove_existing_outputs(base_no_ext);

    bool use_split = false;
    bool preallocated_single = false;
    if (total_xci_size > SXCI_SPLIT_PART_SIZE) {
        if (dest_is_fat32) {
            use_split = true;
            LOG_INFO("[SUPERXCI] FAT32 destination & size %llu > 4 GiB -> split (.xc0/.xc1)",
                     (unsigned long long)total_xci_size);
        } else if (dest == STORAGE_DEST_SD) {
            char rel_xci[256];
            snprintf(rel_xci, sizeof(rel_xci), "/games/%s.xci.tmp", clean_name);
            if (sxci_probe_sd_prealloc(mount_root, rel_xci, total_xci_size)) {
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

    LOG_INFO("[SUPERXCI] [%u/%u] Building \"%s\" [0x%016llX] -> \"%s\" (%llu bytes, entries=%u, split=%d)",
             (unsigned)batch_idx_1based, (unsigned)batch_total,
             g->game_name, (unsigned long long)g->base_title_id,
             final_out_path, (unsigned long long)total_xci_size,
             (unsigned)n, use_split ? 1 : 0);

    tr->cur_game_total = total_xci_size;

    mutexLock(&job->lock);
    job->snap.batch_index      = batch_idx_1based;
    job->snap.application_id   = g->base_title_id;
    snprintf(job->snap.game_name,    sizeof(job->snap.game_name),    "%s", g->game_name);
    snprintf(job->snap.output_path,  sizeof(job->snap.output_path),  "%s", final_out_path);
    snprintf(job->snap.display_path, sizeof(job->snap.display_path), "%s", final_disp_path);
    job->snap.total_bytes      = total_xci_size;
    job->snap.bytes_dumped     = 0;
    job->snap.progress_percent = 0.0;
    job->snap.is_split         = use_split;
    job->snap.total_file_count = n;
    job->snap.steps[0]         = XCI_STEP_DONE;
    job->snap.steps[1]         = XCI_STEP_ACTIVE;
    job->snap.steps[2]         = XCI_STEP_PENDING;
    job->snap.steps[3]         = XCI_STEP_PENDING;
    mutexUnlock(&job->lock);

    u8 *sec_hfs0_hdr = (u8 *)calloc(1, (size_t)sec_hdr_size);
    SxciSplitWriter writer;
    memset(&writer, 0, sizeof(writer));
    writer.is_split = use_split;
    snprintf(writer.base_no_ext, sizeof(writer.base_no_ext), "%s", base_no_ext);

    if (!sec_hfs0_hdr || !sxci_writer_open_part(&writer, 0, preallocated_single) ||
        !sxci_writer_write_zeros(&writer, sec_data_base_abs)) {
        sxci_writer_delete_all(&writer);
        free(sec_hfs0_hdr);
        free(plan);
        sxci_set_error(job, 1, "No se pudo crear la estructura inicial del contenedor Super XCI.");
        return false;
    }

    mutexLock(&job->lock);
    job->snap.steps[1] = XCI_STEP_DONE;
    job->snap.steps[2] = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    /* ---- Stream every entry into Secure HFS0 ---- */
    FILE *cur_src_fp = NULL;
    char  cur_src_path[640] = { 0 };

    for (u32 i = 0; i < n; i++) {
        if (sxci_is_cancel_requested(job)) {
            *out_cancelled = true;
            goto fail_cleanup;
        }

        const SuperXciSourceEntry *se = plan[i].src;

        /* Open/reuse source package FILE* */
        if (!cur_src_fp || strcmp(cur_src_path, se->source_path) != 0) {
            if (cur_src_fp) {
                fclose(cur_src_fp);
                cur_src_fp = NULL;
            }
            cur_src_fp = fopen(se->source_path, "rb");
            if (!cur_src_fp) {
                LOG_ERRNO("[SUPERXCI] fopen source", errno);
                char msg[256];
                snprintf(msg, sizeof(msg), "No se pudo abrir archivo origen para %s.", se->output_name);
                sxci_set_error(job, 2, msg);
                goto fail_cleanup;
            }
            setvbuf(cur_src_fp, NULL, _IOFBF, 256 * 1024);
            snprintf(cur_src_path, sizeof(cur_src_path), "%s", se->source_path);
        }

        /* Update current NCA indicator */
        char disp_id[64];
        if (se->is_ncz) {
            snprintf(disp_id, sizeof(disp_id), "NCZ %.16s", se->output_name);
        } else {
            snprintf(disp_id, sizeof(disp_id), "%.20s", se->output_name);
        }
        mutexLock(&job->lock);
        job->snap.current_file_idx     = i + 1;
        job->snap.is_decompressing_ncz = se->is_ncz;
        snprintf(job->snap.current_nca_id, sizeof(job->snap.current_nca_id), "%s", disp_id);
        mutexUnlock(&job->lock);

        if (se->is_ncz) {
            char ncz_err[256] = { 0 };
            bool ncz_cancel = false;
            if (!stream_ncz_entry(cur_src_fp, &plan[i], &writer, zst, tr, &ncz_cancel, ncz_err, sizeof(ncz_err))) {
                if (ncz_cancel) {
                    *out_cancelled = true;
                } else {
                    sxci_set_error(job, 2, ncz_err[0] ? ncz_err : "Error descomprimiendo NCZ.");
                }
                goto fail_cleanup;
            }
        } else {
            /* Plain .nca / .tik / .cert streaming copy */
            if (fseeko(cur_src_fp, (off_t)se->abs_offset, SEEK_SET) != 0) {
                sxci_set_error(job, 2, "Error posicionando lectura en archivo origen.");
                goto fail_cleanup;
            }

            u64 off = 0;
            while (off < se->raw_size) {
                if (sxci_is_cancel_requested(job)) {
                    *out_cancelled = true;
                    goto fail_cleanup;
                }
                size_t chunk = (se->raw_size - off > SXCI_IO_BUF_SIZE)
                               ? SXCI_IO_BUF_SIZE : (size_t)(se->raw_size - off);
                if (fread(io_buf, 1, chunk, cur_src_fp) != chunk) {
                    LOG_ERRNO("[SUPERXCI] fread source entry", errno);
                    sxci_set_error(job, 2, "Error leyendo datos del paquete origen.");
                    goto fail_cleanup;
                }
                if (off == 0) {
                    sha256CalculateHash(plan[i].sha256, io_buf, plan[i].hashed_size);
                }
                if (!sxci_writer_write(&writer, io_buf, chunk)) {
                    sxci_set_error(job, 2, "Error escribiendo particion Secure en disco.");
                    goto fail_cleanup;
                }
                off += chunk;
                tracker_update(tr, writer.total_written, false);
            }
        }

        /* 0x200 sector alignment padding */
        u64 pad = align_up_512(se->uncompressed_size) - se->uncompressed_size;
        if (pad > 0 && !sxci_writer_write_zeros(&writer, pad)) {
            sxci_set_error(job, 2, "Error escribiendo padding HFS0.");
            goto fail_cleanup;
        }
    }

    if (cur_src_fp) {
        fclose(cur_src_fp);
        cur_src_fp = NULL;
    }
    sxci_writer_close(&writer);

    if (sxci_is_cancel_requested(job)) {
        *out_cancelled = true;
        goto fail_cleanup;
    }

    /* ---- Finalize cryptographic HFS0 & HEAD headers into part 0 ---- */
    {
        SxciHfs0HeaderRaw *sh = (SxciHfs0HeaderRaw *)sec_hfs0_hdr;
        sh->magic             = SXCI_HFS0_MAGIC;
        sh->num_files         = n;
        sh->string_table_size = sec_strtab_aligned;
        sh->reserved          = 0;

        SxciHfs0EntryRaw *se_arr = (SxciHfs0EntryRaw *)(sec_hfs0_hdr + sizeof(SxciHfs0HeaderRaw));
        char *strtab             = (char *)(sec_hfs0_hdr + sizeof(SxciHfs0HeaderRaw) + (size_t)n * sizeof(SxciHfs0EntryRaw));
        u32 str_off = 0;
        for (u32 i = 0; i < n; i++) {
            se_arr[i].data_offset         = plan[i].rel_offset;
            se_arr[i].data_size           = plan[i].src->uncompressed_size;
            se_arr[i].string_table_offset = str_off;
            se_arr[i].hashed_size         = plan[i].hashed_size;
            se_arr[i].reserved            = 0;
            memcpy(se_arr[i].sha256, plan[i].sha256, 32);

            size_t nl = strlen(plan[i].src->output_name) + 1;
            memcpy(strtab + str_off, plan[i].src->output_name, nl);
            str_off += (u32)nl;
        }

        u8 sec_hdr_hash[32];
        sha256CalculateHash(sec_hdr_hash, sec_hfs0_hdr, (size_t)sec_hdr_size);

        u8 empty_hfs0[0x200];
        memset(empty_hfs0, 0, sizeof(empty_hfs0));
        SxciHfs0HeaderRaw *eh = (SxciHfs0HeaderRaw *)empty_hfs0;
        eh->magic             = SXCI_HFS0_MAGIC;
        eh->num_files         = 0;
        eh->string_table_size = 0x200 - sizeof(SxciHfs0HeaderRaw);
        u8 empty_hash[32];
        sha256CalculateHash(empty_hash, empty_hfs0, sizeof(empty_hfs0));

        u8 root_hfs0[0x200];
        memset(root_hfs0, 0, sizeof(root_hfs0));
        SxciHfs0HeaderRaw *rh = (SxciHfs0HeaderRaw *)root_hfs0;
        rh->magic             = SXCI_HFS0_MAGIC;
        rh->num_files         = 3;
        rh->string_table_size = 0x200 - sizeof(SxciHfs0HeaderRaw) - 3 * sizeof(SxciHfs0EntryRaw);

        SxciHfs0EntryRaw *re = (SxciHfs0EntryRaw *)(root_hfs0 + sizeof(SxciHfs0HeaderRaw));
        char *rstr = (char *)(root_hfs0 + sizeof(SxciHfs0HeaderRaw) + 3 * sizeof(SxciHfs0EntryRaw));
        memcpy(rstr + 0,  "update", 7);
        memcpy(rstr + 7,  "normal", 7);
        memcpy(rstr + 14, "secure", 7);

        re[0].data_offset = SXCI_UPDATE_HFS0_OFFSET - (SXCI_ROOT_HFS0_OFFSET + SXCI_ROOT_HFS0_SIZE);
        re[0].data_size   = 0x200ULL;
        re[0].string_table_offset = 0;
        re[0].hashed_size = 0x200u;
        memcpy(re[0].sha256, empty_hash, 32);

        re[1].data_offset = SXCI_NORMAL_HFS0_OFFSET - (SXCI_ROOT_HFS0_OFFSET + SXCI_ROOT_HFS0_SIZE);
        re[1].data_size   = 0x200ULL;
        re[1].string_table_offset = 7;
        re[1].hashed_size = 0x200u;
        memcpy(re[1].sha256, empty_hash, 32);

        re[2].data_offset = SXCI_SECURE_HFS0_OFFSET - (SXCI_ROOT_HFS0_OFFSET + SXCI_ROOT_HFS0_SIZE);
        re[2].data_size   = sec_part_size;
        re[2].string_table_offset = 14;
        re[2].hashed_size = (u32)sec_hdr_size;
        memcpy(re[2].sha256, sec_hdr_hash, 32);

        u8 root_hash[32];
        sha256CalculateHash(root_hash, root_hfs0, sizeof(root_hfs0));

        SxciHeaderRaw xhdr;
        memset(&xhdr, 0, sizeof(xhdr));
        xhdr.magic                = SXCI_MAGIC_HEAD;
        xhdr.secure_area_block    = (u32)(SXCI_SECURE_HFS0_OFFSET / SXCI_SECTOR_SIZE);
        xhdr.backup_area_block    = 0xFFFFFFFFu;
        xhdr.card_size_id         = pick_card_size_id(total_xci_size);
        xhdr.package_id           = g->base_title_id;
        xhdr.valid_data_end_block = (u32)((total_xci_size / SXCI_SECTOR_SIZE) - 1ULL);
        xhdr.root_hfs0_offset     = SXCI_ROOT_HFS0_OFFSET;
        xhdr.root_hfs0_size       = SXCI_ROOT_HFS0_SIZE;
        memcpy(xhdr.root_hfs0_hash, root_hash, 32);
        u8 zero_init[0x200];
        memset(zero_init, 0, sizeof(zero_init));
        sha256CalculateHash(xhdr.initial_data_hash, zero_init, sizeof(zero_init));
        xhdr.sel_sec    = 1;
        xhdr.sel_t1_key = 2;
        xhdr.sel_key    = 0;
        xhdr.lim_area   = (u32)(SXCI_SECURE_HFS0_OFFSET / SXCI_SECTOR_SIZE) - 1u;

        FILE *f0 = fopen(writer.part_paths[0], "r+b");
        if (!f0) {
            sxci_set_error(job, 2, "Error reabriendo archivo .xci para escribir cabeceras finales.");
            goto fail_cleanup;
        }
        bool hok = true;
        if (fseeko(f0, 0, SEEK_SET) != 0 || fwrite(&xhdr, 1, sizeof(xhdr), f0) != sizeof(xhdr)) hok = false;
        if (hok && (fseeko(f0, (off_t)SXCI_ROOT_HFS0_OFFSET, SEEK_SET) != 0 ||
                    fwrite(root_hfs0, 1, sizeof(root_hfs0), f0) != sizeof(root_hfs0))) hok = false;
        if (hok && (fseeko(f0, (off_t)SXCI_UPDATE_HFS0_OFFSET, SEEK_SET) != 0 ||
                    fwrite(empty_hfs0, 1, sizeof(empty_hfs0), f0) != sizeof(empty_hfs0))) hok = false;
        if (hok && (fseeko(f0, (off_t)SXCI_NORMAL_HFS0_OFFSET, SEEK_SET) != 0 ||
                    fwrite(empty_hfs0, 1, sizeof(empty_hfs0), f0) != sizeof(empty_hfs0))) hok = false;
        if (hok && (fseeko(f0, (off_t)SXCI_SECURE_HFS0_OFFSET, SEEK_SET) != 0 ||
                    fwrite(sec_hfs0_hdr, 1, (size_t)sec_hdr_size, f0) != (size_t)sec_hdr_size)) hok = false;
        fflush(f0);
        fclose(f0);
        if (!hok) {
            sxci_set_error(job, 2, "Error sellando cabeceras HEAD/HFS0 del Super XCI.");
            goto fail_cleanup;
        }
    }

    /* ---- Step 3: Post-write integrity verification ---- */
    mutexLock(&job->lock);
    job->snap.bytes_dumped     = total_xci_size;
    job->snap.progress_percent = 100.0;
    job->snap.eta_seconds      = 0;
    job->snap.steps[2]         = XCI_STEP_DONE;
    job->snap.steps[3]         = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    {
        u64 disk_tot = 0;
        for (u32 p = 0; p < writer.part_count; p++) {
            struct stat st;
            if (stat(writer.part_paths[p], &st) != 0 || st.st_size < 0) {
                sxci_set_error(job, 3, "Fallo de verificacion leyendo tamano en disco.");
                goto fail_cleanup;
            }
            disk_tot += (u64)st.st_size;
        }
        if (disk_tot != total_xci_size) {
            sxci_set_error(job, 3, "Fallo de verificacion: tamano en disco no coincide.");
            goto fail_cleanup;
        }

        u8 vblk[0x200];
        for (u32 i = 0; i < n; i++) {
            if (sxci_is_cancel_requested(job)) {
                *out_cancelled = true;
                goto fail_cleanup;
            }
            if (!sxci_read_at(&writer, plan[i].abs_offset, vblk, plan[i].hashed_size)) {
                sxci_set_error(job, 3, "Fallo leyendo bloque de verificacion en Super XCI.");
                goto fail_cleanup;
            }
            u8 bsha[32];
            sha256CalculateHash(bsha, vblk, plan[i].hashed_size);
            if (memcmp(bsha, plan[i].sha256, 32) != 0) {
                sxci_set_error(job, 3, "Fallo de verificacion SHA-256 en contenido del Super XCI.");
                goto fail_cleanup;
            }
        }
    }

    /* Promote verified .tmp part(s) to their final .xci / .xcN filename(s) */
    if (!sxci_writer_finalize_rename(&writer)) {
        sxci_set_error(job, 3, "No se pudo renombrar el archivo temporal (.tmp) al Super XCI final.");
        goto fail_cleanup;
    }

    tr->prev_games_bytes += total_xci_size;

    mutexLock(&job->lock);
    job->snap.steps[3] = XCI_STEP_DONE;
    if (job->snap.output_count < PKG_MAX_GROUPS) {
        SuperXciOutputItem *oi = &job->snap.outputs[job->snap.output_count++];
        snprintf(oi->game_name,    sizeof(oi->game_name),    "%s", g->game_name);
        snprintf(oi->output_path,  sizeof(oi->output_path),  "%s", final_out_path);
        snprintf(oi->display_path, sizeof(oi->display_path), "%s", final_disp_path);
        oi->size_bytes       = total_xci_size;
        oi->is_split         = use_split;
        oi->split_part_count = writer.part_count;
        oi->hash_verified_ok = true;
    }
    mutexUnlock(&job->lock);

    LOG_INFO("[SUPERXCI] [%u/%u] COMPLETED OK: \"%s\" (%llu bytes, parts=%u, hash=100%%)",
             (unsigned)batch_idx_1based, (unsigned)batch_total,
             final_out_path, (unsigned long long)total_xci_size, (unsigned)writer.part_count);

    free(sec_hfs0_hdr);
    free(plan);
    return true;

fail_cleanup:
    if (cur_src_fp) fclose(cur_src_fp);
    sxci_writer_delete_all(&writer);
    free(sec_hfs0_hdr);
    free(plan);
    return false;
}

static bool path_matches_any_output(const SuperXciJobSnapshot *snap, const char *path) {
    if (!snap || !path || !path[0]) return false;
    for (u32 i = 0; i < snap->output_count; i++) {
        const SuperXciOutputItem *oi = &snap->outputs[i];
        if (!oi->output_path[0]) continue;
        if (strcasecmp(oi->output_path, path) == 0) return true;
        if (oi->is_split && oi->split_part_count > 1) {
            size_t olen = strlen(oi->output_path);
            if (olen > 4) {
                char part_p[544];
                for (u32 p = 0; p < oi->split_part_count; p++) {
                    snprintf(part_p, sizeof(part_p), "%.*s.xc%u",
                             (int)(olen - 4), oi->output_path, (unsigned)p);
                    if (strcasecmp(part_p, path) == 0) return true;
                }
            }
        }
    }
    return false;
}

static void collect_deletable_source_stats(const SuperXciAnalysis *an,
                                           const SuperXciJobSnapshot *snap,
                                           u32 *out_count,
                                           u64 *out_bytes) {
    if (out_count) *out_count = 0;
    if (out_bytes) *out_bytes = 0;
    if (!an || !snap) return;

    const char *seen[BROWSER_MAX_SELECTED];
    u32 seen_cnt = 0;
    u64 tot_bytes = 0;

    for (u32 gi = 0; gi < an->group_count; gi++) {
        const SuperXciGroup *g = &an->groups[gi];
        if (!g->has_base || g->blocked_no_base || g->entry_count == 0) continue;

        for (u32 si = 0; si < g->source_file_ref_count; si++) {
            const SuperXciSourceFileRef *sf = &g->source_files[si];
            if (!sf->full_path[0]) continue;
            if (path_matches_any_output(snap, sf->full_path)) continue;

            bool dup = false;
            for (u32 k = 0; k < seen_cnt; k++) {
                if (strcasecmp(seen[k], sf->full_path) == 0) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            if (seen_cnt < BROWSER_MAX_SELECTED) {
                seen[seen_cnt++] = sf->full_path;
                tot_bytes += sf->size_bytes;
            }
        }
    }

    if (out_count) *out_count = seen_cnt;
    if (out_bytes) *out_bytes = tot_bytes;
}

static void super_xci_worker_thread(void *arg) {
    SuperXciBuilderJob *job = (SuperXciBuilderJob *)arg;
    StorageDest dest = job->snap.dest;

    u64 start_tick = armGetSystemTick();
    u64 tick_freq  = armGetSystemTickFreq();

    LOG_INFO("[SUPERXCI] === Starting batch Super XCI build: %u valid game(s), %u blocked, dest=%s ===",
             (unsigned)job->analysis_copy.valid_group_count,
             (unsigned)job->analysis_copy.blocked_group_count,
             (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB");

    char games_dir[160], disp_dir[160], dir_err[256];
    bool dest_is_fat32 = false;
    storage_refresh();
    if (!storage_ensure_games_dir(dest, games_dir, sizeof(games_dir),
                                  disp_dir, sizeof(disp_dir),
                                  &dest_is_fat32, dir_err, sizeof(dir_err))) {
        sxci_set_error(job, 0, dir_err);
        return;
    }

    StorageSnapshot st_snap;
    storage_get_snapshot(&st_snap);
    const StorageVolumeInfo *vol = (dest == STORAGE_DEST_SD) ? &st_snap.sd : &st_snap.usb;
    const u64 safety_margin = 4ULL * 1024ULL * 1024ULL;
    if (!vol->available || vol->free_bytes < job->analysis_copy.total_required_bytes + safety_margin) {
        char req_s[32], free_s[32], msg[256];
        storage_format_size_2dp(job->analysis_copy.total_required_bytes, req_s, sizeof(req_s));
        storage_format_size_2dp(vol->free_bytes, free_s, sizeof(free_s));
        snprintf(msg, sizeof(msg), "Espacio insuficiente en %s: libres %s, requeridos %s.",
                 (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB", free_s, req_s);
        sxci_set_error(job, 0, msg);
        return;
    }

    u8 *io_buf = (u8 *)malloc(SXCI_IO_BUF_SIZE);
    NxZstdStream *zst = nx_zstd_stream_create();
    if (!io_buf || !zst) {
        free(io_buf);
        nx_zstd_stream_free(zst);
        sxci_set_error(job, 0, "Sin memoria para inicializar motor Zstd / buffer de volcado.");
        return;
    }

    ProgressTracker tr;
    memset(&tr, 0, sizeof(tr));
    tr.job              = job;
    tr.tick_freq        = tick_freq;
    tr.batch_start_tick = start_tick;
    tr.last_ui_tick     = start_tick;

    u32 built_idx = 0;
    u32 total_valid = job->analysis_copy.valid_group_count;

    for (u32 i = 0; i < job->analysis_copy.group_count; i++) {
        const SuperXciGroup *g = &job->analysis_copy.groups[i];
        if (!g->has_base || g->blocked_no_base || g->entry_count == 0) continue;

        built_idx++;
        bool cancelled = false;
        if (!build_single_super_xci(job, g, built_idx, total_valid,
                                    games_dir, disp_dir, vol->mount_root,
                                    dest_is_fat32, dest, zst, io_buf, &tr, &cancelled)) {
            free(io_buf);
            nx_zstd_stream_free(zst);
            if (cancelled) {
                LOG_WARN("[SUPERXCI] Batch cancelled by user; partial file deleted.");
                mutexLock(&job->lock);
                job->snap.state = XCI_JOB_CANCELLED;
                mutexUnlock(&job->lock);
            }
            return;
        }
    }

    free(io_buf);
    nx_zstd_stream_free(zst);

    storage_notify_xci_catalog_changed(dest);

    u32 del_cnt = 0;
    u64 del_bytes = 0;
    mutexLock(&job->lock);
    collect_deletable_source_stats(&job->analysis_copy, &job->snap, &del_cnt, &del_bytes);
    job->snap.deletable_source_count = del_cnt;
    job->snap.deletable_source_bytes = del_bytes;
    u32 elapsed = (u32)((armGetSystemTick() - start_tick) / tick_freq);
    job->snap.elapsed_seconds = elapsed;
    job->snap.state           = XCI_JOB_DONE;
    mutexUnlock(&job->lock);

    LOG_INFO("[SUPERXCI] === Batch COMPLETED OK: %u Super XCI file(s) created in %us (deletable sources=%u, %llu B) ===",
             (unsigned)job->snap.output_count, (unsigned)elapsed,
             (unsigned)del_cnt, (unsigned long long)del_bytes);
}

void super_xci_builder_init(SuperXciBuilderJob *job) {
    if (!job) return;
    memset(job, 0, sizeof(*job));
    mutexInit(&job->lock);
    job->inited = true;
}

void super_xci_builder_exit(SuperXciBuilderJob *job) {
    if (!job || !job->inited) return;
    super_xci_builder_request_cancel(job);
    if (job->thread_active) {
        threadWaitForExit(&job->thread);
        threadClose(&job->thread);
        job->thread_active = false;
    }
    pkg_analysis_free(&job->analysis_copy);
    job->inited = false;
}

bool super_xci_builder_start(SuperXciBuilderJob *job,
                             const SuperXciAnalysis *analysis,
                             StorageDest dest) {
    if (!job || !job->inited || !analysis || analysis->valid_group_count == 0) return false;
    super_xci_builder_join_if_finished(job);
    if (job->thread_active) return false;

    if (!pkg_analysis_clone(&job->analysis_copy, analysis)) return false;

    mutexLock(&job->lock);
    memset(&job->snap, 0, sizeof(job->snap));
    job->snap.state             = XCI_JOB_RUNNING;
    job->snap.dest              = dest;
    job->snap.batch_index       = 1;
    job->snap.batch_total       = analysis->valid_group_count;
    job->snap.skipped_no_base   = analysis->blocked_group_count;
    job->snap.batch_bytes_total = analysis->total_required_bytes;
    snprintf(job->snap.dest_label, sizeof(job->snap.dest_label), "%s",
             (dest == STORAGE_DEST_SD) ? "MicroSD" : "USB");
    job->snap.steps[0] = XCI_STEP_ACTIVE;
    mutexUnlock(&job->lock);

    Result rc = threadCreate(&job->thread, super_xci_worker_thread, job, NULL, 0x80000, 0x2C, -2);
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[SUPERXCI] threadCreate", rc);
        sxci_set_error(job, 0, "No se pudo crear el hilo secundario para Super XCI.");
        return false;
    }
    rc = threadStart(&job->thread);
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[SUPERXCI] threadStart", rc);
        threadClose(&job->thread);
        sxci_set_error(job, 0, "No se pudo iniciar el hilo de construccion Super XCI.");
        return false;
    }

    job->thread_active = true;
    return true;
}

void super_xci_builder_request_cancel(SuperXciBuilderJob *job) {
    if (!job || !job->inited) return;
    mutexLock(&job->lock);
    if (job->snap.state == XCI_JOB_RUNNING) {
        job->snap.cancel_requested = true;
    }
    mutexUnlock(&job->lock);
}

void super_xci_builder_get_snapshot(SuperXciBuilderJob *job, SuperXciJobSnapshot *out) {
    if (!job || !job->inited || !out) return;
    mutexLock(&job->lock);
    *out = job->snap;
    mutexUnlock(&job->lock);
}

void super_xci_builder_join_if_finished(SuperXciBuilderJob *job) {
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

bool super_xci_builder_delete_converted_sources(SuperXciBuilderJob *job,
                                                u32 *out_deleted_count,
                                                u32 *out_failed_count,
                                                u64 *out_freed_bytes) {
    if (out_deleted_count) *out_deleted_count = 0;
    if (out_failed_count)  *out_failed_count  = 0;
    if (out_freed_bytes)   *out_freed_bytes   = 0;
    if (!job || !job->inited || job->thread_active) return false;

    const char *seen[BROWSER_MAX_SELECTED];
    u32 seen_cnt    = 0;
    u32 deleted_cnt = 0;
    u32 failed_cnt  = 0;
    u64 freed_bytes = 0;
    bool touched_sd  = false;
    bool touched_usb = false;

    LOG_INFO("[SUPERXCI] User confirmed deletion of converted source files...");

    for (u32 gi = 0; gi < job->analysis_copy.group_count; gi++) {
        const SuperXciGroup *g = &job->analysis_copy.groups[gi];
        if (!g->has_base || g->blocked_no_base || g->entry_count == 0) continue;

        for (u32 si = 0; si < g->source_file_ref_count; si++) {
            const SuperXciSourceFileRef *sf = &g->source_files[si];
            if (!sf->full_path[0]) continue;

            if (path_matches_any_output(&job->snap, sf->full_path)) {
                LOG_WARN("[SUPERXCI] Skipping deletion of source matching new output: %s", sf->full_path);
                continue;
            }

            bool dup = false;
            for (u32 k = 0; k < seen_cnt; k++) {
                if (strcasecmp(seen[k], sf->full_path) == 0) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            if (seen_cnt < BROWSER_MAX_SELECTED) seen[seen_cnt++] = sf->full_path;

            struct stat st;
            u64 fsz = sf->size_bytes;
            if (stat(sf->full_path, &st) == 0 && st.st_size > 0) {
                fsz = (u64)st.st_size;
            }

            if (remove(sf->full_path) == 0) {
                deleted_cnt++;
                freed_bytes += fsz;
                if (strncasecmp(sf->full_path, "sdmc:", 5) == 0 ||
                    strncasecmp(sf->full_path, "sdraw:", 6) == 0) {
                    touched_sd = true;
                } else {
                    touched_usb = true;
                }
                LOG_INFO("[SUPERXCI] Deleted source file: \"%s\" (%llu bytes)",
                         sf->full_path, (unsigned long long)fsz);
            } else {
                failed_cnt++;
                LOG_ERRNO("[SUPERXCI] Failed to delete source file", errno);
                LOG_ERROR("[SUPERXCI]   Path: \"%s\"", sf->full_path);
            }
        }
    }

    if (touched_usb) storage_notify_xci_catalog_changed(STORAGE_DEST_USB);
    if (touched_sd)  storage_notify_xci_catalog_changed(STORAGE_DEST_SD);

    mutexLock(&job->lock);
    job->snap.deletable_source_count = 0;
    job->snap.deletable_source_bytes = 0;
    mutexUnlock(&job->lock);

    LOG_INFO("[SUPERXCI] Source cleanup summary: deleted=%u failed=%u freed=%llu B",
             (unsigned)deleted_cnt, (unsigned)failed_cnt, (unsigned long long)freed_bytes);

    if (out_deleted_count) *out_deleted_count = deleted_cnt;
    if (out_failed_count)  *out_failed_count  = failed_cnt;
    if (out_freed_bytes)   *out_freed_bytes   = freed_bytes;
    return (deleted_cnt > 0);
}
