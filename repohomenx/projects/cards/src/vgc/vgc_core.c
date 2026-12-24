#include "vgc_core.h"
#include "vgc_debug.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

bool vgcIsUsbPath(const char *path) {
    if (!path) return false;
    const char *p = path;
    if (p[0] == '@') p++;
    if (strncasecmp(p, "usb", 3) != 0) return false;
    if (p[3] < '0' || p[3] > '7') return false;
    return p[4] == ':';
}

#ifdef __SWITCH__
static Result vgcOpenUsbStorageByPath(const char *usb_path, FsStorage *out_storage) {
    if (!usb_path || !out_storage) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    memset(out_storage, 0, sizeof(FsStorage));

    char send_path[FS_MAX_PATH];
    memset(send_path, 0, sizeof(send_path));
    if (usb_path[0] == '@') {
        snprintf(send_path, sizeof(send_path), "%s", usb_path);
    } else {
        /* "usb0:/..." -> "@Usb0:/..." para intercepcion segura en fsp-srv cmd 206 */
        snprintf(send_path, sizeof(send_path), "@Usb%s", usb_path + 3);
    }

    const struct {
        u8  content_attributes;
        u8  pad[3];
        u32 fs_type;
    } in = { 0, { 0, 0, 0 }, 0 };

    return serviceDispatchIn(fsGetServiceSession(), 206, in,
        .buffer_attrs = { SfBufferAttr_HipcPointer | SfBufferAttr_In },
        .buffers = { { send_path, FS_MAX_PATH } },
        .out_num_objects = 1,
        .out_objects = &out_storage->s,
    );
}
#endif

static void safeCopyString(char *dest, size_t dest_size, const char *src) {
    if (!dest || dest_size == 0) return;
    if (!src) {
        dest[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < dest_size && src[i] != '\0') {
        dest[i] = src[i];
        i++;
    }
    dest[i] = '\0';
}

static bool checkFileExists(const char *path, uint64_t *out_size) {
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size >= 0) {
        if (out_size) *out_size = (uint64_t)st.st_size;
        return true;
    }
    return false;
}

/* Lectura directa usando un FILE* ya abierto (si disponible) para evitar abrir/cerrar el XCI en cada cabecera durante vgcOpen */
static VgcResult vgcReadWithOptionalFile(const VgcContext *ctx, FILE *open_fp, uint64_t abs_offset, void *buffer, size_t size) {
    if (!ctx || !buffer) return VGC_ERR_INVALID_ARG;
    if (size == 0) return VGC_OK;
    if (abs_offset > ctx->total_xci_size || size > ctx->total_xci_size - abs_offset) {
        return VGC_ERR_OUT_OF_BOUNDS;
    }
    if (open_fp && !ctx->is_usb && !ctx->is_split) {
        if (fseeko(open_fp, (off_t)abs_offset, SEEK_SET) != 0) return VGC_ERR_IO;
        if (fread(buffer, 1, size, open_fp) != size) return VGC_ERR_IO;
        return VGC_OK;
    }
    return vgcReadAbsoluteBytes(ctx, abs_offset, buffer, size);
}

const char* vgcCardSizeIdToString(uint8_t card_size_id) {
    switch (card_size_id) {
        case 0xFA: return "1 GB";
        case 0xF8: return "2 GB";
        case 0xF0: return "4 GB";
        case 0xE0: return "8 GB";
        case 0xE1: return "16 GB";
        case 0xE2: return "32 GB";
        default:   return "Desconocido";
    }
}

static VgcPartitionType identifyPartitionType(const char *name) {
    if (strcmp(name, "update") == 0) return VGC_PARTITION_UPDATE;
    if (strcmp(name, "normal") == 0) return VGC_PARTITION_NORMAL;
    if (strcmp(name, "secure") == 0) return VGC_PARTITION_SECURE;
    if (strcmp(name, "logo") == 0)   return VGC_PARTITION_LOGO;
    return VGC_PARTITION_UNKNOWN;
}

VgcResult vgcOpen(VgcContext *ctx, const char *path) {
    if (!ctx || !path) return VGC_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(VgcContext));
    safeCopyString(ctx->base_path, sizeof(ctx->base_path), path);

    /* 1. Si es ruta USB (NTFS/exFAT), abrir FsStorage directo via fs.mitm (sin soporte de splits .xc0) */
    if (vgcIsUsbPath(path)) {
#ifdef __SWITCH__
        Result usb_rc = vgcOpenUsbStorageByPath(path, &ctx->usb_storage);
        if (R_FAILED(usb_rc)) {
            vgcLog("[VGC-CORE][USB][ERR] OpenDataStorageByPath('%s') fallo rc=0x%X", path, usb_rc);
            return VGC_ERR_FILE_NOT_FOUND;
        }
        s64 usb_sz = 0;
        usb_rc = fsStorageGetSize(&ctx->usb_storage, &usb_sz);
        if (R_FAILED(usb_rc) || usb_sz < 0x200) {
            vgcLog("[VGC-CORE][USB][ERR] fsStorageGetSize('%s') fallo rc=0x%X sz=%lld", path, usb_rc, (long long)usb_sz);
            fsStorageClose(&ctx->usb_storage);
            return VGC_ERR_PARSE_FAILED;
        }
        ctx->is_usb = true;
        ctx->is_split = false;
        ctx->split_count = 1;
        safeCopyString(ctx->split_parts[0].path, sizeof(ctx->split_parts[0].path), path);
        ctx->split_parts[0].size = (uint64_t)usb_sz;
        ctx->split_parts[0].cumulative_offset = 0;
        ctx->total_xci_size = (uint64_t)usb_sz;
#else
        return VGC_ERR_FILE_NOT_FOUND;
#endif
    } else {
        /* 1b. Detección de archivos divididos FAT32 en microSD (.xc0, .xc1, ...) */
        char test_path[VGC_MAX_PATH_LEN + 16];
        size_t path_len = strlen(path);

        bool found_split = false;
        if (path_len > 4 && strcasecmp(path + path_len - 4, ".xci") == 0) {
            snprintf(test_path, sizeof(test_path), "%.*s.xc0", (int)(path_len - 4), path);
            if (checkFileExists(test_path, NULL)) {
                found_split = true;
            }
        } else if (path_len > 4 && strcasecmp(path + path_len - 4, ".xc0") == 0) {
            found_split = true;
        }

        if (found_split) {
            ctx->is_split = true;
            char prefix[VGC_MAX_PATH_LEN];
            snprintf(prefix, sizeof(prefix), "%.*s", (int)(path_len - 4), path);

            uint64_t cum_offset = 0;
            for (uint32_t i = 0; i < VGC_MAX_SPLIT_FILES; i++) {
                snprintf(test_path, sizeof(test_path), "%s.xc%u", prefix, (unsigned int)i);
                uint64_t part_size = 0;
                if (!checkFileExists(test_path, &part_size)) {
                    break;
                }
                if (part_size == 0 || cum_offset > UINT64_MAX - part_size) {
                    return VGC_ERR_PARSE_FAILED;
                }
                safeCopyString(ctx->split_parts[i].path, sizeof(ctx->split_parts[i].path), test_path);
                ctx->split_parts[i].size = part_size;
                ctx->split_parts[i].cumulative_offset = cum_offset;
                cum_offset += part_size;
                ctx->split_count++;
            }

            if (ctx->split_count == 0) {
                return VGC_ERR_FILE_NOT_FOUND;
            }
            ctx->total_xci_size = cum_offset;
        } else {
            ctx->is_split = false;
            ctx->split_count = 1;
            uint64_t single_size = 0;
            if (!checkFileExists(path, &single_size)) {
                return VGC_ERR_FILE_NOT_FOUND;
            }
            safeCopyString(ctx->split_parts[0].path, sizeof(ctx->split_parts[0].path), path);
            ctx->split_parts[0].size = single_size;
            ctx->split_parts[0].cumulative_offset = 0;
            ctx->total_xci_size = single_size;
        }
    }

    /* 2. Lectura y validación de la cabecera XCI ("HEAD") con un unico handle abierto en microSD */
    if (ctx->total_xci_size < 0x200) {
        vgcClose(ctx);
        return VGC_ERR_PARSE_FAILED;
    }

    FILE *fast_fp = (!ctx->is_usb && !ctx->is_split) ? fopen(ctx->split_parts[0].path, "rb") : NULL;

    VgcResult res = vgcReadWithOptionalFile(ctx, fast_fp, 0, &ctx->header, sizeof(VgcXciHeader));
    if (res != VGC_OK) { if (fast_fp) fclose(fast_fp); vgcClose(ctx); return res; }

    if (ctx->header.magic != VGC_XCI_MAGIC) {
        if (fast_fp) fclose(fast_fp);
        vgcClose(ctx);
        return VGC_ERR_INVALID_MAGIC;
    }

    /* 3. Lectura y validacion estricta de la cabecera Root HFS0 (campo 0x130: PartitionFsHeaderAddress) */
    uint64_t root_hfs0_off = ctx->header.root_hfs0_offset;
    if (root_hfs0_off < 0x200 || root_hfs0_off > ctx->total_xci_size - sizeof(VgcHfs0Header)) {
        if (fast_fp) fclose(fast_fp);
        vgcClose(ctx);
        return VGC_ERR_PARSE_FAILED;
    }

    VgcHfs0Header root_hfs0;
    res = vgcReadWithOptionalFile(ctx, fast_fp, root_hfs0_off, &root_hfs0, sizeof(VgcHfs0Header));
    if (res != VGC_OK) { if (fast_fp) fclose(fast_fp); vgcClose(ctx); return res; }

    if (root_hfs0.magic != VGC_HFS0_MAGIC) {
        if (fast_fp) fclose(fast_fp);
        vgcClose(ctx);
        return VGC_ERR_INVALID_MAGIC;
    }
    if (root_hfs0.num_files == 0 || root_hfs0.num_files > VGC_MAX_PARTITIONS || root_hfs0.string_table_size == 0 || root_hfs0.string_table_size > 1023) {
        if (fast_fp) fclose(fast_fp);
        vgcClose(ctx);
        return VGC_ERR_PARSE_FAILED;
    }

    uint32_t num_partitions = root_hfs0.num_files;
    uint64_t entries_size = (uint64_t)num_partitions * sizeof(VgcHfs0FileEntry);
    uint64_t str_table_off = root_hfs0_off + sizeof(VgcHfs0Header) + entries_size;
    uint64_t root_data_base = str_table_off + root_hfs0.string_table_size;
    if (root_data_base > ctx->total_xci_size) {
        if (fast_fp) fclose(fast_fp);
        vgcClose(ctx);
        return VGC_ERR_OUT_OF_BOUNDS;
    }

    /* Leer entries + string_table de Root HFS0 en UNA sola lectura contigua */
    uint8_t root_bulk[VGC_MAX_PARTITIONS * sizeof(VgcHfs0FileEntry) + 1024];
    size_t root_bulk_sz = (size_t)entries_size + (size_t)root_hfs0.string_table_size;
    res = vgcReadWithOptionalFile(ctx, fast_fp, root_hfs0_off + sizeof(VgcHfs0Header), root_bulk, root_bulk_sz);
    if (res != VGC_OK) { if (fast_fp) fclose(fast_fp); vgcClose(ctx); return res; }

    const VgcHfs0FileEntry *entries = (const VgcHfs0FileEntry *)root_bulk;
    char *str_table = (char *)(root_bulk + entries_size);
    size_t str_table_to_read = root_hfs0.string_table_size;
    str_table[str_table_to_read] = '\0';

    ctx->partition_count = num_partitions;
    for (uint32_t i = 0; i < num_partitions; i++) {
        if (entries[i].string_table_offset >= str_table_to_read) {
            if (fast_fp) fclose(fast_fp);
            vgcClose(ctx);
            return VGC_ERR_PARSE_FAILED;
        }
        if (entries[i].data_offset > ctx->total_xci_size - root_data_base) {
            if (fast_fp) fclose(fast_fp);
            vgcClose(ctx);
            return VGC_ERR_OUT_OF_BOUNDS;
        }
        uint64_t part_start = root_data_base + entries[i].data_offset;
        uint64_t max_avail  = ctx->total_xci_size - part_start;
        uint64_t part_size  = entries[i].data_size;
        /* Los XCI trimeados (nxdumptool/XCI-Cutter) suelen recortar el padding final de 0x200..0x10000 bytes
         * al limite de ValidDataEndAddress. Aceptamos el recorte de cola si la particion inicia dentro del archivo
         * y validamos estrictamente cada archivo NCA real dentro del HFS0 interno contra el tamaño fisico. */
        if (part_size > max_avail) {
            if (part_size - max_avail <= 0x100000ULL) {
                part_size = max_avail;
            } else {
                if (fast_fp) fclose(fast_fp);
                vgcClose(ctx);
                return VGC_ERR_OUT_OF_BOUNDS;
            }
        }
        const char *part_name = &str_table[entries[i].string_table_offset];
        safeCopyString(ctx->partitions[i].name, sizeof(ctx->partitions[i].name), part_name);
        ctx->partitions[i].type = identifyPartitionType(part_name);
        ctx->partitions[i].start_offset = part_start;
        ctx->partitions[i].size = part_size;
        ctx->partitions[i].num_files = 0;

        if (ctx->partitions[i].type == VGC_PARTITION_SECURE) {
            ctx->has_secure_partition = true;
            ctx->secure_partition_idx = i;
        }
    }

    /* 4. Si existe partición secure, parsear su HFS0 interno en heap (soporta Super-XCI con hasta 512 archivos / 32 KB strtab) */
    if (ctx->has_secure_partition) {
        VgcPartitionInfo *sec_part = &ctx->partitions[ctx->secure_partition_idx];
        if (sec_part->size >= sizeof(VgcHfs0Header)) {
            VgcHfs0Header sec_hfs0;
            res = vgcReadWithOptionalFile(ctx, fast_fp, sec_part->start_offset, &sec_hfs0, sizeof(VgcHfs0Header));
            if (res == VGC_OK && sec_hfs0.magic == VGC_HFS0_MAGIC && sec_hfs0.num_files > 0 && sec_hfs0.num_files <= VGC_MAX_SECURE_FILES) {
                uint32_t sec_files = sec_hfs0.num_files;
                uint64_t sec_entries_sz = (uint64_t)sec_files * sizeof(VgcHfs0FileEntry);
                uint64_t sec_str_off = sec_part->start_offset + sizeof(VgcHfs0Header) + sec_entries_sz;
                uint64_t sec_data_base = sec_str_off + sec_hfs0.string_table_size;

                if (sec_hfs0.string_table_size > 0 && sec_hfs0.string_table_size < VGC_MAX_SECURE_STRTAB &&
                    sec_data_base <= sec_part->start_offset + sec_part->size) {
                    size_t sec_bulk_sz = (size_t)sec_entries_sz + (size_t)sec_hfs0.string_table_size;
                    uint8_t *sec_bulk = (uint8_t *)malloc(sec_bulk_sz + 1);
                    VgcFileEntryInfo *parsed_files = (VgcFileEntryInfo *)calloc(sec_files, sizeof(VgcFileEntryInfo));
                    if (sec_bulk && parsed_files) {
                        if (vgcReadWithOptionalFile(ctx, fast_fp, sec_part->start_offset + sizeof(VgcHfs0Header), sec_bulk, sec_bulk_sz) == VGC_OK) {
                            const VgcHfs0FileEntry *sec_entries = (const VgcHfs0FileEntry *)sec_bulk;
                            char *sec_str = (char *)(sec_bulk + sec_entries_sz);
                            size_t sec_str_sz = sec_hfs0.string_table_size;
                            sec_str[sec_str_sz] = '\0';
                            uint32_t valid_count = 0;
                            uint64_t sec_end = sec_part->start_offset + sec_part->size;
                            for (uint32_t j = 0; j < sec_files; j++) {
                                if (sec_entries[j].string_table_offset >= sec_str_sz) continue;
                                if (sec_entries[j].data_offset > sec_end - sec_data_base) continue;
                                if (sec_entries[j].data_size > sec_end - (sec_data_base + sec_entries[j].data_offset)) continue;
                                const char *file_name = &sec_str[sec_entries[j].string_table_offset];
                                safeCopyString(parsed_files[valid_count].name, sizeof(parsed_files[valid_count].name), file_name);
                                parsed_files[valid_count].offset = sec_data_base + sec_entries[j].data_offset;
                                parsed_files[valid_count].size = sec_entries[j].data_size;
                                valid_count++;
                            }
                            sec_part->files = parsed_files;
                            sec_part->num_files = valid_count;
                            parsed_files = NULL;
                        }
                    }
                    free(parsed_files);
                    free(sec_bulk);
                }
            }
        }
    }

    if (fast_fp) fclose(fast_fp);

    ctx->virtual_handle = 0x56474301; /* Handle 'VGC\1' */
    ctx->is_mounted = true;
    return VGC_OK;
}

void vgcClose(VgcContext *ctx) {
    if (!ctx) return;
    for (uint32_t i = 0; i < VGC_MAX_PARTITIONS; i++) {
        if (ctx->partitions[i].files) {
            free(ctx->partitions[i].files);
            ctx->partitions[i].files = NULL;
        }
        ctx->partitions[i].num_files = 0;
    }
#ifdef __SWITCH__
    if (ctx->is_usb) {
        fsStorageClose(&ctx->usb_storage);
        ctx->is_usb = false;
    }
#endif
    ctx->is_mounted = false;
    ctx->virtual_handle = 0;
}

VgcResult vgcReadAbsoluteBytes(const VgcContext *ctx, uint64_t abs_offset, void *buffer, size_t size) {
    if (!ctx || !buffer) return VGC_ERR_INVALID_ARG;
    if (size == 0) return VGC_OK;

    if (abs_offset > ctx->total_xci_size || size > ctx->total_xci_size - abs_offset) {
        return VGC_ERR_OUT_OF_BOUNDS;
    }

#ifdef __SWITCH__
    if (ctx->is_usb) {
        Result rc = fsStorageRead((FsStorage *)&ctx->usb_storage, (s64)abs_offset, buffer, size);
        return R_SUCCEEDED(rc) ? VGC_OK : VGC_ERR_IO;
    }
#endif

    uint8_t *dst = (uint8_t *)buffer;
    uint64_t current_offset = abs_offset;
    size_t bytes_remaining = size;

    if (!ctx->is_split) {
        FILE *f = fopen(ctx->split_parts[0].path, "rb");
        if (!f) return VGC_ERR_IO;
        if (fseeko(f, (off_t)current_offset, SEEK_SET) != 0) {
            fclose(f);
            return VGC_ERR_IO;
        }
        size_t read_bytes = fread(dst, 1, bytes_remaining, f);
        fclose(f);
        if (read_bytes != bytes_remaining) return VGC_ERR_IO;
        return VGC_OK;
    }

    while (bytes_remaining > 0) {
        int part_idx = -1;
        for (uint32_t i = 0; i < ctx->split_count; i++) {
            uint64_t p_start = ctx->split_parts[i].cumulative_offset;
            uint64_t p_end = p_start + ctx->split_parts[i].size;
            if (current_offset >= p_start && current_offset < p_end) {
                part_idx = (int)i;
                break;
            }
        }

        if (part_idx < 0) {
            return VGC_ERR_OUT_OF_BOUNDS;
        }

        uint64_t in_part_offset = current_offset - ctx->split_parts[part_idx].cumulative_offset;
        uint64_t avail_in_part = ctx->split_parts[part_idx].size - in_part_offset;
        size_t to_read = (bytes_remaining < avail_in_part) ? bytes_remaining : (size_t)avail_in_part;

        FILE *f = fopen(ctx->split_parts[part_idx].path, "rb");
        if (!f) return VGC_ERR_IO;
        if (fseeko(f, (off_t)in_part_offset, SEEK_SET) != 0) {
            fclose(f);
            return VGC_ERR_IO;
        }
        size_t read_bytes = fread(dst, 1, to_read, f);
        fclose(f);
        if (read_bytes != to_read) return VGC_ERR_IO;

        current_offset += to_read;
        dst += to_read;
        bytes_remaining -= to_read;
    }

    return VGC_OK;
}

VgcResult vgcReadPartitionBytes(const VgcContext *ctx, VgcPartitionType partition, uint64_t offset, void *buffer, size_t size) {
    if (!ctx) return VGC_ERR_INVALID_ARG;

    for (uint32_t i = 0; i < ctx->partition_count; i++) {
        if (ctx->partitions[i].type == partition) {
            if (offset + size > ctx->partitions[i].size) {
                return VGC_ERR_OUT_OF_BOUNDS;
            }
            return vgcReadAbsoluteBytes(ctx, ctx->partitions[i].start_offset + offset, buffer, size);
        }
    }
    return VGC_ERR_PARTITION_NOT_FOUND;
}

VgcResult vgcGetPartitionInfo(const VgcContext *ctx, VgcPartitionType partition, uint64_t *out_base_offset, uint64_t *out_size) {
    if (!ctx) return VGC_ERR_INVALID_ARG;
    for (uint32_t i = 0; i < ctx->partition_count; i++) {
        if (ctx->partitions[i].type == partition) {
            if (out_base_offset) *out_base_offset = ctx->partitions[i].start_offset;
            if (out_size) *out_size = ctx->partitions[i].size;
            return VGC_OK;
        }
    }
    return VGC_ERR_PARTITION_NOT_FOUND;
}

VgcResult vgcExtractMetadata(const VgcContext *ctx, VgcGameMetadata *out_meta) {
    if (!ctx || !out_meta) return VGC_ERR_INVALID_ARG;
    memset(out_meta, 0, sizeof(VgcGameMetadata));

    out_meta->total_size = ctx->total_xci_size;
    out_meta->package_id = ctx->header.package_id;
    out_meta->title_id = ctx->header.package_id;
    out_meta->partition_count = ctx->partition_count;
    out_meta->rom_size_code = ctx->header.card_size_id;
    out_meta->has_cnmt_nca = false;

    const char *last_slash = strrchr(ctx->base_path, '/');
    const char *last_bslash = strrchr(ctx->base_path, '\\');
    const char *fn = ctx->base_path;
    if (last_slash && last_slash >= fn) fn = last_slash + 1;
    if (last_bslash && last_bslash >= fn) fn = last_bslash + 1;

    safeCopyString(out_meta->title_name, sizeof(out_meta->title_name), fn);
    size_t fn_len = strlen(out_meta->title_name);
    if (fn_len > 4 && (strcasecmp(out_meta->title_name + fn_len - 4, ".xci") == 0 ||
                       strcasecmp(out_meta->title_name + fn_len - 4, ".xc0") == 0)) {
        out_meta->title_name[fn_len - 4] = '\0';
    }

    safeCopyString(out_meta->publisher, sizeof(out_meta->publisher), "Nintendo Switch");
    safeCopyString(out_meta->version, sizeof(out_meta->version), "v1.0.0");

    if (ctx->has_secure_partition) {
        const VgcPartitionInfo *sec = &ctx->partitions[ctx->secure_partition_idx];
        out_meta->nca_count = sec->num_files;
        if (sec->files) {
            for (uint32_t i = 0; i < sec->num_files; i++) {
                if (strstr(sec->files[i].name, ".cnmt.nca") != NULL) {
                    out_meta->has_cnmt_nca = true;
                }
            }
        }
    }

    return VGC_OK;
}

static uint64_t fnv1aUpdate(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

uint64_t vgcComputeContentCacheKey(const VgcContext *ctx) {
    if (!ctx) return 0;
    uint64_t h = 0xCBF29CE484222325ULL;
    h = fnv1aUpdate(h, &ctx->header.package_id, sizeof(ctx->header.package_id));
    h = fnv1aUpdate(h, &ctx->total_xci_size, sizeof(ctx->total_xci_size));
    h = fnv1aUpdate(h, ctx->header.root_hfs0_hash, sizeof(ctx->header.root_hfs0_hash));
    h = fnv1aUpdate(h, ctx->header.initial_data_hash, sizeof(ctx->header.initial_data_hash));
    if (ctx->has_secure_partition) {
        const VgcPartitionInfo *sec = &ctx->partitions[ctx->secure_partition_idx];
        h = fnv1aUpdate(h, &sec->start_offset, sizeof(sec->start_offset));
        h = fnv1aUpdate(h, &sec->size, sizeof(sec->size));
        h = fnv1aUpdate(h, &sec->num_files, sizeof(sec->num_files));
        if (sec->files) {
            for (uint32_t i = 0; i < sec->num_files; i++) {
                h = fnv1aUpdate(h, sec->files[i].name, strlen(sec->files[i].name));
                h = fnv1aUpdate(h, &sec->files[i].offset, sizeof(sec->files[i].offset));
                h = fnv1aUpdate(h, &sec->files[i].size, sizeof(sec->files[i].size));
            }
        }
    }
    return (h != 0) ? h : 1ULL;
}

uint32_t vgcCacheMetadataNcas(const VgcContext *ctx) {
    if (!ctx || !ctx->has_secure_partition) return 0;

    mkdir("sdmc:/atmosphere", 0777);
    mkdir("sdmc:/atmosphere/vgc_cache", 0777);

    /* Limpiar NCAs previos en vgc_cache (preservando la subcarpeta de caratulas 'covers') */
    DIR *d = opendir("sdmc:/atmosphere/vgc_cache");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.' || strcmp(ent->d_name, "covers") == 0) continue;
            char old_path[600];
            snprintf(old_path, sizeof(old_path), "sdmc:/atmosphere/vgc_cache/%s", ent->d_name);
            remove(old_path);
        }
        closedir(d);
    }

    const VgcPartitionInfo *sec = &ctx->partitions[ctx->secure_partition_idx];
    if (!sec->files || sec->num_files == 0) return 0;
    const bool large_multi_dlc = (sec->num_files > 32);
    uint32_t cached_count = 0;
    uint8_t *buf = (uint8_t *)malloc(0x10000); /* 64 KB buffer */
    if (!buf) return 0;

    for (uint32_t i = 0; i < sec->num_files; i++) {
        const VgcFileEntryInfo *fe = &sec->files[i];
        bool is_meta_or_tik = (strstr(fe->name, ".cnmt.nca") != NULL ||
                               strstr(fe->name, ".tik") != NULL ||
                               strstr(fe->name, ".cert") != NULL);
        /* En Super-XCIs con decenas de DLCs (ej. Smash 198 archivos), omitir NCAs diminutos de DLC (<256 KB) porque fs.mitm los lee directo del XCI */
        if (large_multi_dlc && !is_meta_or_tik && fe->size < (256ULL * 1024ULL)) {
            continue;
        }
        /* Pre-cachear NCAs de metadatos y control (<= 32 MB) para desencriptado instantaneo en fsp-srv */
        if (fe->size > 0 && fe->size <= (32ULL * 1024ULL * 1024ULL)) {
            char dst_path[600];
            snprintf(dst_path, sizeof(dst_path), "sdmc:/atmosphere/vgc_cache/%s", fe->name);
            FILE *out = fopen(dst_path, "wb");
            if (out) {
                uint64_t copied = 0;
                bool ok = true;
                while (copied < fe->size) {
                    size_t chunk = (fe->size - copied > 0x10000) ? 0x10000 : (size_t)(fe->size - copied);
                    if (vgcReadAbsoluteBytes(ctx, fe->offset + copied, buf, chunk) != VGC_OK) {
                        ok = false;
                        break;
                    }
                    if (fwrite(buf, 1, chunk, out) != chunk) {
                        ok = false;
                        break;
                    }
                    copied += chunk;
                }
                fflush(out);
                fclose(out);
                if (ok) {
                    cached_count++;
                    vgcLog("[VGC-CACHE] NCA de metadatos cacheado: %s (%llu bytes)", fe->name, (unsigned long long)fe->size);
                } else {
                    remove(dst_path);
                }
            }
        }
    }

    free(buf);
    return cached_count;
}
