#ifndef VGC_CONFIG_H
#define VGC_CONFIG_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STRATOSNX_CONFIG_PATH         "sdmc:/stratosnx.ini"
#define STRATOSNX_DEFAULT_LOG_LEVEL   1   /* 0=off, 1=solo errores criticos, 2=completo */
#define STRATOSNX_DEFAULT_NETLOG_HOST "192.168.1.18"
#define STRATOSNX_DEFAULT_NETLOG_PORT 5620

typedef struct {
    bool     loaded;
    uint8_t  log_level;      /* 0=apagado, 1=solo errores criticos, 2=completo */
    bool     log_fs_mitm;
    bool     log_ncm;
    bool     log_sysmodule;
    bool     log_app;
    bool     netlog_enabled; /* false por defecto (sin envio por red) */
    char     netlog_host[64];
    uint16_t netlog_port;
} StratosNxConfig;

static inline void stratosnxTrimInPlace(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *start = s;
    while (*start == ' ' || *start == '\t') {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
}

static inline bool stratosnxStrEqCI(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static inline bool stratosnxParseBool(const char *val, bool fallback) {
    if (!val || !val[0]) return fallback;
    if (strcmp(val, "1") == 0 || stratosnxStrEqCI(val, "true") || stratosnxStrEqCI(val, "on") || stratosnxStrEqCI(val, "yes")) {
        return true;
    }
    if (strcmp(val, "0") == 0 || stratosnxStrEqCI(val, "false") || stratosnxStrEqCI(val, "off") || stratosnxStrEqCI(val, "no")) {
        return false;
    }
    return fallback;
}

static inline bool stratosnxIsCriticalLogFmt(const char *fmt) {
    if (!fmt) return false;
    return strstr(fmt, "[ERR]") != NULL ||
           strstr(fmt, "[ERROR]") != NULL ||
           strstr(fmt, "[FATAL]") != NULL ||
           strstr(fmt, "[CRIT]") != NULL ||
           strstr(fmt, "FAILED") != NULL ||
           strstr(fmt, "FALLO") != NULL ||
           strstr(fmt, "Error de acceso") != NULL ||
           strstr(fmt, "abortado") != NULL;
}

static inline void stratosnxConfigSetDefaults(StratosNxConfig *cfg) {
    if (!cfg) return;
    cfg->loaded         = false;
    cfg->log_level      = STRATOSNX_DEFAULT_LOG_LEVEL;
    cfg->log_fs_mitm    = true;
    cfg->log_ncm        = true;
    cfg->log_sysmodule  = true;
    cfg->log_app        = true;
    cfg->netlog_enabled = false;
    strncpy(cfg->netlog_host, STRATOSNX_DEFAULT_NETLOG_HOST, sizeof(cfg->netlog_host) - 1);
    cfg->netlog_host[sizeof(cfg->netlog_host) - 1] = '\0';
    cfg->netlog_port    = STRATOSNX_DEFAULT_NETLOG_PORT;
}

static inline void stratosnxConfigLoad(StratosNxConfig *cfg) {
    if (!cfg) return;
    stratosnxConfigSetDefaults(cfg);
    cfg->loaded = true;

    FILE *f = fopen(STRATOSNX_CONFIG_PATH, "r");
#if !defined(__SWITCH__)
    if (!f) f = fopen("stratosnx.ini", "r");
#endif
    if (!f) {
        return; /* Sin archivo -> defaults seguros: log_level=1 (solo errores), netlog_enabled=0 */
    }

    char section[32] = "";
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        /* Quitar BOM UTF-8 si existiera en la primera linea */
        if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) {
            memmove(line, line + 3, strlen(line + 3) + 1);
        }
        stratosnxTrimInPlace(line);
        if (line[0] == '\0' || line[0] == ';' || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            char *end = strchr(line, ']');
            if (end) {
                *end = '\0';
                strncpy(section, line + 1, sizeof(section) - 1);
                section[sizeof(section) - 1] = '\0';
                stratosnxTrimInPlace(section);
            }
            continue;
        }

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        /* Cortar comentarios inline ';' o '#' */
        char *c1 = strchr(val, ';');
        if (c1) *c1 = '\0';
        char *c2 = strchr(val, '#');
        if (c2) *c2 = '\0';
        stratosnxTrimInPlace(key);
        stratosnxTrimInPlace(val);
        if (key[0] == '\0') continue;

        if (section[0] == '\0' || stratosnxStrEqCI(section, "logs")) {
            if (stratosnxStrEqCI(key, "log_level")) {
                int lv = atoi(val);
                if (lv < 0) lv = 0;
                if (lv > 2) lv = 2;
                cfg->log_level = (uint8_t)lv;
            } else if (stratosnxStrEqCI(key, "log_fs_mitm")) {
                cfg->log_fs_mitm = stratosnxParseBool(val, true);
            } else if (stratosnxStrEqCI(key, "log_ncm")) {
                cfg->log_ncm = stratosnxParseBool(val, true);
            } else if (stratosnxStrEqCI(key, "log_sysmodule")) {
                cfg->log_sysmodule = stratosnxParseBool(val, true);
            } else if (stratosnxStrEqCI(key, "log_app")) {
                cfg->log_app = stratosnxParseBool(val, true);
            }
        }
        if (section[0] == '\0' || stratosnxStrEqCI(section, "netlog")) {
            if (stratosnxStrEqCI(key, "enabled") || stratosnxStrEqCI(key, "netlog_enabled")) {
                cfg->netlog_enabled = stratosnxParseBool(val, false);
            } else if ((stratosnxStrEqCI(key, "host") || stratosnxStrEqCI(key, "netlog_host")) && val[0] != '\0') {
                strncpy(cfg->netlog_host, val, sizeof(cfg->netlog_host) - 1);
                cfg->netlog_host[sizeof(cfg->netlog_host) - 1] = '\0';
            } else if (stratosnxStrEqCI(key, "port") || stratosnxStrEqCI(key, "netlog_port")) {
                int p = atoi(val);
                if (p > 0 && p <= 65535) {
                    cfg->netlog_port = (uint16_t)p;
                }
            }
        }
    }

    fclose(f);
}

#ifdef __cplusplus
}
#endif

#endif /* VGC_CONFIG_H */
