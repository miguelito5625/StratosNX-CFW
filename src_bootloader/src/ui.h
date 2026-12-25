/*
 * StratosNX-CFW Bootloader - 1280x720 Hardware-Rotated Landscape UI
 */
#ifndef _STRATOS_UI_H_
#define _STRATOS_UI_H_

#include <utils/types.h>
#include "emummc_cfg.h"

#define UI_WIDTH   1280
#define UI_HEIGHT  720

typedef enum _ui_item_t
{
	UI_ITEM_NONE       = -1,
	UI_ITEM_ATMOSPHERE = 0,
	UI_ITEM_OFW        = 1,
	UI_ITEM_HEKATE     = 2,
	UI_ITEM_EMUMMC     = 3,
	UI_ITEM_POWEROFF   = 4,
	UI_ITEM_COUNT      = 5
} ui_item_t;

typedef struct _ui_rect_t
{
	int x0, y0, x1, y1;
} ui_rect_t;

/* Initialize VIC hardware rotation (1280x720 -> 720x1280) and load UI BMP assets from SD. */
bool ui_init(bool sd_ready);

/* Hit-test touch coordinate (landscape 0..1279 x 0..719). */
ui_item_t ui_hit_test(int x, int y);

/* Render complete UI state and present to display via VIC. */
void ui_render(const stratos_emummc_state_t *emummc,
               int batt_pct, bool charging,
               ui_item_t focused, ui_item_t pressed,
               const char *toast_msg, u32 toast_color);

/* Present first frame and switch Display Controller to VIC window A. */
void ui_show_initial(const stratos_emummc_state_t *emummc,
                     int batt_pct, bool charging);

/* Smooth anti-aliased UI font pack (StratosNX/ui/ui_fonts.bin with 8x8 fallback) */
typedef enum _ui_font_id_t
{
	UI_FONT_TITLE = 0, /* 28px wide geometric bold title */
	UI_FONT_SUB   = 1, /* 18px semi-bold UI sans (headers, buttons, percentages) */
	UI_FONT_BODY  = 2, /* 15px clean UI sans (status, subtitles, footer) */
	UI_FONT_MONO  = 3, /* 13px crisp monospace (terminal console log) */
	UI_FONT_COUNT = 4
} ui_font_id_t;

/* Shared cyberpunk UI primitives for modal dialogs & wizards. */
void ui_draw_backdrop(const stratos_emummc_state_t *emummc, int batt_pct, bool charging, u32 dim_alpha);
void ui_fill_rect(int x0, int y0, int x1, int y1, u32 color);
void ui_blend_rect(int x0, int y0, int x1, int y1, u32 color, u32 alpha);
void ui_draw_rect_outline(int x0, int y0, int x1, int y1, int thick, u32 color, u32 alpha);
void ui_draw_corner_brackets(const ui_rect_t *r, int len, int thick, u32 color, u32 alpha);
void ui_draw_text(int x, int y, int scale, u32 color, const char *str);
void ui_draw_text_centered(int x0, int x1, int y, int scale, u32 color, const char *str);

/* Smooth anti-aliased UTF-8 font rendering */
int  ui_measure_font(ui_font_id_t font_id, const char *str);
int  ui_font_line_height(ui_font_id_t font_id);
void ui_draw_font(int x, int y, ui_font_id_t font_id, u32 color, const char *str);
void ui_draw_font_centered(int x0, int x1, int y, ui_font_id_t font_id, u32 color, const char *str);
void ui_draw_font_right(int x_right, int y, ui_font_id_t font_id, u32 color, const char *str);
void ui_draw_font_glow_centered(int x0, int x1, int y, ui_font_id_t font_id,
                                u32 text_col, u32 glow_col, const char *str);

/* Chamfered neon HUD panels, buttons & segmented progress bar */
void ui_blend_chamfer_rect(int x0, int y0, int x1, int y1, int chamfer, u32 color, u32 alpha);
void ui_draw_chamfer_outline(int x0, int y0, int x1, int y1, int chamfer, u32 color, u32 alpha);
void ui_draw_cyber_modal(int x0, int y0, int x1, int y1, int chamfer, u32 accent_col);
void ui_draw_cyber_box(int x0, int y0, int x1, int y1, int chamfer,
                       u32 fill_col, u32 fill_alpha, u32 border_col, u32 border_alpha);
void ui_draw_cyber_button(const ui_rect_t *r, const char *label, u32 accent_col,
                          bool focused, bool pressed, bool disabled);
void ui_draw_neon_progress_bar(int x0, int y0, int x1, int y1, u32 pct,
                               u32 col_left, u32 col_right);

void ui_present(void);

#endif /* _STRATOS_UI_H_ */
