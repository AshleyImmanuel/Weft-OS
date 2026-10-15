#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/ata.h"
#include "zefite/errno.h"

#define TEST_DISK_SECTOR_SIZE 512
#define TEST_DISK_SECTORS     128
#define TEST_DISK_BYTES       (TEST_DISK_SECTOR_SIZE * TEST_DISK_SECTORS)

static uint8_t g_disk_buffer[TEST_DISK_BYTES];
static vblk_device_t g_vdev;

static void test_vblk_creation_and_bounds(void) {
    device_subsystem_init();
    memset(g_disk_buffer, 0, sizeof(g_disk_buffer));

    /* Test invalid sector size */
    vblk_device_t bad_vdev;
    assert(vblk_device_create(&bad_vdev, "bad0", g_disk_buffer, sizeof(g_disk_buffer), 500, DEV_FLAG_NONE) == -EINVAL);

    /* Test unaligned buffer size */
    assert(vblk_device_create(&bad_vdev, "bad1", g_disk_buffer, 513, 512, DEV_FLAG_NONE) == -EINVAL);

    /* Valid creation */
    int err = vblk_device_create(&g_vdev, "vblk0", g_disk_buffer, sizeof(g_disk_buffer), TEST_DISK_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);
    assert(g_vdev.base.dev_class == DEV_CLASS_BLOCK);
    assert(g_vdev.base.flags & DEV_FLAG_VIRTUAL);
    assert(g_vdev.base.block_info.sector_size == TEST_DISK_SECTOR_SIZE);
    assert(g_vdev.base.block_info.total_sectors == TEST_DISK_SECTORS);

    /* Verify device can be looked up in registry */
    device_t* dev = device_acquire_by_name("vblk0");
    assert(dev == &g_vdev.base);
    device_release(dev);

    printf("[PASS] test_vblk_creation_and_bounds\n");
}

static void test_vblk_aligned_read_write(void) {
    device_t* dev = &g_vdev.base;

    /* Prepare 2 sectors of test pattern */
    uint8_t write_buf[TEST_DISK_SECTOR_SIZE * 2];
    memset(write_buf, 0xAB, sizeof(write_buf));

    /* Write to LBA 10 */
    int err = device_write_blocks(dev, 10, 2, write_buf);
    assert(err == EOK);

    /* Check backing buffer directly */
    assert(memcmp(g_disk_buffer + (10 * TEST_DISK_SECTOR_SIZE), write_buf, sizeof(write_buf)) == 0);

    /* Read back via device interface */
    uint8_t read_buf[TEST_DISK_SECTOR_SIZE * 2];
    memset(read_buf, 0, sizeof(read_buf));
    err = device_read_blocks(dev, 10, 2, read_buf);
    assert(err == EOK);
    assert(memcmp(read_buf, write_buf, sizeof(write_buf)) == 0);

    printf("[PASS] test_vblk_aligned_read_write\n");
}

static void test_vblk_unaligned_read_write(void) {
    device_t* dev = &g_vdev.base;

    /* Write an unaligned byte slice crossing sector boundary or within sector */
    const char* payload = "Hello Zefite Virtual Block Storage!";
    size_t payload_len = strlen(payload);
    uint64_t offset = 515; /* Inside sector 1 */

    size_t written = 0;
    int err = device_write(dev, offset, payload, payload_len, &written);
    assert(err == EOK);
    assert(written == payload_len);

    /* Verify in memory buffer */
    assert(memcmp(g_disk_buffer + offset, payload, payload_len) == 0);

    /* Read back at unaligned offset */
    char read_buf[64];
    memset(read_buf, 0, sizeof(read_buf));
    size_t read_bytes = 0;
    err = device_read(dev, offset, read_buf, payload_len, &read_bytes);
    assert(err == EOK);
    assert(read_bytes == payload_len);
    assert(memcmp(read_buf, payload, payload_len) == 0);

    printf("[PASS] test_vblk_unaligned_read_write\n");
}

static void test_vblk_out_of_bounds_rejection(void) {
    device_t* dev = &g_vdev.base;

    uint8_t dummy[TEST_DISK_SECTOR_SIZE];
    memset(dummy, 0xFF, sizeof(dummy));

    /* Block LBA out of bounds */
    assert(device_read_blocks(dev, TEST_DISK_SECTORS, 1, dummy) == -EINVAL);
    assert(device_write_blocks(dev, TEST_DISK_SECTORS, 1, dummy) == -EINVAL);

    /* Block LBA overflow / partial over-boundary */
    assert(device_read_blocks(dev, TEST_DISK_SECTORS - 1, 2, dummy) == -EINVAL);
    assert(device_write_blocks(dev, TEST_DISK_SECTORS - 1, 2, dummy) == -EINVAL);

    /* Byte-level out of bounds */
    size_t written = 0;
    assert(device_write(dev, TEST_DISK_BYTES, dummy, 1, &written) == -ENOSPC);
    assert(device_write(dev, TEST_DISK_BYTES - 10, dummy, 20, &written) == -ENOSPC);

    /* Read at or beyond end returns 0 bytes */
    size_t read_bytes = 0;
    assert(device_read(dev, TEST_DISK_BYTES, dummy, 10, &read_bytes) == EOK);
    assert(read_bytes == 0);

    printf("[PASS] test_vblk_out_of_bounds_rejection\n");
}

static void test_vblk_readonly_protection(void) {
    static uint8_t ro_disk[TEST_DISK_SECTOR_SIZE * 4];
    memset(ro_disk, 0x55, sizeof(ro_disk));

    vblk_device_t ro_vdev;
    int err = vblk_device_create(&ro_vdev, "vblk_ro", ro_disk, sizeof(ro_disk), TEST_DISK_SECTOR_SIZE, DEV_FLAG_READONLY);
    assert(err == EOK);

    device_t* dev = &ro_vdev.base;

    /* Read succeeds */
    uint8_t buf[TEST_DISK_SECTOR_SIZE];
    err = device_read_blocks(dev, 0, 1, buf);
    assert(err == EOK);
    assert(buf[0] == 0x55);

    /* Write must fail with -EROFS */
    size_t written = 0;
    assert(device_write(dev, 0, "test", 4, &written) == -EROFS);
    assert(device_write_blocks(dev, 0, 1, buf) == -EROFS);

    vblk_device_destroy(&ro_vdev);
    printf("[PASS] test_vblk_readonly_protection\n");
}

static void test_vblk_fault_injection(void) {
    device_t* dev = &g_vdev.base;

    /* Set IO fault */
    vblk_device_set_fault(&g_vdev, VBLK_FAULT_IO_ERROR);

    uint8_t buf[TEST_DISK_SECTOR_SIZE];
    size_t rw = 0;
    assert(device_read(dev, 0, buf, sizeof(buf), &rw) == -EIO);
    assert(device_write(dev, 0, buf, sizeof(buf), &rw) == -EIO);
    assert(device_flush(dev) == -EIO);

    /* Set corruption fault */
    vblk_device_set_fault(&g_vdev, VBLK_FAULT_CORRUPT);
    g_disk_buffer[0] = 0xAA;
    assert(device_read(dev, 0, buf, 1, &rw) == EOK);
    assert(buf[0] == (0xAA ^ 0xFF)); /* Corrupted inverted bit pattern */

    /* Reset fault */
    vblk_device_set_fault(&g_vdev, VBLK_FAULT_NONE);
    assert(device_read(dev, 0, buf, 1, &rw) == EOK);
    assert(buf[0] == 0xAA);

    printf("[PASS] test_vblk_fault_injection\n");
}

static void test_vblk_flush_and_ioctl(void) {
    device_t* dev = &g_vdev.base;

    assert(g_vdev.flush_count == 0);
    assert(device_flush(dev) == EOK);
    assert(g_vdev.flush_count == 1);

    uint32_t flush_cnt = 0;
    assert(device_ioctl(dev, 0x5602, &flush_cnt) == EOK);
    assert(flush_cnt == 1);

    printf("[PASS] test_vblk_flush_and_ioctl\n");
}

static void test_ata_mock_probe(void) {
    ata_drive_t ata_drv;
    int err = ata_probe_drive(0x1F0, 0x3F6, 0, &ata_drv, "hda");
    assert(err == EOK);
    assert(ata_drv.is_present);
    assert(ata_drv.base.dev_class == DEV_CLASS_BLOCK);
    assert(ata_drv.base.block_info.sector_size == 512);

    device_t* found = device_acquire_by_name("hda");
    assert(found == &ata_drv.base);

    /* Test read through ATA device wrapper in host test mode */
    uint8_t sector[512];
    err = device_read_blocks(found, 0, 1, sector);
    assert(err == EOK);

    device_release(found);
    device_unregister(&ata_drv.base);

    printf("[PASS] test_ata_mock_probe\n");
}

static void test_vblk_destroy(void) {
    int err = vblk_device_destroy(&g_vdev);
    assert(err == EOK);
    assert(device_acquire_by_name("vblk0") == NULL);
    printf("[PASS] test_vblk_destroy\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Virtual Block Device (Phase S02) ===\n");
    test_vblk_creation_and_bounds();
    test_vblk_aligned_read_write();
    test_vblk_unaligned_read_write();
    test_vblk_out_of_bounds_rejection();
    test_vblk_readonly_protection();
    test_vblk_fault_injection();
    test_vblk_flush_and_ioctl();
    test_ata_mock_probe();
    test_vblk_destroy();
    printf("All Virtual Block Device tests passed successfully.\n");
    return 0;
}
