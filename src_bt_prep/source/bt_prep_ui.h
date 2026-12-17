/*
 * StratosBTPrep v2.0 - Minimalist Modern 1280x720 SDL2 + SDL2_ttf Interface
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_PREP_UI_H_
#define _STRATOS_BT_PREP_UI_H_

#include <stdbool.h>
#include <stdint.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include "bt_prep_core.h"

#define BT_WIN_W            1280
#define BT_WIN_H            720
#define BT_TEXT_CACHE_SIZE  192
#define BT_AMBIENT_DOTS     20
#define BT_BURST_PARTICLES  18

typedef enum _BtUiAction {
    BT_ACT_NONE = 0,
    BT_ACT_RUN_SYNC,
    BT_ACT_FORCE_HCD,
    BT_ACT_TOGGLE_PANEL,
    BT_ACT_PANEL_TAB_STATUS,
    BT_ACT_PANEL_TAB_LOGS,
    BT_ACT_EXIT,
} BtUiAction;

typedef enum _BtUiVisualState {
    BT_VIS_IDLE = 0,
    BT_VIS_RUNNING,
    BT_VIS_SUCCESS,
    BT_VIS_WARN,
    BT_VIS_ERROR,
} BtUiVisualState;

typedef struct _BtTextCacheEntry {
    TTF_Font    *font;
    uint32_t     color_key;
    uint64_t     text_hash;
    uint32_t     last_frame;
    int          w;
    int          h;
    SDL_Texture *tex;
    char         text[256];
} BtTextCacheEntry;

typedef struct _BtAmbientDot {
    float x;
    float y;
    float vy;
    float vx;
    float radius;
    float alpha;
    float phase;
} BtAmbientDot;

typedef struct _BtBurstParticle {
    float angle;
    float speed;
    float dist;
    float radius;
    float life;
    float max_life;
} BtBurstParticle;

typedef struct _BtPrepUi {
    SDL_Window      *window;
    SDL_Renderer    *renderer;
    TTF_Font        *font_hero;
    TTF_Font        *font_xl;
    TTF_Font        *font_lg;
    TTF_Font        *font_md;
    TTF_Font        *font_sm;
    TTF_Font        *font_xs;

    uint32_t         frame_counter;
    uint32_t         last_ticks_ms;
    float            time_sec;

    /* Minimalist central hero visual state & animations */
    BtUiVisualState  vis_state;
    BtUiVisualState  pending_state;
    bool             finish_pending;
    float            display_progress;   /* 0.0 .. 1.0 smooth progress ring */
    float            target_progress;    /* 0.0 .. 1.0 target progress */
    float            orbit_angle;        /* radians, continuous smooth spin */
    float            press_anim;         /* 1.0 -> 0.0 tactile button spring */
    float            ripple_anim;        /* 0.0 -> 1.0 expanding press wave */
    float            result_anim;        /* 0.0 -> 1.0 icon stroke + fade in */
    float            shake_anim;         /* 1.0 -> 0.0 horizontal error shake */
    float            accent_r;
    float            accent_g;
    float            accent_b;

    /* Secondary technical panel ([Y]) */
    bool             show_tech_panel;
    float            panel_anim;         /* 0.0 (hidden) .. 1.0 (visible) */
    int              panel_tab;          /* 0 = Estados y Controles, 1 = Registros */
    int              ctrl_scroll;
    int              log_scroll;
    bool             log_follow_tail;

    /* Ambient & celebration particles */
    BtAmbientDot     ambient[BT_AMBIENT_DOTS];
    BtBurstParticle  burst[BT_BURST_PARTICLES];
    bool             burst_active;

    /* Cached hitboxes for touchscreen support */
    int              hero_cx;
    int              hero_cy;
    int              hero_hit_r;
    SDL_Rect         hint_y_rect;
    SDL_Rect         hint_plus_rect;
    SDL_Rect         panel_rect;
    SDL_Rect         panel_close_rect;
    SDL_Rect         panel_tab0_rect;
    SDL_Rect         panel_tab1_rect;
    SDL_Rect         panel_sync_rect;
    SDL_Rect         panel_hcd_rect;

    BtTextCacheEntry text_cache[BT_TEXT_CACHE_SIZE];
} BtPrepUi;

bool bt_prep_ui_init(BtPrepUi *ui);
void bt_prep_ui_exit(BtPrepUi *ui);

/* Visual event hooks for smooth animations */
void bt_prep_ui_notify_start(BtPrepUi *ui);
void bt_prep_ui_notify_finished(BtPrepUi *ui, const BtPrepResult *res);
void bt_prep_ui_toggle_panel(BtPrepUi *ui);
void bt_prep_ui_set_panel_open(BtPrepUi *ui, bool open);

/* Hit-test a completed touch tap (x, y in 1280x720 coordinates). */
BtUiAction bt_prep_ui_hit_test(const BtPrepUi *ui, bool is_busy, int tx, int ty);

/* Render full frame at 60 FPS. */
void bt_prep_ui_render(BtPrepUi *ui, const BtPrepResult *res,
                       bool is_busy, int busy_step, const char *busy_stage);

#endif /* _STRATOS_BT_PREP_UI_H_ */
