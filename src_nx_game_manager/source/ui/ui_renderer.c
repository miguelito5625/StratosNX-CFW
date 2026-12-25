#include "ui_renderer.h"
#include "app_icon_data.h"
#include "../core/logger.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile bool g_ui_diag_trace         = false;
static u64           g_ui_diag_tex_created   = 0;
static u64           g_ui_diag_tex_destroyed = 0;

void ui_set_diag_trace(bool enabled) {
    g_ui_diag_trace = enabled;
}

void ui_diag_get_tex_stats(u64 *out_created, u64 *out_destroyed) {
    if (out_created)   *out_created   = g_ui_diag_tex_created;
    if (out_destroyed) *out_destroyed = g_ui_diag_tex_destroyed;
}

/* ================= Palette ================= */
static const SDL_Color COL_BG_TOP        = {  11,  17,  30, 255 }; /* #0B111E */
static const SDL_Color COL_BG_BOT        = {  19,  28,  46, 255 }; /* #131C2E */
static const SDL_Color COL_DIVIDER       = {  30,  43,  66, 255 }; /* #1E2B42 */
static const SDL_Color COL_CARD          = {  24,  34,  52, 238 }; /* #182234 / #1A2436 */
static const SDL_Color COL_CARD_SEL      = {  26,  42,  66, 248 }; /* #1A2A42 */
static const SDL_Color COL_CARD_BORDER   = {  44,  58,  82, 255 }; /* #2C3A52 */
static const SDL_Color COL_CARD_INNER_LN = {  39,  53,  77, 255 };
static const SDL_Color COL_MODAL_BG      = {  21,  32,  51, 252 }; /* #152033 */
static const SDL_Color COL_MODAL_HDR     = {  25,  38,  60, 255 };
static const SDL_Color COL_MODAL_INSET   = {  15,  24,  40, 255 };
static const SDL_Color COL_MODAL_BORDER  = {  48,  66,  96, 255 };
static const SDL_Color COL_TRACK         = {  22,  32,  51, 255 };
static const SDL_Color COL_TRACK_BORDER  = {  38,  53,  78, 255 };

static const SDL_Color COL_CYAN          = {  34, 211, 238, 255 }; /* #22D3EE */
static const SDL_Color COL_CYAN_TITLE    = {  56, 189, 248, 255 }; /* #38BDF8 */
static const SDL_Color COL_CYAN_BOX_BG   = {  19,  52,  73, 255 };
static const SDL_Color COL_CYAN_OPT_BG   = {  19,  52,  74, 245 };
static const SDL_Color COL_TAG_BG        = {  28,  52,  82, 255 };
static const SDL_Color COL_TAG_BORDER    = {  43,  76, 115, 255 };
static const SDL_Color COL_TAG_TEXT      = { 147, 197, 253, 255 };

static const SDL_Color COL_PURPLE        = { 139,  92, 246, 255 }; /* #8B5CF6 */
static const SDL_Color COL_PURPLE_TXT    = { 129, 140, 248, 255 }; /* #818CF8 */
static const SDL_Color COL_PURPLE_OPT_BG = {  37,  30,  72, 245 };

static const SDL_Color COL_EMERALD       = {  16, 185, 129, 255 }; /* #10B981 */
static const SDL_Color COL_EMERALD_LT    = {  52, 211, 153, 255 }; /* #34D399 */
static const SDL_Color COL_EMERALD_BG    = {  17,  57,  52, 248 };
static const SDL_Color COL_EMERALD_PILL  = {  18,  66,  58, 255 };

static const SDL_Color COL_BADGE_BG      = {  34,  48,  72, 255 };
static const SDL_Color COL_BADGE_BORDER  = {  56,  75, 106, 255 };
static const SDL_Color COL_RED           = { 239,  68,  68, 255 };
static const SDL_Color COL_RED_BG        = {  64,  22,  28, 255 };
static const SDL_Color COL_AMBER         = { 245, 158,  11, 255 };
static const SDL_Color COL_AMBER_BG      = {  68,  45,  14, 245 };
static const SDL_Color COL_AMBER_PILL    = {  76,  48,  14, 255 };
static const SDL_Color COL_AMBER_LT      = { 252, 211,  77, 255 };

static const SDL_Color COL_TEXT          = { 248, 250, 252, 255 }; /* #F8FAFC */
static const SDL_Color COL_TEXT_SUB      = { 203, 213, 225, 255 }; /* #CBD5E1 */
static const SDL_Color COL_MUTED         = { 148, 163, 184, 255 }; /* #94A3B8 */
static const SDL_Color COL_DIM           = { 100, 116, 139, 255 }; /* #64748B */
static const SDL_Color COL_FOOTER_BG     = {  12,  19,  33, 255 };

/* ================= Low-level SDF / Procedural Texture Helpers ================= */
static inline float clamp01(float v) {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

static inline u32 pack_rgba(u8 r, u8 g, u8 b, u8 a) {
    return ((u32)a << 24) | ((u32)b << 16) | ((u32)g << 8) | (u32)r;
}

static float sdf_rounded_box(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(px - cx) - (hw - r);
    float qy = fabsf(py - cy) - (hh - r);
    float ox = (qx > 0.0f) ? qx : 0.0f;
    float oy = (qy > 0.0f) ? qy : 0.0f;
    float m  = (qx > qy) ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + ((m < 0.0f) ? m : 0.0f) - r;
}

static float sdf_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = (denom > 1e-6f) ? clamp01((pax * bax + pay * bay) / denom) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static void blend_pixel(u32 *px, u8 sr, u8 sg, u8 sb, float sa) {
    if (sa <= 0.001f) return;
    u32 dst = *px;
    float dr = (float)(dst & 0xFF);
    float dg = (float)((dst >> 8) & 0xFF);
    float db = (float)((dst >> 16) & 0xFF);
    float da = (float)((dst >> 24) & 0xFF) / 255.0f;

    float oa = sa + da * (1.0f - sa);
    if (oa <= 0.001f) return;
    float rr = (sr * sa + dr * da * (1.0f - sa)) / oa;
    float rg = (sg * sa + dg * da * (1.0f - sa)) / oa;
    float rb = (sb * sa + db * da * (1.0f - sa)) / oa;
    *px = pack_rgba((u8)(clamp01(rr / 255.0f) * 255.0f + 0.5f),
                    (u8)(clamp01(rg / 255.0f) * 255.0f + 0.5f),
                    (u8)(clamp01(rb / 255.0f) * 255.0f + 0.5f),
                    (u8)(clamp01(oa) * 255.0f + 0.5f));
}

static SDL_Texture *make_rgba_texture(SDL_Renderer *r, int w, int h, const u32 *pixels) {
    SDL_Texture *tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!tex) return NULL;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_UpdateTexture(tex, NULL, pixels, w * (int)sizeof(u32));
    return tex;
}

static SDL_Texture *bake_background(SDL_Renderer *r) {
    u32 *buf = (u32 *)malloc((size_t)UI_WIN_W * UI_WIN_H * sizeof(u32));
    if (!buf) return NULL;
    for (int y = 0; y < UI_WIN_H; y++) {
        float ty = (float)y / (float)(UI_WIN_H - 1);
        for (int x = 0; x < UI_WIN_W; x++) {
            float dx = ((float)x - UI_WIN_W * 0.45f) / (UI_WIN_W * 0.65f);
            float dy = ((float)y - UI_WIN_H * 0.18f) / (UI_WIN_H * 0.75f);
            float glow = clamp01(1.0f - sqrtf(dx * dx + dy * dy));
            glow = glow * glow * 0.35f;

            float rr = (float)COL_BG_TOP.r + ((float)COL_BG_BOT.r - (float)COL_BG_TOP.r) * ty + 10.0f * glow;
            float gg = (float)COL_BG_TOP.g + ((float)COL_BG_BOT.g - (float)COL_BG_TOP.g) * ty + 18.0f * glow;
            float bb = (float)COL_BG_TOP.b + ((float)COL_BG_BOT.b - (float)COL_BG_TOP.b) * ty + 32.0f * glow;
            buf[y * UI_WIN_W + x] = pack_rgba((u8)fminf(255.0f, rr), (u8)fminf(255.0f, gg),
                                              (u8)fminf(255.0f, bb), 255);
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, UI_WIN_W, UI_WIN_H, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_corner_fill(SDL_Renderer *r, int rad) {
    u32 *buf = (u32 *)calloc((size_t)rad * rad, sizeof(u32));
    if (!buf) return NULL;
    /* Top-left quarter circle centered at (rad, rad) */
    for (int y = 0; y < rad; y++) {
        for (int x = 0; x < rad; x++) {
            float dx = ((float)x + 0.5f) - (float)rad;
            float dy = ((float)y + 0.5f) - (float)rad;
            float d  = sqrtf(dx * dx + dy * dy) - (float)rad;
            float a  = clamp01(0.5f - d);
            buf[y * rad + x] = pack_rgba(255, 255, 255, (u8)(a * 255.0f + 0.5f));
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, rad, rad, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_corner_ring(SDL_Renderer *r, int rad, int thick) {
    u32 *buf = (u32 *)calloc((size_t)rad * rad, sizeof(u32));
    if (!buf) return NULL;
    float outer = (float)rad;
    float inner = (float)(rad - thick);
    for (int y = 0; y < rad; y++) {
        for (int x = 0; x < rad; x++) {
            float dx = ((float)x + 0.5f) - outer;
            float dy = ((float)y + 0.5f) - outer;
            float dist = sqrtf(dx * dx + dy * dy);
            float a_out = clamp01(0.5f - (dist - outer));
            float a_in  = clamp01(0.5f - (inner - dist));
            float a = clamp01(a_out * a_in);
            buf[y * rad + x] = pack_rgba(255, 255, 255, (u8)(a * 255.0f + 0.5f));
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, rad, rad, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_gradient_strip(SDL_Renderer *r, SDL_Color c0, SDL_Color c1, SDL_Color c2) {
    u32 buf[256];
    for (int i = 0; i < 256; i++) {
        float t = (float)i / 255.0f;
        SDL_Color a = (t < 0.65f) ? c0 : c1;
        SDL_Color b = (t < 0.65f) ? c1 : c2;
        float lt = (t < 0.65f) ? (t / 0.65f) : ((t - 0.65f) / 0.35f);
        u8 R = (u8)((float)a.r + ((float)b.r - (float)a.r) * lt);
        u8 G = (u8)((float)a.g + ((float)b.g - (float)a.g) * lt);
        u8 B = (u8)((float)a.b + ((float)b.b - (float)a.b) * lt);
        buf[i] = pack_rgba(R, G, B, 255);
    }
    return make_rgba_texture(r, 256, 1, buf);
}

/* ---- Crisp SDF Vector Icons ---- */
static SDL_Texture *bake_app_logo_icon(SDL_Renderer *r) {
    /* Circular glowing cyan-to-purple double-arrow convert emblem matching NX XCI Converter design */
    const int W = 48, H = 48;
    u32 *buf = (u32 *)calloc((size_t)W * H, sizeof(u32));
    if (!buf) return make_rgba_texture(r, APP_ICON_W, APP_ICON_H, g_app_icon_rgba);

    const float cx = 24.0f, cy = 24.0f;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float dx = px - cx, dy = py - cy;
            float dist = sqrtf(dx * dx + dy * dy);
            float ang  = atan2f(dy, dx); /* -pi..pi */

            /* Subtle dark glowing circle backdrop */
            float bg_a = clamp01(0.5f - (dist - 21.0f));
            blend_pixel(&buf[y * W + x], 16, 30, 54, bg_a * 0.92f);

            /* Soft outer halo */
            float halo = clamp01(1.0f - fabsf(dist - 18.0f) / 6.0f);
            float gt = clamp01((px + py) / 96.0f);
            u8 hr = (u8)(34.0f + (139.0f - 34.0f) * gt);
            u8 hg = (u8)(211.0f + (92.0f - 211.0f) * gt);
            u8 hb = (u8)(238.0f + (246.0f - 238.0f) * gt);
            blend_pixel(&buf[y * W + x], hr, hg, hb, halo * halo * 0.25f);

            /* Top cyan arc: angle -2.65 .. -0.35 rad */
            float ring_d = fabsf(dist - 14.2f) - 2.3f;
            if (ang >= -2.70f && ang <= -0.32f) {
                blend_pixel(&buf[y * W + x], 34, 211, 238, clamp01(0.6f - ring_d));
            }
            /* Bottom purple arc: angle 0.44 .. 2.82 rad */
            if (ang >= 0.44f && ang <= 2.82f) {
                blend_pixel(&buf[y * W + x], 139, 92, 246, clamp01(0.6f - ring_d));
            }

            /* Top-right arrowhead (cyan) */
            float ah1 = sdf_segment(px, py, 33.5f, 12.2f, 38.2f, 19.2f) - 2.1f;
            float ah2 = sdf_segment(px, py, 30.8f, 19.6f, 38.2f, 19.2f) - 2.1f;
            blend_pixel(&buf[y * W + x], 56, 224, 248, clamp01(0.6f - fminf(ah1, ah2)));

            /* Bottom-left arrowhead (purple) */
            float bh1 = sdf_segment(px, py, 14.5f, 35.8f, 9.8f, 28.8f) - 2.1f;
            float bh2 = sdf_segment(px, py, 17.2f, 28.4f, 9.8f, 28.8f) - 2.1f;
            blend_pixel(&buf[y * W + x], 167, 139, 250, clamp01(0.6f - fminf(bh1, bh2)));
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, W, H, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_mode_installed_art(SDL_Renderer *r) {
    /* Stylized Nintendo Switch + conversion arrows + GameCard (220x128) */
    const int W = 220, H = 128;
    u32 *buf = (u32 *)calloc((size_t)W * H, sizeof(u32));
    if (!buf) return NULL;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;

            /* Subtle cyan/purple ambient glow behind console */
            float gdx = (px - 108.0f) / 96.0f, gdy = (py - 62.0f) / 52.0f;
            float glow = clamp01(1.0f - sqrtf(gdx * gdx + gdy * gdy));
            blend_pixel(&buf[y * W + x], 34, 211, 238, glow * glow * 0.22f);

            /* Left Joy-Con (Cyan) */
            float ljc = sdf_rounded_box(px, py, 44.0f, 60.0f, 16.0f, 40.0f, 12.0f);
            float ljc_clip = px - 59.0f;
            float ljc_d = fmaxf(ljc, ljc_clip);
            blend_pixel(&buf[y * W + x], 28, 198, 228, clamp01(0.5f - ljc_d));
            blend_pixel(&buf[y * W + x], 103, 232, 249, clamp01(0.5f - (fabsf(ljc_d) - 1.1f)) * 0.7f);
            /* Left stick & buttons */
            float lstick = sqrtf((px - 44.0f) * (px - 44.0f) + (py - 46.0f) * (py - 46.0f)) - 5.5f;
            blend_pixel(&buf[y * W + x], 16, 44, 68, clamp01(0.5f - lstick));
            float lb1 = sqrtf((px - 44.0f) * (px - 44.0f) + (py - 64.0f) * (py - 64.0f)) - 2.3f;
            float lb2 = sqrtf((px - 44.0f) * (px - 44.0f) + (py - 74.0f) * (py - 74.0f)) - 2.3f;
            float lb3 = sqrtf((px - 39.0f) * (px - 39.0f) + (py - 69.0f) * (py - 69.0f)) - 2.3f;
            float lb4 = sqrtf((px - 49.0f) * (px - 49.0f) + (py - 69.0f) * (py - 69.0f)) - 2.3f;
            blend_pixel(&buf[y * W + x], 16, 44, 68, clamp01(0.5f - fminf(fminf(lb1, lb2), fminf(lb3, lb4))));

            /* Right Joy-Con (Purple) */
            float rjc = sdf_rounded_box(px, py, 174.0f, 60.0f, 16.0f, 40.0f, 12.0f);
            float rjc_clip = 159.0f - px;
            float rjc_d = fmaxf(rjc, rjc_clip);
            blend_pixel(&buf[y * W + x], 124, 72, 238, clamp01(0.5f - rjc_d));
            blend_pixel(&buf[y * W + x], 167, 139, 250, clamp01(0.5f - (fabsf(rjc_d) - 1.1f)) * 0.7f);
            float rstick = sqrtf((px - 174.0f) * (px - 174.0f) + (py - 70.0f) * (py - 70.0f)) - 5.5f;
            blend_pixel(&buf[y * W + x], 28, 22, 68, clamp01(0.5f - rstick));
            float rb1 = sqrtf((px - 174.0f) * (px - 174.0f) + (py - 41.0f) * (py - 41.0f)) - 2.3f;
            float rb2 = sqrtf((px - 174.0f) * (px - 174.0f) + (py - 51.0f) * (py - 51.0f)) - 2.3f;
            float rb3 = sqrtf((px - 169.0f) * (px - 169.0f) + (py - 46.0f) * (py - 46.0f)) - 2.3f;
            float rb4 = sqrtf((px - 179.0f) * (px - 179.0f) + (py - 46.0f) * (py - 46.0f)) - 2.3f;
            blend_pixel(&buf[y * W + x], 28, 22, 68, clamp01(0.5f - fminf(fminf(rb1, rb2), fminf(rb3, rb4))));

            /* Switch Console Body & Screen */
            float body = sdf_rounded_box(px, py, 109.0f, 60.0f, 51.0f, 40.0f, 4.0f);
            blend_pixel(&buf[y * W + x], 18, 28, 46, clamp01(0.5f - body));
            blend_pixel(&buf[y * W + x], 68, 92, 128, clamp01(0.5f - (fabsf(body) - 1.0f)));

            float scr = sdf_rounded_box(px, py, 109.0f, 60.0f, 44.0f, 32.0f, 3.0f);
            blend_pixel(&buf[y * W + x], 11, 19, 34, clamp01(0.5f - scr));

            /* Subtle Home screen game tiles inside Switch display */
            for (int t = 0; t < 3; t++) {
                float tx = 81.0f + (float)t * 24.0f;
                float td = sdf_rounded_box(px, py, tx, 54.0f, 9.5f, 9.5f, 2.5f);
                blend_pixel(&buf[y * W + x], 28, 52, 82, clamp01(0.5f - td));
                blend_pixel(&buf[y * W + x], 56, 189, 248, clamp01(0.5f - (fabsf(td) - 0.8f)) * 0.55f);
            }

            /* Central glowing cyan convert arrows over screen */
            float adx = px - 109.0f, ady = py - 68.0f;
            float adist = sqrtf(adx * adx + ady * ady);
            float aang  = atan2f(ady, adx);
            float aring = fabsf(adist - 14.5f) - 2.2f;
            if ((aang >= -2.5f && aang <= -0.4f) || (aang >= 0.6f && aang <= 2.7f)) {
                blend_pixel(&buf[y * W + x], 56, 224, 248, clamp01(0.6f - aring));
            }
            float ar1 = sdf_segment(px, py, 120.5f, 57.5f, 125.0f, 64.5f) - 1.9f;
            float ar2 = sdf_segment(px, py, 117.0f, 64.5f, 125.0f, 64.5f) - 1.9f;
            float al1 = sdf_segment(px, py, 97.5f, 78.5f, 93.0f, 71.5f) - 1.9f;
            float al2 = sdf_segment(px, py, 101.0f, 71.5f, 93.0f, 71.5f) - 1.9f;
            blend_pixel(&buf[y * W + x], 103, 232, 249, clamp01(0.6f - fminf(fminf(ar1, ar2), fminf(al1, al2))));

            /* Foreground Switch GameCard cartridge (bottom-right) */
            float ccx = 148.0f, ccy = 86.0f;
            float ca = 0.24f;
            float rpx = (px - ccx) * cosf(ca) + (py - ccy) * sinf(ca);
            float rpy = -(px - ccx) * sinf(ca) + (py - ccy) * cosf(ca);
            float card = sdf_rounded_box(rpx, rpy, 0.0f, 0.0f, 18.0f, 24.0f, 3.5f);
            float notch = (18.0f - rpx) + (rpy + 24.0f) - 8.0f;
            card = fmaxf(card, -notch);
            blend_pixel(&buf[y * W + x], 34, 46, 68, clamp01(0.5f - card));
            blend_pixel(&buf[y * W + x], 148, 163, 184, clamp01(0.5f - (fabsf(card) - 1.1f)));

            /* Cartridge white sticker with red top band */
            float lbl = sdf_rounded_box(rpx, rpy, 0.0f, 3.0f, 13.5f, 16.5f, 2.0f);
            float a_lbl = clamp01(0.5f - lbl);
            if (a_lbl > 0.01f) {
                if (rpy < -5.0f) blend_pixel(&buf[y * W + x], 239, 68, 68, a_lbl);
                else             blend_pixel(&buf[y * W + x], 236, 242, 248, a_lbl);
            }
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, W, H, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_mode_storage_art(SDL_Renderer *r) {
    /* Stylized Folder + MicroSD + Transfer Arrows + NSZ/XCI File + USB Drive (220x128) */
    const int W = 220, H = 128;
    u32 *buf = (u32 *)calloc((size_t)W * H, sizeof(u32));
    if (!buf) return NULL;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;

            /* Subtle purple/slate ambient glow */
            float gdx = (px - 110.0f) / 96.0f, gdy = (py - 62.0f) / 52.0f;
            float glow = clamp01(1.0f - sqrtf(gdx * gdx + gdy * gdy));
            blend_pixel(&buf[y * W + x], 124, 58, 237, glow * glow * 0.20f);

            /* Left: Folder silhouette */
            float ftab = sdf_rounded_box(px, py, 56.0f, 38.0f, 16.0f, 7.0f, 3.0f);
            float fbdy = sdf_rounded_box(px, py, 74.0f, 64.0f, 34.0f, 24.0f, 5.0f);
            float fld  = fminf(ftab, fbdy);
            blend_pixel(&buf[y * W + x], 58, 76, 106, clamp01(0.5f - fld));
            blend_pixel(&buf[y * W + x], 130, 154, 188, clamp01(0.5f - (fabsf(fld) - 1.1f)));

            /* Overlapping MicroSD card (bottom-left) */
            float sd = sdf_rounded_box(px, py, 94.0f, 84.0f, 16.0f, 21.0f, 3.0f);
            float sd_cut = (px - 78.0f) + (py - 63.0f) - 9.0f;
            sd = fmaxf(sd, -sd_cut);
            blend_pixel(&buf[y * W + x], 30, 44, 68, clamp01(0.5f - sd));
            blend_pixel(&buf[y * W + x], 56, 208, 238, clamp01(0.5f - (fabsf(sd) - 1.2f)));
            for (int p = 0; p < 4; p++) {
                float pin = sdf_rounded_box(px, py, 88.0f + (float)p * 5.0f, 71.0f, 1.4f, 4.0f, 0.5f);
                blend_pixel(&buf[y * W + x], 148, 163, 184, clamp01(0.5f - pin));
            }

            /* Top curved transfer arrow (folder -> package) */
            float a1 = sdf_segment(px, py, 82.0f, 26.0f, 114.0f, 26.0f) - 2.0f;
            float a2 = sdf_segment(px, py, 108.0f, 20.0f, 116.0f, 26.0f) - 1.8f;
            float a3 = sdf_segment(px, py, 108.0f, 32.0f, 116.0f, 26.0f) - 1.8f;
            blend_pixel(&buf[y * W + x], 148, 163, 184, clamp01(0.6f - fminf(a1, fminf(a2, a3))));

            /* Center-right: Package file card (NSP/NSZ/XCI) */
            float doc = sdf_rounded_box(px, py, 134.0f, 54.0f, 19.0f, 25.0f, 4.0f);
            blend_pixel(&buf[y * W + x], 42, 56, 84, clamp01(0.5f - doc));
            blend_pixel(&buf[y * W + x], 148, 163, 184, clamp01(0.5f - (fabsf(doc) - 1.1f)));
            float pill = sdf_rounded_box(px, py, 134.0f, 54.0f, 16.0f, 9.0f, 3.0f);
            blend_pixel(&buf[y * W + x], 34, 62, 104, clamp01(0.5f - pill));
            blend_pixel(&buf[y * W + x], 96, 165, 250, clamp01(0.5f - (fabsf(pill) - 1.0f)));

            /* Bottom-right: Tilted USB flash drive (Purple accent) */
            float ucx = 166.0f, ucy = 76.0f;
            float ua = 0.65f;
            float upx = (px - ucx) * cosf(ua) + (py - ucy) * sinf(ua);
            float upy = -(px - ucx) * sinf(ua) + (py - ucy) * cosf(ua);
            float uplug = sdf_rounded_box(upx, upy, 0.0f, -20.0f, 8.0f, 8.0f, 1.5f);
            float ubody = sdf_rounded_box(upx, upy, 0.0f, 6.0f, 12.0f, 18.0f, 4.5f);
            blend_pixel(&buf[y * W + x], 186, 198, 218, clamp01(0.5f - uplug));
            blend_pixel(&buf[y * W + x], 58, 48, 98, clamp01(0.5f - ubody));
            blend_pixel(&buf[y * W + x], 167, 139, 250, clamp01(0.5f - (fabsf(ubody) - 1.3f)));
        }
    }
    SDL_Texture *tex = make_rgba_texture(r, W, H, buf);
    free(buf);
    return tex;
}

static SDL_Texture *bake_folder_icon(SDL_Renderer *r) {
    const int W = 26, H = 22;
    u32 buf[26 * 22];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float tab  = sdf_rounded_box(px, py, 7.5f, 5.5f, 5.5f, 3.0f, 1.5f);
            float body = sdf_rounded_box(px, py, 13.0f, 13.0f, 11.0f, 7.0f, 2.2f);
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.5f - fminf(tab, body)));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_folder_up_icon(SDL_Renderer *r) {
    const int W = 26, H = 22;
    u32 buf[26 * 22];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float tab  = sdf_rounded_box(px, py, 7.5f, 5.5f, 5.5f, 3.0f, 1.5f);
            float body = sdf_rounded_box(px, py, 13.0f, 13.0f, 11.0f, 7.0f, 2.2f);
            float a_bg = clamp01(0.5f - fminf(tab, body));
            blend_pixel(&buf[y * W + x], 255, 255, 255, a_bg);

            float stem = sdf_segment(px, py, 13.0f, 9.5f, 13.0f, 17.0f) - 1.1f;
            float al   = sdf_segment(px, py, 9.5f, 13.0f, 13.0f, 9.5f) - 1.1f;
            float ar   = sdf_segment(px, py, 16.5f, 13.0f, 13.0f, 9.5f) - 1.1f;
            blend_pixel(&buf[y * W + x], 16, 24, 40, clamp01(0.6f - fminf(stem, fminf(al, ar))));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_checkbox_icon(SDL_Renderer *r, bool checked) {
    const int W = 22, H = 22;
    u32 buf[22 * 22];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float box = sdf_rounded_box(px, py, 11.0f, 11.0f, 8.8f, 8.8f, 4.0f);
            if (checked) {
                blend_pixel(&buf[y * W + x], 16, 185, 129, clamp01(0.5f - box));
                blend_pixel(&buf[y * W + x], 52, 211, 153, clamp01(0.5f - (fabsf(box) - 0.8f)));
                float c1 = sdf_segment(px, py, 6.2f, 11.4f, 9.6f, 14.8f) - 1.35f;
                float c2 = sdf_segment(px, py, 9.6f, 14.8f, 16.0f, 7.2f) - 1.35f;
                blend_pixel(&buf[y * W + x], 10, 32, 26, clamp01(0.6f - fminf(c1, c2)));
            } else {
                blend_pixel(&buf[y * W + x], 18, 28, 46, clamp01(0.5f - box));
                blend_pixel(&buf[y * W + x], 92, 114, 148, clamp01(0.5f - (fabsf(box) - 1.1f)));
            }
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_arrows_lr_icon(SDL_Renderer *r) {
    const int W = 24, H = 16;
    u32 buf[24 * 16];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float l_w = (px - 2.5f) * 0.65f;
            float a_l = (px >= 2.5f && px <= 10.0f) ? clamp01(l_w - fabsf(py - 8.0f) + 0.5f) : 0.0f;
            float r_w = (21.5f - px) * 0.65f;
            float a_r = (px >= 14.0f && px <= 21.5f) ? clamp01(r_w - fabsf(py - 8.0f) + 0.5f) : 0.0f;
            blend_pixel(&buf[y * W + x], 203, 213, 225, fmaxf(a_l, a_r));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_convert_icon(SDL_Renderer *r) {
    const int W = 34, H = 34;
    u32 buf[34 * 34];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            /* Two overlapping rounded document/card outlines + swap arrows */
            float d1 = fabsf(sdf_rounded_box(px, py, 12.5f, 11.5f, 6.5f, 7.5f, 2.0f)) - 1.1f;
            float d2 = fabsf(sdf_rounded_box(px, py, 21.5f, 22.5f, 6.5f, 7.5f, 2.0f)) - 1.1f;
            /* Top-right curved/angled arrow & bottom-left arrow */
            float a1 = sdf_segment(px, py, 21.0f, 7.5f, 26.5f, 7.5f) - 1.1f;
            float a2 = sdf_segment(px, py, 26.5f, 7.5f, 26.5f, 12.0f) - 1.1f;
            float a3 = sdf_segment(px, py, 13.0f, 26.5f, 7.5f, 26.5f) - 1.1f;
            float a4 = sdf_segment(px, py, 7.5f, 26.5f, 7.5f, 22.0f) - 1.1f;
            float l1 = sdf_segment(px, py, 9.5f, 9.5f, 15.5f, 9.5f) - 0.9f;
            float l2 = sdf_segment(px, py, 9.5f, 13.0f, 14.0f, 13.0f) - 0.9f;
            float d = fminf(fminf(d1, d2), fminf(fminf(a1, a2), fminf(a3, a4)));
            d = fminf(d, fminf(l1, l2));
            blend_pixel(&buf[y * W + x], 56, 224, 248, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_microsd_icon(SDL_Renderer *r) {
    const int W = 28, H = 34;
    u32 buf[28 * 34];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float d = sdf_rounded_box(px, py, 14.0f, 17.5f, 10.5f, 13.5f, 2.5f);
            /* Cut top-left diagonal notch */
            float cut = (px + py) - 12.5f;
            d = fmaxf(d, -cut);
            /* Side notch on right edge */
            float side_notch = sdf_rounded_box(px, py, 24.5f, 14.5f, 2.0f, 3.0f, 0.5f);
            d = fmaxf(d, -side_notch);
            float a = clamp01(0.5f - d);
            /* Subtle dark contact pins at top */
            float pin1 = sdf_rounded_box(px, py, 12.0f, 8.5f, 1.0f, 2.8f, 0.4f);
            float pin2 = sdf_rounded_box(px, py, 16.0f, 8.5f, 1.0f, 2.8f, 0.4f);
            float pin3 = sdf_rounded_box(px, py, 20.0f, 8.5f, 1.0f, 2.8f, 0.4f);
            float pins = fminf(pin1, fminf(pin2, pin3));
            float a_pins = clamp01(0.5f - pins);
            blend_pixel(&buf[y * W + x], 255, 255, 255, a * (1.0f - a_pins * 0.72f));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_usb_icon(SDL_Renderer *r) {
    const int W = 28, H = 34;
    u32 buf[28 * 34];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            /* Metal plug top */
            float plug = sdf_rounded_box(px, py, 14.0f, 7.5f, 5.5f, 5.0f, 1.2f);
            float hole1 = sdf_rounded_box(px, py, 11.8f, 7.0f, 1.1f, 1.3f, 0.3f);
            float hole2 = sdf_rounded_box(px, py, 16.2f, 7.0f, 1.1f, 1.3f, 0.3f);
            plug = fmaxf(plug, -fminf(hole1, hole2));
            /* Body */
            float body = sdf_rounded_box(px, py, 14.0f, 22.0f, 8.5f, 9.5f, 3.0f);
            blend_pixel(&buf[y * W + x], 210, 218, 232, clamp01(0.5f - plug));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.5f - body));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_cancel_x_icon(SDL_Renderer *r) {
    const int W = 28, H = 28;
    u32 buf[28 * 28];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float dist = sqrtf((px - 14.0f) * (px - 14.0f) + (py - 14.0f) * (py - 14.0f));
            float ring = fabsf(dist - 11.5f) - 1.1f;
            float s1 = sdf_segment(px, py, 9.5f, 9.5f, 18.5f, 18.5f) - 1.2f;
            float s2 = sdf_segment(px, py, 18.5f, 9.5f, 9.5f, 18.5f) - 1.2f;
            float d  = fminf(ring, fminf(s1, s2));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_check_circle_icon(SDL_Renderer *r) {
    const int W = 34, H = 34;
    u32 buf[34 * 34];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float dist = sqrtf((px - 17.0f) * (px - 17.0f) + (py - 17.0f) * (py - 17.0f));
            float a_bg = clamp01(0.5f - (dist - 14.5f));
            blend_pixel(&buf[y * W + x], 52, 211, 153, a_bg);

            float c1 = sdf_segment(px, py, 10.5f, 17.5f, 15.0f, 22.0f) - 1.6f;
            float c2 = sdf_segment(px, py, 15.0f, 22.0f, 23.5f, 12.5f) - 1.6f;
            float a_ck = clamp01(0.6f - fminf(c1, c2));
            blend_pixel(&buf[y * W + x], 16, 46, 40, a_ck);
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_warn_circle_icon(SDL_Renderer *r) {
    const int W = 34, H = 34;
    u32 buf[34 * 34];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float dist = sqrtf((px - 17.0f) * (px - 17.0f) + (py - 17.0f) * (py - 17.0f));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.5f - (dist - 14.5f)));
            float bar = sdf_segment(px, py, 17.0f, 9.5f, 17.0f, 18.5f) - 1.7f;
            float dot = sqrtf((px - 17.0f) * (px - 17.0f) + (py - 23.5f) * (py - 23.5f)) - 1.9f;
            blend_pixel(&buf[y * W + x], 16, 24, 38, clamp01(0.6f - fminf(bar, dot)));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_trash_icon(SDL_Renderer *r) {
    const int W = 28, H = 30;
    u32 buf[28 * 30];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float lid  = sdf_segment(px, py, 5.5f, 8.5f, 22.5f, 8.5f) - 1.2f;
            float hdl  = fabsf(sdf_rounded_box(px, py, 14.0f, 6.2f, 3.5f, 2.0f, 1.0f)) - 1.0f;
            float body = fabsf(sdf_rounded_box(px, py, 14.0f, 18.5f, 6.8f, 8.2f, 2.0f)) - 1.1f;
            float r1   = sdf_segment(px, py, 11.2f, 13.0f, 11.2f, 23.0f) - 0.9f;
            float r2   = sdf_segment(px, py, 14.0f, 13.0f, 14.0f, 23.0f) - 0.9f;
            float r3   = sdf_segment(px, py, 16.8f, 13.0f, 16.8f, 23.0f) - 0.9f;
            float d = fminf(fminf(lid, hdl), fminf(body, fminf(r1, fminf(r2, r3))));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_disk_icon(SDL_Renderer *r) {
    const int W = 28, H = 28;
    u32 buf[28 * 28];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float outer = sdf_rounded_box(px, py, 14.0f, 14.0f, 10.5f, 10.5f, 2.5f);
            float cut = (28.0f - px) + py - 9.5f;
            outer = fmaxf(outer, -cut);
            float ring = fabsf(outer) - 1.2f;
            float top_win = fabsf(sdf_rounded_box(px, py, 12.5f, 8.0f, 4.2f, 3.2f, 0.8f)) - 0.9f;
            float bot_lbl = fabsf(sdf_rounded_box(px, py, 14.0f, 19.0f, 5.5f, 3.8f, 1.0f)) - 0.9f;
            float d = fminf(ring, fminf(top_win, bot_lbl));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_small_file_icon(SDL_Renderer *r) {
    const int W = 16, H = 18;
    u32 buf[16 * 18];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float box = fabsf(sdf_rounded_box(px, py, 8.0f, 9.0f, 5.5f, 7.0f, 1.5f)) - 0.9f;
            float l1  = sdf_segment(px, py, 5.0f, 7.5f, 11.0f, 7.5f) - 0.7f;
            float l2  = sdf_segment(px, py, 5.0f, 11.0f, 9.5f, 11.0f) - 0.7f;
            float d   = fminf(box, fminf(l1, l2));
            blend_pixel(&buf[y * W + x], 255, 255, 255, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_step_check_icon(SDL_Renderer *r) {
    const int W = 18, H = 18;
    u32 buf[18 * 18];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float c1 = sdf_segment(px, py, 3.5f, 9.5f, 7.2f, 13.5f) - 1.25f;
            float c2 = sdf_segment(px, py, 7.2f, 13.5f, 14.5f, 4.8f) - 1.25f;
            blend_pixel(&buf[y * W + x], 52, 211, 153, clamp01(0.6f - fminf(c1, c2)));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_step_play_icon(SDL_Renderer *r) {
    const int W = 18, H = 18;
    u32 buf[18 * 18];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            /* Solid right-pointing triangle (5,4) -> (14,9) -> (5,14) */
            float e1 = (px - 5.0f);
            float e2 = (14.0f - px) * 5.0f - (py - 9.0f) * 9.0f;
            float e3 = (14.0f - px) * 5.0f + (py - 9.0f) * 9.0f;
            float d  = fminf(e1, fminf(e2 / 10.3f, e3 / 10.3f));
            blend_pixel(&buf[y * W + x], 34, 211, 238, clamp01(d + 0.5f));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_step_box_icon(SDL_Renderer *r) {
    const int W = 18, H = 18;
    u32 buf[18 * 18];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float d = fabsf(sdf_rounded_box(px, py, 9.0f, 9.0f, 5.5f, 5.5f, 1.5f)) - 0.85f;
            blend_pixel(&buf[y * W + x], 100, 116, 139, clamp01(0.6f - d));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_arrows_ud_icon(SDL_Renderer *r) {
    const int W = 24, H = 16;
    u32 buf[24 * 16];
    memset(buf, 0, sizeof(buf));
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            /* Left up triangle centered at x=6.5 */
            float u_y = 12.5f - py;
            float u_w = (py - 3.5f) * 0.55f;
            float a_up = (py >= 3.5f && py <= 12.5f) ? clamp01(u_w - fabsf(px - 6.5f) + 0.5f) : 0.0f;
            if (u_y < 0.0f) a_up = 0.0f;
            /* Right down triangle centered at x=17.5 */
            float d_w = (12.5f - py) * 0.55f;
            float a_dn = (py >= 3.5f && py <= 12.5f) ? clamp01(d_w - fabsf(px - 17.5f) + 0.5f) : 0.0f;
            blend_pixel(&buf[y * W + x], 203, 213, 225, fmaxf(a_up, a_dn));
        }
    }
    return make_rgba_texture(r, W, H, buf);
}

static SDL_Texture *bake_button_badge(SDL_Renderer *r, TTF_Font *font, const char *label) {
    const int S = 20;
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, S, S, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!surf) return NULL;
    u32 *px = (u32 *)surf->pixels;
    memset(px, 0, S * S * sizeof(u32));
    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            float dx = (float)x + 0.5f - (float)S * 0.5f;
            float dy = (float)y + 0.5f - (float)S * 0.5f;
            float a  = clamp01(0.5f - (sqrtf(dx * dx + dy * dy) - 9.2f));
            px[y * S + x] = pack_rgba(208, 218, 232, (u8)(a * 255.0f + 0.5f));
        }
    }
    if (font && label) {
        SDL_Surface *ts = TTF_RenderUTF8_Blended(font, label, (SDL_Color){ 14, 22, 38, 255 });
        if (ts) {
            SDL_Rect dst = { (S - ts->w) / 2, (S - ts->h) / 2, ts->w, ts->h };
            SDL_BlitSurface(ts, NULL, surf, &dst);
            SDL_FreeSurface(ts);
        }
    }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(r, surf);
    SDL_FreeSurface(surf);
    if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    return tex;
}

/* ================= Anti-Aliased Rounded Primitives ================= */
static void draw_rect_fill(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0 || c.a == 0) return;
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(r, &rc);
}

static void draw_rounded_fill(UiContext *ui, int x, int y, int w, int h, int rad, SDL_Color c) {
    if (w <= 0 || h <= 0 || c.a == 0) return;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;
    if (rad <= 0 || !ui->tex_corner_fill) {
        draw_rect_fill(ui->renderer, x, y, w, h, c);
        return;
    }

    SDL_Renderer *r = ui->renderer;
    SDL_SetTextureColorMod(ui->tex_corner_fill, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(ui->tex_corner_fill, c.a);

    SDL_Rect tl = { x,           y,           rad, rad };
    SDL_Rect tr = { x + w - rad, y,           rad, rad };
    SDL_Rect bl = { x,           y + h - rad, rad, rad };
    SDL_Rect br = { x + w - rad, y + h - rad, rad, rad };

    SDL_RenderCopyEx(r, ui->tex_corner_fill, NULL, &tl, 0.0, NULL, SDL_FLIP_NONE);
    SDL_RenderCopyEx(r, ui->tex_corner_fill, NULL, &tr, 0.0, NULL, SDL_FLIP_HORIZONTAL);
    SDL_RenderCopyEx(r, ui->tex_corner_fill, NULL, &bl, 0.0, NULL, SDL_FLIP_VERTICAL);
    SDL_RenderCopyEx(r, ui->tex_corner_fill, NULL, &br, 0.0, NULL,
                     (SDL_RendererFlip)(SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));

    /* Non-overlapping center fill rects */
    draw_rect_fill(r, x + rad, y,           w - 2 * rad, rad,         c);
    draw_rect_fill(r, x + rad, y + h - rad, w - 2 * rad, rad,         c);
    draw_rect_fill(r, x,       y + rad,     w,           h - 2 * rad, c);
}

static SDL_Texture *pick_ring_tex(UiContext *ui, int rad, int thick) {
    if (rad >= 16) return ui->tex_ring_r18_t2;
    if (rad >= 12) {
        if (thick >= 3) return ui->tex_ring_r14_t3;
        if (thick == 2) return ui->tex_ring_r14_t2;
        return ui->tex_ring_r14_t1;
    }
    if (rad >= 8) return (thick >= 2) ? ui->tex_ring_r10_t2 : ui->tex_ring_r10_t1;
    return ui->tex_ring_r6_t1;
}

static void draw_rounded_border(UiContext *ui, int x, int y, int w, int h, int rad, int thick, SDL_Color c) {
    if (w <= 0 || h <= 0 || c.a == 0 || thick <= 0) return;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;

    SDL_Texture *ring = pick_ring_tex(ui, rad, thick);
    SDL_Renderer *r = ui->renderer;
    if (!ring) {
        SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
        for (int i = 0; i < thick; i++) {
            SDL_Rect rc = { x + i, y + i, w - 2 * i, h - 2 * i };
            SDL_RenderDrawRect(r, &rc);
        }
        return;
    }

    SDL_SetTextureColorMod(ring, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(ring, c.a);

    SDL_Rect tl = { x,           y,           rad, rad };
    SDL_Rect tr = { x + w - rad, y,           rad, rad };
    SDL_Rect bl = { x,           y + h - rad, rad, rad };
    SDL_Rect br = { x + w - rad, y + h - rad, rad, rad };

    SDL_RenderCopyEx(r, ring, NULL, &tl, 0.0, NULL, SDL_FLIP_NONE);
    SDL_RenderCopyEx(r, ring, NULL, &tr, 0.0, NULL, SDL_FLIP_HORIZONTAL);
    SDL_RenderCopyEx(r, ring, NULL, &bl, 0.0, NULL, SDL_FLIP_VERTICAL);
    SDL_RenderCopyEx(r, ring, NULL, &br, 0.0, NULL,
                     (SDL_RendererFlip)(SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));

    draw_rect_fill(r, x + rad,     y,           w - 2 * rad, thick,       c);
    draw_rect_fill(r, x + rad,     y + h - thick, w - 2 * rad, thick,     c);
    draw_rect_fill(r, x,           y + rad,     thick,       h - 2 * rad, c);
    draw_rect_fill(r, x + w - thick, y + rad,   thick,       h - 2 * rad, c);
}

static void draw_rounded_glow(UiContext *ui, int x, int y, int w, int h, int rad, SDL_Color c) {
    static const int spreads[4] = { 3, 6, 9, 13 };
    static const u8  alphas[4]  = { 68, 38, 20, 9 };
    for (int i = 3; i >= 0; i--) {
        int s = spreads[i];
        SDL_Color gc = { c.r, c.g, c.b, alphas[i] };
        draw_rounded_border(ui, x - s, y - s, w + 2 * s, h + 2 * s, rad + s / 2, 3, gc);
    }
}

static void draw_gradient_pill_bar(UiContext *ui, int x, int y, int w, int h, double pct, bool is_purple) {
    int rad = h / 2;
    draw_rounded_fill(ui, x, y, w, h, rad, COL_TRACK);
    draw_rounded_border(ui, x, y, w, h, rad, 1, COL_TRACK_BORDER);

    if (pct <= 0.01) return;
    if (pct > 100.0) pct = 100.0;

    int fw = (int)((double)w * (pct / 100.0));
    if (fw < h) fw = h;
    if (fw > w) fw = w;

    SDL_Color left_c  = is_purple ? (SDL_Color){ 99, 102, 241, 255 }  : (SDL_Color){ 8, 145, 178, 255 };
    SDL_Color right_c = is_purple ? (SDL_Color){ 167, 139, 250, 255 } : (SDL_Color){ 103, 232, 249, 255 };
    SDL_Texture *grad = is_purple ? ui->tex_bar_purple : ui->tex_bar_cyan;

    /* Rounded left cap + gradient center + rounded right cap */
    SDL_SetTextureColorMod(ui->tex_corner_fill, left_c.r, left_c.g, left_c.b);
    SDL_SetTextureAlphaMod(ui->tex_corner_fill, 255);
    SDL_Rect l_top = { x, y,       rad, rad };
    SDL_Rect l_bot = { x, y + rad, rad, h - rad };
    SDL_RenderCopyEx(ui->renderer, ui->tex_corner_fill, NULL, &l_top, 0.0, NULL, SDL_FLIP_NONE);
    SDL_RenderCopyEx(ui->renderer, ui->tex_corner_fill, NULL, &l_bot, 0.0, NULL, SDL_FLIP_VERTICAL);

    int mid_w = fw - 2 * rad;
    if (mid_w > 0 && grad) {
        SDL_Rect mid = { x + rad, y, mid_w, h };
        SDL_RenderCopy(ui->renderer, grad, NULL, &mid);
    }

    SDL_SetTextureColorMod(ui->tex_corner_fill, right_c.r, right_c.g, right_c.b);
    SDL_SetTextureAlphaMod(ui->tex_corner_fill, 255);
    SDL_Rect r_top = { x + fw - rad, y,       rad, rad };
    SDL_Rect r_bot = { x + fw - rad, y + rad, rad, h - rad };
    SDL_RenderCopyEx(ui->renderer, ui->tex_corner_fill, NULL, &r_top, 0.0, NULL, SDL_FLIP_HORIZONTAL);
    SDL_RenderCopyEx(ui->renderer, ui->tex_corner_fill, NULL, &r_bot, 0.0, NULL,
                     (SDL_RendererFlip)(SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));
}

/* ================= LRU Text Rendering Cache ================= */
static u64 hash_str_fnv(const char *s) {
    u64 h = 14695981039346656037ULL;
    while (*s) {
        h ^= (u8)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static u32 pack_col_key(SDL_Color c) {
    return ((u32)c.r << 24) | ((u32)c.g << 16) | ((u32)c.b << 8) | (u32)c.a;
}

static UiTextCacheEntry *get_cached_text(UiContext *ui, TTF_Font *font, const char *text, SDL_Color c) {
    if (!ui || !font || !text || !text[0]) return NULL;
    size_t len = strlen(text);
    if (len >= sizeof(ui->text_cache[0].text)) return NULL;

    u32 ckey = pack_col_key(c);
    u64 h    = hash_str_fnv(text);

    int empty_slot = -1;
    int lru_slot   = 0;
    u32 oldest     = 0xFFFFFFFFu;

    for (int i = 0; i < UI_TEXT_CACHE_SIZE; i++) {
        UiTextCacheEntry *e = &ui->text_cache[i];
        if (e->tex) {
            if (e->font == font && e->color_key == ckey && e->text_hash == h && strcmp(e->text, text) == 0) {
                e->last_frame = ui->frame_counter;
                return e;
            }
            if (e->last_frame < oldest) {
                oldest   = e->last_frame;
                lru_slot = i;
            }
        } else if (empty_slot < 0) {
            empty_slot = i;
        }
    }

    int slot = (empty_slot >= 0) ? empty_slot : lru_slot;
    UiTextCacheEntry *e = &ui->text_cache[slot];
    if (e->tex) {
        SDL_DestroyTexture(e->tex);
        e->tex = NULL;
        g_ui_diag_tex_destroyed++;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text, c);
    if (!surf) return NULL;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (!tex) {
        SDL_FreeSurface(surf);
        return NULL;
    }
    g_ui_diag_tex_created++;

    e->font       = font;
    e->color_key  = ckey;
    e->text_hash  = h;
    memcpy(e->text, text, len + 1);
    e->tex        = tex;
    e->w          = surf->w;
    e->h          = surf->h;
    e->last_frame = ui->frame_counter;
    SDL_FreeSurface(surf);
    return e;
}

static int measure_text_w(UiContext *ui, TTF_Font *font, const char *text) {
    if (!font || !text || !text[0]) return 0;
    if (ui) {
        u64 h = hash_str_fnv(text);
        for (int i = 0; i < UI_TEXT_CACHE_SIZE; i++) {
            const UiTextCacheEntry *e = &ui->text_cache[i];
            if (e->tex && e->font == font && e->text_hash == h && strcmp(e->text, text) == 0) {
                return e->w;
            }
        }
    }
    int w = 0, h = 0;
    TTF_SizeUTF8(font, text, &w, &h);
    return w;
}

static void truncate_to_width(UiContext *ui, TTF_Font *font, const char *src, int max_w, char *out, size_t out_sz) {
    if (!src || !out || out_sz == 0) return;
    snprintf(out, out_sz, "%s", src);
    if (max_w <= 0 || measure_text_w(ui, font, out) <= max_w) return;

    size_t len = strlen(out);
    while (len > 1) {
        /* Step back whole UTF-8 codepoint */
        len--;
        while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) len--;
        char cand[256];
        snprintf(cand, sizeof(cand), "%.*s...", (int)len, out);
        if (measure_text_w(ui, font, cand) <= max_w) {
            snprintf(out, out_sz, "%s", cand);
            return;
        }
    }
    snprintf(out, out_sz, "...");
}

static int draw_text(UiContext *ui, TTF_Font *font, const char *text, int x, int y, SDL_Color c, int max_w) {
    if (!font || !text || !text[0]) return 0;
    char buf[256];
    const char *use = text;
    if (max_w > 0 && measure_text_w(ui, font, text) > max_w) {
        truncate_to_width(ui, font, text, max_w, buf, sizeof(buf));
        use = buf;
    }

    UiTextCacheEntry *ce = get_cached_text(ui, font, use, c);
    if (ce) {
        SDL_Rect dst = { x, y, ce->w, ce->h };
        SDL_RenderCopy(ui->renderer, ce->tex, NULL, &dst);
        return ce->w;
    }

    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, use, c);
    if (!surf) return 0;
    int w = surf->w;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ui->renderer, surf);
    if (tex) {
        SDL_Rect dst = { x, y, surf->w, surf->h };
        SDL_RenderCopy(ui->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
    return w;
}

static void draw_text_right(UiContext *ui, TTF_Font *font, const char *text, int right_x, int y, SDL_Color c) {
    if (!font || !text || !text[0]) return;
    int tw = measure_text_w(ui, font, text);
    draw_text(ui, font, text, right_x - tw, y, c, 0);
}

static void draw_text_centered(UiContext *ui, TTF_Font *font, const char *text, int cx, int y, SDL_Color c, int max_w) {
    if (!font || !text || !text[0]) return;
    char buf[256];
    const char *use = text;
    if (max_w > 0 && measure_text_w(ui, font, text) > max_w) {
        truncate_to_width(ui, font, text, max_w, buf, sizeof(buf));
        use = buf;
    }
    int tw = measure_text_w(ui, font, use);
    draw_text(ui, font, use, cx - tw / 2, y, c, 0);
}

/* Word-wraps text into at most max_lines lines and returns total drawn height */
static int draw_text_wrapped(UiContext *ui, TTF_Font *font, const char *text,
                             int x, int y, int max_w, int max_lines, int line_step, SDL_Color c) {
    if (!font || !text || !text[0] || max_lines <= 0) return 0;
    const char *p = text;
    int line = 0;

    while (*p && line < max_lines) {
        while (*p == ' ') p++;
        if (!*p) break;

        if (line == max_lines - 1) {
            draw_text(ui, font, p, x, y + line * line_step, c, max_w);
            line++;
            break;
        }

        /* Greedily fit whole words onto this line */
        char line_buf[256];
        line_buf[0] = '\0';
        const char *best_end = p;
        const char *scan = p;

        while (*scan) {
            const char *word_start = scan;
            while (*scan && *scan != ' ' && *scan != '\n') scan++;
            size_t len = (size_t)(scan - p);
            if (len >= sizeof(line_buf)) len = sizeof(line_buf) - 1;
            memcpy(line_buf, p, len);
            line_buf[len] = '\0';

            if (measure_text_w(ui, font, line_buf) <= max_w) {
                best_end = scan;
                if (*scan == '\n') { scan++; break; }
                while (*scan == ' ') scan++;
            } else {
                if (best_end == p) {
                    /* Single long word exceeds max_w: hard-truncate this line */
                    draw_text(ui, font, word_start, x, y + line * line_step, c, max_w);
                    best_end = scan;
                }
                break;
            }
        }

        if (best_end > p) {
            size_t flen = (size_t)(best_end - p);
            if (flen >= sizeof(line_buf)) flen = sizeof(line_buf) - 1;
            memcpy(line_buf, p, flen);
            line_buf[flen] = '\0';
            while (flen > 0 && line_buf[flen - 1] == ' ') line_buf[--flen] = '\0';
            draw_text(ui, font, line_buf, x, y + line * line_step, c, 0);
        }

        p = best_end;
        if (*p == '\n') p++;
        line++;
    }
    return line * line_step;
}

static void draw_tex(SDL_Renderer *r, SDL_Texture *tex, int x, int y, int w, int h) {
    if (!tex) return;
    SDL_Rect dst = { x, y, w, h };
    SDL_RenderCopy(r, tex, NULL, &dst);
}

static void draw_tex_tinted(SDL_Renderer *r, SDL_Texture *tex, int x, int y, int w, int h, SDL_Color c) {
    if (!tex) return;
    SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(tex, c.a);
    SDL_Rect dst = { x, y, w, h };
    SDL_RenderCopy(r, tex, NULL, &dst);
}

/* ================= Init / Exit ================= */
static TTF_Font *open_shared_font(const PlFontData *f, int pt_size, bool bold) {
    SDL_RWops *rw = SDL_RWFromConstMem(f->address, (int)f->size);
    if (!rw) return NULL;
    TTF_Font *font = TTF_OpenFontRW(rw, 1, pt_size);
    if (font && bold) {
        TTF_SetFontStyle(font, TTF_STYLE_BOLD);
    }
    return font;
}

bool ui_init(UiContext *ui) {
    memset(ui, 0, sizeof(*ui));

    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        LOG_ERROR("[UI] SDL_Init failed: %s", SDL_GetError());
        return false;
    }
    if (TTF_Init() < 0) {
        LOG_ERROR("[UI] TTF_Init failed: %s", TTF_GetError());
        SDL_Quit();
        return false;
    }

    ui->window = SDL_CreateWindow("NX XCI CONVERTER", 0, 0, UI_WIN_W, UI_WIN_H, SDL_WINDOW_FULLSCREEN);
    if (!ui->window) {
        LOG_ERROR("[UI] SDL_CreateWindow failed: %s", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return false;
    }

    ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ui->renderer) {
        ui->renderer = SDL_CreateRenderer(ui->window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ui->renderer) {
        LOG_ERROR("[UI] SDL_CreateRenderer failed: %s", SDL_GetError());
        SDL_DestroyWindow(ui->window);
        TTF_Quit();
        SDL_Quit();
        return false;
    }
    SDL_SetRenderDrawBlendMode(ui->renderer, SDL_BLENDMODE_BLEND);

    PlFontData std_font;
    Result rc = plGetSharedFontByType(&std_font, PlSharedFontType_Standard);
    if (R_SUCCEEDED(rc)) {
        ui->font_title   = open_shared_font(&std_font, 23, true);
        ui->font_mode_t  = open_shared_font(&std_font, 28, true);
        ui->font_clock   = open_shared_font(&std_font, 26, true);
        ui->font_pct_big = open_shared_font(&std_font, 36, true);
        ui->font_h2      = open_shared_font(&std_font, 20, true);
        ui->font_card_t  = open_shared_font(&std_font, 15, true);
        ui->font_body    = open_shared_font(&std_font, 15, false);
        ui->font_body_b  = open_shared_font(&std_font, 15, true);
        ui->font_meta    = open_shared_font(&std_font, 13, false);
        ui->font_badge   = open_shared_font(&std_font, 11, true);
    } else {
        LOG_RC_ERR("[UI] plGetSharedFontByType(Standard)", rc);
    }

    /* Bake crisp SDF primitives & icons once at startup */
    ui->tex_bg          = bake_background(ui->renderer);
    ui->tex_corner_fill = bake_corner_fill(ui->renderer, 32);
    ui->tex_bar_cyan    = bake_gradient_strip(ui->renderer,
                                              (SDL_Color){   8, 145, 178, 255 },
                                              (SDL_Color){  34, 211, 238, 255 },
                                              (SDL_Color){ 103, 232, 249, 255 });
    ui->tex_bar_purple  = bake_gradient_strip(ui->renderer,
                                              (SDL_Color){  99, 102, 241, 255 },
                                              (SDL_Color){ 124,  58, 237, 255 },
                                              (SDL_Color){ 167, 139, 250, 255 });

    ui->tex_ring_r14_t1 = bake_corner_ring(ui->renderer, 14, 1);
    ui->tex_ring_r14_t2 = bake_corner_ring(ui->renderer, 14, 2);
    ui->tex_ring_r14_t3 = bake_corner_ring(ui->renderer, 14, 3);
    ui->tex_ring_r18_t2 = bake_corner_ring(ui->renderer, 18, 2);
    ui->tex_ring_r10_t1 = bake_corner_ring(ui->renderer, 10, 1);
    ui->tex_ring_r10_t2 = bake_corner_ring(ui->renderer, 10, 2);
    ui->tex_ring_r6_t1  = bake_corner_ring(ui->renderer,  6, 1);

    ui->ico_app_logo       = bake_app_logo_icon(ui->renderer);
    ui->ico_mode_installed = bake_mode_installed_art(ui->renderer);
    ui->ico_mode_storage   = bake_mode_storage_art(ui->renderer);
    ui->ico_convert        = bake_convert_icon(ui->renderer);
    ui->ico_microsd        = bake_microsd_icon(ui->renderer);
    ui->ico_usb            = bake_usb_icon(ui->renderer);
    ui->ico_folder         = bake_folder_icon(ui->renderer);
    ui->ico_folder_up      = bake_folder_up_icon(ui->renderer);
    ui->ico_chk_off        = bake_checkbox_icon(ui->renderer, false);
    ui->ico_chk_on         = bake_checkbox_icon(ui->renderer, true);
    ui->ico_cancel_x       = bake_cancel_x_icon(ui->renderer);
    ui->ico_check_circle   = bake_check_circle_icon(ui->renderer);
    ui->ico_warn_circle    = bake_warn_circle_icon(ui->renderer);
    ui->ico_trash          = bake_trash_icon(ui->renderer);
    ui->ico_disk           = bake_disk_icon(ui->renderer);
    ui->ico_file_sm        = bake_small_file_icon(ui->renderer);
    ui->ico_step_check     = bake_step_check_icon(ui->renderer);
    ui->ico_step_play      = bake_step_play_icon(ui->renderer);
    ui->ico_step_box       = bake_step_box_icon(ui->renderer);
    ui->ico_arrows_ud      = bake_arrows_ud_icon(ui->renderer);
    ui->ico_arrows_lr      = bake_arrows_lr_icon(ui->renderer);

    ui->ico_btn_a     = bake_button_badge(ui->renderer, ui->font_badge, "A");
    ui->ico_btn_b     = bake_button_badge(ui->renderer, ui->font_badge, "B");
    ui->ico_btn_x     = bake_button_badge(ui->renderer, ui->font_badge, "X");
    ui->ico_btn_plus  = bake_button_badge(ui->renderer, ui->font_badge, "+");
    ui->ico_btn_minus = bake_button_badge(ui->renderer, ui->font_badge, "-");

    ui->screen = SCREEN_MODE_SELECT;

    LOG_INFO("[UI] SDL2 1280x720 dark-mode renderer initialized cleanly (NX XCI CONVERTER)");
    return true;
}

static void free_game_icons(UiContext *ui) {
    if (ui->game_icons) {
        for (u32 i = 0; i < ui->game_icon_count; i++) {
            if (ui->game_icons[i]) SDL_DestroyTexture(ui->game_icons[i]);
        }
        free(ui->game_icons);
        ui->game_icons = NULL;
    }
    ui->game_icon_count = 0;
}

void ui_exit(UiContext *ui) {
    if (!ui) return;
    free_game_icons(ui);
    for (int i = 0; i < UI_TEXT_CACHE_SIZE; i++) {
        if (ui->text_cache[i].tex) {
            SDL_DestroyTexture(ui->text_cache[i].tex);
            ui->text_cache[i].tex = NULL;
        }
    }

    SDL_Texture **texs[] = {
        &ui->tex_bg, &ui->tex_corner_fill, &ui->tex_bar_cyan, &ui->tex_bar_purple,
        &ui->tex_ring_r14_t1, &ui->tex_ring_r14_t2, &ui->tex_ring_r14_t3,
        &ui->tex_ring_r18_t2, &ui->tex_ring_r10_t1, &ui->tex_ring_r10_t2, &ui->tex_ring_r6_t1,
        &ui->ico_app_logo, &ui->ico_mode_installed, &ui->ico_mode_storage,
        &ui->ico_convert, &ui->ico_microsd, &ui->ico_usb,
        &ui->ico_folder, &ui->ico_folder_up, &ui->ico_chk_off, &ui->ico_chk_on,
        &ui->ico_cancel_x, &ui->ico_check_circle, &ui->ico_warn_circle,
        &ui->ico_trash, &ui->ico_disk, &ui->ico_file_sm,
        &ui->ico_step_check, &ui->ico_step_play, &ui->ico_step_box,
        &ui->ico_btn_a, &ui->ico_btn_b, &ui->ico_btn_x, &ui->ico_btn_plus, &ui->ico_btn_minus,
        &ui->ico_arrows_ud, &ui->ico_arrows_lr
    };
    for (size_t i = 0; i < sizeof(texs) / sizeof(texs[0]); i++) {
        if (*texs[i]) { SDL_DestroyTexture(*texs[i]); *texs[i] = NULL; }
    }

    TTF_Font **fonts[] = {
        &ui->font_title, &ui->font_mode_t, &ui->font_clock, &ui->font_pct_big, &ui->font_h2,
        &ui->font_card_t, &ui->font_body, &ui->font_body_b, &ui->font_meta, &ui->font_badge
    };
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (*fonts[i]) { TTF_CloseFont(*fonts[i]); *fonts[i] = NULL; }
    }

    if (ui->renderer) { SDL_DestroyRenderer(ui->renderer); ui->renderer = NULL; }
    if (ui->window)   { SDL_DestroyWindow(ui->window);     ui->window   = NULL; }
    TTF_Quit();
    SDL_Quit();
}

void ui_rebuild_game_icons(UiContext *ui, const GameCatalog *cat) {
    free_game_icons(ui);
    if (!cat || cat->count == 0) return;

    ui->game_icons = (SDL_Texture **)calloc(cat->count, sizeof(SDL_Texture *));
    if (!ui->game_icons) return;
    ui->game_icon_count = cat->count;

    for (u32 i = 0; i < cat->count; i++) {
        if (cat->games[i].has_icon && cat->games[i].icon_rgba) {
            ui->game_icons[i] = make_rgba_texture(ui->renderer, TITLE_ICON_DIM, TITLE_ICON_DIM,
                                                  cat->games[i].icon_rgba);
        }
    }
}

void ui_show_toast(UiContext *ui, const char *msg, bool is_success, u32 duration_ms) {
    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "%s", msg ? msg : "");
    ui->toast_is_success = is_success;
    ui->toast_until_tick = armGetSystemTick() + (armGetSystemTickFreq() * (u64)duration_ms) / 1000ULL;
}

void ui_show_error(UiContext *ui, const char *title, const char *body) {
    snprintf(ui->error_title, sizeof(ui->error_title), "%s", title ? title : "Error");
    snprintf(ui->error_body,  sizeof(ui->error_body),  "%s", body  ? body  : "Ocurrió un error inesperado.");
    ui->error_is_warning = false;
    ui->modal = MODAL_ERROR;
}

void ui_show_warning(UiContext *ui, const char *title, const char *body) {
    snprintf(ui->error_title, sizeof(ui->error_title), "%s", title ? title : "Aviso");
    snprintf(ui->error_body,  sizeof(ui->error_body),  "%s", body  ? body  : "");
    ui->error_is_warning = true;
    ui->modal = MODAL_ERROR;
}

bool ui_dest_bytes_enabled(const StorageSnapshot *st, u64 required_bytes, int opt_idx,
                           char *out_reason, size_t reason_sz) {
    if (out_reason && reason_sz > 0) out_reason[0] = '\0';
    if (opt_idx == 2) return true; /* Cancelar is always enabled */
    if (!st) return false;

    const u64 margin = 4ULL * 1024ULL * 1024ULL;
    const u64 req    = required_bytes;

    if (opt_idx == 0) {
        if (!st->sd.available) {
            if (out_reason) snprintf(out_reason, reason_sz, "MicroSD no disponible");
            return false;
        }
        if (st->sd.free_bytes < req + margin) {
            char f_s[32], r_s[32];
            storage_format_size_1dp(st->sd.free_bytes, f_s, sizeof(f_s));
            storage_format_size_1dp(req, r_s, sizeof(r_s));
            if (out_reason) snprintf(out_reason, reason_sz, "Espacio insuficiente: %s libres (Requerido: %s)", f_s, r_s);
            return false;
        }
        return true;
    }

    if (opt_idx == 1) {
        if (!st->usb.available) {
            if (out_reason) {
                snprintf(out_reason, reason_sz, "%s",
                         st->usb_fat32_rejected_stratos
                             ? "USB detectado en FAT32 no montado por CFW (usa exFAT/NTFS)"
                             : "No hay unidad USB conectada");
            }
            return false;
        }
        if (st->usb.write_protected) {
            if (out_reason) snprintf(out_reason, reason_sz, "Unidad USB protegida contra escritura");
            return false;
        }
        if (st->usb.free_bytes < req + margin) {
            char f_s[32], r_s[32];
            storage_format_size_1dp(st->usb.free_bytes, f_s, sizeof(f_s));
            storage_format_size_1dp(req, r_s, sizeof(r_s));
            if (out_reason) snprintf(out_reason, reason_sz, "Espacio insuficiente: %s libres (Requerido: %s)", f_s, r_s);
            return false;
        }
        return true;
    }

    return false;
}

bool ui_dest_option_enabled(const StorageSnapshot *st, const InstalledGame *game, int opt_idx,
                            char *out_reason, size_t reason_sz) {
    if (opt_idx == 2) return true;
    if (!game) return false;
    return ui_dest_bytes_enabled(st, game->xci_required_bytes, opt_idx, out_reason, reason_sz);
}

bool ui_summary_dest_enabled(const StorageSnapshot *st, const SuperXciAnalysis *an, int opt_idx,
                             char *out_reason, size_t reason_sz) {
    if (out_reason && reason_sz > 0) out_reason[0] = '\0';
    if (opt_idx == 2) return true;
    if (!an || an->valid_group_count == 0) {
        if (out_reason) snprintf(out_reason, reason_sz, "Bloqueado: falta archivo Base para crear Super XCI");
        return false;
    }
    return ui_dest_bytes_enabled(st, an->total_required_bytes, opt_idx, out_reason, reason_sz);
}

/* ================= Section Renderers ================= */
static void render_header(UiContext *ui, const GameCatalog *cat, const FileBrowserState *browser) {
    /* Left app icon + title + screen-specific subtitle */
    draw_tex(ui->renderer, ui->ico_app_logo, 30, 16, 48, 48);

    int tx = 90;
    int tw = draw_text(ui, ui->font_title, "NX XCI CONVERTER", tx, 16, COL_TEXT, 0);
    draw_text(ui, ui->font_body, "v1.0.0", tx + tw + 10, 23, COL_DIM, 0);

    char sub[128];
    if (ui->screen == SCREEN_MODE_SELECT) {
        snprintf(sub, sizeof(sub), "SELECCIONA EL MODO DE OPERACIÓN  •  SELECT OPERATION MODE");
    } else if (ui->screen == SCREEN_FILE_BROWSER) {
        if (browser && browser->at_root) {
            snprintf(sub, sizeof(sub), "EXPLORADOR DE ARCHIVOS  •  SELECCIONA ALMACENAMIENTO");
        } else {
            snprintf(sub, sizeof(sub), "EXPLORADOR DE ARCHIVOS  •  SELECCIONA ARCHIVOS PARA SUPER XCI");
        }
    } else if (ui->is_scanning) {
        snprintf(sub, sizeof(sub), "INSTALLED GAMES  •  SCANNING...");
    } else {
        snprintf(sub, sizeof(sub), "INSTALLED GAMES  •  %u %s FOUND",
                 (unsigned)(cat ? cat->count : 0),
                 (cat && cat->count == 1) ? "GAME" : "GAMES");
    }
    draw_text(ui, ui->font_meta, sub, tx, 45, COL_MUTED, 0);

    /* Right: 24h system clock */
    time_t now = time(NULL);
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    localtime_r(&now, &tmv);
    char clk[16];
    snprintf(clk, sizeof(clk), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    draw_text_right(ui, ui->font_clock, clk, UI_WIN_W - 32, 23, COL_TEXT);

    /* Subtle bottom divider */
    draw_rect_fill(ui->renderer, 0, 80, UI_WIN_W, 1, COL_DIVIDER);
}

static void render_storage_bars(UiContext *ui, const StorageSnapshot *st) {
    const int bar_y    = 130;
    const int bar_h    = 18;
    const int lbl_y    = 99;
    const int sd_x     = 32;
    const int col_w    = 594;
    const int usb_x    = 654;

    /* ---- Left: MicroSD Storage ---- */
    int cx = sd_x;
    cx += draw_text(ui, ui->font_body, "MicroSD Storage: ", cx, lbl_y, COL_MUTED, 0);
    if (st && st->sd.available) {
        char u_s[32], t_s[32], f_s[32], main_s[96], free_s[64], pct_s[16];
        storage_format_size_1dp(st->sd.used_bytes, u_s, sizeof(u_s));
        storage_format_capacity_compact(st->sd.total_bytes, t_s, sizeof(t_s));
        storage_format_size_1dp(st->sd.free_bytes, f_s, sizeof(f_s));
        snprintf(main_s, sizeof(main_s), "%s / %s", u_s, t_s);
        snprintf(free_s, sizeof(free_s), " (Free: %s)", f_s);
        cx += draw_text(ui, ui->font_body_b, main_s, cx, lbl_y, COL_TEXT, 0);
        draw_text(ui, ui->font_body, free_s, cx, lbl_y, COL_MUTED, 0);

        snprintf(pct_s, sizeof(pct_s), "%.1f%%", st->sd.used_percent);
        draw_text_right(ui, ui->font_body_b, pct_s, sd_x + col_w, lbl_y, COL_CYAN);
        draw_gradient_pill_bar(ui, sd_x, bar_y, col_w, bar_h, st->sd.used_percent, false);
    } else {
        draw_text(ui, ui->font_body_b, "Not Available", cx, lbl_y, COL_DIM, 0);
        draw_text_right(ui, ui->font_body_b, "--", sd_x + col_w, lbl_y, COL_DIM);
        draw_gradient_pill_bar(ui, sd_x, bar_y, col_w, bar_h, 0.0, false);
    }

    /* ---- Right: USB Storage ---- */
    cx = usb_x;
    cx += draw_text(ui, ui->font_body, "USB Storage: ", cx, lbl_y, COL_MUTED, 0);
    if (st && st->usb.available) {
        char u_s[32], t_s[32], f_s[32], main_s[96], free_s[64], pct_s[16];
        storage_format_size_1dp(st->usb.used_bytes, u_s, sizeof(u_s));
        storage_format_capacity_compact(st->usb.total_bytes, t_s, sizeof(t_s));
        storage_format_size_1dp(st->usb.free_bytes, f_s, sizeof(f_s));
        snprintf(main_s, sizeof(main_s), "%s / %s", u_s, t_s);
        snprintf(free_s, sizeof(free_s), " (Free: %s)", f_s);
        cx += draw_text(ui, ui->font_body_b, main_s, cx, lbl_y, COL_TEXT, 0);
        draw_text(ui, ui->font_body, free_s, cx, lbl_y, COL_MUTED, 0);

        snprintf(pct_s, sizeof(pct_s), "%.0f%%", st->usb.used_percent);
        draw_text_right(ui, ui->font_body_b, pct_s, usb_x + col_w, lbl_y, COL_PURPLE_TXT);
        draw_gradient_pill_bar(ui, usb_x, bar_y, col_w, bar_h, st->usb.used_percent, true);
    } else {
        draw_text(ui, ui->font_body_b, "Not Connected", cx, lbl_y, COL_DIM, 0);
        draw_text_right(ui, ui->font_body_b, "--", usb_x + col_w, lbl_y, COL_DIM);
        draw_gradient_pill_bar(ui, usb_x, bar_y, col_w, bar_h, 0.0, true);
    }

    /* Compact subtle divider right above game grid */
    draw_rect_fill(ui->renderer, 0, 174, UI_WIN_W, 1, COL_DIVIDER);
}

static void render_game_card(UiContext *ui, const InstalledGame *g, SDL_Texture *icon_tex,
                             int x, int y, int w, int h, bool selected) {
    if (selected) {
        SDL_Color accent = g->is_host_override ? COL_AMBER : COL_CYAN;
        draw_rounded_glow(ui, x, y, w, h, 14, accent);
        draw_rounded_fill(ui, x, y, w, h, 14, COL_CARD_SEL);
        draw_rounded_border(ui, x, y, w, h, 14, 3, accent);
    } else {
        draw_rounded_fill(ui, x, y, w, h, 14, COL_CARD);
        draw_rounded_border(ui, x, y, w, h, 14, 1,
                            g->is_host_override ? (SDL_Color){ 120, 82, 26, 255 } : COL_CARD_BORDER);
    }

    /* Official game icon (82x82 with baked rounded corners) */
    const int ico_x = x + 16;
    const int ico_y = y + 16;
    const int ico_s = 82;
    if (icon_tex) {
        draw_tex(ui->renderer, icon_tex, ico_x, ico_y, ico_s, ico_s);
        draw_rounded_border(ui, ico_x, ico_y, ico_s, ico_s, 10, 1, (SDL_Color){ 60, 82, 114, 180 });
    } else {
        draw_rounded_fill(ui, ico_x, ico_y, ico_s, ico_s, 10, COL_MODAL_INSET);
        draw_rounded_border(ui, ico_x, ico_y, ico_s, ico_s, 10, 1, COL_CARD_BORDER);
        draw_text_centered(ui, ui->font_h2, "NX", ico_x + ico_s / 2, ico_y + 28, COL_CYAN, 0);
    }

    /* Title (wrapped up to 3 lines) + status badge */
    const int txt_x = x + 110;
    const int txt_w = w - 124;
    int title_h = draw_text_wrapped(ui, ui->font_card_t, g->name, txt_x, y + 14, txt_w, 3, 19, COL_TEXT);

    char badge[48];
    if (g->is_host_override) {
        snprintf(badge, sizeof(badge), "%s • EN USO (R)", g->has_dlc ? "BASE + DLC" : "BASE GAME");
    } else if (selected) {
        snprintf(badge, sizeof(badge), "%s • READY", g->has_dlc ? "BASE + DLC" : "BASE GAME");
    } else {
        snprintf(badge, sizeof(badge), "%s", g->has_dlc ? "BASE + DLC" : "BASE GAME");
    }

    int badge_y = y + 16 + title_h + 6;
    if (badge_y > y + 88) badge_y = y + 88;
    int bw = measure_text_w(ui, ui->font_badge, badge) + 16;
    if (bw > txt_w) bw = txt_w;

    if (g->is_host_override) {
        draw_rounded_fill(ui, txt_x, badge_y, bw, 22, 6, COL_AMBER_PILL);
        draw_rounded_border(ui, txt_x, badge_y, bw, 22, 6, 1, COL_AMBER);
        draw_text(ui, ui->font_badge, badge, txt_x + 8, badge_y + 4, COL_AMBER_LT, bw - 12);
    } else if (selected) {
        draw_rounded_fill(ui, txt_x, badge_y, bw, 22, 6, COL_EMERALD_PILL);
        draw_rounded_border(ui, txt_x, badge_y, bw, 22, 6, 1, COL_EMERALD);
        draw_text(ui, ui->font_badge, badge, txt_x + 8, badge_y + 4, COL_EMERALD_LT, bw - 12);
    } else {
        draw_rounded_fill(ui, txt_x, badge_y, bw, 22, 6, COL_BADGE_BG);
        draw_rounded_border(ui, txt_x, badge_y, bw, 22, 6, 1, COL_BADGE_BORDER);
        draw_text(ui, ui->font_badge, badge, txt_x + 8, badge_y + 4, COL_TEXT_SUB, bw - 12);
    }

    /* Inner horizontal separator */
    draw_rect_fill(ui->renderer, x + 16, y + 118, w - 32, 1, COL_CARD_INNER_LN);

    /* Metadata line 1: Publisher • vX.X.X • XX.X GB (protect version & size from clipping) */
    char sz_s[32], suffix[80], pub_trunc[96], meta1[192];
    storage_format_size_1dp(g->total_bytes, sz_s, sizeof(sz_s));
    snprintf(suffix, sizeof(suffix), " • %s • %s", g->display_version, sz_s);
    int suf_w = measure_text_w(ui, ui->font_meta, suffix);
    int pub_max = (w - 32) - suf_w;
    if (pub_max < 54) pub_max = 54;
    truncate_to_width(ui, ui->font_meta, g->publisher, pub_max, pub_trunc, sizeof(pub_trunc));
    snprintf(meta1, sizeof(meta1), "%s%s", pub_trunc, suffix);
    draw_text(ui, ui->font_meta, meta1, x + 16, y + 127, COL_MUTED, w - 32);

    /* Metadata line 2: Installed: NAND / SD Card */
    char meta2[64];
    snprintf(meta2, sizeof(meta2), "Installed: %s", titles_location_str(g->location));
    draw_text(ui, ui->font_meta, meta2, x + 16, y + 148, COL_MUTED, w - 32);

    /* Selected card inner CTA footer */
    if (selected) {
        int px = x + 16;
        int py = y + h - 35;
        if (g->is_host_override) {
            draw_text(ui, ui->font_meta, "Bloqueado: abierto con (R)", px, py + 1, COL_AMBER_LT, w - 32);
        } else {
            px += draw_text(ui, ui->font_meta, "Press ", px, py + 1, COL_TEXT_SUB, 0);
            draw_tex(ui->renderer, ui->ico_btn_a, px + 1, py, 18, 18);
            px += 22;
            draw_text(ui, ui->font_meta, " to Convert to XCI", px, py + 1, COL_TEXT_SUB, 0);
        }
    }
}

static void render_grid(UiContext *ui, const GameCatalog *cat) {
    ui->hit.card_drawn_count = 0;

    const int start_x = 32;
    const int start_y = 194;
    const int card_w  = 290;
    const int card_h  = 216;
    const int gap_x   = 18;
    const int gap_y   = 18;

    if (ui->is_scanning) {
        int bw = 540, bh = 150;
        int bx = (UI_WIN_W - bw) / 2;
        int by = start_y + (card_h * 2 + gap_y - bh) / 2;
        draw_rounded_fill(ui, bx, by, bw, bh, 14, COL_CARD);
        draw_rounded_border(ui, bx, by, bw, bh, 14, 1, COL_CARD_BORDER);
        draw_text_centered(ui, ui->font_h2, "Escaneando juegos instalados...", bx + bw / 2, by + 32, COL_TEXT, 0);
        draw_text_centered(ui, ui->font_meta, "Consultando NAND y MicroSD (NS / NCM)", bx + bw / 2, by + 66, COL_MUTED, 0);

        /* Smooth animated scanning pulse */
        int px = bx + 48, py = by + 104, pw = bw - 96, ph = 12;
        draw_rounded_fill(ui, px, py, pw, ph, 6, COL_TRACK);
        double t = (double)(SDL_GetTicks() % 1300u) / 1300.0;
        double pos = 0.5 - 0.5 * cos(t * 2.0 * 3.1415926535);
        int sw = pw / 3;
        int sx = px + (int)((double)(pw - sw) * pos);
        draw_rounded_fill(ui, sx, py, sw, ph, 6, COL_CYAN);
        return;
    }

    if (!cat || cat->count == 0) {
        int bw = 580, bh = 144;
        int bx = (UI_WIN_W - bw) / 2;
        int by = start_y + (card_h * 2 + gap_y - bh) / 2;
        draw_rounded_fill(ui, bx, by, bw, bh, 14, COL_CARD);
        draw_rounded_border(ui, bx, by, bw, bh, 14, 1, COL_CARD_BORDER);
        draw_text_centered(ui, ui->font_h2, "No se encontraron juegos (> 500 MB)", bx + bw / 2, by + 40, COL_TEXT, 0);
        draw_text_centered(ui, ui->font_body, "Solo se muestran juegos instalados que ocupen más de 500 MB.",
                           bx + bw / 2, by + 80, COL_MUTED, 0);
        return;
    }

    int first_idx = ui->scroll_row * UI_GRID_COLS;
    for (int slot = 0; slot < UI_GRID_VISIBLE; slot++) {
        int idx = first_idx + slot;
        if (idx < 0 || idx >= (int)cat->count) break;

        int row = slot / UI_GRID_COLS;
        int col = slot % UI_GRID_COLS;
        int cx  = start_x + col * (card_w + gap_x);
        int cy  = start_y + row * (card_h + gap_y);

        SDL_Texture *ico = (ui->game_icons && (u32)idx < ui->game_icon_count) ? ui->game_icons[idx] : NULL;
        bool is_sel = (idx == ui->selected_idx);
        render_game_card(ui, &cat->games[idx], ico, cx, cy, card_w, card_h, is_sel);

        int hidx = ui->hit.card_drawn_count++;
        ui->hit.card_rects[hidx]    = (SDL_Rect){ cx, cy, card_w, card_h };
        ui->hit.card_game_idx[hidx] = idx;
    }

    /* Subtle scrollbar when > 2 rows */
    int total_rows = ((int)cat->count + UI_GRID_COLS - 1) / UI_GRID_COLS;
    if (total_rows > UI_GRID_ROWS) {
        int track_x = UI_WIN_W - 16;
        int track_y = start_y;
        int track_h = card_h * UI_GRID_ROWS + gap_y;
        draw_rounded_fill(ui, track_x, track_y, 6, track_h, 3, COL_TRACK);

        int thumb_h = (track_h * UI_GRID_ROWS) / total_rows;
        if (thumb_h < 42) thumb_h = 42;
        int max_scroll = total_rows - UI_GRID_ROWS;
        int thumb_y = track_y + ((track_h - thumb_h) * ui->scroll_row) / max_scroll;
        draw_rounded_fill(ui, track_x, thumb_y, 6, thumb_h, 3, COL_CYAN);
    }
}

/* ================= Screen 0: Mode Selection (Reference Image 1) ================= */
static void render_mode_select(UiContext *ui, const GameCatalog *cat) {
    const int card_y = 196;
    const int card_h = 442;
    const int card_w = 596;
    const int card_x[2] = { 32, 652 };

    for (int i = 0; i < 2; i++) {
        int x = card_x[i], y = card_y, w = card_w, h = card_h;
        bool sel = (ui->mode_sel == i);
        ui->hit.mode_card_rects[i] = (SDL_Rect){ x, y, w, h };

        if (sel) {
            SDL_Color accent = (i == 0) ? COL_CYAN : COL_CYAN;
            SDL_Color fill   = (i == 0) ? (SDL_Color){ 19, 44, 66, 246 } : (SDL_Color){ 24, 38, 66, 246 };
            draw_rounded_glow(ui, x, y, w, h, 16, accent);
            draw_rounded_fill(ui, x, y, w, h, 16, fill);
            draw_rounded_border(ui, x, y, w, h, 16, 3, accent);
        } else {
            draw_rounded_fill(ui, x, y, w, h, 16, COL_CARD);
            draw_rounded_border(ui, x, y, w, h, 16, 1, COL_CARD_BORDER);
        }

        /* Large centered vector illustration */
        SDL_Texture *art = (i == 0) ? ui->ico_mode_installed : ui->ico_mode_storage;
        draw_tex(ui->renderer, art, x + (w - 220) / 2, y + 36, 220, 128);

        /* Centered bold 2-line title (no descriptive paragraphs) */
        if (i == 0) {
            draw_text_centered(ui, ui->font_mode_t, "Convertir Juegos", x + w / 2, y + 186, COL_TEXT, w - 48);
            draw_text_centered(ui, ui->font_mode_t, "Instalados",       x + w / 2, y + 224, COL_TEXT, w - 48);
        } else {
            draw_text_centered(ui, ui->font_mode_t, "Convertir Archivos en", x + w / 2, y + 186, COL_TEXT, w - 48);
            draw_text_centered(ui, ui->font_mode_t, "Almacenamiento",        x + w / 2, y + 224, COL_TEXT, w - 48);
        }

        /* Bottom-left badge pill */
        char badge[96];
        if (i == 0) {
            if (ui->is_scanning) {
                snprintf(badge, sizeof(badge), "Escaneando juegos...");
            } else {
                u32 cnt = cat ? cat->count : 0;
                snprintf(badge, sizeof(badge), "%u %s", (unsigned)cnt,
                         (cnt == 1) ? "juego detectado" : "juegos detectados");
            }
            int bw = measure_text_w(ui, ui->font_meta, badge) + 26;
            int bx = x + 28, by = y + h - 102;
            draw_rounded_fill(ui, bx, by, bw, 30, 8, COL_CYAN_BOX_BG);
            draw_rounded_border(ui, bx, by, bw, 30, 8, 1, (SDL_Color){ 34, 211, 238, 180 });
            draw_text(ui, ui->font_meta, badge, bx + 13, by + 6, (SDL_Color){ 103, 232, 249, 255 }, 0);
        } else {
            snprintf(badge, sizeof(badge), "Explorador de archivos (.nsp, .nsz, .xci, .xcz)");
            int bw = measure_text_w(ui, ui->font_meta, badge) + 26;
            int bx = x + 28, by = y + h - 102;
            draw_rounded_fill(ui, bx, by, bw, 30, 8, COL_PURPLE_OPT_BG);
            draw_rounded_border(ui, bx, by, bw, 30, 8, 1, (SDL_Color){ 139, 92, 246, 190 });
            draw_text(ui, ui->font_meta, badge, bx + 13, by + 6, (SDL_Color){ 196, 181, 253, 255 }, 0);
        }

        /* Bottom inner separator & CTA row */
        int sep_y = y + h - 56;
        draw_rect_fill(ui->renderer, x + 24, sep_y, w - 48, 1, COL_CARD_INNER_LN);

        int foot_y = sep_y + 17;
        int px = x + 28;
        if (i == 0) {
            px += draw_text(ui, ui->font_body, "Presiona ", px, foot_y, COL_TEXT_SUB, 0);
            draw_tex(ui->renderer, ui->ico_btn_a, px + 2, foot_y + 1, 19, 19);
            px += 25;
            draw_text(ui, ui->font_body, " para abrir lista de juegos", px, foot_y, COL_TEXT_SUB, 0);
        } else {
            px += draw_text(ui, ui->font_body, "Seleccionar con ", px, foot_y, COL_TEXT_SUB, 0);
            draw_tex(ui->renderer, ui->ico_btn_a, px + 2, foot_y + 1, 19, 19);
        }

        if (sel) {
            const char *sel_lbl = "SELECCIONADO";
            int sw = measure_text_w(ui, ui->font_badge, sel_lbl) + 22;
            int sx = x + w - 28 - sw;
            int sy = foot_y - 2;
            draw_rounded_fill(ui, sx, sy, sw, 24, 12, COL_CYAN_BOX_BG);
            draw_rounded_border(ui, sx, sy, sw, 24, 12, 1, COL_CYAN);
            draw_text_centered(ui, ui->font_badge, sel_lbl, sx + sw / 2, sy + 5, (SDL_Color){ 103, 232, 249, 255 }, 0);
        }
    }
}

/* ================= Screen 2: Simple Full-Width File Browser (Reference Image 2) ================= */
static void render_file_browser(UiContext *ui, const FileBrowserState *fb) {
    ui->hit.browser_drawn_count = 0;
    if (!fb) return;

    /* Path bar (full width, no tabs, no preview panel) */
    const int px = 32, py = 194, pw = 1216, ph = 42;
    draw_rounded_fill(ui, px, py, pw, ph, 10, COL_MODAL_INSET);
    draw_rounded_border(ui, px, py, pw, ph, 10, 1, COL_CARD_BORDER);

    draw_tex_tinted(ui->renderer, ui->ico_folder, px + 16, py + 11, 22, 19, COL_CYAN_TITLE);

    int sel_badge_w = 0;
    if (fb->selection.count > 0) {
        char sel_txt[96], sz_s[32];
        storage_format_size_1dp(fb->selection.total_bytes, sz_s, sizeof(sz_s));
        snprintf(sel_txt, sizeof(sel_txt), "%u %s (%s)",
                 (unsigned)fb->selection.count,
                 (fb->selection.count == 1) ? "archivo seleccionado" : "archivos seleccionados",
                 sz_s);
        sel_badge_w = measure_text_w(ui, ui->font_meta, sel_txt) + 24;
        int bx = px + pw - 10 - sel_badge_w;
        int by = py + 7;
        draw_rounded_fill(ui, bx, by, sel_badge_w, 28, 8, COL_EMERALD_PILL);
        draw_rounded_border(ui, bx, by, sel_badge_w, 28, 8, 1, COL_EMERALD);
        draw_text(ui, ui->font_meta, sel_txt, bx + 12, by + 5, COL_EMERALD_LT, 0);
        sel_badge_w += 20;
    }

    char path_lbl[640];
    if (fb->at_root) {
        snprintf(path_lbl, sizeof(path_lbl), "Almacenamiento: %s", fb->current_display_path);
    } else {
        snprintf(path_lbl, sizeof(path_lbl), "Ruta: %s", fb->current_display_path);
    }
    draw_text(ui, ui->font_body, path_lbl, px + 48, py + 11, COL_CYAN_TITLE, pw - 64 - sel_badge_w);

    /* List Area */
    const int lx = 32, ly = 252, lw = 1216;

    if (fb->at_root) {
        /* Root Storage Cards (matching Image 2 exact aesthetic) */
        int ry = ly;
        const int rh = 94;
        const int gap = 16;
        for (u32 i = 0; i < fb->entry_count && i < UI_BROWSER_VISIBLE; i++) {
            const FileBrowserEntry *e = &fb->entries[i];
            bool focused = ((int)i == fb->selected_row);

            SDL_Color bg = COL_CARD;
            SDL_Color bd = COL_CARD_BORDER;
            int b_thick  = 1;
            if (!e->enabled) {
                bg = (SDL_Color){ 17, 25, 39, 200 };
                bd = (SDL_Color){ 36, 48, 68, 255 };
            } else if (focused) {
                bg = e->is_usb ? COL_PURPLE_OPT_BG : COL_CYAN_OPT_BG;
                bd = e->is_usb ? COL_PURPLE : COL_CYAN;
                b_thick = 2;
                draw_rounded_glow(ui, lx, ry, lw, rh, 14, bd);
            }

            draw_rounded_fill(ui, lx, ry, lw, rh, 14, bg);
            draw_rounded_border(ui, lx, ry, lw, rh, 14, b_thick, bd);

            /* Left large device icon */
            if (e->kind == FB_ENTRY_DRIVE_SD) {
                draw_tex_tinted(ui->renderer, ui->ico_microsd, lx + 26, ry + 26, 34, 42,
                                e->enabled ? COL_CYAN : COL_DIM);
            } else {
                draw_tex_tinted(ui->renderer, ui->ico_usb, lx + 26, ry + 26, 34, 42,
                                e->enabled ? COL_PURPLE : COL_DIM);
            }

            /* Mini folder icon + device name + subtitle */
            int tx = lx + 82;
            draw_tex_tinted(ui->renderer, ui->ico_folder, tx, ry + 22, 22, 18,
                            e->enabled ? (e->is_usb ? COL_PURPLE_TXT : COL_CYAN_TITLE) : COL_DIM);
            draw_text(ui, ui->font_h2, e->name, tx + 30, ry + 18,
                      e->enabled ? COL_TEXT : COL_DIM, lw - 320);
            draw_text(ui, ui->font_meta, e->subtitle, tx, ry + 52,
                      e->enabled ? COL_MUTED : COL_DIM, lw - 300);

            /* Right CTA button pill */
            if (!e->enabled) {
                const char *na = "No disponible";
                int pw_b = measure_text_w(ui, ui->font_meta, na) + 24;
                int bx = lx + lw - 24 - pw_b, by = ry + (rh - 34) / 2;
                draw_rounded_fill(ui, bx, by, pw_b, 34, 8, COL_MODAL_INSET);
                draw_rounded_border(ui, bx, by, pw_b, 34, 8, 1, (SDL_Color){ 44, 56, 78, 255 });
                draw_text(ui, ui->font_meta, na, bx + 12, by + 8, COL_DIM, 0);
            } else if (focused) {
                const char *lbl = "Abrir dispositivo";
                int pw_b = 26 + measure_text_w(ui, ui->font_meta, lbl) + 24;
                int bx = lx + lw - 24 - pw_b, by = ry + (rh - 36) / 2;
                SDL_Color pill_bg = e->is_usb ? (SDL_Color){ 58, 36, 112, 255 } : COL_CYAN_BOX_BG;
                SDL_Color pill_bd = e->is_usb ? COL_PURPLE : COL_CYAN;
                draw_rounded_fill(ui, bx, by, pw_b, 36, 9, pill_bg);
                draw_rounded_border(ui, bx, by, pw_b, 36, 9, 1, pill_bd);
                draw_tex(ui->renderer, ui->ico_btn_a, bx + 11, by + 9, 18, 18);
                draw_text(ui, ui->font_meta, lbl, bx + 35, by + 9, COL_TEXT, 0);
            } else {
                const char *l1 = "Presiona ";
                const char *l2 = " para abrir";
                int w1 = measure_text_w(ui, ui->font_meta, l1);
                int w2 = measure_text_w(ui, ui->font_meta, l2);
                int pw_b = w1 + 22 + w2 + 24;
                int bx = lx + lw - 24 - pw_b, by = ry + (rh - 34) / 2;
                draw_rounded_fill(ui, bx, by, pw_b, 34, 8, COL_BADGE_BG);
                draw_rounded_border(ui, bx, by, pw_b, 34, 8, 1, COL_BADGE_BORDER);
                int cx = bx + 12;
                cx += draw_text(ui, ui->font_meta, l1, cx, by + 8, COL_MUTED, 0);
                draw_tex(ui->renderer, ui->ico_btn_a, cx + 1, by + 8, 18, 18);
                draw_text(ui, ui->font_meta, l2, cx + 21, by + 8, COL_MUTED, 0);
            }

            int hidx = ui->hit.browser_drawn_count++;
            ui->hit.browser_row_rects[hidx] = (SDL_Rect){ lx, ry, lw, rh };
            ui->hit.browser_row_idx[hidx]   = (int)i;
            ry += rh + gap;
        }
        return;
    }

    /* Subfolder / File List (6 visible rows, full width) */
    const int rh  = 56;
    const int gap = 9;
    int list_w = (fb->entry_count > UI_BROWSER_VISIBLE) ? (lw - 16) : lw;

    if (fb->entry_count <= 1) {
        /* Only ".." exists -> draw ".." plus helpful empty folder note below */
        draw_rounded_fill(ui, lx, ly + rh + 24, lw, 118, 14, COL_CARD);
        draw_rounded_border(ui, lx, ly + rh + 24, lw, 118, 14, 1, COL_CARD_BORDER);
        draw_text_centered(ui, ui->font_h2, "No hay carpetas ni archivos compatibles aquí",
                           lx + lw / 2, ly + rh + 54, COL_TEXT_SUB, 0);
        draw_text_centered(ui, ui->font_meta,
                           "Solo se muestran carpetas y archivos .nsp, .nsz, .xci y .xcz.",
                           lx + lw / 2, ly + rh + 88, COL_MUTED, 0);
    }

    for (int slot = 0; slot < UI_BROWSER_VISIBLE; slot++) {
        int idx = fb->scroll_top + slot;
        if (idx < 0 || idx >= (int)fb->entry_count) break;

        const FileBrowserEntry *e = &fb->entries[idx];
        bool focused  = (idx == fb->selected_row);
        bool selected = (e->kind == FB_ENTRY_FILE) && file_browser_is_selected(fb, e->full_path);

        int ry = ly + slot * (rh + gap);

        SDL_Color bg = COL_CARD;
        SDL_Color bd = COL_CARD_BORDER;
        int b_thick  = 1;
        if (focused) {
            bg = selected ? COL_EMERALD_BG : COL_CYAN_OPT_BG;
            bd = selected ? COL_EMERALD    : COL_CYAN;
            b_thick = 2;
            draw_rounded_glow(ui, lx, ry, list_w, rh, 10, bd);
        } else if (selected) {
            bg = (SDL_Color){ 16, 44, 44, 235 };
            bd = COL_EMERALD;
            b_thick = 1;
        }

        draw_rounded_fill(ui, lx, ry, list_w, rh, 10, bg);
        draw_rounded_border(ui, lx, ry, list_w, rh, 10, b_thick, bd);

        if (e->kind == FB_ENTRY_PARENT_DIR) {
            draw_tex_tinted(ui->renderer, ui->ico_folder_up, lx + 18, ry + 17, 26, 22, COL_AMBER_LT);
            draw_text(ui, ui->font_body_b, e->name, lx + 56, ry + 10, COL_TEXT, list_w - 200);
            draw_text(ui, ui->font_meta, e->subtitle, lx + 56, ry + 32, COL_MUTED, list_w - 200);
        } else if (e->kind == FB_ENTRY_DIR) {
            draw_tex_tinted(ui->renderer, ui->ico_folder, lx + 18, ry + 17, 26, 22, COL_CYAN_TITLE);
            draw_text(ui, ui->font_body_b, e->name, lx + 56, ry + 17, COL_TEXT, list_w - 190);

            const char *tag = "CARPETA";
            int tw = measure_text_w(ui, ui->font_badge, tag) + 18;
            int bx = lx + list_w - 18 - tw;
            draw_rounded_fill(ui, bx, ry + 16, tw, 24, 6, COL_BADGE_BG);
            draw_rounded_border(ui, bx, ry + 16, tw, 24, 6, 1, COL_BADGE_BORDER);
            draw_text_centered(ui, ui->font_badge, tag, bx + tw / 2, ry + 21, COL_MUTED, 0);
        } else {
            /* Compatible File Row (.nsp / .nsz / .xci / .xcz) */
            draw_tex(ui->renderer, selected ? ui->ico_chk_on : ui->ico_chk_off, lx + 18, ry + 17, 22, 22);

            /* Format badge */
            const char *fstr = file_browser_format_str(e->format);
            SDL_Color fbg = COL_CYAN_BOX_BG, fbd = COL_CYAN, ftx = (SDL_Color){ 103, 232, 249, 255 };
            if (e->format == PKG_FMT_NSZ) {
                fbg = COL_PURPLE_OPT_BG; fbd = COL_PURPLE; ftx = (SDL_Color){ 196, 181, 253, 255 };
            } else if (e->format == PKG_FMT_XCI) {
                fbg = COL_EMERALD_PILL; fbd = COL_EMERALD; ftx = COL_EMERALD_LT;
            } else if (e->format == PKG_FMT_XCZ) {
                fbg = COL_AMBER_PILL; fbd = COL_AMBER; ftx = COL_AMBER_LT;
            }
            draw_rounded_fill(ui, lx + 52, ry + 16, 46, 24, 6, fbg);
            draw_rounded_border(ui, lx + 52, ry + 16, 46, 24, 6, 1, fbd);
            draw_text_centered(ui, ui->font_badge, fstr, lx + 75, ry + 21, ftx, 0);

            /* Right side: size + optional SELECCIONADO pill */
            int right_cursor = lx + list_w - 16;
            if (selected) {
                const char *slbl = "SELECCIONADO";
                int sw = measure_text_w(ui, ui->font_badge, slbl) + 18;
                right_cursor -= sw;
                draw_rounded_fill(ui, right_cursor, ry + 16, sw, 24, 6, COL_EMERALD_PILL);
                draw_rounded_border(ui, right_cursor, ry + 16, sw, 24, 6, 1, COL_EMERALD);
                draw_text_centered(ui, ui->font_badge, slbl, right_cursor + sw / 2, ry + 21, COL_EMERALD_LT, 0);
                right_cursor -= 12;
            }

            char sz_s[32];
            storage_format_size_1dp(e->size_bytes, sz_s, sizeof(sz_s));
            int sz_w = measure_text_w(ui, ui->font_meta, sz_s);
            draw_text_right(ui, ui->font_meta, sz_s, right_cursor, ry + 19, COL_TEXT_SUB);
            right_cursor -= (sz_w + 18);

            /* Filename */
            int name_max_w = right_cursor - (lx + 110);
            if (name_max_w < 120) name_max_w = 120;
            draw_text(ui, ui->font_body_b, e->name, lx + 110, ry + 17, COL_TEXT, name_max_w);
        }

        int hidx = ui->hit.browser_drawn_count++;
        ui->hit.browser_row_rects[hidx] = (SDL_Rect){ lx, ry, list_w, rh };
        ui->hit.browser_row_idx[hidx]   = idx;
    }

    /* Scrollbar when > 6 rows */
    if (fb->entry_count > UI_BROWSER_VISIBLE) {
        int track_x = lx + lw - 8;
        int track_y = ly;
        int track_h = UI_BROWSER_VISIBLE * rh + (UI_BROWSER_VISIBLE - 1) * gap;
        draw_rounded_fill(ui, track_x, track_y, 6, track_h, 3, COL_TRACK);

        int max_scroll = (int)fb->entry_count - UI_BROWSER_VISIBLE;
        int thumb_h = (track_h * UI_BROWSER_VISIBLE) / (int)fb->entry_count;
        if (thumb_h < 36) thumb_h = 36;
        int thumb_y = track_y + ((track_h - thumb_h) * fb->scroll_top) / max_scroll;
        draw_rounded_fill(ui, track_x, thumb_y, 6, thumb_h, 3, COL_CYAN);
    }
}

static void render_footer(UiContext *ui, const FileBrowserState *browser) {
    const int fy = 664;
    draw_rect_fill(ui->renderer, 0, fy, UI_WIN_W, UI_WIN_H - fy, COL_FOOTER_BG);
    draw_rect_fill(ui->renderer, 0, fy, UI_WIN_W, 1, COL_DIVIDER);

    ui->hit.footer_convert_rect = (SDL_Rect){ 0, 0, 0, 0 };
    ui->hit.footer_details_rect = (SDL_Rect){ 0, 0, 0, 0 };
    ui->hit.footer_back_rect    = (SDL_Rect){ 0, 0, 0, 0 };
    ui->hit.footer_analyze_rect = (SDL_Rect){ 0, 0, 0, 0 };

    int x  = 32;
    int cy = fy + 18;

    if (ui->screen == SCREEN_MODE_SELECT) {
        draw_tex(ui->renderer, ui->ico_btn_a, x, cy, 20, 20);
        x += 26;
        x += draw_text(ui, ui->font_body, "Seleccionar   •   ", x, cy, COL_TEXT_SUB, 0);

        draw_tex(ui->renderer, ui->ico_arrows_lr, x, cy + 2, 24, 16);
        x += 30;
        x += draw_text(ui, ui->font_body, "Navegar entre modos   •   ", x, cy, COL_TEXT_SUB, 0);

        draw_tex(ui->renderer, ui->ico_btn_plus, x, cy, 20, 20);
        x += 26;
        draw_text(ui, ui->font_body, "Salir (+)", x, cy, COL_TEXT_SUB, 0);

        draw_text_right(ui, ui->font_meta,
                        "NX XCI CONVERTER • v1.0.0 • Herramienta de conversión para Nintendo Switch",
                        UI_WIN_W - 32, cy + 2, COL_DIM);
        return;
    }

    if (ui->screen == SCREEN_FILE_BROWSER) {
        bool at_root = (!browser || browser->at_root);
        u32 sel_cnt  = browser ? browser->selection.count : 0;

        if (at_root) {
            draw_tex(ui->renderer, ui->ico_btn_a, x, cy, 20, 20);
            x += 26;
            x += draw_text(ui, ui->font_body, "Abrir / Explorar   •   ", x, cy, COL_TEXT_SUB, 0);

            draw_tex(ui->renderer, ui->ico_arrows_ud, x, cy + 2, 22, 16);
            x += 28;
            x += draw_text(ui, ui->font_body, "Navegar   •   ", x, cy, COL_TEXT_SUB, 0);

            int start_b = x;
            draw_tex(ui->renderer, ui->ico_btn_b, x, cy, 20, 20);
            x += 26;
            x += draw_text(ui, ui->font_body, "Volver al menú principal", x, cy, COL_TEXT_SUB, 0);
            ui->hit.footer_back_rect = (SDL_Rect){ start_b - 6, fy + 8, (x - start_b) + 12, 40 };

            if (sel_cnt > 0) {
                x += 22;
                int start_an = x;
                char albl[96];
                snprintf(albl, sizeof(albl), "Analizar y Crear Super XCI (%u sel.)", (unsigned)sel_cnt);
                draw_tex(ui->renderer, ui->ico_btn_plus, x, cy, 20, 20);
                x += 26;
                x += draw_text(ui, ui->font_body_b, albl, x, cy, COL_CYAN, 0);
                ui->hit.footer_analyze_rect = (SDL_Rect){ start_an - 6, fy + 8, (x - start_an) + 12, 40 };
            } else {
                draw_text_right(ui, ui->font_meta, "NX XCI CONVERTER • v1.0.0 • Explorador de archivos",
                                UI_WIN_W - 32, cy + 2, COL_DIM);
            }
        } else {
            draw_tex(ui->renderer, ui->ico_btn_a, x, cy, 20, 20);
            x += 26;
            x += draw_text(ui, ui->font_body, "Abrir carpeta / Seleccionar archivo   •   ", x, cy, COL_TEXT_SUB, 0);

            int start_an = x;
            char albl[96];
            snprintf(albl, sizeof(albl), "Analizar y Crear Super XCI (%u sel.)", (unsigned)sel_cnt);
            draw_tex(ui->renderer, ui->ico_btn_plus, x, cy, 20, 20);
            x += 26;
            x += draw_text(ui, sel_cnt > 0 ? ui->font_body_b : ui->font_body, albl, x, cy,
                           sel_cnt > 0 ? COL_CYAN : COL_DIM, 0);
            ui->hit.footer_analyze_rect = (SDL_Rect){ start_an - 6, fy + 8, (x - start_an) + 12, 40 };

            x += 26;
            int start_b = x;
            draw_tex(ui->renderer, ui->ico_btn_b, x, cy, 20, 20);
            x += 26;
            x += draw_text(ui, ui->font_body, "Subir nivel", x, cy, COL_TEXT_SUB, 0);
            ui->hit.footer_back_rect = (SDL_Rect){ start_b - 6, fy + 8, (x - start_b) + 12, 40 };
        }
        return;
    }

    /* SCREEN_INSTALLED_GAMES */
    int start_a = x;
    draw_tex(ui->renderer, ui->ico_btn_a, x, cy, 20, 20);
    x += 28;
    x += draw_text(ui, ui->font_body, "Convert to XCI", x, cy, COL_TEXT_SUB, 0);
    ui->hit.footer_convert_rect = (SDL_Rect){ start_a - 8, fy + 8, (x - start_a) + 16, 40 };

    x += 34;

    int start_x = x;
    draw_tex(ui->renderer, ui->ico_btn_x, x, cy, 20, 20);
    x += 28;
    x += draw_text(ui, ui->font_body, "Game Details", x, cy, COL_TEXT_SUB, 0);
    ui->hit.footer_details_rect = (SDL_Rect){ start_x - 8, fy + 8, (x - start_x) + 16, 40 };

    x += 34;

    int start_b = x;
    draw_tex(ui->renderer, ui->ico_btn_b, x, cy, 20, 20);
    x += 28;
    x += draw_text(ui, ui->font_body, "Volver al menú", x, cy, COL_TEXT_SUB, 0);
    ui->hit.footer_back_rect = (SDL_Rect){ start_b - 8, fy + 8, (x - start_b) + 16, 40 };
}

/* ================= Shared Modal Shell Helper ================= */
static void render_modal_backdrop_and_shell(UiContext *ui, int mx, int my, int mw, int mh,
                                            SDL_Color icon_box_bg, SDL_Color icon_box_bd,
                                            SDL_Texture *hdr_icon, const char *title, SDL_Color title_col,
                                            const char *game_name, u64 game_bytes) {
    /* Dimmed full-screen overlay */
    draw_rect_fill(ui->renderer, 0, 0, UI_WIN_W, UI_WIN_H, (SDL_Color){ 5, 9, 18, 198 });

    /* Subtle dark drop shadow behind modal */
    draw_rounded_fill(ui, mx - 8, my - 4, mw + 16, mh + 16, 22, (SDL_Color){ 2, 5, 12, 130 });

    /* Modal surface & border */
    draw_rounded_fill(ui, mx, my, mw, mh, 18, COL_MODAL_BG);
    draw_rounded_fill(ui, mx + 1, my + 1, mw - 2, 100, 17, COL_MODAL_HDR);
    draw_rect_fill(ui->renderer, mx + 1, my + 84, mw - 2, 18, COL_MODAL_HDR);
    draw_rounded_border(ui, mx, my, mw, mh, 18, 2, COL_MODAL_BORDER);
    draw_rect_fill(ui->renderer, mx + 1, my + 102, mw - 2, 1, COL_DIVIDER);

    /* Icon badge box (56x56) with soft accent glow */
    int bx = mx + 26, by = my + 22;
    draw_rounded_glow(ui, bx, by, 56, 56, 12, icon_box_bd);
    draw_rounded_fill(ui, bx, by, 56, 56, 12, icon_box_bg);
    draw_rounded_border(ui, bx, by, 56, 56, 12, 2, icon_box_bd);
    if (hdr_icon) {
        draw_tex(ui->renderer, hdr_icon, bx + 11, by + 11, 34, 34);
    }

    /* Modal Title */
    int tx = mx + 98;
    draw_text(ui, ui->font_h2, title, tx, my + 24, title_col, mw - 122);

    /* Blueish pill tag: <Game Name> • <Size> */
    if (game_name && game_name[0]) {
        char sz_s[32], tag_s[256], name_t[180];
        storage_format_size_1dp(game_bytes, sz_s, sizeof(sz_s));
        char suf[48];
        snprintf(suf, sizeof(suf), "  •  %s", sz_s);
        int suf_w = measure_text_w(ui, ui->font_meta, suf);
        int max_tag_w = mw - 126;
        int max_name_w = max_tag_w - suf_w - 22;
        if (max_name_w < 80) max_name_w = 80;
        truncate_to_width(ui, ui->font_meta, game_name, max_name_w, name_t, sizeof(name_t));
        snprintf(tag_s, sizeof(tag_s), "%s%s", name_t, suf);

        int pill_w = measure_text_w(ui, ui->font_meta, tag_s) + 20;
        if (pill_w > max_tag_w) pill_w = max_tag_w;
        draw_rounded_fill(ui, tx, my + 55, pill_w, 26, 6, COL_TAG_BG);
        draw_rounded_border(ui, tx, my + 55, pill_w, 26, 6, 1, COL_TAG_BORDER);
        draw_text(ui, ui->font_meta, tag_s, tx + 10, my + 59, COL_TAG_TEXT, pill_w - 16);
    }

    ui->hit.modal_rect = (SDL_Rect){ mx, my, mw, mh };
}

/* ================= Modal A: Destination Selection ================= */
static void render_modal_dest(UiContext *ui, const StorageSnapshot *st, const InstalledGame *g) {
    if (!g) return;
    const int mw = 584, mh = 524;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    COL_CYAN_BOX_BG, COL_CYAN, ui->ico_convert,
                                    "CONVERTIR A XCI", COL_CYAN_TITLE,
                                    g->name, g->total_bytes);

    draw_text(ui, ui->font_body,
              "El juego seleccionado se convertirá a formato XCI (volcado de cartucho).",
              mx + 28, my + 120, COL_TEXT_SUB, mw - 56);
    draw_text(ui, ui->font_body,
              "Selecciona la ruta de destino para guardar el archivo:",
              mx + 28, my + 143, COL_TEXT_SUB, mw - 56);

    char req_s[32];
    storage_format_size_1dp(g->xci_required_bytes, req_s, sizeof(req_s));

    ui->hit.modal_opt_count = 3;
    int oy = my + 178;
    const int ox = mx + 28;
    const int ow = mw - 56;

    for (int i = 0; i < 3; i++) {
        char reason[160];
        bool enabled = ui_dest_option_enabled(st, g, i, reason, sizeof(reason));
        bool focused = (ui->dest_sel == i);
        int oh = (i < 2) ? (focused && enabled ? 92 : 76) : 68;

        SDL_Color bg = COL_CARD;
        SDL_Color bd = COL_CARD_BORDER;
        int b_thick  = 1;

        if (!enabled) {
            bg = (SDL_Color){ 18, 26, 40, 210 };
            bd = (SDL_Color){ 36, 48, 68, 255 };
        } else if (focused) {
            if (i == 0) {
                bg = COL_CYAN_OPT_BG;
                bd = COL_CYAN;
                draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_CYAN);
            } else if (i == 1) {
                bg = COL_PURPLE_OPT_BG;
                bd = COL_PURPLE;
                draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_PURPLE);
            } else {
                bg = COL_CARD_SEL;
                bd = COL_TEXT_SUB;
            }
            b_thick = 2;
        }

        draw_rounded_fill(ui, ox, oy, ow, oh, 12, bg);
        draw_rounded_border(ui, ox, oy, ow, oh, 12, b_thick, bd);

        /* Left icon */
        int ix = ox + 20;
        if (i == 0) {
            draw_tex_tinted(ui->renderer, ui->ico_microsd, ix, oy + (oh - 34) / 2, 28, 34,
                            enabled ? COL_CYAN : COL_DIM);
        } else if (i == 1) {
            draw_tex_tinted(ui->renderer, ui->ico_usb, ix, oy + (oh - 34) / 2, 28, 34,
                            enabled ? COL_PURPLE : COL_DIM);
        } else {
            draw_tex_tinted(ui->renderer, ui->ico_cancel_x, ix, oy + (oh - 28) / 2, 28, 28,
                            focused ? COL_TEXT : COL_MUTED);
        }

        /* Title & subtitle */
        int tx = ox + 64;
        int ty = oy + 14;
        SDL_Color tcol = enabled ? COL_TEXT : COL_DIM;
        SDL_Color scol = enabled ? COL_MUTED : COL_DIM;

        if (i == 0) {
            draw_text(ui, ui->font_body_b, "MicroSD (carpeta /games/)", tx, ty, tcol, ow - 80);
            if (enabled) {
                char f_s[32], sub[192];
                storage_format_size_1dp(st->sd.free_bytes, f_s, sizeof(f_s));
                snprintf(sub, sizeof(sub), "Ruta: sdmc:/games/  •  Espacio libre: %s (Requerido: %s)", f_s, req_s);
                draw_text(ui, ui->font_meta, sub, tx, ty + 24, scol, ow - 80);
            } else {
                draw_text(ui, ui->font_meta, reason, tx, ty + 24, COL_AMBER, ow - 80);
            }
        } else if (i == 1) {
            draw_text(ui, ui->font_body_b, "USB (carpeta /games/)", tx, ty, tcol, ow - 80);
            if (enabled) {
                char f_s[32], sub[192];
                storage_format_size_1dp(st->usb.free_bytes, f_s, sizeof(f_s));
                snprintf(sub, sizeof(sub), "Ruta: usb:/games/  •  Espacio libre: %s (Requerido: %s)", f_s, req_s);
                draw_text(ui, ui->font_meta, sub, tx, ty + 24, scol, ow - 80);
            } else {
                draw_text(ui, ui->font_meta, reason, tx, ty + 24, COL_DIM, ow - 80);
            }
        } else {
            draw_text(ui, ui->font_body_b, "Cancelar", tx, ty, tcol, ow - 80);
            draw_text(ui, ui->font_meta, "Volver a la lista de juegos sin convertir", tx, ty + 24, scol, ow - 80);
        }

        if (focused && enabled && i < 2) {
            draw_tex(ui->renderer, ui->ico_btn_a, tx, ty + 48, 18, 18);
            draw_text(ui, ui->font_meta, "Confirmar destino", tx + 24, ty + 49, COL_TEXT_SUB, 0);
        }

        ui->hit.modal_opt_rects[i] = (SDL_Rect){ ox, oy, ow, oh };
        oy += oh + 12;
    }

    /* Footer bar inside modal */
    int fy = my + mh - 50;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);

    int fx = mx + 124;
    int fty = fy + 16;
    draw_tex(ui->renderer, ui->ico_arrows_ud, fx, fty + 2, 22, 15);
    fx += 28;
    fx += draw_text(ui, ui->font_meta, "Navegar   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_a, fx, fty, 18, 18);
    fx += 24;
    fx += draw_text(ui, ui->font_meta, "Confirmar   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_b, fx, fty, 18, 18);
    fx += 24;
    draw_text(ui, ui->font_meta, "Cancelar", fx, fty, COL_TEXT_SUB, 0);
}

/* ================= Modal B: Conversion Progress ================= */
static void render_modal_progress(UiContext *ui, const XciJobSnapshot *job) {
    if (!job) return;
    const int mw = 584, mh = 524;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    COL_CYAN_BOX_BG, COL_CYAN, ui->ico_convert,
                                    "CONVIRTIENDO A XCI...", COL_CYAN_TITLE,
                                    job->game_name, job->game_installed_bytes);

    /* Active destination & path */
    int px = mx + 28;
    int py = my + 120;
    px += draw_text(ui, ui->font_body, "Destino: ", px, py, COL_MUTED, 0);
    px += draw_text(ui, ui->font_body_b, job->dest_label, px, py, COL_TEXT, 0);
    px += draw_text(ui, ui->font_body, "  •  Ruta: ", px, py, COL_MUTED, 0);
    draw_text(ui, ui->font_body, job->display_path, px, py, COL_TEXT_SUB, (mx + mw - 28) - px);

    /* Large cyan percentage right-aligned above progress bar */
    char pct_s[16];
    snprintf(pct_s, sizeof(pct_s), "%.1f%%", job->progress_percent);
    draw_text_right(ui, ui->font_pct_big, pct_s, mx + mw - 28, my + 150, COL_CYAN);

    /* Horizontal cyan gradient progress bar */
    draw_gradient_pill_bar(ui, mx + 28, my + 200, mw - 56, 20, job->progress_percent, false);

    /* 3-column real-time metrics */
    char dumped_s[32], total_s[32], col1_v[80], col2_v[32], col3_v[32];
    storage_format_size_2dp(job->bytes_dumped, dumped_s, sizeof(dumped_s));
    storage_format_size_2dp(job->total_bytes,  total_s,  sizeof(total_s));
    snprintf(col1_v, sizeof(col1_v), "%s / %s", dumped_s, total_s);
    snprintf(col2_v, sizeof(col2_v), "%.1f MB/s", job->speed_mbps);
    if (job->speed_mbps > 0.1) {
        snprintf(col3_v, sizeof(col3_v), "~%02u:%02u",
                 (unsigned)(job->eta_seconds / 60u), (unsigned)(job->eta_seconds % 60u));
    } else {
        snprintf(col3_v, sizeof(col3_v), "~--:--");
    }

    int met_y = my + 236;
    draw_text(ui, ui->font_meta,   "Volcado:",         mx + 28,  met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col1_v,             mx + 28,  met_y + 22, COL_TEXT,  0);

    draw_text(ui, ui->font_meta,   "Velocidad:",       mx + 258, met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col2_v,             mx + 258, met_y + 22, COL_TEXT,  0);

    draw_text(ui, ui->font_meta,   "Tiempo restante:", mx + 418, met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col3_v,             mx + 418, met_y + 22, COL_TEXT,  0);

    /* Inset 4-step live checklist panel */
    int box_x = mx + 28, box_y = my + 300, box_w = mw - 56, box_h = 148;
    draw_rounded_fill(ui, box_x, box_y, box_w, box_h, 10, COL_MODAL_INSET);
    draw_rounded_border(ui, box_x, box_y, box_w, box_h, 10, 1, COL_TRACK_BORDER);

    char req_s[32];
    storage_format_size_1dp(job->total_bytes, req_s, sizeof(req_s));

    char step_labels[4][128];
    snprintf(step_labels[0], sizeof(step_labels[0]), "Verificando espacio en disco (%s requeridos)...", req_s);
    snprintf(step_labels[1], sizeof(step_labels[1]), "Creando estructura de contenedor HFS0...");
    if (job->current_nca_id[0]) {
        snprintf(step_labels[2], sizeof(step_labels[2]), "Volcando partición Secure (NCA %s)...", job->current_nca_id);
    } else {
        snprintf(step_labels[2], sizeof(step_labels[2]), "Volcando partición Secure...");
    }
    snprintf(step_labels[3], sizeof(step_labels[3]), "Verificando integridad y metadatos...");

    for (int s = 0; s < 4; s++) {
        int ry = box_y + 15 + s * 31;
        XciStepState st = job->steps[s];
        SDL_Texture *sico = ui->ico_step_box;
        SDL_Color lcol = COL_DIM;
        SDL_Color rcol = COL_DIM;
        char rtxt[32] = "Esperando";

        if (st == XCI_STEP_DONE) {
            sico = ui->ico_step_check;
            lcol = COL_TEXT_SUB;
            rcol = COL_EMERALD_LT;
            snprintf(rtxt, sizeof(rtxt), "OK");
        } else if (st == XCI_STEP_ACTIVE) {
            sico = ui->ico_step_play;
            lcol = COL_TEXT;
            rcol = COL_CYAN;
            if (s == 2) snprintf(rtxt, sizeof(rtxt), "%.1f%%", job->progress_percent);
            else        snprintf(rtxt, sizeof(rtxt), "En curso...");
        } else if (st == XCI_STEP_ERROR) {
            sico = ui->ico_step_box;
            lcol = COL_RED;
            rcol = COL_RED;
            snprintf(rtxt, sizeof(rtxt), "ERROR");
        }

        draw_tex(ui->renderer, sico, box_x + 14, ry, 18, 18);
        draw_text(ui, ui->font_meta, step_labels[s], box_x + 40, ry, lcol, box_w - 135);
        draw_text_right(ui, ui->font_meta, rtxt, box_x + box_w - 16, ry, rcol);
    }

    /* Footer: (B) Cancelar conversion (Mantener presionado) + hold-progress fill */
    int fy = my + mh - 56;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);

    if (ui->cancel_hold_pct > 0.01f) {
        int hbw = (int)((float)(mw - 56) * clamp01(ui->cancel_hold_pct));
        draw_rounded_fill(ui, mx + 28, fy + 8, mw - 56, 36, 8, (SDL_Color){ 58, 22, 28, 180 });
        if (hbw > 16) {
            draw_rounded_fill(ui, mx + 28, fy + 8, hbw, 36, 8, (SDL_Color){ 220, 38, 38, 190 });
        }
        draw_text_centered(ui, ui->font_body_b, "Manteniendo (B) para cancelar y borrar parcial...",
                           mx + mw / 2, fy + 16, COL_TEXT, 0);
    } else if (job->cancel_requested) {
        draw_text_centered(ui, ui->font_body_b, "Cancelando de forma segura y limpiando archivo parcial...",
                           mx + mw / 2, fy + 18, COL_AMBER, 0);
    } else {
        const char *clbl = "Cancelar conversión (Mantener presionado)";
        int tw = measure_text_w(ui, ui->font_body, clbl);
        int sx = mx + (mw - (26 + tw)) / 2;
        draw_tex(ui->renderer, ui->ico_btn_b, sx, fy + 18, 20, 20);
        draw_text(ui, ui->font_body, clbl, sx + 28, fy + 18, COL_TEXT_SUB, 0);
    }
}

/* ================= Modal C: Conversion Completed & Optional Uninstall ================= */
static void render_modal_complete(UiContext *ui, const XciJobSnapshot *job) {
    if (!job) return;
    const int mw = 584, mh = 548;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    COL_EMERALD_BG, COL_EMERALD, ui->ico_check_circle,
                                    "¡CONVERSIÓN COMPLETADA!", COL_EMERALD_LT,
                                    job->game_name, job->game_installed_bytes);

    /* Created file summary in green */
    char fsz_s[32], line1[320], line2[160];
    storage_format_size_2dp(job->total_bytes, fsz_s, sizeof(fsz_s));
    if (job->is_split && job->split_part_count > 1) {
        snprintf(line1, sizeof(line1), "Archivo creado con éxito: %s (+%u partes, %s)",
                 job->display_path, (unsigned)(job->split_part_count - 1), fsz_s);
    } else {
        snprintf(line1, sizeof(line1), "Archivo creado con éxito: %s (%s)",
                 job->display_path, fsz_s);
    }

    draw_tex_tinted(ui->renderer, ui->ico_file_sm, mx + 28, my + 118, 16, 18, COL_EMERALD_LT);
    draw_text(ui, ui->font_body, line1, mx + 50, my + 117, COL_EMERALD_LT, mw - 76);

    snprintf(line2, sizeof(line2), "Tiempo transcurrido: %02u:%02u  •  Verificación de hash: %s",
             (unsigned)(job->elapsed_seconds / 60u), (unsigned)(job->elapsed_seconds % 60u),
             job->hash_verified_ok ? "OK (100%)" : "Parcial");
    draw_text(ui, ui->font_meta, line2, mx + 28, my + 144, COL_MUTED, mw - 56);

    /* Uninstall question */
    draw_text(ui, ui->font_body_b,
              "¿Deseas eliminar el juego instalado de la consola para liberar espacio?",
              mx + 28, my + 180, COL_TEXT, mw - 56);
    draw_text_wrapped(ui, ui->font_meta,
                      "Esto borrará el juego instalado de la NAND/MicroSD, pero conservarás todas tus partidas guardadas (save data).",
                      mx + 28, my + 206, mw - 56, 2, 18, COL_MUTED);

    /* 2 Selectable Options */
    char free_s[32];
    storage_format_size_1dp(job->game_installed_bytes, free_s, sizeof(free_s));

    ui->hit.modal_opt_count = 2;
    const int ox = mx + 28;
    const int ow = mw - 56;
    int oy = my + 258;

    /* Option 0: Si, eliminar juego instalado */
    {
        bool sel = (ui->complete_sel == 0);
        int oh = 104;
        if (sel) {
            draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_EMERALD);
            draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_EMERALD_BG);
            draw_rounded_border(ui, ox, oy, ow, oh, 12, 2, COL_EMERALD);
        } else {
            draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CARD);
            draw_rounded_border(ui, ox, oy, ow, oh, 12, 1, COL_CARD_BORDER);
        }

        /* Left trash icon + size pill below it */
        draw_tex_tinted(ui->renderer, ui->ico_trash, ox + 24, oy + 20, 28, 30, COL_EMERALD_LT);
        int pw = measure_text_w(ui, ui->font_badge, free_s) + 12;
        if (pw < 50) pw = 50;
        draw_rounded_fill(ui, ox + 38 - pw / 2, oy + 56, pw, 20, 5, COL_EMERALD_PILL);
        draw_rounded_border(ui, ox + 38 - pw / 2, oy + 56, pw, 20, 5, 1, COL_EMERALD);
        draw_text_centered(ui, ui->font_badge, free_s, ox + 38, oy + 59, COL_EMERALD_LT, 0);

        /* Texts */
        int tx = ox + 78;
        draw_text(ui, ui->font_body_b, "Sí, eliminar juego instalado", tx, oy + 16, COL_TEXT, ow - 94);
        char sub[160];
        snprintf(sub, sizeof(sub), "Libera %s en la consola (Se conserva el archivo .xci y tus partidas)", free_s);
        draw_text(ui, ui->font_meta, sub, tx, oy + 41, COL_MUTED, ow - 94);

        if (sel) {
            int cx = tx;
            cx += draw_text(ui, ui->font_meta, "Press ", cx, oy + 68, COL_TEXT_SUB, 0);
            draw_tex(ui->renderer, ui->ico_btn_a, cx + 1, oy + 67, 18, 18);
            cx += 22;
            draw_text(ui, ui->font_meta, " to Confirm", cx, oy + 68, COL_TEXT_SUB, 0);
        }

        ui->hit.modal_opt_rects[0] = (SDL_Rect){ ox, oy, ow, oh };
        oy += oh + 14;
    }

    /* Option 1: No, mantener juego instalado */
    {
        bool sel = (ui->complete_sel == 1);
        int oh = 80;
        if (sel) {
            draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_CYAN);
            draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CYAN_OPT_BG);
            draw_rounded_border(ui, ox, oy, ow, oh, 12, 2, COL_CYAN);
        } else {
            draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CARD);
            draw_rounded_border(ui, ox, oy, ow, oh, 12, 1, COL_CARD_BORDER);
        }

        draw_tex_tinted(ui->renderer, ui->ico_disk, ox + 24, oy + (oh - 28) / 2, 28, 28,
                        sel ? COL_TEXT : COL_MUTED);
        int tx = ox + 78;
        draw_text(ui, ui->font_body_b, "No, mantener juego instalado", tx, oy + 16, COL_TEXT, ow - 94);
        draw_text(ui, ui->font_meta,
                  "Conservar tanto el archivo .xci como el juego instalado en la consola",
                  tx, oy + 42, COL_MUTED, ow - 94);

        ui->hit.modal_opt_rects[1] = (SDL_Rect){ ox, oy, ow, oh };
    }

    /* Modal footer */
    int fy = my + mh - 50;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);

    int fx = mx + 92;
    int fty = fy + 16;
    draw_tex(ui->renderer, ui->ico_arrows_ud, fx, fty + 2, 22, 15);
    fx += 28;
    fx += draw_text(ui, ui->font_meta, "Seleccionar   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_a, fx, fty, 18, 18);
    fx += 24;
    fx += draw_text(ui, ui->font_meta, "Confirmar   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_b, fx, fty, 18, 18);
    fx += 24;
    draw_text(ui, ui->font_meta, "Salir / Cancelar", fx, fty, COL_TEXT_SUB, 0);
}

/* ================= Modal D: Game Details (X) ================= */
static void render_modal_details(UiContext *ui, const InstalledGame *g, SDL_Texture *icon_tex) {
    if (!g) return;
    const int mw = 600, mh = 516;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    draw_rect_fill(ui->renderer, 0, 0, UI_WIN_W, UI_WIN_H, (SDL_Color){ 5, 9, 18, 198 });
    draw_rounded_fill(ui, mx - 8, my - 4, mw + 16, mh + 16, 22, (SDL_Color){ 2, 5, 12, 130 });
    draw_rounded_fill(ui, mx, my, mw, mh, 18, COL_MODAL_BG);
    draw_rounded_fill(ui, mx + 1, my + 1, mw - 2, 108, 17, COL_MODAL_HDR);
    draw_rect_fill(ui->renderer, mx + 1, my + 90, mw - 2, 20, COL_MODAL_HDR);
    draw_rounded_border(ui, mx, my, mw, mh, 18, 2, COL_MODAL_BORDER);
    draw_rect_fill(ui->renderer, mx + 1, my + 110, mw - 2, 1, COL_DIVIDER);

    /* Game thumbnail + title + publisher */
    if (icon_tex) {
        draw_tex(ui->renderer, icon_tex, mx + 26, my + 22, 68, 68);
        draw_rounded_border(ui, mx + 26, my + 22, 68, 68, 10, 1, COL_CYAN);
    } else {
        draw_rounded_fill(ui, mx + 26, my + 22, 68, 68, 10, COL_MODAL_INSET);
        draw_rounded_border(ui, mx + 26, my + 22, 68, 68, 10, 1, COL_CYAN);
    }
    draw_text(ui, ui->font_h2, g->name, mx + 110, my + 24, COL_TEXT, mw - 134);
    draw_text(ui, ui->font_body, g->publisher, mx + 110, my + 56, COL_MUTED, mw - 134);
    if (g->is_host_override) {
        draw_text(ui, ui->font_badge, "EN USO (MODO R) • CONVERSIÓN BLOQUEADA",
                  mx + 110, my + 82, COL_AMBER_LT, mw - 134);
    }

    /* Key-value metadata rows */
    char tid_s[32], ver_s[64], loc_s[48];
    snprintf(tid_s, sizeof(tid_s), "%016llX", (unsigned long long)g->application_id);
    snprintf(ver_s, sizeof(ver_s), "%s (CNMT v%u)", g->display_version,
             (unsigned)(g->has_update ? g->update_version : g->base_version));
    snprintf(loc_s, sizeof(loc_s), "%s", titles_location_str(g->location));

    int rx = mx + 28, ry = my + 128, rw = mw - 56;
    const char *keys[4] = { "Title ID:", "Versión instalada:", "Ubicación:", "Contenidos / Tickets:" };
    char vals[4][96];
    snprintf(vals[0], sizeof(vals[0]), "%s", tid_s);
    snprintf(vals[1], sizeof(vals[1]), "%s", ver_s);
    snprintf(vals[2], sizeof(vals[2]), "%s", loc_s);
    snprintf(vals[3], sizeof(vals[3]), "%u NCAs  •  %u RightsIds",
             (unsigned)g->total_nca_count, (unsigned)g->unique_rights_count);

    for (int i = 0; i < 4; i++) {
        draw_text(ui, ui->font_meta, keys[i], rx, ry, COL_MUTED, 0);
        draw_text_right(ui, ui->font_body_b, vals[i], rx + rw, ry - 1,
                        (i == 0) ? COL_CYAN : COL_TEXT);
        ry += 30;
    }

    /* Breakdown card: Base / Update / DLC / Required XCI */
    int bx = mx + 28, by = ry + 12, bw = mw - 56, bh = 180;
    draw_rounded_fill(ui, bx, by, bw, bh, 12, COL_MODAL_INSET);
    draw_rounded_border(ui, bx, by, bw, bh, 12, 1, COL_TRACK_BORDER);

    char b_sz[32], u_sz[32], d_sz[32], xci_sz[32];
    storage_format_size_2dp(g->base_bytes,         b_sz,   sizeof(b_sz));
    storage_format_size_2dp(g->update_bytes,       u_sz,   sizeof(u_sz));
    storage_format_size_2dp(g->dlc_bytes,          d_sz,   sizeof(d_sz));
    storage_format_size_2dp(g->xci_required_bytes, xci_sz, sizeof(xci_sz));

    char r1[96], r2[96], r3[96], r4[96];
    snprintf(r1, sizeof(r1), "%s (%u NCAs)", b_sz, (unsigned)g->base_nca_count);
    if (g->has_update) snprintf(r2, sizeof(r2), "%s (%u NCAs)", u_sz, (unsigned)g->update_nca_count);
    else               snprintf(r2, sizeof(r2), "No instalada");
    if (g->has_dlc)    snprintf(r3, sizeof(r3), "%s (%u DLC / %u NCAs)", d_sz,
                                (unsigned)g->dlc_count, (unsigned)g->dlc_nca_count);
    else               snprintf(r3, sizeof(r3), "Ninguno");
    snprintf(r4, sizeof(r4), "%s%s", xci_sz,
             (g->xci_required_bytes > 0xFFFF0000ULL) ? " (Split 4GB en FAT32)" : "");

    int iy = by + 18;
    draw_text(ui, ui->font_body, "Base Game:",       bx + 18, iy, COL_TEXT_SUB, 0);
    draw_text_right(ui, ui->font_body_b, r1,         bx + bw - 18, iy, COL_TEXT); iy += 34;

    draw_text(ui, ui->font_body, "Update / Parche:", bx + 18, iy, COL_TEXT_SUB, 0);
    draw_text_right(ui, ui->font_body_b, r2,         bx + bw - 18, iy, g->has_update ? COL_TEXT : COL_DIM); iy += 34;

    draw_text(ui, ui->font_body, "DLCs:",            bx + 18, iy, COL_TEXT_SUB, 0);
    draw_text_right(ui, ui->font_body_b, r3,         bx + bw - 18, iy, g->has_dlc ? COL_EMERALD_LT : COL_DIM); iy += 36;

    draw_rect_fill(ui->renderer, bx + 16, iy - 4, bw - 32, 1, COL_DIVIDER);
    draw_text(ui, ui->font_body_b, "Espacio requerido para XCI:", bx + 18, iy + 8, COL_CYAN, 0);
    draw_text_right(ui, ui->font_body_b, r4,                      bx + bw - 18, iy + 8, COL_CYAN);

    /* Footer */
    int fy = my + mh - 50;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
    int sx = mx + (mw - 90) / 2;
    draw_tex(ui->renderer, ui->ico_btn_b, sx, fy + 16, 18, 18);
    draw_text(ui, ui->font_body, "Cerrar", sx + 26, fy + 15, COL_TEXT_SUB, 0);

    ui->hit.modal_rect = (SDL_Rect){ mx, my, mw, mh };
    ui->hit.modal_opt_count = 0;
}

/* ================= Modal Error & Warning ================= */
static void render_modal_error(UiContext *ui) {
    const int mw = 584, mh = 280;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    SDL_Color box_bg = ui->error_is_warning ? COL_AMBER_BG : COL_RED_BG;
    SDL_Color accent = ui->error_is_warning ? COL_AMBER    : COL_RED;
    SDL_Color tcol   = ui->error_is_warning ? COL_AMBER_LT : COL_RED;

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    box_bg, accent, NULL,
                                    ui->error_title, tcol, NULL, 0);
    draw_tex_tinted(ui->renderer, ui->ico_warn_circle, mx + 37, my + 33, 34, 34, accent);

    draw_text_wrapped(ui, ui->font_body, ui->error_body, mx + 28, my + 122, mw - 56, 4, 22, COL_TEXT);
    if (!ui->error_is_warning) {
        draw_text(ui, ui->font_meta, "Consulta nx_xci_converter.log para detalles técnicos.",
                  mx + 28, my + 198, COL_MUTED, mw - 56);
    }

    int fy = my + mh - 50;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
    int sx = mx + (mw - 120) / 2;
    draw_tex(ui->renderer, ui->ico_btn_a, sx, fy + 16, 18, 18);
    draw_text(ui, ui->font_body, "Aceptar", sx + 26, fy + 15, COL_TEXT_SUB, 0);
}

static void render_modal_uninstalling(UiContext *ui, const XciJobSnapshot *job) {
    const int mw = 540, mh = 210;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    draw_rect_fill(ui->renderer, 0, 0, UI_WIN_W, UI_WIN_H, (SDL_Color){ 5, 9, 18, 204 });
    draw_rounded_fill(ui, mx, my, mw, mh, 18, COL_MODAL_BG);
    draw_rounded_border(ui, mx, my, mw, mh, 18, 2, COL_EMERALD);

    draw_text_centered(ui, ui->font_h2, "Eliminando juego instalado...", mx + mw / 2, my + 42, COL_EMERALD_LT, 0);
    draw_text_centered(ui, ui->font_body, job ? job->game_name : "", mx + mw / 2, my + 82, COL_TEXT, mw - 56);
    draw_text_centered(ui, ui->font_meta,
                       "Conservando todas tus partidas guardadas (save data) y el archivo .xci.",
                       mx + mw / 2, my + 120, COL_MUTED, mw - 48);

    int px = mx + 48, py = my + 162, pw = mw - 96, ph = 12;
    draw_rounded_fill(ui, px, py, pw, ph, 6, COL_TRACK);
    double t = (double)(SDL_GetTicks() % 1100u) / 1100.0;
    double pos = 0.5 - 0.5 * cos(t * 2.0 * 3.1415926535);
    int sw = pw / 3;
    draw_rounded_fill(ui, px + (int)((double)(pw - sw) * pos), py, sw, ph, 6, COL_EMERALD);
}

/* ================= Modal: Analyzing Selected Files ================= */
static void render_modal_analyzing(UiContext *ui, const FileBrowserState *fb) {
    const int mw = 560, mh = 216;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    draw_rect_fill(ui->renderer, 0, 0, UI_WIN_W, UI_WIN_H, (SDL_Color){ 5, 9, 18, 204 });
    draw_rounded_fill(ui, mx, my, mw, mh, 18, COL_MODAL_BG);
    draw_rounded_border(ui, mx, my, mw, mh, 18, 2, COL_CYAN);

    draw_text_centered(ui, ui->font_h2, "Analizando archivos seleccionados...", mx + mw / 2, my + 40, COL_CYAN_TITLE, 0);
    char sub[128];
    snprintf(sub, sizeof(sub), "Inspeccionando %u archivo(s): CNMT, Title IDs, Base/Update/DLC...",
             (unsigned)(fb ? fb->selection.count : 0));
    draw_text_centered(ui, ui->font_body, sub, mx + mw / 2, my + 82, COL_TEXT, mw - 48);
    draw_text_centered(ui, ui->font_meta, "Agrupando por juego y validando presencia de archivo Base...",
                       mx + mw / 2, my + 116, COL_MUTED, mw - 48);

    int px = mx + 48, py = my + 162, pw = mw - 96, ph = 12;
    draw_rounded_fill(ui, px, py, pw, ph, 6, COL_TRACK);
    double t = (double)(SDL_GetTicks() % 1100u) / 1100.0;
    double pos = 0.5 - 0.5 * cos(t * 2.0 * 3.1415926535);
    int sw = pw / 3;
    draw_rounded_fill(ui, px + (int)((double)(pw - sw) * pos), py, sw, ph, 6, COL_CYAN);
}

/* ================= Modal: Super XCI Summary, Base Validation & Destination ================= */
static void render_modal_superxci_summary(UiContext *ui, const StorageSnapshot *st, const SuperXciAnalysis *an) {
    if (!an) return;
    const int mw = 768, mh = 636;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    bool all_blocked = (an->valid_group_count == 0);
    bool any_blocked = (an->blocked_group_count > 0 || an->warning_count > 0);

    char hdr_tag[160];
    if (an->valid_group_count > 0) {
        char req_s[32];
        storage_format_size_1dp(an->total_required_bytes, req_s, sizeof(req_s));
        if (an->blocked_group_count > 0) {
            snprintf(hdr_tag, sizeof(hdr_tag), "Se crearán %u Super XCI (%s) • %u bloqueado(s) sin Base",
                     (unsigned)an->valid_group_count, req_s, (unsigned)an->blocked_group_count);
        } else {
            snprintf(hdr_tag, sizeof(hdr_tag), "Se crearán %u %s  •  Total: %s",
                     (unsigned)an->valid_group_count,
                     (an->valid_group_count == 1) ? "archivo Super XCI" : "archivos Super XCI",
                     req_s);
        }
    } else {
        snprintf(hdr_tag, sizeof(hdr_tag), "0 Super XCI válidos  •  Falta archivo Base");
    }

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    all_blocked ? COL_RED_BG : COL_CYAN_BOX_BG,
                                    all_blocked ? COL_RED    : COL_CYAN,
                                    all_blocked ? NULL       : ui->ico_convert,
                                    "RESUMEN DE CREACIÓN SUPER XCI",
                                    all_blocked ? COL_RED    : COL_CYAN_TITLE,
                                    NULL, 0);
    if (all_blocked) {
        draw_tex_tinted(ui->renderer, ui->ico_warn_circle, mx + 37, my + 33, 34, 34, COL_RED);
    }

    /* Custom header summary pill */
    {
        int tx = mx + 98;
        int pill_w = measure_text_w(ui, ui->font_meta, hdr_tag) + 22;
        if (pill_w > mw - 124) pill_w = mw - 124;
        SDL_Color pbg = all_blocked ? COL_RED_BG : COL_TAG_BG;
        SDL_Color pbd = all_blocked ? COL_RED    : COL_TAG_BORDER;
        SDL_Color ptx = all_blocked ? (SDL_Color){ 252, 165, 165, 255 } : COL_TAG_TEXT;
        draw_rounded_fill(ui, tx, my + 55, pill_w, 26, 6, pbg);
        draw_rounded_border(ui, tx, my + 55, pill_w, 26, 6, 1, pbd);
        draw_text(ui, ui->font_meta, hdr_tag, tx + 11, my + 59, ptx, pill_w - 16);
    }

    /* 1. Compact scrollable list of detected game groups */
    const int gx = mx + 26, gy = my + 114, gw = mw - 52;
    const int visible_rows = any_blocked ? 3 : 4;
    const int row_h = 42;
    const int list_h = visible_rows * row_h + 12;

    draw_rounded_fill(ui, gx, gy, gw, list_h, 10, COL_MODAL_INSET);
    draw_rounded_border(ui, gx, gy, gw, list_h, 10, 1, COL_TRACK_BORDER);

    if (an->group_count == 0) {
        draw_text_centered(ui, ui->font_body, "No se detectó ningún juego válido en los archivos seleccionados.",
                           gx + gw / 2, gy + list_h / 2 - 10, COL_RED, gw - 24);
    } else {
        int max_sc = ((int)an->group_count > visible_rows) ? ((int)an->group_count - visible_rows) : 0;
        int sc = ui->summary_scroll;
        if (sc < 0) sc = 0;
        if (sc > max_sc) sc = max_sc;

        for (int r = 0; r < visible_rows; r++) {
            int gi = sc + r;
            if (gi >= (int)an->group_count) break;
            const SuperXciGroup *g = &an->groups[gi];
            int ry = gy + 6 + r * row_h;

            if (r > 0) {
                draw_rect_fill(ui->renderer, gx + 12, ry - 1, gw - 24, 1, (SDL_Color){ 28, 40, 62, 255 });
            }

            /* Right: size or BLOQUEADO */
            int rx_right = gx + gw - 14;
            if (g->blocked_no_base) {
                const char *blk = "BLOQUEADO";
                int bw = measure_text_w(ui, ui->font_badge, blk) + 14;
                rx_right -= bw;
                draw_rounded_fill(ui, rx_right, ry + 10, bw, 20, 5, COL_RED_BG);
                draw_rounded_border(ui, rx_right, ry + 10, bw, 20, 5, 1, COL_RED);
                draw_text_centered(ui, ui->font_badge, blk, rx_right + bw / 2, ry + 13,
                                   (SDL_Color){ 252, 165, 165, 255 }, 0);
                rx_right -= 10;
            } else {
                char sz_s[32];
                storage_format_size_1dp(g->estimated_xci_bytes, sz_s, sizeof(sz_s));
                int sw = measure_text_w(ui, ui->font_body_b, sz_s);
                draw_text_right(ui, ui->font_body_b, sz_s, rx_right, ry + 11, COL_CYAN);
                rx_right -= (sw + 14);
            }

            /* Component pills (right-to-left before size) */
            if (g->has_ncz_streams) {
                const char *nt = "NCZ";
                int nw = measure_text_w(ui, ui->font_badge, nt) + 12;
                rx_right -= nw;
                draw_rounded_fill(ui, rx_right, ry + 10, nw, 20, 5, COL_AMBER_PILL);
                draw_rounded_border(ui, rx_right, ry + 10, nw, 20, 5, 1, COL_AMBER);
                draw_text_centered(ui, ui->font_badge, nt, rx_right + nw / 2, ry + 13, COL_AMBER_LT, 0);
                rx_right -= 6;
            }
            if (g->dlc_count > 0) {
                char dt[24];
                snprintf(dt, sizeof(dt), "%u DLC%s", (unsigned)g->dlc_count, g->dlc_count == 1 ? "" : "s");
                int dw = measure_text_w(ui, ui->font_badge, dt) + 12;
                rx_right -= dw;
                draw_rounded_fill(ui, rx_right, ry + 10, dw, 20, 5, COL_PURPLE_OPT_BG);
                draw_rounded_border(ui, rx_right, ry + 10, dw, 20, 5, 1, COL_PURPLE);
                draw_text_centered(ui, ui->font_badge, dt, rx_right + dw / 2, ry + 13,
                                   (SDL_Color){ 196, 181, 253, 255 }, 0);
                rx_right -= 6;
            }
            if (g->has_update) {
                const char *ut = "UPDATE";
                int uw = measure_text_w(ui, ui->font_badge, ut) + 12;
                rx_right -= uw;
                draw_rounded_fill(ui, rx_right, ry + 10, uw, 20, 5, COL_CYAN_BOX_BG);
                draw_rounded_border(ui, rx_right, ry + 10, uw, 20, 5, 1, COL_CYAN);
                draw_text_centered(ui, ui->font_badge, ut, rx_right + uw / 2, ry + 13,
                                   (SDL_Color){ 103, 232, 249, 255 }, 0);
                rx_right -= 6;
            }
            {
                const char *bt = g->has_base ? "BASE" : "SIN BASE";
                int bw = measure_text_w(ui, ui->font_badge, bt) + 12;
                rx_right -= bw;
                draw_rounded_fill(ui, rx_right, ry + 10, bw, 20, 5, g->has_base ? COL_EMERALD_PILL : COL_RED_BG);
                draw_rounded_border(ui, rx_right, ry + 10, bw, 20, 5, 1, g->has_base ? COL_EMERALD : COL_RED);
                draw_text_centered(ui, ui->font_badge, bt, rx_right + bw / 2, ry + 13,
                                   g->has_base ? COL_EMERALD_LT : (SDL_Color){ 252, 165, 165, 255 }, 0);
                rx_right -= 12;
            }

            /* Left: Game Name + [TitleID] */
            char label[300];
            snprintf(label, sizeof(label), "%s  [%016llX]", g->game_name, (unsigned long long)g->base_title_id);
            int max_nw = rx_right - (gx + 14);
            if (max_nw < 100) max_nw = 100;
            draw_text(ui, ui->font_body_b, label, gx + 14, ry + 11,
                      g->blocked_no_base ? (SDL_Color){ 252, 165, 165, 255 } : COL_TEXT, max_nw);
        }

        if (max_sc > 0) {
            char sc_ind[32];
            snprintf(sc_ind, sizeof(sc_ind), "%d-%d/%u (L/R)", sc + 1, sc + visible_rows, (unsigned)an->group_count);
            draw_text_right(ui, ui->font_badge, sc_ind, gx + gw - 8, gy - 15, COL_MUTED);
        }
    }

    int cur_y = gy + list_h + 10;

    /* 2. Prominent Red/Amber Warning Callout whenever any group lacks Base (or parse warnings) */
    if (any_blocked) {
        int wh = 76;
        SDL_Color wbg = all_blocked ? COL_RED_BG : COL_AMBER_BG;
        SDL_Color wbd = all_blocked ? COL_RED    : COL_AMBER;
        SDL_Color wtx = all_blocked ? (SDL_Color){ 254, 202, 202, 255 } : COL_AMBER_LT;

        draw_rounded_fill(ui, gx, cur_y, gw, wh, 10, wbg);
        draw_rounded_border(ui, gx, cur_y, gw, wh, 10, 2, wbd);
        draw_tex_tinted(ui->renderer, ui->ico_warn_circle, gx + 14, cur_y + 21, 30, 30, wbd);

        char wline1[300] = { 0 };
        char wline2[256] = { 0 };

        if (an->blocked_group_count > 0) {
            /* Show first blocked game explicitly */
            const SuperXciGroup *first_blk = NULL;
            for (u32 i = 0; i < an->group_count; i++) {
                if (an->groups[i].blocked_no_base) { first_blk = &an->groups[i]; break; }
            }
            if (first_blk) {
                if (an->blocked_group_count == 1) {
                    snprintf(wline1, sizeof(wline1), "Falta archivo Base: %s [%016llX] — No se puede crear Super XCI sin juego base.",
                             first_blk->game_name, (unsigned long long)first_blk->base_title_id);
                } else {
                    snprintf(wline1, sizeof(wline1), "Falta archivo Base en %u juegos (ej. %s [%016llX]) — Bloqueados sin juego base.",
                             (unsigned)an->blocked_group_count, first_blk->game_name,
                             (unsigned long long)first_blk->base_title_id);
                }
            }
            if (all_blocked) {
                snprintf(wline2, sizeof(wline2),
                         "No hay grupos válidos. Pulsa (B) / Cancelar para volver al explorador y seleccionar el archivo Base.");
            } else {
                snprintf(wline2, sizeof(wline2),
                         "Los grupos sin Base serán omitidos. Solo se crearán los %u Super XCI que sí tienen archivo Base.",
                         (unsigned)an->valid_group_count);
            }
        } else if (an->warning_count > 0) {
            snprintf(wline1, sizeof(wline1), "Aviso: %s", an->warnings[0]);
            snprintf(wline2, sizeof(wline2), "Se continuara únicamente con los archivos válidos detectados.");
        }

        draw_text(ui, ui->font_body_b, wline1, gx + 54, cur_y + 12, wtx, gw - 68);
        draw_text(ui, ui->font_meta,   wline2, gx + 54, cur_y + 39, COL_TEXT_SUB, gw - 68);
        cur_y += wh + 10;
    }

    /* 3. Destination Picker (MicroSD / USB / Cancelar) */
    char req_s[32];
    storage_format_size_1dp(an->total_required_bytes, req_s, sizeof(req_s));

    ui->hit.modal_opt_count = 3;
    const int ox = gx, ow = gw;
    int oy = cur_y + 2;

    for (int i = 0; i < 3; i++) {
        char reason[160];
        bool enabled = ui_summary_dest_enabled(st, an, i, reason, sizeof(reason));
        bool focused = (ui->dest_sel == i);
        int oh = (i < 2) ? 68 : 56;

        SDL_Color bg = COL_CARD;
        SDL_Color bd = COL_CARD_BORDER;
        int b_thick  = 1;
        if (!enabled) {
            bg = (SDL_Color){ 18, 26, 40, 200 };
            bd = (SDL_Color){ 36, 48, 68, 255 };
        } else if (focused) {
            if (i == 0)      { bg = COL_CYAN_OPT_BG;   bd = COL_CYAN;     draw_rounded_glow(ui, ox, oy, ow, oh, 10, COL_CYAN); }
            else if (i == 1) { bg = COL_PURPLE_OPT_BG; bd = COL_PURPLE;   draw_rounded_glow(ui, ox, oy, ow, oh, 10, COL_PURPLE); }
            else             { bg = COL_CARD_SEL;      bd = COL_TEXT_SUB; }
            b_thick = 2;
        }

        draw_rounded_fill(ui, ox, oy, ow, oh, 10, bg);
        draw_rounded_border(ui, ox, oy, ow, oh, 10, b_thick, bd);

        int ix = ox + 18;
        if (i == 0)      draw_tex_tinted(ui->renderer, ui->ico_microsd,  ix, oy + (oh - 30) / 2, 25, 30, enabled ? COL_CYAN : COL_DIM);
        else if (i == 1) draw_tex_tinted(ui->renderer, ui->ico_usb,      ix, oy + (oh - 30) / 2, 25, 30, enabled ? COL_PURPLE : COL_DIM);
        else             draw_tex_tinted(ui->renderer, ui->ico_cancel_x, ix, oy + (oh - 26) / 2, 26, 26, focused ? COL_TEXT : COL_MUTED);

        int tx = ox + 58;
        SDL_Color tcol = enabled ? COL_TEXT : COL_DIM;
        if (i == 0) {
            draw_text(ui, ui->font_body_b, "MicroSD (carpeta /games/)", tx, oy + 11, tcol, ow - 220);
            if (enabled) {
                char f_s[32], sub[192];
                storage_format_size_1dp(st->sd.free_bytes, f_s, sizeof(f_s));
                snprintf(sub, sizeof(sub), "Ruta: sdmc:/games/  •  Espacio libre: %s (Requerido: %s)", f_s, req_s);
                draw_text(ui, ui->font_meta, sub, tx, oy + 35, COL_MUTED, ow - 190);
            } else {
                draw_text(ui, ui->font_meta, reason, tx, oy + 35, all_blocked ? COL_RED : COL_AMBER, ow - 80);
            }
        } else if (i == 1) {
            draw_text(ui, ui->font_body_b, "USB (carpeta /games/)", tx, oy + 11, tcol, ow - 220);
            if (enabled) {
                char f_s[32], sub[192];
                storage_format_size_1dp(st->usb.free_bytes, f_s, sizeof(f_s));
                snprintf(sub, sizeof(sub), "Ruta: usb:/games/  •  Espacio libre: %s (Requerido: %s)", f_s, req_s);
                draw_text(ui, ui->font_meta, sub, tx, oy + 35, COL_MUTED, ow - 190);
            } else {
                draw_text(ui, ui->font_meta, reason, tx, oy + 35, all_blocked ? COL_RED : COL_DIM, ow - 80);
            }
        } else {
            draw_text(ui, ui->font_body_b, "Cancelar", tx, oy + 8, tcol, ow - 120);
            draw_text(ui, ui->font_meta, "Volver al explorador conservando los archivos seleccionados", tx, oy + 29, COL_MUTED, ow - 80);
        }

        if (focused && enabled && i < 2) {
            int rx = ox + ow - 150;
            draw_tex(ui->renderer, ui->ico_btn_a, rx, oy + (oh - 18) / 2, 18, 18);
            draw_text(ui, ui->font_meta, "Confirmar", rx + 24, oy + (oh - 16) / 2, COL_TEXT_SUB, 0);
        }

        ui->hit.modal_opt_rects[i] = (SDL_Rect){ ox, oy, ow, oh };
        oy += oh + 9;
    }

    /* Modal footer */
    int fy = my + mh - 46;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
    int fx = mx + 170, fty = fy + 14;
    draw_tex(ui->renderer, ui->ico_arrows_ud, fx, fty + 2, 22, 15);
    fx += 28;
    fx += draw_text(ui, ui->font_meta, "Destino   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_a, fx, fty, 18, 18);
    fx += 24;
    fx += draw_text(ui, ui->font_meta, "Confirmar   •   ", fx, fty, COL_TEXT_SUB, 0);
    draw_tex(ui->renderer, ui->ico_btn_b, fx, fty, 18, 18);
    fx += 24;
    draw_text(ui, ui->font_meta, "Volver al explorador", fx, fty, COL_TEXT_SUB, 0);
}

/* ================= Modal: Batch Super XCI Conversion Progress ================= */
static void render_modal_batch_progress(UiContext *ui, const SuperXciJobSnapshot *job) {
    if (!job) return;
    const int mw = 600, mh = 528;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    char game_tag[320];
    if (job->batch_total > 1) {
        snprintf(game_tag, sizeof(game_tag), "Juego %u de %u  •  %s",
                 (unsigned)job->batch_index, (unsigned)job->batch_total, job->game_name);
    } else {
        snprintf(game_tag, sizeof(game_tag), "%s", job->game_name);
    }

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    COL_CYAN_BOX_BG, COL_CYAN, ui->ico_convert,
                                    "CREANDO SUPER XCI...", COL_CYAN_TITLE,
                                    game_tag, job->total_bytes);

    int px = mx + 28, py = my + 120;
    px += draw_text(ui, ui->font_body, "Destino: ", px, py, COL_MUTED, 0);
    px += draw_text(ui, ui->font_body_b, job->dest_label, px, py, COL_TEXT, 0);
    px += draw_text(ui, ui->font_body, "  •  Ruta: ", px, py, COL_MUTED, 0);
    draw_text(ui, ui->font_body, job->display_path, px, py, COL_TEXT_SUB, (mx + mw - 28) - px);

    char pct_s[16];
    snprintf(pct_s, sizeof(pct_s), "%.1f%%", job->progress_percent);
    draw_text_right(ui, ui->font_pct_big, pct_s, mx + mw - 28, my + 150, COL_CYAN);

    draw_gradient_pill_bar(ui, mx + 28, my + 200, mw - 56, 20, job->progress_percent, false);

    char dumped_s[32], total_s[32], col1_v[80], col2_v[32], col3_v[32];
    storage_format_size_2dp(job->bytes_dumped, dumped_s, sizeof(dumped_s));
    storage_format_size_2dp(job->total_bytes,  total_s,  sizeof(total_s));
    snprintf(col1_v, sizeof(col1_v), "%s / %s", dumped_s, total_s);
    snprintf(col2_v, sizeof(col2_v), "%.1f MB/s", job->speed_mbps);
    if (job->speed_mbps > 0.1) {
        snprintf(col3_v, sizeof(col3_v), "~%02u:%02u",
                 (unsigned)(job->eta_seconds / 60u), (unsigned)(job->eta_seconds % 60u));
    } else {
        snprintf(col3_v, sizeof(col3_v), "~--:--");
    }

    int met_y = my + 236;
    draw_text(ui, ui->font_meta,   "Progreso:",        mx + 28,  met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col1_v,             mx + 28,  met_y + 22, COL_TEXT,  0);
    draw_text(ui, ui->font_meta,   "Velocidad:",       mx + 266, met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col2_v,             mx + 266, met_y + 22, COL_TEXT,  0);
    draw_text(ui, ui->font_meta,   "Tiempo restante:", mx + 428, met_y,      COL_MUTED, 0);
    draw_text(ui, ui->font_body_b, col3_v,             mx + 428, met_y + 22, COL_TEXT,  0);

    /* 4-step checklist */
    int box_x = mx + 28, box_y = my + 300, box_w = mw - 56, box_h = 148;
    draw_rounded_fill(ui, box_x, box_y, box_w, box_h, 10, COL_MODAL_INSET);
    draw_rounded_border(ui, box_x, box_y, box_w, box_h, 10, 1, COL_TRACK_BORDER);

    char req_s[32];
    storage_format_size_1dp(job->total_bytes, req_s, sizeof(req_s));
    char step_labels[4][140];
    snprintf(step_labels[0], sizeof(step_labels[0]), "Verificando espacio y destino (%s requeridos)...", req_s);
    snprintf(step_labels[1], sizeof(step_labels[1]), "Creando estructura Super XCI / HFS0...");
    if (job->current_nca_id[0]) {
        snprintf(step_labels[2], sizeof(step_labels[2]), "%s (%s)...",
                 job->is_decompressing_ncz ? "Descomprimiendo NCZ (Zstd+CTR)" : "Ensamblando Secure",
                 job->current_nca_id);
    } else {
        snprintf(step_labels[2], sizeof(step_labels[2]), "Ensamblando partición Secure...");
    }
    snprintf(step_labels[3], sizeof(step_labels[3]), "Verificando integridad SHA-256 y metadatos...");

    for (int s = 0; s < 4; s++) {
        int ry = box_y + 15 + s * 31;
        XciStepState st = job->steps[s];
        SDL_Texture *sico = ui->ico_step_box;
        SDL_Color lcol = COL_DIM, rcol = COL_DIM;
        char rtxt[32] = "Esperando";

        if (st == XCI_STEP_DONE) {
            sico = ui->ico_step_check; lcol = COL_TEXT_SUB; rcol = COL_EMERALD_LT;
            snprintf(rtxt, sizeof(rtxt), "OK");
        } else if (st == XCI_STEP_ACTIVE) {
            sico = ui->ico_step_play;  lcol = COL_TEXT;     rcol = COL_CYAN;
            if (s == 2) snprintf(rtxt, sizeof(rtxt), "%.1f%%", job->progress_percent);
            else        snprintf(rtxt, sizeof(rtxt), "En curso...");
        } else if (st == XCI_STEP_ERROR) {
            lcol = COL_RED; rcol = COL_RED; snprintf(rtxt, sizeof(rtxt), "ERROR");
        }

        draw_tex(ui->renderer, sico, box_x + 14, ry, 18, 18);
        draw_text(ui, ui->font_meta, step_labels[s], box_x + 40, ry, lcol, box_w - 135);
        draw_text_right(ui, ui->font_meta, rtxt, box_x + box_w - 16, ry, rcol);
    }

    int fy = my + mh - 56;
    draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
    if (ui->cancel_hold_pct > 0.01f) {
        int hbw = (int)((float)(mw - 56) * clamp01(ui->cancel_hold_pct));
        draw_rounded_fill(ui, mx + 28, fy + 8, mw - 56, 36, 8, (SDL_Color){ 58, 22, 28, 180 });
        if (hbw > 16) draw_rounded_fill(ui, mx + 28, fy + 8, hbw, 36, 8, (SDL_Color){ 220, 38, 38, 190 });
        draw_text_centered(ui, ui->font_body_b, "Manteniendo (B) para cancelar y limpiar archivo parcial...",
                           mx + mw / 2, fy + 16, COL_TEXT, 0);
    } else if (job->cancel_requested) {
        draw_text_centered(ui, ui->font_body_b, "Cancelando lote y limpiando archivo parcial...",
                           mx + mw / 2, fy + 18, COL_AMBER, 0);
    } else {
        const char *clbl = "Cancelar conversión (Mantener presionado)";
        int tw = measure_text_w(ui, ui->font_body, clbl);
        int sx = mx + (mw - (26 + tw)) / 2;
        draw_tex(ui->renderer, ui->ico_btn_b, sx, fy + 18, 20, 20);
        draw_text(ui, ui->font_body, clbl, sx + 28, fy + 18, COL_TEXT_SUB, 0);
    }
}

/* ================= Modal: Batch Super XCI Completion Summary + Optional Source Delete ================= */
static void render_modal_batch_complete(UiContext *ui, const SuperXciJobSnapshot *job) {
    if (!job) return;
    const bool can_delete = (job->deletable_source_count > 0);
    const int mw = 680;
    const int mh = can_delete ? 616 : 510;
    const int mx = (UI_WIN_W - mw) / 2;
    const int my = (UI_WIN_H - mh) / 2;

    char tag[160];
    snprintf(tag, sizeof(tag), "%u %s creado(s) • Tiempo: %02u:%02u • Hash: OK (100%%)",
             (unsigned)job->output_count,
             (job->output_count == 1) ? "Super XCI" : "Super XCI",
             (unsigned)(job->elapsed_seconds / 60u), (unsigned)(job->elapsed_seconds % 60u));

    render_modal_backdrop_and_shell(ui, mx, my, mw, mh,
                                    COL_EMERALD_BG, COL_EMERALD, ui->ico_check_circle,
                                    "¡CONVERSIÓN SUPER XCI COMPLETADA!", COL_EMERALD_LT,
                                    NULL, 0);
    {
        int tx = mx + 98;
        int pw = measure_text_w(ui, ui->font_meta, tag) + 22;
        if (pw > mw - 122) pw = mw - 122;
        draw_rounded_fill(ui, tx, my + 55, pw, 26, 6, COL_EMERALD_PILL);
        draw_rounded_border(ui, tx, my + 55, pw, 26, 6, 1, COL_EMERALD);
        draw_text(ui, ui->font_meta, tag, tx + 11, my + 59, COL_EMERALD_LT, pw - 16);
    }

    const int vis = can_delete ? 3 : 5;
    int bx = mx + 28, by = my + 112, bw = mw - 56;
    int bh = can_delete ? 170 : 286;
    draw_rounded_fill(ui, bx, by, bw, bh, 12, COL_MODAL_INSET);
    draw_rounded_border(ui, bx, by, bw, bh, 12, 1, COL_TRACK_BORDER);

    int max_sc = ((int)job->output_count > vis) ? ((int)job->output_count - vis) : 0;
    int sc = ui->batch_comp_scroll;
    if (sc < 0) sc = 0;
    if (sc > max_sc) sc = max_sc;

    for (int r = 0; r < vis; r++) {
        int idx = sc + r;
        if (idx >= (int)job->output_count) break;
        const SuperXciOutputItem *oi = &job->outputs[idx];
        int ry = by + 10 + r * 52;
        if (r > 0) draw_rect_fill(ui->renderer, bx + 14, ry - 4, bw - 28, 1, (SDL_Color){ 28, 40, 62, 255 });

        draw_tex_tinted(ui->renderer, ui->ico_file_sm, bx + 16, ry + 6, 16, 18, COL_EMERALD_LT);
        draw_text(ui, ui->font_body_b, oi->game_name, bx + 42, ry + 2, COL_TEXT, bw - 180);

        char sz_s[32];
        storage_format_size_2dp(oi->size_bytes, sz_s, sizeof(sz_s));
        draw_text_right(ui, ui->font_body_b, sz_s, bx + bw - 16, ry + 2, COL_EMERALD_LT);

        char p_info[560];
        if (oi->is_split && oi->split_part_count > 1) {
            snprintf(p_info, sizeof(p_info), "%s (+%u partes FAT32) • Hash OK",
                     oi->display_path, (unsigned)(oi->split_part_count - 1));
        } else {
            snprintf(p_info, sizeof(p_info), "%s • Hash OK (100%%)", oi->display_path);
        }
        draw_text(ui, ui->font_meta, p_info, bx + 42, ry + 24, COL_MUTED, bw - 58);
    }

    if (can_delete) {
        int qy = by + bh + 12;
        if (job->skipped_no_base > 0) {
            char sk[160];
            snprintf(sk, sizeof(sk), "Nota: se omitieron %u grupo(s) sin archivo Base (sus archivos no se borrarán).",
                     (unsigned)job->skipped_no_base);
            draw_text(ui, ui->font_meta, sk, mx + 28, qy, COL_AMBER_LT, mw - 56);
            qy += 22;
        }

        draw_text(ui, ui->font_body_b,
                  "¿Deseas eliminar los archivos origen seleccionados para liberar espacio?",
                  mx + 28, qy, COL_TEXT, mw - 56);
        qy += 24;

        char qsub[192];
        snprintf(qsub, sizeof(qsub),
                 "Esto borrará los %u archivo(s) origen convertidos (.nsp/.nsz/.xci/.xcz), conservando los nuevos Super XCI.",
                 (unsigned)job->deletable_source_count);
        draw_text(ui, ui->font_meta, qsub, mx + 28, qy, COL_MUTED, mw - 56);

        char free_s[32];
        storage_format_size_1dp(job->deletable_source_bytes, free_s, sizeof(free_s));

        ui->hit.modal_opt_count = 2;
        const int ox = mx + 28;
        const int ow = mw - 56;
        int oy = qy + 26;

        /* Option 0: Si, eliminar archivos origen seleccionados */
        {
            bool sel = (ui->complete_sel == 0);
            int oh = 98;
            if (sel) {
                draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_EMERALD);
                draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_EMERALD_BG);
                draw_rounded_border(ui, ox, oy, ow, oh, 12, 2, COL_EMERALD);
            } else {
                draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CARD);
                draw_rounded_border(ui, ox, oy, ow, oh, 12, 1, COL_CARD_BORDER);
            }

            draw_tex_tinted(ui->renderer, ui->ico_trash, ox + 24, oy + 16, 28, 30, COL_EMERALD_LT);
            int pw = measure_text_w(ui, ui->font_badge, free_s) + 12;
            if (pw < 50) pw = 50;
            draw_rounded_fill(ui, ox + 38 - pw / 2, oy + 52, pw, 20, 5, COL_EMERALD_PILL);
            draw_rounded_border(ui, ox + 38 - pw / 2, oy + 52, pw, 20, 5, 1, COL_EMERALD);
            draw_text_centered(ui, ui->font_badge, free_s, ox + 38, oy + 55, COL_EMERALD_LT, 0);

            int tx = ox + 78;
            draw_text(ui, ui->font_body_b, "Sí, eliminar archivos origen seleccionados", tx, oy + 14, COL_TEXT, ow - 94);
            char sub[192];
            snprintf(sub, sizeof(sub), "Libera %s eliminando %u archivo(s) origen (se conservan los nuevos .xci)",
                     free_s, (unsigned)job->deletable_source_count);
            draw_text(ui, ui->font_meta, sub, tx, oy + 38, COL_MUTED, ow - 94);

            if (sel) {
                int cx = tx;
                cx += draw_text(ui, ui->font_meta, "Presiona ", cx, oy + 64, COL_TEXT_SUB, 0);
                draw_tex(ui->renderer, ui->ico_btn_a, cx + 1, oy + 63, 18, 18);
                cx += 22;
                draw_text(ui, ui->font_meta, " para confirmar", cx, oy + 64, COL_TEXT_SUB, 0);
            }

            ui->hit.modal_opt_rects[0] = (SDL_Rect){ ox, oy, ow, oh };
            oy += oh + 12;
        }

        /* Option 1: No, conservar archivos origen */
        {
            bool sel = (ui->complete_sel == 1);
            int oh = 74;
            if (sel) {
                draw_rounded_glow(ui, ox, oy, ow, oh, 12, COL_CYAN);
                draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CYAN_OPT_BG);
                draw_rounded_border(ui, ox, oy, ow, oh, 12, 2, COL_CYAN);
            } else {
                draw_rounded_fill(ui, ox, oy, ow, oh, 12, COL_CARD);
                draw_rounded_border(ui, ox, oy, ow, oh, 12, 1, COL_CARD_BORDER);
            }

            draw_tex_tinted(ui->renderer, ui->ico_disk, ox + 24, oy + (oh - 28) / 2, 28, 28,
                            sel ? COL_TEXT : COL_MUTED);
            int tx = ox + 78;
            draw_text(ui, ui->font_body_b, "No, conservar archivos origen", tx, oy + 14, COL_TEXT, ow - 94);
            draw_text(ui, ui->font_meta,
                      "Conservar tanto los nuevos Super XCI como los archivos originales",
                      tx, oy + 39, COL_MUTED, ow - 94);

            ui->hit.modal_opt_rects[1] = (SDL_Rect){ ox, oy, ow, oh };
        }

        int fy = my + mh - 48;
        draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
        int fx = mx + ((max_sc > 0) ? 56 : 108);
        int fty = fy + 15;
        draw_tex(ui->renderer, ui->ico_arrows_ud, fx, fty + 2, 22, 15);
        fx += 28;
        fx += draw_text(ui, ui->font_meta, "Seleccionar  •  ", fx, fty, COL_TEXT_SUB, 0);
        draw_tex(ui->renderer, ui->ico_btn_a, fx, fty, 18, 18);
        fx += 24;
        fx += draw_text(ui, ui->font_meta, "Confirmar  •  ", fx, fty, COL_TEXT_SUB, 0);
        draw_tex(ui->renderer, ui->ico_btn_b, fx, fty, 18, 18);
        fx += 24;
        fx += draw_text(ui, ui->font_meta, "Conservar", fx, fty, COL_TEXT_SUB, 0);
        if (max_sc > 0) {
            draw_text(ui, ui->font_meta, "  •  (L/R) Lista", fx, fty, COL_CYAN, 0);
        }
    } else {
        ui->hit.modal_opt_count = 0;
        if (job->skipped_no_base > 0) {
            char sk[160];
            snprintf(sk, sizeof(sk), "Nota: se omitieron %u grupo(s) bloqueados por falta de archivo Base.",
                     (unsigned)job->skipped_no_base);
            draw_text(ui, ui->font_meta, sk, mx + 28, my + 420, COL_AMBER_LT, mw - 56);
        } else {
            draw_text(ui, ui->font_meta, "Todos los archivos .xci han sido verificados y guardados en /games/.",
                      mx + 28, my + 420, COL_EMERALD_LT, mw - 56);
        }

        int fy = my + mh - 50;
        draw_rect_fill(ui->renderer, mx + 1, fy, mw - 2, 1, COL_DIVIDER);
        int sx = mx + (mw - 260) / 2;
        draw_tex(ui->renderer, ui->ico_btn_a, sx, fy + 16, 18, 18);
        sx += 24;
        sx += draw_text(ui, ui->font_body, "Aceptar  •  ", sx, fy + 15, COL_TEXT_SUB, 0);
        draw_tex(ui->renderer, ui->ico_btn_b, sx, fy + 16, 18, 18);
        draw_text(ui, ui->font_body, "Volver al explorador", sx + 24, fy + 15, COL_TEXT_SUB, 0);
    }
}

/* ================= Master Frame Render ================= */
void ui_render(UiContext *ui,
               const StorageSnapshot *storage,
               const GameCatalog *catalog,
               const XciJobSnapshot *job_snap,
               const FileBrowserState *browser,
               const SuperXciAnalysis *analysis,
               const SuperXciJobSnapshot *batch_snap) {
    ui->frame_counter++;

    /* 1. Gradient navy background */
    if (ui->tex_bg) {
        SDL_RenderCopy(ui->renderer, ui->tex_bg, NULL, NULL);
    } else {
        SDL_SetRenderDrawColor(ui->renderer, COL_BG_TOP.r, COL_BG_TOP.g, COL_BG_TOP.b, 255);
        SDL_RenderClear(ui->renderer);
    }

    /* 2. Active screen layer */
    render_header(ui, catalog, browser);
    render_storage_bars(ui, storage);

    if (ui->screen == SCREEN_MODE_SELECT) {
        render_mode_select(ui, catalog);
    } else if (ui->screen == SCREEN_FILE_BROWSER) {
        render_file_browser(ui, browser);
    } else {
        render_grid(ui, catalog);
    }

    render_footer(ui, browser);

    /* 3. Toast banner */
    if (ui->toast_msg[0] && armGetSystemTick() < ui->toast_until_tick) {
        int tw = measure_text_w(ui, ui->font_body, ui->toast_msg) + 44;
        if (tw > 960) tw = 960;
        int tx = (UI_WIN_W - tw) / 2;
        int ty = 18;
        SDL_Color bg = ui->toast_is_success ? COL_EMERALD_BG : COL_MODAL_HDR;
        SDL_Color bd = ui->toast_is_success ? COL_EMERALD    : COL_CYAN;
        draw_rounded_fill(ui, tx, ty, tw, 44, 12, bg);
        draw_rounded_border(ui, tx, ty, tw, 44, 12, 2, bd);
        draw_text_centered(ui, ui->font_body, ui->toast_msg, tx + tw / 2, ty + 11, COL_TEXT, tw - 24);
    }

    /* 4. Active floating modal overlay */
    const InstalledGame *sel_game = NULL;
    SDL_Texture *sel_ico = NULL;
    if (catalog && ui->selected_idx >= 0 && ui->selected_idx < (int)catalog->count) {
        sel_game = &catalog->games[ui->selected_idx];
        if (ui->game_icons && (u32)ui->selected_idx < ui->game_icon_count) {
            sel_ico = ui->game_icons[ui->selected_idx];
        }
    }

    switch (ui->modal) {
        case MODAL_DEST:
            render_modal_dest(ui, storage, sel_game);
            break;
        case MODAL_PROGRESS:
            render_modal_progress(ui, job_snap);
            break;
        case MODAL_COMPLETE:
            render_modal_complete(ui, job_snap);
            break;
        case MODAL_DETAILS:
            render_modal_details(ui, sel_game, sel_ico);
            break;
        case MODAL_ERROR:
            render_modal_error(ui);
            break;
        case MODAL_UNINSTALL:
            render_modal_uninstalling(ui, job_snap);
            break;
        case MODAL_ANALYZING:
            render_modal_analyzing(ui, browser);
            break;
        case MODAL_SUPERXCI_SUMMARY:
            render_modal_superxci_summary(ui, storage, analysis);
            break;
        case MODAL_BATCH_PROGRESS:
            render_modal_batch_progress(ui, batch_snap);
            break;
        case MODAL_BATCH_COMPLETE:
            render_modal_batch_complete(ui, batch_snap);
            break;
        default:
            break;
    }

    if (g_ui_diag_trace) {
        LOG_DIAG("[UI] BEFORE SDL_RenderPresent (frame=%u modal=%d screen=%d)",
                 (unsigned)ui->frame_counter, (int)ui->modal, (int)ui->screen);
    }
    u64 t_pres = armGetSystemTick();
    SDL_RenderPresent(ui->renderer);
    if (g_ui_diag_trace) {
        u64 pres_ms = ((armGetSystemTick() - t_pres) * 1000ULL) / armGetSystemTickFreq();
        LOG_DIAG("[UI] AFTER SDL_RenderPresent (%llu ms)", (unsigned long long)pres_ms);
    }
}
