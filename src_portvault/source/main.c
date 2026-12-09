#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "pv_types.h"
#include "pv_storage.h"
#include "pv_transfer.h"
#include "pv_ui.h"

#define PV_VISIBLE_ROWS 7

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

static void rescan_all(PvUiContext *ui, PvStoragePane *sd_pane, PvStoragePane *usb_pane) {
    u32 usb_cnt = pv_storage_get_usb_count();
    if (usb_cnt == 0) {
        ui->usb_idx = 0;
    } else if (ui->usb_idx >= usb_cnt) {
        ui->usb_idx = 0;
    }

    pv_storage_scan_sd(sd_pane, ui->filter_mode);
    pv_storage_scan_usb(usb_pane, ui->usb_idx, ui->filter_mode);
    pv_storage_cross_check(sd_pane, usb_pane);

    pv_ui_rebuild_icons(ui, PV_SIDE_SD, sd_pane);
    pv_ui_rebuild_icons(ui, PV_SIDE_USB, usb_pane);

    clamp_selection(ui, PV_SIDE_SD, sd_pane->app_count);
    clamp_selection(ui, PV_SIDE_USB, usb_pane->app_count);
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

    /* Allocate large pane structs on heap to avoid overflowing main stack */
    PvStoragePane *sd_pane  = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvStoragePane *usb_pane = (PvStoragePane *)calloc(1, sizeof(PvStoragePane));
    PvTransferState *transfer = (PvTransferState *)calloc(1, sizeof(PvTransferState));
    PvUiContext *ui = (PvUiContext *)calloc(1, sizeof(PvUiContext));

    if (!sd_pane || !usb_pane || !transfer || !ui) {
        free(sd_pane); free(usb_pane); free(transfer); free(ui);
        plExit();
        return 1;
    }

    pv_transfer_init(transfer);
    bool usb_ok = pv_storage_init();

    if (!pv_ui_init(ui)) {
        pv_storage_exit();
        pv_transfer_exit(transfer);
        free(sd_pane); free(usb_pane); free(transfer); free(ui);
        plExit();
        return 1;
    }

    if (!usb_ok) {
        pv_ui_show_toast(ui, "Aviso: No se pudo inicializar el host USB (libusbhsfs).", 4500);
    }

    rescan_all(ui, sd_pane, usb_pane);
    bool prev_usb_avail = usb_pane->available;

    /* Key repeat state for Up/Down */
    u64 hold_start_tick = 0;
    u64 last_repeat_tick = 0;
    u64 tick_freq = armGetSystemTickFreq();
    bool prev_touching = false;

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);

        /* Poll USB hot-plug changes when idle */
        if (ui->modal != PV_MODAL_PROGRESS && pv_storage_poll_usb_changed()) {
            rescan_all(ui, sd_pane, usb_pane);
            if (usb_pane->available && !prev_usb_avail) {
                char msg[160];
                snprintf(msg, sizeof(msg), "USB montado: %s [%s]", usb_pane->mount_root, usb_pane->fs_type_str);
                pv_ui_show_toast(ui, msg, 3000);
            } else if (!usb_pane->available && prev_usb_avail) {
                pv_ui_show_toast(ui, "Unidad USB desconectada.", 2800);
                if (ui->modal == PV_MODAL_CONFIRM) ui->modal = PV_MODAL_NONE;
            }
            prev_usb_avail = usb_pane->available;
        }

        /* Handle ongoing transfer completion */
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
                snprintf(err_copy, sizeof(err_copy), "%s", transfer->error_msg);
                snprintf(status_copy, sizeof(status_copy), "%s", transfer->status_msg);
                snprintf(app_copy, sizeof(app_copy), "%s", transfer->app_name);
                mutexUnlock(&transfer->lock);

                rescan_all(ui, sd_pane, usb_pane);
                prev_usb_avail = usb_pane->available;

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
            } else if (kDown & HidNpadButton_AnyLeft) {
                ui->confirm_btn = (ui->confirm_btn + 2) % 3;
            } else if (kDown & HidNpadButton_AnyRight) {
                ui->confirm_btn = (ui->confirm_btn + 1) % 3;
            } else if (kDown & HidNpadButton_A) {
                if (ui->confirm_btn == 2) {
                    ui->modal = PV_MODAL_NONE;
                } else if (ui->validation.can_transfer) {
                    const PvStoragePane *src_p = (ui->active_side == PV_SIDE_SD) ? sd_pane : usb_pane;
                    const PvStoragePane *dst_p = (ui->active_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                    int sel = ui->sel_idx[ui->active_side];
                    if (sel >= 0 && sel < (int)src_p->app_count) {
                        PvTransferMode mode = (ui->confirm_btn == 0) ? PV_TRANSFER_MOVE : PV_TRANSFER_COPY;
                        if (pv_transfer_start(transfer, &src_p->apps[sel], ui->active_side,
                                              src_p, dst_p, mode, ui->validation.dest_exists)) {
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

            if (kDown & HidNpadButton_AnyLeft) {
                ui->active_side = PV_SIDE_SD;
            } else if (kDown & HidNpadButton_AnyRight) {
                ui->active_side = PV_SIDE_USB;
            }

            /* Up/Down with smooth repeat */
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

            /* [A] Open transfer confirmation + validation modal */
            if (kDown & HidNpadButton_A) {
                if (cur_pane->available && cur_pane->app_count > 0) {
                    const PvStoragePane *dst_pane = (ui->active_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                    int sel = ui->sel_idx[ui->active_side];
                    pv_validate_transfer(&cur_pane->apps[sel], cur_pane, dst_pane, &ui->validation);
                    ui->confirm_btn = ui->validation.can_transfer ? 0 : 2;
                    ui->modal = PV_MODAL_CONFIRM;
                }
            }

            /* [X] Rescan both storages */
            if (kDown & HidNpadButton_X) {
                rescan_all(ui, sd_pane, usb_pane);
                pv_ui_show_toast(ui, "Almacenamientos re-escaneados.", 1800);
            }

            /* [Y] Safe eject USB */
            if (kDown & HidNpadButton_Y) {
                if (usb_pane->available) {
                    if (pv_storage_eject_usb(ui->usb_idx)) {
                        rescan_all(ui, sd_pane, usb_pane);
                        prev_usb_avail = usb_pane->available;
                        pv_ui_show_result(ui, false, "USB expulsado de forma segura",
                                          "Ya puedes desconectar fisicamente la unidad USB sin riesgo de corrupcion.");
                    } else {
                        pv_ui_show_toast(ui, "No se pudo desmontar la unidad USB.", 2500);
                    }
                } else {
                    pv_ui_show_toast(ui, "No hay ninguna unidad USB montada.", 2000);
                }
            }

            /* [-] Cycle minimum size filter */
            if (kDown & HidNpadButton_Minus) {
                ui->filter_mode = (PvFilterMode)(((int)ui->filter_mode + 1) % 4);
                rescan_all(ui, sd_pane, usb_pane);
                char msg[128];
                snprintf(msg, sizeof(msg), "Filtro actualizado: %s", pv_filter_label(ui->filter_mode));
                pv_ui_show_toast(ui, msg, 2200);
            }

            /* [L/R] Switch active USB partition when multiple mounted */
            if (kDown & (HidNpadButton_L | HidNpadButton_R)) {
                u32 cnt = pv_storage_get_usb_count();
                if (cnt > 1) {
                    if (kDown & HidNpadButton_R) ui->usb_idx = (ui->usb_idx + 1) % cnt;
                    else ui->usb_idx = (ui->usb_idx + cnt - 1) % cnt;
                    rescan_all(ui, sd_pane, usb_pane);
                    char msg[128];
                    snprintf(msg, sizeof(msg), "Particion USB [%u/%u]: %s", ui->usb_idx + 1, cnt, usb_pane->mount_root);
                    pv_ui_show_toast(ui, msg, 2000);
                }
            }

            /* Touch screen tap to switch pane or pick row */
            HidTouchScreenState touch = {0};
            if (hidGetTouchScreenStates(&touch, 1) && touch.count > 0) {
                if (!prev_touching) {
                    int tx = (int)touch.touches[0].x;
                    int ty = (int)touch.touches[0].y;
                    if (ty >= 78 && ty <= 654) {
                        PvSide tapped_side = (tx < 640) ? PV_SIDE_SD : PV_SIDE_USB;
                        ui->active_side = tapped_side;
                        const PvStoragePane *tp = (tapped_side == PV_SIDE_SD) ? sd_pane : usb_pane;
                        if (tp->available && tp->app_count > 0 && ty >= 166) {
                            int vis = (ty - 166) / 70;
                            int idx = ui->scroll_idx[tapped_side] + vis;
                            if (vis >= 0 && vis < PV_VISIBLE_ROWS && idx < (int)tp->app_count) {
                                if (ui->sel_idx[tapped_side] == idx) {
                                    /* Second tap on same row opens transfer modal */
                                    const PvStoragePane *dp = (tapped_side == PV_SIDE_SD) ? usb_pane : sd_pane;
                                    pv_validate_transfer(&tp->apps[idx], tp, dp, &ui->validation);
                                    ui->confirm_btn = ui->validation.can_transfer ? 0 : 2;
                                    ui->modal = PV_MODAL_CONFIRM;
                                } else {
                                    ui->sel_idx[tapped_side] = idx;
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

        pv_ui_render(ui, sd_pane, usb_pane, pv_storage_get_usb_count(), transfer);
    }

    pv_transfer_exit(transfer);
    pv_ui_exit(ui);
    pv_storage_exit();

    free(sd_pane);
    free(usb_pane);
    free(transfer);
    free(ui);
    plExit();
    return 0;
}
