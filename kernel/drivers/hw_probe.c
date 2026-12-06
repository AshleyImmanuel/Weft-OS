#include "zefite/hw/hw_probe.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/vinput.h"
#include "zefite/video/framebuffer.h"
#include "zefite/net/netdev.h"
#include "zefite/lib/kstring.h"

typedef struct hw_probe_ctx {
    hw_matrix_t *matrix;
    hw_display_input_report_t *di_report;
    hw_storage_guard_t *storage_guard;
    hw_diag_log_t *diag;
    uint64_t timestamp_ms;
    hw_probe_summary_t *summary;
} hw_probe_ctx_t;

static bool probe_device_cb(device_t *dev, void *arg) {
    hw_probe_ctx_t *ctx = (hw_probe_ctx_t *)arg;
    if (!dev || !ctx) {
        return true;
    }

    ctx->summary->devices_scanned++;
    if (dev->status == DEV_STATUS_ERROR) {
        ctx->summary->error_devices_detected++;
    }

    switch (dev->dev_class) {
        case DEV_CLASS_DISPLAY: {
            if (ctx->di_report && ctx->di_report->display_count < HW_DISP_MAX_PROBED &&
                dev->ops == fb_get_ops()) {
                const fb_device_t *fb =
                    (const fb_device_t *)(dev->driver_data ? dev->driver_data : dev);
                hw_disp_probe_result_t *res =
                    &ctx->di_report->displays[ctx->di_report->display_count++];
                int rc = hw_display_probe_device(fb, ctx->matrix, ctx->diag,
                                                 ctx->timestamp_ms, res);
                ctx->summary->displays_probed++;
                if (rc == EOK) {
                    ctx->di_report->passed_count++;
                } else {
                    ctx->di_report->failed_count++;
                    if (rc == -ENOTSUP) {
                        ctx->summary->unsupported_detected++;
                    }
                }
            }
            break;
        }
        case DEV_CLASS_INPUT: {
            if (ctx->di_report && ctx->di_report->input_count < HW_INPUT_MAX_PROBED) {
                hw_input_probe_result_t *res =
                    &ctx->di_report->inputs[ctx->di_report->input_count++];
                int rc = hw_input_probe_generic(dev, ctx->matrix, ctx->diag,
                                                ctx->timestamp_ms, res);
                ctx->summary->inputs_probed++;
                if (rc == EOK) {
                    ctx->di_report->passed_count++;
                } else {
                    ctx->di_report->failed_count++;
                    if (rc == -ENOTSUP) {
                        ctx->summary->unsupported_detected++;
                    }
                }
            }
            break;
        }
        case DEV_CLASS_BLOCK: {
            if (dev->parent_id == DEVICE_ID_INVALID && ctx->storage_guard) {
                hw_storage_id_t st_id;
                (void)hw_storage_identify_ro(ctx->storage_guard, dev,
                                             HW_STORAGE_ROLE_UNKNOWN,
                                             ctx->timestamp_ms, &st_id);
                ctx->summary->storage_probed++;
            }
            break;
        }
        case DEV_CLASS_NET: {
            ctx->summary->net_probed++;
            if (ctx->diag) {
                char msg[HW_DIAG_MSG_MAX];
                ksnprintf(msg, sizeof(msg), "Probed net interface status=%u",
                          (unsigned int)dev->status);
                hw_diag_log_record(ctx->diag, HW_DIAG_LEVEL_INFO, "net_probe",
                                   dev->name, EOK, msg, ctx->timestamp_ms);
            }
            break;
        }
        default: {
            ctx->summary->unsupported_detected++;
            if (ctx->diag) {
                hw_diag_log_record(ctx->diag, HW_DIAG_LEVEL_WARN, "hw_probe",
                                   dev->name, -ENOTSUP,
                                   "Unclassified or unsupported device class",
                                   ctx->timestamp_ms);
            }
            break;
        }
    }
    return true;
}

int hw_probe_run_all(hw_matrix_t *matrix,
                     hw_display_input_report_t *di_report,
                     hw_storage_guard_t *storage_guard,
                     hw_diag_log_t *diag,
                     uint64_t timestamp_ms,
                     hw_probe_summary_t *out_summary) {
    if (!out_summary) {
        return -EINVAL;
    }

    kmemset(out_summary, 0, sizeof(*out_summary));
    if (di_report) {
        kmemset(di_report, 0, sizeof(*di_report));
    }

    hw_probe_ctx_t ctx = {
        .matrix = matrix,
        .di_report = di_report,
        .storage_guard = storage_guard,
        .diag = diag,
        .timestamp_ms = timestamp_ms,
        .summary = out_summary
    };

    return device_iterate(probe_device_cb, &ctx);
}
