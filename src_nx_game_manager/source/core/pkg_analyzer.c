#include "pkg_analyzer.h"
#include "logger.h"
#include "storage.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define PFS0_MAGIC_U32       0x30534650u /* "PFS0" */
#define HFS0_MAGIC_U32       0x30534648u /* "HFS0" */
#define XCI_MAGIC_U32        0x44414548u /* "HEAD" */

#define PROBE_CACHE_DIR      "sdmc:/atmosphere/vgc_cache"
#define PROBE_SD_PATH        "sdmc:/atmosphere/vgc_cache/_nxconv_probe.nca"
#define PROBE_FSP_PATH       "@Sdcard:/atmosphere/vgc_cache/_nxconv_probe.nca"

#define XCI_HEADER_RESERVE   0x10000ULL

#pragma pack(push, 1)
typedef struct {
    u32 magic;
    u32 num_files;
    u32 string_table_size;
    u32 reserved;
} Pfs0Header;

typedef struct {
    u64 data_offset;
    u64 data_size;
    u32 string_offset;
    u32 reserved;
} Pfs0Entry;

typedef struct {
    u32 magic;
    u32 num_files;
    u32 string_table_size;
    u32 reserved;
} Hfs0Header;

typedef struct {
    u64 data_offset;
    u64 data_size;
    u32 string_offset;
    u32 hashed_size;
    u64 reserved;
    u8  sha256[32];
} Hfs0Entry;

typedef struct {
    u64 offset;
    u64 size;
    u64 crypto_type;
    u64 padding;
    u8  crypto_key[16];
    u8  crypto_counter[16];
} NczSectionRaw;

typedef struct {
    char magic[8];           /* "NCZBLOCK" */
    u8   version;
    u8   type;
    u8   unused;
    u8   block_size_exp;
    u32  num_blocks;
    u64  decompressed_size;
} NczBlockHeaderRaw;
#pragma pack(pop)

typedef struct {
    char name[96];
    u64  abs_offset;
    u64  raw_size;
    u64  uncompressed_size;
    bool is_ncz;
    bool is_nca_like;
    bool is_cnmt_nca;
    bool is_cnmt_xml;
    bool is_tik;
    bool is_cert;
    bool is_delta_fragment;
    u8   content_type; /* 0..6 from CNMT, or 0xFF */
} RawPkgItem;

typedef struct {
    u64            title_id;
    u64            base_title_id;
    u32            version;
    PkgContentRole role;
    u8             content_ids[64][16];
    u64            content_sizes[64];
    u8             content_types[64];
    u32            content_count;
} ParsedCnmtInfo;

static u64 align_up_512(u64 v) {
    return (v + 0x1FFULL) & ~0x1FFULL;
}

static bool ends_with_ci(const char *s, const char *suf) {
    if (!s || !suf) return false;
    size_t sl = strlen(s), fl = strlen(suf);
    if (sl < fl) return false;
    return (strcasecmp(s + sl - fl, suf) == 0);
}

static void add_warning(SuperXciAnalysis *an, const char *fmt, ...) {
    if (!an || !fmt) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    LOG_WARN("[ANALYZER] %s", buf);
    if (an->warning_count < PKG_MAX_WARNINGS) {
        snprintf(an->warnings[an->warning_count++], sizeof(an->warnings[0]), "%s", buf);
    }
}

static bool parse_hex_u64(const char *hex16, u64 *out) {
    if (!hex16 || !out) return false;
    u64 v = 0;
    for (int i = 0; i < 16; i++) {
        char c = hex16[i];
        u64 nib = 0;
        if (c >= '0' && c <= '9')      nib = (u64)(c - '0');
        else if (c >= 'a' && c <= 'f') nib = (u64)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') nib = (u64)(c - 'A' + 10);
        else return false;
        v = (v << 4) | nib;
    }
    *out = v;
    return true;
}

static bool parse_hex16_bytes(const char *hex32, u8 out[16]) {
    if (!hex32 || !out) return false;
    for (int i = 0; i < 16; i++) {
        u8 hi = 0, lo = 0;
        char c0 = hex32[i * 2 + 0];
        char c1 = hex32[i * 2 + 1];
        if (c0 >= '0' && c0 <= '9') hi = (u8)(c0 - '0');
        else if (c0 >= 'a' && c0 <= 'f') hi = (u8)(c0 - 'a' + 10);
        else if (c0 >= 'A' && c0 <= 'F') hi = (u8)(c0 - 'A' + 10);
        else return false;

        if (c1 >= '0' && c1 <= '9') lo = (u8)(c1 - '0');
        else if (c1 >= 'a' && c1 <= 'f') lo = (u8)(c1 - 'a' + 10);
        else if (c1 >= 'A' && c1 <= 'F') lo = (u8)(c1 - 'A' + 10);
        else return false;

        out[i] = (u8)((hi << 4) | lo);
    }
    return true;
}

static void classify_title_id_bitmask(u64 tid, PkgContentRole *out_role, u64 *out_base_tid) {
    u64 low12 = tid & 0xFFFULL;
    if (low12 == 0x000ULL) {
        *out_role     = PKG_ROLE_BASE;
        *out_base_tid = tid;
    } else if (low12 == 0x800ULL) {
        *out_role     = PKG_ROLE_UPDATE;
        *out_base_tid = tid - 0x800ULL;
    } else {
        *out_role     = PKG_ROLE_DLC;
        *out_base_tid = tid & ~0x1FFFULL;
    }
}

/* Extracts exact uncompressed NCA size from NCZSECTN (and NCZBLOCK if present) at offset +0x4000 */
static bool probe_ncz_uncompressed_size(FILE *fp, u64 entry_abs_off, u64 entry_raw_size, u64 *out_uncomp) {
    if (!fp || entry_raw_size <= 0x4010ULL) return false;
    if (fseeko(fp, (off_t)(entry_abs_off + 0x4000ULL), SEEK_SET) != 0) return false;

    u8 hdr[16];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) return false;
    if (memcmp(hdr, "NCZSECTN", 8) != 0) return false;

    u64 sec_count = 0;
    memcpy(&sec_count, hdr + 8, sizeof(u64));
    if (sec_count == 0 || sec_count > 65536ULL) return false;

    u64 max_end = 0x4000ULL;
    NczSectionRaw sec;
    for (u64 i = 0; i < sec_count; i++) {
        if (fread(&sec, 1, sizeof(sec), fp) != sizeof(sec)) return false;
        if (sec.offset + sec.size > max_end) {
            max_end = sec.offset + sec.size;
        }
    }

    /* Check optional NCZBLOCK header immediately following sections */
    NczBlockHeaderRaw bh;
    if (fread(&bh, 1, sizeof(bh), fp) == sizeof(bh) && memcmp(bh.magic, "NCZBLOCK", 8) == 0) {
        if (0x4000ULL + bh.decompressed_size > max_end) {
            max_end = 0x4000ULL + bh.decompressed_size;
        }
    }

    if (out_uncomp) *out_uncomp = max_end;
    return (max_end >= 0x4000ULL);
}

/* Parses PFS0 (.nsp/.nsz) or XCI/HFS0 (.xci/.xcz) internal entries */
static bool parse_package_container(FILE *fp, u64 file_size, RawPkgItem **out_items, u32 *out_count) {
    *out_items = NULL;
    *out_count = 0;
    if (!fp || file_size < 0x200) return false;

    u8 head[0x200];
    if (fseeko(fp, 0, SEEK_SET) != 0 || fread(head, 1, sizeof(head), fp) != sizeof(head)) {
        return false;
    }

    u32 magic0 = 0, magic100 = 0;
    memcpy(&magic0,   head + 0x000, 4);
    memcpy(&magic100, head + 0x100, 4);

    if (magic0 == PFS0_MAGIC_U32) {
        Pfs0Header ph;
        memcpy(&ph, head, sizeof(ph));
        if (ph.num_files == 0 || ph.num_files > 4096 || ph.string_table_size > 2U * 1024U * 1024U) {
            return false;
        }

        size_t ent_bytes = (size_t)ph.num_files * sizeof(Pfs0Entry);
        Pfs0Entry *ents = (Pfs0Entry *)malloc(ent_bytes);
        char      *strs = (char *)calloc(1, (size_t)ph.string_table_size + 1);
        if (!ents || !strs) {
            free(ents); free(strs);
            return false;
        }

        bool rd_ok = (fseeko(fp, sizeof(Pfs0Header), SEEK_SET) == 0 &&
                      fread(ents, 1, ent_bytes, fp) == ent_bytes &&
                      fread(strs, 1, ph.string_table_size, fp) == ph.string_table_size);
        if (!rd_ok) {
            free(ents); free(strs);
            return false;
        }

        u64 data_base = (u64)sizeof(Pfs0Header) + (u64)ent_bytes + (u64)ph.string_table_size;
        RawPkgItem *items = (RawPkgItem *)calloc(ph.num_files, sizeof(RawPkgItem));
        if (!items) {
            free(ents); free(strs);
            return false;
        }

        u32 cnt = 0;
        for (u32 i = 0; i < ph.num_files; i++) {
            if (ents[i].string_offset >= ph.string_table_size) continue;
            const char *name = strs + ents[i].string_offset;
            if (!name[0]) continue;
            u64 aoff = data_base + ents[i].data_offset;
            if (aoff > file_size || ents[i].data_size > file_size - aoff) continue;

            RawPkgItem *it = &items[cnt++];
            snprintf(it->name, sizeof(it->name), "%s", name);
            it->abs_offset        = aoff;
            it->raw_size          = ents[i].data_size;
            it->uncompressed_size = ents[i].data_size;
            it->content_type      = 0xFF;
            it->is_ncz            = ends_with_ci(name, ".ncz");
            it->is_cnmt_nca       = ends_with_ci(name, ".cnmt.nca");
            it->is_cnmt_xml       = ends_with_ci(name, ".cnmt.xml");
            it->is_nca_like       = (ends_with_ci(name, ".nca") || it->is_ncz);
            it->is_tik            = ends_with_ci(name, ".tik");
            it->is_cert           = ends_with_ci(name, ".cert");
        }

        free(ents);
        free(strs);
        *out_items = items;
        *out_count = cnt;
        return (cnt > 0);
    }

    if (magic100 == XCI_MAGIC_U32) {
        u64 root_off = 0, root_sz = 0;
        memcpy(&root_off, head + 0x130, 8);
        memcpy(&root_sz,  head + 0x138, 8);
        if (root_off == 0 || root_off + sizeof(Hfs0Header) > file_size) return false;

        Hfs0Header rh;
        if (fseeko(fp, (off_t)root_off, SEEK_SET) != 0 || fread(&rh, 1, sizeof(rh), fp) != sizeof(rh) ||
            rh.magic != HFS0_MAGIC_U32 || rh.num_files == 0 || rh.num_files > 64 ||
            rh.string_table_size > 65536u) {
            return false;
        }

        size_t rent_bytes = (size_t)rh.num_files * sizeof(Hfs0Entry);
        Hfs0Entry *rents = (Hfs0Entry *)malloc(rent_bytes);
        char      *rstrs = (char *)calloc(1, (size_t)rh.string_table_size + 1);
        if (!rents || !rstrs) {
            free(rents); free(rstrs);
            return false;
        }
        bool rd_ok = (fread(rents, 1, rent_bytes, fp) == rent_bytes &&
                      fread(rstrs, 1, rh.string_table_size, fp) == rh.string_table_size);
        if (!rd_ok) {
            free(rents); free(rstrs);
            return false;
        }

        u64 rdata_base = root_off + sizeof(Hfs0Header) + rent_bytes + rh.string_table_size;
        u64 sec_off = 0;
        bool found_sec = false;
        for (u32 i = 0; i < rh.num_files; i++) {
            if (rents[i].string_offset >= rh.string_table_size) continue;
            if (strcasecmp(rstrs + rents[i].string_offset, "secure") == 0) {
                sec_off   = rdata_base + rents[i].data_offset;
                found_sec = true;
                break;
            }
        }
        free(rents);
        free(rstrs);
        if (!found_sec || sec_off + sizeof(Hfs0Header) > file_size) return false;

        Hfs0Header sh;
        if (fseeko(fp, (off_t)sec_off, SEEK_SET) != 0 || fread(&sh, 1, sizeof(sh), fp) != sizeof(sh) ||
            sh.magic != HFS0_MAGIC_U32 || sh.num_files == 0 || sh.num_files > 4096 ||
            sh.string_table_size > 2U * 1024U * 1024U) {
            return false;
        }

        size_t sent_bytes = (size_t)sh.num_files * sizeof(Hfs0Entry);
        Hfs0Entry *sents = (Hfs0Entry *)malloc(sent_bytes);
        char      *sstrs = (char *)calloc(1, (size_t)sh.string_table_size + 1);
        if (!sents || !sstrs) {
            free(sents); free(sstrs);
            return false;
        }
        rd_ok = (fread(sents, 1, sent_bytes, fp) == sent_bytes &&
                 fread(sstrs, 1, sh.string_table_size, fp) == sh.string_table_size);
        if (!rd_ok) {
            free(sents); free(sstrs);
            return false;
        }

        u64 sdata_base = sec_off + sizeof(Hfs0Header) + sent_bytes + sh.string_table_size;
        RawPkgItem *items = (RawPkgItem *)calloc(sh.num_files, sizeof(RawPkgItem));
        if (!items) {
            free(sents); free(sstrs);
            return false;
        }

        u32 cnt = 0;
        for (u32 i = 0; i < sh.num_files; i++) {
            if (sents[i].string_offset >= sh.string_table_size) continue;
            const char *name = sstrs + sents[i].string_offset;
            if (!name[0]) continue;
            u64 aoff = sdata_base + sents[i].data_offset;
            if (aoff > file_size || sents[i].data_size > file_size - aoff) continue;

            RawPkgItem *it = &items[cnt++];
            snprintf(it->name, sizeof(it->name), "%s", name);
            it->abs_offset        = aoff;
            it->raw_size          = sents[i].data_size;
            it->uncompressed_size = sents[i].data_size;
            it->content_type      = 0xFF;
            it->is_ncz            = ends_with_ci(name, ".ncz");
            it->is_cnmt_nca       = ends_with_ci(name, ".cnmt.nca");
            it->is_cnmt_xml       = ends_with_ci(name, ".cnmt.xml");
            it->is_nca_like       = (ends_with_ci(name, ".nca") || it->is_ncz);
            it->is_tik            = ends_with_ci(name, ".tik");
            it->is_cert           = ends_with_ci(name, ".cert");
        }

        free(sents);
        free(sstrs);
        *out_items = items;
        *out_count = cnt;
        return (cnt > 0);
    }

    return false;
}

/* Extracts a small NCA from fp[abs_off..abs_off+size) to PROBE_SD_PATH */
static bool extract_probe_nca_to_sd(FILE *fp, u64 abs_off, u64 size) {
    if (!fp || size < 0x400 || size > 32ULL * 1024ULL * 1024ULL) return false;

    mkdir("sdmc:/atmosphere", 0777);
    mkdir(PROBE_CACHE_DIR, 0777);

    FILE *out = fopen(PROBE_SD_PATH, "wb");
    if (!out) return false;

    u8 *buf = (u8 *)malloc(0x20000);
    if (!buf) {
        fclose(out);
        remove(PROBE_SD_PATH);
        return false;
    }

    bool ok = (fseeko(fp, (off_t)abs_off, SEEK_SET) == 0);
    u64 rem = size;
    while (ok && rem > 0) {
        size_t chunk = (rem > 0x20000) ? 0x20000 : (size_t)rem;
        if (fread(buf, 1, chunk, fp) != chunk || fwrite(buf, 1, chunk, out) != chunk) {
            ok = false;
            break;
        }
        rem -= chunk;
    }

    fflush(out);
    fclose(out);
    free(buf);

    if (!ok) {
        remove(PROBE_SD_PATH);
    }
    return ok;
}

/* Reads binary .cnmt inside a mounted ContentMeta NCA via hardware fs.mitm */
static bool probe_cnmt_nca_native(FILE *fp, const RawPkgItem *cnmt_item, ParsedCnmtInfo *out) {
    memset(out, 0, sizeof(*out));
    if (!extract_probe_nca_to_sd(fp, cnmt_item->abs_offset, cnmt_item->raw_size)) {
        return false;
    }

    char fsp_path[FS_MAX_PATH];
    memset(fsp_path, 0, sizeof(fsp_path));
    snprintf(fsp_path, sizeof(fsp_path), "%s", PROBE_FSP_PATH);

    FsFileSystem meta_fs;
    memset(&meta_fs, 0, sizeof(meta_fs));
    Result rc = fsOpenFileSystemWithId(&meta_fs, 0, FsFileSystemType_ContentMeta,
                                       fsp_path, FsContentAttributes_None);
    bool parsed = false;

    if (R_SUCCEEDED(rc)) {
        char root_dir[FS_MAX_PATH];
        memset(root_dir, 0, sizeof(root_dir));
        snprintf(root_dir, sizeof(root_dir), "/");

        FsDir dir;
        if (R_SUCCEEDED(fsFsOpenDirectory(&meta_fs, root_dir, FsDirOpenMode_ReadFiles, &dir))) {
            FsDirectoryEntry ents[16];
            s64 nread = 0;
            if (R_SUCCEEDED(fsDirRead(&dir, &nread, 16, ents)) && nread > 0) {
                for (s64 i = 0; i < nread; i++) {
                    if (!ends_with_ci(ents[i].name, ".cnmt")) continue;

                    char cnmt_path[FS_MAX_PATH];
                    memset(cnmt_path, 0, sizeof(cnmt_path));
                    snprintf(cnmt_path, sizeof(cnmt_path), "/%.760s", ents[i].name);

                    FsFile cf;
                    if (R_SUCCEEDED(fsFsOpenFile(&meta_fs, cnmt_path, FsOpenMode_Read, &cf))) {
                        s64 csz = 0;
                        if (R_SUCCEEDED(fsFileGetSize(&cf, &csz)) && csz >= 0x20 && csz <= 0x20000) {
                            u8 *cbuf = (u8 *)malloc((size_t)csz);
                            if (cbuf) {
                                u64 got = 0;
                                if (R_SUCCEEDED(fsFileRead(&cf, 0, cbuf, (size_t)csz, FsReadOption_None, &got)) &&
                                    got >= 0x20) {
                                    u64 tid = 0;
                                    u32 ver = 0;
                                    u8  mtype = cbuf[0x0C];
                                    u16 ext_sz = 0, cnt_cnt = 0;
                                    memcpy(&tid,     cbuf + 0x00, 8);
                                    memcpy(&ver,     cbuf + 0x08, 4);
                                    memcpy(&ext_sz,  cbuf + 0x0E, 2);
                                    memcpy(&cnt_cnt, cbuf + 0x10, 2);

                                    out->title_id = tid;
                                    out->version  = ver;

                                    if (mtype == 0x80) {
                                        out->role          = PKG_ROLE_BASE;
                                        out->base_title_id = tid & ~0xFFFULL;
                                    } else if (mtype == 0x81) {
                                        out->role = PKG_ROLE_UPDATE;
                                        u64 ext_app_id = 0;
                                        if (ext_sz >= 8 && got >= 0x28) {
                                            memcpy(&ext_app_id, cbuf + 0x20, 8);
                                        }
                                        out->base_title_id = (ext_app_id != 0) ? (ext_app_id & ~0xFFFULL)
                                                                               : (tid & ~0xFFFULL);
                                    } else if (mtype == 0x82 || mtype == 0x83) {
                                        out->role = PKG_ROLE_DLC;
                                        u64 ext_app_id = 0;
                                        if (ext_sz >= 8 && got >= 0x28) {
                                            memcpy(&ext_app_id, cbuf + 0x20, 8);
                                        }
                                        out->base_title_id = (ext_app_id != 0) ? (ext_app_id & ~0xFFFULL)
                                                                               : (tid & ~0x1FFFULL);
                                    } else {
                                        classify_title_id_bitmask(tid, &out->role, &out->base_title_id);
                                    }

                                    /* Parse NcmPackagedContentInfo array (0x38 bytes each) */
                                    size_t rec_off = 0x20u + (size_t)ext_sz;
                                    u32 cidx = 0;
                                    for (u32 c = 0; c < cnt_cnt && cidx < 64 && rec_off + 0x38u <= got; c++) {
                                        const u8 *rec = cbuf + rec_off;
                                        memcpy(out->content_ids[cidx], rec + 0x20, 16);
                                        u64 c_size = 0;
                                        for (int b = 0; b < 6; b++) {
                                            c_size |= ((u64)rec[0x30 + b]) << (b * 8);
                                        }
                                        out->content_sizes[cidx] = c_size;
                                        out->content_types[cidx] = rec[0x36];
                                        cidx++;
                                        rec_off += 0x38u;
                                    }
                                    out->content_count = cidx;
                                    parsed = (out->title_id != 0);
                                }
                                free(cbuf);
                            }
                        }
                        fsFileClose(&cf);
                    }
                    if (parsed) break;
                }
            }
            fsDirClose(&dir);
        }
        fsFsClose(&meta_fs);
    } else {
        /* Fallback: fsGetProgramId on the probed CNMT NCA */
        u64 pid = 0;
        if (R_SUCCEEDED(fsGetProgramId(&pid, fsp_path, FsContentAttributes_None)) && pid != 0) {
            out->title_id = pid;
            classify_title_id_bitmask(pid, &out->role, &out->base_title_id);
            parsed = true;
        }
    }

    remove(PROBE_SD_PATH);
    return parsed;
}

/* Fallback XML parser for *.cnmt.xml inside NSP/NSZ */
static bool parse_cnmt_xml_fallback(FILE *fp, const RawPkgItem *xml_item, ParsedCnmtInfo *out) {
    memset(out, 0, sizeof(*out));
    if (!fp || xml_item->raw_size == 0 || xml_item->raw_size > 128U * 1024U) return false;

    char *xml = (char *)calloc(1, (size_t)xml_item->raw_size + 1);
    if (!xml) return false;
    if (fseeko(fp, (off_t)xml_item->abs_offset, SEEK_SET) != 0 ||
        fread(xml, 1, (size_t)xml_item->raw_size, fp) != (size_t)xml_item->raw_size) {
        free(xml);
        return false;
    }

    bool got_tid = false;
    const char *p_id = strstr(xml, "<Id>");
    if (p_id) {
        p_id += 4;
        if (p_id[0] == '0' && (p_id[1] == 'x' || p_id[1] == 'X')) p_id += 2;
        if (parse_hex_u64(p_id, &out->title_id) && out->title_id != 0) {
            got_tid = true;
        }
    }

    const char *p_ver = strstr(xml, "<Version>");
    if (p_ver) {
        out->version = (u32)strtoul(p_ver + 9, NULL, 10);
    }

    if (got_tid) {
        const char *p_type = strstr(xml, "<Type>");
        if (p_type && strncasecmp(p_type + 6, "Application", 11) == 0) {
            out->role          = PKG_ROLE_BASE;
            out->base_title_id = out->title_id & ~0xFFFULL;
        } else if (p_type && strncasecmp(p_type + 6, "Patch", 5) == 0) {
            out->role          = PKG_ROLE_UPDATE;
            out->base_title_id = out->title_id & ~0xFFFULL;
        } else if (p_type && strncasecmp(p_type + 6, "AddOnContent", 12) == 0) {
            out->role          = PKG_ROLE_DLC;
            out->base_title_id = out->title_id & ~0x1FFFULL;
        } else {
            classify_title_id_bitmask(out->title_id, &out->role, &out->base_title_id);
        }
    }

    free(xml);
    return got_tid;
}

/* Extracts real game name & display version from Control NCA via hardware fs.mitm */
static bool probe_control_nca_name(FILE *fp, const RawPkgItem *ctrl_item,
                                   char *out_name, size_t name_sz,
                                   char *out_ver, size_t ver_sz) {
    if (!ctrl_item || ctrl_item->is_ncz || ctrl_item->raw_size > 32ULL * 1024ULL * 1024ULL) {
        return false;
    }
    if (!extract_probe_nca_to_sd(fp, ctrl_item->abs_offset, ctrl_item->raw_size)) {
        return false;
    }

    char fsp_path[FS_MAX_PATH];
    memset(fsp_path, 0, sizeof(fsp_path));
    snprintf(fsp_path, sizeof(fsp_path), "%s", PROBE_FSP_PATH);

    FsFileSystem ctrl_fs;
    memset(&ctrl_fs, 0, sizeof(ctrl_fs));
    Result rc = fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentControl,
                                       fsp_path, FsContentAttributes_None);
    bool got = false;
    if (R_SUCCEEDED(rc)) {
        char nacp_path[FS_MAX_PATH];
        memset(nacp_path, 0, sizeof(nacp_path));
        snprintf(nacp_path, sizeof(nacp_path), "/control.nacp");

        FsFile nf;
        if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, nacp_path, FsOpenMode_Read, &nf))) {
            NacpStruct *nacp = (NacpStruct *)calloc(1, sizeof(NacpStruct));
            if (nacp) {
                u64 rd = 0;
                if (R_SUCCEEDED(fsFileRead(&nf, 0, nacp, sizeof(NacpStruct), FsReadOption_None, &rd)) &&
                    rd == sizeof(NacpStruct)) {
                    char tmp_name[256] = { 0 };
                    char tmp_auth[128] = { 0 };
                    titles_extract_nacp_info(nacp, tmp_name, sizeof(tmp_name), tmp_auth, sizeof(tmp_auth));
                    if (tmp_name[0]) {
                        snprintf(out_name, name_sz, "%s", tmp_name);
                        got = true;
                    }
                    if (out_ver && ver_sz > 0 && nacp->display_version[0]) {
                        const char *dv = nacp->display_version;
                        if (dv[0] == 'v' || dv[0] == 'V') snprintf(out_ver, ver_sz, "v%s", dv + 1);
                        else                              snprintf(out_ver, ver_sz, "v%s", dv);
                    }
                }
                free(nacp);
            }
            fsFileClose(&nf);
        }
        fsFsClose(&ctrl_fs);
    }

    remove(PROBE_SD_PATH);
    return got;
}

/* Extracts a [0100XXXXXXXXXXXX] Title ID from a filename if present */
static bool extract_tid_from_filename(const char *filename, u64 *out_tid) {
    if (!filename || !out_tid) return false;
    for (const char *p = filename; *p; p++) {
        if ((p[0] == '0' && p[1] == '1' && p[2] == '0') && strlen(p) >= 16) {
            /* Ensure boundary before and after */
            bool left_ok  = (p == filename) || !isxdigit((unsigned char)p[-1]);
            bool right_ok = (p[16] == '\0') || !isxdigit((unsigned char)p[16]);
            if (left_ok && right_ok) {
                u64 tid = 0;
                if (parse_hex_u64(p, &tid) && tid >= 0x0100000000010000ULL) {
                    *out_tid = tid;
                    return true;
                }
            }
        }
    }
    return false;
}

/* Cleans a filename stem to use as fallback display title when Control NCA wasn't readable */
static void derive_clean_name_from_filename(const char *filename, char *out, size_t out_sz) {
    if (!filename || !out || out_sz == 0) return;
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", filename);

    /* Strip extension */
    char *dot = strrchr(tmp, '.');
    if (dot) *dot = '\0';

    /* Strip first bracketed tag like "[0100...]" or "(USA)" if there is text before it */
    char *brk = strchr(tmp, '[');
    if (brk && (brk - tmp) >= 3) *brk = '\0';

    /* Replace underscores with spaces and trim */
    for (char *p = tmp; *p; p++) {
        if (*p == '_') *p = ' ';
    }
    size_t len = strlen(tmp);
    while (len > 0 && (tmp[len - 1] == ' ' || tmp[len - 1] == '-' || tmp[len - 1] == '.')) {
        tmp[--len] = '\0';
    }
    const char *start = tmp;
    while (*start == ' ') start++;

    if (start[0]) snprintf(out, out_sz, "%s", start);
    else          out[0] = '\0';
}

static SuperXciGroup *find_or_create_group(SuperXciAnalysis *an, u64 base_tid) {
    for (u32 i = 0; i < an->group_count; i++) {
        if (an->groups[i].base_title_id == base_tid) {
            return &an->groups[i];
        }
    }
    if (an->group_count >= PKG_MAX_GROUPS) return NULL;
    SuperXciGroup *g = &an->groups[an->group_count++];
    memset(g, 0, sizeof(*g));
    g->base_title_id = base_tid;
    return g;
}

static void group_add_dlc_id(SuperXciGroup *g, u64 dlc_tid) {
    for (u32 i = 0; i < g->dlc_count; i++) {
        if (g->dlc_ids[i] == dlc_tid) return;
    }
    if (g->dlc_count < 64) {
        g->dlc_ids[g->dlc_count++] = dlc_tid;
    }
}

static bool group_add_source_entry(SuperXciGroup *g, const SuperXciSourceEntry *ent) {
    /* Deduplicate by output_name (case-insensitive) */
    for (u32 i = 0; i < g->entry_count; i++) {
        if (strcasecmp(g->entries[i].output_name, ent->output_name) == 0) {
            /* If replacing an older Update entry with a newer Update version, overwrite */
            if (ent->owner_role == PKG_ROLE_UPDATE &&
                g->entries[i].owner_role == PKG_ROLE_UPDATE &&
                ent->owner_version > g->entries[i].owner_version) {
                g->entries[i] = *ent;
            }
            return true;
        }
    }
    if (g->entry_count >= PKG_MAX_SOURCE_ENTRIES) return false;
    if (g->entry_count >= g->entry_cap) {
        u32 ncap = (g->entry_cap == 0) ? 32 : (g->entry_cap * 2);
        if (ncap > PKG_MAX_SOURCE_ENTRIES) ncap = PKG_MAX_SOURCE_ENTRIES;
        SuperXciSourceEntry *nb = (SuperXciSourceEntry *)realloc(g->entries, ncap * sizeof(SuperXciSourceEntry));
        if (!nb) return false;
        g->entries   = nb;
        g->entry_cap = ncap;
    }
    g->entries[g->entry_count++] = *ent;
    return true;
}

static void prune_superseded_updates(SuperXciGroup *g) {
    if (!g || !g->has_update || g->entry_count == 0) return;
    u32 w = 0;
    for (u32 i = 0; i < g->entry_count; i++) {
        if (g->entries[i].owner_role == PKG_ROLE_UPDATE &&
            g->entries[i].owner_version < g->update_version) {
            continue;
        }
        g->entries[w++] = g->entries[i];
    }
    g->entry_count = w;
}

static bool group_add_source_file_ref(SuperXciGroup *g, const char *full_path, u64 size_bytes) {
    if (!g || !full_path || !full_path[0]) return false;
    for (u32 i = 0; i < g->source_file_ref_count; i++) {
        if (strcasecmp(g->source_files[i].full_path, full_path) == 0) {
            return true;
        }
    }
    if (g->source_file_ref_count >= g->source_file_ref_cap) {
        u32 ncap = (g->source_file_ref_cap == 0) ? 8 : (g->source_file_ref_cap * 2);
        SuperXciSourceFileRef *nb = (SuperXciSourceFileRef *)realloc(
            g->source_files, ncap * sizeof(SuperXciSourceFileRef));
        if (!nb) return false;
        g->source_files        = nb;
        g->source_file_ref_cap = ncap;
    }
    SuperXciSourceFileRef *ref = &g->source_files[g->source_file_ref_count++];
    memset(ref, 0, sizeof(*ref));
    snprintf(ref->full_path, sizeof(ref->full_path), "%s", full_path);
    ref->size_bytes = size_bytes;
    return true;
}

void pkg_analysis_free(SuperXciAnalysis *an) {
    if (!an) return;
    for (u32 i = 0; i < an->group_count; i++) {
        free(an->groups[i].entries);
        an->groups[i].entries = NULL;
        free(an->groups[i].source_files);
        an->groups[i].source_files = NULL;
    }
    memset(an, 0, sizeof(*an));
}

bool pkg_analysis_clone(SuperXciAnalysis *dst, const SuperXciAnalysis *src) {
    if (!dst || !src) return false;
    pkg_analysis_free(dst);
    *dst = *src;
    for (u32 i = 0; i < dst->group_count; i++) {
        dst->groups[i].entries             = NULL;
        dst->groups[i].entry_cap           = 0;
        dst->groups[i].source_files        = NULL;
        dst->groups[i].source_file_ref_cap = 0;
    }
    for (u32 i = 0; i < dst->group_count; i++) {
        u32 cnt = src->groups[i].entry_count;
        if (cnt > 0 && src->groups[i].entries) {
            dst->groups[i].entries = (SuperXciSourceEntry *)malloc(cnt * sizeof(SuperXciSourceEntry));
            if (!dst->groups[i].entries) {
                pkg_analysis_free(dst);
                return false;
            }
            memcpy(dst->groups[i].entries, src->groups[i].entries, cnt * sizeof(SuperXciSourceEntry));
            dst->groups[i].entry_cap = cnt;
        }
        u32 scnt = src->groups[i].source_file_ref_count;
        if (scnt > 0 && src->groups[i].source_files) {
            dst->groups[i].source_files = (SuperXciSourceFileRef *)malloc(scnt * sizeof(SuperXciSourceFileRef));
            if (!dst->groups[i].source_files) {
                pkg_analysis_free(dst);
                return false;
            }
            memcpy(dst->groups[i].source_files, src->groups[i].source_files, scnt * sizeof(SuperXciSourceFileRef));
            dst->groups[i].source_file_ref_cap = scnt;
        }
    }
    return true;
}

static int compare_groups(const void *a, const void *b) {
    const SuperXciGroup *ga = (const SuperXciGroup *)a;
    const SuperXciGroup *gb = (const SuperXciGroup *)b;
    /* Show valid groups first, then blocked groups */
    if (ga->blocked_no_base != gb->blocked_no_base) {
        return ga->blocked_no_base ? 1 : -1;
    }
    return strcasecmp(ga->game_name, gb->game_name);
}

bool pkg_analyze_selection(const FileSelectionList *sel,
                           const GameCatalog *installed_catalog,
                           SuperXciAnalysis *out) {
    if (!sel || !out) return false;
    pkg_analysis_free(out);

    LOG_INFO("[ANALYZER] === Analyzing %u selected file(s) for Super XCI creation ===",
             (unsigned)sel->count);

    for (u32 fi = 0; fi < sel->count; fi++) {
        const SelectedSourceFile *sf = &sel->items[fi];
        LOG_INFO("[ANALYZER] Inspecting [%u/%u]: \"%s\" (%s, %llu bytes)",
                 (unsigned)(fi + 1), (unsigned)sel->count,
                 sf->display_path, file_browser_format_str(sf->format),
                 (unsigned long long)sf->size_bytes);

        FILE *fp = fopen(sf->full_path, "rb");
        if (!fp) {
            LOG_ERRNO("[ANALYZER] fopen source package", errno);
            add_warning(out, "No se pudo abrir el archivo: %s", sf->filename);
            continue;
        }

        struct stat st;
        u64 fsz = sf->size_bytes;
        if (stat(sf->full_path, &st) == 0 && st.st_size > 0) {
            fsz = (u64)st.st_size;
        }

        RawPkgItem *items = NULL;
        u32 item_cnt = 0;
        if (!parse_package_container(fp, fsz, &items, &item_cnt)) {
            add_warning(out, "Contenedor invalido o corrupto: %s", sf->filename);
            fclose(fp);
            continue;
        }

        /* 1. Probe exact uncompressed size for any .ncz entries via NCZSECTN/NCZBLOCK */
        for (u32 k = 0; k < item_cnt; k++) {
            if (items[k].is_ncz) {
                u64 uncomp = 0;
                if (probe_ncz_uncompressed_size(fp, items[k].abs_offset, items[k].raw_size, &uncomp)) {
                    items[k].uncompressed_size = uncomp;
                }
            }
        }

        /* 2. Parse ALL .cnmt.nca (and .cnmt.xml fallback) inside this package (supports Super XCI inputs!) */
        ParsedCnmtInfo cnmts[32];
        u32 cnmt_cnt = 0;

        for (u32 k = 0; k < item_cnt && cnmt_cnt < 32; k++) {
            if (!items[k].is_cnmt_nca) continue;
            ParsedCnmtInfo info;
            if (probe_cnmt_nca_native(fp, &items[k], &info)) {
                cnmts[cnmt_cnt++] = info;
                LOG_INFO("[ANALYZER]   CNMT NCA \"%s\": tid=0x%016llX base=0x%016llX role=%d ver=%u contents=%u",
                         items[k].name,
                         (unsigned long long)info.title_id,
                         (unsigned long long)info.base_title_id,
                         (int)info.role, (unsigned)info.version, (unsigned)info.content_count);

                /* Tag matching NCAs/NCZs with content_type & exact CNMT uncompressed size */
                for (u32 c = 0; c < info.content_count; c++) {
                    char cid_hex[33];
                    titles_hex16_lower(info.content_ids[c], cid_hex);
                    for (u32 m = 0; m < item_cnt; m++) {
                        if (!items[m].is_nca_like) continue;
                        if (strncasecmp(items[m].name, cid_hex, 32) == 0) {
                            items[m].content_type      = info.content_types[c];
                            items[m].is_delta_fragment = (info.content_types[c] == 6);
                            if (info.content_sizes[c] > items[m].uncompressed_size) {
                                items[m].uncompressed_size = info.content_sizes[c];
                            }
                            break;
                        }
                    }
                }
            }
        }

        /* Fallback 2b: .cnmt.xml if no .cnmt.nca could be mounted natively */
        if (cnmt_cnt == 0) {
            for (u32 k = 0; k < item_cnt && cnmt_cnt < 32; k++) {
                if (!items[k].is_cnmt_xml) continue;
                ParsedCnmtInfo info;
                if (parse_cnmt_xml_fallback(fp, &items[k], &info)) {
                    cnmts[cnmt_cnt++] = info;
                    LOG_INFO("[ANALYZER]   CNMT XML \"%s\": tid=0x%016llX base=0x%016llX role=%d ver=%u",
                             items[k].name, (unsigned long long)info.title_id,
                             (unsigned long long)info.base_title_id, (int)info.role, (unsigned)info.version);
                }
            }
        }

        /* Fallback 2c: .tik rights_id filename (<32hex>.tik) */
        if (cnmt_cnt == 0) {
            for (u32 k = 0; k < item_cnt && cnmt_cnt < 32; k++) {
                if (!items[k].is_tik || strlen(items[k].name) < 36) continue;
                u64 tid = 0;
                if (parse_hex_u64(items[k].name, &tid) && tid >= 0x0100000000010000ULL) {
                    ParsedCnmtInfo info;
                    memset(&info, 0, sizeof(info));
                    info.title_id = tid;
                    classify_title_id_bitmask(tid, &info.role, &info.base_title_id);
                    cnmts[cnmt_cnt++] = info;
                    LOG_INFO("[ANALYZER]   Fallback TIK \"%s\": tid=0x%016llX base=0x%016llX role=%d",
                             items[k].name, (unsigned long long)info.title_id,
                             (unsigned long long)info.base_title_id, (int)info.role);
                }
            }
        }

        /* Fallback 2d: [0100XXXXXXXXXXXX] from source filename */
        if (cnmt_cnt == 0) {
            u64 tid = 0;
            if (extract_tid_from_filename(sf->filename, &tid)) {
                ParsedCnmtInfo info;
                memset(&info, 0, sizeof(info));
                info.title_id = tid;
                classify_title_id_bitmask(tid, &info.role, &info.base_title_id);
                cnmts[cnmt_cnt++] = info;
                LOG_INFO("[ANALYZER]   Fallback filename \"%s\": tid=0x%016llX base=0x%016llX role=%d",
                         sf->filename, (unsigned long long)info.title_id,
                         (unsigned long long)info.base_title_id, (int)info.role);
            }
        }

        if (cnmt_cnt == 0) {
            add_warning(out, "No se pudo identificar Title ID / CNMT en: %s", sf->filename);
            free(items);
            fclose(fp);
            continue;
        }

        /* Determine primary base_title_id & role for this package file */
        u64 primary_base_tid = cnmts[0].base_title_id;
        PkgContentRole primary_role = cnmts[0].role;
        u32 primary_ver = cnmts[0].version;
        for (u32 c = 0; c < cnmt_cnt; c++) {
            if (cnmts[c].role == PKG_ROLE_BASE) {
                primary_base_tid = cnmts[c].base_title_id;
                primary_role     = PKG_ROLE_BASE;
                primary_ver      = cnmts[c].version;
                break;
            }
        }

        SuperXciGroup *g = find_or_create_group(out, primary_base_tid);
        if (!g) {
            add_warning(out, "Demasiados juegos distintos seleccionados (max %u).", (unsigned)PKG_MAX_GROUPS);
            free(items);
            fclose(fp);
            continue;
        }
        g->source_file_count++;
        group_add_source_file_ref(g, sf->full_path, fsz);

        /* Apply every CNMT role discovered inside this package (a single .xci/.xcz can already contain Base+Update+DLC!) */
        for (u32 c = 0; c < cnmt_cnt; c++) {
            SuperXciGroup *cg = (cnmts[c].base_title_id == primary_base_tid)
                                ? g : find_or_create_group(out, cnmts[c].base_title_id);
            if (!cg) continue;
            if (cnmts[c].role == PKG_ROLE_BASE) {
                cg->has_base = true;
                if (cnmts[c].version >= cg->base_version) cg->base_version = cnmts[c].version;
            } else if (cnmts[c].role == PKG_ROLE_UPDATE) {
                cg->has_update = true;
                if (cnmts[c].version >= cg->update_version) cg->update_version = cnmts[c].version;
            } else if (cnmts[c].role == PKG_ROLE_DLC) {
                group_add_dlc_id(cg, cnmts[c].title_id);
            }
        }

        /* 3. Probe Control NCA for real game name & display version */
        if (!g->game_name[0] || !g->display_version[0]) {
            for (u32 k = 0; k < item_cnt; k++) {
                if (items[k].content_type == 3 && !items[k].is_ncz) {
                    char nbuf[256] = { 0 }, vbuf[32] = { 0 };
                    if (probe_control_nca_name(fp, &items[k], nbuf, sizeof(nbuf), vbuf, sizeof(vbuf))) {
                        if (nbuf[0] && !g->game_name[0]) {
                            snprintf(g->game_name, sizeof(g->game_name), "%s", nbuf);
                        }
                        if (vbuf[0]) {
                            snprintf(g->display_version, sizeof(g->display_version), "%s", vbuf);
                        }
                        LOG_INFO("[ANALYZER]   Resolved NACP: \"%s\" (%s)",
                                 g->game_name, g->display_version);
                        break;
                    }
                }
            }
        }

        /* Fallback display name from filename if still empty and this is a Base/Update file */
        if (!g->game_name[0] && (primary_role == PKG_ROLE_BASE || primary_role == PKG_ROLE_UPDATE)) {
            char derived[256] = { 0 };
            derive_clean_name_from_filename(sf->filename, derived, sizeof(derived));
            if (derived[0]) {
                snprintf(g->game_name, sizeof(g->game_name), "%s", derived);
            }
        }

        /* 4. Add all usable NCAs/NCZs/TIKs/CERTs from this package into group g */
        for (u32 k = 0; k < item_cnt; k++) {
            const RawPkgItem *it = &items[k];
            if (!it->is_nca_like && !it->is_tik && !it->is_cert) continue;
            if (it->is_delta_fragment) {
                LOG_INFO("[ANALYZER]   Skipping DeltaFragment NCA: %s", it->name);
                continue;
            }

            /* Determine specific owner role/version for multi-CNMT packages */
            PkgContentRole entry_role = primary_role;
            u64            entry_tid  = cnmts[0].title_id;
            u32            entry_ver  = primary_ver;

            if (it->is_nca_like && strlen(it->name) >= 32) {
                u8 cid[16];
                if (parse_hex16_bytes(it->name, cid)) {
                    for (u32 c = 0; c < cnmt_cnt; c++) {
                        for (u32 cc = 0; cc < cnmts[c].content_count; cc++) {
                            if (memcmp(cnmts[c].content_ids[cc], cid, 16) == 0) {
                                entry_role = cnmts[c].role;
                                entry_tid  = cnmts[c].title_id;
                                entry_ver  = cnmts[c].version;
                                break;
                            }
                        }
                    }
                }
            } else if ((it->is_tik || it->is_cert) && strlen(it->name) >= 16) {
                u64 ttid = 0;
                if (parse_hex_u64(it->name, &ttid) && ttid >= 0x0100000000010000ULL) {
                    u64 bt = 0;
                    classify_title_id_bitmask(ttid, &entry_role, &bt);
                    entry_tid = ttid;
                }
            }

            SuperXciSourceEntry se;
            memset(&se, 0, sizeof(se));
            snprintf(se.source_path, sizeof(se.source_path), "%s", sf->full_path);

            /* Rename .ncz -> .nca in output Secure HFS0 */
            if (it->is_ncz) {
                size_t nl = strlen(it->name);
                snprintf(se.output_name, sizeof(se.output_name), "%.*s.nca",
                         (int)(nl >= 4 ? nl - 4 : nl), it->name);
                g->has_ncz_streams = true;
            } else {
                snprintf(se.output_name, sizeof(se.output_name), "%.63s", it->name);
            }

            se.abs_offset        = it->abs_offset;
            se.raw_size          = it->raw_size;
            se.uncompressed_size = it->uncompressed_size;
            se.is_ncz            = it->is_ncz;
            se.is_ticket_or_cert = (it->is_tik || it->is_cert);
            se.is_delta_fragment = it->is_delta_fragment;
            se.nca_content_type  = it->content_type;
            se.owner_role        = entry_role;
            se.owner_title_id    = entry_tid;
            se.owner_version     = entry_ver;

            group_add_source_entry(g, &se);
        }

        free(items);
        fclose(fp);
    }

    /* 5. Finalize each group: resolve fallback names, prune older updates, compute exact XCI size, ENFORCE BASE */
    for (u32 i = 0; i < out->group_count; i++) {
        SuperXciGroup *g = &out->groups[i];

        /* Try installed catalog for clean official title if we don't have one yet */
        if (!g->game_name[0] && installed_catalog) {
            for (u32 k = 0; k < installed_catalog->count; k++) {
                if (installed_catalog->games[k].application_id == g->base_title_id) {
                    snprintf(g->game_name, sizeof(g->game_name), "%s", installed_catalog->games[k].name);
                    break;
                }
            }
        }
        if (!g->game_name[0]) {
            snprintf(g->game_name, sizeof(g->game_name), "%016llX", (unsigned long long)g->base_title_id);
        }

        prune_superseded_updates(g);

        /* Compute exact output XCI size (0x10000 + aligned Secure HFS0 header + aligned payload) */
        size_t strtab_len = 0;
        u64 payload_bytes = 0;
        for (u32 e = 0; e < g->entry_count; e++) {
            strtab_len    += strlen(g->entries[e].output_name) + 1;
            payload_bytes += align_up_512(g->entries[e].uncompressed_size);
        }
        u64 sec_hdr_sz = align_up_512(sizeof(Hfs0Header) + (u64)g->entry_count * sizeof(Hfs0Entry) + (u64)strtab_len);
        g->estimated_xci_bytes = XCI_HEADER_RESERVE + sec_hdr_sz + payload_bytes;

        /* MANDATORY BASE VALIDATION (CRITICAL) */
        if (!g->has_base) {
            g->blocked_no_base = true;
            snprintf(g->block_reason, sizeof(g->block_reason),
                     "Falta archivo Base: %s [%016llX] — No se puede crear un Super XCI sin el juego base",
                     g->game_name, (unsigned long long)g->base_title_id);
            out->blocked_group_count++;
            LOG_WARN("[ANALYZER] BLOCKED GROUP (NO BASE): %s (upd=%d, dlc=%u, entries=%u)",
                     g->block_reason, g->has_update ? 1 : 0, (unsigned)g->dlc_count, (unsigned)g->entry_count);
        } else if (g->entry_count == 0) {
            g->blocked_no_base = true;
            snprintf(g->block_reason, sizeof(g->block_reason),
                     "El juego %s [%016llX] no contiene archivos NCA validos.",
                     g->game_name, (unsigned long long)g->base_title_id);
            out->blocked_group_count++;
            LOG_WARN("[ANALYZER] BLOCKED GROUP (EMPTY): %s", g->block_reason);
        } else {
            g->blocked_no_base = false;
            out->valid_group_count++;
            out->total_required_bytes += g->estimated_xci_bytes;
            LOG_INFO("[ANALYZER] VALID SUPER XCI GROUP: \"%s\" [0x%016llX] BASE=1 UPD=%d(v%u) DLC=%u entries=%u ncz=%d est_xci=%llu B",
                     g->game_name, (unsigned long long)g->base_title_id,
                     g->has_update ? 1 : 0, (unsigned)g->update_version,
                     (unsigned)g->dlc_count, (unsigned)g->entry_count,
                     g->has_ncz_streams ? 1 : 0,
                     (unsigned long long)g->estimated_xci_bytes);
        }
    }

    if (out->group_count > 1) {
        qsort(out->groups, out->group_count, sizeof(SuperXciGroup), compare_groups);
    }

    LOG_INFO("[ANALYZER] === Analysis complete: %u group(s) total, %u valid, %u blocked (no Base), required=%llu B ===",
             (unsigned)out->group_count,
             (unsigned)out->valid_group_count,
             (unsigned)out->blocked_group_count,
             (unsigned long long)out->total_required_bytes);
    return true;
}
