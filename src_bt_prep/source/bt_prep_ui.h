/*
 * StratosBTPrep v2.0 - Modern 1280x720 SDL2 + SDL2_ttf Graphical Interface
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
#define BT_TEXT_CACHE_SIZE  128

typedef enum _BtUiAction {
    BT_ACT_NONE = 0,
    BT_ACT_RUN_SYNC,
    BT_ACT_FORCE_HCD,
    BT_ACT_EXIT,
    BT_ACT_DISMISS_MODAL,
} BtUiAction;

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

typedef struct _BtPrepUi {
    SDL_Window      *window;
    SDL_Renderer    *renderer;
    TTF_Font        *font_xl;
    TTF_Font        *font_lg;
    TTF_Font        *font_md;
    TTF_Font        *font_sm;
    TTF_Font        *font_xs;

    uint32_t         frame_counter;
    int              selected_btn;   /* 0=Sync All, 1=Force HCD, 2=Exit */
    int              ctrl_scroll;
    bool             show_modal;
    uint32_t         toast_until_ms;
    bool             toast_is_warn;
    bool             toast_is_err;
    char             toast_msg[192];

    /* Cached hitboxes for touchscreen support */
    SDL_Rect         btn_rects[3];
    SDL_Rect         modal_ok_rect;

    BtTextCacheEntry text_cache[BT_TEXT_CACHE_SIZE];
} BtPrepUi;

bool bt_prep_ui_init(BtPrepUi *ui);
void bt_prep_ui_exit(BtPrepUi *ui);

void bt_prep_ui_show_toast(BtPrepUi *ui, const char *msg, bool is_warn, bool is_err, uint32_t duration_ms);
void bt_prep_ui_open_result_modal(BtPrepUi *ui);

/* Hit-test a completed touch tap (x, y in 1280x720 coordinates). */
BtUiAction bt_prep_ui_hit_test(const BtPrepUi *ui, bool is_busy, int tx, int ty);

/* Render full frame at 60 FPS. */
void bt_prep_ui_render(BtPrepUi *ui, const BtPrepResult *res,
                       bool is_busy, int busy_step, const char *busy_stage);

#endif /* _STRATOS_BT_PREP_UI_H_ */
