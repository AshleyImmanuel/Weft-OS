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

static void test_firmware_ranges_and_relocated_kernel(void) {
    struct zefite_boot_info info = {0};
    const struct zefite_memory_region raw[] = {
        {0x8000000, 0x8000000, ZEFITE_MEM_USABLE, 0},
        {0, 0xa0000, ZEFITE_MEM_USABLE, 0},
        {0x100000, 0x7f00000, ZEFITE_MEM_USABLE, 0},
        {0x200000, 0x200000, ZEFITE_MEM_USABLE, 0},
        {0x700000, 0x20000, ZEFITE_MEM_RESERVED, 0},
        {0x710000, 0x20000, ZEFITE_MEM_RESERVED, 0},
        {0x700000, 0x20000, ZEFITE_MEM_RESERVED, 0},
        {0xd300000, 0xb00000, ZEFITE_MEM_RESERVED, 0},
    };
    memcpy(info.memory_map, raw, sizeof(raw));
    info.memory_map_count = sizeof(raw) / sizeof(raw[0]);
    info.fb.base_address = 0xe0000000;
    info.fb.pitch = 4096;
    info.fb.height = 256;
    assert(mmap_parse(&info, 0xd380000, 0xdd80000) == MMAP_OK);
    const struct zefite_memory_region expected[] = {
        {0, PAGE_SIZE, ZEFITE_MEM_RESERVED, 0},
        {PAGE_SIZE, 0x9f000, ZEFITE_MEM_USABLE, 0},
        {0x100000, 0x600000, ZEFITE_MEM_USABLE, 0},
        {0x700000, 0x30000, ZEFITE_MEM_RESERVED, 0},
        {0x730000, 0xd300000 - 0x730000, ZEFITE_MEM_USABLE, 0},
        {0xd300000, 0xb00000, ZEFITE_MEM_RESERVED, 0},
        {0xde00000, 0x2200000, ZEFITE_MEM_USABLE, 0},
        {0xe0000000, 0x100000, ZEFITE_MEM_RESERVED, 0},
    };
    uint32_t count;
    const struct zefite_memory_region *regions = mmap_get_regions(&count);
    assert(count == sizeof(expected) / sizeof(expected[0]));
    assert(memcmp(regions, expected, sizeof(expected)) == 0);
    const mmap_summary_t *summary = mmap_get_summary();
    assert(summary->usable_memory_bytes == 0x9f000 + 0xff00000 - 0xb00000 - 0x30000);
    assert(summary->reserved_memory_bytes == PAGE_SIZE + 0x30000 + 0xb00000 + 0x100000);
    assert(summary->kernel_image_bytes == 0xa00000);
}

static void test_mmap_capacity_and_alignment_boundaries(void) {
    struct zefite_boot_info info = {0};
    info.memory_map_count = ZEFITE_MAX_MMAP_ENTRIES;
    info.memory_map[0] = (struct zefite_memory_region){0, 512 * PAGE_SIZE, ZEFITE_MEM_USABLE, 0};
    for (unsigned i = 1; i < ZEFITE_MAX_MMAP_ENTRIES; i++) {
        info.memory_map[i] = (struct zefite_memory_region){2 * i * PAGE_SIZE, PAGE_SIZE, ZEFITE_MEM_NVS, 0};
    }
    assert(mmap_parse(&info, 200 * PAGE_SIZE, 201 * PAGE_SIZE) == MMAP_ERR_CAPACITY);
    uint32_t count;
    mmap_get_regions(&count);
    assert(count == 0 && mmap_get_summary()->usable_memory_bytes == 0);
    assert(mmap_parse(&info, 0, 0) == MMAP_OK);
    mmap_get_regions(&count);
    assert(count == MMAP_MAX_NORMALIZED_REGIONS);
    info.memory_map_count++;
    assert(mmap_parse(&info, 0, 0) == MMAP_ERR_CAPACITY);

    info.memory_map_count = 1;
    info.memory_map[0] = (struct zefite_memory_region){UINT64_MAX - 64, 64, ZEFITE_MEM_USABLE, 0};
    assert(mmap_parse(&info, 0, 0) == MMAP_OK);
    assert(mmap_get_summary()->usable_memory_bytes == 0);
    info.fb.pitch = 128;
    info.fb.height = 2;
    info.fb.base_address = UINT64_MAX - 500;
    assert(mmap_parse(&info, 0, 0) == MMAP_ERR_OVERFLOW);
    info.fb.base_address = UINT64_MAX - 100;
    assert(mmap_parse(&info, 0, 0) == MMAP_ERR_OVERFLOW);
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Physical Memory Map Parser\n");
    test_mmap_null_and_empty();
    test_mmap_overflow();
    test_mmap_sorting_and_coalescing();
    test_mmap_overlap_and_carving();
    test_mmap_page_alignment();
    test_mmap_extreme_64bit_ranges();
    test_firmware_ranges_and_relocated_kernel();
    test_mmap_capacity_and_alignment_boundaries();
    printf("All memory map parser unit tests passed successfully!\n");
    return 0;
}
