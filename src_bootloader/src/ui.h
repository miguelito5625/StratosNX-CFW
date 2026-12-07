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
	UI_ITEM_COUNT      = 4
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

#endif /* _STRATOS_UI_H_ */
