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

/* Exact UI asset paths on microSD */
#define UI_BG_PATH         "StratosNX/ui/bg.bmp"
#define UI_EMUMMC_ON_PATH  "StratosNX/ui/emummc_on.bmp"
#define UI_EMUMMC_OFF_PATH "StratosNX/ui/emummc_off.bmp"
#define UI_EMUMMC_NA_PATH  "StratosNX/ui/emummc_na.bmp"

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
};

/* Neon accent colors per item (0xFFRRGGBB) */
static const u32 s_item_accent[UI_ITEM_COUNT] = {
	[UI_ITEM_ATMOSPHERE] = 0xFF38EEFF,
	[UI_ITEM_OFW]        = 0xFFFF3B30,
	[UI_ITEM_HEKATE]     = 0xFFE040FB,
	[UI_ITEM_EMUMMC]     = 0xFF34FF6B,
};

/* Cached DRAM buffers (X8R8G8B8, top-down) */
static u32 *s_bg_buf         = NULL;
static u32 *s_pill_on_buf    = NULL;
static u32 *s_pill_off_buf   = NULL;
static u32 *s_pill_na_buf    = NULL;
static bool s_display_active = false;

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

	/* Interactive focus / press highlight */
	if (pressed != UI_ITEM_NONE)
		_draw_item_highlight(pressed, true, emummc);
	else if (focused != UI_ITEM_NONE)
		_draw_item_highlight(focused, false, emummc);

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
		_blend_rect(0, 0, UI_WIDTH, UI_HEIGHT, 0xFF040812, dim_alpha);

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

void ui_present(void)
{
	_present();
}
