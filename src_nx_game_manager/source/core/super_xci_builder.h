#ifndef NXXC_SUPER_XCI_BUILDER_H
#define NXXC_SUPER_XCI_BUILDER_H

#include "pkg_analyzer.h"
#include "storage.h"
#include "xci_builder.h"

#include <stdbool.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char game_name[256];
    char output_path[512];
    char display_path[512];
    u64  size_bytes;
    bool is_split;
    u32  split_part_count;
    bool hash_verified_ok;
} SuperXciOutputItem;

typedef struct {
    XciJobState  state;
    XciStepState steps[4];
    StorageDest  dest;

    u32          batch_index;        /* 1-based index of game currently being built */
    u32          batch_total;        /* Total valid Super XCI games in this batch */
    u32          skipped_no_base;    /* Number of blocked groups omitted due to missing Base */

    u64          application_id;
    char         game_name[256];
    char         dest_label[32];     /* "MicroSD" or "USB" */
    char         output_path[512];
    char         display_path[512];

    bool         is_split;
    u32          split_part_count;
    bool         is_decompressing_ncz;

    u64          bytes_dumped;       /* Bytes written for current game */
    u64          total_bytes;        /* Total XCI bytes for current game */
    u64          batch_bytes_done;   /* Cumulative bytes written across all games */
    u64          batch_bytes_total;  /* Total bytes across all valid games in batch */

    double       progress_percent;   /* Progress of current game (0..100) */
    double       speed_mbps;
    u32          eta_seconds;
    u32          elapsed_seconds;

    char         current_nca_id[64];
    u32          current_file_idx;
    u32          total_file_count;

    bool         cancel_requested;
    char         error_msg[256];

    SuperXciOutputItem outputs[PKG_MAX_GROUPS];
    u32                output_count;

    u32                deletable_source_count;
    u64                deletable_source_bytes;
} SuperXciJobSnapshot;

typedef struct {
    Mutex               lock;
    Thread              thread;
    bool                thread_active;
    bool                inited;
    SuperXciAnalysis    analysis_copy;
    SuperXciJobSnapshot snap;
} SuperXciBuilderJob;

void super_xci_builder_init(SuperXciBuilderJob *job);
void super_xci_builder_exit(SuperXciBuilderJob *job);

bool super_xci_builder_start(SuperXciBuilderJob *job,
                             const SuperXciAnalysis *analysis,
                             StorageDest dest);

void super_xci_builder_request_cancel(SuperXciBuilderJob *job);
void super_xci_builder_get_snapshot(SuperXciBuilderJob *job, SuperXciJobSnapshot *out);
void super_xci_builder_join_if_finished(SuperXciBuilderJob *job);

/* Deletes all source files belonging to successfully converted Super XCI groups (never touching
 * blocked no-Base groups or any newly created output .xci/.xcN file). */
bool super_xci_builder_delete_converted_sources(SuperXciBuilderJob *job,
                                                u32 *out_deleted_count,
                                                u32 *out_failed_count,
                                                u64 *out_freed_bytes);

#ifdef __cplusplus
}
#endif

#endif /* NXXC_SUPER_XCI_BUILDER_H */
