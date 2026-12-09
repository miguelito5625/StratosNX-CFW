#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include "sw_types.h"

typedef enum {
    SW_MODAL_NONE = 0,
    SW_MODAL_CONFIRM,
    SW_MODAL_DELETING,
    SW_MODAL_RESULT
} SwModalType;

typedef struct {
    SDL_Window   *window;
    SDL_Renderer *renderer;
    TTF_Font     *font_xl;
    TTF_Font     *font_lg;
    TTF_Font     *font_md;
    TTF_Font     *font_sm;

    /* Cached SDL textures indexed by SwCatalog.apps[] index */
    SDL_Texture  *icons[SW_MAX_APPS];

    /* Filtered/sorted view into SwCatalog.apps[] */
    int          view_indices[SW_MAX_APPS];
    int          view_count;
    int          sel_idx;
    int          scroll_idx;
    SwFilterTab  active_tab;
    SwSortMode   sort_mode;
    bool         has_scanned_once;

    /* Modal state */
    SwModalType  modal;
    int          confirm_btn; /* 0 = Cancel (DEFAULT!), 1 = Delete */
    bool         result_is_error;
    char         result_title[128];
    char         result_body[384];
    char         toast_msg[256];
    u64          toast_until_tick;
} SwUiContext;

bool sw_ui_init(SwUiContext *ui);
void sw_ui_exit(SwUiContext *ui);

void sw_ui_rebuild_icons(SwUiContext *ui, const SwCatalog *cat);
void sw_ui_rebuild_view(SwUiContext *ui, const SwCatalog *cat);
void sw_ui_clamp_selection(SwUiContext *ui);

void sw_ui_show_toast(SwUiContext *ui, const char *msg, u32 duration_ms);
void sw_ui_show_result(SwUiContext *ui, bool is_error, const char *title, const char *body);

void sw_ui_render(SwUiContext *ui,
                  const SwCatalog *cat,
                  SwScanStatus *scan_status,
                  SwDeleteState *del_state);
