#ifndef ZEFITE_HW_PROBE_H
#define ZEFITE_HW_PROBE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_display_input.h"
#include "zefite/hw/hw_storage_guard.h"
#include "zefite/hw/hw_diag_log.h"

typedef struct hw_probe_summary {
    size_t devices_scanned;
    size_t displays_probed;
    size_t inputs_probed;
    size_t storage_probed;
    size_t net_probed;
    size_t unsupported_detected;
    size_t error_devices_detected;
} hw_probe_summary_t;

/*
 * Run non-destructive hardware discovery across all registered devices in
 * devmgr/device table. Updates hardware matrix, display/input report,
 * read-only storage guard inventory, and redacted diagnostic log.
 */
int hw_probe_run_all(hw_matrix_t *matrix,
                     hw_display_input_report_t *di_report,
                     hw_storage_guard_t *storage_guard,
                     hw_diag_log_t *diag,
                     uint64_t timestamp_ms,
                     hw_probe_summary_t *out_summary);

#endif /* ZEFITE_HW_PROBE_H */
