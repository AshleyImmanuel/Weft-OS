#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/live/live_policy.h"
#include "zefite/drivers/device.h"
#include "zefite/hw/disk_write_selftest.h"

#define SECTOR_SIZE 512U
#define SECTOR_COUNT 8U

typedef struct scratch_backend {
    uint8_t sectors[SECTOR_SIZE * SECTOR_COUNT];
    size_t write_calls;
    size_t flush_calls;
    int write_rc;
    device_t dev;
} scratch_backend_t;

static char serial_capture[1024];
static size_t serial_len = 0;

void serial_puts(const char *str) {
    size_t n = strlen(str);
    if (serial_len + n < sizeof(serial_capture)) {
        memcpy(serial_capture + serial_len, str, n);
        serial_len += n;
        serial_capture[serial_len] = '\0';
    }
}

static void serial_reset(void) {
    memset(serial_capture, 0, sizeof(serial_capture));
    serial_len = 0;
}

static int scratch_read(device_t *dev, uint64_t offset, void *buf, size_t count, size_t *bytes_read) {
    scratch_backend_t *be = (scratch_backend_t *)dev->driver_data;
    assert(offset + count <= sizeof(be->sectors));
    memcpy(buf, be->sectors + offset, count);
    *bytes_read = count;
    return EOK;
}

static int scratch_write(device_t *dev, uint64_t offset, const void *buf, size_t count, size_t *bytes_written) {
    scratch_backend_t *be = (scratch_backend_t *)dev->driver_data;
    if (be->write_rc != EOK) {
        *bytes_written = 0;
        return be->write_rc;
    }
    assert(offset + count <= sizeof(be->sectors));
    memcpy(be->sectors + offset, buf, count);
    be->write_calls++;
    *bytes_written = count;
    return EOK;
}

static int scratch_flush(device_t *dev) {
    scratch_backend_t *be = (scratch_backend_t *)dev->driver_data;
    be->flush_calls++;
    return EOK;
}

static const device_ops_t scratch_ops = {
    .read = scratch_read,
    .write = scratch_write,
    .flush = scratch_flush
};

static void init_backend(scratch_backend_t *be, const char *name, uint32_t flags) {
    memset(be, 0, sizeof(*be));
    for (size_t i = 0; i < sizeof(be->sectors); i++) {
        be->sectors[i] = (uint8_t)(i * 7U);
    }
    strncpy(be->dev.name, name, sizeof(be->dev.name) - 1);
    be->dev.dev_class = DEV_CLASS_BLOCK;
    be->dev.flags = flags;
    be->dev.ops = &scratch_ops;
    be->dev.driver_data = be;
    be->dev.block_info.sector_size = SECTOR_SIZE;
    be->dev.block_info.total_sectors = SECTOR_COUNT;
    be->dev.block_info.block_size = SECTOR_SIZE;
    assert(device_register(&be->dev) == EOK);
}

static void test_exemption_and_roundtrip(void) {
    device_subsystem_init();
    live_policy_state_t *gpol = live_policy_global();
    live_policy_init(gpol);

    disk_write_selftest_arm();

    static scratch_backend_t vdb, hda;
    init_backend(&vdb, "vdb", DEV_FLAG_NONE);
    init_backend(&hda, "hda", DEV_FLAG_NONE);

    assert(live_policy_activate(gpol, true) == EOK);

    /* Exempt scratch stays writable; provenance still locks other internals. */
    assert((vdb.dev.flags & DEV_FLAG_READONLY) == 0);
    assert(live_policy_check_device_write(gpol, &vdb.dev) == EOK);
    assert((hda.dev.flags & DEV_FLAG_READONLY) != 0);
    assert(live_policy_check_device_write(gpol, &hda.dev) == -EROFS);

    serial_reset();
    disk_write_selftest_run();

    assert(strstr(serial_capture, "[DISK_SELFTEST_TRIGGERED] dev=vdb") != NULL);
    assert(strstr(serial_capture, "[DISK_SELFTEST_OK] dev=vdb") != NULL);
    assert(strstr(serial_capture, "[DISK_SELFTEST_FAIL]") == NULL);
    /* Write+flush and restore+flush both reached the device. */
    assert(vdb.write_calls == 2);
    assert(vdb.flush_calls == 2);
    /* Last sector restored to its original content. */
    static const uint8_t pristine[SECTOR_SIZE] = {0};
    (void)pristine;
    uint8_t last[SECTOR_SIZE];
    memcpy(last, vdb.sectors + (SECTOR_COUNT - 1) * SECTOR_SIZE, SECTOR_SIZE);
    uint8_t expected[SECTOR_SIZE];
    for (size_t i = 0; i < SECTOR_SIZE; i++) {
        expected[i] = (uint8_t)(((SECTOR_COUNT - 1) * SECTOR_SIZE + i) * 7U);
    }
    assert(memcmp(last, expected, SECTOR_SIZE) == 0);
}

static void test_failing_write_reports_fail(void) {
    device_subsystem_init();
    live_policy_state_t *gpol = live_policy_global();
    live_policy_init(gpol);

    disk_write_selftest_arm();

    static scratch_backend_t vdb;
    init_backend(&vdb, "vdb", DEV_FLAG_NONE);
    vdb.write_rc = -EIO;

    assert(live_policy_activate(gpol, true) == EOK);

    serial_reset();
    disk_write_selftest_run();
    assert(strstr(serial_capture, "[DISK_SELFTEST_FAIL]") != NULL);
    assert(strstr(serial_capture, "[DISK_SELFTEST_OK]") == NULL);
}

static void test_no_scratch_reports_fail(void) {
    device_subsystem_init();
    live_policy_state_t *gpol = live_policy_global();
    live_policy_init(gpol);

    disk_write_selftest_arm();

    /* Only a read-only scratch candidate: not writable, must not be touched. */
    static scratch_backend_t vdb_ro;
    init_backend(&vdb_ro, "vdb", DEV_FLAG_READONLY);
    static scratch_backend_t hda;
    init_backend(&hda, "hda", DEV_FLAG_NONE);

    assert(live_policy_activate(gpol, true) == EOK);

    serial_reset();
    disk_write_selftest_run();
    assert(strstr(serial_capture, "[DISK_SELFTEST_FAIL]") != NULL);
    assert(hda.write_calls == 0);
    assert(vdb_ro.write_calls == 0);
}

static void test_explicit_role_registration_honors_exemption(void) {
    device_subsystem_init();
    live_policy_state_t *gpol = live_policy_global();
    live_policy_init(gpol);

    disk_write_selftest_arm();

    static scratch_backend_t ahci0;
    init_backend(&ahci0, "ahci0", DEV_FLAG_NONE);

    assert(live_policy_activate(gpol, true) == EOK);

    /* Real controller drivers register with an explicit INTERNAL_FIXED role,
     * bypassing live_policy_classify_device; the funnel must still exempt. */
    assert(live_policy_register_device(gpol, &ahci0.dev, LIVE_MEDIA_INTERNAL_FIXED) == EOK);
    assert((ahci0.dev.flags & DEV_FLAG_READONLY) == 0);
    assert(live_policy_check_device_write(gpol, &ahci0.dev) == EOK);
}

static void test_exemption_api_edges(void) {
    live_policy_scratch_exempt_reset();
    assert(live_policy_scratch_exempt_add("") == -EINVAL);
    assert(live_policy_scratch_exempt_add(NULL) == -EINVAL);
    assert(live_policy_scratch_exempt_add("vdb") == EOK);
    assert(live_policy_scratch_exempt_add("vdb") == EOK); /* idempotent */
    char long_name[DEVICE_NAME_MAX_LEN + 2];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    assert(live_policy_scratch_exempt_add(long_name) == -EINVAL);
    live_policy_scratch_exempt_reset();
}

int main(void) {
    test_exemption_and_roundtrip();
    test_failing_write_reports_fail();
    test_no_scratch_reports_fail();
    test_explicit_role_registration_honors_exemption();
    test_exemption_api_edges();
    printf("[PASS] disk_write_selftest exemption, roundtrip, and failure paths\n");
    return 0;
}
