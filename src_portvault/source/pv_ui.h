#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include "pv_types.h"

#define PV_TEXT_CACHE_SIZE 96

typedef enum {
    PV_MODAL_NONE = 0,
    PV_MODAL_CONFIRM,
    PV_MODAL_PROGRESS,
    PV_MODAL_RESULT
} PvModalType;

typedef struct {
    TTF_Font    *font;
    u32          color_key;
    u64          text_hash;
    char         text[192];
    SDL_Texture *tex;
    int          w;
    int          h;
    u32          last_frame;
} PvTextCacheEntry;

typedef struct {
    SDL_Window   *window;
    SDL_Renderer *renderer;
    TTF_Font     *font_xl;
    TTF_Font     *font_lg;
    TTF_Font     *font_md;
    TTF_Font     *font_sm;

    /* LRU text texture cache to avoid FreeType rasterization every frame */
    PvTextCacheEntry text_cache[PV_TEXT_CACHE_SIZE];
    u32              frame_counter;

    /* Cached SDL textures for each pane's app icons */
    SDL_Texture  *sd_icons[PV_MAX_APPS];
    SDL_Texture  *usb_icons[PV_MAX_APPS];

    /* UI selection & scroll state */
    PvSide       active_side;
    int          sel_idx[2];
    int          scroll_idx[2];
    PvFilterMode filter_mode;
    u32          usb_idx;
    bool         sd_has_scanned;
    bool         usb_has_scanned;
    bool         has_scanned_once;

    /* Modal state */
    PvModalType        modal;
    PvValidationReport validation;
    int                confirm_btn; /* 0 = Move, 1 = Cancel */
    bool               result_is_error;
    char               result_title[128];
    char               result_body[384];
    char               toast_msg[256];
    u64                toast_until_tick;
} PvUiContext;

bool pv_ui_init(PvUiContext *ui);
void pv_ui_exit(PvUiContext *ui);

void pv_ui_rebuild_icons(PvUiContext *ui, PvSide side, const PvStoragePane *pane);
void pv_ui_show_toast(PvUiContext *ui, const char *msg, u32 duration_ms);
void pv_ui_show_result(PvUiContext *ui, bool is_error, const char *title, const char *body);

void pv_ui_render(PvUiContext *ui,
                  const PvStoragePane *sd_pane,
                  const PvStoragePane *usb_pane,
                  u32 usb_count,
                  PvScanStatus *scan_status,
                  PvTransferState *transfer);
