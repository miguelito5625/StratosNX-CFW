#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include "sw_types.h"

#define SW_TEXT_CACHE_SIZE 96

typedef enum {
    SW_MODAL_NONE = 0,
    SW_MODAL_CONFIRM,
    SW_MODAL_DELETING,
    SW_MODAL_RESULT
} SwModalType;

typedef struct {
    TTF_Font    *font;
    u32          color_key;
    u64          text_hash;
    char         text[192];
    SDL_Texture *tex;
    int          w;
    int          h;
    u32          last_frame;
} SwTextCacheEntry;

typedef struct {
    SDL_Window   *window;
    SDL_Renderer *renderer;
    TTF_Font     *font_xl;
    TTF_Font     *font_lg;
    TTF_Font     *font_md;
    TTF_Font     *font_sm;

    /* LRU text texture cache (eliminates per-frame FreeType rasterization) */
    SwTextCacheEntry text_cache[SW_TEXT_CACHE_SIZE];
    u32              frame_counter;

    /* Cached SDL textures indexed by SwCatalog.apps[] index */
    SDL_Texture  *icons[SW_MAX_APPS];

    /* Filtered/sorted view into SwCatalog.apps[] */
    int          view_indices[SW_MAX_APPS];
    int          view_count;
    int          sel_idx;
    int          scroll_idx;
    SwFilterTab  active_tab;
    SwSortMode   sort_mode;
    bool         sd_has_scanned;
    bool         usb_has_scanned;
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
