#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "sw_types.h"
#include "sw_storage.h"
#include "sw_ui.h"

#define SW_VISIBLE_ROWS 7

typedef struct {
    SwScanStatus   status;
    Thread         thread;
    bool           thread_created;
    bool           is_hotplug;
    bool           scan_sd;
    bool           scan_usb;
    bool           force_fresh_meta;
    SwSideCatalog *staging_sd;
    SwSideCatalog *staging_usb;
} SwAsyncScanner;

static void usb_scan_worker(void *arg) {
    SwAsyncScanner *sc = (SwAsyncScanner *)arg;
    sw_storage_scan_usb(sc->staging_usb, sc->force_fresh_meta, &sc->status);

    mutexLock(&sc->status.lock);
    sc->status.usb_active = false;
    sc->status.usb_ready  = true;
    mutexUnlock(&sc->status.lock);
}

static void scan_coordinator(void *arg) {
    SwAsyncScanner *sc = (SwAsyncScanner *)arg;

    /* Heavy backend initialization runs asynchronously so frame 1 renders immediately */
    if (!sw_storage_is_inited()) {
        mutexLock(&sc->status.lock);
        if (sc->scan_sd)  snprintf(sc->status.sd_stage,  sizeof(sc->status.sd_stage),  "Montando microSD...");
        if (sc->scan_usb) snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Detectando USB...");
        mutexUnlock(&sc->status.lock);
        sw_storage_init_backends();
    } else if (sc->scan_usb) {
        mutexLock(&sc->status.lock);
        snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Sincronizando volumenes USB...");
        mutexUnlock(&sc->status.lock);
        sw_storage_sync_mounts();
    }

    /* Run USB scan in parallel with microSD scan when both are requested */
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
        sw_storage_scan_sd(sc->staging_sd, sc->force_fresh_meta, &sc->status);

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

    sw_storage_flush_meta_cache();

    mutexLock(&sc->status.lock);
    sc->status.active        = false;
    sc->status.all_completed = true;
    mutexUnlock(&sc->status.lock);
}

static void start_async_scan(SwAsyncScanner *sc, bool is_hotplug,
                             bool do_sd, bool do_usb, bool force_fresh_meta) {
    if (sc->thread_created) return;
    if (!do_sd && !do_usb) return;

    sc->is_hotplug       = is_hotplug;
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
        snprintf(sc->status.sd_stage, sizeof(sc->status.sd_stage), "Escaneando apps en microSD...");
        sc->status.sd_item[0] = '\0';
    }
    if (do_usb) {
        sc->status.usb_active  = true;
        sc->status.usb_ready   = false;
        sc->status.usb_scanned = 0;
        sc->status.usb_total   = 0;
        snprintf(sc->status.usb_stage, sizeof(sc->status.usb_stage), "Escaneando apps en USB...");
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
    scan_coordinator(sc);
}

static void poll_async_scan_progress(SwAsyncScanner *sc, SwUiContext *ui,
                                     SwSideCatalog *live_sd, SwSideCatalog *live_usb,
                                     SwCatalog *cat, bool *prev_usb) {
    bool sd_ready  = false;
    bool usb_ready = false;
    bool all_done  = false;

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

    if (sd_ready || usb_ready) {
        if (sd_ready) {
            memcpy(live_sd, sc->staging_sd, sizeof(SwSideCatalog));
            ui->sd_has_scanned = true;
        }
        if (usb_ready) {
            memcpy(live_usb, sc->staging_usb, sizeof(SwSideCatalog));
            ui->usb_has_scanned = true;
        }

        sw_storage_merge_catalogs(cat, live_sd, live_usb);
        sw_ui_rebuild_icons(ui, cat);
        sw_ui_rebuild_view(ui, cat);

        if (usb_ready) {
            if (sc->is_hotplug) {
                if (cat->usb_available && !(*prev_usb)) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "USB detectado [%s] (%u apps).", cat->usb_fs_str, cat->usb_count);
                    sw_ui_show_toast(ui, msg, 2800);
                } else if (!cat->usb_available && (*prev_usb)) {
                    sw_ui_show_toast(ui, "Unidad USB desconectada.", 2500);
                    if (ui->modal == SW_MODAL_CONFIRM) ui->modal = SW_MODAL_NONE;
                }
            }
            *prev_usb = cat->usb_available;
        }
    }

    if (all_done) {
        if (sc->thread_created) {
            threadWaitForExit(&sc->thread);
            threadClose(&sc->thread);
            sc->thread_created = false;
        }
        if (ui->sd_has_scanned && ui->usb_has_scanned) {
            ui->has_scanned_once = true;
        }
    }
}

static bool is_scanning(SwAsyncScanner *sc) {
    mutexLock(&sc->status.lock);
    bool a = sc->status.active;
    mutexUnlock(&sc->status.lock);
    return a;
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

    SwSideCatalog  *live_sd   = (SwSideCatalog *)calloc(1, sizeof(SwSideCatalog));
    SwSideCatalog  *live_usb  = (SwSideCatalog *)calloc(1, sizeof(SwSideCatalog));
    SwSideCatalog  *stage_sd  = (SwSideCatalog *)calloc(1, sizeof(SwSideCatalog));
    SwSideCatalog  *stage_usb = (SwSideCatalog *)calloc(1, sizeof(SwSideCatalog));
    SwCatalog      *cat       = (SwCatalog *)calloc(1, sizeof(SwCatalog));
    SwDeleteState  *del_state = (SwDeleteState *)calloc(1, sizeof(SwDeleteState));
    SwUiContext    *ui        = (SwUiContext *)calloc(1, sizeof(SwUiContext));
    SwAsyncScanner *scanner   = (SwAsyncScanner *)calloc(1, sizeof(SwAsyncScanner));

    if (!live_sd || !live_usb || !stage_sd || !stage_usb || !cat || !del_state || !ui || !scanner) {
        free(live_sd); free(live_usb); free(stage_sd); free(stage_usb);
        free(cat); free(del_state); free(ui); free(scanner);
        plExit();
        return 1;
    }

    scanner->staging_sd  = stage_sd;
    scanner->staging_usb = stage_usb;
    mutexInit(&scanner->status.lock);

    /* Lightweight init + UI first so frame 1 renders immediately with zero blocking */
    sw_storage_init_early();
    if (!sw_ui_init(ui)) {
        free(live_sd); free(live_usb); free(stage_sd); free(stage_usb);
        free(cat); free(del_state); free(ui); free(scanner);
        plExit();
        return 1;
    }

    sw_delete_init(del_state);

    /* Start parallel SD + USB backend init & scan immediately while main loop runs at 60 FPS */
    start_async_scan(scanner, false, true, true, false);
    bool prev_usb = false;

    u64 hold_start_tick = 0;
    u64 last_repeat_tick = 0;
    u64 tick_freq = armGetSystemTickFreq();
    bool prev_touching = false;

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);

        poll_async_scan_progress(scanner, ui, live_sd, live_usb, cat, &prev_usb);
        bool scan_busy = is_scanning(scanner);

        /* USB hot-plug only re-scans USB without wasting time re-scanning microSD */
        if (!scan_busy && ui->modal != SW_MODAL_DELETING && sw_storage_poll_usb_changed()) {
            start_async_scan(scanner, true, false, true, false);
            scan_busy = true;
        }

        if (ui->modal == SW_MODAL_DELETING) {
            if (!sw_delete_is_running(del_state)) {
                sw_delete_join_if_done(del_state);

                bool ok;
                u64 freed;
                SwLocation del_loc;
                char name_c[SW_NAME_MAX], err_c[256];
                mutexLock(&del_state->lock);
                ok      = del_state->success;
                freed   = del_state->bytes_freed;
                del_loc = del_state->location;
                snprintf(name_c, sizeof(name_c), "%.255s", del_state->app_name);
                snprintf(err_c, sizeof(err_c), "%.255s", del_state->error_msg);
                mutexUnlock(&del_state->lock);

                /* Only rescan the storage side where the app was deleted! */
                start_async_scan(scanner, false, (del_loc == SW_LOC_SD), (del_loc == SW_LOC_USB), false);

                if (ok) {
                    char sz_s[32], body[384];
                    sw_format_bytes(freed, sz_s, sizeof(sz_s));
                    snprintf(body, sizeof(body), "%.180s fue eliminada correctamente (%s liberados).", name_c, sz_s);
                    sw_ui_show_result(ui, false, "App eliminada", body);
                } else {
                    sw_ui_show_result(ui, true, "Error al eliminar", err_c[0] ? err_c : "No se pudo completar la eliminacion.");
                }
            }
        } else if (ui->modal == SW_MODAL_RESULT) {
            if (kDown & (HidNpadButton_A | HidNpadButton_B)) {
                ui->modal = SW_MODAL_NONE;
            }
        } else if (ui->modal == SW_MODAL_CONFIRM) {
            if (kDown & HidNpadButton_B) {
                ui->modal = SW_MODAL_NONE;
            } else if (kDown & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                ui->confirm_btn = (ui->confirm_btn == 0) ? 1 : 0;
            } else if (kDown & HidNpadButton_A) {
                if (ui->confirm_btn == 0) {
                    ui->modal = SW_MODAL_NONE;
                } else if (ui->sel_idx >= 0 && ui->sel_idx < ui->view_count) {
                    int cidx = ui->view_indices[ui->sel_idx];
                    const SwAppEntry *app = &cat->apps[cidx];
                    if (app->is_self) {
                        sw_ui_show_toast(ui, "No se puede eliminar SwitchSweep NX en ejecucion.", 2400);
                    } else if (!app->writable) {
                        sw_ui_show_toast(ui, "Unidad USB en solo lectura (NTFS).", 2400);
                    } else if (sw_delete_start(del_state, app)) {
                        ui->modal = SW_MODAL_DELETING;
                    } else {
                        sw_ui_show_result(ui, true, "No se pudo iniciar", "Error al lanzar el hilo de eliminacion.");
                    }
                }
            }
        } else {
            if (kDown & HidNpadButton_Plus) {
                break;
            }

            /* Allow immediate browsing, tab switching and sorting as soon as first side loads */
            if (ui->sd_has_scanned || ui->usb_has_scanned) {
                if (kDown & HidNpadButton_L) {
                    ui->active_tab = (SwFilterTab)(((int)ui->active_tab + 2) % 3);
                    ui->sel_idx = 0;
                    ui->scroll_idx = 0;
                    sw_ui_rebuild_view(ui, cat);
                } else if (kDown & HidNpadButton_R) {
                    ui->active_tab = (SwFilterTab)(((int)ui->active_tab + 1) % 3);
                    ui->sel_idx = 0;
                    ui->scroll_idx = 0;
                    sw_ui_rebuild_view(ui, cat);
                }

                if (kDown & HidNpadButton_Minus) {
                    ui->sort_mode = (ui->sort_mode == SW_SORT_NAME) ? SW_SORT_SIZE : SW_SORT_NAME;
                    sw_ui_rebuild_view(ui, cat);
                    sw_ui_show_toast(ui,
                                     (ui->sort_mode == SW_SORT_NAME) ? "Ordenado por Nombre (A-Z)" : "Ordenado por Tamano (Mayor primero)",
                                     1800);
                }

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

                if (move_up && ui->view_count > 0) {
                    ui->sel_idx--;
                    sw_ui_clamp_selection(ui);
                } else if (move_dn && ui->view_count > 0) {
                    ui->sel_idx++;
                    sw_ui_clamp_selection(ui);
                }

                if (kDown & HidNpadButton_A) {
                    if (scan_busy) {
                        sw_ui_show_toast(ui, "Espera un instante a que termine el escaneo...", 1800);
                    } else if (ui->view_count > 0 && ui->sel_idx >= 0 && ui->sel_idx < ui->view_count) {
                        ui->confirm_btn = 0; /* Default to Cancel for safety */
                        ui->modal = SW_MODAL_CONFIRM;
                    }
                }

                HidTouchScreenState touch = {0};
                if (hidGetTouchScreenStates(&touch, 1) && touch.count > 0) {
                    if (!prev_touching) {
                        int ty = (int)touch.touches[0].y;
                        if (ty >= 148 && ty <= 648 && ui->view_count > 0) {
                            int vis = (ty - 148) / 71;
                            int vidx = ui->scroll_idx + vis;
                            if (vis >= 0 && vis < SW_VISIBLE_ROWS && vidx < ui->view_count) {
                                if (ui->sel_idx == vidx) {
                                    if (scan_busy) {
                                        sw_ui_show_toast(ui, "Espera un instante a que termine el escaneo...", 1800);
                                    } else {
                                        ui->confirm_btn = 0;
                                        ui->modal = SW_MODAL_CONFIRM;
                                    }
                                } else {
                                    ui->sel_idx = vidx;
                                }
                            }
                        }
                    }
                    prev_touching = true;
                } else {
                    prev_touching = false;
                }
            }

            if (!scan_busy && (kDown & HidNpadButton_X)) {
                start_async_scan(scanner, false, true, true, true);
            }
        }

        sw_ui_render(ui, cat, &scanner->status, del_state);
    }

    if (scanner->thread_created) {
        threadWaitForExit(&scanner->thread);
        threadClose(&scanner->thread);
    }

    sw_delete_exit(del_state);
    sw_ui_exit(ui);
    sw_storage_exit();

    free(live_sd);
    free(live_usb);
    free(stage_sd);
    free(stage_usb);
    free(cat);
    free(del_state);
    free(ui);
    free(scanner);
    plExit();
    return 0;
}
