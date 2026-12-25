#include "core/file_browser.h"
#include "core/logger.h"
#include "core/pkg_analyzer.h"
#include "core/storage.h"
#include "core/super_xci_builder.h"
#include "core/titles.h"
#include "core/xci_builder.h"
#include "ui/ui_renderer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#define CANCEL_HOLD_MS  1500ULL

/* ---- Non-invasive Diagnostic Hook & Telemetry ---- */
static AppletHookCookie g_diag_applet_cookie;
static bool             g_diag_applet_hooked = false;

static const char *diag_applet_hook_name(AppletHookType ht) {
    switch (ht) {
        case AppletHookType_OnFocusState:               return "OnFocusState";
        case AppletHookType_OnOperationMode:            return "OnOperationMode";
        case AppletHookType_OnPerformanceMode:          return "OnPerformanceMode";
        case AppletHookType_OnExitRequest:              return "OnExitRequest";
        case AppletHookType_OnResume:                   return "OnResume";
        case AppletHookType_OnCaptureButtonShortPressed:return "OnCaptureButton";
        default:                                        return "Unknown";
    }
}

static void diag_applet_hook_cb(AppletHookType hook, void *param) {
    (void)param;
    LOG_DIAG("[APPLET-HOOK] event=%s(%d) focus=%d opMode=%d",
             diag_applet_hook_name(hook), (int)hook,
             (int)appletGetFocusState(), (int)appletGetOperationMode());
}

static void diag_log_mem_and_state(const char *tag, const UiContext *ui, const FileBrowserState *browser) {
    u64 mem_tot = 0, mem_used = 0;
    svcGetInfo(&mem_tot,  InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used, InfoType_UsedMemorySize,  CUR_PROCESS_HANDLE, 0);
    u64 tex_cr = 0, tex_ds = 0;
    ui_diag_get_tex_stats(&tex_cr, &tex_ds);
    volatile u8 stack_probe = 0;
    LOG_DIAG("[MEM][%s] used=%llu/%llu KB focus=%d screen=%d modal=%d at_root=%d entries=%u sel=%d tex_cr=%llu tex_ds=%llu sp=%p",
             tag ? tag : "?",
             (unsigned long long)(mem_used / 1024ULL),
             (unsigned long long)(mem_tot / 1024ULL),
             (int)appletGetFocusState(),
             ui ? (int)ui->screen : -1,
             ui ? (int)ui->modal : -1,
             browser ? (browser->at_root ? 1 : 0) : -1,
             browser ? (unsigned)browser->entry_count : 0u,
             browser ? browser->selected_row : -1,
             (unsigned long long)tex_cr,
             (unsigned long long)tex_ds,
             (const void *)&stack_probe);
}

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

/* ---- Background Package Analyzer (for File Browser -> Super XCI Summary) ---- */
typedef struct {
    Mutex             lock;
    Thread            thread;
    bool              thread_created;
    bool              running;
    bool              completed;
    FileSelectionList sel_copy;
    const GameCatalog *catalog_ref;
    SuperXciAnalysis  staging;
} AsyncPkgAnalyzer;

static void analyzer_worker(void *arg) {
    AsyncPkgAnalyzer *az = (AsyncPkgAnalyzer *)arg;
    SuperXciAnalysis tmp;
    memset(&tmp, 0, sizeof(tmp));

    pkg_analyze_selection(&az->sel_copy, az->catalog_ref, &tmp);
    storage_refresh();

    mutexLock(&az->lock);
    pkg_analysis_free(&az->staging);
    az->staging   = tmp;
    az->running   = false;
    az->completed = true;
    mutexUnlock(&az->lock);
}

static bool start_async_analysis(AsyncPkgAnalyzer *az, const FileSelectionList *sel,
                                 const GameCatalog *catalog) {
    if (!az || !sel || sel->count == 0 || az->thread_created) return false;

    mutexLock(&az->lock);
    az->running     = true;
    az->completed   = false;
    az->sel_copy    = *sel;
    az->catalog_ref = catalog;
    mutexUnlock(&az->lock);

    Result rc = threadCreate(&az->thread, analyzer_worker, az, NULL, 0x60000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&az->thread);
        if (R_SUCCEEDED(rc)) {
            az->thread_created = true;
            return true;
        }
        threadClose(&az->thread);
    }
    LOG_RC_WARN("[MAIN] Analyzer thread failed, running synchronously", rc);
    analyzer_worker(az);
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

static void clamp_browser_selection(FileBrowserState *fb) {
    if (!fb || fb->entry_count == 0) {
        if (fb) { fb->selected_row = 0; fb->scroll_top = 0; }
        return;
    }
    if (fb->selected_row < 0) fb->selected_row = 0;
    if (fb->selected_row >= (int)fb->entry_count) fb->selected_row = (int)fb->entry_count - 1;

    if (fb->at_root) {
        fb->scroll_top = 0;
        return;
    }
    if (fb->selected_row < fb->scroll_top) {
        fb->scroll_top = fb->selected_row;
    } else if (fb->selected_row >= fb->scroll_top + UI_BROWSER_VISIBLE) {
        fb->scroll_top = fb->selected_row - UI_BROWSER_VISIBLE + 1;
    }
    int max_scroll = ((int)fb->entry_count > UI_BROWSER_VISIBLE)
                     ? ((int)fb->entry_count - UI_BROWSER_VISIBLE) : 0;
    if (fb->scroll_top < 0) fb->scroll_top = 0;
    if (fb->scroll_top > max_scroll) fb->scroll_top = max_scroll;
}

static void open_dest_modal(UiContext *ui, StorageSnapshot *st, const GameCatalog *cat) {
    if (!cat || cat->count == 0 || ui->is_scanning) return;
    if (ui->selected_idx < 0 || ui->selected_idx >= (int)cat->count) return;

    const InstalledGame *g = &cat->games[ui->selected_idx];
    if (g->is_host_override) {
        LOG_WARN("[MAIN] Blocked conversion attempt on active (R) override host game 0x%016llX (\"%s\")",
                 (unsigned long long)g->application_id, g->name);
        ui_show_warning(ui, "Conversión bloqueada (Modo R)",
                        "No se puede convertir este juego a XCI porque lo abriste manteniendo (R) para iniciar NX XCI Converter. Abre la app desde otro juego o desde el Álbum.");
        return;
    }

    storage_refresh();
    storage_get_snapshot(st);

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
                        "No se puede convertir el juego usado con (R) para abrir NX XCI Converter.");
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

static void trigger_browser_analysis(UiContext *ui, const FileBrowserState *fb,
                                     AsyncPkgAnalyzer *az, const GameCatalog *cat) {
    if (!fb || fb->selection.count == 0) {
        ui_show_toast(ui, "Selecciona al menos un archivo (.nsp/.nsz/.xci/.xcz) con (A).", false, 2600);
        return;
    }
    if (start_async_analysis(az, &fb->selection, cat)) {
        ui->modal = MODAL_ANALYZING;
    }
}

static void confirm_summary_destination(UiContext *ui, const StorageSnapshot *st,
                                        const SuperXciAnalysis *an, SuperXciBuilderJob *bjob) {
    if (ui->dest_sel == 2) {
        ui->modal = MODAL_NONE;
        return;
    }
    char reason[160];
    if (!ui_summary_dest_enabled(st, an, ui->dest_sel, reason, sizeof(reason))) {
        ui_show_toast(ui, reason[0] ? reason : "Destino no disponible.", false, 2800);
        return;
    }

    StorageDest dest = (ui->dest_sel == 0) ? STORAGE_DEST_SD : STORAGE_DEST_USB;
    ui->cancel_hold_pct = 0.0f;
    if (super_xci_builder_start(bjob, an, dest)) {
        ui->modal = MODAL_BATCH_PROGRESS;
    } else {
        ui_show_error(ui, "Error al iniciar Super XCI",
                      "No se pudo iniciar el hilo de conversión de Super XCI.");
    }
}

static void activate_browser_row(UiContext *ui, FileBrowserState *fb, const StorageSnapshot *st) {
    if (!fb || fb->selected_row < 0 || fb->selected_row >= (int)fb->entry_count) return;
    const FileBrowserEntry *e = &fb->entries[fb->selected_row];
    if (!e->enabled) {
        ui_show_toast(ui, "Unidad no disponible. Conecta un USB compatible.", false, 2200);
        return;
    }

    if (e->kind == FB_ENTRY_FILE) {
        bool now_sel = false;
        char err[160] = { 0 };
        if (file_browser_toggle_file(fb, fb->selected_row, &now_sel, err, sizeof(err))) {
            /* No toast spam on rapid toggle; visual checkbox + counter updates immediately */
        } else if (err[0]) {
            ui_show_toast(ui, err, false, 2400);
        }
    } else {
        file_browser_enter_entry(fb, fb->selected_row, st);
        clamp_browser_selection(fb);
    }
}

static bool point_in_rect(int x, int y, SDL_Rect r) {
    return (r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h);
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

    /* Automatically clean any orphaned temp files left behind by an abrupt crash/shutdown */
    u64 startup_freed = 0;
    u32 startup_cleaned = storage_cleanup_orphaned_temps(true, true, &startup_freed);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    UiContext          *ui        = (UiContext *)calloc(1, sizeof(UiContext));
    GameCatalog        *catalog   = (GameCatalog *)calloc(1, sizeof(GameCatalog));
    StorageSnapshot    *storage   = (StorageSnapshot *)calloc(1, sizeof(StorageSnapshot));
    XciBuilderJob      *xci_job   = (XciBuilderJob *)calloc(1, sizeof(XciBuilderJob));
    SuperXciBuilderJob *batch_job = (SuperXciBuilderJob *)calloc(1, sizeof(SuperXciBuilderJob));
    AsyncTitleScanner  *scanner   = (AsyncTitleScanner *)calloc(1, sizeof(AsyncTitleScanner));
    AsyncUninstaller   *uninst    = (AsyncUninstaller *)calloc(1, sizeof(AsyncUninstaller));
    AsyncPkgAnalyzer   *analyzer  = (AsyncPkgAnalyzer *)calloc(1, sizeof(AsyncPkgAnalyzer));
    FileBrowserState   *browser   = (FileBrowserState *)calloc(1, sizeof(FileBrowserState));
    SuperXciAnalysis   *analysis  = (SuperXciAnalysis *)calloc(1, sizeof(SuperXciAnalysis));

    if (!ui || !catalog || !storage || !xci_job || !batch_job ||
        !scanner || !uninst || !analyzer || !browser || !analysis) {
        LOG_ERROR("[MAIN] Out of memory allocating core application contexts");
        free(ui); free(catalog); free(storage); free(xci_job); free(batch_job);
        free(scanner); free(uninst); free(analyzer); free(browser); free(analysis);
        storage_exit();
        if (titles_ok) titles_exit();
        plExit();
        logger_exit();
        return 1;
    }

    mutexInit(&scanner->lock);
    mutexInit(&uninst->lock);
    mutexInit(&analyzer->lock);
    xci_builder_init(xci_job);
    super_xci_builder_init(batch_job);
    file_browser_init(browser);

    if (!ui_init(ui)) {
        LOG_ERROR("[MAIN] ui_init failed; aborting");
        super_xci_builder_exit(batch_job);
        xci_builder_exit(xci_job);
        file_browser_free(browser);
        free(ui); free(catalog); free(storage); free(xci_job); free(batch_job);
        free(scanner); free(uninst); free(analyzer); free(browser); free(analysis);
        storage_exit();
        if (titles_ok) titles_exit();
        plExit();
        logger_exit();
        return 1;
    }

    storage_get_snapshot(storage);
    file_browser_open_root(browser, storage);

    if (startup_cleaned > 0) {
        char sz_s[32], msg[160];
        storage_format_size_1dp(startup_freed, sz_s, sizeof(sz_s));
        snprintf(msg, sizeof(msg), "Limpieza automática: %u temp(s) eliminados (%s liberados)",
                 (unsigned)startup_cleaned, sz_s);
        ui_show_toast(ui, msg, true, 3600);
    }

    if (titles_ok) {
        start_async_title_scan(scanner, ui);
    } else {
        ui_show_error(ui, "Error de servicios del sistema",
                      "No se pudieron inicializar los servicios ns/ncm de Horizon OS.");
    }

    XciJobSnapshot      job_snap;
    SuperXciJobSnapshot batch_snap;
    memset(&job_snap,   0, sizeof(job_snap));
    memset(&batch_snap, 0, sizeof(batch_snap));

    u64 tick_freq       = armGetSystemTickFreq();
    u64 hold_dir_start  = 0;
    u64 hold_dir_repeat = 0;
    u64 cancel_b_start  = 0;
    bool prev_usb_avail = storage->usb.available;

    bool touch_down    = false;
    int  touch_start_x = 0, touch_start_y = 0;
    int  touch_last_x  = 0, touch_last_y  = 0;
    bool touch_dragged = false;

    appletHook(&g_diag_applet_cookie, diag_applet_hook_cb, NULL);
    g_diag_applet_hooked = true;
    diag_log_mem_and_state("startup-before-loop", ui, browser);

    int  diag_trace_frames      = 0;
    bool diag_post_conv_active  = false;
    u64  diag_last_hb_tick      = 0;
    u64  diag_loop_iter         = 0;

    while (1) {
        if (diag_trace_frames > 0) {
            LOG_DIAG("[LOOP] iter=%llu BEFORE appletMainLoop (focus=%d)",
                     (unsigned long long)diag_loop_iter, (int)appletGetFocusState());
        }
        bool keep_running = appletMainLoop();
        if (diag_trace_frames > 0 || !keep_running) {
            LOG_DIAG("[LOOP] iter=%llu AFTER appletMainLoop -> %d (focus=%d)",
                     (unsigned long long)diag_loop_iter, keep_running ? 1 : 0, (int)appletGetFocusState());
        }
        if (!keep_running) break;
        diag_loop_iter++;

        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);

        if (diag_trace_frames > 0) {
            LOG_DIAG("[LOOP] iter=%llu padUpdate kDown=0x%llX kHeld=0x%llX modal=%d screen=%d",
                     (unsigned long long)diag_loop_iter, (unsigned long long)kDown,
                     (unsigned long long)kHeld, (int)ui->modal, (int)ui->screen);
        } else if (diag_post_conv_active && kDown != 0) {
            LOG_DIAG("[INPUT] post-conv kDown=0x%llX modal=%d screen=%d focus=%d",
                     (unsigned long long)kDown, (int)ui->modal, (int)ui->screen, (int)appletGetFocusState());
        }

        if (diag_post_conv_active) {
            u64 hb_now = armGetSystemTick();
            if (diag_last_hb_tick == 0 || (hb_now - diag_last_hb_tick) >= (tick_freq * 2ULL)) {
                diag_last_hb_tick = hb_now;
                diag_log_mem_and_state("post-conv-hb", ui, browser);
            }
        }

        /* 1. Poll async title scan */
        poll_async_title_scan(scanner, ui, catalog, storage);

        /* 2. Poll USB hot-plug events when idle */
        if (ui->modal != MODAL_PROGRESS && ui->modal != MODAL_BATCH_PROGRESS &&
            ui->modal != MODAL_UNINSTALL && ui->modal != MODAL_ANALYZING) {
            if (diag_trace_frames > 0) LOG_DIAG("[LOOP] BEFORE storage_poll_hotplug");
            bool hp_changed = storage_poll_hotplug();
            if (diag_trace_frames > 0) LOG_DIAG("[LOOP] AFTER storage_poll_hotplug -> %d", hp_changed ? 1 : 0);
            if (hp_changed) {
                storage_get_snapshot(storage);
                if (ui->screen == SCREEN_FILE_BROWSER) {
                    file_browser_refresh(browser, storage);
                    clamp_browser_selection(browser);
                }
                if (storage->usb.available && !prev_usb_avail) {
                    u64 usb_freed = 0;
                    u32 usb_cleaned = storage_cleanup_orphaned_temps(false, true, &usb_freed);
                    if (usb_cleaned > 0) {
                        storage_get_snapshot(storage);
                        if (ui->screen == SCREEN_FILE_BROWSER) {
                            file_browser_refresh(browser, storage);
                            clamp_browser_selection(browser);
                        }
                        char sz_s[32], msg[160];
                        storage_format_size_1dp(usb_freed, sz_s, sizeof(sz_s));
                        snprintf(msg, sizeof(msg), "USB conectado (%s) • %u temp(s) limpiados (%s)",
                                 storage->usb.fs_type_str, (unsigned)usb_cleaned, sz_s);
                        ui_show_toast(ui, msg, true, 3200);
                    } else {
                        char msg[128];
                        snprintf(msg, sizeof(msg), "Unidad USB conectada (%s)", storage->usb.fs_type_str);
                        ui_show_toast(ui, msg, true, 2600);
                    }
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
                if (abs(tx - touch_start_x) > 20 || abs(ty - touch_start_y) > 20) {
                    touch_dragged = true;
                }
                int dy_step = ty - touch_last_y;
                if (ui->modal == MODAL_NONE && ui->screen == SCREEN_INSTALLED_GAMES &&
                    !ui->is_scanning && catalog->count > UI_GRID_VISIBLE) {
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
                } else if (ui->modal == MODAL_NONE && ui->screen == SCREEN_FILE_BROWSER &&
                           !browser->at_root && browser->entry_count > UI_BROWSER_VISIBLE) {
                    if (dy_step <= -44) {
                        browser->scroll_top++;
                        int max_sc = (int)browser->entry_count - UI_BROWSER_VISIBLE;
                        if (browser->scroll_top > max_sc) browser->scroll_top = max_sc;
                        touch_last_y = ty;
                    } else if (dy_step >= 44) {
                        browser->scroll_top--;
                        if (browser->scroll_top < 0) browser->scroll_top = 0;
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

        /* 4. Handle active modal states first */
        if (ui->modal == MODAL_PROGRESS) {
            xci_builder_get_snapshot(xci_job, &job_snap);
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
        } else if (ui->modal == MODAL_BATCH_PROGRESS) {
            super_xci_builder_get_snapshot(batch_job, &batch_snap);
            if (!batch_snap.cancel_requested && (kHeld & HidNpadButton_B)) {
                u64 now = armGetSystemTick();
                if (cancel_b_start == 0) cancel_b_start = now;
                u64 held_ms = ((now - cancel_b_start) * 1000ULL) / tick_freq;
                ui->cancel_hold_pct = (float)held_ms / (float)CANCEL_HOLD_MS;
                if (held_ms >= CANCEL_HOLD_MS) {
                    super_xci_builder_request_cancel(batch_job);
                    ui->cancel_hold_pct = 0.0f;
                    cancel_b_start = 0;
                }
            } else {
                cancel_b_start      = 0;
                ui->cancel_hold_pct = 0.0f;
            }

            if (batch_snap.state != XCI_JOB_RUNNING) {
                diag_post_conv_active = true;
                diag_last_hb_tick     = armGetSystemTick();
                storage_set_diag_trace(true);
                LOG_DIAG("[BATCH-DONE] state=%d BEFORE join_if_finished", (int)batch_snap.state);
                super_xci_builder_join_if_finished(batch_job);
                LOG_DIAG("[BATCH-DONE] AFTER join_if_finished; BEFORE storage_refresh");
                cancel_b_start      = 0;
                ui->cancel_hold_pct = 0.0f;
                storage_refresh();
                LOG_DIAG("[BATCH-DONE] AFTER storage_refresh; BEFORE file_browser_refresh");
                storage_get_snapshot(storage);
                if (ui->screen == SCREEN_FILE_BROWSER) {
                    file_browser_refresh(browser, storage);
                }
                LOG_DIAG("[BATCH-DONE] AFTER file_browser_refresh (entries=%u)", (unsigned)browser->entry_count);
                diag_log_mem_and_state("after-batch-done", ui, browser);

                if (batch_snap.state == XCI_JOB_DONE) {
                    file_browser_clear_selection(browser);
                    ui->batch_comp_scroll = 0;
                    ui->complete_sel      = 0;
                    ui->modal             = MODAL_BATCH_COMPLETE;
                    diag_trace_frames     = 3;
                    ui_set_diag_trace(true);
                } else if (batch_snap.state == XCI_JOB_CANCELLED) {
                    ui->modal = MODAL_NONE;
                    ui_show_toast(ui, "Conversión cancelada. Archivo parcial eliminado.", false, 2800);
                } else {
                    ui_show_error(ui, "Error creando Super XCI",
                                  batch_snap.error_msg[0] ? batch_snap.error_msg
                                                          : "No se pudo completar el ensamblado Super XCI.");
                }
            }
        } else if (ui->modal == MODAL_ANALYZING) {
            bool done = false;
            SuperXciAnalysis swapped;
            memset(&swapped, 0, sizeof(swapped));
            mutexLock(&analyzer->lock);
            if (analyzer->completed && !analyzer->running) {
                done = true;
                analyzer->completed = false;
                swapped = analyzer->staging;
                memset(&analyzer->staging, 0, sizeof(analyzer->staging));
            }
            mutexUnlock(&analyzer->lock);

            if (done) {
                if (analyzer->thread_created) {
                    threadWaitForExit(&analyzer->thread);
                    threadClose(&analyzer->thread);
                    analyzer->thread_created = false;
                }
                pkg_analysis_free(analysis);
                *analysis = swapped;
                storage_get_snapshot(storage);

                ui->summary_scroll = 0;
                if (ui_summary_dest_enabled(storage, analysis, 0, NULL, 0))      ui->dest_sel = 0;
                else if (ui_summary_dest_enabled(storage, analysis, 1, NULL, 0)) ui->dest_sel = 1;
                else                                                             ui->dest_sel = 2;

                ui->modal = MODAL_SUPERXCI_SUMMARY;
            }
        } else if (ui->modal == MODAL_SUPERXCI_SUMMARY) {
            int vis_rows = (analysis->blocked_group_count > 0 || analysis->warning_count > 0) ? 3 : 4;
            int max_sc = ((int)analysis->group_count > vis_rows) ? ((int)analysis->group_count - vis_rows) : 0;

            if (kDown & HidNpadButton_B) {
                ui->modal = MODAL_NONE;
            } else if (kDown & HidNpadButton_AnyUp) {
                ui->dest_sel = (ui->dest_sel + 2) % 3;
            } else if (kDown & HidNpadButton_AnyDown) {
                ui->dest_sel = (ui->dest_sel + 1) % 3;
            } else if ((kDown & (HidNpadButton_L | HidNpadButton_ZL)) && ui->summary_scroll > 0) {
                ui->summary_scroll--;
            } else if ((kDown & (HidNpadButton_R | HidNpadButton_ZR)) && ui->summary_scroll < max_sc) {
                ui->summary_scroll++;
            } else if (kDown & HidNpadButton_A) {
                confirm_summary_destination(ui, storage, analysis, batch_job);
            } else if (tap_released) {
                if (!point_in_rect(tap_x, tap_y, ui->hit.modal_rect)) {
                    ui->modal = MODAL_NONE;
                } else {
                    for (int i = 0; i < ui->hit.modal_opt_count; i++) {
                        if (point_in_rect(tap_x, tap_y, ui->hit.modal_opt_rects[i])) {
                            if (ui->dest_sel == i || i == 2) {
                                ui->dest_sel = i;
                                confirm_summary_destination(ui, storage, analysis, batch_job);
                            } else {
                                ui->dest_sel = i;
                            }
                            break;
                        }
                    }
                }
            }
        } else if (ui->modal == MODAL_BATCH_COMPLETE) {
            bool can_delete = (batch_snap.deletable_source_count > 0);
            int vis_rows = can_delete ? 3 : 5;
            int max_sc = ((int)batch_snap.output_count > vis_rows) ? ((int)batch_snap.output_count - vis_rows) : 0;

            bool trigger_action = false;
            if (kDown & HidNpadButton_B) {
                ui->modal = MODAL_NONE;
            } else if (can_delete && (kDown & (HidNpadButton_AnyUp | HidNpadButton_AnyDown))) {
                ui->complete_sel = 1 - ui->complete_sel;
            } else if (!can_delete && (kDown & HidNpadButton_AnyUp) && ui->batch_comp_scroll > 0) {
                ui->batch_comp_scroll--;
            } else if (!can_delete && (kDown & HidNpadButton_AnyDown) && ui->batch_comp_scroll < max_sc) {
                ui->batch_comp_scroll++;
            } else if ((kDown & (HidNpadButton_L | HidNpadButton_ZL)) && ui->batch_comp_scroll > 0) {
                ui->batch_comp_scroll--;
            } else if ((kDown & (HidNpadButton_R | HidNpadButton_ZR)) && ui->batch_comp_scroll < max_sc) {
                ui->batch_comp_scroll++;
            } else if (kDown & HidNpadButton_A) {
                trigger_action = true;
            } else if (tap_released) {
                if (!can_delete) {
                    ui->modal = MODAL_NONE;
                } else if (!point_in_rect(tap_x, tap_y, ui->hit.modal_rect)) {
                    ui->modal = MODAL_NONE;
                } else {
                    for (int i = 0; i < ui->hit.modal_opt_count; i++) {
                        if (point_in_rect(tap_x, tap_y, ui->hit.modal_opt_rects[i])) {
                            if (ui->complete_sel == i) {
                                trigger_action = true;
                            } else {
                                ui->complete_sel = i;
                            }
                            break;
                        }
                    }
                }
            }

            if (trigger_action) {
                if (!can_delete || ui->complete_sel == 1) {
                    LOG_DIAG("[POST-DEL] User chose Keep/Close (can_delete=%d sel=%d)",
                             can_delete ? 1 : 0, ui->complete_sel);
                    ui->modal = MODAL_NONE;
                    diag_trace_frames = 8;
                    ui_set_diag_trace(true);
                } else {
                    u32 del_ok = 0, del_fail = 0;
                    u64 freed  = 0;
                    storage_set_diag_trace(true);
                    LOG_DIAG("[POST-DEL] STEP 1: BEFORE super_xci_builder_delete_converted_sources");
                    super_xci_builder_delete_converted_sources(batch_job, &del_ok, &del_fail, &freed);
                    LOG_DIAG("[POST-DEL] STEP 2: AFTER delete (ok=%u fail=%u freed=%llu); BEFORE get_snapshot",
                             (unsigned)del_ok, (unsigned)del_fail, (unsigned long long)freed);
                    super_xci_builder_get_snapshot(batch_job, &batch_snap);
                    LOG_DIAG("[POST-DEL] STEP 3: BEFORE storage_refresh");
                    storage_refresh();
                    LOG_DIAG("[POST-DEL] STEP 4: AFTER storage_refresh; BEFORE storage_get_snapshot");
                    storage_get_snapshot(storage);
                    LOG_DIAG("[POST-DEL] STEP 5: BEFORE file_browser_refresh (screen=%d at_root=%d rel=\"%s\" entries=%u)",
                             (int)ui->screen, browser->at_root ? 1 : 0, browser->rel_path, (unsigned)browser->entry_count);
                    if (ui->screen == SCREEN_FILE_BROWSER) {
                        file_browser_refresh(browser, storage);
                        LOG_DIAG("[POST-DEL] STEP 6: AFTER file_browser_refresh (entries=%u sel=%d); BEFORE clamp",
                                 (unsigned)browser->entry_count, browser->selected_row);
                        clamp_browser_selection(browser);
                    }
                    ui->modal = MODAL_NONE;
                    LOG_DIAG("[POST-DEL] STEP 7: modal=NONE; BEFORE ui_show_toast");

                    char sz_s[32], msg[220];
                    storage_format_size_1dp(freed, sz_s, sizeof(sz_s));
                    if (del_ok > 0 && del_fail == 0) {
                        snprintf(msg, sizeof(msg), "%u archivo(s) origen eliminados (%s liberados).",
                                 (unsigned)del_ok, sz_s);
                        ui_show_toast(ui, msg, true, 3400);
                    } else if (del_ok > 0 && del_fail > 0) {
                        snprintf(msg, sizeof(msg), "%u eliminados (%s), %u no se pudieron borrar.",
                                 (unsigned)del_ok, sz_s, (unsigned)del_fail);
                        ui_show_toast(ui, msg, false, 3600);
                    } else {
                        ui_show_toast(ui, "No se pudieron eliminar los archivos origen (¿solo lectura?).", false, 3400);
                    }
                    diag_log_mem_and_state("after-post-delete", ui, browser);
                    diag_trace_frames = 10;
                    ui_set_diag_trace(true);
                    LOG_DIAG("[POST-DEL] STEP 8: DONE handler, tracing next %d frames", diag_trace_frames);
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
        } else if (ui->screen == SCREEN_MODE_SELECT) {
            /* ---- Screen 0: Mode Selection ---- */
            if (kDown & HidNpadButton_Plus) {
                LOG_INFO("[MAIN] (+) pressed on Mode Select: exiting cleanly to Homebrew Menu");
                break;
            }
            if (kDown & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                ui->mode_sel = (ui->mode_sel == 0) ? 1 : 0;
            } else if (kDown & HidNpadButton_A) {
                if (ui->mode_sel == 0) {
                    ui->screen = SCREEN_INSTALLED_GAMES;
                } else {
                    storage_refresh();
                    storage_get_snapshot(storage);
                    file_browser_open_root(browser, storage);
                    ui->screen = SCREEN_FILE_BROWSER;
                }
            }
            if (tap_released) {
                for (int i = 0; i < 2; i++) {
                    if (point_in_rect(tap_x, tap_y, ui->hit.mode_card_rects[i])) {
                        if (ui->mode_sel == i) {
                            if (i == 0) {
                                ui->screen = SCREEN_INSTALLED_GAMES;
                            } else {
                                storage_refresh();
                                storage_get_snapshot(storage);
                                file_browser_open_root(browser, storage);
                                ui->screen = SCREEN_FILE_BROWSER;
                            }
                        } else {
                            ui->mode_sel = i;
                        }
                        break;
                    }
                }
            }
        } else if (ui->screen == SCREEN_FILE_BROWSER) {
            /* ---- Screen 2: Simple Full-Width File Browser ---- */
            if (kDown & HidNpadButton_Minus) {
                LOG_INFO("[MAIN] (-) quick exit pressed in File Browser");
                break;
            }
            if (kDown & HidNpadButton_Plus) {
                trigger_browser_analysis(ui, browser, analyzer, catalog);
            } else if (kDown & HidNpadButton_B) {
                if (!file_browser_go_up(browser, storage)) {
                    ui->screen = SCREEN_MODE_SELECT;
                } else {
                    clamp_browser_selection(browser);
                }
            } else if (kDown & HidNpadButton_A) {
                activate_browser_row(ui, browser, storage);
            } else {
                bool mv_u = (kDown & HidNpadButton_AnyUp)   != 0;
                bool mv_d = (kDown & HidNpadButton_AnyDown) != 0;
                bool any_ud = ((kHeld & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) != 0);
                if (mv_u || mv_d) {
                    hold_dir_start  = armGetSystemTick();
                    hold_dir_repeat = hold_dir_start;
                } else if (any_ud) {
                    u64 now = armGetSystemTick();
                    if ((now - hold_dir_start) > (tick_freq * 300ULL / 1000ULL) &&
                        (now - hold_dir_repeat) > (tick_freq * 95ULL / 1000ULL)) {
                        mv_u = (kHeld & HidNpadButton_AnyUp)   != 0;
                        mv_d = (kHeld & HidNpadButton_AnyDown) != 0;
                        hold_dir_repeat = now;
                    }
                }
                if (mv_u && browser->selected_row > 0) {
                    browser->selected_row--;
                    clamp_browser_selection(browser);
                } else if (mv_d && browser->selected_row + 1 < (int)browser->entry_count) {
                    browser->selected_row++;
                    clamp_browser_selection(browser);
                }
            }

            if (tap_released) {
                if (point_in_rect(tap_x, tap_y, ui->hit.footer_analyze_rect)) {
                    trigger_browser_analysis(ui, browser, analyzer, catalog);
                } else if (point_in_rect(tap_x, tap_y, ui->hit.footer_back_rect)) {
                    if (!file_browser_go_up(browser, storage)) {
                        ui->screen = SCREEN_MODE_SELECT;
                    } else {
                        clamp_browser_selection(browser);
                    }
                } else {
                    for (int i = 0; i < ui->hit.browser_drawn_count; i++) {
                        if (point_in_rect(tap_x, tap_y, ui->hit.browser_row_rects[i])) {
                            int ridx = ui->hit.browser_row_idx[i];
                            if (browser->selected_row == ridx) {
                                activate_browser_row(ui, browser, storage);
                            } else {
                                browser->selected_row = ridx;
                                clamp_browser_selection(browser);
                            }
                            break;
                        }
                    }
                }
            }
        } else {
            /* ---- Screen 1: Installed Games Grid (Preserved Existing Logic + B Return) ---- */
            if (kDown & HidNpadButton_Plus) {
                LOG_INFO("[MAIN] (+) pressed: exiting cleanly to Homebrew Menu");
                break;
            }
            if (kDown & HidNpadButton_B) {
                ui->screen = SCREEN_MODE_SELECT;
            } else if (!ui->is_scanning && catalog->count > 0) {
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
                    } else if (point_in_rect(tap_x, tap_y, ui->hit.footer_back_rect)) {
                        ui->screen = SCREEN_MODE_SELECT;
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
            } else if (tap_released && point_in_rect(tap_x, tap_y, ui->hit.footer_back_rect)) {
                ui->screen = SCREEN_MODE_SELECT;
            }
        }

        /* 5. Render frame at VSync 60 FPS */
        if (diag_trace_frames > 0) {
            LOG_DIAG("[LOOP] iter=%llu BEFORE ui_render (rem_trace=%d)",
                     (unsigned long long)diag_loop_iter, diag_trace_frames);
        }
        u64 t_ren = armGetSystemTick();
        ui_render(ui, storage, catalog, &job_snap, browser, analysis, &batch_snap);
        if (diag_trace_frames > 0) {
            u64 ren_ms = ((armGetSystemTick() - t_ren) * 1000ULL) / tick_freq;
            LOG_DIAG("[LOOP] iter=%llu AFTER ui_render (%llu ms)",
                     (unsigned long long)diag_loop_iter, (unsigned long long)ren_ms);
            diag_trace_frames--;
            if (diag_trace_frames == 0) {
                ui_set_diag_trace(false);
            }
        }
    }

    if (g_diag_applet_hooked) {
        appletUnhook(&g_diag_applet_cookie);
        g_diag_applet_hooked = false;
    }

    /* Clean shutdown */
    super_xci_builder_exit(batch_job);
    xci_builder_exit(xci_job);
    if (scanner->thread_created) {
        threadWaitForExit(&scanner->thread);
        threadClose(&scanner->thread);
    }
    if (uninst->thread_created) {
        threadWaitForExit(&uninst->thread);
        threadClose(&uninst->thread);
    }
    if (analyzer->thread_created) {
        threadWaitForExit(&analyzer->thread);
        threadClose(&analyzer->thread);
    }
    pkg_analysis_free(&analyzer->staging);
    pkg_analysis_free(analysis);
    file_browser_free(browser);
    titles_catalog_free(&scanner->staging);
    titles_catalog_free(catalog);

    /* Defensive clean of any lingering probe NCA on normal exit */
    remove("sdmc:/atmosphere/vgc_cache/_nxconv_probe.nca");

    ui_exit(ui);
    storage_exit();
    if (titles_ok) titles_exit();
    plExit();

    free(ui); free(catalog); free(storage); free(xci_job); free(batch_job);
    free(scanner); free(uninst); free(analyzer); free(browser); free(analysis);

    logger_exit();
    return 0;
}
