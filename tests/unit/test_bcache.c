#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/errno.h"

#define DISK_SECTOR_SIZE 512
#define DISK_SECTORS     128
#define DISK_BYTES       (DISK_SECTOR_SIZE * DISK_SECTORS)

static uint8_t g_raw_disk[DISK_BYTES];
static vblk_device_t g_vdisk;

static void setup_test_disk(void) {
    device_subsystem_init();
    memset(g_raw_disk, 0, sizeof(g_raw_disk));
    int err = vblk_device_create(&g_vdisk, "bcache_disk", g_raw_disk, sizeof(g_raw_disk), DISK_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);
    bcache_init();
}

static void test_bcache_init_clean(void) {
    setup_test_disk();
    assert(bcache_dirty_count(NULL) == 0);
    assert(bcache_pinned_count() == 0);
    printf("[PASS] test_bcache_init_clean\n");
}

static void test_bcache_hit_and_put(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    /* Write pattern directly onto disk sector 5 */
    memset(g_raw_disk + (5 * DISK_SECTOR_SIZE), 0x77, DISK_SECTOR_SIZE);

    /* First get: Cache Miss (loads from disk) */
    bcache_entry_t* e1 = NULL;
    int err = bcache_get(dev, 5, &e1);
    assert(err == EOK);
    assert(e1 != NULL);
    assert(e1->data[0] == 0x77);
    assert(e1->pin_count == 1);
    assert(bcache_pinned_count() == 1);

    /* Second get: Cache Hit */
    bcache_entry_t* e2 = NULL;
    err = bcache_get(dev, 5, &e2);
    assert(err == EOK);
    assert(e1 == e2); /* Exact same memory entry returned */
    assert(e1->pin_count == 2);
    assert(bcache_pinned_count() == 1);

    /* Put references */
    bcache_put(e1, false);
    assert(e1->pin_count == 1);
    bcache_put(e2, false);
    assert(e1->pin_count == 0);
    assert(bcache_pinned_count() == 0);

    printf("[PASS] test_bcache_hit_and_put\n");
}

static void test_bcache_writeback_and_flush(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    bcache_entry_t* e = NULL;
    int err = bcache_get(dev, 10, &e);
    assert(err == EOK);

    /* Modify block data */
    memset(e->data, 0xEE, DISK_SECTOR_SIZE);
    bcache_put(e, true); /* Mark dirty */

    assert(bcache_dirty_count(dev) == 1);

    /* Verify backing disk still has original 0 bytes (buffered in RAM) */
    assert(g_raw_disk[10 * DISK_SECTOR_SIZE] == 0x00);

    /* Flush device to commit dirty blocks */
    err = bcache_flush_device(dev);
    assert(err == EOK);
    assert(bcache_dirty_count(dev) == 0);

    /* Backing disk must now contain 0xEE */
    assert(g_raw_disk[10 * DISK_SECTOR_SIZE] == 0xEE);
    assert(g_vdisk.flush_count >= 1);

    printf("[PASS] test_bcache_writeback_and_flush\n");
}

static void test_bcache_eviction_clean(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    /* Fill all BCACHE_CAPACITY slots */
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        bcache_entry_t* e = NULL;
        assert(bcache_get(dev, i, &e) == EOK);
        bcache_put(e, false);
    }

    /* Request one more block, causing eviction of oldest entry (block 0) */
    bcache_entry_t* extra = NULL;
    assert(bcache_get(dev, BCACHE_CAPACITY, &extra) == EOK);
    bcache_put(extra, false);

    /* Block BCACHE_CAPACITY must be in cache */
    bcache_entry_t* check = NULL;
    assert(bcache_get(dev, BCACHE_CAPACITY, &check) == EOK);
    assert(check == extra);
    bcache_put(check, false);

    printf("[PASS] test_bcache_eviction_clean\n");
}

static void test_bcache_eviction_dirty_writeback(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    /* Get block 0, modify it, mark dirty */
    bcache_entry_t* e0 = NULL;
    assert(bcache_get(dev, 0, &e0) == EOK);
    memset(e0->data, 0x99, DISK_SECTOR_SIZE);
    bcache_put(e0, true);

    /* Verify disk doesn't have it yet */
    assert(g_raw_disk[0] == 0x00);

    /* Load enough blocks to force eviction of block 0 */
    for (size_t i = 1; i <= BCACHE_CAPACITY; i++) {
        bcache_entry_t* e = NULL;
        assert(bcache_get(dev, i, &e) == EOK);
        bcache_put(e, false);
    }

    /* Block 0 must have been flushed before being evicted */
    assert(g_raw_disk[0] == 0x99);

    printf("[PASS] test_bcache_eviction_dirty_writeback\n");
}

static void test_bcache_pin_eviction_protection(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    /* Pin block 0 */
    bcache_entry_t* pinned = NULL;
    assert(bcache_get(dev, 0, &pinned) == EOK);
    /* Note: we do NOT call bcache_put yet! pin_count is 1 */

    /* Load all other slots */
    for (size_t i = 1; i <= BCACHE_CAPACITY; i++) {
        bcache_entry_t* e = NULL;
        assert(bcache_get(dev, i, &e) == EOK);
        bcache_put(e, false);
    }

    /* Pinned block 0 must still be resident and valid */
    bcache_entry_t* check = NULL;
    assert(bcache_get(dev, 0, &check) == EOK);
    assert(check == pinned);
    assert(pinned->pin_count == 2);

    /* Release pin references */
    bcache_put(check, false);
    bcache_put(pinned, false);

    printf("[PASS] test_bcache_pin_eviction_protection\n");
}

static void test_bcache_all_pinned_busy(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    bcache_entry_t* pinned_entries[BCACHE_CAPACITY];
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        assert(bcache_get(dev, i, &pinned_entries[i]) == EOK);
    }
    assert(bcache_pinned_count() == BCACHE_CAPACITY);

    /* Attempting to get another block must return -EBUSY */
    bcache_entry_t* overflow = NULL;
    assert(bcache_get(dev, 100, &overflow) == -EBUSY);

    /* Unpin one entry */
    bcache_put(pinned_entries[0], false);

    /* Now getting block 100 succeeds */
    assert(bcache_get(dev, 100, &overflow) == EOK);
    bcache_put(overflow, false);

    /* Cleanup remaining pinned entries */
    for (size_t i = 1; i < BCACHE_CAPACITY; i++) {
        bcache_put(pinned_entries[i], false);
    }

    printf("[PASS] test_bcache_all_pinned_busy\n");
}

static void test_bcache_flush_error_handling(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    bcache_entry_t* e = NULL;
    assert(bcache_get(dev, 20, &e) == EOK);
    memset(e->data, 0x33, DISK_SECTOR_SIZE);
    bcache_put(e, true);
    assert(bcache_dirty_count(dev) == 1);

    /* Inject disk hardware fault */
    vblk_device_set_fault(&g_vdisk, VBLK_FAULT_IO_ERROR);

    /* Flush must fail with -EIO */
    int err = bcache_flush_device(dev);
    assert(err == -EIO);

    /* Dirty entry must NOT have been discarded */
    assert(bcache_dirty_count(dev) == 1);

    /* Restore normal disk operation */
    vblk_device_set_fault(&g_vdisk, VBLK_FAULT_NONE);

    /* Retry flush: now succeeds */
    err = bcache_flush_device(dev);
    assert(err == EOK);
    assert(bcache_dirty_count(dev) == 0);
    assert(g_raw_disk[20 * DISK_SECTOR_SIZE] == 0x33);

    printf("[PASS] test_bcache_flush_error_handling\n");
}

static void test_bcache_invalidation(void) {
    setup_test_disk();
    device_t* dev = &g_vdisk.base;

    bcache_entry_t* e = NULL;
    assert(bcache_get(dev, 30, &e) == EOK);
    bcache_put(e, true); /* Dirty */

    /* Non-forced invalidation on dirty device must return -EBUSY */
    assert(bcache_invalidate_device(dev, false) == -EBUSY);

    /* Forced invalidation purges dirty block */
    assert(bcache_invalidate_device(dev, true) == EOK);
    assert(bcache_dirty_count(dev) == 0);

    printf("[PASS] test_bcache_invalidation\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Block Cache (Phase S03) ===\n");
    test_bcache_init_clean();
    test_bcache_hit_and_put();
    test_bcache_writeback_and_flush();
    test_bcache_eviction_clean();
    test_bcache_eviction_dirty_writeback();
    test_bcache_pin_eviction_protection();
    test_bcache_all_pinned_busy();
    test_bcache_flush_error_handling();
    test_bcache_invalidation();
    printf("All Block Cache tests passed successfully.\n");
    return 0;
}
