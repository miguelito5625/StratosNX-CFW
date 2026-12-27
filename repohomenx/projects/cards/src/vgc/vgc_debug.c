#include "vgc_debug.h"
#include <ctype.h>
#include <stdbool.h>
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
static bool g_ini_loaded = false;
static int  g_log_level  = 1; /* 0 = off, 1 = errores/montajes criticos, 2 = completo */
static bool g_log_app    = true;

static void trimIniStr(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static bool strEqCI(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool parseIniBoolVal(const char *v, bool fallback) {
    if (!v || !v[0]) return fallback;
    if (strcmp(v, "1") == 0 || strEqCI(v, "true") || strEqCI(v, "on") || strEqCI(v, "yes")) return true;
    if (strcmp(v, "0") == 0 || strEqCI(v, "false") || strEqCI(v, "off") || strEqCI(v, "no")) return false;
    return fallback;
}

static void ensureIniLoaded(void) {
    if (g_ini_loaded) return;
    g_ini_loaded = true;
    g_log_level  = 1;
    g_log_app    = true;

#if defined(__SWITCH__)
    FILE *f = fopen("sdmc:/stratosnx.ini", "r");
#else
    FILE *f = fopen("stratosnx.ini", "r");
#endif
    if (!f) return;

    char section[32] = {0};
    char line[256];
    bool first_line = true;
    while (fgets(line, sizeof(line), f)) {
        char *cur = line;
        if (first_line) {
            first_line = false;
            if ((unsigned char)cur[0] == 0xEF && (unsigned char)cur[1] == 0xBB && (unsigned char)cur[2] == 0xBF) {
                cur += 3;
            }
        }
        trimIniStr(cur);
        if (cur[0] == '\0' || cur[0] == ';' || cur[0] == '#') continue;
        if (cur[0] == '[') {
            char *rb = strchr(cur, ']');
            if (rb) {
                *rb = '\0';
                strncpy(section, cur + 1, sizeof(section) - 1);
                section[sizeof(section) - 1] = '\0';
                trimIniStr(section);
            }
            continue;
        }
        char *eq = strchr(cur, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = cur;
        char *val = eq + 1;
        char *c1 = strchr(val, ';');
        if (c1) *c1 = '\0';
        char *c2 = strchr(val, '#');
        if (c2) *c2 = '\0';
        trimIniStr(key);
        trimIniStr(val);

        if (section[0] == '\0' || strEqCI(section, "logs")) {
            if (strEqCI(key, "log_level")) {
                if (val[0] == '0') g_log_level = 0;
                else if (val[0] == '1') g_log_level = 1;
                else if (val[0] >= '2' && val[0] <= '9') g_log_level = 2;
            } else if (strEqCI(key, "log_app")) {
                g_log_app = parseIniBoolVal(val, true);
            }
        }
    }
    fclose(f);
}

static bool isImportantLine(const char *msg) {
    if (!msg) return false;
    return strstr(msg, "[ERR]") != NULL ||
           strstr(msg, "[ERROR]") != NULL ||
           strstr(msg, "[WARN]") != NULL ||
           strstr(msg, "[FATAL]") != NULL ||
           strstr(msg, "[CRIT]") != NULL ||
           strstr(msg, "FAIL") != NULL ||
           strstr(msg, "FALLO") != NULL ||
           strstr(msg, "fallo") != NULL ||
           strstr(msg, "[MOUNT]") != NULL ||
           strstr(msg, "[MOUNT-VERIFY]") != NULL ||
           strstr(msg, "Usuario presiono") != NULL ||
           strstr(msg, "Sysmodulo confirmo") != NULL;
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
    ensureIniLoaded();
    if (g_log_level == 0 || !g_log_app) return;
    if (g_log_level < 2) return;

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
        fprintf(f, "STRATOSNX-CFW - ARCHIVO UNICO DE LOG XCI LOADER (VGC)\n");
        fprintf(f, "Ruta: %s | Boot Tick: %llu\n", g_log_path, (unsigned long long)tick);
        fprintf(f, "Modo: Escritura inmediata sin buffer (Direct Flush) desde el arranque\n");
        fprintf(f, "========================================================================\n");
        fflush(f);
        fclose(f);
    }
}

void vgcInitLogging(const char *override_path) {
    setOverridePath(override_path);
    ensureIniLoaded();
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
    ensureIniLoaded();
    if (g_log_level == 0 || !g_log_app || !fmt) return;

    char msg[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    if (g_log_level == 1 && !isImportantLine(msg)) {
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

    fprintf(f, "[VGC-LOG][%llu] %s\n", (unsigned long long)tick, msg);
    fflush(f);
    fclose(f);
}

void vgcCloseLogging(void) {
    ensureIniLoaded();
    if (g_log_level >= 2 && g_log_app) {
        vgcLog("[LOG] Cerrando sesion de componente en log unificado.");
    }
}
