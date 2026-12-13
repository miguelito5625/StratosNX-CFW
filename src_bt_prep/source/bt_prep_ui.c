/*
 * StratosBTPrep v2.0 - Modern 1280x720 SDL2 + SDL2_ttf Graphical Interface
 * License: GNU GPLv2
 */
#include "bt_prep_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* StratosNX Dark Theme Palette */
static const SDL_Color COL_BG          = {  10,  16,  28, 255 };
static const SDL_Color COL_HEADER      = {  14,  23,  40, 255 };
static const SDL_Color COL_FOOTER      = {  13,  20,  36, 255 };
static const SDL_Color COL_PANEL       = {  17,  27,  46, 255 };
static const SDL_Color COL_CARD        = {  22,  35,  58, 255 };
static const SDL_Color COL_BORDER      = {  42,  62,  96, 255 };

static const SDL_Color COL_CYAN        = {  34, 211, 238, 255 };
static const SDL_Color COL_CYAN_DARK   = {  14,  76, 102, 255 };
static const SDL_Color COL_BLUE        = {  59, 130, 246, 255 };
static const SDL_Color COL_BLUE_DARK   = {  22,  54, 112, 255 };
static const SDL_Color COL_GREEN       = {  16, 185, 129, 255 };
static const SDL_Color COL_GREEN_DARK  = {  12,  76,  56, 255 };
static const SDL_Color COL_AMBER       = { 245, 158,  11, 255 };
static const SDL_Color COL_AMBER_DARK  = {  76,  48,  10, 255 };
static const SDL_Color COL_RED         = { 244,  63,  94, 255 };
static const SDL_Color COL_RED_DARK    = {  94,  22,  38, 255 };

static const SDL_Color COL_TEXT        = { 242, 246, 252, 255 };
static const SDL_Color COL_SUBTEXT     = { 176, 192, 214, 255 };
static const SDL_Color COL_MUTED       = { 122, 140, 168, 255 };

static void set_col(SDL_Renderer *r, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
}

static void fill_rect(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    SDL_Rect rc = { x, y, w, h };
    set_col(r, c);
    SDL_RenderFillRect(r, &rc);
}

static void outline_rect(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c, int t) {
    set_col(r, c);
    for (int i = 0; i < t; i++) {
        SDL_Rect rc = { x + i, y + i, w - 2 * i, h - 2 * i };
        SDL_RenderDrawRect(r, &rc);
    }
}

static uint64_t hash_fnv(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static uint32_t pack_col(SDL_Color c) {
    return ((uint32_t)c.r << 24) | ((uint32_t)c.g << 16) | ((uint32_t)c.b << 8) | (uint32_t)c.a;
}

static BtTextCacheEntry *get_cached(BtPrepUi *ui, TTF_Font *font, const char *txt, SDL_Color c) {
    if (!ui || !font || !txt || !txt[0]) return NULL;
    size_t len = strlen(txt);
    if (len >= sizeof(ui->text_cache[0].text)) return NULL;

    uint32_t ck = pack_col(c);
    uint64_t h  = hash_fnv(txt);
    int empty_i = -1;
    int lru_i   = 0;
    uint32_t oldest = 0xFFFFFFFFu;

    for (int i = 0; i < BT_TEXT_CACHE_SIZE; i++) {
        BtTextCacheEntry *e = &ui->text_cache[i];
        if (e->tex) {
            if (e->font == font && e->color_key == ck && e->text_hash == h && strcmp(e->text, txt) == 0) {
                e->last_frame = ui->frame_counter;
                return e;
            }
            if (e->last_frame < oldest) {
                oldest = e->last_frame;
                lru_i = i;
            }
        } else if (empty_i < 0) {
            empty_i = i;
        }
    }

    int slot = (empty_i >= 0) ? empty_i : lru_i;
    BtTextCacheEntry *e = &ui->text_cache[slot];
    if (e->tex) {
        SDL_DestroyTexture(e->tex);
        e->tex = NULL;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, txt, c);
    if (!surf) return NULL;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (!tex) {
        SDL_FreeSurface(surf);
        return NULL;
    }

    e->font       = font;
    e->color_key  = ck;
    e->text_hash  = h;
    e->last_frame = ui->frame_counter;
    e->w          = surf->w;
    e->h          = surf->h;
    e->tex        = tex;
    memcpy(e->text, txt, len + 1);
    SDL_FreeSurface(surf);
    return e;
}

static void draw_text(BtPrepUi *ui, TTF_Font *f, const char *txt, int x, int y, SDL_Color c, int max_w) {
    if (!f || !txt || !txt[0]) return;
    BtTextCacheEntry *ce = get_cached(ui, f, txt, c);
    if (ce) {
        SDL_Rect src = { 0, 0, ce->w, ce->h };
        SDL_Rect dst = { x, y, ce->w, ce->h };
        if (max_w > 0 && dst.w > max_w) { src.w = max_w; dst.w = max_w; }
        SDL_RenderCopy(ui->renderer, ce->tex, &src, &dst);
        return;
    }
    SDL_Surface *surf = TTF_RenderUTF8_Blended(f, txt, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect src = { 0, 0, surf->w, surf->h };
        SDL_Rect dst = { x, y, surf->w, surf->h };
        if (max_w > 0 && dst.w > max_w) { src.w = max_w; dst.w = max_w; }
        SDL_RenderCopy(ui->renderer, tex, &src, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_wrapped(BtPrepUi *ui, TTF_Font *f, const char *txt, int x, int y, SDL_Color c, int wrap_w) {
    if (!f || !txt || !txt[0]) return;
    SDL_Surface *surf = TTF_RenderUTF8_Blended_Wrapped(f, txt, c, (Uint32)wrap_w);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect dst = { x, y, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_centered(BtPrepUi *ui, TTF_Font *f, const char *txt, int cx, int y, SDL_Color c) {
    if (!f || !txt || !txt[0]) return;
    BtTextCacheEntry *ce = get_cached(ui, f, txt, c);
    if (ce) {
        SDL_Rect dst = { cx - ce->w / 2, y, ce->w, ce->h };
        SDL_RenderCopy(ui->renderer, ce->tex, NULL, &dst);
        return;
    }
    int w = 0, h = 0;
    TTF_SizeUTF8(f, txt, &w, &h);
    draw_text(ui, f, txt, cx - w / 2, y, c, 0);
}

static int measure_w(BtPrepUi *ui, TTF_Font *f, const char *txt) {
    if (!f || !txt || !txt[0]) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(f, txt, &w, &h);
    (void)ui;
    return w;
}

static int draw_pill(BtPrepUi *ui, TTF_Font *f, const char *txt, int x, int y, int h,
                     SDL_Color bg, SDL_Color bd, SDL_Color fg) {
    int tw = measure_w(ui, f, txt);
    int w = tw + 22;
    fill_rect(ui->renderer, x, y, w, h, bg);
    outline_rect(ui->renderer, x, y, w, h, bd, 1);
    int th = TTF_FontHeight(f);
    draw_text(ui, f, txt, x + 11, y + (h - th) / 2, fg, 0);
    return w;
}

/* Draw crisp geometric Bluetooth rune icon inside a square badge */
static void draw_bt_icon(SDL_Renderer *r, int x, int y, int sz) {
    fill_rect(r, x, y, sz, sz, COL_BLUE_DARK);
    outline_rect(r, x, y, sz, sz, COL_CYAN, 2);
    int cx = x + sz / 2;
    int cy = y + sz / 2;
    int h  = sz / 2 - 8;
    int w  = sz / 4;
    set_col(r, COL_CYAN);
    for (int dx = -1; dx <= 1; dx++) {
        SDL_RenderDrawLine(r, cx + dx, cy - h, cx + dx, cy + h);
        SDL_RenderDrawLine(r, cx + dx, cy - h, cx + w + dx, cy - h / 2);
        SDL_RenderDrawLine(r, cx + w + dx, cy - h / 2, cx - w + dx, cy + h / 2);
        SDL_RenderDrawLine(r, cx - w + dx, cy - h / 2, cx + w + dx, cy + h / 2);
        SDL_RenderDrawLine(r, cx + w + dx, cy + h / 2, cx + dx, cy + h);
    }
}

static void draw_spinner(SDL_Renderer *r, int cx, int cy, int rad, SDL_Color base) {
    uint32_t t = SDL_GetTicks();
    double phase = (double)t * 0.007;
    for (int i = 0; i < 8; i++) {
        double a = phase + (double)i * (3.1415926535 * 2.0 / 8.0);
        int dx = (int)(cos(a) * rad);
        int dy = (int)(sin(a) * rad);
        double alpha = 0.20 + 0.80 * ((double)(i + 1) / 8.0);
        int sz = (i >= 5) ? 10 : 7;
        SDL_Color c = { base.r, base.g, base.b, (Uint8)(255.0 * alpha) };
        fill_rect(r, cx + dx - sz / 2, cy + dy - sz / 2, sz, sz, c);
    }
}

static void status_colors(BtStepStatus st, SDL_Color *accent, SDL_Color *bg, const char **label) {
    switch (st) {
    case BT_STEP_OK:
        *accent = COL_GREEN; *bg = COL_GREEN_DARK; *label = "OK";
        break;
    case BT_STEP_WARN:
        *accent = COL_AMBER; *bg = COL_AMBER_DARK; *label = "AVISO";
        break;
    case BT_STEP_ERROR:
        *accent = COL_RED; *bg = COL_RED_DARK; *label = "ERROR";
        break;
    case BT_STEP_RUNNING:
        *accent = COL_CYAN; *bg = COL_CYAN_DARK; *label = "...";
        break;
    default:
        *accent = COL_MUTED; *bg = COL_PANEL; *label = "PEND.";
        break;
    }
}

static TTF_Font *open_sys_font(const PlFontData *f, int pt) {
    SDL_RWops *rw = SDL_RWFromConstMem(f->address, (int)f->size);
    if (!rw) return NULL;
    return TTF_OpenFontRW(rw, 1, pt);
}

bool bt_prep_ui_init(BtPrepUi *ui) {
    memset(ui, 0, sizeof(*ui));

    if (SDL_Init(SDL_INIT_VIDEO) < 0)
        return false;
    if (TTF_Init() < 0) {
        SDL_Quit();
        return false;
    }

    ui->window = SDL_CreateWindow("StratosBTPrep", 0, 0, BT_WIN_W, BT_WIN_H, SDL_WINDOW_FULLSCREEN);
    if (!ui->window) {
        TTF_Quit();
        SDL_Quit();
        return false;
    }

    ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ui->renderer)
        ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_SOFTWARE);
    if (!ui->renderer) {
        SDL_DestroyWindow(ui->window);
        TTF_Quit();
        SDL_Quit();
        return false;
    }
    SDL_SetRenderDrawBlendMode(ui->renderer, SDL_BLENDMODE_BLEND);

    PlFontData std_font;
    if (R_SUCCEEDED(plGetSharedFontByType(&std_font, PlSharedFontType_Standard))) {
        ui->font_xl = open_sys_font(&std_font, 26);
        ui->font_lg = open_sys_font(&std_font, 20);
        ui->font_md = open_sys_font(&std_font, 16);
        ui->font_sm = open_sys_font(&std_font, 14);
        ui->font_xs = open_sys_font(&std_font, 12);
    }

    /* Precompute interactive button hitboxes (Right column bottom) */
    int bx = 816, bw = 412;
    ui->btn_rects[0] = (SDL_Rect){ bx, 450, bw, 58 };
    ui->btn_rects[1] = (SDL_Rect){ bx, 520, bw, 52 };
    ui->btn_rects[2] = (SDL_Rect){ bx, 584, bw, 46 };
    ui->modal_ok_rect = (SDL_Rect){ (BT_WIN_W - 240) / 2, 496, 240, 50 };

    return true;
}

void bt_prep_ui_exit(BtPrepUi *ui) {
    for (int i = 0; i < BT_TEXT_CACHE_SIZE; i++) {
        if (ui->text_cache[i].tex) {
            SDL_DestroyTexture(ui->text_cache[i].tex);
            ui->text_cache[i].tex = NULL;
        }
    }
    if (ui->font_xl) TTF_CloseFont(ui->font_xl);
    if (ui->font_lg) TTF_CloseFont(ui->font_lg);
    if (ui->font_md) TTF_CloseFont(ui->font_md);
    if (ui->font_sm) TTF_CloseFont(ui->font_sm);
    if (ui->font_xs) TTF_CloseFont(ui->font_xs);
    if (ui->renderer) SDL_DestroyRenderer(ui->renderer);
    if (ui->window) SDL_DestroyWindow(ui->window);
    TTF_Quit();
    SDL_Quit();
}

void bt_prep_ui_show_toast(BtPrepUi *ui, const char *msg, bool is_warn, bool is_err, uint32_t duration_ms) {
    if (!ui || !msg) return;
    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "%s", msg);
    ui->toast_is_warn  = is_warn;
    ui->toast_is_err   = is_err;
    ui->toast_until_ms = SDL_GetTicks() + duration_ms;
}

void bt_prep_ui_open_result_modal(BtPrepUi *ui) {
    if (ui) ui->show_modal = true;
}

static bool pt_in_rect(int x, int y, const SDL_Rect *rc) {
    return (x >= rc->x && x < rc->x + rc->w && y >= rc->y && y < rc->y + rc->h);
}

BtUiAction bt_prep_ui_hit_test(const BtPrepUi *ui, bool is_busy, int tx, int ty) {
    if (!ui || is_busy) return BT_ACT_NONE;
    if (ui->show_modal) {
        if (pt_in_rect(tx, ty, &ui->modal_ok_rect))
            return BT_ACT_DISMISS_MODAL;
        return BT_ACT_NONE;
    }
    if (pt_in_rect(tx, ty, &ui->btn_rects[0])) return BT_ACT_RUN_SYNC;
    if (pt_in_rect(tx, ty, &ui->btn_rects[1])) return BT_ACT_FORCE_HCD;
    if (pt_in_rect(tx, ty, &ui->btn_rects[2])) return BT_ACT_EXIT;
    return BT_ACT_NONE;
}

static void render_step_card(BtPrepUi *ui, int x, int y, int w, int h,
                             const char *title, BtStepStatus st,
                             const char *line1, const char *line2) {
    SDL_Renderer *r = ui->renderer;
    SDL_Color accent, bg;
    const char *badge = "";
    status_colors(st, &accent, &bg, &badge);

    fill_rect(r, x, y, w, h, COL_CARD);
    outline_rect(r, x, y, w, h, COL_BORDER, 1);
    /* Left color bar */
    fill_rect(r, x, y, 6, h, accent);

    draw_text(ui, ui->font_lg, title, x + 22, y + 14, COL_TEXT, w - 140);

    int pw = measure_w(ui, ui->font_sm, badge) + 22;
    draw_pill(ui, ui->font_sm, badge, x + w - pw - 18, y + 14, 28, bg, accent, accent);

    if (line1 && line1[0])
        draw_text(ui, ui->font_md, line1, x + 22, y + 52, COL_SUBTEXT, w - 42);
    if (line2 && line2[0])
        draw_text(ui, ui->font_sm, line2, x + 22, y + 82, COL_MUTED, w - 42);
}

static void render_header(BtPrepUi *ui, const BtPrepResult *res, bool is_busy) {
    SDL_Renderer *r = ui->renderer;
    fill_rect(r, 0, 0, BT_WIN_W, 82, COL_HEADER);
    fill_rect(r, 0, 81, BT_WIN_W, 2, COL_BORDER);

    draw_bt_icon(r, 34, 17, 48);
    draw_text(ui, ui->font_xl, "StratosBTPrep v2.0", 98, 13, COL_TEXT, 400);
    draw_text(ui, ui->font_sm, "Preparador de Controles Bluetooth para el Boot Menu de StratosNX", 98, 49, COL_MUTED, 620);

    /* Right global status pill */
    const char *st_txt = "INICIANDO...";
    SDL_Color fg = COL_CYAN, bg = COL_CYAN_DARK;
    if (is_busy) {
        st_txt = "SINCRONIZANDO...";
        fg = COL_CYAN; bg = COL_CYAN_DARK;
    } else if (res->has_run) {
        if (res->all_ok) {
            st_txt = "LISTO (4/4 VERIFICADO)";
            fg = COL_GREEN; bg = COL_GREEN_DARK;
        } else if (res->ready_basic) {
            st_txt = "LISTO (MODO SIN .HCD)";
            fg = COL_AMBER; bg = COL_AMBER_DARK;
        } else {
            st_txt = "ERROR / REVISAR";
            fg = COL_RED; bg = COL_RED_DARK;
        }
    }

    int pw = measure_w(ui, ui->font_md, st_txt) + 26;
    draw_pill(ui, ui->font_md, st_txt, BT_WIN_W - pw - 34, 22, 38, bg, fg, fg);
}

static void render_controllers_panel(BtPrepUi *ui, const BtPrepResult *res) {
    SDL_Renderer *r = ui->renderer;
    int px = 796, py = 104, pw = 450, ph = 316;
    fill_rect(r, px, py, pw, ph, COL_PANEL);
    outline_rect(r, px, py, pw, ph, COL_BORDER, 1);

    char hdr[64];
    snprintf(hdr, sizeof(hdr), "Controles Vinculados (%u)", res->total_entries);
    draw_text(ui, ui->font_lg, hdr, px + 20, py + 16, COL_TEXT, pw - 40);
    fill_rect(r, px + 18, py + 50, pw - 36, 1, COL_BORDER);

    if (!res->has_run) {
        draw_text(ui, ui->font_md, "Escaneando emparejamientos...", px + 20, py + 72, COL_MUTED, pw - 40);
        return;
    }

    if (res->total_entries == 0) {
        draw_text_wrapped(ui, ui->font_md,
                          "No se detectaron controles vinculados.\nEmpareja un Joy-Con o Pro Controller en Horizon OS y pulsa [A].",
                          px + 20, py + 74, COL_AMBER, pw - 40);
        return;
    }

    const int max_vis = 5;
    int start = ui->ctrl_scroll;
    if (start < 0) start = 0;
    if (start > (int)res->total_entries - max_vis)
        start = (int)res->total_entries - max_vis;
    if (start < 0) start = 0;

    int ry = py + 62;
    for (int i = 0; i < max_vis && (start + i) < (int)res->total_entries; i++) {
        const BtCtrlInfo *c = &res->controllers[start + i];
        fill_rect(r, px + 16, ry, pw - 32, 44, COL_CARD);
        outline_rect(r, px + 16, ry, pw - 32, 44, COL_BORDER, 1);

        const char *tag = "BT";
        SDL_Color tc = COL_MUTED, tbg = COL_PANEL;
        if (c->kind == BT_KIND_JOYCON_L)      { tag = "JC-L"; tc = COL_BLUE;  tbg = COL_BLUE_DARK; }
        else if (c->kind == BT_KIND_JOYCON_R) { tag = "JC-R"; tc = COL_RED;   tbg = COL_RED_DARK; }
        else if (c->kind == BT_KIND_PRO)      { tag = "PRO";  tc = COL_CYAN;  tbg = COL_CYAN_DARK; }
        else if (c->kind == BT_KIND_NINTENDO_OTHER) { tag = "NX"; tc = COL_GREEN; tbg = COL_GREEN_DARK; }

        draw_pill(ui, ui->font_xs, tag, px + 24, ry + 10, 24, tbg, tc, tc);

        char mac[24];
        snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 c->addr[0], c->addr[1], c->addr[2], c->addr[3], c->addr[4], c->addr[5]);

        draw_text(ui, ui->font_sm, c->name, px + 92, ry + 5, COL_TEXT, 224);
        draw_text(ui, ui->font_xs, mac,     px + 92, ry + 24, COL_MUTED, 224);

        const char *ktxt = c->has_key ? "KEY OK" : "SIN KEY";
        SDL_Color kfg = c->has_key ? COL_GREEN : COL_RED;
        SDL_Color kbg = c->has_key ? COL_GREEN_DARK : COL_RED_DARK;
        int kw = measure_w(ui, ui->font_xs, ktxt) + 18;
        draw_pill(ui, ui->font_xs, ktxt, px + pw - kw - 26, ry + 10, 24, kbg, kfg, kfg);

        ry += 50;
    }
}

static void render_action_buttons(BtPrepUi *ui, bool is_busy) {
    SDL_Renderer *r = ui->renderer;
    int px = 796, py = 434, pw = 450, ph = 216;
    fill_rect(r, px, py, pw, ph, COL_PANEL);
    outline_rect(r, px, py, pw, ph, COL_BORDER, 1);

    const char *labels[3] = {
        "[A]  Preparar y Sincronizar Todo",
        "[Y]  Forzar Extracción Firmware (.hcd)",
        "[+]  Salir al Menú Homebrew"
    };
    SDL_Color accents[3] = { COL_CYAN, COL_AMBER, COL_MUTED };
    SDL_Color fills[3]   = { COL_CYAN_DARK, COL_AMBER_DARK, COL_CARD };

    for (int i = 0; i < 3; i++) {
        const SDL_Rect *rc = &ui->btn_rects[i];
        bool sel = (!is_busy && !ui->show_modal && ui->selected_btn == i);
        SDL_Color bg = sel ? fills[i] : COL_CARD;
        SDL_Color bd = sel ? accents[i] : COL_BORDER;
        fill_rect(r, rc->x, rc->y, rc->w, rc->h, bg);
        outline_rect(r, rc->x, rc->y, rc->w, rc->h, bd, sel ? 2 : 1);
        if (sel) fill_rect(r, rc->x, rc->y, 6, rc->h, accents[i]);

        int th = TTF_FontHeight(ui->font_md);
        draw_text_centered(ui, ui->font_md, labels[i], rc->x + rc->w / 2, rc->y + (rc->h - th) / 2,
                           sel ? COL_TEXT : COL_SUBTEXT);
    }
}

static void render_busy_overlay(BtPrepUi *ui, int step, const char *stage) {
    SDL_Renderer *r = ui->renderer;
    fill_rect(r, 0, 0, BT_WIN_W, BT_WIN_H, (SDL_Color){ 4, 8, 18, 215 });

    int mw = 640, mh = 250;
    int mx = (BT_WIN_W - mw) / 2;
    int my = (BT_WIN_H - mh) / 2;

    fill_rect(r, mx, my, mw, mh, COL_PANEL);
    outline_rect(r, mx, my, mw, mh, COL_CYAN, 2);

    draw_spinner(r, mx + 64, my + 74, 24, COL_CYAN);
    draw_text(ui, ui->font_xl, "Preparando Bluetooth de StratosNX...", mx + 114, my + 48, COL_TEXT, mw - 140);
    draw_text(ui, ui->font_md, (stage && stage[0]) ? stage : "Ejecutando...", mx + 114, my + 86, COL_CYAN, mw - 140);

    /* 4-step progress bar */
    if (step < 1) step = 1;
    if (step > 4) step = 4;
    int bx = mx + 36, by = my + 148, bw = mw - 72, bh = 26;
    fill_rect(r, bx, by, bw, bh, COL_CARD);
    int fw = (bw - 4) * step / 4;
    fill_rect(r, bx + 2, by + 2, fw, bh - 4, COL_CYAN);
    outline_rect(r, bx, by, bw, bh, COL_BORDER, 1);

    char pct_s[48];
    snprintf(pct_s, sizeof(pct_s), "Paso %d de 4  (%d%%)", step, step * 25);
    draw_text_centered(ui, ui->font_sm, pct_s, mx + mw / 2, by + 38, COL_SUBTEXT);
}

static void render_result_modal(BtPrepUi *ui, const BtPrepResult *res) {
    SDL_Renderer *r = ui->renderer;
    fill_rect(r, 0, 0, BT_WIN_W, BT_WIN_H, (SDL_Color){ 4, 8, 18, 220 });

    int mw = 740, mh = 376;
    int mx = (BT_WIN_W - mw) / 2;
    int my = (BT_WIN_H - mh) / 2;

    SDL_Color bd = COL_GREEN, bg_btn = COL_GREEN_DARK;
    const char *icon_txt = "OK";
    if (res->has_error) {
        bd = COL_RED; bg_btn = COL_RED_DARK; icon_txt = "ERR";
    } else if (!res->all_ok) {
        bd = COL_AMBER; bg_btn = COL_AMBER_DARK; icon_txt = "AVISO";
    }

    fill_rect(r, mx, my, mw, mh, COL_PANEL);
    outline_rect(r, mx, my, mw, mh, bd, 2);
    fill_rect(r, mx, my, mw, 6, bd);

    int iw = draw_pill(ui, ui->font_md, icon_txt, mx + 30, my + 28, 34, bg_btn, bd, bd);
    draw_text(ui, ui->font_xl, res->summary_title, mx + 44 + iw, my + 28, COL_TEXT, mw - iw - 74);

    /* Mini 4-step status pills */
    const char *names[4] = { "INI", "MAC", "BD", "HCD" };
    BtStepStatus sts[4]  = { res->ini_status, res->bd_status, res->db_status, res->hcd_status };
    int sx = mx + 30;
    for (int i = 0; i < 4; i++) {
        SDL_Color a, b; const char *lbl = "";
        status_colors(sts[i], &a, &b, &lbl);
        char ptxt[32];
        snprintf(ptxt, sizeof(ptxt), "%s: %s", names[i], lbl);
        int w = draw_pill(ui, ui->font_sm, ptxt, sx, my + 82, 30, b, a, a);
        sx += w + 12;
    }

    draw_text_wrapped(ui, ui->font_md, res->summary_body, mx + 30, my + 132, COL_TEXT, mw - 60);

    fill_rect(r, mx + 30, my + 216, mw - 60, 66, COL_CARD);
    outline_rect(r, mx + 30, my + 216, mw - 60, 66, COL_BORDER, 1);
    draw_text_wrapped(ui, ui->font_sm, res->summary_hint, mx + 46, my + 230, COL_SUBTEXT, mw - 92);

    /* Confirm button */
    SDL_Rect okrc = { (BT_WIN_W - 240) / 2, my + mh - 70, 240, 48 };
    ui->modal_ok_rect = okrc;
    fill_rect(r, okrc.x, okrc.y, okrc.w, okrc.h, bg_btn);
    outline_rect(r, okrc.x, okrc.y, okrc.w, okrc.h, bd, 2);
    int th = TTF_FontHeight(ui->font_md);
    draw_text_centered(ui, ui->font_md, "[A]  Entendido", okrc.x + okrc.w / 2, okrc.y + (okrc.h - th) / 2, COL_TEXT);
}

static void render_footer(BtPrepUi *ui, const BtPrepResult *res) {
    SDL_Renderer *r = ui->renderer;
    fill_rect(r, 0, BT_WIN_H - 48, BT_WIN_W, 48, COL_FOOTER);
    fill_rect(r, 0, BT_WIN_H - 49, BT_WIN_W, 1, COL_BORDER);

    draw_text(ui, ui->font_sm,
              "[↑/↓] Navegar   •   [A] Sincronizar / Aceptar   •   [Y] Re-extraer .hcd   •   [+] Salir   •   Pantalla táctil activa",
              34, BT_WIN_H - 33, COL_MUTED, 980);

    char right[48];
    snprintf(right, sizeof(right), "Sync #%u", res->run_count);
    int rw = measure_w(ui, ui->font_sm, right);
    draw_text(ui, ui->font_sm, right, BT_WIN_W - rw - 34, BT_WIN_H - 33, COL_CYAN, 160);
}

void bt_prep_ui_render(BtPrepUi *ui, const BtPrepResult *res,
                       bool is_busy, int busy_step, const char *busy_stage) {
    ui->frame_counter++;
    SDL_Renderer *r = ui->renderer;

    set_col(r, COL_BG);
    SDL_RenderClear(r);

    render_header(ui, res, is_busy);

    /* Left column: 4 visual step cards */
    const int cx = 34, cw = 738, ch = 122, gap = 16;
    int cy = 104;

    render_step_card(ui, cx, cy, cw, ch,
                     "1. Configuración de Atmosphère (system_settings.ini)",
                     res->ini_status,
                     res->ini_msg[0] ? res->ini_msg : "Esperando verificación...",
                     "Archivo: sdmc:/atmosphere/config/system_settings.ini (respaldo .bak conservado)");
    cy += ch + gap;

    render_step_card(ui, cx, cy, cw, ch,
                     "2. Identidad Bluetooth de la Consola (host_info.bin)",
                     res->bd_status,
                     res->bd_msg[0] ? res->bd_msg : "Esperando lectura de set:cal...",
                     res->host_info_saved
                         ? "Metadatos con CRC32 guardados en sdmc:/StratosNX/bt/host_info.bin"
                         : "Pendiente guardar sdmc:/StratosNX/bt/host_info.bin");
    cy += ch + gap;

    render_step_card(ui, cx, cy, cw, ch,
                     "3. Base de Datos de Controles (bluetooth_devices.db)",
                     res->db_status,
                     res->db_msg[0] ? res->db_msg : "Esperando exportación desde Horizon OS...",
                     "Controles originales intactos; nunca se re-empareja ni sobrescribe nada en HOS");
    cy += ch + gap;

    render_step_card(ui, cx, cy, cw, ch,
                     "4. Firmware Broadcom BCM4356 (bcm4356.hcd)",
                     res->hcd_status,
                     res->hcd_msg[0] ? res->hcd_msg : "Esperando verificación de PatchRAM...",
                     res->hcd_diag[0] ? res->hcd_diag : "Extraído localmente desde tu consola (sin redistribuir blobs)");

    render_controllers_panel(ui, res);
    render_action_buttons(ui, is_busy);
    render_footer(ui, res);

    /* Toast banner */
    if (!is_busy && !ui->show_modal && ui->toast_msg[0] && SDL_GetTicks() < ui->toast_until_ms) {
        SDL_Color tc = ui->toast_is_err ? COL_RED : (ui->toast_is_warn ? COL_AMBER : COL_GREEN);
        int tw = measure_w(ui, ui->font_md, ui->toast_msg) + 46;
        if (tw > 900) tw = 900;
        int tx = (BT_WIN_W - tw) / 2;
        int ty = 90;
        fill_rect(r, tx, ty, tw, 40, COL_HEADER);
        outline_rect(r, tx, ty, tw, 40, tc, 2);
        draw_text_centered(ui, ui->font_md, ui->toast_msg, BT_WIN_W / 2, ty + 9, COL_TEXT);
    }

    if (is_busy) {
        render_busy_overlay(ui, busy_step, busy_stage);
    } else if (ui->show_modal) {
        render_result_modal(ui, res);
    }

    SDL_RenderPresent(r);
}
