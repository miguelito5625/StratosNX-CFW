#include "core/logger.h"
#include "core/storage.h"
#include "core/titles.h"
#include "core/xci_builder.h"
#include "ui/ui_renderer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#define CANCEL_HOLD_MS  1500ULL

/* ---- Background Title Scanner ---- */
typedef struct {
    Mutex       lock;
    Thread      thread;
    bool        thread_created;
    bool        running;
    bool        completed;
    GameCatalog staging;
} AsyncTitleScanner;

static void title_scan_worker(void *arg) {
    AsyncTitleScanner *sc = (AsyncTitleScanner *)arg;
    GameCatalog tmp;
    memset(&tmp, 0, sizeof(tmp));
    titles_scan_installed(&tmp);
    storage_refresh();

    mutexLock(&sc->lock);
    titles_catalog_free(&sc->staging);
    sc->staging   = tmp;
    sc->running   = false;
    sc->completed = true;
    mutexUnlock(&sc->lock);
}

static void start_async_title_scan(AsyncTitleScanner *sc, UiContext *ui) {
    if (sc->thread_created) return;

    mutexLock(&sc->lock);
    sc->running   = true;
    sc->completed = false;
    mutexUnlock(&sc->lock);
    ui->is_scanning = true;

    Result rc = threadCreate(&sc->thread, title_scan_worker, sc, NULL, 0x40000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&sc->thread);
        if (R_SUCCEEDED(rc)) {
            sc->thread_created = true;
            return;
        }
        threadClose(&sc->thread);
    }
    LOG_RC_WARN("[MAIN] Async title scan thread fallback to sync", rc);
    title_scan_worker(sc);
}

static bool poll_async_title_scan(AsyncTitleScanner *sc, UiContext *ui,
                                  GameCatalog *live_cat, StorageSnapshot *storage_snap) {
    bool ready = false;
    GameCatalog swapped;
    memset(&swapped, 0, sizeof(swapped));

    mutexLock(&sc->lock);
    if (sc->completed && !sc->running) {
        ready         = true;
        sc->completed = false;
        swapped       = sc->staging;
        memset(&sc->staging, 0, sizeof(sc->staging));
    }
    mutexUnlock(&sc->lock);

    if (!ready) return false;

    if (sc->thread_created) {
        threadWaitForExit(&sc->thread);
        threadClose(&sc->thread);
        sc->thread_created = false;
    }

    titles_catalog_free(live_cat);
    *live_cat = swapped;
    ui_rebuild_game_icons(ui, live_cat);
    storage_get_snapshot(storage_snap);
    ui->is_scanning = false;

    if (live_cat->count == 0) {
        ui->selected_idx = 0;
        ui->scroll_row   = 0;
    } else {
        if (ui->selected_idx >= (int)live_cat->count) ui->selected_idx = (int)live_cat->count - 1;
        if (ui->selected_idx < 0) ui->selected_idx = 0;
        int row = ui->selected_idx / UI_GRID_COLS;
        int total_rows = ((int)live_cat->count + UI_GRID_COLS - 1) / UI_GRID_COLS;
        int max_scroll = (total_rows > UI_GRID_ROWS) ? (total_rows - UI_GRID_ROWS) : 0;
        if (ui->scroll_row > max_scroll) ui->scroll_row = max_scroll;
        if (row < ui->scroll_row) ui->scroll_row = row;
        if (row >= ui->scroll_row + UI_GRID_ROWS) ui->scroll_row = row - UI_GRID_ROWS + 1;
    }
    return true;
}

/* ---- Background Safe Uninstaller ---- */
typedef struct {
    Mutex  lock;
    Thread thread;
    bool   thread_created;
    bool   running;
    bool   completed;
    bool   succeeded;
    u64    app_id;
    char   err_msg[256];
} AsyncUninstaller;

static void uninstall_worker(void *arg) {
    AsyncUninstaller *un = (AsyncUninstaller *)arg;
    char err[256] = { 0 };
    bool ok = titles_uninstall_game(un->app_id, err, sizeof(err));
    storage_refresh();

    mutexLock(&un->lock);
    un->succeeded = ok;
    snprintf(un->err_msg, sizeof(un->err_msg), "%s", err);
    un->running   = false;
    un->completed = true;
    mutexUnlock(&un->lock);
}

static bool start_async_uninstall(AsyncUninstaller *un, u64 app_id) {
    if (un->thread_created) return false;
    mutexLock(&un->lock);
    un->running    = true;
    un->completed  = false;
    un->succeeded  = false;
    un->app_id     = app_id;
    un->err_msg[0] = '\0';
    mutexUnlock(&un->lock);

    Result rc = threadCreate(&un->thread, uninstall_worker, un, NULL, 0x20000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&un->thread);
        if (R_SUCCEEDED(rc)) {
            un->thread_created = true;
            return true;
        }
        threadClose(&un->thread);
    }
    LOG_RC_WARN("[MAIN] Uninstall thread failed, running synchronously", rc);
    uninstall_worker(un);
    return true;
}

/* ---- Navigation Helpers ---- */
static void clamp_grid_selection(UiContext *ui, int count) {
    if (count <= 0) {
        ui->selected_idx = 0;
        ui->scroll_row   = 0;
        return;
    }
    if (ui->selected_idx < 0) ui->selected_idx = 0;
    if (ui->selected_idx >= count) ui->selected_idx = count - 1;

    int sel_row = ui->selected_idx / UI_GRID_COLS;
    if (sel_row < ui->scroll_row) {
        ui->scroll_row = sel_row;
    } else if (sel_row >= ui->scroll_row + UI_GRID_ROWS) {
        ui->scroll_row = sel_row - UI_GRID_ROWS + 1;
    }

    int total_rows = (count + UI_GRID_COLS - 1) / UI_GRID_COLS;
    int max_scroll = (total_rows > UI_GRID_ROWS) ? (total_rows - UI_GRID_ROWS) : 0;
    if (ui->scroll_row < 0) ui->scroll_row = 0;
    if (ui->scroll_row > max_scroll) ui->scroll_row = max_scroll;
}

static void open_dest_modal(UiContext *ui, StorageSnapshot *st, const GameCatalog *cat) {
    if (!cat || cat->count == 0 || ui->is_scanning) return;
    if (ui->selected_idx < 0 || ui->selected_idx >= (int)cat->count) return;

    const InstalledGame *g = &cat->games[ui->selected_idx];
    if (g->is_host_override) {
        LOG_WARN("[MAIN] Blocked conversion attempt on active (R) override host game 0x%016llX (\"%s\")",
                 (unsigned long long)g->application_id, g->name);
        ui_show_warning(ui, "Conversión bloqueada (Modo R)",
                        "No se puede convertir este juego a XCI porque lo abriste manteniendo (R) para iniciar NX GAME MANAGER. Abre la app desde otro juego o desde el Álbum.");
        return;
    }

    storage_refresh();
    storage_get_snapshot(st);

    /* Focus first available destination (MicroSD -> USB -> Cancel) */
    if (ui_dest_option_enabled(st, g, 0, NULL, 0))      ui->dest_sel = 0;
    else if (ui_dest_option_enabled(st, g, 1, NULL, 0)) ui->dest_sel = 1;
    else                                                ui->dest_sel = 2;

    ui->modal = MODAL_DEST;
}

static void confirm_dest_selection(UiContext *ui, const StorageSnapshot *st,
                                   const GameCatalog *cat, XciBuilderJob *job) {
    if (ui->dest_sel == 2) {
        ui->modal = MODAL_NONE;
        return;
    }
    if (!cat || ui->selected_idx < 0 || ui->selected_idx >= (int)cat->count) {
        ui->modal = MODAL_NONE;
        return;
    }

    const InstalledGame *g = &cat->games[ui->selected_idx];
    if (g->is_host_override) {
        ui_show_warning(ui, "Conversión bloqueada (Modo R)",
                        "No se puede convertir el juego usado con (R) para abrir NX GAME MANAGER.");
        return;
    }
    char reason[160];
    if (!ui_dest_option_enabled(st, g, ui->dest_sel, reason, sizeof(reason))) {
        ui_show_toast(ui, reason[0] ? reason : "Destino no disponible.", false, 2600);
        return;
    }

    StorageDest dest = (ui->dest_sel == 0) ? STORAGE_DEST_SD : STORAGE_DEST_USB;
    ui->cancel_hold_pct = 0.0f;
    if (xci_builder_start(job, g, dest)) {
        ui->modal = MODAL_PROGRESS;
    } else {
        ui_show_error(ui, "Error al iniciar conversión",
                      "No se pudo iniciar el hilo de volcado a XCI.");
    }
}

static bool point_in_rect(int x, int y, SDL_Rect r) {
    return (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h);
}

int main(int argc, char **argv) {
    logger_init((argc > 0 && argv) ? argv[0] : NULL);

    u32 hos_ver = hosversionGet();
    LOG_INFO("[MAIN] Horizon OS version: %u.%u.%u",
             (unsigned)HOSVER_MAJOR(hos_ver),
             (unsigned)HOSVER_MINOR(hos_ver),
             (unsigned)HOSVER_MICRO(hos_ver));

    Result pl_rc = plInitialize(PlServiceType_User);
    if (R_FAILED(pl_rc)) {
        LOG_RC_ERR("[MAIN] plInitialize(User)", pl_rc);
        logger_exit();
        return 1;
    }

    bool titles_ok = titles_init();
    storage_init();

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    UiContext        *ui      = (UiContext *)calloc(1, sizeof(UiContext));
    GameCatalog      *catalog = (GameCatalog *)calloc(1, sizeof(GameCatalog));
    StorageSnapshot  *storage = (StorageSnapshot *)calloc(1, sizeof(StorageSnapshot));
    XciBuilderJob    *xci_job = (XciBuilderJob *)calloc(1, sizeof(XciBuilderJob));
    AsyncTitleScanner *scanner = (AsyncTitleScanner *)calloc(1, sizeof(AsyncTitleScanner));
    AsyncUninstaller  *uninst  = (AsyncUninstaller *)calloc(1, sizeof(AsyncUninstaller));

    if (!ui || !catalog || !storage || !xci_job || !scanner || !uninst) {
        LOG_ERROR("[MAIN] Out of memory allocating core application contexts");
        free(ui); free(catalog); free(storage); free(xci_job); free(scanner); free(uninst);
        storage_exit();
        if (titles_ok) titles_exit();
        plExit();
        logger_exit();
        return 1;
    }

    mutexInit(&scanner->lock);
    mutexInit(&uninst->lock);
    xci_builder_init(xci_job);

    if (!ui_init(ui)) {
        LOG_ERROR("[MAIN] ui_init failed; aborting");
        xci_builder_exit(xci_job);
        free(ui); free(catalog); free(storage); free(xci_job); free(scanner); free(uninst);
        storage_exit();
        if (titles_ok) titles_exit();
        plExit();
        logger_exit();
        return 1;
    }

    storage_get_snapshot(storage);
    if (titles_ok) {
        start_async_title_scan(scanner, ui);
    } else {
        ui_show_error(ui, "Error de servicios del sistema",
                      "No se pudieron inicializar los servicios ns/ncm de Horizon OS.");
    }

    XciJobSnapshot job_snap;
    memset(&job_snap, 0, sizeof(job_snap));

    u64 tick_freq        = armGetSystemTickFreq();
    u64 hold_dir_start   = 0;
    u64 hold_dir_repeat  = 0;
    u64 cancel_b_start   = 0;
    bool prev_usb_avail  = storage->usb.available;

    /* Touch tracking */
    bool touch_down      = false;
    int  touch_start_x   = 0;
    int  touch_start_y   = 0;
    int  touch_last_x    = 0;
    int  touch_last_y    = 0;
    bool touch_dragged   = false;

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);

        /* 1. Poll async title scan */
        poll_async_title_scan(scanner, ui, catalog, storage);

        /* 2. Poll USB hot-plug events when not actively dumping/uninstalling */
        if (ui->modal != MODAL_PROGRESS && ui->modal != MODAL_UNINSTALL) {
            if (storage_poll_hotplug()) {
                storage_get_snapshot(storage);
                if (storage->usb.available && !prev_usb_avail) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "Unidad USB conectada (%s)", storage->usb.fs_type_str);
                    ui_show_toast(ui, msg, true, 2600);
                } else if (!storage->usb.available && prev_usb_avail) {
                    ui_show_toast(ui, "Unidad USB desconectada", false, 2400);
                }
                prev_usb_avail = storage->usb.available;
            }
        }

        /* 3. Poll touch screen */
        HidTouchScreenState touch_st;
        memset(&touch_st, 0, sizeof(touch_st));
        bool tap_released = false;
        int  tap_x = 0, tap_y = 0;

        if (hidGetTouchScreenStates(&touch_st, 1) && touch_st.count > 0) {
            int tx = (int)touch_st.touches[0].x;
            int ty = (int)touch_st.touches[0].y;
            if (!touch_down) {
                touch_down    = true;
                touch_start_x = tx;
                touch_start_y = ty;
                touch_last_x  = tx;
                touch_last_y  = ty;
                touch_dragged = false;
            } else {
                int dy_total = ty - touch_start_y;
                if (abs(tx - touch_start_x) > 20 || abs(dy_total) > 20) {
                    touch_dragged = true;
                }
                /* Vertical drag scrolling in Main Grid */
                if (ui->modal == MODAL_NONE && !ui->is_scanning && catalog->count > UI_GRID_VISIBLE) {
                    int dy_step = ty - touch_last_y;
                    if (dy_step <= -56) {
                        ui->scroll_row++;
                        int total_rows = ((int)catalog->count + UI_GRID_COLS - 1) / UI_GRID_COLS;
                        int max_scroll = total_rows - UI_GRID_ROWS;
                        if (ui->scroll_row > max_scroll) ui->scroll_row = max_scroll;
                        touch_last_y = ty;
                    } else if (dy_step >= 56) {
                        ui->scroll_row--;
                        if (ui->scroll_row < 0) ui->scroll_row = 0;
                        touch_last_y = ty;
                    }
                }
                touch_last_x = tx;
            }
        } else if (touch_down) {
            if (!touch_dragged) {
                tap_released = true;
                tap_x = touch_last_x;
                tap_y = touch_last_y;
            }
            touch_down = false;
        }

        /* 4. Handle state-specific input & background job transitions */
        if (ui->modal == MODAL_PROGRESS) {
            xci_builder_get_snapshot(xci_job, &job_snap);

            /* Hold B (~1.5s) to cancel safely and delete partial .xci */
            if (!job_snap.cancel_requested && (kHeld & HidNpadButton_B)) {
                u64 now = armGetSystemTick();
                if (cancel_b_start == 0) cancel_b_start = now;
                u64 held_ms = ((now - cancel_b_start) * 1000ULL) / tick_freq;
                ui->cancel_hold_pct = (float)held_ms / (float)CANCEL_HOLD_MS;
                if (held_ms >= CANCEL_HOLD_MS) {
                    xci_builder_request_cancel(xci_job);
                    ui->cancel_hold_pct = 0.0f;
                    cancel_b_start = 0;
                }
            } else {
                cancel_b_start      = 0;
                ui->cancel_hold_pct = 0.0f;
            }

            if (job_snap.state != XCI_JOB_RUNNING) {
                xci_builder_join_if_finished(xci_job);
                cancel_b_start      = 0;
                ui->cancel_hold_pct = 0.0f;
                storage_refresh();
                storage_get_snapshot(storage);

                if (job_snap.state == XCI_JOB_DONE) {
                    ui->complete_sel = 0;
                    ui->modal        = MODAL_COMPLETE;
                } else if (job_snap.state == XCI_JOB_CANCELLED) {
                    ui->modal = MODAL_NONE;
                    ui_show_toast(ui, "Conversión cancelada. Archivo parcial eliminado.", false, 2800);
                } else {
                    ui_show_error(ui, "Error en la conversión",
                                  job_snap.error_msg[0] ? job_snap.error_msg
                                                        : "No se pudo completar el volcado a XCI.");
                }
            }
        } else if (ui->modal == MODAL_UNINSTALL) {
            bool done = false, ok = false;
            char err_copy[256] = { 0 };
            mutexLock(&uninst->lock);
            if (uninst->completed && !uninst->running) {
                done = true;
                ok   = uninst->succeeded;
                snprintf(err_copy, sizeof(err_copy), "%s", uninst->err_msg);
                uninst->completed = false;
            }
            mutexUnlock(&uninst->lock);

            if (done) {
                if (uninst->thread_created) {
                    threadWaitForExit(&uninst->thread);
                    threadClose(&uninst->thread);
                    uninst->thread_created = false;
                }
                storage_refresh();
                storage_get_snapshot(storage);

                if (ok) {
                    ui->modal = MODAL_NONE;
                    ui_show_toast(ui, "Juego eliminado. Partidas guardadas conservadas.", true, 3200);
                    start_async_title_scan(scanner, ui);
                } else {
                    ui_show_error(ui, "Error al eliminar juego",
                                  err_copy[0] ? err_copy : "No se pudo desinstalar el título.");
                }
            }
        } else if (ui->modal == MODAL_DEST) {
            if (kDown & HidNpadButton_B) {
                ui->modal = MODAL_NONE;
            } else if (kDown & HidNpadButton_AnyUp) {
                ui->dest_sel = (ui->dest_sel + 2) % 3;
            } else if (kDown & HidNpadButton_AnyDown) {
                ui->dest_sel = (ui->dest_sel + 1) % 3;
            } else if (kDown & HidNpadButton_A) {
                confirm_dest_selection(ui, storage, catalog, xci_job);
            } else if (tap_released) {
                if (!point_in_rect(tap_x, tap_y, ui->hit.modal_rect)) {
                    ui->modal = MODAL_NONE;
                } else {
                    for (int i = 0; i < ui->hit.modal_opt_count; i++) {
                        if (point_in_rect(tap_x, tap_y, ui->hit.modal_opt_rects[i])) {
                            if (ui->dest_sel == i || i == 2) {
                                ui->dest_sel = i;
                                confirm_dest_selection(ui, storage, catalog, xci_job);
                            } else {
                                ui->dest_sel = i;
                            }
                            break;
                        }
                    }
                }
            }
        } else if (ui->modal == MODAL_COMPLETE) {
            if (kDown & HidNpadButton_B) {
                ui->modal = MODAL_NONE;
            } else if (kDown & (HidNpadButton_AnyUp | HidNpadButton_AnyDown |
                                HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                ui->complete_sel = (ui->complete_sel == 0) ? 1 : 0;
            } else if (kDown & HidNpadButton_A) {
                if (ui->complete_sel == 0) {
                    ui->modal = MODAL_UNINSTALL;
                    start_async_uninstall(uninst, job_snap.application_id);
                } else {
                    ui->modal = MODAL_NONE;
                    ui_show_toast(ui, "Archivo .xci guardado. Juego instalado conservado.", true, 2600);
                }
            } else if (tap_released) {
                if (!point_in_rect(tap_x, tap_y, ui->hit.modal_rect)) {
                    ui->modal = MODAL_NONE;
                } else {
                    for (int i = 0; i < ui->hit.modal_opt_count; i++) {
                        if (point_in_rect(tap_x, tap_y, ui->hit.modal_opt_rects[i])) {
                            if (ui->complete_sel == i) {
                                if (i == 0) {
                                    ui->modal = MODAL_UNINSTALL;
                                    start_async_uninstall(uninst, job_snap.application_id);
                                } else {
                                    ui->modal = MODAL_NONE;
                                    ui_show_toast(ui, "Archivo .xci guardado. Juego instalado conservado.", true, 2600);
                                }
                            } else {
                                ui->complete_sel = i;
                            }
                            break;
                        }
                    }
                }
            }
        } else if (ui->modal == MODAL_DETAILS) {
            if (kDown & (HidNpadButton_B | HidNpadButton_X)) {
                ui->modal = MODAL_NONE;
            } else if (tap_released) {
                ui->modal = MODAL_NONE;
            }
        } else if (ui->modal == MODAL_ERROR) {
            if (kDown & (HidNpadButton_A | HidNpadButton_B)) {
                ui->modal = MODAL_NONE;
            } else if (tap_released) {
                ui->modal = MODAL_NONE;
            }
        } else {
            /* Main Grid Mode */
            if (kDown & HidNpadButton_Plus) {
                LOG_INFO("[MAIN] (+) pressed: exiting cleanly to Homebrew Menu");
                break;
            }

            if (!ui->is_scanning && catalog->count > 0) {
                bool mv_l = (kDown & HidNpadButton_AnyLeft)  != 0;
                bool mv_r = (kDown & HidNpadButton_AnyRight) != 0;
                bool mv_u = (kDown & HidNpadButton_AnyUp)    != 0;
                bool mv_d = (kDown & HidNpadButton_AnyDown)  != 0;

                bool any_held_dir = ((kHeld & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight |
                                               HidNpadButton_AnyUp   | HidNpadButton_AnyDown)) != 0);
                if (mv_l || mv_r || mv_u || mv_d) {
                    hold_dir_start  = armGetSystemTick();
                    hold_dir_repeat = hold_dir_start;
                } else if (any_held_dir) {
                    u64 now = armGetSystemTick();
                    if ((now - hold_dir_start) > (tick_freq * 320ULL / 1000ULL) &&
                        (now - hold_dir_repeat) > (tick_freq * 110ULL / 1000ULL)) {
                        mv_l = (kHeld & HidNpadButton_AnyLeft)  != 0;
                        mv_r = (kHeld & HidNpadButton_AnyRight) != 0;
                        mv_u = (kHeld & HidNpadButton_AnyUp)    != 0;
                        mv_d = (kHeld & HidNpadButton_AnyDown)  != 0;
                        hold_dir_repeat = now;
                    }
                }

                int cnt = (int)catalog->count;
                if (mv_l && ui->selected_idx > 0) {
                    ui->selected_idx--;
                    clamp_grid_selection(ui, cnt);
                } else if (mv_r && ui->selected_idx + 1 < cnt) {
                    ui->selected_idx++;
                    clamp_grid_selection(ui, cnt);
                } else if (mv_u && ui->selected_idx >= UI_GRID_COLS) {
                    ui->selected_idx -= UI_GRID_COLS;
                    clamp_grid_selection(ui, cnt);
                } else if (mv_d) {
                    int next = ui->selected_idx + UI_GRID_COLS;
                    if (next < cnt) {
                        ui->selected_idx = next;
                        clamp_grid_selection(ui, cnt);
                    } else if ((ui->selected_idx / UI_GRID_COLS) < ((cnt - 1) / UI_GRID_COLS)) {
                        ui->selected_idx = cnt - 1;
                        clamp_grid_selection(ui, cnt);
                    }
                }

                if (kDown & HidNpadButton_A) {
                    open_dest_modal(ui, storage, catalog);
                } else if (kDown & HidNpadButton_X) {
                    ui->modal = MODAL_DETAILS;
                }

                if (tap_released) {
                    if (point_in_rect(tap_x, tap_y, ui->hit.footer_convert_rect)) {
                        open_dest_modal(ui, storage, catalog);
                    } else if (point_in_rect(tap_x, tap_y, ui->hit.footer_details_rect)) {
                        ui->modal = MODAL_DETAILS;
                    } else {
                        for (int i = 0; i < ui->hit.card_drawn_count; i++) {
                            if (point_in_rect(tap_x, tap_y, ui->hit.card_rects[i])) {
                                int gidx = ui->hit.card_game_idx[i];
                                if (ui->selected_idx == gidx) {
                                    open_dest_modal(ui, storage, catalog);
                                } else {
                                    ui->selected_idx = gidx;
                                    clamp_grid_selection(ui, cnt);
                                }
                                break;
                            }
                        }
                    }
                }
            }
        }

        /* 5. Render frame at VSync 60 FPS */
        ui_render(ui, storage, catalog, &job_snap);
    }

    /* Clean shutdown: wait for any active background workers before freeing services */
    xci_builder_exit(xci_job);
    if (scanner->thread_created) {
        threadWaitForExit(&scanner->thread);
        threadClose(&scanner->thread);
    }
    if (uninst->thread_created) {
        threadWaitForExit(&uninst->thread);
        threadClose(&uninst->thread);
    }
    titles_catalog_free(&scanner->staging);
    titles_catalog_free(catalog);

    ui_exit(ui);
    storage_exit();
    if (titles_ok) titles_exit();
    plExit();

    free(ui);
    free(catalog);
    free(storage);
    free(xci_job);
    free(scanner);
    free(uninst);

    logger_exit();
    return 0;
}
