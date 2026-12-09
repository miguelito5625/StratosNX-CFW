#include "sw_ui.h"
#include "sw_storage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SW_WIN_W        1280
#define SW_WIN_H        720
#define SW_VISIBLE_ROWS 7

static const SDL_Color COL_BG          = { 11,  18,  32, 255 };
static const SDL_Color COL_BAR         = { 15,  26,  46, 255 };
static const SDL_Color COL_PANEL       = { 17,  28,  48, 255 };
static const SDL_Color COL_CARD        = { 23,  37,  63, 255 };
static const SDL_Color COL_CARD_SEL    = { 35,  50,  82, 255 };
static const SDL_Color COL_BORDER      = { 38,  58,  92, 255 };
static const SDL_Color COL_ROSE        = {244,  63,  94, 255 };
static const SDL_Color COL_ROSE_DARK   = {110,  22,  42, 255 };
static const SDL_Color COL_CYAN        = { 56, 189, 248, 255 };
static const SDL_Color COL_CYAN_DARK   = { 14,  84, 120, 255 };
static const SDL_Color COL_EMERALD     = { 16, 185, 129, 255 };
static const SDL_Color COL_EMERALD_DK  = { 12,  84,  62, 255 };
static const SDL_Color COL_AMBER       = {245, 158,  11, 255 };
static const SDL_Color COL_AMBER_BG    = { 68,  45,  12, 255 };
static const SDL_Color COL_TEXT        = {241, 245, 249, 255 };
static const SDL_Color COL_MUTED       = {148, 163, 184, 255 };
static const SDL_Color COL_DIM         = {100, 116, 139, 255 };
static const SDL_Color COL_DARK_BTN    = { 32,  46,  72, 255 };

static const SwCatalog *g_sort_cat = NULL;
static SwSortMode       g_sort_mode = SW_SORT_NAME;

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

static void draw_text(SDL_Renderer *r, TTF_Font *font, const char *text, int x, int y, SDL_Color c, int max_w) {
    if (!font || !text || !text[0]) return;
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, surf);
    if (tex) {
        SDL_Rect src = { 0, 0, surf->w, surf->h };
        SDL_Rect dst = { x, y, surf->w, surf->h };
        if (max_w > 0 && dst.w > max_w) {
            src.w = max_w;
            dst.w = max_w;
        }
        SDL_RenderCopy(r, tex, &src, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_centered(SDL_Renderer *r, TTF_Font *font, const char *text, int cx, int y, SDL_Color c) {
    if (!font || !text || !text[0]) return;
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, surf);
    if (tex) {
        SDL_Rect dst = { cx - surf->w / 2, y, surf->w, surf->h };
        SDL_RenderCopy(r, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_right(SDL_Renderer *r, TTF_Font *font, const char *text, int right_x, int y, SDL_Color c) {
    if (!font || !text || !text[0]) return;
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, surf);
    if (tex) {
        SDL_Rect dst = { right_x - surf->w, y, surf->w, surf->h };
        SDL_RenderCopy(r, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static int measure_text_w(TTF_Font *font, const char *text) {
    if (!font || !text || !text[0]) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(font, text, &w, &h);
    return w;
}

static int draw_pill(SDL_Renderer *r, TTF_Font *font, const char *text, int x, int y, int h, SDL_Color bg, SDL_Color border, SDL_Color fg) {
    int tw = measure_text_w(font, text);
    int w = tw + 20;
    draw_rect_fill(r, x, y, w, h, bg);
    draw_rect_outline(r, x, y, w, h, border, 1);
    int th = TTF_FontHeight(font);
    draw_text(r, font, text, x + 10, y + (h - th) / 2, fg, 0);
    return w;
}

static void draw_orbital_spinner(SDL_Renderer *r, int cx, int cy, int radius, SDL_Color base_col) {
    u32 ticks = SDL_GetTicks();
    double phase = (double)ticks * 0.0065;
    for (int i = 0; i < 8; i++) {
        double angle = phase + (double)i * (3.1415926535 * 2.0 / 8.0);
        int dx = (int)(cos(angle) * radius);
        int dy = (int)(sin(angle) * radius);
        double fade = 0.22 + 0.78 * ((double)(i + 1) / 8.0);
        int sz = (i >= 5) ? 9 : 6;
        SDL_Color c = { base_col.r, base_col.g, base_col.b, (Uint8)(255.0 * fade) };
        draw_rect_fill(r, cx + dx - sz / 2, cy + dy - sz / 2, sz, sz, c);
    }
}

static void draw_indeterminate_bar(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color accent) {
    draw_rect_fill(r, x, y, w, h, COL_CARD);
    draw_rect_outline(r, x, y, w, h, COL_BORDER, 1);
    u32 ticks = SDL_GetTicks();
    double t = (double)(ticks % 1600u) / 1600.0;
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

bool sw_ui_init(SwUiContext *ui) {
    memset(ui, 0, sizeof(*ui));
    ui->active_tab = SW_TAB_ALL;
    ui->sort_mode = SW_SORT_NAME;

    if (SDL_Init(SDL_INIT_VIDEO) < 0) return false;
    if (TTF_Init() < 0) {
        SDL_Quit();
        return false;
    }

    ui->window = SDL_CreateWindow(SW_APP_NAME, 0, 0, SW_WIN_W, SW_WIN_H, SDL_WINDOW_FULLSCREEN);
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

static void free_icons(SwUiContext *ui) {
    for (int i = 0; i < SW_MAX_APPS; i++) {
        if (ui->icons[i]) {
            SDL_DestroyTexture(ui->icons[i]);
            ui->icons[i] = NULL;
        }
    }
}

void sw_ui_exit(SwUiContext *ui) {
    free_icons(ui);
    if (ui->font_xl) TTF_CloseFont(ui->font_xl);
    if (ui->font_lg) TTF_CloseFont(ui->font_lg);
    if (ui->font_md) TTF_CloseFont(ui->font_md);
    if (ui->font_sm) TTF_CloseFont(ui->font_sm);
    if (ui->renderer) SDL_DestroyRenderer(ui->renderer);
    if (ui->window) SDL_DestroyWindow(ui->window);
    TTF_Quit();
    SDL_Quit();
}

void sw_ui_rebuild_icons(SwUiContext *ui, const SwCatalog *cat) {
    free_icons(ui);
    if (!cat) return;
    for (u32 i = 0; i < cat->total_count && i < SW_MAX_APPS; i++) {
        if (!cat->apps[i].has_icon) continue;
        SDL_Texture *tex = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_ABGR8888,
                                             SDL_TEXTUREACCESS_STATIC, SW_ICON_DIM, SW_ICON_DIM);
        if (tex) {
            SDL_UpdateTexture(tex, NULL, cat->apps[i].icon_rgba, SW_ICON_DIM * (int)sizeof(u32));
            ui->icons[i] = tex;
        }
    }
}

static int cmp_view_idx(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const SwAppEntry *ea = &g_sort_cat->apps[ia];
    const SwAppEntry *eb = &g_sort_cat->apps[ib];
    if (g_sort_mode == SW_SORT_SIZE) {
        if (eb->total_bytes > ea->total_bytes) return 1;
        if (eb->total_bytes < ea->total_bytes) return -1;
    }
    int c = strcasecmp(ea->display_name, eb->display_name);
    if (c != 0) return c;
    return (int)ea->location - (int)eb->location;
}

void sw_ui_clamp_selection(SwUiContext *ui) {
    if (ui->view_count <= 0) {
        ui->sel_idx = 0;
        ui->scroll_idx = 0;
        return;
    }
    if (ui->sel_idx >= ui->view_count) ui->sel_idx = ui->view_count - 1;
    if (ui->sel_idx < 0) ui->sel_idx = 0;
    if (ui->sel_idx < ui->scroll_idx) ui->scroll_idx = ui->sel_idx;
    if (ui->sel_idx >= ui->scroll_idx + SW_VISIBLE_ROWS) ui->scroll_idx = ui->sel_idx - SW_VISIBLE_ROWS + 1;
    int max_sc = ui->view_count - SW_VISIBLE_ROWS;
    if (max_sc < 0) max_sc = 0;
    if (ui->scroll_idx > max_sc) ui->scroll_idx = max_sc;
    if (ui->scroll_idx < 0) ui->scroll_idx = 0;
}

void sw_ui_rebuild_view(SwUiContext *ui, const SwCatalog *cat) {
    ui->view_count = 0;
    if (!cat) return;

    for (u32 i = 0; i < cat->total_count && i < SW_MAX_APPS; i++) {
        if (ui->active_tab == SW_TAB_SD  && cat->apps[i].location != SW_LOC_SD)  continue;
        if (ui->active_tab == SW_TAB_USB && cat->apps[i].location != SW_LOC_USB) continue;
        ui->view_indices[ui->view_count++] = (int)i;
    }

    if (ui->view_count > 1) {
        g_sort_cat = cat;
        g_sort_mode = ui->sort_mode;
        qsort(ui->view_indices, (size_t)ui->view_count, sizeof(int), cmp_view_idx);
    }
    sw_ui_clamp_selection(ui);
}

void sw_ui_show_toast(SwUiContext *ui, const char *msg, u32 duration_ms) {
    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "%.255s", msg);
    u64 freq = armGetSystemTickFreq();
    ui->toast_until_tick = armGetSystemTick() + (freq * duration_ms) / 1000ULL;
}

void sw_ui_show_result(SwUiContext *ui, bool is_error, const char *title, const char *body) {
    ui->result_is_error = is_error;
    snprintf(ui->result_title, sizeof(ui->result_title), "%.127s", title ? title : "");
    snprintf(ui->result_body, sizeof(ui->result_body), "%.383s", body ? body : "");
    ui->modal = SW_MODAL_RESULT;
}

static void render_header(SwUiContext *ui, const SwCatalog *cat, bool scanning) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, SW_WIN_W, 64, COL_BAR);
    draw_rect_fill(r, 0, 63, SW_WIN_W, 1, COL_BORDER);

    draw_rect_fill(r, 20, 14, 6, 36, COL_ROSE);
    draw_text(r, ui->font_xl, SW_APP_NAME, 36, 12, COL_TEXT, 0);
    draw_text(r, ui->font_sm, "v" SW_APP_VERSION "  •  Gestor y Eliminador de Apps /switch", 38, 42, COL_MUTED, 0);

    /* Right-side storage free-space pills */
    int rx = SW_WIN_W - 20;

    char usb_txt[128];
    SDL_Color u_bg, u_bd, u_fg;
    if (scanning && !ui->has_scanned_once) {
        snprintf(usb_txt, sizeof(usb_txt), "USB: Detectando...");
        u_bg = COL_CARD; u_bd = COL_BORDER; u_fg = COL_MUTED;
    } else if (cat->usb_available) {
        char uf[32];
        sw_format_bytes(cat->usb_free_bytes, uf, sizeof(uf));
        snprintf(usb_txt, sizeof(usb_txt), "USB [%s]%s: %s libres",
                 cat->usb_fs_str, cat->usb_writable ? "" : " R/O", uf);
        u_bg = cat->usb_writable ? COL_EMERALD_DK : COL_AMBER_BG;
        u_bd = cat->usb_writable ? COL_EMERALD : COL_AMBER;
        u_fg = COL_TEXT;
    } else if (cat->has_fat32_rejected) {
        snprintf(usb_txt, sizeof(usb_txt), "USB FAT32 (usar exFAT)");
        u_bg = COL_AMBER_BG; u_bd = COL_AMBER; u_fg = COL_AMBER;
    } else {
        snprintf(usb_txt, sizeof(usb_txt), "USB: No conectado");
        u_bg = COL_CARD; u_bd = COL_BORDER; u_fg = COL_MUTED;
    }
    int uw = measure_text_w(ui->font_sm, usb_txt) + 20;
    rx -= uw;
    draw_pill(r, ui->font_sm, usb_txt, rx, 18, 28, u_bg, u_bd, u_fg);

    rx -= 12;
    char sd_txt[96];
    if (scanning && !ui->has_scanned_once) {
        snprintf(sd_txt, sizeof(sd_txt), "microSD: Escaneando...");
    } else {
        char sf[32];
        sw_format_bytes(cat->sd_free_bytes, sf, sizeof(sf));
        snprintf(sd_txt, sizeof(sd_txt), "microSD: %s libres", sf);
    }
    int sw_w = measure_text_w(ui->font_sm, sd_txt) + 20;
    rx -= sw_w;
    draw_pill(r, ui->font_sm, sd_txt, rx, 18, 28, COL_CYAN_DARK, COL_CYAN, COL_TEXT);
}

static void render_tabs_bar(SwUiContext *ui, const SwCatalog *cat) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 20, 76, SW_WIN_W - 40, 48, COL_PANEL);
    draw_rect_outline(r, 20, 76, SW_WIN_W - 40, 48, COL_BORDER, 1);

    char t_all[48], t_sd[48], t_usb[48];
    snprintf(t_all, sizeof(t_all), "Todas (%u)", cat->total_count);
    snprintf(t_sd,  sizeof(t_sd),  "microSD (%u)", cat->sd_count);
    snprintf(t_usb, sizeof(t_usb), "USB (%u)", cat->usb_count);

    const char *labels[3] = { t_all, t_sd, t_usb };
    SDL_Color active_bd[3] = { COL_ROSE, COL_CYAN, COL_EMERALD };
    SDL_Color active_bg[3] = { COL_ROSE_DARK, COL_CYAN_DARK, COL_EMERALD_DK };

    int x = 34;
    for (int i = 0; i < 3; i++) {
        bool act = ((int)ui->active_tab == i);
        int w = draw_pill(r, ui->font_md, labels[i], x, 84, 32,
                          act ? active_bg[i] : COL_CARD,
                          act ? active_bd[i] : COL_BORDER,
                          act ? COL_TEXT : COL_MUTED);
        x += w + 12;
    }

    char sort_txt[64];
    snprintf(sort_txt, sizeof(sort_txt), "[-] Orden: %s",
             (ui->sort_mode == SW_SORT_NAME) ? "Nombre (A-Z)" : "Tamano (Mayor)");
    int sw_w = measure_text_w(ui->font_sm, sort_txt) + 20;
    draw_pill(r, ui->font_sm, sort_txt, SW_WIN_W - 34 - sw_w, 86, 28, COL_CARD, COL_BORDER, COL_TEXT);
}

static void render_list(SwUiContext *ui, const SwCatalog *cat, bool initial_scanning) {
    SDL_Renderer *r = ui->renderer;
    int px = 20, py = 136, pw = SW_WIN_W - 40, ph = 520;
    draw_rect_fill(r, px, py, pw, ph, COL_PANEL);
    draw_rect_outline(r, px, py, pw, ph, COL_BORDER, 1);

    if (initial_scanning) {
        draw_orbital_spinner(r, SW_WIN_W / 2, py + ph / 2 - 42, 26, COL_ROSE);
        draw_text_centered(r, ui->font_lg, "Escaneando apps en microSD y USB...", SW_WIN_W / 2, py + ph / 2 + 8, COL_TEXT);
        draw_indeterminate_bar(r, SW_WIN_W / 2 - 220, py + ph / 2 + 48, 440, 12, COL_ROSE);
        return;
    }

    if (ui->view_count == 0) {
        int cy = py + ph / 2 - 32;
        if (ui->active_tab == SW_TAB_USB && !cat->usb_available) {
            draw_text_centered(r, ui->font_lg, "No hay unidad USB conectada", SW_WIN_W / 2, cy, COL_MUTED);
            draw_text_centered(r, ui->font_sm, "Conecta un almacenamiento USB (exFAT / NTFS) para listar sus apps.", SW_WIN_W / 2, cy + 36, COL_DIM);
        } else {
            draw_text_centered(r, ui->font_lg, "No se encontraron apps .nro en esta vista", SW_WIN_W / 2, cy, COL_MUTED);
            draw_text_centered(r, ui->font_sm, "Cambia de pestana con [L]/[R] o re-escanea con [X].", SW_WIN_W / 2, cy + 36, COL_DIM);
        }
        return;
    }

    int list_y = py + 12;
    int row_h = 64;
    int row_gap = 7;

    for (int vis = 0; vis < SW_VISIBLE_ROWS; vis++) {
        int vidx = ui->scroll_idx + vis;
        if (vidx >= ui->view_count) break;

        int cidx = ui->view_indices[vidx];
        const SwAppEntry *app = &cat->apps[cidx];
        bool is_sel = (vidx == ui->sel_idx);

        int rx = px + 14;
        int ry = list_y + vis * (row_h + row_gap);
        int rw = pw - 34;

        SDL_Color loc_col = (app->location == SW_LOC_SD) ? COL_CYAN : (app->writable ? COL_EMERALD : COL_AMBER);
        SDL_Color loc_bg  = (app->location == SW_LOC_SD) ? COL_CYAN_DARK : (app->writable ? COL_EMERALD_DK : COL_AMBER_BG);

        draw_rect_fill(r, rx, ry, rw, row_h, is_sel ? COL_CARD_SEL : COL_CARD);
        if (is_sel) {
            draw_rect_outline(r, rx, ry, rw, row_h, COL_ROSE, 2);
            draw_rect_fill(r, rx, ry, 5, row_h, COL_ROSE);
        } else {
            draw_rect_outline(r, rx, ry, rw, row_h, COL_BORDER, 1);
            draw_rect_fill(r, rx, ry, 4, row_h, loc_col);
        }

        /* Icon 50x50 */
        int ix = rx + 14;
        int iy = ry + 7;
        int idim = 50;
        if (ui->icons[cidx]) {
            SDL_Rect idst = { ix, iy, idim, idim };
            SDL_RenderCopy(r, ui->icons[cidx], NULL, &idst);
            draw_rect_outline(r, ix, iy, idim, idim, COL_BORDER, 1);
        } else {
            draw_rect_fill(r, ix, iy, idim, idim, loc_bg);
            draw_rect_outline(r, ix, iy, idim, idim, loc_col, 1);
            draw_text_centered(r, ui->font_sm, "NRO", ix + idim / 2, iy + 16, COL_TEXT);
        }

        /* Title + optional system/self tag */
        int tx = ix + idim + 14;
        int title_w = measure_text_w(ui->font_md, app->display_name);
        int max_tw = 560;
        if (title_w > max_tw) title_w = max_tw;
        draw_text(r, ui->font_md, app->display_name, tx, ry + 8, COL_TEXT, max_tw);

        if (app->is_self) {
            draw_pill(r, ui->font_sm, "En ejecucion", tx + title_w + 12, ry + 7, 22, COL_CARD, COL_CYAN, COL_CYAN);
        } else if (app->is_system_warning) {
            draw_pill(r, ui->font_sm, "Sistema / CFW", tx + title_w + 12, ry + 7, 22, COL_AMBER_BG, COL_AMBER, COL_AMBER);
        }

        /* Subtitle */
        char sub[256];
        if (app->is_directory) {
            snprintf(sub, sizeof(sub), "/switch/%.150s  •  %u archivo%s  •  Carpeta%s%s",
                     app->entry_name, app->file_count, app->file_count == 1 ? "" : "s",
                     app->version[0] ? "  •  v" : "", app->version);
        } else {
            snprintf(sub, sizeof(sub), "/switch/%.150s  •  Archivo .nro%s%s",
                     app->entry_name,
                     app->version[0] ? "  •  v" : "", app->version);
        }
        draw_text(r, ui->font_sm, sub, tx, ry + 35, COL_MUTED, 700);

        /* Prominent Storage Indicator Pill (microSD vs USB) */
        char loc_txt[48];
        if (app->location == SW_LOC_SD) {
            snprintf(loc_txt, sizeof(loc_txt), "microSD");
        } else if (app->writable) {
            snprintf(loc_txt, sizeof(loc_txt), "USB  [%s]", app->fs_type_str);
        } else {
            snprintf(loc_txt, sizeof(loc_txt), "USB  [%s R/O]", app->fs_type_str);
        }
        int pill_w = measure_text_w(ui->font_sm, loc_txt) + 20;
        int pill_x = rx + rw - 145 - pill_w;
        draw_pill(r, ui->font_sm, loc_txt, pill_x, ry + 18, 28, loc_bg, loc_col, COL_TEXT);

        /* Size right-aligned */
        char sz_s[32];
        sw_format_bytes(app->total_bytes, sz_s, sizeof(sz_s));
        draw_text_right(r, ui->font_md, sz_s, rx + rw - 16, ry + 20, is_sel ? COL_TEXT : COL_MUTED);
    }

    /* Scrollbar */
    if (ui->view_count > SW_VISIBLE_ROWS) {
        int sb_x = px + pw - 10;
        int sb_y = list_y;
        int sb_h = SW_VISIBLE_ROWS * (row_h + row_gap) - row_gap;
        draw_rect_fill(r, sb_x, sb_y, 5, sb_h, COL_CARD);
        int thumb_h = (sb_h * SW_VISIBLE_ROWS) / ui->view_count;
        if (thumb_h < 28) thumb_h = 28;
        int max_sc = ui->view_count - SW_VISIBLE_ROWS;
        int thumb_y = sb_y + ((sb_h - thumb_h) * ui->scroll_idx) / (max_sc > 0 ? max_sc : 1);
        draw_rect_fill(r, sb_x, thumb_y, 5, thumb_h, COL_ROSE);
    }
}

static void render_scanning_banner(SwUiContext *ui, SwScanStatus *scan_status) {
    SDL_Renderer *r = ui->renderer;
    char stage[128], item[128];
    u32 count = 0;

    mutexLock(&scan_status->lock);
    snprintf(stage, sizeof(stage), "%.127s", scan_status->stage_label);
    snprintf(item, sizeof(item), "%.127s", scan_status->current_item);
    count = scan_status->scanned_entries;
    mutexUnlock(&scan_status->lock);

    int bw = 560, bh = 136;
    int bx = (SW_WIN_W - bw) / 2;
    int by = (SW_WIN_H - bh) / 2;

    draw_rect_fill(r, bx, by, bw, bh, (SDL_Color){ 12, 22, 40, 240 });
    draw_rect_outline(r, bx, by, bw, bh, COL_ROSE, 2);

    draw_orbital_spinner(r, bx + 48, by + 56, 18, COL_ROSE);
    draw_text(r, ui->font_lg, stage[0] ? stage : "Escaneando almacenamientos...", bx + 88, by + 22, COL_TEXT, bw - 108);

    char sub[192];
    if (item[0]) {
        snprintf(sub, sizeof(sub), "%.100s   (%u analizadas)", item, count);
    } else {
        snprintf(sub, sizeof(sub), "Buscando todas las apps en microSD y USB...");
    }
    draw_text(r, ui->font_sm, sub, bx + 88, by + 56, COL_MUTED, bw - 108);
    draw_indeterminate_bar(r, bx + 24, by + 98, bw - 48, 12, COL_ROSE);
}

static void render_footer(SwUiContext *ui) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, SW_WIN_H - 52, SW_WIN_W, 52, COL_BAR);
    draw_rect_fill(r, 0, SW_WIN_H - 52, SW_WIN_W, 1, COL_BORDER);

    const char *hints = "[A] Eliminar app    [L/R] Filtrar (Todas / microSD / USB)    [-] Ordenar    [X] Re-escanear    [+] Salir";
    draw_text_centered(r, ui->font_sm, hints, SW_WIN_W / 2, SW_WIN_H - 35, COL_MUTED);
}

static void render_confirm_modal(SwUiContext *ui, const SwCatalog *cat) {
    if (ui->sel_idx < 0 || ui->sel_idx >= ui->view_count) return;
    int cidx = ui->view_indices[ui->sel_idx];
    const SwAppEntry *app = &cat->apps[cidx];

    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, SW_WIN_W, SW_WIN_H, (SDL_Color){ 5, 10, 20, 215 });

    int mw = 740, mh = 395;
    int mx = (SW_WIN_W - mw) / 2;
    int my = (SW_WIN_H - mh) / 2;

    bool can_delete = (!app->is_self && app->writable);
    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, can_delete ? COL_ROSE : COL_AMBER, 2);

    /* Header */
    draw_rect_fill(r, mx + 2, my + 2, mw - 4, 94, COL_BAR);
    draw_rect_fill(r, mx + 2, my + 96, mw - 4, 1, COL_BORDER);

    if (ui->icons[cidx]) {
        SDL_Rect idst = { mx + 22, my + 15, 64, 64 };
        SDL_RenderCopy(r, ui->icons[cidx], NULL, &idst);
        draw_rect_outline(r, mx + 22, my + 15, 64, 64, COL_BORDER, 1);
    } else {
        draw_rect_fill(r, mx + 22, my + 15, 64, 64, COL_ROSE_DARK);
        draw_text_centered(r, ui->font_md, "NRO", mx + 54, my + 35, COL_TEXT);
    }

    draw_text(r, ui->font_lg, "Confirmar eliminacion", mx + 104, my + 14, COL_ROSE, mw - 124);
    draw_text(r, ui->font_md, app->display_name, mx + 104, my + 48, COL_TEXT, mw - 270);

    /* Location pill in modal header */
    SDL_Color loc_col = (app->location == SW_LOC_SD) ? COL_CYAN : (app->writable ? COL_EMERALD : COL_AMBER);
    SDL_Color loc_bg  = (app->location == SW_LOC_SD) ? COL_CYAN_DARK : (app->writable ? COL_EMERALD_DK : COL_AMBER_BG);
    char loc_txt[48];
    if (app->location == SW_LOC_SD) snprintf(loc_txt, sizeof(loc_txt), "microSD");
    else snprintf(loc_txt, sizeof(loc_txt), "USB [%s]", app->fs_type_str);
    int lw = measure_text_w(ui->font_sm, loc_txt) + 20;
    draw_pill(r, ui->font_sm, loc_txt, mx + mw - 22 - lw, my + 34, 28, loc_bg, loc_col, COL_TEXT);

    /* Details */
    int cy = my + 114;
    char path_line[300], size_line[160], sz_s[32];
    sw_format_bytes(app->total_bytes, sz_s, sizeof(sz_s));
    snprintf(path_line, sizeof(path_line), "Ruta: %s/switch/%.180s",
             (app->location == SW_LOC_SD) ? "microSD:" : app->mount_root, app->entry_name);
    snprintf(size_line, sizeof(size_line), "Se eliminaran %u archivo%s y se liberaran %s.",
             app->file_count, app->file_count == 1 ? "" : "s", sz_s);

    draw_text(r, ui->font_md, path_line, mx + 26, cy, COL_TEXT, mw - 52);
    draw_text(r, ui->font_md, size_line, mx + 26, cy + 32, COL_MUTED, mw - 52);

    /* Warning / Block box */
    int wy = cy + 78;
    if (app->is_self) {
        draw_rect_fill(r, mx + 26, wy, mw - 52, 58, COL_AMBER_BG);
        draw_rect_outline(r, mx + 26, wy, mw - 52, 58, COL_AMBER, 1);
        draw_text(r, ui->font_md, "No se puede eliminar SwitchSweep NX mientras esta en ejecucion.", mx + 40, wy + 17, COL_AMBER, mw - 80);
    } else if (!app->writable) {
        draw_rect_fill(r, mx + 26, wy, mw - 52, 58, COL_AMBER_BG);
        draw_rect_outline(r, mx + 26, wy, mw - 52, 58, COL_AMBER, 1);
        draw_text(r, ui->font_md, "Unidad USB en solo lectura (NTFS): no se puede eliminar desde la consola.", mx + 40, wy + 17, COL_AMBER, mw - 80);
    } else if (app->is_system_warning) {
        draw_rect_fill(r, mx + 26, wy, mw - 52, 66, COL_AMBER_BG);
        draw_rect_outline(r, mx + 26, wy, mw - 52, 66, COL_AMBER, 2);
        draw_text(r, ui->font_md, "ATENCION: Esta es una app importante del sistema / CFW.", mx + 40, wy + 10, COL_AMBER, mw - 80);
        draw_text(r, ui->font_sm, "Eliminarla es permanente y puede afectar funciones del menu o CFW.", mx + 40, wy + 38, COL_TEXT, mw - 80);
    } else {
        draw_rect_fill(r, mx + 26, wy, mw - 52, 58, COL_CARD);
        draw_rect_outline(r, mx + 26, wy, mw - 52, 58, COL_BORDER, 1);
        draw_text(r, ui->font_sm, "Esta accion eliminara permanentemente la app seleccionada y no se puede deshacer.", mx + 40, wy + 19, COL_MUTED, mw - 80);
    }

    /* Buttons: 0 = Cancelar (default!), 1 = Eliminar definitivamente */
    int by = my + mh - 74;
    const char *btns[2] = { "Cancelar", "Eliminar definitivamente" };
    int bw[2] = { 190, 290 };
    int gap = 24;
    int bx = mx + (mw - (bw[0] + bw[1] + gap)) / 2;

    for (int i = 0; i < 2; i++) {
        bool disabled = (!can_delete && i == 1);
        bool sel_b = (ui->confirm_btn == i);
        SDL_Color bg = COL_DARK_BTN;
        SDL_Color bd = COL_BORDER;
        SDL_Color fg = disabled ? COL_DIM : COL_TEXT;

        if (!disabled && sel_b) {
            bg = (i == 1) ? COL_ROSE_DARK : COL_CARD_SEL;
            bd = (i == 1) ? COL_ROSE : COL_CYAN;
        }
        draw_rect_fill(r, bx, by, bw[i], 48, bg);
        draw_rect_outline(r, bx, by, bw[i], 48, bd, sel_b ? 2 : 1);
        draw_text_centered(r, ui->font_md, btns[i], bx + bw[i] / 2, by + 13, fg);
        bx += bw[i] + gap;
    }
}

static void render_deleting_modal(SwUiContext *ui, SwDeleteState *del_state) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, SW_WIN_W, SW_WIN_H, (SDL_Color){ 5, 10, 20, 220 });

    SwDeleteState snap;
    mutexLock(&del_state->lock);
    snap = *del_state;
    mutexUnlock(&del_state->lock);

    int mw = 680, mh = 260;
    int mx = (SW_WIN_W - mw) / 2;
    int my = (SW_WIN_H - mh) / 2;

    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, COL_ROSE, 2);

    char title[300];
    snprintf(title, sizeof(title), "Eliminando: %.220s", snap.app_name);
    draw_text(r, ui->font_lg, title, mx + 26, my + 24, COL_ROSE, mw - 52);

    double pct = (snap.total_files > 0) ? ((double)snap.files_deleted / (double)snap.total_files) : 0.0;
    if (pct > 1.0) pct = 1.0;

    int bx = mx + 26, by = my + 82, bw = mw - 52, bh = 28;
    draw_rect_fill(r, bx, by, bw, bh, COL_CARD);
    draw_rect_fill(r, bx, by, (int)(bw * pct), bh, COL_ROSE);
    draw_rect_outline(r, bx, by, bw, bh, COL_BORDER, 1);

    char stats[160], freed_s[32];
    sw_format_bytes(snap.bytes_freed, freed_s, sizeof(freed_s));
    snprintf(stats, sizeof(stats), "Archivos eliminados: %u / %u   •   Liberado: %s",
             snap.files_deleted, snap.total_files, freed_s);
    draw_text(r, ui->font_md, stats, mx + 26, my + 130, COL_TEXT, mw - 52);

    char cur[300];
    snprintf(cur, sizeof(cur), "Actual: %.220s", snap.current_file[0] ? snap.current_file : "...");
    draw_text(r, ui->font_sm, cur, mx + 26, my + 170, COL_MUTED, mw - 52);
}

static void render_result_modal(SwUiContext *ui) {
    SDL_Renderer *r = ui->renderer;
    draw_rect_fill(r, 0, 0, SW_WIN_W, SW_WIN_H, (SDL_Color){ 5, 10, 20, 215 });

    int mw = 640, mh = 240;
    int mx = (SW_WIN_W - mw) / 2;
    int my = (SW_WIN_H - mh) / 2;
    SDL_Color bd = ui->result_is_error ? COL_ROSE : COL_EMERALD;

    draw_rect_fill(r, mx, my, mw, mh, COL_PANEL);
    draw_rect_outline(r, mx, my, mw, mh, bd, 2);

    draw_text(r, ui->font_lg, ui->result_title, mx + 28, my + 28, bd, mw - 56);
    draw_text(r, ui->font_md, ui->result_body, mx + 28, my + 82, COL_TEXT, mw - 56);

    int bx = mx + (mw - 180) / 2;
    int by = my + mh - 68;
    draw_rect_fill(r, bx, by, 180, 44, ui->result_is_error ? COL_ROSE_DARK : COL_EMERALD_DK);
    draw_rect_outline(r, bx, by, 180, 44, bd, 2);
    draw_text_centered(r, ui->font_md, "[A] Aceptar", bx + 90, by + 11, COL_TEXT);
}

void sw_ui_render(SwUiContext *ui,
                  const SwCatalog *cat,
                  SwScanStatus *scan_status,
                  SwDeleteState *del_state) {
    SDL_Renderer *r = ui->renderer;
    set_color(r, COL_BG);
    SDL_RenderClear(r);

    bool scanning = false;
    if (scan_status) {
        mutexLock(&scan_status->lock);
        scanning = scan_status->active;
        mutexUnlock(&scan_status->lock);
    }

    render_header(ui, cat, scanning);
    render_tabs_bar(ui, cat);
    render_list(ui, cat, scanning && !ui->has_scanned_once);
    render_footer(ui);

    if (scanning && ui->modal == SW_MODAL_NONE) {
        render_scanning_banner(ui, scan_status);
    }

    if (ui->toast_msg[0] && armGetSystemTick() < ui->toast_until_tick) {
        int tw = measure_text_w(ui->font_md, ui->toast_msg) + 44;
        int tx = (SW_WIN_W - tw) / 2;
        int ty = 74;
        draw_rect_fill(r, tx, ty, tw, 40, COL_BAR);
        draw_rect_outline(r, tx, ty, tw, 40, COL_ROSE, 2);
        draw_text_centered(r, ui->font_md, ui->toast_msg, SW_WIN_W / 2, ty + 9, COL_TEXT);
    }

    if (ui->modal == SW_MODAL_CONFIRM) {
        render_confirm_modal(ui, cat);
    } else if (ui->modal == SW_MODAL_DELETING) {
        render_deleting_modal(ui, del_state);
    } else if (ui->modal == SW_MODAL_RESULT) {
        render_result_modal(ui);
    }

    SDL_RenderPresent(r);
}
