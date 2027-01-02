#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#include "../common/vgc_core.h"
#include "../common/vgc_debug.h"
#include "../common/vgc_ipc.h"
#include "../common/vgc_sdmon.h"
#include "../common/vgc_usb_state.h"
#include "../common/vgc_usb_notify.h"
#include "osd_banner.h"
#include "net_logger.h"

/* 896 KB de heap interno (ahorra 1.6 MB en System Pool para FW 23.0.1, suficiente para nvdrv:s + OSD 544x104 RGBA4444) */
#define INNER_HEAP_SIZE 0xE0000
size_t nx_inner_heap_size = INNER_HEAP_SIZE;
char   nx_inner_heap[INNER_HEAP_SIZE];

/* Configuracion de libnx para renderizado OSD ligero desde sysmodule */
u32 __nx_nv_service_type = NvServiceType_System;
u32 __nx_nv_transfermem_size = 0x40000;

static Result g_pmdmnt_init_rc = 0;
static Result g_setsys_fw_rc = 0;

void __libnx_initheap(void) {
    void*  addr = nx_inner_heap;
    size_t size = nx_inner_heap_size;

    extern void* fake_heap_start;
    extern void* fake_heap_end;
    fake_heap_start = addr;
    fake_heap_end   = (void*)((uintptr_t)addr + size);
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) {
        diagAbortWithResult(rc);
    }

    /* CRITICO en sysmodules libnx: obtener la version real de Horizon OS antes de usar pm:dmnt, vi o nvdrv.
     * Sin hosversionSet(), hosversionGet() vale 0 y pmdmntGetProcessId() envia el comando pre-5.0.0 (cmd 3 = HookToCreateProcess),
     * lo que suspende qlaunch y deja pantalla negra permanente. */
    g_setsys_fw_rc = setsysInitialize();
    if (R_SUCCEEDED(g_setsys_fw_rc)) {
        SetSysFirmwareVersion fw;
        memset(&fw, 0, sizeof(fw));
        g_setsys_fw_rc = setsysGetFirmwareVersion(&fw);
        if (R_SUCCEEDED(g_setsys_fw_rc)) {
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        }
        setsysExit();
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) {
        diagAbortWithResult(rc);
    }

    fsdevMountSdmc();
    g_pmdmnt_init_rc = pmdmntInitialize();
}

void __appExit(void) {
    vgcNetLogExit();
    pmdmntExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}

typedef VgcIpcMountedState     VgcMountedState;
typedef VgcIpcCommandPacket    VgcCommandPacket;
typedef VgcIpcFastCommandPacket VgcFastCommandPacket;
typedef VgcIpcStatusPacket     VgcStatusPacket;

static VgcContext g_vgc_ctx;
static bool g_mounted = false;
static uint32_t g_next_vgc_handle = 0x56474301u;

/* ---------------- Cola FIFO no reentrante de notificaciones nativas del sistema ---------------- */
#define OSD_QUEUE_CAP 8
static OsdNotification g_osd_queue[OSD_QUEUE_CAP];
static uint32_t g_osd_q_head  = 0;
static uint32_t g_osd_q_tail  = 0;
static uint32_t g_osd_q_count = 0;

static bool vgcOsdIsUsbStyle(OsdNotifyStyle style) {
    return (style == OSD_STYLE_USB_OK ||
            style == OSD_STYLE_USB_ERROR ||
            style == OSD_STYLE_USB_EJECT);
}

static void vgcOsdPurgeUsbQueued(void) {
    if (g_osd_q_count == 0) return;
    OsdNotification kept[OSD_QUEUE_CAP];
    uint32_t kept_cnt = 0;
    for (uint32_t i = 0; i < g_osd_q_count; i++) {
        uint32_t idx = (g_osd_q_head + i) % OSD_QUEUE_CAP;
        if (!vgcOsdIsUsbStyle(g_osd_queue[idx].style)) {
            kept[kept_cnt++] = g_osd_queue[idx];
        }
    }
    g_osd_q_head  = 0;
    g_osd_q_tail  = kept_cnt % OSD_QUEUE_CAP;
    g_osd_q_count = kept_cnt;
    for (uint32_t i = 0; i < kept_cnt; i++) {
        g_osd_queue[i] = kept[i];
    }
}

static void vgcOsdEnqueue(const OsdNotification *n) {
    if (!n) return;
    if (vgcOsdIsUsbStyle(n->style)) {
        /* Jamas acumular multiples notificaciones USB en cola: conservar solo el estado mas reciente */
        vgcOsdPurgeUsbQueued();
    }
    if (g_osd_q_count >= OSD_QUEUE_CAP) {
        /* Descartar el mas antiguo para priorizar los eventos recientes */
        g_osd_q_head = (g_osd_q_head + 1u) % OSD_QUEUE_CAP;
        g_osd_q_count--;
    }
    g_osd_queue[g_osd_q_tail] = *n;
    g_osd_q_tail = (g_osd_q_tail + 1u) % OSD_QUEUE_CAP;
    g_osd_q_count++;
}

static bool vgcOsdDequeue(OsdNotification *out) {
    if (!out || g_osd_q_count == 0) return false;
    *out = g_osd_queue[g_osd_q_head];
    g_osd_q_head = (g_osd_q_head + 1u) % OSD_QUEUE_CAP;
    g_osd_q_count--;
    return true;
}

static bool vgcOsdHasPending(void) {
    return g_osd_q_count > 0;
}

static void vgcOsdEnqueueSimple(OsdNotifyStyle style, const char *title, const char *line1,
                                uint32_t duration_ms, uint32_t min_hold_ms) {
    OsdNotification n;
    memset(&n, 0, sizeof(n));
    n.style       = style;
    n.duration_ms = duration_ms;
    n.min_hold_ms = min_hold_ms;
    if (title) snprintf(n.title, sizeof(n.title), "%s", title);
    if (line1) snprintf(n.line1, sizeof(n.line1), "%s", line1);
    vgcOsdEnqueue(&n);
}

/* ---------------- Monitor PSC (reposo / despertar silencioso) + Anti-spam USB ---------------- */
static PscPmModule g_sys_psc_mod;
static Thread      g_sys_psc_thread;
static u8          g_sys_psc_stack[0x2000] __attribute__((aligned(0x1000)));
static bool        g_sys_psc_ready         = false;
static volatile int g_sys_full_awake       = 1;
static volatile u32 g_sys_psc_state        = PscPmState_Awake;
static volatile u64 g_sys_last_wake_tick   = 0;
static volatile int g_sys_need_usb_cleanup = 0;

static bool vgcIsConsoleFullAwake(void) {
    return __atomic_load_n(&g_sys_full_awake, __ATOMIC_ACQUIRE) != 0;
}

static void vgcPscThreadFunc(void *arg) {
    (void)arg;
    while (1) {
        if (R_SUCCEEDED(eventWait(&g_sys_psc_mod.event, UINT64_MAX))) {
            PscPmState st = PscPmState_Awake;
            u32 flags = 0;
            if (R_SUCCEEDED(pscPmModuleGetRequest(&g_sys_psc_mod, &st, &flags))) {
                int was_awake = __atomic_load_n(&g_sys_full_awake, __ATOMIC_ACQUIRE);
                int now_awake = (st == PscPmState_Awake) ? 1 : 0;
                __atomic_store_n(&g_sys_psc_state, (u32)st, __ATOMIC_RELEASE);
                __atomic_store_n(&g_sys_full_awake, now_awake, __ATOMIC_RELEASE);
                if (!now_awake) {
                    __atomic_store_n(&g_sys_need_usb_cleanup, 1, __ATOMIC_RELEASE);
                } else if (!was_awake) {
                    __atomic_store_n(&g_sys_last_wake_tick, armGetSystemTick(), __ATOMIC_RELEASE);
                }
                /* Confirmar de inmediato a PSC sin I/O ni bloqueos */
                (void)pscPmModuleAcknowledge(&g_sys_psc_mod, st);
            }
        }
    }
}

static void vgcStartPscMonitor(void) {
    if (g_sys_psc_ready) return;
    Result rc = pscmInitialize();
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][PSC][WARN] pscmInitialize fallo rc=0x%08X", (unsigned)rc);
        return;
    }
    const u32 deps[1] = { (u32)PscPmModuleId_Usb };
    rc = pscmGetPmModule(&g_sys_psc_mod, (PscPmModuleId)0x562, deps, 1, true);
    if (R_FAILED(rc)) {
        vgcLog("[SYSMODULE][PSC][WARN] pscmGetPmModule(0x562) fallo rc=0x%08X", (unsigned)rc);
        pscmExit();
        return;
    }
    rc = threadCreate(&g_sys_psc_thread, vgcPscThreadFunc, NULL,
                      g_sys_psc_stack, sizeof(g_sys_psc_stack), 36, -2);
    if (R_SUCCEEDED(rc)) {
        threadStart(&g_sys_psc_thread);
        g_sys_psc_ready = true;
        vgcLog("[SYSMODULE][PSC] Monitor de energia activo (mod=0x562, dep=Usb).");
    } else {
        vgcLog("[SYSMODULE][PSC][WARN] threadCreate PSC fallo rc=0x%08X", (unsigned)rc);
        pscPmModuleFinalize(&g_sys_psc_mod);
        pscPmModuleClose(&g_sys_psc_mod);
        pscmExit();
    }
}

/* ---------------- Seguimiento interno anti-duplicados y debounce de dispositivos USB ---------------- */
#define USB_TRACK_CAP          8
#define USB_DISC_DEBOUNCE_MS   700ULL
#define USB_WAKE_GRACE_MS      2500ULL
#define USB_STORM_WINDOW_SEC   60ULL
#define USB_STORM_MAX_TOASTS   5u
#define USB_STORM_QUIET_SEC    30ULL
#define VGC_TICKS_PER_MS       19200ULL
#define VGC_TICKS_PER_SEC      19200000ULL

typedef struct {
    bool    active;
    int32_t if_id;
    char    last_name[64];
} UsbTrackedDevice;

typedef struct {
    bool            pending;
    u64             fire_tick;
    char            device_name[64];
    OsdNotification notif;
} UsbPendingDisconnect;

static UsbTrackedDevice     g_usb_tracked[USB_TRACK_CAP];
static UsbPendingDisconnect g_usb_pending_disc;
static uint32_t             g_usb_last_seq         = 0;
static uint32_t             g_usb_poll_divider     = 0;
static uint32_t             g_cmd_poll_divider     = 0;
static uint32_t             g_cmd_burst_ticks      = 0;
static uint32_t             g_ctrl_last_cmd_seq    = 0;
static uint32_t             g_ctrl_cached_usb_seq  = 0;
static bool                 g_ctrl_ram_avail       = false;
static bool                 g_sdmon_ram_seq_ok     = false;
static u64                  g_usb_toast_ticks[USB_STORM_MAX_TOASTS];
static uint32_t             g_usb_toast_count    = 0;
static u64                  g_usb_storm_mute_end = 0;
static bool                 g_usb_storm_logged   = false;

static bool usbAllowToastOrMuteStorm(const char *tag, const char *dev_name) {
    const u64 now = armGetSystemTick();

    if (g_usb_storm_mute_end != 0) {
        if (now < g_usb_storm_mute_end) {
            /* Extender silencio mientras el dispositivo siga parpadeando inestable */
            g_usb_storm_mute_end = now + USB_STORM_QUIET_SEC * VGC_TICKS_PER_SEC;
            osdUltrahandCleanupUsbPending();
            return false;
        }
        g_usb_storm_mute_end = 0;
        g_usb_storm_logged   = false;
        g_usb_toast_count    = 0;
        vgcLog("[SYSMODULE][USB-NOTIFY][ANTI-SPAM] Estabilidad USB recuperada; notificaciones reactivadas.");
    }

    /* Descartar marcas de tiempo fuera de la ventana deslizante de 60 s */
    const u64 window_ticks = USB_STORM_WINDOW_SEC * VGC_TICKS_PER_SEC;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g_usb_toast_count && i < USB_STORM_MAX_TOASTS; i++) {
        if (now >= g_usb_toast_ticks[i] && (now - g_usb_toast_ticks[i]) <= window_ticks) {
            g_usb_toast_ticks[kept++] = g_usb_toast_ticks[i];
        }
    }
    g_usb_toast_count = kept;

    if (g_usb_toast_count >= USB_STORM_MAX_TOASTS) {
        g_usb_storm_mute_end = now + USB_STORM_QUIET_SEC * VGC_TICKS_PER_SEC;
        osdUltrahandCleanupUsbPending();
        vgcOsdPurgeUsbQueued();
        if (!g_usb_storm_logged) {
            g_usb_storm_logged = true;
            vgcLog("[SYSMODULE][USB-NOTIFY][ANTI-SPAM] Demasiadas reconexiones USB (%s '%s', >=%u en %llus) -> silenciando avisos hasta %llus de estabilidad.",
                   tag ? tag : "?", dev_name ? dev_name : "?",
                   (unsigned)USB_STORM_MAX_TOASTS,
                   (unsigned long long)USB_STORM_WINDOW_SEC,
                   (unsigned long long)USB_STORM_QUIET_SEC);
        }
        return false;
    }

    g_usb_toast_ticks[g_usb_toast_count++] = now;
    return true;
}

static void usbFlushPendingDisconnect(void) {
    if (!g_usb_pending_disc.pending) return;
    if (!vgcIsConsoleFullAwake()) {
        g_usb_pending_disc.pending = false;
        return;
    }
    const u64 now = armGetSystemTick();
    if (now < g_usb_pending_disc.fire_tick) return;

    g_usb_pending_disc.pending = false;
    if (usbAllowToastOrMuteStorm("DISCONNECT", g_usb_pending_disc.device_name)) {
        vgcOsdEnqueue(&g_usb_pending_disc.notif);
    }
}

static int usbFindTracked(int32_t if_id) {
    for (int i = 0; i < USB_TRACK_CAP; i++) {
        if (g_usb_tracked[i].active && g_usb_tracked[i].if_id == if_id) {
            return i;
        }
    }
    return -1;
}

static void usbTrackConnect(int32_t if_id, const char *name) {
    int idx = usbFindTracked(if_id);
    if (idx < 0) {
        for (int i = 0; i < USB_TRACK_CAP; i++) {
            if (!g_usb_tracked[i].active) { idx = i; break; }
        }
    }
    if (idx < 0) idx = 0;
    g_usb_tracked[idx].active = true;
    g_usb_tracked[idx].if_id  = if_id;
    snprintf(g_usb_tracked[idx].last_name, sizeof(g_usb_tracked[idx].last_name),
             "%s", (name && name[0]) ? name : "Dispositivo USB");
}

static bool usbTrackDisconnect(int32_t if_id, char *out_fallback_name, size_t out_sz) {
    int idx = usbFindTracked(if_id);
    if (idx < 0) return false;
    if (out_fallback_name && out_sz > 0) {
        snprintf(out_fallback_name, out_sz, "%s", g_usb_tracked[idx].last_name);
    }
    memset(&g_usb_tracked[idx], 0, sizeof(g_usb_tracked[idx]));
    return true;
}

static void handleUsbNotifyEvent(const VgcUsbNotifyEvent *ev) {
    if (!ev || ev->seq == 0) return;

    const char *dev_name = (ev->device_name[0] != '\0') ? ev->device_name : "Dispositivo USB";
    const char *fs_name  = (ev->fs_name[0] != '\0') ? ev->fs_name : vgcUsbFsTypeToString(ev->fs_type);
    const bool awake_now = vgcIsConsoleFullAwake();

    OsdNotification n;
    memset(&n, 0, sizeof(n));

    switch (ev->event_type) {
        case VGC_USB_NOTIFY_CONNECTED_OK: {
            usbTrackConnect(ev->device_if_id, dev_name);
            if (!awake_now) {
                g_usb_pending_disc.pending = false;
                vgcLog("[SYSMODULE][USB-NOTIFY] Conectado OK ignorado en reposo/pantalla apagada (seq=%u if=%d psc=%u): '%s'",
                       ev->seq, ev->device_if_id,
                       (unsigned)__atomic_load_n(&g_sys_psc_state, __ATOMIC_ACQUIRE), dev_name);
                break;
            }
            if (g_usb_pending_disc.pending &&
                strcmp(g_usb_pending_disc.device_name, dev_name) == 0) {
                /* Micro-corte (<700 ms) del mismo dispositivo: absorber ambos avisos */
                g_usb_pending_disc.pending = false;
                vgcLog("[SYSMODULE][USB-NOTIFY] Micro-reconexion absorbida (<%llums, seq=%u if=%d): '%s'",
                       (unsigned long long)USB_DISC_DEBOUNCE_MS, ev->seq, ev->device_if_id, dev_name);
                break;
            }
            g_usb_pending_disc.pending = false;

            n.style       = OSD_STYLE_USB_OK;
            n.duration_ms = 5500;
            n.min_hold_ms = 1800;
            snprintf(n.title, sizeof(n.title), "USB conectado (%s)", fs_name);
            snprintf(n.line1, sizeof(n.line1), "%s", dev_name);

            if (ev->space_valid && ev->total_bytes > 0) {
                char tot_s[24], used_s[24], free_s[24];
                vgcUsbFormatGb(ev->total_bytes, tot_s, sizeof(tot_s));
                vgcUsbFormatGb(ev->used_bytes,  used_s, sizeof(used_s));
                vgcUsbFormatGb(ev->free_bytes,  free_s, sizeof(free_s));
                snprintf(n.line2, sizeof(n.line2), "Total: %s | Usado: %s | Libre: %s",
                         tot_s, used_s, free_s);
                n.show_bar = true;
                uint64_t pct = (ev->used_bytes <= ev->total_bytes)
                    ? ((ev->used_bytes * 100ULL + (ev->total_bytes / 2ULL)) / ev->total_bytes)
                    : 100ULL;
                if (pct > 100ULL) pct = 100ULL;
                n.bar_pct = (uint8_t)pct;
            } else if (ev->total_bytes > 0) {
                char tot_s[24];
                vgcUsbFormatGb(ev->total_bytes, tot_s, sizeof(tot_s));
                snprintf(n.line2, sizeof(n.line2), "Formato: %s | Capacidad: %s", fs_name, tot_s);
            } else {
                snprintf(n.line2, sizeof(n.line2), "Dispositivo %s listo para usar.", fs_name);
            }

            vgcLog("[SYSMODULE][USB-NOTIFY] Conectado OK (seq=%u if=%d): '%s' [%s] %s",
                   ev->seq, ev->device_if_id, dev_name, fs_name, n.line2);
            if (usbAllowToastOrMuteStorm("CONNECT", dev_name)) {
                vgcOsdEnqueue(&n);
            }
            break;
        }

        case VGC_USB_NOTIFY_UNSUPPORTED_FS: {
            usbTrackConnect(ev->device_if_id, dev_name);
            g_usb_pending_disc.pending = false;
            if (!awake_now) break;
            n.style       = OSD_STYLE_USB_ERROR;
            n.duration_ms = 6000;
            n.min_hold_ms = 2000;
            snprintf(n.title, sizeof(n.title), "USB no compatible (%s)", fs_name);
            snprintf(n.line1, sizeof(n.line1), "%s", dev_name);
            snprintf(n.line2, sizeof(n.line2), "Formato no compatible. Usa exFAT o NTFS.");

            vgcLog("[SYSMODULE][USB-NOTIFY] Formato no compatible (seq=%u if=%d): '%s' [%s]",
                   ev->seq, ev->device_if_id, dev_name, fs_name);
            if (usbAllowToastOrMuteStorm("UNSUP", dev_name)) {
                vgcOsdEnqueue(&n);
            }
            break;
        }

        case VGC_USB_NOTIFY_ACCESS_ERROR: {
            usbTrackConnect(ev->device_if_id, dev_name);
            g_usb_pending_disc.pending = false;
            if (!awake_now) break;
            n.style       = OSD_STYLE_USB_ERROR;
            n.duration_ms = 6000;
            n.min_hold_ms = 2000;
            snprintf(n.title, sizeof(n.title), "Error de acceso USB (%s)", fs_name);
            snprintf(n.line1, sizeof(n.line1), "%s", dev_name);
            snprintf(n.line2, sizeof(n.line2), "No se pudo acceder. Usa exFAT o NTFS.");

            vgcLog("[SYSMODULE][USB-NOTIFY] Error de acceso (seq=%u if=%d): '%s' [%s]",
                   ev->seq, ev->device_if_id, dev_name, fs_name);
            if (usbAllowToastOrMuteStorm("ACCERR", dev_name)) {
                vgcOsdEnqueue(&n);
            }
            break;
        }

        case VGC_USB_NOTIFY_DISCONNECTED: {
            char cached_name[64];
            cached_name[0] = '\0';
            bool was_tracked = usbTrackDisconnect(ev->device_if_id, cached_name, sizeof(cached_name));
            if (!was_tracked && ev->device_name[0] == '\0') {
                /* Evitar notificacion duplicada o fantasma */
                vgcLog("[SYSMODULE][USB-NOTIFY] Desconexion ignorada (if=%d ya retirado, seq=%u).",
                       ev->device_if_id, ev->seq);
                break;
            }
            const char *eff_name = (ev->device_name[0] != '\0') ? ev->device_name
                                 : (cached_name[0] != '\0' ? cached_name : "Dispositivo USB");

            if (!awake_now) {
                g_usb_pending_disc.pending = false;
                vgcLog("[SYSMODULE][USB-NOTIFY] Desconexion ignorada en reposo/pantalla apagada (seq=%u if=%d psc=%u): '%s'",
                       ev->seq, ev->device_if_id,
                       (unsigned)__atomic_load_n(&g_sys_psc_state, __ATOMIC_ACQUIRE), eff_name);
                break;
            }

            /* Ignorar desconexion rezagada justo al despertar de modo reposo (<2.5 s) */
            const u64 wake_tick = __atomic_load_n(&g_sys_last_wake_tick, __ATOMIC_ACQUIRE);
            const u64 now = armGetSystemTick();
            if (wake_tick != 0 && now >= wake_tick &&
                (now - wake_tick) < (USB_WAKE_GRACE_MS * VGC_TICKS_PER_MS)) {
                g_usb_pending_disc.pending = false;
                vgcLog("[SYSMODULE][USB-NOTIFY] Desconexion rezagada tras despertar ignorada (seq=%u if=%d): '%s'",
                       ev->seq, ev->device_if_id, eff_name);
                break;
            }

            n.style       = OSD_STYLE_USB_EJECT;
            n.duration_ms = 4000;
            n.min_hold_ms = 1400;
            snprintf(n.title, sizeof(n.title), "USB desconectado");
            snprintf(n.line1, sizeof(n.line1), "%s", eff_name);
            snprintf(n.line2, sizeof(n.line2), "Dispositivo desconectado.");

            vgcLog("[SYSMODULE][USB-NOTIFY] Desconectado (seq=%u if=%d): '%s'",
                   ev->seq, ev->device_if_id, eff_name);

            /* Debounce corto de 700 ms para absorber micro-cortes o entrada inmediata a reposo */
            g_usb_pending_disc.pending   = true;
            g_usb_pending_disc.fire_tick = now + USB_DISC_DEBOUNCE_MS * VGC_TICKS_PER_MS;
            snprintf(g_usb_pending_disc.device_name, sizeof(g_usb_pending_disc.device_name), "%s", eff_name);
            g_usb_pending_disc.notif     = n;
            break;
        }

        default:
            break;
    }
}

static void vgcPokeFsMitmState(void) {
    FsFileSystem dummy;
    memset(&dummy, 0, sizeof(dummy));
    if (R_SUCCEEDED(fsOpenFileSystemWithId(&dummy, 0, FsFileSystemType_ContentData,
                                           "@VgcPoke:/", FsContentAttributes_None))) {
        fsFsClose(&dummy);
    }
}

static bool vgcPeekUsbNotifySeqFromRam(uint32_t *out_seq) {
    if (!out_seq) return false;
    FsFileSystem mon_fs;
    memset(&mon_fs, 0, sizeof(mon_fs));
    if (R_FAILED(fsOpenFileSystemWithId(&mon_fs, 0, FsFileSystemType_ContentData,
                                        "@SdMon:/", FsContentAttributes_None))) {
        return false;
    }
    FsFile f;
    memset(&f, 0, sizeof(f));
    bool ok = false;
    if (R_SUCCEEDED(fsFsOpenFile(&mon_fs, "/snapshot.bin", FsOpenMode_Read, &f))) {
        /* Solo leer cabecera de 24 bytes (magic, version, tick, deep_trace, usb_notify_seq) en RAM (0 E/S SD) */
        struct {
            uint32_t magic;
            uint32_t version;
            uint64_t tick;
            uint32_t deep;
            uint32_t usb_seq;
        } hdr;
        u64 rb = 0;
        if (R_SUCCEEDED(fsFileRead(&f, 0, &hdr, sizeof(hdr), FsReadOption_None, &rb)) &&
            rb == sizeof(hdr) && hdr.magic == VGC_SDMON_MAGIC && hdr.version == VGC_SDMON_VERSION) {
            *out_seq = hdr.usb_seq;
            ok = true;
        }
        fsFileClose(&f);
    }
    fsFsClose(&mon_fs);
    return ok;
}

static void pollUsbNotifyFile(void) {
    /* Si PSC notifico entrada a reposo/pantalla apagada, limpiar cualquier notificacion USB pendiente */
    if (__atomic_exchange_n(&g_sys_need_usb_cleanup, 0, __ATOMIC_ACQ_REL) != 0) {
        g_usb_pending_disc.pending = false;
        vgcOsdPurgeUsbQueued();
        osdUltrahandCleanupUsbPending();
    }

    usbFlushPendingDisconnect();

    /* Comprobar cada ~500 ms (5 ciclos de 100 ms o 16 de 25 ms).
     * Reutiliza la secuencia USB leida en RAM desde @VgcCtrl:/seq.bin (o @SdMon:/ como respaldo -> 0 E/S SD). */
    g_usb_poll_divider++;
    const uint32_t usb_div = (g_cmd_burst_ticks > 0) ? 16u : 5u;
    if ((g_usb_poll_divider % usb_div) != 0u) return;

    uint32_t ram_seq = 0;
    bool got_ram_seq = false;
    if (g_ctrl_ram_avail) {
        ram_seq     = g_ctrl_cached_usb_seq;
        got_ram_seq = true;
    } else if (vgcPeekUsbNotifySeqFromRam(&ram_seq)) {
        g_sdmon_ram_seq_ok = true;
        got_ram_seq = true;
    }

    if (got_ram_seq) {
        if (ram_seq == 0) {
            if (g_usb_last_seq != 0) {
                g_usb_last_seq = 0;
                memset(g_usb_tracked, 0, sizeof(g_usb_tracked));
            }
            return;
        }
        if (ram_seq <= g_usb_last_seq) {
            return; /* 0 lecturas en microSD */
        }
    } else if (g_sdmon_ram_seq_ok) {
        return;
    }

    FILE *f = fopen(VGC_USB_NOTIFY_PATH, "rb");
    if (!f) return;

    uint32_t hdr[4] = {0, 0, 0, 0};
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f);
        return;
    }
    if (hdr[0] != VGC_USB_NOTIFY_MAGIC || hdr[1] != VGC_USB_NOTIFY_VERSION) {
        fclose(f);
        return;
    }

    const uint32_t latest_seq = hdr[2];
    if (latest_seq == 0) {
        /* Reinicio limpio publicado por fs.mitm al iniciar */
        if (g_usb_last_seq != 0) {
            g_usb_last_seq = 0;
            memset(g_usb_tracked, 0, sizeof(g_usb_tracked));
        }
        fclose(f);
        return;
    }

    if (latest_seq <= g_usb_last_seq) {
        fclose(f);
        return;
    }

    VgcUsbNotifyFile nf;
    memset(&nf, 0, sizeof(nf));
    fseek(f, 0, SEEK_SET);
    size_t rb = fread(&nf, 1, sizeof(nf), f);
    fclose(f);
    if (rb != sizeof(nf)) return;

    uint32_t cnt = nf.count;
    if (cnt > VGC_USB_NOTIFY_RING) cnt = VGC_USB_NOTIFY_RING;

    for (uint32_t i = 0; i < cnt; i++) {
        const VgcUsbNotifyEvent *ev = &nf.events[i];
        if (ev->seq == 0 || ev->seq <= g_usb_last_seq) continue;
        g_usb_last_seq = ev->seq;
        handleUsbNotifyEvent(ev);
    }
    if (nf.latest_seq > g_usb_last_seq) {
        g_usb_last_seq = nf.latest_seq;
    }
}

static void pollCommandFile(void);

static void pollAllEvents(void) {
    pollCommandFile();
    pollUsbNotifyFile();
}

static bool fileExists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool removeFileWithRetry(const char *path) {
    for (int attempt = 0; attempt < 10; attempt++) {
        if (remove(path) == 0 || !fileExists(path)) {
            return true;
        }
        svcSleepThread(20000000ULL); /* 20 ms */
    }
    return !fileExists(path);
}

static bool writeBinaryFileAtomicWithRetry(const char *tmp_path, const char *dst_path, const void *data, size_t size) {
    return vgcIpcWriteFileAtomicSd(tmp_path, dst_path, data, size);
}

static void writeBootOkFlag(void) {
    FILE *f = fopen("sdmc:/atmosphere/vgc_boot_ok.flag", "wb");
    if (f) {
        const char *msg = "SYSMODULO XCI LOADER OK\n";
        fwrite(msg, 1, strlen(msg), f);
        fflush(f);
        fclose(f);
    }
}

static void writeStatusFile(uint32_t status, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *xci_path) {
    VgcStatusPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = VGC_IPC_STATUS_MAGIC;
    pkt.status = status;
    pkt.secure_offset = sec_offset;
    pkt.secure_size = sec_size;
    pkt.title_id = title_id;
    if (xci_path) {
        strncpy(pkt.xci_path, xci_path, sizeof(pkt.xci_path) - 1);
    }
    /* Publicar primero en RAM (@VgcCtrl:/status.bin) y tambien en SD atomicamente (compatibilidad CardsNX/HomeNX) */
    bool ram_ok = vgcIpcCtrlWriteRaw("/status.bin", &pkt, sizeof(pkt));
    bool sd_ok  = writeBinaryFileAtomicWithRetry("sdmc:/atmosphere/vgc_status.tmp", "sdmc:/atmosphere/vgc_status.bin", &pkt, sizeof(pkt));
    if (!ram_ok && !sd_ok) {
        vgcLog("[SYSMODULE][WARN] No se pudo escribir estado VGC en RAM ni SD (status=%u).", (unsigned)status);
    }
}

static void vgcSysmoduleInitNeutralState(void) {
    Result rc_gpio = gpioInitialize();
    if (R_SUCCEEDED(rc_gpio)) {
        GpioPadSession pad;
        Result rc_pad = gpioOpenSession(&pad, (GpioPadName)15);
        if (R_SUCCEEDED(rc_pad)) {
            gpioPadSetDirection(&pad, GpioDirection_Input);
            vgcLog("[BOOT][HARDWARE] GPIO 15 en modo INPUT (Ranura vacia inicial, sin senal de insercion).");
            gpioPadClose(&pad);
        } else {
            vgcLog("[BOOT][HARDWARE] Aviso: gpioOpenSession(15) devolvio 0x%08X", rc_pad);
        }
        gpioExit();
    } else {
        vgcLog("[BOOT][HARDWARE] Aviso: gpioInitialize() devolvio 0x%08X", rc_gpio);
    }
}

static void vgcSysmoduleKeepHardwareNeutral(const char *reason) {
    /* Mantener GPIO 15 en estado neutro (INPUT): ns recibe los cambios exclusivamente por
     * VirtualGameCardEventNotifier (fsp-srv 501) y tocar el pin fisico despierta al driver
     * Lotus de la ranura vacia pudiendo desincronizar la maquina de 2 estados de ns. */
    vgcLog("[SYSMODULE] %s (GPIO 15 neutro, sincronizacion pura por fs.mitm).", reason);
}

static bool writeMountedState(uint32_t virtual_handle, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *path) {
    VgcMountedState st;
    memset(&st, 0, sizeof(st));
    st.magic = VGC_IPC_MOUNTED_MAGIC;
    st.virtual_handle = virtual_handle;
    st.secure_offset = sec_offset;
    st.secure_size = sec_size;
    st.title_id = title_id;

    size_t i = 0;
    while (i + 1 < sizeof(st.xci_path) && path[i] != '\0') {
        st.xci_path[i] = path[i];
        i++;
    }
    st.xci_path[i] = '\0';

    if (!vgcIpcPublishMountedState(&st)) {
        vgcLog("[SYSMODULE][ERROR] No se pudo publicar estado montado en RAM/SD.");
        return false;
    }
    return true;
}

static void clearMountedState(void) {
    vgcIpcClearMountedState();
}

static void performCleanEjection(bool wait_for_ns_ack) {
    const char *ack_path = "sdmc:/atmosphere/vgc_eject_ack.flag";
    remove(ack_path);
    clearMountedState();
    vgcClose(&g_vgc_ctx);
    g_mounted = false;
    vgcSysmoduleKeepHardwareNeutral("Expulsion virtual solicitada");

    if (wait_for_ns_ack) {
        /* Esperar confirmacion real de cierre GameCard FS (ncm::InactivateContentStorage) o IsGameCardInserted->false (max 2000 ms) */
        bool got_ack = false;
        uint32_t waited_ms = 0;
        for (int i = 0; i < 80; i++) {
            svcSleepThread(25000000ULL); /* 25 ms */
            waited_ms += 25;
            if (fileExists(ack_path)) {
                got_ack = true;
                break;
            }
        }
        if (got_ack) {
            vgcLog("[SYSMODULE] Expulsion confirmada por ncm/ns (ACK en %u ms). Esperando estabilizacion qlaunch...", (unsigned)waited_ms);
            svcSleepThread(200000000ULL); /* 200 ms para InactivateContentMetaDatabase + refresco qlaunch */
        } else {
            vgcLog("[SYSMODULE][AVISO] Sin ACK de expulsion tras %u ms; aplicando espera de estabilizacion.", (unsigned)waited_ms);
            svcSleepThread(600000000ULL); /* 600 ms */
        }
        remove(ack_path);
    }
}

/* ---------------- Gestion automatica de mod CTGPDX para MK8D v3.0.3 (compatible con FastModManager) ---------------- */
#define MK8D_BASE_TITLE_ID 0x0100152000022000ULL
#define MK8D_V303_PROG_NCA "54e94baea54c082e3dfcc6f86dbc3e0a.nca"

typedef enum {
    MK8D_MOD_NOT_APPLICABLE = 0,
    MK8D_MOD_READY_CTGPDX   = 1,
    MK8D_MOD_READY_VANILLA  = 2,
    MK8D_MOD_MISSING_ABORT  = 3
} Mk8dModPrepResult;

static bool sysContainsAsciiCI(const char *haystack, const char *needle) {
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

static bool sysDirExists(const char *path) {
    if (!path || !path[0]) return false;
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static bool sysMkdirP(const char *path) {
    if (!path || !path[0]) return false;
    if (sysDirExists(path)) return true;

    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    const char *start = tmp;
    if (strncmp(tmp, "sdmc:/", 6) == 0) {
        start = tmp + 6;
    } else if (tmp[0] == '/') {
        start = tmp + 1;
    }

    for (char *p = (char *)start; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
    return sysDirExists(tmp);
}

static bool sysRenameDirSdmc(const char *src_sdmc, const char *dst_sdmc) {
    if (!src_sdmc || !dst_sdmc) return false;
    if (rename(src_sdmc, dst_sdmc) == 0) {
        return true;
    }

    FsFileSystem *sdmc = fsdevGetDeviceFileSystem("sdmc");
    if (sdmc != NULL) {
        const char *s = (strncmp(src_sdmc, "sdmc:", 5) == 0) ? (src_sdmc + 5) : src_sdmc;
        const char *d = (strncmp(dst_sdmc, "sdmc:", 5) == 0) ? (dst_sdmc + 5) : dst_sdmc;
        Result rc = fsFsRenameDirectory(sdmc, s, d);
        if (R_SUCCEEDED(rc)) {
            return true;
        }
        vgcLog("[SYSMODULE][CTGPDX][ERROR] fsFsRenameDirectory('%s' -> '%s') fallo rc=0x%08X", s, d, (unsigned)rc);
    }
    return false;
}

static bool sysIsProgramRunning(uint64_t tid) {
    if (!hosversionAtLeast(5, 0, 0) || R_FAILED(g_pmdmnt_init_rc)) {
        return false;
    }
    u64 pid = 0;
    Result rc = pmdmntGetProcessId(&pid, tid);
    return R_SUCCEEDED(rc) && pid != 0 && pid < 0x100000ULL;
}

static bool sysHasValidModPayload(const char *tid_dir) {
    if (!sysDirExists(tid_dir)) return false;
    char sub[512];
    snprintf(sub, sizeof(sub), "%s/romfs", tid_dir);
    if (sysDirExists(sub)) return true;
    snprintf(sub, sizeof(sub), "%s/exefs", tid_dir);
    if (sysDirExists(sub)) return true;
    return false;
}

/* Busca la carpeta del mod CTGPDX bajo sdmc:/mods/Mario Kart 8 Deluxe/ (prioriza "CTGPDX v1.1.1" o cualquier "*CTGPDX*") */
static bool sysFindCtgpdxModDir(char *out_dir, size_t out_dir_sz, char *out_name, size_t out_name_sz) {
    const char *exact_dir  = "sdmc:/mods/Mario Kart 8 Deluxe/CTGPDX v1.1.1";
    const char *exact_name = "CTGPDX v1.1.1";
    if (sysDirExists(exact_dir)) {
        snprintf(out_dir, out_dir_sz, "%s", exact_dir);
        if (out_name && out_name_sz > 0) snprintf(out_name, out_name_sz, "%s", exact_name);
        return true;
    }

    const char *game_mods = "sdmc:/mods/Mario Kart 8 Deluxe";
    DIR *d = opendir(game_mods);
    if (!d) return false;

    bool found = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!sysContainsAsciiCI(ent->d_name, "ctgpdx")) continue;
        char cand[512];
        snprintf(cand, sizeof(cand), "%s/%s", game_mods, ent->d_name);
        if (sysDirExists(cand)) {
            snprintf(out_dir, out_dir_sz, "%s", cand);
            if (out_name && out_name_sz > 0) snprintf(out_name, out_name_sz, "%s", ent->d_name);
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static void sysSyncFastModManagerState(const char *mod_dir, const char *mod_name, bool active) {
    if (!mod_dir || !mod_dir[0]) return;
    char man_path[560];
    snprintf(man_path, sizeof(man_path), "%s/.fmm_move_manifest.txt", mod_dir);

    if (active) {
        const char *man_body =
            "FMM_MANIFEST_V1\n"
            "PRESET=default\n"
            "BASE=/atmosphere\n"
            "TID=0100152000022000\n"
            "MOVE=contents/0100152000022000\n";
        char tmp_path[576];
        snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", man_path);
        writeBinaryFileAtomicWithRetry(tmp_path, man_path, man_body, strlen(man_body));
    } else {
        remove(man_path);
    }

    if (mod_name && mod_name[0]) {
        char cache_line[256];
        snprintf(cache_line, sizeof(cache_line), "default: %s = %s = %d\n",
                 mod_name, active ? "ACTIVE" : "INACTIVE", active ? 1 : 0);
        writeBinaryFileAtomicWithRetry(
            "sdmc:/mods/Mario Kart 8 Deluxe/mods_status_cache.tmp",
            "sdmc:/mods/Mario Kart 8 Deluxe/mods_status_cache.txt",
            cache_line, strlen(cache_line));
    }
}

static bool sysIsMk8dTitle(uint64_t title_id, const char *xci_path) {
    if ((title_id & ~0xFFFULL) == MK8D_BASE_TITLE_ID) return true;
    if (sysContainsAsciiCI(xci_path, "0100152000022000")) return true;
    return false;
}

/* Detecta si el XCI de MK8D corresponde especificamente a la version 3.0.3 (CNMT v1245184 / CTGPDX)
 * sin hardcodear 4.0.1 ni ninguna otra version futura. */
static bool sysIsMk8dVersion303(const char *xci_path) {
    if (!xci_path || !xci_path[0]) return false;

    /* 1. Deteccion rapida por nombre/etiqueta de version (0 I/O) */
    if (sysContainsAsciiCI(xci_path, "ctgpdx") ||
        sysContainsAsciiCI(xci_path, "v1245184") ||
        sysContainsAsciiCI(xci_path, "3.0.3")) {
        return true;
    }

    /* 2. Si el nombre contiene una etiqueta [v<numero>] distinta de 1245184 (ej. v1507328, v1572864, v0), no es 3.0.3 */
    const char *p = xci_path;
    while ((p = strchr(p, '[')) != NULL) {
        p++;
        if (*p == 'v' || *p == 'V') {
            p++;
            if (isdigit((unsigned char)*p)) {
                unsigned long ver = strtoul(p, NULL, 10);
                if (ver == 1245184UL) return true;
                return false;
            }
        }
    }

    /* 3. Respaldo binario por HFS0 (por si el archivo fue renombrado sin version ni CTGPDX):
     * buscar el Program NCA exacto del Update 3.0.3 dentro de la particion secure. */
    bool is_303 = false;
    if (vgcOpen(&g_vgc_ctx, xci_path) == VGC_OK) {
        if (g_vgc_ctx.has_secure_partition && g_vgc_ctx.secure_partition_idx >= 0) {
            const VgcPartitionInfo *sec = &g_vgc_ctx.partitions[g_vgc_ctx.secure_partition_idx];
            for (uint32_t i = 0; i < sec->num_files; i++) {
                if (sysContainsAsciiCI(sec->files[i].name, MK8D_V303_PROG_NCA)) {
                    is_303 = true;
                    break;
                }
            }
        }
        vgcClose(&g_vgc_ctx);
    }
    return is_303;
}

static void sysResetLaunchRequiredVersionGeneric(uint64_t title_id) {
    uint64_t base_tid = title_id & ~0xFFFULL;
    if (!vgcIpcIsValidAppTitleId(base_tid)) return;

    Result avm_rc = avmInitialize();
    if (R_FAILED(avm_rc)) {
        vgcLog("[SYSMODULE][AVM][WARN] avmInitialize fallo rc=0x%08X", (unsigned)avm_rc);
        return;
    }
    u32 prev_req = 0;
    Result get_rc = avmGetLaunchRequiredVersion(base_tid, &prev_req);
    if (R_SUCCEEDED(get_rc) && prev_req > 0) {
        u32 after_req = 0;
        Result push_rc = avmPushLaunchVersion(base_tid, 0);
        Result chk_rc  = avmGetLaunchRequiredVersion(base_tid, &after_req);
        vgcLog("[SYSMODULE][AVM] Reset required version tid=0x%016llX: prev=%u push_rc=0x%X after=%u(0x%X)",
               (unsigned long long)base_tid, (unsigned)prev_req, (unsigned)push_rc, (unsigned)after_req, (unsigned)chk_rc);
    }
    avmExit();
}

static void sysResetMk8dVersionAndCache(bool reset_required_version) {
    if (reset_required_version) {
        sysResetLaunchRequiredVersionGeneric(MK8D_BASE_TITLE_ID);
    }

    if (hosversionAtLeast(3, 0, 0) && R_SUCCEEDED(nsInitialize())) {
        Service appman;
        memset(&appman, 0, sizeof(appman));
        if (R_SUCCEEDED(nsGetApplicationManagerInterface(&appman))) {
            u64 tid = MK8D_BASE_TITLE_ID;
            Result inv_rc = serviceDispatchIn(&appman, 404, tid);
            serviceClose(&appman);
            vgcLog("[SYSMODULE][NS] InvalidateApplicationControlCache(MK8D) -> rc=0x%X", (unsigned)inv_rc);
        }
        nsExit();
    }
}

static Mk8dModPrepResult sysPrepareMk8dCtgpdxMod(const char *xci_path, uint64_t title_id, bool *out_toggled) {
    if (out_toggled) *out_toggled = false;
    if (!sysIsMk8dTitle(title_id, xci_path)) {
        return MK8D_MOD_NOT_APPLICABLE;
    }

    const char *active_tid_dir = "sdmc:/atmosphere/contents/0100152000022000";
    const bool is_303 = sysIsMk8dVersion303(xci_path);
    const bool active_exists = sysHasValidModPayload(active_tid_dir);

    char mod_dir[512] = "";
    char mod_name[128] = "CTGPDX v1.1.1";
    const bool has_mod_dir = sysFindCtgpdxModDir(mod_dir, sizeof(mod_dir), mod_name, sizeof(mod_name));
    char inactive_tid_dir[576] = "";
    bool inactive_exists = false;
    if (has_mod_dir) {
        snprintf(inactive_tid_dir, sizeof(inactive_tid_dir), "%s/contents/0100152000022000", mod_dir);
        inactive_exists = sysHasValidModPayload(inactive_tid_dir);
    }

    vgcLog("[SYSMODULE][CTGPDX] MK8D detectado: is_303=%d active=%d inactive=%d path='%s'",
           is_303 ? 1 : 0, active_exists ? 1 : 0, inactive_exists ? 1 : 0, xci_path ? xci_path : "");

    if (is_303) {
        if (active_exists) {
            if (has_mod_dir) sysSyncFastModManagerState(mod_dir, mod_name, true);
            vgcLog("[SYSMODULE][CTGPDX] Mod CTGPDX ya estaba activo en %s.", active_tid_dir);
            return MK8D_MOD_READY_CTGPDX;
        }

        if (inactive_exists) {
            if (sysIsProgramRunning(MK8D_BASE_TITLE_ID)) {
                vgcLog("[SYSMODULE][CTGPDX][WARN] MK8D esta abierto; cierre el juego antes de activar CTGPDX.");
                OsdNotification n;
                memset(&n, 0, sizeof(n));
                n.style       = OSD_STYLE_USB_ERROR;
                n.duration_ms = 5000;
                n.min_hold_ms = 2000;
                snprintf(n.title, sizeof(n.title), "Cierra Mario Kart 8 primero");
                snprintf(n.line1, sizeof(n.line1), "No se pudo activar CTGPDX con el juego abierto");
                vgcOsdEnqueue(&n);
                return MK8D_MOD_MISSING_ABORT;
            }

            sysMkdirP("sdmc:/atmosphere/contents");
            if (sysRenameDirSdmc(inactive_tid_dir, active_tid_dir)) {
                char empty_contents[560];
                snprintf(empty_contents, sizeof(empty_contents), "%s/contents", mod_dir);
                rmdir(empty_contents);
                sysSyncFastModManagerState(mod_dir, mod_name, true);
                if (out_toggled) *out_toggled = true;
                vgcLog("[SYSMODULE][CTGPDX][OK] Mod CTGPDX activado instantaneamente: '%s' -> '%s'",
                       inactive_tid_dir, active_tid_dir);
                return MK8D_MOD_READY_CTGPDX;
            } else {
                vgcLog("[SYSMODULE][CTGPDX][ERROR] Fallo al mover '%s' -> '%s'", inactive_tid_dir, active_tid_dir);
                OsdNotification n;
                memset(&n, 0, sizeof(n));
                n.style       = OSD_STYLE_USB_ERROR;
                n.duration_ms = 5500;
                n.min_hold_ms = 2000;
                snprintf(n.title, sizeof(n.title), "Error activando CTGPDX");
                snprintf(n.line1, sizeof(n.line1), "No se pudo mover la carpeta del mod en la SD");
                vgcOsdEnqueue(&n);
                return MK8D_MOD_MISSING_ABORT;
            }
        }

        /* Mod CTGPDX no instalado en ninguna de las dos rutas:
         * solo abortar si el nombre del archivo pide explicitamente CTGPDX;
         * si es un MK8D v3.0.3 vanilla sin el mod instalado, permitir montarlo normalmente. */
        if (!sysContainsAsciiCI(xci_path, "ctgpdx")) {
            vgcLog("[SYSMODULE][CTGPDX] MK8D 3.0.3 sin mod CTGPDX instalado -> montando en modo vanilla.");
            return MK8D_MOD_READY_VANILLA;
        }
        vgcLog("[SYSMODULE][CTGPDX][ERROR] Mod CTGPDX no encontrado en /mods/Mario Kart 8 Deluxe/ ni en /atmosphere/contents/0100152000022000.");
        OsdNotification n;
        memset(&n, 0, sizeof(n));
        n.style       = OSD_STYLE_USB_ERROR;
        n.duration_ms = 5500;
        n.min_hold_ms = 2200;
        snprintf(n.title, sizeof(n.title), "CTGPDX no instalado");
        snprintf(n.line1, sizeof(n.line1), "No se puede ejecutar CTGPDX");
        snprintf(n.line2, sizeof(n.line2), "Mod ausente en /mods y /atmosphere/contents");
        vgcOsdEnqueue(&n);
        return MK8D_MOD_MISSING_ABORT;
    }

    /* MK8D en otra version distinta a la 3.0.3 (4.0.1, futuras actualizaciones, 1.0.0, etc.) -> desactivar CTGPDX */
    if (active_exists) {
        if (sysIsProgramRunning(MK8D_BASE_TITLE_ID)) {
            vgcLog("[SYSMODULE][CTGPDX][WARN] MK8D esta abierto; no se puede desactivar CTGPDX aun.");
        } else {
            if (!has_mod_dir) {
                snprintf(mod_dir, sizeof(mod_dir), "sdmc:/mods/Mario Kart 8 Deluxe/CTGPDX v1.1.1");
                snprintf(mod_name, sizeof(mod_name), "CTGPDX v1.1.1");
                snprintf(inactive_tid_dir, sizeof(inactive_tid_dir), "%s/contents/0100152000022000", mod_dir);
            }
            char dst_contents[560];
            snprintf(dst_contents, sizeof(dst_contents), "%s/contents", mod_dir);
            sysMkdirP(dst_contents);

            if (!sysDirExists(inactive_tid_dir) && sysRenameDirSdmc(active_tid_dir, inactive_tid_dir)) {
                sysSyncFastModManagerState(mod_dir, mod_name, false);
                if (out_toggled) *out_toggled = true;
                vgcLog("[SYSMODULE][CTGPDX][OK] Mod CTGPDX desactivado automaticamente: '%s' -> '%s'",
                       active_tid_dir, inactive_tid_dir);
            } else {
                vgcLog("[SYSMODULE][CTGPDX][WARN] No se pudo mover '%s' -> '%s' (ya existe destino o error FS)",
                       active_tid_dir, inactive_tid_dir);
            }
        }
    }

    return MK8D_MOD_READY_VANILLA;
}

static void publishMountAndConfirm(const char *xci_path, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *title_name, bool from_usb) {
    /* 0. Si es Mario Kart 8 Deluxe, activar/desactivar mod CTGPDX automaticamente antes de publicar el montaje */
    bool ctgpdx_toggled = false;
    Mk8dModPrepResult mk8d_res = sysPrepareMk8dCtgpdxMod(xci_path, title_id, &ctgpdx_toggled);
    if (mk8d_res == MK8D_MOD_MISSING_ABORT) {
        writeStatusFile(0, 0, 0, 0, xci_path);
        return;
    }

    /* Asignar handle monotonico unico por montaje (0x56474301, 0x56474302, ...) para invalidar caches en ns/ncm/lr */
    uint32_t vhandle = g_next_vgc_handle++;
    if (g_next_vgc_handle > 0x5647FFFFu || g_next_vgc_handle < 0x56474301u) {
        g_next_vgc_handle = 0x56474301u;
    }

    vgcSysmoduleKeepHardwareNeutral("Publicando montaje virtual");

    if (!writeMountedState(vhandle, sec_offset, sec_size, title_id, xci_path)) {
        writeStatusFile(0, 0, 0, 0, xci_path);
        return;
    }
    g_mounted = true;

    /* Breve pausa (2 ciclos del watcher de 25 ms de fs.mitm) para detectar montaje y senalizar a ns */
    svcSleepThread(50000000ULL); /* 50 ms */

    /* Publicar confirmacion de estado (RAM + SD) ANTES de cualquier consulta IPC a avm/ns */
    writeStatusFile(1, sec_offset, sec_size, title_id, xci_path);

    const char *disp_name = (title_name && title_name[0]) ? title_name : xci_path;
    vgcLog("[SYSMODULE][EXITO] Cartucho virtual montado (%s) h=0x%08X off=0x%llX sz=%llu tid=0x%016llX '%s'",
           from_usb ? "USB" : "microSD", vhandle, (unsigned long long)sec_offset,
           (unsigned long long)sec_size, (unsigned long long)title_id, disp_name);

    if (mk8d_res == MK8D_MOD_READY_CTGPDX) {
        sysResetMk8dVersionAndCache(true);
    } else if (mk8d_res == MK8D_MOD_READY_VANILLA) {
        sysResetMk8dVersionAndCache(sysIsMk8dVersion303(xci_path));
    } else {
        /* Evitar avisos de "actualizacion requerida" al cambiar a un XCI de version menor en cualquier juego */
        sysResetLaunchRequiredVersionGeneric(title_id);
    }

    if (mk8d_res == MK8D_MOD_READY_CTGPDX) {
        vgcOsdEnqueueSimple(OSD_STYLE_SUCCESS,
                            ctgpdx_toggled ? "CTGPDX activado y montado" : "CTGPDX montado (v3.0.3)",
                            disp_name, 3000, 1400);
    } else if (mk8d_res == MK8D_MOD_READY_VANILLA && ctgpdx_toggled) {
        vgcOsdEnqueueSimple(OSD_STYLE_SUCCESS,
                            "MK8D montado (CTGPDX OFF)",
                            disp_name, 3000, 1400);
    } else {
        vgcOsdEnqueueSimple(OSD_STYLE_SUCCESS,
                            from_usb ? "Cartucho XCI USB montado" : "Cartucho XCI montado",
                            disp_name, 2400, 1200);
    }
}

static bool isVirtualCartCurrentlyMounted(void) {
    VgcIpcCtrlSeq cseq;
    memset(&cseq, 0, sizeof(cseq));
    if (vgcIpcReadSeqRam(&cseq)) {
        if (cseq.active_handle == 0) {
            if (g_mounted) {
                vgcLog("[SYSMODULE] Cartucho virtual ya expulsado por fs.mitm (handle=0) -> omitiendo expulsion redundante.");
                vgcClose(&g_vgc_ctx);
                g_mounted = false;
            }
            return false;
        }
        return true;
    }
    if (!fileExists("sdmc:/atmosphere/vgc_mounted.bin")) {
        if (g_mounted) {
            vgcClose(&g_vgc_ctx);
            g_mounted = false;
        }
        return false;
    }
    return true;
}

static void handleFastMountRequest(const char *xci_path, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *title_name) {
    vgcLog("[SYSMODULE] Recibida peticion FastMount para: %s (off=0x%llX sz=%llu)",
           xci_path, (unsigned long long)sec_offset, (unsigned long long)sec_size);

    if (isVirtualCartCurrentlyMounted()) {
        vgcLog("[SYSMODULE] Desmontando cartucho virtual previo (handshake limpio con ns/ncm)...");
        performCleanEjection(true);
    }

    bool from_usb = vgcIsUsbPath(xci_path);
    publishMountAndConfirm(xci_path, sec_offset, sec_size, title_id, title_name, from_usb);
}

static void handleMountRequest(const char *xci_path) {
    vgcLog("[SYSMODULE] Recibida peticion de montaje para: %s", xci_path);

    if (isVirtualCartCurrentlyMounted()) {
        vgcLog("[SYSMODULE] Desmontando cartucho virtual previo (handshake limpio con ns/ncm)...");
        performCleanEjection(true);
    }

    VgcResult res = vgcOpen(&g_vgc_ctx, xci_path);
    if (res != VGC_OK) {
        vgcLog("[SYSMODULE][ERROR] Fallo al abrir XCI: %d", res);
        writeStatusFile(0, 0, 0, 0, xci_path);
        return;
    }

    uint64_t sec_offset = 0;
    uint64_t sec_size = 0;
    res = vgcGetPartitionInfo(&g_vgc_ctx, VGC_PARTITION_SECURE, &sec_offset, &sec_size);
    if (res != VGC_OK) {
        vgcLog("[SYSMODULE][ERROR] Particion secure no encontrada en el XCI: %d", res);
        vgcClose(&g_vgc_ctx);
        writeStatusFile(0, 0, 0, 0, xci_path);
        return;
    }

    VgcGameMetadata meta;
    vgcExtractMetadata(&g_vgc_ctx, &meta);
    bool from_usb = g_vgc_ctx.is_usb;

    /* Cerrar handle local antes de publicar montaje (fs.mitm realiza todo el streaming SD/USB) */
    vgcClose(&g_vgc_ctx);

    publishMountAndConfirm(xci_path, sec_offset, sec_size, meta.title_id, meta.title_name, from_usb);
}

static void handleUnmountRequest(void) {
    vgcLog("[SYSMODULE] Recibida peticion de desmontaje.");
    if (isVirtualCartCurrentlyMounted()) {
        performCleanEjection(true);
        writeStatusFile(2, 0, 0, 0, "");
        vgcLog("[SYSMODULE] Cartucho virtual desmontado.");
        vgcOsdEnqueueSimple(OSD_STYLE_INFO, "Cartucho XCI expulsado", "Ranura virtual vac\xC3\xAD" "a", 2400, 1200);
    } else {
        writeStatusFile(2, 0, 0, 0, "");
    }
}

static void dispatchCommandPacket(const VgcFastCommandPacket *pkt, size_t read_bytes) {
    if (!pkt || read_bytes < sizeof(VgcCommandPacket) || pkt->magic != VGC_IPC_COMMAND_MAGIC) return;
    VgcFastCommandPacket copy = *pkt;
    copy.target_path[sizeof(copy.target_path) - 1] = '\0';
    copy.title_name[sizeof(copy.title_name) - 1]   = '\0';
    if (copy.command == VGC_IPC_CMD_FAST_MOUNT && read_bytes == sizeof(VgcFastCommandPacket) &&
        copy.secure_offset >= 0x200 && copy.secure_size >= 0x10) {
        handleFastMountRequest(copy.target_path, copy.secure_offset, copy.secure_size, copy.title_id, copy.title_name);
    } else if (copy.command == VGC_IPC_CMD_MOUNT || copy.command == VGC_IPC_CMD_FAST_MOUNT) {
        handleMountRequest(copy.target_path);
    } else if (copy.command == VGC_IPC_CMD_UNMOUNT) {
        handleUnmountRequest();
    } else if (copy.command == VGC_IPC_CMD_PING) {
        vgcLog("[SYSMODULE] Ping recibido. SYSMODULO XCI LOADER OK y respondiendo.");
    }
}

static void pollCommandFile(void) {
    g_cmd_poll_divider++;

    /* 1. Via rapida en RAM (@VgcCtrl:/seq.bin + /cmd.bin -> 0 E/S microSD en reposo) */
    VgcIpcCtrlSeq cseq;
    memset(&cseq, 0, sizeof(cseq));
    if (vgcIpcReadSeqRam(&cseq)) {
        g_ctrl_ram_avail      = true;
        g_ctrl_cached_usb_seq = cseq.usb_notify_seq;
        if (g_mounted && cseq.active_handle == 0) {
            vgcLog("[SYSMODULE] Sincronizando estado: cartucho virtual expulsado externamente por fs.mitm (handle=0).");
            vgcClose(&g_vgc_ctx);
            g_mounted = false;
        }
        if (cseq.cmd_seq != g_ctrl_last_cmd_seq) {
            g_ctrl_last_cmd_seq = cseq.cmd_seq;
            VgcFastCommandPacket pkt;
            memset(&pkt, 0, sizeof(pkt));
            size_t read_bytes = 0;
            if (vgcIpcPollCommandRam(&pkt, sizeof(pkt), &read_bytes) && read_bytes >= sizeof(VgcCommandPacket)) {
                g_cmd_burst_ticks = 120u;
                dispatchCommandPacket(&pkt, read_bytes);
                return;
            }
        }
    }

    /* 2. Compatibilidad con clientes externos que escriben sdmc:/atmosphere/vgc_cmd.bin (CardsNX/HomeNX):
     * Si el canal RAM esta activo y estamos en reposo, reducir el sondeo SD a ~1 Hz (cada 10 ciclos de 100 ms). */
    if (g_cmd_burst_ticks == 0) {
        uint32_t sd_div = g_ctrl_ram_avail ? 10u : 2u;
        if ((g_cmd_poll_divider % sd_div) != 0u) {
            return;
        }
    }

    const char *cmd_path = "sdmc:/atmosphere/vgc_cmd.bin";
    FILE *f = fopen(cmd_path, "rb");
    if (!f) return;

    g_cmd_burst_ticks = 120u; /* 3 s de respuesta rapida tras recibir un comando */

    VgcFastCommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    size_t read_bytes = fread(&pkt, 1, sizeof(pkt), f);
    fclose(f);
    remove(cmd_path);

    dispatchCommandPacket(&pkt, read_bytes);
}

static bool isQlaunchRunning(u64 *out_pid) {
    /* Guardia de seguridad: nunca invocar pmdmntGetProcessId si hosversion < 5.0.0 */
    if (!hosversionAtLeast(5, 0, 0) || R_FAILED(g_pmdmnt_init_rc)) {
        return false;
    }
    u64 pid = 0;
    /* Program ID 0x0100000000001000 = qlaunch (Home Menu) */
    Result rc = pmdmntGetProcessId(&pid, 0x0100000000001000ULL);
    if (out_pid) *out_pid = pid;
    /* Un ProcessId real en Horizon OS es un entero pequeno (no un ProgramId de 64 bits) */
    return R_SUCCEEDED(rc) && pid != 0 && pid < 0x100000ULL;
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    /* Esperar brevemente a que sdmc este completamente disponible en el arranque */
    for (int i = 0; i < 20; i++) {
        FILE *tf = fopen("sdmc:/boot.dat", "rb");
        if (tf) {
            fclose(tf);
            break;
        }
        fsdevMountSdmc();
        svcSleepThread(100000000ULL); /* 100 ms */
    }

    /* 1. Inicializar el archivo unico de log desde el arranque del sistema */
    u32 hos_ver = hosversionGet();
    vgcInitBootLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[BOOT][SYSMODULE] Iniciando sysmodulo XCI Loader (TID 4200000000000562, Heap=896KB, HOS=%u.%u.%u, setsys_rc=0x%08X, pmdmnt_rc=0x%08X)...",
           HOSVER_MAJOR(hos_ver), HOSVER_MINOR(hos_ver), HOSVER_MICRO(hos_ver), g_setsys_fw_rc, g_pmdmnt_init_rc);

    /* 2. Asegurar estado neutro en hardware al arrancar la consola */
    vgcSysmoduleInitNeutralState();

    /* 3. Limpiar cualquier estado residual de la sesion anterior (RAM y SD) y escribir flag de boot OK */
    vgcIpcCtrlDelete("/mounted.bin");
    vgcIpcCtrlDelete("/cmd.bin");
    vgcIpcCtrlDelete("/status.bin");
    remove("sdmc:/atmosphere/vgc_mounted.bin");
    remove("sdmc:/atmosphere/vgc_mounted.tmp");
    remove("sdmc:/atmosphere/vgc_cmd.bin");
    remove("sdmc:/atmosphere/vgc_cmd.tmp");
    remove("sdmc:/atmosphere/vgc_status.bin");
    remove("sdmc:/atmosphere/vgc_status.tmp");
    remove("sdmc:/atmosphere/vgc_eject_ack.flag");
    remove(VGC_USB_NOTIFY_PATH);
    remove("sdmc:/atmosphere/vgc_usb_notify.tmp");
    osdUltrahandCleanupTempFiles();
    memset(g_usb_tracked, 0, sizeof(g_usb_tracked));
    memset(&g_usb_pending_disc, 0, sizeof(g_usb_pending_disc));
    g_usb_last_seq = 0;
    vgcStartPscMonitor();
    writeBootOkFlag();

    vgcLog("[BOOT][OK] SYSMODULO XCI LOADER OK - Servicio cargado correctamente al arranque.");
    vgcLog("[BOOT][OSD] Esperando a que el Menu Home (qlaunch) este activo para mostrar confirmacion visual...");

    bool osd_shown = false;
    bool qlaunch_logged = false;
    uint32_t qlaunch_ready_ms = 0;
    int osd_attempts = 0;

    while (1) {
        pollAllEvents();

        if (!osd_shown) {
            u64 qlaunch_pid = 0;
            if (isQlaunchRunning(&qlaunch_pid)) {
                if (!qlaunch_logged) {
                    qlaunch_logged = true;
                    vgcLog("[BOOT][OSD] Menu Home (qlaunch) detectado activo (PID=%llu). Esperando 3.5s para mostrar notificacion...", (unsigned long long)qlaunch_pid);
                }
                qlaunch_ready_ms += 25;
                /* Esperar 3.5 s tras qlaunch (y hasta 6.5 s si Ultrahand esta configurado en boot2
                 * pero su proceso aun no aparece) para notificar limpiamente tras "Ultrahand is started". */
                bool wait_uh = (qlaunch_ready_ms < 6500) && osdIsUltrahandInstalledOnBoot() &&
                               !osdIsUltrahandProcessRunning(NULL, NULL);
                if (qlaunch_ready_ms >= 3500 && !wait_uh) {
                    osd_attempts++;
                    vgcLog("[BOOT][OSD] Mostrando notificacion de arranque (intento %d): 'SYSMODULO XCI LOADER OK'", osd_attempts);
                    OsdNotification boot_n;
                    memset(&boot_n, 0, sizeof(boot_n));
                    boot_n.style       = OSD_STYLE_SUCCESS;
                    boot_n.duration_ms = 4500;
                    boot_n.min_hold_ms = 2500;
                    snprintf(boot_n.title, sizeof(boot_n.title), "SYSMODULO XCI LOADER OK");
                    snprintf(boot_n.line1, sizeof(boot_n.line1), "StratosNX CFW - Virtual GameCard y USB listos");
                    if (osdShowNotification(&boot_n, pollAllEvents, vgcOsdHasPending)) {
                        osd_shown = true;
                        vgcLog("[BOOT][OSD][EXITO] Notificacion 'SYSMODULO XCI LOADER OK' enviada al usuario.");
                    } else if (osd_attempts >= 5) {
                        osd_shown = true;
                        vgcLog("[BOOT][OSD][AVISO] Se agotaron los reintentos de notificacion; el sysmodule continua activo en background.");
                    } else {
                        qlaunch_ready_ms = 2500; /* Reintentar en 1 segundo */
                    }
                }
            }
        } else {
            /* Despachar cola FIFO de notificaciones nativas (USB conectado/error/desconectado y montaje XCI) */
            OsdNotification next_n;
            if (vgcOsdDequeue(&next_n)) {
                if (vgcOsdIsUsbStyle(next_n.style) && !vgcIsConsoleFullAwake()) {
                    osdUltrahandCleanupUsbPending();
                } else if (!osdShowNotification(&next_n, pollAllEvents, vgcOsdHasPending)) {
                    /* Breve reintento unico si el display estaba en transicion (ej. cambio dock/portatil) */
                    svcSleepThread(300000000ULL);
                    if (!vgcOsdIsUsbStyle(next_n.style) || vgcIsConsoleFullAwake()) {
                        osdShowNotification(&next_n, pollAllEvents, vgcOsdHasPending);
                    }
                }
            }

            /* Iniciar envio de logs en tiempo real por Wi-Fi tras arrancar qlaunch y cerrar la capa OSD */
            vgcNetLogPoll();
        }

        if (g_cmd_burst_ticks > 0) {
            g_cmd_burst_ticks--;
            svcSleepThread(25000000ULL); /* 25 ms en rafaga activa */
        } else if (!osd_shown || vgcOsdHasPending() || g_usb_pending_disc.pending) {
            svcSleepThread(25000000ULL); /* 25 ms durante arranque OSD o toast pendiente */
        } else {
            svcSleepThread(100000000ULL); /* 100 ms en reposo -> vgc_cmd cada 200 ms (5 Hz), USB en RAM (0 SD) */
        }
    }

    vgcCloseLogging();
    return 0;
}
