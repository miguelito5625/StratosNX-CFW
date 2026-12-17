/*
 * StratosBTPrep v2.0 - StratosNX Boot Menu Bluetooth Preparation Utility
 *
 * Minimalist, modern 60 FPS SDL2 + SDL2_ttf interface:
 *  - [A]   Execute full Bluetooth preparation with smooth progress & result animations
 *  - [Y]   Show / hide secondary technical panel (steps, controllers, live logs)
 *  - [+]   Exit application cleanly
 *  - [X]   (In technical panel) Force BCM4356 firmware (.hcd) re-extraction
 *  - [L/R] (In technical panel) Switch between Status/Controllers and Diagnostic Logs
 *  - Touch Tap central orb to start, bottom hints or technical panel controls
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

    BtPrepUi     *ui     = (BtPrepUi *)calloc(1, sizeof(BtPrepUi));
    BtPrepWorker *worker = (BtPrepWorker *)calloc(1, sizeof(BtPrepWorker));
    BtPrepResult *snap   = (BtPrepResult *)calloc(1, sizeof(BtPrepResult));
    if (!ui || !worker || !snap) {
        free(ui);
        free(worker);
        free(snap);
        plExit();
        return 1;
    }

    if (!bt_prep_ui_init(ui)) {
        free(ui);
        free(worker);
        free(snap);
        plExit();
        return 1;
    }

    bt_prep_worker_init(worker);

    bool prev_touch = false;
    int  last_tx = 0, last_ty = 0;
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
                     &just_finished, &was_silent, snap);
        (void)was_silent;

        if (just_finished) {
            bt_prep_ui_notify_finished(ui, snap);
        }

        /* Handle touchscreen tap on finger release */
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

        /* [+] Exit application */
        if ((kDown & HidNpadButton_Plus) || touch_act == BT_ACT_EXIT) {
            exit_requested = true;
        }
        /* [Y] Toggle secondary technical panel (works anytime, even during execution) */
        else if ((kDown & HidNpadButton_Y) || touch_act == BT_ACT_TOGGLE_PANEL) {
            bt_prep_ui_toggle_panel(ui);
        }
        /* [B] Conveniently closes technical panel when open */
        else if (ui->show_tech_panel && (kDown & HidNpadButton_B)) {
            bt_prep_ui_set_panel_open(ui, false);
        }
        /* Technical panel tab switching & scrolling */
        else if (ui->show_tech_panel &&
                 ((kDown & (HidNpadButton_L | HidNpadButton_AnyLeft)) || touch_act == BT_ACT_PANEL_TAB_STATUS)) {
            ui->panel_tab = 0;
        } else if (ui->show_tech_panel &&
                   ((kDown & (HidNpadButton_R | HidNpadButton_AnyRight)) || touch_act == BT_ACT_PANEL_TAB_LOGS)) {
            ui->panel_tab = 1;
        } else if (ui->show_tech_panel && (kDown & HidNpadButton_AnyUp)) {
            if (ui->panel_tab == 0) {
                if (ui->ctrl_scroll > 0) ui->ctrl_scroll--;
            } else {
                ui->log_follow_tail = false;
                if (ui->log_scroll > 0) ui->log_scroll--;
            }
        } else if (ui->show_tech_panel && (kDown & HidNpadButton_AnyDown)) {
            if (ui->panel_tab == 0) {
                if (ui->ctrl_scroll + 5 < (int)snap->total_entries) ui->ctrl_scroll++;
            } else {
                int max_scroll = (int)snap->log_count - 20;
                if (max_scroll < 0) max_scroll = 0;
                if (ui->log_scroll < max_scroll) {
                    ui->log_scroll++;
                    if (ui->log_scroll >= max_scroll) ui->log_follow_tail = true;
                }
            }
        }
        /* [A] Execute full Bluetooth preparation */
        else if (!is_busy && ((kDown & HidNpadButton_A) || touch_act == BT_ACT_RUN_SYNC)) {
            if (bt_prep_start(worker, false, false)) {
                bt_prep_ui_notify_start(ui);
            }
        }
        /* [X] (Technical panel) Force BCM4356 firmware (.hcd) extraction */
        else if (!is_busy && ui->show_tech_panel &&
                 ((kDown & HidNpadButton_X) || touch_act == BT_ACT_FORCE_HCD)) {
            if (bt_prep_start(worker, true, false)) {
                bt_prep_ui_notify_start(ui);
            }
        }

        bt_prep_ui_render(ui, snap, is_busy, busy_step, busy_stage);
    }

    bt_prep_worker_exit(worker);
    bt_prep_ui_exit(ui);
    free(snap);
    free(worker);
    free(ui);
    plExit();
    return 0;
}
