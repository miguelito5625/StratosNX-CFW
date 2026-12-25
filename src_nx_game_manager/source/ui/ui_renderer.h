#ifndef NXGM_UI_RENDERER_H
#define NXGM_UI_RENDERER_H

#include "../core/file_browser.h"
#include "../core/pkg_analyzer.h"
#include "../core/storage.h"
#include "../core/super_xci_builder.h"
#include "../core/titles.h"
#include "../core/xci_builder.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_WIN_W            1280
#define UI_WIN_H            720
#define UI_GRID_COLS        4
#define UI_GRID_ROWS        2
#define UI_GRID_VISIBLE     (UI_GRID_COLS * UI_GRID_ROWS)
#define UI_BROWSER_VISIBLE  6
#define UI_TEXT_CACHE_SIZE  320

typedef enum {
    SCREEN_MODE_SELECT     = 0, /* Initial home screen: Installed Games vs Storage Files */
    SCREEN_INSTALLED_GAMES = 1, /* Existing 4x2 installed games grid */
    SCREEN_FILE_BROWSER    = 2  /* Full-width MicroSD/USB file browser */
} AppScreenState;

typedef enum {
    MODAL_NONE             = 0,
    MODAL_DEST             = 1, /* Installed game: Select MicroSD / USB / Cancel */
    MODAL_PROGRESS         = 2, /* Installed game: Converting to XCI... */
    MODAL_COMPLETE         = 3, /* Installed game: Completed + optional uninstall */
    MODAL_DETAILS          = 4, /* Installed game: Game Details (X) */
    MODAL_ERROR            = 5, /* Error / Warning notice */
    MODAL_UNINSTALL        = 6, /* Brief busy modal while uninstalling game contents */
    MODAL_ANALYZING        = 7, /* Busy modal while inspecting selected NSP/NSZ/XCI/XCZ files */
    MODAL_SUPERXCI_SUMMARY = 8, /* Summary + Mandatory Base validation + Destination picker */
    MODAL_BATCH_PROGRESS   = 9, /* Batch Super XCI progress modal */
    MODAL_BATCH_COMPLETE   = 10 /* Batch Super XCI completion summary modal */
} AppModalState;

typedef struct {
    TTF_Font    *font;
    u32          color_key;
    u64          text_hash;
    char         text[256];
    SDL_Texture *tex;
    int          w;
    int          h;
    u32          last_frame;
} UiTextCacheEntry;

/* Hitboxes recorded during render for accurate touch-screen interaction */
typedef struct {
    /* Mode selection cards */
    SDL_Rect mode_card_rects[2];

    /* Installed games grid */
    SDL_Rect card_rects[UI_GRID_VISIBLE];
    int      card_game_idx[UI_GRID_VISIBLE];
    int      card_drawn_count;

    /* File browser visible rows */
    SDL_Rect browser_row_rects[UI_BROWSER_VISIBLE];
    int      browser_row_idx[UI_BROWSER_VISIBLE];
    int      browser_drawn_count;

    /* Footer buttons */
    SDL_Rect footer_convert_rect;
    SDL_Rect footer_details_rect;
    SDL_Rect footer_back_rect;
    SDL_Rect footer_analyze_rect;

    /* Modal hitboxes */
    SDL_Rect modal_rect;
    SDL_Rect modal_opt_rects[3];
    int      modal_opt_count;
} UiHitboxes;

typedef struct {
    SDL_Window   *window;
    SDL_Renderer *renderer;

    /* Shared Nintendo Switch system fonts */
    TTF_Font     *font_title;   /* 23px bold */
    TTF_Font     *font_mode_t;  /* 28px bold */
    TTF_Font     *font_clock;   /* 26px bold */
    TTF_Font     *font_pct_big; /* 36px bold */
    TTF_Font     *font_h2;      /* 20px bold */
    TTF_Font     *font_card_t;  /* 15px bold */
    TTF_Font     *font_body;    /* 15px regular */
    TTF_Font     *font_body_b;  /* 15px bold */
    TTF_Font     *font_meta;    /* 13px regular */
    TTF_Font     *font_badge;   /* 11px bold */

    /* Pre-rendered visual primitives & vector icons */
    SDL_Texture  *tex_bg;
    SDL_Texture  *tex_corner_fill;
    SDL_Texture  *tex_bar_cyan;
    SDL_Texture  *tex_bar_purple;
    SDL_Texture  *tex_ring_r14_t1;
    SDL_Texture  *tex_ring_r14_t2;
    SDL_Texture  *tex_ring_r14_t3;
    SDL_Texture  *tex_ring_r18_t2;
    SDL_Texture  *tex_ring_r10_t1;
    SDL_Texture  *tex_ring_r10_t2;
    SDL_Texture  *tex_ring_r6_t1;

    SDL_Texture  *ico_app_logo;
    SDL_Texture  *ico_mode_installed;
    SDL_Texture  *ico_mode_storage;
    SDL_Texture  *ico_convert;
    SDL_Texture  *ico_microsd;
    SDL_Texture  *ico_usb;
    SDL_Texture  *ico_folder;
    SDL_Texture  *ico_folder_up;
    SDL_Texture  *ico_chk_off;
    SDL_Texture  *ico_chk_on;
    SDL_Texture  *ico_cancel_x;
    SDL_Texture  *ico_check_circle;
    SDL_Texture  *ico_trash;
    SDL_Texture  *ico_disk;
    SDL_Texture  *ico_file_sm;
    SDL_Texture  *ico_step_check;
    SDL_Texture  *ico_step_play;
    SDL_Texture  *ico_step_box;
    SDL_Texture  *ico_btn_a;
    SDL_Texture  *ico_btn_b;
    SDL_Texture  *ico_btn_x;
    SDL_Texture  *ico_btn_plus;
    SDL_Texture  *ico_btn_minus;
    SDL_Texture  *ico_arrows_ud;
    SDL_Texture  *ico_arrows_lr;
    SDL_Texture  *ico_warn_circle;

    /* Game icon textures matching catalog indices */
    SDL_Texture **game_icons;
    u32           game_icon_count;

    UiTextCacheEntry text_cache[UI_TEXT_CACHE_SIZE];
    u32              frame_counter;

    /* Active screen & interactive UI state */
    AppScreenState screen;
    int            mode_sel;          /* 0=Installed Games, 1=Storage Files */

    int            selected_idx;      /* Installed games grid selection */
    int            scroll_row;

    AppModalState  modal;
    int            dest_sel;          /* 0=SD, 1=USB, 2=Cancel (used in Modal A & Summary Modal) */
    int            complete_sel;      /* 0=Yes delete, 1=No keep */
    int            summary_scroll;    /* Scroll offset for Super XCI group list inside Summary Modal */
    int            batch_comp_scroll; /* Scroll offset for outputs in Batch Complete Modal */

    float          cancel_hold_pct;   /* 0.0..1.0 while holding B in Progress Modals */
    bool           is_scanning;

    /* Toast notification */
    char           toast_msg[256];
    bool           toast_is_success;
    u64            toast_until_tick;

    /* Error / Warning modal text */
    char           error_title[128];
    char           error_body[384];
    bool           error_is_warning;

    UiHitboxes     hit;
} UiContext;

bool ui_init(UiContext *ui);
void ui_exit(UiContext *ui);

void ui_rebuild_game_icons(UiContext *ui, const GameCatalog *cat);
void ui_show_toast(UiContext *ui, const char *msg, bool is_success, u32 duration_ms);
void ui_show_error(UiContext *ui, const char *title, const char *body);
void ui_show_warning(UiContext *ui, const char *title, const char *body);

/* Helper to check whether MicroSD or USB destination can be selected for a required byte size */
bool ui_dest_bytes_enabled(const StorageSnapshot *st, u64 required_bytes, int opt_idx,
                           char *out_reason, size_t reason_sz);

/* Helper for Installed Game Modal A */
bool ui_dest_option_enabled(const StorageSnapshot *st, const InstalledGame *game, int opt_idx,
                            char *out_reason, size_t reason_sz);

/* Helper for Super XCI Summary Modal (enforces valid_group_count > 0 AND free space) */
bool ui_summary_dest_enabled(const StorageSnapshot *st, const SuperXciAnalysis *an, int opt_idx,
                             char *out_reason, size_t reason_sz);

void ui_render(UiContext *ui,
               const StorageSnapshot *storage,
               const GameCatalog *catalog,
               const XciJobSnapshot *job_snap,
               const FileBrowserState *browser,
               const SuperXciAnalysis *analysis,
               const SuperXciJobSnapshot *batch_snap);

/* Diagnostic tracing helpers (non-invasive). */
void ui_set_diag_trace(bool enabled);
void ui_diag_get_tex_stats(u64 *out_created, u64 *out_destroyed);

#ifdef __cplusplus
}
#endif

#endif /* NXGM_UI_RENDERER_H */
