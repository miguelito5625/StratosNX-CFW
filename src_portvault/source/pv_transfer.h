#pragma once

#include "pv_types.h"

void pv_transfer_init(PvTransferState *state);
void pv_transfer_exit(PvTransferState *state);

/* Run all pre-transfer validations and produce a structured checklist report */
void pv_validate_transfer(const PvAppEntry *app,
                          const PvStoragePane *src_pane,
                          const PvStoragePane *dst_pane,
                          PvValidationReport *out_report);

/* Start an asynchronous transfer on a worker thread */
bool pv_transfer_start(PvTransferState *state,
                       const PvAppEntry *app,
                       PvSide src_side,
                       const PvStoragePane *src_pane,
                       const PvStoragePane *dst_pane,
                       PvTransferMode mode,
                       bool overwrite_existing);

/* Request safe cancellation (source remains intact) */
void pv_transfer_request_cancel(PvTransferState *state);

/* Poll whether worker thread finished and join it cleanly */
bool pv_transfer_is_running(PvTransferState *state);
void pv_transfer_join_if_done(PvTransferState *state);
