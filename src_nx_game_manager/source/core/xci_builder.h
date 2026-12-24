#ifndef NXGM_XCI_BUILDER_H
#define NXGM_XCI_BUILDER_H

#include "storage.h"
#include "titles.h"

#include <stdbool.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    XCI_JOB_IDLE      = 0,
    XCI_JOB_RUNNING   = 1,
    XCI_JOB_DONE      = 2,
    XCI_JOB_CANCELLED = 3,
    XCI_JOB_ERROR     = 4
} XciJobState;

typedef enum {
    XCI_STEP_PENDING = 0,
    XCI_STEP_ACTIVE  = 1,
    XCI_STEP_DONE    = 2,
    XCI_STEP_ERROR   = 3
} XciStepState;

typedef struct {
    XciJobState  state;
    XciStepState steps[4];
    StorageDest  dest;

    u64          application_id;
    char         game_name[256];
    u64          game_installed_bytes;

    char         dest_label[32];       /* "MicroSD" or "USB" */
    char         output_path[512];     /* Actual devoptab output path */
    char         display_path[512];    /* User-friendly path: "sdmc:/games/foo.xci" or "usb:/games/foo.xci" */

    bool         is_split;
    u32          split_part_count;
    u32          tickets_included;

    u64          bytes_dumped;
    u64          total_bytes;
    double       progress_percent;
    double       speed_mbps;
    u32          eta_seconds;
    u32          elapsed_seconds;

    char         current_nca_id[48];
    u32          current_file_idx;
    u32          total_file_count;

    bool         hash_verified_ok;
    bool         cancel_requested;
    char         error_msg[256];
} XciJobSnapshot;

typedef struct {
    Mutex          lock;
    Thread         thread;
    bool           thread_active;
    bool           inited;
    XciJobSnapshot snap;
} XciBuilderJob;

/* Initializes the XCI builder job container. */
void xci_builder_init(XciBuilderJob *job);

/* Joins any running worker thread and releases resources. */
void xci_builder_exit(XciBuilderJob *job);

/* Starts converting the specified installed game to XCI on a background thread. */
bool xci_builder_start(XciBuilderJob *job, const InstalledGame *game, StorageDest dest);

/* Requests safe cancellation of the active conversion (deletes partial .xci files). */
void xci_builder_request_cancel(XciBuilderJob *job);

/* Copies a thread-safe snapshot of current conversion progress & status. */
void xci_builder_get_snapshot(XciBuilderJob *job, XciJobSnapshot *out);

/* Joins the background thread once the job has finished/cancelled/errored. */
void xci_builder_join_if_finished(XciBuilderJob *job);

#ifdef __cplusplus
}
#endif

#endif /* NXGM_XCI_BUILDER_H */
