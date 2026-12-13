/*
 * StratosBTPrep v2.0 - StratosNX Boot Menu Bluetooth Preparation Utility
 *
 * Uses SDL2 + SDL2_ttf (Switch system font), universal controller input
 * (padInitializeAny: Handheld, Joy-Con, Pro Controller on any player slot),
 * touchscreen support, animated step progress, and clear Success/Warning/Error
 * result popups.
 *
 * License: GNU GPLv2
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "bt_prep_core.h"
#include "bt_prep_ui.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (R_FAILED(plInitialize(PlServiceType_User)))
        return 1;

    /* Accept ANY controller style on ANY slot (Handheld, Joy-Con L/R, Pro Controller) */
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);
    hidInitializeTouchScreen();

    BtPrepUi *ui = (BtPrepUi *)calloc(1, sizeof(BtPrepUi));
    BtPrepWorker *worker = (BtPrepWorker *)calloc(1, sizeof(BtPrepWorker));
    if (!ui || !worker) {
        free(ui);
        free(worker);
        plExit();
        return 1;
    }

    if (!bt_prep_ui_init(ui)) {
        free(ui);
        free(worker);
        plExit();
        return 1;
    }

    bt_prep_worker_init(worker);

    /* Run an automatic initial check silently on startup (shows toast when done) */
    bt_prep_start(worker, false, true);

    BtPrepResult snap;
    memset(&snap, 0, sizeof(snap));
    bool prev_touch = false;
    int last_tx = 0, last_ty = 0;
    bool exit_requested = false;

    while (appletMainLoop() && !exit_requested) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);

        bool is_busy = false;
        int  busy_step = 1;
        char busy_stage[128] = {0};
        bool just_finished = false;
        bool was_silent = false;

        bt_prep_poll(worker, &is_busy, &busy_step, busy_stage, sizeof(busy_stage),
                     &just_finished, &was_silent, &snap);

        if (just_finished) {
            if (was_silent) {
                if (snap.all_ok) {
                    bt_prep_ui_show_toast(ui, "Verificación inicial OK (4/4) — Pulsa [A] para sincronizar de nuevo",
                                          false, false, 4500u);
                } else if (snap.ready_basic) {
                    bt_prep_ui_show_toast(ui, "Controles y MAC listos (sin .hcd) — Pulsa [A] o [Y] para detalles",
                                          true, false, 5000u);
                } else {
                    bt_prep_ui_open_result_modal(ui);
                }
            } else {
                /* User explicitly pressed [A] or [Y]: ALWAYS open clear graphical result modal! */
                bt_prep_ui_open_result_modal(ui);
            }
        }

        /* Handle Touchscreen tap on finger release */
        BtUiAction touch_act = BT_ACT_NONE;
        HidTouchScreenState tstate;
        memset(&tstate, 0, sizeof(tstate));
        if (hidGetTouchScreenStates(&tstate, 1) > 0 && tstate.count > 0) {
            prev_touch = true;
            last_tx = (int)tstate.touches[0].x;
            last_ty = (int)tstate.touches[0].y;
        } else if (prev_touch) {
            prev_touch = false;
            touch_act = bt_prep_ui_hit_test(ui, is_busy, last_tx, last_ty);
        }

        if (!is_busy) {
            if (ui->show_modal) {
                if ((kDown & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) ||
                    touch_act == BT_ACT_DISMISS_MODAL) {
                    ui->show_modal = false;
                }
            } else {
                if ((kDown & HidNpadButton_Plus) || touch_act == BT_ACT_EXIT) {
                    exit_requested = true;
                } else if (kDown & HidNpadButton_AnyUp) {
                    ui->selected_btn = (ui->selected_btn + 2) % 3;
                } else if (kDown & HidNpadButton_AnyDown) {
                    ui->selected_btn = (ui->selected_btn + 1) % 3;
                } else if ((kDown & HidNpadButton_Y) || touch_act == BT_ACT_FORCE_HCD) {
                    ui->selected_btn = 1;
                    bt_prep_start(worker, true, false);
                } else if (touch_act == BT_ACT_RUN_SYNC) {
                    ui->selected_btn = 0;
                    bt_prep_start(worker, false, false);
                } else if (kDown & HidNpadButton_A) {
                    if (ui->selected_btn == 0) {
                        bt_prep_start(worker, false, false);
                    } else if (ui->selected_btn == 1) {
                        bt_prep_start(worker, true, false);
                    } else if (ui->selected_btn == 2) {
                        exit_requested = true;
                    }
                } else if (kDown & HidNpadButton_L) {
                    if (ui->ctrl_scroll > 0) ui->ctrl_scroll--;
                } else if (kDown & HidNpadButton_R) {
                    if (ui->ctrl_scroll + 5 < (int)snap.total_entries) ui->ctrl_scroll++;
                }
            }
        }

        bt_prep_ui_render(ui, &snap, is_busy, busy_step, busy_stage);
    }

    bt_prep_worker_exit(worker);
    bt_prep_ui_exit(ui);
    free(worker);
    free(ui);
    plExit();
    return 0;
}
