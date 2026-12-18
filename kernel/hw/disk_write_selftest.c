#include "zefite/hw/disk_write_selftest.h"

#include "zefite/drivers/device.h"
#include "zefite/lib/kstring.h"
#include "zefite/live/live_policy.h"
#include "zefite/serial.h"

#ifdef ZEFITE_DISK_SELFTEST

/* Device names the self-test may write to. Each QEMU variant of the boot
 * self-test attaches exactly one writable disposable scratch disk; the other
 * names stay absent. Real media are never eligible: the live USB registers as
 * usb0 (removable), and DEV_FLAG_READONLY refusals apply regardless of the
 * exemption. The virtio variant attaches the scratch as the only virtio-blk
 * device (vda); ahci0 and nvme0n1 are the first drive of their controllers. */
static const char *const g_scratch_names[] = {"vda", "vdb", "ahci0", "nvme0n1"};

void disk_write_selftest_arm(void) {
    live_policy_scratch_exempt_reset();
    for (size_t i = 0; i < sizeof(g_scratch_names) / sizeof(g_scratch_names[0]); i++) {
        if (live_policy_scratch_exempt_add(g_scratch_names[i]) != EOK) {
            serial_puts("[DISK_SELFTEST_FAIL] arming exemption list\n");
            return;
        }
    }
}

static int verify_pattern(device_t *dev, uint64_t lba, uint32_t sector_size,
                          const uint8_t *expected, const char *step) {
    uint8_t actual[512];
    size_t got = 0;
    int rc = device_read(dev, lba * (uint64_t)sector_size, actual, sector_size, &got);
    if (rc != EOK || got != sector_size) {
        serial_puts("[DISK_SELFTEST_FAIL] dev read after ");
        serial_puts(step);
        serial_puts("\n");
        return -EIO;
    }
    if (kmemcmp(actual, expected, sector_size) != 0) {
        serial_puts("[DISK_SELFTEST_FAIL] dev data mismatch after ");
        serial_puts(step);
        serial_puts("\n");
        return -EIO;
    }
    return EOK;
}

void disk_write_selftest_run(void) {
    device_t *scratch = NULL;
    for (size_t i = 0; i < sizeof(g_scratch_names) / sizeof(g_scratch_names[0]); i++) {
        device_t *dev = device_lookup_by_name(g_scratch_names[i]);
        serial_puts("[DISK_SELFTEST_SCAN] ");
        serial_puts(g_scratch_names[i]);
        if (!dev) {
            serial_puts(": absent\n");
            continue;
        }
        serial_puts((dev->flags & DEV_FLAG_READONLY) ? ": readonly\n" : ": writable\n");
        if (dev->dev_class == DEV_CLASS_BLOCK &&
            (dev->flags & DEV_FLAG_READONLY) == 0U) {
            if (scratch) {
                serial_puts("[DISK_SELFTEST_FAIL] multiple writable scratch devices\n");
                return;
            }
            scratch = dev;
        }
    }
    if (!scratch) {
        serial_puts("[DISK_SELFTEST_FAIL] no writable scratch device registered\n");
        return;
    }

    uint32_t sector_size = scratch->block_info.sector_size
                               ? scratch->block_info.sector_size
                               : 512U;
    if (sector_size == 0U || sector_size > 512U) {
        serial_puts("[DISK_SELFTEST_FAIL] unsupported sector size\n");
        return;
    }
    uint64_t lba = scratch->block_info.total_sectors - 1U;
    serial_puts("[DISK_SELFTEST_TRIGGERED] dev=");
    serial_puts(scratch->name);
    serial_puts("\n");

    uint8_t original[512];
    uint8_t pattern[512];
    size_t got = 0;
    int rc = device_read(scratch, lba * (uint64_t)sector_size, original, sector_size, &got);
    if (rc != EOK || got != sector_size) {
        serial_puts("[DISK_SELFTEST_FAIL] initial read\n");
        return;
    }
    for (uint32_t i = 0; i < sector_size; i++) {
        pattern[i] = (uint8_t)(original[i] ^ 0xA5U);
    }

    rc = device_write(scratch, lba * (uint64_t)sector_size, pattern, sector_size, &got);
    if (rc != EOK || got != sector_size) {
        serial_puts("[DISK_SELFTEST_FAIL] write\n");
        return;
    }
    if (device_flush(scratch) != EOK) {
        serial_puts("[DISK_SELFTEST_FAIL] flush\n");
        return;
    }
    if (verify_pattern(scratch, lba, sector_size, pattern, "write+flush") != EOK) {
        return;
    }

    rc = device_write(scratch, lba * (uint64_t)sector_size, original, sector_size, &got);
    if (rc != EOK || got != sector_size) {
        serial_puts("[DISK_SELFTEST_FAIL] restore write\n");
        return;
    }
    if (device_flush(scratch) != EOK) {
        serial_puts("[DISK_SELFTEST_FAIL] restore flush\n");
        return;
    }
    if (verify_pattern(scratch, lba, sector_size, original, "restore") != EOK) {
        return;
    }

    serial_puts("[DISK_SELFTEST_OK] dev=");
    serial_puts(scratch->name);
    serial_puts("\n");
}

#endif /* ZEFITE_DISK_SELFTEST */
