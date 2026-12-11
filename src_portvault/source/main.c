#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "pv_types.h"
#include "pv_storage.h"
#include "pv_transfer.h"
#include "pv_ui.h"

#define PV_VISIBLE_ROWS 7

typedef struct {
    PvScanStatus   status;
    Thread         thread;
    bool           thread_created;
    bool           is_hotplug_scan;
    bool           scan_sd;
    bool           scan_usb;
    bool           force_fresh_meta;
    PvFilterMode   req_filter;
    u32            req_usb_idx;
    PvRawCatalog  *staging_sd_cat;
    PvRawCatalog  *staging_usb_cat;
    PvStoragePane *staging_sd_pane;
    PvStoragePane *staging_usb_pane;
} PvAsyncScanner;

static void clamp_selection(PvUiContext *ui, PvSide side, u32 app_count) {
    if (app_count == 0) {
        ui->sel_idx[side] = 0;
        ui->scroll_idx[side] = 0;
        return;
    }
    if (ui->sel_idx[side] >= (int)app_count) ui->sel_idx[side] = (int)app_count - 1;
    if (ui->sel_idx[side] < 0) ui->sel_idx[side] = 0;

    if (ui->sel_idx[side] < ui->scroll_idx[side]) {
        ui->scroll_idx[side] = ui->sel_idx[side];
    } else if (ui->sel_idx[side] >= ui->scroll_idx[side] + PV_VISIBLE_ROWS) {
        ui->scroll_idx[side] = ui->sel_idx[side] - PV_VISIBLE_ROWS + 1;
    }
    int max_scroll = (int)app_count - PV_VISIBLE_ROWS;
    if (max_scroll < 0) max_scroll = 0;
    if (ui->scroll_idx[side] > max_scroll) ui->scroll_idx[side] = max_scroll;
    if (ui->scroll_idx[side] < 0) ui->scroll_idx[side] = 0;
}

static void usb_scan_worker(void *arg) {
    PvAsyncScanner *sc = (PvAsyncScanner *)arg;
    u32 usb_cnt = pv_storage_get_usb_count();
    u32 use_usb_idx = (usb_cnt > 0 && sc->req_usb_idx < usb_cnt) ? sc->req_usb_idx : 0;

    pv_storage_scan_usb_catalog(sc->staging_usb_cat, use_usb_idx, &sc->status);
    pv_storage_apply_filter(sc->staging_usb_cat, sc->staging_usb_pane, sc->req_filter, sc->force_fresh_meta);

    mutexLock(&sc->status.lock);
    sc->status.usb_active = false;
    sc->status.usb_ready  = true;
    mutexUnlock(&sc->status.lock);
}

static void scan_coordinator(void *arg) {
    PvAsyncScanner *sc = (PvAsyncScanner *)arg;

    /* Heavy backend initialization runs here on worker thread so frame 1 renders immediately */
    if (!pv_storage_is_inited()) {
        mutexLock(&sc->status.lock);
        if (sc->scan_sd)  snprintf(sc->status.sd_stage,  sizeof(sc->status.sd_stage),  "Montando microSD...");
        if (sc->scan_usb) snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Detectando USB...");
        mutexUnlock(&sc->status.lock);
        pv_storage_init_backends();
    } else if (sc->scan_usb) {
        mutexLock(&sc->status.lock);
        snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Sincronizando volumenes USB...");
        mutexUnlock(&sc->status.lock);
        pv_storage_sync_mounts();
    }

    /* Launch USB scan in parallel with microSD scan when both are requested */
    Thread usb_thread;
    bool usb_thread_started = false;
    if (sc->scan_usb && sc->scan_sd) {
        if (R_SUCCEEDED(threadCreate(&usb_thread, usb_scan_worker, sc, NULL, 0x40000, 0x2C, -2))) {
            if (R_SUCCEEDED(threadStart(&usb_thread))) {
                usb_thread_started = true;
            } else {
                threadClose(&usb_thread);
            }
        }
    }

    if (sc->scan_sd) {
        pv_storage_scan_sd_catalog(sc->staging_sd_cat, &sc->status);
        pv_storage_apply_filter(sc->staging_sd_cat, sc->staging_sd_pane, sc->req_filter, sc->force_fresh_meta);

        mutexLock(&sc->status.lock);
        sc->status.sd_active = false;
        sc->status.sd_ready  = true;
        mutexUnlock(&sc->status.lock);
    }

    if (sc->scan_usb) {
        if (usb_thread_started) {
            threadWaitForExit(&usb_thread);
            threadClose(&usb_thread);
        } else {
            usb_scan_worker(sc);
        }
    }

    /* Flush any newly parsed NACP/icon entries to microSD cache once after both threads finish */
    pv_storage_flush_meta_cache();

    mutexLock(&sc->status.lock);
    sc->status.active        = false;
    sc->status.all_completed = true;
    mutexUnlock(&sc->status.lock);
}

static void start_async_scan(PvAsyncScanner *sc, PvUiContext *ui,
                             bool is_hotplug, bool do_sd, bool do_usb, bool force_fresh_meta) {
    if (sc->thread_created) return;
    if (!do_sd && !do_usb) return;

    sc->req_filter       = ui->filter_mode;
    sc->req_usb_idx      = ui->usb_idx;
    sc->is_hotplug_scan  = is_hotplug;
    sc->scan_sd          = do_sd;
    sc->scan_usb         = do_usb;
    sc->force_fresh_meta = force_fresh_meta;

    mutexLock(&sc->status.lock);
    sc->status.active        = true;
    sc->status.all_completed = false;
    if (do_sd) {
        sc->status.sd_active  = true;
        sc->status.sd_ready   = false;
        sc->status.sd_scanned = 0;
        sc->status.sd_total   = 0;
        snprintf(sc->status.sd_stage, sizeof(sc->status.sd_stage), "Iniciando escaneo microSD...");
        sc->status.sd_item[0] = '\0';
    }
    if (do_usb) {
        sc->status.usb_active  = true;
        sc->status.usb_ready   = false;
        sc->status.usb_scanned = 0;
        sc->status.usb_total   = 0;
        snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Iniciando escaneo USB...");
        sc->status.usb_item[0] = '\0';
    }
    mutexUnlock(&sc->status.lock);

    Result rc = threadCreate(&sc->thread, scan_coordinator, sc, NULL, 0x40000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) {
        if (R_SUCCEEDED(threadStart(&sc->thread))) {
            sc->thread_created = true;
            return;
        }
        threadClose(&sc->thread);
    }

    /* Fallback synchronous if thread creation ever fails */
    scan_coordinator(sc);
}

static void poll_async_scan_progress(PvAsyncScanner *sc, PvUiContext *ui,
                                     PvRawCatalog *live_sd_cat, PvRawCatalog *live_usb_cat,
                                     PvStoragePane *sd_pane, PvStoragePane *usb_pane,
                                     bool *prev_usb_avail) {
    bool sd_ready = false;
    bool usb_ready = false;
    bool all_done = false;

    mutexLock(&sc->status.lock);
    if (sc->status.sd_ready) {
        sd_ready = true;
        sc->status.sd_ready = false;
    }
    if (sc->status.usb_ready) {
        usb_ready = true;
        sc->status.usb_ready = false;
    }
    if (sc->status.all_completed && !sc->status.active) {
        all_done = true;
        sc->status.all_completed = false;
    }
    mutexUnlock(&sc->status.lock);

    if (sd_ready) {
        memcpy(live_sd_cat, sc->staging_sd_cat, sizeof(PvRawCatalog));
        memcpy(sd_pane, sc->staging_sd_pane, sizeof(PvStoragePane));
        if (ui->usb_has_scanned) {
            pv_storage_cross_check_catalogs(sd_pane, live_sd_cat, usb_pane, live_usb_cat);
        }
        pv_ui_rebuild_icons(ui, PV_SIDE_SD, sd_pane);
        clamp_selection(ui, PV_SIDE_SD, sd_pane->app_count);
        ui->sd_has_scanned = true;
    }

    if (usb_ready) {
        memcpy(live_usb_cat, sc->staging_usb_cat, sizeof(PvRawCatalog));
        memcpy(usb_pane, sc->staging_usb_pane, sizeof(PvStoragePane));
        u32 usb_cnt = pv_storage_get_usb_count();
        if (usb_cnt == 0) ui->usb_idx = 0;
        else if (ui->usb_idx >= usb_cnt) ui->usb_idx = 0;

        if (ui->sd_has_scanned) {
            pv_storage_cross_check_catalogs(sd_pane, live_sd_cat, usb_pane, live_usb_cat);
        }
        pv_ui_rebuild_icons(ui, PV_SIDE_USB, usb_pane);
        clamp_selection(ui, PV_SIDE_USB, usb_pane->app_count);
        ui->usb_has_scanned = true;

        if (sc->is_hotplug_scan) {
            if (usb_pane->available && !(*prev_usb_avail)) {
                char msg[160];
                snprintf(msg, sizeof(msg), "USB montado: %s [%s]", usb_pane->mount_root, usb_pane->fs_type_str);
                pv_ui_show_toast(ui, msg, 3000);
            } else if (!usb_pane->available && (*prev_usb_avail)) {
                pv_ui_show_toast(ui, "Unidad USB desconectada.", 2800);
                if (ui->modal == PV_MODAL_CONFIRM) ui->modal = PV_MODAL_NONE;
            }
        }
        *prev_usb_avail = usb_pane->available;
    }

    if (all_done) {
        if (sc->thread_created) {
            threadWaitForExit(&sc->thread);
            threadClose(&sc->thread);
            sc->thread_created = false;
        }
        if (ui->sd_has_scanned && ui->usb_has_scanned) {
            pv_storage_cross_check_catalogs(sd_pane, live_sd_cat, usb_pane, live_usb_cat);
            ui->has_scanned_once = true;
        }
    }
}

static bool is_scanning(PvAsyncScanner *sc) {
    mutexLock(&sc->status.lock);
    bool a = sc->status.active;
    mutexUnlock(&sc->status.lock);
    return a;
}

static bool is_side_ready_for_browse(PvAsyncScanner *sc, const PvUiContext *ui, PvSide side) {
    mutexLock(&sc->status.lock);
    bool side_busy = (side == PV_SIDE_SD) ? sc->status.sd_active : sc->status.usb_active;
    mutexUnlock(&sc->status.lock);
    bool has_scanned = (side == PV_SIDE_SD) ? ui->sd_has_scanned : ui->usb_has_scanned;
    return (has_scanned && !side_busy);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    Result rc = plInitialize(PlServiceType_User);
    if (R_FAILED(rc)) return 1;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    /* Allocate large structs on heap to keep stack light */
    PvRawCatalog    *live_sd_cat   = (PvRawCatalog *)calloc(1, sizeof(PvRawCatalog));
    PvRawCatalog    *live_usb_cat  = (PvRawCatalog *)calloc(1, sizeof(PvRawCatalog));
    PvRawCatalog    *stage_sd_cat  = (PvRawCatalog *)calloc(1, sizeof(PvRawCatalog));
    PvRawCatalog    *stage_usb_cat = (PvRawCatalog *)calloc(1, sizeof(PvRawCatalog));
    PvStoragePane   *sd_pane       = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvStoragePane   *usb_pane      = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvStoragePane   *stage_sd      = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvStoragePane   *stage_usb     = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvTransferState *transfer      = (PvTransferState *)calloc(1, sizeof(PvTransferState));
    PvUiContext     *ui            = (PvUiContext *)calloc(1, sizeof(PvUiContext));
    PvAsyncScanner  *scanner       = (PvAsyncScanner *)calloc(1, sizeof(PvAsyncScanner));

    if (!live_sd_cat || !live_usb_cat || !stage_sd_cat || !stage_usb_cat ||
        !sd_pane || !usb_pane || !stage_sd || !stage_usb || !transfer || !ui || !scanner) {
        free(live_sd_cat); free(live_usb_cat); free(stage_sd_cat); free(stage_usb_cat);
        free(sd_pane); free(usb_pane); free(stage_sd); free(stage_usb);
        free(transfer); free(ui); free(scanner);
        plExit();
        return 1;
    }

    scanner->staging_sd_cat   = stage_sd_cat;
    scanner->staging_usb_cat  = stage_usb_cat;
    scanner->staging_sd_pane  = stage_sd;
    scanner->staging_usb_pane = stage_usb;
    mutexInit(&scanner->status.lock);

    /* 1. Initialize lightweight storage locks & UI first so frame 1 renders with 0 blocking! */
    pv_storage_init_early();
    if (!pv_ui_init(ui)) {
        free(live_sd_cat); free(live_usb_cat); free(stage_sd_cat); free(stage_usb_cat);
        free(sd_pane); free(usb_pane); free(stage_sd); free(stage_usb);
        free(transfer); free(ui); free(scanner);
        plExit();
        return 1;
    }

    pv_transfer_init(transfer);

    /* 2. Launch parallel SD + USB backend init & scan immediately while main loop runs at 60 FPS */
    start_async_scan(scanner, ui, false, true, true, false);
    bool prev_usb_avail = false;

    u64 hold_start_tick = 0;
    u64 last_repeat_tick = 0;
    u64 tick_freq = armGetSystemTickFreq();
    bool prev_touching = false;

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);

        /* Collect per-pane progressive results as soon as either SD or USB completes */
        poll_async_scan_progress(scanner, ui, live_sd_cat, live_usb_cat, sd_pane, usb_pane, &prev_usb_avail);
        bool scan_busy = is_scanning(scanner);

        /* Poll USB hot-plug changes when idle (only re-scans USB, never wastes time re-scanning SD!) */
        if (!scan_busy && ui->modal != PV_MODAL_PROGRESS && pv_storage_poll_usb_changed()) {
            start_async_scan(scanner, ui, true, false, true, false);
            scan_busy = true;
        }

        if (ui->modal == PV_MODAL_PROGRESS) {
            if (kDown & HidNpadButton_B) {
                pv_transfer_request_cancel(transfer);
            }
            if (!pv_transfer_is_running(transfer)) {
                pv_transfer_join_if_done(transfer);

                PvTransferPhase final_phase;
                char err_copy[256];
                char status_copy[256];
                char app_copy[PV_NAME_MAX];
                mutexLock(&transfer->lock);
                final_phase = transfer->phase;
                snprintf(err_copy, sizeof(err_copy), "%.255s", transfer->error_msg);
                snprintf(status_copy, sizeof(status_copy), "%.255s", transfer->status_msg);
                snprintf(app_copy, sizeof(app_copy), "%.255s", transfer->app_name);
                mutexUnlock(&transfer->lock);

                start_async_scan(scanner, ui, false, true, true, false);

                if (final_phase == PV_PHASE_DONE) {
                    char body[384];
                    snprintf(body, sizeof(body), "%.180s: %.190s", app_copy, status_copy);
                    pv_ui_show_result(ui, false, "Transferencia completada", body);
                } else if (final_phase == PV_PHASE_CANCELLED) {
                    pv_ui_show_result(ui, false, "Transferencia cancelada",
                                      "La operacion se cancelo de forma segura. El origen permanece intacto.");
                } else {
                    pv_ui_show_result(ui, true, "Error en la transferencia",
                                      err_copy[0] ? err_copy : "Ocurrio un error durante la copia.");
                }
            }
        } else if (ui->modal == PV_MODAL_RESULT) {
            if (kDown & (HidNpadButton_A | HidNpadButton_B)) {
                ui->modal = PV_MODAL_NONE;
            }
        } else if (ui->modal == PV_MODAL_CONFIRM) {
            if (kDown & HidNpadButton_B) {
                ui->modal = PV_MODAL_NONE;
            } else if (kDown & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                ui->confirm_btn = (ui->confirm_btn == 0) ? 1 : 0;
            } else if (kDown & HidNpadButton_A) {
                if (ui->confirm_btn == 1) {
                    ui->modal = PV_MODAL_NONE;
                } else if (ui->validation.can_transfer) {
                    const PvStoragePane *src_p = (ui->active_side == PV_SIDE_SD) ? sd_pane : usb_pane;
                    const PvStoragePane *dst_p = (ui->active_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                    int sel = ui->sel_idx[ui->active_side];
                    if (sel >= 0 && sel < (int)src_p->app_count) {
                        if (pv_transfer_start(transfer, &src_p->apps[sel], ui->active_side,
                                              src_p, dst_p, PV_TRANSFER_MOVE, ui->validation.dest_exists)) {
                            ui->modal = PV_MODAL_PROGRESS;
                        } else {
                            pv_ui_show_result(ui, true, "No se pudo iniciar",
                                              "Error al iniciar el hilo de transferencia.");
                        }
                    }
                } else {
                    pv_ui_show_toast(ui, "Transferencia bloqueada: revisa las validaciones en rojo.", 2500);
                }
            }
        } else {
            /* Main dual-pane navigation */
            if (kDown & HidNpadButton_Plus) {
                break;
            }

            /* Allow immediate browsing on whichever pane has already loaded */
            if (kDown & HidNpadButton_AnyLeft) {
                ui->active_side = PV_SIDE_SD;
            } else if (kDown & HidNpadButton_AnyRight) {
                ui->active_side = PV_SIDE_USB;
            }

            if (is_side_ready_for_browse(scanner, ui, ui->active_side)) {
                bool move_up = (kDown & HidNpadButton_AnyUp) != 0;
                bool move_dn = (kDown & HidNpadButton_AnyDown) != 0;
                bool held_dir = ((kHeld & HidNpadButton_AnyUp) || (kHeld & HidNpadButton_AnyDown));
                if (move_up || move_dn) {
                    hold_start_tick = armGetSystemTick();
                    last_repeat_tick = hold_start_tick;
                } else if (held_dir) {
                    u64 now = armGetSystemTick();
                    if ((now - hold_start_tick) > (tick_freq * 320 / 1000) &&
                        (now - last_repeat_tick) > (tick_freq * 75 / 1000)) {
                        move_up = (kHeld & HidNpadButton_AnyUp) != 0;
                        move_dn = (kHeld & HidNpadButton_AnyDown) != 0;
                        last_repeat_tick = now;
                    }
                }

                const PvStoragePane *cur_pane = (ui->active_side == PV_SIDE_SD) ? sd_pane : usb_pane;
                if (move_up && cur_pane->app_count > 0) {
                    ui->sel_idx[ui->active_side]--;
                    clamp_selection(ui, ui->active_side, cur_pane->app_count);
                } else if (move_dn && cur_pane->app_count > 0) {
                    ui->sel_idx[ui->active_side]++;
                    clamp_selection(ui, ui->active_side, cur_pane->app_count);
                }

                if (kDown & HidNpadButton_A) {
                    if (scan_busy) {
                        pv_ui_show_toast(ui, "Espera un instante a que termine el escaneo...", 1800);
                    } else if (cur_pane->available && cur_pane->app_count > 0) {
                        const PvStoragePane *dst_pane = (ui->active_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                        int sel = ui->sel_idx[ui->active_side];
                        pv_validate_transfer(&cur_pane->apps[sel], cur_pane, dst_pane, &ui->validation);
                        ui->confirm_btn = ui->validation.can_transfer ? 0 : 1;
                        ui->modal = PV_MODAL_CONFIRM;
                    }
                }
            }

            if (!scan_busy) {
                if (kDown & HidNpadButton_X) {
                    start_async_scan(scanner, ui, false, true, true, true);
                }

                if (kDown & HidNpadButton_Y) {
                    if (usb_pane->available) {
                        if (pv_storage_eject_usb(ui->usb_idx)) {
                            memset(live_usb_cat, 0, sizeof(*live_usb_cat));
                            memset(usb_pane, 0, sizeof(*usb_pane));
                            pv_storage_cross_check_catalogs(sd_pane, live_sd_cat, usb_pane, live_usb_cat);
                            pv_ui_rebuild_icons(ui, PV_SIDE_USB, usb_pane);
                            prev_usb_avail = false;
                            pv_ui_show_result(ui, false, "USB desmontado",
                                              "Se cerraron todos los archivos abiertos en la unidad USB.");
                        } else {
                            pv_ui_show_toast(ui, "No se pudo desmontar la unidad USB.", 2500);
                        }
                    } else {
                        pv_ui_show_toast(ui, "No hay ninguna unidad USB montada.", 2000);
                    }
                }

                /* Instant in-RAM filter switching (ZERO directory rescan!) */
                if (kDown & HidNpadButton_Minus) {
                    ui->filter_mode = (PvFilterMode)(((int)ui->filter_mode + 1) % 4);
                    pv_storage_apply_filter(live_sd_cat, sd_pane, ui->filter_mode, false);
                    pv_storage_apply_filter(live_usb_cat, usb_pane, ui->filter_mode, false);
                    pv_storage_cross_check_catalogs(sd_pane, live_sd_cat, usb_pane, live_usb_cat);
                    pv_storage_flush_meta_cache();
                    pv_ui_rebuild_icons(ui, PV_SIDE_SD, sd_pane);
                    pv_ui_rebuild_icons(ui, PV_SIDE_USB, usb_pane);
                    clamp_selection(ui, PV_SIDE_SD, sd_pane->app_count);
                    clamp_selection(ui, PV_SIDE_USB, usb_pane->app_count);

                    char msg[128];
                    snprintf(msg, sizeof(msg), "Filtro actualizado: %s", pv_filter_label(ui->filter_mode));
                    pv_ui_show_toast(ui, msg, 2000);
                }

                if (kDown & (HidNpadButton_L | HidNpadButton_R)) {
                    u32 cnt = pv_storage_get_usb_count();
                    if (cnt > 1) {
                        if (kDown & HidNpadButton_R) ui->usb_idx = (ui->usb_idx + 1) % cnt;
                        else ui->usb_idx = (ui->usb_idx + cnt - 1) % cnt;
                        /* Only rescan USB when switching USB drives */
                        start_async_scan(scanner, ui, false, false, true, false);
                    }
                }
            }

            HidTouchScreenState touch = {0};
            if (hidGetTouchScreenStates(&touch, 1) && touch.count > 0) {
                if (!prev_touching) {
                    int tx = (int)touch.touches[0].x;
                    int ty = (int)touch.touches[0].y;
                    if (ty >= 78 && ty <= 654) {
                        PvSide tapped_side = (tx < 640) ? PV_SIDE_SD : PV_SIDE_USB;
                        ui->active_side = tapped_side;
                        if (is_side_ready_for_browse(scanner, ui, tapped_side)) {
                            const PvStoragePane *tp = (tapped_side == PV_SIDE_SD) ? sd_pane : usb_pane;
                            if (tp->available && tp->app_count > 0 && ty >= 166) {
                                int vis = (ty - 166) / 70;
                                int idx = ui->scroll_idx[tapped_side] + vis;
                                if (vis >= 0 && vis < PV_VISIBLE_ROWS && idx < (int)tp->app_count) {
                                    if (ui->sel_idx[tapped_side] == idx) {
                                        if (scan_busy) {
                                            pv_ui_show_toast(ui, "Espera un instante a que termine el escaneo...", 1800);
                                        } else {
                                            const PvStoragePane *dp = (tapped_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                                            pv_validate_transfer(&tp->apps[idx], tp, dp, &ui->validation);
                                            ui->confirm_btn = ui->validation.can_transfer ? 0 : 1;
                                            ui->modal = PV_MODAL_CONFIRM;
                                        }
                                    } else {
                                        ui->sel_idx[tapped_side] = idx;
                                    }
                                }
                            }
                        }
                    }
                }
                prev_touching = true;
            } else {
                prev_touching = false;
            }
        }

        pv_ui_render(ui, sd_pane, usb_pane, pv_storage_get_usb_count(), &scanner->status, transfer);
    }

    if (scanner->thread_created) {
        threadWaitForExit(&scanner->thread);
        threadClose(&scanner->thread);
    }

    pv_transfer_exit(transfer);
    pv_ui_exit(ui);
    pv_storage_exit();

    free(live_sd_cat);
    free(live_usb_cat);
    free(stage_sd_cat);
    free(stage_usb_cat);
    free(sd_pane);
    free(usb_pane);
    free(stage_sd);
    free(stage_usb);
    free(transfer);
    free(ui);
    free(scanner);
    plExit();
    return 0;
}
