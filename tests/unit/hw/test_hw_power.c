#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_power.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

typedef struct mock_nvram {
    bool has_data;
    hw_power_marker_t marker;
} mock_nvram_t;

typedef struct mock_platform {
    uint32_t shutdown_calls;
    uint32_t reboot_calls;
    uint32_t halt_calls;
    uint32_t flush_hook_calls;
    bool fail_critical_hook;
} mock_platform_t;

static int nvram_read(hw_power_marker_t *out, void *ctx) {
    mock_nvram_t *nv = (mock_nvram_t *)ctx;
    if (!nv->has_data) {
        return -ENOENT;
    }
    *out = nv->marker;
    return EOK;
}

static int nvram_write(const hw_power_marker_t *in, void *ctx) {
    mock_nvram_t *nv = (mock_nvram_t *)ctx;
    nv->marker = *in;
    nv->has_data = true;
    return EOK;
}

static int plat_shutdown(void *ctx) {
    ((mock_platform_t *)ctx)->shutdown_calls++;
    return EOK;
}

static int plat_reboot(void *ctx) {
    ((mock_platform_t *)ctx)->reboot_calls++;
    return EOK;
}

static int plat_halt(void *ctx) {
    ((mock_platform_t *)ctx)->halt_calls++;
    return EOK;
}

static int sample_critical_flush(void *ctx) {
    mock_platform_t *plat = (mock_platform_t *)ctx;
    plat->flush_hook_calls++;
    if (plat->fail_critical_hook) {
        return -EIO;
    }
    return EOK;
}

static void test_clean_shutdown_and_reboot_cycle(void) {
    mock_nvram_t nv = {0};
    mock_platform_t plat = {0};
    hw_power_marker_store_ops_t store_ops = { nvram_read, nvram_write, &nv };
    hw_power_backend_ops_t back_ops = { plat_shutdown, plat_reboot, plat_halt, &plat };
    hw_diag_log_t diag;
    hw_power_ctx_t pwr;

    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_power_init(&pwr, &store_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_register_flush_hook(&pwr, "bcache", sample_critical_flush, &plat, true) == EOK);

    bool unclean = true;
    TEST_ASSERT(hw_power_boot_check(&pwr, 100ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == false);
    TEST_ASSERT(pwr.marker.boot_count == 1);
    TEST_ASSERT(pwr.marker.state == HW_POWER_STATE_RUNNING_DIRTY);

    TEST_ASSERT(hw_power_request(&pwr, HW_POWER_ACTION_SHUTDOWN, false, 200ULL) == EOK);
    TEST_ASSERT(plat.flush_hook_calls == 1);
    TEST_ASSERT(plat.shutdown_calls == 1);
    TEST_ASSERT(pwr.marker.state == HW_POWER_STATE_CLEAN);
    TEST_ASSERT(pwr.marker.clean_shutdown_count == 1);

    /* Next boot sees clean marker */
    TEST_ASSERT(hw_power_init(&pwr, &store_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_register_flush_hook(&pwr, "bcache", sample_critical_flush, &plat, true) == EOK);
    TEST_ASSERT(hw_power_boot_check(&pwr, 300ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == false);
    TEST_ASSERT(pwr.marker.boot_count == 2);

    TEST_ASSERT(hw_power_request(&pwr, HW_POWER_ACTION_REBOOT, false, 400ULL) == EOK);
    TEST_ASSERT(plat.reboot_calls == 1);
    TEST_ASSERT(pwr.marker.clean_shutdown_count == 2);
}

static void test_unclean_recovery_and_flush_failure_guard(void) {
    mock_nvram_t nv = {0};
    mock_platform_t plat = {0};
    hw_power_marker_store_ops_t store_ops = { nvram_read, nvram_write, &nv };
    hw_power_backend_ops_t back_ops = { plat_shutdown, plat_reboot, plat_halt, &plat };
    hw_diag_log_t diag;
    hw_power_ctx_t pwr;

    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_power_init(&pwr, &store_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_register_flush_hook(&pwr, "bcache", sample_critical_flush, &plat, true) == EOK);

    /* Boot 1 enters RUNNING_DIRTY, then simulate sudden power loss (no shutdown) */
    bool unclean = false;
    TEST_ASSERT(hw_power_boot_check(&pwr, 500ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == false);

    /* Boot 2 detects unclean previous shutdown */
    TEST_ASSERT(hw_power_init(&pwr, &store_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_register_flush_hook(&pwr, "bcache", sample_critical_flush, &plat, true) == EOK);
    TEST_ASSERT(hw_power_boot_check(&pwr, 600ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == true);
    TEST_ASSERT(pwr.marker.unclean_recovery_count == 1);

    /* Critical flush failure must abort unsafe shutdown when force == false */
    plat.fail_critical_hook = true;
    TEST_ASSERT(hw_power_request(&pwr, HW_POWER_ACTION_SHUTDOWN, false, 700ULL) == -EIO);
    TEST_ASSERT(plat.shutdown_calls == 0);
    TEST_ASSERT(pwr.marker.state == HW_POWER_STATE_FAILED);
    TEST_ASSERT(pwr.flush_failures == 1);

    /* Corrupt marker checksum on disk -> next boot detects and recovers */
    nv.marker.checksum ^= 0xDEADBEEFU;
    TEST_ASSERT(hw_power_init(&pwr, &store_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_boot_check(&pwr, 800ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == true);
    TEST_ASSERT(pwr.marker.unclean_recovery_count == 1); /* Reset counter due to corrupt marker */
}

int main(void) {
    printf("[test_hw_power] Running H09 ACPI/power shutdown & crash recovery tests...\n");
    test_clean_shutdown_and_reboot_cycle();
    test_unclean_recovery_and_flush_failure_guard();
    printf("[test_hw_power] ALL TESTS PASSED.\n");
    return 0;
}
