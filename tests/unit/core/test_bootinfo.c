#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "zefite/bootinfo.h"

static void test_valid_bootinfo(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;

    info.fb.width = 1024;
    info.fb.height = 768;
    info.fb.bpp = 32;
    info.fb.pitch = 1024 * 4;
    info.fb.base_address = 0xFD000000;

    info.memory_map_count = 2;
    info.memory_map[0].base = 0x0;
    info.memory_map[0].length = 0x9FC00; /* 639 KiB */
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    info.memory_map[1].base = 0x100000;
    info.memory_map[1].length = 0x1F000000; /* ~500 MiB */
    info.memory_map[1].type = ZEFITE_MEM_USABLE;

    int res = bootinfo_validate(&info);
    assert(res == BOOTINFO_OK);

    uint64_t usable = bootinfo_get_usable_memory(&info);
    assert(usable == (0x9FC00 + 0x1F000000));

    printf("[PASS] test_valid_bootinfo\n");
}

static void test_null_and_bad_magic(void) {
    assert(bootinfo_validate(NULL) == BOOTINFO_ERR_NULL);

    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = 0xDEADBEEFULL;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_BAD_MAGIC);

    printf("[PASS] test_null_and_bad_magic\n");
}

static void test_invalid_framebuffer(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 1;
    info.memory_map[0].base = 0x100000;
    info.memory_map[0].length = 0x1000000;
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    /* Invalid width without height */
    info.fb.width = 800;
    info.fb.height = 0;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_FB);

    /* Invalid bpp */
    info.fb.height = 600;
    info.fb.bpp = 12;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_FB);

    /* Invalid pitch */
    info.fb.bpp = 32;
    info.fb.pitch = 100; /* Much smaller than width * 4 */
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_FB);

    info.fb.width = UINT32_MAX / 4 + 1;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_FB);

    info.fb.width = 25;
    info.fb.base_address = UINT64_MAX - (uint64_t)info.fb.height * info.fb.pitch;
    assert(bootinfo_validate(&info) == BOOTINFO_OK);
    ++info.fb.base_address;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_FB);

    printf("[PASS] test_invalid_framebuffer\n");
}

static void test_invalid_memory_map(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;

    /* Zero memory entries */
    info.memory_map_count = 0;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_MMAP);

    /* Entry with zero length */
    info.memory_map_count = 1;
    info.memory_map[0].base = 0x100000;
    info.memory_map[0].length = 0;
    assert(bootinfo_validate(&info) == BOOTINFO_ERR_INVALID_MMAP);

    printf("[PASS] test_invalid_memory_map\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: bootinfo validation\n");
    test_valid_bootinfo();
    test_null_and_bad_magic();
    test_invalid_framebuffer();
    test_invalid_memory_map();
    printf("All bootinfo unit tests passed successfully!\n");
    return 0;
}
