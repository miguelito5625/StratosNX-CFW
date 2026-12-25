#include "logger.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define LOG_FALLBACK_DIR "sdmc:/switch/NXXCIConverter"
#define LOG_FILENAME     "nx_xci_converter.log"

static Mutex g_log_lock;
static bool  g_log_lock_inited = false;
static FILE *g_log_fp          = NULL;
static char  g_base_dir[512]   = LOG_FALLBACK_DIR;
static char  g_log_path[600]   = LOG_FALLBACK_DIR "/" LOG_FILENAME;

static void ensure_dir_recursive(const char *path) {
    if (!path || !path[0]) return;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }

    char *start = strchr(tmp, ':');
    char *p = start ? (start + 1) : tmp;
    if (*p == '/') p++;

    for (; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
}

static void resolve_base_dir(const char *argv0) {
    snprintf(g_base_dir, sizeof(g_base_dir), "%s", LOG_FALLBACK_DIR);
    if (!argv0 || !argv0[0]) return;

    char work[512];
    snprintf(work, sizeof(work), "%s", argv0);

    /* Normalize backslashes just in case */
    for (char *p = work; *p; p++) {
        if (*p == '\\') *p = '/';
    }

    char *last_slash = strrchr(work, '/');
    if (!last_slash) return;

    /* Strip filename */
    *last_slash = '\0';
    if (work[0] == '\0') return;

    /* Prefix sdmc: if argv0 began with "/" (hbmenu commonly passes "/switch/...") */
    if (work[0] == '/') {
        snprintf(g_base_dir, sizeof(g_base_dir), "sdmc:%s", work);
    } else if (strchr(work, ':') != NULL) {
        /* If ends right after "dev:", avoid empty path */
        size_t l = strlen(work);
        if (l > 0 && work[l - 1] == ':') {
            snprintf(g_base_dir, sizeof(g_base_dir), "%s", LOG_FALLBACK_DIR);
        } else {
            snprintf(g_base_dir, sizeof(g_base_dir), "%s", work);
        }
    } else {
        snprintf(g_base_dir, sizeof(g_base_dir), "%s", LOG_FALLBACK_DIR);
    }

    size_t blen = strlen(g_base_dir);
    while (blen > 1 && g_base_dir[blen - 1] == '/') {
        if (blen >= 2 && g_base_dir[blen - 2] == ':') break;
        g_base_dir[--blen] = '\0';
    }
}

static const char *level_to_str(LogLevel level) {
    switch (level) {
        case LOG_LEVEL_WARN:  return "WARN";
        case LOG_LEVEL_ERROR: return "ERROR";
        default:              return "INFO";
    }
}

static void format_timestamp(char *out, size_t out_sz) {
    time_t now = time(NULL);
    struct tm tm_now;
    memset(&tm_now, 0, sizeof(tm_now));
    localtime_r(&now, &tm_now);

    u64 tick = armGetSystemTick();
    u64 freq = armGetSystemTickFreq();
    u32 ms = (freq > 0) ? (u32)(((tick * 1000ULL) / freq) % 1000ULL) : 0u;

    snprintf(out, out_sz, "%04d-%02d-%02d %02d:%02d:%02d.%03u",
             tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
             tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, ms);
}

bool logger_init(const char *argv0) {
    if (!g_log_lock_inited) {
        mutexInit(&g_log_lock);
        g_log_lock_inited = true;
    }

    mutexLock(&g_log_lock);

    if (g_log_fp) {
        fclose(g_log_fp);
        g_log_fp = NULL;
    }

    resolve_base_dir(argv0);
    ensure_dir_recursive(g_base_dir);
    snprintf(g_log_path, sizeof(g_log_path), "%s/%s", g_base_dir, LOG_FILENAME);

    g_log_fp = fopen(g_log_path, "a");
    if (!g_log_fp && strcmp(g_base_dir, LOG_FALLBACK_DIR) != 0) {
        snprintf(g_base_dir, sizeof(g_base_dir), "%s", LOG_FALLBACK_DIR);
        ensure_dir_recursive(g_base_dir);
        snprintf(g_log_path, sizeof(g_log_path), "%s/%s", g_base_dir, LOG_FILENAME);
        g_log_fp = fopen(g_log_path, "a");
    }

    bool ok = (g_log_fp != NULL);
    if (ok) {
        char ts[80];
        format_timestamp(ts, sizeof(ts));
        fprintf(g_log_fp,
                "\n======================================================================\n"
                "[%s] [INFO] NX XCI CONVERTER v1.0.0 starting (argv0=\"%s\", log=\"%s\")\n",
                ts, argv0 ? argv0 : "<null>", g_log_path);
        fflush(g_log_fp);
    }

    mutexUnlock(&g_log_lock);
    return ok;
}

void logger_exit(void) {
    if (!g_log_lock_inited) return;
    mutexLock(&g_log_lock);
    if (g_log_fp) {
        char ts[80];
        format_timestamp(ts, sizeof(ts));
        fprintf(g_log_fp, "[%s] [INFO] NX XCI CONVERTER shutting down cleanly.\n", ts);
        fflush(g_log_fp);
        fclose(g_log_fp);
        g_log_fp = NULL;
    }
    mutexUnlock(&g_log_lock);
}

const char *logger_get_path(void) {
    return g_log_path;
}

const char *logger_get_base_dir(void) {
    return g_base_dir;
}

void logger_log(LogLevel level, const char *fmt, ...) {
    if (!fmt) return;
    if (!g_log_lock_inited) return;

    char msg[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char ts[80];
    format_timestamp(ts, sizeof(ts));

    mutexLock(&g_log_lock);
    if (g_log_fp) {
        fprintf(g_log_fp, "[%s] [%s] %s\n", ts, level_to_str(level), msg);
        fflush(g_log_fp);
    }
    mutexUnlock(&g_log_lock);
}

void logger_diag(const char *fmt, ...) {
    if (!fmt) return;
    if (!g_log_lock_inited) return;

    char msg[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char ts[80];
    format_timestamp(ts, sizeof(ts));
    u64 freq = armGetSystemTickFreq();
    u64 tick_ms = (freq > 0) ? ((armGetSystemTick() * 1000ULL) / freq) : 0ULL;

    mutexLock(&g_log_lock);
    if (g_log_fp) {
        fprintf(g_log_fp, "[%s] [DIAG][t=%llu] %s\n", ts, (unsigned long long)tick_ms, msg);
        fflush(g_log_fp);
        fsdevCommitDevice("sdmc");
    }
    mutexUnlock(&g_log_lock);
}

void logger_log_result(LogLevel level, const char *context, Result rc) {
    logger_log(level, "%s failed: Result=0x%08X (module=%u, desc=%u)",
               context ? context : "libnx call",
               (unsigned int)rc,
               (unsigned int)R_MODULE(rc),
               (unsigned int)R_DESCRIPTION(rc));
}

void logger_log_errno(LogLevel level, const char *context, int err_no) {
    logger_log(level, "%s failed: errno=%d (%s)",
               context ? context : "POSIX I/O",
               err_no, strerror(err_no));
}
