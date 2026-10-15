#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include "zefite/mm/mmap.h"
#include "zefite/bootinfo.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_mmap_null_and_empty(void) {
    assert(mmap_parse(NULL, 0, 0) == MMAP_ERR_NULL);

    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.memory_map_count = 0;
    assert(mmap_parse(&info, 0, 0) == MMAP_ERR_EMPTY);

    printf("[PASS] test_mmap_null_and_empty\n");
}

static void test_mmap_overflow(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 1;

    /* Base + length wraps around 64-bit integer */
    info.memory_map[0].base = 0xFFFFFFFFFFFFF000ULL;
    info.memory_map[0].length = 0x2000ULL;
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    assert(mmap_parse(&info, 0, 0) == MMAP_ERR_OVERFLOW);

    printf("[PASS] test_mmap_overflow\n");
}

static void test_mmap_sorting_and_coalescing(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 3;

    /* Unsorted regions */
    info.memory_map[0].base = 0x200000;
    info.memory_map[0].length = 0x100000;
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    info.memory_map[1].base = 0x300000;
    info.memory_map[1].length = 0x100000;
    info.memory_map[1].type = ZEFITE_MEM_USABLE;

    info.memory_map[2].base = 0x10000;
    info.memory_map[2].length = 0x50000;
    info.memory_map[2].type = ZEFITE_MEM_USABLE;

    int rc = mmap_parse(&info, 0, 0);
    assert(rc == MMAP_OK);

    uint32_t count = 0;
    const struct zefite_memory_region *regions = mmap_get_regions(&count);
    assert(regions != NULL);
    assert(count >= 3); /* Page 0 reserved + 0x10000 region + coalesced 0x200000 region */

    /* Verify sorting: first region is Page 0 reservation */
    assert(regions[0].base == 0x0);
    assert(regions[0].type == ZEFITE_MEM_RESERVED);

    /* Second region is 0x10000 */
    assert(regions[1].base == 0x10000);
    assert(regions[1].length == 0x50000);
    assert(regions[1].type == ZEFITE_MEM_USABLE);

    /* Third region is coalesced 0x200000 + 0x300000 */
    assert(regions[2].base == 0x200000);
    assert(regions[2].length == 0x200000); /* 0x100000 + 0x100000 */
    assert(regions[2].type == ZEFITE_MEM_USABLE);

    printf("[PASS] test_mmap_sorting_and_coalescing\n");
}

static void test_mmap_overlap_and_carving(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 2;

    /* Usable RAM spans 0x100000 to 0x500000 (4 MiB) */
    info.memory_map[0].base = 0x100000;
    info.memory_map[0].length = 0x400000;
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    /* Reserved hole in middle: 0x200000 to 0x210000 (64 KiB) */
    info.memory_map[1].base = 0x200000;
    info.memory_map[1].length = 0x10000;
    info.memory_map[1].type = ZEFITE_MEM_RESERVED;

    /* Kernel image resides at 0x100000 to 0x120000 (128 KiB) */
    uint64_t kernel_start = 0x100000;
    uint64_t kernel_end   = 0x120000;

    int rc = mmap_parse(&info, kernel_start, kernel_end);
    assert(rc == MMAP_OK);

    const mmap_summary_t *summary = mmap_get_summary();
    assert(summary != NULL);
    assert(summary->kernel_image_bytes == 0x20000);

    /* Check that usable regions don't include kernel image or reserved hole */
    uint32_t count = 0;
    const struct zefite_memory_region *regions = mmap_get_regions(&count);

    uint64_t total_usable = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (regions[i].type == ZEFITE_MEM_USABLE) {
            /* Usable range must not touch [0x100000, 0x120000) */
            assert(!(regions[i].base < 0x120000 && (regions[i].base + regions[i].length) > 0x100000));
            /* Usable range must not touch [0x200000, 0x210000) */
            assert(!(regions[i].base < 0x210000 && (regions[i].base + regions[i].length) > 0x200000));
            total_usable += regions[i].length;
        }
    }

    /* Expected usable: [0x120000, 0x200000) (0xE0000) + [0x210000, 0x500000) (0x2F0000) = 0x3D0000 */
    assert(total_usable == 0x3D0000);
    assert(summary->usable_memory_bytes == 0x3D0000);

    printf("[PASS] test_mmap_overlap_and_carving\n");
}

static void test_mmap_page_alignment(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 1;

    /* Usable region with unaligned base and length */
    info.memory_map[0].base = 0x100500;
    info.memory_map[0].length = 0x10200; /* ends at 0x110700 */
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    int rc = mmap_parse(&info, 0, 0);
    assert(rc == MMAP_OK);

    uint32_t count = 0;
    const struct zefite_memory_region *regions = mmap_get_regions(&count);

    /* Look for usable region */
    bool found = false;
    for (uint32_t i = 0; i < count; i++) {
        if (regions[i].type == ZEFITE_MEM_USABLE) {
            /* Aligned up base: 0x101000, Aligned down end: 0x110000, Length: 0xF000 */
            assert(regions[i].base == 0x101000);
            assert(regions[i].length == 0xF000);
            found = true;
        }
    }
    assert(found);

    printf("[PASS] test_mmap_page_alignment\n");
}

static void test_mmap_extreme_64bit_ranges(void) {
    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 1;

    /* Usable region above 4 GiB */
    info.memory_map[0].base = 0x100000000ULL;    /* 4 GiB */
    info.memory_map[0].length = 0x40000000ULL;   /* 1 GiB */
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    int rc = mmap_parse(&info, 0x100000, 0x120000);
    assert(rc == MMAP_OK);

    const mmap_summary_t *summary = mmap_get_summary();
    assert(summary->highest_usable_address == 0x140000000ULL); /* 5 GiB */
    assert(summary->usable_memory_bytes == 0x40000000ULL);

    printf("[PASS] test_mmap_extreme_64bit_ranges\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Physical Memory Map Parser\n");
    test_mmap_null_and_empty();
    test_mmap_overflow();
    test_mmap_sorting_and_coalescing();
    test_mmap_overlap_and_carving();
    test_mmap_page_alignment();
    test_mmap_extreme_64bit_ranges();
    printf("All memory map parser unit tests passed successfully!\n");
    return 0;
}
