/*
 * vgc_v2_nextendo.c — Cliente asincrono OpenPak (https://openpak.org) +
 * Pando Network (https://pandoproject.net), cache compartida JSON v2 y sondeo
 * abortable via libcurl en hilo dedicado para StratosNX XCI Loader NX.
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

#define VGC_OPENPAK_HOST_URL   "https://openpak.org"
#define VGC_PANDO_HOST_URL     "https://pandoproject.net"
#define VGC_NX_CERTS_DIR       "sdmc:/switch/SwitchU/cards/certs/"
#define VGC_NX_MAX_BODY_BYTES  (512u * 1024u)
#define VGC_NX_CACHE_MAX_AGE   900ULL /* 15 minutos, igual que HomeNX */
#define VGC_NX_POLL_OK_SEC     150.0f /* 2.5 minutos, igual que HomeNX */
#define VGC_NX_POLL_RETRY_SEC  45.0f

static const char *const kRootCertFiles[] = {
    "gts-root-r4.pem",
    "isrg-root-x1.pem",
    "gts-root-r1.pem",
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

static bool isValidSwitchTitleId(uint64_t tid) {
    if (tid == 0) return false;
    if ((tid >> 56) >= 0xFDULL) return false;
    if ((tid >> 48) == 0x01FEULL) return false; /* IDs internos de OpenPak eShop */
    return true;
}

static bool parseHexTitleId16(const char *str, uint64_t *out_base_id) {
    if (!str || !out_base_id) return false;
    if (strlen(str) != 16) return false;
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)str[i])) return false;
    }
    char *ep = NULL;
    uint64_t tid = strtoull(str, &ep, 16);
    if (!ep || *ep != '\0' || !isValidSwitchTitleId(tid)) return false;
    uint64_t base = tid & ~0xFFFULL;
    if (base == 0) return false;
    *out_base_id = base;
    return true;
}

static void tableClear(VgcV2NextendoTable *tbl) {
    if (!tbl) return;
    tbl->count    = 0;
    tbl->has_data = false;
}

static VgcV2NextendoEntry *tableFindOrCreate(VgcV2NextendoTable *tbl, uint64_t base_id) {
    if (!tbl || base_id == 0) return NULL;
    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].title_id == base_id) {
            return &tbl->entries[i];
        }
    }
    if (tbl->count < VGC_V2_NEXTENDO_MAX_ENTRIES) {
        VgcV2NextendoEntry *e = &tbl->entries[tbl->count++];
        e->title_id        = base_id;
        e->players         = 0;
        e->openpak_players = -1;
        e->pando_players   = -1;
        return e;
    }
    return NULL;
}

static void tableRecomputeEntryTotal(VgcV2NextendoEntry *e) {
    if (!e) return;
    int op = (e->openpak_players > 0) ? e->openpak_players : 0;
    int pn = (e->pando_players   > 0) ? e->pando_players   : 0;
    e->players = op + pn;
}

static void tableAddOpenPak(VgcV2NextendoTable *tbl, uint64_t base_id, int players) {
    if (!tbl || base_id == 0 || players < 0 || players > 10000000) return;
    VgcV2NextendoEntry *e = tableFindOrCreate(tbl, base_id);
    if (!e) return;
    if (e->openpak_players < 0) e->openpak_players = 0;
    e->openpak_players += players;
    tableRecomputeEntryTotal(e);
}

static void tableAddPando(VgcV2NextendoTable *tbl, uint64_t base_id, int players) {
    if (!tbl || base_id == 0 || players < 0 || players > 10000000) return;
    VgcV2NextendoEntry *e = tableFindOrCreate(tbl, base_id);
    if (!e) return;
    if (e->pando_players < 0) e->pando_players = 0;
    e->pando_players += players;
    tableRecomputeEntryTotal(e);
}

/* -------------------------------------------------------------------------- */
/* Parser JSON compacto y seguro para OpenPak, Pando Network y cache v2       */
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
    while (c->p < c->end) {
        char v = *c->p;
        if (v == ',' || v == '}' || v == ']' || v == ' ' || v == '\t' || v == '\r' || v == '\n') break;
        c->p++;
    }
    return true;
}

typedef enum {
    MAP_TARGET_OPENPAK = 0,
    MAP_TARGET_PANDO   = 1,
} MapTarget;

static bool parseHexCountMap(JsonCursor *c, VgcV2NextendoTable *out, MapTarget target) {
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
            uint64_t base_id = 0;
            if (parseHexTitleId16(key, &base_id) && val >= 0 && val <= 10000000) {
                if (target == MAP_TARGET_OPENPAK) tableAddOpenPak(out, base_id, (int)val);
                else                              tableAddPando(out, base_id, (int)val);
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

/* Parsea OpenPak /api/v1/switch/home (require_switch_ns=false) o /api/v1/status (require_switch_ns=true) */
static bool parseOpenPakTitlesArray(JsonCursor *c, VgcV2NextendoTable *out, bool require_switch_ns) {
    jsonSkipWs(c);
    if (c->p >= c->end || *c->p != '[') return false;
    c->p++;
    jsonSkipWs(c);
    if (c->p < c->end && *c->p == ']') { c->p++; return true; }

    while (c->p < c->end) {
        jsonSkipWs(c);
        if (c->p >= c->end || *c->p != '{') return false;
        c->p++;
        jsonSkipWs(c);

        char tid_str[32] = {0};
        char ns_str[24]  = {0};
        int64_t players  = 0;
        bool has_players = false;
        bool supported   = false;

        if (c->p < c->end && *c->p == '}') {
            c->p++;
        } else {
            while (c->p < c->end) {
                char key[40];
                if (!jsonReadString(c, key, sizeof(key))) return false;
                jsonSkipWs(c);
                if (c->p >= c->end || *c->p != ':') return false;
                c->p++;

                if (strcmp(key, "title_id") == 0) {
                    if (!jsonReadString(c, tid_str, sizeof(tid_str))) {
                        if (!jsonSkipValue(c, 2)) return false;
                    }
                } else if (strcmp(key, "namespace") == 0) {
                    if (!jsonReadString(c, ns_str, sizeof(ns_str))) {
                        if (!jsonSkipValue(c, 2)) return false;
                    }
                } else if (strcmp(key, "players") == 0) {
                    if (jsonReadInt64(c, &players)) {
                        has_players = true;
                    } else if (!jsonSkipValue(c, 2)) {
                        return false;
                    }
                } else if (strcmp(key, "supported") == 0) {
                    if (!jsonReadBool(c, &supported)) {
                        if (!jsonSkipValue(c, 2)) return false;
                    }
                } else {
                    if (!jsonSkipValue(c, 2)) return false;
                }

                jsonSkipWs(c);
                if (c->p < c->end && *c->p == ',') { c->p++; continue; }
                if (c->p < c->end && *c->p == '}') { c->p++; break; }
                return false;
            }
        }

        uint64_t base_id = 0;
        bool ns_ok = !require_switch_ns || (strcmp(ns_str, "switch") == 0);
        if (ns_ok && has_players && players >= 0 && (players > 0 || supported || require_switch_ns) &&
            parseHexTitleId16(tid_str, &base_id)) {
            tableAddOpenPak(out, base_id, (int)players);
        }

        jsonSkipWs(c);
        if (c->p < c->end && *c->p == ',') { c->p++; continue; }
        if (c->p < c->end && *c->p == ']') { c->p++; return true; }
        return false;
    }
    return false;
}

static bool parseOpenPakResponse(const char *json, size_t len, VgcV2NextendoTable *out, bool require_switch_ns) {
    JsonCursor c = { json, json + len };
    jsonSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    jsonSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return false;

    bool found_titles = false;
    while (c.p < c.end) {
        char key[48];
        if (!jsonReadString(&c, key, sizeof(key))) return false;
        jsonSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        if (strcmp(key, "titles") == 0) {
            if (!parseOpenPakTitlesArray(&c, out, require_switch_ns)) return false;
            found_titles = true;
        } else {
            if (!jsonSkipValue(&c, 1)) return false;
        }
        jsonSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        return false;
    }
    return found_titles;
}

/* Parsea Pando Network /api/online-games: {"games":[{"title_id":"...","players":N}, ...]} */
static bool parsePandoGamesArray(JsonCursor *c, VgcV2NextendoTable *out) {
    jsonSkipWs(c);
    if (c->p >= c->end || *c->p != '[') return false;
    c->p++;
    jsonSkipWs(c);
    if (c->p < c->end && *c->p == ']') { c->p++; return true; }

    while (c->p < c->end) {
        jsonSkipWs(c);
        if (c->p >= c->end || *c->p != '{') return false;
        c->p++;
        jsonSkipWs(c);

        char tid_str[32] = {0};
        int64_t players  = 0;
        bool has_players = false;

        if (c->p < c->end && *c->p == '}') {
            c->p++;
        } else {
            while (c->p < c->end) {
                char key[48];
                if (!jsonReadString(c, key, sizeof(key))) return false;
                jsonSkipWs(c);
                if (c->p >= c->end || *c->p != ':') return false;
                c->p++;
                if (strcmp(key, "title_id") == 0) {
                    if (!jsonReadString(c, tid_str, sizeof(tid_str))) {
                        if (!jsonSkipValue(c, 2)) return false;
                    }
                } else if (strcmp(key, "players") == 0) {
                    if (jsonReadInt64(c, &players)) {
                        has_players = true;
                    } else if (!jsonSkipValue(c, 2)) {
                        return false;
                    }
                } else {
                    if (!jsonSkipValue(c, 2)) return false;
                }
                jsonSkipWs(c);
                if (c->p < c->end && *c->p == ',') { c->p++; continue; }
                if (c->p < c->end && *c->p == '}') { c->p++; break; }
                return false;
            }
        }

        uint64_t base_id = 0;
        if (has_players && players >= 0 && parseHexTitleId16(tid_str, &base_id)) {
            tableAddPando(out, base_id, (int)players);
        }

        jsonSkipWs(c);
        if (c->p < c->end && *c->p == ',') { c->p++; continue; }
        if (c->p < c->end && *c->p == ']') { c->p++; return true; }
        return false;
    }
    return false;
}

static bool parsePandoGamesResponse(const char *json, size_t len, VgcV2NextendoTable *out) {
    JsonCursor c = { json, json + len };
    jsonSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    jsonSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return false;

    bool found_games = false;
    while (c.p < c.end) {
        char key[48];
        if (!jsonReadString(&c, key, sizeof(key))) return false;
        jsonSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        if (strcmp(key, "games") == 0) {
            if (!parsePandoGamesArray(&c, out)) return false;
            found_games = true;
        } else {
            if (!jsonSkipValue(&c, 1)) return false;
        }
        jsonSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        return false;
    }
    return found_games;
}

/* Fallback Pando /api/online-counts: {"counts":{"0100...": N}} sumando duplicados sin distinguir mayusculas */
static bool parsePandoCountsResponse(const char *json, size_t len, VgcV2NextendoTable *out) {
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
            if (!parseHexCountMap(&c, out, MAP_TARGET_PANDO)) return false;
            found_counts = true;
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

/* Parsea cache compartida v2: {"v":2,"saved":<u64>,"counts":{...},"openpak":{...},"pando":{...}} */
static bool parseSharedCacheEnvelope(const char *json, size_t len, VgcV2NextendoTable *out,
                                     uint64_t *out_saved) {
    JsonCursor c = { json, json + len };
    jsonSkipWs(&c);
    if (c.p >= c.end || *c.p != '{') return false;
    c.p++;
    jsonSkipWs(&c);
    if (c.p < c.end && *c.p == '}') return false;

    bool found_structured = false;
    VgcV2NextendoTable flat_fallback;
    memset(&flat_fallback, 0, sizeof(flat_fallback));
    bool found_flat = false;

    while (c.p < c.end) {
        char key[48];
        if (!jsonReadString(&c, key, sizeof(key))) return false;
        jsonSkipWs(&c);
        if (c.p >= c.end || *c.p != ':') return false;
        c.p++;
        if (strcmp(key, "openpak") == 0) {
            if (!parseHexCountMap(&c, out, MAP_TARGET_OPENPAK)) return false;
            found_structured = true;
        } else if (strcmp(key, "pando") == 0) {
            if (!parseHexCountMap(&c, out, MAP_TARGET_PANDO)) return false;
            found_structured = true;
        } else if (strcmp(key, "counts") == 0) {
            if (!parseHexCountMap(&c, &flat_fallback, MAP_TARGET_OPENPAK)) return false;
            found_flat = true;
        } else if (strcmp(key, "saved") == 0 && out_saved) {
            int64_t sv = 0;
            if (jsonReadInt64(&c, &sv) && sv > 0) {
                *out_saved = (uint64_t)sv;
            } else if (!jsonSkipValue(&c, 1)) {
                return false;
            }
        } else {
            if (!jsonSkipValue(&c, 1)) return false;
        }
        jsonSkipWs(&c);
        if (c.p < c.end && *c.p == ',') { c.p++; continue; }
        if (c.p < c.end && *c.p == '}') { c.p++; break; }
        return false;
    }

    if (!found_structured && found_flat && flat_fallback.count > 0) {
        *out = flat_fallback;
        return true;
    }
    return found_structured && out->count > 0;
}

/* -------------------------------------------------------------------------- */
/* Cache compartida en disco (sdmc:/config/SwitchU/online_counts.json)        */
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
    bool ok = parseSharedCacheEnvelope(buf, rd, out, &saved) && out->count > 0;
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

    const char *tmp_path = "sdmc:/config/SwitchU/online_counts.json.tmp";
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return;

    uint64_t now = getCurrentEpochSec();
    fprintf(f, "{\"v\":2,\"saved\":%llu,\"counts\":{", (unsigned long long)now);
    for (int i = 0; i < tbl->count; i++) {
        fprintf(f, "%s\"%016llX\":%d",
                (i > 0) ? "," : "",
                (unsigned long long)tbl->entries[i].title_id,
                tbl->entries[i].players);
    }
    fprintf(f, "},\"openpak\":{");
    bool first = true;
    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].openpak_players < 0) continue;
        fprintf(f, "%s\"%016llX\":%d",
                first ? "" : ",",
                (unsigned long long)tbl->entries[i].title_id,
                tbl->entries[i].openpak_players);
        first = false;
    }
    fprintf(f, "},\"pando\":{");
    first = true;
    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].pando_players < 0) continue;
        fprintf(f, "%s\"%016llX\":%d",
                first ? "" : ",",
                (unsigned long long)tbl->entries[i].title_id,
                tbl->entries[i].pando_players);
        first = false;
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

static long httpGetHost(VgcV2NextendoClient *cli, CURL *curl,
                        const char *base_url, const char *path,
                        const char *preferred_cert,
                        char *cached_cert, size_t cached_cert_sz,
                        bool *cert_fallback_insecure,
                        HttpBuf *out) {
    if (!cli || !curl || !base_url || !path || !out) return 0;
    if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) return 0;

    char url[256];
    snprintf(url, sizeof(url), "%s%s", base_url, path);

    /* Preseleccionar certificado raiz verificado conocido si existe en la microSD */
    if (cached_cert && cached_cert[0] == '\0' && preferred_cert && preferred_cert[0] &&
        (!cert_fallback_insecure || !*cert_fallback_insecure)) {
        char pref_path[192];
        snprintf(pref_path, sizeof(pref_path), "%s%s", VGC_NX_CERTS_DIR, preferred_cert);
        if (fileExistsSimple(pref_path)) {
            snprintf(cached_cert, cached_cert_sz, "%s", pref_path);
        }
    }

    out->len = 0;
    if (out->data) out->data[0] = '\0';

    struct curl_slist *hdrs = curl_slist_append(NULL, "Accept: application/json");

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "XCI-Loader-NX");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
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

    if (cert_fallback_insecure && *cert_fallback_insecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else if (cached_cert && cached_cert[0]) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, cached_cert);
    }

    CURLcode rc = curl_easy_perform(curl);

    if (rc != CURLE_OK && isCertRefusedCode(rc) &&
        (!cert_fallback_insecure || !*cert_fallback_insecure) &&
        __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        bool resolved = false;
        for (size_t i = 0; i < sizeof(kRootCertFiles) / sizeof(kRootCertFiles[0]); i++) {
            if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) != 0) break;
            char cpath[192];
            snprintf(cpath, sizeof(cpath), "%s%s", VGC_NX_CERTS_DIR, kRootCertFiles[i]);
            if (!fileExistsSimple(cpath)) continue;
            if (cached_cert && strcmp(cached_cert, cpath) == 0) continue;
            out->len = 0;
            if (out->data) out->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, cpath);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                if (cached_cert) snprintf(cached_cert, cached_cert_sz, "%s", cpath);
                resolved = true;
                break;
            }
            if (!isCertRefusedCode(rc)) break;
        }
        /* Respaldo para instalaciones standalone sin SwitchU/cards/certs: consulta publica solo lectura */
        if (!resolved && isCertRefusedCode(rc) &&
            __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
            out->len = 0;
            if (out->data) out->data[0] = '\0';
            curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            rc = curl_easy_perform(curl);
            if (rc == CURLE_OK && cert_fallback_insecure) {
                *cert_fallback_insecure = true;
            }
        }
    }

    curl_slist_free_all(hdrs);

    if (rc != CURLE_OK) return 0;
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    return status;
}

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

static void nextendoWorkerFunc(void *arg) {
    VgcV2NextendoClient *cli = (VgcV2NextendoClient *)arg;
    if (!cli) return;

    tableClear(&cli->worker_out);
    bool openpak_ok = false;
    bool pando_ok   = false;

    if (!cli->net_started) {
        cli->net_started = vgcV2NetEnsureInit();
    }

    if (cli->net_started && __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
        CURL *curl = curl_easy_init();
        if (curl) {
            HttpBuf body = { NULL, 0, 0 };

            /* 1. OpenPak: /api/v1/switch/home (fallback /api/v1/status) */
            if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
                if (httpGetHost(cli, curl, VGC_OPENPAK_HOST_URL, "/api/v1/switch/home",
                                "gts-root-r4.pem",
                                cli->cached_cert_openpak, sizeof(cli->cached_cert_openpak),
                                &cli->cert_fallback_openpak, &body) == 200 && body.data) {
                    if (parseOpenPakResponse(body.data, body.len, &cli->worker_out, false)) {
                        openpak_ok = true;
                    }
                }
                if (!openpak_ok && __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
                    if (httpGetHost(cli, curl, VGC_OPENPAK_HOST_URL, "/api/v1/status",
                                    "gts-root-r4.pem",
                                    cli->cached_cert_openpak, sizeof(cli->cached_cert_openpak),
                                    &cli->cert_fallback_openpak, &body) == 200 && body.data) {
                        if (parseOpenPakResponse(body.data, body.len, &cli->worker_out, true)) {
                            openpak_ok = true;
                        }
                    }
                }
            }

            /* 2. Pando Network: /api/online-games (fallback /api/online-counts) */
            if (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
                if (httpGetHost(cli, curl, VGC_PANDO_HOST_URL, "/api/online-games",
                                "isrg-root-x1.pem",
                                cli->cached_cert_pando, sizeof(cli->cached_cert_pando),
                                &cli->cert_fallback_pando, &body) == 200 && body.data) {
                    if (parsePandoGamesResponse(body.data, body.len, &cli->worker_out)) {
                        pando_ok = true;
                    }
                }
                if (!pando_ok && __atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0) {
                    if (httpGetHost(cli, curl, VGC_PANDO_HOST_URL, "/api/online-counts",
                                    "isrg-root-x1.pem",
                                    cli->cached_cert_pando, sizeof(cli->cached_cert_pando),
                                    &cli->cert_fallback_pando, &body) == 200 && body.data) {
                        if (parsePandoCountsResponse(body.data, body.len, &cli->worker_out)) {
                            pando_ok = true;
                        }
                    }
                }
            }

            free(body.data);
            curl_easy_cleanup(curl);
        }
    }

    bool ok = (openpak_ok || pando_ok) && (__atomic_load_n(&cli->stop_flag, __ATOMIC_ACQUIRE) == 0);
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
        vgcLog("[XCI-APP-V2][ONLINE] threadCreate fallo (0x%X).", rc);
        cli->next_poll_at += VGC_NX_POLL_RETRY_SEC;
        return;
    }
    rc = threadStart(&cli->worker_thread);
    if (R_FAILED(rc)) {
        threadClose(&cli->worker_thread);
        vgcLog("[XCI-APP-V2][ONLINE] threadStart fallo (0x%X).", rc);
        cli->next_poll_at += VGC_NX_POLL_RETRY_SEC;
        return;
    }
    cli->worker_active = true;
}
#else
bool vgcV2NetEnsureInit(void) { return false; }
void vgcV2NetShutdown(void) {}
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

    /* Cargar cache compartida con HomeNX para restauracion instantanea */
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
            vgcLog("[XCI-APP-V2][ONLINE] Cache OpenPak/Pando cargada (%d juegos, edad=%llu s, proximo sondeo en %.1f s).",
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
            vgcLog("[XCI-APP-V2][ONLINE] Conteos OpenPak+Pando actualizados desde red (%d juegos).", cli->table.count);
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

bool vgcV2OnlineLookupBreakdown(const VgcV2NextendoTable *tbl, uint64_t title_id,
                                int *out_openpak, int *out_pando, int *out_total) {
    if (!tbl || tbl->count <= 0 || !isValidSwitchTitleId(title_id)) return false;

    uint64_t base = title_id & ~0xFFFULL;
    for (int i = 0; i < tbl->count; i++) {
        if (tbl->entries[i].title_id == title_id ||
            (tbl->entries[i].title_id & ~0xFFFULL) == base) {
            if (out_openpak) *out_openpak = tbl->entries[i].openpak_players;
            if (out_pando)   *out_pando   = tbl->entries[i].pando_players;
            if (out_total)   *out_total   = tbl->entries[i].players;
            return true;
        }
    }
    return false;
}

bool vgcV2NextendoLookup(const VgcV2NextendoTable *tbl, uint64_t title_id, int *out_players) {
    return vgcV2OnlineLookupBreakdown(tbl, title_id, NULL, NULL, out_players);
}

void vgcV2NextendoApplyToCatalog(const VgcV2NextendoTable *tbl, VgcV2Catalog *cat) {
    if (!cat) return;
    for (int i = 0; i < cat->count; i++) {
        VgcV2GameEntry *g = &cat->games[i];
        g->has_nextendo     = false;
        g->nextendo_players = 0;
        g->openpak_players  = -1;
        g->pando_players    = -1;
        if (!tbl || tbl->count <= 0) continue;

        uint64_t tid = isValidSwitchTitleId(g->title_id) ? g->title_id : extractHexTitleIdFromName(g->filename);
        int op = -1, pn = -1, total = 0;
        if (tid != 0 && vgcV2OnlineLookupBreakdown(tbl, tid, &op, &pn, &total) && total >= 0) {
            g->has_nextendo     = true;
            g->nextendo_players = total;
            g->openpak_players  = op;
            g->pando_players    = pn;
        }
    }
}

static void formatCountCommas(int n, char *out, size_t out_sz) {
    if (n < 0) n = 0;
    if (n >= 1000) {
        snprintf(out, out_sz, "%d,%03d", n / 1000, n % 1000);
    } else {
        snprintf(out, out_sz, "%d", n);
    }
}

void vgcV2FormatOnlineLabel(int openpak_players, int pando_players, int total_players,
                            char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    char tbuf[24], obuf[24], pbuf[24];
    if (openpak_players > 0 && pando_players > 0) {
        int tot = openpak_players + pando_players;
        formatCountCommas(tot, tbuf, sizeof(tbuf));
        formatCountCommas(openpak_players, obuf, sizeof(obuf));
        formatCountCommas(pando_players, pbuf, sizeof(pbuf));
        snprintf(out, out_sz, "%s activos \xC2\xB7 OpenPak %s \xC2\xB7 Pando %s", tbuf, obuf, pbuf);
    } else if (openpak_players > 0) {
        formatCountCommas(openpak_players, obuf, sizeof(obuf));
        if (openpak_players == 1) snprintf(out, out_sz, "1 jugador activo en OpenPak");
        else                      snprintf(out, out_sz, "%s jugadores activos en OpenPak", obuf);
    } else if (pando_players > 0) {
        formatCountCommas(pando_players, pbuf, sizeof(pbuf));
        if (pando_players == 1) snprintf(out, out_sz, "1 jugador activo en Pando");
        else                    snprintf(out, out_sz, "%s jugadores activos en Pando", pbuf);
    } else if (openpak_players == 0 && pando_players == 0) {
        snprintf(out, out_sz, "0 jugadores activos (OpenPak / Pando)");
    } else if (openpak_players == 0) {
        snprintf(out, out_sz, "0 jugadores activos en OpenPak");
    } else if (pando_players == 0) {
        snprintf(out, out_sz, "0 jugadores activos en Pando");
    } else {
        formatCountCommas(total_players, tbuf, sizeof(tbuf));
        if (total_players == 1) snprintf(out, out_sz, "1 jugador activo online");
        else                    snprintf(out, out_sz, "%s jugadores activos online", tbuf);
    }
}
