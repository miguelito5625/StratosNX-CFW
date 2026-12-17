/*
 * StratosBTPrep v2.0 - Core Preparation, Sync & BCM4356 Firmware Extractor
 *
 * Fixes vs v1.0:
 *  - Uses FsContentAttributes_None (0x0) first on HOS 16.0.0-23.x (with All fallback)
 *  - Tries fsOpenDataFileSystemByProgramId, NCM ContentData RomFS, fsldr ExeFS
 *    (/main .rodata/.data/.text), WLAN fallback, and existing SD .hcd locations
 *  - Correctly counts rail-paired Joy-Con (L/R) whose HOS VID/PID are 0x0000 via name2
 *  - Writes detailed diagnostic log to sdmc:/StratosNX/bt/prep_diag.log
 *  - Runs asynchronously with clean step progress for responsive 60 FPS SDL2 UI
 *
 * License: GNU GPLv2
 */
#include "bt_prep_core.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "bt_host_info_fmt.h"

#define BT_SYSMODULE_TID      0x010000000000000Bull
#define WLAN_SYSMODULE_TID    0x0100000000000016ull
#define BT_DB_MAX_ENTRIES     32
#define NINTENDO_VID          0x057Eu
#define PID_JOYCON_L          0x2006u
#define PID_JOYCON_R          0x2007u
#define PID_PRO_CONTROLLER    0x2009u
#define PID_JOYCON_GRIP       0x200Eu
#define PID_SNES_CONTROLLER   0x2017u
#define PID_N64_CONTROLLER    0x2019u
#define PID_GENESIS_CTRL      0x201Au

#define STRATOS_BT_DIR        "sdmc:/StratosNX/bt"
#define HOST_INFO_PATH        "sdmc:/StratosNX/bt/host_info.bin"
#define HCD_OUTPUT_PATH       "sdmc:/StratosNX/bt/bcm4356.hcd"
#define DIAG_LOG_PATH         "sdmc:/StratosNX/bt/prep_diag.log"
#define BT_DB_PATH            "sdmc:/atmosphere/bluetooth_devices.db"
#define SYS_SETTINGS_PATH     "sdmc:/atmosphere/config/system_settings.ini"
#define SYS_SETTINGS_BAK_PATH "sdmc:/atmosphere/config/system_settings.ini.bak"

/* NSO0 header layout */
typedef struct __attribute__((packed)) {
    uint32_t file_offset;
    uint32_t memory_offset;
    uint32_t size;
} nso_seg_t;

typedef struct __attribute__((packed)) {
    uint32_t  magic;
    uint32_t  version;
    uint32_t  reserved0;
    uint32_t  flags;
    nso_seg_t text;
    uint32_t  module_name_offset;
    nso_seg_t ro;
    uint32_t  module_name_size;
    nso_seg_t data;
    uint32_t  bss_size;
    uint8_t   module_id[0x20];
    uint32_t  text_file_size;
    uint32_t  ro_file_size;
    uint32_t  data_file_size;
    uint8_t   reserved1[0x1C];
    uint8_t   api_info[0x18];
    uint8_t   hashes[0x60];
} nso_hdr_t;

/* Simple diagnostic logger (file + in-memory mirror for technical panel) */
typedef struct {
    FILE         *fp;
    BtPrepResult *res_mem;
    BtPrepWorker *worker;
} DiagLog;

static void diag_open(DiagLog *d, BtPrepResult *res_mem, BtPrepWorker *worker) {
    memset(d, 0, sizeof(*d));
    d->res_mem = res_mem;
    d->worker  = worker;
    d->fp = fopen(DIAG_LOG_PATH, "wb");
    if (d->fp) {
        fprintf(d->fp, "=== StratosBTPrep v2.0 Diagnostic Log ===\n");
    }
}

static void diag_printf(DiagLog *d, const char *fmt, ...) {
    if (!d) return;
    char line[BT_PREP_LOG_LINE_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (d->fp) {
        fprintf(d->fp, "%s\n", line);
        fflush(d->fp);
    }

    if (d->res_mem) {
        if (d->res_mem->log_count < BT_PREP_LOG_MAX_LINES) {
            snprintf(d->res_mem->log_lines[d->res_mem->log_count], BT_PREP_LOG_LINE_LEN, "%s", line);
            d->res_mem->log_count++;
        } else {
            memmove(&d->res_mem->log_lines[0], &d->res_mem->log_lines[1],
                    (BT_PREP_LOG_MAX_LINES - 1) * BT_PREP_LOG_LINE_LEN);
            snprintf(d->res_mem->log_lines[BT_PREP_LOG_MAX_LINES - 1], BT_PREP_LOG_LINE_LEN, "%s", line);
        }

        if (d->worker) {
            mutexLock(&d->worker->lock);
            d->worker->result.log_count = d->res_mem->log_count;
            memcpy(d->worker->result.log_lines, d->res_mem->log_lines, sizeof(d->res_mem->log_lines));
            mutexUnlock(&d->worker->lock);
        }
    }
}

static void diag_close(DiagLog *d) {
    if (d && d->fp) {
        fclose(d->fp);
        d->fp = NULL;
    }
}

static uint32_t crc32_calc(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

static void mkdir_p(const char *path) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';

    char *start = strchr(tmp, '/');
    if (!start) return;
    for (char *p = start + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
}

static const char *hw_type_to_str(uint8_t hw) {
    switch (hw) {
    case 0:  return "Switch V1 (Erista / Icosa)";
    case 1:  return "Copper (Dev)";
    case 2:  return "Switch Lite (Hoag)";
    case 3:  return "Switch V2 (Mariko / Iowa)";
    case 4:  return "Calcio (Dev)";
    case 5:  return "Switch OLED (Aula)";
    default: return "Nintendo Switch";
    }
}

/* Raw LZ4 block decompressor (for compressed NSO segments) */
static bool lz4_decompress_block(const uint8_t *src, size_t src_len,
                                 uint8_t *dst, size_t dst_cap) {
    size_t sp = 0, dp = 0;
    while (sp < src_len) {
        uint8_t token = src[sp++];
        size_t lit_len = (size_t)(token >> 4);
        if (lit_len == 15u) {
            while (sp < src_len) {
                uint8_t extra = src[sp++];
                lit_len += extra;
                if (extra != 255u) break;
            }
        }
        if (sp + lit_len > src_len || dp + lit_len > dst_cap)
            return false;
        if (lit_len > 0) {
            memcpy(dst + dp, src + sp, lit_len);
            sp += lit_len;
            dp += lit_len;
        }
        if (sp >= src_len)
            break;

        if (sp + 2u > src_len)
            return false;
        uint16_t offset = (uint16_t)src[sp] | ((uint16_t)src[sp + 1] << 8);
        sp += 2u;
        if (offset == 0 || offset > dp)
            return false;

        size_t match_len = (size_t)(token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            while (sp < src_len) {
                uint8_t extra = src[sp++];
                match_len += extra;
                if (extra != 255u) break;
            }
        }
        if (dp + match_len > dst_cap)
            return false;
        for (size_t i = 0; i < match_len; i++) {
            dst[dp] = dst[dp - offset];
            dp++;
        }
    }
    return (dp == dst_cap);
}

/* Validate well-formed Broadcom PatchRAM (.hcd) image */
static bool validate_hcd_blob(const uint8_t *buf, size_t len, uint32_t *out_cmds) {
    if (!buf || len < 512u || len > 256u * 1024u)
        return false;

    size_t pos = 0;
    uint32_t cmds = 0;
    uint32_t write_ram_cmds = 0;
    bool saw_launch = false;

    while (pos + 3u <= len) {
        uint16_t op = (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8);
        uint8_t plen = buf[pos + 2];
        if (pos + 3u + plen > len)
            return false;

        if (op == 0xFC4Cu) {
            if (plen < 5u) return false;
            write_ram_cmds++;
        } else if (op == 0xFC4Eu) {
            if (plen != 4u) return false;
            saw_launch = true;
            cmds++;
            pos += 3u + plen;
            break;
        } else if ((op >> 10) != 0x3Fu) {
            return false;
        }
        cmds++;
        pos += 3u + plen;
    }

    if (out_cmds) *out_cmds = cmds;
    return (write_ram_cmds >= 32u && saw_launch && pos == len);
}

/* Scan binary segment for embedded Broadcom .hcd PatchRAM command stream */
static bool scan_for_hcd_stream(const uint8_t *buf, size_t len,
                                uint8_t **out_buf, size_t *out_len, uint32_t *out_cmds) {
    if (!buf || len < 4096u)
        return false;

    for (size_t i = 0; i + 16u < len; i++) {
        uint16_t op0 = (uint16_t)buf[i] | ((uint16_t)buf[i + 1] << 8);
        if (op0 != 0xFC4Cu && op0 != 0xFC2Eu && op0 != 0xFC4Fu)
            continue;

        if (op0 == 0xFC4Cu && buf[i + 2] < 8u)
            continue;

        size_t pos = i;
        uint32_t write_ram_cnt = 0;
        uint32_t total_cmds = 0;
        bool found_launch = false;

        while (pos + 3u <= len && total_cmds < 4096u) {
            uint16_t op = (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8);
            uint8_t plen = buf[pos + 2];
            if (pos + 3u + plen > len)
                break;

            if (op == 0xFC4Cu) {
                if (plen < 5u) break;
                write_ram_cnt++;
            } else if (op == 0xFC4Eu) {
                if (plen != 4u) break;
                pos += 3u + plen;
                total_cmds++;
                found_launch = true;
                break;
            } else if ((op >> 10) == 0x3Fu) {
                /* Other Broadcom vendor command (0xFC2E, 0xFC4F, 0xFC18, etc.) */
            } else {
                break;
            }
            pos += 3u + plen;
            total_cmds++;
        }

        size_t blob_len = pos - i;
        if (found_launch && write_ram_cnt >= 48u && blob_len >= 6144u && blob_len <= 220u * 1024u) {
            uint8_t *copy = (uint8_t *)malloc(blob_len);
            if (!copy) return false;
            memcpy(copy, buf + i, blob_len);
            *out_buf = copy;
            *out_len = blob_len;
            if (out_cmds) *out_cmds = total_cmds;
            return true;
        }
        /* Handle stream of 0xFC4C chunks that omits final 0xFC4E Launch_RAM */
        if (!found_launch && write_ram_cnt >= 96u && blob_len >= 12288u && blob_len <= 220u * 1024u) {
            uint8_t *copy = (uint8_t *)malloc(blob_len + 7u);
            if (!copy) return false;
            memcpy(copy, buf + i, blob_len);
            /* Append standard Launch_RAM 0xFC4E 04 FF FF FF FF */
            copy[blob_len + 0] = 0x4Eu;
            copy[blob_len + 1] = 0xFCu;
            copy[blob_len + 2] = 0x04u;
            copy[blob_len + 3] = 0xFFu;
            copy[blob_len + 4] = 0xFFu;
            copy[blob_len + 5] = 0xFFu;
            copy[blob_len + 6] = 0xFFu;
            *out_buf = copy;
            *out_len = blob_len + 7u;
            if (out_cmds) *out_cmds = total_cmds + 1u;
            return true;
        }
    }
    return false;
}

static bool extract_hcd_from_romfs_dir(FsFileSystem *fs, const char *dir_path,
                                       uint8_t **out_buf, size_t *out_size,
                                       uint32_t *out_cmds, DiagLog *diag, int depth) {
    if (depth > 6) return false;

    FsDir dir;
    Result rc = fsFsOpenDirectory(fs, dir_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir);
    if (R_FAILED(rc)) {
        diag_printf(diag, "  romfs openDir '%s' rc=0x%08X", dir_path, rc);
        return false;
    }

    FsDirectoryEntry entries[32];
    s64 read_cnt = 0;
    bool found = false;

    while (!found && R_SUCCEEDED(fsDirRead(&dir, &read_cnt, 32, entries)) && read_cnt > 0) {
        for (s64 i = 0; i < read_cnt && !found; i++) {
            char full[FS_MAX_PATH];
            size_t dir_len  = strlen(dir_path);
            size_t name_len = strlen(entries[i].name);
            if (strcmp(dir_path, "/") == 0) {
                if (1u + name_len >= sizeof(full)) continue;
                full[0] = '/';
                memcpy(full + 1, entries[i].name, name_len + 1u);
            } else {
                if (dir_len + 1u + name_len >= sizeof(full)) continue;
                memcpy(full, dir_path, dir_len);
                full[dir_len] = '/';
                memcpy(full + dir_len + 1u, entries[i].name, name_len + 1u);
            }

            diag_printf(diag, "  romfs entry: %s (type=%u sz=%lld)",
                        full, (unsigned)entries[i].type, (long long)entries[i].file_size);

            if (entries[i].type == FsDirEntryType_Dir) {
                found = extract_hcd_from_romfs_dir(fs, full, out_buf, out_size, out_cmds, diag, depth + 1);
            } else if (entries[i].type == FsDirEntryType_File &&
                       entries[i].file_size >= 4096 && entries[i].file_size <= 512 * 1024) {
                FsFile f;
                if (R_SUCCEEDED(fsFsOpenFile(fs, full, FsOpenMode_Read, &f))) {
                    uint8_t *tmp = (uint8_t *)malloc((size_t)entries[i].file_size);
                    if (tmp) {
                        u64 br = 0;
                        if (R_SUCCEEDED(fsFileRead(&f, 0, tmp, (u64)entries[i].file_size, FsReadOption_None, &br)) &&
                            br == (u64)entries[i].file_size) {
                            uint32_t cmds = 0;
                            if (validate_hcd_blob(tmp, (size_t)br, &cmds)) {
                                *out_buf = tmp;
                                *out_size = (size_t)br;
                                if (out_cmds) *out_cmds = cmds;
                                found = true;
                                tmp = NULL;
                            } else if (scan_for_hcd_stream(tmp, (size_t)br, out_buf, out_size, &cmds)) {
                                if (out_cmds) *out_cmds = cmds;
                                found = true;
                            }
                        }
                        if (tmp) free(tmp);
                    }
                    fsFileClose(&f);
                }
            }
        }
    }

    fsDirClose(&dir);
    return found;
}

static bool extract_hcd_from_nso_file(FsFile *f, uint8_t **out_buf, size_t *out_size,
                                      uint32_t *out_cmds, DiagLog *diag) {
    nso_hdr_t hdr;
    u64 br = 0;
    if (R_FAILED(fsFileRead(f, 0, &hdr, sizeof(hdr), FsReadOption_None, &br)) || br != sizeof(hdr)) {
        diag_printf(diag, "  NSO header read failed");
        return false;
    }
    if (hdr.magic != 0x304F534Eu) {
        diag_printf(diag, "  NSO bad magic 0x%08X", hdr.magic);
        return false;
    }

    diag_printf(diag, "  NSO0 flags=0x%X text=%u ro=%u data=%u",
                hdr.flags, hdr.text.size, hdr.ro.size, hdr.data.size);

    /* Scan .rodata, .data, then .text */
    const struct {
        const char *name;
        nso_seg_t   seg;
        uint32_t    file_sz;
        bool        compressed;
    } segs[3] = {
        { ".rodata", hdr.ro,   hdr.ro_file_size,   (hdr.flags & (1u << 1)) != 0 },
        { ".data",   hdr.data, hdr.data_file_size, (hdr.flags & (1u << 2)) != 0 },
        { ".text",   hdr.text, hdr.text_file_size, (hdr.flags & (1u << 0)) != 0 },
    };

    for (int s = 0; s < 3; s++) {
        if (segs[s].seg.size == 0 || segs[s].seg.size > 16u * 1024u * 1024u)
            continue;

        size_t read_sz = segs[s].compressed ? segs[s].file_sz : segs[s].seg.size;
        if (read_sz == 0 || read_sz > 16u * 1024u * 1024u)
            continue;

        uint8_t *raw = (uint8_t *)malloc(read_sz);
        if (!raw) continue;

        u64 got = 0;
        if (R_FAILED(fsFileRead(f, segs[s].seg.file_offset, raw, read_sz, FsReadOption_None, &got)) || got != read_sz) {
            free(raw);
            continue;
        }

        uint8_t *unpacked = raw;
        size_t unpacked_sz = read_sz;
        if (segs[s].compressed) {
            unpacked = (uint8_t *)malloc(segs[s].seg.size);
            if (!unpacked) {
                free(raw);
                continue;
            }
            bool ok = lz4_decompress_block(raw, read_sz, unpacked, segs[s].seg.size);
            free(raw);
            if (!ok) {
                diag_printf(diag, "  NSO %s LZ4 failed", segs[s].name);
                free(unpacked);
                continue;
            }
            unpacked_sz = segs[s].seg.size;
        }

        uint32_t cmds = 0;
        if (scan_for_hcd_stream(unpacked, unpacked_sz, out_buf, out_size, &cmds)) {
            diag_printf(diag, "  FOUND HCD in NSO %s: %zu B, %u cmds", segs[s].name, *out_size, cmds);
            if (out_cmds) *out_cmds = cmds;
            free(unpacked);
            return true;
        }
        free(unpacked);
    }

    diag_printf(diag, "  No embedded HCD stream found in NSO segments");
    return false;
}

/*
 * Extract Broadcom .hcd directly from the live decrypted memory (.rodata/.data)
 * of the running Horizon OS bluetooth sysmodule (010000000000000B) via
 * Atmosphere's pm:dmnt (16 sessions) + svcDebugActiveProcess.
 * Copies code/rodata in <15ms and closes the debug handle immediately before scanning
 * so bluetooth resumes without dropping any wireless controllers.
 */
static bool try_extract_from_live_bt_process(uint64_t tid, uint8_t **out_buf, size_t *out_size,
                                             uint32_t *out_cmds, DiagLog *diag, Result *out_rc) {
    diag_printf(diag, "LiveProc probe TID 0x%016llX...", (unsigned long long)tid);

    Result rc = pmdmntInitialize();
    diag_printf(diag, "  pmdmntInitialize rc=0x%08X", rc);
    if (R_FAILED(rc)) {
        if (out_rc) *out_rc = rc;
        return false;
    }

    u64 pid = 0;
    rc = pmdmntGetProcessId(&pid, tid);
    pmdmntExit();
    diag_printf(diag, "  pmdmntGetProcessId rc=0x%08X pid=%llu", rc, (unsigned long long)pid);
    if (R_FAILED(rc) || pid == 0) {
        if (out_rc) *out_rc = rc;
        return false;
    }

    Handle dbg = INVALID_HANDLE;
    rc = svcDebugActiveProcess(&dbg, pid);
    diag_printf(diag, "  svcDebugActiveProcess rc=0x%08X", rc);
    if (R_FAILED(rc)) {
        if (out_rc) *out_rc = rc;
        return false;
    }

    typedef struct {
        uint8_t *data;
        size_t   size;
        u64      addr;
        u32      type;
        u32      perm;
    } LiveSeg;

    LiveSeg segs[8];
    memset(segs, 0, sizeof(segs));
    int seg_cnt = 0;

    u64 addr = 0;
    while (seg_cnt < 8) {
        MemoryInfo mi;
        u32 pi = 0;
        Result qr = svcQueryDebugProcessMemory(&mi, &pi, dbg, addr);
        if (R_FAILED(qr)) break;

        /* Copy readable CodeStatic / CodeMutable / Normal (.rodata / .data / heap FW) <= 6 MiB */
        if ((mi.type == MemType_CodeStatic || mi.type == MemType_CodeMutable) &&
            (mi.perm & Perm_R) && !(mi.perm & Perm_X) &&
            mi.size >= 4096u && mi.size <= 6u * 1024u * 1024u) {
            uint8_t *buf = (uint8_t *)malloc((size_t)mi.size);
            if (buf) {
                Result rr = svcReadDebugProcessMemory(buf, dbg, mi.addr, mi.size);
                if (R_SUCCEEDED(rr)) {
                    segs[seg_cnt].data = buf;
                    segs[seg_cnt].size = (size_t)mi.size;
                    segs[seg_cnt].addr = mi.addr;
                    segs[seg_cnt].type = mi.type;
                    segs[seg_cnt].perm = mi.perm;
                    seg_cnt++;
                } else {
                    free(buf);
                }
            }
        }

        u64 next = mi.addr + mi.size;
        if (next <= addr) break;
        addr = next;
    }

    /* Immediately resume bluetooth sysmodule BEFORE scanning in our own address space! */
    svcCloseHandle(dbg);

    diag_printf(diag, "  LiveProc copied %d non-exec code/data segments", seg_cnt);
    bool found = false;
    for (int i = 0; i < seg_cnt; i++) {
        diag_printf(diag, "  Seg[%d] addr=0x%llX sz=%zu type=%u perm=0x%X",
                    i, (unsigned long long)segs[i].addr, segs[i].size,
                    (unsigned)segs[i].type, (unsigned)segs[i].perm);
        if (!found) {
            uint32_t cmds = 0;
            if (scan_for_hcd_stream(segs[i].data, segs[i].size, out_buf, out_size, &cmds)) {
                diag_printf(diag, "  FOUND HCD in LiveProc Seg[%d]: %zu B, %u cmds", i, *out_size, cmds);
                if (out_cmds) *out_cmds = cmds;
                found = true;
            } else {
                /* Diagnostic count of Broadcom 0xFC4C markers in case format differs */
                uint32_t markers = 0;
                for (size_t k = 0; k + 2u < segs[i].size; k++) {
                    if (segs[i].data[k] == 0x4Cu && segs[i].data[k + 1] == 0xFCu)
                        markers++;
                }
                diag_printf(diag, "  Seg[%d] 0xFC4C markers=%u", i, markers);
            }
        }
        free(segs[i].data);
    }

    if (out_rc) *out_rc = found ? 0 : 0xDEAD0001u;
    return found;
}

static bool try_extract_from_tid(uint64_t tid, uint8_t **out_buf, size_t *out_size,
                                 uint32_t *out_cmds, DiagLog *diag,
                                 Result *out_rc_romfs, Result *out_rc_exefs) {
    diag_printf(diag, "Probing TID 0x%016llX...", (unsigned long long)tid);

    /* Attempt A: Direct fsOpenDataFileSystemByProgramId (works without NCM on HOS 3.0.0+) */
    FsFileSystem romfs;
    Result rc_pid = fsOpenDataFileSystemByProgramId(&romfs, tid);
    diag_printf(diag, "  fsOpenDataFileSystemByProgramId rc=0x%08X", rc_pid);
    if (R_SUCCEEDED(rc_pid)) {
        bool ok = extract_hcd_from_romfs_dir(&romfs, "/", out_buf, out_size, out_cmds, diag, 0);
        fsFsClose(&romfs);
        if (ok) return true;
    }

    /* Attempt B: NCM lookup -> ContentData (RomFS) + fsldr (ExeFS /main) */
    Result rc_ncm = ncmInitialize();
    diag_printf(diag, "  ncmInitialize rc=0x%08X", rc_ncm);
    if (R_FAILED(rc_ncm)) {
        if (out_rc_romfs) *out_rc_romfs = rc_ncm;
        return false;
    }

    NcmContentMetaDatabase meta_db;
    NcmContentStorage cs;
    Result rc_mdb = ncmOpenContentMetaDatabase(&meta_db, NcmStorageId_BuiltInSystem);
    Result rc_cs  = ncmOpenContentStorage(&cs, NcmStorageId_BuiltInSystem);
    diag_printf(diag, "  ncmOpenMetaDB rc=0x%08X, ncmOpenCS rc=0x%08X", rc_mdb, rc_cs);

    if (R_SUCCEEDED(rc_mdb) && R_SUCCEEDED(rc_cs)) {
        NcmContentMetaKey meta_key;
        NcmContentId cid;
        char nca_path[FS_MAX_PATH];
        memset(nca_path, 0, sizeof(nca_path));

        Result rc1 = ncmContentMetaDatabaseGetLatestContentMetaKey(&meta_db, &meta_key, tid);
        Result rc2 = R_SUCCEEDED(rc1)
            ? ncmContentMetaDatabaseGetContentIdByType(&meta_db, &cid, &meta_key, NcmContentType_Program)
            : rc1;
        if (R_FAILED(rc2) && R_SUCCEEDED(rc1)) {
            rc2 = ncmContentMetaDatabaseGetContentIdByType(&meta_db, &cid, &meta_key, NcmContentType_Data);
        }
        Result rc3 = R_SUCCEEDED(rc2)
            ? ncmContentStorageGetPath(&cs, nca_path, sizeof(nca_path), &cid)
            : rc2;

        diag_printf(diag, "  NCM meta=0x%08X cid=0x%08X path=0x%08X (%s)", rc1, rc2, rc3, nca_path);

        if (R_SUCCEEDED(rc3)) {
            const FsContentAttributes attrs[2] = { FsContentAttributes_None, FsContentAttributes_All };

            /* B1: ContentData RomFS (try FsContentAttributes_None first for HOS 16+) */
            for (int a = 0; a < 2 && !(*out_buf); a++) {
                Result r = fsOpenFileSystemWithId(&romfs, tid, FsFileSystemType_ContentData, nca_path, attrs[a]);
                diag_printf(diag, "  fsOpenFileSystemWithId(ContentData, attr=0x%X) rc=0x%08X", (unsigned)attrs[a], r);
                if (out_rc_romfs && a == 0) *out_rc_romfs = r;
                if (R_SUCCEEDED(r)) {
                    bool ok = extract_hcd_from_romfs_dir(&romfs, "/", out_buf, out_size, out_cmds, diag, 0);
                    fsFsClose(&romfs);
                    if (ok) break;
                }
            }

            /* B2: ExeFS via fsp-ldr (try FsContentAttributes_None first for HOS 16+) */
            if (!(*out_buf)) {
                Result r_ldr = fsldrInitialize();
                diag_printf(diag, "  fsldrInitialize rc=0x%08X", r_ldr);
                if (out_rc_exefs) *out_rc_exefs = r_ldr;
                if (R_SUCCEEDED(r_ldr)) {
                    for (int a = 0; a < 2 && !(*out_buf); a++) {
                        FsCodeInfo cinfo;
                        FsFileSystem exefs;
                        Result r_open = fsldrOpenCodeFileSystem(&cinfo, tid, NcmStorageId_BuiltInSystem,
                                                                nca_path, attrs[a], &exefs);
                        diag_printf(diag, "  fsldrOpenCodeFileSystem(attr=0x%X) rc=0x%08X", (unsigned)attrs[a], r_open);
                        if (out_rc_exefs && a == 0) *out_rc_exefs = r_open;
                        if (R_SUCCEEDED(r_open)) {
                            FsFile main_f;
                            Result r_m = fsFsOpenFile(&exefs, "/main", FsOpenMode_Read, &main_f);
                            diag_printf(diag, "  open /main rc=0x%08X", r_m);
                            if (R_SUCCEEDED(r_m)) {
                                extract_hcd_from_nso_file(&main_f, out_buf, out_size, out_cmds, diag);
                                fsFileClose(&main_f);
                            }
                            fsFsClose(&exefs);
                        }
                    }
                    fsldrExit();
                }
            }
        } else {
            if (out_rc_romfs) *out_rc_romfs = rc3;
        }
    } else {
        if (out_rc_romfs) *out_rc_romfs = R_FAILED(rc_mdb) ? rc_mdb : rc_cs;
    }

    if (R_SUCCEEDED(rc_cs))  ncmContentStorageClose(&cs);
    if (R_SUCCEEDED(rc_mdb)) ncmContentMetaDatabaseClose(&meta_db);
    ncmExit();
    return (*out_buf != NULL && *out_size > 0);
}

/* Also check common SD locations where user might have already placed a BCM4356 .hcd */
static bool try_import_existing_sd_hcd(uint8_t **out_buf, size_t *out_size,
                                       uint32_t *out_cmds, DiagLog *diag) {
    static const char *const candidates[] = {
        "sdmc:/StratosNX/bt/BCM4356A3.hcd",
        "sdmc:/StratosNX/bt/BCM4356A3_001.003.015.0041.0000.hcd",
        "sdmc:/switchroot/ubuntu/BCM4356A3.hcd",
        "sdmc:/bootloader/BCM4356A3.hcd",
        "sdmc:/BCM4356A3.hcd",
    };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        FILE *fp = fopen(candidates[i], "rb");
        if (!fp) continue;
        fseek(fp, 0, SEEK_END);
        long fsz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (fsz >= 512 && fsz <= 256 * 1024) {
            uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
            if (buf && fread(buf, 1, (size_t)fsz, fp) == (size_t)fsz) {
                uint32_t cmds = 0;
                if (validate_hcd_blob(buf, (size_t)fsz, &cmds)) {
                    diag_printf(diag, "Imported valid HCD from %s (%ld B, %u cmds)", candidates[i], fsz, cmds);
                    *out_buf  = buf;
                    *out_size = (size_t)fsz;
                    if (out_cmds) *out_cmds = cmds;
                    fclose(fp);
                    return true;
                }
            }
            free(buf);
        }
        fclose(fp);
    }
    return false;
}

static BtStepStatus run_step1_ini(BtPrepResult *res, DiagLog *diag) {
    FILE *fp = fopen(SYS_SETTINGS_PATH, "rb");
    if (!fp) {
        snprintf(res->ini_msg, sizeof(res->ini_msg),
                 "No se encontró %s", SYS_SETTINGS_PATH);
        diag_printf(diag, "Step1 INI: missing");
        return BT_STEP_ERROR;
    }

    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 128 * 1024) {
        fclose(fp);
        snprintf(res->ini_msg, sizeof(res->ini_msg), "Tamaño inesperado de system_settings.ini");
        return BT_STEP_ERROR;
    }

    char *buf = (char *)malloc((size_t)fsz + 1u);
    if (!buf) {
        fclose(fp);
        snprintf(res->ini_msg, sizeof(res->ini_msg), "Sin memoria al leer system_settings.ini");
        return BT_STEP_ERROR;
    }
    size_t rd = fread(buf, 1, (size_t)fsz, fp);
    fclose(fp);
    buf[rd] = '\0';

    if (strstr(buf, "enable_external_bluetooth_db = u8!0x1") != NULL ||
        strstr(buf, "enable_external_bluetooth_db=u8!0x1") != NULL) {
        free(buf);
        res->ini_reboot_needed = false;
        snprintf(res->ini_msg, sizeof(res->ini_msg),
                 "Activo: enable_external_bluetooth_db = u8!0x1 (respaldo .bak seguro)");
        diag_printf(diag, "Step1 INI: already enabled");
        return BT_STEP_OK;
    }

    /* Create .bak backup before modifying */
    FILE *chk = fopen(SYS_SETTINGS_BAK_PATH, "rb");
    if (!chk) {
        FILE *bak = fopen(SYS_SETTINGS_BAK_PATH, "wb");
        if (bak) {
            fwrite(buf, 1, rd, bak);
            fclose(bak);
        }
    } else {
        fclose(chk);
    }

    char *ams_sec = strstr(buf, "[atmosphere]");
    const char *insert_line = "\n; StratosNX Boot Menu Bluetooth DB sync\nenable_external_bluetooth_db = u8!0x1\n";

    FILE *out = fopen(SYS_SETTINGS_PATH, "wb");
    if (!out) {
        free(buf);
        snprintf(res->ini_msg, sizeof(res->ini_msg), "No se pudo escribir system_settings.ini");
        diag_printf(diag, "Step1 INI: write failed errno=%d", errno);
        return BT_STEP_ERROR;
    }

    if (ams_sec) {
        char *next_sec = strstr(ams_sec + 12, "\n[");
        if (next_sec) {
            size_t prefix = (size_t)(next_sec - buf);
            fwrite(buf, 1, prefix, out);
            fwrite(insert_line, 1, strlen(insert_line), out);
            fwrite(next_sec, 1, rd - prefix, out);
        } else {
            fwrite(buf, 1, rd, out);
            fwrite(insert_line, 1, strlen(insert_line), out);
        }
    } else {
        fwrite(buf, 1, rd, out);
        const char *sec_hdr = "\n[atmosphere]\nenable_external_bluetooth_db = u8!0x1\n";
        fwrite(sec_hdr, 1, strlen(sec_hdr), out);
    }

    fclose(out);
    free(buf);
    res->ini_reboot_needed = true;
    snprintf(res->ini_msg, sizeof(res->ini_msg),
             "Activado y respaldado en system_settings.ini.bak");
    diag_printf(diag, "Step1 INI: patched + backup created");
    return BT_STEP_OK;
}

static BtStepStatus run_step2_bdaddr(BtPrepResult *res, DiagLog *diag) {
    memset(res->bd_addr, 0, sizeof(res->bd_addr));
    bool bd_ok = false;

    Result rc_cal = setcalInitialize();
    if (R_SUCCEEDED(rc_cal)) {
        SetCalBdAddress cal_bd;
        memset(&cal_bd, 0, sizeof(cal_bd));
        Result rc_get = setcalGetBdAddress(&cal_bd);
        diag_printf(diag, "Step2 setcalGetBdAddress rc=0x%08X", rc_get);
        if (R_SUCCEEDED(rc_get)) {
            memcpy(res->bd_addr, cal_bd.bd_addr, 6);
            bd_ok = (res->bd_addr[0] | res->bd_addr[1] | res->bd_addr[2] |
                     res->bd_addr[3] | res->bd_addr[4] | res->bd_addr[5]) != 0;
        }
        setcalExit();
    } else {
        diag_printf(diag, "Step2 setcalInitialize rc=0x%08X", rc_cal);
    }

    if (!bd_ok) {
        Result rc_bt = btdrvInitialize();
        if (R_SUCCEEDED(rc_bt)) {
            BtdrvAdapterProperty prop;
            memset(&prop, 0, sizeof(prop));
            Result rc_p = btdrvGetAdapterProperty(BtdrvAdapterPropertyType_Address, &prop);
            diag_printf(diag, "Step2 btdrvGetAdapterProperty rc=0x%08X sz=%u", rc_p, (unsigned)prop.size);
            if (R_SUCCEEDED(rc_p) && prop.size >= 6) {
                memcpy(res->bd_addr, prop.data, 6);
                bd_ok = (res->bd_addr[0] | res->bd_addr[1] | res->bd_addr[2] |
                         res->bd_addr[3] | res->bd_addr[4] | res->bd_addr[5]) != 0;
            }
            btdrvExit();
        }
    }

    res->hw_type = 0xFFu;
    if (R_SUCCEEDED(splInitialize())) {
        u64 hw = 0;
        if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &hw)))
            res->hw_type = (uint8_t)hw;
        splExit();
    }
    snprintf(res->hw_label, sizeof(res->hw_label), "%s", hw_type_to_str(res->hw_type));

    if (bd_ok) {
        snprintf(res->bd_msg, sizeof(res->bd_msg),
                 "MAC: %02X:%02X:%02X:%02X:%02X:%02X  •  %s",
                 res->bd_addr[0], res->bd_addr[1], res->bd_addr[2],
                 res->bd_addr[3], res->bd_addr[4], res->bd_addr[5],
                 res->hw_label);
        diag_printf(diag, "Step2 OK: %s", res->bd_msg);
        return BT_STEP_OK;
    }

    snprintf(res->bd_msg, sizeof(res->bd_msg),
             "No se pudo leer la BD_ADDR de la consola (rc=0x%08X)", rc_cal);
    return BT_STEP_ERROR;
}

static BtCtrlKind classify_ctrl(const SetSysBluetoothDevicesSettings *e, const char **out_label) {
    const char *nm = (e->name2[0] != '\0') ? e->name2 : e->name.name;

    if (e->vid == NINTENDO_VID) {
        switch (e->pid) {
        case PID_JOYCON_L:       *out_label = "Joy-Con (L)";     return BT_KIND_JOYCON_L;
        case PID_JOYCON_R:       *out_label = "Joy-Con (R)";     return BT_KIND_JOYCON_R;
        case PID_PRO_CONTROLLER: *out_label = "Pro Controller";  return BT_KIND_PRO;
        case PID_JOYCON_GRIP:    *out_label = "Charging Grip";   return BT_KIND_NINTENDO_OTHER;
        case PID_SNES_CONTROLLER:*out_label = "SNES Controller"; return BT_KIND_NINTENDO_OTHER;
        case PID_N64_CONTROLLER: *out_label = "N64 Controller";  return BT_KIND_NINTENDO_OTHER;
        case PID_GENESIS_CTRL:   *out_label = "Genesis Ctrl";    return BT_KIND_NINTENDO_OTHER;
        default: break;
        }
    }

    /* Rail-paired Joy-Cons in HOS often have VID=0x0000/PID=0x0000 and identify via name2! */
    if (nm && nm[0]) {
        if (strstr(nm, "Joy-Con (L)"))    { *out_label = "Joy-Con (L)";    return BT_KIND_JOYCON_L; }
        if (strstr(nm, "Joy-Con (R)"))    { *out_label = "Joy-Con (R)";    return BT_KIND_JOYCON_R; }
        if (strstr(nm, "Pro Controller")) { *out_label = "Pro Controller"; return BT_KIND_PRO; }
        if (strstr(nm, "Lic Pro") || strstr(nm, "SNES") || strstr(nm, "N64")) {
            *out_label = "Nintendo BT";
            return BT_KIND_NINTENDO_OTHER;
        }
    }

    if (e->vid == NINTENDO_VID) {
        *out_label = "Nintendo BT";
        return BT_KIND_NINTENDO_OTHER;
    }
    *out_label = "Otro BT";
    return BT_KIND_OTHER;
}

static BtStepStatus run_step3_db(BtPrepResult *res, DiagLog *diag) {
    static SetSysBluetoothDevicesSettings entries[BT_DB_MAX_ENTRIES];
    memset(entries, 0, sizeof(entries));

    res->total_entries   = 0;
    res->switch_count    = 0;
    res->valid_key_count = 0;

    Result rc_init = setsysInitialize();
    if (R_FAILED(rc_init)) {
        snprintf(res->db_msg, sizeof(res->db_msg), "Error al abrir set:sys (0x%08X)", rc_init);
        diag_printf(diag, "Step3 setsysInitialize rc=0x%08X", rc_init);
        return BT_STEP_ERROR;
    }

    s32 total = 0;
    Result rc_get = setsysGetBluetoothDevicesSettings(&total, entries, BT_DB_MAX_ENTRIES);
    setsysExit();

    diag_printf(diag, "Step3 setsysGetBluetoothDevicesSettings rc=0x%08X total=%d", rc_get, (int)total);
    if (R_FAILED(rc_get)) {
        snprintf(res->db_msg, sizeof(res->db_msg), "Error al leer emparejamientos (0x%08X)", rc_get);
        return BT_STEP_ERROR;
    }

    if (total < 0) total = 0;
    if (total > BT_DB_MAX_ENTRIES) total = BT_DB_MAX_ENTRIES;

    mkdir_p("sdmc:/atmosphere");
    bool wrote_ok = false;
    FILE *dbf = fopen(BT_DB_PATH, "wb");
    if (dbf) {
        uint64_t cnt64 = (uint64_t)total;
        size_t w1 = fwrite(&cnt64, sizeof(cnt64), 1, dbf);
        size_t w2 = (total > 0)
            ? fwrite(entries, sizeof(SetSysBluetoothDevicesSettings), (size_t)total, dbf)
            : 0;
        fclose(dbf);
        wrote_ok = (w1 == 1 && w2 == (size_t)total);
    }

    if (!wrote_ok) {
        snprintf(res->db_msg, sizeof(res->db_msg), "No se pudo guardar %s", BT_DB_PATH);
        return BT_STEP_ERROR;
    }

    res->total_entries = (uint32_t)total;
    for (s32 i = 0; i < total; i++) {
        const SetSysBluetoothDevicesSettings *e = &entries[i];
        BtCtrlInfo *dst = &res->controllers[i];
        memset(dst, 0, sizeof(*dst));

        memcpy(dst->addr, e->addr.address, 6);
        dst->vid = e->vid;
        dst->pid = e->pid;

        bool key_nonzero = false;
        for (int k = 0; k < 16; k++) {
            if (e->link_key[k] != 0) { key_nonzero = true; break; }
        }
        dst->has_key = (e->link_key_present != 0 && key_nonzero);
        if (dst->has_key) res->valid_key_count++;

        const char *klabel = "Otro BT";
        dst->kind = classify_ctrl(e, &klabel);
        snprintf(dst->kind_label, sizeof(dst->kind_label), "%s", klabel);

        const char *nm = (e->name2[0] != '\0') ? e->name2 : e->name.name;
        if (nm && nm[0])
            snprintf(dst->name, sizeof(dst->name), "%.47s", nm);
        else
            snprintf(dst->name, sizeof(dst->name), "%s", klabel);

        if (dst->kind != BT_KIND_OTHER)
            res->switch_count++;

        diag_printf(diag, "  Dev #%d: %02X:%02X:%02X:%02X:%02X:%02X '%s' (%s) VID=%04X PID=%04X key=%u",
                    (int)i, dst->addr[0], dst->addr[1], dst->addr[2],
                    dst->addr[3], dst->addr[4], dst->addr[5],
                    dst->name, dst->kind_label, (unsigned)dst->vid, (unsigned)dst->pid,
                    dst->has_key ? 1u : 0u);
    }

    if (res->total_entries == 0) {
        snprintf(res->db_msg, sizeof(res->db_msg),
                 "BD exportada con 0 controles. Empareja un mando en Horizon OS primero.");
        return BT_STEP_WARN;
    }

    snprintf(res->db_msg, sizeof(res->db_msg),
             "%u controles Nintendo (%u con Link Key) -> bluetooth_devices.db",
             res->switch_count, res->valid_key_count);
    return BT_STEP_OK;
}

static BtStepStatus run_step4_hcd(BtPrepResult *res, bool force, DiagLog *diag) {
    res->hcd_size  = 0;
    res->hcd_crc32 = 0;
    res->hcd_cmds  = 0;
    res->hcd_diag[0] = '\0';

    /* Reuse already-extracted valid .hcd unless forced */
    if (!force) {
        FILE *fp = fopen(HCD_OUTPUT_PATH, "rb");
        if (fp) {
            fseek(fp, 0, SEEK_END);
            long fsz = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (fsz >= 512 && fsz <= 256 * 1024) {
                uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
                if (buf && fread(buf, 1, (size_t)fsz, fp) == (size_t)fsz) {
                    uint32_t cmds = 0;
                    if (validate_hcd_blob(buf, (size_t)fsz, &cmds)) {
                        res->hcd_size  = (uint32_t)fsz;
                        res->hcd_crc32 = crc32_calc(buf, (size_t)fsz);
                        res->hcd_cmds  = cmds;
                        snprintf(res->hcd_msg, sizeof(res->hcd_msg),
                                 "Presente y verificado (%u B, %u cmds, CRC 0x%08X)",
                                 res->hcd_size, res->hcd_cmds, res->hcd_crc32);
                        snprintf(res->hcd_diag, sizeof(res->hcd_diag),
                                 "Ruta: %s", HCD_OUTPUT_PATH);
                        free(buf);
                        fclose(fp);
                        diag_printf(diag, "Step4 HCD: cached valid %u B", res->hcd_size);
                        return BT_STEP_OK;
                    }
                }
                free(buf);
            }
            fclose(fp);
        }
    }

    uint8_t *hcd_buf = NULL;
    size_t   hcd_sz  = 0;
    uint32_t hcd_cmds = 0;
    Result rc_live = 0, rc_romfs = 0, rc_exefs = 0;

    /* Method 1: Read live decrypted bluetooth sysmodule (010000000000000B) via pm:dmnt */
    bool found = try_extract_from_live_bt_process(BT_SYSMODULE_TID, &hcd_buf, &hcd_sz, &hcd_cmds, diag, &rc_live);

    /* Method 2: NCM / RomFS / fsldr fallback */
    if (!found) {
        found = try_extract_from_tid(BT_SYSMODULE_TID, &hcd_buf, &hcd_sz, &hcd_cmds, diag,
                                     &rc_romfs, &rc_exefs);
    }
    if (!found) {
        found = try_extract_from_tid(WLAN_SYSMODULE_TID, &hcd_buf, &hcd_sz, &hcd_cmds, diag, NULL, NULL);
    }
    if (!found) {
        found = try_import_existing_sd_hcd(&hcd_buf, &hcd_sz, &hcd_cmds, diag);
    }

    if (!found || !hcd_buf || hcd_sz == 0) {
        snprintf(res->hcd_msg, sizeof(res->hcd_msg),
                 "Extracción automática no disponible en este HOS (Stage 2 usará ROM).");
        snprintf(res->hcd_diag, sizeof(res->hcd_diag),
                 "Diag: Live=0x%08X RomFS=0x%08X • Ver StratosNX/bt/prep_diag.log",
                 rc_live, rc_romfs);
        return BT_STEP_WARN;
    }

    mkdir_p(STRATOS_BT_DIR);
    FILE *out = fopen(HCD_OUTPUT_PATH, "wb");
    if (!out) {
        free(hcd_buf);
        snprintf(res->hcd_msg, sizeof(res->hcd_msg), "Error al escribir %s (errno=%d)", HCD_OUTPUT_PATH, errno);
        return BT_STEP_ERROR;
    }

    size_t written = fwrite(hcd_buf, 1, hcd_sz, out);
    fclose(out);
    if (written != hcd_sz) {
        free(hcd_buf);
        snprintf(res->hcd_msg, sizeof(res->hcd_msg), "Escritura incompleta en %s", HCD_OUTPUT_PATH);
        return BT_STEP_ERROR;
    }

    res->hcd_size  = (uint32_t)hcd_sz;
    res->hcd_crc32 = crc32_calc(hcd_buf, hcd_sz);
    res->hcd_cmds  = hcd_cmds;
    free(hcd_buf);

    snprintf(res->hcd_msg, sizeof(res->hcd_msg),
             "Extraído de consola (%u B, %u cmds, CRC 0x%08X)",
             res->hcd_size, res->hcd_cmds, res->hcd_crc32);
    snprintf(res->hcd_diag, sizeof(res->hcd_diag), "Guardado en %s", HCD_OUTPUT_PATH);
    return BT_STEP_OK;
}

static bool save_host_info(const BtPrepResult *res, DiagLog *diag) {
    stratos_bt_host_info_t info;
    memset(&info, 0, sizeof(info));
    info.magic      = STRATOS_BT_HOST_INFO_MAGIC;
    info.version    = STRATOS_BT_HOST_INFO_VERSION;
    memcpy(info.bd_addr, res->bd_addr, 6);
    info.hw_type    = res->hw_type;
    info.flags      = ((res->bd_status == BT_STEP_OK) ? STRATOS_BT_HOST_FLAG_BDADDR_VALID : 0u) |
                      ((res->hcd_status == BT_STEP_OK) ? STRATOS_BT_HOST_FLAG_HCD_VALID : 0u) |
                      ((res->db_status == BT_STEP_OK) ? STRATOS_BT_HOST_FLAG_DB_SYNCED : 0u);
    info.hcd_size   = res->hcd_size;
    info.hcd_crc32  = res->hcd_crc32;
    info.db_entries = res->total_entries;
    info.crc32      = crc32_calc(&info, sizeof(info) - sizeof(info.crc32));

    mkdir_p(STRATOS_BT_DIR);
    FILE *hf = fopen(HOST_INFO_PATH, "wb");
    if (!hf) {
        diag_printf(diag, "save_host_info: fopen failed errno=%d", errno);
        return false;
    }
    bool ok = (fwrite(&info, sizeof(info), 1, hf) == 1);
    fclose(hf);
    diag_printf(diag, "save_host_info: ok=%u flags=0x%X crc=0x%08X", ok ? 1u : 0u, info.flags, info.crc32);
    return ok;
}

static void set_worker_stage(BtPrepWorker *w, int step, const char *txt, const BtPrepResult *partial) {
    mutexLock(&w->lock);
    w->current_step = step;
    snprintf(w->stage_text, sizeof(w->stage_text), "%s", txt);
    if (partial) w->result = *partial;
    mutexUnlock(&w->lock);
}

static void prep_thread_fn(void *arg) {
    BtPrepWorker *w = (BtPrepWorker *)arg;

    mutexLock(&w->lock);
    bool force_hcd   = w->force_hcd;
    bool silent_init = w->silent_initial;
    uint32_t next_run = w->result.run_count + 1u;
    mutexUnlock(&w->lock);

    BtPrepResult r;
    memset(&r, 0, sizeof(r));
    r.run_count  = next_run;
    r.ini_status = BT_STEP_RUNNING;
    r.bd_status  = BT_STEP_PENDING;
    r.db_status  = BT_STEP_PENDING;
    r.hcd_status = BT_STEP_PENDING;

    mkdir_p(STRATOS_BT_DIR);
    DiagLog diag;
    diag_open(&diag, &r, w);
    diag_printf(&diag, "Run #%u force_hcd=%u silent=%u", next_run, force_hcd ? 1u : 0u, silent_init ? 1u : 0u);

    /* Step 1 */
    set_worker_stage(w, 1, "Paso 1/4: Verificando system_settings.ini...", &r);
    r.ini_status = run_step1_ini(&r, &diag);
    if (!silent_init) svcSleepThread(180000000LL);

    /* Step 2 */
    r.bd_status = BT_STEP_RUNNING;
    set_worker_stage(w, 2, "Paso 2/4: Leyendo BD_ADDR de la consola...", &r);
    r.bd_status = run_step2_bdaddr(&r, &diag);
    if (!silent_init) svcSleepThread(180000000LL);

    /* Step 3 */
    r.db_status = BT_STEP_RUNNING;
    set_worker_stage(w, 3, "Paso 3/4: Exportando controles y Link Keys...", &r);
    r.db_status = run_step3_db(&r, &diag);
    if (!silent_init) svcSleepThread(180000000LL);

    /* Step 4 */
    r.hcd_status = BT_STEP_RUNNING;
    set_worker_stage(w, 4, "Paso 4/4: Verificando firmware BCM4356 (.hcd)...", &r);
    r.hcd_status = run_step4_hcd(&r, force_hcd, &diag);
    if (!silent_init) svcSleepThread(220000000LL);

    /* Write host_info.bin */
    r.host_info_saved = save_host_info(&r, &diag);
    if (!r.host_info_saved && r.bd_status == BT_STEP_OK) {
        r.bd_status = BT_STEP_ERROR;
        snprintf(r.bd_msg, sizeof(r.bd_msg), "Error al guardar %s en la microSD", HOST_INFO_PATH);
    }

    r.has_run = true;
    r.has_error = (r.ini_status == BT_STEP_ERROR ||
                   r.bd_status  == BT_STEP_ERROR ||
                   r.db_status  == BT_STEP_ERROR ||
                   r.hcd_status == BT_STEP_ERROR ||
                   !r.host_info_saved);
    r.ready_basic = (!r.has_error &&
                     r.ini_status == BT_STEP_OK &&
                     r.bd_status  == BT_STEP_OK &&
                     r.db_status  == BT_STEP_OK &&
                     r.host_info_saved);
    r.all_ok = (r.ready_basic && r.hcd_status == BT_STEP_OK);

    if (r.all_ok) {
        snprintf(r.summary_title, sizeof(r.summary_title),
                 "¡Todo correcto! (Sincronización #%u)", r.run_count);
        snprintf(r.summary_body, sizeof(r.summary_body),
                 "Se guardaron %u controles Nintendo (%u con Link Key), la dirección MAC de tu consola y el firmware BCM4356 (%u B).",
                 r.switch_count, r.valid_key_count, r.hcd_size);
        snprintf(r.summary_hint, sizeof(r.summary_hint),
                 "Ya puedes reiniciar al Boot Menu de StratosNX y pulsar un botón en tu Joy-Con o Pro Controller.");
        snprintf(r.error_brief, sizeof(r.error_brief),
                 "Todo listo: %u controles Nintendo sincronizados y firmware verificado.",
                 r.switch_count);
    } else if (r.ready_basic) {
        snprintf(r.summary_title, sizeof(r.summary_title),
                 "Listo con aviso (Sincronización #%u)", r.run_count);
        snprintf(r.summary_body, sizeof(r.summary_body),
                 "Controles (%u) y MAC de consola guardados con éxito, pero el firmware .hcd no pudo extraerse automáticamente.",
                 r.switch_count);
        snprintf(r.summary_hint, sizeof(r.summary_hint),
                 "%s", r.hcd_diag[0] ? r.hcd_diag : "Stage 2 intentará arrancar el BCM4356 en modo ROM.");
        snprintf(r.error_brief, sizeof(r.error_brief),
                 "Controles (%u) y MAC listos, pero no se pudo extraer el firmware .hcd (usará modo ROM).",
                 r.switch_count);
    } else {
        snprintf(r.summary_title, sizeof(r.summary_title),
                 "Ocurrió un error (Sincronización #%u)", r.run_count);
        snprintf(r.summary_body, sizeof(r.summary_body),
                 "Al menos un paso crítico falló. Revisa las tarjetas en rojo/ámbar y el registro StratosNX/bt/prep_diag.log.");
        snprintf(r.summary_hint, sizeof(r.summary_hint),
                 "Verifica que estés en Atmosphère con controles emparejados y espacio libre en microSD.");
        if (r.ini_status == BT_STEP_ERROR && r.ini_msg[0]) {
            snprintf(r.error_brief, sizeof(r.error_brief), "%s", r.ini_msg);
        } else if (r.bd_status == BT_STEP_ERROR && r.bd_msg[0]) {
            snprintf(r.error_brief, sizeof(r.error_brief), "%s", r.bd_msg);
        } else if (r.db_status == BT_STEP_ERROR && r.db_msg[0]) {
            snprintf(r.error_brief, sizeof(r.error_brief), "%s", r.db_msg);
        } else if (r.hcd_status == BT_STEP_ERROR && r.hcd_msg[0]) {
            snprintf(r.error_brief, sizeof(r.error_brief), "%s", r.hcd_msg);
        } else if (!r.host_info_saved) {
            snprintf(r.error_brief, sizeof(r.error_brief),
                     "No se pudo guardar host_info.bin en la microSD.");
        } else if (r.db_status == BT_STEP_WARN && r.db_msg[0]) {
            snprintf(r.error_brief, sizeof(r.error_brief), "%s", r.db_msg);
        } else {
            snprintf(r.error_brief, sizeof(r.error_brief),
                     "Un paso crítico falló. Pulsa Y para revisar los detalles técnicos.");
        }
    }

    diag_printf(&diag, "DONE: all_ok=%u ready_basic=%u has_error=%u",
                r.all_ok ? 1u : 0u, r.ready_basic ? 1u : 0u, r.has_error ? 1u : 0u);
    diag_close(&diag);

    mutexLock(&w->lock);
    w->result        = r;
    w->running       = false;
    w->just_finished = true;
    mutexUnlock(&w->lock);
}

void bt_prep_worker_init(BtPrepWorker *w) {
    memset(w, 0, sizeof(*w));
    mutexInit(&w->lock);
}

void bt_prep_worker_exit(BtPrepWorker *w) {
    if (w->thread_active) {
        threadWaitForExit(&w->thread);
        threadClose(&w->thread);
        w->thread_active = false;
    }
}

bool bt_prep_start(BtPrepWorker *w, bool force_hcd, bool silent_initial) {
    mutexLock(&w->lock);
    bool busy = w->running;
    mutexUnlock(&w->lock);
    if (busy) return false;

    if (w->thread_active) {
        threadWaitForExit(&w->thread);
        threadClose(&w->thread);
        w->thread_active = false;
    }

    mutexLock(&w->lock);
    w->running        = true;
    w->just_finished  = false;
    w->force_hcd      = force_hcd;
    w->silent_initial = silent_initial;
    w->current_step   = 1;
    snprintf(w->stage_text, sizeof(w->stage_text), "Iniciando verificación Bluetooth...");
    mutexUnlock(&w->lock);

    if (R_FAILED(threadCreate(&w->thread, prep_thread_fn, w, NULL, 0x40000, 0x2C, -2))) {
        mutexLock(&w->lock);
        w->running = false;
        mutexUnlock(&w->lock);
        return false;
    }
    if (R_FAILED(threadStart(&w->thread))) {
        threadClose(&w->thread);
        mutexLock(&w->lock);
        w->running = false;
        mutexUnlock(&w->lock);
        return false;
    }

    w->thread_active = true;
    return true;
}

void bt_prep_poll(BtPrepWorker *w, bool *out_running, int *out_step,
                  char *out_stage, size_t stage_sz,
                  bool *out_just_finished, bool *out_was_silent,
                  BtPrepResult *out_snap) {
    bool finished = false;
    mutexLock(&w->lock);
    if (out_running) *out_running = w->running;
    if (out_step)    *out_step    = w->current_step;
    if (out_stage && stage_sz > 0)
        snprintf(out_stage, stage_sz, "%s", w->stage_text);
    if (out_snap) *out_snap = w->result;
    if (w->just_finished) {
        finished = true;
        w->just_finished = false;
        if (out_was_silent) *out_was_silent = w->silent_initial;
    }
    mutexUnlock(&w->lock);

    if (out_just_finished) *out_just_finished = finished;

    if (finished && w->thread_active) {
        threadWaitForExit(&w->thread);
        threadClose(&w->thread);
        w->thread_active = false;
    }
}
