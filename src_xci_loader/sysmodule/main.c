#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "../common/vgc_core.h"
#include "../common/vgc_debug.h"
#include "osd_banner.h"
#include "net_logger.h"

/* 896 KB de heap interno (ahorra 1.6 MB en System Pool para FW 23.0.1, suficiente para nvdrv:s + OSD 480x64) */
#define INNER_HEAP_SIZE 0xE0000
size_t nx_inner_heap_size = INNER_HEAP_SIZE;
char   nx_inner_heap[INNER_HEAP_SIZE];

/* Configuración de libnx para renderizado OSD ligero desde sysmodule */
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

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;                 /* 'VGCM' (0x5647434D) */
    uint32_t virtual_handle;        /* 0x56474301 */
    uint64_t secure_offset;         /* Offset absoluto en bytes */
    uint64_t secure_size;           /* Tamaño en bytes */
    uint64_t title_id;              /* Title ID / Program ID */
    char     xci_path[512];         /* Ruta al archivo XCI */
} VgcMountedState;

typedef struct {
    uint32_t magic;                 /* 'VGCC' (0x56474343) */
    uint32_t command;               /* 1 = Mount, 2 = Unmount, 3 = Ping, 4 = FastMount (offsets pre-parseados) */
    char     target_path[512];      /* Ruta objetivo para comando Mount */
} VgcCommandPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCC' (0x56474343) */
    uint32_t command;               /* 4 = FastMount */
    char     target_path[512];      /* Ruta objetivo */
    uint64_t secure_offset;         /* Offset absoluto particion secure */
    uint64_t secure_size;           /* Tamano particion secure */
    uint64_t title_id;              /* Title ID / Package ID */
    char     title_name[128];       /* Nombre corto para banner OSD */
} VgcFastCommandPacket;

typedef struct {
    uint32_t magic;                 /* 'VGCS' (0x56474353) */
    uint32_t status;                /* 1 = Mounted, 2 = Unmounted, 0 = Error */
    uint64_t secure_offset;
    uint64_t secure_size;
    uint64_t title_id;
    char     xci_path[512];
} VgcStatusPacket;
#pragma pack(pop)

static VgcContext g_vgc_ctx;
static bool g_mounted = false;
static uint32_t g_next_vgc_handle = 0x56474301u;

static void pollCommandFile(void);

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
    for (int attempt = 0; attempt < 12; attempt++) {
        FILE *f = fopen(tmp_path, "wb");
        if (f) {
            size_t wr = fwrite(data, 1, size, f);
            fflush(f);
            fclose(f);
            if (wr == size) {
                remove(dst_path);
                if (rename(tmp_path, dst_path) == 0) {
                    return true;
                }
            }
            remove(tmp_path);
        }
        svcSleepThread(25000000ULL); /* 25 ms */
    }
    /* Ultimo respaldo directo si rename fallo por bloqueo persistente */
    for (int attempt = 0; attempt < 4; attempt++) {
        FILE *f = fopen(dst_path, "wb");
        if (f) {
            size_t wr = fwrite(data, 1, size, f);
            fflush(f);
            fclose(f);
            if (wr == size) {
                return true;
            }
        }
        svcSleepThread(25000000ULL);
    }
    return false;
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
    pkt.magic = 0x56474353;
    pkt.status = status;
    pkt.secure_offset = sec_offset;
    pkt.secure_size = sec_size;
    pkt.title_id = title_id;
    if (xci_path) {
        strncpy(pkt.xci_path, xci_path, sizeof(pkt.xci_path) - 1);
    }
    if (!writeBinaryFileAtomicWithRetry("sdmc:/atmosphere/vgc_status.tmp", "sdmc:/atmosphere/vgc_status.bin", &pkt, sizeof(pkt))) {
        vgcLog("[SYSMODULE][WARN] No se pudo escribir vgc_status.bin tras 12 reintentos (status=%u).", (unsigned)status);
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
    st.magic = 0x5647434D;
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

    /* Escritura atomica con reintentos para evitar carreras con el hilo watcher de fs.mitm */
    if (!writeBinaryFileAtomicWithRetry("sdmc:/atmosphere/vgc_mounted.tmp", "sdmc:/atmosphere/vgc_mounted.bin", &st, sizeof(st))) {
        vgcLog("[SYSMODULE][ERROR] No se pudo escribir vgc_mounted.bin tras 12 reintentos.");
        return false;
    }
    return true;
}

static void clearMountedState(void) {
    removeFileWithRetry("sdmc:/atmosphere/vgc_mounted.bin");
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

static void publishMountAndConfirm(const char *xci_path, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *title_name, bool from_usb) {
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

    /* Breve pausa (2 ciclos del watcher de 25 ms de fs.mitm) para detectar vgc_mounted.bin y senalizar a ns */
    svcSleepThread(50000000ULL); /* 50 ms */

    writeStatusFile(1, sec_offset, sec_size, title_id, xci_path);

    const char *disp_name = (title_name && title_name[0]) ? title_name : xci_path;
    vgcLog("[SYSMODULE][EXITO] Cartucho virtual montado (%s) h=0x%08X off=0x%llX sz=%llu tid=0x%016llX '%s'",
           from_usb ? "USB" : "microSD", vhandle, (unsigned long long)sec_offset,
           (unsigned long long)sec_size, (unsigned long long)title_id, disp_name);

    osdShowBannerToast(from_usb ? "CARTUCHO XCI USB MONTADO" : "CARTUCHO XCI MONTADO OK", disp_name, 2200, NULL);
}

static void handleFastMountRequest(const char *xci_path, uint64_t sec_offset, uint64_t sec_size, uint64_t title_id, const char *title_name) {
    vgcLog("[SYSMODULE] Recibida peticion FastMount para: %s (off=0x%llX sz=%llu)",
           xci_path, (unsigned long long)sec_offset, (unsigned long long)sec_size);

    if (g_mounted || fileExists("sdmc:/atmosphere/vgc_mounted.bin")) {
        vgcLog("[SYSMODULE] Desmontando cartucho virtual previo (handshake limpio con ns/ncm)...");
        performCleanEjection(true);
    }

    bool from_usb = vgcIsUsbPath(xci_path);
    publishMountAndConfirm(xci_path, sec_offset, sec_size, title_id, title_name, from_usb);
}

static void handleMountRequest(const char *xci_path) {
    vgcLog("[SYSMODULE] Recibida peticion de montaje para: %s", xci_path);

    if (g_mounted || fileExists("sdmc:/atmosphere/vgc_mounted.bin")) {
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
    if (g_mounted || fileExists("sdmc:/atmosphere/vgc_mounted.bin")) {
        performCleanEjection(true);
        writeStatusFile(2, 0, 0, 0, "");
        vgcLog("[SYSMODULE] Cartucho virtual desmontado.");
        osdShowBannerToast("CARTUCHO XCI EXPULSADO", "RANURA VIRTUAL VACIA", 2500, NULL);
    } else {
        writeStatusFile(2, 0, 0, 0, "");
    }
}

static void pollCommandFile(void) {
    const char *cmd_path = "sdmc:/atmosphere/vgc_cmd.bin";
    FILE *f = fopen(cmd_path, "rb");
    if (!f) return;

    VgcFastCommandPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    size_t read_bytes = fread(&pkt, 1, sizeof(pkt), f);
    fclose(f);
    remove(cmd_path);

    if (read_bytes >= sizeof(VgcCommandPacket) && pkt.magic == 0x56474343) {
        pkt.target_path[sizeof(pkt.target_path) - 1] = '\0';
        pkt.title_name[sizeof(pkt.title_name) - 1]   = '\0';
        if (pkt.command == 4 && read_bytes == sizeof(VgcFastCommandPacket) &&
            pkt.secure_offset >= 0x200 && pkt.secure_size >= 0x10) {
            handleFastMountRequest(pkt.target_path, pkt.secure_offset, pkt.secure_size, pkt.title_id, pkt.title_name);
        } else if (pkt.command == 1 || pkt.command == 4) {
            handleMountRequest(pkt.target_path);
        } else if (pkt.command == 2) {
            handleUnmountRequest();
        } else if (pkt.command == 3) {
            vgcLog("[SYSMODULE] Ping recibido. SYSMODULO XCI LOADER OK y respondiendo.");
        }
    }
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
    /* Un ProcessId real en Horizon OS es un entero pequeño (no un ProgramId de 64 bits) */
    return R_SUCCEEDED(rc) && pid != 0 && pid < 0x100000ULL;
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    /* Esperar brevemente a que sdmc esté completamente disponible en el arranque */
    for (int i = 0; i < 20; i++) {
        FILE *tf = fopen("sdmc:/boot.dat", "rb");
        if (tf) {
            fclose(tf);
            break;
        }
        fsdevMountSdmc();
        svcSleepThread(100000000ULL); /* 100 ms */
    }

    /* 1. Inicializar el archivo único de log desde el arranque del sistema */
    u32 hos_ver = hosversionGet();
    vgcInitBootLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[BOOT][SYSMODULE] Iniciando sysmodulo XCI Loader (TID 4200000000000562, Heap=896KB, HOS=%u.%u.%u, setsys_rc=0x%08X, pmdmnt_rc=0x%08X)...",
           HOSVER_MAJOR(hos_ver), HOSVER_MINOR(hos_ver), HOSVER_MICRO(hos_ver), g_setsys_fw_rc, g_pmdmnt_init_rc);

    /* 2. Asegurar estado neutro en hardware al arrancar la consola */
    vgcSysmoduleInitNeutralState();

    /* 3. Limpiar cualquier estado residual de la sesión anterior y escribir flag de boot OK */
    remove("sdmc:/atmosphere/vgc_mounted.bin");
    remove("sdmc:/atmosphere/vgc_mounted.tmp");
    remove("sdmc:/atmosphere/vgc_cmd.bin");
    remove("sdmc:/atmosphere/vgc_cmd.tmp");
    remove("sdmc:/atmosphere/vgc_status.bin");
    remove("sdmc:/atmosphere/vgc_status.tmp");
    remove("sdmc:/atmosphere/vgc_eject_ack.flag");
    writeBootOkFlag();

    vgcLog("[BOOT][OK] SYSMODULO XCI LOADER OK - Servicio cargado correctamente al arranque.");
    vgcLog("[BOOT][OSD] Esperando a que el Menu Home (qlaunch) este activo para mostrar confirmacion visual...");

    bool osd_shown = false;
    bool qlaunch_logged = false;
    uint32_t qlaunch_ready_ms = 0;
    int osd_attempts = 0;

    while (1) {
        pollCommandFile();

        if (!osd_shown) {
            u64 qlaunch_pid = 0;
            if (isQlaunchRunning(&qlaunch_pid)) {
                if (!qlaunch_logged) {
                    qlaunch_logged = true;
                    vgcLog("[BOOT][OSD] Menu Home (qlaunch) detectado activo (PID=%llu). Esperando 3s para mostrar banner...", (unsigned long long)qlaunch_pid);
                }
                qlaunch_ready_ms += 25;
                /* Esperar 3 segundos tras el arranque de qlaunch para que el usuario ya vea la pantalla de bloqueo / Menu Home */
                if (qlaunch_ready_ms >= 3000) {
                    osd_attempts++;
                    vgcLog("[BOOT][OSD] Mostrando banner en pantalla (intento %d): 'SYSMODULO XCI LOADER OK'", osd_attempts);
                    if (osdShowBannerToast("SYSMODULO XCI LOADER OK", "STARDUST CFW - VIRTUAL GAMECARD LISTO", 7000, pollCommandFile)) {
                        osd_shown = true;
                        vgcLog("[BOOT][OSD][EXITO] El usuario visualizo el mensaje 'SYSMODULO XCI LOADER OK' en pantalla.");
                    } else if (osd_attempts >= 5) {
                        osd_shown = true;
                        vgcLog("[BOOT][OSD][AVISO] Se agotaron los reintentos de capa OSD; el sysmodule continua activo en background.");
                    } else {
                        qlaunch_ready_ms = 2000; /* Reintentar en 1 segundo */
                    }
                }
            }
        }

        if (osd_shown) {
            /* Iniciar envio de logs en tiempo real por Wi-Fi solo tras arrancar qlaunch y cerrar la capa OSD */
            vgcNetLogPoll();
        }

        svcSleepThread(25000000ULL); /* 25 ms */
    }

    vgcCloseLogging();
    return 0;
}
