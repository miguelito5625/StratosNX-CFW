#include "vgc_debug.h"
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

    /* En el arranque del sistema iniciamos el archivo único de log limpio para la sesión de encendido actual */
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
        fprintf(f, "STARDUST CFW PACK - ARCHIVO UNICO DE LOG XCI LOADER (VGC)\n");
        fprintf(f, "Ruta: %s | Boot Tick: %llu\n", g_log_path, (unsigned long long)tick);
        fprintf(f, "Modo: Escritura inmediata sin buffer (Direct Flush) desde el arranque\n");
        fprintf(f, "========================================================================\n");
        fflush(f);
        fclose(f);
    }
}

void vgcInitLogging(const char *override_path) {
    setOverridePath(override_path);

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
