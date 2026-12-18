/*
 * vgc_v2_nextendo.c — Implementacion de cliente Nextendo (https://nextendo.network),
 * cache compartida JSON y sondeo asincrono abortable via libcurl en hilo dedicado.
 */
#include "vgc_v2_nextendo.h"
#include "../common/vgc_debug.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef __SWITCH__
#include <curl/curl.h>
#endif

#define VGC_NX_HOST_URL        "https://nextendo.network"
#define VGC_NX_CERTS_DIR       "sdmc:/switch/SwitchU/cards/certs/"
#define VGC_NX_MAX_BODY_BYTES  (512u * 1024u)
#define VGC_NX_CACHE_MAX_AGE   900ULL /* 15 minutos, igual que XCI Flow */
#define VGC_NX_POLL_OK_SEC     150.0f /* 2.5 minutos, igual que XCI Flow */
#define VGC_NX_POLL_RETRY_SEC  45.0f

typedef struct {
    const char *path;
    uint64_t    id;
    bool        needs_online;
} NextendoOwnEndpoint;

static const NextendoOwnEndpoint kNextendoOwn[] = {
    { "/game-stats/sm3dw",       0x010028600EBDA000ULL, false },
    { "/game-stats/jamboree",    0x0100965017338000ULL, true  },
    { "/game-stats/stardew",     0x0100E65002BB8000ULL, true  },
    { "/game-stats/kirby",       0x0100A8E016236000ULL, true  },
    { "/game-stats/justdance22", 0x0100EA6014BB8000ULL, true  },
    { "/game-stats/uno-count",   0x0100B6E012EBE000ULL, false },
};

static const char *const kRootCertFiles[] = {
    "gts-root-r4.pem",
    "gts-root-r1.pem",
    "isrg-root-x1.pem",
    "isrg-root-x2.pem",
    "gts-root-r3.pem",
    "globalsign-root-r3.pem",
};

static uint64_t getCurrentEpochSec(void) {
#ifdef __SWITCH__
    u64 posix = 0;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &posix)) && posix > 0) {
        return (uint64_t)posix;
    }
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posix)) && posix > 0) {
        return (uint64_t)posix;
    }
#endif
    time_t now = time(NULL);
    return (now > 0) ? (uint64_t)now : 0ULL;
}

static void tableClear(VgcV2NextendoTable *tbl) {
    if (!tbl) return;
    tbl->count    = 0;
    tbl->has_data = false;
}

static void tablePut(VgcV2NextendoTable *tbl, uint64_t id, int players, bool only_new) {
    if (!tbl || id == 0 || players < 0) return;
    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].title_id == id) {
            if (!only_new) tbl->entries[i].players = players;
            return;
        }
    }
    if (tbl->count < VGC_V2_NEXTENDO_MAX_ENTRIES) {
        tbl->entries[tbl->count].title_id = id;
        tbl->entries[tbl->count].players  = players;
        tbl->count++;
    }
}

/* -------------------------------------------------------------------------- */
/* Parser JSON compacto y seguro para respuestas Nextendo y cache compartida  */
/* -------------------------------------------------------------------------- */
typedef struct {
    const char *p;
    const char *end;
} JsonCursor;

static void jsonSkipWs(JsonCursor *c) {
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) {
        c->p++;
    }
}

static bool jsonReadString(JsonCursor *c, char *out, size_t out_sz) {
    jsonSkipWs(c);
    if (c->p >= c->end || *c->p != '"') return false;
    c->p++;
    size_t len = 0;
    while (c->p < c->end && *c->p != '"') {
        char ch = *c->p++;
        if (ch == '\\' && c->p < c->end) {
            char esc = *c->p++;
            switch (esc) {
                case '"':  ch = '"';  break;
                case '\\': ch = '\\'; break;
                case '/':  ch = '/';  break;
                case 'n':  ch = '\n'; break;
                case 'r':  ch = '\r'; break;
                case 't':  ch = '\t'; break;
                default:   ch = esc;  break;
            }
        }
        if (out && len + 1 < out_sz) {
            out[len++] = ch;
        }
    }
    if (c->p >= c->end || *c->p != '"') return false;
    c->p++;
    if (out && out_sz > 0) out[len] = '\0';
    return true;
}

static bool jsonReadInt64(JsonCursor *c, int64_t *out_val) {
    jsonSkipWs(c);
    if (c->p >= c->end) return false;
    const char *start = c->p;
    if (*c->p == '-') c->p++;
    if (c->p >= c->end || !isdigit((unsigned char)*c->p)) {
        c->p = start;
        return false;
    }
    while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
    if (c->p < c->end && (*c->p == '.' || *c->p == 'e' || *c->p == 'E')) {
        /* Numero decimal/flotante: no es entero estricto */
        c->p = start;
        return false;
    }
    char tmp[32];
    size_t n = (size_t)(c->p - start);
    if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
    memcpy(tmp, start, n);
    tmp[n] = '\0';
    if (out_val) *out_val = strtoll(tmp, NULL, 10);
    return true;
}

static bool jsonReadBool(JsonCursor *c, bool *out_val) {
    jsonSkipWs(c);
    size_t rem = (size_t)(c->end - c->p);
    if (rem >= 4 && memcmp(c->p, "true", 4) == 0) {
        c->p += 4;
        if (out_val) *out_val = true;
        return true;
    }
    if (rem >= 5 && memcmp(c->p, "false", 5) == 0) {
        c->p += 5;
        if (out_val) *out_val = false;
        return true;
    }
    return false;
}

static bool jsonSkipValue(JsonCursor *c, int depth) {
    if (depth > 16) return false;
    jsonSkipWs(c);
    if (c->p >= c->end) return false;
    char ch = *c->p;
    if (ch == '"') {
        return jsonReadString(c, NULL, 0);
    }
    if (ch == '{') {
        c->p++;
        jsonSkipWs(c);
        if (c->p < c->end && *c->p == '}') { c->p++; return true; }
        while (c->p < c->end) {
            if (!jsonReadString(c, NULL, 0)) return false;
            jsonSkipWs(c);
            if (c->p >= c->end || *c->p != ':') return false;
            c->p++;
            if (!jsonSkipValue(c, depth + 1)) return false;
            jsonSkipWs(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == '}') { c->p++; return true; }
            return false;
        }
        return false;
    }
    if (ch == '[') {
        c->p++;
        jsonSkipWs(c);
        if (c->p < c->end && *c->p == ']') { c->p++; return true; }
        while (c->p < c->end) {
            if (!jsonSkipValue(c, depth + 1)) return false;
            jsonSkipWs(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == ']') { c->p++; return true; }
            return false;
        }
        return false;
    }
    /* Primitivo: numero, true, false, null */
    while (c->p < c->end) {
        char v = *c->p;
        if (v == ',' || v == '}' || v == ']' || v == ' ' || v == '\t' || v == '\r' || v == '\n') break;
        c->p++;
    }
    return true;
}

static bool parseCountsObject(JsonCursor *c, VgcV2NextendoTable *out, bool only_new) {
    jsonSkipWs(c);
    if (c->p >= c->end || *c->p != '{') return false;
    c->p++;
    jsonSkipWs(c);
    if (c->p < c->end && *c->p == '}') { c->p++; return true; }

    while (c->p < c->end) {
        char key[32];
        if (!jsonReadString(c, key, sizeof(key))) return false;
        jsonSkipWs(c);
        if (c->p >= c->end || *c->p != ':') return false;
        c->p++;
        int64_t val = 0;
        if (jsonReadInt64(c, &val)) {
            char *ep = NULL;
            uint64_t tid = strtoull(key, &ep, 16);
            if (tid != 0 && ep && *ep == '\0' && val >= 0 && val <= 10000000) {
                tablePut(out, tid, (int)val, only_new);
            }
        } else {
            if (!jsonSkipValue(c, 1)) return false;
        }
        jsonSkipWs(c);
        if (c->p < c->end && *c->p == ',') { c->p++; continue; }
        if (c->p < c->end && *c->p == '}') { c->p++; return true; }
        return false;
    }
    return false;
}

/* Parsea {"saved": <u64>, "counts": {"0100...": N, ...}} */
static bool parseCountsEnvelope(const char *json, size_t len, VgcV2NextendoTable *out,
                                bool only_new, uint64_t *out_saved) {
    JsonCursor c = { json, json + len };
    jsonSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    jsonSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return false;

    bool found_counts = false;
    while (c.p < c.end) {
        char key[48];
        if (!jsonReadString(&c, key, sizeof(key))) return false;
        jsonSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        if (strcmp(key, "counts") == 0) {
            if (!parseCountsObject(&c, out, only_new)) return false;
            found_counts = true;
        } else if (strcmp(key, "saved") == 0 && out_saved) {
            int64_t sv = 0;
            if (jsonReadInt64(&c, &sv) && sv > 0) {
                *out_saved = (uint64_t)sv;
            } else {
                if (!jsonSkipValue(&c, 1)) return false;
            }
        } else {
            if (!jsonSkipValue(&c, 1)) return false;
        }
        jsonSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        return false;
    }
    return found_counts;
}

/* Parsea {"online": true/false, "connected": N} de servidores dedicados */
static bool parseOwnServerResponse(const char *json, size_t len, bool needs_online, int *out_connected) {
    JsonCursor c = { json, json + len };
    jsonSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    jsonSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return false;

    bool has_online = false;
    bool is_online  = false;
    bool has_conn   = false;
    int  connected  = 0;

    while (c.p < c.end) {
        char key[48];
        if (!jsonReadString(&c, key, sizeof(key))) return false;
        jsonSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        if (strcmp(key, "online") == 0) {
            bool b = false;
            if (jsonReadBool(&c, &b)) {
                has_online = true;
                is_online  = b;
            } else {
                if (!jsonSkipValue(&c, 1)) return false;
            }
        } else if (strcmp(key, "connected") == 0) {
            int64_t n = 0;
            if (jsonReadInt64(&c, &n) && n >= 0 && n <= 10000000) {
                has_conn  = true;
                connected = (int)n;
            } else {
                if (!jsonSkipValue(&c, 1)) return false;
            }
        } else {
            if (!jsonSkipValue(&c, 1)) return false;
        }
        jsonSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        return false;
    }

    if (needs_online && (!has_online || !is_online)) return false;
    if (!has_conn) return false;
    if (out_connected) *out_connected = connected;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Cache compartida en disco (sdmc:/config/SwitchU/nextendo_counts.json)      */
/* -------------------------------------------------------------------------- */
static bool loadDiskCache(VgcV2NextendoTable *out, uint64_t *out_saved_epoch) {
    if (!out) return false;
    tableClear(out);
    if (out_saved_epoch) *out_saved_epoch = 0;

    FILE *f = fopen(VGC_V2_NEXTENDO_CACHE_PATH, "rb");
    if (!f) return false;

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long sz = ftell(f);
    if (sz <= 0 || sz > (long)VGC_NX_MAX_BODY_BYTES) { fclose(f); return false; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }

    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return false; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';

    uint64_t saved = 0;
    bool ok = parseCountsEnvelope(buf, rd, out, false, &saved) && out->count > 0;
    free(buf);

    if (ok) {
        out->has_data = true;
        if (out_saved_epoch) *out_saved_epoch = saved;
    }
    return ok;
}

static void saveDiskCache(const VgcV2NextendoTable *tbl) {
    if (!tbl || tbl->count <= 0) return;
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/SwitchU", 0777);

    const char *tmp_path = "sdmc:/config/SwitchU/nextendo_counts.json.tmp";
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return;

    uint64_t now = getCurrentEpochSec();
    fprintf(f, "{\"saved\":%llu,\"counts\":{", (unsigned long long)now);
    for (int i = 0; i < tbl->count; i++) {
        fprintf(f, "%s\"%016llX\":%d",
                (i > 0) ? "," : "",
                (unsigned long long)tbl->entries[i].title_id,
                tbl->entries[i].players);
    }
    fprintf(f, "}}");
    fflush(f);
    fclose(f);

    remove(VGC_V2_NEXTENDO_CACHE_PATH);
    rename(tmp_path, VGC_V2_NEXTENDO_CACHE_PATH);
}

/* -------------------------------------------------------------------------- */
/* Transporte HTTP(S) libcurl abortable con resolucion de certificados raiz   */
/* -------------------------------------------------------------------------- */
#ifdef __SWITCH__
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} HttpBuf;

static size_t httpWriteCb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    HttpBuf *b = (HttpBuf *)userdata;
    size_t add = size * nmemb;
    if (!b || add == 0) return add;
    if (b->len + add > VGC_NX_MAX_BODY_BYTES) return 0;
    if (b->len + add + 1u > b->cap) {
        size_t ncap = (b->cap > 0) ? b->cap * 2u : 4096u;
        while (ncap < b->len + add + 1u) ncap *= 2u;
        if (ncap > VGC_NX_MAX_BODY_BYTES + 1u) ncap = VGC_NX_MAX_BODY_BYTES + 1u;
        char *nb = (char *)realloc(b->data, ncap);
        if (!nb) return 0;
        b->data = nb;
        b->cap  = ncap;
    }
    memcpy(b->data + b->len, ptr, add);
    b->len += add;
    b->data[b->len] = '\0';
    return add;
}

static int httpProgressCb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                          curl_off_t ultotal, curl_off_t ulnow) {
    (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    const volatile int *stop = (const volatile int *)clientp;
    return (stop && __atomic_load_n(stop, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;
}

static bool isCertRefusedCode(CURLcode rc) {
    return rc == CURLE_PEER_FAILED_VERIFICATION ||
           rc == CURLE_SSL_CONNECT_ERROR ||
           rc == CURLE_SSL_ISSUER_ERROR ||
           rc == CURLE_SSL_INVALIDCERTSTATUS ||
           rc == CURLE_SSL_CACERT_BADFILE;
}

static bool fileExistsSimple(const char *path) {
    struct stat st;
    return (path && path[0] && stat(path, &st) == 0);
}

static long httpGetNextendo(VgcV2NextendoClient *cli, CURL *curl, const char *path, HttpBuf *out) {
    if (!cli || !curl || !path || !out) return 0;
    if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) return 0;

    char url[256];
    snprintf(url, sizeof(url), "%s%s", VGC_NX_HOST_URL, path);

    out->len = 0;
    if (out->data) out->data[0] = '\0';

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "XCI-Loader-NX");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, httpWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, httpProgressCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, (void *)&cli->stop_flag);

    if (cli->cert_fallback_insecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else if (cli->cached_cert_path[0]) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, cli->cached_cert_path);
    }

    CURLcode rc = curl_easy_perform(curl);

    if (rc != CURLE_OK && isCertRefusedCode(rc) && !cli->cert_fallback_insecure &&
        __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        /* Probar certificados raiz de HomeNX/CardsNX (Let's Encrypt / Google Trust Services) */
        bool resolved = false;
        for (size_t i = 0; i < sizeof(kRootCertFiles) / sizeof(kRootCertFiles[0]); i++) {
            if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
            char cpath[192];
            snprintf(cpath, sizeof(cpath), "%s%s", VGC_NX_CERTS_DIR, kRootCertFiles[i]);
            if (!fileExistsSimple(cpath)) continue;
            out->len = 0;
            if (out->data) out->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, cpath);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                snprintf(cli->cached_cert_path, sizeof(cli->cached_cert_path), "%s", cpath);
                resolved = true;
                break;
            }
            if (!isCertRefusedCode(rc)) break;
        }
        /* Respaldo para instalaciones standalone sin SwitchU/cards/certs: consulta publica de solo lectura */
        if (!resolved && isCertRefusedCode(rc) &&
            __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
            out->len = 0;
            if (out->data) out->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                cli->cert_fallback_insecure = true;
            }
        }
    }

    if (rc != CURLE_OK) return 0;
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    return status;
}

#ifdef __SWITCH__
static Mutex g_net_mutex;
static bool  g_net_initialized = false;

bool vgcV2NetEnsureInit(void) {
    mutexLock(&g_net_mutex);
    if (!g_net_initialized) {
        SocketInitConfig cfg = *socketGetDefaultInitConfig();
        cfg.num_bsd_sessions = 6;
        if (R_SUCCEEDED(socketInitialize(&cfg))) {
            if (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
                g_net_initialized = true;
            } else {
                socketExit();
            }
        }
    }
    bool ok = g_net_initialized;
    mutexUnlock(&g_net_mutex);
    return ok;
}

void vgcV2NetShutdown(void) {
    mutexLock(&g_net_mutex);
    if (g_net_initialized) {
        curl_global_cleanup();
        socketExit();
        g_net_initialized = false;
    }
    mutexUnlock(&g_net_mutex);
}
#else
bool vgcV2NetEnsureInit(void) { return false; }
void vgcV2NetShutdown(void) {}
#endif

static void nextendoWorkerFunc(void *arg) {
    VgcV2NextendoClient *cli = (VgcV2NextendoClient *)arg;
    if (!cli) return;

    tableClear(&cli->worker_out);
    bool any = false;

    if (!cli->net_started) {
        cli->net_started = vgcV2NetEnsureInit();
    }

    if (cli->net_started && __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        CURL *curl = curl_easy_init();
        if (curl) {
            HttpBuf body = { NULL, 0, 0 };

            /* 1. Conteos principales agregados */
            if (httpGetNextendo(cli, curl, "/api/online-counts", &body) == 200 && body.data) {
                if (parseCountsEnvelope(body.data, body.len, &cli->worker_out, false, NULL)) {
                    any = true;
                }
            }

            /* 2. Conteos de catalogo (Nintendo Classics & titulos de catalogo) */
            if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0 &&
                httpGetNextendo(cli, curl, "/service-catalog/v1/online-counts", &body) == 200 && body.data) {
                if (parseCountsEnvelope(body.data, body.len, &cli->worker_out, true, NULL)) {
                    any = true;
                }
            }

            /* 3. Servidores dedicados individuales */
            for (size_t i = 0; i < sizeof(kNextendoOwn) / sizeof(kNextendoOwn[0]); i++) {
                if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
                if (httpGetNextendo(cli, curl, kNextendoOwn[i].path, &body) == 200 && body.data) {
                    int conn = 0;
                    if (parseOwnServerResponse(body.data, body.len, kNextendoOwn[i].needs_online, &conn)) {
                        tablePut(&cli->worker_out, kNextendoOwn[i].id, conn, false);
                        any = true;
                    }
                }
            }

            free(body.data);
            curl_easy_cleanup(curl);
        }
    }

    bool ok = any && (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0);
    if (ok) {
        cli->worker_out.has_data = true;
    }
    __atomic_store_n(&cli->worker_ok, ok ? 1 : 0, __ATOMIC_RELEASE);
    __atomic_store_n(&cli->worker_done, 1, __ATOMIC_RELEASE);
}

static bool queryWifiConnected(const VgcV2NextendoClient *cli) {
    if (!cli || !cli->nifm_ready) return false;
    NifmInternetConnectionType conn_type = NifmInternetConnectionType_WiFi;
    u32 wifi_strength = 0;
    NifmInternetConnectionStatus conn_status = NifmInternetConnectionStatus_ConnectingUnknown1;
    if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&conn_type, &wifi_strength, &conn_status))) {
        return (conn_status == NifmInternetConnectionStatus_Connected);
    }
    return false;
}

static void startWorkerThread(VgcV2NextendoClient *cli) {
    if (!cli || cli->worker_active) return;
    if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) return;

    __atomic_store_n(&cli->worker_done, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&cli->worker_ok, 0, __ATOMIC_RELEASE);

    u32 cur_core = svcGetCurrentProcessorNumber();
    int alt_core = (cur_core == 0) ? 1 : 0;
    s32 prio = 0x2E; /* Prioridad ligeramente menor al render principal (0x2C) */

    Result rc = threadCreate(&cli->worker_thread, nextendoWorkerFunc, cli, NULL, 0x30000, prio, alt_core);
    if (R_FAILED(rc)) {
        rc = threadCreate(&cli->worker_thread, nextendoWorkerFunc, cli, NULL, 0x30000, 0x2C, -2);
    }
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][NEXTENDO] threadCreate fallo (0x%X).", rc);
        cli->next_poll_at += VGC_NX_POLL_RETRY_SEC;
        return;
    }
    rc = threadStart(&cli->worker_thread);
    if (R_FAILED(rc)) {
        threadClose(&cli->worker_thread);
        vgcLog("[XCI-APP-V2][NEXTENDO] threadStart fallo (0x%X).", rc);
        cli->next_poll_at += VGC_NX_POLL_RETRY_SEC;
        return;
    }
    cli->worker_active = true;
}
#endif /* __SWITCH__ */

/* -------------------------------------------------------------------------- */
/* API publica                                                                */
/* -------------------------------------------------------------------------- */
void vgcV2NextendoInit(VgcV2NextendoClient *cli) {
    if (!cli) return;
    memset(cli, 0, sizeof(*cli));
    cli->next_poll_at   = 2.0f;
    cli->wifi_check_acc = 10.0f; /* Forzar chequeo inicial en el primer update */

#ifdef __SWITCH__
    if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
        cli->nifm_ready     = true;
        cli->wifi_connected = queryWifiConnected(cli);
        cli->was_wifi_connected = cli->wifi_connected;
    }
#endif

    /* Cargar cache compartida con XCI Flow / CardsNX para restauracion instantanea */
    uint64_t saved_epoch = 0;
    VgcV2NextendoTable cached;
    memset(&cached, 0, sizeof(cached));
    if (loadDiskCache(&cached, &saved_epoch) && cached.count > 0) {
        uint64_t now_epoch = getCurrentEpochSec();
        uint64_t age = (now_epoch > 0 && saved_epoch > 0 && now_epoch >= saved_epoch)
            ? (now_epoch - saved_epoch) : 0ULL;
        if (age <= VGC_NX_CACHE_MAX_AGE) {
            cli->table = cached;
            cli->table.generation = 1u;
            cli->table.has_data   = true;
            if (age < 120ULL) {
                float rem = VGC_NX_POLL_OK_SEC - (float)age;
                cli->next_poll_at = (rem > 8.0f) ? rem : 8.0f;
            } else {
                cli->next_poll_at = 2.0f;
            }
            vgcLog("[XCI-APP-V2][NEXTENDO] Cache cargada (%d juegos, edad=%llu s, proximo sondeo en %.1f s).",
                   cli->table.count, (unsigned long long)age, cli->next_poll_at);
        }
    }
}

bool vgcV2NextendoUpdate(VgcV2NextendoClient *cli, float now_sec, float dt, bool allow_poll) {
    if (!cli) return false;
    bool updated = false;

#ifdef __SWITCH__
    if (cli->worker_active && __atomic_load_n(&cli->worker_done, __ATOMIC_ACQUIRE) != 0) {
        threadWaitForExit(&cli->worker_thread);
        threadClose(&cli->worker_thread);
        cli->worker_active = false;

        if (__atomic_load_n(&cli->worker_ok, __ATOMIC_ACQUIRE) != 0) {
            uint32_t next_gen = cli->table.generation + 1u;
            if (next_gen == 0u) next_gen = 1u;
            cli->table            = cli->worker_out;
            cli->table.generation = next_gen;
            cli->table.has_data   = true;
            saveDiskCache(&cli->table);
            cli->next_poll_at = now_sec + VGC_NX_POLL_OK_SEC;
            updated = true;
            vgcLog("[XCI-APP-V2][NEXTENDO] Conteos actualizados desde red (%d juegos).", cli->table.count);
        } else {
            cli->next_poll_at = now_sec + VGC_NX_POLL_RETRY_SEC;
        }
    }

    cli->wifi_check_acc += dt;
    if (cli->wifi_check_acc >= 2.0f) {
        cli->wifi_check_acc = 0.0f;
        bool cur_wifi = queryWifiConnected(cli);
        if (cur_wifi && !cli->was_wifi_connected && !cli->table.has_data) {
            if (cli->next_poll_at > now_sec + 1.5f) {
                cli->next_poll_at = now_sec + 1.5f;
            }
        }
        cli->was_wifi_connected = cur_wifi;
        cli->wifi_connected     = cur_wifi;
    }

    if (allow_poll && cli->wifi_connected && !cli->worker_active &&
        __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0 &&
        now_sec >= cli->next_poll_at) {
        startWorkerThread(cli);
    }
#else
    (void)now_sec;
    (void)dt;
    (void)allow_poll;
#endif

    return updated;
}

void vgcV2NextendoTriggerRefresh(VgcV2NextendoClient *cli, float now_sec) {
    if (!cli) return;
    if (cli->next_poll_at > now_sec + 0.1f) {
        cli->next_poll_at = now_sec + 0.1f;
    }
}

void vgcV2NextendoShutdown(VgcV2NextendoClient *cli) {
    if (!cli) return;
    __atomic_store_n(&cli->stop_flag, 1, __ATOMIC_RELEASE);
#ifdef __SWITCH__
    if (cli->worker_active) {
        threadWaitForExit(&cli->worker_thread);
        threadClose(&cli->worker_thread);
        cli->worker_active = false;
    }
    cli->net_started = false;
    if (cli->nifm_ready) {
        nifmExit();
        cli->nifm_ready = false;
    }
#endif
}

static bool isValidSwitchTitleId(uint64_t tid) {
    return (tid != 0 && (tid >> 56) < 0xFDULL);
}

static uint64_t extractHexTitleIdFromName(const char *name) {
    if (!name) return 0;
    for (const char *p = name; *p; p++) {
        if (*p == '[' || *p == '(' || *p == ' ' || *p == '_') {
            const char *q = p + 1;
            int hex = 0;
            while (hex < 16 && isxdigit((unsigned char)q[hex])) hex++;
            if (hex == 16 && !isxdigit((unsigned char)q[16])) {
                char tmp[17];
                memcpy(tmp, q, 16);
                tmp[16] = '\0';
                uint64_t tid = strtoull(tmp, NULL, 16);
                if (isValidSwitchTitleId(tid) && (tid >> 48) == 0x0100ULL) {
                    return tid & ~0xFFFULL;
                }
            }
        }
    }
    return 0;
}

bool vgcV2NextendoLookup(const VgcV2NextendoTable *tbl, uint64_t title_id, int *out_players) {
    if (!tbl || tbl->count <= 0 || !isValidSwitchTitleId(title_id)) return false;

    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].title_id == title_id) {
            if (out_players) *out_players = tbl->entries[i].players;
            return true;
        }
    }

    uint64_t base = title_id & ~0xFFFULL;
    for (int i = 0; i < tbl->count; i++) {
        if ((tbl->entries[i].title_id & ~0xFFFULL) == base) {
            if (out_players) *out_players = tbl->entries[i].players;
            return true;
        }
    }
    return false;
}

void vgcV2NextendoApplyToCatalog(const VgcV2NextendoTable *tbl, VgcV2Catalog *cat) {
    if (!cat) return;
    for (int i = 0; i < cat->count; i++) {
        VgcV2GameEntry *g = &cat->games[i];
        g->has_nextendo     = false;
        g->nextendo_players = 0;
        if (!tbl || tbl->count <= 0) continue;

        uint64_t tid = isValidSwitchTitleId(g->title_id) ? g->title_id : extractHexTitleIdFromName(g->filename);
        int players = 0;
        if (tid != 0 && vgcV2NextendoLookup(tbl, tid, &players) && players >= 0) {
            g->has_nextendo     = true;
            g->nextendo_players = players;
        }
    }
}
