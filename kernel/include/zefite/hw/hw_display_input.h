#ifndef ZEFITE_HW_DISPLAY_INPUT_H
#define ZEFITE_HW_DISPLAY_INPUT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/vinput.h"
#include "zefite/video/framebuffer.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_diag_log.h"

#define HW_DISP_MAX_PROBED      4U
#define HW_INPUT_MAX_PROBED     8U
#define HW_DI_NOTE_MAX          96U

typedef struct hw_disp_probe_result {
    char device_name[DEVICE_NAME_MAX_LEN];
    device_id_t dev_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t bpp;
    pixel_format_t format;
    bool double_buffered;
    bool has_mmio;
    bool passed;
    int error_code;
    hw_support_state_t support_state;
    char note[HW_DI_NOTE_MAX];
} hw_disp_probe_result_t;

typedef struct hw_input_probe_result {
    char device_name[DEVICE_NAME_MAX_LEN];
    device_id_t dev_id;
    vinput_type_t input_type;
    bool connected;
    bool overflow_seen;
    uint64_t events_injected;
    uint64_t events_read;
    size_t dropped_count;
    bool passed;
    int error_code;
    hw_support_state_t support_state;
    char note[HW_DI_NOTE_MAX];
} hw_input_probe_result_t;

typedef struct hw_display_input_report {
    hw_disp_probe_result_t displays[HW_DISP_MAX_PROBED];
    size_t display_count;
    hw_input_probe_result_t inputs[HW_INPUT_MAX_PROBED];
    size_t input_count;
    size_t passed_count;
    size_t failed_count;
} hw_display_input_report_t;

int hw_display_probe_device(const fb_device_t *fb,
                            hw_matrix_t *matrix,
                            hw_diag_log_t *diag,
                            uint64_t timestamp_ms,
                            hw_disp_probe_result_t *out_res);

int hw_display_run_diag(fb_device_t *fb,
                        hw_diag_log_t *diag,
                        uint64_t timestamp_ms,
                        hw_disp_probe_result_t *out_res);

int hw_input_probe_device(const vinput_device_t *vdev,
                          hw_matrix_t *matrix,
                          hw_diag_log_t *diag,
                          uint64_t timestamp_ms,
                          hw_input_probe_result_t *out_res);

int hw_input_probe_generic(const device_t *dev,
                           hw_matrix_t *matrix,
                           hw_diag_log_t *diag,
                           uint64_t timestamp_ms,
                           hw_input_probe_result_t *out_res);

int hw_input_run_diag(vinput_device_t *vdev,
                      hw_diag_log_t *diag,
                      uint64_t timestamp_ms,
                      hw_input_probe_result_t *out_res);

int hw_display_input_format_report(const hw_display_input_report_t *report,
                                   char *buf,
                                   size_t max_len);

#endif /* ZEFITE_HW_DISPLAY_INPUT_H */
