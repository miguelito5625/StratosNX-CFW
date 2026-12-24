/*
 * vgc_v2_data.c — Implementacion de escaneo microSD/USB, extraccion NACP/icon_*.dat,
 * cache VGCB compartida con v1, hot-plug USB y lanzamiento/montaje de cartucho virtual XCI.
 */
#include "vgc_v2_data.h"
#include "../common/vgc_debug.h"
#include "../app/nanojpeg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#ifdef __SWITCH__
#include <switch.h>
#include <sys/iosupport.h>
#include <zlib.h>
#endif

/* Cache binaria v2 ('VGCB') identica byte a byte a xci_loader v1 para compartir portadas */
#define VGC_COVER_CACHE_MAGIC     0x56474342u /* 'VGCB' */
#define VGC_CACHE_FLAG_META_V2    0x8000u     /* Indica metadatos Super-XCI guardados en reserved */
#define VGC_CACHE_FLAG_META_V3    0x4000u     /* Indica escaneo completo de todos los Control NCA (version mas alta) */
#define VGC_CACHE_FLAG_EMB_PATCH  0x0100u     /* Super-XCI contiene Patch (0x800) embebido */
#define VGC_CACHE_MASK_EMB_DLC    0x00FFu     /* Cantidad de DLC embebidos en Super-XCI (0..255) */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint64_t package_id;
    uint64_t title_id;
    uint8_t  has_real_cover;
    uint8_t  has_real_nacp;
    uint16_t reserved;
    char     title_name[256];
    char     publisher[128];
    char     version[32];
    uint32_t cover_rgba[VGC_V2_COVER_SIZE * VGC_V2_COVER_SIZE];
} VgcCoverCacheFile;
#pragma pack(pop)

#ifndef RGBA8
#define RGBA8(r, g, b, a) ( ((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r) )
#endif

static void setStatus(VgcV2Catalog *cat, const char *msg, bool is_err) {
    if (!cat) return;
    if (!msg) msg = "";
    strncpy(cat->status_msg, msg, sizeof(cat->status_msg) - 1);
    cat->status_msg[sizeof(cat->status_msg) - 1] = '\0';
    cat->status_is_err = is_err;
}

/* Limpia caracteres de control y simbolos TM/R preservando UTF-8 valido (incluyendo acentos espanoles) */
static void cleanUtf8Title(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t di = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && di + 1 < dst_sz) {
        if (*s < 0x80) {
            if (*s >= 32 && *s <= 126) {
                dst[di++] = (char)(*s);
            } else if (*s == '\n' || *s == '\r' || *s == '\t') {
                dst[di++] = ' ';
            }
            s++;
        } else if (s[0] == 0xE2 && s[1] == 0x84 && s[2] == 0xA2) {
            /* Omitir simbolo TM */
            s += 3;
        } else if (s[0] == 0xC2 && (s[1] == 0xAE || s[1] == 0xA9)) {
            /* Omitir simbolos (R) y (C) */
            s += 2;
        } else if (s[0] == 0xE2 && s[1] == 0x80 && (s[2] == 0x98 || s[2] == 0x99)) {
            dst[di++] = '\'';
            s += 3;
        } else if (s[0] == 0xE2 && s[1] == 0x80 && (s[2] == 0x9C || s[2] == 0x9D)) {
            dst[di++] = '"';
            s += 3;
        } else if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
            if (di + 2 < dst_sz) {
                dst[di++] = (char)s[0];
                dst[di++] = (char)s[1];
            }
            s += 2;
        } else if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
            if (di + 3 < dst_sz) {
                dst[di++] = (char)s[0];
                dst[di++] = (char)s[1];
                dst[di++] = (char)s[2];
            }
            s += 3;
        } else {
            s++;
        }
    }
    while (di > 0 && dst[di - 1] == ' ') di--;
    dst[di] = '\0';
}

static void resampleRgbToRgba256(const uint8_t *src, int src_w, int src_h, int channels, uint32_t *dst) {
    const int dst_w = VGC_V2_COVER_SIZE;
    const int dst_h = VGC_V2_COVER_SIZE;
    if (src_w == dst_w && src_h == dst_h) {
        int total = dst_w * dst_h;
        for (int i = 0; i < total; i++) {
            const uint8_t *p = &src[i * channels];
            uint8_t r = p[0];
            uint8_t g = (channels >= 3) ? p[1] : p[0];
            uint8_t b = (channels >= 3) ? p[2] : p[0];
            dst[i] = RGBA8(r, g, b, 255);
        }
        return;
    }

    for (int y = 0; y < dst_h; y++) {
        uint32_t fy = (uint32_t)(((uint64_t)y * (uint64_t)((src_h - 1) << 16)) / (uint64_t)(dst_h - 1));
        int y0 = (int)(fy >> 16);
        int y1 = (y0 + 1 < src_h) ? (y0 + 1) : y0;
        uint32_t wy = (fy >> 8) & 0xFF;
        uint32_t iwy = 256 - wy;

        for (int x = 0; x < dst_w; x++) {
            uint32_t fx = (uint32_t)(((uint64_t)x * (uint64_t)((src_w - 1) << 16)) / (uint64_t)(dst_w - 1));
            int x0 = (int)(fx >> 16);
            int x1 = (x0 + 1 < src_w) ? (x0 + 1) : x0;
            uint32_t wx = (fx >> 8) & 0xFF;
            uint32_t iwx = 256 - wx;

            const uint8_t *p00 = &src[(y0 * src_w + x0) * channels];
            const uint8_t *p10 = &src[(y0 * src_w + x1) * channels];
            const uint8_t *p01 = &src[(y1 * src_w + x0) * channels];
            const uint8_t *p11 = &src[(y1 * src_w + x1) * channels];

            uint32_t w00 = iwx * iwy;
            uint32_t w10 = wx  * iwy;
            uint32_t w01 = iwx * wy;
            uint32_t w11 = wx  * wy;

            uint32_t r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
            uint32_t g = (channels >= 3)
                ? ((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16) : r;
            uint32_t b = (channels >= 3)
                ? ((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16) : r;
            dst[y * dst_w + x] = RGBA8(r, g, b, 255);
        }
    }
}

static nj_result_t decodeJpegToCover(const void *jpeg_data, size_t jpeg_size, uint32_t *out_cover_rgba) {
    if (!jpeg_data || jpeg_size < 16 || !out_cover_rgba) return NJ_NOT_JPEG;
    nj_result_t rc = njDecode(jpeg_data, (int)jpeg_size);
    if (rc != NJ_OK) {
        njDone();
        return rc;
    }
    int w = njGetWidth();
    int h = njGetHeight();
    uint8_t *img = njGetImage();
    int ch = njIsColor() ? 3 : 1;
    if (w <= 0 || h <= 0 || !img) {
        njDone();
        return NJ_INTERNAL_ERR;
    }
    resampleRgbToRgba256(img, w, h, ch, out_cover_rgba);
    njDone();
    return NJ_OK;
}

static bool tryLoadExternalJpegCover(const char *jpg_path, uint32_t *out_cover_rgba) {
    FILE *f = fopen(jpg_path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 32 || sz > 2 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t rb = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    bool ok = false;
    if (rb == (size_t)sz) {
        ok = (decodeJpegToCover(buf, rb, out_cover_rgba) == NJ_OK);
    }
    free(buf);
    return ok;
}

static bool readUsbStateFile(VgcUsbStateFile *out_state) {
    if (!out_state) return false;
    FILE *f = fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return false;
    size_t rb = fread(out_state, 1, sizeof(VgcUsbStateFile), f);
    fclose(f);
    return (rb == sizeof(VgcUsbStateFile) &&
            out_state->magic == VGC_USB_STATE_MAGIC &&
            out_state->version == VGC_USB_STATE_VERSION);
}

static bool peekUsbStateGeneration(uint32_t *out_gen) {
    FILE *f = fopen(VGC_USB_STATE_PATH, "rb");
    if (!f) return false;
    uint32_t hdr[3] = { 0, 0, 0 };
    size_t rb = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (rb == sizeof(hdr) && hdr[0] == VGC_USB_STATE_MAGIC && hdr[1] == VGC_USB_STATE_VERSION) {
        if (out_gen) *out_gen = hdr[2];
        return true;
    }
    return false;
}

bool vgcV2ReadMountedState(VgcV2MountedState *out_state) {
    if (!out_state) return false;
    FILE *f = fopen("sdmc:/atmosphere/vgc_mounted.bin", "rb");
    if (!f) return false;
    size_t rb = fread(out_state, 1, sizeof(VgcV2MountedState), f);
    fclose(f);
    return (rb == sizeof(VgcV2MountedState) && out_state->magic == 0x5647434D);
}

static bool isPosixDeviceRegistered(const char *path);

static bool isValidAppTitleId(uint64_t tid);

bool vgcV2IsGameMounted(const VgcV2GameEntry *g, uint64_t mounted_tid, const char *mounted_path) {
    if (!g) return false;

    /* Si conocemos la ruta exacta montada en vgc_mounted.bin, comparar EXCLUSIVAMENTE por ruta
     * (evita falsos positivos cuando varios Super-XCI comparten package_id o TitleID base). */
    if (mounted_path && mounted_path[0]) {
        return (g->path[0] && strcasecmp(g->path, mounted_path) == 0);
    }

    /* Respaldo solo si mounted_path estuviera vacio: exigir TitleID de aplicacion valido */
    if (isValidAppTitleId(mounted_tid) && isValidAppTitleId(g->title_id)) {
        return ((g->title_id & ~0xFFFULL) == (mounted_tid & ~0xFFFULL));
    }
    return false;
}

static bool readStatusPacket(VgcV2StatusPacket *out_status) {
    FILE *f = fopen("sdmc:/atmosphere/vgc_status.bin", "rb");
    if (!f) return false;
    size_t rb = fread(out_status, 1, sizeof(VgcV2StatusPacket), f);
    fclose(f);
    return (rb == sizeof(VgcV2StatusPacket) && out_status->magic == 0x56474353);
}

/* Detecta cadenas basura producidas por NACP comprimido (HOS 20+) guardado en caches .vgcc previas */
static bool isLikelyGarbledCachedTitle(const char *s) {
    if (!s || !s[0]) return false;
    int noise = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '{': case '}': case '$': case '^': case ';':
            case '=': case '?': case '@': case '\\': case '|':
            case '~': case '`':
                noise++;
                if (noise >= 4) return true;
                break;
            default:
                break;
        }
    }
    return false;
}

#ifdef __SWITCH__
/* Extrae nombre y autor desde control.nacp soportando tanto formato clasico (16 idiomas sin comprimir)
 * como el formato comprimido raw DEFLATE de Horizon OS 20.0.0+ / Switch 2 Edition (offset 0x3403 == 1). */
static bool extractBestNacpTitle(NacpStruct *nacp,
                                 char *out_name, size_t out_name_sz,
                                 char *out_author, size_t out_author_sz) {
    if (!nacp || !out_name || out_name_sz == 0) return false;
    out_name[0] = '\0';
    if (out_author && out_author_sz > 0) out_author[0] = '\0';

    const uint8_t *raw = (const uint8_t *)nacp;
    uint8_t titles_data_format = raw[0x3403];

    if (titles_data_format == 1) {
        /* Bloque de titulos comprimido: uint16_t comp_len en 0x0000 + flujo raw DEFLATE en 0x0002 */
        uint16_t comp_len = (uint16_t)raw[0] | ((uint16_t)raw[1] << 8);
        if (comp_len == 0 || comp_len > (0x3000u - 2u)) {
            return false;
        }

        NacpLanguageEntry *entries = (NacpLanguageEntry *)calloc(32, sizeof(NacpLanguageEntry));
        if (!entries) return false;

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

        if (!decomp_ok) {
            free(entries);
            return false;
        }

        size_t entry_cnt = zs.total_out / sizeof(NacpLanguageEntry);
        if (entry_cnt > 32) entry_cnt = 32;

        /* Copiar las primeras 16 entradas al NacpStruct temporal para respetar el idioma del sistema via libnx */
        size_t copy_cnt = (entry_cnt < 16) ? entry_cnt : 16;
        memset(nacp->lang, 0, sizeof(nacp->lang));
        memcpy(nacp->lang, entries, copy_cnt * sizeof(NacpLanguageEntry));

        const NacpLanguageEntry *chosen = NULL;
        NacpLanguageEntry *sys_lang = NULL;
        if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &sys_lang)) && sys_lang && sys_lang->name[0]) {
            chosen = sys_lang;
        } else {
            static const int pref_order[] = {
                5, 6, 0, 1, 3, 4, 7, 8, 9, 10, 15, 2, 11, 12, 13, 14, 16, 17
            };
            for (size_t i = 0; i < sizeof(pref_order) / sizeof(pref_order[0]); i++) {
                size_t idx = (size_t)pref_order[i];
                if (idx < entry_cnt && entries[idx].name[0] != '\0') {
                    chosen = &entries[idx];
                    break;
                }
            }
        }

        bool ok = false;
        if (chosen && chosen->name[0]) {
            cleanUtf8Title(out_name, out_name_sz, chosen->name);
            if (out_author && out_author_sz > 0 && chosen->author[0]) {
                cleanUtf8Title(out_author, out_author_sz, chosen->author);
            }
            ok = (out_name[0] != '\0');
        }
        free(entries);
        return ok;
    }

    const NacpLanguageEntry *chosen = NULL;
    NacpLanguageEntry *lang = NULL;
    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0]) {
        chosen = lang;
    } else {
        static const int pref_order[] = { 5, 6, 0, 1, 2, 3, 4, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
        for (size_t i = 0; i < sizeof(pref_order) / sizeof(pref_order[0]); i++) {
            int idx = pref_order[i];
            if (nacp->lang[idx].name[0] != '\0') {
                chosen = &nacp->lang[idx];
                break;
            }
        }
    }

    if (chosen && chosen->name[0]) {
        cleanUtf8Title(out_name, out_name_sz, chosen->name);
        if (out_author && out_author_sz > 0 && chosen->author[0]) {
            cleanUtf8Title(out_author, out_author_sz, chosen->author);
        }
        return (out_name[0] != '\0');
    }
    return false;
}
#endif

static void formatCartridgeCode(VgcV2GameEntry *g) {
    uint64_t id = (g->title_id != 0) ? g->title_id : g->package_id;
    uint32_t mid = (uint32_t)((id >> 16) & 0xFFFFu);
    uint32_t low = (uint32_t)(id & 0xFFFFu);
    snprintf(g->cart_code, sizeof(g->cart_code), "LA-H-%04X-%04X",
             (unsigned)mid, (unsigned)low);
}

static bool isValidAppTitleId(uint64_t tid) {
    return (tid >= 0x0100000000010000ULL && tid <= 0x01FFFFFFFFFFF000ULL);
}

static int hexCharVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint64_t extractTitleIdFromFilename(const char *filename) {
    if (!filename) return 0;
    const char *p = filename;
    while (*p) {
        if (*p == '[') {
            p++;
            uint64_t val = 0;
            int digits = 0;
            while (digits < 16 && p[digits]) {
                int hv = hexCharVal(p[digits]);
                if (hv < 0) break;
                val = (val << 4) | (uint64_t)hv;
                digits++;
            }
            if (digits == 16 && p[16] == ']' && isValidAppTitleId(val)) {
                return val & ~0xFFFULL;
            }
        } else {
            p++;
        }
    }
    return 0;
}

static uint64_t getBaseApplicationId(const VgcV2GameEntry *g) {
    if (!g) return 0;
    if (isValidAppTitleId(g->title_id)) {
        return g->title_id & ~0xFFFULL;
    }
    return extractTitleIdFromFilename(g->filename);
}

/* Normaliza una cadena de version NACP ("2.2.0", "v2.2.0", "Ver. 2.2.0") a formato "v2.2.0" */
static void formatCleanVersionTag(char *dst, size_t dst_sz, const char *raw) {
    if (!dst || dst_sz == 0) return;
    char cleaned[32];
    cleanUtf8Title(cleaned, sizeof(cleaned), raw ? raw : "");
    const char *s = cleaned;
    while (*s == ' ') s++;
    if ((s[0] == 'v' || s[0] == 'V') &&
        (s[1] == 'e' || s[1] == 'E') &&
        (s[2] == 'r' || s[2] == 'R')) {
        s += 3;
        if (*s == '.') s++;
        while (*s == ' ') s++;
    }
    if (*s == 'v' || *s == 'V') {
        s++;
        while (*s == ' ') s++;
    }
    if (!s[0]) {
        snprintf(dst, dst_sz, "v1.0.0");
    } else {
        snprintf(dst, dst_sz, "v%.24s", s);
    }
}

/* Compara dos etiquetas de version tipo "v4.0.0" vs "v1.0.0" / "v1.10.2" (>0 si a > b, <0 si a < b, 0 si iguales) */
static int compareVersionTags(const char *a, const char *b) {
    if (!a) a = "";
    if (!b) b = "";
    while (*a == ' ' || *a == 'v' || *a == 'V') a++;
    while (*b == ' ' || *b == 'v' || *b == 'V') b++;

    for (int part = 0; part < 6; part++) {
        unsigned long na = 0, nb = 0;
        bool has_a = false, has_b = false;
        while (*a >= '0' && *a <= '9') {
            na = na * 10ul + (unsigned long)(*a - '0');
            a++;
            has_a = true;
        }
        while (*b >= '0' && *b <= '9') {
            nb = nb * 10ul + (unsigned long)(*b - '0');
            b++;
            has_b = true;
        }
        if (na != nb) return (na > nb) ? 1 : -1;
        if (!has_a && !has_b) break;
        while (*a && (*a < '0' || *a > '9')) a++;
        while (*b && (*b < '0' || *b > '9')) b++;
        if (!*a && !*b) break;
    }
    return strcasecmp(a, b);
}

#ifdef __SWITCH__
static bool readDisplayVersionFromInstalledPatch(NcmContentMetaDatabase *db,
                                                 NcmContentStorage *cs,
                                                 const NcmContentMetaKey *patch_key,
                                                 NacpStruct *nacp_tmp,
                                                 char *out_ver,
                                                 size_t out_ver_sz) {
    if (!db || !cs || !patch_key || !nacp_tmp || !out_ver || out_ver_sz == 0) return false;
    NcmContentId ctrl_cid;
    memset(&ctrl_cid, 0, sizeof(ctrl_cid));
    if (R_FAILED(ncmContentMetaDatabaseGetContentIdByType(db, &ctrl_cid, patch_key, NcmContentType_Control))) {
        return false;
    }

    char nca_path[0x301];
    memset(nca_path, 0, sizeof(nca_path));
    if (R_FAILED(ncmContentStorageGetPath(cs, nca_path, sizeof(nca_path), &ctrl_cid)) || !nca_path[0]) {
        return false;
    }

    FsFileSystem ctrl_fs;
    Result rc = fsOpenFileSystemWithId(&ctrl_fs, patch_key->id, FsFileSystemType_ContentControl,
                                       nca_path, FsContentAttributes_None);
    if (R_FAILED(rc)) {
        rc = fsOpenFileSystemWithId(&ctrl_fs, patch_key->id & ~0xFFFULL, FsFileSystemType_ContentControl,
                                    nca_path, FsContentAttributes_None);
    }
    if (R_FAILED(rc)) {
        rc = fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentControl,
                                    nca_path, FsContentAttributes_None);
    }
    if (R_FAILED(rc)) return false;

    bool found = false;
    FsFile nacp_f;
    if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, "/control.nacp", FsOpenMode_Read, &nacp_f))) {
        u64 nacp_read = 0;
        memset(nacp_tmp, 0, sizeof(NacpStruct));
        if (R_SUCCEEDED(fsFileRead(&nacp_f, 0, nacp_tmp, sizeof(NacpStruct), FsReadOption_None, &nacp_read)) &&
            nacp_read == sizeof(NacpStruct) &&
            nacp_tmp->display_version[0] != '\0') {
            formatCleanVersionTag(out_ver, out_ver_sz, nacp_tmp->display_version);
            found = true;
        }
        fsFileClose(&nacp_f);
    }
    fsFsClose(&ctrl_fs);
    return found;
}

static void addUniqueDlcId(uint64_t *arr, uint32_t *cnt, uint32_t cap, uint64_t dlc_id) {
    if (!arr || !cnt || dlc_id == 0) return;
    for (uint32_t i = 0; i < *cnt; i++) {
        if (arr[i] == dlc_id) return;
    }
    if (*cnt < cap) {
        arr[*cnt] = dlc_id;
    }
    (*cnt)++;
}

static uint64_t sumInstalledContentMetaSize(NcmContentMetaDatabase *db, const NcmContentMetaKey *key) {
    if (!db || !key) return 0;
    NcmContentInfo infos[16];
    s32 written = 0;
    if (R_FAILED(ncmContentMetaDatabaseListContentInfo(db, &written, infos, 16, key, 0)) || written <= 0) {
        return 0;
    }
    uint64_t sum = 0;
    for (s32 i = 0; i < written; i++) {
        u64 sz = 0;
        ncmContentInfoSizeToU64(&infos[i], &sz);
        if (sum <= UINT64_MAX - sz) sum += sz;
    }
    return sum;
}
#endif

/* Calcula via stat() el tamano exacto del archivo XCI (o suma de partes .xc0/.xc1/... en FAT32) */
static uint64_t computeExactOnDiskFileSize(const VgcV2GameEntry *g) {
    if (!g) return 0;
    if (!g->is_usb && g->is_split) {
        size_t plen = strlen(g->path);
        if (plen > 4) {
            char prefix[512];
            snprintf(prefix, sizeof(prefix), "%.*s", (int)(plen - 4), g->path);
            uint64_t total = 0;
            for (uint32_t i = 0; i < VGC_MAX_SPLIT_FILES; i++) {
                char part_path[528];
                snprintf(part_path, sizeof(part_path), "%s.xc%u", prefix, (unsigned)i);
                struct stat st;
                if (stat(part_path, &st) != 0 || st.st_size < 0) break;
                total += (uint64_t)st.st_size;
            }
            if (total > 0) return total;
        }
    }
    struct stat st;
    if (g->path[0] && (!g->is_usb || isPosixDeviceRegistered(g->path)) &&
        stat(g->path, &st) == 0 && st.st_size > 0) {
        return (uint64_t)st.st_size;
    }
    return g->size_bytes;
}

static bool parseHexTitleId16(const char *s, uint64_t *out_tid) {
    if (!s || !out_tid) return false;
    uint64_t val = 0;
    for (int i = 0; i < 16; i++) {
        int hv = hexCharVal(s[i]);
        if (hv < 0) return false;
        val = (val << 4) | (uint64_t)hv;
    }
    if (!isValidAppTitleId(val)) return false;
    *out_tid = val & ~0xFFFULL;
    return true;
}

static void trimInlineWhitespace(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *start = s;
    while (*start == ' ' || *start == '\t') start++;
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
}

/* Lee la base local versions_db.tsv en streaming (0 malloc, ~2 ms) y marca los juegos con actualizacion disponible */
static void applyLocalVersionsDatabase(VgcV2Catalog *cat) {
    if (!cat || cat->count <= 0) return;

    uint64_t base_ids[VGC_V2_MAX_GAMES];
    bool     any_tid = false;
    for (int i = 0; i < cat->count; i++) {
        VgcV2GameEntry *g = &cat->games[i];
        g->latest_version[0]    = '\0';
        g->latest_cnmt_ver      = 0;
        g->has_available_update = false;
        base_ids[i] = getBaseApplicationId(g);
        if (base_ids[i] != 0) any_tid = true;
    }
    if (!any_tid) return;

    const char *used_path = VGC_V2_VERSIONS_DB_PATH;
    FILE *f = fopen(used_path, "rb");
    if (!f) {
        used_path = VGC_V2_VERSIONS_DB_ALT;
        f = fopen(used_path, "rb");
    }
    if (!f) {
        vgcLog("[XCI-APP-V2][VERDB] Base local versions_db.tsv no encontrada (sin aviso de actualizaciones).");
        return;
    }

    char io_buf[4096];
    setvbuf(f, io_buf, _IOFBF, sizeof(io_buf));

    char line[384];
    uint32_t matched_games = 0;
    uint32_t outdated_games = 0;

    while (fgets(line, sizeof(line), f) != NULL) {
        char *p = line;
        /* Saltar UTF-8 BOM si existe */
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
            p += 3;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#' || *p == '\r' || *p == '\n') continue;

        uint64_t row_tid = 0;
        if (!parseHexTitleId16(p, &row_tid)) continue;

        /* Verificar rapidamente si algun juego del catalogo coincide con este Title ID */
        bool any_match = false;
        for (int i = 0; i < cat->count; i++) {
            if (base_ids[i] == row_tid) {
                any_match = true;
                break;
            }
        }
        if (!any_match) continue;

        char *sep1 = strchr(p + 16, '|');
        if (!sep1) continue;
        char *col2 = sep1 + 1;
        char *sep2 = strchr(col2, '|');
        char *col3 = NULL;
        if (sep2) {
            *sep2 = '\0';
            col3 = sep2 + 1;
            char *sep3 = strchr(col3, '|');
            if (sep3) *sep3 = '\0';
        }

        trimInlineWhitespace(col2);
        if (col3) trimInlineWhitespace(col3);

        /* Soporta tanto formato estandar "TID|CNMT|Commercial|Name" como simplificado "TID|Commercial|Name" */
        uint32_t row_cnmt = 0;
        const char *row_comm = "";
        bool col2_is_commercial = (strchr(col2, '.') != NULL || col2[0] == 'v' || col2[0] == 'V');
        if (col2_is_commercial) {
            row_comm = col2;
        } else {
            row_cnmt = (uint32_t)strtoul(col2, NULL, 10);
            if (col3 && col3[0] != '\0') {
                row_comm = col3;
            }
        }

        for (int i = 0; i < cat->count; i++) {
            if (base_ids[i] != row_tid) continue;
            VgcV2GameEntry *g = &cat->games[i];
            matched_games++;
            if (row_cnmt > g->latest_cnmt_ver) {
                g->latest_cnmt_ver = row_cnmt;
            }

            const char *cur_ver = (g->update_version[0]) ? g->update_version
                                : ((g->version[0]) ? g->version : "v1.0.0");

            if (row_comm[0] != '\0') {
                char norm_latest[32];
                formatCleanVersionTag(norm_latest, sizeof(norm_latest), row_comm);
                snprintf(g->latest_version, sizeof(g->latest_version), "%s", norm_latest);
                g->has_available_update = (compareVersionTags(g->latest_version, cur_ver) > 0);
            } else if (row_cnmt >= 0x10000u) {
                /* Respaldo CNMT sin falsos positivos: solo si el parche instalado en NCM es menor
                 * o si el juego esta en v1.0.0 base sin parche embebido ni instalado. */
                bool cnmt_outdated = false;
                if (g->current_cnmt_ver > 0 && g->current_cnmt_ver < row_cnmt) {
                    cnmt_outdated = true;
                } else if (!g->has_installed_update && compareVersionTags(cur_ver, "v1.0.0") == 0) {
                    cnmt_outdated = true;
                }
                if (cnmt_outdated) {
                    snprintf(g->latest_version, sizeof(g->latest_version),
                             "Rev.%u", (unsigned)(row_cnmt >> 16));
                    g->has_available_update = true;
                }
            }
        }
    }

    fclose(f);

    for (int i = 0; i < cat->count; i++) {
        const VgcV2GameEntry *g = &cat->games[i];
        if (g->has_available_update) {
            outdated_games++;
            vgcLog("[XCI-APP-V2][VERDB] ACTUALIZACION DISPONIBLE: '%s' tid=0x%016llX actual='%s' -> disponible='%s' (cnmt %u/%u)",
                   g->title_name, (unsigned long long)base_ids[i],
                   g->update_version[0] ? g->update_version : g->version,
                   g->latest_version, (unsigned)g->current_cnmt_ver, (unsigned)g->latest_cnmt_ver);
        }
    }
    vgcLog("[XCI-APP-V2][VERDB] Leida '%s': %u coincidencias, %u juegos con actualizacion pendiente.",
           used_path, (unsigned)matched_games, (unsigned)outdated_games);
}

/* Enriquece cada juego del catalogo con su version de actualizacion efectiva, DLC y tamano total en disco */
static void enrichCatalogWithInstalledUpdatesAndDlc(VgcV2Catalog *cat) {
    if (!cat || cat->count <= 0) return;

    for (int i = 0; i < cat->count; i++) {
        VgcV2GameEntry *g = &cat->games[i];
        formatCleanVersionTag(g->update_version, sizeof(g->update_version), g->version);
        g->display_total_bytes = computeExactOnDiskFileSize(g);
        if (g->size_bytes == 0 && g->display_total_bytes > 0) {
            g->size_bytes = g->display_total_bytes;
        }
        /* Preservar has_installed_update / has_dlc / dlc_count si ya provienen de un Super-XCI */
    }

#ifdef __SWITCH__
    Result ncm_rc = ncmInitialize();
    Result ns_rc  = nsInitialize();

    uint64_t base_ids[VGC_V2_MAX_GAMES];
    bool     best_patch_valid[VGC_V2_MAX_GAMES];
    uint32_t best_patch_ver[VGC_V2_MAX_GAMES];
    bool     got_patch_disp_ver[VGC_V2_MAX_GAMES];
    uint32_t dlc_seen_cnt[VGC_V2_MAX_GAMES];

    memset(base_ids, 0, sizeof(base_ids));
    memset(best_patch_valid, 0, sizeof(best_patch_valid));
    memset(best_patch_ver, 0, sizeof(best_patch_ver));
    memset(got_patch_disp_ver, 0, sizeof(got_patch_disp_ver));
    memset(dlc_seen_cnt, 0, sizeof(dlc_seen_cnt));

    bool any_valid_tid = false;
    for (int i = 0; i < cat->count; i++) {
        base_ids[i] = getBaseApplicationId(&cat->games[i]);
        if (base_ids[i] != 0) any_valid_tid = true;
    }

    if (any_valid_tid && R_SUCCEEDED(ncm_rc)) {
        const s32 kMaxMetaKeys = 2048;
        const uint32_t kMaxDlcPerGame = 64;
        NcmApplicationContentMetaKey *meta_keys =
            (NcmApplicationContentMetaKey *)calloc((size_t)kMaxMetaKeys, sizeof(NcmApplicationContentMetaKey));
        NacpStruct *nacp_tmp = (NacpStruct *)malloc(sizeof(NacpStruct));
        uint64_t (*dlc_seen)[64] = (uint64_t (*)[64])calloc(VGC_V2_MAX_GAMES, sizeof(uint64_t) * 64);

        if (meta_keys && nacp_tmp && dlc_seen) {
            static const NcmStorageId storages[2] = {
                NcmStorageId_SdCard,
                NcmStorageId_BuiltInUser
            };
            for (int si = 0; si < 2; si++) {
                NcmContentMetaDatabase db;
                if (R_FAILED(ncmOpenContentMetaDatabase(&db, storages[si]))) {
                    continue;
                }
                NcmContentStorage cs;
                bool cs_ok = R_SUCCEEDED(ncmOpenContentStorage(&cs, storages[si]));

                /* 0. Aplicaciones base instaladas en SD/NAND (diagnostico de conflictos eShop/VGC) */
                s32 total = 0, written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&db, &total, &written,
                                                                      meta_keys, kMaxMetaKeys,
                                                                      NcmContentMetaType_Application))) {
                    for (s32 k = 0; k < written; k++) {
                        uint64_t app_id = meta_keys[k].application_id & ~0xFFFULL;
                        if (app_id == 0) app_id = meta_keys[k].key.id & ~0xFFFULL;
                        for (int gi = 0; gi < cat->count; gi++) {
                            if (base_ids[gi] == 0 || base_ids[gi] != app_id) continue;
                            vgcLog("[XCI-APP-V2][NCM-DIAG] tid=0x%016llX BASE-INSTALADA sid=%u id=0x%016llX ver=%u",
                                   (unsigned long long)app_id, (unsigned)storages[si],
                                   (unsigned long long)meta_keys[k].key.id, (unsigned)meta_keys[k].key.version);
                        }
                    }
                }

                /* 1. Parches / Updates instalados (NcmContentMetaType_Patch = 0x81) */
                total = 0;
                written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&db, &total, &written,
                                                                      meta_keys, kMaxMetaKeys,
                                                                      NcmContentMetaType_Patch))) {
                    for (s32 k = 0; k < written; k++) {
                        uint64_t app_id = meta_keys[k].application_id & ~0xFFFULL;
                        if (app_id == 0) app_id = meta_keys[k].key.id & ~0xFFFULL;
                        for (int gi = 0; gi < cat->count; gi++) {
                            if (base_ids[gi] == 0 || base_ids[gi] != app_id) continue;
                            vgcLog("[XCI-APP-V2][NCM-DIAG] tid=0x%016llX PATCH sid=%u id=0x%016llX ver=%u",
                                   (unsigned long long)app_id, (unsigned)storages[si],
                                   (unsigned long long)meta_keys[k].key.id, (unsigned)meta_keys[k].key.version);
                            if (!best_patch_valid[gi] || meta_keys[k].key.version >= best_patch_ver[gi]) {
                                best_patch_valid[gi] = true;
                                best_patch_ver[gi]   = meta_keys[k].key.version;
                                cat->games[gi].has_installed_update = true;
                                if (!cat->games[gi].is_usb && storages[si] == NcmStorageId_SdCard) {
                                    uint64_t extra_sz = sumInstalledContentMetaSize(&db, &meta_keys[k].key);
                                    if (cat->games[gi].display_total_bytes <= UINT64_MAX - extra_sz) {
                                        cat->games[gi].display_total_bytes += extra_sz;
                                    }
                                }
                                if (cs_ok) {
                                    char pver[32];
                                    if (readDisplayVersionFromInstalledPatch(&db, &cs, &meta_keys[k].key,
                                                                             nacp_tmp, pver, sizeof(pver))) {
                                        /* Solo reemplazar si el parche instalado en SD/NAND es igual o mas reciente que el Super-XCI */
                                        if (compareVersionTags(pver, cat->games[gi].update_version) >= 0) {
                                            snprintf(cat->games[gi].update_version,
                                                     sizeof(cat->games[gi].update_version),
                                                     "%s", pver);
                                        }
                                        got_patch_disp_ver[gi] = true;
                                    }
                                }
                            }
                        }
                    }
                }

                /* 2. DLC instalados (NcmContentMetaType_AddOnContent = 0x82) */
                total = 0;
                written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&db, &total, &written,
                                                                      meta_keys, kMaxMetaKeys,
                                                                      NcmContentMetaType_AddOnContent))) {
                    for (s32 k = 0; k < written; k++) {
                        uint64_t app_id = meta_keys[k].application_id & ~0xFFFULL;
                        if (app_id == 0) app_id = meta_keys[k].key.id & ~0xFFFULL;
                        for (int gi = 0; gi < cat->count; gi++) {
                            if (base_ids[gi] == 0 || base_ids[gi] != app_id) continue;
                            uint32_t prev_cnt = dlc_seen_cnt[gi];
                            addUniqueDlcId(dlc_seen[gi], &dlc_seen_cnt[gi], kMaxDlcPerGame, meta_keys[k].key.id);
                            if (dlc_seen_cnt[gi] > prev_cnt && !cat->games[gi].is_usb && storages[si] == NcmStorageId_SdCard) {
                                uint64_t extra_sz = sumInstalledContentMetaSize(&db, &meta_keys[k].key);
                                if (cat->games[gi].display_total_bytes <= UINT64_MAX - extra_sz) {
                                    cat->games[gi].display_total_bytes += extra_sz;
                                }
                            }
                        }
                    }
                }

                if (cs_ok) ncmContentStorageClose(&cs);
                ncmContentMetaDatabaseClose(&db);
            }

            for (int gi = 0; gi < cat->count; gi++) {
                if (dlc_seen_cnt[gi] > 0) {
                    cat->games[gi].has_dlc = true;
                    if (dlc_seen_cnt[gi] > cat->games[gi].dlc_count) {
                        cat->games[gi].dlc_count = dlc_seen_cnt[gi];
                    }
                }
            }
        }
        free(dlc_seen);
        free(nacp_tmp);
        free(meta_keys);
    }

    /* 3. Verificacion cruzada y respaldo via ns (display_version + AddOnContent/Patch status + diagnostico ApplicationRecord) */
    if (any_valid_tid && R_SUCCEEDED(ns_rc)) {
        NsApplicationContentMetaStatus *statuses =
            (NsApplicationContentMetaStatus *)calloc(64, sizeof(NsApplicationContentMetaStatus));
        NsApplicationRecord *app_recs =
            (NsApplicationRecord *)calloc(256, sizeof(NsApplicationRecord));
        s32 rec_cnt = 0;
        if (app_recs) {
            if (R_FAILED(nsListApplicationRecord(app_recs, 256, 0, &rec_cnt))) {
                rec_cnt = 0;
            }
        }
        NsApplicationControlData *ns_ctrl = NULL;

        if (statuses) {
            for (int gi = 0; gi < cat->count; gi++) {
                if (base_ids[gi] == 0) continue;
                VgcV2GameEntry *g = &cat->games[gi];
                s32 out_cnt = 0;
                if (R_SUCCEEDED(nsListApplicationContentMetaStatus(base_ids[gi], 0, statuses, 64, &out_cnt))) {
                    uint32_t ns_dlc = 0;
                    for (s32 s = 0; s < out_cnt; s++) {
                        if (statuses[s].meta_type == NcmContentMetaType_Patch) {
                            g->has_installed_update = true;
                            if (!best_patch_valid[gi] || statuses[s].version > best_patch_ver[gi]) {
                                best_patch_valid[gi] = true;
                                best_patch_ver[gi]   = statuses[s].version;
                            }
                        } else if (statuses[s].meta_type == NcmContentMetaType_AddOnContent) {
                            ns_dlc++;
                        }
                    }
                    if (ns_dlc > 0) {
                        g->has_dlc = true;
                        if (ns_dlc > g->dlc_count) g->dlc_count = ns_dlc;
                    }
                    if (out_cnt > 0 && (base_ids[gi] == 0x0100152000022000ULL || out_cnt >= 2)) {
                        int rec_ev = -1, rec_attr = -1;
                        if (app_recs) {
                            for (s32 r = 0; r < rec_cnt; r++) {
                                if (app_recs[r].application_id == base_ids[gi]) {
                                    rec_ev   = (int)app_recs[r].last_event;
                                    rec_attr = (int)app_recs[r].attributes;
                                    break;
                                }
                            }
                        }
                        char diag_buf[220];
                        int pos = snprintf(diag_buf, sizeof(diag_buf),
                                           "tid=0x%016llX rec(ev=%d,attr=0x%02X) cnt=%d:",
                                           (unsigned long long)base_ids[gi], rec_ev,
                                           rec_attr >= 0 ? (unsigned)rec_attr : 0xFFu, (int)out_cnt);
                        s32 show_n = (out_cnt > 6) ? 6 : out_cnt;
                        for (s32 s = 0; s < show_n && pos > 0 && pos < (int)sizeof(diag_buf) - 36; s++) {
                            pos += snprintf(diag_buf + pos, sizeof(diag_buf) - (size_t)pos,
                                            " [t=0x%02X sid=%u v=%u rc=%u]",
                                            (unsigned)statuses[s].meta_type,
                                            (unsigned)statuses[s].storageID,
                                            (unsigned)statuses[s].version,
                                            (unsigned)statuses[s].rights_check);
                        }
                        vgcLog("[XCI-APP-V2][NS-DIAG] %s", diag_buf);
                    }
                }

                /* Solo consultar nsGetApplicationControlData si hay un parche REAL instalado en SD/NAND sin version
                 * NCM o si falta NACP real; nunca degradar la version mas alta ya extraida de un Super-XCI (ej. MK8 v4.0.0 -> v1.0.0). */
                if ((best_patch_valid[gi] && !got_patch_disp_ver[gi]) || !g->has_real_nacp) {
                    if (!ns_ctrl) {
                        ns_ctrl = (NsApplicationControlData *)malloc(sizeof(NsApplicationControlData));
                    }
                    if (ns_ctrl) {
                        u64 actual_sz = 0;
                        Result crc = 1;
                        if (hosversionAtLeast(19, 0, 0)) {
                            u32 unk = 0;
                            crc = nsGetApplicationControlData2(NsApplicationControlSource_Storage,
                                                               base_ids[gi], ns_ctrl, sizeof(*ns_ctrl),
                                                               0xFF, 0, &actual_sz, &unk);
                        }
                        if (R_FAILED(crc)) {
                            crc = nsGetApplicationControlData(NsApplicationControlSource_Storage,
                                                              base_ids[gi], ns_ctrl, sizeof(*ns_ctrl),
                                                              &actual_sz);
                        }
                        if (R_SUCCEEDED(crc) && actual_sz >= sizeof(NacpStruct) &&
                            ns_ctrl->nacp.display_version[0] != '\0') {
                            char ns_ver[32];
                            formatCleanVersionTag(ns_ver, sizeof(ns_ver), ns_ctrl->nacp.display_version);
                            if (!g->has_real_nacp || compareVersionTags(ns_ver, g->update_version) > 0) {
                                snprintf(g->update_version, sizeof(g->update_version), "%s", ns_ver);
                            }
                            got_patch_disp_ver[gi] = true;
                        }
                    }
                }

                if (best_patch_valid[gi]) {
                    g->current_cnmt_ver = best_patch_ver[gi];
                }

                if (best_patch_valid[gi] && !got_patch_disp_ver[gi] && best_patch_ver[gi] >= 0x10000u) {
                    if (strcmp(g->update_version, "v1.0.0") == 0) {
                        snprintf(g->update_version, sizeof(g->update_version),
                                 "v%u", (unsigned)(best_patch_ver[gi] >> 16));
                    }
                }
            }
        }
        free(ns_ctrl);
        free(app_recs);
        free(statuses);
    }

    for (int gi = 0; gi < cat->count; gi++) {
        if (best_patch_valid[gi] && cat->games[gi].current_cnmt_ver == 0) {
            cat->games[gi].current_cnmt_ver = best_patch_ver[gi];
        }
        const VgcV2GameEntry *g = &cat->games[gi];
        vgcLog("[XCI-APP-V2][META] '%s' tid=0x%016llX base='%s' upd='%s' cnmt=%u inst_upd=%d dlc=%d(%u)",
               g->title_name, (unsigned long long)base_ids[gi], g->version, g->update_version,
               (unsigned)g->current_cnmt_ver, g->has_installed_update ? 1 : 0,
               g->has_dlc ? 1 : 0, (unsigned)g->dlc_count);
    }

    if (R_SUCCEEDED(ns_rc))  nsExit();
    if (R_SUCCEEDED(ncm_rc)) ncmExit();
#endif

    applyLocalVersionsDatabase(cat);
}

static void extractControlNcaMetadataAndCover(const VgcContext *ctx, VgcV2GameEntry *g, bool force_refresh_cache) {
    if (!ctx || !g || !ctx->has_secure_partition || !g->cover_rgba) return;

    mkdir("sdmc:/atmosphere", 0777);
    mkdir("sdmc:/atmosphere/vgc_cache", 0777);
    mkdir("sdmc:/atmosphere/vgc_cache/covers", 0777);

    const VgcPartitionInfo *sec = &ctx->partitions[ctx->secure_partition_idx];
    if (!sec->files || sec->num_files == 0) return;

    uint32_t cnmt_count = 0;
    for (uint32_t i = 0; i < sec->num_files; i++) {
        if (strstr(sec->files[i].name, ".cnmt.nca") != NULL) cnmt_count++;
    }
    bool is_multi_content = (cnmt_count >= 2);

    /* Clave unica derivada del contenido XCI (evita colisiones cuando Super-XCIs fusionados comparten package_id) */
    uint64_t cache_key = vgcComputeContentCacheKey(ctx);
    char cache_path[256];
    snprintf(cache_path, sizeof(cache_path), "sdmc:/atmosphere/vgc_cache/covers/K%016llX.vgcc",
             (unsigned long long)cache_key);

    /* 1. Leer cache VGCB compartida con xci_loader v1 */
    if (!force_refresh_cache) {
        FILE *cf = fopen(cache_path, "rb");
        if (cf) {
            VgcCoverCacheFile *cached = (VgcCoverCacheFile *)malloc(sizeof(VgcCoverCacheFile));
            if (cached) {
                size_t rb = fread(cached, 1, sizeof(VgcCoverCacheFile), cf);
                if (rb == sizeof(VgcCoverCacheFile) &&
                    cached->magic == VGC_COVER_CACHE_MAGIC &&
                    cached->package_id == cache_key &&
                    cached->has_real_cover) {
                    if (cached->title_id != 0) g->title_id = cached->title_id;
                    if (cached->title_name[0]) cleanUtf8Title(g->title_name, sizeof(g->title_name), cached->title_name);
                    if (cached->publisher[0])  cleanUtf8Title(g->publisher,  sizeof(g->publisher),  cached->publisher);
                    if (cached->version[0])    cleanUtf8Title(g->version,    sizeof(g->version),    cached->version);
                    g->has_real_nacp  = (cached->has_real_nacp != 0);
                    memcpy(g->cover_rgba, cached->cover_rgba, VGC_V2_COVER_SIZE * VGC_V2_COVER_SIZE * sizeof(uint32_t));
                    g->has_real_cover = true;

                    bool has_meta_v2 = ((cached->reserved & VGC_CACHE_FLAG_META_V2) != 0);
                    bool has_meta_v3 = ((cached->reserved & VGC_CACHE_FLAG_META_V3) != 0);
                    bool garbled_title = isLikelyGarbledCachedTitle(g->title_name);
                    if (has_meta_v2) {
                        if (cached->reserved & VGC_CACHE_FLAG_EMB_PATCH) {
                            g->has_installed_update = true;
                        }
                        uint32_t emb_dlc = (uint32_t)(cached->reserved & VGC_CACHE_MASK_EMB_DLC);
                        if (emb_dlc > 0) {
                            g->has_dlc   = true;
                            g->dlc_count = emb_dlc;
                        }
                    }

                    free(cached);
                    fclose(cf);
                    /* Si el titulo cacheado corresponde a basura de un NACP comprimido previo o falta META_V3, re-escanear */
                    if (garbled_title) {
                        g->has_real_nacp = false;
                    } else if (!is_multi_content || has_meta_v3) {
                        return;
                    }
                } else {
                    free(cached);
                    fclose(cf);
                }
            } else {
                fclose(cf);
            }
        }
    }

    /* 2. Portada .jpg externa opcional (misma ruta que v1) */
    char ext_jpg[540];
    size_t plen = strlen(g->path);
    if (!g->has_real_cover && !g->is_usb && plen > 4) {
        snprintf(ext_jpg, sizeof(ext_jpg), "%.*s.jpg", (int)(plen - 4), g->path);
        if (tryLoadExternalJpegCover(ext_jpg, g->cover_rgba)) {
            g->has_real_cover = true;
        }
    }
    if (!g->has_real_cover) {
        snprintf(ext_jpg, sizeof(ext_jpg), "sdmc:/switch/xci_loader/covers/%s.jpg", g->title_name);
        if (tryLoadExternalJpegCover(ext_jpg, g->cover_rgba)) {
            g->has_real_cover = true;
        }
    }

#ifdef __SWITCH__
    /* 3. Extraer control.nacp + icon_*.dat desde Control NCA via fsp-srv (fs.mitm nativo) */
    const char *probe_sd_path  = "sdmc:/atmosphere/vgc_cache/_probe_ctrl.nca";
    const char *probe_fsp_path = "@Sdcard:/atmosphere/vgc_cache/_probe_ctrl.nca";

    uint8_t *io_buf = (uint8_t *)malloc(0x20000);
    if (io_buf) {
        bool have_best_ver = false;
        char best_ver[32];
        best_ver[0] = '\0';
        uint32_t ctrl_ncas_found = 0;
        uint64_t emb_dlc_seen[256];
        uint32_t emb_dlc_cnt = 0;
        memset(emb_dlc_seen, 0, sizeof(emb_dlc_seen));

        for (uint32_t i = 0; i < sec->num_files; i++) {
            const VgcFileEntryInfo *fe = &sec->files[i];
            if (fe->size < 1024 || fe->size > (32ULL * 1024ULL * 1024ULL)) continue;
            bool is_cnmt = (strstr(fe->name, ".cnmt.nca") != NULL);

            if (!is_cnmt) {
                if (!is_multi_content && g->has_real_nacp && g->has_real_cover) continue;
                /* En Super-XCI, todos los Control NCA reales son <= 8 MB (evita copiar HtmlDoc grandes de 10-32 MB). */
                if (is_multi_content && g->has_real_nacp && g->has_real_cover && fe->size > (8ULL * 1024ULL * 1024ULL)) continue;
            }

            FILE *pf = fopen(probe_sd_path, "wb");
            if (!pf) continue;
            uint64_t copied = 0;
            bool copy_ok = true;
            while (copied < fe->size) {
                size_t chunk = (fe->size - copied > 0x20000) ? 0x20000 : (size_t)(fe->size - copied);
                if (vgcReadAbsoluteBytes(ctx, fe->offset + copied, io_buf, chunk) != VGC_OK ||
                    fwrite(io_buf, 1, chunk, pf) != chunk) {
                    copy_ok = false;
                    break;
                }
                copied += chunk;
            }
            fflush(pf);
            fclose(pf);
            if (!copy_ok) {
                remove(probe_sd_path);
                continue;
            }

            u64 real_prog_id = 0;
            Result pid_rc = fsGetProgramId(&real_prog_id, probe_fsp_path, FsContentAttributes_None);
            bool valid_pid = (R_SUCCEEDED(pid_rc) && isValidAppTitleId(real_prog_id));
            uint64_t pid_low = real_prog_id & 0xFFFULL;
            bool is_patch_nca = (valid_pid && pid_low == 0x800ULL);
            bool is_dlc_nca   = (valid_pid && pid_low != 0x000ULL && pid_low != 0x800ULL);

            if (valid_pid) {
                if (pid_low == 0x000ULL) {
                    g->title_id = real_prog_id;
                } else if (!isValidAppTitleId(g->title_id)) {
                    g->title_id = real_prog_id & ~0xFFFULL;
                }
            }

            if (is_cnmt) {
                if (is_patch_nca) {
                    g->has_installed_update = true;
                } else if (is_dlc_nca) {
                    addUniqueDlcId(emb_dlc_seen, &emb_dlc_cnt, 256, real_prog_id);
                    g->has_dlc = true;
                    if (emb_dlc_cnt > g->dlc_count) g->dlc_count = emb_dlc_cnt;
                }
                remove(probe_sd_path);
                continue;
            }

            /* Omitir montaje de ContentControl sobre NCAs de DLC o si es XCI simple y ya tenemos NACP+portada.
             * En Super-XCI, los Control NCA del Update llevan Base ProgramId (...000), NO ...800, asi que debemos
             * inspeccionar todos los candidatos para quedarnos con la version mas reciente (ej. TotK v1.4.2, MK8 v4.0.0). */
            if (is_dlc_nca || (!is_multi_content && g->has_real_nacp && g->has_real_cover)) {
                remove(probe_sd_path);
                continue;
            }

            FsFileSystem ctrl_fs;
            Result mount_rc = fsOpenFileSystemWithId(&ctrl_fs, real_prog_id, FsFileSystemType_ContentControl,
                                                     probe_fsp_path, FsContentAttributes_None);
            if (R_FAILED(mount_rc) && real_prog_id != 0) {
                mount_rc = fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentControl,
                                                  probe_fsp_path, FsContentAttributes_None);
            }

            if (R_SUCCEEDED(mount_rc)) {
                ctrl_ncas_found++;
                bool is_newer_ctrl = (!have_best_ver);
                FsFile nacp_f;
                if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, "/control.nacp", FsOpenMode_Read, &nacp_f))) {
                    NacpStruct *nacp = (NacpStruct *)malloc(sizeof(NacpStruct));
                    if (nacp) {
                        u64 nacp_read = 0;
                        if (R_SUCCEEDED(fsFileRead(&nacp_f, 0, nacp, sizeof(NacpStruct), FsReadOption_None, &nacp_read)) &&
                            nacp_read == sizeof(NacpStruct)) {
                            char cand_ver[32];
                            formatCleanVersionTag(cand_ver, sizeof(cand_ver), nacp->display_version);
                            is_newer_ctrl = (!have_best_ver || compareVersionTags(cand_ver, best_ver) > 0);
                            if (is_newer_ctrl) {
                                snprintf(best_ver, sizeof(best_ver), "%s", cand_ver);
                                snprintf(g->version, sizeof(g->version), "%s", cand_ver);
                                have_best_ver = true;
                            }
                            char nacp_name[sizeof(g->title_name)];
                            char nacp_author[sizeof(g->publisher)];
                            if (extractBestNacpTitle(nacp, nacp_name, sizeof(nacp_name),
                                                     nacp_author, sizeof(nacp_author)) &&
                                (!g->has_real_nacp || is_newer_ctrl)) {
                                snprintf(g->title_name, sizeof(g->title_name), "%s", nacp_name);
                                if (nacp_author[0]) {
                                    snprintf(g->publisher, sizeof(g->publisher), "%s", nacp_author);
                                }
                                g->has_real_nacp = true;
                            }
                            if (is_multi_content && (ctrl_ncas_found >= 2 || compareVersionTags(best_ver, "v1.0.0") > 0)) {
                                g->has_installed_update = true;
                            }
                            if (nacp->save_data_owner_id != 0 && isValidAppTitleId(nacp->save_data_owner_id)) {
                                g->title_id = nacp->save_data_owner_id & ~0xFFFULL;
                            } else if (nacp->presence_group_id != 0 && isValidAppTitleId(nacp->presence_group_id)) {
                                g->title_id = nacp->presence_group_id & ~0xFFFULL;
                            }
                        }
                        free(nacp);
                    }
                    fsFileClose(&nacp_f);
                }

                char found_icon_path[300] = "";
                s64 found_icon_sz = 0;
                nj_result_t nj_rc = NJ_NOT_JPEG;
                if (!g->has_real_cover || is_newer_ctrl) {
                    static const char *icon_candidates[] = {
                        "/icon_LatinAmericanSpanish.dat",
                        "/icon_Spanish.dat",
                        "/icon_AmericanEnglish.dat",
                        "/icon_BritishEnglish.dat",
                        "/icon_Japanese.dat",
                        "/icon_French.dat",
                        "/icon_German.dat",
                        "/icon_Italian.dat"
                    };
                    for (size_t ic = 0; ic < sizeof(icon_candidates) / sizeof(icon_candidates[0]); ic++) {
                        FsFile tf;
                        if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, icon_candidates[ic], FsOpenMode_Read, &tf))) {
                            fsFileClose(&tf);
                            strncpy(found_icon_path, icon_candidates[ic], sizeof(found_icon_path) - 1);
                            break;
                        }
                    }
                    if (!found_icon_path[0]) {
                        FsDir root_dir;
                        if (R_SUCCEEDED(fsFsOpenDirectory(&ctrl_fs, "/", FsDirOpenMode_ReadFiles, &root_dir))) {
                            FsDirectoryEntry dent;
                            s64 total_ent = 0;
                            while (R_SUCCEEDED(fsDirRead(&root_dir, &total_ent, 1, &dent)) && total_ent == 1) {
                                if (strncmp(dent.name, "icon_", 5) == 0 && strstr(dent.name, ".dat") != NULL) {
                                    snprintf(found_icon_path, sizeof(found_icon_path), "/%.290s", dent.name);
                                    break;
                                }
                            }
                            fsDirClose(&root_dir);
                        }
                    }
                    if (found_icon_path[0]) {
                        FsFile icf;
                        if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, found_icon_path, FsOpenMode_Read, &icf))) {
                            if (R_SUCCEEDED(fsFileGetSize(&icf, &found_icon_sz)) && found_icon_sz > 32 && found_icon_sz <= 1024 * 1024) {
                                uint8_t *jpg_buf = (uint8_t *)malloc((size_t)found_icon_sz);
                                if (jpg_buf) {
                                    u64 jread = 0;
                                    if (R_SUCCEEDED(fsFileRead(&icf, 0, jpg_buf, (size_t)found_icon_sz, FsReadOption_None, &jread)) &&
                                        jread == (u64)found_icon_sz) {
                                        nj_rc = decodeJpegToCover(jpg_buf, (size_t)jread, g->cover_rgba);
                                        if (nj_rc == NJ_OK) {
                                            g->has_real_cover = true;
                                        }
                                    }
                                    free(jpg_buf);
                                }
                            }
                            fsFileClose(&icf);
                        }
                    }
                }

                vgcLog("[XCI-APP-V2][COVER] %s: pid=0x%016llX patch=%d nacp=%d ver='%s' title='%s' icon='%s' sz=%lld nj_rc=%d cover=%d",
                       fe->name, (unsigned long long)real_prog_id, is_patch_nca ? 1 : 0, g->has_real_nacp ? 1 : 0,
                       g->version, g->title_name, found_icon_path, (long long)found_icon_sz, (int)nj_rc, g->has_real_cover ? 1 : 0);

                fsFsClose(&ctrl_fs);
            }

            remove(probe_sd_path);
            if (!is_multi_content && g->has_real_nacp && g->has_real_cover) {
                break;
            }
        }
        free(io_buf);
    }
#endif

    /* 4. Guardar en cache SD v2 ('VGCB') compartida si se extrajo caratula real */
    if (g->has_real_cover) {
        VgcCoverCacheFile *out_cache = (VgcCoverCacheFile *)calloc(1, sizeof(VgcCoverCacheFile));
        if (out_cache) {
            uint16_t meta_flags = VGC_CACHE_FLAG_META_V2 | VGC_CACHE_FLAG_META_V3;
            if (g->has_installed_update) meta_flags |= VGC_CACHE_FLAG_EMB_PATCH;
            uint32_t emb_dlc_clamped = (g->dlc_count > 255u) ? 255u : g->dlc_count;
            meta_flags |= (uint16_t)(emb_dlc_clamped & VGC_CACHE_MASK_EMB_DLC);

            out_cache->magic          = VGC_COVER_CACHE_MAGIC;
            out_cache->package_id     = cache_key;
            out_cache->title_id       = g->title_id;
            out_cache->has_real_cover = 1;
            out_cache->has_real_nacp  = g->has_real_nacp ? 1 : 0;
            out_cache->reserved       = meta_flags;
            strncpy(out_cache->title_name, g->title_name, sizeof(out_cache->title_name) - 1);
            strncpy(out_cache->publisher,  g->publisher,  sizeof(out_cache->publisher) - 1);
            strncpy(out_cache->version,    g->version,    sizeof(out_cache->version) - 1);
            memcpy(out_cache->cover_rgba, g->cover_rgba, VGC_V2_COVER_SIZE * VGC_V2_COVER_SIZE * sizeof(uint32_t));
            FILE *wf = fopen(cache_path, "wb");
            if (wf) {
                fwrite(out_cache, 1, sizeof(VgcCoverCacheFile), wf);
                fflush(wf);
                fclose(wf);
            }
            free(out_cache);
        }
    }
}

void vgcV2CatalogInit(VgcV2Catalog *cat) {
    if (!cat) return;
    memset(cat, 0, sizeof(VgcV2Catalog));
}

static void unmountAllUsbDevoptabs(void);

void vgcV2CatalogFree(VgcV2Catalog *cat) {
    if (!cat) return;
    for (int i = 0; i < cat->count; i++) {
        free(cat->games[i].cover_rgba);
        free(cat->games[i].cart_sprite);
        cat->games[i].cover_rgba  = NULL;
        cat->games[i].cart_sprite = NULL;
    }
    cat->count     = 0;
    cat->sd_count  = 0;
    cat->usb_count = 0;
    unmountAllUsbDevoptabs();
}

static bool isDuplicatePath(const VgcV2Catalog *cat, const char *path) {
    for (int i = 0; i < cat->count; i++) {
        if (strcasecmp(cat->games[i].path, path) == 0) {
            return true;
        }
    }
    return false;
}

static int compareGamesByTitle(const void *a, const void *b) {
    const VgcV2GameEntry *ga = (const VgcV2GameEntry *)a;
    const VgcV2GameEntry *gb = (const VgcV2GameEntry *)b;
    return strcasecmp(ga->title_name, gb->title_name);
}

static void addGameEntryFromPath(VgcV2Catalog *cat, const char *full_path, const char *display_filename,
                                 bool is_xc0, bool is_usb, uint8_t usb_fs_type,
                                 const char *usb_vol_label, uint64_t fallback_size,
                                 bool force_refresh_cache, VgcV2ProgressCb cb, void *userdata) {
    if (cat->count >= VGC_V2_MAX_GAMES || isDuplicatePath(cat, full_path)) return;

    VgcV2GameEntry *g = &cat->games[cat->count];
    memset(g, 0, sizeof(VgcV2GameEntry));
    strncpy(g->path, full_path, sizeof(g->path) - 1);
    cleanUtf8Title(g->filename, sizeof(g->filename), display_filename);
    g->is_usb      = is_usb;
    g->usb_fs_type = usb_fs_type;
    if (usb_vol_label && usb_vol_label[0]) {
        cleanUtf8Title(g->usb_vol_label, sizeof(g->usb_vol_label), usb_vol_label);
    }
    g->is_split = (!is_usb && is_xc0);

    cleanUtf8Title(g->title_name, sizeof(g->title_name), display_filename);
    size_t tlen = strlen(g->title_name);
    if (tlen > 4) g->title_name[tlen - 4] = '\0';

    strncpy(g->publisher, "Nintendo Switch", sizeof(g->publisher) - 1);
    strncpy(g->version,   "v1.0.0", sizeof(g->version) - 1);

    g->cover_rgba = (uint32_t *)calloc(VGC_V2_COVER_SIZE * VGC_V2_COVER_SIZE, sizeof(uint32_t));

    if (cb) {
        char prog_msg[200];
        snprintf(prog_msg, sizeof(prog_msg), "Cargando %s (%d): %s...",
                 is_usb ? "USB" : "microSD", cat->count + 1, g->title_name);
        cb(prog_msg, userdata);
    }

    VgcContext ctx;
    VgcResult open_res = vgcOpen(&ctx, g->path);
    g->parse_error = (int)open_res;
    if (open_res == VGC_OK) {
        VgcGameMetadata meta;
        vgcExtractMetadata(&ctx, &meta);
        g->size_bytes      = ctx.total_xci_size;
        g->package_id      = meta.package_id;
        g->title_id        = meta.title_id;
        g->partition_count = meta.partition_count;
        g->nca_count       = meta.nca_count;
        g->rom_size_code   = meta.rom_size_code;
        g->valid_xci       = ctx.has_secure_partition;

        extractControlNcaMetadataAndCover(&ctx, g, force_refresh_cache);
        vgcClose(&ctx);
    } else {
        g->valid_xci = false;
        if (!is_usb) {
            struct stat st;
            if (stat(g->path, &st) == 0) {
                g->size_bytes = (uint64_t)st.st_size;
            }
        } else {
            g->size_bytes = fallback_size;
        }
        vgcLog("[XCI-APP-V2][WARN] No se pudo abrir XCI [%s] '%s' (err=%d)",
               is_usb ? "USB" : "SD", g->path, g->parse_error);
    }

    formatCartridgeCode(g);
    cat->count++;
}

static void scanGamesDirectoryDepth(VgcV2Catalog *cat, const char *dir_path, int max_subdir_depth,
                                    bool force_refresh_cache, VgcV2ProgressCb cb, void *userdata) {
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && cat->count < VGC_V2_MAX_GAMES) {
        if (ent->d_name[0] == '.') continue;

        char full_path[512];
        if (strcmp(dir_path, "sdmc:/") == 0) {
            snprintf(full_path, sizeof(full_path), "sdmc:/%s", ent->d_name);
        } else {
            snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, ent->d_name);
        }

        size_t len = strlen(ent->d_name);
        bool is_xci = (len > 4 && strcasecmp(ent->d_name + len - 4, ".xci") == 0);
        bool is_xc0 = (len > 4 && strcasecmp(ent->d_name + len - 4, ".xc0") == 0);

        if (is_xci || is_xc0) {
            addGameEntryFromPath(cat, full_path, ent->d_name, is_xc0, false,
                                 VGC_USB_FS_NONE, NULL, 0, force_refresh_cache, cb, userdata);
        } else if (max_subdir_depth > 0) {
            struct stat st;
            if (stat(full_path, &st) == 0 && S_ISDIR(st.st_mode)) {
                scanGamesDirectoryDepth(cat, full_path, max_subdir_depth - 1,
                                        force_refresh_cache, cb, userdata);
            }
        }
    }
    closedir(d);
}

static void scanGamesDirectory(VgcV2Catalog *cat, const char *dir_path, bool force_refresh_cache,
                               VgcV2ProgressCb cb, void *userdata) {
    int depth = (strcmp(dir_path, "sdmc:/") == 0) ? 0 : 1;
    scanGamesDirectoryDepth(cat, dir_path, depth, force_refresh_cache, cb, userdata);
}

static void requestFsMitmUsbRescan(void) {
#ifdef __SWITCH__
    VgcUsbStateFile cur_st;
    memset(&cur_st, 0, sizeof(cur_st));
    if (!readUsbStateFile(&cur_st) || !cur_st.device_connected || !cur_st.has_usable_usb) {
        return;
    }
    uint32_t vcnt = cur_st.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;
    bool committed[VGC_USB_MAX_VOLUMES] = { false };

    for (uint32_t i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &cur_st.volumes[i];
        if (!v->usable || v->mount_name[0] == '\0') continue;
        if (v->fs_type != VGC_USB_FS_EXFAT && v->fs_type != VGC_USB_FS_NTFS) continue;

        int vol_idx = (v->mount_name[3] >= '0' && v->mount_name[3] <= '7') ? (v->mount_name[3] - '0') : (int)i;
        if (vol_idx < 0 || vol_idx >= VGC_USB_MAX_VOLUMES || committed[vol_idx]) continue;

        char fsp_path[FS_MAX_PATH];
        memset(fsp_path, 0, sizeof(fsp_path));
        snprintf(fsp_path, sizeof(fsp_path), "@Usb%d:/", vol_idx);

        FsFileSystem usb_fs;
        memset(&usb_fs, 0, sizeof(usb_fs));
        Result rc = fsOpenFileSystemWithId(&usb_fs, 0, FsFileSystemType_ContentData,
                                           fsp_path, FsContentAttributes_None);
        if (R_SUCCEEDED(rc)) {
            fsFsCommit(&usb_fs);
            fsFsClose(&usb_fs);
            committed[vol_idx] = true;
        }
    }
#endif
}

static void scanUsbGamesFromState(VgcV2Catalog *cat, bool force_refresh_cache,
                                  VgcV2ProgressCb cb, void *userdata) {
    memset(&cat->usb_state, 0, sizeof(cat->usb_state));
    cat->usb_state_valid = readUsbStateFile(&cat->usb_state);
    if (!cat->usb_state_valid) {
        vgcLog("[XCI-APP-V2][USB] vgc_usb_state.bin aun no disponible.");
        return;
    }

    cat->last_usb_gen = cat->usb_state.generation;
    vgcLog("[XCI-APP-V2][USB] Snapshot gen=%u ready=%u conn=%u usable=%u fat32=%u vols=%u xcis=%u",
           cat->usb_state.generation, cat->usb_state.usb_service_ready, cat->usb_state.device_connected,
           cat->usb_state.has_usable_usb, cat->usb_state.has_fat32_usb,
           cat->usb_state.volume_count, cat->usb_state.file_count);

    if (!cat->usb_state.has_usable_usb) {
        return;
    }

    uint32_t fcnt = cat->usb_state.file_count;
    if (fcnt > VGC_USB_MAX_FILES) fcnt = VGC_USB_MAX_FILES;
    for (uint32_t i = 0; i < fcnt && cat->count < VGC_V2_MAX_GAMES; i++) {
        const VgcUsbFileEntry *fe = &cat->usb_state.files[i];
        if (fe->fs_type != VGC_USB_FS_EXFAT && fe->fs_type != VGC_USB_FS_NTFS) continue;
        size_t flen = strlen(fe->filename);
        if (flen <= 4 || strcasecmp(fe->filename + flen - 4, ".xci") != 0) continue;

        const char *vol_lbl = NULL;
        if (fe->vol_index < VGC_USB_MAX_VOLUMES && cat->usb_state.volumes[fe->vol_index].label[0]) {
            vol_lbl = cat->usb_state.volumes[fe->vol_index].label;
        }
        addGameEntryFromPath(cat, fe->path, fe->filename, false, true,
                             fe->fs_type, vol_lbl, fe->size_bytes, force_refresh_cache, cb, userdata);
    }
}

static bool isPosixDeviceRegistered(const char *path) {
    if (!path || !path[0]) return false;
#ifdef __SWITCH__
    if (strchr(path, ':') == NULL) return true;
    int dev = FindDevice(path);
    return (dev >= 0 && devoptab_list[dev] != NULL);
#else
    return true;
#endif
}

static bool queryPathStatvfsSafe(const char *path, uint64_t *out_total, uint64_t *out_free) {
    if (!path || !path[0] || !out_total || !out_free) return false;
    if (!isPosixDeviceRegistered(path)) return false;
    struct statvfs stv;
    memset(&stv, 0, sizeof(stv));
    if (statvfs(path, &stv) != 0) return false;

    uint64_t block_sz = (stv.f_frsize > 0) ? (uint64_t)stv.f_frsize : (uint64_t)stv.f_bsize;
    uint64_t blocks   = (uint64_t)stv.f_blocks;
    uint64_t free_blk = (stv.f_bavail > 0) ? (uint64_t)stv.f_bavail : (uint64_t)stv.f_bfree;
    if (block_sz == 0 || blocks == 0) return false;
    if (blocks > UINT64_MAX / block_sz) return false;

    uint64_t total = blocks * block_sz;
    uint64_t avail = (free_blk <= blocks) ? (free_blk * block_sz) : total;
    *out_total = total;
    *out_free  = avail;
    return true;
}

static void populateStorageInfo(VgcV2StorageInfo *out, bool connected, uint64_t total_bytes, uint64_t used_bytes) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->connected = connected;
    if (!connected || total_bytes == 0) {
        return;
    }
    if (used_bytes > total_bytes) used_bytes = total_bytes;
    out->has_space_info = true;
    out->total_bytes    = total_bytes;
    out->used_bytes     = used_bytes;
    out->free_bytes     = total_bytes - used_bytes;
    double ratio = (double)used_bytes / (double)total_bytes;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    out->used_ratio = (float)ratio;
}

bool vgcV2CanAccessUsb(const VgcV2Catalog *cat) {
    if (!cat) return false;
    if (!cat->usb_state_valid) return false;
    if (!cat->usb_state.device_connected || !cat->usb_state.has_usable_usb) return false;

    uint32_t vcnt = cat->usb_state.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;
    for (uint32_t i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &cat->usb_state.volumes[i];
        if (v->usable && v->mount_name[0] != '\0' &&
            (v->fs_type == VGC_USB_FS_EXFAT || v->fs_type == VGC_USB_FS_NTFS)) {
            return true;
        }
    }
    return false;
}

#ifdef __SWITCH__
static bool     s_usb_devoptab_mounted[VGC_USB_MAX_VOLUMES] = { false };
static uint32_t s_usb_devoptab_gen = 0;
static bool     s_usb_devoptab_any = false;
#endif

static void unmountAllUsbDevoptabs(void) {
#ifdef __SWITCH__
    for (int i = 0; i < VGC_USB_MAX_VOLUMES; i++) {
        if (s_usb_devoptab_mounted[i]) {
            char dev_name[16];
            snprintf(dev_name, sizeof(dev_name), "usb%d", i);
            fsdevUnmountDevice(dev_name);
            s_usb_devoptab_mounted[i] = false;
        }
    }
    s_usb_devoptab_any = false;
    s_usb_devoptab_gen = 0;
#endif
}

static void syncUsbDevoptabs(const VgcV2Catalog *cat) {
#ifdef __SWITCH__
    if (!cat || !vgcV2CanAccessUsb(cat)) {
        if (s_usb_devoptab_any) {
            unmountAllUsbDevoptabs();
        }
        return;
    }
    if (s_usb_devoptab_any && s_usb_devoptab_gen == cat->usb_state.generation) {
        return;
    }

    unmountAllUsbDevoptabs();
    uint32_t vcnt = cat->usb_state.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;

    for (uint32_t i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &cat->usb_state.volumes[i];
        if (!v->usable || v->mount_name[0] == '\0') continue;
        if (v->fs_type != VGC_USB_FS_EXFAT && v->fs_type != VGC_USB_FS_NTFS) continue;

        /* Extraer indice real del nombre "usbN:" */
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
            int mrc = fsdevMountDevice(dev_name, usb_fs);
            if (mrc >= 0) {
                s_usb_devoptab_mounted[vol_idx] = true;
                s_usb_devoptab_any = true;
                vgcLog("[XCI-APP-V2][USB-FS] Montado devoptab '%s:' (%s) para acceso POSIX R/W.",
                       dev_name, vgcUsbFsTypeToString(v->fs_type));
            } else {
                fsFsClose(&usb_fs);
                vgcLog("[XCI-APP-V2][USB-FS][WARN] fsdevMountDevice('%s') fallo (%d).", dev_name, mrc);
            }
        } else {
            vgcLog("[XCI-APP-V2][USB-FS][WARN] OpenFileSystemWithId('%s') fallo rc=0x%X.", fsp_path, rc);
        }
    }
    s_usb_devoptab_gen = cat->usb_state.generation;
#else
    (void)cat;
#endif
}

void vgcV2RefreshStorageStats(VgcV2Catalog *cat) {
    if (!cat) return;

    /* Sincronizar devoptab usb0: con el volumen USB activo antes de consultar statvfs */
    syncUsbDevoptabs(cat);

    /* 1. Consulta segura de espacio en microSD (sdmc:/) */
    {
        uint64_t sd_total = 0;
        uint64_t sd_free  = 0;
        bool sd_ok = queryPathStatvfsSafe("sdmc:/", &sd_total, &sd_free);
#ifdef __SWITCH__
        if (!sd_ok) {
            FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
            if (sd_fs) {
                s64 t_sz = 0, f_sz = 0;
                if (R_SUCCEEDED(fsFsGetTotalSpace(sd_fs, "/", &t_sz)) &&
                    R_SUCCEEDED(fsFsGetFreeSpace(sd_fs, "/", &f_sz)) &&
                    t_sz > 0) {
                    sd_total = (uint64_t)t_sz;
                    sd_free  = (f_sz > 0 && (uint64_t)f_sz <= sd_total) ? (uint64_t)f_sz : 0;
                    sd_ok = true;
                }
            }
        }
#endif
        if (sd_ok && sd_total > 0) {
            uint64_t sd_used = (sd_free <= sd_total) ? (sd_total - sd_free) : 0;
            populateStorageInfo(&cat->sd_storage, true, sd_total, sd_used);
        } else {
            memset(&cat->sd_storage, 0, sizeof(cat->sd_storage));
            cat->sd_storage.connected = true;
        }
    }

    /* 2. Consulta segura de espacio en USB: validar montaje antes de tocar cualquier ruta */
    if (!vgcV2CanAccessUsb(cat)) {
        memset(&cat->usb_storage, 0, sizeof(cat->usb_storage));
        return;
    }

    uint32_t vcnt = cat->usb_state.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;

    uint64_t usb_total = 0;
    uint64_t usb_used  = 0;
    bool     got_vfs   = false;

    /* Intentar statvfs solo en puntos de montaje verificados como usables */
    for (uint32_t i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &cat->usb_state.volumes[i];
        if (!v->usable || v->mount_name[0] == '\0') continue;
        if (v->fs_type != VGC_USB_FS_EXFAT && v->fs_type != VGC_USB_FS_NTFS) continue;

        char mount_root[32];
        size_t mlen = strnlen(v->mount_name, sizeof(v->mount_name));
        if (mlen == 0 || mlen >= 24) continue;
        if (v->mount_name[mlen - 1] == '/') {
            snprintf(mount_root, sizeof(mount_root), "%.*s", (int)mlen, v->mount_name);
        } else {
            snprintf(mount_root, sizeof(mount_root), "%.*s/", (int)mlen, v->mount_name);
        }

        uint64_t vt = 0, vf = 0;
        if (queryPathStatvfsSafe(mount_root, &vt, &vf) && vt > 0) {
            uint64_t vu = (vf <= vt) ? (vt - vf) : 0;
            if (usb_total <= UINT64_MAX - vt) usb_total += vt;
            if (usb_used  <= UINT64_MAX - vu) usb_used  += vu;
            got_vfs = true;
        }
    }

    /* Respaldo seguro desde metadatos verificados de fs.mitm (vgc_usb_state.bin) cuando USB no usa devoptab local */
    if (!got_vfs) {
        for (uint32_t i = 0; i < vcnt; i++) {
            const VgcUsbVolumeInfo *v = &cat->usb_state.volumes[i];
            if (!v->usable) continue;
            if (v->fs_type != VGC_USB_FS_EXFAT && v->fs_type != VGC_USB_FS_NTFS) continue;
            if (v->capacity_bytes > 0 && usb_total <= UINT64_MAX - v->capacity_bytes) {
                usb_total += v->capacity_bytes;
            }
        }
        uint32_t fcnt = cat->usb_state.file_count;
        if (fcnt > VGC_USB_MAX_FILES) fcnt = VGC_USB_MAX_FILES;
        for (uint32_t i = 0; i < fcnt; i++) {
            const VgcUsbFileEntry *fe = &cat->usb_state.files[i];
            if (fe->fs_type != VGC_USB_FS_EXFAT && fe->fs_type != VGC_USB_FS_NTFS) continue;
            if (fe->size_bytes > 0 && usb_used <= UINT64_MAX - fe->size_bytes) {
                usb_used += fe->size_bytes;
            }
        }
    }

    populateStorageInfo(&cat->usb_storage, true, usb_total, usb_used);
}

void vgcV2CatalogRescan(VgcV2Catalog *cat, bool force_refresh_cache, VgcV2ProgressCb cb, void *userdata) {
    if (!cat) return;
    vgcV2CatalogFree(cat);

#ifdef __SWITCH__
    fsdevCommitDevice("sdmc");
#endif

    scanGamesDirectory(cat, "sdmc:/games", force_refresh_cache, cb, userdata);
    scanGamesDirectory(cat, "sdmc:/xci",   force_refresh_cache, cb, userdata);
    scanGamesDirectory(cat, "sdmc:/",      force_refresh_cache, cb, userdata);
    cat->sd_count = cat->count;

    requestFsMitmUsbRescan();
    scanUsbGamesFromState(cat, force_refresh_cache, cb, userdata);
    cat->usb_count = cat->count - cat->sd_count;

    if (cat->count > 1) {
        qsort(cat->games, (size_t)cat->count, sizeof(VgcV2GameEntry), compareGamesByTitle);
    }

    enrichCatalogWithInstalledUpdatesAndDlc(cat);
    vgcV2RefreshStorageStats(cat);
    /* Las notificaciones de formato USB no compatible las gestiona el sistema nativo del sysmodulo */
    setStatus(cat, "", false);
}

bool vgcV2CatalogPollUsbHotplug(VgcV2Catalog *cat, int *selected_idx, VgcV2ProgressCb cb, void *userdata) {
    if (!cat) return false;
    uint32_t cur_gen = 0;
    bool has_usb_file = peekUsbStateGeneration(&cur_gen);
    if ((has_usb_file == cat->usb_state_valid) && (!has_usb_file || cur_gen == cat->last_usb_gen)) {
        return false;
    }

    char prev_path[512] = "";
    int sel = (selected_idx) ? *selected_idx : 0;
    if (cat->count > 0 && sel >= 0 && sel < cat->count) {
        strncpy(prev_path, cat->games[sel].path, sizeof(prev_path) - 1);
    }

    vgcLog("[XCI-APP-V2][USB] Cambio hot-plug detectado (valid=%d->%d, gen=%u->%u).",
           cat->usb_state_valid ? 1 : 0, has_usb_file ? 1 : 0, cat->last_usb_gen, cur_gen);

    if (cb) cb("Actualizando dispositivos USB...", userdata);
    vgcV2CatalogRescan(cat, false, cb, userdata);

    int new_sel = 0;
    if (prev_path[0]) {
        for (int i = 0; i < cat->count; i++) {
            if (strcasecmp(cat->games[i].path, prev_path) == 0) {
                new_sel = i;
                break;
            }
        }
    }
    if (selected_idx) *selected_idx = new_sel;
    return true;
}

static bool writeRawCommandAtomicWithRetry(const void *pkt, size_t pkt_size) {
    if (!pkt || pkt_size == 0) return false;
    const char *tmp_path = "sdmc:/atmosphere/vgc_cmd.tmp";
    const char *dst_path = "sdmc:/atmosphere/vgc_cmd.bin";

    for (int attempt = 0; attempt < 10; attempt++) {
        FILE *tf = fopen(tmp_path, "wb");
        if (tf) {
            size_t wr = fwrite(pkt, 1, pkt_size, tf);
            fflush(tf);
            fclose(tf);
            if (wr == pkt_size) {
                remove(dst_path);
                if (rename(tmp_path, dst_path) == 0) {
                    return true;
                }
            }
            remove(tmp_path);
        }

        FILE *cf = fopen(dst_path, "wb");
        if (cf) {
            size_t wr = fwrite(pkt, 1, pkt_size, cf);
            fflush(cf);
            fclose(cf);
            if (wr == pkt_size) {
                return true;
            }
        }
#ifdef __SWITCH__
        svcSleepThread(15000000ULL); /* 15 ms antes de reintentar */
#endif
    }
    return false;
}

static bool writeCommandPacketAtomicWithRetry(const VgcV2CommandPacket *pkt) {
    return writeRawCommandAtomicWithRetry(pkt, sizeof(*pkt));
}

static bool writeMountedStateAtomicWithRetry(const VgcV2MountedState *st) {
    if (!st) return false;
    const char *tmp_path = "sdmc:/atmosphere/vgc_mounted.tmp";
    const char *dst_path = "sdmc:/atmosphere/vgc_mounted.bin";

    for (int attempt = 0; attempt < 10; attempt++) {
        FILE *tf = fopen(tmp_path, "wb");
        if (tf) {
            size_t wr = fwrite(st, 1, sizeof(*st), tf);
            fflush(tf);
            fclose(tf);
            if (wr == sizeof(*st)) {
                remove(dst_path);
                if (rename(tmp_path, dst_path) == 0) {
                    return true;
                }
            }
            remove(tmp_path);
        }
#ifdef __SWITCH__
        svcSleepThread(25000000ULL);
#endif
    }
    return false;
}

#ifdef __SWITCH__
/* Verifica activamente que fs.mitm, ncm (NcmStorageId_GameCard) y ns hayan terminado de montar
 * el cartucho virtual antes de regresar al Menu Home (critico para archivos XCI / Super-XCI grandes). */
static bool waitForHorizonMountComplete(const char *expected_path, uint32_t expected_handle, uint64_t expected_tid) {
    Result ncm_rc = ncmInitialize();
    Result ns_rc  = nsInitialize();

    FsDeviceOperator devop;
    memset(&devop, 0, sizeof(devop));
    Result devop_rc = fsOpenDeviceOperator(&devop);

    NcmApplicationContentMetaKey *gc_keys =
        (NcmApplicationContentMetaKey *)calloc(32, sizeof(NcmApplicationContentMetaKey));
    NsApplicationContentMetaStatus *ns_statuses =
        (NsApplicationContentMetaStatus *)calloc(64, sizeof(NsApplicationContentMetaStatus));
    NsApplicationRecord *ns_recs =
        (NsApplicationRecord *)calloc(256, sizeof(NsApplicationRecord));

    uint64_t target_tid = isValidAppTitleId(expected_tid) ? (expected_tid & ~0xFFFULL) : 0ULL;
    bool     fs_devop_ok = R_FAILED(devop_rc);
    bool     ncm_gc_ok   = R_FAILED(ncm_rc) || (gc_keys == NULL);
    bool     ns_gc_ok    = R_FAILED(ns_rc) || (ns_statuses == NULL);
    uint32_t last_handle = 0;
    int      ncm_ready_iter = -1;
    uint32_t waited_ms   = 0;

    /* Hasta 25.0 s (625 x 40 ms) para cubrir Super-XCI grandes / USB con cientos de NCAs */
    for (int i = 0; i < 625; i++) {
        /* Confirmar periodicamente que vgc_mounted.bin sigue apuntando a este XCI */
        if ((i % 10) == 0) {
            VgcV2MountedState cur_st;
            if (!vgcV2ReadMountedState(&cur_st) ||
                (expected_path && expected_path[0] && strcasecmp(cur_st.xci_path, expected_path) != 0)) {
                vgcLog("[XCI-APP-V2][MOUNT-VERIFY][WARN] vgc_mounted.bin cambio o desaparecio durante espera (%u ms).",
                       (unsigned)waited_ms);
                break;
            }
            if (expected_handle == 0 && cur_st.virtual_handle != 0) {
                expected_handle = cur_st.virtual_handle;
            }
        }

        /* 1. Verificar que fs.mitm reporta cartucho insertado con el handle activo esperado */
        if (R_SUCCEEDED(devop_rc)) {
            bool inserted = false;
            FsGameCardHandle gh = { 0 };
            if (R_SUCCEEDED(fsDeviceOperatorIsGameCardInserted(&devop, &inserted)) && inserted) {
                if (R_SUCCEEDED(fsDeviceOperatorGetGameCardHandle(&devop, &gh))) {
                    last_handle = gh.value;
                    fs_devop_ok = (expected_handle == 0 || gh.value == expected_handle);
                } else {
                    fs_devop_ok = false;
                }
            } else {
                fs_devop_ok = false;
            }
        }

        /* 2. Verificar que NCM ya activo y poblo la base de datos NcmStorageId_GameCard */
        if (fs_devop_ok && R_SUCCEEDED(ncm_rc) && gc_keys) {
            NcmContentMetaDatabase gc_db;
            if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&gc_db, NcmStorageId_GameCard))) {
                s32 total = 0, written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(&gc_db, &total, &written,
                                                                      gc_keys, 32,
                                                                      NcmContentMetaType_Application)) &&
                    written > 0) {
                    bool matched = false;
                    for (s32 k = 0; k < written; k++) {
                        uint64_t app_id = gc_keys[k].application_id & ~0xFFFULL;
                        if (app_id == 0) app_id = gc_keys[k].key.id & ~0xFFFULL;
                        if (target_tid == 0) {
                            if (isValidAppTitleId(app_id)) target_tid = app_id;
                            matched = true;
                            break;
                        } else if (app_id == target_tid) {
                            matched = true;
                            break;
                        }
                    }
                    ncm_gc_ok = matched;
                } else {
                    ncm_gc_ok = false;
                }
                ncmContentMetaDatabaseClose(&gc_db);
            } else {
                ncm_gc_ok = false;
            }

            if (ncm_gc_ok && ncm_ready_iter < 0) {
                ncm_ready_iter = i;
            }
        }

        /* 3. Verificar que NS registro el titulo del cartucho virtual */
        if (fs_devop_ok && ncm_gc_ok && R_SUCCEEDED(ns_rc) && ns_statuses) {
            if (target_tid == 0) {
                ns_gc_ok = true;
            } else {
                s32 out_cnt = 0;
                ns_gc_ok = false;
                if (R_SUCCEEDED(nsListApplicationContentMetaStatus(target_tid, 0, ns_statuses, 64, &out_cnt)) &&
                    out_cnt > 0) {
                    for (s32 s = 0; s < out_cnt; s++) {
                        if (ns_statuses[s].storageID == NcmStorageId_GameCard) {
                            ns_gc_ok = true;
                            break;
                        }
                    }
                }
                /* En HOS 23.0.1, nsListApplicationContentMetaStatus suele omitir titulos solo-GameCard;
                 * confirmar mediante nsListApplicationRecord tras >=240 ms de estabilizacion desde NCM listo. */
                if (!ns_gc_ok && ns_recs && ncm_ready_iter >= 0 && (i - ncm_ready_iter) >= 6) {
                    s32 rec_cnt = 0;
                    if (R_SUCCEEDED(nsListApplicationRecord(ns_recs, 256, 0, &rec_cnt)) && rec_cnt > 0) {
                        for (s32 r = 0; r < rec_cnt; r++) {
                            if (ns_recs[r].application_id == target_tid) {
                                ns_gc_ok = true;
                                break;
                            }
                        }
                    }
                }
                /* Respaldo de seguridad si NCM ya cargo el GameCard hace >= 2.5 s */
                if (!ns_gc_ok && ncm_ready_iter >= 0 && (i - ncm_ready_iter) >= 62) {
                    vgcLog("[XCI-APP-V2][MOUNT-VERIFY] NCM listo hace >=2.5 s sin entrada NS GameCard; continuando.");
                    ns_gc_ok = true;
                }
            }
        }

        if (fs_devop_ok && ncm_gc_ok && ns_gc_ok) {
            break;
        }

        svcSleepThread(40000000ULL); /* 40 ms */
        waited_ms += 40;
    }

    if (R_SUCCEEDED(devop_rc)) fsDeviceOperatorClose(&devop);
    if (R_SUCCEEDED(ns_rc))    nsExit();
    if (R_SUCCEEDED(ncm_rc))   ncmExit();
    free(ns_recs);
    free(ns_statuses);
    free(gc_keys);

    bool mount_ready = fs_devop_ok && ncm_gc_ok;
    vgcLog("[XCI-APP-V2][MOUNT-VERIFY] Fin espera montaje HOS: ready=%d waited=%u ms fs_devop=%d(h=0x%08X/exp=0x%08X) ncm_gc=%d ns_gc=%d tid=0x%016llX",
           mount_ready ? 1 : 0, (unsigned)waited_ms,
           fs_devop_ok ? 1 : 0, (unsigned)last_handle, (unsigned)expected_handle,
           ncm_gc_ok ? 1 : 0, ns_gc_ok ? 1 : 0, (unsigned long long)target_tid);

    if (mount_ready) {
        /* Breve pausa para que qlaunch termine de refrescar el icono del cartucho */
        svcSleepThread(80000000ULL); /* 80 ms */
    }
    return mount_ready;
}

static bool containsAsciiCaseInsensitive(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t j = 0;
        while (j < nlen && p[j] &&
               tolower((unsigned char)p[j]) == tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) return true;
    }
    return false;
}

/* Identifica de forma precisa el XCI de Mario Kart 8 Deluxe v3.0.3 (CTGPDX) sin afectar otros juegos ni v4.0.1 */
static bool isMk8d303CtgpdxXci(const VgcV2GameEntry *game, uint64_t base_tid) {
    if (!game || base_tid != 0x0100152000022000ULL) return false;

    const char *eff_ver = (game->update_version[0]) ? game->update_version
                        : ((game->version[0]) ? game->version : "");
    if (eff_ver[0] && compareVersionTags(eff_ver, "v3.0.3") == 0) {
        return true;
    }
    if (containsAsciiCaseInsensitive(game->path, "ctgpdx") ||
        containsAsciiCaseInsensitive(game->path, "v1245184") ||
        containsAsciiCaseInsensitive(game->filename, "ctgpdx") ||
        containsAsciiCaseInsensitive(game->filename, "v1245184")) {
        return true;
    }
    return false;
}

/* Resetea la Required Launch Version via servicio AVM (equivalente a "Reset required version" de DBI/Sphaira) */
static void resetRequiredVersionForMk8d303(uint64_t base_tid) {
    Result avm_rc = avmInitialize();
    if (R_FAILED(avm_rc)) {
        vgcLog("[XCI-APP-V2][AVM][WARN] avmInitialize fallo (rc=0x%08X) para tid=0x%016llX",
               (unsigned)avm_rc, (unsigned long long)base_tid);
        return;
    }

    u32 prev_req = 0;
    Result get_rc  = avmGetLaunchRequiredVersion(base_tid, &prev_req);
    Result push_rc = avmPushLaunchVersion(base_tid, 0);
    u32 after_req = 0;
    Result chk_rc  = avmGetLaunchRequiredVersion(base_tid, &after_req);
    avmExit();

    vgcLog("[XCI-APP-V2][AVM] Reset required version MK8D 3.0.3 tid=0x%016llX prev=%u(0x%X) push_rc=0x%X after=%u(0x%X)",
           (unsigned long long)base_tid, (unsigned)prev_req, (unsigned)get_rc,
           (unsigned)push_rc, (unsigned)after_req, (unsigned)chk_rc);
}

/* Invalida la cache de icono/control de ns para refrescar caratula al alternar entre MK8D 4.0.1 y CTGPDX 3.0.3 */
static void invalidateNsControlCacheForTitle(uint64_t base_tid) {
    if (!hosversionAtLeast(3, 0, 0)) return;
    if (R_FAILED(nsInitialize())) return;
    Service appman;
    memset(&appman, 0, sizeof(appman));
    Result rc = nsGetApplicationManagerInterface(&appman);
    if (R_SUCCEEDED(rc)) {
        u64 tid = base_tid;
        Result inv_rc = serviceDispatchIn(&appman, 404, tid);
        serviceClose(&appman);
        vgcLog("[XCI-APP-V2][NS] InvalidateApplicationControlCache(tid=0x%016llX) -> rc=0x%X",
               (unsigned long long)base_tid, (unsigned)inv_rc);
    }
    nsExit();
}
#endif

bool vgcV2MountGame(VgcV2Catalog *cat, const VgcV2GameEntry *game, VgcV2ProgressCb cb, void *userdata) {
    if (!cat || !game) return false;
    const char *path = game->path;

    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP-V2] Usuario presiono (A) Lanzar para cartucho XCI: %s", path);

    if (!game->valid_xci) {
        char err_msg[180];
        snprintf(err_msg, sizeof(err_msg), "XCI invalido (err=%d)", game->parse_error);
        setStatus(cat, err_msg, true);
        vgcLog("[XCI-APP-V2][WARN] %s", cat->status_msg);
        return false;
    }

    VgcContext ctx;
    VgcResult res = vgcOpen(&ctx, path);
    if (res != VGC_OK) {
        char err_buf[160];
        snprintf(err_buf, sizeof(err_buf), "Error al validar cabecera XCI (%d)", res);
        setStatus(cat, err_buf, true);
        vgcLog("[XCI-APP-V2][ERROR] %s", cat->status_msg);
        return false;
    }

    uint64_t sec_offset = 0;
    uint64_t sec_size = 0;
    res = vgcGetPartitionInfo(&ctx, VGC_PARTITION_SECURE, &sec_offset, &sec_size);
    if (res != VGC_OK) {
        setStatus(cat, "No se encontro particion secure en el XCI", true);
        vgcLog("[XCI-APP-V2][ERROR] %s", cat->status_msg);
        vgcClose(&ctx);
        return false;
    }

    if (cb) cb("Montando cartucho virtual...", userdata);

    /* fs.mitm abre y descifra todos los NCAs directamente en streaming desde el XCI (sin copia previa a vgc_cache). */
    VgcV2MountedState prev_st;
    bool had_prev = vgcV2ReadMountedState(&prev_st);

    VgcV2MountedState st;
    memset(&st, 0, sizeof(st));
    st.magic          = 0x5647434D;
    st.virtual_handle = (had_prev && (prev_st.virtual_handle & 0xFFFF0000u) == 0x56470000u && prev_st.virtual_handle < 0x5647FFFFu)
                        ? (prev_st.virtual_handle + 1u) : 0x56474301u;
    st.secure_offset  = sec_offset;
    st.secure_size    = sec_size;
    st.title_id       = (game->title_id != 0) ? game->title_id : game->package_id;
    snprintf(st.xci_path, sizeof(st.xci_path), "%s", path);

    vgcClose(&ctx);
    remove("sdmc:/atmosphere/vgc_status.bin");

    bool sysmod_ok = false;
    {
        FILE *bf = fopen("sdmc:/atmosphere/vgc_boot_ok.flag", "rb");
        if (bf) {
            fclose(bf);
            sysmod_ok = true;
        }
    }
    if (!sysmod_ok) {
        /* Respaldo directo solo si el sysmodulo no esta activo */
        if (had_prev) {
            remove("sdmc:/atmosphere/vgc_mounted.bin");
#ifdef __SWITCH__
            svcSleepThread(1200000000ULL); /* 1.2 s para que ns expulse el cartucho previo */
#endif
        }
        writeMountedStateAtomicWithRetry(&st);
    }

    VgcV2FastCommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic         = 0x56474343;
    pkt.command       = 4; /* FastMount con offsets ya validados */
    snprintf(pkt.target_path, sizeof(pkt.target_path), "%s", path);
    pkt.secure_offset = sec_offset;
    pkt.secure_size   = sec_size;
    pkt.title_id      = st.title_id;
    snprintf(pkt.title_name, sizeof(pkt.title_name), "%s",
             game->title_name[0] ? game->title_name : game->filename);

    if (writeRawCommandAtomicWithRetry(&pkt, sizeof(pkt))) {
        vgcLog("[XCI-APP-V2] Comando FastMount vgc_cmd.bin enviado al sysmodulo.");
    } else {
        vgcLog("[XCI-APP-V2][ERROR] No se pudo escribir vgc_cmd.bin tras 10 intentos");
    }

    bool confirmed    = false;
    bool mount_failed = false;
#ifdef __SWITCH__
    /* Esperar hasta 15.0 s (600 x 25 ms) para cubrir expulsion previa + publicacion en sysmodulo */
    for (int i = 0; i < 600; i++) {
        svcSleepThread(25000000ULL);
        VgcV2StatusPacket sp;
        if (readStatusPacket(&sp) && strcasecmp(sp.xci_path, path) == 0) {
            if (sp.status == 1) {
                confirmed = true;
                break;
            } else if (sp.status == 0) {
                mount_failed = true;
                break;
            }
        }
    }
#endif

    if (mount_failed) {
        setStatus(cat, "El sysmodulo no pudo montar el archivo XCI.", true);
        vgcLog("[XCI-APP-V2][ERROR] Sysmodulo reporto error de montaje para '%s'.", path);
        if (cb) cb(cat->status_msg, userdata);
        return false;
    }

    uint32_t active_handle = st.virtual_handle;
    if (confirmed) {
        VgcV2MountedState cur_st;
        if (vgcV2ReadMountedState(&cur_st) && strcasecmp(cur_st.xci_path, path) == 0) {
            active_handle = cur_st.virtual_handle;
        }
        vgcLog("[XCI-APP-V2][OK] Sysmodulo confirmo insercion del cartucho virtual (h=0x%08X). Verificando montaje en HOS...",
               (unsigned)active_handle);
    } else {
        /* Nunca truncar vgc_mounted.bin si el sysmodulo ya lo escribio para este XCI */
        VgcV2MountedState cur_st;
        if (vgcV2ReadMountedState(&cur_st) && strcasecmp(cur_st.xci_path, path) == 0) {
            active_handle = cur_st.virtual_handle;
            vgcLog("[XCI-APP-V2][AVISO] Timeout esperando vgc_status.bin, pero vgc_mounted.bin ya coincide (h=0x%08X, sin sobrescribir).",
                   (unsigned)cur_st.virtual_handle);
        } else {
            if (vgcV2ReadMountedState(&cur_st)) {
                st.virtual_handle = ((cur_st.virtual_handle & 0xFFFF0000u) == 0x56470000u && cur_st.virtual_handle < 0x5647FFFFu)
                                    ? (cur_st.virtual_handle + 1u) : 0x56474302u;
                remove("sdmc:/atmosphere/vgc_mounted.bin");
#ifdef __SWITCH__
                svcSleepThread(1200000000ULL);
#endif
            }
            writeMountedStateAtomicWithRetry(&st);
            active_handle = st.virtual_handle;
            vgcLog("[XCI-APP-V2][AVISO] Timeout esperando vgc_status.bin -> vgc_mounted.bin escrito atomicamente (h=0x%08X).",
                   (unsigned)st.virtual_handle);
        }
    }

#ifdef __SWITCH__
    /* Esperar a que Horizon OS (fs.mitm + ncm + ns) termine de montar el GameCard antes de volver al Home */
    uint64_t expected_tid = getBaseApplicationId(game);
    if (!isValidAppTitleId(expected_tid) && isValidAppTitleId(st.title_id)) {
        expected_tid = st.title_id & ~0xFFFULL;
    }
    waitForHorizonMountComplete(path, active_handle, expected_tid);

    /* Al montar MK8D v3.0.3 (CTGPDX), resetear Required Version en AVM para evitar aviso de actualizacion tras jugar v4.0.1 */
    if (isMk8d303CtgpdxXci(game, expected_tid)) {
        resetRequiredVersionForMk8d303(expected_tid);
    }
    /* Al alternar entre versiones de MK8D (4.0.1 <-> CTGPDX 3.0.3), refrescar cache de caratula en el Menu Home */
    if (expected_tid == 0x0100152000022000ULL) {
        invalidateNsControlCacheForTitle(expected_tid);
    }
#endif

    setStatus(cat, "Cartucho montado. Volviendo al Menu Home...", false);
    if (cb) cb(cat->status_msg, userdata);
    return true;
}

void vgcV2UnmountGame(VgcV2Catalog *cat) {
    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP-V2] Expulsando cartucho virtual.");

    remove("sdmc:/atmosphere/vgc_status.bin");

    bool sysmod_ok = false;
    {
        FILE *bf = fopen("sdmc:/atmosphere/vgc_boot_ok.flag", "rb");
        if (bf) {
            fclose(bf);
            sysmod_ok = true;
        }
    }

    VgcV2CommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic   = 0x56474343;
    pkt.command = 2;

    if (sysmod_ok && writeCommandPacketAtomicWithRetry(&pkt)) {
#ifdef __SWITCH__
        bool ack = false;
        for (int i = 0; i < 60; i++) {
            svcSleepThread(50000000ULL);
            VgcV2StatusPacket sp;
            if (readStatusPacket(&sp) && sp.status == 2) {
                ack = true;
                break;
            }
        }
        if (!ack) {
            remove("sdmc:/atmosphere/vgc_mounted.bin");
        }
#endif
    } else {
        remove("sdmc:/atmosphere/vgc_mounted.bin");
        writeCommandPacketAtomicWithRetry(&pkt);
    }

    setStatus(cat, "Cartucho virtual expulsado", false);
}

void vgcV2ReturnToHomeOnly(void) {
#ifdef __SWITCH__
    AppletType at = appletGetAppletType();
    Result hrc = appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing);
    vgcLog("[XCI-APP-V2] Regreso al Menu Home sin cerrar app: AppletType=%d, HomeBtn_rc=0x%X",
           (int)at, hrc);
#endif
}

/* -------------------------------------------------------------------------- */
/* Transferencia segura de juegos entre microSD y USB                         */
/* -------------------------------------------------------------------------- */
static void formatBytesHuman(uint64_t bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double gib = 1024.0 * 1024.0 * 1024.0;
    const double mib = 1024.0 * 1024.0;
    if (bytes >= (uint64_t)gib) {
        snprintf(out, out_sz, "%.2f GB", (double)bytes / gib);
    } else {
        double mb = (double)bytes / mib;
        if (mb < 1.0 && bytes > 0) mb = 1.0;
        snprintf(out, out_sz, "%.0f MB", mb);
    }
}

static bool fileExistsRegular(const char *path, uint64_t *out_size) {
    if (!path || !path[0]) return false;
    if (!isPosixDeviceRegistered(path)) return false;
    struct stat st;
    if (stat(path, &st) == 0) {
        if (out_size) *out_size = (st.st_size >= 0) ? (uint64_t)st.st_size : 0;
        return true;
    }
    return false;
}

static int safeRemovePath(const char *path) {
    if (!isPosixDeviceRegistered(path)) {
        errno = EROFS;
        return -1;
    }
    return remove(path);
}

static int safeMkdirPath(const char *path) {
    if (!isPosixDeviceRegistered(path)) {
        errno = EROFS;
        return -1;
    }
    return mkdir(path, 0777);
}

static bool isSdCardFat32ForLargeFile(uint64_t file_size) {
    const uint64_t kFat32Max = 0xFFFFFFFFULL; /* 4 GiB - 1 byte */
    if (file_size <= kFat32Max) return false;

#ifdef __SWITCH__
    bool exfat_supported = false;
    if (R_SUCCEEDED(fsIsExFatSupported(&exfat_supported)) && !exfat_supported) {
        return true;
    }

    /* Si el driver exFAT esta instalado en HOS, probar creacion de archivo de 4 GiB exactos
     * en sdmc:/ (en FAT32 el driver rechaza inmediatamente con error de rango sin asignar espacio). */
    FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
    if (sd_fs) {
        mkdir("sdmc:/atmosphere", 0777);
        mkdir("sdmc:/atmosphere/vgc_cache", 0777);
        const char *probe_rel = "/atmosphere/vgc_cache/_vgc_fat32_probe.tmp";
        fsFsDeleteFile(sd_fs, probe_rel);
        Result rc = fsFsCreateFile(sd_fs, probe_rel, 0x100000000LL, 0);
        fsFsDeleteFile(sd_fs, probe_rel);
        if (R_FAILED(rc)) {
            vgcLog("[XCI-APP-V2][MOVE] Sonda FAT32 4GiB en sdmc:/ rechazada (rc=0x%X) -> microSD en FAT32.", rc);
            return true;
        }
    }
#endif
    return false;
}

static bool isUsbStillMounted(uint32_t expected_gen) {
    uint32_t cur_gen = 0;
    if (!peekUsbStateGeneration(&cur_gen)) {
        return false;
    }
    if (cur_gen == expected_gen) {
        return true;
    }
    VgcUsbStateFile st;
    if (!readUsbStateFile(&st)) {
        return false;
    }
    return (st.device_connected != 0 && st.has_usable_usb != 0);
}

bool vgcV2PrepareMovePlan(VgcV2Catalog *cat, const VgcV2GameEntry *game,
                          uint64_t mounted_tid, const char *mounted_path,
                          VgcV2MovePlan *out_plan,
                          char *err_title, size_t err_title_sz,
                          char *err_msg, size_t err_msg_sz) {
    if (!cat || !game || !out_plan) return false;
    memset(out_plan, 0, sizeof(*out_plan));
    if (err_title && err_title_sz > 0) err_title[0] = '\0';
    if (err_msg && err_msg_sz > 0)     err_msg[0]   = '\0';

    /* 1. Validacion obligatoria: estado real del almacenamiento USB */
    {
        VgcUsbStateFile fresh_usb;
        memset(&fresh_usb, 0, sizeof(fresh_usb));
        if (readUsbStateFile(&fresh_usb)) {
            cat->usb_state       = fresh_usb;
            cat->usb_state_valid = true;
            cat->last_usb_gen    = fresh_usb.generation;
        } else {
            cat->usb_state_valid = false;
        }
        vgcV2RefreshStorageStats(cat);
    }

    if (!vgcV2CanAccessUsb(cat)) {
        snprintf(err_title, err_title_sz, "Almacenamiento USB requerido");
        snprintf(err_msg,   err_msg_sz,   "Conecta un almacenamiento USB para mover juegos.");
        return false;
    }

    /* Localizar volumen USB usable (exFAT/NTFS) */
    const VgcUsbVolumeInfo *usb_vol = NULL;
    uint32_t vcnt = cat->usb_state.volume_count;
    if (vcnt > VGC_USB_MAX_VOLUMES) vcnt = VGC_USB_MAX_VOLUMES;
    for (uint32_t i = 0; i < vcnt; i++) {
        const VgcUsbVolumeInfo *v = &cat->usb_state.volumes[i];
        if (v->usable && v->mount_name[0] != '\0' &&
            (v->fs_type == VGC_USB_FS_EXFAT || v->fs_type == VGC_USB_FS_NTFS)) {
            usb_vol = v;
            break;
        }
    }
    if (!usb_vol) {
        snprintf(err_title, err_title_sz, "Almacenamiento USB requerido");
        snprintf(err_msg,   err_msg_sz,   "Conecta un almacenamiento USB para mover juegos.");
        return false;
    }

    /* 2. Validacion obligatoria: impedir mover el juego actualmente montado/insertado */
    bool is_mounted = vgcV2IsGameMounted(game, mounted_tid, mounted_path);
    if (!is_mounted) {
        VgcV2MountedState live_mst;
        if (vgcV2ReadMountedState(&live_mst)) {
            is_mounted = vgcV2IsGameMounted(game, live_mst.title_id, live_mst.xci_path);
        }
    }
    if (is_mounted) {
        snprintf(err_title, err_title_sz, "Juego actualmente montado");
        snprintf(err_msg,   err_msg_sz,   "Expulsa el juego antes de moverlo a otro almacenamiento.");
        return false;
    }

    /* 3. Calcular tamano exacto del archivo origen (o suma de partes .xc0/.xc1/... si es dividido) */
    out_plan->src_is_usb      = game->is_usb;
    out_plan->dst_is_usb      = !game->is_usb;
    out_plan->initial_usb_gen = cat->usb_state.generation;
    snprintf(out_plan->src_path,   sizeof(out_plan->src_path),   "%s", game->path);
    snprintf(out_plan->title_name, sizeof(out_plan->title_name), "%s", game->title_name);

    const char *base_name = strrchr(game->path, '/');
    base_name = (base_name && base_name[1]) ? (base_name + 1) : game->filename;
    snprintf(out_plan->filename, sizeof(out_plan->filename), "%s", base_name);

    uint64_t total_size = 0;
    if (!game->is_usb) {
        size_t plen = strlen(game->path);
        bool is_split_src = game->is_split ||
                            (plen > 4 && strcasecmp(game->path + plen - 4, ".xc0") == 0);
        if (is_split_src && plen > 4) {
            out_plan->src_is_split = true;
            char prefix[512];
            snprintf(prefix, sizeof(prefix), "%.*s", (int)(plen - 4), game->path);
            for (uint32_t i = 0; i < VGC_MAX_SPLIT_FILES; i++) {
                char part_path[528];
                snprintf(part_path, sizeof(part_path), "%s.xc%u", prefix, (unsigned)i);
                uint64_t psz = 0;
                if (!fileExistsRegular(part_path, &psz)) break;
                if (psz == 0 || total_size > UINT64_MAX - psz) {
                    snprintf(err_title, err_title_sz, "Archivo XCI inv\xC3\xA1lido");
                    snprintf(err_msg,   err_msg_sz,   "No se pudo determinar el tama\xC3\xB1o exacto de las partes divididas.");
                    return false;
                }
                snprintf(out_plan->src_split_paths[out_plan->src_split_count],
                         sizeof(out_plan->src_split_paths[0]), "%.511s", part_path);
                out_plan->src_split_count++;
                total_size += psz;
            }
            if (out_plan->src_split_count == 0) {
                snprintf(err_title, err_title_sz, "Archivo no encontrado");
                snprintf(err_msg,   err_msg_sz,   "No se encontraron las partes del archivo XCI en microSD.");
                return false;
            }
            /* En USB NTFS/exFAT fusionar en un unico .xci limpio */
            size_t fn_len = strlen(out_plan->filename);
            if (fn_len > 4 && strcasecmp(out_plan->filename + fn_len - 4, ".xc0") == 0) {
                out_plan->filename[fn_len - 1] = 'i';
            }
        } else {
            out_plan->src_is_split    = false;
            out_plan->src_split_count = 1;
            snprintf(out_plan->src_split_paths[0], sizeof(out_plan->src_split_paths[0]), "%s", game->path);
            if (!fileExistsRegular(game->path, &total_size) || total_size < 0x200ULL) {
                snprintf(err_title, err_title_sz, "Archivo no encontrado");
                snprintf(err_msg,   err_msg_sz,   "No se pudo leer el archivo origen en microSD.");
                return false;
            }
        }
    } else {
        out_plan->src_is_split    = false;
        out_plan->src_split_count = 1;
        snprintf(out_plan->src_split_paths[0], sizeof(out_plan->src_split_paths[0]), "%s", game->path);
        if (!fileExistsRegular(game->path, &total_size) || total_size < 0x200ULL) {
            VgcContext ctx;
            if (vgcOpen(&ctx, game->path) == VGC_OK) {
                total_size = ctx.total_xci_size;
                vgcClose(&ctx);
            } else {
                total_size = game->size_bytes;
            }
        }
        if (total_size < 0x200ULL) {
            snprintf(err_title, err_title_sz, "Archivo no accesible");
            snprintf(err_msg,   err_msg_sz,   "No se pudo determinar el tama\xC3\xB1o del archivo en USB.");
            return false;
        }
    }
    out_plan->total_bytes = total_size;

    /* Construir rutas de destino */
    char usb_root[32];
    size_t mlen = strnlen(usb_vol->mount_name, sizeof(usb_vol->mount_name));
    if (mlen > 0 && usb_vol->mount_name[mlen - 1] == '/') {
        snprintf(usb_root, sizeof(usb_root), "%.*s", (int)(mlen - 1), usb_vol->mount_name);
    } else {
        snprintf(usb_root, sizeof(usb_root), "%.*s", (int)mlen, usb_vol->mount_name);
    }

    if (out_plan->dst_is_usb) {
        out_plan->dst_usb_fs_type = usb_vol->fs_type;
        cleanUtf8Title(out_plan->dst_usb_vol_label, sizeof(out_plan->dst_usb_vol_label), usb_vol->label);
        snprintf(out_plan->dst_dir,  sizeof(out_plan->dst_dir),  "%s/games", usb_root);
        snprintf(out_plan->dst_path, sizeof(out_plan->dst_path), "%s/games/%s", usb_root, out_plan->filename);

        /* Validar formato exFAT y devoptab POSIX montado para escritura en USB */
        if (usb_vol->fs_type != VGC_USB_FS_EXFAT) {
            snprintf(err_title, err_title_sz, "USB en modo solo lectura");
            snprintf(err_msg,   err_msg_sz,
                     "La escritura en USB requiere formato exFAT (NTFS solo admite lectura).");
            return false;
        }
        if (!isPosixDeviceRegistered(out_plan->dst_path)) {
            vgcLog("[XCI-APP-V2][MOVE][WARN] Dispositivo '%s' no registrado en devoptab (USB solo lectura via fs.mitm).", usb_root);
            snprintf(err_title, err_title_sz, "USB en modo solo lectura");
            snprintf(err_msg,   err_msg_sz,
                     "El almacenamiento USB est\xC3\xA1 montado solo para lectura. Reinicia con el package3 actualizado.");
            return false;
        }
    } else {
        snprintf(out_plan->dst_dir,  sizeof(out_plan->dst_dir),  "sdmc:/games");
        snprintf(out_plan->dst_path, sizeof(out_plan->dst_path), "sdmc:/games/%s", out_plan->filename);
    }
    snprintf(out_plan->dst_part_path, sizeof(out_plan->dst_part_path), "%s.part", out_plan->dst_path);

    /* 4. Validacion obligatoria: espacio libre en destino (tamano + 50 MB de margen) */
    const uint64_t kSafetyMargin = 50ULL * 1024ULL * 1024ULL;
    uint64_t required_bytes = (total_size <= UINT64_MAX - kSafetyMargin) ? (total_size + kSafetyMargin) : UINT64_MAX;
    uint64_t dst_total = 0;
    uint64_t dst_free  = 0;
    bool     got_space = false;

    if (out_plan->dst_is_usb) {
        char vfs_root[40];
        snprintf(vfs_root, sizeof(vfs_root), "%s/", usb_root);
        got_space = queryPathStatvfsSafe(vfs_root, &dst_total, &dst_free);
        if (!got_space && cat->usb_storage.has_space_info) {
            dst_total = cat->usb_storage.total_bytes;
            dst_free  = cat->usb_storage.free_bytes;
            got_space = true;
        }
    } else {
        got_space = queryPathStatvfsSafe("sdmc:/", &dst_total, &dst_free);
#ifdef __SWITCH__
        if (!got_space) {
            FsFileSystem *sd_fs = fsdevGetDeviceFileSystem("sdmc");
            if (sd_fs) {
                s64 f_sz = 0;
                if (R_SUCCEEDED(fsFsGetFreeSpace(sd_fs, "/", &f_sz)) && f_sz >= 0) {
                    dst_free  = (uint64_t)f_sz;
                    got_space = true;
                }
            }
        }
#endif
    }

    if (got_space && dst_free < required_bytes) {
        uint64_t missing = required_bytes - dst_free;
        char miss_str[32];
        formatBytesHuman(missing, miss_str, sizeof(miss_str));
        snprintf(err_title, err_title_sz, "Espacio insuficiente");
        snprintf(err_msg,   err_msg_sz,
                 "No hay espacio suficiente en %s. Faltan %s libres (incluye 50 MB de margen).",
                 out_plan->dst_is_usb ? "USB" : "microSD", miss_str);
        return false;
    }

    /* 5. Validacion obligatoria: limite de 4 GB en sistema de archivos FAT32 */
    const uint64_t kFat32Max = 0xFFFFFFFFULL;
    if (total_size > kFat32Max) {
        if (out_plan->dst_is_usb) {
            if (usb_vol->fs_type == VGC_USB_FS_FAT32 || usb_vol->fs_type == VGC_USB_FS_FAT12_16) {
                snprintf(err_title, err_title_sz, "L\xC3\xADmite de FAT32 (4 GB)");
                snprintf(err_msg,   err_msg_sz,
                         "El archivo supera los 4 GB y el USB est\xC3\xA1 en FAT32. Usa NTFS o exFAT.");
                return false;
            }
        } else {
            if (isSdCardFat32ForLargeFile(total_size)) {
                snprintf(err_title, err_title_sz, "L\xC3\xADmite de FAT32 (4 GB)");
                snprintf(err_msg,   err_msg_sz,
                         "El juego supera los 4 GB y la microSD est\xC3\xA1 en FAT32. Usa exFAT o formato dividido.");
                return false;
            }
        }
    }

    /* 6. Validacion obligatoria: colision de nombres en el almacenamiento destino */
    bool collision = false;
    if (out_plan->dst_is_usb) {
        char alt_root[512];
        snprintf(alt_root, sizeof(alt_root), "%s/%s", usb_root, out_plan->filename);
        if (fileExistsRegular(out_plan->dst_path, NULL) || fileExistsRegular(alt_root, NULL)) {
            collision = true;
        }
        if (!collision) {
            uint32_t fcnt = cat->usb_state.file_count;
            if (fcnt > VGC_USB_MAX_FILES) fcnt = VGC_USB_MAX_FILES;
            for (uint32_t i = 0; i < fcnt; i++) {
                if (strcasecmp(cat->usb_state.files[i].filename, out_plan->filename) == 0) {
                    collision = true;
                    break;
                }
            }
        }
    } else {
        char alt_xci[512], alt_root[512];
        snprintf(alt_xci,  sizeof(alt_xci),  "sdmc:/xci/%s", out_plan->filename);
        snprintf(alt_root, sizeof(alt_root), "sdmc:/%s",     out_plan->filename);
        if (fileExistsRegular(out_plan->dst_path, NULL) ||
            fileExistsRegular(alt_xci, NULL) ||
            fileExistsRegular(alt_root, NULL)) {
            collision = true;
        }
    }
    if (collision) {
        snprintf(err_title, err_title_sz, "Archivo existente en destino");
        snprintf(err_msg,   err_msg_sz,
                 "Ya existe \"%s\" en %s. Elim\xC3\xADnalo antes para evitar sobrescribirlo.",
                 out_plan->filename, out_plan->dst_is_usb ? "USB" : "microSD");
        return false;
    }

    vgcLog("[XCI-APP-V2][MOVE] Plan validado: '%s' -> '%s' (%llu bytes, split=%u)",
           out_plan->src_path, out_plan->dst_path,
           (unsigned long long)out_plan->total_bytes, (unsigned)out_plan->src_split_count);
    return true;
}

void vgcV2ExecuteMoveJob(VgcV2MoveJob *job) {
    if (!job) return;
    const VgcV2MovePlan *plan = &job->plan;

    __atomic_store_n(&job->bytes_copied, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&job->total_bytes, plan->total_bytes, __ATOMIC_RELEASE);
    __atomic_store_n(&job->verifying, 0, __ATOMIC_RELEASE);

    /* Buffer de bloques de 2 MB (respaldo a 1 MB si hay presion de memoria) */
    size_t buf_sz = 2u * 1024u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(buf_sz);
    if (!buf) {
        buf_sz = 1u * 1024u * 1024u;
        buf = (uint8_t *)malloc(buf_sz);
    }
    if (!buf) {
        snprintf(job->error_title, sizeof(job->error_title), "Error de memoria");
        snprintf(job->error_msg,   sizeof(job->error_msg),   "No se pudo reservar el b\xC3\xBA""fer de transferencia.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Verificar que el dispositivo destino este registrado en devoptab antes de tocar mkdir/fopen */
    if (!isPosixDeviceRegistered(plan->dst_part_path)) {
        vgcLog("[XCI-APP-V2][MOVE][ERR] Destino '%s' no tiene devoptab POSIX registrado.", plan->dst_part_path);
        free(buf);
        snprintf(job->error_title, sizeof(job->error_title), "Destino de solo lectura");
        snprintf(job->error_msg,   sizeof(job->error_msg),
                 "El almacenamiento destino no permite escritura desde la app.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Crear directorio destino y abrir archivo temporal atomico .part */
    safeMkdirPath(plan->dst_dir);
    FILE *dst_f = fopen(plan->dst_part_path, "wb");
    if (!dst_f) {
        int err = errno;
        vgcLog("[XCI-APP-V2][MOVE][ERR] No se pudo abrir destino '%s' (errno=%d)", plan->dst_part_path, err);
        free(buf);
        snprintf(job->error_title, sizeof(job->error_title), "Error al escribir en destino");
        if (plan->dst_is_usb) {
            snprintf(job->error_msg, sizeof(job->error_msg),
                     "No se pudo crear el archivo en USB. Verifica que el USB est\xC3\xA9 conectado y con permisos de escritura.");
        } else {
            snprintf(job->error_msg, sizeof(job->error_msg),
                     "No se pudo crear el archivo en microSD. Verifica el almacenamiento e int\xC3\xA9ntalo de nuevo.");
        }
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    uint64_t copied = 0;
    uint64_t next_usb_check = 16ULL * 1024ULL * 1024ULL;
    bool cancelled = false;
    bool io_failed = false;
    bool usb_lost  = false;

    if (!plan->src_is_usb) {
        /* Origen microSD (archivo unico o partes .xc0/.xc1/...) */
        for (uint32_t pi = 0; pi < plan->src_split_count && !cancelled && !io_failed; pi++) {
            FILE *src_f = fopen(plan->src_split_paths[pi], "rb");
            if (!src_f) {
                io_failed = true;
                break;
            }
            for (;;) {
                if (__atomic_load_n(&job->cancel_requested, __ATOMIC_ACQUIRE) != 0) {
                    cancelled = true;
                    break;
                }
                if (copied >= next_usb_check) {
                    next_usb_check = copied + (16ULL * 1024ULL * 1024ULL);
                    if (!isUsbStillMounted(plan->initial_usb_gen)) {
                        usb_lost  = true;
                        io_failed = true;
                        break;
                    }
                }
                size_t rb = fread(buf, 1, buf_sz, src_f);
                if (rb > 0) {
                    if (fwrite(buf, 1, rb, dst_f) != rb) {
                        io_failed = true;
                        if (!isUsbStillMounted(plan->initial_usb_gen)) usb_lost = true;
                        break;
                    }
                    copied += (uint64_t)rb;
                    __atomic_store_n(&job->bytes_copied, copied, __ATOMIC_RELEASE);
                }
                if (rb < buf_sz) {
                    if (ferror(src_f)) {
                        io_failed = true;
                    }
                    break;
                }
            }
            fclose(src_f);
        }
    } else {
        /* Origen USB: intentar POSIX fopen solo si devoptab existe; si no, leer via FsStorage (fs.mitm cmd 206) */
        FILE *src_f = isPosixDeviceRegistered(plan->src_path) ? fopen(plan->src_path, "rb") : NULL;
        if (src_f) {
            for (;;) {
                if (__atomic_load_n(&job->cancel_requested, __ATOMIC_ACQUIRE) != 0) {
                    cancelled = true;
                    break;
                }
                if (copied >= next_usb_check) {
                    next_usb_check = copied + (16ULL * 1024ULL * 1024ULL);
                    if (!isUsbStillMounted(plan->initial_usb_gen)) {
                        usb_lost  = true;
                        io_failed = true;
                        break;
                    }
                }
                size_t rb = fread(buf, 1, buf_sz, src_f);
                if (rb > 0) {
                    if (fwrite(buf, 1, rb, dst_f) != rb) {
                        io_failed = true;
                        break;
                    }
                    copied += (uint64_t)rb;
                    __atomic_store_n(&job->bytes_copied, copied, __ATOMIC_RELEASE);
                }
                if (rb < buf_sz) {
                    if (ferror(src_f)) {
                        io_failed = true;
                        if (!isUsbStillMounted(plan->initial_usb_gen)) usb_lost = true;
                    }
                    break;
                }
            }
            fclose(src_f);
        } else {
            VgcContext usb_ctx;
            if (vgcOpen(&usb_ctx, plan->src_path) != VGC_OK) {
                io_failed = true;
                if (!isUsbStillMounted(plan->initial_usb_gen)) usb_lost = true;
            } else {
                uint64_t rem = plan->total_bytes;
                while (rem > 0) {
                    if (__atomic_load_n(&job->cancel_requested, __ATOMIC_ACQUIRE) != 0) {
                        cancelled = true;
                        break;
                    }
                    if (copied >= next_usb_check) {
                        next_usb_check = copied + (16ULL * 1024ULL * 1024ULL);
                        if (!isUsbStillMounted(plan->initial_usb_gen)) {
                            usb_lost  = true;
                            io_failed = true;
                            break;
                        }
                    }
                    size_t chunk = (rem > (uint64_t)buf_sz) ? buf_sz : (size_t)rem;
                    if (vgcReadAbsoluteBytes(&usb_ctx, copied, buf, chunk) != VGC_OK) {
                        io_failed = true;
                        if (!isUsbStillMounted(plan->initial_usb_gen)) usb_lost = true;
                        break;
                    }
                    if (fwrite(buf, 1, chunk, dst_f) != chunk) {
                        io_failed = true;
                        break;
                    }
                    copied += (uint64_t)chunk;
                    rem    -= (uint64_t)chunk;
                    __atomic_store_n(&job->bytes_copied, copied, __ATOMIC_RELEASE);
                }
                vgcClose(&usb_ctx);
            }
        }
    }

    free(buf);

    /* Manejo seguro de cancelacion [B]: cerrar, eliminar .part y conservar origen intacto */
    if (cancelled) {
        fclose(dst_f);
        remove(plan->dst_part_path);
        vgcLog("[XCI-APP-V2][MOVE] Transferencia cancelada por usuario; archivo .part eliminado.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_CANCELLED, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Manejo seguro de error de I/O o desconexion USB en caliente */
    if (io_failed) {
        fclose(dst_f);
        remove(plan->dst_part_path);
        vgcLog("[XCI-APP-V2][MOVE][ERR] Fallo de I/O durante copia (usb_lost=%d, copied=%llu/%llu)",
               usb_lost ? 1 : 0, (unsigned long long)copied, (unsigned long long)plan->total_bytes);
        if (usb_lost) {
            snprintf(job->error_title, sizeof(job->error_title), "USB desconectado");
            snprintf(job->error_msg,   sizeof(job->error_msg),
                     "Se perdi\xC3\xB3 la conexi\xC3\xB3n con el almacenamiento USB. El archivo original se conserva intacto.");
        } else {
            snprintf(job->error_title, sizeof(job->error_title), "Error durante la transferencia");
            snprintf(job->error_msg,   sizeof(job->error_msg),
                     "Ocurri\xC3\xB3 un error de lectura/escritura. El archivo original se conserva intacto.");
        }
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Fase de confirmacion: 1) fflush + fsync + fclose */
    __atomic_store_n(&job->verifying, 1, __ATOMIC_RELEASE);
    bool flush_ok = (fflush(dst_f) == 0);
    int fd = fileno(dst_f);
    if (flush_ok && fd >= 0) {
        (void)fsync(fd);
    }
    if (fclose(dst_f) != 0) {
        flush_ok = false;
    }
    if (!flush_ok) {
        remove(plan->dst_part_path);
        snprintf(job->error_title, sizeof(job->error_title), "Error al guardar en disco");
        snprintf(job->error_msg,   sizeof(job->error_msg),
                 "No se pudo completar el volcado a disco. El archivo original se conserva intacto.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Fase de confirmacion: 2) Validar tamano exacto en bytes y cabecera XCI ("HEAD") */
    uint64_t verified_sz = 0;
    bool verify_ok = fileExistsRegular(plan->dst_part_path, &verified_sz) &&
                     (verified_sz == plan->total_bytes);
    if (verify_ok) {
        FILE *vf = fopen(plan->dst_part_path, "rb");
        if (vf) {
            VgcXciHeader hdr;
            size_t hread = fread(&hdr, 1, sizeof(hdr), vf);
            fclose(vf);
            if (hread != sizeof(hdr) || hdr.magic != VGC_XCI_MAGIC) {
                verify_ok = false;
            }
        } else {
            verify_ok = false;
        }
    }
    if (!verify_ok) {
        remove(plan->dst_part_path);
        vgcLog("[XCI-APP-V2][MOVE][ERR] Verificacion fallida: esperado=%llu obtenido=%llu",
               (unsigned long long)plan->total_bytes, (unsigned long long)verified_sz);
        snprintf(job->error_title, sizeof(job->error_title), "Error de verificaci\xC3\xB3n");
        snprintf(job->error_msg,   sizeof(job->error_msg),
                 "El archivo copiado no coincidi\xC3\xB3 con el original. Se conserv\xC3\xB3 el juego en su ubicaci\xC3\xB3n original.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_VERIFY, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Fase de confirmacion: 3) Renombrado atomico .part -> .xci */
    if (rename(plan->dst_part_path, plan->dst_path) != 0) {
        remove(plan->dst_part_path);
        vgcLog("[XCI-APP-V2][MOVE][ERR] rename('%s' -> '%s') fallo (errno=%d)",
               plan->dst_part_path, plan->dst_path, errno);
        snprintf(job->error_title, sizeof(job->error_title), "Error al finalizar");
        snprintf(job->error_msg,   sizeof(job->error_msg),
                 "No se pudo renombrar el archivo en el destino. El archivo original se conserva intacto.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_IO, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    /* Fase de confirmacion: 4) UNICAMENTE tras verificar y renombrar, eliminar origen */
    bool del_ok = true;
    for (uint32_t pi = 0; pi < plan->src_split_count; pi++) {
        if (safeRemovePath(plan->src_split_paths[pi]) != 0) {
            del_ok = false;
            vgcLog("[XCI-APP-V2][MOVE][WARN] No se pudo eliminar origen '%s' (errno=%d)",
                   plan->src_split_paths[pi], errno);
        }
    }

    if (!del_ok) {
        snprintf(job->error_title, sizeof(job->error_title), "Copia completada con aviso");
        snprintf(job->error_msg,   sizeof(job->error_msg),
                 "Juego copiado y verificado en destino, pero el origen es de solo lectura y no se elimin\xC3\xB3.");
        __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_ERR_DELETE_SRC, __ATOMIC_RELEASE);
        __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
        return;
    }

    vgcLog("[XCI-APP-V2][MOVE][OK] Juego movido exitosamente: '%s' -> '%s' (%llu bytes)",
           plan->src_path, plan->dst_path, (unsigned long long)plan->total_bytes);
    __atomic_store_n(&job->result_code, (int)VGC_V2_MOVE_OK, __ATOMIC_RELEASE);
    __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
}

void vgcV2ApplyMovedGame(VgcV2Catalog *cat, int game_idx, const VgcV2MovePlan *plan) {
    if (!cat || !plan || game_idx < 0 || game_idx >= cat->count) return;
    VgcV2GameEntry *g = &cat->games[game_idx];

    bool was_usb = g->is_usb;
    snprintf(g->path,     sizeof(g->path),     "%s", plan->dst_path);
    snprintf(g->filename, sizeof(g->filename), "%s", plan->filename);
    g->is_usb      = plan->dst_is_usb;
    g->is_split    = false;
    g->size_bytes  = plan->total_bytes;
    g->display_total_bytes = plan->total_bytes;
    if (plan->dst_is_usb) {
        g->usb_fs_type = plan->dst_usb_fs_type;
        snprintf(g->usb_vol_label, sizeof(g->usb_vol_label), "%s", plan->dst_usb_vol_label);
    } else {
        g->usb_fs_type      = VGC_USB_FS_NONE;
        g->usb_vol_label[0] = '\0';
    }

    if (was_usb != g->is_usb) {
        if (g->is_usb) {
            if (cat->sd_count > 0) cat->sd_count--;
            cat->usb_count++;
        } else {
            if (cat->usb_count > 0) cat->usb_count--;
            cat->sd_count++;
        }
    }

    /* Sincronizar generacion de vgc_usb_state.bin tras rename/delete para evitar re-escaneo hotplug redundante */
    {
        VgcUsbStateFile fresh_usb;
        if (readUsbStateFile(&fresh_usb)) {
            cat->usb_state       = fresh_usb;
            cat->usb_state_valid = true;
            cat->last_usb_gen    = fresh_usb.generation;
        }
    }
    vgcV2RefreshStorageStats(cat);
}

/* -------------------------------------------------------------------------- */
/* Persistencia segura de preferencias de usuario (Tema Claro / Oscuro)       */
/* -------------------------------------------------------------------------- */
static VgcV2ThemeMode querySystemDefaultTheme(void) {
#ifdef __SWITCH__
    if (R_SUCCEEDED(setsysInitialize())) {
        ColorSetId csid = ColorSetId_Light;
        Result rc = setsysGetColorSetId(&csid);
        setsysExit();
        if (R_SUCCEEDED(rc)) {
            return (csid == ColorSetId_Dark) ? VGC_V2_THEME_DARK : VGC_V2_THEME_LIGHT;
        }
    }
#endif
    return VGC_V2_THEME_LIGHT;
}

static bool parseThemeFromConfigText(const char *buf, VgcV2ThemeMode *out_theme) {
    if (!buf || !out_theme) return false;
    const char *p = buf;
    while (*p) {
        /* Buscar clave "theme" (JSON) o theme= (INI simple) de forma insensible a mayusculas */
        if (strncasecmp(p, "\"theme\"", 7) == 0) {
            p += 7;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') continue;
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != '"') continue;
            p++;
            if (strncasecmp(p, "dark", 4) == 0 && p[4] == '"') {
                *out_theme = VGC_V2_THEME_DARK;
                return true;
            }
            if (strncasecmp(p, "light", 5) == 0 && p[5] == '"') {
                *out_theme = VGC_V2_THEME_LIGHT;
                return true;
            }
        } else if (strncasecmp(p, "theme", 5) == 0 &&
                   (p == buf || p[-1] == '\n' || p[-1] == '\r' || p[-1] == ' ' || p[-1] == '\t')) {
            const char *q = p + 5;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t' || *q == '"') q++;
                if (strncasecmp(q, "dark", 4) == 0) {
                    *out_theme = VGC_V2_THEME_DARK;
                    return true;
                }
                if (strncasecmp(q, "light", 5) == 0) {
                    *out_theme = VGC_V2_THEME_LIGHT;
                    return true;
                }
            }
        }
        p++;
    }
    return false;
}

static bool parseJsonStringField(const char *buf, const char *key, char *out, size_t out_sz) {
    if (!buf || !key || !out || out_sz == 0) return false;
    size_t klen = strlen(key);
    const char *p = buf;
    while (*p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += 2 + klen;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') continue;
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != '"') continue;
            p++;
            size_t w = 0;
            while (*p && *p != '"') {
                char c = *p++;
                if (c == '\\' && *p) {
                    char esc = *p++;
                    if (esc == '"' || esc == '\\' || esc == '/') c = esc;
                    else if (esc == 'n') c = '\n';
                    else if (esc == 'r') c = '\r';
                    else if (esc == 't') c = '\t';
                    else c = esc;
                }
                if (w + 1 < out_sz) {
                    out[w++] = c;
                }
            }
            if (*p == '"') {
                out[w] = '\0';
                return true;
            }
            return false;
        }
        p++;
    }
    return false;
}

static bool parseJsonIntField(const char *buf, const char *key, int *out_val) {
    if (!buf || !key || !out_val) return false;
    size_t klen = strlen(key);
    const char *p = buf;
    while (*p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += 2 + klen;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') continue;
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            char *endp = NULL;
            long v = strtol(p, &endp, 10);
            if (endp && endp != p) {
                *out_val = (int)v;
                return true;
            }
            return false;
        }
        p++;
    }
    return false;
}

static void jsonEscapeString(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    size_t w = 0;
    if (src) {
        for (const char *p = src; *p && w + 2 < dst_sz; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') {
                dst[w++] = '\\';
                dst[w++] = (char)c;
            } else if (c >= 0x20) {
                dst[w++] = (char)c;
            }
        }
    }
    dst[w] = '\0';
}

void vgcV2LoadUserPrefs(VgcV2UserPrefs *out_prefs) {
    if (!out_prefs) return;
    memset(out_prefs, 0, sizeof(*out_prefs));
    out_prefs->theme = VGC_V2_THEME_LIGHT;
    out_prefs->last_selected_index = 0;
    out_prefs->has_last_selected = false;

    bool theme_loaded = false;
    FILE *fp = fopen(VGC_V2_CONFIG_PATH, "rb");
    if (fp) {
        char buf[2048];
        size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
        fclose(fp);
        buf[n] = '\0';
        if (n > 0) {
            VgcV2ThemeMode parsed = VGC_V2_THEME_LIGHT;
            if (parseThemeFromConfigText(buf, &parsed)) {
                out_prefs->theme = parsed;
                theme_loaded = true;
                vgcLog("[XCI-APP-V2][THEME] Preferencia cargada desde '%s': %s.",
                       VGC_V2_CONFIG_PATH, (parsed == VGC_V2_THEME_DARK) ? "dark" : "light");
            }
            if (parseJsonStringField(buf, "last_selected",
                                     out_prefs->last_selected_path, sizeof(out_prefs->last_selected_path)) &&
                out_prefs->last_selected_path[0] != '\0') {
                out_prefs->has_last_selected = true;
            }
            int idx_val = 0;
            if (parseJsonIntField(buf, "last_index", &idx_val) && idx_val >= 0) {
                out_prefs->last_selected_index = idx_val;
                out_prefs->has_last_selected = true;
            }
            if (out_prefs->has_last_selected) {
                vgcLog("[XCI-APP-V2][PREFS] Ultima posicion cargada: idx=%d path='%s'.",
                       out_prefs->last_selected_index, out_prefs->last_selected_path);
            }
        }
    }

    if (!theme_loaded) {
        out_prefs->theme = querySystemDefaultTheme();
        vgcLog("[XCI-APP-V2][THEME] Usando tema de respaldo del sistema Switch: %s.",
               (out_prefs->theme == VGC_V2_THEME_DARK) ? "dark" : "light");
    }
}

bool vgcV2SaveUserPrefs(const VgcV2UserPrefs *prefs) {
    if (!prefs) return false;
    const char *theme_str = (prefs->theme == VGC_V2_THEME_DARK) ? "dark" : "light";
    char esc_path[1024];
    jsonEscapeString(prefs->last_selected_path, esc_path, sizeof(esc_path));

    char payload[1536];
    int plen = 0;
    if (prefs->has_last_selected && esc_path[0] != '\0') {
        plen = snprintf(payload, sizeof(payload),
                        "{\n  \"theme\": \"%s\",\n  \"last_selected\": \"%s\",\n  \"last_index\": %d\n}\n",
                        theme_str, esc_path, prefs->last_selected_index >= 0 ? prefs->last_selected_index : 0);
    } else if (prefs->has_last_selected) {
        plen = snprintf(payload, sizeof(payload),
                        "{\n  \"theme\": \"%s\",\n  \"last_index\": %d\n}\n",
                        theme_str, prefs->last_selected_index >= 0 ? prefs->last_selected_index : 0);
    } else {
        plen = snprintf(payload, sizeof(payload), "{\n  \"theme\": \"%s\"\n}\n", theme_str);
    }
    if (plen <= 0 || (size_t)plen >= sizeof(payload)) return false;

    /* Asegurar directorios sin fallar si ya existen */
    mkdir("sdmc:/switch", 0777);
    mkdir(VGC_V2_CONFIG_DIR, 0777);

    /* Escritura atomica segura mediante archivo temporal */
    const char *tmp_path = VGC_V2_CONFIG_DIR "/config.json.tmp";
    FILE *fp = fopen(tmp_path, "wb");
    if (fp) {
        size_t written = fwrite(payload, 1, (size_t)plen, fp);
        int fl = fflush(fp);
        int cl = fclose(fp);
        if (written == (size_t)plen && fl == 0 && cl == 0) {
            remove(VGC_V2_CONFIG_PATH);
            if (rename(tmp_path, VGC_V2_CONFIG_PATH) == 0) {
                return true;
            }
        }
        remove(tmp_path);
    }

    /* Respaldo directo si rename falla en el sistema de archivos */
    fp = fopen(VGC_V2_CONFIG_PATH, "wb");
    if (!fp) {
        vgcLog("[XCI-APP-V2][PREFS][WARN] No se pudo guardar '%s' (errno=%d).",
               VGC_V2_CONFIG_PATH, errno);
        return false;
    }
    size_t written = fwrite(payload, 1, (size_t)plen, fp);
    fflush(fp);
    fclose(fp);
    if (written != (size_t)plen) {
        vgcLog("[XCI-APP-V2][PREFS][WARN] Escritura incompleta en '%s'.", VGC_V2_CONFIG_PATH);
        return false;
    }
    return true;
}

VgcV2ThemeMode vgcV2LoadThemePreference(void) {
    VgcV2UserPrefs prefs;
    vgcV2LoadUserPrefs(&prefs);
    return prefs.theme;
}

bool vgcV2SaveThemePreference(VgcV2ThemeMode theme) {
    VgcV2UserPrefs prefs;
    vgcV2LoadUserPrefs(&prefs);
    prefs.theme = theme;
    return vgcV2SaveUserPrefs(&prefs);
}
