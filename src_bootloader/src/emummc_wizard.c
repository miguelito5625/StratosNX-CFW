/*
 * StratosNX-CFW Bootloader - Interactive Touch + Button emuMMC Creation Wizard
 * Redesigned cyberpunk HUD UI matching StratosNX-CFW reference design.
 */
#include <string.h>

#include <input/touch.h>
#include <mem/heap.h>
#include <power/bq24193.h>
#include <power/max17050.h>
#include <soc/timer.h>
#include <utils/btn.h>
#include <utils/sprintf.h>

#include "emummc_cfg.h"
#include "emummc_create.h"
#include "emummc_wizard.h"
#include "ui.h"
#ifdef STRATOS_STAGE2
#include "boot_input.h"
#include "bt/bt_manager.h"
#endif

/* Cyberpunk neon palette matching StratosNX-CFW Boot Menu & reference artwork */
#define COL_BG_INSET    0xFF07111C
#define COL_BG_ROW      0xFF0B1928
#define COL_BG_ROW_DIM  0xFF09121C
#define COL_CYAN        0xFF3CE8FF
#define COL_CYAN_BAR    0xFF20B4FF
#define COL_MINT        0xFF48FF9B
#define COL_MAGENTA     0xFFE040FB
#define COL_GREEN       0xFF38FF7C
#define COL_AMBER       0xFFFFBE3B
#define COL_RED         0xFFFF4D58
#define COL_TEXT_GLOW   0xFFE8FBFF
#define COL_TEXT_HI     0xFFECF7FF
#define COL_TEXT_MID    0xFFA4BDD2
#define COL_TEXT_DIM    0xFF7893AA
#define COL_LOG_TEXT    0xFFC2D7E8
#define COL_LOG_OK_TXT  0xFFCCE8DB
#define COL_BORDER_BOX  0xFF305C7A
#define COL_BORDER_DIM  0xFF223C54

/* Log tag categories for inset console box */
typedef enum _log_kind_t
{
	LOG_HDR = 0, /* ">>> ..." */
	LOG_INFO,    /* "[INFO] ..." */
	LOG_OK,      /* "[OK] ..." */
	LOG_WARN,    /* "[WARN] ..." */
	LOG_ERR      /* "[ERR] ..." */
} log_kind_t;

typedef struct _wiz_log_line_t
{
	log_kind_t kind;
	char       text[78];
} wiz_log_line_t;

#define WIZ_LOG_MAX      28
#define WIZ_LOG_VISIBLE  12

static void _read_batt(int *out_pct, bool *out_chg)
{
	int soc_raw = 0;
	int chg_status = 0;
	max17050_get_property(MAX17050_RepSOC, &soc_raw);
	bq24193_get_property(BQ24193_ChargeStatus, &chg_status);

	int pct = soc_raw >> 8;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	*out_pct = pct;
	*out_chg = (chg_status == 1 || chg_status == 2);
}

static void _format_gb_from_sct(u32 sectors, char *out)
{
	u32 tenths = (u32)((((u64)sectors * 10ull) + 0x100000ull) / 0x200000ull);
	s_printf(out, "%d.%d GB", (int)(tenths / 10u), (int)(tenths % 10u));
}

static void _format_gb_from_mb(u32 mb, char *out)
{
	u32 tenths = (mb * 10u + 512u) / 1024u;
	s_printf(out, "%d.%d GB", (int)(tenths / 10u), (int)(tenths % 10u));
}

static bool _pt_in_rect(int x, int y, const ui_rect_t *r)
{
	return (x >= r->x0 && x <= r->x1 && y >= r->y0 && y <= r->y1);
}

/* Draw a single color-coded terminal line inside an inset console box */
static void _draw_console_line(int x, int y, log_kind_t kind, const char *text)
{
	if (kind == LOG_HDR)
	{
		ui_draw_font(x, y, UI_FONT_MONO, COL_TEXT_GLOW, text);
		return;
	}

	const char *tag = "[INFO]";
	u32 tag_col = COL_CYAN;
	u32 txt_col = COL_LOG_TEXT;

	switch (kind)
	{
	case LOG_OK:
		tag = "[OK]";
		tag_col = COL_MINT;
		txt_col = COL_LOG_OK_TXT;
		break;
	case LOG_WARN:
		tag = "[WARN]";
		tag_col = COL_AMBER;
		txt_col = 0xFFEEDBB8;
		break;
	case LOG_ERR:
		tag = "[ERR]";
		tag_col = COL_RED;
		txt_col = 0xFFF6C6C8;
		break;
	default:
		break;
	}

	ui_draw_font(x, y, UI_FONT_MONO, tag_col, tag);
	int tag_w = ui_measure_font(UI_FONT_MONO, tag);
	ui_draw_font(x + tag_w + 6, y, UI_FONT_MONO, txt_col, text);
}

/* Wait briefly until touch & buttons are released so prior presses do not bleed across screens. */
static void _drain_inputs(bool touch_ok)
{
	touch_event_t tev;
	u32 t0 = get_tmr_ms();
	while (get_tmr_ms() - t0 < 250u)
	{
		bool busy = (btn_read() != 0);
		if (touch_ok && touch_poll(&tev) == 0 && tev.touch)
			busy = true;
#ifdef STRATOS_STAGE2
		if (stratos_bt_poll() != 0)
			busy = true;
#endif
		if (!busy)
			break;
		msleep(16);
	}
}

typedef void (*wizard_render_fn_t)(int focused, int pressed, int batt_pct, bool charging, void *ctx);

/* Generic touch + VOL+/VOL-/POWER modal selector. Returns chosen item index [0..count-1]. */
static int _run_modal_loop(const ui_rect_t *rects, const bool *enabled, int count,
                           int initial_focus, bool touch_ok,
                           int *batt_pct, bool *charging,
                           wizard_render_fn_t render_fn, void *ctx)
{
	_drain_inputs(touch_ok);

	int focused = initial_focus;
	if (focused < 0 || focused >= count || !enabled[focused])
	{
		focused = -1;
		for (int i = 0; i < count; i++)
		{
			if (enabled[i])
			{
				focused = i;
				break;
			}
		}
	}

	int  pressed       = -1;
	bool touch_active  = false;
	u8   prev_btn      = btn_read();
	bool pwr_holding   = false;
	u32  pwr_t0        = 0;
	u32  last_batt_ms  = get_tmr_ms();
	u32  last_input_ms = get_tmr_ms();
	bool first_tick    = true;
	touch_event_t tev;
	memset(&tev, 0, sizeof(tev));
#ifdef STRATOS_STAGE2
	boot_input_state_t bt_in;
	boot_input_reset(&bt_in, stratos_bt_poll(), get_tmr_ms());
#endif

	render_fn(focused, pressed, *batt_pct, *charging, ctx);

	while (true)
	{
		u32  now           = get_tmr_ms();
		bool dirty         = false;
		bool do_input_tick = first_tick || ((now - last_input_ms) >= 16u);
		if (do_input_tick)
		{
			last_input_ms = now;
			first_tick    = false;
		}

#ifdef STRATOS_STAGE2
		{
			uint32_t bt_mask = stratos_bt_poll();
			if (stratos_bt_consume_status_changed())
				dirty = true;
			if (!stratos_bt_is_initializing())
			{
				boot_input_events_t btev;
				boot_input_update(&bt_in, bt_mask, now, &btev);
				if (btev.nav_pulse && count > 0)
				{
					int nf = boot_nav_move_modal(focused, enabled, count, btev.nav_pulse);
					if (nf != focused)
					{
						focused = nf;
						dirty = true;
					}
				}
				if (btev.confirm_pressed && focused >= 0 && enabled[focused])
					return focused;
				if (btev.back_pressed && count > 0)
				{
					/* Last enabled control in every wizard screen is Cancel / Back / OK */
					for (int i = count - 1; i >= 0; i--)
					{
						if (enabled[i])
							return i;
					}
				}
			}
		}
#endif

		if (do_input_tick && touch_ok && touch_poll(&tev) == 0)
		{
			if (tev.touch)
			{
				int hit = -1;
				for (int i = 0; i < count; i++)
				{
					if (enabled[i] && _pt_in_rect((int)tev.x, (int)tev.y, &rects[i]))
					{
						hit = i;
						break;
					}
				}

				if (!touch_active)
				{
					touch_active = true;
					pressed = hit;
					if (hit >= 0)
					{
						focused = hit;
						dirty = true;
					}
				}
				else if (pressed >= 0 && hit != pressed)
				{
					pressed = -1;
					dirty = true;
				}
			}
			else if (touch_active)
			{
				int chosen = pressed;
				touch_active = false;
				pressed = -1;
				if (chosen >= 0 && enabled[chosen])
					return chosen;
				dirty = true;
			}
		}

		if (do_input_tick)
		{
			u8 cur_btn = btn_read();
			u8 pe = cur_btn & ~prev_btn;
			u8 re = ~cur_btn & prev_btn;
			prev_btn = cur_btn;

			if ((pe & BTN_VOL_UP) && count > 0)
			{
				for (int step = 1; step <= count; step++)
				{
					int cand = (focused < 0) ? (count - step) : ((focused + count - step) % count);
					if (enabled[cand])
					{
						focused = cand;
						dirty = true;
						break;
					}
				}
			}
			else if ((pe & BTN_VOL_DOWN) && count > 0)
			{
				for (int step = 1; step <= count; step++)
				{
					int cand = (focused < 0) ? (step - 1) : ((focused + step) % count);
					if (enabled[cand])
					{
						focused = cand;
						dirty = true;
						break;
					}
				}
			}

			if (pe & BTN_POWER)
			{
				pwr_holding = true;
				pwr_t0 = now;
			}
			if (re & BTN_POWER)
			{
				if (pwr_holding && (now - pwr_t0 < 1500u) && focused >= 0 && enabled[focused])
					return focused;
				pwr_holding = false;
			}
		}

		if (now - last_batt_ms >= 3000u)
		{
			int np = *batt_pct;
			bool nc = *charging;
			_read_batt(&np, &nc);
			last_batt_ms = now;
			if (np != *batt_pct || nc != *charging)
			{
				*batt_pct = np;
				*charging = nc;
				dirty = true;
			}
		}

		if (dirty)
			render_fn(focused, pressed, *batt_pct, *charging, ctx);

#ifdef STRATOS_STAGE2
		if (stratos_bt_is_initializing())
			usleep(200);
		else
			msleep(16);
#else
		msleep(16);
#endif
	}
}

/* =========================================================================
 * Screen 1: "emuMMC no detectada - Deseas crearla?"
 * ========================================================================= */
typedef struct _confirm_create_ctx_t
{
	const stratos_emummc_state_t *emummc;
	ui_rect_t btns[2];
} confirm_create_ctx_t;

static void _render_confirm_create(int focused, int pressed, int batt_pct, bool charging, void *vctx)
{
	confirm_create_ctx_t *c = (confirm_create_ctx_t *)vctx;

	ui_draw_backdrop(c->emummc, batt_pct, charging, 132u);
	ui_draw_cyber_modal(260, 136, 1020, 624, 24, COL_CYAN);

	/* Header + bracketed status subtitle */
	ui_draw_font_glow_centered(260, 1020, 160, UI_FONT_TITLE, COL_TEXT_GLOW, COL_CYAN, "CREAR emuMMC");
	ui_draw_font_centered(260, 1020, 196, UI_FONT_BODY, COL_AMBER, "[ emuMMC NO DETECTADA ]");

	/* Lead message */
	ui_draw_font_centered(290, 990, 232, UI_FONT_SUB, COL_TEXT_HI,
	                      "No se encontró una emuMMC configurada en la microSD.");
	ui_draw_font_centered(290, 990, 258, UI_FONT_BODY, COL_TEXT_MID,
	                      "¿Deseas crear una emuMMC RAW ahora y dejarla habilitada automáticamente?");

	/* Dark inset requirement terminal box */
	ui_draw_cyber_box(304, 294, 976, 462, 8, COL_BG_INSET, 234u, COL_BORDER_BOX, 225u);
	ui_blend_rect(306, 304, 310, 452, COL_AMBER, 215u);

	int lx = 324;
	int ly = 312;
	_draw_console_line(lx, ly, LOG_HDR,  ">>> REQUISITOS PREVIOS ANTES DE COMENZAR");
	ly += 28;
	_draw_console_line(lx, ly, LOG_INFO, "Necesitas una partición SIN FORMATO o espacio SIN ASIGNAR");
	ly += 22;
	_draw_console_line(lx, ly, LOG_INFO, "de al menos 10 GB (distinta a la partición de StratosNX).");
	ly += 28;
	_draw_console_line(lx, ly, LOG_OK,   "Formato RAW 100% compatible con Hekate (FULL o Redim.).");
	ly += 28;
	if (batt_pct < 15 && !charging)
	{
		_draw_console_line(lx, ly, LOG_ERR, "Batería baja (<15%). Conecta el cargador antes de iniciar.");
	}
	else
	{
		_draw_console_line(lx, ly, LOG_OK,  "Tu sysMMC interna y los archivos de StratosNX NO se borran.");
	}

	ui_draw_cyber_button(&c->btns[0], "CREAR emuMMC", COL_MINT, focused == 0, pressed == 0, false);
	ui_draw_cyber_button(&c->btns[1], "CANCELAR",     COL_RED,  focused == 1, pressed == 1, false);

	ui_draw_font_centered(260, 1020, 586, UI_FONT_BODY, COL_TEXT_DIM,
	                      "Táctil o VOL+ / VOL- para mover   •   POWER para aceptar");
	ui_present();
}

static bool _screen_confirm_create(const stratos_emummc_state_t *emummc,
                                   bool touch_ok, int *batt_pct, bool *charging)
{
	confirm_create_ctx_t ctx;
	ctx.emummc  = emummc;
	ctx.btns[0] = (ui_rect_t){ 324, 502, 622, 562 };
	ctx.btns[1] = (ui_rect_t){ 658, 502, 956, 562 };

	static const bool en[2] = { true, true };
	int sel = _run_modal_loop(ctx.btns, en, 2, 0, touch_ok, batt_pct, charging,
	                          _render_confirm_create, &ctx);
	return (sel == 0);
}

/* =========================================================================
 * Screen 2: Partition Scanner & Selector
 * ========================================================================= */
#define SEL_MAX_CONTROLS (EMUMMC_MAX_CANDIDATES + 2)

typedef struct _select_part_ctx_t
{
	const stratos_emummc_state_t *emummc;
	const emummc_scan_result_t   *scan;
	ui_rect_t                     rects[SEL_MAX_CONTROLS];
	int                           idx_rescan;
	int                           idx_back;
} select_part_ctx_t;

static void _render_select_partition(int focused, int pressed, int batt_pct, bool charging, void *vctx)
{
	select_part_ctx_t *c = (select_part_ctx_t *)vctx;
	const emummc_scan_result_t *scan = c->scan;

	ui_draw_backdrop(c->emummc, batt_pct, charging, 138u);
	ui_draw_cyber_modal(124, 104, 1156, 658, 24, COL_CYAN);

	/* Glowing header + telemetry subtitle */
	ui_draw_font_glow_centered(124, 1156, 124, UI_FONT_TITLE, COL_TEXT_GLOW, COL_CYAN,
	                           "SELECCIONAR PARTICIÓN");

	char sub[112];
	char emmc_gb[20], sd_gb[20];
	_format_gb_from_sct(scan->emmc_total_sct, emmc_gb);
	_format_gb_from_sct(scan->sd_total_sct, sd_gb);
	s_printf(sub, "[ eMMC: %s  |  microSD: %s  |  MÍNIMO REQUERIDO: 10 GB ]", emmc_gb, sd_gb);
	ui_draw_font_centered(124, 1156, 160, UI_FONT_BODY, COL_TEXT_MID, sub);

	if (scan->is_pure_gpt)
	{
		ui_draw_cyber_box(164, 210, 1116, 448, 8, COL_BG_INSET, 236u, COL_RED, 220u);
		ui_blend_rect(166, 220, 170, 438, COL_RED, 220u);

		ui_draw_font_glow_centered(164, 1116, 238, UI_FONT_SUB, 0xFFFFD0D4, COL_RED,
		                           "TABLA DE PARTICIONES GPT PURA DETECTADA");
		_draw_console_line(208, 290, LOG_ERR,  "La microSD utiliza tabla GPT pura (sin particiones MBR).");
		_draw_console_line(208, 322, LOG_INFO, "Para crear una emuMMC RAW compatible con Hekate:");
		_draw_console_line(208, 352, LOG_INFO, "1) Convierte la tabla de particiones de la microSD a MBR.");
		_draw_console_line(208, 382, LOG_INFO, "2) Deja al menos 10 GB Sin asignar o Sin formato (RAW).");
	}
	else
	{
		/* Column labels */
		ui_draw_font(184, 186, UI_FONT_MONO, COL_TEXT_DIM, "PARTICIÓN");
		ui_draw_font(334, 186, UI_FONT_MONO, COL_TEXT_DIM, "TAMAÑO");
		ui_draw_font(472, 186, UI_FONT_MONO, COL_TEXT_DIM, "ORIGEN");
		ui_draw_font(626, 186, UI_FONT_MONO, COL_TEXT_DIM, "ESTADO / COMPATIBILIDAD");

		for (u32 i = 0; i < scan->count; i++)
		{
			const emummc_part_candidate_t *item = &scan->items[i];
			const ui_rect_t *r = &c->rects[i];
			bool is_foc = (focused == (int)i);
			bool is_prs = (pressed == (int)i);

			u32 accent = COL_BORDER_DIM;
			u32 st_col = COL_TEXT_DIM;
			if (item->kind == EMUMMC_CAND_VALID_FULL)
			{
				accent = COL_MINT;
				st_col = COL_MINT;
			}
			else if (item->kind == EMUMMC_CAND_VALID_RESIZED)
			{
				accent = COL_AMBER;
				st_col = COL_AMBER;
			}
			else if (item->kind == EMUMMC_CAND_PROTECTED)
			{
				accent = 0xFF356480;
				st_col = COL_CYAN;
			}
			else if (item->kind == EMUMMC_CAND_FORMATTED || item->kind == EMUMMC_CAND_TOO_SMALL)
			{
				accent = 0xFF70323C;
				st_col = COL_RED;
			}

			ui_blend_chamfer_rect(r->x0, r->y0, r->x1, r->y1, 7,
			                      item->selectable ? COL_BG_ROW : COL_BG_ROW_DIM, 232u);

			/* Left status accent indicator strip */
			ui_blend_rect(r->x0 + 2, r->y0 + 7, r->x0 + 6, r->y1 - 7, accent,
			              item->selectable ? 245u : 155u);

			if (item->selectable && (is_foc || is_prs))
			{
				ui_blend_chamfer_rect(r->x0 + 2, r->y0 + 2, r->x1 - 2, r->y1 - 2, 6,
				                      accent, is_prs ? 78u : 36u);
				ui_draw_chamfer_outline(r->x0 - 2, r->y0 - 2, r->x1 + 2, r->y1 + 2, 9, accent, 80u);
				ui_draw_chamfer_outline(r->x0 - 1, r->y0 - 1, r->x1 + 1, r->y1 + 1, 8, accent, 155u);
			}

			ui_draw_chamfer_outline(r->x0, r->y0, r->x1, r->y1, 7, accent,
			                        item->selectable ? (is_foc ? 255u : 195u) : 115u);

			int ty_sub  = r->y0 + (r->y1 - r->y0 - ui_font_line_height(UI_FONT_SUB)) / 2;
			int ty_body = r->y0 + (r->y1 - r->y0 - ui_font_line_height(UI_FONT_BODY)) / 2;
			int ty_mono = r->y0 + (r->y1 - r->y0 - ui_font_line_height(UI_FONT_MONO)) / 2 + 2;

			/* Column 1: Partition title */
			ui_draw_font(r->x0 + 20, ty_sub, UI_FONT_SUB,
			             item->selectable ? COL_TEXT_HI : COL_TEXT_DIM, item->title);

			/* Column 2: Size in GB */
			char sz_str[20];
			_format_gb_from_sct(item->size_sct, sz_str);
			ui_draw_font(r->x0 + 170, ty_sub, UI_FONT_SUB,
			             item->selectable ? COL_TEXT_HI : COL_TEXT_MID, sz_str);

			/* Column 3: Origin / Type */
			char meta[24];
			if (item->is_unallocated)
				s_printf(meta, "MBR libre");
			else
				s_printf(meta, "Tipo 0x%02X", (int)item->part_type);
			ui_draw_font(r->x0 + 308, ty_mono, UI_FONT_MONO, COL_TEXT_DIM, meta);

			/* Column 4: Status description */
			ui_draw_font(r->x0 + 462, ty_body, UI_FONT_BODY, st_col, item->status);
		}

		/* Info / guidance inset strip */
		if (scan->selectable_count == 0)
		{
			ui_draw_cyber_box(164, 490, 1116, 558, 6, COL_BG_INSET, 236u, COL_AMBER, 210u);
			_draw_console_line(182, 502, LOG_WARN,
			                   "No se detectó partición sin asignar o sin formato >= 10 GB.");
			_draw_console_line(182, 526, LOG_INFO,
			                   "En tu PC reduce la partición principal dejando >= 10 GB Sin asignar o RAW (sin borrar StratosNX).");
		}
		else
		{
			log_kind_t nk = LOG_INFO;
			const char *note = "Selecciona una partición válida (verde = FULL, ámbar = Redimensionada) para continuar.";
			u32 n_brd = COL_BORDER_BOX;
			if (focused >= 0 && focused < (int)scan->count && scan->items[focused].selectable)
			{
				if (scan->items[focused].resized_cnt)
				{
					nk = LOG_WARN;
					n_brd = COL_AMBER;
					note = "Modo Redimensionada: copia sistema GPP y formatea USER limpia en FAT32 BIS (como Hekate).";
				}
				else
				{
					nk = LOG_OK;
					n_brd = COL_MINT;
					note = "Modo FULL: copia completa 1:1 de BOOT0, BOOT1 y GPP completo de la eMMC interna.";
				}
			}
			ui_draw_cyber_box(164, 504, 1116, 548, 6, COL_BG_INSET, 232u, n_brd, 190u);
			_draw_console_line(184, 518, nk, note);
		}
	}

	ui_draw_cyber_button(&c->rects[c->idx_rescan], "REESCANEAR", COL_CYAN,
	                     focused == c->idx_rescan, pressed == c->idx_rescan, false);
	ui_draw_cyber_button(&c->rects[c->idx_back], "VOLVER", COL_RED,
	                     focused == c->idx_back, pressed == c->idx_back, false);

	ui_draw_font_centered(124, 1156, 624, UI_FONT_BODY, COL_TEXT_DIM,
	                      "Táctil o VOL+ / VOL- para mover   •   POWER para seleccionar");
	ui_present();
}

/* Returns >= 0 candidate index, -1 back/cancel, -2 rescan. */
static int _screen_select_partition(const stratos_emummc_state_t *emummc,
                                    const emummc_scan_result_t *scan,
                                    bool touch_ok, int *batt_pct, bool *charging)
{
	select_part_ctx_t ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.emummc = emummc;
	ctx.scan   = scan;

	bool en[SEL_MAX_CONTROLS];
	memset(en, 0, sizeof(en));

	int first_valid = -1;
	int n = (int)scan->count;
	for (int i = 0; i < n; i++)
	{
		int y0 = 208 + i * 56;
		ctx.rects[i] = (ui_rect_t){ 164, y0, 1116, y0 + 48 };
		en[i] = (!scan->is_pure_gpt) && scan->items[i].selectable;
		if (en[i] && first_valid < 0)
			first_valid = i;
	}

	ctx.idx_rescan = n;
	ctx.idx_back   = n + 1;
	ctx.rects[ctx.idx_rescan] = (ui_rect_t){ 290, 564, 608, 614 };
	ctx.rects[ctx.idx_back]   = (ui_rect_t){ 672, 564, 990, 614 };
	en[ctx.idx_rescan] = true;
	en[ctx.idx_back]   = true;

	int init_focus = (first_valid >= 0) ? first_valid : ctx.idx_back;
	int sel = _run_modal_loop(ctx.rects, en, n + 2, init_focus,
	                          touch_ok, batt_pct, charging,
	                          _render_select_partition, &ctx);

	if (sel == ctx.idx_rescan)
		return -2;
	if (sel == ctx.idx_back || sel < 0 || sel >= n)
		return -1;
	return sel;
}

/* =========================================================================
 * Screen 2B: Final Safety Confirmation Before Writing
 * ========================================================================= */
typedef struct _confirm_target_ctx_t
{
	const stratos_emummc_state_t  *emummc;
	const emummc_part_candidate_t *cand;
	ui_rect_t                      btns[2];
} confirm_target_ctx_t;

static void _render_confirm_target(int focused, int pressed, int batt_pct, bool charging, void *vctx)
{
	confirm_target_ctx_t *c = (confirm_target_ctx_t *)vctx;
	const emummc_part_candidate_t *cand = c->cand;

	ui_draw_backdrop(c->emummc, batt_pct, charging, 136u);
	ui_draw_cyber_modal(250, 134, 1030, 626, 24, COL_CYAN);

	ui_draw_font_glow_centered(250, 1030, 158, UI_FONT_TITLE, COL_TEXT_GLOW, COL_CYAN,
	                           "CONFIRMAR CREACIÓN");
	ui_draw_font_centered(250, 1030, 194, UI_FONT_BODY, COL_AMBER,
	                      "[ VERIFICACIÓN DE SEGURIDAD ]");

	char gb_str[20];
	_format_gb_from_sct(cand->size_sct, gb_str);

	char line1[88];
	if (cand->is_unallocated)
		s_printf(line1, "Destino: Espacio sin asignar -> Nueva PART %d (%s)", (int)cand->mbr_idx, gb_str);
	else
		s_printf(line1, "Destino: %s (%s)  |  Inicio LBA: 0x%08X", cand->title, gb_str, cand->start_sct);

	char line2[88];
	s_printf(line2, "Carpeta: emuMMC/RAW%d  |  Modo: %s",
	         (int)cand->mbr_idx,
	         cand->resized_cnt ? "Redimensionada (USER FAT32)" : "FULL (Completa 1:1)");

	/* Dark inset confirmation terminal */
	ui_draw_cyber_box(294, 228, 986, 466, 8, COL_BG_INSET, 234u, COL_BORDER_BOX, 225u);
	ui_blend_rect(296, 238, 300, 456, cand->resized_cnt ? COL_AMBER : COL_MINT, 220u);

	int lx = 316;
	int ly = 244;
	_draw_console_line(lx, ly, LOG_HDR,  ">>> RESUMEN DE CREACIÓN DE emuMMC (RAW GPP)");
	ly += 28;
	_draw_console_line(lx, ly, LOG_INFO, line1);
	ly += 24;
	_draw_console_line(lx, ly, cand->resized_cnt ? LOG_WARN : LOG_OK, line2);
	ly += 30;

	ui_blend_rect(316, ly - 8, 964, ly - 7, COL_BORDER_DIM, 200u);
	ly += 8;

	_draw_console_line(lx, ly, LOG_INFO, "Se escribirá la emuMMC en la partición elegida y quedará");
	ly += 20;
	_draw_console_line(lx, ly, LOG_INFO, "habilitada automáticamente al finalizar (emuMMC ON).");
	ly += 26;
	if (cand->resized_cnt)
	{
		_draw_console_line(lx, ly, LOG_WARN,
		                   "Modo Redimensionada: USER se formatea limpia en FAT32 BIS.");
	}
	else
	{
		_draw_console_line(lx, ly, LOG_INFO,
		                   "Modo FULL: se clonará toda la eMMC (puede tardar 10-15 min).");
	}
	ly += 26;
	_draw_console_line(lx, ly, LOG_OK,
	                   "Tu partición de StratosNX y tu sysMMC interna NO se modifican.");

	ui_draw_cyber_button(&c->btns[0], "INICIAR CREACIÓN", COL_MINT, focused == 0, pressed == 0, false);
	ui_draw_cyber_button(&c->btns[1], "VOLVER",           COL_RED,  focused == 1, pressed == 1, false);

	ui_draw_font_centered(250, 1030, 588, UI_FONT_BODY, COL_TEXT_DIM,
	                      "Táctil o VOL+ / VOL- para mover   •   POWER para confirmar");
	ui_present();
}

static bool _screen_confirm_target(const stratos_emummc_state_t *emummc,
                                   const emummc_part_candidate_t *cand,
                                   bool touch_ok, int *batt_pct, bool *charging)
{
	confirm_target_ctx_t ctx;
	ctx.emummc  = emummc;
	ctx.cand    = cand;
	ctx.btns[0] = (ui_rect_t){ 314, 496, 622, 558 };
	ctx.btns[1] = (ui_rect_t){ 658, 496, 966, 558 };

	static const bool en[2] = { true, true };
	int sel = _run_modal_loop(ctx.btns, en, 2, 0, touch_ok, batt_pct, charging,
	                          _render_confirm_target, &ctx);
	return (sel == 0);
}

/* =========================================================================
 * Screen 3: Live Progress Renderer & Cancel Callback (Reference Hero UI)
 * ========================================================================= */
typedef struct _progress_ui_ctx_t
{
	const stratos_emummc_state_t  *emummc;
	const emummc_part_candidate_t *cand;
	bool                           touch_ok;
	int                           *batt_pct;
	bool                          *charging;
	u32                            last_batt_ms;
	ui_rect_t                      cancel_btn;

	/* Live terminal log state (driven strictly by real emummc_progress_t transitions) */
	bool                           log_inited;
	emummc_step_t                  last_step;
	u32                            next_gpp_milestone_pct;
	u32                            log_count;
	wiz_log_line_t                 logs[WIZ_LOG_MAX];
} progress_ui_ctx_t;

static void _log_push(progress_ui_ctx_t *c, log_kind_t kind, const char *text)
{
	if (!c || !text)
		return;
	if (c->log_count >= WIZ_LOG_MAX)
	{
		memmove(&c->logs[0], &c->logs[1], (WIZ_LOG_MAX - 1) * sizeof(wiz_log_line_t));
		c->log_count = WIZ_LOG_MAX - 1;
	}
	wiz_log_line_t *dst = &c->logs[c->log_count++];
	dst->kind = kind;
	u32 n = strlen(text);
	if (n >= sizeof(dst->text))
		n = sizeof(dst->text) - 1;
	memcpy(dst->text, text, n);
	dst->text[n] = '\0';
}

static void _update_live_logs(progress_ui_ctx_t *c, const emummc_progress_t *prog)
{
	char line[80];
	char gb_part[20];
	_format_gb_from_sct(c->cand->size_sct, gb_part);

	if (!c->log_inited)
	{
		c->log_inited = true;
		c->last_step = (emummc_step_t)-1;
		c->next_gpp_milestone_pct = 20u;

		_log_push(c, LOG_HDR,
		          prog->is_resized ? ">>> INICIANDO CREACIÓN DE emuMMC (RAW REDIM.)..."
		                           : ">>> INICIANDO CREACIÓN DE emuMMC (RAW GPP)...");

		s_printf(line, "Comprobando microSD... OK (PART %d lista, %s)",
		         (int)c->cand->mbr_idx, gb_part);
		_log_push(c, LOG_INFO, line);

		s_printf(line, "Destino: emuMMC/RAW%d  (LBA 0x%08X)",
		         (int)c->cand->mbr_idx, c->cand->start_sct + EMUMMC_PROTECTIVE_SECTORS);
		_log_push(c, LOG_INFO, line);
	}

	if (prog->step != c->last_step)
	{
		/* Mark completion of previous stage when stepping forward */
		if (c->last_step == EMUMMC_STEP_INIT)
		{
			_log_push(c, LOG_OK,
			          prog->is_resized ? "eMMC verificada y claves BIS derivadas con éxito"
			                           : "eMMC interna inicializada correctamente");
		}
		else if (c->last_step == EMUMMC_STEP_CLEAR_HDR)
		{
			_log_push(c, LOG_OK, "Cabecera protectora Hekate (16 MB) limpia");
		}
		else if (c->last_step == EMUMMC_STEP_BOOT0)
		{
			s_printf(line, "Partición emuMMC/RAW%d BOOT0 escrita (4096 KB)", (int)c->cand->mbr_idx);
			_log_push(c, LOG_OK, line);
		}
		else if (c->last_step == EMUMMC_STEP_BOOT1)
		{
			s_printf(line, "Partición emuMMC/RAW%d BOOT1 escrita (4096 KB)", (int)c->cand->mbr_idx);
			_log_push(c, LOG_OK, line);
		}
		else if (c->last_step == EMUMMC_STEP_GPP)
		{
			char tot_gb[20];
			_format_gb_from_mb(prog->total_mb, tot_gb);
			s_printf(line, "Partición RAW GPP copiada con éxito (%s)", tot_gb);
			_log_push(c, LOG_OK, line);
		}
		else if (c->last_step == EMUMMC_STEP_FORMAT_USER)
		{
			_log_push(c, LOG_OK, "Partición USER formateada en FAT32 BIS");
		}
		else if (c->last_step == EMUMMC_STEP_WRITE_GPT)
		{
			_log_push(c, LOG_OK, "Tablas GPT/MBR de emuMMC actualizadas con éxito");
		}
		else if (c->last_step == EMUMMC_STEP_SAVE_CFG)
		{
			_log_push(c, LOG_OK, "Archivo emuMMC/emummc.ini creado y configurado");
		}

		/* Announce new active stage */
		switch (prog->step)
		{
		case EMUMMC_STEP_INIT:
			_log_push(c, LOG_INFO,
			          prog->is_resized ? "Analizando GPT y derivando claves BIS..."
			                           : "Inicializando eMMC interna para copia 1:1...");
			break;
		case EMUMMC_STEP_CLEAR_HDR:
			_log_push(c, LOG_INFO, "Limpiando cabecera de seguridad Hekate (16 MB)...");
			break;
		case EMUMMC_STEP_BOOT0:
			_log_push(c, LOG_INFO, "Leyendo y copiando eMMC BOOT0 (4096 KB)...");
			break;
		case EMUMMC_STEP_BOOT1:
			_log_push(c, LOG_INFO, "Leyendo y copiando eMMC BOOT1 (4096 KB)...");
			break;
		case EMUMMC_STEP_GPP:
			_log_push(c, LOG_INFO,
			          prog->is_resized ? "Copiando particiones de sistema GPP (hasta USER)..."
			                           : "Copiando partición RAW GPP (eMMC -> microSD)...");
			break;
		case EMUMMC_STEP_FORMAT_USER:
			_log_push(c, LOG_INFO, "Formateando partición USER (FAT32 BIS)...");
			break;
		case EMUMMC_STEP_WRITE_GPT:
			_log_push(c, LOG_INFO, "Actualizando tablas GPT/MBR y registro 0xE0...");
			break;
		case EMUMMC_STEP_SAVE_CFG:
			s_printf(line, "Creando emuMMC/RAW%d/raw_based y emummc.ini...",
			         (int)c->cand->mbr_idx);
			_log_push(c, LOG_INFO, line);
			break;
		case EMUMMC_STEP_DONE:
			_log_push(c, LOG_OK, "emuMMC creada y habilitada (Estado: ON)");
			break;
		default:
			break;
		}

		c->last_step = prog->step;
	}

	/* Record milestone entries during long GPP copy so log scrolls naturally */
	if (prog->step == EMUMMC_STEP_GPP && prog->overall_pct >= c->next_gpp_milestone_pct &&
	    prog->overall_pct < 95u)
	{
		char done_gb[20];
		_format_gb_from_mb(prog->copied_mb, done_gb);
		s_printf(line, "Sectores escritos: %s transferidos (%d%%)",
		         done_gb, (int)prog->overall_pct);
		_log_push(c, LOG_INFO, line);
		c->next_gpp_milestone_pct = ((prog->overall_pct / 20u) + 1u) * 20u;
	}
}

static const char *_phase_headline(const emummc_progress_t *prog)
{
	switch (prog->step)
	{
	case EMUMMC_STEP_INIT:
		return prog->is_resized ? "Analizando GPT y derivando claves BIS..."
		                        : "Inicializando eMMC interna...";
	case EMUMMC_STEP_CLEAR_HDR:
		return "Limpiando cabecera de seguridad (16 MB)...";
	case EMUMMC_STEP_BOOT0:
		return "Copiando eMMC BOOT0 a emuMMC (SD Partition)...";
	case EMUMMC_STEP_BOOT1:
		return "Copiando eMMC BOOT1 a emuMMC (SD Partition)...";
	case EMUMMC_STEP_GPP:
		return prog->is_resized ? "Copiando sistema NAND a emuMMC (SD Partition)..."
		                        : "Copiando NAND a emuMMC (SD Partition)...";
	case EMUMMC_STEP_FORMAT_USER:
		return "Formateando partición USER (FAT32 BIS)...";
	case EMUMMC_STEP_WRITE_GPT:
		return "Actualizando tablas GPT y MBR de emuMMC...";
	case EMUMMC_STEP_SAVE_CFG:
		return "Guardando raw_based y emummc.ini...";
	case EMUMMC_STEP_DONE:
		return "¡emuMMC creada y habilitada con éxito!";
	default:
		return prog->detail;
	}
}

static bool _progress_cb(const emummc_progress_t *prog, void *vctx)
{
	progress_ui_ctx_t *c = (progress_ui_ctx_t *)vctx;

	u32 now = get_tmr_ms();
	if (now - c->last_batt_ms >= 3000u)
	{
		_read_batt(c->batt_pct, c->charging);
		c->last_batt_ms = now;
	}

	bool can_cancel = (prog->step <= EMUMMC_STEP_GPP);
	bool cancel_req = false;

	if (can_cancel)
	{
		if (btn_read_vol() == (BTN_VOL_UP | BTN_VOL_DOWN))
			cancel_req = true;

		if (!cancel_req && c->touch_ok)
		{
			touch_event_t tev;
			if (touch_poll(&tev) == 0 && tev.touch)
			{
				if (_pt_in_rect((int)tev.x, (int)tev.y, &c->cancel_btn))
					cancel_req = true;
			}
		}
	}

	_update_live_logs(c, prog);

	/* Gently dimmed backdrop so STRATOSNX-CFW, ATMOSPHERE & HEKATE remain visible around modal */
	ui_draw_backdrop(c->emummc, *c->batt_pct, *c->charging, 122u);

	/* Centered chamfered cyberpunk modal matching reference proportions */
	const int mx0 = 326, my0 = 148, mx1 = 954, my1 = 626;
	ui_draw_cyber_modal(mx0, my0, mx1, my1, 24, COL_CYAN);

	/* Glowing neon title + bracketed subtitle */
	ui_draw_font_glow_centered(mx0, mx1, my0 + 22, UI_FONT_TITLE, COL_TEXT_GLOW, COL_CYAN,
	                           "CREANDO emuMMC");
	ui_draw_font_centered(mx0, mx1, my0 + 57, UI_FONT_BODY, COL_TEXT_MID,
	                      (prog->step >= EMUMMC_STEP_DONE) ? "[ PROCESO COMPLETADO ]"
	                                                       : "[ PROCESO EN CURSO ]");

	/* Progress header row: left "Progreso: XX%", right "XX%" in mint green */
	const int bx0 = mx0 + 36; /* 362 */
	const int bx1 = mx1 - 36; /* 918 */
	char left_pct[24], right_pct[12];
	s_printf(left_pct,  "Progreso: %d%%", (int)prog->overall_pct);
	s_printf(right_pct, "%d%%",           (int)prog->overall_pct);

	ui_draw_font(bx0, my0 + 88, UI_FONT_SUB, COL_TEXT_HI, left_pct);
	ui_draw_font_right(bx1, my0 + 88, UI_FONT_SUB, COL_MINT, right_pct);

	/* Segmented diagonal-stripe cyan -> mint neon progress bar */
	ui_draw_neon_progress_bar(bx0, my0 + 116, bx1, my0 + 144,
	                          prog->overall_pct, COL_CYAN_BAR, COL_MINT);

	/* Status line 1: active phase */
	ui_draw_font(bx0, my0 + 154, UI_FONT_BODY, COL_TEXT_HI, _phase_headline(prog));

	/* Status line 2: General GB progress + real ETA (or elapsed time) */
	char stats[104];
	u32 elapsed_s = prog->elapsed_ms / 1000u;
	if (prog->total_mb > 0)
	{
		char done_gb[20], tot_gb[20];
		_format_gb_from_mb(prog->copied_mb, done_gb);
		_format_gb_from_mb(prog->total_mb,  tot_gb);

		if (prog->speed_kbs >= 128u && prog->copied_mb < prog->total_mb && prog->step <= EMUMMC_STEP_GPP)
		{
			u32 rem_mb = prog->total_mb - prog->copied_mb;
			u32 rem_s  = (u32)(((u64)rem_mb * 1024ull) / (u64)prog->speed_kbs);
			if (rem_s > 5999u) rem_s = 5999u;
			s_printf(stats, "Progreso general: %s / %s  |  Tiempo restante: ~%02d:%02d",
			         done_gb, tot_gb, (int)(rem_s / 60u), (int)(rem_s % 60u));
		}
		else
		{
			s_printf(stats, "Progreso general: %s / %s  |  Tiempo: %02d:%02d",
			         done_gb, tot_gb, (int)(elapsed_s / 60u), (int)(elapsed_s % 60u));
		}
	}
	else
	{
		s_printf(stats, "Preparando operación...  |  Tiempo transcurrido: %02d:%02d",
		         (int)(elapsed_s / 60u), (int)(elapsed_s % 60u));
	}
	ui_draw_font(bx0, my0 + 176, UI_FONT_BODY, COL_TEXT_MID, stats);

	/* Inset dark terminal log box with scrollbar */
	const int tx0 = bx0;       /* 362 */
	const int ty0 = my0 + 206; /* 354 */
	const int tx1 = bx1;       /* 918 */
	const int ty1 = my1 - 50;  /* 576 */
	ui_draw_cyber_box(tx0, ty0, tx1, ty1, 6, COL_BG_INSET, 234u, COL_BORDER_BOX, 225u);

	/* Build live footer line while actively copying sectors */
	char live_line[80];
	bool has_live_line = (prog->step == EMUMMC_STEP_GPP && prog->total_mb > 0);
	if (has_live_line)
	{
		char done_gb[20];
		_format_gb_from_mb(prog->copied_mb, done_gb);
		u32 mb_w = prog->speed_kbs / 1024u;
		u32 mb_d = ((prog->speed_kbs % 1024u) * 10u) / 1024u;
		if (prog->speed_kbs > 0)
			s_printf(live_line, "Procesando sectores NAND... %s (%d%%) - %d.%d MB/s",
			         done_gb, (int)prog->overall_pct, (int)mb_w, (int)mb_d);
		else
			s_printf(live_line, "Procesando sectores NAND... escribiendo (%d%%)...",
			         (int)prog->overall_pct);
	}

	u32 total_lines = c->log_count + (has_live_line ? 1u : 0u);
	u32 start_idx = (total_lines > WIZ_LOG_VISIBLE) ? (total_lines - WIZ_LOG_VISIBLE) : 0u;
	int row_y = ty0 + 10;
	for (u32 idx = start_idx; idx < total_lines; idx++)
	{
		if (idx < c->log_count)
			_draw_console_line(tx0 + 12, row_y, c->logs[idx].kind, c->logs[idx].text);
		else
			_draw_console_line(tx0 + 12, row_y, LOG_INFO, live_line);
		row_y += 17;
	}

	/* Right-side sleek scrollbar track + thumb */
	const int sbx0 = tx1 - 10, sbx1 = tx1 - 6;
	const int sby0 = ty0 + 10, sby1 = ty1 - 10;
	int track_h = sby1 - sby0;
	ui_blend_rect(sbx0, sby0, sbx1, sby1, 0xFF122436, 220u);
	int thumb_h = (total_lines <= WIZ_LOG_VISIBLE)
	              ? track_h
	              : (int)((track_h * WIZ_LOG_VISIBLE) / (int)total_lines);
	if (thumb_h < 24) thumb_h = 24;
	ui_blend_rect(sbx0, sby1 - thumb_h, sbx1, sby1, 0xFF427A9E, 235u);

	/* Modal bottom warning footer matching reference artwork */
	ui_draw_font_centered(mx0, mx1, my1 - 34, UI_FONT_BODY, COL_TEXT_MID,
	                      "Por favor, no apagues la consola ni retires la tarjeta SD.");

	/* Safe cancel control cleanly placed below the modal frame */
	if (can_cancel)
	{
		ui_draw_cyber_button(&c->cancel_btn, "CANCELAR  (VOL+ y VOL-)", COL_RED,
		                     cancel_req, cancel_req, false);
	}
	else
	{
		ui_draw_cyber_box(420, 646, 860, 684, 8, COL_BG_INSET, 220u, COL_AMBER, 195u);
		ui_draw_font_centered(420, 860, 655, UI_FONT_BODY, COL_AMBER,
		                      "Finalizando escritura de tablas... No apagues la consola.");
	}

	ui_present();
	return !cancel_req;
}

/* =========================================================================
 * Screen 4: Completion / Error Summary
 * ========================================================================= */
typedef struct _result_ctx_t
{
	const stratos_emummc_state_t  *emummc;
	const emummc_create_result_t  *res;
	ui_rect_t                      ok_btn;
} result_ctx_t;

static void _render_result(int focused, int pressed, int batt_pct, bool charging, void *vctx)
{
	result_ctx_t *c = (result_ctx_t *)vctx;
	const emummc_create_result_t *r = c->res;

	u32 accent = r->ok ? COL_MINT : (r->cancelled ? COL_AMBER : COL_RED);

	ui_draw_backdrop(c->emummc, batt_pct, charging, 132u);
	ui_draw_cyber_modal(280, 142, 1000, 622, 24, accent);

	if (r->ok)
	{
		ui_draw_font_glow_centered(280, 1000, 166, UI_FONT_TITLE, COL_TEXT_GLOW, COL_MINT,
		                           "emuMMC CREADA");
		ui_draw_font_centered(280, 1000, 202, UI_FONT_BODY, COL_MINT,
		                      "[ PROCESO COMPLETADO ]");

		ui_draw_cyber_box(324, 240, 956, 456, 8, COL_BG_INSET, 234u, COL_MINT, 195u);
		ui_blend_rect(326, 250, 330, 446, COL_MINT, 225u);

		char l1[96], l2[96], l3[96], gb_str[20];
		_format_gb_from_mb(r->emummc_mb, gb_str);
		s_printf(l1, "Ruta: %s   |   Sector LBA: 0x%08X", r->path, r->sector_start);
		s_printf(l2, "Modo: %s (%s)   |   Estado: ON",
		         r->is_resized ? "Redimensionada" : "FULL Completa", gb_str);
		s_printf(l3, "Tiempo total transcurrido: %02d:%02d",
		         (int)(r->elapsed_s / 60u), (int)(r->elapsed_s % 60u));

		int lx = 346;
		_draw_console_line(lx, 258, LOG_HDR,  ">>> RESUMEN DE emuMMC HABILITADA");
		_draw_console_line(lx, 290, LOG_OK,   l1);
		_draw_console_line(lx, 318, LOG_OK,   l2);
		_draw_console_line(lx, 346, LOG_INFO, l3);
		_draw_console_line(lx, 384, LOG_OK,   "¡Lista para usar! Inicia Atmosphere para entrar en emuMMC.");
		_draw_console_line(lx, 412, LOG_INFO, "Tu sysMMC original y los archivos de StratosNX están intactos.");

		ui_draw_cyber_button(&c->ok_btn, "CONTINUAR AL MENÚ", COL_MINT,
		                     focused == 0, pressed == 0, false);
	}
	else
	{
		ui_draw_font_glow_centered(280, 1000, 166, UI_FONT_TITLE, COL_TEXT_GLOW, accent,
		                           r->cancelled ? "CREACIÓN CANCELADA" : "ERROR AL CREAR");
		ui_draw_font_centered(280, 1000, 202, UI_FONT_BODY, accent,
		                      r->cancelled ? "[ OPERACIÓN CANCELADA ]" : "[ OPERACIÓN INTERRUMPIDA ]");

		ui_draw_cyber_box(324, 240, 956, 456, 8, COL_BG_INSET, 234u, accent, 200u);
		ui_blend_rect(326, 250, 330, 446, accent, 225u);

		int lx = 346;
		_draw_console_line(lx, 260, LOG_HDR,
		                   r->cancelled ? ">>> CREACIÓN DETENIDA POR EL USUARIO"
		                                : ">>> DIAGNÓSTICO DE ERROR");
		_draw_console_line(lx, 300, r->cancelled ? LOG_WARN : LOG_ERR,
		                   r->err_msg[0] ? r->err_msg : "No se pudo completar la operación.");
		_draw_console_line(lx, 342, LOG_OK,
		                   "Tu partición de StratosNX y tu sysMMC siguen intactas.");
		_draw_console_line(lx, 374, LOG_INFO,
		                   "Puedes volver a intentarlo en cualquier momento desde emuMMC.");

		ui_draw_cyber_button(&c->ok_btn, "VOLVER AL MENÚ", accent,
		                     focused == 0, pressed == 0, false);
	}

	ui_draw_font_centered(280, 1000, 584, UI_FONT_BODY, COL_TEXT_DIM,
	                      "Toca el botón o pulsa POWER para continuar");
	ui_present();
}

static void _screen_result(const stratos_emummc_state_t *emummc,
                           const emummc_create_result_t *res,
                           bool touch_ok, int *batt_pct, bool *charging)
{
	result_ctx_t ctx;
	ctx.emummc = emummc;
	ctx.res    = res;
	ctx.ok_btn = (ui_rect_t){ 440, 492, 840, 552 };

	static const bool en[1] = { true };
	_run_modal_loop(&ctx.ok_btn, en, 1, 0, touch_ok, batt_pct, charging,
	                _render_result, &ctx);
}

/* =========================================================================
 * Public Wizard Entry Point
 * ========================================================================= */
bool emummc_wizard_run(stratos_emummc_state_t *emummc,
                       bool touch_ok, int *batt_pct, bool *charging)
{
	/* Step 1: Notify user that emuMMC was not found & ask if they want to create it. */
	if (!_screen_confirm_create(emummc, touch_ok, batt_pct, charging))
		return false;

	/* Step 2: Scan microSD partitions & unallocated space, let user pick target >= 10 GB. */
	emummc_scan_result_t scan;
	while (true)
	{
		ui_draw_backdrop(emummc, *batt_pct, *charging, 132u);
		ui_draw_cyber_modal(326, 224, 954, 496, 24, COL_CYAN);
		ui_draw_font_glow_centered(326, 954, 250, UI_FONT_TITLE, COL_TEXT_GLOW, COL_CYAN,
		                           "ESCANEANDO microSD");
		ui_draw_font_centered(326, 954, 286, UI_FONT_BODY, COL_TEXT_MID,
		                      "[ ANALIZANDO PARTICIONES ]");
		ui_draw_neon_progress_bar(368, 326, 912, 352, 42u, COL_CYAN_BAR, COL_MINT);
		ui_draw_cyber_box(368, 376, 912, 456, 6, COL_BG_INSET, 232u, COL_BORDER_BOX, 210u);
		_draw_console_line(384, 392, LOG_INFO, "Comprobando tabla MBR y particiones de la microSD...");
		_draw_console_line(384, 418, LOG_INFO, "Verificando capacidad de eMMC interna y espacio libre...");
		ui_present();

		if (!emummc_scan_partitions(&scan))
		{
			emummc_create_result_t err_res;
			memset(&err_res, 0, sizeof(err_res));
			memcpy(err_res.err_msg, scan.err_msg, sizeof(err_res.err_msg) - 1);
			err_res.err_msg[sizeof(err_res.err_msg) - 1] = '\0';
			_screen_result(emummc, &err_res, touch_ok, batt_pct, charging);
			return false;
		}

		int choice = _screen_select_partition(emummc, &scan, touch_ok, batt_pct, charging);
		if (choice == -2)
			continue; /* User tapped RESCAN */
		if (choice < 0)
			return false; /* User cancelled */

		const emummc_part_candidate_t *chosen = &scan.items[choice];

		/* Step 2B: Final confirmation before writing to raw partition. */
		if (!_screen_confirm_target(emummc, chosen, touch_ok, batt_pct, charging))
			continue; /* Back to partition list */

		/* Step 3: Run Hekate RAW emuMMC creation with live progress & cancel support. */
		_drain_inputs(touch_ok);

		progress_ui_ctx_t *pctx = (progress_ui_ctx_t *)zalloc(sizeof(progress_ui_ctx_t));
		if (!pctx)
		{
			emummc_create_result_t err_res;
			memset(&err_res, 0, sizeof(err_res));
			strcpy(err_res.err_msg, "Sin memoria para iniciar la creacion.");
			_screen_result(emummc, &err_res, touch_ok, batt_pct, charging);
			return false;
		}
		pctx->emummc       = emummc;
		pctx->cand         = chosen;
		pctx->touch_ok     = touch_ok;
		pctx->batt_pct     = batt_pct;
		pctx->charging     = charging;
		pctx->last_batt_ms = get_tmr_ms();
		pctx->cancel_btn   = (ui_rect_t){ 466, 642, 814, 686 };

		emummc_create_result_t res;
		bool created = emummc_create_raw(chosen, _progress_cb, pctx, &res);
		free(pctx);

		if (created)
			emummc_cfg_load(emummc);

		/* Step 4: Show final summary / error screen. */
		_screen_result(emummc, &res, touch_ok, batt_pct, charging);
		return created;
	}
}
