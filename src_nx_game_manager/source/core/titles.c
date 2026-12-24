#include "titles.h"
#include "logger.h"

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <jpeglib.h>
#include <zlib.h>

#define MAX_META_KEYS_PER_SCAN 1024
#define MAX_CONTENT_INFOS_STEP 64
#define XCI_HEADER_OVERHEAD    0x20000ULL /* 64 KB XCI/Root/Update/Normal + up to 64 KB Secure HFS0 + padding */

static bool g_ns_inited            = false;
static bool g_ncm_inited           = false;
static u64  g_host_override_app_id = 0;

static void detect_host_override_app_id(void) {
    g_host_override_app_id = 0;

    AppletType at = appletGetAppletType();
    u64 is_app_flag = 0;
    svcGetInfo(&is_app_flag, InfoType_IsApplication, CUR_PROCESS_HANDLE, 0);

    u64 own_tid = 0;
    Result rc_svc = svcGetInfo(&own_tid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);

    if (R_FAILED(rc_svc) || own_tid == 0) {
        if (R_SUCCEEDED(pminfoInitialize())) {
            u64 my_pid = 0;
            if (R_SUCCEEDED(svcGetProcessId(&my_pid, CUR_PROCESS_HANDLE)) && my_pid != 0) {
                pminfoGetProgramId(&own_tid, my_pid);
            }
            pminfoExit();
        }
    }

    if ((at == AppletType_Application || at == AppletType_SystemApplication || is_app_flag != 0) && own_tid == 0) {
        if (R_SUCCEEDED(pmdmntInitialize())) {
            u64 app_pid = 0;
            if (R_SUCCEEDED(pmdmntGetApplicationProcessId(&app_pid)) && app_pid != 0) {
                pmdmntGetProgramId(&own_tid, app_pid);
            }
            pmdmntExit();
        }
    }

    bool is_title_override = (at == AppletType_Application || is_app_flag != 0);
    if (is_title_override && own_tid != 0 && own_tid != 0x010000000000100DULL) {
        g_host_override_app_id = own_tid & ~0xFFFULL;
    }

    LOG_INFO("[TITLES] Launch context: appletType=%d isApp=%llu ownProgramId=0x%016llX hostOverrideAppId=0x%016llX",
             (int)at,
             (unsigned long long)is_app_flag,
             (unsigned long long)own_tid,
             (unsigned long long)g_host_override_app_id);
}

u64 titles_get_host_override_app_id(void) {
    return g_host_override_app_id;
}

void titles_hex16_lower(const u8 id[16], char out[33]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2 + 0] = hex[(id[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[id[i] & 0x0F];
    }
    out[32] = '\0';
}

const char *titles_location_str(TitleInstallLoc loc) {
    switch (loc) {
        case TITLE_LOC_NAND: return "NAND";
        case TITLE_LOC_BOTH: return "NAND / SD";
        default:             return "SD Card";
    }
}

static bool is_rights_id_nonzero(const FsRightsId *rid) {
    if (!rid) return false;
    for (int i = 0; i < 16; i++) {
        if (rid->c[i] != 0) return true;
    }
    return false;
}

static u64 align_up_512(u64 v) {
    return (v + 0x1FFULL) & ~0x1FFULL;
}

bool titles_init(void) {
    Result rc = nsInitialize();
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[TITLES] nsInitialize()", rc);
        return false;
    }
    g_ns_inited = true;
    LOG_INFO("[TITLES] nsInitialize() succeeded");

    rc = ncmInitialize();
    if (R_FAILED(rc)) {
        LOG_RC_ERR("[TITLES] ncmInitialize()", rc);
        nsExit();
        g_ns_inited = false;
        return false;
    }
    g_ncm_inited = true;
    LOG_INFO("[TITLES] ncmInitialize() succeeded");
    detect_host_override_app_id();
    return true;
}

void titles_exit(void) {
    if (g_ncm_inited) {
        ncmExit();
        g_ncm_inited = false;
        LOG_INFO("[TITLES] ncmExit() completed");
    }
    if (g_ns_inited) {
        nsExit();
        g_ns_inited = false;
        LOG_INFO("[TITLES] nsExit() completed");
    }
}

void titles_catalog_free(GameCatalog *cat) {
    if (!cat) return;
    if (cat->games) {
        for (u32 i = 0; i < cat->count; i++) {
            free(cat->games[i].icon_rgba);
            cat->games[i].icon_rgba = NULL;
        }
        free(cat->games);
    }
    memset(cat, 0, sizeof(*cat));
}

void titles_content_list_free(GameContentList *list) {
    if (!list) return;
    free(list->ncas);
    memset(list, 0, sizeof(*list));
}

/* ---- JPEG icon decoding with baked smooth anti-aliased rounded corners ---- */
struct nxgm_jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf setjmp_buf;
};

static void nxgm_jpeg_error_exit(j_common_ptr cinfo) {
    struct nxgm_jpeg_err *err = (struct nxgm_jpeg_err *)cinfo->err;
    longjmp(err->setjmp_buf, 1);
}

static float rounded_box_alpha(float px, float py, float w, float h, float r) {
    float cx = w * 0.5f;
    float cy = h * 0.5f;
    float qx = fabsf(px - cx) - (cx - r);
    float qy = fabsf(py - cy) - (cy - r);
    float ox = (qx > 0.0f) ? qx : 0.0f;
    float oy = (qy > 0.0f) ? qy : 0.0f;
    float dist = sqrtf(ox * ox + oy * oy) + ((qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f))) - r;
    float a = 0.5f - dist;
    if (a < 0.0f) return 0.0f;
    if (a > 1.0f) return 1.0f;
    return a;
}

static u32 *decode_game_icon_rgba(const u8 *jpeg_data, size_t jpeg_size) {
    if (!jpeg_data || jpeg_size < 32) return NULL;

    struct jpeg_decompress_struct cinfo;
    struct nxgm_jpeg_err jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = nxgm_jpeg_error_exit;

    u8 *rgb_buf = NULL;
    u32 *out_rgba = NULL;

    if (setjmp(jerr.setjmp_buf)) {
        jpeg_destroy_decompress(&cinfo);
        free(rgb_buf);
        free(out_rgba);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (const unsigned char *)jpeg_data, (unsigned long)jpeg_size);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    cinfo.out_color_space     = JCS_RGB;
    cinfo.dct_method          = JDCT_ISLOW;
    cinfo.scale_num           = 1;
    /* 256x256 -> 128x128 directly at 1/2 scale (crisp & fast!) */
    if (cinfo.image_width >= TITLE_ICON_DIM * 2 && cinfo.image_height >= TITLE_ICON_DIM * 2) {
        cinfo.scale_denom = 2;
    } else {
        cinfo.scale_denom = 1;
    }

    jpeg_start_decompress(&cinfo);

    u32 w = cinfo.output_width;
    u32 h = cinfo.output_height;
    if (w == 0 || h == 0 || w > 1024 || h > 1024) {
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    size_t row_stride = (size_t)w * 3;
    rgb_buf = (u8 *)malloc(row_stride * h);
    out_rgba = (u32 *)malloc(TITLE_ICON_DIM * TITLE_ICON_DIM * sizeof(u32));
    if (!rgb_buf || !out_rgba) {
        jpeg_destroy_decompress(&cinfo);
        free(rgb_buf);
        free(out_rgba);
        return NULL;
    }

    while (cinfo.output_scanline < h) {
        u8 *rowptr = rgb_buf + (size_t)cinfo.output_scanline * row_stride;
        jpeg_read_scanlines(&cinfo, &rowptr, 1);
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    const float corner_r = 15.0f; /* Rounded corner radius on 128x128 (~10px at 84x84 draw size) */

    for (u32 dy = 0; dy < TITLE_ICON_DIM; dy++) {
        u32 sy = (dy * h) / TITLE_ICON_DIM;
        if (sy >= h) sy = h - 1;
        const u8 *srow = rgb_buf + (size_t)sy * row_stride;
        for (u32 dx = 0; dx < TITLE_ICON_DIM; dx++) {
            u32 sx = (dx * w) / TITLE_ICON_DIM;
            if (sx >= w) sx = w - 1;
            u8 R = srow[sx * 3 + 0];
            u8 G = srow[sx * 3 + 1];
            u8 B = srow[sx * 3 + 2];
            float alpha_f = rounded_box_alpha((float)dx + 0.5f, (float)dy + 0.5f,
                                              (float)TITLE_ICON_DIM, (float)TITLE_ICON_DIM, corner_r);
            u8 A = (u8)(alpha_f * 255.0f + 0.5f);
            /* SDL_PIXELFORMAT_ABGR8888 (little-endian RGBA bytes) */
            out_rgba[dy * TITLE_ICON_DIM + dx] = ((u32)A << 24) | ((u32)B << 16) | ((u32)G << 8) | (u32)R;
        }
    }

    free(rgb_buf);
    return out_rgba;
}

/* ---- Internal meta-key deduplication helper ---- */
typedef struct {
    NcmStorageId      storage_id;
    NcmContentMetaKey key;
    u64               base_app_id;
} MetaRecord;

typedef struct {
    MetaRecord *items;
    u32         count;
    u32         cap;
} MetaRecordList;

static void meta_list_add_or_replace_latest(MetaRecordList *list, NcmStorageId sid,
                                            const NcmContentMetaKey *key, u64 base_app_id) {
    /* Deduplicate by (key.id, key.type): always keep highest version */
    for (u32 i = 0; i < list->count; i++) {
        if (list->items[i].key.id == key->id && list->items[i].key.type == key->type) {
            if (key->version > list->items[i].key.version) {
                list->items[i].storage_id  = sid;
                list->items[i].key         = *key;
                list->items[i].base_app_id = base_app_id;
            }
            return;
        }
    }

    if (list->count >= list->cap) {
        u32 ncap = (list->cap == 0) ? 128 : (list->cap * 2);
        MetaRecord *nb = (MetaRecord *)realloc(list->items, ncap * sizeof(MetaRecord));
        if (!nb) return;
        list->items = nb;
        list->cap   = ncap;
    }

    MetaRecord *r = &list->items[list->count++];
    r->storage_id  = sid;
    r->key         = *key;
    r->base_app_id = base_app_id;
}

static void scan_storage_metas(NcmStorageId sid, MetaRecordList *out_metas) {
    NcmContentMetaDatabase db;
    Result rc = ncmOpenContentMetaDatabase(&db, sid);
    if (R_FAILED(rc)) {
        LOG_RC_WARN(sid == NcmStorageId_BuiltInUser ? "[TITLES] ncmOpenContentMetaDatabase(NAND)"
                                                    : "[TITLES] ncmOpenContentMetaDatabase(SD)", rc);
        return;
    }

    NcmApplicationContentMetaKey *buf =
        (NcmApplicationContentMetaKey *)malloc(MAX_META_KEYS_PER_SCAN * sizeof(NcmApplicationContentMetaKey));
    if (!buf) {
        ncmContentMetaDatabaseClose(&db);
        return;
    }

    static const NcmContentMetaType types[4] = {
        NcmContentMetaType_Application,
        NcmContentMetaType_Patch,
        NcmContentMetaType_AddOnContent,
        NcmContentMetaType_DataPatch
    };

    for (int ti = 0; ti < 4; ti++) {
        s32 total = 0, written = 0;
        rc = ncmContentMetaDatabaseListApplication(&db, &total, &written, buf,
                                                   MAX_META_KEYS_PER_SCAN, types[ti]);
        if (R_FAILED(rc)) {
            continue;
        }
        for (s32 k = 0; k < written; k++) {
            u64 base_id = buf[k].application_id & ~0xFFFULL;
            if (base_id == 0) {
                if (types[ti] == NcmContentMetaType_AddOnContent && buf[k].key.id >= 0x1000ULL) {
                    base_id = (buf[k].key.id - 0x1000ULL) & ~0xFFFULL;
                } else {
                    base_id = buf[k].key.id & ~0xFFFULL;
                }
            }
            if (base_id == 0) continue;
            meta_list_add_or_replace_latest(out_metas, sid, &buf[k].key, base_id);
        }
    }

    free(buf);
    ncmContentMetaDatabaseClose(&db);
}

static bool add_unique_nca(GameContentList *list, NcmStorageId sid,
                           const NcmContentId *cid, u8 content_type, u8 meta_type,
                           u64 size, bool has_rid, const FsRightsId *rid, u8 key_gen) {
    for (u32 i = 0; i < list->nca_count; i++) {
        if (memcmp(&list->ncas[i].content_id, cid, sizeof(NcmContentId)) == 0) {
            return false; /* Already added */
        }
    }
    if (list->nca_count >= TITLE_MAX_NCAS) {
        LOG_WARN("[TITLES] Exceeded TITLE_MAX_NCAS (%u) for app 0x%016llX",
                 (unsigned)TITLE_MAX_NCAS, (unsigned long long)list->application_id);
        return false;
    }

    GameNcaItem *it = &list->ncas[list->nca_count++];
    memset(it, 0, sizeof(*it));
    it->storage_id     = sid;
    it->content_id     = *cid;
    it->content_type   = content_type;
    it->meta_type      = meta_type;
    it->size           = size;
    it->has_rights_id  = has_rid;
    if (has_rid && rid) {
        it->rights_id      = *rid;
        it->key_generation = key_gen;
    }

    char hex[33];
    titles_hex16_lower(cid->c, hex);
    if (content_type == NcmContentType_Meta) {
        snprintf(it->hfs0_name, sizeof(it->hfs0_name), "%s.cnmt.nca", hex);
    } else {
        snprintf(it->hfs0_name, sizeof(it->hfs0_name), "%s.nca", hex);
    }

    list->total_nca_bytes += size;

    if (has_rid && rid && list->rights_count < TITLE_MAX_RIGHTS) {
        bool exists = false;
        for (u32 r = 0; r < list->rights_count; r++) {
            if (memcmp(&list->unique_rights[r], rid, sizeof(FsRightsId)) == 0) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            list->unique_rights[list->rights_count]  = *rid;
            list->rights_key_gen[list->rights_count] = key_gen;
            list->rights_count++;
        }
    }
    return true;
}

static void collect_meta_ncas(NcmContentMetaDatabase *db, NcmContentStorage *cs,
                              NcmStorageId sid, const NcmContentMetaKey *key,
                              GameContentList *list) {
    /* 1. Explicitly collect Meta NCA (.cnmt.nca) first */
    NcmContentId meta_cid;
    memset(&meta_cid, 0, sizeof(meta_cid));
    if (R_SUCCEEDED(ncmContentMetaDatabaseGetContentIdByType(db, &meta_cid, key, NcmContentType_Meta))) {
        s64 sz = 0;
        if (R_SUCCEEDED(ncmContentStorageGetSizeFromContentId(cs, &sz, &meta_cid)) && sz > 0) {
            NcmRightsId nrid;
            memset(&nrid, 0, sizeof(nrid));
            bool has_rid = false;
            if (R_SUCCEEDED(ncmContentStorageGetRightsIdFromContentId(cs, &nrid, &meta_cid, FsContentAttributes_None))) {
                has_rid = is_rights_id_nonzero(&nrid.rights_id);
            }
            add_unique_nca(list, sid, &meta_cid, NcmContentType_Meta, key->type,
                           (u64)sz, has_rid, &nrid.rights_id, nrid.key_generation);
        }
    }

    /* 2. Collect all remaining content NCAs in paginated batches */
    NcmContentInfo infos[MAX_CONTENT_INFOS_STEP];
    s32 start_idx = 0;
    while (true) {
        s32 written = 0;
        Result rc = ncmContentMetaDatabaseListContentInfo(db, &written, infos,
                                                          MAX_CONTENT_INFOS_STEP, key, start_idx);
        if (R_FAILED(rc) || written <= 0) break;

        for (s32 i = 0; i < written; i++) {
            if (infos[i].content_type == NcmContentType_DeltaFragment) {
                continue; /* Never include delta fragments in XCI */
            }
            s64 sz = 0;
            if (R_FAILED(ncmContentStorageGetSizeFromContentId(cs, &sz, &infos[i].content_id)) || sz <= 0) {
                /* Fallback to size stored in NcmContentInfo */
                u64 fallback_sz = 0;
                ncmContentInfoSizeToU64(&infos[i], &fallback_sz);
                if (fallback_sz == 0) continue;
                /* Confirm content actually exists on this storage before adding */
                bool has_c = false;
                if (R_FAILED(ncmContentStorageHas(cs, &has_c, &infos[i].content_id)) || !has_c) {
                    continue;
                }
                sz = (s64)fallback_sz;
            }
            NcmRightsId nrid;
            memset(&nrid, 0, sizeof(nrid));
            bool has_rid = false;
            if (R_SUCCEEDED(ncmContentStorageGetRightsIdFromContentId(cs, &nrid, &infos[i].content_id, FsContentAttributes_None))) {
                has_rid = is_rights_id_nonzero(&nrid.rights_id);
            }
            add_unique_nca(list, sid, &infos[i].content_id, infos[i].content_type, key->type,
                           (u64)sz, has_rid, &nrid.rights_id, nrid.key_generation);
        }

        if (written < MAX_CONTENT_INFOS_STEP) break;
        start_idx += written;
    }
}

bool titles_collect_contents(u64 application_id, GameContentList *out_list) {
    if (!out_list || application_id == 0) return false;
    memset(out_list, 0, sizeof(*out_list));
    out_list->application_id = application_id;
    out_list->ncas = (GameNcaItem *)calloc(TITLE_MAX_NCAS, sizeof(GameNcaItem));
    if (!out_list->ncas) return false;

    MetaRecordList all_metas;
    memset(&all_metas, 0, sizeof(all_metas));
    scan_storage_metas(NcmStorageId_BuiltInUser, &all_metas);
    scan_storage_metas(NcmStorageId_SdCard,      &all_metas);

    NcmContentMetaDatabase db_nand, db_sd;
    NcmContentStorage      cs_nand, cs_sd;
    bool has_nand = false;
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db_nand, NcmStorageId_BuiltInUser))) {
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs_nand, NcmStorageId_BuiltInUser))) {
            has_nand = true;
        } else {
            ncmContentMetaDatabaseClose(&db_nand);
        }
    }
    bool has_sd = false;
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db_sd, NcmStorageId_SdCard))) {
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs_sd, NcmStorageId_SdCard))) {
            has_sd = true;
        } else {
            ncmContentMetaDatabaseClose(&db_sd);
        }
    }

    for (u32 i = 0; i < all_metas.count; i++) {
        if (all_metas.items[i].base_app_id != application_id) continue;
        if (all_metas.items[i].storage_id == NcmStorageId_BuiltInUser && has_nand) {
            collect_meta_ncas(&db_nand, &cs_nand, NcmStorageId_BuiltInUser, &all_metas.items[i].key, out_list);
        } else if (all_metas.items[i].storage_id == NcmStorageId_SdCard && has_sd) {
            collect_meta_ncas(&db_sd, &cs_sd, NcmStorageId_SdCard, &all_metas.items[i].key, out_list);
        }
    }

    if (has_nand) {
        ncmContentStorageClose(&cs_nand);
        ncmContentMetaDatabaseClose(&db_nand);
    }
    if (has_sd) {
        ncmContentStorageClose(&cs_sd);
        ncmContentMetaDatabaseClose(&db_sd);
    }
    free(all_metas.items);

    LOG_INFO("[TITLES] Collected contents for 0x%016llX: %u NCAs (%llu bytes), %u unique RightsIds",
             (unsigned long long)application_id,
             (unsigned)out_list->nca_count,
             (unsigned long long)out_list->total_nca_bytes,
             (unsigned)out_list->rights_count);
    return (out_list->nca_count > 0);
}

static int compare_games_by_name(const void *a, const void *b) {
    const InstalledGame *ga = (const InstalledGame *)a;
    const InstalledGame *gb = (const InstalledGame *)b;
    return strcasecmp(ga->name, gb->name);
}

static void format_display_version(const char *raw, u32 cnmt_ver, char *out, size_t out_sz) {
    if (raw && raw[0]) {
        while (*raw == ' ') raw++;
        if (raw[0] == 'v' || raw[0] == 'V') {
            snprintf(out, out_sz, "v%s", raw + 1);
        } else {
            snprintf(out, out_sz, "v%s", raw);
        }
        return;
    }
    if (cnmt_ver > 0) {
        snprintf(out, out_sz, "v%u", (unsigned)(cnmt_ver >> 16));
    } else {
        snprintf(out, out_sz, "v1.0.0");
    }
}

/* Supports both classic uncompressed NACP (16 languages) and HOS 20.0.0+ raw DEFLATE compressed
 * titles block (offset 0x3403 == 1, uint16 comp_len at 0x0000 + deflate stream at 0x0002). */
static void extract_nacp_title_author(NacpStruct *nacp,
                                      char *out_name, size_t out_name_sz,
                                      char *out_author, size_t out_author_sz) {
    if (!nacp || !out_name || out_name_sz == 0) return;
    out_name[0] = '\0';
    if (out_author && out_author_sz > 0) out_author[0] = '\0';

    const u8 *raw = (const u8 *)nacp;
    u8 titles_data_format = raw[0x3403];

    if (titles_data_format == 1) {
        u16 comp_len = (u16)raw[0] | ((u16)raw[1] << 8);
        if (comp_len > 0 && comp_len <= (0x3000u - 2u)) {
            NacpLanguageEntry *entries = (NacpLanguageEntry *)calloc(32, sizeof(NacpLanguageEntry));
            if (entries) {
                z_stream zs;
                memset(&zs, 0, sizeof(zs));
                zs.next_in   = (Bytef *)(raw + 2);
                zs.avail_in  = (uInt)comp_len;
                zs.next_out  = (Bytef *)entries;
                zs.avail_out = (uInt)(32 * sizeof(NacpLanguageEntry));

                bool decomp_ok = false;
                if (inflateInit2(&zs, -MAX_WBITS) == Z_OK) {
                    int irc = inflate(&zs, Z_FINISH);
                    if ((irc == Z_STREAM_END || irc == Z_OK) && zs.total_out >= sizeof(NacpLanguageEntry)) {
                        decomp_ok = true;
                    }
                    inflateEnd(&zs);
                }

                if (decomp_ok) {
                    size_t entry_cnt = zs.total_out / sizeof(NacpLanguageEntry);
                    if (entry_cnt > 32) entry_cnt = 32;
                    size_t copy_cnt = (entry_cnt < 16) ? entry_cnt : 16;
                    memset(nacp->lang, 0, sizeof(nacp->lang));
                    memcpy(nacp->lang, entries, copy_cnt * sizeof(NacpLanguageEntry));

                    const NacpLanguageEntry *chosen = NULL;
                    NacpLanguageEntry *sys_lang = NULL;
                    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &sys_lang)) && sys_lang && sys_lang->name[0]) {
                        chosen = sys_lang;
                    } else {
                        static const size_t pref[] = {
                            5, 6, 0, 1, 3, 4, 7, 8, 9, 10, 15, 2, 11, 12, 13, 14, 16, 17
                        };
                        for (size_t i = 0; i < sizeof(pref) / sizeof(pref[0]); i++) {
                            if (pref[i] < entry_cnt && entries[pref[i]].name[0]) {
                                chosen = &entries[pref[i]];
                                break;
                            }
                        }
                    }

                    if (chosen) {
                        snprintf(out_name, out_name_sz, "%.255s", chosen->name);
                        if (out_author && out_author_sz > 0 && chosen->author[0]) {
                            snprintf(out_author, out_author_sz, "%.127s", chosen->author);
                        }
                    }
                }
                free(entries);
                if (out_name[0]) return;
            }
        }
    }

    NacpLanguageEntry *lang = NULL;
    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0]) {
        snprintf(out_name, out_name_sz, "%.255s", lang->name);
        if (out_author && out_author_sz > 0) {
            snprintf(out_author, out_author_sz, "%.127s", lang->author);
        }
        return;
    }

    static const int pref_std[] = { 5, 6, 0, 1, 2, 3, 4, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    for (size_t i = 0; i < sizeof(pref_std) / sizeof(pref_std[0]); i++) {
        int li = pref_std[i];
        if (nacp->lang[li].name[0]) {
            snprintf(out_name, out_name_sz, "%.255s", nacp->lang[li].name);
            if (out_author && out_author_sz > 0) {
                snprintf(out_author, out_author_sz, "%.127s", nacp->lang[li].author);
            }
            return;
        }
    }
}

bool titles_scan_installed(GameCatalog *cat) {
    if (!cat) return false;
    titles_catalog_free(cat);

    LOG_INFO("[TITLES] Scanning installed games on NAND and MicroSD...");

    MetaRecordList all_metas;
    memset(&all_metas, 0, sizeof(all_metas));
    scan_storage_metas(NcmStorageId_BuiltInUser, &all_metas);
    scan_storage_metas(NcmStorageId_SdCard,      &all_metas);

    /* 1. Identify all unique installed base applications on NAND/SD */
    u64 *app_ids = (u64 *)calloc(TITLE_MAX_GAMES, sizeof(u64));
    u32 app_count = 0;
    if (!app_ids) {
        free(all_metas.items);
        return false;
    }

    for (u32 i = 0; i < all_metas.count; i++) {
        if (all_metas.items[i].key.type != NcmContentMetaType_Application) continue;
        u64 aid = all_metas.items[i].base_app_id;
        bool dup = false;
        for (u32 j = 0; j < app_count; j++) {
            if (app_ids[j] == aid) { dup = true; break; }
        }
        if (!dup && app_count < TITLE_MAX_GAMES) {
            app_ids[app_count++] = aid;
        }
    }

    cat->games = (InstalledGame *)calloc(app_count > 0 ? app_count : 1, sizeof(InstalledGame));
    if (!cat->games) {
        free(app_ids);
        free(all_metas.items);
        return false;
    }
    cat->capacity = app_count;

    NcmContentMetaDatabase db_nand, db_sd;
    NcmContentStorage      cs_nand, cs_sd;
    bool has_nand = false;
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db_nand, NcmStorageId_BuiltInUser))) {
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs_nand, NcmStorageId_BuiltInUser))) {
            has_nand = true;
        } else {
            ncmContentMetaDatabaseClose(&db_nand);
        }
    }
    bool has_sd = false;
    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db_sd, NcmStorageId_SdCard))) {
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs_sd, NcmStorageId_SdCard))) {
            has_sd = true;
        } else {
            ncmContentMetaDatabaseClose(&db_sd);
        }
    }

    NsApplicationControlData *ctrl = (NsApplicationControlData *)malloc(sizeof(NsApplicationControlData));
    GameContentList temp_list;
    memset(&temp_list, 0, sizeof(temp_list));
    temp_list.ncas = (GameNcaItem *)calloc(TITLE_MAX_NCAS, sizeof(GameNcaItem));

    u32 filtered_small_count = 0;

    for (u32 gi = 0; gi < app_count; gi++) {
        u64 aid = app_ids[gi];
        InstalledGame g;
        memset(&g, 0, sizeof(g));
        g.application_id = aid;

        /* Reset reusable temp_list */
        temp_list.application_id  = aid;
        temp_list.nca_count       = 0;
        temp_list.rights_count    = 0;
        temp_list.total_nca_bytes = 0;

        for (u32 m = 0; m < all_metas.count; m++) {
            const MetaRecord *mr = &all_metas.items[m];
            if (mr->base_app_id != aid) continue;

            if (mr->storage_id == NcmStorageId_BuiltInUser) {
                g.has_any_nand = true;
                if (mr->key.type == NcmContentMetaType_Application) g.base_on_nand = true;
            } else if (mr->storage_id == NcmStorageId_SdCard) {
                g.has_any_sd = true;
            }

            if (mr->key.type == NcmContentMetaType_Application) {
                g.base_version = mr->key.version;
            } else if (mr->key.type == NcmContentMetaType_Patch) {
                g.has_update     = true;
                g.update_version = mr->key.version;
            } else if (mr->key.type == NcmContentMetaType_AddOnContent) {
                g.has_dlc = true;
                g.dlc_count++;
            }

            if (temp_list.ncas) {
                if (mr->storage_id == NcmStorageId_BuiltInUser && has_nand) {
                    collect_meta_ncas(&db_nand, &cs_nand, NcmStorageId_BuiltInUser, &mr->key, &temp_list);
                } else if (mr->storage_id == NcmStorageId_SdCard && has_sd) {
                    collect_meta_ncas(&db_sd, &cs_sd, NcmStorageId_SdCard, &mr->key, &temp_list);
                }
            }
        }

        /* Skip ghost/archived records that have 0 actual NCAs installed on NAND or SD */
        if (temp_list.nca_count == 0 || temp_list.total_nca_bytes == 0) {
            continue;
        }

        /* Compute accurate per-category sizes and aligned XCI output requirement */
        u64 aligned_payload = 0;
        for (u32 ni = 0; ni < temp_list.nca_count; ni++) {
            const GameNcaItem *it = &temp_list.ncas[ni];
            aligned_payload += align_up_512(it->size);
            if (it->meta_type == NcmContentMetaType_Application) {
                g.base_bytes += it->size;
                g.base_nca_count++;
            } else if (it->meta_type == NcmContentMetaType_Patch) {
                g.update_bytes += it->size;
                g.update_nca_count++;
            } else {
                g.dlc_bytes += it->size;
                g.dlc_nca_count++;
            }
        }

        g.total_bytes         = g.base_bytes + g.update_bytes + g.dlc_bytes;
        g.total_nca_count     = temp_list.nca_count;
        g.unique_rights_count = temp_list.rights_count;
        g.is_host_override    = (g_host_override_app_id != 0 && aid == g_host_override_app_id);

        /* Show ONLY installed games strictly larger than 500 MB */
        if (g.total_bytes <= TITLE_MIN_SIZE_BYTES) {
            filtered_small_count++;
            LOG_INFO("[TITLES] Filtered small title 0x%016llX (%llu bytes <= 500 MB)",
                     (unsigned long long)aid, (unsigned long long)g.total_bytes);
            continue;
        }

        /* Include ticket + cert alignment allowance (up to 4 KB per RightsId) + XCI/HFS0 header overhead */
        g.xci_required_bytes  = XCI_HEADER_OVERHEAD + aligned_payload + (u64)temp_list.rights_count * 4096ULL;

        if (g.has_any_nand && g.has_any_sd) g.location = TITLE_LOC_BOTH;
        else if (g.base_on_nand)            g.location = TITLE_LOC_NAND;
        else                                g.location = TITLE_LOC_SD;

        /* Fetch NACP & official icon via NS (HOS 19.0.0+ fast path with legacy fallback) */
        bool got_ctrl = false;
        u64 actual_sz = 0;
        if (ctrl) {
            memset(ctrl, 0, sizeof(*ctrl));
            Result crc = 1;
            if (hosversionAtLeast(19, 0, 0)) {
                u32 unk = 0;
                crc = nsGetApplicationControlData2(NsApplicationControlSource_Storage, aid,
                                                   ctrl, sizeof(*ctrl), 0xFF, 0, &actual_sz, &unk);
            }
            if (R_FAILED(crc)) {
                crc = nsGetApplicationControlData(NsApplicationControlSource_Storage, aid,
                                                  ctrl, sizeof(*ctrl), &actual_sz);
            }
            if (R_SUCCEEDED(crc) && actual_sz >= sizeof(NacpStruct)) {
                got_ctrl = true;
            }
        }

        if (got_ctrl) {
            extract_nacp_title_author(&ctrl->nacp, g.name, sizeof(g.name), g.publisher, sizeof(g.publisher));
            format_display_version(ctrl->nacp.display_version,
                                   g.has_update ? g.update_version : g.base_version,
                                   g.display_version, sizeof(g.display_version));

            if (actual_sz > sizeof(NacpStruct)) {
                size_t icon_sz = (size_t)(actual_sz - sizeof(NacpStruct));
                if (icon_sz > sizeof(ctrl->icon)) icon_sz = sizeof(ctrl->icon);
                g.icon_rgba = decode_game_icon_rgba(ctrl->icon, icon_sz);
                g.has_icon  = (g.icon_rgba != NULL);
            }
        }

        if (!g.name[0]) {
            snprintf(g.name, sizeof(g.name), "Title %016llX", (unsigned long long)aid);
        }
        if (!g.publisher[0]) {
            snprintf(g.publisher, sizeof(g.publisher), "Unknown Publisher");
        }
        if (!g.display_version[0]) {
            format_display_version(NULL, g.has_update ? g.update_version : g.base_version,
                                   g.display_version, sizeof(g.display_version));
        }

        cat->games[cat->count++] = g;
    }

    free(temp_list.ncas);
    free(ctrl);
    if (has_nand) {
        ncmContentStorageClose(&cs_nand);
        ncmContentMetaDatabaseClose(&db_nand);
    }
    if (has_sd) {
        ncmContentStorageClose(&cs_sd);
        ncmContentMetaDatabaseClose(&db_sd);
    }
    free(app_ids);
    free(all_metas.items);

    if (cat->count > 1) {
        qsort(cat->games, cat->count, sizeof(InstalledGame), compare_games_by_name);
    }

    LOG_INFO("[TITLES] Scan completed: %u installed games > 500 MB found (%u smaller titles filtered)",
             (unsigned)cat->count, (unsigned)filtered_small_count);
    return true;
}

bool titles_uninstall_game(u64 application_id, char *out_err, size_t out_err_sz) {
    if (application_id == 0) {
        if (out_err) snprintf(out_err, out_err_sz, "ApplicationId invalido.");
        return false;
    }

    LOG_INFO("[TITLES] Uninstalling application 0x%016llX (preserving all user save data)...",
             (unsigned long long)application_id);

    /* nsDeleteApplicationCompletely removes installed Base/Update/DLC NCAs and Home Menu
     * application records ONLY. Horizon OS NEVER deletes user save data via this call. */
    Result rc = nsDeleteApplicationCompletely(application_id);
    if (R_SUCCEEDED(rc)) {
        LOG_INFO("[TITLES] nsDeleteApplicationCompletely(0x%016llX) succeeded (save data preserved)",
                 (unsigned long long)application_id);
        return true;
    }

    LOG_RC_WARN("[TITLES] nsDeleteApplicationCompletely failed, trying nsDeleteApplicationEntity", rc);

    Result rc2 = nsDeleteApplicationEntity(application_id);
    if (R_SUCCEEDED(rc2)) {
        LOG_INFO("[TITLES] nsDeleteApplicationEntity(0x%016llX) succeeded (save data preserved)",
                 (unsigned long long)application_id);
        return true;
    }

    LOG_RC_ERR("[TITLES] nsDeleteApplicationEntity", rc2);
    if (out_err) {
        snprintf(out_err, out_err_sz, "Error al desinstalar (Result: 0x%08X / 0x%08X)",
                 (unsigned)rc, (unsigned)rc2);
    }
    return false;
}
