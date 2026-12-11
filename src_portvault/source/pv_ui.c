#include "pv_ui.h"
#include "pv_storage.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PV_WIN_W 1280
#define PV_WIN_H 720
#define PV_VISIBLE_ROWS 7

/* Color palette */
static const SDL_Color COL_BG          = { 11,  18,  32, 255 };
static const SDL_Color COL_BAR         = { 15,  26,  46, 255 };
static const SDL_Color COL_PANEL       = { 17,  28,  48, 255 };
static const SDL_Color COL_CARD        = { 23,  37,  63, 255 };
static const SDL_Color COL_CARD_SEL    = { 30,  52,  88, 255 };
static const SDL_Color COL_BORDER      = { 38,  58,  92, 255 };
static const SDL_Color COL_CYAN        = { 56, 189, 248, 255 };
static const SDL_Color COL_CYAN_DARK   = { 14,  84, 120, 255 };
static const SDL_Color COL_EMERALD     = { 16, 185, 129, 255 };
static const SDL_Color COL_EMERALD_DK  = { 12,  84,  62, 255 };
static const SDL_Color COL_AMBER       = {245, 158,  11, 255 };
static const SDL_Color COL_AMBER_BG    = { 68,  45,  12, 255 };
static const SDL_Color COL_RED         = {239,  68,  68, 255 };
static const SDL_Color COL_RED_BG      = { 72,  22,  26, 255 };
static const SDL_Color COL_TEXT        = {241, 245, 249, 255 };
static const SDL_Color COL_MUTED       = {148, 163, 184, 255 };
static const SDL_Color COL_DIM         = {100, 116, 139, 255 };
static const SDL_Color COL_DARK_BTN    = { 32,  46,  72, 255 };

static void set_color(SDL_Renderer *r, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
}

static void draw_rect_fill(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    SDL_Rect rc = { x, y, w, h };
    set_color(r, c);
    SDL_RenderFillRect(r, &rc);
}

static void draw_rect_outline(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c, int thickness) {
    set_color(r, c);
    for (int i = 0; i < thickness; i++) {
        SDL_Rect rc = { x + i, y + i, w - i * 2, h - i * 2 };
        SDL_RenderDrawRect(r, &rc);
    }
}

static u64 hash_str_fnv(const char *s) {
    u64 h = 14695981039346656037ULL;
    while (*s) {
        h ^= (u8)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static u32 pack_color_key(SDL_Color c) {
    return ((u32)c.r << 24) | ((u32)c.g << 16) | ((u32)c.b << 8) | (u32)c.a;
}

/* LRU cached text texture lookup/creation (eliminates per-frame FreeType rasterization!) */
static PvTextCacheEntry *get_cached_text(PvUiContext *ui, TTF_Font *font, const char *text, SDL_Color c) {
    if (!ui || !font || !text || !text[0]) return NULL;
    size_t len = strlen(text);
    if (len >= sizeof(ui->text_cache[0].text)) return NULL;

    u32 col_key = pack_color_key(c);
    u64 h = hash_str_fnv(text);

    int empty_idx = -1;
    int lru_idx = 0;
    u32 oldest_frame = 0xFFFFFFFFu;

    for (int i = 0; i < PV_TEXT_CACHE_SIZE; i++) {
        PvTextCacheEntry *e = &ui->text_cache[i];
        if (e->tex) {
            if (e->font == font && e->color_key == col_key && e->text_hash == h && strcmp(e->text, text) == 0) {
                e->last_frame = ui->frame_counter;
                return e;
            }
            if (e->last_frame < oldest_frame) {
                oldest_frame = e->last_frame;
                lru_idx = i;
            }
        } else if (empty_idx < 0) {
            empty_idx = i;
        }
    }

    int slot = (empty_idx >= 0) ? empty_idx : lru_idx;
    PvTextCacheEntry *e = &ui->text_cache[slot];
    if (e->tex) {
        SDL_DestroyTexture(e->tex);
        e->tex = NULL;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return NULL;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (!tex) {
        SDL_FreeSurface(surf);
        return NULL;
    }

    e->font       = font;
    e->color_key  = col_key;
    e->text_hash  = h;
    memcpy(e->text, text, len + 1);
    e->tex        = tex;
    e->w          = surf->w;
    e->h          = surf->h;
    e->last_frame = ui->frame_counter;
    SDL_FreeSurface(surf);
    return e;
}

static void free_text_cache(PvUiContext *ui) {
    for (int i = 0; i < PV_TEXT_CACHE_SIZE; i++) {
        if (ui->text_cache[i].tex) {
            SDL_DestroyTexture(ui->text_cache[i].tex);
            ui->text_cache[i].tex = NULL;
        }
    }
}

static void draw_text(PvUiContext *ui, TTF_Font *font, const char *text, int x, int y, SDL_Color c, int max_w) {
    if (!font || !text || !text[0]) return;
    PvTextCacheEntry *ce = get_cached_text(ui, font, text, c);
    if (ce) {
        SDL_Rect src = { 0, 0, ce->w, ce->h };
        SDL_Rect dst = { x, y, ce->w, ce->h };
        if (max_w > 0 && dst.w > max_w) {
            src.w = max_w;
            dst.w = max_w;
        }
        SDL_RenderCopy(ui->renderer, ce->tex, &src, &dst);
        return;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect src = { 0, 0, surf->w, surf->h };
        SDL_Rect dst = { x, y, surf->w, surf->h };
        if (max_w > 0 && dst.w > max_w) {
            src.w = max_w;
            dst.w = max_w;
        }
        SDL_RenderCopy(ui->renderer, tex, &src, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_centered(PvUiContext *ui, TTF_Font *font, const char *text, int cx, int y, SDL_Color c) {
    if (!font || !text || !text[0]) return;
    PvTextCacheEntry *ce = get_cached_text(ui, font, text, c);
    if (ce) {
        SDL_Rect dst = { cx - ce->w / 2, y, ce->w, ce->h };
        SDL_RenderCopy(ui->renderer, ce->tex, NULL, &dst);
        return;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect dst = { cx - surf->w / 2, y, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_right(PvUiContext *ui, TTF_Font *font, const char *text, int right_x, int y, SDL_Color c) {
    if (!font || !text || !text[0]) return;
    PvTextCacheEntry *ce = get_cached_text(ui, font, text, c);
    if (ce) {
        SDL_Rect dst = { right_x - ce->w, y, ce->w, ce->h };
        SDL_RenderCopy(ui->renderer, ce->tex, NULL, &dst);
        return;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect dst = { right_x - surf->w, y, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static int measure_text_w(PvUiContext *ui, TTF_Font *font, const char *text) {
    if (!font || !text || !text[0]) return 0;
    if (ui) {
        u64 h = hash_str_fnv(text);
        for (int i = 0; i < PV_TEXT_CACHE_SIZE; i++) {
            const PvTextCacheEntry *e = &ui->text_cache[i];
            if (e->tex && e->font == font && e->text_hash == h && strcmp(e->text, text) == 0) {
                return e->w;
            }
        }
    }
    int w = 0, h = 0;
    TTF_SizeUTF8(font, text, &w, &h);
    return w;
}

static void draw_pill(PvUiContext *ui, TTF_Font *font, const char *text, int x, int y, int h,
                      SDL_Color bg, SDL_Color border, SDL_Color fg) {
    int tw = measure_text_w(ui, font, text);
    int w = tw + 20;
    draw_rect_fill(ui->renderer, x, y, w, h, bg);
    draw_rect_outline(ui->renderer, x, y, w, h, border, 1);
    int th = TTF_FontHeight(font);
    draw_text(ui, font, text, x + 10, y + (h - th) / 2, fg, 0);
}

/* Smooth animated 8-dot orbital spinner */
static void draw_orbital_spinner(SDL_Renderer *r, int cx, int cy, int radius, SDL_Color base_col) {
    u32 ticks = SDL_GetTicks();
    double phase = (double)ticks * 0.0065;
    for (int i = 0; i < 8; i++) {
        double angle = phase + (double)i * (3.1415926535 * 2.0 / 8.0);
        int dx = (int)(cos(angle) * radius);
        int dy = (int)(sin(angle) * radius);
        double fade = 0.22 + 0.78 * ((double)(i + 1) / 8.0);
        int sz = (i >= 5) ? 9 : 6;
        SDL_Color c = {
            base_col.r,
            base_col.g,
            base_col.b,
            (Uint8)(255.0 * fade)
        };
        draw_rect_fill(r, cx + dx - sz / 2, cy + dy - sz / 2, sz, sz, c);
    }
}

/* Smooth animated bouncing indeterminate bar OR determinate bar when total > 0 */
static void draw_scan_progress_bar(SDL_Renderer *r, int x, int y, int w, int h,
                                   SDL_Color accent, u32 scanned, u32 total) {
    draw_rect_fill(r, x, y, w, h, COL_CARD);
    draw_rect_outline(r, x, y, w, h, COL_BORDER, 1);

    if (total > 0) {
        double pct = (double)scanned / (double)total;
        if (pct > 1.0) pct = 1.0;
        int fill_w = (int)((double)(w - 4) * pct);
        if (fill_w < 8 && scanned > 0) fill_w = 8;
        if (fill_w > 0) {
            draw_rect_fill(r, x + 2, y + 2, fill_w, h - 4, accent);
        }
        return;
    }

    u32 ticks = SDL_GetTicks();
    double t = (double)(ticks % 1400u) / 1400.0;
    double pos = 0.5 - 0.5 * cos(t * 2.0 * 3.1415926535);
    int seg_w = w / 3;
    int seg_x = x + 2 + (int)((double)(w - seg_w - 4) * pos);
    draw_rect_fill(r, seg_x, y + 2, seg_w, h - 4, accent);
}

static TTF_Font *open_shared_font(const PlFontData *f, int pt_size) {
    SDL_RWops *rw = SDL_RWFromConstMem(f->address, (int)f->size);
    if (!rw) return NULL;
    return TTF_OpenFontRW(rw, 1, pt_size);
}

bool pv_ui_init(PvUiContext *ui) {
    memset(ui, 0, sizeof(*ui));
    ui->active_side = PV_SIDE_SD;
    ui->filter_mode = PV_FILTER_120MB;

    if (SDL_Init(SDL_INIT_VIDEO) < 0) return false;
    if (TTF_Init() < 0) {
        SDL_Quit();
        return false;
    }

    ui->window = SDL_CreateWindow(PV_APP_NAME, 0, 0, PV_WIN_W, PV_WIN_H, SDL_WINDOW_FULLSCREEN);
    if (!ui->window) {
        TTF_Quit();
        SDL_Quit();
        return false;
    }

    ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ui->renderer) {
        ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ui->renderer) {
        SDL_DestroyWindow(ui->window);
        TTF_Quit();
        SDL_Quit();
        return false;
    }
    SDL_SetRenderDrawBlendMode(ui->renderer, SDL_BLENDMODE_BLEND);

    PlFontData std_font;
    if (R_SUCCEEDED(plGetSharedFontByType(&std_font, PlSharedFontType_Standard))) {
        ui->font_xl = open_shared_font(&std_font, 26);
        ui->font_lg = open_shared_font(&std_font, 21);
        ui->font_md = open_shared_font(&std_font, 17);
        ui->font_sm = open_shared_font(&std_font, 14);
    }

    return true;
}

static void free_icon_array(SDL_Texture **arr) {
    for (int i = 0; i < PV_MAX_APPS; i++) {
        if (arr[i]) {
            SDL_DestroyTexture(arr[i]);
            arr[i] = NULL;
        }
    }
}

void pv_ui_exit(PvUiContext *ui) {
    free_text_cache(ui);
    free_icon_array(ui->sd_icons);
    free_icon_array(ui->usb_icons);
    if (ui->font_xl) TTF_CloseFont(ui->font_xl);
    if (ui->font_lg) TTF_CloseFont(ui->font_lg);
    if (ui->font_md) TTF_CloseFont(ui->font_md);
    if (ui->font_sm) TTF_CloseFont(ui->font_sm);
    if (ui->renderer) SDL_DestroyRenderer(ui->renderer);
    if (ui->window) SDL_DestroyWindow(ui->window);
    TTF_Quit();
    SDL_Quit();
}

void pv_ui_rebuild_icons(PvUiContext *ui, PvSide side, const PvStoragePane *pane) {
    SDL_Texture **arr = (side == PV_SIDE_SD) ? ui->sd_icons : ui->usb_icons;
    free_icon_array(arr);
    if (!pane || !pane->available) return;

    for (u32 i = 0; i < pane->app_count && i < PV_MAX_APPS; i++) {
        if (!pane->apps[i].has_icon) continue;
        SDL_Texture *tex = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_ABGR8888,
                                             SDL_TEXTUREACCESS_STATIC, PV_ICON_DIM, PV_ICON_DIM);
        if (tex) {
            SDL_UpdateTexture(tex, NULL, pane->apps[i].icon_rgba, PV_ICON_DIM * (int)sizeof(u32));
            arr[i] = tex;
        }
    }
}

void pv_ui_show_toast(PvUiContext *ui, const char *msg, u32 duration_ms) {
    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "%.255s", msg);
    u64 freq = armGetSystemTickFreq();
    ui->toast_until_tick = armGetSystemTick() + (freq * duration_ms) / 1000ULL;
}

void pv_ui_show_result(PvUiContext *ui, bool is_error, const char *title, const char *body) {
    ui->result_is_error = is_error;
    snprintf(ui->result_title, sizeof(ui->result_title), "%.127s", title ? title : "");
    snprintf(ui->result_body, sizeof(ui->result_body), "%.383s", body ? body : "");
    ui->modal = PV_MODAL_RESULT;
}

typedef struct {
    bool active;
    bool sd_active;
    bool usb_active;
    u32  sd_scanned;
    u32  sd_total;
    u32  usb_scanned;
    u32  usb_total;
    char sd_stage[128];
    char sd_item[128];
    char usb_stage[128];
    char usb_item[128];
} PvScanSnap;

static void render_header(PvUiContext *ui, const PvStoragePane *usb_pane, u32 usb_count, const PvScanSnap *snap) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, PV_WIN_W, 64, COL_BAR);
    draw_rect_fill(r, 0, 63, PV_WIN_W, 1, COL_BORDER);

    draw_rect_fill(r, 20, 14, 6, 36, COL_CYAN);
    draw_text(ui, ui->font_xl, PV_APP_NAME, 36, 12, COL_TEXT, 0);
    draw_text(ui, ui->font_sm, "v" PV_APP_VERSION "  •  SD <-> USB", 38, 42, COL_MUTED, 0);

    char filter_txt[96];
    snprintf(filter_txt, sizeof(filter_txt), "Filtro [-]: %s", pv_filter_label(ui->filter_mode));
    draw_pill(ui, ui->font_sm, filter_txt, 286, 18, 28, COL_CARD, COL_CYAN_DARK, COL_CYAN);

    char usb_txt[160];
    SDL_Color u_bg, u_bd, u_fg;
    if (snap->usb_active && !ui->usb_has_scanned) {
        snprintf(usb_txt, sizeof(usb_txt), "Escaneando USB...");
        u_bg = COL_CYAN_DARK;
        u_bd = COL_CYAN;
        u_fg = COL_TEXT;
    } else if (usb_pane->available) {
        if (usb_count > 1) {
            snprintf(usb_txt, sizeof(usb_txt), "USB [%u/%u]: %s [%s]%s",
                     ui->usb_idx + 1, usb_count, usb_pane->mount_root, usb_pane->fs_type_str,
                     usb_pane->writable ? "" : " R/O");
        } else {
            snprintf(usb_txt, sizeof(usb_txt), "USB Conectado: %s [%s]%s",
                     usb_pane->mount_root, usb_pane->fs_type_str,
                     usb_pane->writable ? "" : " (Solo Lectura)");
        }
        u_bg = usb_pane->writable ? COL_EMERALD_DK : COL_AMBER_BG;
        u_bd = usb_pane->writable ? COL_EMERALD : COL_AMBER;
        u_fg = COL_TEXT;
    } else if (usb_pane->has_fat32_rejected_usb) {
        snprintf(usb_txt, sizeof(usb_txt), "USB FAT32 (usar exFAT)");
        u_bg = COL_AMBER_BG;
        u_bd = COL_AMBER;
        u_fg = COL_AMBER;
    } else {
        snprintf(usb_txt, sizeof(usb_txt), "USB: No detectado");
        u_bg = COL_CARD;
        u_bd = COL_BORDER;
        u_fg = COL_MUTED;
    }
    int uw = measure_text_w(ui, ui->font_sm, usb_txt) + 20;
    draw_pill(ui, ui->font_sm, usb_txt, PV_WIN_W - 20 - uw, 18, 28, u_bg, u_bd, u_fg);
}

static void render_pane(PvUiContext *ui, PvSide side, const PvStoragePane *pane,
                        int x, int y, int w, int h, const PvScanSnap *snap) {
    SDL_Renderer *r = ui->renderer;
    bool active = (ui->active_side == side);
    SDL_Color accent = (side == PV_SIDE_SD) ? COL_CYAN : COL_EMERALD;
    SDL_Color accent_dk = (side == PV_SIDE_SD) ? COL_CYAN_DARK : COL_EMERALD_DK;

    bool side_scanning = (side == PV_SIDE_SD) ? snap->sd_active : snap->usb_active;
    bool side_scanned_once = (side == PV_SIDE_SD) ? ui->sd_has_scanned : ui->usb_has_scanned;
    const char *stage = (side == PV_SIDE_SD) ? snap->sd_stage : snap->usb_stage;
    const char *item  = (side == PV_SIDE_SD) ? snap->sd_item  : snap->usb_item;
    u32 scanned       = (side == PV_SIDE_SD) ? snap->sd_scanned : snap->usb_scanned;
    u32 total         = (side == PV_SIDE_SD) ? snap->sd_total   : snap->usb_total;

    draw_rect_fill(r, x, y, w, h, COL_PANEL);
    draw_rect_outline(r, x, y, w, h, active ? accent : COL_BORDER, active ? 2 : 1);

    /* Pane top header strip */
    draw_rect_fill(r, x + 2, y + 2, w - 4, 76, COL_BAR);
    draw_rect_fill(r, x + 2, y + 78, w - 4, 1, COL_BORDER);

    char title_buf[160];
    if (side == PV_SIDE_SD) {
        snprintf(title_buf, sizeof(title_buf), "microSD  (/switch)");
    } else if (pane->available) {
        snprintf(title_buf, sizeof(title_buf), "USB  %.96s", pane->label);
    } else {
        snprintf(title_buf, sizeof(title_buf), "Almacenamiento USB");
    }
    draw_text(ui, ui->font_lg, title_buf, x + 16, y + 10, active ? accent : COL_TEXT, w - 150);

    /* First-time loading state for THIS pane only (allows SD to appear while USB finishes!) */
    if (side_scanning && !side_scanned_once) {
        char prog_line[160];
        if (total > 0) {
            snprintf(prog_line, sizeof(prog_line), "%s  (%u / %u)",
                     stage[0] ? stage : "Escaneando...", scanned, total);
        } else {
            snprintf(prog_line, sizeof(prog_line), "%s",
                     stage[0] ? stage : "Detectando almacenamiento...");
        }
        draw_text(ui, ui->font_sm, prog_line, x + 16, y + 38, COL_MUTED, w - 32);
        draw_scan_progress_bar(r, x + 16, y + 60, w - 32, 8, accent, scanned, total);

        int cy = y + h / 2 - 20;
        draw_orbital_spinner(r, x + w / 2, cy - 30, 22, accent);
        draw_text_centered(ui, ui->font_md,
                           stage[0] ? stage : ((side == PV_SIDE_SD) ? "Escaneando microSD..." : "Escaneando USB..."),
                           x + w / 2, cy + 14, COL_TEXT);
        if (item[0]) {
            draw_text_centered(ui, ui->font_sm, item, x + w / 2, cy + 42, COL_MUTED);
        }
        return;
    }

    if (pane->available) {
        if (side_scanning) {
            char upd[64];
            if (total > 0) snprintf(upd, sizeof(upd), "Actualizando %u/%u...", scanned, total);
            else           snprintf(upd, sizeof(upd), "Actualizando...");
            draw_text_right(ui, ui->font_sm, upd, x + w - 16, y + 14, accent);
        } else {
            char count_buf[64];
            snprintf(count_buf, sizeof(count_buf), "%u app%s", pane->app_count, pane->app_count == 1 ? "" : "s");
            draw_text_right(ui, ui->font_md, count_buf, x + w - 16, y + 12, COL_TEXT);
        }

        char free_s[32], tot_s[32], space_line[128];
        pv_format_bytes(pane->free_bytes, free_s, sizeof(free_s));
        pv_format_bytes(pane->total_bytes, tot_s, sizeof(tot_s));
        snprintf(space_line, sizeof(space_line), "Libre: %s / %s   |   Ocultas: %u (<filtro), %u sist.",
                 free_s, tot_s, pane->hidden_small_count, pane->hidden_protected_count);
        draw_text(ui, ui->font_sm, space_line, x + 16, y + 38, COL_MUTED, w - 32);

        int bar_x = x + 16, bar_y = y + 60, bar_w = w - 32, bar_h = 8;
        if (side_scanning) {
            draw_scan_progress_bar(r, bar_x, bar_y, bar_w, bar_h, accent, scanned, total);
        } else {
            draw_rect_fill(r, bar_x, bar_y, bar_w, bar_h, COL_CARD);
            if (pane->total_bytes > 0) {
                u64 used = (pane->total_bytes > pane->free_bytes) ? (pane->total_bytes - pane->free_bytes) : 0;
                double pct = (double)used / (double)pane->total_bytes;
                if (pct > 1.0) pct = 1.0;
                int fill_w = (int)(bar_w * pct);
                SDL_Color bar_col = (pct > 0.90) ? COL_RED : (pct > 0.75 ? COL_AMBER : accent);
                draw_rect_fill(r, bar_x, bar_y, fill_w, bar_h, bar_col);
            }
        }
    } else if (pane->has_fat32_rejected_usb) {
        draw_text(ui, ui->font_sm, "Unidad FAT32 detectada (requiere exFAT o NTFS).", x + 16, y + 40, COL_AMBER, w - 32);
    } else {
        draw_text(ui, ui->font_sm, "Esperando unidad USB (exFAT / NTFS)...", x + 16, y + 40, COL_DIM, w - 32);
        if (side_scanning) {
            draw_scan_progress_bar(r, x + 16, y + 60, w - 32, 8, accent, scanned, total);
        }
    }

    /* Empty states */
    if (!pane->available) {
        int cy = y + h / 2 - 48;
        if (pane->has_fat32_rejected_usb) {
            draw_text_centered(ui, ui->font_lg, "USB en FAT32 no compatible", x + w / 2, cy, COL_AMBER);
            draw_text_centered(ui, ui->font_sm, "StratosNX CFW requiere exFAT (lectura/escritura) o NTFS (lectura).", x + w / 2, cy + 36, COL_MUTED);
            if (pane->fat32_usb_name[0]) {
                char dn[128];
                snprintf(dn, sizeof(dn), "Dispositivo: %.96s", pane->fat32_usb_name);
                draw_text_centered(ui, ui->font_sm, dn, x + w / 2, cy + 62, COL_DIM);
            }
        } else {
            draw_text_centered(ui, ui->font_lg, "Sin unidad USB conectada", x + w / 2, cy, COL_MUTED);
            draw_text_centered(ui, ui->font_sm, "Conecta un pendrive o disco USB (exFAT / NTFS) al dock o por OTG.", x + w / 2, cy + 36, COL_DIM);
            draw_text_centered(ui, ui->font_sm, "Se detectara automaticamente al conectarlo.", x + w / 2, cy + 60, COL_DIM);
        }
        return;
    }

    if (pane->app_count == 0) {
        int cy = y + h / 2 - 45;
        draw_text_centered(ui, ui->font_lg, "No hay apps elegibles aqui", x + w / 2, cy, COL_MUTED);
        char hint[128];
        snprintf(hint, sizeof(hint), "Filtro activo: %s (%u ocultas por tamano)",
                 pv_filter_label(ui->filter_mode), pane->hidden_small_count);
        draw_text_centered(ui, ui->font_sm, hint, x + w / 2, cy + 36, COL_DIM);
        draw_text_centered(ui, ui->font_sm, "Pulsa [-] para ajustar el tamano minimo si lo necesitas.", x + w / 2, cy + 60, COL_DIM);
        return;
    }

    /* App list */
    int list_y = y + 88;
    int row_h = 64;
    int row_gap = 6;
    int sel = ui->sel_idx[side];
    int scroll = ui->scroll_idx[side];
    SDL_Texture **icons = (side == PV_SIDE_SD) ? ui->sd_icons : ui->usb_icons;

    for (int vis = 0; vis < PV_VISIBLE_ROWS; vis++) {
        int idx = scroll + vis;
        if (idx >= (int)pane->app_count) break;

        const PvAppEntry *app = &pane->apps[idx];
        int ry = list_y + vis * (row_h + row_gap);
        int rx = x + 12;
        int rw = w - 24;
        bool is_sel = (active && idx == sel);

        draw_rect_fill(r, rx, ry, rw, row_h, is_sel ? COL_CARD_SEL : COL_CARD);
        if (is_sel) {
            draw_rect_outline(r, rx, ry, rw, row_h, accent, 2);
            draw_rect_fill(r, rx, ry, 5, row_h, accent);
        } else {
            draw_rect_outline(r, rx, ry, rw, row_h, COL_BORDER, 1);
        }

        int ix = rx + 12;
        int iy = ry + 7;
        int idim = 50;
        if (icons[idx]) {
            SDL_Rect idst = { ix, iy, idim, idim };
            SDL_RenderCopy(r, icons[idx], NULL, &idst);
            draw_rect_outline(r, ix, iy, idim, idim, COL_BORDER, 1);
        } else {
            draw_rect_fill(r, ix, iy, idim, idim, accent_dk);
            draw_rect_outline(r, ix, iy, idim, idim, accent, 1);
            draw_text_centered(ui, ui->font_sm, "NRO", ix + idim / 2, iy + 16, COL_TEXT);
        }

        int tx = ix + idim + 12;
        int max_title_w = rw - (tx - rx) - 125;
        draw_text(ui, ui->font_md, app->display_name, tx, ry + 8, COL_TEXT, max_title_w);

        char sub[256];
        if (app->is_directory) {
            snprintf(sub, sizeof(sub), "/switch/%.140s  •  %u arch.%s%s",
                     app->entry_name, app->file_count,
                     app->version[0] ? "  •  v" : "", app->version);
        } else {
            snprintf(sub, sizeof(sub), "/switch/%.140s  •  NRO unico%s%s",
                     app->entry_name,
                     app->version[0] ? "  •  v" : "", app->version);
        }
        draw_text(ui, ui->font_sm, sub, tx, ry + 34, COL_MUTED, max_title_w + 15);

        char sz_s[32];
        pv_format_bytes(app->total_bytes, sz_s, sizeof(sz_s));
        draw_text_right(ui, ui->font_md, sz_s, rx + rw - 14, ry + 10, is_sel ? accent : COL_TEXT);

        if (app->exists_on_other) {
            draw_text_right(ui, ui->font_sm, "En ambos", rx + rw - 14, ry + 36, COL_AMBER);
        } else {
            draw_text_right(ui, ui->font_sm, (side == PV_SIDE_SD) ? "Solo SD" : "Solo USB",
                            rx + rw - 14, ry + 36, COL_DIM);
        }
    }

    if (pane->app_count > PV_VISIBLE_ROWS) {
        int sb_x = x + w - 7;
        int sb_y = list_y;
        int sb_h = PV_VISIBLE_ROWS * (row_h + row_gap) - row_gap;
        draw_rect_fill(r, sb_x, sb_y, 4, sb_h, COL_CARD);
        int thumb_h = (sb_h * PV_VISIBLE_ROWS) / (int)pane->app_count;
        if (thumb_h < 28) thumb_h = 28;
        int max_scroll = (int)pane->app_count - PV_VISIBLE_ROWS;
        int thumb_y = sb_y + ((sb_h - thumb_h) * scroll) / (max_scroll > 0 ? max_scroll : 1);
        draw_rect_fill(r, sb_x, thumb_y, 4, thumb_h, accent);
    }
}

static void render_footer(PvUiContext *ui) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, PV_WIN_H - 52, PV_WIN_W, 52, COL_BAR);
    draw_rect_fill(r, 0, PV_WIN_H - 52, PV_WIN_W, 1, COL_BORDER);

    const char *hints = "[A] Mover app    [Izq/Der] Cambiar Panel    [X] Re-escanear    [Y] Expulsar USB    [-] Filtro    [L/R] Otra USB    [+] Salir";
    draw_text_centered(ui, ui->font_sm, hints, PV_WIN_W / 2, PV_WIN_H - 35, COL_MUTED);
}

static void render_confirm_modal(PvUiContext *ui, const PvStoragePane *sd_pane, const PvStoragePane *usb_pane) {
    SDL_Renderer *r = ui->renderer;
    const PvStoragePane *src_pane = (ui->active_side == PV_SIDE_SD) ? sd_pane : usb_pane;
    const PvStoragePane *dst_pane = (ui->active_side == PV_SIDE_SD) ? usb_pane : sd_pane;
    int sel = ui->sel_idx[ui->active_side];
    if (sel < 0 || sel >= (int)src_pane->app_count) return;
    const PvAppEntry *app = &src_pane->apps[sel];
    const PvValidationReport *val = &ui->validation;
    SDL_Texture *icon = (ui->active_side == PV_SIDE_SD) ? ui->sd_icons[sel] : ui->usb_icons[sel];

    draw_rect_fill(r, 0, 0, PV_WIN_W, PV_WIN_H, (SDL_Color){ 5, 10, 20, 210 });

    int mw = 780, mh = 470;
    int mx = (PV_WIN_W - mw) / 2;
    int my = (PV_WIN_H - mh) / 2;
    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, val->can_transfer ? COL_CYAN : COL_RED, 2);

    draw_rect_fill(r, mx + 2, my + 2, mw - 4, 92, COL_BAR);
    draw_rect_fill(r, mx + 2, my + 94, mw - 4, 1, COL_BORDER);

    if (icon) {
        SDL_Rect idst = { mx + 20, my + 14, 64, 64 };
        SDL_RenderCopy(r, icon, NULL, &idst);
        draw_rect_outline(r, mx + 20, my + 14, 64, 64, COL_BORDER, 1);
    } else {
        draw_rect_fill(r, mx + 20, my + 14, 64, 64, COL_CYAN_DARK);
        draw_text_centered(ui, ui->font_md, "NRO", mx + 52, my + 34, COL_TEXT);
    }

    draw_text(ui, ui->font_lg, app->display_name, mx + 100, my + 14, COL_TEXT, mw - 120);
    char dir_line[256], sz_s[32];
    pv_format_bytes(app->total_bytes, sz_s, sizeof(sz_s));
    const char *src_lbl = (ui->active_side == PV_SIDE_SD) ? "microSD" : src_pane->mount_root;
    const char *dst_lbl = (ui->active_side == PV_SIDE_SD)
        ? (dst_pane->available ? dst_pane->mount_root : "USB (no conectado)")
        : "microSD";
    snprintf(dir_line, sizeof(dir_line), "%s  -->  %s   |   %s  (%u archivos)",
             src_lbl, dst_lbl, sz_s, app->file_count);
    draw_text(ui, ui->font_md, dir_line, mx + 100, my + 48, COL_CYAN, mw - 120);

    int cy = my + 112;
    draw_text(ui, ui->font_md, "Validaciones previas a la transferencia:", mx + 24, cy, COL_MUTED, 0);
    cy += 34;

    struct { bool ok; char line[192]; } checks[4];
    char free_s[32], need_s[32], maxf_s[32];
    pv_format_bytes(val->available_bytes, free_s, sizeof(free_s));
    pv_format_bytes(val->required_bytes, need_s, sizeof(need_s));
    pv_format_bytes(val->max_file_bytes, maxf_s, sizeof(maxf_s));

    checks[0].ok = val->usb_ready && val->dest_writable && !val->needs_package3_update;
    if (val->needs_package3_update) {
        snprintf(checks[0].line, sizeof(checks[0].line),
                 "Requiere package3 actualizado (@SdRaw) para mover USB -> SD");
    } else if (checks[0].ok) {
        snprintf(checks[0].line, sizeof(checks[0].line),
                 "Origen y destino listos con permiso de lectura/escritura");
    } else {
        snprintf(checks[0].line, sizeof(checks[0].line),
                 "Origen o destino no disponible / en modo solo lectura");
    }

    checks[1].ok = val->space_ok;
    snprintf(checks[1].line, sizeof(checks[1].line),
             "Espacio libre en destino: %s (requiere %s incl. 32 MB margen)", free_s, need_s);

    checks[2].ok = val->fat32_ok;
    snprintf(checks[2].line, sizeof(checks[2].line),
             val->fat32_ok ? "Compatibilidad de tamano de archivo OK (mayor: %s)"
                           : "Archivo mayor (%s) supera el limite de 4 GB de FAT32", maxf_s);

    checks[3].ok = val->not_protected;
    snprintf(checks[3].line, sizeof(checks[3].line),
             "App segura para transferir (no es herramienta critica del CFW)");

    for (int i = 0; i < 4; i++) {
        SDL_Color mark_col = checks[i].ok ? COL_EMERALD : COL_RED;
        draw_rect_fill(r, mx + 24, cy, mw - 48, 34, COL_CARD);
        draw_rect_fill(r, mx + 24, cy, 4, 34, mark_col);
        draw_text(ui, ui->font_md, checks[i].ok ? "[OK]" : "[X]", mx + 36, cy + 6, mark_col, 0);
        draw_text(ui, ui->font_sm, checks[i].line, mx + 92, cy + 8, COL_TEXT, mw - 130);
        cy += 42;
    }

    if (!val->can_transfer) {
        draw_rect_fill(r, mx + 24, cy + 6, mw - 48, 44, COL_RED_BG);
        draw_rect_outline(r, mx + 24, cy + 6, mw - 48, 44, COL_RED, 1);
        draw_text(ui, ui->font_sm, val->blocking_reason, mx + 38, cy + 19, COL_TEXT, mw - 76);
    } else if (val->dest_exists) {
        draw_rect_fill(r, mx + 24, cy + 6, mw - 48, 44, COL_AMBER_BG);
        draw_rect_outline(r, mx + 24, cy + 6, mw - 48, 44, COL_AMBER, 1);
        draw_text(ui, ui->font_sm, val->warning_msg, mx + 38, cy + 19, COL_AMBER, mw - 76);
    } else {
        draw_text(ui, ui->font_sm,
                  "Se verificara el 100% de los archivos en destino antes de eliminar el origen (evita duplicados).",
                  mx + 26, cy + 18, COL_MUTED, mw - 52);
    }

    int by = my + mh - 74;
    const char *btn_labels[2] = {
        "Mover (Transferir y liberar origen)",
        "Cancelar"
    };
    int bw[2] = { 340, 180 };
    int gap = 24;
    int total_bw = bw[0] + bw[1] + gap;
    int bx = mx + (mw - total_bw) / 2;

    for (int i = 0; i < 2; i++) {
        bool disabled = (!val->can_transfer && i == 0);
        bool sel_b = (ui->confirm_btn == i);
        SDL_Color bg = COL_DARK_BTN;
        SDL_Color bd = COL_BORDER;
        SDL_Color fg = disabled ? COL_DIM : COL_TEXT;

        if (!disabled && sel_b) {
            bg = (i == 0) ? COL_EMERALD_DK : COL_CARD_SEL;
            bd = (i == 0) ? COL_EMERALD : COL_TEXT;
        } else if (disabled && sel_b) {
            bd = COL_DIM;
        }

        draw_rect_fill(r, bx, by, bw[i], 48, bg);
        draw_rect_outline(r, bx, by, bw[i], 48, bd, sel_b ? 2 : 1);
        draw_text_centered(ui, ui->font_md, btn_labels[i], bx + bw[i] / 2, by + 13, fg);
        bx += bw[i] + gap;
    }
}

static void render_progress_modal(PvUiContext *ui, PvTransferState *transfer) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, PV_WIN_W, PV_WIN_H, (SDL_Color){ 5, 10, 20, 220 });

    PvTransferState snap;
    mutexLock(&transfer->lock);
    snap = *transfer;
    mutexUnlock(&transfer->lock);

    int mw = 740, mh = 320;
    int mx = (PV_WIN_W - mw) / 2;
    int my = (PV_WIN_H - mh) / 2;

    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, COL_CYAN, 2);

    char title[300];
    snprintf(title, sizeof(title), "%s: %.240s",
             (snap.mode == PV_TRANSFER_MOVE) ? "Moviendo app" : "Copiando app", snap.app_name);
    draw_text(ui, ui->font_lg, title, mx + 26, my + 22, COL_TEXT, mw - 52);
    draw_text(ui, ui->font_md, snap.status_msg, mx + 26, my + 58, COL_CYAN, mw - 52);

    double pct = 0.0;
    if (snap.total_bytes > 0) {
        pct = (double)snap.bytes_copied / (double)snap.total_bytes;
        if (pct > 1.0) pct = 1.0;
    }
    int bar_x = mx + 26, bar_y = my + 104, bar_w = mw - 52, bar_h = 28;
    draw_rect_fill(r, bar_x, bar_y, bar_w, bar_h, COL_CARD);
    draw_rect_fill(r, bar_x, bar_y, (int)(bar_w * pct), bar_h,
                   (snap.phase == PV_PHASE_VERIFYING) ? COL_EMERALD : COL_CYAN);
    draw_rect_outline(r, bar_x, bar_y, bar_w, bar_h, COL_BORDER, 1);

    char pct_s[16];
    snprintf(pct_s, sizeof(pct_s), "%.1f%%", pct * 100.0);
    draw_text_centered(ui, ui->font_md, pct_s, mx + mw / 2, bar_y + 3, COL_TEXT);

    char cop_s[32], tot_s[32], stats[192];
    pv_format_bytes(snap.bytes_copied, cop_s, sizeof(cop_s));
    pv_format_bytes(snap.total_bytes, tot_s, sizeof(tot_s));
    snprintf(stats, sizeof(stats), "%s / %s   •   %.1f MB/s   •   Archivos: %u / %u",
             cop_s, tot_s, snap.speed_mbps, snap.files_copied, snap.total_files);
    draw_text(ui, ui->font_md, stats, mx + 26, my + 150, COL_TEXT, mw - 52);

    char cur[300];
    snprintf(cur, sizeof(cur), "Archivo actual: %.240s", snap.current_file[0] ? snap.current_file : "...");
    draw_text(ui, ui->font_sm, cur, mx + 26, my + 188, COL_MUTED, mw - 52);

    draw_rect_fill(r, mx + 26, my + mh - 68, mw - 52, 42, COL_BAR);
    draw_rect_outline(r, mx + 26, my + mh - 68, mw - 52, 42, COL_BORDER, 1);
    draw_text_centered(ui, ui->font_sm,
                       snap.cancel_requested ? "Cancelando de forma segura... espera un momento."
                                             : "[B] Cancelar de forma segura (el origen permanece intacto)",
                       mx + mw / 2, my + mh - 56, snap.cancel_requested ? COL_AMBER : COL_MUTED);
}

static void render_result_modal(PvUiContext *ui) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, PV_WIN_W, PV_WIN_H, (SDL_Color){ 5, 10, 20, 210 });

    int mw = 640, mh = 250;
    int mx = (PV_WIN_W - mw) / 2;
    int my = (PV_WIN_H - mh) / 2;
    SDL_Color bd = ui->result_is_error ? COL_RED : COL_EMERALD;

    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, bd, 2);

    draw_text(ui, ui->font_lg, ui->result_title, mx + 28, my + 28, bd, mw - 56);
    draw_text(ui, ui->font_md, ui->result_body, mx + 28, my + 82, COL_TEXT, mw - 56);

    int bx = mx + (mw - 180) / 2;
    int by = my + mh - 70;
    draw_rect_fill(r, bx, by, 180, 44, ui->result_is_error ? COL_RED_BG : COL_EMERALD_DK);
    draw_rect_outline(r, bx, by, 180, 44, bd, 2);
    draw_text_centered(ui, ui->font_md, "[A] Aceptar", bx + 90, by + 11, COL_TEXT);
}

void pv_ui_render(PvUiContext *ui,
                  const PvStoragePane *sd_pane,
                  const PvStoragePane *usb_pane,
                  u32 usb_count,
                  PvScanStatus *scan_status,
                  PvTransferState *transfer) {
    ui->frame_counter++;

    SDL_Renderer *r = ui->renderer;
    set_color(r, COL_BG);
    SDL_RenderClear(r);

    PvScanSnap snap;
    memset(&snap, 0, sizeof(snap));
    if (scan_status) {
        mutexLock(&scan_status->lock);
        snap.active      = scan_status->active;
        snap.sd_active   = scan_status->sd_active;
        snap.usb_active  = scan_status->usb_active;
        snap.sd_scanned  = scan_status->sd_scanned;
        snap.sd_total    = scan_status->sd_total;
        snap.usb_scanned = scan_status->usb_scanned;
        snap.usb_total   = scan_status->usb_total;
        snprintf(snap.sd_stage, sizeof(snap.sd_stage), "%.127s", scan_status->sd_stage);
        snprintf(snap.sd_item, sizeof(snap.sd_item), "%.127s", scan_status->sd_item);
        snprintf(snap.usb_stage, sizeof(snap.usb_stage), "%.127s", scan_status->usb_stage);
        snprintf(snap.usb_item, sizeof(snap.usb_item), "%.127s", scan_status->usb_item);
        mutexUnlock(&scan_status->lock);
    }

    render_header(ui, usb_pane, usb_count, &snap);

    render_pane(ui, PV_SIDE_SD,  sd_pane,   20, 78, 604, 576, &snap);
    render_pane(ui, PV_SIDE_USB, usb_pane, 656, 78, 604, 576, &snap);

    draw_text_centered(ui, ui->font_lg,
                       (ui->active_side == PV_SIDE_SD) ? ">" : "<",
                       PV_WIN_W / 2, 348,
                       (ui->active_side == PV_SIDE_SD) ? COL_CYAN : COL_EMERALD);

    render_footer(ui);

    if (ui->toast_msg[0] && armGetSystemTick() < ui->toast_until_tick) {
        int tw = measure_text_w(ui, ui->font_md, ui->toast_msg) + 44;
        int tx = (PV_WIN_W - tw) / 2;
        int ty = 74;
        draw_rect_fill(r, tx, ty, tw, 40, COL_BAR);
        draw_rect_outline(r, tx, ty, tw, 40, COL_CYAN, 2);
        draw_text_centered(ui, ui->font_md, ui->toast_msg, PV_WIN_W / 2, ty + 9, COL_TEXT);
    }

    if (ui->modal == PV_MODAL_CONFIRM) {
        render_confirm_modal(ui, sd_pane, usb_pane);
    } else if (ui->modal == PV_MODAL_PROGRESS) {
        render_progress_modal(ui, transfer);
    } else if (ui->modal == PV_MODAL_RESULT) {
        render_result_modal(ui);
    }

    SDL_RenderPresent(r);
}
