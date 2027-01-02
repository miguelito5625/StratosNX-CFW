/*
 * vgc_ipc.h — Protocolo compartido de montaje/expulsion VGC entre sysmodulo (0562),
 * fs.mitm (@VgcCtrl:/ en RAM), XCI Loader V1, XCI Loader V2 y XCI-Loader-Overlay.
 *
 * Usa el canal en RAM @VgcCtrl:/ de fs.mitm como via principal (0 E/S SD, atomico,
 * sin condiciones de carrera) y mantiene compatibilidad completa con los archivos
 * en microSD (vgc_mounted.bin / vgc_cmd.bin / vgc_status.bin) para clientes externos
 * como CardsNX / HomeNX.
 */
#ifndef VGC_IPC_H
#define VGC_IPC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "vgc_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_IPC_MOUNTED_MAGIC   0x5647434Du /* 'VGCM' */
#define VGC_IPC_COMMAND_MAGIC   0x56474343u /* 'VGCC' */
#define VGC_IPC_STATUS_MAGIC    0x56474353u /* 'VGCS' */
#define VGC_IPC_CTRL_SEQ_MAGIC  0x51434756u /* 'VGCQ' */

#define VGC_IPC_CMD_MOUNT       1u
#define VGC_IPC_CMD_UNMOUNT     2u
#define VGC_IPC_CMD_PING        3u
#define VGC_IPC_CMD_FAST_MOUNT  4u

#define VGC_IPC_MOUNTED_SD_PATH "sdmc:/atmosphere/vgc_mounted.bin"
#define VGC_IPC_MOUNTED_SD_TMP  "sdmc:/atmosphere/vgc_mounted.tmp"
#define VGC_IPC_CMD_SD_PATH     "sdmc:/atmosphere/vgc_cmd.bin"
#define VGC_IPC_CMD_SD_TMP      "sdmc:/atmosphere/vgc_cmd.tmp"
#define VGC_IPC_STATUS_SD_PATH  "sdmc:/atmosphere/vgc_status.bin"
#define VGC_IPC_STATUS_SD_TMP   "sdmc:/atmosphere/vgc_status.tmp"
#define VGC_IPC_BOOT_FLAG_PATH  "sdmc:/atmosphere/vgc_boot_ok.flag"

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;                 /* 'VGCM' (0x5647434D) */
    uint32_t virtual_handle;        /* Handle monotonico 0x56474301..0x5647FFFF */
    uint64_t secure_offset;         /* Offset absoluto en bytes */
    uint64_t secure_size;           /* Tamano en bytes */
    uint64_t title_id;              /* Title ID / Program ID */
    char     xci_path[512];         /* Ruta al archivo XCI (SD o USB) */
} VgcIpcMountedState;

typedef struct {
    uint32_t magic;                 /* 'VGCC' (0x56474343) */
    uint32_t command;               /* 1=Mount, 2=Unmount, 3=Ping, 4=FastMount */
    char     target_path[512];      /* Ruta objetivo */
} VgcIpcCommandPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCC' (0x56474343) */
    uint32_t command;               /* 4=FastMount */
    char     target_path[512];      /* Ruta objetivo */
    uint64_t secure_offset;         /* Offset absoluto particion secure */
    uint64_t secure_size;           /* Tamano particion secure */
    uint64_t title_id;              /* Title ID / Package ID */
    char     title_name[128];       /* Nombre corto para OSD */
} VgcIpcFastCommandPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCS' (0x56474353) */
    uint32_t status;                /* 1=Mounted, 2=Unmounted, 0=Error */
    uint64_t secure_offset;
    uint64_t secure_size;
    uint64_t title_id;
    char     xci_path[512];
} VgcIpcStatusPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCQ' (0x51434756) */
    uint32_t cmd_seq;               /* Secuencia de comandos en RAM */
    uint32_t status_seq;            /* Secuencia de estado en RAM */
    uint32_t usb_notify_seq;        /* Secuencia de notificaciones USB en RAM */
    uint32_t mounted_seq;           /* Secuencia de montajes en RAM */
    uint32_t active_handle;         /* Handle virtual activo (0 si vacio) */
} VgcIpcCtrlSeq;
#pragma pack(pop)

static inline bool vgcIpcIsValidAppTitleId(uint64_t tid) {
    return (tid >= 0x0100000000010000ULL && tid <= 0x01FFFFFFFFFFF000ULL);
}

/* Escritura atomica estricta (temp + rename, NUNCA sobrescritura directa parcial) */
static inline bool vgcIpcWriteFileAtomicSd(const char *tmp_path, const char *dst_path, const void *data, size_t size) {
    if (!tmp_path || !dst_path || !data || size == 0) return false;
    for (int attempt = 0; attempt < 12; attempt++) {
        FILE *tf = fopen(tmp_path, "wb");
        if (tf) {
            size_t wr = fwrite(data, 1, size, tf);
            fflush(tf);
            fclose(tf);
            if (wr == size) {
                remove(dst_path);
                if (rename(tmp_path, dst_path) == 0) {
                    return true;
                }
            }
            remove(tmp_path);
        }
#ifdef __SWITCH__
        svcSleepThread(20000000ULL); /* 20 ms */
#endif
    }
    return false;
}

static inline void vgcIpcPokeFsMitm(void) {
#ifdef __SWITCH__
    FsFileSystem dummy;
    memset(&dummy, 0, sizeof(dummy));
    if (R_SUCCEEDED(fsOpenFileSystemWithId(&dummy, 0, FsFileSystemType_ContentData,
                                           "@VgcPoke:/", FsContentAttributes_None))) {
        fsFsClose(&dummy);
    }
#endif
}

/* ---------------- Canal en RAM @VgcCtrl:/ (0 E/S microSD) ---------------- */

static inline bool vgcIpcCtrlReadRawEx(const char *rel_path, void *buf, size_t buf_sz, size_t *out_read, bool *out_ctrl_avail) {
    if (out_read) *out_read = 0;
    if (out_ctrl_avail) *out_ctrl_avail = false;
#ifdef __SWITCH__
    if (!rel_path || !buf || buf_sz == 0) return false;
    FsFileSystem ctrl_fs;
    memset(&ctrl_fs, 0, sizeof(ctrl_fs));
    if (R_FAILED(fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentData,
                                        "@VgcCtrl:/", FsContentAttributes_None))) {
        return false;
    }
    if (out_ctrl_avail) *out_ctrl_avail = true;
    FsFile f;
    memset(&f, 0, sizeof(f));
    bool ok = false;
    if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, rel_path, FsOpenMode_Read, &f))) {
        u64 rb = 0;
        if (R_SUCCEEDED(fsFileRead(&f, 0, buf, buf_sz, FsReadOption_None, &rb)) && rb > 0) {
            if (out_read) *out_read = (size_t)rb;
            ok = true;
        }
        fsFileClose(&f);
    }
    fsFsClose(&ctrl_fs);
    return ok;
#else
    (void)rel_path; (void)buf; (void)buf_sz;
    return false;
#endif
}

static inline bool vgcIpcCtrlReadRaw(const char *rel_path, void *buf, size_t buf_sz, size_t *out_read) {
    return vgcIpcCtrlReadRawEx(rel_path, buf, buf_sz, out_read, NULL);
}

static inline bool vgcIpcPollCommandRam(void *buf, size_t buf_sz, size_t *out_read) {
    if (out_read) *out_read = 0;
#ifdef __SWITCH__
    if (!buf || buf_sz == 0) return false;
    FsFileSystem ctrl_fs;
    memset(&ctrl_fs, 0, sizeof(ctrl_fs));
    if (R_FAILED(fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentData,
                                        "@VgcCtrl:/", FsContentAttributes_None))) {
        return false;
    }
    FsFile f;
    memset(&f, 0, sizeof(f));
    bool ok = false;
    if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, "/cmd.bin", FsOpenMode_Read, &f))) {
        u64 rb = 0;
        if (R_SUCCEEDED(fsFileRead(&f, 0, buf, buf_sz, FsReadOption_None, &rb)) && rb > 0) {
            if (out_read) *out_read = (size_t)rb;
            ok = true;
        }
        fsFileClose(&f);
    }
    if (ok) {
        fsFsDeleteFile(&ctrl_fs, "/cmd.bin");
    }
    fsFsClose(&ctrl_fs);
    return ok;
#else
    (void)buf; (void)buf_sz;
    return false;
#endif
}

static inline bool vgcIpcCtrlWriteRaw(const char *rel_path, const void *buf, size_t buf_sz) {
#ifdef __SWITCH__
    if (!rel_path || (!buf && buf_sz > 0)) return false;
    FsFileSystem ctrl_fs;
    memset(&ctrl_fs, 0, sizeof(ctrl_fs));
    if (R_FAILED(fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentData,
                                        "@VgcCtrl:/", FsContentAttributes_None))) {
        return false;
    }
    FsFile f;
    memset(&f, 0, sizeof(f));
    bool ok = false;
    if (R_SUCCEEDED(fsFsOpenFile(&ctrl_fs, rel_path, FsOpenMode_Write, &f))) {
        if (buf_sz == 0) {
            ok = R_SUCCEEDED(fsFileSetSize(&f, 0));
        } else {
            ok = R_SUCCEEDED(fsFileWrite(&f, 0, buf, buf_sz, FsWriteOption_Flush));
        }
        fsFileClose(&f);
    }
    fsFsClose(&ctrl_fs);
    return ok;
#else
    (void)rel_path; (void)buf; (void)buf_sz;
    return false;
#endif
}

static inline bool vgcIpcCtrlDelete(const char *rel_path) {
#ifdef __SWITCH__
    if (!rel_path) return false;
    FsFileSystem ctrl_fs;
    memset(&ctrl_fs, 0, sizeof(ctrl_fs));
    if (R_FAILED(fsOpenFileSystemWithId(&ctrl_fs, 0, FsFileSystemType_ContentData,
                                        "@VgcCtrl:/", FsContentAttributes_None))) {
        return false;
    }
    bool ok = R_SUCCEEDED(fsFsDeleteFile(&ctrl_fs, rel_path));
    fsFsClose(&ctrl_fs);
    return ok;
#else
    (void)rel_path;
    return false;
#endif
}

static inline bool vgcIpcReadSeqRam(VgcIpcCtrlSeq *out_seq) {
    if (!out_seq) return false;
    size_t rb = 0;
    VgcIpcCtrlSeq tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (!vgcIpcCtrlReadRaw("/seq.bin", &tmp, sizeof(tmp), &rb)) return false;
    if (rb != sizeof(tmp) || tmp.magic != VGC_IPC_CTRL_SEQ_MAGIC) return false;
    *out_seq = tmp;
    return true;
}

/* Envia un paquete de comando por RAM (@VgcCtrl:/cmd.bin) con respaldo atomico en SD */
static inline bool vgcIpcSendCommand(const void *pkt, size_t pkt_size) {
    if (!pkt || pkt_size == 0) return false;
    vgcIpcCtrlDelete("/status.bin");
    remove(VGC_IPC_STATUS_SD_PATH);
    if (vgcIpcCtrlWriteRaw("/cmd.bin", pkt, pkt_size)) {
        return true;
    }
    return vgcIpcWriteFileAtomicSd(VGC_IPC_CMD_SD_TMP, VGC_IPC_CMD_SD_PATH, pkt, pkt_size);
}

/* Lee el paquete de estado desde RAM primero (0 E/S SD si @VgcCtrl:/ existe), con respaldo en SD */
static inline bool vgcIpcReadStatus(VgcIpcStatusPacket *out_status) {
    if (!out_status) return false;
    size_t rb = 0;
    bool ctrl_avail = false;
    VgcIpcStatusPacket tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (vgcIpcCtrlReadRawEx("/status.bin", &tmp, sizeof(tmp), &rb, &ctrl_avail) &&
        rb == sizeof(tmp) && tmp.magic == VGC_IPC_STATUS_MAGIC) {
        tmp.xci_path[sizeof(tmp.xci_path) - 1] = '\0';
        *out_status = tmp;
        return true;
    }
    if (ctrl_avail) {
        return false;
    }
    FILE *f = fopen(VGC_IPC_STATUS_SD_PATH, "rb");
    if (!f) return false;
    rb = fread(&tmp, 1, sizeof(tmp), f);
    fclose(f);
    if (rb == sizeof(tmp) && tmp.magic == VGC_IPC_STATUS_MAGIC) {
        tmp.xci_path[sizeof(tmp.xci_path) - 1] = '\0';
        *out_status = tmp;
        return true;
    }
    return false;
}

/* Lee el estado montado desde RAM primero (0 E/S SD), con respaldo en vgc_mounted.bin */
static inline bool vgcIpcReadMountedState(VgcIpcMountedState *out_state) {
    if (!out_state) return false;
    size_t rb = 0;
    VgcIpcMountedState tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (vgcIpcCtrlReadRaw("/mounted.bin", &tmp, sizeof(tmp), &rb)) {
        if (rb == sizeof(tmp) && tmp.magic == VGC_IPC_MOUNTED_MAGIC) {
            tmp.xci_path[sizeof(tmp.xci_path) - 1] = '\0';
            *out_state = tmp;
            return true;
        }
        return false;
    }
    FILE *f = fopen(VGC_IPC_MOUNTED_SD_PATH, "rb");
    if (!f) return false;
    rb = fread(&tmp, 1, sizeof(tmp), f);
    fclose(f);
    if (rb == sizeof(tmp) && tmp.magic == VGC_IPC_MOUNTED_MAGIC) {
        tmp.xci_path[sizeof(tmp.xci_path) - 1] = '\0';
        *out_state = tmp;
        return true;
    }
    return false;
}

/* Publica MountedState en RAM + SD (usado por sysmodule o fallback directo) y despierta a fs.mitm */
static inline bool vgcIpcPublishMountedState(const VgcIpcMountedState *st) {
    if (!st) return false;
    bool sd_ok  = vgcIpcWriteFileAtomicSd(VGC_IPC_MOUNTED_SD_TMP, VGC_IPC_MOUNTED_SD_PATH, st, sizeof(*st));
    bool ram_ok = vgcIpcCtrlWriteRaw("/mounted.bin", st, sizeof(*st));
    if (!ram_ok) {
        vgcIpcPokeFsMitm();
    }
    return sd_ok || ram_ok;
}

/* Limpia MountedState en RAM + SD y despierta a fs.mitm */
static inline void vgcIpcClearMountedState(void) {
    bool ram_ok = vgcIpcCtrlDelete("/mounted.bin");
    for (int i = 0; i < 10; i++) {
        if (remove(VGC_IPC_MOUNTED_SD_PATH) == 0) break;
        FILE *chk = fopen(VGC_IPC_MOUNTED_SD_PATH, "rb");
        if (!chk) break;
        fclose(chk);
#ifdef __SWITCH__
        svcSleepThread(20000000ULL);
#endif
    }
    if (!ram_ok) {
        vgcIpcPokeFsMitm();
    }
}

#ifdef __SWITCH__
/* Verifica activamente que fs.mitm, ncm (NcmStorageId_GameCard) y ns hayan terminado de montar
 * el cartucho virtual. Compartido por App V1, App V2 y Overlay (need_sm_init=true en libtesla). */
static inline bool vgcIpcWaitForHorizonMountComplete(const char *tag,
                                                     const char *expected_path,
                                                     uint32_t expected_handle,
                                                     uint64_t expected_tid,
                                                     uint32_t max_wait_ms,
                                                     bool need_sm_init) {
    Result ncm_rc = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    Result ns_rc  = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    if (need_sm_init) {
        if (R_SUCCEEDED(smInitialize())) {
            ncm_rc = ncmInitialize();
            ns_rc  = nsInitialize();
            smExit();
        }
    } else {
        ncm_rc = ncmInitialize();
        ns_rc  = nsInitialize();
    }

    FsDeviceOperator devop;
    memset(&devop, 0, sizeof(devop));
    Result devop_rc = fsOpenDeviceOperator(&devop);

    NcmApplicationContentMetaKey *gc_keys =
        (NcmApplicationContentMetaKey *)calloc(32, sizeof(NcmApplicationContentMetaKey));
    NsApplicationContentMetaStatus *ns_statuses =
        (NsApplicationContentMetaStatus *)calloc(64, sizeof(NsApplicationContentMetaStatus));
    NsApplicationRecord *ns_recs =
        (NsApplicationRecord *)calloc(256, sizeof(NsApplicationRecord));

    uint64_t target_tid = vgcIpcIsValidAppTitleId(expected_tid) ? (expected_tid & ~0xFFFULL) : 0ULL;
    bool     fs_devop_ok = R_FAILED(devop_rc);
    bool     ncm_gc_ok   = R_FAILED(ncm_rc) || (gc_keys == NULL);
    bool     ns_gc_ok    = R_FAILED(ns_rc) || (ns_statuses == NULL);
    uint32_t last_handle = 0;
    int      ncm_ready_iter = -1;
    uint32_t waited_ms   = 0;
    int      max_iters   = (int)((max_wait_ms > 0 ? max_wait_ms : 16000u) / 40u);

    for (int i = 0; i < max_iters; i++) {
        if ((i % 10) == 0) {
            VgcIpcMountedState cur_st;
            if (!vgcIpcReadMountedState(&cur_st) ||
                (expected_path && expected_path[0] && strcasecmp(cur_st.xci_path, expected_path) != 0)) {
                break;
            }
            if (expected_handle == 0 && cur_st.virtual_handle != 0) {
                expected_handle = cur_st.virtual_handle;
            }
        }

        if (R_SUCCEEDED(devop_rc)) {
            bool inserted = false;
            FsGameCardHandle gh = { 0 };
            if (R_SUCCEEDED(fsDeviceOperatorIsGameCardInserted(&devop, &inserted)) && inserted &&
                R_SUCCEEDED(fsDeviceOperatorGetGameCardHandle(&devop, &gh))) {
                last_handle = gh.value;
                fs_devop_ok = (expected_handle == 0 || gh.value == expected_handle);
            } else {
                fs_devop_ok = false;
            }
        }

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
                            if (vgcIpcIsValidAppTitleId(app_id)) target_tid = app_id;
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
                if (!ns_gc_ok && ncm_ready_iter >= 0 && (i - ncm_ready_iter) >= 55) {
                    ns_gc_ok = true;
                }
            }
        }

        if (fs_devop_ok && ncm_gc_ok && ns_gc_ok) {
            break;
        }
        svcSleepThread(40000000ULL);
        waited_ms += 40;
    }

    if (R_SUCCEEDED(devop_rc)) fsDeviceOperatorClose(&devop);
    if (R_SUCCEEDED(ns_rc))    nsExit();
    if (R_SUCCEEDED(ncm_rc))   ncmExit();
    free(ns_recs);
    free(ns_statuses);
    free(gc_keys);

    bool mount_ready = fs_devop_ok && ncm_gc_ok;
    vgcLog("[%s][MOUNT-VERIFY] ready=%d waited=%ums fs_devop=%d(h=0x%08X/exp=0x%08X) ncm_gc=%d ns_gc=%d tid=0x%016llX",
           tag ? tag : "VGC-IPC", mount_ready ? 1 : 0, (unsigned)waited_ms,
           fs_devop_ok ? 1 : 0, (unsigned)last_handle, (unsigned)expected_handle,
           ncm_gc_ok ? 1 : 0, ns_gc_ok ? 1 : 0, (unsigned long long)target_tid);
    if (mount_ready) {
        svcSleepThread(100000000ULL); /* 100 ms para refresco icono qlaunch */
    }
    return mount_ready;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* VGC_IPC_H */
