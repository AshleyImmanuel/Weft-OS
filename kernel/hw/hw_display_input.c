#include "zefite/hw/hw_display_input.h"
#include "zefite/lib/kstring.h"

static bool display_bpp_valid(uint8_t bpp) {
    return (bpp == 24 || bpp == 32);
}

int hw_display_probe_device(const fb_device_t *fb,
                            hw_matrix_t *matrix,
                            hw_diag_log_t *diag,
                            uint64_t timestamp_ms,
                            hw_disp_probe_result_t *out_res) {
    if (!fb || !out_res) {
        return -EINVAL;
    }

    kmemset(out_res, 0, sizeof(*out_res));
    kstrlcpy(out_res->device_name, fb->base.name[0] ? fb->base.name : FB_DEVICE_NAME,
             sizeof(out_res->device_name));
    out_res->dev_id = fb->base.dev_id;
    out_res->width = fb->frontbuffer.width;
    out_res->height = fb->frontbuffer.height;
    out_res->pitch = fb->frontbuffer.pitch;
    out_res->bpp = fb->frontbuffer.bpp;
    out_res->format = fb->frontbuffer.format;
    out_res->double_buffered = fb->double_buffered;
    out_res->has_mmio = (fb->frontbuffer.pixels != NULL);

    uint32_t min_pitch = 0;
    if (out_res->width > 0 && display_bpp_valid(out_res->bpp)) {
        min_pitch = out_res->width * (uint32_t)(out_res->bpp / 8U);
    }

    if (fb->base.status == DEV_STATUS_ERROR) {
        out_res->passed = false;
        out_res->error_code = -EIO;
        out_res->support_state = HW_SUPPORT_UNSUPPORTED;
        kstrlcpy(out_res->note, "Display device reported hardware error", sizeof(out_res->note));
    } else if (out_res->width == 0 || out_res->height == 0 ||
               !display_bpp_valid(out_res->bpp) ||
               out_res->pitch < min_pitch ||
               !out_res->has_mmio) {
        out_res->passed = false;
        out_res->error_code = -ENOTSUP;
        out_res->support_state = HW_SUPPORT_UNSUPPORTED;
        ksnprintf(out_res->note, sizeof(out_res->note),
                  "Unsupported framebuffer geometry %ux%u bpp=%u pitch=%u",
                  (unsigned int)out_res->width,
                  (unsigned int)out_res->height,
                  (unsigned int)out_res->bpp,
                  (unsigned int)out_res->pitch);
    } else if (!out_res->double_buffered) {
        out_res->passed = true;
        out_res->error_code = EOK;
        out_res->support_state = HW_SUPPORT_PARTIAL;
        kstrlcpy(out_res->note, "Single-buffered display active (no backbuffer)", sizeof(out_res->note));
    } else {
        out_res->passed = true;
        out_res->error_code = EOK;
        out_res->support_state = HW_SUPPORT_TESTED;
        ksnprintf(out_res->note, sizeof(out_res->note),
                  "Double-buffered display OK (%ux%u, %u bpp)",
                  (unsigned int)out_res->width,
                  (unsigned int)out_res->height,
                  (unsigned int)out_res->bpp);
    }

    if (matrix) {
        hw_matrix_update_state(matrix, "qemu-fb0", out_res->support_state,
                               out_res->error_code, out_res->note, NULL, timestamp_ms);
    }
    if (diag) {
        hw_diag_log_record(diag,
                           out_res->passed ? HW_DIAG_LEVEL_INFO : HW_DIAG_LEVEL_ERROR,
                           "display",
                           out_res->device_name,
                           out_res->error_code,
                           out_res->note,
                           timestamp_ms);
    }

    return out_res->error_code;
}

int hw_display_run_diag(fb_device_t *fb,
                        hw_diag_log_t *diag,
                        uint64_t timestamp_ms,
                        hw_disp_probe_result_t *out_res) {
    if (!fb || !out_res) {
        return -EINVAL;
    }

    int probe_rc = hw_display_probe_device(fb, NULL, NULL, timestamp_ms, out_res);
    if (probe_rc != EOK) {
        if (diag) {
            hw_diag_log_record(diag, HW_DIAG_LEVEL_ERROR, "display_diag",
                               out_res->device_name, probe_rc, out_res->note, timestamp_ms);
        }
        return probe_rc;
    }

    rect_t test_rect = {0, 0, (out_res->width >= 16) ? 16U : out_res->width,
                        (out_res->height >= 16) ? 16U : out_res->height};
    int present_rc = fb_present_rect(fb, &test_rect);
    if (present_rc != EOK) {
        out_res->passed = false;
        out_res->error_code = present_rc;
        out_res->support_state = HW_SUPPORT_PARTIAL;
        kstrlcpy(out_res->note, "Display present_rect diagnostic failed", sizeof(out_res->note));
    } else {
        out_res->passed = true;
        out_res->error_code = EOK;
        ksnprintf(out_res->note, sizeof(out_res->note),
                  "Display diag PASS (%ux%u frames=%llu)",
                  (unsigned int)out_res->width,
                  (unsigned int)out_res->height,
                  (unsigned long long)fb->stats.frames_presented);
    }

    if (diag) {
        hw_diag_log_record(diag,
                           out_res->passed ? HW_DIAG_LEVEL_INFO : HW_DIAG_LEVEL_ERROR,
                           "display_diag",
                           out_res->device_name,
                           out_res->error_code,
                           out_res->note,
                           timestamp_ms);
    }
    return out_res->error_code;
}

static const char *input_target_id_for_type(vinput_type_t type) {
    switch (type) {
        case VINPUT_TYPE_KEYBOARD: return "qemu-vinput-kbd";
        case VINPUT_TYPE_MOUSE:    return "qemu-vinput-mouse";
        default:                   return NULL;
    }
}

int hw_input_probe_device(const vinput_device_t *vdev,
                          hw_matrix_t *matrix,
                          hw_diag_log_t *diag,
                          uint64_t timestamp_ms,
                          hw_input_probe_result_t *out_res) {
    if (!vdev || !out_res) {
        return -EINVAL;
    }

    kmemset(out_res, 0, sizeof(*out_res));
    kstrlcpy(out_res->device_name, vdev->base.name, sizeof(out_res->device_name));
    out_res->dev_id = vdev->base.dev_id;
    out_res->input_type = vdev->input_type;
    out_res->connected = vdev->is_connected;
    out_res->overflow_seen = vdev->queue.overflow_flag;
    out_res->events_injected = vdev->events_injected;
    out_res->events_read = vdev->events_read;
    out_res->dropped_count = vdev->queue.dropped_count;

    if (vdev->input_type != VINPUT_TYPE_KEYBOARD &&
        vdev->input_type != VINPUT_TYPE_MOUSE &&
        vdev->input_type != VINPUT_TYPE_TABLET) {
        out_res->passed = false;
        out_res->error_code = -ENOTSUP;
        out_res->support_state = HW_SUPPORT_UNSUPPORTED;
        kstrlcpy(out_res->note, "Unsupported input device type", sizeof(out_res->note));
    } else if (vdev->base.status == DEV_STATUS_ERROR ||
               vdev->fault_mode == VINPUT_FAULT_IO_ERROR ||
               vdev->fault_mode == VINPUT_FAULT_CORRUPT) {
        out_res->passed = false;
        out_res->error_code = -EIO;
        out_res->support_state = HW_SUPPORT_PARTIAL;
        kstrlcpy(out_res->note, "Input device in error/fault state", sizeof(out_res->note));
    } else if (!vdev->is_connected || vdev->base.status == DEV_STATUS_OFFLINE) {
        out_res->passed = false;
        out_res->error_code = -ENODEV;
        out_res->support_state = HW_SUPPORT_PARTIAL;
        kstrlcpy(out_res->note, "Input device disconnected/offline", sizeof(out_res->note));
    } else if (vdev->queue.overflow_flag || vdev->queue.dropped_count > 0) {
        out_res->passed = true;
        out_res->error_code = EOK;
        out_res->support_state = HW_SUPPORT_PARTIAL;
        ksnprintf(out_res->note, sizeof(out_res->note),
                  "Input online with queue drops=%u",
                  (unsigned int)vdev->queue.dropped_count);
    } else {
        out_res->passed = true;
        out_res->error_code = EOK;
        out_res->support_state = HW_SUPPORT_TESTED;
        kstrlcpy(out_res->note, "Input device online and healthy", sizeof(out_res->note));
    }

    const char *target_id = input_target_id_for_type(vdev->input_type);
    if (matrix && target_id) {
        hw_matrix_update_state(matrix, target_id, out_res->support_state,
                               out_res->error_code, out_res->note, NULL, timestamp_ms);
    }
    if (diag) {
        hw_diag_log_record(diag,
                           out_res->passed ? HW_DIAG_LEVEL_INFO : HW_DIAG_LEVEL_WARN,
                           "input",
                           out_res->device_name,
                           out_res->error_code,
                           out_res->note,
                           timestamp_ms);
    }
    return out_res->error_code;
}

int hw_input_probe_generic(const device_t *dev,
                           hw_matrix_t *matrix,
                           hw_diag_log_t *diag,
                           uint64_t timestamp_ms,
                           hw_input_probe_result_t *out_res) {
    if (!dev || !out_res) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_INPUT) {
        return -EINVAL;
    }
    if (dev->ops == vinput_get_ops()) {
        const vinput_device_t *vdev =
            (const vinput_device_t *)(dev->driver_data ? dev->driver_data : dev);
        return hw_input_probe_device(vdev, matrix, diag, timestamp_ms, out_res);
    }

    kmemset(out_res, 0, sizeof(*out_res));
    kstrlcpy(out_res->device_name, dev->name, sizeof(out_res->device_name));
    out_res->dev_id = dev->dev_id;
    out_res->connected = (dev->status == DEV_STATUS_ONLINE);
    out_res->passed = false;
    out_res->error_code = -ENOTSUP;
    out_res->support_state = HW_SUPPORT_UNSUPPORTED;
    kstrlcpy(out_res->note, "Non-vinput input controller unsupported", sizeof(out_res->note));

    if (diag) {
        hw_diag_log_record(diag, HW_DIAG_LEVEL_WARN, "input",
                           out_res->device_name, -ENOTSUP, out_res->note, timestamp_ms);
    }
    return -ENOTSUP;
}

int hw_input_run_diag(vinput_device_t *vdev,
                      hw_diag_log_t *diag,
                      uint64_t timestamp_ms,
                      hw_input_probe_result_t *out_res) {
    if (!vdev || !out_res) {
        return -EINVAL;
    }
    int probe_rc = hw_input_probe_device(vdev, NULL, NULL, timestamp_ms, out_res);
    if (probe_rc != EOK) {
        if (diag) {
            hw_diag_log_record(diag, HW_DIAG_LEVEL_ERROR, "input_diag",
                               out_res->device_name, probe_rc, out_res->note, timestamp_ms);
        }
        return probe_rc;
    }

    /* Non-intrusive queue health check: verify PS/2 decoder & queue state */
    input_event_t decoded;
    bool ext = false;
    int dec_rc = ps2_decode_scancode(0x1E, &ext, &decoded); /* 'A' press test vector */
    if (dec_rc != EOK || decoded.code != KEY_A || decoded.value != KEY_STATE_PRESS) {
        out_res->passed = false;
        out_res->error_code = -EFAULT;
        kstrlcpy(out_res->note, "PS/2 scancode decoder self-test failed", sizeof(out_res->note));
    } else {
        out_res->passed = true;
        out_res->error_code = EOK;
        ksnprintf(out_res->note, sizeof(out_res->note),
                  "Input diag PASS (injected=%llu read=%llu)",
                  (unsigned long long)vdev->events_injected,
                  (unsigned long long)vdev->events_read);
    }

    if (diag) {
        hw_diag_log_record(diag,
                           out_res->passed ? HW_DIAG_LEVEL_INFO : HW_DIAG_LEVEL_ERROR,
                           "input_diag",
                           out_res->device_name,
                           out_res->error_code,
                           out_res->note,
                           timestamp_ms);
    }
    return out_res->error_code;
}

int hw_display_input_format_report(const hw_display_input_report_t *report,
                                   char *buf,
                                   size_t max_len) {
    if (!report || !buf || max_len == 0) {
        return -EINVAL;
    }
    ksnprintf(buf, max_len,
              "display_input displays=%u inputs=%u passed=%u failed=%u",
              (unsigned int)report->display_count,
              (unsigned int)report->input_count,
              (unsigned int)report->passed_count,
              (unsigned int)report->failed_count);
    return EOK;
}
