/*
 * StratosBTPrep v2.0 - Core Preparation, Sync & BCM4356 Firmware Extractor
 * License: GNU GPLv2
 */
#ifndef _STRATOS_BT_PREP_CORE_H_
#define _STRATOS_BT_PREP_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#define BT_PREP_MAX_CONTROLLERS 32
#define BT_PREP_LOG_MAX_LINES   64
#define BT_PREP_LOG_LINE_LEN    112

typedef enum _BtStepStatus {
    BT_STEP_PENDING = 0,
    BT_STEP_RUNNING,
    BT_STEP_OK,
    BT_STEP_WARN,
    BT_STEP_ERROR,
} BtStepStatus;

typedef enum _BtCtrlKind {
    BT_KIND_OTHER = 0,
    BT_KIND_JOYCON_L,
    BT_KIND_JOYCON_R,
    BT_KIND_PRO,
    BT_KIND_NINTENDO_OTHER,
} BtCtrlKind;

typedef struct _BtCtrlInfo {
    uint8_t    addr[6];
    uint16_t   vid;
    uint16_t   pid;
    bool       has_key;
    BtCtrlKind kind;
    char       name[48];
    char       kind_label[24];
} BtCtrlInfo;

typedef struct _BtPrepResult {
    /* Overall outcome */
    bool         has_run;
    uint32_t     run_count;
    bool         all_ok;       /* All 4 steps OK */
    bool         ready_basic;  /* INI + BD_ADDR + DB + host_info OK (usable even if HCD is WARN) */
    bool         has_error;    /* Any critical step failed */

    /* Step 1: system_settings.ini */
    BtStepStatus ini_status;
    bool         ini_reboot_needed;
    char         ini_msg[160];

    /* Step 2: Console BD_ADDR & host_info.bin */
    BtStepStatus bd_status;
    uint8_t      bd_addr[6];
    uint8_t      hw_type;
    char         hw_label[32];
    bool         host_info_saved;
    char         bd_msg[160];

    /* Step 3: Paired Bluetooth DB */
    BtStepStatus db_status;
    uint32_t     total_entries;
    uint32_t     switch_count;
    uint32_t     valid_key_count;
    BtCtrlInfo   controllers[BT_PREP_MAX_CONTROLLERS];
    char         db_msg[160];

    /* Step 4: BCM4356 PatchRAM (.hcd) */
    BtStepStatus hcd_status;
    uint32_t     hcd_size;
    uint32_t     hcd_crc32;
    uint32_t     hcd_cmds;
    char         hcd_msg[192];
    char         hcd_diag[192];

    /* Modal / minimalist summary text */
    char         summary_title[96];
    char         summary_body[320];
    char         summary_hint[220];
    char         error_brief[192];

    /* In-memory mirror of diagnostic log lines for the [Y] technical panel */
    uint32_t     log_count;
    char         log_lines[BT_PREP_LOG_MAX_LINES][BT_PREP_LOG_LINE_LEN];
} BtPrepResult;

typedef struct _BtPrepWorker {
    Mutex        lock;
    Thread       thread;
    bool         thread_active;
    bool         running;
    bool         just_finished;
    bool         force_hcd;
    bool         silent_initial; /* True on startup check: no modal popup */
    int          current_step;   /* 1..4 */
    char         stage_text[128];
    BtPrepResult result;
} BtPrepWorker;

/* Initialize/cleanup worker state. */
void bt_prep_worker_init(BtPrepWorker *w);
void bt_prep_worker_exit(BtPrepWorker *w);

/* Launch asynchronous preparation (returns false if already running). */
bool bt_prep_start(BtPrepWorker *w, bool force_hcd, bool silent_initial);

/* Join thread if completed and snapshot latest state safely. */
void bt_prep_poll(BtPrepWorker *w, bool *out_running, int *out_step,
                  char *out_stage, size_t stage_sz,
                  bool *out_just_finished, bool *out_was_silent,
                  BtPrepResult *out_snap);

#endif /* _STRATOS_BT_PREP_CORE_H_ */
