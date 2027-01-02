/*
 * main.c — StratosNX XCI Loader v2 (Interfaz minimalista estilo Wii con carrusel curvo de cartuchos Switch)
 * Version alternativa independiente que preserva intacta la v1 y reutiliza vgc_core, vgc_debug,
 * vgc_usb_state, nanojpeg.h y la cache VGCB de caratulas.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <switch.h>

#include "../common/vgc_debug.h"
#include "../common/vgc_home_marker.h"
#include "vgc_v2_data.h"
#include "vgc_v2_audio.h"
#include "vgc_v2_render.h"
#include "vgc_v2_forwarder.h"
#include "vgc_v2_jingles.h"
#include "vgc_v2_nextendo.h"

typedef enum {
    INTRO_CARTS_STAGGER = 0,
    INTRO_FOCUS_REVEAL,
    INTRO_DONE
} IntroPhase;

typedef struct {
    Framebuffer   *fb;
    bool           fb_ready;
    VgcV2Renderer *renderer;
    VgcV2Catalog  *catalog;
    VgcV2UiState  *ui;
} AppRenderCtx;

typedef enum {
    SLOT_ANIM_IDLE = 0,
    SLOT_ANIM_MOUNT_MODAL,
    SLOT_ANIM_MOUNT_MODAL_OUT,
    SLOT_ANIM_INSERTING,
    SLOT_ANIM_INSERT_HOLD,
    SLOT_ANIM_INSERT_REVERT,
    SLOT_ANIM_EJECTING,
    SLOT_ANIM_ERROR_MODAL,
    SLOT_ANIM_MOVE_CONFIRM_MODAL,
    SLOT_ANIM_MOVE_CONFIRM_OUT,
    SLOT_ANIM_TRANSFER_MODAL,
    SLOT_ANIM_TRANSFER_MODAL_OUT,
    SLOT_ANIM_DETAILS_MODAL,
    SLOT_ANIM_DETAILS_MODAL_OUT
} SlotAnimPhase;

typedef struct {
    bool auto_sleep_locked;
    bool exit_locked;
    bool home_btn_blocked;
} TransferSystemLocks;

static void beginTransferSystemLocks(TransferSystemLocks *locks) {
    if (!locks) return;
    memset(locks, 0, sizeof(*locks));
#ifdef __SWITCH__
    if (R_SUCCEEDED(appletSetAutoSleepDisabled(true))) {
        locks->auto_sleep_locked = true;
    }
    if (R_SUCCEEDED(appletLockExit())) {
        locks->exit_locked = true;
    }
    if (R_SUCCEEDED(appletBeginBlockingHomeButtonShortAndLongPressed(0))) {
        locks->home_btn_blocked = true;
    }
#endif
}

static void endTransferSystemLocks(TransferSystemLocks *locks) {
    if (!locks) return;
#ifdef __SWITCH__
    if (locks->home_btn_blocked) {
        appletEndBlockingHomeButtonShortAndLongPressed();
        locks->home_btn_blocked = false;
    }
    if (locks->exit_locked) {
        appletUnlockExit();
        locks->exit_locked = false;
    }
    if (locks->auto_sleep_locked) {
        appletSetAutoSleepDisabled(false);
        locks->auto_sleep_locked = false;
    }
#endif
}

static void moveWorkerFunc(void *arg) {
    VgcV2MoveJob *job = (VgcV2MoveJob *)arg;
    if (!job) return;
    vgcV2ExecuteMoveJob(job);
}

static Result createWorkerThreadSmart(Thread *thr, ThreadFunc func, void *arg,
                                      size_t stack_sz, bool higher_prio_than_main,
                                      int *out_core, int *out_prio,
                                      u32 *out_main_core, s32 *out_main_prio) {
    u32 cur_core  = svcGetCurrentProcessorNumber();
    s32 main_prio = 0x2C;
    if (R_FAILED(svcGetThreadPriority(&main_prio, CUR_THREAD_HANDLE)) || main_prio < 0x1C || main_prio > 0x3B) {
        main_prio = 0x2C;
    }
    if (out_main_core) *out_main_core = cur_core;
    if (out_main_prio) *out_main_prio = main_prio;

    /* Elegir un nucleo libre distinto al de renderizado (en aplicaciones/forwarder cores 0..2 estan disponibles)
     * para evitar inanicion cooperativa en Horizon OS (prio 0x2C en el mismo nucleo no tiene time-slicing). */
    int alt_core = (cur_core == 0) ? 1 : 0;
    int pref_prio = main_prio;
    if (higher_prio_than_main && main_prio > 0x1E) {
        pref_prio = main_prio - 2; /* Menor numero = mayor prioridad en HOS (ej. 0x2A > 0x2C) */
    }

    struct { int prio; int core; } attempts[4] = {
        { pref_prio, alt_core },
        { pref_prio, -2       },
        { main_prio, alt_core },
        { 0x2C,      -2       }
    };

    Result last_rc = 0;
    for (int i = 0; i < 4; i++) {
        last_rc = threadCreate(thr, func, arg, NULL, stack_sz, attempts[i].prio, attempts[i].core);
        if (R_SUCCEEDED(last_rc)) {
            if (out_core) *out_core = attempts[i].core;
            if (out_prio) *out_prio = attempts[i].prio;
            return last_rc;
        }
    }
    return last_rc;
}

static bool startMoveThread(Thread *thr, bool *thr_active, VgcV2MoveJob *job, const VgcV2MovePlan *plan) {
    if (!thr || !thr_active || !job || !plan) return false;
    memset(job, 0, sizeof(*job));
    job->plan        = *plan;
    job->total_bytes = plan->total_bytes;

    int chosen_core = -2, chosen_prio = 0x2C;
    u32 main_core = 0;
    s32 main_prio = 0x2C;
    Result rc = createWorkerThreadSmart(thr, moveWorkerFunc, job, 0x40000, false,
                                        &chosen_core, &chosen_prio, &main_core, &main_prio);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][MOVE][ERR] threadCreate fallo (0x%X).", rc);
        return false;
    }
    rc = threadStart(thr);
    if (R_FAILED(rc)) {
        threadClose(thr);
        vgcLog("[XCI-APP-V2][MOVE][ERR] threadStart fallo (0x%X).", rc);
        return false;
    }
    vgcLog("[XCI-APP-V2][MOVE] Hilo de transferencia iniciado (core=%d prio=0x%X, main core=%u prio=0x%X).",
           chosen_core, chosen_prio, (unsigned)main_core, (unsigned)main_prio);
    *thr_active = true;
    return true;
}

static void finishMoveThread(Thread *thr, bool *thr_active) {
    if (thr && thr_active && *thr_active) {
        threadWaitForExit(thr);
        threadClose(thr);
        *thr_active = false;
    }
}

static void showErrorModal(VgcV2UiState *ui, SlotAnimPhase *slot_phase, float *slot_anim_t,
                           float *overlay_timer, const char *title, const char *msg) {
    if (!ui) return;
    ui->overlay_msg        = NULL;
    ui->overlay_is_err     = false;
    if (overlay_timer) *overlay_timer = 0.0f;
    ui->error_modal_active = true;
    ui->error_modal_alpha  = 0.0f;
    snprintf(ui->error_modal_title, sizeof(ui->error_modal_title), "%s",
             (title && title[0]) ? title : "Aviso");
    snprintf(ui->error_modal_msg, sizeof(ui->error_modal_msg), "%s",
             (msg && msg[0]) ? msg : "Ha ocurrido un error inesperado.");
    if (slot_phase)  *slot_phase  = SLOT_ANIM_ERROR_MODAL;
    if (slot_anim_t) *slot_anim_t = 0.0f;
}

typedef struct {
    VgcV2Catalog         *catalog;
    const VgcV2GameEntry *game;
    bool                  is_unmount;
    volatile bool         done;
    volatile bool         success;
    char                  status_msg[256];
} AsyncIoJob;

static void asyncIoWorkerFunc(void *arg) {
    AsyncIoJob *job = (AsyncIoJob *)arg;
    if (!job || !job->catalog) return;
    if (job->is_unmount) {
        vgcV2UnmountGame(job->catalog);
        job->success = true;
    } else if (job->game) {
        job->success = vgcV2MountGame(job->catalog, job->game, NULL, NULL);
    } else {
        job->success = false;
    }
    snprintf(job->status_msg, sizeof(job->status_msg), "%s", job->catalog->status_msg);
    __sync_synchronize();
    job->done = true;
}

static bool startAsyncIoJob(Thread *thr, bool *thr_active, AsyncIoJob *job,
                            VgcV2Catalog *cat, const VgcV2GameEntry *game, bool is_unmount) {
    if (!thr || !thr_active || !job || !cat) return false;
    memset(job, 0, sizeof(*job));
    job->catalog    = cat;
    job->game       = game;
    job->is_unmount = is_unmount;
    job->done       = false;
    job->success    = false;

    int chosen_core = -2, chosen_prio = 0x2C;
    u32 main_core = 0;
    s32 main_prio = 0x2C;
    Result rc = createWorkerThreadSmart(thr, asyncIoWorkerFunc, job, 0x20000, true,
                                        &chosen_core, &chosen_prio, &main_core, &main_prio);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][WARN] threadCreate fallo (0x%X), ejecutando sincrono.", rc);
        asyncIoWorkerFunc(job);
        *thr_active = false;
        return true;
    }
    rc = threadStart(thr);
    if (R_FAILED(rc)) {
        threadClose(thr);
        vgcLog("[XCI-APP-V2][WARN] threadStart fallo (0x%X), ejecutando sincrono.", rc);
        asyncIoWorkerFunc(job);
        *thr_active = false;
        return true;
    }
    vgcLog("[XCI-APP-V2][ASYNC] io_thread %s iniciado (core=%d prio=0x%X, main core=%u prio=0x%X).",
           is_unmount ? "unmount" : "mount",
           chosen_core, chosen_prio, (unsigned)main_core, (unsigned)main_prio);
    *thr_active = true;
    return true;
}

static void finishAsyncIoThread(Thread *thr, bool *thr_active) {
    if (thr && thr_active && *thr_active) {
        threadWaitForExit(thr);
        threadClose(thr);
        *thr_active = false;
    }
}

static inline float easeOutCubic(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

static inline float easeInOutCubic(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    return (t < 0.5f) ? (4.0f * t * t * t) : (1.0f - powf(-2.0f * t + 2.0f, 3.0f) * 0.5f);
}

static void syncMountedSelectionFlags(const VgcV2Catalog *cat, VgcV2UiState *ui) {
    if (!cat || !ui) return;
    bool sel_mounted = false;
    if (ui->filtered_count > 0 && ui->selected_idx >= 0 && ui->selected_idx < ui->filtered_count) {
        int ridx = ui->filtered_indices[ui->selected_idx];
        if (ridx >= 0 && ridx < cat->count) {
            sel_mounted = vgcV2IsGameMounted(&cat->games[ridx], ui->mounted_title_id, ui->mounted_path);
        }
    }
    ui->selected_is_mounted = sel_mounted;
    ui->footer_show_eject   = sel_mounted;
    ui->show_inserted_pill  = sel_mounted;
}

static void updateLocalClock(VgcV2UiState *ui) {
    if (!ui) return;
    u64 posix_ts = 0;
    TimeCalendarTime cal;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &posix_ts)) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(posix_ts, &cal, NULL))) {
        ui->clock_hour = cal.hour;
        ui->clock_min  = cal.minute;
        ui->clock_sec  = cal.second;
    } else if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &posix_ts)) &&
               R_SUCCEEDED(timeToCalendarTimeWithMyRule(posix_ts, &cal, NULL))) {
        ui->clock_hour = cal.hour;
        ui->clock_min  = cal.minute;
        ui->clock_sec  = cal.second;
    }
}

static void presentFrame(AppRenderCtx *rc) {
    if (!rc || !rc->fb_ready || !rc->renderer || !rc->ui) return;
    u32 stride_bytes = 0;
    uint32_t *buf = (uint32_t *)framebufferBegin(rc->fb, &stride_bytes);
    if (!buf) return;
    vgcV2RenderFrame(rc->renderer, buf, stride_bytes / sizeof(uint32_t), rc->catalog, rc->ui);
    framebufferEnd(rc->fb);
}

static void onProgressUpdate(const char *msg, void *userdata) {
    AppRenderCtx *rc = (AppRenderCtx *)userdata;
    if (!rc || !rc->ui) return;
    rc->ui->overlay_msg    = msg;
    rc->ui->overlay_is_err = false;
    updateLocalClock(rc->ui);
    presentFrame(rc);
}

static void playSelectedGameJingle(const VgcV2Catalog *cat, const VgcV2UiState *ui) {
    if (!cat || !ui || ui->filtered_count <= 0 ||
        ui->selected_idx < 0 || ui->selected_idx >= ui->filtered_count) {
        vgcV2AudioStopJingle();
        return;
    }
    int ridx = ui->filtered_indices[ui->selected_idx];
    if (ridx < 0 || ridx >= cat->count) {
        vgcV2AudioStopJingle();
        return;
    }
    vgcV2AudioPlayJingle(vgcV2JingleResolveBaseTid(&cat->games[ridx]));
}

static void stepSelection(const VgcV2Catalog *cat, VgcV2UiState *ui, int count, int delta) {
    if (count <= 1 || delta == 0) return;
    int prev = ui->selected_idx;
    int next = (prev + delta) % count;
    if (next < 0) next += count;
    ui->selected_idx = next;

    if (next != prev) {
        vgcV2AudioPlayNavTick();
        playSelectedGameJingle(cat, ui);
    }

    if (delta < 0) ui->arrow_flash_l = 1.0f;
    if (delta > 0) ui->arrow_flash_r = 1.0f;
}

static void recordSelectionForPersistence(const VgcV2Catalog *cat, const VgcV2UiState *ui,
                                          VgcV2UserPrefs *prefs, bool *prefs_save_dirty,
                                          float *prefs_save_delay) {
    if (!cat || !ui || !prefs) return;
    if (ui->filtered_count <= 0 || ui->selected_idx < 0 || ui->selected_idx >= ui->filtered_count) return;
    int ridx = ui->filtered_indices[ui->selected_idx];
    if (ridx < 0 || ridx >= cat->count) return;

    const char *new_path = cat->games[ridx].path;
    if (!prefs->has_last_selected ||
        prefs->last_selected_index != ui->selected_idx ||
        strcasecmp(prefs->last_selected_path, new_path) != 0) {
        snprintf(prefs->last_selected_path, sizeof(prefs->last_selected_path), "%s", new_path);
        prefs->last_selected_index = ui->selected_idx;
        prefs->has_last_selected   = true;
        if (prefs_save_dirty) *prefs_save_dirty = true;
        if (prefs_save_delay) *prefs_save_delay = 0.40f;
    }
}

static void rebuildFilteredCatalog(const VgcV2Catalog *cat, VgcV2UiState *ui, const char *prefer_path) {
    if (!cat || !ui) return;
    int n = 0;
    for (int i = 0; i < cat->count && n < VGC_V2_MAX_GAMES; i++) {
        bool match = false;
        switch (ui->filter_mode) {
            case VGC_V2_FILTER_SD:
                match = !cat->games[i].is_usb;
                break;
            case VGC_V2_FILTER_USB:
                match = cat->games[i].is_usb;
                break;
            case VGC_V2_FILTER_ALL:
            default:
                match = true;
                break;
        }
        if (match) {
            ui->filtered_indices[n++] = i;
        }
    }
    ui->filtered_count = n;

    int new_sel = 0;
    if (prefer_path && prefer_path[0] && n > 0) {
        for (int i = 0; i < n; i++) {
            if (strcasecmp(cat->games[ui->filtered_indices[i]].path, prefer_path) == 0) {
                new_sel = i;
                break;
            }
        }
    }
    ui->selected_idx = new_sel;
    ui->anim_pos     = (float)new_sel;
}

static void applyFilterMode(const VgcV2Catalog *cat, VgcV2UiState *ui, VgcV2FilterMode mode,
                            int *hold_dir, float *hold_timer, float *hold_repeat,
                            float *overlay_timer) {
    if (!cat || !ui) return;
    if (mode < 0 || mode >= VGC_V2_FILTER_COUNT) mode = VGC_V2_FILTER_ALL;

    /* Validacion estricta: impedir filtro USB si el dispositivo no esta montado/accesible
     * (sin mostrar notificaciones propias de XCI Loader NX; el sistema nativo notifica USB). */
    if (mode == VGC_V2_FILTER_USB && !vgcV2CanAccessUsb(cat)) {
        return;
    }

    if (ui->filter_mode == mode) return;

    char cur_path[512];
    cur_path[0] = '\0';
    if (ui->filtered_count > 0 && ui->selected_idx >= 0 && ui->selected_idx < ui->filtered_count) {
        int real_idx = ui->filtered_indices[ui->selected_idx];
        if (real_idx >= 0 && real_idx < cat->count) {
            snprintf(cur_path, sizeof(cur_path), "%s", cat->games[real_idx].path);
        }
    }

    ui->filter_mode = mode;
    rebuildFilteredCatalog(cat, ui, cur_path);
    vgcV2AudioStopJingle();
    ui->overlay_msg = NULL;
    ui->overlay_is_err = false;
    if (overlay_timer) *overlay_timer = 0.0f;
    if (hold_dir)      *hold_dir      = 0;
    if (hold_timer)    *hold_timer    = 0.0f;
    if (hold_repeat)   *hold_repeat   = 0.0f;
}

static void triggerThemeToggle(VgcV2UiState *ui, float *theme_from, float *theme_to,
                               float *theme_anim_t, float *theme_anim_dur,
                               bool *theme_save_dirty, float *theme_save_delay) {
    if (!ui || !theme_from || !theme_to || !theme_anim_t || !theme_anim_dur) return;
    ui->theme_mode = (ui->theme_mode == VGC_V2_THEME_DARK)
        ? VGC_V2_THEME_LIGHT
        : VGC_V2_THEME_DARK;
    *theme_from = ui->theme_blend;
    *theme_to   = (ui->theme_mode == VGC_V2_THEME_DARK) ? 1.0f : 0.0f;
    float dist  = fabsf(*theme_to - *theme_from);
    /* ~300 ms para transicion completa; proporcional en inversiones rapidas sin saltos */
    *theme_anim_dur = 0.30f * (0.35f + 0.65f * dist);
    if (*theme_anim_dur < 0.08f) *theme_anim_dur = 0.08f;
    *theme_anim_t = 0.0f;
    if (theme_save_dirty) *theme_save_dirty = true;
    if (theme_save_delay) *theme_save_delay = 0.35f;
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    Result set_rc = setInitialize();

    Framebuffer fb;
    NWindow *win = nwindowGetDefault();
    /* Triple buffering (3 slots) para evitar caidas de VSync 60->30 FPS */
    framebufferCreate(&fb, win, VGC_V2_DESIGN_W, VGC_V2_DESIGN_H, PIXEL_FORMAT_RGBA_8888, 3);
    framebufferMakeLinear(&fb);

    VgcV2Renderer renderer;
    if (!vgcV2RenderInit(&renderer, VGC_V2_DESIGN_W, VGC_V2_DESIGN_H)) {
        framebufferClose(&fb);
        if (R_SUCCEEDED(set_rc)) setExit();
        return 1;
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    static VgcV2Catalog catalog;
    vgcV2CatalogInit(&catalog);

    VgcV2UiState ui;
    memset(&ui, 0, sizeof(ui));
    updateLocalClock(&ui);

    vgcInitLogging(VGC_UNIFIED_LOG_PATH);
    vgcLog("[XCI-APP-V2] StratosNX XCI Loader NX iniciado (set_rc=0x%X).", set_rc);
    vgcHomeMarkerAcquire("XCI_Loader_NX_V2");

    /* Inicializar motor ligero de efectos de sonido (no bloqueante, fallo silencioso) */
    vgcV2AudioInit();

    /* Inicializar cliente asincrono Nextendo (carga cache compartida en disco al instante) */
    VgcV2NextendoClient nextendo;
    vgcV2NextendoInit(&nextendo);

    /* Inicializar descargador incremental en segundo plano de sonidos personalizados por juego */
    VgcV2JinglesManager jingles;
    vgcV2JinglesInit(&jingles);

    /* Cargar preferencias persistentes (tema + ultima posicion) ANTES de renderizar el primer frame */
    VgcV2UserPrefs user_prefs;
    vgcV2LoadUserPrefs(&user_prefs);
    ui.theme_mode  = user_prefs.theme;
    ui.theme_blend = (ui.theme_mode == VGC_V2_THEME_DARK) ? 1.0f : 0.0f;

    AppRenderCtx rc = { &fb, true, &renderer, &catalog, &ui };

    /* Mostrar interfaz base limpia sin cartuchos durante el escaneo inicial */
    ui.intro_active       = true;
    ui.intro_ui_alpha     = 1.0f;
    ui.intro_cart_elapsed = -1.0f;
    ui.intro_focus_alpha  = 0.0f;
    ui.overlay_msg        = "Escaneando juegos en microSD y USB...";
    ui.overlay_is_err     = false;
    presentFrame(&rc);

    /* Auto-instalar forwarder de Menu HOME al iniciar (estilo Tinfoil; si ya existe no hace nada) */
    VgcFwdInstallStatus fwd_status = vgcV2EnsureHomeForwarderInstalled(onProgressUpdate, &rc);
    if (fwd_status == VGC_FWD_INSTALLED_NOW) {
        onProgressUpdate("Escaneando juegos en microSD y USB...", &rc);
    }

    vgcV2CatalogRescan(&catalog, false, onProgressUpdate, &rc);
    vgcV2NextendoApplyToCatalog(&nextendo.table, &catalog);
    vgcV2BakeAllCartridges(&catalog);
    vgcV2JinglesSyncCatalog(&jingles, &catalog, nextendo.wifi_connected, false);

    ui.filter_mode     = VGC_V2_FILTER_ALL;
    ui.filter_anim_pos = (float)ui.filter_mode;
    ui.usb_connected   = vgcV2CanAccessUsb(&catalog);

    /* Detectar estado persistente nativo del cartucho actualmente montado al abrir la app */
    {
        VgcV2MountedState mst;
        if (vgcV2ReadMountedState(&mst)) {
            ui.mounted_title_id = mst.title_id;
            snprintf(ui.mounted_path, sizeof(ui.mounted_path), "%s", mst.xci_path);
            vgcLog("[XCI-APP-V2] Cartucho montado detectado al inicio: tid=0x%016llX path='%s'",
                   (unsigned long long)ui.mounted_title_id, ui.mounted_path);
        }
    }
    /* Restaurar ultima posicion guardada (con respaldo al cartucho montado o indice acotado) */
    if (user_prefs.has_last_selected && user_prefs.last_selected_path[0]) {
        rebuildFilteredCatalog(&catalog, &ui, user_prefs.last_selected_path);
        bool matched_saved = false;
        if (ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
            int ridx = ui.filtered_indices[ui.selected_idx];
            if (ridx >= 0 && ridx < catalog.count &&
                strcasecmp(catalog.games[ridx].path, user_prefs.last_selected_path) == 0) {
                matched_saved = true;
            }
        }
        if (!matched_saved) {
            if (ui.mounted_path[0]) {
                rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path);
            } else if (ui.filtered_count > 0 && user_prefs.last_selected_index > 0) {
                int clamped = user_prefs.last_selected_index;
                if (clamped >= ui.filtered_count) clamped = ui.filtered_count - 1;
                ui.selected_idx = clamped;
                ui.anim_pos     = (float)clamped;
            }
        }
    } else if (user_prefs.has_last_selected && user_prefs.last_selected_index > 0) {
        rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path[0] ? ui.mounted_path : NULL);
        if (!ui.mounted_path[0] && ui.filtered_count > 0) {
            int clamped = user_prefs.last_selected_index;
            if (clamped >= ui.filtered_count) clamped = ui.filtered_count - 1;
            ui.selected_idx = clamped;
            ui.anim_pos     = (float)clamped;
        }
    } else {
        rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path[0] ? ui.mounted_path : NULL);
    }
    syncMountedSelectionFlags(&catalog, &ui);
    if (ui.selected_is_mounted) {
        ui.dock_open       = 1.0f;
        ui.dock_depth      = 1.0f;
        ui.neighbor_spread = 1.0f;
    }
    ui.overlay_msg    = NULL;
    ui.overlay_is_err = false;

    int vis_n = vgcV2CountVisibleCarts(&catalog, &ui);
    float stagger_total = (vis_n > 0)
        ? ((float)(vis_n - 1) * VGC_V2_INTRO_STAGGER_DELAY + VGC_V2_INTRO_CART_DUR)
        : 0.0f;
    IntroPhase intro_phase = (stagger_total > 0.0f) ? INTRO_CARTS_STAGGER : INTRO_DONE;
    float intro_t          = 0.0f;
    float app_elapsed      = 0.0f;

    if (intro_phase == INTRO_CARTS_STAGGER) {
        ui.intro_active       = true;
        ui.intro_ui_alpha     = 1.0f;
        ui.intro_cart_elapsed = 0.0f;
        ui.intro_focus_alpha  = 0.0f;
    } else {
        ui.intro_active       = false;
        ui.intro_ui_alpha     = 1.0f;
        ui.intro_cart_elapsed = 10.0f;
        ui.intro_focus_alpha  = 1.0f;
    }

    vgcLog("[XCI-APP-V2] Catalogo listo: %d XCI (%d microSD, %d USB, usb_conn=%d, mounted=%d, vis=%d).",
           catalog.count, catalog.sd_count, catalog.usb_count,
           ui.usb_connected ? 1 : 0, ui.selected_is_mounted ? 1 : 0, vis_n);

    bool          prev_touched    = false;
    int           touch_start_x   = 0;
    int           touch_start_y   = 0;
    int           touch_last_x    = 0;
    bool          touch_dragged   = false;
    float         touch_drag_acc  = 0.0f;
    bool          zl_used_with_x  = false;
    float         usb_poll_acc    = 0.0f;
    float         sd_stat_acc     = 0.0f;
    float         clock_acc       = 0.0f;
    float         overlay_timer   = 0.0f;
    if (fwd_status == VGC_FWD_INSTALLED_NOW) {
        ui.overlay_msg    = "Acceso directo instalado en Menu HOME";
        ui.overlay_is_err = false;
        overlay_timer     = 3.5f;
    }
    int           hold_dir        = 0;
    float         hold_timer      = 0.0f;
    float         hold_repeat     = 0.0f;
    SlotAnimPhase slot_phase      = SLOT_ANIM_IDLE;
    float         slot_anim_t     = 0.0f;
    bool          click_triggered = false;
    Thread        io_thread;
    bool          io_thread_active = false;
    AsyncIoJob    io_job;
    memset(&io_job, 0, sizeof(io_job));

    Thread              move_thread;
    bool                move_thread_active = false;
    VgcV2MoveJob        move_job;
    memset(&move_job, 0, sizeof(move_job));
    int                 move_game_idx = -1;
    TransferSystemLocks move_locks;
    memset(&move_locks, 0, sizeof(move_locks));
    char                post_move_toast[128];
    post_move_toast[0] = '\0';

    /* Estado de animacion suave (300 ms ease-in-out) y guardado diferido de preferencias */
    float theme_from       = ui.theme_blend;
    float theme_to         = ui.theme_blend;
    float theme_anim_t     = 1.0f;
    float theme_anim_dur   = 0.30f;
    bool  prefs_save_dirty = false;
    float prefs_save_delay = 0.0f;

    uint64_t last_tick       = armGetSystemTick();
    const double tick_freq   = (double)armGetSystemTickFreq();

    while (appletMainLoop()) {
        uint64_t now_tick = armGetSystemTick();
        float raw_dt = (float)((double)(now_tick - last_tick) / tick_freq);
        float dt = raw_dt;
        last_tick = now_tick;
        if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
        ui.time_sec += dt;
        app_elapsed += dt;

        /* Animacion de entrada de los cartuchos (izquierda -> derecha) y enfoque central */
        if (intro_phase != INTRO_DONE) {
            /* Drenar buffers de audio liberados (no bloqueante) */
        vgcV2AudioPoll();

        padUpdate(&pad);
            u64 intro_down = padGetButtonsDown(&pad);
            HidTouchScreenState intro_touch;
            bool intro_tapped = false;
            if (hidGetTouchScreenStates(&intro_touch, 1) > 0 && intro_touch.count > 0) {
                if (!prev_touched) intro_tapped = true;
                prev_touched = true;
            } else {
                prev_touched = false;
            }
            const u64 kSkipMask = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y |
                                  HidNpadButton_Plus | HidNpadButton_L | HidNpadButton_R |
                                  HidNpadButton_Left | HidNpadButton_Right;
            bool user_interrupt = (app_elapsed > 0.15f) && ((intro_down & kSkipMask) != 0 || intro_tapped);

            if (user_interrupt) {
                intro_phase           = INTRO_DONE;
                ui.intro_active       = false;
                ui.intro_ui_alpha     = 1.0f;
                ui.intro_cart_elapsed = 10.0f;
                ui.intro_focus_alpha  = 1.0f;
                presentFrame(&rc);
                continue;
            }

            if (intro_phase == INTRO_CARTS_STAGGER) {
                ui.intro_cart_elapsed += dt;
                if (ui.intro_cart_elapsed >= stagger_total) {
                    ui.intro_cart_elapsed = stagger_total + 1.0f;
                    intro_phase           = INTRO_FOCUS_REVEAL;
                    intro_t               = 0.0f;
                }
                presentFrame(&rc);
                continue;
            }

            if (intro_phase == INTRO_FOCUS_REVEAL) {
                intro_t += dt / 0.26f;
                if (intro_t >= 1.0f) {
                    ui.intro_focus_alpha = 1.0f;
                    ui.intro_active      = false;
                    intro_phase          = INTRO_DONE;
                } else {
                    ui.intro_focus_alpha = easeOutCubic(intro_t);
                }
                presentFrame(&rc);
                continue;
            }
        }

        /* Si la app estuvo suspendida en segundo plano (tras volver al Menu Home), resincronizar estado montado */
        if (raw_dt > 0.5f && slot_phase == SLOT_ANIM_IDLE) {
            vgcV2AudioStopJingle();
            VgcV2MountedState mst;
            if (vgcV2ReadMountedState(&mst)) {
                ui.mounted_title_id = mst.title_id;
                snprintf(ui.mounted_path, sizeof(ui.mounted_path), "%s", mst.xci_path);
            } else {
                ui.mounted_title_id = 0;
                ui.mounted_path[0]  = '\0';
            }
            syncMountedSelectionFlags(&catalog, &ui);
            if (raw_dt > 15.0f) {
                vgcV2NextendoTriggerRefresh(&nextendo, ui.time_sec + 1.5f);
            }
        }

        bool input_locked = (slot_phase != SLOT_ANIM_IDLE);

        if (overlay_timer > 0.0f) {
            overlay_timer -= dt;
            if (overlay_timer <= 0.0f) {
                overlay_timer = 0.0f;
                ui.overlay_msg = NULL;
                ui.overlay_is_err = false;
            }
        }

        bool is_scrolling = (ui.filtered_count > 0) && (fabsf((float)ui.selected_idx - ui.anim_pos) > 0.01f);

        /* Actualizar reloj del sistema cada ~0.5 s (solo cuando no se desplaza el carrusel) */
        clock_acc += dt;
        if (clock_acc >= 0.5f && !is_scrolling) {
            clock_acc = 0.0f;
            updateLocalClock(&ui);
        }

        /* Polling no bloqueante de hot-plug USB a <= 1 Hz sin interrumpir animaciones a 60 FPS */
        usb_poll_acc += dt;
        if (usb_poll_acc >= 1.0f && !input_locked && !is_scrolling &&
            theme_anim_t >= 1.0f && ui.arrow_flash_l <= 0.0f && ui.arrow_flash_r <= 0.0f) {
            usb_poll_acc = 0.0f;
            char prev_path[512];
            prev_path[0] = '\0';
            if (ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
                int ridx = ui.filtered_indices[ui.selected_idx];
                if (ridx >= 0 && ridx < catalog.count) {
                    snprintf(prev_path, sizeof(prev_path), "%s", catalog.games[ridx].path);
                }
            }
            int dummy_sel = 0;
            /* Actualizar catalogo y almacenamiento en silencio sin ventanas ni toasts propios de USB */
            if (vgcV2CatalogPollUsbHotplug(&catalog, &dummy_sel, NULL, NULL)) {
                vgcV2NextendoApplyToCatalog(&nextendo.table, &catalog);
                vgcV2BakeAllCartridges(&catalog);
                ui.usb_connected = vgcV2CanAccessUsb(&catalog);
                if (!ui.usb_connected && ui.filter_mode == VGC_V2_FILTER_USB) {
                    ui.filter_mode = VGC_V2_FILTER_ALL;
                }
                rebuildFilteredCatalog(&catalog, &ui, prev_path);
                syncMountedSelectionFlags(&catalog, &ui);
                vgcV2JinglesSyncCatalog(&jingles, &catalog, nextendo.wifi_connected, false);
                ui.overlay_msg    = NULL;
                ui.overlay_is_err = false;
                overlay_timer     = 0.0f;
            }
        }

        /* Actualizacion diferida y no intrusiva de espacio libre (cada 10 s en reposo) */
        sd_stat_acc += dt;
        if (sd_stat_acc >= 10.0f && !input_locked && !is_scrolling) {
            sd_stat_acc = 0.0f;
            vgcV2RefreshStorageStats(&catalog);
            ui.usb_connected = vgcV2CanAccessUsb(&catalog);
        }

        /* Sondeo asincrono no bloqueante de jugadores conectados a Nextendo */
        {
            bool allow_nx_poll = !input_locked && !is_scrolling &&
                                 !io_thread_active && !move_thread_active;
            if (vgcV2NextendoUpdate(&nextendo, ui.time_sec, dt, allow_nx_poll)) {
                vgcV2NextendoApplyToCatalog(&nextendo.table, &catalog);
            }
            if (nextendo.wifi_connected && catalog.count > 0) {
                vgcV2JinglesSyncCatalog(&jingles, &catalog, true, false);
            }
            vgcV2JinglesUpdate(&jingles, dt, nextendo.wifi_connected, &ui.jingle_hud);
        }

        /* Drenar buffers de audio liberados (no bloqueante) */
        vgcV2AudioPoll();

        padUpdate(&pad);
        u64 rawDown = padGetButtonsDown(&pad);
        u64 rawUp   = padGetButtonsUp(&pad);
        u64 kDown = input_locked ? 0 : rawDown;
        u64 kHeld = input_locked ? 0 : padGetButtons(&pad);
        u64 kUp   = input_locked ? 0 : rawUp;

        /* En alerta modal de error: permitir cerrar con A, B o toque en pantalla */
        if (slot_phase == SLOT_ANIM_ERROR_MODAL) {
            HidTouchScreenState err_touch;
            bool tapped = false;
            if (hidGetTouchScreenStates(&err_touch, 1) > 0 && err_touch.count > 0) {
                if (!prev_touched) tapped = true;
                prev_touched = true;
            } else {
                prev_touched = false;
            }
            if ((rawDown & (HidNpadButton_A | HidNpadButton_B)) || tapped) {
                ui.error_modal_active   = false;
                ui.error_modal_alpha    = 0.0f;
                ui.error_modal_title[0] = '\0';
                ui.error_modal_msg[0]   = '\0';
                slot_phase              = SLOT_ANIM_IDLE;
                slot_anim_t             = 0.0f;
            }
        }

        /* En ventana de detalles del juego: [A] Lanzar/Expulsar, [Y] Mover, [B]/[+]/[↓]/toque fuera Cerrar */
        bool details_trigger_primary = false;
        bool details_trigger_move    = false;
        if (slot_phase == SLOT_ANIM_DETAILS_MODAL) {
            bool tap_launch = false, tap_move = false, tap_close = false;
            HidTouchScreenState dt_touch;
            if (hidGetTouchScreenStates(&dt_touch, 1) > 0 && dt_touch.count > 0) {
                if (!prev_touched) {
                    int dummy_idx = -1;
                    VgcV2HitAction h = vgcV2HitTest(&renderer, &catalog, &ui,
                                                    (int)dt_touch.touches[0].x, (int)dt_touch.touches[0].y,
                                                    &dummy_idx);
                    if (h == VGC_V2_HIT_DETAILS_LAUNCH) tap_launch = true;
                    if (h == VGC_V2_HIT_DETAILS_MOVE)   tap_move   = true;
                    if (h == VGC_V2_HIT_DETAILS_CLOSE)  tap_close  = true;
                }
                prev_touched = true;
            } else {
                prev_touched = false;
            }
            if ((rawDown & (HidNpadButton_B | HidNpadButton_Plus | HidNpadButton_Down | HidNpadButton_StickLDown)) || tap_close) {
                slot_phase  = SLOT_ANIM_DETAILS_MODAL_OUT;
                slot_anim_t = 0.0f;
            } else if ((rawDown & HidNpadButton_A) || tap_launch) {
                ui.details_modal_active = false;
                ui.details_modal_alpha  = 0.0f;
                slot_phase              = SLOT_ANIM_IDLE;
                slot_anim_t             = 0.0f;
                details_trigger_primary = true;
            } else if ((rawDown & HidNpadButton_Y) || tap_move) {
                ui.details_modal_active = false;
                ui.details_modal_alpha  = 0.0f;
                slot_phase              = SLOT_ANIM_IDLE;
                slot_anim_t             = 0.0f;
                details_trigger_move    = true;
            }
        }

        /* En ventana de confirmacion de movimiento: [A] Confirmar / [B] Cancelar o toque */
        bool confirm_move_ok = false;
        if (slot_phase == SLOT_ANIM_MOVE_CONFIRM_MODAL) {
            bool tap_ok = false, tap_no = false;
            HidTouchScreenState cf_touch;
            if (hidGetTouchScreenStates(&cf_touch, 1) > 0 && cf_touch.count > 0) {
                if (!prev_touched) {
                    int dummy_idx = -1;
                    VgcV2HitAction h = vgcV2HitTest(&renderer, &catalog, &ui,
                                                    (int)cf_touch.touches[0].x, (int)cf_touch.touches[0].y,
                                                    &dummy_idx);
                    if (h == VGC_V2_HIT_CONFIRM_OK)     tap_ok = true;
                    if (h == VGC_V2_HIT_CONFIRM_CANCEL) tap_no = true;
                }
                prev_touched = true;
            } else {
                prev_touched = false;
            }
            if ((rawDown & HidNpadButton_B) || tap_no) {
                slot_phase  = SLOT_ANIM_MOVE_CONFIRM_OUT;
                slot_anim_t = 0.0f;
            } else if ((rawDown & HidNpadButton_A) || tap_ok) {
                confirm_move_ok = true;
            }
        }

        /* En ventana de transferencia activa: escuchar [B] Cancelar y toque sobre boton Cancelar */
        if (slot_phase == SLOT_ANIM_TRANSFER_MODAL) {
            bool cancel_tap = false;
            HidTouchScreenState tr_touch;
            if (hidGetTouchScreenStates(&tr_touch, 1) > 0 && tr_touch.count > 0) {
                if (!prev_touched) {
                    int dummy_idx = -1;
                    if (vgcV2HitTest(&renderer, &catalog, &ui,
                                     (int)tr_touch.touches[0].x, (int)tr_touch.touches[0].y,
                                     &dummy_idx) == VGC_V2_HIT_TRANSFER_CANCEL) {
                        cancel_tap = true;
                    }
                }
                prev_touched = true;
            } else {
                prev_touched = false;
            }
            if (((rawDown & HidNpadButton_B) || cancel_tap) && !ui.transfer_cancelling) {
                __atomic_store_n(&move_job.cancel_requested, 1, __ATOMIC_RELEASE);
                ui.transfer_cancelling = true;
                vgcLog("[XCI-APP-V2][MOVE] Usuario solicito cancelar transferencia con [B].");
            }
        }

        bool trigger_primary = details_trigger_primary;
        bool trigger_move    = details_trigger_move;
        bool trigger_rescan  = false;
        bool trigger_details = false;
        bool trigger_theme   = false;

        /* Boton (+) Detalles del juego (NINGUN boton cierra la app; se cierra desde el Menu HOME) */
        if (kDown & HidNpadButton_Plus) {
            trigger_details = true;
        }

        /* Boton (-) Alternar Tema Claro / Oscuro */
        if (kDown & HidNpadButton_Minus) {
            trigger_theme = true;
        }

        /* Boton (B) en pantalla principal: solo descarta aviso toast si existe; NUNCA cierra la app */
        if (kDown & HidNpadButton_B) {
            if (ui.overlay_msg != NULL) {
                ui.overlay_msg    = NULL;
                ui.overlay_is_err = false;
                overlay_timer     = 0.0f;
            }
        }

        /* Boton (Y) Mover */
        if (kDown & HidNpadButton_Y) {
            trigger_move = true;
        }

        /* Boton (A) Lanzar / Expulsar */
        if (kDown & HidNpadButton_A) {
            trigger_primary = true;
        }

        /* Boton (X) Actualizar catalogo / portadas */
        if (kDown & HidNpadButton_X) {
            if (kHeld & HidNpadButton_ZL) zl_used_with_x = true;
            trigger_rescan = true;
        }

        /* Cruceta Arriba / Stick Izquierdo Arriba: abrir panel moderno de detalles del juego */
        if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
            trigger_details = true;
        }

        /* Gatillos L / R: selector de filtro rapido (Todos | microSD | USB) */
        if (kDown & HidNpadButton_L) {
            VgcV2FilterMode prev_mode = (VgcV2FilterMode)(((int)ui.filter_mode + VGC_V2_FILTER_COUNT - 1) % VGC_V2_FILTER_COUNT);
            if (prev_mode == VGC_V2_FILTER_USB && !vgcV2CanAccessUsb(&catalog)) {
                prev_mode = VGC_V2_FILTER_SD;
            }
            applyFilterMode(&catalog, &ui, prev_mode, &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
        } else if (kDown & HidNpadButton_R) {
            VgcV2FilterMode next_mode = (VgcV2FilterMode)(((int)ui.filter_mode + 1) % VGC_V2_FILTER_COUNT);
            if (next_mode == VGC_V2_FILTER_USB && !vgcV2CanAccessUsb(&catalog)) {
                next_mode = VGC_V2_FILTER_ALL;
            }
            applyFilterMode(&catalog, &ui, next_mode, &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
        }

        /* Salto rapido ±5 con ZL / ZR (preservando el combo ZL + X para refrescar portadas) */
        if (kDown & HidNpadButton_ZL) {
            zl_used_with_x = false;
        }
        if ((kUp & HidNpadButton_ZL) && !zl_used_with_x && ui.filtered_count > 1) {
            int jump = (ui.filtered_count >= 5) ? 5 : 1;
            stepSelection(&catalog, &ui, ui.filtered_count, -jump);
            ui.overlay_msg = NULL;
            overlay_timer = 0.0f;
        }
        if ((kDown & HidNpadButton_ZR) && ui.filtered_count > 1) {
            int jump = (ui.filtered_count >= 5) ? 5 : 1;
            stepSelection(&catalog, &ui, ui.filtered_count, +jump);
            ui.overlay_msg = NULL;
            overlay_timer = 0.0f;
        }

        /* Navegacion Izquierda / Derecha (Cruceta, Stick Izquierdo y Stick Derecho) con aceleracion progresiva */
        bool left_down  = (kDown & (HidNpadButton_Left  | HidNpadButton_StickLLeft  | HidNpadButton_StickRLeft))  != 0;
        bool right_down = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_StickRRight)) != 0;
        bool left_held  = (kHeld & (HidNpadButton_Left  | HidNpadButton_StickLLeft  | HidNpadButton_StickRLeft))  != 0;
        bool right_held = (kHeld & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_StickRRight)) != 0;

        if (!input_locked && ui.filtered_count > 1) {
            if (left_down) {
                stepSelection(&catalog, &ui, ui.filtered_count, -1);
                hold_dir = -1;
                hold_timer = 0.0f;
                hold_repeat = 0.0f;
                ui.overlay_msg = NULL;
                overlay_timer = 0.0f;
            } else if (right_down) {
                stepSelection(&catalog, &ui, ui.filtered_count, +1);
                hold_dir = +1;
                hold_timer = 0.0f;
                hold_repeat = 0.0f;
                ui.overlay_msg = NULL;
                overlay_timer = 0.0f;
            } else if (left_held && !right_held) {
                if (hold_dir != -1) { hold_dir = -1; hold_timer = 0.0f; hold_repeat = 0.0f; }
                hold_timer += dt;
                if (hold_timer >= 0.24f) {
                    float step_iv = (hold_timer >= 0.85f) ? 0.068f : 0.120f;
                    hold_repeat += dt;
                    if (hold_repeat >= step_iv) {
                        hold_repeat -= step_iv;
                        stepSelection(&catalog, &ui, ui.filtered_count, -1);
                    }
                }
            } else if (right_held && !left_held) {
                if (hold_dir != +1) { hold_dir = +1; hold_timer = 0.0f; hold_repeat = 0.0f; }
                hold_timer += dt;
                if (hold_timer >= 0.24f) {
                    float step_iv = (hold_timer >= 0.85f) ? 0.068f : 0.120f;
                    hold_repeat += dt;
                    if (hold_repeat >= step_iv) {
                        hold_repeat -= step_iv;
                        stepSelection(&catalog, &ui, ui.filtered_count, +1);
                    }
                }
            } else {
                hold_dir = 0;
                hold_timer = 0.0f;
                hold_repeat = 0.0f;
            }
        }

        /* Soporte tactil moderno: gestos de deslizamiento horizontal en carrusel + toques precisos */
        HidTouchScreenState touch;
        if (!input_locked && hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0) {
            int tx = (int)touch.touches[0].x;
            int ty = (int)touch.touches[0].y;
            if (!prev_touched) {
                touch_start_x  = tx;
                touch_start_y  = ty;
                touch_last_x   = tx;
                touch_dragged  = false;
                touch_drag_acc = 0.0f;
            } else {
                int dx_total = tx - touch_start_x;
                int dy_total = ty - touch_start_y;
                if (!touch_dragged && touch_start_y >= 100 && touch_start_y <= 530 &&
                    abs(dx_total) >= 22 && abs(dx_total) > abs(dy_total)) {
                    touch_dragged = true;
                }
                if (touch_dragged && ui.filtered_count > 1) {
                    touch_drag_acc += (float)(tx - touch_last_x);
                    const float step_px = 96.0f;
                    while (touch_drag_acc <= -step_px) {
                        touch_drag_acc += step_px;
                        stepSelection(&catalog, &ui, ui.filtered_count, +1);
                        ui.overlay_msg = NULL;
                        overlay_timer = 0.0f;
                    }
                    while (touch_drag_acc >= step_px) {
                        touch_drag_acc -= step_px;
                        stepSelection(&catalog, &ui, ui.filtered_count, -1);
                        ui.overlay_msg = NULL;
                        overlay_timer = 0.0f;
                    }
                }
                touch_last_x = tx;
            }
            prev_touched = true;
        } else if (!input_locked) {
            if (prev_touched && !touch_dragged) {
                int hit_idx = -1;
                VgcV2HitAction act = vgcV2HitTest(&renderer, &catalog, &ui,
                                                  touch_start_x, touch_start_y, &hit_idx);
                switch (act) {
                    case VGC_V2_HIT_ARROW_LEFT:
                        stepSelection(&catalog, &ui, ui.filtered_count, -1);
                        ui.overlay_msg = NULL;
                        overlay_timer = 0.0f;
                        break;
                    case VGC_V2_HIT_ARROW_RIGHT:
                        stepSelection(&catalog, &ui, ui.filtered_count, +1);
                        ui.overlay_msg = NULL;
                        overlay_timer = 0.0f;
                        break;
                    case VGC_V2_HIT_SIDE_CART:
                        if (hit_idx >= 0 && hit_idx < ui.filtered_count) {
                            if (ui.selected_idx != hit_idx) {
                                ui.selected_idx = hit_idx;
                                vgcV2AudioPlayNavTick();
                                playSelectedGameJingle(&catalog, &ui);
                            }
                            ui.overlay_msg = NULL;
                            overlay_timer = 0.0f;
                        }
                        break;
                    case VGC_V2_HIT_CENTER_CART:
                    case VGC_V2_HIT_BTN_LAUNCH:
                        trigger_primary = true;
                        break;
                    case VGC_V2_HIT_BTN_MOVE:
                        trigger_move = true;
                        break;
                    case VGC_V2_HIT_BTN_RESCAN:
                        trigger_rescan = true;
                        break;
                    case VGC_V2_HIT_BTN_DETAILS:
                        trigger_details = true;
                        break;
                    case VGC_V2_HIT_BTN_THEME:
                        trigger_theme = true;
                        break;
                    case VGC_V2_HIT_FILTER_ALL:
                        applyFilterMode(&catalog, &ui, VGC_V2_FILTER_ALL, &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
                        break;
                    case VGC_V2_HIT_FILTER_SD:
                        applyFilterMode(&catalog, &ui, VGC_V2_FILTER_SD, &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
                        break;
                    case VGC_V2_HIT_FILTER_USB:
                        applyFilterMode(&catalog, &ui, VGC_V2_FILTER_USB, &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
                        break;
                    case VGC_V2_HIT_FILTER_PREV:
                        applyFilterMode(&catalog, &ui,
                                        (VgcV2FilterMode)(((int)ui.filter_mode + VGC_V2_FILTER_COUNT - 1) % VGC_V2_FILTER_COUNT),
                                        &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
                        break;
                    case VGC_V2_HIT_FILTER_NEXT:
                        applyFilterMode(&catalog, &ui,
                                        (VgcV2FilterMode)(((int)ui.filter_mode + 1) % VGC_V2_FILTER_COUNT),
                                        &hold_dir, &hold_timer, &hold_repeat, &overlay_timer);
                        break;
                    default:
                        break;
                }
            }
            prev_touched   = false;
            touch_dragged  = false;
            touch_drag_acc = 0.0f;
        }

        /* Accion [X] Actualizar (boton fisico X o toque en el Action Dock) */
        if (trigger_rescan && slot_phase == SLOT_ANIM_IDLE) {
            vgcV2AudioStopJingle();
            bool force_refresh = (kHeld & HidNpadButton_ZL) != 0;
            onProgressUpdate(force_refresh ? "Actualizando portadas..." : "Re-escaneando microSD y USB...", &rc);
            vgcV2CatalogRescan(&catalog, force_refresh, onProgressUpdate, &rc);
            vgcV2NextendoApplyToCatalog(&nextendo.table, &catalog);
            vgcV2NextendoTriggerRefresh(&nextendo, ui.time_sec);
            vgcV2JinglesSyncCatalog(&jingles, &catalog, nextendo.wifi_connected, true);
            vgcV2BakeAllCartridges(&catalog);
            ui.usb_connected = vgcV2CanAccessUsb(&catalog);
            if (!ui.usb_connected && ui.filter_mode == VGC_V2_FILTER_USB) {
                ui.filter_mode = VGC_V2_FILTER_ALL;
            }
            /* Restaurar ultima posicion guardada (con respaldo al cartucho montado o indice acotado) */
            if (user_prefs.has_last_selected && user_prefs.last_selected_path[0]) {
                rebuildFilteredCatalog(&catalog, &ui, user_prefs.last_selected_path);
                bool matched_saved = false;
                if (ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
                    int ridx = ui.filtered_indices[ui.selected_idx];
                    if (ridx >= 0 && ridx < catalog.count &&
                        strcasecmp(catalog.games[ridx].path, user_prefs.last_selected_path) == 0) {
                        matched_saved = true;
                    }
                }
                if (!matched_saved) {
                    if (ui.mounted_path[0]) {
                        rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path);
                    } else if (ui.filtered_count > 0 && user_prefs.last_selected_index > 0) {
                        int clamped = user_prefs.last_selected_index;
                        if (clamped >= ui.filtered_count) clamped = ui.filtered_count - 1;
                        ui.selected_idx = clamped;
                        ui.anim_pos     = (float)clamped;
                    }
                }
            } else if (user_prefs.has_last_selected && user_prefs.last_selected_index > 0) {
                rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path[0] ? ui.mounted_path : NULL);
                if (!ui.mounted_path[0] && ui.filtered_count > 0) {
                    int clamped = user_prefs.last_selected_index;
                    if (clamped >= ui.filtered_count) clamped = ui.filtered_count - 1;
                    ui.selected_idx = clamped;
                    ui.anim_pos     = (float)clamped;
                }
            } else {
                rebuildFilteredCatalog(&catalog, &ui, ui.mounted_path[0] ? ui.mounted_path : NULL);
            }
            ui.overlay_msg = NULL;
            overlay_timer = 0.0f;
        }

        if (trigger_theme && slot_phase == SLOT_ANIM_IDLE) {
            triggerThemeToggle(&ui, &theme_from, &theme_to, &theme_anim_t, &theme_anim_dur,
                               &prefs_save_dirty, &prefs_save_delay);
            user_prefs.theme = ui.theme_mode;
        }

        /* Registrar automaticamente cualquier cambio de seleccion para persistencia */
        if (slot_phase == SLOT_ANIM_IDLE && ui.filtered_count > 0) {
            recordSelectionForPersistence(&catalog, &ui, &user_prefs,
                                          &prefs_save_dirty, &prefs_save_delay);
        }

        /* Sincronizar estado de seleccion montada / boton dinamico (A) Lanzar <-> (A) Expulsar */
        if (slot_phase == SLOT_ANIM_IDLE) {
            syncMountedSelectionFlags(&catalog, &ui);
        }

        /* Abrir ventana flotante moderna de detalles del juego ([↑] o toque en chip (i)) */
        if (trigger_details && slot_phase == SLOT_ANIM_IDLE &&
            ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
            int real_idx = ui.filtered_indices[ui.selected_idx];
            if (real_idx >= 0 && real_idx < catalog.count) {
                vgcV2AudioStopJingle();
                ui.anim_pos               = (float)ui.selected_idx;
                ui.overlay_msg            = NULL;
                ui.overlay_is_err         = false;
                overlay_timer             = 0.0f;
                ui.details_modal_active   = true;
                ui.details_modal_alpha    = 0.0f;
                ui.details_modal_game_idx = real_idx;
                slot_phase                = SLOT_ANIM_DETAILS_MODAL;
                slot_anim_t               = 0.0f;
            }
        }

        /* Accion [Y] Mover: abrir primero ventana de confirmacion simplificada */
        if (trigger_move && slot_phase == SLOT_ANIM_IDLE &&
            ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
            int real_idx = ui.filtered_indices[ui.selected_idx];
            if (real_idx >= 0 && real_idx < catalog.count) {
                const VgcV2GameEntry *sel = &catalog.games[real_idx];
                vgcV2AudioStopJingle();
                ui.anim_pos               = (float)ui.selected_idx;
                ui.overlay_msg            = NULL;
                ui.overlay_is_err         = false;
                overlay_timer             = 0.0f;
                ui.confirm_modal_active   = true;
                ui.confirm_modal_alpha    = 0.0f;
                ui.confirm_modal_time     = 0.0f;
                ui.confirm_modal_game_idx = real_idx;
                ui.confirm_sd_to_usb      = !sel->is_usb;
                snprintf(ui.confirm_modal_title, sizeof(ui.confirm_modal_title), "%s", sel->title_name);
                slot_phase                = SLOT_ANIM_MOVE_CONFIRM_MODAL;
                slot_anim_t               = 0.0f;
            }
        }

        /* Tras confirmar [A] en la ventana de confirmacion: ejecutar validaciones previas e iniciar "Moviendo..." */
        if (confirm_move_ok && slot_phase == SLOT_ANIM_MOVE_CONFIRM_MODAL) {
            int real_idx = ui.confirm_modal_game_idx;
            ui.confirm_modal_active = false;
            ui.confirm_modal_alpha  = 0.0f;
            if (real_idx >= 0 && real_idx < catalog.count) {
                const VgcV2GameEntry *sel = &catalog.games[real_idx];
                VgcV2MovePlan plan;
                char err_title[128];
                char err_msg[256];
                if (!vgcV2PrepareMovePlan(&catalog, sel, ui.mounted_title_id, ui.mounted_path,
                                          &plan, err_title, sizeof(err_title), err_msg, sizeof(err_msg))) {
                    ui.usb_connected = vgcV2CanAccessUsb(&catalog);
                    showErrorModal(&ui, &slot_phase, &slot_anim_t, &overlay_timer, err_title, err_msg);
                } else {
                    if (!startMoveThread(&move_thread, &move_thread_active, &move_job, &plan)) {
                        showErrorModal(&ui, &slot_phase, &slot_anim_t, &overlay_timer,
                                       "Error al iniciar transferencia",
                                       "No se pudo crear el hilo de transferencia en segundo plano.");
                    } else {
                        beginTransferSystemLocks(&move_locks);
                        move_game_idx              = real_idx;
                        ui.transfer_modal_active   = true;
                        ui.transfer_modal_alpha    = 0.0f;
                        ui.transfer_modal_progress = 0.0f;
                        ui.transfer_modal_time     = 0.0f;
                        ui.transfer_modal_game_idx = real_idx;
                        ui.transfer_sd_to_usb      = plan.dst_is_usb;
                        ui.transfer_verifying      = false;
                        ui.transfer_cancelling     = false;
                        ui.transfer_bytes_copied   = 0;
                        ui.transfer_bytes_total    = plan.total_bytes;
                        snprintf(ui.transfer_modal_title, sizeof(ui.transfer_modal_title), "%s", sel->title_name);
                        slot_phase                 = SLOT_ANIM_TRANSFER_MODAL;
                        slot_anim_t                = 0.0f;
                    }
                }
            } else {
                slot_phase = SLOT_ANIM_IDLE;
            }
        }

        /* Accion principal [A]: Lanzar (insertar asincrono) o Expulsar (extraer asincrono) */
        if (trigger_primary && slot_phase == SLOT_ANIM_IDLE &&
            ui.filtered_count > 0 && ui.selected_idx >= 0 && ui.selected_idx < ui.filtered_count) {
            int real_idx = ui.filtered_indices[ui.selected_idx];
            if (real_idx >= 0 && real_idx < catalog.count) {
                const VgcV2GameEntry *sel = &catalog.games[real_idx];
                vgcV2AudioStopJingle();
                ui.anim_pos = (float)ui.selected_idx;

                if (ui.selected_is_mounted) {
                    /* Iniciar expulsion asincrona + animacion de extraccion */
                    ui.overlay_msg        = NULL;
                    ui.overlay_is_err     = false;
                    overlay_timer         = 0.0f;
                    ui.show_inserted_pill = false;
                    ui.footer_show_eject  = false;
                    ui.click_flash        = 0.75f;
                    ui.show_click_tag     = false;
                    slot_phase            = SLOT_ANIM_EJECTING;
                    slot_anim_t           = 0.0f;
                    startAsyncIoJob(&io_thread, &io_thread_active, &io_job, &catalog, sel, true);
                } else {
                    if (sel->is_usb && !vgcV2CanAccessUsb(&catalog)) {
                        showErrorModal(&ui, &slot_phase, &slot_anim_t, &overlay_timer,
                                       "Error al montar el juego",
                                       "Error al montar el juego. Verifica el archivo o el almacenamiento.");
                    } else {
                        /* 1. Abrir ventana flotante ilustrativa y montar en segundo plano con controles bloqueados */
                        ui.overlay_msg          = NULL;
                        ui.overlay_is_err       = false;
                        overlay_timer           = 0.0f;
                        ui.mount_modal_active   = true;
                        ui.mount_modal_alpha    = 0.0f;
                        ui.mount_modal_progress = 0.08f;
                        ui.mount_modal_time     = 0.0f;
                        ui.mount_modal_game_idx = real_idx;
                        snprintf(ui.mount_modal_title, sizeof(ui.mount_modal_title), "%s", sel->title_name);
                        slot_phase              = SLOT_ANIM_MOUNT_MODAL;
                        slot_anim_t             = 0.0f;
                        click_triggered         = false;
                        startAsyncIoJob(&io_thread, &io_thread_active, &io_job, &catalog, sel, false);
                    }
                }
            }
        }

        /* Maquina de estados: Modal de montaje -> Desvanecimiento -> Animacion de insercion 50% -> HOME */
        if (slot_phase == SLOT_ANIM_MOUNT_MODAL) {
            ui.mount_modal_time += dt;
            float fade_in = ui.mount_modal_time / 0.22f;
            ui.mount_modal_alpha = easeOutCubic(fade_in);
            /* Avance fluido asintotico hasta 92% mientras el hilo asincrono monta el XCI */
            float target_p = 0.10f + 0.82f * (1.0f - expf(-0.42f * ui.mount_modal_time));
            if (target_p > ui.mount_modal_progress) {
                ui.mount_modal_progress = target_p;
            }

            __sync_synchronize();
            if (io_job.done && ui.mount_modal_time >= 0.45f) {
                finishAsyncIoThread(&io_thread, &io_thread_active);
                if (io_job.success) {
                    VgcV2MountedState mst;
                    if (vgcV2ReadMountedState(&mst)) {
                        ui.mounted_title_id = mst.title_id;
                        snprintf(ui.mounted_path, sizeof(ui.mounted_path), "%s", mst.xci_path);
                    } else if (io_job.game) {
                        ui.mounted_title_id = (io_job.game->title_id != 0) ? io_job.game->title_id : io_job.game->package_id;
                        snprintf(ui.mounted_path, sizeof(ui.mounted_path), "%s", io_job.game->path);
                    }
                    ui.mount_modal_progress = 1.0f;
                    slot_phase              = SLOT_ANIM_MOUNT_MODAL_OUT;
                    slot_anim_t             = 0.0f;
                } else {
                    /* Error de montaje: cerrar ventana de carga y mostrar alerta modal clara */
                    ui.mount_modal_active   = false;
                    ui.mount_modal_alpha    = 0.0f;
                    showErrorModal(&ui, &slot_phase, &slot_anim_t, &overlay_timer,
                                   "Error al montar el juego",
                                   "Error al montar el juego. Verifica el archivo o el almacenamiento.");
                }
            }
        } else if (slot_phase == SLOT_ANIM_MOUNT_MODAL_OUT) {
            ui.mount_modal_time += dt;
            slot_anim_t += dt / 0.22f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.mount_modal_alpha = 1.0f - easeOutCubic(slot_anim_t);
            if (slot_anim_t >= 1.0f) {
                ui.mount_modal_active = false;
                ui.mount_modal_alpha  = 0.0f;
                /* Iniciar inmediatamente la animacion de insercion 50% en la ranura iluminada */
                slot_phase            = SLOT_ANIM_INSERTING;
                slot_anim_t           = 0.0f;
                click_triggered       = false;
            }
        } else if (slot_phase == SLOT_ANIM_INSERTING) {
            slot_anim_t += dt / 0.56f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;

            float open_t   = easeOutCubic(slot_anim_t / 0.25f);
            float spread_t = easeOutCubic(slot_anim_t / 0.35f);
            float ins_t    = easeInOutCubic((slot_anim_t - 0.14f) / 0.72f);

            ui.dock_open       = open_t;
            ui.neighbor_spread = spread_t;
            ui.dock_depth      = ins_t;

            if (!click_triggered && slot_anim_t >= 0.86f) {
                click_triggered        = true;
                ui.click_flash         = 1.0f;
                ui.show_click_tag      = true;
                ui.selected_is_mounted = true;
                ui.show_inserted_pill  = true;
                ui.footer_show_eject   = true;
            }

            if (slot_anim_t >= 1.0f) {
                ui.overlay_msg         = NULL;
                ui.overlay_is_err      = false;
                ui.selected_is_mounted = true;
                ui.show_inserted_pill  = true;
                ui.footer_show_eject   = true;
                slot_phase             = SLOT_ANIM_INSERT_HOLD;
                slot_anim_t            = 0.0f;
            }
        } else if (slot_phase == SLOT_ANIM_INSERT_HOLD) {
            slot_anim_t += dt;
            if (slot_anim_t >= 0.45f) {
                slot_phase        = SLOT_ANIM_IDLE;
                slot_anim_t       = 0.0f;
                ui.overlay_msg    = NULL;
                ui.overlay_is_err = false;
                overlay_timer     = 0.0f;
                if (prefs_save_dirty) {
                    prefs_save_dirty = false;
                    user_prefs.theme = ui.theme_mode;
                    vgcV2SaveUserPrefs(&user_prefs);
                }
                vgcV2ReturnToHomeOnly();
            }
        } else if (slot_phase == SLOT_ANIM_MOVE_CONFIRM_MODAL) {
            ui.confirm_modal_time += dt;
            float fade_in = ui.confirm_modal_time / 0.20f;
            ui.confirm_modal_alpha = easeOutCubic(fade_in);
        } else if (slot_phase == SLOT_ANIM_MOVE_CONFIRM_OUT) {
            ui.confirm_modal_time += dt;
            slot_anim_t += dt / 0.18f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.confirm_modal_alpha = 1.0f - easeOutCubic(slot_anim_t);
            if (slot_anim_t >= 1.0f) {
                ui.confirm_modal_active = false;
                ui.confirm_modal_alpha  = 0.0f;
                slot_phase              = SLOT_ANIM_IDLE;
                slot_anim_t             = 0.0f;
            }
        } else if (slot_phase == SLOT_ANIM_TRANSFER_MODAL) {
            ui.transfer_modal_time += dt;
            float fade_in = ui.transfer_modal_time / 0.22f;
            ui.transfer_modal_alpha = easeOutCubic(fade_in);

            uint64_t copied = __atomic_load_n(&move_job.bytes_copied, __ATOMIC_ACQUIRE);
            uint64_t total  = __atomic_load_n(&move_job.total_bytes,  __ATOMIC_ACQUIRE);
            ui.transfer_bytes_copied = copied;
            ui.transfer_bytes_total  = total;
            if (total > 0) {
                float p = (float)((double)copied / (double)total);
                if (p < 0.0f) p = 0.0f;
                if (p > 1.0f) p = 1.0f;
                ui.transfer_modal_progress = p;
            }
            ui.transfer_verifying = (__atomic_load_n(&move_job.verifying, __ATOMIC_ACQUIRE) != 0);

            if (__atomic_load_n(&move_job.done, __ATOMIC_ACQUIRE) != 0) {
                finishMoveThread(&move_thread, &move_thread_active);
                endTransferSystemLocks(&move_locks);

                int res_code = __atomic_load_n(&move_job.result_code, __ATOMIC_ACQUIRE);
                if (res_code == (int)VGC_V2_MOVE_OK) {
                    ui.transfer_modal_progress = 1.0f;
                    if (move_game_idx >= 0 && move_game_idx < catalog.count) {
                        vgcV2ApplyMovedGame(&catalog, move_game_idx, &move_job.plan);
                        vgcV2BakeCartridgeSprite(&catalog.games[move_game_idx]);
                    }
                    ui.usb_connected = vgcV2CanAccessUsb(&catalog);
                    rebuildFilteredCatalog(&catalog, &ui, move_job.plan.dst_path);
                    syncMountedSelectionFlags(&catalog, &ui);
                    snprintf(post_move_toast, sizeof(post_move_toast),
                             "Juego movido a %s", move_job.plan.dst_is_usb ? "USB" : "microSD");
                    slot_phase  = SLOT_ANIM_TRANSFER_MODAL_OUT;
                    slot_anim_t = 0.0f;
                } else if (res_code == (int)VGC_V2_MOVE_CANCELLED) {
                    vgcV2RefreshStorageStats(&catalog);
                    ui.usb_connected = vgcV2CanAccessUsb(&catalog);
                    snprintf(post_move_toast, sizeof(post_move_toast), "Transferencia cancelada");
                    slot_phase  = SLOT_ANIM_TRANSFER_MODAL_OUT;
                    slot_anim_t = 0.0f;
                } else {
                    vgcV2RefreshStorageStats(&catalog);
                    ui.usb_connected = vgcV2CanAccessUsb(&catalog);
                    ui.transfer_modal_active = false;
                    ui.transfer_modal_alpha  = 0.0f;
                    showErrorModal(&ui, &slot_phase, &slot_anim_t, &overlay_timer,
                                   move_job.error_title, move_job.error_msg);
                }
            }
        } else if (slot_phase == SLOT_ANIM_TRANSFER_MODAL_OUT) {
            ui.transfer_modal_time += dt;
            slot_anim_t += dt / 0.22f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.transfer_modal_alpha = 1.0f - easeOutCubic(slot_anim_t);
            if (slot_anim_t >= 1.0f) {
                ui.transfer_modal_active = false;
                ui.transfer_modal_alpha  = 0.0f;
                slot_phase               = SLOT_ANIM_IDLE;
                slot_anim_t              = 0.0f;
                if (post_move_toast[0]) {
                    ui.overlay_msg    = post_move_toast;
                    ui.overlay_is_err = false;
                    overlay_timer     = 2.6f;
                }
            }
        } else if (slot_phase == SLOT_ANIM_DETAILS_MODAL) {
            slot_anim_t += dt / 0.11f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.details_modal_alpha = easeOutCubic(slot_anim_t);
        } else if (slot_phase == SLOT_ANIM_DETAILS_MODAL_OUT) {
            slot_anim_t += dt / 0.10f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.details_modal_alpha = 1.0f - easeOutCubic(slot_anim_t);
            if (slot_anim_t >= 1.0f) {
                ui.details_modal_active = false;
                ui.details_modal_alpha  = 0.0f;
                slot_phase              = SLOT_ANIM_IDLE;
                slot_anim_t             = 0.0f;
            }
        } else if (slot_phase == SLOT_ANIM_ERROR_MODAL) {
            slot_anim_t += dt / 0.18f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            ui.error_modal_alpha = easeOutCubic(slot_anim_t);
        } else if (slot_phase == SLOT_ANIM_INSERT_REVERT) {
            slot_anim_t += dt / 0.36f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;
            float inv = 1.0f - easeOutCubic(slot_anim_t);
            ui.dock_depth      = inv;
            ui.dock_open       = inv;
            ui.neighbor_spread = inv;
            if (slot_anim_t >= 1.0f) {
                slot_phase = SLOT_ANIM_IDLE;
                syncMountedSelectionFlags(&catalog, &ui);
            }
        } else if (slot_phase == SLOT_ANIM_EJECTING) {
            slot_anim_t += dt / 0.50f;
            if (slot_anim_t > 1.0f) slot_anim_t = 1.0f;

            float rise_t   = easeOutCubic((slot_anim_t - 0.08f) / 0.68f);
            float close_t  = easeInOutCubic((slot_anim_t - 0.55f) / 0.45f);
            ui.dock_depth      = 1.0f - rise_t;
            ui.dock_open       = 1.0f - close_t;
            ui.neighbor_spread = 1.0f - close_t;

            __sync_synchronize();
            if (slot_anim_t >= 1.0f && io_job.done) {
                finishAsyncIoThread(&io_thread, &io_thread_active);
                ui.mounted_title_id    = 0;
                ui.mounted_path[0]     = '\0';
                ui.selected_is_mounted = false;
                ui.show_inserted_pill  = false;
                ui.footer_show_eject   = false;
                ui.dock_depth          = 0.0f;
                ui.dock_open           = 0.0f;
                ui.neighbor_spread     = 0.0f;
                ui.show_click_tag      = false;
                slot_phase             = SLOT_ANIM_IDLE;
            }
        } else {
            /* Modo reposo: transicion suave de la ranura segun si el cartucho central es el montado */
            float target_dock = (ui.selected_is_mounted && !is_scrolling) ? 1.0f : 0.0f;
            float k = 1.0f - expf(-14.0f * dt);
            ui.dock_open       += (target_dock - ui.dock_open) * k;
            ui.dock_depth      += (target_dock - ui.dock_depth) * k;
            ui.neighbor_spread += (target_dock - ui.neighbor_spread) * k;
            if (fabsf(ui.dock_open - target_dock) < 0.002f) {
                ui.dock_open       = target_dock;
                ui.dock_depth      = target_dock;
                ui.neighbor_spread = target_dock;
            }
        }

        /* Decaimiento suave del destello "¡CLICK!" */
        if (ui.click_flash > 0.0f) {
            ui.click_flash -= dt * 2.2f;
            if (ui.click_flash <= 0.0f) {
                ui.click_flash    = 0.0f;
                ui.show_click_tag = false;
            }
        }

        /* Animacion suave 60 FPS a lo largo del arco curvo */
        if (ui.filtered_count > 0 && slot_phase == SLOT_ANIM_IDLE) {
            float target = (float)ui.selected_idx;
            float diff = target - ui.anim_pos;
            if (ui.filtered_count >= 7) {
                float half = (float)ui.filtered_count * 0.5f;
                if (diff >  half) diff -= (float)ui.filtered_count;
                if (diff < -half) diff += (float)ui.filtered_count;
            }
            if (fabsf(diff) < 0.001f) {
                ui.anim_pos = target;
            } else {
                float alpha = 1.0f - expf(-15.5f * dt);
                ui.anim_pos += diff * alpha;
                if (ui.filtered_count >= 7) {
                    while (ui.anim_pos < 0.0f) ui.anim_pos += (float)ui.filtered_count;
                    while (ui.anim_pos >= (float)ui.filtered_count) ui.anim_pos -= (float)ui.filtered_count;
                }
            }
        }

        /* Deslizador animado 60 FPS de la barra superior de filtros (Todos | microSD | USB) */
        {
            float ftarget = (float)ui.filter_mode;
            float fdiff   = ftarget - ui.filter_anim_pos;
            if (fabsf(fdiff) < 0.002f) {
                ui.filter_anim_pos = ftarget;
            } else {
                ui.filter_anim_pos += fdiff * (1.0f - expf(-18.0f * dt));
            }
        }

        /* Decaimiento suave del destello de las flechas */
        if (ui.arrow_flash_l > 0.0f) {
            ui.arrow_flash_l -= dt * 5.0f;
            if (ui.arrow_flash_l < 0.0f) ui.arrow_flash_l = 0.0f;
        }
        if (ui.arrow_flash_r > 0.0f) {
            ui.arrow_flash_r -= dt * 5.0f;
            if (ui.arrow_flash_r < 0.0f) ui.arrow_flash_r = 0.0f;
        }

        /* Interpolacion fluida 60 FPS entre Tema Claro (0.0) y Tema Oscuro (1.0) */
        if (theme_anim_t < 1.0f) {
            theme_anim_t += dt / theme_anim_dur;
            if (theme_anim_t >= 1.0f) {
                theme_anim_t   = 1.0f;
                ui.theme_blend = theme_to;
            } else {
                float e = easeInOutCubic(theme_anim_t);
                ui.theme_blend = theme_from + (theme_to - theme_from) * e;
            }
        } else if (prefs_save_dirty && !is_scrolling && slot_phase == SLOT_ANIM_IDLE) {
            prefs_save_delay -= dt;
            if (prefs_save_delay <= 0.0f) {
                prefs_save_dirty = false;
                user_prefs.theme = ui.theme_mode;
                vgcV2SaveUserPrefs(&user_prefs);
            }
        }

        /* Presentacion sincronizada a VSync (60 FPS fluidos en NWindow) */
        presentFrame(&rc);

        /* Ceder cooperativamente si hay hilos I/O activos (respaldo si comparten nucleo) */
        if (io_thread_active || move_thread_active) {
            svcSleepThread(0);
        }
    }

    /* Asegurar guardado de preferencias (tema + ultima posicion) al cerrar la app */
    if (ui.filtered_count > 0) {
        recordSelectionForPersistence(&catalog, &ui, &user_prefs,
                                      &prefs_save_dirty, &prefs_save_delay);
    }
    if (prefs_save_dirty) {
        prefs_save_dirty = false;
        user_prefs.theme = ui.theme_mode;
        vgcV2SaveUserPrefs(&user_prefs);
    }

    if (move_thread_active) {
        __atomic_store_n(&move_job.cancel_requested, 1, __ATOMIC_RELEASE);
        finishMoveThread(&move_thread, &move_thread_active);
    }
    endTransferSystemLocks(&move_locks);
    finishAsyncIoThread(&io_thread, &io_thread_active);
    vgcV2JinglesShutdown(&jingles);
    vgcV2NextendoShutdown(&nextendo);
    vgcV2NetShutdown();
    vgcLog("[XCI-APP-V2] Cerrando StratosNX XCI Loader v2.");

    vgcV2AudioExit();
    vgcV2CatalogFree(&catalog);
    vgcV2RenderFree(&renderer);
    framebufferClose(&fb);
    if (R_SUCCEEDED(set_rc)) {
        setExit();
    }
    vgcHomeMarkerRelease();
    return 0;
}
