/*
 * StratosNX-CFW Bootloader - Interactive Touch + Button emuMMC Creation Wizard
 */
#include <string.h>

#include <input/touch.h>
#include <power/bq24193.h>
#include <power/max17050.h>
#include <soc/timer.h>
#include <utils/btn.h>
#include <utils/sprintf.h>

#include "emummc_cfg.h"
#include "emummc_create.h"
#include "emummc_wizard.h"
#include "ui.h"

/* Cyberpunk palette matching StratosNX bootmenu */
#define COL_BG_PANEL   0xFF07101C
#define COL_BG_BOX     0xFF0C1828
#define COL_CYAN       0xFF38EEFF
#define COL_MAGENTA    0xFFE040FB
#define COL_GREEN      0xFF34FF6B
#define COL_AMBER      0xFFFFB833
#define COL_RED        0xFFFF4A42
#define COL_TEXT_HI    0xFFF2FAFF
#define COL_TEXT_MID   0xFFA8C2D8
#define COL_TEXT_DIM   0xFF687E96
#define COL_BORDER_DIM 0xFF28425C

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

static void _draw_panel(int x0, int y0, int x1, int y1, u32 border_col)
{
	ui_rect_t r = { x0, y0, x1, y1 };
	ui_blend_rect(x0, y0, x1, y1, COL_BG_PANEL, 238);
	ui_draw_rect_outline(x0 - 2, y0 - 2, x1 + 2, y1 + 2, 2, border_col, 95);
	ui_draw_rect_outline(x0, y0, x1, y1, 2, border_col, 230);
	ui_draw_corner_brackets(&r, 24, 3, 0xFFFFFFFF, 210);
}

static void _draw_button(const ui_rect_t *r, const char *label, u32 accent,
                         bool focused, bool pressed, bool disabled)
{
	u32 fill_col = disabled ? 0xFF101822 : 0xFF0C1A2A;
	u32 brd_col  = disabled ? COL_BORDER_DIM : accent;
	u32 txt_col  = disabled ? COL_TEXT_DIM : COL_TEXT_HI;

	ui_fill_rect(r->x0, r->y0, r->x1, r->y1, fill_col);
	if (!disabled && (focused || pressed))
		ui_blend_rect(r->x0 + 2, r->y0 + 2, r->x1 - 2, r->y1 - 2, accent, pressed ? 85 : 42);

	ui_draw_rect_outline(r->x0, r->y0, r->x1, r->y1, 2, brd_col,
	                     disabled ? 120 : (focused || pressed ? 250 : 175));
	if (!disabled && (focused || pressed))
	{
		ui_draw_rect_outline(r->x0 - 2, r->y0 - 2, r->x1 + 2, r->y1 + 2, 2, accent, 120);
		ui_draw_corner_brackets(r, 14, 3, 0xFFFFFFFF, 230);
	}

	int text_y = r->y0 + ((r->y1 - r->y0) - 16) / 2;
	ui_draw_text_centered(r->x0, r->x1, text_y, 2, txt_col, label);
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

	int  pressed      = -1;
	bool touch_active = false;
	u8   prev_btn     = btn_read();
	bool pwr_holding  = false;
	u32  pwr_t0       = 0;
	u32  last_batt_ms = get_tmr_ms();
	touch_event_t tev;
	memset(&tev, 0, sizeof(tev));

	render_fn(focused, pressed, *batt_pct, *charging, ctx);

	while (true)
	{
		u32  now   = get_tmr_ms();
		bool dirty = false;

		if (touch_ok && touch_poll(&tev) == 0)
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

		msleep(16);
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

	ui_draw_backdrop(c->emummc, batt_pct, charging, 215);
	_draw_panel(140, 92, 1140, 636, COL_CYAN);

	ui_draw_text_centered(140, 1140, 118, 3, COL_AMBER, "EMUMMC NO DETECTADA");
	ui_fill_rect(210, 156, 1070, 158, COL_BORDER_DIM);

	ui_draw_text_centered(160, 1120, 180, 2, COL_TEXT_HI,
	                      "No se encontro una emuMMC configurada en la microSD.");
	ui_draw_text_centered(160, 1120, 210, 2, COL_TEXT_HI,
	                      "Deseas crear una emuMMC ahora y dejarla habilitada?");

	/* Prerequisite highlight box */
	ui_fill_rect(188, 256, 1092, 434, COL_BG_BOX);
	ui_draw_rect_outline(188, 256, 1092, 434, 2, COL_AMBER, 200);
	ui_draw_text_centered(188, 1092, 274, 2, COL_AMBER, "REQUISITO PREVIO ANTES DE CREAR:");
	ui_draw_text_centered(188, 1092, 308, 2, COL_TEXT_HI,
	                      "Debes tener en tu microSD una particion SIN FORMATO");
	ui_draw_text_centered(188, 1092, 336, 2, COL_TEXT_HI,
	                      "o espacio SIN ASIGNAR de al menos 10 GB (distinta a");
	ui_draw_text_centered(188, 1092, 364, 2, COL_TEXT_HI,
	                      "la particion donde estan los archivos de StratosNX).");

	if (batt_pct < 15 && !charging)
	{
		ui_draw_text_centered(188, 1092, 400, 2, COL_RED,
		                      "AVISO: Bateria baja (<15%). Conecta el cargador.");
	}
	else
	{
		ui_draw_text_centered(188, 1092, 400, 2, COL_CYAN,
		                      "Compatible con el formato RAW oficial de Hekate.");
	}

	_draw_button(&c->btns[0], "CREAR EMUMMC", COL_GREEN, focused == 0, pressed == 0, false);
	_draw_button(&c->btns[1], "CANCELAR",     COL_RED,   focused == 1, pressed == 1, false);

	ui_draw_text_centered(140, 1140, 588, 2, COL_TEXT_DIM,
	                      "Tactil o VOL+/VOL- para mover  |  POWER para aceptar");
	ui_present();
}

static bool _screen_confirm_create(const stratos_emummc_state_t *emummc,
                                   bool touch_ok, int *batt_pct, bool *charging)
{
	confirm_create_ctx_t ctx;
	ctx.emummc  = emummc;
	ctx.btns[0] = (ui_rect_t){ 230, 474,  610, 548 };
	ctx.btns[1] = (ui_rect_t){ 670, 474, 1050, 548 };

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

	ui_draw_backdrop(c->emummc, batt_pct, charging, 222);
	_draw_panel(60, 62, 1220, 678, COL_CYAN);

	ui_draw_text_centered(60, 1220, 82, 3, COL_CYAN, "SELECCIONAR PARTICION PARA EMUMMC");

	char sub[96];
	char emmc_gb[20], sd_gb[20];
	_format_gb_from_sct(scan->emmc_total_sct, emmc_gb);
	_format_gb_from_sct(scan->sd_total_sct, sd_gb);
	s_printf(sub, "eMMC: %s  |  microSD: %s  |  Minimo requerido: 10 GB", emmc_gb, sd_gb);
	ui_draw_text_centered(60, 1220, 120, 2, COL_TEXT_MID, sub);
	ui_fill_rect(96, 148, 1184, 150, COL_BORDER_DIM);

	if (scan->is_pure_gpt)
	{
		ui_fill_rect(120, 200, 1160, 440, COL_BG_BOX);
		ui_draw_rect_outline(120, 200, 1160, 440, 2, COL_RED, 220);
		ui_draw_text_centered(120, 1160, 232, 2, COL_RED,
		                      "TABLA DE PARTICIONES GPT PURA DETECTADA");
		ui_draw_text_centered(120, 1160, 276, 2, COL_TEXT_HI,
		                      "La microSD utiliza tabla GPT pura (sin particiones MBR).");
		ui_draw_text_centered(120, 1160, 310, 2, COL_TEXT_HI,
		                      "Para emuMMC RAW compatible con Hekate, convierte la SD a");
		ui_draw_text_centered(120, 1160, 344, 2, COL_TEXT_HI,
		                      "MBR y deja al menos 10 GB Sin asignar o Sin formato.");
	}
	else
	{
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
				accent = COL_GREEN;
				st_col = COL_GREEN;
			}
			else if (item->kind == EMUMMC_CAND_VALID_RESIZED)
			{
				accent = COL_AMBER;
				st_col = COL_AMBER;
			}
			else if (item->kind == EMUMMC_CAND_PROTECTED)
			{
				accent = 0xFF3A526A;
				st_col = COL_CYAN;
			}
			else if (item->kind == EMUMMC_CAND_FORMATTED || item->kind == EMUMMC_CAND_TOO_SMALL)
			{
				accent = 0xFF4A2A30;
				st_col = COL_RED;
			}

			ui_fill_rect(r->x0, r->y0, r->x1, r->y1, item->selectable ? 0xFF0C1B2B : 0xFF0A111A);
			if (item->selectable && (is_foc || is_prs))
				ui_blend_rect(r->x0 + 2, r->y0 + 2, r->x1 - 2, r->y1 - 2, accent, is_prs ? 80 : 38);

			ui_draw_rect_outline(r->x0, r->y0, r->x1, r->y1, 2, accent,
			                     item->selectable ? (is_foc ? 255 : 185) : 110);
			if (item->selectable && (is_foc || is_prs))
				ui_draw_corner_brackets(r, 12, 3, 0xFFFFFFFF, 230);

			int ty = r->y0 + ((r->y1 - r->y0) - 16) / 2;

			/* Column 1: Partition badge */
			ui_draw_text(r->x0 + 18, ty, 2, item->selectable ? COL_TEXT_HI : COL_TEXT_DIM, item->title);

			/* Column 2: Size in GB */
			char sz_str[20];
			_format_gb_from_sct(item->size_sct, sz_str);
			ui_draw_text(r->x0 + 190, ty, 2, item->selectable ? COL_TEXT_HI : COL_TEXT_MID, sz_str);

			/* Column 3: Type / offset tag */
			char meta[24];
			if (item->is_unallocated)
				s_printf(meta, "MBR libre");
			else
				s_printf(meta, "Tipo:0x%02X", (int)item->part_type);
			ui_draw_text(r->x0 + 344, ty, 2, COL_TEXT_DIM, meta);

			/* Column 4: Status description */
			ui_draw_text(r->x0 + 520, ty, 2, st_col, item->status);
		}

		if (scan->selectable_count == 0)
		{
			ui_fill_rect(96, 466, 1184, 560, COL_BG_BOX);
			ui_draw_rect_outline(96, 466, 1184, 560, 2, COL_AMBER, 210);
			ui_draw_text_centered(96, 1184, 478, 2, COL_AMBER,
			                      "No se detecto particion sin asignar o sin formato >= 10 GB.");
			ui_draw_text_centered(96, 1184, 506, 2, COL_TEXT_HI,
			                      "En tu PC, reduce la particion principal dejando >= 10 GB");
			ui_draw_text_centered(96, 1184, 532, 2, COL_TEXT_HI,
			                      "Sin asignar o Sin formato (RAW), sin borrar StratosNX.");
		}
		else
		{
			const char *note = "Selecciona una particion valida (verde o amarilla) para continuar.";
			u32 note_col = COL_TEXT_MID;
			if (focused >= 0 && focused < (int)scan->count && scan->items[focused].selectable)
			{
				if (scan->items[focused].resized_cnt)
				{
					note = "Modo Redimensionada: copia sistema y formatea USER (como Hekate).";
					note_col = COL_AMBER;
				}
				else
				{
					note = "Modo FULL: copia completa 1:1 de BOOT0, BOOT1 y GPP de eMMC.";
					note_col = COL_GREEN;
				}
			}
			ui_draw_text_centered(96, 1184, 514, 2, note_col, note);
		}
	}

	_draw_button(&c->rects[c->idx_rescan], "REESCANEAR", COL_CYAN,
	             focused == c->idx_rescan, pressed == c->idx_rescan, false);
	_draw_button(&c->rects[c->idx_back], "VOLVER", COL_RED,
	             focused == c->idx_back, pressed == c->idx_back, false);

	ui_draw_text_centered(60, 1220, 646, 2, COL_TEXT_DIM,
	                      "Tactil o VOL+/VOL- para mover  |  POWER para seleccionar");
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
		int y0 = 162 + i * 58;
		ctx.rects[i] = (ui_rect_t){ 96, y0, 1184, y0 + 50 };
		en[i] = (!scan->is_pure_gpt) && scan->items[i].selectable;
		if (en[i] && first_valid < 0)
			first_valid = i;
	}

	ctx.idx_rescan = n;
	ctx.idx_back   = n + 1;
	ctx.rects[ctx.idx_rescan] = (ui_rect_t){ 210, 574,  570, 632 };
	ctx.rects[ctx.idx_back]   = (ui_rect_t){ 710, 574, 1070, 632 };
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

	ui_draw_backdrop(c->emummc, batt_pct, charging, 222);
	_draw_panel(130, 96, 1150, 632, COL_AMBER);

	ui_draw_text_centered(130, 1150, 120, 3, COL_AMBER, "CONFIRMAR CREACION DE EMUMMC");
	ui_fill_rect(190, 158, 1090, 160, COL_BORDER_DIM);

	char gb_str[20];
	_format_gb_from_sct(cand->size_sct, gb_str);

	char line1[80];
	if (cand->is_unallocated)
		s_printf(line1, "Destino: Espacio sin asignar -> Nueva PART %d (%s)", (int)cand->mbr_idx, gb_str);
	else
		s_printf(line1, "Destino: %s (%s)  |  Inicio LBA: 0x%08X", cand->title, gb_str, cand->start_sct);

	char line2[80];
	s_printf(line2, "Carpeta: emuMMC/RAW%d  |  Modo: %s",
	         (int)cand->mbr_idx,
	         cand->resized_cnt ? "Redimensionada (USER FAT32)" : "FULL (Completa 1:1)");

	ui_fill_rect(180, 184, 1100, 424, COL_BG_BOX);
	ui_draw_rect_outline(180, 184, 1100, 424, 2, COL_CYAN, 175);

	ui_draw_text_centered(180, 1100, 206, 2, COL_TEXT_HI, line1);
	ui_draw_text_centered(180, 1100, 238, 2, cand->resized_cnt ? COL_AMBER : COL_GREEN, line2);

	ui_fill_rect(220, 274, 1060, 276, COL_BORDER_DIM);

	ui_draw_text_centered(180, 1100, 294, 2, COL_TEXT_MID,
	                      "Se escribira la emuMMC en la particion elegida y quedara");
	ui_draw_text_centered(180, 1100, 322, 2, COL_TEXT_MID,
	                      "habilitada automaticamente al finalizar (emuMMC ON).");
	if (cand->resized_cnt)
	{
		ui_draw_text_centered(180, 1100, 356, 2, COL_AMBER,
		                      "Modo Redimensionada: USER se formatea limpia (BIS FAT32).");
	}
	else
	{
		ui_draw_text_centered(180, 1100, 356, 2, COL_GREEN,
		                      "Modo FULL: se clonara toda la eMMC (puede tardar 10-15 min).");
	}
	ui_draw_text_centered(180, 1100, 388, 2, COL_CYAN,
	                      "Tu particion de StratosNX y tu sysMMC NO se modifican.");

	_draw_button(&c->btns[0], "INICIAR CREACION", COL_GREEN, focused == 0, pressed == 0, false);
	_draw_button(&c->btns[1], "VOLVER",           COL_RED,   focused == 1, pressed == 1, false);

	ui_draw_text_centered(130, 1150, 586, 2, COL_TEXT_DIM,
	                      "Tactil o VOL+/VOL- para mover  |  POWER para confirmar");
	ui_present();
}

static bool _screen_confirm_target(const stratos_emummc_state_t *emummc,
                                   const emummc_part_candidate_t *cand,
                                   bool touch_ok, int *batt_pct, bool *charging)
{
	confirm_target_ctx_t ctx;
	ctx.emummc  = emummc;
	ctx.cand    = cand;
	ctx.btns[0] = (ui_rect_t){ 210, 468,  610, 542 };
	ctx.btns[1] = (ui_rect_t){ 670, 468, 1070, 542 };

	static const bool en[2] = { true, true };
	int sel = _run_modal_loop(ctx.btns, en, 2, 0, touch_ok, batt_pct, charging,
	                          _render_confirm_target, &ctx);
	return (sel == 0);
}

/* =========================================================================
 * Screen 3: Live Progress Renderer & Cancel Callback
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
} progress_ui_ctx_t;

static void _draw_step_row(int y, int state, const char *text)
{
	/* state: 0=pending, 1=active, 2=done */
	const char *tag = (state == 2) ? "[OK]" : ((state == 1) ? "[>>]" : "[  ]");
	u32 tag_col = (state == 2) ? COL_GREEN : ((state == 1) ? COL_CYAN : COL_TEXT_DIM);
	u32 txt_col = (state == 2) ? COL_TEXT_MID : ((state == 1) ? COL_TEXT_HI : COL_TEXT_DIM);

	ui_draw_text(168, y, 2, tag_col, tag);
	ui_draw_text(244, y, 2, txt_col, text);
}

static int _step_state(emummc_step_t cur, emummc_step_t target)
{
	if (cur > target)  return 2;
	if (cur == target) return 1;
	return 0;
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

	ui_draw_backdrop(c->emummc, *c->batt_pct, *c->charging, 226);
	_draw_panel(100, 68, 1180, 662, COL_CYAN);

	ui_draw_text_centered(100, 1180, 88, 3, COL_CYAN, "CREANDO EMUMMC...");

	char gb_str[20];
	_format_gb_from_sct(c->cand->size_sct, gb_str);
	char hdr_sub[96];
	s_printf(hdr_sub, "Destino: emuMMC/RAW%d  |  %s (%s)",
	         (int)c->cand->mbr_idx,
	         prog->is_resized ? "Redimensionada" : "FULL Completa",
	         gb_str);
	ui_draw_text_centered(100, 1180, 126, 2, COL_TEXT_MID, hdr_sub);
	ui_fill_rect(144, 154, 1136, 156, COL_BORDER_DIM);

	/* Step checklist */
	int y = 172;
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_INIT),
	               prog->is_resized ? "Preparar eMMC y derivar claves BIS"
	                                : "Inicializar eMMC interna");
	y += 32;
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_CLEAR_HDR),
	               "Limpiar cabecera de seguridad (16 MB)");
	y += 32;
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_BOOT0),
	               "Copiar particion BOOT0 (4 MB)");
	y += 32;
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_BOOT1),
	               "Copiar particion BOOT1 (4 MB)");
	y += 32;
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_GPP),
	               prog->is_resized ? "Copiar particiones del sistema (GPP hasta USER)"
	                                : "Copiar GPP completo de la eMMC");
	y += 32;
	if (prog->is_resized)
	{
		int fmt_st = (prog->step > EMUMMC_STEP_WRITE_GPT) ? 2
		           : ((prog->step >= EMUMMC_STEP_FORMAT_USER) ? 1 : 0);
		_draw_step_row(y, fmt_st,
		               "Formatear USER (FAT32 BIS) y actualizar GPT/MBR");
		y += 32;
	}
	_draw_step_row(y, _step_state(prog->step, EMUMMC_STEP_SAVE_CFG),
	               "Guardar raw_based y habilitar emuMMC (ON)");

	/* Detail message */
	ui_draw_text_centered(120, 1160, 412, 2, COL_TEXT_HI, prog->detail);

	/* Neon progress bar */
	int bx0 = 152, by0 = 446, bx1 = 1128, by1 = 494;
	ui_fill_rect(bx0, by0, bx1, by1, COL_BG_BOX);
	ui_draw_rect_outline(bx0, by0, bx1, by1, 2, COL_CYAN, 230);

	int inner_w = (bx1 - bx0) - 8;
	int fill_w  = (int)((inner_w * (int)prog->overall_pct) / 100);
	if (fill_w > 0)
	{
		u32 bar_col = (prog->overall_pct >= 100u) ? COL_GREEN : COL_CYAN;
		ui_fill_rect(bx0 + 4, by0 + 4, bx0 + 4 + fill_w, by1 - 4, bar_col);
		/* Subtle top highlight strip */
		ui_blend_rect(bx0 + 4, by0 + 4, bx0 + 4 + fill_w, by0 + 12, 0xFFFFFFFF, 70);
	}

	char pct_str[16];
	s_printf(pct_str, "%d%%", (int)prog->overall_pct);
	ui_draw_text_centered(bx0, bx1, by0 + 16, 2,
	                      (prog->overall_pct > 52u) ? 0xFF041018 : COL_TEXT_HI, pct_str);

	/* Live throughput & time telemetry */
	u32 sec_tot = prog->elapsed_ms / 1000u;
	u32 mins    = sec_tot / 60u;
	u32 secs    = sec_tot % 60u;
	u32 mb_s_w  = prog->speed_kbs / 1024u;
	u32 mb_s_d  = ((prog->speed_kbs % 1024u) * 10u) / 1024u;

	char stats[96];
	if (prog->total_mb > 0)
	{
		s_printf(stats, "Progreso: %d / %d MB  |  Vel: %d.%d MB/s  |  Tiempo: %02dm %02ds",
		         (int)prog->copied_mb, (int)prog->total_mb,
		         (int)mb_s_w, (int)mb_s_d, (int)mins, (int)secs);
	}
	else
	{
		s_printf(stats, "Tiempo transcurrido: %02dm %02ds", (int)mins, (int)secs);
	}
	ui_draw_text_centered(120, 1160, 514, 2, COL_TEXT_MID, stats);

	if (can_cancel)
	{
		_draw_button(&c->cancel_btn, "CANCELAR (o VOL+ y VOL-)", COL_RED,
		             cancel_req, cancel_req, false);
	}
	else
	{
		ui_draw_text_centered(120, 1160, 586, 2, COL_AMBER,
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

	u32 accent = r->ok ? COL_GREEN : (r->cancelled ? COL_AMBER : COL_RED);

	ui_draw_backdrop(c->emummc, batt_pct, charging, 220);
	_draw_panel(140, 110, 1140, 616, accent);

	if (r->ok)
	{
		ui_draw_text_centered(140, 1140, 138, 3, COL_GREEN, "EMUMMC CREADA Y HABILITADA!");
		ui_fill_rect(210, 178, 1070, 180, COL_BORDER_DIM);

		ui_fill_rect(200, 206, 1080, 424, COL_BG_BOX);
		ui_draw_rect_outline(200, 206, 1080, 424, 2, COL_GREEN, 180);

		char l1[96], l2[96], l3[96], gb_str[20];
		_format_gb_from_mb(r->emummc_mb, gb_str);
		s_printf(l1, "Ruta: %s   |   Sector: 0x%08X", r->path, r->sector_start);
		s_printf(l2, "Modo: %s (%s)   |   Estado: ON",
		         r->is_resized ? "Redimensionada" : "FULL Completa", gb_str);
		s_printf(l3, "Tiempo total: %02dm %02ds",
		         (int)(r->elapsed_s / 60u), (int)(r->elapsed_s % 60u));

		ui_draw_text_centered(200, 1080, 232, 2, COL_TEXT_HI,  l1);
		ui_draw_text_centered(200, 1080, 268, 2, COL_CYAN,     l2);
		ui_draw_text_centered(200, 1080, 304, 2, COL_TEXT_MID, l3);
		ui_draw_text_centered(200, 1080, 362, 2, COL_GREEN,
		                      "Lista para usar! Inicia Atmosphere para entrar en emuMMC.");

		_draw_button(&c->ok_btn, "CONTINUAR AL MENU", COL_GREEN,
		             focused == 0, pressed == 0, false);
	}
	else
	{
		ui_draw_text_centered(140, 1140, 138, 3, accent,
		                      r->cancelled ? "CREACION CANCELADA" : "ERROR AL CREAR EMUMMC");
		ui_fill_rect(210, 178, 1070, 180, COL_BORDER_DIM);

		ui_fill_rect(200, 214, 1080, 412, COL_BG_BOX);
		ui_draw_rect_outline(200, 214, 1080, 412, 2, accent, 190);

		ui_draw_text_centered(200, 1080, 254, 2, COL_TEXT_HI,
		                      r->err_msg[0] ? r->err_msg : "No se pudo completar la operacion.");
		ui_draw_text_centered(200, 1080, 316, 2, COL_TEXT_MID,
		                      "Tu particion de StratosNX y tu sysMMC siguen intactas.");
		ui_draw_text_centered(200, 1080, 352, 2, COL_TEXT_DIM,
		                      "Puedes volver a intentarlo desde el boton emuMMC.");

		_draw_button(&c->ok_btn, "VOLVER AL MENU", accent,
		             focused == 0, pressed == 0, false);
	}

	ui_draw_text_centered(140, 1140, 572, 2, COL_TEXT_DIM,
	                      "Toca el boton o pulsa POWER para continuar");
	ui_present();
}

static void _screen_result(const stratos_emummc_state_t *emummc,
                           const emummc_create_result_t *res,
                           bool touch_ok, int *batt_pct, bool *charging)
{
	result_ctx_t ctx;
	ctx.emummc = emummc;
	ctx.res    = res;
	ctx.ok_btn = (ui_rect_t){ 400, 468, 880, 542 };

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
		ui_draw_backdrop(emummc, *batt_pct, *charging, 222);
		_draw_panel(260, 260, 1020, 460, COL_CYAN);
		ui_draw_text_centered(260, 1020, 316, 2, COL_CYAN, "Escaneando particiones de la microSD...");
		ui_draw_text_centered(260, 1020, 358, 2, COL_TEXT_MID, "Comprobando tabla MBR, eMMC y espacio libre");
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

		progress_ui_ctx_t pctx;
		memset(&pctx, 0, sizeof(pctx));
		pctx.emummc       = emummc;
		pctx.cand         = chosen;
		pctx.touch_ok     = touch_ok;
		pctx.batt_pct     = batt_pct;
		pctx.charging     = charging;
		pctx.last_batt_ms = get_tmr_ms();
		pctx.cancel_btn   = (ui_rect_t){ 390, 568, 890, 624 };

		emummc_create_result_t res;
		bool created = emummc_create_raw(chosen, _progress_cb, &pctx, &res);

		if (created)
			emummc_cfg_load(emummc);

		/* Step 4: Show final summary / error screen. */
		_screen_result(emummc, &res, touch_ok, batt_pct, charging);
		return created;
	}
}
