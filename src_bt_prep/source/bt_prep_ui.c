/*
 * StratosBTPrep v2.0 - Minimalist Modern 1280x720 SDL2 + SDL2_ttf Interface
 * License: GNU GPLv2
 */
#include "bt_prep_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* StratosNX Minimalist Dark Palette */
static const SDL_Color COL_BG_TOP      = {   7,  11,  20, 255 };
static const SDL_Color COL_BG_BOT      = {  11,  18,  32, 255 };
static const SDL_Color COL_ORB_FILL    = {  14,  23,  40, 240 };
static const SDL_Color COL_ORB_INNER   = {  22,  36,  62, 190 };
static const SDL_Color COL_TRACK       = {  28,  42,  68, 210 };

static const SDL_Color COL_PANEL_BG    = {  13,  21,  37, 246 };
static const SDL_Color COL_CARD_BG     = {  19,  31,  52, 245 };
static const SDL_Color COL_CARD_DARK   = {  10,  16,  29, 245 };
static const SDL_Color COL_BORDER      = {  44,  66, 102, 220 };
static const SDL_Color COL_BORDER_SOFT = {  34,  52,  82, 160 };

static const SDL_Color COL_CYAN        = {  34, 211, 238, 255 };
static const SDL_Color COL_CYAN_DARK   = {  14,  76, 102, 255 };
static const SDL_Color COL_SKY         = {  56, 189, 248, 255 };
static const SDL_Color COL_BLUE        = {  59, 130, 246, 255 };
static const SDL_Color COL_BLUE_DARK   = {  22,  54, 112, 255 };
static const SDL_Color COL_GREEN       = {  16, 185, 129, 255 };
static const SDL_Color COL_GREEN_MINT  = {  52, 211, 153, 255 };
static const SDL_Color COL_GREEN_DARK  = {  12,  76,  56, 255 };
static const SDL_Color COL_AMBER       = { 245, 158,  11, 255 };
static const SDL_Color COL_AMBER_DARK  = {  76,  48,  10, 255 };
static const SDL_Color COL_RED         = { 244,  63,  94, 255 };
static const SDL_Color COL_RED_SOFT    = { 251, 113, 133, 255 };
static const SDL_Color COL_RED_DARK    = {  94,  22,  38, 255 };

static const SDL_Color COL_WHITE       = { 248, 250, 255, 255 };
static const SDL_Color COL_TEXT        = { 238, 244, 252, 255 };
static const SDL_Color COL_SUBTEXT     = { 174, 192, 216, 255 };
static const SDL_Color COL_MUTED       = { 118, 138, 168, 255 };
static const SDL_Color COL_DARK_INK    = {   8,  15,  26, 255 };

/* ============================================================================
 * Math & Color Helpers
 * ============================================================================ */

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float ease_out_cubic(float t) {
    t = clampf(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

static float ease_out_back(float t) {
    t = clampf(t, 0.0f, 1.0f);
    const float c1 = 1.70158f;
    const float c3 = c1 + 1.0f;
    float x = t - 1.0f;
    return 1.0f + c3 * x * x * x + c1 * x * x;
}

static SDL_Color with_alpha(SDL_Color c, float mul) {
    float a = (float)c.a * clampf(mul, 0.0f, 1.0f);
    return (SDL_Color){ c.r, c.g, c.b, (Uint8)(a + 0.5f) };
}

static SDL_Color lerp_col(SDL_Color a, SDL_Color b, float t) {
    t = clampf(t, 0.0f, 1.0f);
    return (SDL_Color){
        (Uint8)((float)a.r + ((float)b.r - (float)a.r) * t + 0.5f),
        (Uint8)((float)a.g + ((float)b.g - (float)a.g) * t + 0.5f),
        (Uint8)((float)a.b + ((float)b.b - (float)a.b) * t + 0.5f),
        (Uint8)((float)a.a + ((float)b.a - (float)a.a) * t + 0.5f)
    };
}

static SDL_Color current_accent_color(const BtPrepUi *ui, Uint8 alpha) {
    return (SDL_Color){
        (Uint8)clampf(ui->accent_r, 0.0f, 255.0f),
        (Uint8)clampf(ui->accent_g, 0.0f, 255.0f),
        (Uint8)clampf(ui->accent_b, 0.0f, 255.0f),
        alpha
    };
}

static void target_accent_for_state(BtUiVisualState st, float *r, float *g, float *b) {
    switch (st) {
    case BT_VIS_RUNNING: *r = 56.0f;  *g = 189.0f; *b = 248.0f; break;
    case BT_VIS_SUCCESS: *r = 16.0f;  *g = 185.0f; *b = 129.0f; break;
    case BT_VIS_WARN:    *r = 245.0f; *g = 158.0f; *b = 11.0f;  break;
    case BT_VIS_ERROR:   *r = 244.0f; *g = 63.0f;  *b = 94.0f;  break;
    default:             *r = 34.0f;  *g = 211.0f; *b = 238.0f; break;
    }
}

/* ============================================================================
 * GPU-Accelerated Smooth Vector Primitives (SDL_RenderGeometry)
 * ============================================================================ */

static void fill_rect(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    if (c.a == 0 || w <= 0 || h <= 0) return;
    SDL_Rect rc = { x, y, w, h };
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(r, &rc);
}

static void draw_vgradient_rect(SDL_Renderer *r, float x, float y, float w, float h,
                                SDL_Color top, SDL_Color bot) {
    SDL_Vertex v[4] = {
        { { x,     y     }, top, { 0, 0 } },
        { { x + w, y     }, top, { 0, 0 } },
        { { x + w, y + h }, bot, { 0, 0 } },
        { { x,     y + h }, bot, { 0, 0 } },
    };
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_RenderGeometry(r, NULL, v, 4, idx, 6);
}

static void draw_radial_glow(SDL_Renderer *r, float cx, float cy, float radius, SDL_Color center_col) {
    if (center_col.a == 0 || radius <= 1.0f) return;
    enum { SEGS = 48 };
    SDL_Vertex v[SEGS + 2];
    int idx[SEGS * 3];

    SDL_Color edge = { center_col.r, center_col.g, center_col.b, 0 };
    v[0].position = (SDL_FPoint){ cx, cy };
    v[0].color    = center_col;
    v[0].tex_coord = (SDL_FPoint){ 0, 0 };

    for (int i = 0; i <= SEGS; i++) {
        float a = (float)i * (float)(2.0 * M_PI / SEGS);
        v[i + 1].position  = (SDL_FPoint){ cx + cosf(a) * radius, cy + sinf(a) * radius };
        v[i + 1].color     = edge;
        v[i + 1].tex_coord = (SDL_FPoint){ 0, 0 };
    }
    for (int i = 0; i < SEGS; i++) {
        idx[i * 3 + 0] = 0;
        idx[i * 3 + 1] = i + 1;
        idx[i * 3 + 2] = i + 2;
    }
    SDL_RenderGeometry(r, NULL, v, SEGS + 2, idx, SEGS * 3);
}

static void draw_filled_circle(SDL_Renderer *r, float cx, float cy, float radius, SDL_Color col) {
    if (col.a == 0 || radius <= 0.5f) return;
    int segs = (radius > 40.0f) ? 64 : ((radius > 12.0f) ? 36 : 20);
    if (segs > 64) segs = 64;

    SDL_Vertex v[66];
    int idx[64 * 3];

    v[0].position  = (SDL_FPoint){ cx, cy };
    v[0].color     = col;
    v[0].tex_coord = (SDL_FPoint){ 0, 0 };

    for (int i = 0; i <= segs; i++) {
        float a = (float)i * (float)(2.0 * M_PI / segs);
        v[i + 1].position  = (SDL_FPoint){ cx + cosf(a) * radius, cy + sinf(a) * radius };
        v[i + 1].color     = col;
        v[i + 1].tex_coord = (SDL_FPoint){ 0, 0 };
    }
    for (int i = 0; i < segs; i++) {
        idx[i * 3 + 0] = 0;
        idx[i * 3 + 1] = i + 1;
        idx[i * 3 + 2] = i + 2;
    }
    SDL_RenderGeometry(r, NULL, v, segs + 2, idx, segs * 3);

    /* Subtle 1.25px anti-aliased edge feather */
    if (radius >= 4.0f) {
        SDL_Vertex fv[130];
        int fidx[64 * 6];
        SDL_Color outer = { col.r, col.g, col.b, 0 };
        float r_out = radius + 1.25f;
        for (int i = 0; i <= segs; i++) {
            float a = (float)i * (float)(2.0 * M_PI / segs);
            float ca = cosf(a), sa = sinf(a);
            fv[i * 2 + 0].position  = (SDL_FPoint){ cx + ca * radius, cy + sa * radius };
            fv[i * 2 + 0].color     = col;
            fv[i * 2 + 0].tex_coord = (SDL_FPoint){ 0, 0 };
            fv[i * 2 + 1].position  = (SDL_FPoint){ cx + ca * r_out, cy + sa * r_out };
            fv[i * 2 + 1].color     = outer;
            fv[i * 2 + 1].tex_coord = (SDL_FPoint){ 0, 0 };
        }
        for (int i = 0; i < segs; i++) {
            int k = i * 2;
            fidx[i * 6 + 0] = k;
            fidx[i * 6 + 1] = k + 1;
            fidx[i * 6 + 2] = k + 2;
            fidx[i * 6 + 3] = k + 1;
            fidx[i * 6 + 4] = k + 3;
            fidx[i * 6 + 5] = k + 2;
        }
        SDL_RenderGeometry(r, NULL, fv, (segs + 1) * 2, fidx, segs * 6);
    }
}

static void draw_arc(SDL_Renderer *r, float cx, float cy, float r_in, float r_out,
                     float start_rad, float end_rad, int segs,
                     SDL_Color c_start, SDL_Color c_end) {
    if (segs < 4) segs = 4;
    if (segs > 96) segs = 96;
    if (r_out <= r_in || fabsf(end_rad - start_rad) < 0.0005f) return;

    SDL_Vertex v[194];
    int idx[96 * 6];

    for (int i = 0; i <= segs; i++) {
        float t = (float)i / (float)segs;
        float a = start_rad + (end_rad - start_rad) * t;
        float ca = cosf(a), sa = sinf(a);
        SDL_Color c = lerp_col(c_start, c_end, t);
        v[i * 2 + 0].position  = (SDL_FPoint){ cx + ca * r_in,  cy + sa * r_in };
        v[i * 2 + 0].color     = c;
        v[i * 2 + 0].tex_coord = (SDL_FPoint){ 0, 0 };
        v[i * 2 + 1].position  = (SDL_FPoint){ cx + ca * r_out, cy + sa * r_out };
        v[i * 2 + 1].color     = c;
        v[i * 2 + 1].tex_coord = (SDL_FPoint){ 0, 0 };
    }
    for (int i = 0; i < segs; i++) {
        int k = i * 2;
        idx[i * 6 + 0] = k;
        idx[i * 6 + 1] = k + 1;
        idx[i * 6 + 2] = k + 2;
        idx[i * 6 + 3] = k + 1;
        idx[i * 6 + 4] = k + 3;
        idx[i * 6 + 5] = k + 2;
    }
    SDL_RenderGeometry(r, NULL, v, (segs + 1) * 2, idx, segs * 6);
}

static void draw_ring(SDL_Renderer *r, float cx, float cy, float radius, float thickness, SDL_Color col) {
    if (col.a == 0 || thickness <= 0.1f) return;
    float r_in  = radius - thickness * 0.5f;
    float r_out = radius + thickness * 0.5f;
    if (r_in < 0.0f) r_in = 0.0f;
    int segs = (radius > 80.0f) ? 72 : 44;
    draw_arc(r, cx, cy, r_in, r_out, 0.0f, (float)(2.0 * M_PI), segs, col, col);
}

static void draw_capsule_line(SDL_Renderer *r, float x1, float y1, float x2, float y2,
                              float thickness, SDL_Color col) {
    if (col.a == 0 || thickness <= 0.2f) return;
    float dx = x2 - x1;
    float dy = y2 - y1;
    float len = sqrtf(dx * dx + dy * dy);
    float rad = thickness * 0.5f;

    if (len < 0.01f) {
        draw_filled_circle(r, x1, y1, rad, col);
        return;
    }

    float nx = -dy / len * rad;
    float ny =  dx / len * rad;

    SDL_Vertex v[4] = {
        { { x1 + nx, y1 + ny }, col, { 0, 0 } },
        { { x1 - nx, y1 - ny }, col, { 0, 0 } },
        { { x2 - nx, y2 - ny }, col, { 0, 0 } },
        { { x2 + nx, y2 + ny }, col, { 0, 0 } },
    };
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_RenderGeometry(r, NULL, v, 4, idx, 6);

    draw_filled_circle(r, x1, y1, rad, col);
    draw_filled_circle(r, x2, y2, rad, col);
}

static void draw_rounded_rect(SDL_Renderer *r, float x, float y, float w, float h,
                              float rad, SDL_Color col) {
    if (col.a == 0 || w <= 0.0f || h <= 0.0f) return;
    float max_r = (w < h ? w : h) * 0.5f;
    if (rad > max_r) rad = max_r;
    if (rad < 1.0f) {
        fill_rect(r, (int)x, (int)y, (int)w, (int)h, col);
        return;
    }

    /* 3 overlapping interior rects */
    fill_rect(r, (int)(x + rad), (int)y, (int)(w - 2.0f * rad + 0.5f), (int)h, col);
    fill_rect(r, (int)x, (int)(y + rad), (int)(rad + 1.0f), (int)(h - 2.0f * rad + 0.5f), col);
    fill_rect(r, (int)(x + w - rad - 0.5f), (int)(y + rad), (int)(rad + 1.0f), (int)(h - 2.0f * rad + 0.5f), col);

    /* 4 rounded corners using quarter-circle fans */
    const float corners[4][3] = {
        { x + w - rad, y + h - rad, 0.0f },
        { x + rad,     y + h - rad, (float)(M_PI * 0.5) },
        { x + rad,     y + rad,     (float)(M_PI) },
        { x + w - rad, y + rad,     (float)(M_PI * 1.5) },
    };
    enum { CSEGS = 10 };
    SDL_Vertex v[CSEGS + 2];
    int idx[CSEGS * 3];

    for (int c = 0; c < 4; c++) {
        float cx = corners[c][0], cy = corners[c][1], a0 = corners[c][2];
        v[0].position  = (SDL_FPoint){ cx, cy };
        v[0].color     = col;
        v[0].tex_coord = (SDL_FPoint){ 0, 0 };
        for (int i = 0; i <= CSEGS; i++) {
            float a = a0 + (float)i * (float)(M_PI * 0.5 / CSEGS);
            v[i + 1].position  = (SDL_FPoint){ cx + cosf(a) * rad, cy + sinf(a) * rad };
            v[i + 1].color     = col;
            v[i + 1].tex_coord = (SDL_FPoint){ 0, 0 };
        }
        for (int i = 0; i < CSEGS; i++) {
            idx[i * 3 + 0] = 0;
            idx[i * 3 + 1] = i + 1;
            idx[i * 3 + 2] = i + 2;
        }
        SDL_RenderGeometry(r, NULL, v, CSEGS + 2, idx, CSEGS * 3);
    }
}

static void draw_rounded_outline(SDL_Renderer *r, float x, float y, float w, float h,
                                 float rad, float thick, SDL_Color col) {
    if (col.a == 0 || w <= 0.0f || h <= 0.0f || thick <= 0.1f) return;
    float max_r = (w < h ? w : h) * 0.5f;
    if (rad > max_r) rad = max_r;

    /* Straight segments */
    fill_rect(r, (int)(x + rad), (int)y, (int)(w - 2.0f * rad + 0.5f), (int)(thick + 0.5f), col);
    fill_rect(r, (int)(x + rad), (int)(y + h - thick), (int)(w - 2.0f * rad + 0.5f), (int)(thick + 0.5f), col);
    fill_rect(r, (int)x, (int)(y + rad), (int)(thick + 0.5f), (int)(h - 2.0f * rad + 0.5f), col);
    fill_rect(r, (int)(x + w - thick), (int)(y + rad), (int)(thick + 0.5f), (int)(h - 2.0f * rad + 0.5f), col);

    /* 4 corner arcs */
    float r_in = rad - thick;
    if (r_in < 0.0f) r_in = 0.0f;
    draw_arc(r, x + w - rad, y + h - rad, r_in, rad, 0.0f, (float)(M_PI * 0.5), 10, col, col);
    draw_arc(r, x + rad,     y + h - rad, r_in, rad, (float)(M_PI * 0.5), (float)M_PI, 10, col, col);
    draw_arc(r, x + rad,     y + rad,     r_in, rad, (float)M_PI, (float)(M_PI * 1.5), 10, col, col);
    draw_arc(r, x + w - rad, y + rad,     r_in, rad, (float)(M_PI * 1.5), (float)(M_PI * 2.0), 10, col, col);
}

/* ============================================================================
 * Vector Icons (Bluetooth Rune, Animated Checkmark, Warning, Cross)
 * ============================================================================ */

static void draw_bt_rune(SDL_Renderer *r, float cx, float cy, float h_half, float thick, SDL_Color col) {
    float w = h_half * 0.52f;
    float mid_y = h_half * 0.48f;

    /* Main vertical spine */
    draw_capsule_line(r, cx, cy - h_half, cx, cy + h_half, thick, col);
    /* Upper triangle */
    draw_capsule_line(r, cx, cy - h_half, cx + w, cy - mid_y, thick, col);
    draw_capsule_line(r, cx + w, cy - mid_y, cx - w, cy + mid_y, thick, col);
    /* Lower triangle */
    draw_capsule_line(r, cx - w, cy - mid_y, cx + w, cy + mid_y, thick, col);
    draw_capsule_line(r, cx + w, cy + mid_y, cx, cy + h_half, thick, col);
}

static void draw_animated_check(SDL_Renderer *r, float cx, float cy, float scale,
                                float progress, SDL_Color col) {
    if (progress <= 0.01f) return;
    float thick = scale * 0.17f;

    float x0 = cx - scale * 0.46f, y0 = cy + scale * 0.04f;
    float x1 = cx - scale * 0.10f, y1 = cy + scale * 0.40f;
    float x2 = cx + scale * 0.50f, y2 = cy - scale * 0.34f;

    float p1 = ease_out_cubic(clampf(progress / 0.42f, 0.0f, 1.0f));
    float p2 = ease_out_cubic(clampf((progress - 0.38f) / 0.62f, 0.0f, 1.0f));

    if (p1 > 0.0f) {
        draw_capsule_line(r, x0, y0, x0 + (x1 - x0) * p1, y0 + (y1 - y0) * p1, thick, col);
    }
    if (p2 > 0.0f) {
        draw_capsule_line(r, x1, y1, x1 + (x2 - x1) * p2, y1 + (y2 - y1) * p2, thick, col);
    }
}

static void draw_animated_warn(SDL_Renderer *r, float cx, float cy, float scale,
                               float progress, SDL_Color col) {
    if (progress <= 0.01f) return;
    float thick = scale * 0.19f;

    float p1 = ease_out_cubic(clampf(progress / 0.65f, 0.0f, 1.0f));
    float p2 = ease_out_back(clampf((progress - 0.55f) / 0.45f, 0.0f, 1.0f));

    float y_top = cy - scale * 0.48f;
    float y_bot = cy + scale * 0.14f;
    if (p1 > 0.0f) {
        draw_capsule_line(r, cx, y_top, cx, y_top + (y_bot - y_top) * p1, thick, col);
    }
    if (p2 > 0.0f) {
        draw_filled_circle(r, cx, cy + scale * 0.44f, thick * 0.56f * p2, col);
    }
}

static void draw_animated_cross(SDL_Renderer *r, float cx, float cy, float scale,
                                float progress, SDL_Color col) {
    if (progress <= 0.01f) return;
    float thick = scale * 0.17f;
    float d = scale * 0.40f;

    float p1 = ease_out_cubic(clampf(progress / 0.50f, 0.0f, 1.0f));
    float p2 = ease_out_cubic(clampf((progress - 0.45f) / 0.55f, 0.0f, 1.0f));

    if (p1 > 0.0f) {
        draw_capsule_line(r, cx - d, cy - d,
                          (cx - d) + (2.0f * d) * p1, (cy - d) + (2.0f * d) * p1, thick, col);
    }
    if (p2 > 0.0f) {
        draw_capsule_line(r, cx + d, cy - d,
                          (cx + d) - (2.0f * d) * p2, (cy - d) + (2.0f * d) * p2, thick, col);
    }
}

/* ============================================================================
 * Cached UTF-8 Text Rendering (with Smooth Alpha Modulation)
 * ============================================================================ */

static uint64_t hash_fnv(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static uint32_t pack_col_rgb(SDL_Color c) {
    return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

static BtTextCacheEntry *get_cached(BtPrepUi *ui, TTF_Font *font, const char *txt, SDL_Color c) {
    if (!ui || !font || !txt || !txt[0]) return NULL;
    size_t len = strlen(txt);
    if (len >= sizeof(ui->text_cache[0].text)) return NULL;

    uint32_t ck = pack_col_rgb(c);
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

    SDL_Color opaque = { c.r, c.g, c.b, 255 };
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, txt, opaque);
    if (!surf) return NULL;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (!tex) {
        SDL_FreeSurface(surf);
        return NULL;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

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

static int measure_w(TTF_Font *f, const char *txt) {
    if (!f || !txt || !txt[0]) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(f, txt, &w, &h);
    return w;
}

static void draw_text(BtPrepUi *ui, TTF_Font *f, const char *txt, int x, int y, SDL_Color c, int max_w) {
    if (!f || !txt || !txt[0] || c.a == 0) return;
    BtTextCacheEntry *ce = get_cached(ui, f, txt, c);
    if (ce) {
        SDL_SetTextureAlphaMod(ce->tex, c.a);
        SDL_Rect src = { 0, 0, ce->w, ce->h };
        SDL_Rect dst = { x, y, ce->w, ce->h };
        if (max_w > 0 && dst.w > max_w) { src.w = max_w; dst.w = max_w; }
        SDL_RenderCopy(ui->renderer, ce->tex, &src, &dst);
        return;
    }
    SDL_Color opaque = { c.r, c.g, c.b, 255 };
    SDL_Surface *surf = TTF_RenderUTF8_Blended(f, txt, opaque);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaMod(tex, c.a);
        SDL_Rect src = { 0, 0, surf->w, surf->h };
        SDL_Rect dst = { x, y, surf->w, surf->h };
        if (max_w > 0 && dst.w > max_w) { src.w = max_w; dst.w = max_w; }
        SDL_RenderCopy(ui->renderer, tex, &src, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_centered(BtPrepUi *ui, TTF_Font *f, const char *txt, int cx, int y, SDL_Color c) {
    if (!f || !txt || !txt[0] || c.a == 0) return;
    BtTextCacheEntry *ce = get_cached(ui, f, txt, c);
    if (ce) {
        SDL_SetTextureAlphaMod(ce->tex, c.a);
        SDL_Rect dst = { cx - ce->w / 2, y, ce->w, ce->h };
        SDL_RenderCopy(ui->renderer, ce->tex, NULL, &dst);
        return;
    }
    int w = measure_w(f, txt);
    draw_text(ui, f, txt, cx - w / 2, y, c, 0);
}

static void draw_text_wrapped_centered(BtPrepUi *ui, TTF_Font *f, const char *txt,
                                       int cx, int cy_center, SDL_Color c, int wrap_w) {
    if (!f || !txt || !txt[0] || c.a == 0) return;
    SDL_Color opaque = { c.r, c.g, c.b, 255 };
    SDL_Surface *surf = TTF_RenderUTF8_Blended_Wrapped(f, txt, opaque, (Uint32)wrap_w);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaMod(tex, c.a);
        SDL_Rect dst = { cx - surf->w / 2, cy_center - surf->h / 2, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static void draw_text_wrapped(BtPrepUi *ui, TTF_Font *f, const char *txt,
                              int x, int y, SDL_Color c, int wrap_w) {
    if (!f || !txt || !txt[0] || c.a == 0) return;
    SDL_Color opaque = { c.r, c.g, c.b, 255 };
    SDL_Surface *surf = TTF_RenderUTF8_Blended_Wrapped(f, txt, opaque, (Uint32)wrap_w);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaMod(tex, c.a);
        SDL_Rect dst = { x, y, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

static int draw_pill(BtPrepUi *ui, TTF_Font *f, const char *txt, int x, int y, int h,
                     SDL_Color bg, SDL_Color bd, SDL_Color fg) {
    int tw = measure_w(f, txt);
    int w = tw + 22;
    float rad = (float)h * 0.45f;
    draw_rounded_rect(ui->renderer, (float)x, (float)y, (float)w, (float)h, rad, bg);
    draw_rounded_outline(ui->renderer, (float)x, (float)y, (float)w, (float)h, rad, 1.5f, bd);
    int th = TTF_FontHeight(f);
    draw_text(ui, f, txt, x + 11, y + (h - th) / 2, fg, 0);
    return w;
}

static void draw_switch_btn_badge(BtPrepUi *ui, float cx, float cy, float rad,
                                  const char *glyph, TTF_Font *font,
                                  SDL_Color bg, SDL_Color bd, SDL_Color fg) {
    draw_filled_circle(ui->renderer, cx, cy, rad, bg);
    if (bd.a > 0)
        draw_ring(ui->renderer, cx, cy, rad, 1.5f, bd);
    int gw = 0, gh = 0;
    TTF_SizeUTF8(font, glyph, &gw, &gh);
    draw_text(ui, font, glyph, (int)(cx - gw * 0.5f + 0.5f), (int)(cy - gh * 0.5f + 0.5f), fg, 0);
}

/* ============================================================================
 * Lifecycle & Animation Hooks
 * ============================================================================ */

static TTF_Font *open_sys_font(const PlFontData *f, int pt) {
    SDL_RWops *rw = SDL_RWFromConstMem(f->address, (int)f->size);
    if (!rw) return NULL;
    return TTF_OpenFontRW(rw, 1, pt);
}

static void init_ambient_particles(BtPrepUi *ui) {
    uint32_t seed = 0x51A705B7u;
    for (int i = 0; i < BT_AMBIENT_DOTS; i++) {
        seed = seed * 1664525u + 1013904223u;
        float rx = (float)(seed & 0xFFFFu) / 65535.0f;
        seed = seed * 1664525u + 1013904223u;
        float ry = (float)(seed & 0xFFFFu) / 65535.0f;
        seed = seed * 1664525u + 1013904223u;
        float rv = (float)(seed & 0xFFFFu) / 65535.0f;

        ui->ambient[i].x      = 80.0f + rx * (float)(BT_WIN_W - 160);
        ui->ambient[i].y      = 60.0f + ry * (float)(BT_WIN_H - 120);
        ui->ambient[i].vy     = -(8.0f + rv * 14.0f);
        ui->ambient[i].vx     = (rx - 0.5f) * 6.0f;
        ui->ambient[i].radius = 1.6f + rv * 2.4f;
        ui->ambient[i].alpha  = 0.10f + rv * 0.22f;
        ui->ambient[i].phase  = ry * (float)(2.0 * M_PI);
    }
}

static void trigger_burst(BtPrepUi *ui) {
    ui->burst_active = true;
    for (int i = 0; i < BT_BURST_PARTICLES; i++) {
        float base_a = (float)i * (float)(2.0 * M_PI / BT_BURST_PARTICLES);
        float jitter = ((i % 3) - 1) * 0.08f;
        ui->burst[i].angle    = base_a + jitter;
        ui->burst[i].speed    = 110.0f + (float)((i * 37) % 90);
        ui->burst[i].dist     = 118.0f;
        ui->burst[i].radius   = 2.6f + (float)(i % 3) * 1.1f;
        ui->burst[i].life     = 0.0f;
        ui->burst[i].max_life = 0.65f + (float)(i % 4) * 0.12f;
    }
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
        ui->font_hero = open_sys_font(&std_font, 32);
        ui->font_xl   = open_sys_font(&std_font, 26);
        ui->font_lg   = open_sys_font(&std_font, 20);
        ui->font_md   = open_sys_font(&std_font, 16);
        ui->font_sm   = open_sys_font(&std_font, 14);
        ui->font_xs   = open_sys_font(&std_font, 12);
    }

    ui->last_ticks_ms = SDL_GetTicks();
    ui->vis_state     = BT_VIS_IDLE;
    ui->pending_state = BT_VIS_IDLE;
    ui->accent_r      = (float)COL_CYAN.r;
    ui->accent_g      = (float)COL_CYAN.g;
    ui->accent_b      = (float)COL_CYAN.b;
    ui->log_follow_tail = true;

    /* Precompute touch hitboxes */
    ui->hero_cx    = BT_WIN_W / 2;
    ui->hero_cy    = 306;
    ui->hero_hit_r = 148;

    ui->hint_y_rect      = (SDL_Rect){ 34, BT_WIN_H - 60, 214, 42 };
    ui->hint_plus_rect   = (SDL_Rect){ BT_WIN_W - 156, BT_WIN_H - 60, 122, 42 };

    ui->panel_rect       = (SDL_Rect){ 44, 32, BT_WIN_W - 88, BT_WIN_H - 64 };
    ui->panel_tab0_rect  = (SDL_Rect){ 660, 48, 224, 38 };
    ui->panel_tab1_rect  = (SDL_Rect){ 896, 48, 178, 38 };
    ui->panel_close_rect = (SDL_Rect){ 1086, 48, 126, 38 };
    ui->panel_sync_rect  = (SDL_Rect){ 774, 570, 204, 42 };
    ui->panel_hcd_rect   = (SDL_Rect){ 990, 570, 204, 42 };

    init_ambient_particles(ui);
    return true;
}

void bt_prep_ui_exit(BtPrepUi *ui) {
    for (int i = 0; i < BT_TEXT_CACHE_SIZE; i++) {
        if (ui->text_cache[i].tex) {
            SDL_DestroyTexture(ui->text_cache[i].tex);
            ui->text_cache[i].tex = NULL;
        }
    }
    if (ui->font_hero) TTF_CloseFont(ui->font_hero);
    if (ui->font_xl)   TTF_CloseFont(ui->font_xl);
    if (ui->font_lg)   TTF_CloseFont(ui->font_lg);
    if (ui->font_md)   TTF_CloseFont(ui->font_md);
    if (ui->font_sm)   TTF_CloseFont(ui->font_sm);
    if (ui->font_xs)   TTF_CloseFont(ui->font_xs);
    if (ui->renderer)  SDL_DestroyRenderer(ui->renderer);
    if (ui->window)    SDL_DestroyWindow(ui->window);
    TTF_Quit();
    SDL_Quit();
}

void bt_prep_ui_notify_start(BtPrepUi *ui) {
    if (!ui) return;
    ui->vis_state        = BT_VIS_RUNNING;
    ui->finish_pending   = false;
    ui->display_progress = 0.0f;
    ui->target_progress  = 0.14f;
    ui->press_anim       = 1.0f;
    ui->ripple_anim      = 0.001f;
    ui->result_anim      = 0.0f;
    ui->shake_anim       = 0.0f;
    ui->burst_active     = false;
    ui->log_follow_tail  = true;
}

void bt_prep_ui_notify_finished(BtPrepUi *ui, const BtPrepResult *res) {
    if (!ui || !res) return;
    if (res->all_ok) {
        ui->pending_state = BT_VIS_SUCCESS;
    } else if (res->ready_basic) {
        ui->pending_state = BT_VIS_WARN;
    } else {
        ui->pending_state = BT_VIS_ERROR;
    }
    ui->target_progress = 1.0f;
    ui->finish_pending  = true;
}

void bt_prep_ui_toggle_panel(BtPrepUi *ui) {
    if (!ui) return;
    ui->show_tech_panel = !ui->show_tech_panel;
}

void bt_prep_ui_set_panel_open(BtPrepUi *ui, bool open) {
    if (!ui) return;
    ui->show_tech_panel = open;
}

static bool pt_in_rect(int x, int y, const SDL_Rect *rc) {
    return (x >= rc->x && x < rc->x + rc->w && y >= rc->y && y < rc->y + rc->h);
}

BtUiAction bt_prep_ui_hit_test(const BtPrepUi *ui, bool is_busy, int tx, int ty) {
    if (!ui) return BT_ACT_NONE;

    if (ui->show_tech_panel) {
        if (!pt_in_rect(tx, ty, &ui->panel_rect) || pt_in_rect(tx, ty, &ui->panel_close_rect))
            return BT_ACT_TOGGLE_PANEL;
        if (pt_in_rect(tx, ty, &ui->panel_tab0_rect))
            return BT_ACT_PANEL_TAB_STATUS;
        if (pt_in_rect(tx, ty, &ui->panel_tab1_rect))
            return BT_ACT_PANEL_TAB_LOGS;
        if (!is_busy && ui->panel_tab == 0) {
            if (pt_in_rect(tx, ty, &ui->panel_sync_rect)) return BT_ACT_RUN_SYNC;
            if (pt_in_rect(tx, ty, &ui->panel_hcd_rect))  return BT_ACT_FORCE_HCD;
        }
        return BT_ACT_NONE;
    }

    if (pt_in_rect(tx, ty, &ui->hint_y_rect))
        return BT_ACT_TOGGLE_PANEL;
    if (pt_in_rect(tx, ty, &ui->hint_plus_rect))
        return BT_ACT_EXIT;

    if (!is_busy) {
        float dx = (float)(tx - ui->hero_cx);
        float dy = (float)(ty - ui->hero_cy);
        if (dx * dx + dy * dy <= (float)(ui->hero_hit_r * ui->hero_hit_r))
            return BT_ACT_RUN_SYNC;
    }
    return BT_ACT_NONE;
}

/* ============================================================================
 * Per-Frame Animation Update (60 FPS dt-independent)
 * ============================================================================ */

static void update_animations(BtPrepUi *ui, bool is_busy, int busy_step, float dt) {
    ui->time_sec += dt;

    /* Smooth orbit spin */
    float spin_speed = (ui->vis_state == BT_VIS_RUNNING) ? 2.45f : 0.35f;
    ui->orbit_angle += dt * spin_speed;
    if (ui->orbit_angle > (float)(2.0 * M_PI))
        ui->orbit_angle -= (float)(2.0 * M_PI);

    /* Tactile press spring decay */
    if (ui->press_anim > 0.0f) {
        ui->press_anim -= dt * 3.4f;
        if (ui->press_anim < 0.0f) ui->press_anim = 0.0f;
    }

    /* Expanding press/completion ripple */
    if (ui->ripple_anim > 0.0f) {
        ui->ripple_anim += dt * 1.45f;
        if (ui->ripple_anim >= 1.0f) ui->ripple_anim = 0.0f;
    }

    /* Running progress ring smoothing */
    if (ui->vis_state == BT_VIS_RUNNING) {
        if (!ui->finish_pending && is_busy) {
            static const float step_targets[5] = { 0.14f, 0.24f, 0.50f, 0.76f, 0.93f };
            int st = busy_step;
            if (st < 1) st = 1;
            if (st > 4) st = 4;
            if (step_targets[st] > ui->target_progress)
                ui->target_progress = step_targets[st];
            /* Subtle continuous micro-creep up to next cap so motion feels alive */
            float cap = (st < 4) ? (step_targets[st] + 0.06f) : 0.96f;
            if (ui->target_progress < cap)
                ui->target_progress += dt * 0.03f;
        }

        float rate = ui->finish_pending ? 8.5f : 3.6f;
        ui->display_progress += (ui->target_progress - ui->display_progress) * (1.0f - expf(-rate * dt));
        if (ui->finish_pending && ui->display_progress >= 0.985f) {
            ui->display_progress = 1.0f;
            ui->finish_pending   = false;
            ui->vis_state        = ui->pending_state;
            ui->result_anim      = 0.0f;
            ui->ripple_anim      = 0.001f;
            if (ui->vis_state == BT_VIS_SUCCESS) {
                trigger_burst(ui);
            } else if (ui->vis_state == BT_VIS_ERROR) {
                ui->shake_anim = 1.0f;
            }
        }
    } else if (ui->vis_state == BT_VIS_SUCCESS ||
               ui->vis_state == BT_VIS_WARN ||
               ui->vis_state == BT_VIS_ERROR) {
        if (ui->result_anim < 1.0f) {
            ui->result_anim += dt * 1.75f;
            if (ui->result_anim > 1.0f) ui->result_anim = 1.0f;
        }
    }

    /* Horizontal error shake decay */
    if (ui->shake_anim > 0.0f) {
        ui->shake_anim -= dt * 1.9f;
        if (ui->shake_anim < 0.0f) ui->shake_anim = 0.0f;
    }

    /* Smooth accent color interpolation */
    float tr = 34.0f, tg = 211.0f, tb = 238.0f;
    target_accent_for_state(ui->vis_state, &tr, &tg, &tb);
    float c_ease = 1.0f - expf(-6.5f * dt);
    ui->accent_r += (tr - ui->accent_r) * c_ease;
    ui->accent_g += (tg - ui->accent_g) * c_ease;
    ui->accent_b += (tb - ui->accent_b) * c_ease;

    /* Technical panel smooth slide/fade transition */
    float p_target = ui->show_tech_panel ? 1.0f : 0.0f;
    float p_step = dt * 4.8f;
    if (ui->panel_anim < p_target) {
        ui->panel_anim += p_step;
        if (ui->panel_anim > 1.0f) ui->panel_anim = 1.0f;
    } else if (ui->panel_anim > p_target) {
        ui->panel_anim -= p_step;
        if (ui->panel_anim < 0.0f) ui->panel_anim = 0.0f;
    }

    /* Ambient floating particles */
    for (int i = 0; i < BT_AMBIENT_DOTS; i++) {
        ui->ambient[i].y += ui->ambient[i].vy * dt;
        ui->ambient[i].x += ui->ambient[i].vx * dt;
        if (ui->ambient[i].y < -12.0f) {
            ui->ambient[i].y = (float)BT_WIN_H + 12.0f;
        }
        if (ui->ambient[i].x < -12.0f) ui->ambient[i].x = (float)BT_WIN_W + 12.0f;
        if (ui->ambient[i].x > (float)BT_WIN_W + 12.0f) ui->ambient[i].x = -12.0f;
    }

    /* Celebration burst particles */
    if (ui->burst_active) {
        bool any_alive = false;
        for (int i = 0; i < BT_BURST_PARTICLES; i++) {
            ui->burst[i].life += dt;
            if (ui->burst[i].life < ui->burst[i].max_life) {
                float decay = 1.0f - (ui->burst[i].life / ui->burst[i].max_life);
                ui->burst[i].dist += ui->burst[i].speed * decay * dt;
                any_alive = true;
            }
        }
        if (!any_alive) ui->burst_active = false;
    }
}

/* ============================================================================
 * Main Screen: Minimalist Atmospheric Canvas + Central Hero Element
 * ============================================================================ */

static const char *friendly_step_caption(int step) {
    switch (step) {
    case 1: return "Verificando configuración...";
    case 2: return "Identificando consola...";
    case 3: return "Sincronizando controles...";
    case 4: return "Preparando firmware Bluetooth...";
    default: return "Preparando Bluetooth...";
    }
}

static void render_background(BtPrepUi *ui) {
    SDL_Renderer *r = ui->renderer;
    draw_vgradient_rect(r, 0.0f, 0.0f, (float)BT_WIN_W, (float)BT_WIN_H, COL_BG_TOP, COL_BG_BOT);

    /* Breathing atmospheric radial halo centered behind the hero element */
    float breath = 0.5f + 0.5f * sinf(ui->time_sec * 1.6f);
    float glow_r = 350.0f + breath * 36.0f;
    Uint8 glow_a = (Uint8)(32.0f + breath * 14.0f);
    if (ui->vis_state == BT_VIS_RUNNING) {
        glow_r = 385.0f + sinf(ui->time_sec * 3.4f) * 24.0f;
        glow_a = 48;
    }
    draw_radial_glow(r, (float)ui->hero_cx, (float)ui->hero_cy, glow_r, current_accent_color(ui, glow_a));

    /* Whisper-subtle floating ambient dust */
    SDL_Color accent = current_accent_color(ui, 255);
    for (int i = 0; i < BT_AMBIENT_DOTS; i++) {
        float twinkle = 0.55f + 0.45f * sinf(ui->time_sec * 1.5f + ui->ambient[i].phase);
        SDL_Color dc = with_alpha(accent, ui->ambient[i].alpha * twinkle);
        draw_filled_circle(r, ui->ambient[i].x, ui->ambient[i].y, ui->ambient[i].radius, dc);
    }
}

static void render_hero_center(BtPrepUi *ui, const BtPrepResult *res, int busy_step) {
    SDL_Renderer *r = ui->renderer;

    /* Elastic horizontal shake on error */
    float shake_x = 0.0f;
    if (ui->shake_anim > 0.0f) {
        float t_s = 1.0f - ui->shake_anim;
        shake_x = sinf(t_s * 34.0f) * expf(-t_s * 4.5f) * 16.0f;
    }

    float cx = (float)ui->hero_cx + shake_x;
    float cy = (float)ui->hero_cy;

    /* Tactile spring scale on button A press & gentle breathing in idle */
    float scale = 1.0f;
    if (ui->press_anim > 0.0f) {
        float p = 1.0f - ui->press_anim;
        scale = 1.0f - sinf(p * (float)M_PI) * 0.075f;
    } else if (ui->vis_state == BT_VIS_IDLE) {
        scale = 1.0f + sinf(ui->time_sec * 2.1f) * 0.014f;
    } else if (ui->vis_state == BT_VIS_SUCCESS && ui->result_anim < 0.7f) {
        float b = ease_out_back(clampf(ui->result_anim / 0.55f, 0.0f, 1.0f));
        scale = 0.94f + 0.06f * b;
    }

    float orb_r = 128.0f * scale;
    SDL_Color accent = current_accent_color(ui, 255);

    /* Expanding wave ripple on press / result transition */
    if (ui->ripple_anim > 0.0f) {
        float e = ease_out_cubic(ui->ripple_anim);
        float rip_r = orb_r + e * 125.0f;
        float rip_a = (1.0f - e) * 0.55f;
        draw_ring(r, cx, cy, rip_r, 3.0f * (1.0f - e * 0.6f), with_alpha(accent, rip_a));
    }

    /* Idle subtle sonar pulse inviting interaction */
    if (ui->vis_state == BT_VIS_IDLE) {
        float pulse = fmodf(ui->time_sec * 0.42f, 1.0f);
        float pe = ease_out_cubic(pulse);
        float pr = orb_r + 12.0f + pe * 78.0f;
        float pa = (1.0f - pe) * 0.26f;
        draw_ring(r, cx, cy, pr, 2.0f, with_alpha(accent, pa));

        /* Second subtle outer resting ring */
        float breath = 0.5f + 0.5f * sinf(ui->time_sec * 2.1f);
        draw_ring(r, cx, cy, orb_r + 15.0f, 1.8f, with_alpha(accent, 0.22f + breath * 0.20f));
    }

    /* Celebration burst particles (Success) */
    if (ui->burst_active) {
        for (int i = 0; i < BT_BURST_PARTICLES; i++) {
            if (ui->burst[i].life < ui->burst[i].max_life) {
                float frac = ui->burst[i].life / ui->burst[i].max_life;
                float alpha = (1.0f - frac) * 0.85f;
                float px = cx + cosf(ui->burst[i].angle) * ui->burst[i].dist;
                float py = cy + sinf(ui->burst[i].angle) * ui->burst[i].dist;
                SDL_Color pc = with_alpha(COL_GREEN_MINT, alpha);
                draw_filled_circle(r, px, py, ui->burst[i].radius * (1.0f - frac * 0.4f), pc);
            }
        }
    }

    /* Soft localized inner glow directly behind orb */
    draw_radial_glow(r, cx, cy, orb_r + 48.0f, with_alpha(accent, 0.22f));

    /* Central Glass Orb Body */
    draw_filled_circle(r, cx, cy, orb_r, COL_ORB_FILL);
    draw_radial_glow(r, cx, cy - orb_r * 0.32f, orb_r * 0.88f, with_alpha(COL_ORB_INNER, 0.55f));
    draw_ring(r, cx, cy, orb_r, 2.6f, with_alpha(accent, (ui->vis_state == BT_VIS_IDLE) ? 0.72f : 0.92f));

    /* State-specific Orb Rings & Interior Content */
    if (ui->vis_state == BT_VIS_IDLE) {
        /* Crisp large Bluetooth emblem + inviting Switch [A] circular button inside the orb */
        float bt_pulse = 0.85f + 0.15f * sinf(ui->time_sec * 2.4f);
        draw_bt_rune(r, cx, cy - 22.0f * scale, 48.0f * scale, 6.2f * scale, with_alpha(COL_WHITE, bt_pulse));

        /* Prominent glowing [A] button pill inside lower orb */
        float btn_y = cy + 62.0f * scale;
        float btn_r = 25.0f * scale;
        draw_radial_glow(r, cx, btn_y, btn_r * 2.1f, with_alpha(COL_CYAN, 0.35f));
        draw_switch_btn_badge(ui, cx, btn_y, btn_r, "A", ui->font_lg, COL_CYAN, COL_WHITE, COL_DARK_INK);

        /* Clean minimalist call-to-action right under the central orb */
        draw_text_centered(ui, ui->font_hero, "Presiona A para comenzar",
                           ui->hero_cx, 484, COL_WHITE);
        draw_text_centered(ui, ui->font_md, "Preparar Bluetooth de StratosNX",
                           ui->hero_cx, 534, COL_SUBTEXT);

    } else if (ui->vis_state == BT_VIS_RUNNING) {
        /* Smooth circular progress track + luminous animated progress arc */
        float track_in  = orb_r + 12.0f;
        float track_out = orb_r + 20.0f;
        draw_arc(r, cx, cy, track_in, track_out, 0.0f, (float)(2.0 * M_PI), 72, COL_TRACK, COL_TRACK);

        float prog = clampf(ui->display_progress, 0.02f, 1.0f);
        float a_start = -(float)(M_PI * 0.5);
        float a_end   = a_start + prog * (float)(2.0 * M_PI);
        draw_arc(r, cx, cy, track_in, track_out, a_start, a_end, 72, COL_BLUE, COL_CYAN);

        /* Glowing comet head at the tip of the progress arc */
        float tip_r = (track_in + track_out) * 0.5f;
        float tip_x = cx + cosf(a_end) * tip_r;
        float tip_y = cy + sinf(a_end) * tip_r;
        draw_radial_glow(r, tip_x, tip_y, 20.0f, with_alpha(COL_CYAN, 0.75f));
        draw_filled_circle(r, tip_x, tip_y, 5.2f, COL_WHITE);

        /* Dual counter-rotating sleek energy orbital arcs */
        float o1 = ui->orbit_angle;
        draw_arc(r, cx, cy, orb_r + 29.0f, orb_r + 31.8f, o1, o1 + 1.35f, 32,
                 with_alpha(COL_CYAN, 0.0f), with_alpha(COL_CYAN, 0.85f));
        draw_arc(r, cx, cy, orb_r + 29.0f, orb_r + 31.8f, o1 + (float)M_PI, o1 + (float)M_PI + 1.35f, 32,
                 with_alpha(COL_BLUE, 0.0f), with_alpha(COL_SKY, 0.65f));

        float o2 = -ui->orbit_angle * 1.35f;
        draw_arc(r, cx, cy, orb_r - 14.0f, orb_r - 11.5f, o2, o2 + 1.65f, 28,
                 with_alpha(COL_CYAN, 0.0f), with_alpha(COL_CYAN, 0.45f));

        /* Pulsing Bluetooth rune + clean numeric percentage */
        float p_glow = 0.72f + 0.28f * sinf(ui->time_sec * 5.2f);
        draw_bt_rune(r, cx, cy - 18.0f, 44.0f, 5.8f, with_alpha(COL_CYAN, p_glow));

        char pct_buf[16];
        int pct_val = (int)(prog * 100.0f + 0.5f);
        if (pct_val > 100) pct_val = 100;
        snprintf(pct_buf, sizeof(pct_buf), "%d%%", pct_val);
        draw_text_centered(ui, ui->font_lg, pct_buf, (int)cx, (int)(cy + 48.0f), COL_WHITE);

        /* Friendly non-technical step caption + 4 minimalist progress dots */
        int cur_step = (busy_step >= 1 && busy_step <= 4) ? busy_step : 1;
        draw_text_centered(ui, ui->font_xl, friendly_step_caption(cur_step),
                           ui->hero_cx, 488, COL_WHITE);

        float dot_gap = 26.0f;
        float dots_x0 = (float)ui->hero_cx - dot_gap * 1.5f;
        float dots_y  = 542.0f;
        for (int i = 1; i <= 4; i++) {
            float dx = dots_x0 + (float)(i - 1) * dot_gap;
            if (i < cur_step) {
                draw_filled_circle(r, dx, dots_y, 5.2f, COL_CYAN);
            } else if (i == cur_step) {
                float dp = 0.5f + 0.5f * sinf(ui->time_sec * 6.0f);
                draw_radial_glow(r, dx, dots_y, 14.0f, with_alpha(COL_CYAN, 0.55f));
                draw_filled_circle(r, dx, dots_y, 5.8f + dp * 1.6f, COL_WHITE);
            } else {
                draw_filled_circle(r, dx, dots_y, 4.2f, COL_TRACK);
            }
        }

    } else if (ui->vis_state == BT_VIS_SUCCESS) {
        /* Solid glowing emerald completion ring + animated checkmark */
        draw_ring(r, cx, cy, orb_r + 14.0f, 6.0f, with_alpha(COL_GREEN, 0.85f));
        draw_animated_check(r, cx, cy, 74.0f * scale, ui->result_anim, COL_GREEN_MINT);

        float text_a = ease_out_cubic(clampf(ui->result_anim * 1.35f, 0.0f, 1.0f));
        draw_text_centered(ui, ui->font_hero, "¡Preparación completada!",
                           ui->hero_cx, 480, with_alpha(COL_WHITE, text_a));

        const char *msg = (res && res->error_brief[0])
            ? res->error_brief
            : "Tus controles Bluetooth están listos para StratosNX.";
        draw_text_centered(ui, ui->font_md, msg,
                           ui->hero_cx, 530, with_alpha(COL_GREEN_MINT, text_a));

        draw_text_centered(ui, ui->font_sm, "Pulsa [A] para ejecutar de nuevo   •   [+] para salir",
                           ui->hero_cx, 574, with_alpha(COL_MUTED, text_a));

    } else if (ui->vis_state == BT_VIS_WARN) {
        /* Warm amber ring + animated exclamation */
        draw_ring(r, cx, cy, orb_r + 14.0f, 6.0f, with_alpha(COL_AMBER, 0.88f));
        draw_animated_warn(r, cx, cy, 74.0f * scale, ui->result_anim, COL_AMBER);

        float text_a = ease_out_cubic(clampf(ui->result_anim * 1.35f, 0.0f, 1.0f));
        draw_text_centered(ui, ui->font_hero, "Completado con aviso",
                           ui->hero_cx, 474, with_alpha(COL_WHITE, text_a));

        /* Brief description box */
        const char *brief = (res && res->error_brief[0])
            ? res->error_brief
            : "Controles listos, pero un paso opcional presentó un aviso.";
        int bw = 760, bh = 62, bx = (BT_WIN_W - bw) / 2, by = 520;
        draw_rounded_rect(r, (float)bx, (float)by, (float)bw, (float)bh, 14.0f,
                          with_alpha(COL_AMBER_DARK, 0.55f * text_a));
        draw_rounded_outline(r, (float)bx, (float)by, (float)bw, (float)bh, 14.0f, 1.5f,
                             with_alpha(COL_AMBER, 0.65f * text_a));
        draw_text_wrapped_centered(ui, ui->font_sm, brief,
                                   ui->hero_cx, by + bh / 2, with_alpha(COL_TEXT, text_a), bw - 40);

        draw_text_centered(ui, ui->font_sm, "Pulsa [Y] para ver detalles   •   [A] Reintentar   •   [+] Salir",
                           ui->hero_cx, 598, with_alpha(COL_MUTED, text_a));

    } else if (ui->vis_state == BT_VIS_ERROR) {
        /* Crimson ring + animated cross */
        draw_ring(r, cx, cy, orb_r + 14.0f, 6.0f, with_alpha(COL_RED, 0.90f));
        draw_animated_cross(r, cx, cy, 74.0f * scale, ui->result_anim, COL_RED_SOFT);

        float text_a = ease_out_cubic(clampf(ui->result_anim * 1.35f, 0.0f, 1.0f));
        draw_text_centered(ui, ui->font_hero, "Ocurrió un error",
                           ui->hero_cx, 474, with_alpha(COL_WHITE, text_a));

        /* Brief failure description card */
        const char *brief = (res && res->error_brief[0])
            ? res->error_brief
            : "No se pudo completar la preparación Bluetooth.";
        int bw = 780, bh = 62, bx = (BT_WIN_W - bw) / 2, by = 520;
        draw_rounded_rect(r, (float)bx, (float)by, (float)bw, (float)bh, 14.0f,
                          with_alpha(COL_RED_DARK, 0.65f * text_a));
        draw_rounded_outline(r, (float)bx, (float)by, (float)bw, (float)bh, 14.0f, 1.5f,
                             with_alpha(COL_RED, 0.72f * text_a));
        draw_text_wrapped_centered(ui, ui->font_sm, brief,
                                   ui->hero_cx, by + bh / 2, with_alpha(COL_TEXT, text_a), bw - 44);

        draw_text_centered(ui, ui->font_sm, "Pulsa [Y] para ver detalles técnicos   •   [A] Reintentar   •   [+] Salir",
                           ui->hero_cx, 598, with_alpha(COL_MUTED, text_a));
    }
}

static void render_minimal_chrome(BtPrepUi *ui) {
    /* Whisper-subtle brand mark top-left */
    draw_text(ui, ui->font_sm, "StratosBTPrep", 36, 26, with_alpha(COL_MUTED, 0.55f), 220);

    /* Minimal floating bottom corner Switch button hints */
    float fade = 1.0f - ui->panel_anim;
    if (fade <= 0.02f) return;

    SDL_Renderer *r = ui->renderer;

    /* Bottom-left: [Y] Detalles técnicos */
    const SDL_Rect *yr = &ui->hint_y_rect;
    draw_rounded_rect(r, (float)yr->x, (float)yr->y, (float)yr->w, (float)yr->h, 21.0f,
                      with_alpha(COL_CARD_BG, 0.55f * fade));
    draw_rounded_outline(r, (float)yr->x, (float)yr->y, (float)yr->w, (float)yr->h, 21.0f, 1.2f,
                         with_alpha(COL_BORDER, 0.55f * fade));
    draw_switch_btn_badge(ui, (float)(yr->x + 24), (float)(yr->y + yr->h / 2), 12.5f,
                          "Y", ui->font_xs,
                          with_alpha(COL_CYAN_DARK, 0.90f * fade),
                          with_alpha(COL_CYAN, 0.85f * fade),
                          with_alpha(COL_WHITE, 0.95f * fade));
    int th = TTF_FontHeight(ui->font_sm);
    draw_text(ui, ui->font_sm, "Detalles técnicos", yr->x + 46, yr->y + (yr->h - th) / 2,
              with_alpha(COL_SUBTEXT, 0.85f * fade), 160);

    /* Bottom-right: [+] Salir */
    const SDL_Rect *pr = &ui->hint_plus_rect;
    draw_rounded_rect(r, (float)pr->x, (float)pr->y, (float)pr->w, (float)pr->h, 21.0f,
                      with_alpha(COL_CARD_BG, 0.55f * fade));
    draw_rounded_outline(r, (float)pr->x, (float)pr->y, (float)pr->w, (float)pr->h, 21.0f, 1.2f,
                         with_alpha(COL_BORDER, 0.55f * fade));
    draw_switch_btn_badge(ui, (float)(pr->x + 24), (float)(pr->y + pr->h / 2), 12.5f,
                          "+", ui->font_sm,
                          with_alpha(COL_CARD_DARK, 0.95f * fade),
                          with_alpha(COL_MUTED, 0.80f * fade),
                          with_alpha(COL_WHITE, 0.95f * fade));
    draw_text(ui, ui->font_sm, "Salir", pr->x + 46, pr->y + (pr->h - th) / 2,
              with_alpha(COL_SUBTEXT, 0.85f * fade), 70);
}

/* ============================================================================
 * Secondary Technical Panel (Toggled via Button [Y])
 * ============================================================================ */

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
        *accent = COL_CYAN; *bg = COL_CYAN_DARK; *label = "EN CURSO";
        break;
    default:
        *accent = COL_MUTED; *bg = COL_CARD_DARK; *label = "PENDIENTE";
        break;
    }
}

static void render_tech_step_card(BtPrepUi *ui, int x, int y, int w, int h,
                                  const char *title, BtStepStatus st,
                                  const char *line1, const char *line2, float alpha) {
    SDL_Renderer *r = ui->renderer;
    SDL_Color accent, bg;
    const char *badge = "";
    status_colors(st, &accent, &bg, &badge);

    draw_rounded_rect(r, (float)x, (float)y, (float)w, (float)h, 12.0f, with_alpha(COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)x, (float)y, (float)w, (float)h, 12.0f, 1.2f, with_alpha(COL_BORDER_SOFT, alpha));
    draw_rounded_rect(r, (float)x, (float)(y + 10), 5.0f, (float)(h - 20), 2.5f, with_alpha(accent, alpha));

    draw_text(ui, ui->font_md, title, x + 20, y + 12, with_alpha(COL_TEXT, alpha), w - 150);

    int pw = measure_w(ui->font_xs, badge) + 22;
    draw_pill(ui, ui->font_xs, badge, x + w - pw - 16, y + 11, 24,
              with_alpha(bg, alpha), with_alpha(accent, alpha), with_alpha(accent, alpha));

    if (line1 && line1[0])
        draw_text(ui, ui->font_sm, line1, x + 20, y + 46, with_alpha(COL_SUBTEXT, alpha), w - 38);
    if (line2 && line2[0])
        draw_text(ui, ui->font_xs, line2, x + 20, y + 76, with_alpha(COL_MUTED, alpha), w - 38);
}

static void render_tech_tab_status(BtPrepUi *ui, const BtPrepResult *res,
                                   bool is_busy, int px, int py, float alpha) {
    SDL_Renderer *r = ui->renderer;

    /* Left column: 4 technical step cards */
    const int cx = px + 24, cw = 690, ch = 112, gap = 12;
    int cy = py + 84;

    render_tech_step_card(ui, cx, cy, cw, ch,
                          "1. Configuración de Atmosphère (system_settings.ini)",
                          res->ini_status,
                          res->ini_msg[0] ? res->ini_msg : "Sin ejecutar todavía — pulsa [A] para iniciar",
                          "Ruta: sdmc:/atmosphere/config/system_settings.ini (respaldo .bak seguro)",
                          alpha);
    cy += ch + gap;

    render_tech_step_card(ui, cx, cy, cw, ch,
                          "2. Identidad Bluetooth de la Consola (host_info.bin)",
                          res->bd_status,
                          res->bd_msg[0] ? res->bd_msg : "Pendiente lectura de BD_ADDR (set:cal / btdrv)",
                          res->host_info_saved
                              ? "Metadatos + CRC32 guardados en sdmc:/StratosNX/bt/host_info.bin"
                              : "Destino: sdmc:/StratosNX/bt/host_info.bin",
                          alpha);
    cy += ch + gap;

    render_tech_step_card(ui, cx, cy, cw, ch,
                          "3. Base de Datos de Controles (bluetooth_devices.db)",
                          res->db_status,
                          res->db_msg[0] ? res->db_msg : "Pendiente exportación de emparejamientos desde Horizon OS",
                          "Destino: sdmc:/atmosphere/bluetooth_devices.db (solo lectura sobre HOS)",
                          alpha);
    cy += ch + gap;

    render_tech_step_card(ui, cx, cy, cw, ch,
                          "4. Firmware Broadcom BCM4356 (bcm4356.hcd)",
                          res->hcd_status,
                          res->hcd_msg[0] ? res->hcd_msg : "Pendiente verificación/extracción de PatchRAM (.hcd)",
                          res->hcd_diag[0] ? res->hcd_diag : "Extraído localmente desde tu consola -> sdmc:/StratosNX/bt/bcm4356.hcd",
                          alpha);

    /* Right column top: Paired controllers list */
    int rx = cx + cw + 16, ry = py + 84, rw = 438, rh = 330;
    draw_rounded_rect(r, (float)rx, (float)ry, (float)rw, (float)rh, 12.0f, with_alpha(COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)rx, (float)ry, (float)rw, (float)rh, 12.0f, 1.2f, with_alpha(COL_BORDER_SOFT, alpha));

    char hdr[64];
    snprintf(hdr, sizeof(hdr), "Controles Vinculados (%u)", res->total_entries);
    draw_text(ui, ui->font_md, hdr, rx + 18, ry + 14, with_alpha(COL_TEXT, alpha), rw - 110);
    if (res->total_entries > 5) {
        draw_text(ui, ui->font_xs, "[↑/↓]", rx + rw - 54, ry + 17, with_alpha(COL_CYAN, alpha), 44);
    }
    fill_rect(r, rx + 16, ry + 44, rw - 32, 1, with_alpha(COL_BORDER_SOFT, alpha));

    if (!res->has_run) {
        draw_text_wrapped(ui, ui->font_sm,
                          "Aún no se ha ejecutado el escaneo.\nPulsa [A] para leer los controles emparejados en Horizon OS.",
                          rx + 18, ry + 64, with_alpha(COL_MUTED, alpha), rw - 36);
    } else if (res->total_entries == 0) {
        draw_text_wrapped(ui, ui->font_sm,
                          "No se detectaron controles vinculados.\nEmpareja un Joy-Con o Pro Controller en Horizon OS y pulsa [A].",
                          rx + 18, ry + 64, with_alpha(COL_AMBER, alpha), rw - 36);
    } else {
        const int max_vis = 5;
        int start = ui->ctrl_scroll;
        if (start > (int)res->total_entries - max_vis) start = (int)res->total_entries - max_vis;
        if (start < 0) start = 0;

        int iy = ry + 54;
        for (int i = 0; i < max_vis && (start + i) < (int)res->total_entries; i++) {
            const BtCtrlInfo *c = &res->controllers[start + i];
            draw_rounded_rect(r, (float)(rx + 14), (float)iy, (float)(rw - 28), 46.0f, 8.0f,
                              with_alpha(COL_CARD_DARK, alpha));
            draw_rounded_outline(r, (float)(rx + 14), (float)iy, (float)(rw - 28), 46.0f, 8.0f, 1.0f,
                                 with_alpha(COL_BORDER_SOFT, alpha));

            const char *tag = "BT";
            SDL_Color tc = COL_MUTED, tbg = COL_PANEL_BG;
            if (c->kind == BT_KIND_JOYCON_L)            { tag = "JC-L"; tc = COL_BLUE;  tbg = COL_BLUE_DARK; }
            else if (c->kind == BT_KIND_JOYCON_R)       { tag = "JC-R"; tc = COL_RED;   tbg = COL_RED_DARK; }
            else if (c->kind == BT_KIND_PRO)            { tag = "PRO";  tc = COL_CYAN;  tbg = COL_CYAN_DARK; }
            else if (c->kind == BT_KIND_NINTENDO_OTHER) { tag = "NX";   tc = COL_GREEN; tbg = COL_GREEN_DARK; }

            draw_pill(ui, ui->font_xs, tag, rx + 22, iy + 11, 24,
                      with_alpha(tbg, alpha), with_alpha(tc, alpha), with_alpha(tc, alpha));

            char mac[40];
            snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X  %04X:%04X",
                     c->addr[0], c->addr[1], c->addr[2], c->addr[3], c->addr[4], c->addr[5],
                     (unsigned)c->vid, (unsigned)c->pid);

            draw_text(ui, ui->font_sm, c->name, rx + 88, iy + 5, with_alpha(COL_TEXT, alpha), 232);
            draw_text(ui, ui->font_xs, mac,     rx + 88, iy + 25, with_alpha(COL_MUTED, alpha), 232);

            const char *ktxt = c->has_key ? "KEY OK" : "SIN KEY";
            SDL_Color kfg = c->has_key ? COL_GREEN : COL_RED;
            SDL_Color kbg = c->has_key ? COL_GREEN_DARK : COL_RED_DARK;
            int kw = measure_w(ui->font_xs, ktxt) + 22;
            draw_pill(ui, ui->font_xs, ktxt, rx + rw - kw - 22, iy + 11, 24,
                      with_alpha(kbg, alpha), with_alpha(kfg, alpha), with_alpha(kfg, alpha));

            iy += 53;
        }
    }

    /* Right column bottom: Technical summary + direct actions ([A] Sync & [X] Force .hcd) */
    int sy = ry + rh + 12, sh = 142;
    draw_rounded_rect(r, (float)rx, (float)sy, (float)rw, (float)sh, 12.0f, with_alpha(COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)rx, (float)sy, (float)rw, (float)sh, 12.0f, 1.2f, with_alpha(COL_BORDER_SOFT, alpha));

    const char *hint = (res->has_run && res->summary_hint[0])
        ? res->summary_hint
        : "Ejecuta [A] para preparar todo o [X] para forzar la re-extracción del firmware .hcd.";
    draw_text_wrapped(ui, ui->font_xs, hint, rx + 16, sy + 14, with_alpha(COL_SUBTEXT, alpha), rw - 32);

    /* Action buttons inside technical panel */
    SDL_Rect b_sync = { rx + 14, sy + sh - 54, 198, 40 };
    SDL_Rect b_hcd  = { rx + 226, sy + sh - 54, 198, 40 };
    ui->panel_sync_rect = b_sync;
    ui->panel_hcd_rect  = b_hcd;

    float b_alpha = is_busy ? (0.45f * alpha) : alpha;
    draw_rounded_rect(r, (float)b_sync.x, (float)b_sync.y, (float)b_sync.w, (float)b_sync.h, 10.0f,
                      with_alpha(COL_CYAN_DARK, b_alpha));
    draw_rounded_outline(r, (float)b_sync.x, (float)b_sync.y, (float)b_sync.w, (float)b_sync.h, 10.0f, 1.5f,
                         with_alpha(COL_CYAN, b_alpha));
    int th = TTF_FontHeight(ui->font_sm);
    draw_text_centered(ui, ui->font_sm, "[A] Preparar Todo",
                       b_sync.x + b_sync.w / 2, b_sync.y + (b_sync.h - th) / 2, with_alpha(COL_WHITE, b_alpha));

    draw_rounded_rect(r, (float)b_hcd.x, (float)b_hcd.y, (float)b_hcd.w, (float)b_hcd.h, 10.0f,
                      with_alpha(COL_AMBER_DARK, b_alpha));
    draw_rounded_outline(r, (float)b_hcd.x, (float)b_hcd.y, (float)b_hcd.w, (float)b_hcd.h, 10.0f, 1.5f,
                         with_alpha(COL_AMBER, b_alpha));
    draw_text_centered(ui, ui->font_sm, "[X] Forzar .hcd",
                       b_hcd.x + b_hcd.w / 2, b_hcd.y + (b_hcd.h - th) / 2, with_alpha(COL_WHITE, b_alpha));
}

static void render_tech_tab_logs(BtPrepUi *ui, const BtPrepResult *res,
                                 int px, int py, int pw, float alpha) {
    SDL_Renderer *r = ui->renderer;
    int bx = px + 24, by = py + 84, bw = pw - 48, bh = 484;

    draw_rounded_rect(r, (float)bx, (float)by, (float)bw, (float)bh, 12.0f, with_alpha(COL_CARD_DARK, alpha));
    draw_rounded_outline(r, (float)bx, (float)by, (float)bw, (float)bh, 12.0f, 1.2f, with_alpha(COL_BORDER_SOFT, alpha));

    /* Terminal top strip */
    draw_text(ui, ui->font_sm, "sdmc:/StratosNX/bt/prep_diag.log",
              bx + 18, by + 12, with_alpha(COL_CYAN, alpha), 440);
    char lcnt[96];
    snprintf(lcnt, sizeof(lcnt), "%u líneas registradas   •   [↑/↓] Desplazar", res->log_count);
    int lw = measure_w(ui->font_xs, lcnt);
    draw_text(ui, ui->font_xs, lcnt, bx + bw - lw - 18, by + 15, with_alpha(COL_MUTED, alpha), 380);
    fill_rect(r, bx + 14, by + 40, bw - 28, 1, with_alpha(COL_BORDER_SOFT, alpha));

    if (res->log_count == 0) {
        draw_text_centered(ui, ui->font_md,
                           "Sin registros todavía. Presiona [A] para ejecutar la preparación.",
                           bx + bw / 2, by + bh / 2 - 12, with_alpha(COL_MUTED, alpha));
        return;
    }

    const int line_h = 21;
    const int vis_rows = (bh - 58) / line_h;
    int max_scroll = (int)res->log_count - vis_rows;
    if (max_scroll < 0) max_scroll = 0;

    if (ui->log_follow_tail) {
        ui->log_scroll = max_scroll;
    } else {
        if (ui->log_scroll < 0) ui->log_scroll = 0;
        if (ui->log_scroll > max_scroll) ui->log_scroll = max_scroll;
    }

    SDL_Rect clip = { bx + 14, by + 48, bw - 38, bh - 58 };
    SDL_RenderSetClipRect(r, &clip);

    int ly = by + 50;
    for (int i = 0; i < vis_rows && (ui->log_scroll + i) < (int)res->log_count; i++) {
        const char *line = res->log_lines[ui->log_scroll + i];
        SDL_Color lc = COL_SUBTEXT;
        if (strstr(line, "FOUND") || strstr(line, "OK") || strstr(line, "Imported")) {
            lc = COL_GREEN_MINT;
        } else if (strstr(line, "fail") || strstr(line, "ERR") || strstr(line, "missing") || strstr(line, "bad")) {
            lc = COL_RED_SOFT;
        } else if (strncmp(line, "Step", 4) == 0 || strncmp(line, "Run ", 4) == 0 ||
                   strncmp(line, "DONE", 4) == 0 || strncmp(line, "LiveProc", 8) == 0 ||
                   strncmp(line, "Probing", 7) == 0) {
            lc = COL_SKY;
        }
        draw_text(ui, ui->font_sm, line, bx + 20, ly, with_alpha(lc, alpha), bw - 54);
        ly += line_h;
    }
    SDL_RenderSetClipRect(r, NULL);

    /* Slim scrollbar */
    if (max_scroll > 0) {
        int sbx = bx + bw - 14;
        int sby = by + 50;
        int sbh = bh - 64;
        draw_rounded_rect(r, (float)sbx, (float)sby, 6.0f, (float)sbh, 3.0f, with_alpha(COL_TRACK, alpha));
        float thumb_h = (float)sbh * ((float)vis_rows / (float)res->log_count);
        if (thumb_h < 28.0f) thumb_h = 28.0f;
        float thumb_y = (float)sby + ((float)sbh - thumb_h) * ((float)ui->log_scroll / (float)max_scroll);
        draw_rounded_rect(r, (float)sbx, thumb_y, 6.0f, thumb_h, 3.0f, with_alpha(COL_CYAN, alpha));
    }
}

static void render_technical_panel(BtPrepUi *ui, const BtPrepResult *res,
                                   bool is_busy, int busy_step, const char *busy_stage) {
    if (ui->panel_anim <= 0.002f) return;

    SDL_Renderer *r = ui->renderer;
    float ease = ease_out_cubic(ui->panel_anim);
    float alpha = ease;

    /* Smooth dimmed backdrop */
    fill_rect(r, 0, 0, BT_WIN_W, BT_WIN_H, (SDL_Color){ 4, 8, 16, (Uint8)(198.0f * ease) });

    int slide_dy = (int)((1.0f - ease) * 44.0f);
    int px = ui->panel_rect.x;
    int py = ui->panel_rect.y + slide_dy;
    int pw = ui->panel_rect.w;
    int ph = ui->panel_rect.h;

    /* Panel container */
    draw_rounded_rect(r, (float)px, (float)py, (float)pw, (float)ph, 18.0f, with_alpha(COL_PANEL_BG, alpha));
    draw_rounded_outline(r, (float)px, (float)py, (float)pw, (float)ph, 18.0f, 1.8f, with_alpha(COL_BORDER, alpha));

    /* Header bar */
    draw_bt_rune(r, (float)(px + 38), (float)(py + 38), 14.0f, 2.4f, with_alpha(COL_CYAN, alpha));
    draw_text(ui, ui->font_lg, "Panel Técnico  •  StratosBTPrep", px + 62, py + 23, with_alpha(COL_WHITE, alpha), 360);

    /* Live global status badge */
    const char *st_txt = "PENDIENTE";
    SDL_Color st_fg = COL_MUTED, st_bg = COL_CARD_DARK;
    if (is_busy) {
        st_txt = "EN PROCESO...";
        st_fg = COL_CYAN; st_bg = COL_CYAN_DARK;
    } else if (res->has_run) {
        if (res->all_ok)           { st_txt = "OK (4/4)";      st_fg = COL_GREEN; st_bg = COL_GREEN_DARK; }
        else if (res->ready_basic) { st_txt = "AVISO (.HCD)";  st_fg = COL_AMBER; st_bg = COL_AMBER_DARK; }
        else                       { st_txt = "ERROR";         st_fg = COL_RED;   st_bg = COL_RED_DARK; }
    }
    int stw = draw_pill(ui, ui->font_xs, st_txt, px + 408, py + 24, 26,
                        with_alpha(st_bg, alpha), with_alpha(st_fg, alpha), with_alpha(st_fg, alpha));
    if (res->run_count > 0) {
        char sc[24];
        snprintf(sc, sizeof(sc), "Sync #%u", res->run_count);
        draw_text(ui, ui->font_xs, sc, px + 420 + stw, py + 29, with_alpha(COL_MUTED, alpha), 80);
    }

    /* Sub-tabs: [L] Estados y Controles  |  [R] Registros */
    SDL_Rect t0 = { px + 616, py + 16, 224, 38 };
    SDL_Rect t1 = { px + 852, py + 16, 178, 38 };
    SDL_Rect bc = { px + 1042, py + 16, 126, 38 };
    ui->panel_tab0_rect  = t0;
    ui->panel_tab1_rect  = t1;
    ui->panel_close_rect = bc;

    int th = TTF_FontHeight(ui->font_sm);
    bool s0 = (ui->panel_tab == 0);
    draw_rounded_rect(r, (float)t0.x, (float)t0.y, (float)t0.w, (float)t0.h, 10.0f,
                      with_alpha(s0 ? COL_CYAN_DARK : COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)t0.x, (float)t0.y, (float)t0.w, (float)t0.h, 10.0f, s0 ? 1.6f : 1.0f,
                         with_alpha(s0 ? COL_CYAN : COL_BORDER_SOFT, alpha));
    draw_text_centered(ui, ui->font_sm, "[L] Estados y Controles",
                       t0.x + t0.w / 2, t0.y + (t0.h - th) / 2, with_alpha(s0 ? COL_WHITE : COL_SUBTEXT, alpha));

    char log_tab_lbl[32];
    snprintf(log_tab_lbl, sizeof(log_tab_lbl), "[R] Registros (%u)", res->log_count);
    bool s1 = (ui->panel_tab == 1);
    draw_rounded_rect(r, (float)t1.x, (float)t1.y, (float)t1.w, (float)t1.h, 10.0f,
                      with_alpha(s1 ? COL_CYAN_DARK : COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)t1.x, (float)t1.y, (float)t1.w, (float)t1.h, 10.0f, s1 ? 1.6f : 1.0f,
                         with_alpha(s1 ? COL_CYAN : COL_BORDER_SOFT, alpha));
    draw_text_centered(ui, ui->font_sm, log_tab_lbl,
                       t1.x + t1.w / 2, t1.y + (t1.h - th) / 2, with_alpha(s1 ? COL_WHITE : COL_SUBTEXT, alpha));

    draw_rounded_rect(r, (float)bc.x, (float)bc.y, (float)bc.w, (float)bc.h, 10.0f, with_alpha(COL_CARD_BG, alpha));
    draw_rounded_outline(r, (float)bc.x, (float)bc.y, (float)bc.w, (float)bc.h, 10.0f, 1.2f, with_alpha(COL_BORDER, alpha));
    draw_text_centered(ui, ui->font_sm, "[Y] Ocultar",
                       bc.x + bc.w / 2, bc.y + (bc.h - th) / 2, with_alpha(COL_TEXT, alpha));

    fill_rect(r, px + 20, py + 68, pw - 40, 1, with_alpha(COL_BORDER_SOFT, alpha));

    /* Live mini progress strip when executing with panel open */
    if (is_busy) {
        int bar_w = pw - 48;
        fill_rect(r, px + 24, py + 72, bar_w, 4, with_alpha(COL_TRACK, alpha));
        int fill_w = (int)((float)bar_w * clampf(ui->display_progress, 0.05f, 1.0f));
        fill_rect(r, px + 24, py + 72, fill_w, 4, with_alpha(COL_CYAN, alpha));
    }

    /* Active tab content */
    if (ui->panel_tab == 0) {
        render_tech_tab_status(ui, res, is_busy, px, py, alpha);
    } else {
        render_tech_tab_logs(ui, res, px, py, pw, alpha);
    }

    /* Panel footer */
    fill_rect(r, px + 20, py + ph - 52, pw - 40, 1, with_alpha(COL_BORDER_SOFT, alpha));
    if (is_busy && busy_stage && busy_stage[0]) {
        char st_line[160];
        snprintf(st_line, sizeof(st_line), "Ejecutando (%d/4): %s", busy_step, busy_stage);
        draw_text(ui, ui->font_sm, st_line, px + 24, py + ph - 36, with_alpha(COL_CYAN, alpha), pw - 360);
    } else {
        draw_text(ui, ui->font_sm,
                  "[Y/B] Ocultar panel   •   [L/R] Cambiar pestaña   •   [↑/↓] Desplazar   •   [A] Ejecutar   •   [X] Forzar .hcd",
                  px + 24, py + ph - 36, with_alpha(COL_MUTED, alpha), pw - 180);
    }

    int exw = measure_w(ui->font_sm, "[+] Salir");
    draw_text(ui, ui->font_sm, "[+] Salir", px + pw - exw - 24, py + ph - 36, with_alpha(COL_SUBTEXT, alpha), 120);
}

/* ============================================================================
 * Main 60 FPS Render Entry Point
 * ============================================================================ */

void bt_prep_ui_render(BtPrepUi *ui, const BtPrepResult *res,
                       bool is_busy, int busy_step, const char *busy_stage) {
    ui->frame_counter++;
    uint32_t now = SDL_GetTicks();
    float dt = (float)(now - ui->last_ticks_ms) * 0.001f;
    ui->last_ticks_ms = now;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f)  dt = 0.05f;

    update_animations(ui, is_busy, busy_step, dt);

    render_background(ui);
    render_hero_center(ui, res, busy_step);
    render_minimal_chrome(ui);
    render_technical_panel(ui, res, is_busy, busy_step, busy_stage);

    SDL_RenderPresent(ui->renderer);
}
