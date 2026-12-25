/*
 * StratosNX-CFW Bootloader - 1280x720 Hardware-Rotated Landscape UI
 */
#include <string.h>
#include <stdlib.h>

#include <display/di.h>
#include <display/vic.h>
#include <mem/heap.h>
#include <memory_map.h>
#include <soc/bpmp.h>
#include <storage/sd.h>

#include "ui.h"
#ifdef STRATOS_STAGE2
#include "bt/bt_manager.h"
#endif

/* Exact UI asset paths on microSD */
#define UI_BG_PATH         "StratosNX/ui/bg.bmp"
#define UI_EMUMMC_ON_PATH  "StratosNX/ui/emummc_on.bmp"
#define UI_EMUMMC_OFF_PATH "StratosNX/ui/emummc_off.bmp"
#define UI_EMUMMC_NA_PATH  "StratosNX/ui/emummc_na.bmp"
#define UI_FONTS_PATH      "StratosNX/ui/ui_fonts.bin"

#define UI_FONT_MAGIC      0x544E4653u /* "SFNT" */
#define UI_FONT_VERSION    1u
#define UI_FONT_GLYPHS     111u

/* Exact emuMMC pill overlay coordinates matching gen_ui_assets.py */
#define PILL_X 512
#define PILL_Y 138
#define PILL_W 276
#define PILL_H 88

/* Battery inner box & 4 glowing vertical segments (matching artwork pixel-for-pixel) */
#define BATT_IN_X0  1205
#define BATT_IN_Y0  11
#define BATT_IN_X1  1261
#define BATT_IN_Y1  36
#define BATT_BAR_X0 1206
#define BATT_BAR_Y0 12
#define BATT_BAR_W  12
#define BATT_BAR_H  23
#define BATT_BAR_STEP 14

/* Interactive hitboxes (landscape 1280x720) */
static const ui_rect_t s_hitboxes[UI_ITEM_COUNT] = {
	[UI_ITEM_ATMOSPHERE] = { 138, 186,  500, 538 },
	[UI_ITEM_OFW]        = { 518, 282,  770, 434 },
	[UI_ITEM_HEKATE]     = { 780, 186, 1142, 538 },
	[UI_ITEM_EMUMMC]     = { 516, 142,  780, 222 },
	[UI_ITEM_POWEROFF]   = { 536, 566,  744, 616 },
};

/* Neon accent colors per item (0xFFRRGGBB) */
static const u32 s_item_accent[UI_ITEM_COUNT] = {
	[UI_ITEM_ATMOSPHERE] = 0xFF38EEFF,
	[UI_ITEM_OFW]        = 0xFFFF3B30,
	[UI_ITEM_HEKATE]     = 0xFFE040FB,
	[UI_ITEM_EMUMMC]     = 0xFF34FF6B,
	[UI_ITEM_POWEROFF]   = 0xFFFF4D58,
};

/* Cached DRAM buffers (X8R8G8B8, top-down) */
static u32 *s_bg_buf         = NULL;
static u32 *s_pill_on_buf    = NULL;
static u32 *s_pill_off_buf   = NULL;
static u32 *s_pill_na_buf    = NULL;
static bool s_display_active = false;

/* Cached anti-aliased TrueType font pack in DRAM (loaded from StratosNX/ui/ui_fonts.bin) */
typedef struct _ui_font_glyph_t
{
	u32 data_off;
	u8  w;
	u8  h;
	s8  xoff;
	s8  yoff;
	u8  xadv;
	u8  pad[3];
} ui_font_glyph_t;

typedef struct _ui_font_slot_t
{
	u16                    line_h;
	u16                    ascent;
	const ui_font_glyph_t *glyphs;
	const u8              *bitmaps;
	u32                    bitmap_sz;
} ui_font_slot_t;

static u8            *s_font_blob  = NULL;
static ui_font_slot_t s_fonts[UI_FONT_COUNT];
static bool           s_fonts_ok   = false;

static u32 *const s_fb = (u32 *)NYX_FB2_ADDRESS;

/* Crisp 8x8 ASCII bitmap font (chars 32..126, LSB = left pixel) */
static const u8 s_font8x8[95][8] = {
	{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' ' */
	{0x00,0x18,0x18,0x18,0x18,0x00,0x18,0x00}, /* '!' */
	{0x00,0x36,0x36,0x24,0x00,0x00,0x00,0x00}, /* '"' */
	{0x00,0x36,0x7F,0x36,0x36,0x7F,0x36,0x00}, /* '#' */
	{0x00,0x18,0x3E,0x03,0x1E,0x30,0x1F,0x18}, /* '$' */
	{0x00,0x23,0x13,0x08,0x04,0x62,0x61,0x00}, /* '%' */
	{0x00,0x1C,0x36,0x1C,0x6E,0x3B,0x6E,0x00}, /* '&' */
	{0x00,0x18,0x18,0x0C,0x00,0x00,0x00,0x00}, /* ''' */
	{0x00,0x18,0x0C,0x06,0x06,0x0C,0x18,0x00}, /* '(' */
	{0x00,0x0C,0x18,0x30,0x30,0x18,0x0C,0x00}, /* ')' */
	{0x00,0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00}, /* '*' */
	{0x00,0x00,0x18,0x18,0x7E,0x18,0x18,0x00}, /* '+' */
	{0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x0C}, /* ',' */
	{0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x00}, /* '-' */
	{0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* '.' */
	{0x00,0x60,0x30,0x18,0x0C,0x06,0x03,0x00}, /* '/' */
	{0x00,0x3E,0x63,0x73,0x7B,0x6F,0x3E,0x00}, /* '0' */
	{0x00,0x18,0x1E,0x18,0x18,0x18,0x7E,0x00}, /* '1' */
	{0x00,0x3E,0x63,0x30,0x1C,0x06,0x7F,0x00}, /* '2' */
	{0x00,0x3E,0x63,0x38,0x60,0x63,0x3E,0x00}, /* '3' */
	{0x00,0x30,0x38,0x3C,0x36,0x7F,0x30,0x00}, /* '4' */
	{0x00,0x7F,0x03,0x3F,0x60,0x63,0x3E,0x00}, /* '5' */
	{0x00,0x3C,0x06,0x3F,0x63,0x63,0x3E,0x00}, /* '6' */
	{0x00,0x7F,0x63,0x30,0x18,0x0C,0x0C,0x00}, /* '7' */
	{0x00,0x3E,0x63,0x3E,0x63,0x63,0x3E,0x00}, /* '8' */
	{0x00,0x3E,0x63,0x7E,0x60,0x30,0x1E,0x00}, /* '9' */
	{0x00,0x00,0x18,0x18,0x00,0x18,0x18,0x00}, /* ':' */
	{0x00,0x00,0x18,0x18,0x00,0x18,0x18,0x0C}, /* ';' */
	{0x00,0x30,0x18,0x0C,0x06,0x0C,0x18,0x30}, /* '<' */
	{0x00,0x00,0x00,0x7E,0x00,0x7E,0x00,0x00}, /* '=' */
	{0x00,0x06,0x0C,0x18,0x30,0x18,0x0C,0x06}, /* '>' */
	{0x00,0x3E,0x63,0x30,0x18,0x00,0x18,0x00}, /* '?' */
	{0x00,0x3E,0x63,0x7B,0x7B,0x03,0x3E,0x00}, /* '@' */
	{0x00,0x1C,0x36,0x63,0x7F,0x63,0x63,0x00}, /* 'A' */
	{0x00,0x3F,0x66,0x3E,0x66,0x66,0x3F,0x00}, /* 'B' */
	{0x00,0x3C,0x66,0x03,0x03,0x66,0x3C,0x00}, /* 'C' */
	{0x00,0x1F,0x36,0x66,0x66,0x36,0x1F,0x00}, /* 'D' */
	{0x00,0x7F,0x06,0x3E,0x06,0x06,0x7F,0x00}, /* 'E' */
	{0x00,0x7F,0x06,0x3E,0x06,0x06,0x06,0x00}, /* 'F' */
	{0x00,0x3C,0x66,0x03,0x73,0x66,0x7C,0x00}, /* 'G' */
	{0x00,0x63,0x63,0x7F,0x63,0x63,0x63,0x00}, /* 'H' */
	{0x00,0x3C,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'I' */
	{0x00,0x78,0x30,0x30,0x30,0x33,0x1E,0x00}, /* 'J' */
	{0x00,0x67,0x36,0x1E,0x1E,0x36,0x67,0x00}, /* 'K' */
	{0x00,0x0F,0x06,0x06,0x06,0x46,0x7F,0x00}, /* 'L' */
	{0x00,0x63,0x77,0x7F,0x6B,0x63,0x63,0x00}, /* 'M' */
	{0x00,0x63,0x67,0x6F,0x7B,0x73,0x63,0x00}, /* 'N' */
	{0x00,0x3E,0x63,0x63,0x63,0x63,0x3E,0x00}, /* 'O' */
	{0x00,0x3F,0x66,0x66,0x3E,0x06,0x0F,0x00}, /* 'P' */
	{0x00,0x3E,0x63,0x63,0x6B,0x36,0x6D,0x00}, /* 'Q' */
	{0x00,0x3F,0x66,0x66,0x3E,0x36,0x67,0x00}, /* 'R' */
	{0x00,0x3E,0x63,0x0E,0x38,0x63,0x3E,0x00}, /* 'S' */
	{0x00,0x7E,0x5A,0x18,0x18,0x18,0x3C,0x00}, /* 'T' */
	{0x00,0x63,0x63,0x63,0x63,0x63,0x3E,0x00}, /* 'U' */
	{0x00,0x63,0x63,0x63,0x63,0x36,0x1C,0x00}, /* 'V' */
	{0x00,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, /* 'W' */
	{0x00,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, /* 'X' */
	{0x00,0x66,0x66,0x3C,0x18,0x18,0x3C,0x00}, /* 'Y' */
	{0x00,0x7F,0x61,0x30,0x18,0x0C,0x7F,0x00}, /* 'Z' */
	{0x00,0x3C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* '[' */
	{0x00,0x03,0x06,0x0C,0x18,0x30,0x60,0x00}, /* '\' */
	{0x00,0x3C,0x30,0x30,0x30,0x30,0x3C,0x00}, /* ']' */
	{0x00,0x18,0x3C,0x66,0x00,0x00,0x00,0x00}, /* '^' */
	{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, /* '_' */
	{0x00,0x0C,0x18,0x30,0x00,0x00,0x00,0x00}, /* '`' */
	{0x00,0x00,0x3C,0x60,0x7C,0x66,0x7C,0x00}, /* 'a' */
	{0x00,0x06,0x06,0x3E,0x66,0x66,0x3E,0x00}, /* 'b' */
	{0x00,0x00,0x3C,0x66,0x06,0x66,0x3C,0x00}, /* 'c' */
	{0x00,0x60,0x60,0x7C,0x66,0x66,0x7C,0x00}, /* 'd' */
	{0x00,0x00,0x3C,0x66,0x7E,0x06,0x3C,0x00}, /* 'e' */
	{0x00,0x38,0x0C,0x3E,0x0C,0x0C,0x0C,0x00}, /* 'f' */
	{0x00,0x00,0x7C,0x66,0x7C,0x60,0x3E,0x00}, /* 'g' */
	{0x00,0x06,0x06,0x3E,0x66,0x66,0x66,0x00}, /* 'h' */
	{0x00,0x18,0x00,0x1C,0x18,0x18,0x3C,0x00}, /* 'i' */
	{0x00,0x30,0x00,0x30,0x30,0x36,0x1C,0x00}, /* 'j' */
	{0x00,0x06,0x06,0x36,0x1E,0x36,0x66,0x00}, /* 'k' */
	{0x00,0x1C,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'l' */
	{0x00,0x00,0x66,0xFE,0xFE,0xD6,0xC6,0x00}, /* 'm' */
	{0x00,0x00,0x3E,0x66,0x66,0x66,0x66,0x00}, /* 'n' */
	{0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x00}, /* 'o' */
	{0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x06}, /* 'p' */
	{0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60}, /* 'q' */
	{0x00,0x00,0x3E,0x66,0x06,0x06,0x06,0x00}, /* 'r' */
	{0x00,0x00,0x7C,0x06,0x3C,0x60,0x3E,0x00}, /* 's' */
	{0x00,0x0C,0x3E,0x0C,0x0C,0x0C,0x38,0x00}, /* 't' */
	{0x00,0x00,0x66,0x66,0x66,0x66,0x7C,0x00}, /* 'u' */
	{0x00,0x00,0x66,0x66,0x66,0x3C,0x18,0x00}, /* 'v' */
	{0x00,0x00,0xC6,0xD6,0xFE,0x7C,0x6C,0x00}, /* 'w' */
	{0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x00}, /* 'x' */
	{0x00,0x00,0x66,0x66,0x7C,0x60,0x3E,0x00}, /* 'y' */
	{0x00,0x00,0x7E,0x30,0x18,0x0C,0x7E,0x00}, /* 'z' */
	{0x00,0x38,0x0C,0x06,0x0C,0x0C,0x38,0x00}, /* '{' */
	{0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, /* '|' */
	{0x00,0x1C,0x30,0x60,0x30,0x30,0x1C,0x00}, /* '}' */
	{0x00,0x00,0x76,0xDC,0x00,0x00,0x00,0x00}, /* '~' */
};

static inline u32 _read_le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static inline u16 _read_le16(const u8 *p)
{
	return (u16)p[0] | ((u16)p[1] << 8);
}

static inline u32 _blend_pixel(u32 dst, u32 src, u32 alpha)
{
	/* alpha in 0..255 */
	u32 inv = 255u - alpha;
	u32 dr = (dst >> 16) & 0xFFu;
	u32 dg = (dst >>  8) & 0xFFu;
	u32 db =  dst        & 0xFFu;
	u32 sr = (src >> 16) & 0xFFu;
	u32 sg = (src >>  8) & 0xFFu;
	u32 sb =  src        & 0xFFu;
	u32 r = (sr * alpha + dr * inv) >> 8;
	u32 g = (sg * alpha + dg * inv) >> 8;
	u32 b = (sb * alpha + db * inv) >> 8;
	return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline void _put_px(int x, int y, u32 color)
{
	if ((u32)x < UI_WIDTH && (u32)y < UI_HEIGHT)
		s_fb[y * UI_WIDTH + x] = color;
}

static inline void _blend_px(int x, int y, u32 color, u32 alpha)
{
	if ((u32)x < UI_WIDTH && (u32)y < UI_HEIGHT)
		s_fb[y * UI_WIDTH + x] = _blend_pixel(s_fb[y * UI_WIDTH + x], color, alpha);
}

static void _fill_rect(int x0, int y0, int x1, int y1, u32 color)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > UI_WIDTH)  x1 = UI_WIDTH;
	if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;
	for (int y = y0; y < y1; y++)
	{
		u32 *row = &s_fb[y * UI_WIDTH];
		for (int x = x0; x < x1; x++)
			row[x] = color;
	}
}

static void _blend_rect(int x0, int y0, int x1, int y1, u32 color, u32 alpha)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > UI_WIDTH)  x1 = UI_WIDTH;
	if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;
	for (int y = y0; y < y1; y++)
	{
		u32 *row = &s_fb[y * UI_WIDTH];
		for (int x = x0; x < x1; x++)
			row[x] = _blend_pixel(row[x], color, alpha);
	}
}

static void _draw_rect_outline(int x0, int y0, int x1, int y1, int thick, u32 color, u32 alpha)
{
	for (int t = 0; t < thick; t++)
	{
		for (int x = x0 + t; x < x1 - t; x++)
		{
			_blend_px(x, y0 + t, color, alpha);
			_blend_px(x, y1 - 1 - t, color, alpha);
		}
		for (int y = y0 + t; y < y1 - t; y++)
		{
			_blend_px(x0 + t, y, color, alpha);
			_blend_px(x1 - 1 - t, y, color, alpha);
		}
	}
}

static void _draw_corner_brackets(const ui_rect_t *r, int len, int thick, u32 color, u32 alpha)
{
	/* Crisp cyberpunk L-brackets on all 4 corners */
	int x0 = r->x0, y0 = r->y0, x1 = r->x1, y1 = r->y1;
	for (int t = 0; t < thick; t++)
	{
		for (int i = 0; i < len; i++)
		{
			/* Top-left */
			_blend_px(x0 + i, y0 + t, color, alpha);
			_blend_px(x0 + t, y0 + i, color, alpha);
			/* Top-right */
			_blend_px(x1 - 1 - i, y0 + t, color, alpha);
			_blend_px(x1 - 1 - t, y0 + i, color, alpha);
			/* Bottom-left */
			_blend_px(x0 + i, y1 - 1 - t, color, alpha);
			_blend_px(x0 + t, y1 - 1 - i, color, alpha);
			/* Bottom-right */
			_blend_px(x1 - 1 - i, y1 - 1 - t, color, alpha);
			_blend_px(x1 - 1 - t, y1 - 1 - i, color, alpha);
		}
	}
}

static void _draw_text(int x, int y, int scale, u32 color, const char *str)
{
	if (!str)
		return;
	int cx = x;
	while (*str)
	{
		u8 ch = (u8)*str++;
		if (ch >= 32 && ch <= 126)
		{
			const u8 *glyph = s_font8x8[ch - 32];
			for (int row = 0; row < 8; row++)
			{
				u8 bits = glyph[row];
				if (!bits)
					continue;
				for (int col = 0; col < 8; col++)
				{
					if (bits & (1u << col))
					{
						int px = cx + col * scale;
						int py = y + row * scale;
						for (int sy = 0; sy < scale; sy++)
							for (int sx = 0; sx < scale; sx++)
								_put_px(px + sx, py + sy, color);
					}
				}
			}
		}
		cx += 8 * scale;
	}
}

static void _draw_text_centered(int x0, int x1, int y, int scale, u32 color, const char *str)
{
	if (!str)
		return;
	int w = (int)strlen(str) * 8 * scale;
	int x = x0 + ((x1 - x0) - w) / 2;
	_draw_text(x, y, scale, color, str);
}

/* Load uncompressed 24-bit or 32-bit BMP into a top-down X8R8G8B8 heap buffer of exact (exp_w, exp_h). */
static u32 *_load_bmp_exact(const char *path, u32 exp_w, u32 exp_h)
{
	u32 fsize = 0;
	u8 *raw = (u8 *)sd_file_read(path, &fsize);
	if (!raw || fsize < 54)
	{
		if (raw) free(raw);
		return NULL;
	}

	if (raw[0] != 'B' || raw[1] != 'M')
	{
		free(raw);
		return NULL;
	}

	u32 data_off = _read_le32(raw + 10);
	s32 w        = (s32)_read_le32(raw + 18);
	s32 h        = (s32)_read_le32(raw + 22);
	u16 bpp      = _read_le16(raw + 28);
	u32 comp     = _read_le32(raw + 30);

	bool top_down = (h < 0);
	u32 abs_h = (u32)(top_down ? -h : h);

	if ((u32)w != exp_w || abs_h != exp_h || comp != 0 || (bpp != 24 && bpp != 32))
	{
		free(raw);
		return NULL;
	}

	u32 row_stride = (bpp == 32) ? (exp_w * 4) : ALIGN(exp_w * 3, 4);
	if (data_off + row_stride * exp_h > fsize)
	{
		free(raw);
		return NULL;
	}

	u32 *out = (u32 *)malloc(exp_w * exp_h * sizeof(u32));
	if (!out)
	{
		free(raw);
		return NULL;
	}

	const u8 *pixels = raw + data_off;
	for (u32 y = 0; y < exp_h; y++)
	{
		u32 src_y = top_down ? y : (exp_h - 1 - y);
		const u8 *src_row = pixels + src_y * row_stride;
		u32 *dst_row = out + y * exp_w;

		if (bpp == 32)
		{
			memcpy(dst_row, src_row, exp_w * 4);
		}
		else
		{
			for (u32 x = 0; x < exp_w; x++)
			{
				u32 b = src_row[x * 3 + 0];
				u32 g = src_row[x * 3 + 1];
				u32 r = src_row[x * 3 + 2];
				dst_row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
			}
		}
	}

	free(raw);
	return out;
}

static void _blit_rect(const u32 *src, int dst_x, int dst_y, int w, int h)
{
	if (!src)
		return;
	for (int y = 0; y < h; y++)
	{
		int dy = dst_y + y;
		if ((u32)dy >= UI_HEIGHT)
			continue;
		memcpy(&s_fb[dy * UI_WIDTH + dst_x], &src[y * w], (u32)w * sizeof(u32));
	}
}

/* Programmatic cyberpunk fallback if SD artwork files are absent */
static void _draw_fallback_bg(const stratos_emummc_state_t *emummc)
{
	/* Deep dark navy backdrop */
	_fill_rect(0, 0, UI_WIDTH, UI_HEIGHT, 0xFF060B14);

	/* Subtle cyber grid */
	for (int x = 0; x < UI_WIDTH; x += 32)
		for (int y = 0; y < UI_HEIGHT; y++)
			s_fb[y * UI_WIDTH + x] = 0xFF0A1424;
	for (int y = 0; y < UI_HEIGHT; y += 32)
		for (int x = 0; x < UI_WIDTH; x++)
			s_fb[y * UI_WIDTH + x] = 0xFF0A1424;

	/* Header title STRATOSNX-CFW */
	_draw_text(350, 30, 5, 0xFF38EEFF, "STRATOS");
	_draw_text(630, 30, 5, 0xFFFF42D2, "NX-CFW");

	/* Top-right battery frame + v2.64 */
	_draw_rect_outline(1201, 7, 1265, 39, 2, 0xFFCCFFDD, 240);
	_fill_rect(1265, 14, 1272, 31, 0xFFCCFFDD);
	_draw_text(1203, 50, 2, 0xFFCCFFDD, "v2.64");

	/* emuMMC pill (always ON when enabled, OFF when disabled or absent) */
	_fill_rect(520, 146, 774, 218, 0xFF0A131E);
	_draw_rect_outline(520, 146, 774, 218, 2, 0xFF446072, 230);
	_draw_text(544, 174, 2, 0xFFD2F5DC, "emuMMC");
	if (emummc->exists && emummc->enabled)
	{
		_fill_rect(658, 158, 756, 206, 0xFF105824);
		_draw_rect_outline(658, 158, 756, 206, 2, 0xFF42FF7A, 255);
		_draw_text_centered(658, 756, 174, 2, 0xFFE6FFEC, "ON");
	}
	else
	{
		_fill_rect(658, 158, 756, 206, 0xFF4E1016);
		_draw_rect_outline(658, 158, 756, 206, 2, 0xFFFF524A, 255);
		_draw_text_centered(658, 756, 174, 2, 0xFFFFE0DC, "OFF");
	}

	/* ATMOSPHERE card */
	_fill_rect(144, 192, 494, 532, 0xFF0E1B2B);
	_draw_rect_outline(144, 192, 494, 532, 3, 0xFF38D8FF, 230);
	_draw_text_centered(144, 494, 444, 3, 0xFF7CF0FF, "ATMOSPHERE");

	/* OFW button */
	_fill_rect(526, 290, 762, 426, 0xFF280B10);
	_draw_rect_outline(526, 290, 762, 426, 3, 0xFFFF382E, 245);
	_draw_text_centered(526, 762, 344, 4, 0xFFFF6860, "OFW");

	/* HEKATE card */
	_fill_rect(786, 192, 1136, 532, 0xFF1A0F28);
	_draw_rect_outline(786, 192, 1136, 532, 3, 0xFFD946EF, 230);
	_draw_text_centered(786, 1136, 444, 3, 0xFFFF70F0, "HEKATE");
}

/* Draw live 4-segment vertical neon battery gauge inside top-right icon */
static void _draw_live_battery(int batt_pct, bool charging)
{
	if (batt_pct < 0)   batt_pct = 0;
	if (batt_pct > 100) batt_pct = 100;

	/* Clear interior area without touching outer frame */
	_fill_rect(BATT_IN_X0, BATT_IN_Y0, BATT_IN_X1, BATT_IN_Y1, 0xFF060E0D);

	/* Choose bar colors matching battery level */
	u32 c_edge, c_core;
	if (batt_pct <= 15)
	{
		c_edge = 0xFFD82828;
		c_core = 0xFFFF7A70;
	}
	else if (batt_pct <= 35)
	{
		c_edge = 0xFFE69A18;
		c_core = 0xFFFFE066;
	}
	else
	{
		c_edge = 0xFF28D858;
		c_core = 0xFFA4FFB8;
	}

	/* 4 segments: each represents 25% (show at least a sliver when >0%) */
	int filled_px = (batt_pct * (BATT_BAR_W * 4)) / 100;
	if (batt_pct > 0 && filled_px < 3)
		filled_px = 3;

	int remain = filled_px;
	for (int seg = 0; seg < 4; seg++)
	{
		int w = (remain >= BATT_BAR_W) ? BATT_BAR_W : remain;
		remain -= BATT_BAR_W;
		if (w <= 0)
			break;

		int bx = BATT_BAR_X0 + seg * BATT_BAR_STEP;
		for (int y = 0; y < BATT_BAR_H; y++)
		{
			/* Vertical neon glow: brighter core in middle rows */
			int dist = y - (BATT_BAR_H / 2);
			if (dist < 0) dist = -dist;
			u32 core_mix = (u32)(255 - (dist * 210) / (BATT_BAR_H / 2 + 1));
			u32 col = _blend_pixel(c_edge, c_core, core_mix);
			for (int x = 0; x < w; x++)
				_put_px(bx + x, BATT_BAR_Y0 + y, col);
		}
	}

	/* Crisp charging bolt indicator when USB power is charging */
	if (charging)
	{
		static const s8 bolt_pts[][2] = {
			{ 4,-7},{ 3,-6},{ 2,-5},{ 1,-4},{ 0,-3},{-1,-2},{-2,-1},
			{-2, 0},{-1, 0},{ 0, 0},{ 1, 0},{ 2, 0},
			{ 1, 1},{ 0, 2},{-1, 3},{-2, 4},{-3, 5},{-4, 6},{-5, 7}
		};
		int cx = 1232, cy = 23;
		for (u32 i = 0; i < ARRAY_SIZE(bolt_pts); i++)
		{
			int px = cx + bolt_pts[i][0];
			int py = cy + bolt_pts[i][1];
			_put_px(px - 1, py, 0xFF082018);
			_put_px(px + 2, py, 0xFF082018);
			_put_px(px,     py, 0xFFFFFFFF);
			_put_px(px + 1, py, 0xFFFFFFFF);
		}
	}
}

static void _draw_item_highlight(ui_item_t item, bool pressed, const stratos_emummc_state_t *emummc)
{
	if (item < 0 || item >= UI_ITEM_COUNT)
		return;

	const ui_rect_t *r = &s_hitboxes[item];
	u32 col = s_item_accent[item];
	if (item == UI_ITEM_EMUMMC)
	{
		if (emummc->exists && emummc->enabled) col = 0xFF34FF6B;
		else                                   col = 0xFFFF524A;
	}

	/* Soft translucent interior press flash */
	if (pressed)
		_blend_rect(r->x0 + 4, r->y0 + 4, r->x1 - 4, r->y1 - 4, col, 38);

	/* Outer neon halo + crisp corner brackets */
	ui_rect_t outer = { r->x0 - 3, r->y0 - 3, r->x1 + 3, r->y1 + 3 };
	_draw_rect_outline(outer.x0, outer.y0, outer.x1, outer.y1, 2, col, pressed ? 170 : 110);
	_draw_rect_outline(r->x0, r->y0, r->x1, r->y1, 2, col, pressed ? 245 : 210);
	_draw_corner_brackets(r, (item == UI_ITEM_EMUMMC) ? 18 : 28, 4, 0xFFFFFFFF, pressed ? 235 : 190);
}

static void _draw_toast(const char *msg, u32 accent_color)
{
	if (!msg || !msg[0])
		return;

	int tw = (int)strlen(msg) * 16;
	int pad = 28;
	int x0 = (UI_WIDTH - tw) / 2 - pad;
	int x1 = (UI_WIDTH + tw) / 2 + pad;
	int y0 = 656;
	int y1 = 696;
	if (x0 < 80) x0 = 80;
	if (x1 > UI_WIDTH - 80) x1 = UI_WIDTH - 80;

	_blend_rect(x0, y0, x1, y1, 0xFF060E18, 220);
	_draw_rect_outline(x0, y0, x1, y1, 2, accent_color, 230);
	_draw_text_centered(x0, x1, y0 + 12, 2, 0xFFF2FAFF, msg);
}

static void _present(void)
{
	bpmp_mmu_maintenance(BPMP_MMU_MAINT_CLEAN_WAY, false);
	vic_compose();
	vic_wait_idle();
}

bool ui_init(bool sd_ready)
{
	/* Configure VIC 4.0 hardware rotation: 1280x720 landscape -> 720x1280 panel */
	memset((void *)NYX_FB2_ADDRESS, 0, NYX_FB_SZ);
	memset((void *)NYX_FB_ADDRESS,  0, NYX_FB_SZ);

	vic_surface_t vic_sfc;
	memset(&vic_sfc, 0, sizeof(vic_sfc));
	vic_sfc.src_buf  = NYX_FB2_ADDRESS;
	vic_sfc.dst_buf  = NYX_FB_ADDRESS;
	vic_sfc.width    = UI_WIDTH;
	vic_sfc.height   = UI_HEIGHT;
	vic_sfc.pix_fmt  = VIC_PIX_FORMAT_X8R8G8B8;
	vic_sfc.rotation = VIC_ROTATION_270;

	vic_init();
	vic_set_surface(&vic_sfc);

	if (sd_ready)
	{
		s_bg_buf       = _load_bmp_exact(UI_BG_PATH,         UI_WIDTH, UI_HEIGHT);
		s_pill_on_buf  = _load_bmp_exact(UI_EMUMMC_ON_PATH,  PILL_W,   PILL_H);
		s_pill_off_buf = _load_bmp_exact(UI_EMUMMC_OFF_PATH, PILL_W,   PILL_H);
		s_pill_na_buf  = _load_bmp_exact(UI_EMUMMC_NA_PATH,  PILL_W,   PILL_H);

		u32 fsz = 0;
		u8 *fraw = (u8 *)sd_file_read(UI_FONTS_PATH, &fsz);
		if (fraw && fsz >= 16u + UI_FONT_COUNT * 16u)
		{
			u32 magic = _read_le32(fraw + 0);
			u32 ver   = _read_le32(fraw + 4);
			u32 fcnt  = _read_le32(fraw + 8);
			u32 gcnt  = _read_le32(fraw + 12);
			if (magic == UI_FONT_MAGIC && ver == UI_FONT_VERSION &&
			    fcnt >= UI_FONT_COUNT && gcnt >= UI_FONT_GLYPHS)
			{
				bool valid = true;
				for (u32 i = 0; i < UI_FONT_COUNT; i++)
				{
					const u8 *fd = fraw + 16u + i * 16u;
					u16 lh   = _read_le16(fd + 0);
					u16 asc  = _read_le16(fd + 2);
					u32 goff = _read_le32(fd + 4);
					u32 boff = _read_le32(fd + 8);
					u32 bsz  = _read_le32(fd + 12);
					if (goff + UI_FONT_GLYPHS * sizeof(ui_font_glyph_t) > fsz ||
					    boff + bsz > fsz)
					{
						valid = false;
						break;
					}
					s_fonts[i].line_h    = lh;
					s_fonts[i].ascent    = asc;
					s_fonts[i].glyphs    = (const ui_font_glyph_t *)(fraw + goff);
					s_fonts[i].bitmaps   = fraw + boff;
					s_fonts[i].bitmap_sz = bsz;
				}
				if (valid)
				{
					s_font_blob = fraw;
					s_fonts_ok  = true;
				}
				else
				{
					free(fraw);
				}
			}
			else
			{
				free(fraw);
			}
		}
		else if (fraw)
		{
			free(fraw);
		}
	}

	s_display_active = false;
	return true;
}

ui_item_t ui_hit_test(int x, int y)
{
	for (int i = 0; i < UI_ITEM_COUNT; i++)
	{
		if (x >= s_hitboxes[i].x0 && x <= s_hitboxes[i].x1 &&
		    y >= s_hitboxes[i].y0 && y <= s_hitboxes[i].y1)
			return (ui_item_t)i;
	}
	return UI_ITEM_NONE;
}

void ui_render(const stratos_emummc_state_t *emummc,
               int batt_pct, bool charging,
               ui_item_t focused, ui_item_t pressed,
               const char *toast_msg, u32 toast_color)
{
	if (s_bg_buf)
	{
		memcpy(s_fb, s_bg_buf, UI_WIDTH * UI_HEIGHT * sizeof(u32));

		/* Overlay exact emuMMC pill artwork: ON if active, OFF if disabled or not yet created. */
		const u32 *pill = (emummc->exists && emummc->enabled) ? s_pill_on_buf : s_pill_off_buf;
		if (!pill)
			pill = s_pill_na_buf;

		if (pill)
			_blit_rect(pill, PILL_X, PILL_Y, PILL_W, PILL_H);
	}
	else
	{
		_draw_fallback_bg(emummc);
	}

	/* Live hardware battery gauge inside top-right icon */
	_draw_live_battery(batt_pct, charging);

#ifdef STRATOS_STAGE2
	{
		char bt_lbl[24];
		stratos_bt_get_hud_label(bt_lbl, sizeof(bt_lbl));
		if (bt_lbl[0])
		{
			bt_mgr_state_t bst = stratos_bt_get_state();
			u32 accent = 0xFF38EEFF;
			if (bst == BT_MGR_CONNECTED)         accent = 0xFF34FF6B;
			else if (bst == BT_MGR_INITIALIZING) accent = 0xFF38A4E8;
			else if (bst == BT_MGR_NO_DB || bst == BT_MGR_NO_HOST_ADDR) accent = 0xFFFFBE3B;
			else if (bst == BT_MGR_HW_FAILED)    accent = 0xFFFF4D58;

			_blend_rect(1042, 10, 1188, 38, 0xFF060E1A, 210u);
			_draw_rect_outline(1042, 10, 1188, 38, 1, accent, 220u);
			_fill_rect(1048, 20, 1056, 28, accent);
			_draw_text(1062, 20, 1, 0xFFEAF7FF, bt_lbl);
		}
	}
#endif

	/* Interactive focus / press highlight for artwork cards */
	if (pressed != UI_ITEM_NONE && pressed != UI_ITEM_POWEROFF)
		_draw_item_highlight(pressed, true, emummc);
	else if (focused != UI_ITEM_NONE && focused != UI_ITEM_POWEROFF)
		_draw_item_highlight(focused, false, emummc);

	/* Cyberpunk neon Power Off button centered below OFW */
	ui_draw_cyber_button(&s_hitboxes[UI_ITEM_POWEROFF], "APAGAR",
	                     s_item_accent[UI_ITEM_POWEROFF],
	                     focused == UI_ITEM_POWEROFF,
	                     pressed == UI_ITEM_POWEROFF,
	                     false);

	/* Optional status toast near bottom edge */
	if (toast_msg && toast_msg[0])
		_draw_toast(toast_msg, toast_color);

	_present();
}

void ui_show_initial(const stratos_emummc_state_t *emummc,
                     int batt_pct, bool charging)
{
	ui_render(emummc, batt_pct, charging, UI_ITEM_NONE, UI_ITEM_NONE, NULL, 0);
	if (!s_display_active)
	{
		display_init_window_a_pitch_vic();
		s_display_active = true;
	}
}

void ui_draw_backdrop(const stratos_emummc_state_t *emummc, int batt_pct, bool charging, u32 dim_alpha)
{
	if (s_bg_buf)
	{
		memcpy(s_fb, s_bg_buf, UI_WIDTH * UI_HEIGHT * sizeof(u32));
		const u32 *pill = (emummc && emummc->exists && emummc->enabled) ? s_pill_on_buf : s_pill_off_buf;
		if (pill)
			_blit_rect(pill, PILL_X, PILL_Y, PILL_W, PILL_H);
	}
	else
	{
		stratos_emummc_state_t empty;
		memset(&empty, 0, sizeof(empty));
		_draw_fallback_bg(emummc ? emummc : &empty);
	}

	if (dim_alpha > 0)
	{
		/* Keep STRATOSNX-CFW header & v2.64 badge vivid while gently dimming body behind modal */
		u32 hdr_a = dim_alpha / 4u;
		if (hdr_a > 0)
			_blend_rect(0, 0, UI_WIDTH, 96, 0xFF040812, hdr_a);
		for (int y = 96; y < 128; y++)
		{
			u32 a = hdr_a + ((dim_alpha - hdr_a) * (u32)(y - 96)) / 32u;
			_blend_rect(0, y, UI_WIDTH, y + 1, 0xFF040812, a);
		}
		_blend_rect(0, 128, UI_WIDTH, UI_HEIGHT, 0xFF040812, dim_alpha);
	}

	/* Keep top-right battery indicator bright and live over dimmed backdrop. */
	_draw_live_battery(batt_pct, charging);
}

void ui_fill_rect(int x0, int y0, int x1, int y1, u32 color)
{
	_fill_rect(x0, y0, x1, y1, color);
}

void ui_blend_rect(int x0, int y0, int x1, int y1, u32 color, u32 alpha)
{
	_blend_rect(x0, y0, x1, y1, color, alpha);
}

void ui_draw_rect_outline(int x0, int y0, int x1, int y1, int thick, u32 color, u32 alpha)
{
	_draw_rect_outline(x0, y0, x1, y1, thick, color, alpha);
}

void ui_draw_corner_brackets(const ui_rect_t *r, int len, int thick, u32 color, u32 alpha)
{
	_draw_corner_brackets(r, len, thick, color, alpha);
}

void ui_draw_text(int x, int y, int scale, u32 color, const char *str)
{
	_draw_text(x, y, scale, color, str);
}

void ui_draw_text_centered(int x0, int x1, int y, int scale, u32 color, const char *str)
{
	_draw_text_centered(x0, x1, y, scale, color, str);
}

/* =========================================================================
 * Smooth Anti-Aliased UTF-8 Font Engine (with crisp 8x8 ASCII fallback)
 * ========================================================================= */
static int _utf8_next_glyph(const char **pstr, u8 *out_ascii_fallback)
{
	const u8 *s = (const u8 *)(*pstr);
	u8 c = *s++;
	if (c == 0)
		return -1;

	if (c < 0x80u)
	{
		*pstr = (const char *)s;
		if (out_ascii_fallback) *out_ascii_fallback = c;
		if (c >= 32u && c <= 126u)
			return (int)(c - 32u);
		return 0; /* space */
	}

	/* 2-byte UTF-8 (Latin-1 Spanish accents & punctuation) */
	if ((c & 0xE0u) == 0xC0u && (s[0] & 0xC0u) == 0x80u)
	{
		u32 cp = ((u32)(c & 0x1Fu) << 6) | (u32)(s[0] & 0x3Fu);
		*pstr = (const char *)(s + 1);
		switch (cp)
		{
		case 0x00E1u: if (out_ascii_fallback) *out_ascii_fallback = 'a'; return 95;  /* á */
		case 0x00E9u: if (out_ascii_fallback) *out_ascii_fallback = 'e'; return 96;  /* é */
		case 0x00EDu: if (out_ascii_fallback) *out_ascii_fallback = 'i'; return 97;  /* í */
		case 0x00F3u: if (out_ascii_fallback) *out_ascii_fallback = 'o'; return 98;  /* ó */
		case 0x00FAu: if (out_ascii_fallback) *out_ascii_fallback = 'u'; return 99;  /* ú */
		case 0x00F1u: if (out_ascii_fallback) *out_ascii_fallback = 'n'; return 100; /* ñ */
		case 0x00FCu: if (out_ascii_fallback) *out_ascii_fallback = 'u'; return 101; /* ü */
		case 0x00C1u: if (out_ascii_fallback) *out_ascii_fallback = 'A'; return 102; /* Á */
		case 0x00C9u: if (out_ascii_fallback) *out_ascii_fallback = 'E'; return 103; /* É */
		case 0x00CDu: if (out_ascii_fallback) *out_ascii_fallback = 'I'; return 104; /* Í */
		case 0x00D3u: if (out_ascii_fallback) *out_ascii_fallback = 'O'; return 105; /* Ó */
		case 0x00DAu: if (out_ascii_fallback) *out_ascii_fallback = 'U'; return 106; /* Ú */
		case 0x00D1u: if (out_ascii_fallback) *out_ascii_fallback = 'N'; return 107; /* Ñ */
		case 0x00A1u: if (out_ascii_fallback) *out_ascii_fallback = '!'; return 108; /* ¡ */
		case 0x00BFu: if (out_ascii_fallback) *out_ascii_fallback = '?'; return 109; /* ¿ */
		default:      if (out_ascii_fallback) *out_ascii_fallback = '?'; return 31;
		}
	}

	/* 3-byte UTF-8 (bullet • U+2022) */
	if ((c & 0xF0u) == 0xE0u && (s[0] & 0xC0u) == 0x80u && (s[1] & 0xC0u) == 0x80u)
	{
		u32 cp = ((u32)(c & 0x0Fu) << 12) | ((u32)(s[0] & 0x3Fu) << 6) | (u32)(s[1] & 0x3Fu);
		*pstr = (const char *)(s + 2);
		if (cp == 0x2022u)
		{
			if (out_ascii_fallback) *out_ascii_fallback = '*';
			return 110;
		}
		if (out_ascii_fallback) *out_ascii_fallback = '-';
		return 13;
	}

	*pstr = (const char *)s;
	if (out_ascii_fallback) *out_ascii_fallback = ' ';
	return 0;
}

static int _fallback_scale_for(ui_font_id_t fid)
{
	switch (fid)
	{
	case UI_FONT_TITLE: return 3;
	case UI_FONT_SUB:   return 2;
	case UI_FONT_BODY:  return 2;
	case UI_FONT_MONO:  return 1;
	default:            return 2;
	}
}

int ui_font_line_height(ui_font_id_t font_id)
{
	if ((u32)font_id >= UI_FONT_COUNT)
		font_id = UI_FONT_BODY;
	if (s_fonts_ok)
		return (int)s_fonts[font_id].line_h;
	return _fallback_scale_for(font_id) * 8 + 4;
}

int ui_measure_font(ui_font_id_t font_id, const char *str)
{
	if (!str)
		return 0;
	if ((u32)font_id >= UI_FONT_COUNT)
		font_id = UI_FONT_BODY;

	int total = 0;
	const char *p = str;
	if (s_fonts_ok)
	{
		const ui_font_glyph_t *gt = s_fonts[font_id].glyphs;
		while (*p)
		{
			int gi = _utf8_next_glyph(&p, NULL);
			if (gi < 0)
				break;
			if (gi < (int)UI_FONT_GLYPHS)
				total += (int)gt[gi].xadv;
		}
		return total;
	}

	int sc = _fallback_scale_for(font_id);
	while (*p)
	{
		if (_utf8_next_glyph(&p, NULL) < 0)
			break;
		total += 8 * sc;
	}
	return total;
}

static void _draw_font_alpha(int x, int y, ui_font_id_t font_id, u32 color, u32 alpha_mul, const char *str)
{
	if (!str || alpha_mul == 0)
		return;
	if ((u32)font_id >= UI_FONT_COUNT)
		font_id = UI_FONT_BODY;

	int cx = x;
	const char *p = str;

	if (s_fonts_ok)
	{
		const ui_font_slot_t *f = &s_fonts[font_id];
		while (*p)
		{
			int gi = _utf8_next_glyph(&p, NULL);
			if (gi < 0)
				break;
			if (gi >= (int)UI_FONT_GLYPHS)
				continue;

			const ui_font_glyph_t *g = &f->glyphs[gi];
			if (g->w > 0 && g->h > 0 && (g->data_off + (u32)g->w * (u32)g->h) <= f->bitmap_sz)
			{
				const u8 *src = f->bitmaps + g->data_off;
				int gx0 = cx + (int)g->xoff;
				int gy0 = y + (int)g->yoff;

				for (int row = 0; row < (int)g->h; row++)
				{
					int py = gy0 + row;
					if ((u32)py >= UI_HEIGHT)
						continue;
					u32 *fb_row = &s_fb[py * UI_WIDTH];
					const u8 *srow = src + row * g->w;
					for (int col = 0; col < (int)g->w; col++)
					{
						u32 a = srow[col];
						if (!a)
							continue;
						int px = gx0 + col;
						if ((u32)px >= UI_WIDTH)
							continue;
						if (alpha_mul < 255u)
							a = (a * alpha_mul) >> 8;
						if (a >= 254u)
							fb_row[px] = color;
						else if (a > 0)
							fb_row[px] = _blend_pixel(fb_row[px], color, a);
					}
				}
			}
			cx += (int)g->xadv;
		}
		return;
	}

	/* Crisp 8x8 fallback if StratosNX/ui/ui_fonts.bin is missing */
	int sc = _fallback_scale_for(font_id);
	while (*p)
	{
		u8 ch = ' ';
		if (_utf8_next_glyph(&p, &ch) < 0)
			break;
		if (ch >= 32 && ch <= 126)
		{
			const u8 *glyph = s_font8x8[ch - 32];
			for (int row = 0; row < 8; row++)
			{
				u8 bits = glyph[row];
				if (!bits)
					continue;
				for (int col = 0; col < 8; col++)
				{
					if (bits & (1u << col))
					{
						int px = cx + col * sc;
						int py = y + row * sc;
						for (int sy = 0; sy < sc; sy++)
							for (int sx = 0; sx < sc; sx++)
								_blend_px(px + sx, py + sy, color, alpha_mul);
					}
				}
			}
		}
		cx += 8 * sc;
	}
}

void ui_draw_font(int x, int y, ui_font_id_t font_id, u32 color, const char *str)
{
	_draw_font_alpha(x, y, font_id, color, 255u, str);
}

void ui_draw_font_centered(int x0, int x1, int y, ui_font_id_t font_id, u32 color, const char *str)
{
	if (!str)
		return;
	int w = ui_measure_font(font_id, str);
	int x = x0 + ((x1 - x0) - w) / 2;
	_draw_font_alpha(x, y, font_id, color, 255u, str);
}

void ui_draw_font_right(int x_right, int y, ui_font_id_t font_id, u32 color, const char *str)
{
	if (!str)
		return;
	int w = ui_measure_font(font_id, str);
	_draw_font_alpha(x_right - w, y, font_id, color, 255u, str);
}

void ui_draw_font_glow_centered(int x0, int x1, int y, ui_font_id_t font_id,
                                u32 text_col, u32 glow_col, const char *str)
{
	if (!str)
		return;
	int w = ui_measure_font(font_id, str);
	int x = x0 + ((x1 - x0) - w) / 2;

	/* Soft outer neon bloom */
	static const s8 outer_off[][2] = {
		{-3, 0}, {3, 0}, {0, -3}, {0, 3},
		{-2,-2}, {2,-2}, {-2, 2}, {2, 2}
	};
	for (u32 i = 0; i < ARRAY_SIZE(outer_off); i++)
		_draw_font_alpha(x + outer_off[i][0], y + outer_off[i][1], font_id, glow_col, 40u, str);

	/* Tight bright inner halo */
	static const s8 inner_off[][2] = {
		{-1, 0}, {1, 0}, {0, -1}, {0, 1},
		{-1,-1}, {1,-1}, {-1, 1}, {1, 1}
	};
	for (u32 i = 0; i < ARRAY_SIZE(inner_off); i++)
		_draw_font_alpha(x + inner_off[i][0], y + inner_off[i][1], font_id, glow_col, 86u, str);

	/* Crisp luminous core */
	_draw_font_alpha(x, y, font_id, text_col, 255u, str);
}

/* =========================================================================
 * Chamfered Neon HUD Primitives (Matching StratosNX Reference Artwork)
 * ========================================================================= */
void ui_blend_chamfer_rect(int x0, int y0, int x1, int y1, int chamfer, u32 color, u32 alpha)
{
	if (x1 <= x0 || y1 <= y0 || alpha == 0)
		return;
	int max_c = ((x1 - x0) < (y1 - y0) ? (x1 - x0) : (y1 - y0)) / 2;
	if (chamfer < 0)     chamfer = 0;
	if (chamfer > max_c) chamfer = max_c;

	for (int y = y0; y < y1; y++)
	{
		if ((u32)y >= UI_HEIGHT)
			continue;
		int dt = y - y0;
		int db = (y1 - 1) - y;
		int cut = 0;
		if (dt < chamfer)      cut = chamfer - dt;
		else if (db < chamfer) cut = chamfer - db;

		int lx = x0 + cut;
		int rx = x1 - cut;
		if (lx < 0) lx = 0;
		if (rx > UI_WIDTH) rx = UI_WIDTH;

		u32 *row = &s_fb[y * UI_WIDTH];
		if (alpha >= 255u)
		{
			for (int x = lx; x < rx; x++)
				row[x] = color;
		}
		else
		{
			for (int x = lx; x < rx; x++)
				row[x] = _blend_pixel(row[x], color, alpha);
		}
	}
}

void ui_draw_chamfer_outline(int x0, int y0, int x1, int y1, int chamfer, u32 color, u32 alpha)
{
	if (x1 <= x0 || y1 <= y0 || alpha == 0)
		return;
	int max_c = ((x1 - x0) < (y1 - y0) ? (x1 - x0) : (y1 - y0)) / 2;
	if (chamfer < 0)     chamfer = 0;
	if (chamfer > max_c) chamfer = max_c;

	int rx = x1 - 1;
	int by = y1 - 1;

	/* Top & bottom horizontal edges */
	for (int x = x0 + chamfer; x <= rx - chamfer; x++)
	{
		_blend_px(x, y0, color, alpha);
		_blend_px(x, by, color, alpha);
	}
	/* Left & right vertical edges */
	for (int y = y0 + chamfer; y <= by - chamfer; y++)
	{
		_blend_px(x0, y, color, alpha);
		_blend_px(rx, y, color, alpha);
	}
	/* Four 45-degree chamfer bevels with soft anti-aliased shoulder */
	u32 aa = (alpha * 110u) >> 8;
	for (int i = 1; i < chamfer; i++)
	{
		/* Top-left */
		_blend_px(x0 + chamfer - i, y0 + i,     color, alpha);
		_blend_px(x0 + chamfer - i, y0 + i - 1, color, aa);
		/* Top-right */
		_blend_px(rx - chamfer + i, y0 + i,     color, alpha);
		_blend_px(rx - chamfer + i, y0 + i - 1, color, aa);
		/* Bottom-left */
		_blend_px(x0 + chamfer - i, by - i,     color, alpha);
		_blend_px(x0 + chamfer - i, by - i + 1, color, aa);
		/* Bottom-right */
		_blend_px(rx - chamfer + i, by - i,     color, alpha);
		_blend_px(rx - chamfer + i, by - i + 1, color, aa);
	}
}

/* Luminous glowing chamfered corner brackets matching the reference modal frame */
static void _draw_chamfer_corner_accents(int x0, int y0, int x1, int y1,
                                         int chamfer, int arm, u32 color, u32 alpha)
{
	int rx = x1 - 1;
	int by = y1 - 1;

	for (int i = 0; i <= arm; i++)
	{
		/* Top-left & top-right horizontal arms */
		_blend_px(x0 + chamfer + i, y0, color, alpha);
		_blend_px(rx - chamfer - i, y0, color, alpha);
		/* Bottom-left & bottom-right horizontal arms */
		_blend_px(x0 + chamfer + i, by, color, alpha);
		_blend_px(rx - chamfer - i, by, color, alpha);
		/* Vertical arms */
		_blend_px(x0, y0 + chamfer + i, color, alpha);
		_blend_px(rx, y0 + chamfer + i, color, alpha);
		_blend_px(x0, by - chamfer - i, color, alpha);
		_blend_px(rx, by - chamfer - i, color, alpha);
	}
	for (int i = 0; i <= chamfer; i++)
	{
		_blend_px(x0 + chamfer - i, y0 + i, color, alpha);
		_blend_px(rx - chamfer + i, y0 + i, color, alpha);
		_blend_px(x0 + chamfer - i, by - i, color, alpha);
		_blend_px(rx - chamfer + i, by - i, color, alpha);
	}
}

void ui_draw_cyber_modal(int x0, int y0, int x1, int y1, int chamfer, u32 accent_col)
{
	/* 1. Translucent dark glass interior so background softly ghosts through */
	ui_blend_chamfer_rect(x0 + 1, y0 + 1, x1 - 1, y1 - 1, chamfer, 0xFF0A1420, 214u);

	/* Subtle upper ambient neon wash behind header */
	int wash_h = 68;
	if (y0 + wash_h < y1 - chamfer)
	{
		for (int dy = 0; dy < wash_h; dy++)
		{
			u32 wa = (u32)(((wash_h - dy) * 26) / wash_h);
			int cut = (dy < chamfer) ? (chamfer - dy) : 0;
			int lx = x0 + 2 + cut;
			int rx = x1 - 2 - cut;
			if (lx < rx && (u32)(y0 + 1 + dy) < UI_HEIGHT)
			{
				u32 *row = &s_fb[(y0 + 1 + dy) * UI_WIDTH];
				for (int x = lx; x < rx; x++)
					row[x] = _blend_pixel(row[x], accent_col, wa);
			}
		}
	}

	/* 2. Soft multi-ring outer neon bloom */
	static const u8 glow_a[6] = { 132, 90, 56, 32, 18, 9 };
	for (int d = 1; d <= 6; d++)
		ui_draw_chamfer_outline(x0 - d, y0 - d, x1 + d, y1 + d, chamfer + d, accent_col, glow_a[d - 1]);

	/* 3. Crisp bright main frame (2px) */
	u32 bright_col = _blend_pixel(accent_col, 0xFFFFFFFF, 105u);
	ui_draw_chamfer_outline(x0,     y0,     x1,     y1,     chamfer,     accent_col, 248u);
	ui_draw_chamfer_outline(x0 + 1, y0 + 1, x1 - 1, y1 - 1, chamfer - 1, bright_col, 210u);

	/* 4. Secondary thin recessed tech frame line inside modal */
	if (chamfer >= 8)
		ui_draw_chamfer_outline(x0 + 8, y0 + 8, x1 - 8, y1 - 8, chamfer - 4, accent_col, 62u);

	/* 5. Thick luminous chamfered corner accents (signature look of reference modal) */
	int arm = 40;
	u32 hot_col = _blend_pixel(accent_col, 0xFFFFFFFF, 175u);
	_draw_chamfer_corner_accents(x0 - 2, y0 - 2, x1 + 2, y1 + 2, chamfer + 2, arm + 2, accent_col, 95u);
	_draw_chamfer_corner_accents(x0 - 1, y0 - 1, x1 + 1, y1 + 1, chamfer + 1, arm + 1, bright_col, 225u);
	_draw_chamfer_corner_accents(x0,     y0,     x1,     y1,     chamfer,     arm,     hot_col,    255u);
	_draw_chamfer_corner_accents(x0 + 1, y0 + 1, x1 - 1, y1 - 1, chamfer - 1, arm - 1, bright_col, 210u);

	/* 6. Subtle top & bottom center tech notch highlight */
	int cx = (x0 + x1) / 2;
	int nw = 64;
	_blend_rect(cx - nw, y0 - 1, cx + nw, y0 + 2, bright_col, 175u);
	_blend_rect(cx - nw, y1 - 2, cx + nw, y1 + 1, bright_col, 175u);
}

void ui_draw_cyber_box(int x0, int y0, int x1, int y1, int chamfer,
                       u32 fill_col, u32 fill_alpha, u32 border_col, u32 border_alpha)
{
	ui_blend_chamfer_rect(x0, y0, x1, y1, chamfer, fill_col, fill_alpha);
	/* Subtle inner top shadow for recessed terminal depth */
	_blend_rect(x0 + chamfer, y0 + 1, x1 - chamfer, y0 + 3, 0xFF02060B, 115u);
	ui_draw_chamfer_outline(x0, y0, x1, y1, chamfer, border_col, border_alpha);
}

void ui_draw_cyber_button(const ui_rect_t *r, const char *label, u32 accent_col,
                          bool focused, bool pressed, bool disabled)
{
	int h = r->y1 - r->y0;
	int chamfer = (h >= 50) ? 10 : 8;
	u32 fill_col = disabled ? 0xFF0C121B : 0xFF0A1624;
	u32 brd_col  = disabled ? 0xFF284058 : accent_col;
	u32 txt_col  = disabled ? 0xFF5A7088 : 0xFFF0FAFF;

	ui_blend_chamfer_rect(r->x0, r->y0, r->x1, r->y1, chamfer, fill_col, 232u);

	if (!disabled && (focused || pressed))
	{
		ui_blend_chamfer_rect(r->x0 + 2, r->y0 + 2, r->x1 - 2, r->y1 - 2, chamfer - 1,
		                      accent_col, pressed ? 92u : 42u);
		ui_draw_chamfer_outline(r->x0 - 2, r->y0 - 2, r->x1 + 2, r->y1 + 2, chamfer + 2, accent_col, 68u);
		ui_draw_chamfer_outline(r->x0 - 1, r->y0 - 1, r->x1 + 1, r->y1 + 1, chamfer + 1, accent_col, 130u);
	}

	ui_draw_chamfer_outline(r->x0, r->y0, r->x1, r->y1, chamfer, brd_col,
	                        disabled ? 110u : (focused || pressed ? 255u : 185u));

	if (!disabled && (focused || pressed))
	{
		u32 hot = _blend_pixel(accent_col, 0xFFFFFFFF, 165u);
		_draw_chamfer_corner_accents(r->x0, r->y0, r->x1, r->y1, chamfer, 14, hot, 240u);
	}

	ui_font_id_t fid = (h >= 46) ? UI_FONT_SUB : UI_FONT_BODY;
	int lh = ui_font_line_height(fid);
	int ty = r->y0 + (h - lh) / 2;
	if (!disabled && (focused || pressed))
	{
		int tw = ui_measure_font(fid, label);
		int tx = r->x0 + ((r->x1 - r->x0) - tw) / 2;
		/* Subtle tight 1px neon edge keeps button labels razor-sharp */
		_draw_font_alpha(tx - 1, ty,     fid, accent_col, 72u, label);
		_draw_font_alpha(tx + 1, ty,     fid, accent_col, 72u, label);
		_draw_font_alpha(tx,     ty - 1, fid, accent_col, 72u, label);
		_draw_font_alpha(tx,     ty + 1, fid, accent_col, 72u, label);
		_draw_font_alpha(tx,     ty,     fid, 0xFFFFFFFF, 255u, label);
	}
	else
	{
		ui_draw_font_centered(r->x0, r->x1, ty, fid, txt_col, label);
	}
}

void ui_draw_neon_progress_bar(int x0, int y0, int x1, int y1, u32 pct,
                               u32 col_left, u32 col_right)
{
	if (pct > 100u)
		pct = 100u;

	int chamfer = 5;
	/* Dark recessed outer track */
	ui_blend_chamfer_rect(x0, y0, x1, y1, chamfer, 0xFF102032, 232u);
	_blend_rect(x0 + chamfer, y0 + 1, x1 - chamfer, y0 + 3, 0xFF050B12, 120u);

	int ix0 = x0 + 4;
	int iy0 = y0 + 4;
	int ix1 = x1 - 4;
	int iy1 = y1 - 4;
	int inner_w = ix1 - ix0;
	int inner_h = iy1 - iy0;
	if (inner_w <= 0 || inner_h <= 0)
		return;

	int fill_w = (int)(((u32)inner_w * pct) / 100u);

	/* Subtle neon glow around track border */
	ui_draw_chamfer_outline(x0 - 1, y0 - 1, x1 + 1, y1 + 1, chamfer + 1, col_left, 44u);
	ui_draw_chamfer_outline(x0,     y0,     x1,     y1,     chamfer,     0xFF3E6C86, 230u);

	if (fill_w > 0)
	{
		/* Soft glow along filled span */
		int glow_x1 = ix0 + fill_w + 3;
		if (glow_x1 > x1 - 1) glow_x1 = x1 - 1;
		_blend_rect(ix0, iy0 - 1, glow_x1, iy1 + 1, _blend_pixel(col_left, col_right, 128u), 32u);

		/* Gradient span makes left=cyan -> tip=mint even at mid-progress (matching reference 62%) */
		int grad_span = (fill_w > (inner_w / 2)) ? fill_w : (inner_w / 2);
		if (grad_span < 1) grad_span = 1;

		const int period = 13;
		const int lit_w  = 9;

		for (int y = iy0; y < iy1; y++)
		{
			if ((u32)y >= UI_HEIGHT)
				continue;
			int rel_y = y - iy0;
			int slant = ((inner_h - 1 - rel_y) * 2) / 3; /* Forward diagonal '/' lean */
			u32 *row = &s_fb[y * UI_WIDTH];

			/* Subtle top specular sheen & bottom depth */
			bool top_sheen = (rel_y * 3 < inner_h);
			bool bot_shade = (rel_y * 5 >= inner_h * 4);

			for (int dx = 0; dx < fill_w; dx++)
			{
				int x = ix0 + dx;
				if ((u32)x >= UI_WIDTH)
					continue;

				int phase = (dx - slant + 1024) % period;
				if (phase < lit_w)
				{
					int t = (dx * 255) / grad_span;
					if (t > 255) t = 255;
					u32 c = _blend_pixel(col_left, col_right, (u32)t);
					if (top_sheen)
						c = _blend_pixel(c, 0xFFFFFFFF, 44u);
					else if (bot_shade)
						c = _blend_pixel(c, 0xFF061620, 48u);

					/* Smooth diagonal anti-aliased stripe edge */
					if (phase == 0 || phase == lit_w - 1)
						row[x] = _blend_pixel(row[x], c, 210u);
					else
						row[x] = c;
				}
			}
		}

		/* Bright cyan-mint border highlight along top & bottom of filled portion */
		int hl_x1 = ix0 + fill_w;
		if (hl_x1 > x1 - chamfer) hl_x1 = x1 - chamfer;
		for (int x = x0 + chamfer; x < hl_x1; x++)
		{
			int t = ((x - ix0) * 255) / grad_span;
			if (t < 0) t = 0;
			if (t > 255) t = 255;
			u32 bc = _blend_pixel(col_left, col_right, (u32)t);
			_blend_px(x, y0,     bc, 165u);
			_blend_px(x, y1 - 1, bc, 165u);
		}
	}
}

void ui_present(void)
{
	_present();
}
