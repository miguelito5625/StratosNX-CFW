#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <switch.h>

#include "../common/vgc_core.h"
#include "../common/vgc_debug.h"
#include "../common/vgc_home_marker.h"
#include "../common/vgc_ipc.h"
#include "../common/vgc_usb_state.h"
#include "nanojpeg.h"
#include "gui_render.h"

#define MAX_GAMES          256
#define MAX_PREVIEW_NCA    8
#define VISIBLE_LIST_ROWS  7

#define GRID_COLS          4
#define GRID_VISIBLE_ROWS  2
#define GRID_CARD_W        194
#define GRID_CARD_H        236
#define GRID_GAP_X         12
#define GRID_GAP_Y         12

typedef enum {
    VIEW_MODE_COVERS = 0,  /* Galeria de caratulas 4x2 + panel lateral destacado */
    VIEW_MODE_LIST   = 1   /* Lista detallada + ficha tecnica XCI/HFS0/NCA */
} UiViewMode;

typedef struct {
    char     name[48];
    uint64_t size;
    bool     is_cnmt;
} NcaPreviewEntry;

typedef struct {
    char      path[512];
    char      filename[256];
    char      title_name[256];
    char      publisher[128];
    char      version[32];
    char      partitions_str[96];
    uint64_t  size_bytes;
    uint64_t  valid_data_bytes;
    uint64_t  package_id;
    uint64_t  title_id;
    uint64_t  root_hfs0_offset;
    uint64_t  secure_offset;
    uint64_t  secure_size;
    uint32_t  partition_count;
    uint32_t  nca_count;
    uint32_t  split_count;
    uint8_t   rom_size_code;
    uint8_t   header_version;
    uint8_t   flags1;
    uint8_t   flags2;
    bool      has_cnmt_nca;
    bool      is_usb;
    uint8_t   usb_fs_type;
    char      usb_vol_label[64];
    bool      is_split;
    bool      is_trimmed;
    bool      valid_xci;
    bool      has_real_cover;
    bool      has_real_nacp;
    int       parse_error;
    uint32_t  preview_nca_count;
    NcaPreviewEntry preview_ncas[MAX_PREVIEW_NCA];
    /* Buffers dinamicos RGBA8888 (evitan inflar BSS y permiten 60 FPS en Galeria y Lista) */
    uint32_t *cover_rgba; /* COVER_SIZE x COVER_SIZE (256x256) */
    uint32_t *grid_rgba;  /* GRID_COVER_SIZE x GRID_COVER_SIZE (168x168) */
    uint32_t *thumb_rgba; /* THUMB_SIZE x THUMB_SIZE (48x48) */
} GameEntry;

typedef VgcIpcMountedState      VgcMountedState;
typedef VgcIpcCommandPacket     VgcCommandPacket;
typedef VgcIpcFastCommandPacket VgcFastCommandPacket;
typedef VgcIpcStatusPacket      VgcStatusPacket;

#pragma pack(push, 1)
/* Cache en SD v2 ('VGCB') para carga instantanea de metadatos NACP + caratula nativa 256x256 */
#define VGC_COVER_CACHE_MAGIC 0x56474342u /* 'VGCB' */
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
    uint32_t cover_rgba[COVER_SIZE * COVER_SIZE];
} VgcCoverCacheFile;
#pragma pack(pop)

static GameEntry  g_games[MAX_GAMES];
static int        g_game_count      = 0;
static int        g_sd_game_count   = 0;
static int        g_usb_game_count  = 0;
static int        g_selected_idx    = 0;
static int        g_list_scroll_top = 0;
static int        g_grid_scroll_row = 0;
static UiViewMode g_view_mode       = VIEW_MODE_COVERS;
static char       g_status_msg[256] = "";
static bool       g_status_is_err   = false;

static VgcUsbStateFile g_usb_state;
static bool            g_usb_state_valid = false;
static uint32_t        g_last_usb_gen    = 0;

static Framebuffer g_fb;
static bool        g_fb_ready = false;

static void renderGUI(void);

static void freeAllGames(void) {
    for (int i = 0; i < g_game_count; i++) {
        free(g_games[i].cover_rgba);
        free(g_games[i].grid_rgba);
        free(g_games[i].thumb_rgba);
        g_games[i].cover_rgba = NULL;
        g_games[i].grid_rgba  = NULL;
        g_games[i].thumb_rgba = NULL;
    }
    g_game_count      = 0;
    g_sd_game_count   = 0;
    g_usb_game_count  = 0;
    g_selected_idx    = 0;
    g_list_scroll_top = 0;
    g_grid_scroll_row = 0;
}

static bool isSysmoduleBootOk(void) {
    FILE *f = fopen("sdmc:/atmosphere/vgc_boot_ok.flag", "rb");
    if (f) {
        fclose(f);
        return true;
    }
    return false;
}

static bool readMountedState(VgcMountedState *out_state) {
    return vgcIpcReadMountedState(out_state);
}

static bool readStatusPacket(VgcStatusPacket *out_status) {
    return vgcIpcReadStatus(out_status);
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

static const char *getUsbActiveFsSummary(void) {
    if (!g_usb_state_valid || !g_usb_state.has_usable_usb) return "N/A";
    bool has_ntfs  = false;
    bool has_exfat = false;
    uint32_t vc = g_usb_state.volume_count;
    if (vc > VGC_USB_MAX_VOLUMES) vc = VGC_USB_MAX_VOLUMES;
    for (uint32_t i = 0; i < vc; i++) {
        if (!g_usb_state.volumes[i].usable) continue;
        if (g_usb_state.volumes[i].fs_type == VGC_USB_FS_NTFS)  has_ntfs  = true;
        if (g_usb_state.volumes[i].fs_type == VGC_USB_FS_EXFAT) has_exfat = true;
    }
    if (has_ntfs && has_exfat) return "NTFS+exFAT";
    if (has_ntfs)  return "NTFS";
    if (has_exfat) return "exFAT";
    return "USB";
}

static uint64_t romSizeCodeToBytes(uint8_t code) {
    switch (code) {
        case 0xFA: return 1ULL  * 1024ULL * 1024ULL * 1024ULL;
        case 0xF8: return 2ULL  * 1024ULL * 1024ULL * 1024ULL;
        case 0xF0: return 4ULL  * 1024ULL * 1024ULL * 1024ULL;
        case 0xE0: return 8ULL  * 1024ULL * 1024ULL * 1024ULL;
        case 0xE1: return 16ULL * 1024ULL * 1024ULL * 1024ULL;
        case 0xE2: return 32ULL * 1024ULL * 1024ULL * 1024ULL;
        default:   return 0;
    }
}

static void setStatusBanner(const char *msg, bool is_err) {
    strncpy(g_status_msg, msg, sizeof(g_status_msg) - 1);
    g_status_msg[sizeof(g_status_msg) - 1] = '\0';
    g_status_is_err = is_err;
}

/* Sanitiza cadenas UTF-8 (acentos comunes en espanol y signos) a ASCII imprimible para la fuente 8x8 */
static void sanitizeUtf8ToAscii(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    size_t di = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && di + 1 < dst_sz) {
        if (*s < 0x80) {
            dst[di++] = (*s >= 32 && *s <= 126) ? (char)(*s) : ' ';
            s++;
        } else if (s[0] == 0xC3 && s[1] != 0) {
            unsigned char c2 = s[1];
            char rep = '?';
            switch (c2) {
                case 0x81: case 0x80: case 0x82: case 0x84: rep = 'A'; break;
                case 0x89: case 0x88: case 0x8A: case 0x8B: rep = 'E'; break;
                case 0x8D: case 0x8C: case 0x8E: case 0x8F: rep = 'I'; break;
                case 0x93: case 0x92: case 0x94: case 0x96: rep = 'O'; break;
                case 0x9A: case 0x99: case 0x9B: case 0x9C: rep = 'U'; break;
                case 0x91: rep = 'N'; break;
                case 0xA1: case 0xA0: case 0xA2: case 0xA4: rep = 'a'; break;
                case 0xA9: case 0xA8: case 0xAA: case 0xAB: rep = 'e'; break;
                case 0xAD: case 0xAC: case 0xAE: case 0xAF: rep = 'i'; break;
                case 0xB3: case 0xB2: case 0xB4: case 0xB6: rep = 'o'; break;
                case 0xBA: case 0xB9: case 0xBB: case 0xBC: rep = 'u'; break;
                case 0xB1: rep = 'n'; break;
                default:   rep = ' '; break;
            }
            dst[di++] = rep;
            s += 2;
        } else if (s[0] == 0xE2 && s[1] == 0x80 && s[2] != 0) {
            /* Comillas tipograficas / guiones UTF-8 frecuentes en titulos Switch */
            unsigned char c3 = s[2];
            if (c3 == 0x98 || c3 == 0x99) dst[di++] = '\'';
            else if (c3 == 0x9C || c3 == 0x9D) dst[di++] = '"';
            else if (c3 == 0x93 || c3 == 0x94) dst[di++] = '-';
            else dst[di++] = ' ';
            s += 3;
        } else if (s[0] == 0xE2 && s[1] == 0x84 && s[2] == 0xA2) {
            /* Simbolo TM: omitir limpiamente */
            s += 3;
        } else if (s[0] == 0xC2 && s[1] != 0) {
            s += 2;
        } else {
            s++;
        }
    }
    dst[di] = '\0';
}

/* Decodifica un buffer JPEG en memoria hacia out_cover_rgba (256x256) */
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
    guiResampleRgbToRgba(img, w, h, ch, out_cover_rgba, COVER_SIZE, COVER_SIZE);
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

/* Selecciona la mejor entrada de idioma NACP (espanol latino/espana -> ingles -> cualquiera disponible) */
static const NacpLanguageEntry *selectBestNacpLanguage(NacpStruct *nacp) {
    if (!nacp) return NULL;
    NacpLanguageEntry *lang = NULL;
    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0]) {
        return lang;
    }
    static const int pref_order[] = { 14, 5, 0, 1, 2, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 15 };
    for (size_t i = 0; i < sizeof(pref_order) / sizeof(pref_order[0]); i++) {
        int idx = pref_order[i];
        if (nacp->lang[idx].name[0] != '\0') {
            return &nacp->lang[idx];
        }
    }
    return NULL;
}

/*
 * Extrae Title ID real, control.nacp (Nombre, Editor, Version) e icon_*.dat (256x256 JPEG)
 * desde el Control NCA de la particion secure del XCI via motor NCA nativo en fs.mitm.
 */
static void extractControlNcaMetadataAndCover(const VgcContext *ctx, GameEntry *g, bool force_refresh_cache) {
    if (!ctx || !g || !ctx->has_secure_partition || !g->cover_rgba) return;

    mkdir("sdmc:/atmosphere", 0777);
    mkdir("sdmc:/atmosphere/vgc_cache", 0777);
    mkdir("sdmc:/atmosphere/vgc_cache/covers", 0777);

    /* 1. Verificar cache de caratulas v2 ('VGCB') en SD con clave unica derivada del contenido XCI */
    uint64_t cache_key = vgcComputeContentCacheKey(ctx);
    char cache_path[256];
    snprintf(cache_path, sizeof(cache_path), "sdmc:/atmosphere/vgc_cache/covers/K%016llX.vgcc",
             (unsigned long long)cache_key);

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
                    if (cached->title_name[0]) strncpy(g->title_name, cached->title_name, sizeof(g->title_name) - 1);
                    if (cached->publisher[0])  strncpy(g->publisher,  cached->publisher,  sizeof(g->publisher) - 1);
                    if (cached->version[0])    strncpy(g->version,    cached->version,    sizeof(g->version) - 1);
                    g->has_real_nacp  = (cached->has_real_nacp != 0);
                    memcpy(g->cover_rgba, cached->cover_rgba, COVER_SIZE * COVER_SIZE * sizeof(uint32_t));
                    g->has_real_cover = true;
                    free(cached);
                    fclose(cf);
                    return;
                }
                free(cached);
            }
            fclose(cf);
        }
    }

    /* 2. Buscar si el usuario coloco un .jpg externo junto al XCI (solo SD) o en /switch/xci_loader/covers/ */
    char ext_jpg[540];
    size_t plen = strlen(g->path);
    if (!g->is_usb && plen > 4) {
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

    /* 3. Sondear los NCAs ligeros (<= 32 MB) de la particion secure via @VgcProbe:/ (0 E/S SD, respaldo a copia temporal) */
    const VgcPartitionInfo *sec = &ctx->partitions[ctx->secure_partition_idx];
    const char *probe_sd_path  = "sdmc:/atmosphere/vgc_cache/_probe_ctrl.nca";
    const char *probe_fsp_path = "@Sdcard:/atmosphere/vgc_cache/_probe_ctrl.nca";

    uint8_t *io_buf = NULL;
    bool direct_probe_supported = true;
    bool direct_probe_confirmed = false;
    if (sec->files && sec->num_files > 0) {
        for (uint32_t i = 0; i < sec->num_files; i++) {
            const VgcFileEntryInfo *fe = &sec->files[i];
            size_t nlen = strlen(fe->name);
            if (nlen < 5 || strcasecmp(fe->name + nlen - 4, ".nca") != 0) continue;
            if (fe->size < 0xC00 || fe->size > (32ULL * 1024ULL * 1024ULL)) continue;
            bool is_cnmt = (nlen >= 9 && strcasecmp(fe->name + nlen - 9, ".cnmt.nca") == 0);

            char probe_virt_path[FS_MAX_PATH];
            memset(probe_virt_path, 0, sizeof(probe_virt_path));
            const char *active_fsp_path = NULL;
            bool used_sd_temp = false;
            u64 real_prog_id = 0;
            Result pid_rc = 1;

            if (direct_probe_supported) {
                int pn = snprintf(probe_virt_path, sizeof(probe_virt_path), "@VgcProbe:/%llx:%llx:%s",
                                  (unsigned long long)fe->offset, (unsigned long long)fe->size, g->path);
                if (pn > 0 && (size_t)pn < sizeof(probe_virt_path)) {
                    pid_rc = fsGetProgramId(&real_prog_id, probe_virt_path, FsContentAttributes_None);
                    if (R_SUCCEEDED(pid_rc)) {
                        direct_probe_confirmed = true;
                        active_fsp_path = probe_virt_path;
                    } else if (!direct_probe_confirmed) {
                        direct_probe_supported = false;
                    }
                }
            }

            if (!active_fsp_path && !direct_probe_supported) {
                if (!io_buf) io_buf = (uint8_t *)malloc(0x20000);
                if (!io_buf) break;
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
                used_sd_temp = true;
                active_fsp_path = probe_fsp_path;
                pid_rc = fsGetProgramId(&real_prog_id, active_fsp_path, FsContentAttributes_None);
            }

            if (!active_fsp_path) continue;

            uint64_t pid_low = real_prog_id & 0xFFFULL;
            bool is_dlc_nca = (R_SUCCEEDED(pid_rc) && real_prog_id != 0 && pid_low != 0x000ULL && pid_low != 0x800ULL);
            if (R_SUCCEEDED(pid_rc) && real_prog_id != 0 && pid_low == 0x000ULL) {
                g->title_id = real_prog_id;
            }

            if (is_cnmt || is_dlc_nca) {
                if (used_sd_temp) remove(probe_sd_path);
                continue;
            }

            /* 3b. Montar como ContentControl (RomFS del Control NCA) via fsp-srv */
            FsFileSystem ctrl_fs;
            Result mount_rc = fsOpenFileSystemWithId(&ctrl_fs, real_prog_id, FsFileSystemType_ContentControl,
                                                     active_fsp_path, FsContentAttributes_None);
            if (R_FAILED(mount_rc) && real_prog_id != 0) {
                mount_rc = fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentControl,
                                                  active_fsp_path, FsContentAttributes_None);
            }

            if (R_SUCCEEDED(mount_rc)) {
                /* Leer /control.nacp */
                FsFile nacp_f;
                if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, "/control.nacp", FsOpenMode_Read, &nacp_f))) {
                    NacpStruct *nacp = (NacpStruct *)malloc(sizeof(NacpStruct));
                    if (nacp) {
                        u64 nacp_read = 0;
                        if (R_SUCCEEDED(fsFileRead(&nacp_f, 0, nacp, sizeof(NacpStruct), FsReadOption_None, &nacp_read)) &&
                            nacp_read == sizeof(NacpStruct)) {
                            const NacpLanguageEntry *lang = selectBestNacpLanguage(nacp);
                            if (lang && lang->name[0]) {
                                sanitizeUtf8ToAscii(g->title_name, sizeof(g->title_name), lang->name);
                                if (lang->author[0]) {
                                    sanitizeUtf8ToAscii(g->publisher, sizeof(g->publisher), lang->author);
                                }
                                g->has_real_nacp = true;
                            }
                            if (nacp->display_version[0]) {
                                char ver_clean[32];
                                sanitizeUtf8ToAscii(ver_clean, sizeof(ver_clean), nacp->display_version);
                                snprintf(g->version, sizeof(g->version), "v%s", ver_clean);
                            }
                            if (nacp->save_data_owner_id != 0) {
                                g->title_id = nacp->save_data_owner_id;
                            } else if (nacp->presence_group_id != 0) {
                                g->title_id = nacp->presence_group_id;
                            }
                        }
                        free(nacp);
                    }
                    fsFileClose(&nacp_f);
                }

                /* Leer /icon_*.dat (256x256 JPEG) */
                char found_icon_path[300] = "";
                s64  found_icon_sz = 0;
                nj_result_t nj_rc = NJ_NOT_JPEG;
                if (!g->has_real_cover) {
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
                                    snprintf(found_icon_path, sizeof(found_icon_path), "/%s", dent.name);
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

                vgcLog("[XCI-APP][COVER] %s: pid=0x%016llX nacp=%d title='%s' icon='%s' sz=%lld nj_rc=%d cover=%d",
                       fe->name, (unsigned long long)g->title_id, g->has_real_nacp ? 1 : 0,
                       g->title_name, found_icon_path, (long long)found_icon_sz, (int)nj_rc, g->has_real_cover ? 1 : 0);

                fsFsClose(&ctrl_fs);
            }

            if (used_sd_temp) remove(probe_sd_path);
            if (g->has_real_nacp && g->has_real_cover) {
                break;
            }
        }
        free(io_buf);
    }

    /* 4. Guardar en cache SD v2 ('VGCB') solo si se obtuvo caratula real */
    if (g->has_real_cover) {
        VgcCoverCacheFile *out_cache = (VgcCoverCacheFile *)calloc(1, sizeof(VgcCoverCacheFile));
        if (out_cache) {
            out_cache->magic          = VGC_COVER_CACHE_MAGIC;
            out_cache->package_id     = cache_key;
            out_cache->title_id       = g->title_id;
            out_cache->has_real_cover = 1;
            out_cache->has_real_nacp  = g->has_real_nacp ? 1 : 0;
            strncpy(out_cache->title_name, g->title_name, sizeof(out_cache->title_name) - 1);
            strncpy(out_cache->publisher,  g->publisher,  sizeof(out_cache->publisher) - 1);
            strncpy(out_cache->version,    g->version,    sizeof(out_cache->version) - 1);
            memcpy(out_cache->cover_rgba, g->cover_rgba, COVER_SIZE * COVER_SIZE * sizeof(uint32_t));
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

static bool sendMountCommand(const GameEntry *game) {
    const char *path = game->path;
    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP] Usuario presiono Boton A para montar cartucho XCI: %s", path);

    VgcContext ctx;
    VgcResult res = vgcOpen(&ctx, path);
    if (res != VGC_OK) {
        char err_buf[160];
        snprintf(err_buf, sizeof(err_buf), "Error al validar cabecera XCI (%d)", res);
        setStatusBanner(err_buf, true);
        vgcLog("[XCI-APP][ERROR] %s", g_status_msg);
        return false;
    }

    uint64_t sec_offset = 0;
    uint64_t sec_size = 0;
    res = vgcGetPartitionInfo(&ctx, VGC_PARTITION_SECURE, &sec_offset, &sec_size);
    if (res != VGC_OK) {
        setStatusBanner("No se encontro particion secure en el XCI!", true);
        vgcLog("[XCI-APP][ERROR] %s", g_status_msg);
        vgcClose(&ctx);
        return false;
    }

    setStatusBanner("Montando cartucho virtual XCI...", false);
    renderGUI();

    /* fs.mitm lee y descifra los NCAs directamente en streaming desde el XCI (sin pre-copia a vgc_cache). */
    VgcMountedState prev_st;
    bool had_prev = readMountedState(&prev_st);

    VgcMountedState st;
    memset(&st, 0, sizeof(st));
    st.magic = VGC_IPC_MOUNTED_MAGIC;
    st.virtual_handle = (had_prev && (prev_st.virtual_handle & 0xFFFF0000u) == 0x56470000u && prev_st.virtual_handle < 0x5647FFFFu)
                        ? (prev_st.virtual_handle + 1u) : 0x56474301u;
    st.secure_offset = sec_offset;
    st.secure_size = sec_size;
    st.title_id = (game->title_id != 0) ? game->title_id : game->package_id;
    strncpy(st.xci_path, path, sizeof(st.xci_path) - 1);

    vgcClose(&ctx);

    bool sysmod_ok = isSysmoduleBootOk();
    if (!sysmod_ok) {
        /* Respaldo directo solo si el sysmodulo no esta activo */
        if (had_prev) {
            vgcIpcClearMountedState();
            svcSleepThread(1200000000ULL);
        }
        vgcIpcPublishMountedState(&st);
    }

    VgcFastCommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = VGC_IPC_COMMAND_MAGIC;
    pkt.command = VGC_IPC_CMD_FAST_MOUNT; /* FastMount con offsets ya validados */
    strncpy(pkt.target_path, path, sizeof(pkt.target_path) - 1);
    pkt.secure_offset = sec_offset;
    pkt.secure_size   = sec_size;
    pkt.title_id      = st.title_id;
    strncpy(pkt.title_name, game->title_name, sizeof(pkt.title_name) - 1);

    if (vgcIpcSendCommand(&pkt, sizeof(pkt))) {
        vgcLog("[XCI-APP] Comando FastMount enviado al sysmodulo (RAM/SD).");
    } else {
        vgcLog("[XCI-APP][ERROR] No se pudo enviar comando FastMount al sysmodulo.");
    }

    bool confirmed    = false;
    bool mount_failed = false;
    for (int i = 0; i < 320; i++) {
        svcSleepThread(25000000ULL);
        VgcStatusPacket sp;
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

    if (mount_failed) {
        setStatusBanner("El sysmodulo no pudo montar el archivo XCI.", true);
        vgcLog("[XCI-APP][ERROR] Sysmodulo reporto error de montaje para '%s'.", path);
        return false;
    }

    uint32_t active_handle = st.virtual_handle;
    if (confirmed) {
        VgcMountedState cur_st;
        if (readMountedState(&cur_st) && strcasecmp(cur_st.xci_path, path) == 0) {
            active_handle = cur_st.virtual_handle;
        }
        vgcLog("[XCI-APP][OK] Sysmodulo confirmo insercion de cartucho virtual (h=0x%08X).", (unsigned)active_handle);
    } else {
        VgcMountedState cur_st;
        if (readMountedState(&cur_st) && strcasecmp(cur_st.xci_path, path) == 0) {
            active_handle = cur_st.virtual_handle;
            vgcLog("[XCI-APP][AVISO] Timeout esperando estado, pero montaje ya coincide (h=0x%08X, sin sobrescribir).",
                   (unsigned)cur_st.virtual_handle);
        } else {
            if (readMountedState(&cur_st)) {
                st.virtual_handle = ((cur_st.virtual_handle & 0xFFFF0000u) == 0x56470000u && cur_st.virtual_handle < 0x5647FFFFu)
                                    ? (cur_st.virtual_handle + 1u) : 0x56474302u;
                vgcIpcClearMountedState();
                svcSleepThread(1200000000ULL);
            }
            vgcIpcPublishMountedState(&st);
            active_handle = st.virtual_handle;
            vgcLog("[XCI-APP][AVISO] Timeout esperando estado -> montaje publicado directamente (h=0x%08X).",
                   (unsigned)st.virtual_handle);
        }
    }

    setStatusBanner("Sincronizando cartucho con Horizon OS...", false);
    renderGUI();
    vgcIpcWaitForHorizonMountComplete("[XCI-APP]", path, active_handle, st.title_id, 20000u, false);

    setStatusBanner("CARTUCHO XCI INSERTADO OK! Regresando al Menu Home...", false);
    return true;
}

static void sendUnmountCommand(void) {
    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP] Usuario presiono Boton Y para expulsar cartucho virtual.");

    VgcCommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = VGC_IPC_COMMAND_MAGIC;
    pkt.command = VGC_IPC_CMD_UNMOUNT;

    if (isSysmoduleBootOk() && vgcIpcSendCommand(&pkt, sizeof(pkt))) {
        bool ack = false;
        for (int i = 0; i < 60; i++) {
            svcSleepThread(50000000ULL);
            VgcStatusPacket sp;
            if (readStatusPacket(&sp) && sp.status == 2) {
                ack = true;
                break;
            }
        }
        if (!ack) {
            vgcIpcClearMountedState();
        }
    } else {
        vgcIpcClearMountedState();
        vgcIpcSendCommand(&pkt, sizeof(pkt));
    }

    setStatusBanner("Cartucho virtual expulsado (Ranura Vacia, GPIO 15 INPUT).", false);
    vgcLog("[XCI-APP] Cartucho virtual expulsado.");
}

static bool isDuplicatePath(const char *path) {
    for (int i = 0; i < g_game_count; i++) {
        if (strcasecmp(g_games[i].path, path) == 0) {
            return true;
        }
    }
    return false;
}

static int compareGamesByTitle(const void *a, const void *b) {
    const GameEntry *ga = (const GameEntry *)a;
    const GameEntry *gb = (const GameEntry *)b;
    return strcasecmp(ga->title_name, gb->title_name);
}

static void addGameEntryFromPath(const char *full_path, const char *display_filename,
                                 bool is_xc0, bool is_usb, uint8_t usb_fs_type,
                                 const char *usb_vol_label, uint64_t fallback_size,
                                 bool force_refresh_cache) {
    if (g_game_count >= MAX_GAMES || isDuplicatePath(full_path)) return;

    GameEntry *g = &g_games[g_game_count];
    memset(g, 0, sizeof(GameEntry));
    strncpy(g->path, full_path, sizeof(g->path) - 1);
    sanitizeUtf8ToAscii(g->filename, sizeof(g->filename), display_filename);
    g->is_usb      = is_usb;
    g->usb_fs_type = usb_fs_type;
    if (usb_vol_label && usb_vol_label[0]) {
        sanitizeUtf8ToAscii(g->usb_vol_label, sizeof(g->usb_vol_label), usb_vol_label);
    }
    g->is_split = (!is_usb && is_xc0);

    sanitizeUtf8ToAscii(g->title_name, sizeof(g->title_name), display_filename);
    size_t tlen = strlen(g->title_name);
    if (tlen > 4) g->title_name[tlen - 4] = '\0';

    strncpy(g->publisher, "Nintendo Switch GameCard", sizeof(g->publisher) - 1);
    strncpy(g->version,   "v1.0.0", sizeof(g->version) - 1);

    g->cover_rgba = (uint32_t *)malloc(COVER_SIZE * COVER_SIZE * sizeof(uint32_t));
    g->grid_rgba  = (uint32_t *)malloc(GRID_COVER_SIZE * GRID_COVER_SIZE * sizeof(uint32_t));
    g->thumb_rgba = (uint32_t *)malloc(THUMB_SIZE * THUMB_SIZE * sizeof(uint32_t));

    char prog_msg[200];
    snprintf(prog_msg, sizeof(prog_msg), "Cargando [%s] (%d): %s...",
             is_usb ? "USB" : "SD", g_game_count + 1, g->title_name);
    setStatusBanner(prog_msg, false);
    renderGUI();

    VgcContext ctx;
    VgcResult open_res = vgcOpen(&ctx, g->path);
    g->parse_error = (int)open_res;
    if (open_res == VGC_OK) {
        VgcGameMetadata meta;
        vgcExtractMetadata(&ctx, &meta);
        g->size_bytes       = ctx.total_xci_size;
        g->valid_data_bytes = (uint64_t)ctx.header.valid_data_end_block * 0x200ULL;
        g->package_id       = meta.package_id;
        g->title_id         = meta.title_id;
        g->partition_count  = meta.partition_count;
        g->nca_count        = meta.nca_count;
        g->split_count      = ctx.split_count;
        g->rom_size_code    = meta.rom_size_code;
        g->header_version   = ctx.header.header_version;
        g->flags1           = ctx.header.flags;
        g->flags2           = (uint8_t)((ctx.header.reserved_or_t2 >> 8) & 0xFF);
        g->root_hfs0_offset = ctx.header.root_hfs0_offset;
        g->has_cnmt_nca     = meta.has_cnmt_nca;
        g->valid_xci        = ctx.has_secure_partition;

        uint64_t full_rom_bytes = romSizeCodeToBytes(g->rom_size_code);
        g->is_trimmed = (full_rom_bytes > 0 && g->size_bytes + 0x100000ULL < full_rom_bytes);

        g->partitions_str[0] = '\0';
        for (uint32_t pi = 0; pi < ctx.partition_count; pi++) {
            if (pi > 0) strncat(g->partitions_str, ", ", sizeof(g->partitions_str) - strlen(g->partitions_str) - 1);
            strncat(g->partitions_str, ctx.partitions[pi].name, sizeof(g->partitions_str) - strlen(g->partitions_str) - 1);
        }

        uint64_t sec_off = 0, sec_sz = 0;
        if (vgcGetPartitionInfo(&ctx, VGC_PARTITION_SECURE, &sec_off, &sec_sz) == VGC_OK) {
            g->secure_offset = sec_off;
            g->secure_size   = sec_sz;
        }

        if (ctx.has_secure_partition) {
            const VgcPartitionInfo *sec = &ctx.partitions[ctx.secure_partition_idx];
            g->preview_nca_count = (sec->files && sec->num_files < MAX_PREVIEW_NCA) ? sec->num_files : (sec->files ? MAX_PREVIEW_NCA : 0);
            for (uint32_t ni = 0; ni < g->preview_nca_count; ni++) {
                strncpy(g->preview_ncas[ni].name, sec->files[ni].name, sizeof(g->preview_ncas[ni].name) - 1);
                g->preview_ncas[ni].size = sec->files[ni].size;
                g->preview_ncas[ni].is_cnmt = (strstr(sec->files[ni].name, ".cnmt.nca") != NULL);
            }
        }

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
        vgcLog("[XCI-APP][WARN] No se pudo abrir XCI [%s] '%s' (err=%d)", is_usb ? "USB" : "SD", g->path, g->parse_error);
    }

    if (g->cover_rgba) {
        if (!g->has_real_cover) {
            guiGenerateProceduralCover(g->cover_rgba, g->title_name, g->package_id, vgcCardSizeIdToString(g->rom_size_code));
        }
        if (g->grid_rgba) {
            guiDownscaleRgba(g->cover_rgba, COVER_SIZE, COVER_SIZE, g->grid_rgba, GRID_COVER_SIZE, GRID_COVER_SIZE);
        }
        if (g->thumb_rgba) {
            guiDownscaleRgba(g->cover_rgba, COVER_SIZE, COVER_SIZE, g->thumb_rgba, THUMB_SIZE, THUMB_SIZE);
        }
    }

    g_game_count++;
}

static void scanGamesDirectoryDepth(const char *dir_path, int max_depth, bool force_refresh_cache) {
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && g_game_count < MAX_GAMES) {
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
            struct stat st;
            if (stat(full_path, &st) != 0) continue;
            bool is_split_dir = (is_xci && S_ISDIR(st.st_mode) && vgcIsSplitDirectory(full_path));
            if (S_ISREG(st.st_mode) || is_split_dir) {
                addGameEntryFromPath(full_path, ent->d_name, (is_xc0 || is_split_dir), false,
                                     VGC_USB_FS_NONE, NULL, 0, force_refresh_cache);
            } else if (S_ISDIR(st.st_mode) && max_depth > 0) {
                scanGamesDirectoryDepth(full_path, max_depth - 1, force_refresh_cache);
            }
        } else if (max_depth > 0) {
            struct stat st;
            if (stat(full_path, &st) == 0 && S_ISDIR(st.st_mode)) {
                scanGamesDirectoryDepth(full_path, max_depth - 1, force_refresh_cache);
            }
        }
    }
    closedir(d);
}

static void scanGamesDirectory(const char *dir_path, bool force_refresh_cache) {
    int depth = (strcmp(dir_path, "sdmc:/") == 0) ? 0 : 2;
    scanGamesDirectoryDepth(dir_path, depth, force_refresh_cache);
}

static void scanUsbGamesFromState(bool force_refresh_cache) {
    memset(&g_usb_state, 0, sizeof(g_usb_state));
    g_usb_state_valid = readUsbStateFile(&g_usb_state);
    if (!g_usb_state_valid) {
        vgcLog("[XCI-APP][USB] vgc_usb_state.bin aun no disponible (esperando servicio usb:hs en fs.mitm).");
        return;
    }

    g_last_usb_gen = g_usb_state.generation;
    vgcLog("[XCI-APP][USB] Snapshot gen=%u ready=%u conn=%u usable=%u fat32=%u vols=%u xcis=%u fat32_dev='%s'",
           g_usb_state.generation, g_usb_state.usb_service_ready, g_usb_state.device_connected,
           g_usb_state.has_usable_usb, g_usb_state.has_fat32_usb,
           g_usb_state.volume_count, g_usb_state.file_count, g_usb_state.fat32_device_name);

    /* Solo cargar juegos de USB si existe al menos un volumen NTFS o exFAT valido (FAT32 siempre rechazado). */
    if (!g_usb_state.has_usable_usb) {
        return;
    }

    bool loaded_ext = false;
    FILE *ef = fopen(VGC_USB_EXT_FILES_PATH, "rb");
    if (ef) {
        VgcUsbExtFilesHeader ehdr;
        memset(&ehdr, 0, sizeof(ehdr));
        if (fread(&ehdr, 1, sizeof(ehdr), ef) == sizeof(ehdr) &&
            ehdr.magic == VGC_USB_EXT_FILES_MAGIC &&
            ehdr.version == VGC_USB_EXT_FILES_VERSION &&
            ehdr.generation == g_usb_state.generation) {
            uint32_t ecnt = ehdr.file_count;
            if (ecnt > VGC_USB_EXT_MAX_FILES) ecnt = VGC_USB_EXT_MAX_FILES;
            loaded_ext = true;
            for (uint32_t i = 0; i < ecnt && g_game_count < MAX_GAMES; i++) {
                VgcUsbFileEntry fe;
                if (fread(&fe, 1, sizeof(fe), ef) != sizeof(fe)) break;
                if (fe.fs_type != VGC_USB_FS_EXFAT && fe.fs_type != VGC_USB_FS_NTFS) continue;
                size_t flen = strlen(fe.filename);
                if (flen <= 4 || strcasecmp(fe.filename + flen - 4, ".xci") != 0) continue;
                const char *vol_lbl = NULL;
                if (fe.vol_index < VGC_USB_MAX_VOLUMES && g_usb_state.volumes[fe.vol_index].label[0]) {
                    vol_lbl = g_usb_state.volumes[fe.vol_index].label;
                }
                addGameEntryFromPath(fe.path, fe.filename, false, true, fe.fs_type, vol_lbl, fe.size_bytes, force_refresh_cache);
            }
        }
        fclose(ef);
    }

    if (!loaded_ext) {
        uint32_t fcnt = g_usb_state.file_count;
        if (fcnt > VGC_USB_MAX_FILES) fcnt = VGC_USB_MAX_FILES;
        for (uint32_t i = 0; i < fcnt && g_game_count < MAX_GAMES; i++) {
            const VgcUsbFileEntry *fe = &g_usb_state.files[i];
            if (fe->fs_type != VGC_USB_FS_EXFAT && fe->fs_type != VGC_USB_FS_NTFS) {
                continue;
            }
            size_t flen = strlen(fe->filename);
            if (flen <= 4 || strcasecmp(fe->filename + flen - 4, ".xci") != 0) {
                continue;
            }
            const char *vol_lbl = NULL;
            if (fe->vol_index < VGC_USB_MAX_VOLUMES && g_usb_state.volumes[fe->vol_index].label[0]) {
                vol_lbl = g_usb_state.volumes[fe->vol_index].label;
            }
            addGameEntryFromPath(fe->path, fe->filename, false, true, fe->fs_type, vol_lbl, fe->size_bytes, force_refresh_cache);
        }
    }
}

static void rescanAllDirectories(bool force_refresh_cache) {
    freeAllGames();
    scanGamesDirectory("sdmc:/games", force_refresh_cache);
    scanGamesDirectory("sdmc:/xci",   force_refresh_cache);
    scanGamesDirectory("sdmc:/",      force_refresh_cache);
    g_sd_game_count = g_game_count;

    scanUsbGamesFromState(force_refresh_cache);
    g_usb_game_count = g_game_count - g_sd_game_count;

    if (g_game_count > 1) {
        qsort(g_games, (size_t)g_game_count, sizeof(GameEntry), compareGamesByTitle);
    }
}

static void applyDefaultStatusBanner(const char *prefix) {
    int real_covers = 0;
    for (int i = 0; i < g_game_count; i++) {
        if (g_games[i].has_real_cover) real_covers++;
    }

    if (g_usb_state_valid && g_usb_state.has_fat32_usb && !g_usb_state.has_usable_usb) {
        char clean_dev[64] = "USB";
        if (g_usb_state.fat32_device_name[0]) {
            sanitizeUtf8ToAscii(clean_dev, sizeof(clean_dev), g_usb_state.fat32_device_name);
        }
        snprintf(g_status_msg, sizeof(g_status_msg),
                 "USB '%s' en FAT32 NO compatible (no se usan XCI cortados). Formatea en NTFS/exFAT. Mostrando solo microSD (%d).",
                 clean_dev, g_sd_game_count);
        g_status_is_err = true;
    } else if (g_usb_state_valid && g_usb_state.has_fat32_usb && g_usb_state.has_usable_usb) {
        snprintf(g_status_msg, sizeof(g_status_msg),
                 "%s%d juegos (%d SD + %d USB %s) | Particion USB FAT32 ignorada.",
                 prefix ? prefix : "", g_game_count, g_sd_game_count, g_usb_game_count, getUsbActiveFsSummary());
        g_status_is_err = true;
    } else if (g_usb_state_valid && g_usb_state.has_usable_usb) {
        snprintf(g_status_msg, sizeof(g_status_msg),
                 "%s%d juegos (%d SD + %d USB %s) | %d caratulas oficiales.",
                 prefix ? prefix : "Listo: ", g_game_count, g_sd_game_count, g_usb_game_count,
                 getUsbActiveFsSummary(), real_covers);
        g_status_is_err = false;
    } else {
        snprintf(g_status_msg, sizeof(g_status_msg),
                 "%s%d juegos en microSD (%d caratulas). Conecta un USB NTFS o exFAT en cualquier momento.",
                 prefix ? prefix : "Listo: ", g_sd_game_count, real_covers);
        g_status_is_err = false;
    }
}

/* Busca el GameEntry correspondiente al XCI montado actualmente (para mostrar su mini caratula) */
static const GameEntry *findMountedGameEntry(const char *mounted_path) {
    if (!mounted_path || !mounted_path[0]) return NULL;
    for (int i = 0; i < g_game_count; i++) {
        if (strcasecmp(g_games[i].path, mounted_path) == 0) {
            return &g_games[i];
        }
    }
    return NULL;
}

static void formatSizeCompact(uint64_t bytes, char *dst, size_t dst_sz) {
    double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    double mb = (double)bytes / (1024.0 * 1024.0);
    if (gb >= 1.0) snprintf(dst, dst_sz, "%.2f GB", gb);
    else           snprintf(dst, dst_sz, "%.1f MB", mb);
}

/* -------------------------------------------------------------------------- */
/* Vista 0 (Predeterminada): Galeria de Caratulas 4x2 + Panel Hero            */
/* -------------------------------------------------------------------------- */
static void renderCoverGalleryView(uint32_t *fb, uint32_t stride, bool slot_active, const VgcMountedState *m_state) {
    /* 1. Panel Izquierdo: Galeria de Caratulas 4x2 (x = 24..868, y = 126..654) */
    const int gx = 24, gy = 126, gw = 844, gh = 528;
    guiFillRoundedRect(fb, stride, gx, gy, gw, gh, 8, COL_PANEL_BG);
    guiDrawRectBorder(fb, stride, gx, gy, gw, gh, 1, COL_BORDER);

    if (g_usb_state_valid && g_usb_state.has_fat32_usb) {
        guiFillRect(fb, stride, gx + 1, gy + 1, gw - 2, 32, COL_ACCENT_RED_D);
        guiFillRect(fb, stride, gx + 1, gy + 32, gw - 2, 1, COL_ACCENT_RED);
        const char *f32_hdr = g_usb_state.has_usable_usb
            ? "AVISO: PARTICION USB FAT32 IGNORADA  |  SOLO NTFS/exFAT + microSD"
            : "ATENCION: USB FAT32 NO COMPATIBLE (USA NTFS O exFAT) - MOSTRANDO SOLO microSD";
        guiDrawTextTrunc(fb, stride, gx + 14, gy + 11, f32_hdr, 1, gw - 160, COL_TEXT_WHITE);
    } else {
        guiFillRect(fb, stride, gx + 1, gy + 1, gw - 2, 32, COL_PANEL_ALT);
        guiDrawText(fb, stride, gx + 16, gy + 11, "GALERIA DE CARATULAS XCI  (microSD + USB NTFS/exFAT)", 1, COL_ACCENT_CYAN);
    }

    if (g_game_count > 0) {
        char page_lbl[48];
        snprintf(page_lbl, sizeof(page_lbl), "JUEGO %d DE %d", g_selected_idx + 1, g_game_count);
        int pw = guiMeasureText(page_lbl, 1);
        guiDrawText(fb, stride, gx + gw - pw - 16, gy + 11, page_lbl, 1, COL_TEXT_LIGHT);
    }

    if (g_game_count == 0) {
        guiDrawText(fb, stride, gx + 110, gy + 205, "No se encontraron archivos .XCI en microSD ni USB", 2, COL_ACCENT_GOLD);
        guiDrawText(fb, stride, gx + 110, gy + 245, "Copia tus .xci en microSD (/games, /xci) o conecta un USB NTFS/exFAT.", 1, COL_TEXT_LIGHT);
    } else {
        int sel_row = g_selected_idx / GRID_COLS;
        if (sel_row < g_grid_scroll_row) {
            g_grid_scroll_row = sel_row;
        } else if (sel_row >= g_grid_scroll_row + GRID_VISIBLE_ROWS) {
            g_grid_scroll_row = sel_row - GRID_VISIBLE_ROWS + 1;
        }

        const int total_rows = (g_game_count + GRID_COLS - 1) / GRID_COLS;
        const int start_x = gx + 16;
        const int start_y = gy + 42;

        for (int vr = 0; vr < GRID_VISIBLE_ROWS; vr++) {
            int row = g_grid_scroll_row + vr;
            for (int col = 0; col < GRID_COLS; col++) {
                int idx = row * GRID_COLS + col;
                if (idx >= g_game_count) break;

                const GameEntry *g = &g_games[idx];
                bool is_sel = (idx == g_selected_idx);
                bool is_cur_mounted = (slot_active && strcasecmp(m_state->xci_path, g->path) == 0);

                int cx = start_x + col * (GRID_CARD_W + GRID_GAP_X);
                int cy = start_y + vr  * (GRID_CARD_H + GRID_GAP_Y);

                /* Fondo y borde luminoso de tarjeta */
                uint32_t card_bg = is_sel ? COL_CARD_SEL : (is_cur_mounted ? COL_CARD_MOUNTED : COL_CARD_BG);
                guiFillRoundedRect(fb, stride, cx, cy, GRID_CARD_W, GRID_CARD_H, 8, card_bg);
                if (is_sel) {
                    guiDrawRectBorder(fb, stride, cx, cy, GRID_CARD_W, GRID_CARD_H, 3, COL_ACCENT_CYAN);
                } else if (is_cur_mounted) {
                    guiDrawRectBorder(fb, stride, cx, cy, GRID_CARD_W, GRID_CARD_H, 2, COL_ACCENT_GREEN);
                } else {
                    guiDrawRectBorder(fb, stride, cx, cy, GRID_CARD_W, GRID_CARD_H, 1, COL_BORDER);
                }

                /* Caratula 168x168 centrada arriba */
                int img_x = cx + (GRID_CARD_W - GRID_COVER_SIZE) / 2;
                int img_y = cy + 10;
                if (is_sel) {
                    guiFillRoundedRect(fb, stride, img_x - 2, img_y - 2, GRID_COVER_SIZE + 4, GRID_COVER_SIZE + 4, 8, COL_ACCENT_CYAN);
                }
                if (g->grid_rgba) {
                    guiBlitCoverRgba(fb, stride, img_x, img_y, g->grid_rgba, GRID_COVER_SIZE, GRID_COVER_SIZE, 6);
                }

                /* Badges sobre las esquinas de la caratula */
                if (is_cur_mounted) {
                    guiDrawBadge(fb, stride, img_x + 4, img_y + 4, "MONTADO", COL_ACCENT_GREEN, COL_TEXT_DARK);
                }
                if (!g->valid_xci) {
                    guiDrawBadge(fb, stride, img_x + GRID_COVER_SIZE - 56, img_y + 4, "ERROR", COL_ACCENT_RED, COL_TEXT_WHITE);
                } else if (g->is_split) {
                    guiDrawBadge(fb, stride, img_x + GRID_COVER_SIZE - 54, img_y + 4, "SPLIT", COL_HEADER_BG, COL_ACCENT_GOLD);
                }

                /* Mini icono de origen (SD en cian / USB en naranja) en la esquina inferior derecha de cada juego */
                {
                    const char *src_lbl = g->is_usb ? "USB" : "SD";
                    int sbw = guiMeasureSourceBadge(g->is_usb, src_lbl);
                    guiDrawSourceBadge(fb, stride, img_x + GRID_COVER_SIZE - sbw - 4, img_y + GRID_COVER_SIZE - 22, g->is_usb, src_lbl);
                }

                /* Titulo del juego (hasta 2 lineas centradas debajo de la caratula) */
                guiDrawTextWrapped2(fb, stride, cx + 8, cy + 184, g->title_name, 1, GRID_CARD_W - 16, 4, true,
                                    is_sel ? COL_TEXT_WHITE : COL_TEXT_LIGHT);

                /* Pie compacto de tamano y capacidad ROM */
                char sz_buf[32], foot[48];
                formatSizeCompact(g->size_bytes, sz_buf, sizeof(sz_buf));
                snprintf(foot, sizeof(foot), "%s  |  ROM %s", sz_buf, vgcCardSizeIdToString(g->rom_size_code));
                int fw = guiMeasureText(foot, 1);
                guiDrawTextTrunc(fb, stride, cx + (GRID_CARD_W - (fw < GRID_CARD_W - 12 ? fw : GRID_CARD_W - 12)) / 2,
                                 cy + 218, foot, 1, GRID_CARD_W - 12, is_sel ? COL_ACCENT_CYAN : COL_TEXT_MUTED);
            }
        }

        /* Barra de desplazamiento vertical si hay mas de 2 filas (>8 juegos) */
        if (total_rows > GRID_VISIBLE_ROWS) {
            int track_x = gx + gw - 9;
            int track_y = gy + 42;
            int track_h = gh - 52;
            guiFillRoundedRect(fb, stride, track_x, track_y, 5, track_h, 2, COL_CARD_BG);
            int thumb_h = (track_h * GRID_VISIBLE_ROWS) / total_rows;
            if (thumb_h < 32) thumb_h = 32;
            int max_scroll = total_rows - GRID_VISIBLE_ROWS;
            int thumb_y = track_y + ((track_h - thumb_h) * g_grid_scroll_row) / (max_scroll > 0 ? max_scroll : 1);
            guiFillRoundedRect(fb, stride, track_x, thumb_y, 5, thumb_h, 2, COL_ACCENT_CYAN);
        }
    }

    /* 2. Panel Derecho: Hero Cover 216x216 + Resumen + Boton Montar (x = 880..1256, y = 126..654) */
    const int rx = 880, ry = 126, rw = 376, rh = 528;
    guiFillRoundedRect(fb, stride, rx, ry, rw, rh, 8, COL_PANEL_BG);
    guiDrawRectBorder(fb, stride, rx, ry, rw, rh, 1, COL_BORDER);

    guiFillRect(fb, stride, rx + 1, ry + 1, rw - 2, 32, COL_PANEL_ALT);
    guiDrawText(fb, stride, rx + 16, ry + 11, "JUEGO SELECCIONADO", 1, COL_ACCENT_CYAN);

    if (g_game_count > 0 && g_selected_idx >= 0 && g_selected_idx < g_game_count) {
        const GameEntry *sel = &g_games[g_selected_idx];
        bool is_cur_mounted = (slot_active && strcasecmp(m_state->xci_path, sel->path) == 0);

        /* Hero Cover 216x216 centrado */
        int hx = rx + (rw - HERO_COVER_SIZE) / 2;
        int hy = ry + 44;
        uint32_t frame_col = is_cur_mounted ? COL_ACCENT_GREEN : COL_ACCENT_CYAN;
        guiFillRoundedRect(fb, stride, hx - 4, hy - 4, HERO_COVER_SIZE + 8, HERO_COVER_SIZE + 8, 10, frame_col);
        if (sel->cover_rgba) {
            guiBlitCoverScaledRgba(fb, stride, hx, hy, sel->cover_rgba, COVER_SIZE, COVER_SIZE,
                                   HERO_COVER_SIZE, HERO_COVER_SIZE, 8);
        }
        /* Mini icono de origen (SD / USB NTFS / USB exFAT) sobre la Hero Cover */
        {
            const char *hero_src = sel->is_usb
                ? (sel->usb_fs_type == VGC_USB_FS_NTFS ? "USB NTFS" : "USB exFAT")
                : "microSD";
            int hbw = guiMeasureSourceBadge(sel->is_usb, hero_src);
            guiDrawSourceBadge(fb, stride, hx + HERO_COVER_SIZE - hbw - 6, hy + 6, sel->is_usb, hero_src);
        }

        /* Badge origen de caratula centrado */
        const char *cov_lbl = sel->has_real_cover ? "CARATULA OFICIAL (CONTROL NCA)" : "ARTE CARTUCHO XCI";
        int bw = guiMeasureText(cov_lbl, 1) + 14;
        guiDrawBadge(fb, stride, rx + (rw - bw) / 2, hy + HERO_COVER_SIZE + 10, cov_lbl,
                     sel->has_real_cover ? COL_ACCENT_GREEN_D : COL_CARD_SEL,
                     sel->has_real_cover ? COL_ACCENT_GREEN   : COL_ACCENT_GOLD);

        /* Titulo en 2 lineas (escala 2) */
        guiDrawTextWrapped2(fb, stride, rx + 16, hy + HERO_COVER_SIZE + 38, sel->title_name, 2, rw - 32, 4, true, COL_TEXT_WHITE);

        /* Editor y version */
        char pub_line[160];
        snprintf(pub_line, sizeof(pub_line), "%s  |  %s", sel->publisher, sel->version);
        int pw = guiMeasureText(pub_line, 1);
        int px = rx + 16;
        if (pw < rw - 32) px = rx + (rw - pw) / 2;
        guiDrawTextTrunc(fb, stride, px, hy + HERO_COVER_SIZE + 82, pub_line, 1, rw - 32, COL_ACCENT_GOLD);

        /* Caja compacta de datos tecnicos (y = 486..592) */
        const int bx = rx + 14, by = ry + 362, bw_box = rw - 28, bh_box = 104;
        guiFillRoundedRect(fb, stride, bx, by, bw_box, bh_box, 6, COL_CARD_BG);
        guiDrawRectBorder(fb, stride, bx, by, bw_box, bh_box, 1, COL_BORDER);

        char l1[96], l2[128], l3[96], l4[128], sz_str[32];
        formatSizeCompact(sel->size_bytes, sz_str, sizeof(sz_str));
        snprintf(l1, sizeof(l1), "Title ID : 0x%016llX", (unsigned long long)sel->title_id);
        if (sel->is_usb) {
            snprintf(l2, sizeof(l2), "Origen   : USB (%s)  |  %s",
                     vgcUsbFsTypeToString(sel->usb_fs_type), sz_str);
        } else {
            snprintf(l2, sizeof(l2), "Origen   : microSD  |  %s (%s)",
                     sz_str, sel->is_trimmed ? "Trimeado" : "Completo");
        }
        snprintf(l3, sizeof(l3), "Cartucho : %s | %u NCAs | %s",
                 vgcCardSizeIdToString(sel->rom_size_code), (unsigned)sel->nca_count,
                 sel->is_split ? "Split .xc0" : "XCI Unico");
        snprintf(l4, sizeof(l4), "Archivo  : %s", sel->filename);

        guiDrawTextTrunc(fb, stride, bx + 12, by + 12, l1, 1, bw_box - 24, COL_TEXT_WHITE);
        guiDrawTextTrunc(fb, stride, bx + 12, by + 34, l2, 1, bw_box - 24, sel->is_usb ? COL_ACCENT_ORANGE : COL_ACCENT_CYAN);
        guiDrawTextTrunc(fb, stride, bx + 12, by + 56, l3, 1, bw_box - 24, COL_TEXT_LIGHT);
        guiDrawTextTrunc(fb, stride, bx + 12, by + 78, l4, 1, bw_box - 24, COL_TEXT_MUTED);

        /* Boton grande interactivo "[A] MONTAR XCI E IR AL HOME" (y = 602..642) */
        const int btn_x = rx + 14, btn_y = ry + 476, btn_w = rw - 28, btn_h = 40;
        guiFillRoundedRect(fb, stride, btn_x, btn_y, btn_w, btn_h, 7,
                           sel->valid_xci ? COL_ACCENT_GREEN : COL_ACCENT_RED_D);
        const char *btn_lbl = sel->valid_xci
            ? (is_cur_mounted ? "[A] REMONTAR XCI E IR AL HOME" : "[A] MONTAR XCI E IR AL HOME")
            : "XCI INVALIDO (NO MONTABLE)";
        int blw = guiMeasureText(btn_lbl, 1);
        guiDrawText(fb, stride, btn_x + (btn_w - blw) / 2, btn_y + 16, btn_lbl, 1,
                    sel->valid_xci ? COL_TEXT_DARK : COL_TEXT_WHITE);
    }
}

/* -------------------------------------------------------------------------- */
/* Vista 1 (Secundaria [R]): Lista con Miniaturas + Ficha Tecnica HFS0/NCA    */
/* -------------------------------------------------------------------------- */
static void renderTechnicalListView(uint32_t *fb, uint32_t stride, bool slot_active, const VgcMountedState *m_state) {
    /* Panel Izquierdo: Lista con miniaturas 48x48 (x = 24..636, y = 126..654) */
    const int lx = 24, ly = 126, lw = 612, lh = 528;
    guiFillRoundedRect(fb, stride, lx, ly, lw, lh, 8, COL_PANEL_BG);
    guiDrawRectBorder(fb, stride, lx, ly, lw, lh, 1, COL_BORDER);

    if (g_usb_state_valid && g_usb_state.has_fat32_usb) {
        guiFillRect(fb, stride, lx + 1, ly + 1, lw - 2, 32, COL_ACCENT_RED_D);
        guiFillRect(fb, stride, lx + 1, ly + 32, lw - 2, 1, COL_ACCENT_RED);
        const char *f32_hdr = g_usb_state.has_usable_usb
            ? "AVISO: USB FAT32 IGNORADO (USANDO NTFS/exFAT + SD)"
            : "ATENCION: USB FAT32 NO COMPATIBLE - SOLO microSD";
        guiDrawTextTrunc(fb, stride, lx + 14, ly + 11, f32_hdr, 1, lw - 28, COL_TEXT_WHITE);
    } else {
        guiFillRect(fb, stride, lx + 1, ly + 1, lw - 2, 32, COL_PANEL_ALT);
        guiDrawText(fb, stride, lx + 16, ly + 11, "LISTA TECNICA XCI  (microSD + USB NTFS/exFAT)", 1, COL_ACCENT_CYAN);
    }

    if (g_game_count == 0) {
        guiDrawText(fb, stride, lx + 36, ly + 210, "No se encontraron archivos .XCI", 2, COL_ACCENT_GOLD);
        guiDrawText(fb, stride, lx + 36, ly + 245, "Coloca .xci en microSD (/games, /xci) o conecta un USB NTFS/exFAT.", 1, COL_TEXT_LIGHT);
    } else {
        if (g_selected_idx < g_list_scroll_top) g_list_scroll_top = g_selected_idx;
        if (g_selected_idx >= g_list_scroll_top + VISIBLE_LIST_ROWS) g_list_scroll_top = g_selected_idx - VISIBLE_LIST_ROWS + 1;

        const int row_y0 = ly + 40;
        const int row_h  = 66;

        for (int vi = 0; vi < VISIBLE_LIST_ROWS; vi++) {
            int idx = g_list_scroll_top + vi;
            if (idx >= g_game_count) break;

            const GameEntry *g = &g_games[idx];
            bool is_sel = (idx == g_selected_idx);
            bool is_cur_mounted = (slot_active && strcasecmp(m_state->xci_path, g->path) == 0);

            int ry_row = row_y0 + vi * (row_h + 3);
            int rx_row = lx + 10;
            int rw_row = lw - 20;

            guiFillRoundedRect(fb, stride, rx_row, ry_row, rw_row, row_h, 6, is_sel ? COL_CARD_SEL : COL_CARD_BG);
            if (is_sel) {
                guiDrawRectBorder(fb, stride, rx_row, ry_row, rw_row, row_h, 2, COL_ACCENT_CYAN);
                guiFillRect(fb, stride, rx_row, ry_row, 5, row_h, COL_ACCENT_CYAN);
            } else if (is_cur_mounted) {
                guiDrawRectBorder(fb, stride, rx_row, ry_row, rw_row, row_h, 1, COL_ACCENT_GREEN);
            }

            if (g->thumb_rgba) {
                guiBlitCoverRgba(fb, stride, rx_row + 12, ry_row + 9, g->thumb_rgba, THUMB_SIZE, THUMB_SIZE, 5);
                guiDrawRectBorder(fb, stride, rx_row + 12, ry_row + 9, THUMB_SIZE, THUMB_SIZE, 1, COL_BORDER);
            }

            guiDrawTextTrunc(fb, stride, rx_row + 70, ry_row + 11, g->title_name, 2, 400, is_sel ? COL_TEXT_WHITE : COL_TEXT_LIGHT);

            char sz_str[32], sub_line[160];
            formatSizeCompact(g->size_bytes, sz_str, sizeof(sz_str));
            snprintf(sub_line, sizeof(sub_line), "%s  |  ROM %s  |  %u Part. / %u NCAs  |  %s",
                     sz_str, vgcCardSizeIdToString(g->rom_size_code),
                     (unsigned)g->partition_count, (unsigned)g->nca_count,
                     g->is_trimmed ? "Trimeado" : "Completo");
            guiDrawTextTrunc(fb, stride, rx_row + 70, ry_row + 39, sub_line, 1, 410, is_sel ? COL_ACCENT_CYAN : COL_TEXT_MUTED);

            if (is_cur_mounted) {
                guiDrawBadge(fb, stride, rx_row + rw_row - 84, ry_row + 10, "MONTADO", COL_ACCENT_GREEN, COL_TEXT_DARK);
            } else if (g->valid_xci) {
                guiDrawBadge(fb, stride, rx_row + rw_row - 72, ry_row + 10, "XCI OK", COL_ACCENT_GREEN_D, COL_ACCENT_GREEN);
            } else {
                guiDrawBadge(fb, stride, rx_row + rw_row - 72, ry_row + 10, "ERROR", COL_ACCENT_RED_D, COL_ACCENT_RED);
            }
            /* Mini icono SD / USB en cada fila de la lista tecnica */
            {
                const char *row_src = g->is_usb
                    ? (g->usb_fs_type == VGC_USB_FS_NTFS ? "USB NTFS" : "USB exFAT")
                    : "SD";
                int sbw = guiMeasureSourceBadge(g->is_usb, row_src);
                int sbx = rx_row + rw_row - sbw - 10;
                guiDrawSourceBadge(fb, stride, sbx, ry_row + 36, g->is_usb, row_src);
                if (g->is_split) {
                    guiDrawBadge(fb, stride, sbx - 60, ry_row + 36, "SPLIT", COL_CARD_BG, COL_ACCENT_GOLD);
                }
            }
        }
    }

    /* Panel Derecho: Ficha Tecnica Completa XCI/HFS0/NCA (x = 648..1256, y = 126..654) */
    const int rx = 648, ry = 126, rw = 608, rh = 528;
    guiFillRoundedRect(fb, stride, rx, ry, rw, rh, 8, COL_PANEL_BG);
    guiDrawRectBorder(fb, stride, rx, ry, rw, rh, 1, COL_BORDER);

    guiFillRect(fb, stride, rx + 1, ry + 1, rw - 2, 32, COL_PANEL_ALT);
    guiDrawText(fb, stride, rx + 16, ry + 11, "FICHA TECNICA DEL CARTUCHO XCI, HFS0 Y NCAs", 1, COL_ACCENT_CYAN);

    if (g_game_count > 0 && g_selected_idx >= 0 && g_selected_idx < g_game_count) {
        const GameEntry *sel = &g_games[g_selected_idx];

        const int cov_x = rx + 16;
        const int cov_y = ry + 44;
        guiFillRoundedRect(fb, stride, cov_x - 3, cov_y - 3, LIST_COVER_SIZE + 6, LIST_COVER_SIZE + 6, 8, COL_ACCENT_CYAN);
        if (sel->cover_rgba) {
            guiBlitCoverScaledRgba(fb, stride, cov_x, cov_y, sel->cover_rgba, COVER_SIZE, COVER_SIZE,
                                   LIST_COVER_SIZE, LIST_COVER_SIZE, 6);
        }

        if (sel->has_real_cover) {
            guiDrawBadge(fb, stride, cov_x + 14, cov_y + LIST_COVER_SIZE + 8, "CARATULA OFICIAL", COL_ACCENT_GREEN_D, COL_ACCENT_GREEN);
        } else {
            guiDrawBadge(fb, stride, cov_x + 16, cov_y + LIST_COVER_SIZE + 8, "ARTE CARTUCHO XCI", COL_CARD_SEL, COL_ACCENT_GOLD);
        }

        const int tx = rx + 212;
        const int max_tw = rw - 226;
        guiDrawTextWrapped2(fb, stride, tx, cov_y + 2, sel->title_name, 2, max_tw, 4, false, COL_TEXT_WHITE);

        char pub_line[180];
        snprintf(pub_line, sizeof(pub_line), "Editor: %s  |  %s", sel->publisher, sel->version);
        guiDrawTextTrunc(fb, stride, tx, cov_y + 48, pub_line, 1, max_tw, COL_ACCENT_GOLD);

        char id1[96], id2[128], sz_line[96], fmt_line[96], sz_str[32];
        formatSizeCompact(sel->size_bytes, sz_str, sizeof(sz_str));
        snprintf(id1, sizeof(id1), "Title ID   : 0x%016llX", (unsigned long long)sel->title_id);
        if (sel->is_usb) {
            snprintf(id2, sizeof(id2), "Origen     : USB (%s)%s%s",
                     vgcUsbFsTypeToString(sel->usb_fs_type),
                     sel->usb_vol_label[0] ? " - " : "",
                     sel->usb_vol_label);
        } else {
            snprintf(id2, sizeof(id2), "Origen     : microSD (sdmc:/)");
        }
        snprintf(sz_line, sizeof(sz_line), "Tamano XCI : %s (%llu MB) [%s]",
                 sz_str, (unsigned long long)(sel->size_bytes / (1024ULL * 1024ULL)),
                 sel->is_trimmed ? "Trimeado" : "Completo");
        snprintf(fmt_line, sizeof(fmt_line), "Capacidad  : %s (0x%02X) | %s",
                 vgcCardSizeIdToString(sel->rom_size_code), (unsigned)sel->rom_size_code,
                 sel->is_split ? "FAT32 Split (.xc0)" : "XCI Unico");

        guiDrawText(fb, stride, tx, cov_y + 70,  id1,      1, COL_TEXT_LIGHT);
        guiDrawTextTrunc(fb, stride, tx, cov_y + 88,  id2, 1, max_tw, sel->is_usb ? COL_ACCENT_ORANGE : COL_ACCENT_CYAN);
        guiDrawText(fb, stride, tx, cov_y + 106, sz_line,  1, COL_TEXT_LIGHT);
        guiDrawText(fb, stride, tx, cov_y + 124, fmt_line, 1, COL_TEXT_LIGHT);

        const int btn_x = tx, btn_y = cov_y + 146, btn_w = max_tw, btn_h = 34;
        guiFillRoundedRect(fb, stride, btn_x, btn_y, btn_w, btn_h, 6, sel->valid_xci ? COL_ACCENT_GREEN : COL_ACCENT_RED_D);
        const char *btn_lbl = sel->valid_xci ? "[A] MONTAR XCI Y VOLVER AL HOME" : "XCI INVALIDO (NO MONTABLE)";
        int blw = guiMeasureText(btn_lbl, 1);
        guiDrawText(fb, stride, btn_x + (btn_w - blw) / 2, btn_y + 13, btn_lbl, 1,
                    sel->valid_xci ? COL_TEXT_DARK : COL_TEXT_WHITE);

        /* Tabla XCI / HFS0 */
        const int ty0 = ry + 260;
        guiFillRoundedRect(fb, stride, rx + 14, ty0, rw - 28, 108, 6, COL_CARD_BG);
        guiDrawRectBorder(fb, stride, rx + 14, ty0, rw - 28, 108, 1, COL_BORDER);
        guiDrawText(fb, stride, rx + 26, ty0 + 10, "ESTRUCTURA INTERNA DEL CARTUCHO (XCI HEADER & HFS0):", 1, COL_ACCENT_CYAN);

        char t1[160], t2[160], t3[160], t4[160];
        snprintf(t1, sizeof(t1), "Archivo      : %s", sel->path);
        snprintf(t2, sizeof(t2), "Cabecera XCI : Magic='HEAD' | Ver=0x%02X | Flags=0x%02X | Flags2=0x%02X (%s)",
                 (unsigned)sel->header_version, (unsigned)sel->flags1, (unsigned)sel->flags2,
                 (sel->flags2 & 1) ? "Switch 2 / T2" : "Switch 1 Compatible");
        snprintf(t3, sizeof(t3), "Root HFS0    : Offset 0x%08llX | Particiones (%u): %s",
                 (unsigned long long)sel->root_hfs0_offset, (unsigned)sel->partition_count,
                 sel->partitions_str[0] ? sel->partitions_str : "ninguna");
        snprintf(t4, sizeof(t4), "Part. Secure : Offset 0x%08llX | Tamano %.2f MB | CNMT=%s | NCAs=%u",
                 (unsigned long long)sel->secure_offset,
                 (double)sel->secure_size / (1024.0 * 1024.0),
                 sel->has_cnmt_nca ? "SI" : "NO", (unsigned)sel->nca_count);

        guiDrawTextTrunc(fb, stride, rx + 26, ty0 + 30, t1, 1, rw - 52, COL_TEXT_WHITE);
        guiDrawTextTrunc(fb, stride, rx + 26, ty0 + 48, t2, 1, rw - 52, COL_TEXT_LIGHT);
        guiDrawTextTrunc(fb, stride, rx + 26, ty0 + 66, t3, 1, rw - 52, COL_TEXT_LIGHT);
        guiDrawTextTrunc(fb, stride, rx + 26, ty0 + 84, t4, 1, rw - 52, COL_ACCENT_GREEN);

        /* Tabla NCAs */
        const int ny0 = ry + 376;
        guiFillRoundedRect(fb, stride, rx + 14, ny0, rw - 28, 138, 6, COL_CARD_BG);
        guiDrawRectBorder(fb, stride, rx + 14, ny0, rw - 28, 138, 1, COL_BORDER);
        char nca_hdr[128];
        snprintf(nca_hdr, sizeof(nca_hdr), "ARCHIVOS NCA EN PARTICION SECURE (%u detectados):", (unsigned)sel->nca_count);
        guiDrawText(fb, stride, rx + 26, ny0 + 10, nca_hdr, 1, COL_ACCENT_CYAN);

        for (uint32_t ni = 0; ni < sel->preview_nca_count && ni < 5; ni++) {
            const NcaPreviewEntry *ne = &sel->preview_ncas[ni];
            double nca_mb = (double)ne->size / (1024.0 * 1024.0);
            double nca_kb = (double)ne->size / 1024.0;
            const char *nca_type = ne->is_cnmt ? "[META CNMT]" : (ne->size <= 16 * 1024 * 1024 ? "[CONTROL/LEGAL]" : "[PROGRAMA/DATOS]");
            char nca_line[160];
            if (nca_mb >= 1.0) {
                snprintf(nca_line, sizeof(nca_line), "%u. %-38.38s %8.2f MB  %s", (unsigned)(ni + 1), ne->name, nca_mb, nca_type);
            } else {
                snprintf(nca_line, sizeof(nca_line), "%u. %-38.38s %8.1f KB  %s", (unsigned)(ni + 1), ne->name, nca_kb, nca_type);
            }
            guiDrawTextTrunc(fb, stride, rx + 26, ny0 + 30 + (int)ni * 20, nca_line, 1, rw - 52,
                             ne->is_cnmt ? COL_ACCENT_GOLD : COL_TEXT_LIGHT);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Renderizado completo del Dashboard Grafico 1280x720 RGBA8888               */
/* -------------------------------------------------------------------------- */
static void renderGUI(void) {
    if (!g_fb_ready) return;

    uint32_t stride_bytes = 0;
    uint32_t *fb = (uint32_t *)framebufferBegin(&g_fb, &stride_bytes);
    if (!fb) return;
    uint32_t stride = stride_bytes / sizeof(uint32_t);

    /* 1. Fondo general degradado y barra superior (Header 62 px) */
    guiFillVerticalGradient(fb, stride, 0, 0, GUI_WIDTH, GUI_HEIGHT, COL_BG_TOP, COL_BG_BOTTOM);
    guiFillRect(fb, stride, 0, 0, GUI_WIDTH, 62, COL_HEADER_BG);
    guiFillRect(fb, stride, 0, 61, GUI_WIDTH, 2, COL_ACCENT_CYAN);

    /* Logo cartucho Switch */
    guiFillRoundedRect(fb, stride, 24, 11, 36, 40, 5, COL_ACCENT_RED);
    guiDrawText(fb, stride, 30, 27, "XCI", 1, COL_TEXT_WHITE);

    guiDrawText(fb, stride, 72, 13, "STRATOSNX XCI LOADER", 2, COL_TEXT_WHITE);
    guiDrawText(fb, stride, 72, 37, "VIRTUAL GAMECARD MANAGER v3.1  |  microSD + USB NTFS/exFAT", 1, COL_ACCENT_CYAN);

    /* Selector tactil de modo de vista en el Header (x = 550..740, y = 16..46) */
    guiFillRoundedRect(fb, stride, 550, 16, 190, 30, 6, COL_ACCENT_CYAN_D);
    guiDrawRectBorder(fb, stride, 550, 16, 190, 30, 1, COL_ACCENT_CYAN);
    const char *view_lbl = (g_view_mode == VIEW_MODE_COVERS) ? "[R] VISTA: CARATULAS" : "[R] VISTA: TECNICA";
    int vlw = guiMeasureText(view_lbl, 1);
    guiDrawText(fb, stride, 550 + (190 - vlw) / 2, 27, view_lbl, 1, COL_TEXT_WHITE);

    /* Indicador dinamico de estado USB (x = 752..972, y = 16..46) */
    {
        uint32_t usb_bg  = COL_CARD_BG;
        uint32_t usb_brd = COL_BORDER;
        uint32_t usb_fg  = COL_TEXT_MUTED;
        char usb_pill[40] = "USB: SIN DISPOSITIVO";

        if (g_usb_state_valid && g_usb_state.has_fat32_usb && !g_usb_state.has_usable_usb) {
            usb_bg  = COL_ACCENT_RED_D;
            usb_brd = COL_ACCENT_RED;
            usb_fg  = COL_TEXT_WHITE;
            snprintf(usb_pill, sizeof(usb_pill), "USB: FAT32 RECHAZADO!");
        } else if (g_usb_state_valid && g_usb_state.has_usable_usb) {
            usb_bg  = COL_ACCENT_ORANGE_D;
            usb_brd = COL_ACCENT_ORANGE;
            usb_fg  = COL_ACCENT_ORANGE;
            snprintf(usb_pill, sizeof(usb_pill), "USB: %d XCI (%s)", g_usb_game_count, getUsbActiveFsSummary());
        } else if (g_usb_state_valid && g_usb_state.device_connected) {
            usb_bg  = COL_CARD_SEL;
            usb_brd = COL_ACCENT_GOLD;
            usb_fg  = COL_ACCENT_GOLD;
            snprintf(usb_pill, sizeof(usb_pill), "USB: SIN PARTICION OK");
        }
        guiFillRoundedRect(fb, stride, 752, 16, 220, 30, 6, usb_bg);
        guiDrawRectBorder(fb, stride, 752, 16, 220, 30, 1, usb_brd);
        guiDrawMiniUsbIcon(fb, stride, 762, 25, usb_fg);
        guiDrawTextTrunc(fb, stride, 780, 27, usb_pill, 1, 186, usb_fg);
    }

    /* Estado del Sysmodulo y contador en esquina superior derecha */
    if (isSysmoduleBootOk()) {
        guiDrawBadge(fb, stride, 984, 12, "SYSMODULO 4200000000000562: OK", COL_ACCENT_GREEN_D, COL_ACCENT_GREEN);
    } else {
        guiDrawBadge(fb, stride, 984, 12, "SYSMODULO: VERIFICAR BOOT2.FLAG", COL_ACCENT_RED_D, COL_ACCENT_RED);
    }
    char count_badge[64];
    snprintf(count_badge, sizeof(count_badge), "CATALOGO: %d (%d SD | %d USB)", g_game_count, g_sd_game_count, g_usb_game_count);
    guiDrawBadge(fb, stride, 984, 34, count_badge, COL_CARD_SEL, COL_ACCENT_GOLD);

    /* 2. Barra compacta de Ranura Virtual de Cartucho (y = 70..118, h = 48 px) */
    VgcMountedState m_state;
    memset(&m_state, 0, sizeof(m_state));
    bool is_mounted = readMountedState(&m_state);
    VgcStatusPacket sp;
    bool has_status = readStatusPacket(&sp);
    bool slot_active = (is_mounted || (has_status && sp.status == 1));
    bool fat32_only_warn = (!slot_active && g_usb_state_valid && g_usb_state.has_fat32_usb && !g_usb_state.has_usable_usb);

    guiFillRoundedRect(fb, stride, 24, 70, 1232, 48, 8,
                       slot_active ? RGBA8(16, 50, 38, 255) : (fat32_only_warn ? COL_ACCENT_RED_D : COL_PANEL_BG));
    guiDrawRectBorder(fb, stride, 24, 70, 1232, 48, 1,
                      slot_active ? COL_ACCENT_GREEN : (fat32_only_warn ? COL_ACCENT_RED : COL_BORDER));

    if (slot_active) {
        const GameEntry *mg = findMountedGameEntry(m_state.xci_path);
        bool mounted_is_usb = vgcIsUsbPath(m_state.xci_path);
        int text_x = 38;
        if (mg && mg->thumb_rgba) {
            guiBlitCoverScaledRgba(fb, stride, 34, 76, mg->thumb_rgba, THUMB_SIZE, THUMB_SIZE, 36, 36, 5);
            guiDrawRectBorder(fb, stride, 34, 76, 36, 36, 1, COL_ACCENT_GREEN);
            text_x = 80;
        }
        guiDrawBadge(fb, stride, text_x, 78, "RANURA ACTIVA", COL_ACCENT_GREEN, COL_TEXT_DARK);
        int sbw = guiDrawSourceBadge(fb, stride, text_x + 124, 78, mounted_is_usb, mounted_is_usb ? "USB" : "SD");
        const char *mtitle = (mg && mg->title_name[0]) ? mg->title_name : m_state.xci_path;
        guiDrawTextTrunc(fb, stride, text_x + 132 + sbw, 83, mtitle, 1, 740, COL_TEXT_WHITE);

        char slot_info[180];
        snprintf(slot_info, sizeof(slot_info),
                 "TitleID: 0x%016llX  |  Handle: 0x%08X  |  %s",
                 (unsigned long long)m_state.title_id,
                 m_state.virtual_handle ? m_state.virtual_handle : 0x56474301,
                 m_state.xci_path);
        guiDrawTextTrunc(fb, stride, text_x, 102, slot_info, 1, 1000, COL_ACCENT_GREEN);

        /* Boton tactil de expulsion rapida */
        guiFillRoundedRect(fb, stride, 1110, 79, 132, 30, 6, COL_ACCENT_RED_D);
        guiDrawRectBorder(fb, stride, 1110, 79, 132, 30, 1, COL_ACCENT_RED);
        guiDrawText(fb, stride, 1126, 90, "EXPULSAR [Y]", 1, COL_TEXT_WHITE);
    } else if (fat32_only_warn) {
        guiDrawBadge(fb, stride, 38, 78, "USB FAT32 NO COMPATIBLE", COL_ACCENT_RED, COL_TEXT_WHITE);
        guiDrawTextTrunc(fb, stride, 246, 83,
                         "El dispositivo USB conectado esta en formato FAT32 y no se puede utilizar (no se usan XCI cortados).",
                         1, 990, COL_TEXT_WHITE);
        guiDrawTextTrunc(fb, stride, 38, 102,
                         "Formatea tu USB en NTFS o exFAT para ver sus juegos .XCI. Mostrando unicamente los juegos de la microSD.",
                         1, 1200, COL_ACCENT_GOLD);
    } else {
        guiDrawBadge(fb, stride, 38, 78, "RANURA VACIA", COL_CARD_BG, COL_TEXT_MUTED);
        guiDrawText(fb, stride, 154, 83, "Ningun cartucho XCI montado actualmente  (GPIO 15 neutral)", 1, COL_TEXT_LIGHT);
        guiDrawText(fb, stride, 38, 102, "Elige una caratula de microSD o USB (NTFS/exFAT) y presiona [A] para montar el XCI y volver al Menu Home.", 1, COL_TEXT_MUTED);
    }

    /* 3. Cuerpo Principal segun Modo de Vista */
    if (g_view_mode == VIEW_MODE_COVERS) {
        renderCoverGalleryView(fb, stride, slot_active, &m_state);
    } else {
        renderTechnicalListView(fb, stride, slot_active, &m_state);
    }

    /* 4. Barra Inferior de Estado y Controles (y = 662..720) */
    guiFillRect(fb, stride, 0, 662, GUI_WIDTH, 58, COL_FOOTER_BG);
    guiFillRect(fb, stride, 0, 662, GUI_WIDTH, 1, COL_BORDER);

    if (g_status_msg[0] != '\0') {
        guiDrawBadge(fb, stride, 24, 670, g_status_is_err ? "AVISO" : "ESTADO",
                     g_status_is_err ? COL_ACCENT_RED : COL_ACCENT_GREEN,
                     g_status_is_err ? COL_TEXT_WHITE : COL_TEXT_DARK);
        guiDrawTextTrunc(fb, stride, 98, 675, g_status_msg, 1, 1154,
                         g_status_is_err ? COL_ACCENT_RED : COL_ACCENT_GREEN);
    }

    int ctrl_y = (g_status_msg[0] != '\0') ? 694 : 682;
    guiDrawBadge(fb, stride,   24, ctrl_y, "[A] Montar XCI",          COL_ACCENT_GREEN_D, COL_ACCENT_GREEN);
    guiDrawBadge(fb, stride,  166, ctrl_y, "[Y] Expulsar",            COL_CARD_SEL,       COL_ACCENT_GOLD);
    guiDrawBadge(fb, stride,  286, ctrl_y, "[R] Cambiar Vista",       COL_ACCENT_CYAN_D,  COL_ACCENT_CYAN);
    guiDrawBadge(fb, stride,  454, ctrl_y, "[X] Re-escanear SD/USB",  COL_CARD_SEL,       COL_TEXT_WHITE);
    guiDrawBadge(fb, stride,  654, ctrl_y, "[ZL+X] Refrescar Covers", COL_CARD_BG,        COL_ACCENT_GOLD);
    guiDrawBadge(fb, stride,  858, ctrl_y, "[Cruceta/Tactil] Elegir", COL_CARD_BG,        COL_TEXT_LIGHT);
    guiDrawBadge(fb, stride, 1076, ctrl_y, "[+] Salir",               COL_ACCENT_RED_D,   COL_ACCENT_RED);

    framebufferEnd(&g_fb);
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    Result set_rc = setInitialize();

    NWindow *win = nwindowGetDefault();
    framebufferCreate(&g_fb, win, GUI_WIDTH, GUI_HEIGHT, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&g_fb);
    g_fb_ready = true;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP] StratosNX XCI Loader v3.1 (Galeria microSD + USB NTFS/exFAT Hot-Plug) iniciado (set_rc=0x%X).", set_rc);
    vgcHomeMarkerAcquire("XCI_Loader_NX_V1");

    setStatusBanner("Escaneando microSD y USB (NTFS/exFAT) y cargando caratulas XCI...", false);
    renderGUI();

    rescanAllDirectories(false);
    int real_covers = 0;
    for (int i = 0; i < g_game_count; i++) {
        if (g_games[i].has_real_cover) real_covers++;
    }
    vgcLog("[XCI-APP] Escaneo inicial completado: %d XCI (%d microSD, %d USB, %d caratulas oficiales).",
           g_game_count, g_sd_game_count, g_usb_game_count, real_covers);
    applyDefaultStatusBanner(NULL);
    renderGUI();

    bool return_to_home     = false;
    bool prev_touched       = false;
    uint32_t usb_poll_ticks = 0;

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);
        bool trigger_mount   = false;
        bool trigger_unmount = false;
        bool needs_redraw    = false;

        /* Deteccion dinamica de conexion/desconexion USB (hot-plug) cada ~250 ms */
        usb_poll_ticks++;
        if (usb_poll_ticks >= 15) {
            usb_poll_ticks = 0;
            uint32_t cur_gen = 0;
            bool has_usb_file = peekUsbStateGeneration(&cur_gen);
            if ((has_usb_file != g_usb_state_valid) || (has_usb_file && cur_gen != g_last_usb_gen)) {
                char prev_path[512] = "";
                if (g_game_count > 0 && g_selected_idx >= 0 && g_selected_idx < g_game_count) {
                    strncpy(prev_path, g_games[g_selected_idx].path, sizeof(prev_path) - 1);
                }
                bool prev_usable = (g_usb_state_valid && g_usb_state.has_usable_usb);
                vgcLog("[XCI-APP][USB] Cambio hot-plug detectado (valid=%d->%d, gen=%u->%u). Actualizando catalogo...",
                       g_usb_state_valid ? 1 : 0, has_usb_file ? 1 : 0, g_last_usb_gen, cur_gen);

                setStatusBanner("Cambio en dispositivo USB detectado! Actualizando lista de juegos...", false);
                renderGUI();

                rescanAllDirectories(false);

                if (prev_path[0]) {
                    for (int i = 0; i < g_game_count; i++) {
                        if (strcasecmp(g_games[i].path, prev_path) == 0) {
                            g_selected_idx = i;
                            break;
                        }
                    }
                }
                if (g_selected_idx >= g_game_count && g_game_count > 0) {
                    g_selected_idx = g_game_count - 1;
                }

                if (g_usb_state_valid && g_usb_state.has_usable_usb) {
                    applyDefaultStatusBanner("USB conectado: ");
                } else if (g_usb_state_valid && g_usb_state.has_fat32_usb) {
                    applyDefaultStatusBanner(NULL);
                } else if (prev_usable) {
                    applyDefaultStatusBanner("USB desconectado. ");
                } else {
                    applyDefaultStatusBanner("Estado USB actualizado: ");
                }

                vgcLog("[XCI-APP][USB] Catalogo actualizado tras hot-plug: %d total (%d SD, %d USB, fat32=%u).",
                       g_game_count, g_sd_game_count, g_usb_game_count,
                       g_usb_state_valid ? g_usb_state.has_fat32_usb : 0);
                needs_redraw = true;
            }
        }

        if (kDown & HidNpadButton_Plus) {
            break;
        }

        /* Alternar entre Galeria de Caratulas y Vista Tecnica */
        if (kDown & (HidNpadButton_R | HidNpadButton_L | HidNpadButton_ZR)) {
            g_view_mode = (g_view_mode == VIEW_MODE_COVERS) ? VIEW_MODE_LIST : VIEW_MODE_COVERS;
            needs_redraw = true;
        }

        if (g_game_count > 0) {
            if (g_view_mode == VIEW_MODE_COVERS) {
                /* Navegacion 2D en cuadricula 4x2 */
                if (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_StickRRight)) {
                    g_selected_idx = (g_selected_idx + 1) % g_game_count;
                    needs_redraw = true;
                }
                if (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft | HidNpadButton_StickRLeft)) {
                    g_selected_idx = (g_selected_idx - 1 + g_game_count) % g_game_count;
                    needs_redraw = true;
                }
                if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown | HidNpadButton_StickRDown)) {
                    int next = g_selected_idx + GRID_COLS;
                    if (next < g_game_count) g_selected_idx = next;
                    else g_selected_idx = g_game_count - 1;
                    needs_redraw = true;
                }
                if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp | HidNpadButton_StickRUp)) {
                    int prev = g_selected_idx - GRID_COLS;
                    if (prev >= 0) g_selected_idx = prev;
                    else g_selected_idx = 0;
                    needs_redraw = true;
                }
            } else {
                /* Navegacion vertical en vista lista tecnica */
                if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown | HidNpadButton_StickRDown)) {
                    g_selected_idx = (g_selected_idx + 1) % g_game_count;
                    needs_redraw = true;
                }
                if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp | HidNpadButton_StickRUp)) {
                    g_selected_idx = (g_selected_idx - 1 + g_game_count) % g_game_count;
                    needs_redraw = true;
                }
            }
        }

        if (kDown & HidNpadButton_A) {
            trigger_mount = true;
        }

        if (kDown & HidNpadButton_Y) {
            trigger_unmount = true;
        }

        if (kDown & HidNpadButton_X) {
            bool force_refresh = (kHeld & HidNpadButton_ZL) != 0;
            setStatusBanner(force_refresh ? "Re-extrayendo todas las caratulas desde microSD y USB..." : "Re-escaneando microSD y USB (NTFS/exFAT)...", false);
            renderGUI();
            rescanAllDirectories(force_refresh);
            applyDefaultStatusBanner("Re-escaneo OK: ");
            needs_redraw = true;
        }

        /* Soporte tactil para ambas vistas */
        HidTouchScreenState touch_state;
        if (hidGetTouchScreenStates(&touch_state, 1) > 0 && touch_state.count > 0) {
            if (!prev_touched) {
                int tx = touch_state.touches[0].x;
                int ty = touch_state.touches[0].y;

                /* Boton tactil de cambio de vista en Header */
                if (tx >= 550 && tx <= 740 && ty >= 14 && ty <= 48) {
                    g_view_mode = (g_view_mode == VIEW_MODE_COVERS) ? VIEW_MODE_LIST : VIEW_MODE_COVERS;
                    needs_redraw = true;
                }
                /* Boton tactil "EXPULSAR [Y]" en barra de ranura */
                else if (tx >= 1110 && tx <= 1244 && ty >= 74 && ty <= 114) {
                    trigger_unmount = true;
                }
                else if (g_view_mode == VIEW_MODE_COVERS && g_game_count > 0) {
                    /* Toque en tarjeta de Galeria 4x2 */
                    const int start_x = 24 + 16;
                    const int start_y = 126 + 42;
                    if (tx >= start_x && tx < start_x + GRID_COLS * (GRID_CARD_W + GRID_GAP_X) &&
                        ty >= start_y && ty < start_y + GRID_VISIBLE_ROWS * (GRID_CARD_H + GRID_GAP_Y)) {
                        int col = (tx - start_x) / (GRID_CARD_W + GRID_GAP_X);
                        int vr  = (ty - start_y) / (GRID_CARD_H + GRID_GAP_Y);
                        int local_x = (tx - start_x) % (GRID_CARD_W + GRID_GAP_X);
                        int local_y = (ty - start_y) % (GRID_CARD_H + GRID_GAP_Y);
                        if (local_x < GRID_CARD_W && local_y < GRID_CARD_H) {
                            int idx = (g_grid_scroll_row + vr) * GRID_COLS + col;
                            if (idx >= 0 && idx < g_game_count) {
                                if (g_selected_idx == idx) {
                                    trigger_mount = true;
                                } else {
                                    g_selected_idx = idx;
                                    needs_redraw = true;
                                }
                            }
                        }
                    }
                    /* Toque en boton verde "[A] MONTAR XCI" del panel Hero derecho */
                    else if (tx >= 894 && tx <= 1242 && ty >= 602 && ty <= 644) {
                        trigger_mount = true;
                    }
                } else if (g_view_mode == VIEW_MODE_LIST && g_game_count > 0) {
                    /* Toque en lista izquierda */
                    if (tx >= 34 && tx <= 626 && ty >= 166 && ty <= 648) {
                        int row = (ty - 166) / 69;
                        int idx = g_list_scroll_top + row;
                        if (row >= 0 && row < VISIBLE_LIST_ROWS && idx < g_game_count) {
                            if (g_selected_idx == idx) {
                                trigger_mount = true;
                            } else {
                                g_selected_idx = idx;
                                needs_redraw = true;
                            }
                        }
                    }
                    /* Toque en boton verde del panel derecho tecnico */
                    else if (tx >= 860 && tx <= 1242 && ty >= 316 && ty <= 354) {
                        trigger_mount = true;
                    }
                }
            }
            prev_touched = true;
        } else {
            prev_touched = false;
        }

        if (trigger_unmount) {
            sendUnmountCommand();
            needs_redraw = true;
        }

        if (trigger_mount && g_game_count > 0) {
            const GameEntry *sel = &g_games[g_selected_idx];
            if (!sel->valid_xci) {
                char err_msg[180];
                snprintf(err_msg, sizeof(err_msg),
                         "Montaje cancelado: el XCI no supero la validacion HFS0 (err=%d).", sel->parse_error);
                setStatusBanner(err_msg, true);
                vgcLog("[XCI-APP][WARN] %s", g_status_msg);
                renderGUI();
            } else if (sendMountCommand(sel)) {
                renderGUI();
                svcSleepThread(400000000ULL);
                vgcLog("[XCI-APP] Regresando automaticamente al Menu Home tras montar el XCI.");
                return_to_home = true;
                break;
            } else {
                renderGUI();
            }
        }

        if (needs_redraw) {
            renderGUI();
        }

        svcSleepThread(16666666ULL); /* ~60 FPS */
    }

    vgcLog("[XCI-APP] Cerrando aplicacion StratosNX XCI Loader (return_to_home=%d).", return_to_home ? 1 : 0);
    if (return_to_home) {
        AppletType at = appletGetAppletType();
        Result hrc = appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing);
        Result erc = 0;
        if (R_FAILED(hrc) && at == AppletType_LibraryApplet) {
            erc = appletRequestExitToSelf();
        }
        vgcLog("[XCI-APP] Regreso limpio al Menu Home: AppletType=%d, HomeBtn_rc=0x%X, ExitSelf_rc=0x%X",
               (int)at, hrc, erc);

        bool exit_signaled = false;
        for (int w = 0; w < 60; w++) {
            if (!appletMainLoop()) {
                exit_signaled = true;
                break;
            }
            if (w == 20 && at == AppletType_LibraryApplet && R_SUCCEEDED(hrc)) {
                erc = appletRequestExitToSelf();
                vgcLog("[XCI-APP] Solicitud adicional appletRequestExitToSelf() -> rc=0x%X", erc);
            }
            svcSleepThread(20000000ULL);
        }
        vgcLog("[XCI-APP] Fin espera de transicion Home (exit_signaled=%d). Saliendo limpiamente.", exit_signaled ? 1 : 0);
        if (envHasNextLoad()) {
            envSetNextLoad("", "");
        }
    }

    freeAllGames();
    if (g_fb_ready) {
        framebufferClose(&g_fb);
        g_fb_ready = false;
    }
    if (R_SUCCEEDED(set_rc)) {
        setExit();
    }
    vgcHomeMarkerRelease();
    return 0;
}
