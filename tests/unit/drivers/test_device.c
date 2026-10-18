#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/errno.h"

/* Mock Character Device Implementation */
static char g_mock_char_buf[256];
static size_t g_mock_char_len = 0;

static int mock_char_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    (void)dev;
    if (offset >= g_mock_char_len) {
        *bytes_read = 0;
        return EOK;
    }
    size_t avail = g_mock_char_len - (size_t)offset;
    size_t to_read = (count < avail) ? count : avail;
    memcpy(buf, g_mock_char_buf + offset, to_read);
    *bytes_read = to_read;
    return EOK;
}

static int mock_char_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    (void)dev;
    if (offset + count > sizeof(g_mock_char_buf)) {
        return -ENOSPC;
    }
    memcpy(g_mock_char_buf + offset, buf, count);
    if (offset + count > g_mock_char_len) {
        g_mock_char_len = (size_t)(offset + count);
    }
    *bytes_written = count;
    return EOK;
}

static const device_ops_t g_mock_char_ops = {
    .open = NULL,
    .close = NULL,
    .read = mock_char_read,
    .write = mock_char_write,
    .ioctl = NULL,
    .flush = NULL
};

/* Mock Block Device Implementation */
#define MOCK_BLOCK_SECTOR_SIZE 512
#define MOCK_BLOCK_TOTAL_SECTORS 64
static uint8_t g_mock_disk[MOCK_BLOCK_SECTOR_SIZE * MOCK_BLOCK_TOTAL_SECTORS];
static bool g_mock_destructor_called = false;
static bool g_mock_flush_called = false;

static int mock_block_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    (void)dev;
    uint64_t disk_size = sizeof(g_mock_disk);
    if (offset >= disk_size) {
        *bytes_read = 0;
        return EOK;
    }
    size_t avail = (size_t)(disk_size - offset);
    size_t to_read = (count < avail) ? count : avail;
    memcpy(buf, g_mock_disk + offset, to_read);
    *bytes_read = to_read;
    return EOK;
}

static int mock_block_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    (void)dev;
    uint64_t disk_size = sizeof(g_mock_disk);
    if (offset + count > disk_size) {
        return -ENOSPC;
    }
    memcpy(g_mock_disk + offset, buf, count);
    *bytes_written = count;
    return EOK;
}

static int mock_block_ioctl(device_t* dev, uint32_t cmd, void* arg) {
    (void)dev;
    if (cmd == 0x1001 && arg != NULL) {
        *(uint32_t*)arg = 42;
        return EOK;
    }
    return -EINVAL;
}

static int mock_block_flush(device_t* dev) {
    (void)dev;
    g_mock_flush_called = true;
    return EOK;
}

static void mock_block_destructor(device_t* dev) {
    (void)dev;
    g_mock_destructor_called = true;
}

static const device_ops_t g_mock_block_ops = {
    .open = NULL,
    .close = NULL,
    .read = mock_block_read,
    .write = mock_block_write,
    .ioctl = mock_block_ioctl,
    .flush = mock_block_flush
};

static void test_subsystem_init(void) {
    int err = device_subsystem_init();
    assert(err == EOK);
    assert(device_count() == 0);
    assert(device_acquire_by_id(1) == NULL);
    assert(device_acquire_by_name("nonexistent") == NULL);
    printf("[PASS] test_subsystem_init\n");
}

static void test_register_validation(void) {
    device_subsystem_init();

    /* NULL dev */
    assert(device_register(NULL) == -EINVAL);

    /* Empty name */
    device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.dev_class = DEV_CLASS_CHAR;
    assert(device_register(&dev) == -EINVAL);

    /* Invalid class */
    strcpy(dev.name, "bad_class");
    dev.dev_class = (device_class_t)99;
    assert(device_register(&dev) == -EINVAL);

    /* Block device invalid geometry */
    strcpy(dev.name, "bad_geom1");
    dev.dev_class = DEV_CLASS_BLOCK;
    dev.block_info.sector_size = 500; /* Not power of two */
    dev.block_info.total_sectors = 100;
    dev.block_info.block_size = 500;
    assert(device_register(&dev) == -EINVAL);

    strcpy(dev.name, "bad_geom2");
    dev.block_info.sector_size = 512;
    dev.block_info.total_sectors = 0; /* Zero capacity */
    dev.block_info.block_size = 512;
    assert(device_register(&dev) == -EINVAL);

    strcpy(dev.name, "bad_geom3");
    dev.block_info.sector_size = 512;
    dev.block_info.total_sectors = 100;
    dev.block_info.block_size = 256; /* Block size smaller than sector */
    assert(device_register(&dev) == -EINVAL);

    /* Valid block dev */
    strcpy(dev.name, "valid_blk");
    dev.block_info.sector_size = 512;
    dev.block_info.total_sectors = 100;
    dev.block_info.block_size = 4096;
    assert(device_register(&dev) == EOK);
    assert(dev.dev_id != DEVICE_ID_INVALID);
    assert(dev.status == DEV_STATUS_ONLINE);
    assert(dev.refcount == 1);
    assert(device_count() == 1);

    printf("[PASS] test_register_validation\n");
}

static void test_duplicate_name(void) {
    device_subsystem_init();

    device_t dev1;
    memset(&dev1, 0, sizeof(dev1));
    strcpy(dev1.name, "serial0");
    dev1.dev_class = DEV_CLASS_CHAR;
    assert(device_register(&dev1) == EOK);

    device_t dev2;
    memset(&dev2, 0, sizeof(dev2));
    strcpy(dev2.name, "serial0");
    dev2.dev_class = DEV_CLASS_CHAR;
    assert(device_register(&dev2) == -EEXIST);

    printf("[PASS] test_duplicate_name\n");
}

static void test_acquire_and_release(void) {
    device_subsystem_init();

    device_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.name, "dev_ref");
    dev.dev_class = DEV_CLASS_CHAR;
    assert(device_register(&dev) == EOK);
    assert(dev.refcount == 1);

    /* Acquire by name */
    device_t* acquired = device_acquire_by_name("dev_ref");
    assert(acquired == &dev);
    assert(dev.refcount == 2);

    /* Acquire by ID */
    device_t* acquired2 = device_acquire_by_id(dev.dev_id);
    assert(acquired2 == &dev);
    assert(dev.refcount == 3);

    /* Release references */
    device_release(acquired);
    assert(dev.refcount == 2);

    device_release(acquired2);
    assert(dev.refcount == 1);

    printf("[PASS] test_acquire_and_release\n");
}

static void test_unregister_and_lifecycle(void) {
    device_subsystem_init();
    g_mock_destructor_called = false;

    device_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.name, "lifecycle_dev");
    dev.dev_class = DEV_CLASS_CHAR;
    dev.destructor = mock_block_destructor;
    assert(device_register(&dev) == EOK);

    /* Acquire extra reference */
    device_t* acq = device_acquire_by_name("lifecycle_dev");
    assert(acq == &dev);
    assert(dev.refcount == 2);

    /* Unregister while reference active */
    assert(device_unregister(&dev) == EOK);
    assert(dev.status == DEV_STATUS_OFFLINE);
    assert(dev.refcount == 1);
    assert(!g_mock_destructor_called);

    /* Subsequent acquire must fail */
    assert(device_acquire_by_name("lifecycle_dev") == NULL);
    assert(device_acquire_by_id(dev.dev_id) == NULL);

    /* Releasing last reference triggers destructor */
    device_release(acq);
    assert(dev.refcount == 0);
    assert(g_mock_destructor_called);

    printf("[PASS] test_unregister_and_lifecycle\n");
}

static void test_char_device_io(void) {
    device_subsystem_init();
    memset(g_mock_char_buf, 0, sizeof(g_mock_char_buf));
    g_mock_char_len = 0;

    device_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.name, "ttyS0");
    dev.dev_class = DEV_CLASS_CHAR;
    dev.ops = &g_mock_char_ops;
    assert(device_register(&dev) == EOK);

    /* Write to char dev */
    const char* msg = "Zefite OS Microkernel";
    size_t written = 0;
    int err = device_write(&dev, 0, msg, strlen(msg), &written);
    assert(err == EOK);
    assert(written == strlen(msg));

    /* Read back */
    char read_buf[64];
    memset(read_buf, 0, sizeof(read_buf));
    size_t read_bytes = 0;
    err = device_read(&dev, 0, read_buf, sizeof(read_buf), &read_bytes);
    assert(err == EOK);
    assert(read_bytes == strlen(msg));
    assert(strcmp(read_buf, msg) == 0);

    printf("[PASS] test_char_device_io\n");
}

static void test_block_device_io(void) {
    device_subsystem_init();
    memset(g_mock_disk, 0xAA, sizeof(g_mock_disk));
    g_mock_flush_called = false;

    device_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.name, "blk0");
    dev.dev_class = DEV_CLASS_BLOCK;
    dev.block_info.sector_size = MOCK_BLOCK_SECTOR_SIZE;
    dev.block_info.total_sectors = MOCK_BLOCK_TOTAL_SECTORS;
    dev.block_info.block_size = MOCK_BLOCK_SECTOR_SIZE * 2;
    dev.ops = &g_mock_block_ops;
    assert(device_register(&dev) == EOK);

    /* Aligned block write */
    uint8_t write_sectors[MOCK_BLOCK_SECTOR_SIZE * 2];
    memset(write_sectors, 0x55, sizeof(write_sectors));
    int err = device_write_blocks(&dev, 4, 2, write_sectors);
    assert(err == EOK);

    /* Aligned block read back */
    uint8_t read_sectors[MOCK_BLOCK_SECTOR_SIZE * 2];
    memset(read_sectors, 0, sizeof(read_sectors));
    err = device_read_blocks(&dev, 4, 2, read_sectors);
    assert(err == EOK);
    assert(memcmp(read_sectors, write_sectors, sizeof(write_sectors)) == 0);

    /* Block out of bounds */
    assert(device_write_blocks(&dev, MOCK_BLOCK_TOTAL_SECTORS - 1, 2, write_sectors) == -EINVAL);
    assert(device_read_blocks(&dev, MOCK_BLOCK_TOTAL_SECTORS, 1, read_sectors) == -EINVAL);

    /* Byte-level out of bounds */
    size_t written = 0;
    assert(device_write(&dev, sizeof(g_mock_disk), "data", 4, &written) == -ENOSPC);

    /* Read-only protection */
    dev.flags |= DEV_FLAG_READONLY;
    assert(device_write_blocks(&dev, 0, 1, write_sectors) == -EROFS);
    dev.flags &= ~DEV_FLAG_READONLY;

    /* ioctl test */
    uint32_t ioctl_val = 0;
    err = device_ioctl(&dev, 0x1001, &ioctl_val);
    assert(err == EOK);
    assert(ioctl_val == 42);

    /* flush test */
    assert(!g_mock_flush_called);
    err = device_flush(&dev);
    assert(err == EOK);
    assert(g_mock_flush_called);

    printf("[PASS] test_block_device_io\n");
}

static bool count_callback(device_t* dev, void* ctx) {
    (void)dev;
    size_t* pcount = (size_t*)ctx;
    (*pcount)++;
    return true;
}

static bool stop_early_callback(device_t* dev, void* ctx) {
    (void)dev;
    size_t* pcount = (size_t*)ctx;
    (*pcount)++;
    return (*pcount < 2); /* Stop once 2 devices are seen */
}

static void test_device_iteration(void) {
    device_subsystem_init();

    device_t devs[5];
    char names[5][16] = {"dev0", "dev1", "dev2", "dev3", "dev4"};
    for (int i = 0; i < 5; i++) {
        memset(&devs[i], 0, sizeof(device_t));
        strcpy(devs[i].name, names[i]);
        devs[i].dev_class = DEV_CLASS_CHAR;
        assert(device_register(&devs[i]) == EOK);
    }
    assert(device_count() == 5);

    size_t counted = 0;
    assert(device_iterate(count_callback, &counted) == EOK);
    assert(counted == 5);

    size_t limited = 0;
    assert(device_iterate(stop_early_callback, &limited) == EOK);
    assert(limited == 2);

    printf("[PASS] test_device_iteration\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Device Abstraction (Phase S01) ===\n");
    test_subsystem_init();
    test_register_validation();
    test_duplicate_name();
    test_acquire_and_release();
    test_unregister_and_lifecycle();
    test_char_device_io();
    test_block_device_io();
    test_device_iteration();
    printf("All Device Abstraction tests passed successfully.\n");
    return 0;
}
