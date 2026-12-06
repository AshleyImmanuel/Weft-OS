#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/drivers/vinput.h"
#include "zefite/video/framebuffer.h"
#include "zefite/mm/heap.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_display_input.h"
#include "zefite/hw/hw_probe.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static uint8_t g_heap_pool[1024 * 1024];
static uint32_t g_fb_front[320 * 240];
static uint32_t g_fb_back[320 * 240];

static void setup_env(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
    devmgr_init();
}

static void test_display_probe_and_diag(void) {
    setup_env();
    hw_matrix_t matrix;
    hw_diag_log_t diag;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);

    fb_device_t fb;
    TEST_ASSERT(fb_device_init(&fb, 320, 240, 320 * 4, PIXEL_FORMAT_BGRA8888,
                               g_fb_front, g_fb_back) == EOK);

    hw_disp_probe_result_t res;
    TEST_ASSERT(hw_display_probe_device(&fb, &matrix, &diag, 100ULL, &res) == EOK);
    TEST_ASSERT(res.passed == true);
    TEST_ASSERT(res.support_state == HW_SUPPORT_TESTED);
    TEST_ASSERT(res.double_buffered == true);
    TEST_ASSERT(hw_display_run_diag(&fb, &diag, 110ULL, &res) == EOK);
    TEST_ASSERT(fb.stats.frames_presented == 1);

    /* Single-buffered -> PARTIAL */
    fb.double_buffered = false;
    TEST_ASSERT(hw_display_probe_device(&fb, &matrix, &diag, 120ULL, &res) == EOK);
    TEST_ASSERT(res.support_state == HW_SUPPORT_PARTIAL);

    /* Unsupported 16-bpp / zero geometry */
    fb.frontbuffer.bpp = 16;
    TEST_ASSERT(hw_display_probe_device(&fb, &matrix, &diag, 130ULL, &res) == -ENOTSUP);
    TEST_ASSERT(res.passed == false);
    TEST_ASSERT(res.support_state == HW_SUPPORT_UNSUPPORTED);

    fb.frontbuffer.bpp = 32;
    fb.base.status = DEV_STATUS_ERROR;
    TEST_ASSERT(hw_display_probe_device(&fb, &matrix, &diag, 140ULL, &res) == -EIO);
    TEST_ASSERT(res.passed == false);
}

static void test_input_probe_and_unsupported(void) {
    setup_env();
    hw_matrix_t matrix;
    hw_diag_log_t diag;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);

    vinput_device_t kbd;
    TEST_ASSERT(vinput_device_create(&kbd, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);

    hw_input_probe_result_t ires;
    TEST_ASSERT(hw_input_probe_device(&kbd, &matrix, &diag, 200ULL, &ires) == EOK);
    TEST_ASSERT(ires.passed == true);
    TEST_ASSERT(ires.support_state == HW_SUPPORT_TESTED);
    TEST_ASSERT(hw_input_run_diag(&kbd, &diag, 210ULL, &ires) == EOK);

    /* Disconnected input device */
    TEST_ASSERT(vinput_disconnect(&kbd) == EOK);
    TEST_ASSERT(hw_input_probe_device(&kbd, &matrix, &diag, 220ULL, &ires) == -ENODEV);
    TEST_ASSERT(ires.passed == false);

    /* Faulted input device */
    TEST_ASSERT(vinput_reconnect(&kbd) == EOK);
    vinput_set_fault(&kbd, VINPUT_FAULT_IO_ERROR);
    TEST_ASSERT(hw_input_probe_device(&kbd, &matrix, &diag, 230ULL, &ires) == -EIO);
    TEST_ASSERT(ires.passed == false);

    /* Unknown / non-vinput input controller -> UNSUPPORTED */
    device_t mystery_in;
    memset(&mystery_in, 0, sizeof(mystery_in));
    snprintf(mystery_in.name, sizeof(mystery_in.name), "hid_unknown0");
    mystery_in.dev_class = DEV_CLASS_INPUT;
    mystery_in.status = DEV_STATUS_ONLINE;
    TEST_ASSERT(device_register(&mystery_in) == EOK);

    TEST_ASSERT(hw_input_probe_generic(&mystery_in, &matrix, &diag, 240ULL, &ires) == -ENOTSUP);
    TEST_ASSERT(ires.support_state == HW_SUPPORT_UNSUPPORTED);
}

static void test_hw_probe_run_all_report(void) {
    setup_env();
    hw_matrix_t matrix;
    hw_diag_log_t diag;
    hw_storage_guard_t sguard;
    hw_display_input_report_t di_report;
    hw_probe_summary_t summary;

    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_storage_guard_init(&sguard, &diag) == EOK);

    fb_device_t fb;
    vinput_device_t kbd;
    TEST_ASSERT(fb_device_init(&fb, 320, 240, 320 * 4, PIXEL_FORMAT_BGRA8888,
                               g_fb_front, g_fb_back) == EOK);
    TEST_ASSERT(vinput_device_create(&kbd, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);

    TEST_ASSERT(hw_probe_run_all(&matrix, &di_report, &sguard, &diag, 300ULL, &summary) == EOK);
    TEST_ASSERT(summary.displays_probed == 1);
    TEST_ASSERT(summary.inputs_probed == 1);
    TEST_ASSERT(di_report.passed_count == 2);
    TEST_ASSERT(di_report.failed_count == 0);

    char text[128];
    TEST_ASSERT(hw_display_input_format_report(&di_report, text, sizeof(text)) == EOK);
    TEST_ASSERT(strstr(text, "displays=1 inputs=1 passed=2 failed=0") != NULL);
}

int main(void) {
    printf("[test_hw_display_input] Running H06 display & input probe tests...\n");
    test_display_probe_and_diag();
    test_input_probe_and_unsupported();
    test_hw_probe_run_all_report();
    printf("[test_hw_display_input] ALL TESTS PASSED.\n");
    return 0;
}
