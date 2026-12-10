#include "vgc_debug.h"
#include "vgc_config.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#if defined(__SWITCH__)
#include <switch.h>
#else
static uint64_t getHostTick(void) {
    return (uint64_t)clock();
}
#endif

static char g_log_path[512] = VGC_UNIFIED_LOG_PATH;
static StratosNxConfig g_cfg = { 0 };
static bool g_is_sysmodule_comp = false;

static void ensureConfigLoaded(void) {
    if (!g_cfg.loaded) {
        stratosnxConfigLoad(&g_cfg);
    }
}

uint8_t vgcGetLogLevel(void) {
    ensureConfigLoaded();
    return g_cfg.log_level;
}

bool vgcIsNetlogEnabled(void) {
    ensureConfigLoaded();
    return g_cfg.netlog_enabled;
}

void vgcGetNetlogTarget(char *out_host, size_t host_sz, uint16_t *out_port) {
    ensureConfigLoaded();
    if (out_host && host_sz > 0) {
        strncpy(out_host, g_cfg.netlog_host, host_sz - 1);
        out_host[host_sz - 1] = '\0';
    }
    if (out_port) {
        *out_port = g_cfg.netlog_port;
    }
}

static bool shouldEmitLog(const char *fmt) {
    ensureConfigLoaded();
    if (g_cfg.log_level == 0) {
        return false;
    }
    if (g_is_sysmodule_comp ? !g_cfg.log_sysmodule : !g_cfg.log_app) {
        return false;
    }
    if (g_cfg.log_level >= 2) {
        return true;
    }
    /* log_level == 1: solo errores criticos */
    return stratosnxIsCriticalLogFmt(fmt);
}

static void setOverridePath(const char *override_path) {
    if (override_path && override_path[0] != '\0') {
        size_t i = 0;
        while (i + 1 < sizeof(g_log_path) && override_path[i] != '\0') {
            g_log_path[i] = override_path[i];
            i++;
        }
        g_log_path[i] = '\0';
    }
}

static FILE *openUnifiedLogFile(const char *mode) {
    mkdir("sdmc:/atmosphere", 0777);
    mkdir("sdmc:/atmosphere/logs", 0777);

    /* Reintentar hasta 20 veces (100 ms max) para evitar contencion con VgcLog() de fs.mitm */
    /* y mantener absolutamente todas las trazas en un unico sdmc:/atmosphere/logs/vgc_debug.log */
    for (int attempt = 0; attempt < 20; attempt++) {
        FILE *f = fopen(g_log_path, mode);
        if (f) {
            return f;
        }
#if defined(__SWITCH__)
        svcSleepThread(5000000ULL); /* 5 ms */
#endif
    }

#if !defined(__SWITCH__)
    FILE *f = fopen("atmosphere/logs/vgc_debug.log", mode);
    if (!f) {
        f = fopen("vgc_debug.log", mode);
    }
    return f;
#else
    return NULL;
#endif
}

void vgcInitBootLogging(const char *override_path) {
    setOverridePath(override_path);
    g_is_sysmodule_comp = true;
    stratosnxConfigLoad(&g_cfg);

    /* En log_level=0 (apagado) o log_level=1 (solo errores criticos) no creamos ni tocamos vgc_debug.log al arrancar */
    if (g_cfg.log_level < 2 || !g_cfg.log_sysmodule) {
        return;
    }

    /* En modo diagnostico completo (log_level=2) iniciamos el archivo unico limpio para la sesion */
    FILE *f = openUnifiedLogFile("w");
    if (!f) {
        f = openUnifiedLogFile("a");
    }
    if (f) {
        uint64_t tick = 0;
#if defined(__SWITCH__)
        tick = armGetSystemTick();
#else
        tick = getHostTick();
#endif
        fprintf(f, "========================================================================\n");
        fprintf(f, "STRATOSNX CFW - ARCHIVO UNICO DE LOG XCI LOADER (VGC)\n");
        fprintf(f, "Ruta: %s | Boot Tick: %llu | log_level=%u | netlog=%u\n",
                g_log_path, (unsigned long long)tick, (unsigned)g_cfg.log_level, g_cfg.netlog_enabled ? 1U : 0U);
        fprintf(f, "Modo: Diagnostico completo (sdmc:/stratosnx.ini)\n");
        fprintf(f, "========================================================================\n");
        fflush(f);
        fclose(f);
    }
}

void vgcInitLogging(const char *override_path) {
    setOverridePath(override_path);
    g_is_sysmodule_comp = false;
    stratosnxConfigLoad(&g_cfg);

    /* En log_level < 2 no abrir ni crear vgc_debug.log hasta que ocurra un error critico */
    if (g_cfg.log_level < 2 || !g_cfg.log_app) {
        return;
    }

    FILE *f = openUnifiedLogFile("a");
    if (f) {
        fflush(f);
        fclose(f);
    }
}

#define VGC_MAX_LOG_BYTES (2ULL * 1024ULL * 1024ULL)

static void rotateLogIfNeeded(void) {
    struct stat st;
    if (stat(g_log_path, &st) == 0 && (uint64_t)st.st_size >= VGC_MAX_LOG_BYTES) {
        char backup_path[540];
        snprintf(backup_path, sizeof(backup_path), "%s.1", g_log_path);
        remove(backup_path);
        rename(g_log_path, backup_path);
    }
}

void vgcLog(const char *fmt, ...) {
    if (!shouldEmitLog(fmt)) {
        return;
    }

    rotateLogIfNeeded();
    FILE *f = openUnifiedLogFile("a");
    if (!f) return;

    uint64_t tick = 0;
#if defined(__SWITCH__)
    tick = armGetSystemTick();
#else
    tick = getHostTick();
#endif

    va_list args;
    va_start(args, fmt);
    fprintf(f, "[VGC-LOG][%llu] ", (unsigned long long)tick);
    vfprintf(f, fmt, args);
    fprintf(f, "\n");
    va_end(args);
    fflush(f);
    fclose(f);
}

void vgcCloseLogging(void) {
    vgcLog("[LOG] Cerrando sesion de componente en log unificado.");
}
