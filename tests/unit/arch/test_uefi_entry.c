#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include "uefi_live_root.h"
#include "zefite/bootinfo.h"
#include "zefite/live/root_snapshot.h"

struct live_root_snapshot live_root_snapshot;

struct test_descriptor {
    struct efi_memory_descriptor desc;
    uint64_t extension;
};

static struct test_descriptor input[ZEFITE_MAX_MMAP_ENTRIES + 1];
static size_t count, stride, generation;
static unsigned allocations, frees, exits, map_queries, lookups;
static bool stale, grow_map, fail_alloc, fail_after_exit;
static bool release_image_on_retry;
static bool release_snapshot_on_retry, snapshot_freed;
static void *pool;
static int image;
#define TEST_IMAGE_BASE UINT64_C(0x2320000)
#define TEST_LINKED_BYTES UINT64_C(8192)
#define TEST_SNAPSHOT_PAGE UINT64_C(0x1400000)
static struct live_root_snapshot snapshot_fixture;
static struct efi_loaded_image loaded;
static uint64_t loaded_status;
static bool missing_image;
static struct zefite_boot_info received;
static uint64_t stopped;
static jmp_buf handoff;

static void reset(void) {
    free(pool);
    pool = NULL;
    memset(input, 0, sizeof(input));
    count = 1;
    input[0].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_CODE,
        .physical_start = TEST_IMAGE_BASE, .pages = 3};
    stride = sizeof(*input);
    generation = allocations = frees = exits = 0;
    map_queries = lookups = 0;
    stale = grow_map = fail_alloc = fail_after_exit = false;
    release_image_on_retry = false;
    release_snapshot_on_retry = snapshot_freed = false;
    live_root_snapshot = snapshot_fixture = (struct live_root_snapshot){0};
    stopped = 0;
    loaded = (struct efi_loaded_image){.image_base = (void *)TEST_IMAGE_BASE,
        .image_size = TEST_LINKED_BYTES + EFI_PAGE_BYTES};
    loaded_status = 0;
    missing_image = false;
}

uint64_t uefi_snapshot_live_root(struct efi_boot_services *bs, void *device,
                                 struct live_root_snapshot *snapshot, void **allocation) {
    (void)bs;
    assert(device == loaded.device);
    *snapshot = snapshot_fixture;
    *allocation = device ? (void *)(TEST_SNAPSHOT_PAGE + 8) : NULL;
    return 0;
}

void zefite_test_linked_bounds(uintptr_t *start, uintptr_t *end) {
    *start = TEST_IMAGE_BASE;
    *end = *start + TEST_LINKED_BYTES;
}

static uint64_t EFI_CALL get_loaded(void *handle, const struct efi_guid *id, void **out) {
    static const struct efi_guid expected = {
        0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}
    };
    assert(handle == &image && !memcmp(id, &expected, sizeof(expected)));
    assert(!pool && !exits);
    *out = missing_image ? NULL : &loaded;
    return loaded_status;
}

static uint64_t EFI_CALL get_map(size_t *bytes, void *map, size_t *key, size_t *step, uint32_t *version) {
    ++map_queries;
    size_t required = count * sizeof(*input);
    *step = stride;
    *version = 1;
    if (fail_after_exit && exits) return EFI_UNSUPPORTED;
    if (grow_map && allocations == 1) {
        *bytes += EFI_PAGE_BYTES;
        return EFI_BUFFER_TOO_SMALL;
    }
    if (*bytes < required) {
        *bytes = required;
        return EFI_BUFFER_TOO_SMALL;
    }
    assert(map == pool && map);
    *bytes = required;
    *key = ++generation;
    memcpy(map, input, required);
    return 0;
}

static uint64_t EFI_CALL allocate(uint32_t type, size_t bytes, void **out) {
    assert(type == EFI_LOADER_DATA && !pool && bytes >= count * sizeof(*input));
    if (fail_alloc) return EFI_OUT_OF_RESOURCES;
    pool = malloc(bytes);
    assert(pool);
    *out = pool;
    ++allocations;
    return 0;
}

static uint64_t EFI_CALL release(void *p) {
    if (p == (void *)(TEST_SNAPSHOT_PAGE + 8)) {
        assert(loaded.device && !snapshot_freed);
        snapshot_freed = true;
        return 0;
    }
    assert(p == pool && p);
    free(pool);
    pool = NULL;
    ++frees;
    return 0;
}

static uint64_t EFI_CALL exit_boot(void *handle, size_t key) {
    assert(handle == &image && key == generation && pool);
    assert(!live_root_snapshot.data && !live_root_snapshot.bytes);
    ++exits;
    if (stale && exits == 1) {
        input[0].desc.pages++;
        if (release_image_on_retry) input[0].desc.type = EFI_CONVENTIONAL_MEMORY;
        if (release_snapshot_on_retry) input[1].desc.type = EFI_CONVENTIONAL_MEMORY;
        return EFI_INVALID_PARAMETER;
    }
    return 0;
}

_Noreturn void EFI_CALL zefite_test_kernel_start(struct zefite_boot_info *info,
                                                 uintptr_t base, uintptr_t end) {
    assert(exits && bootinfo_validate(info) == BOOTINFO_OK);
    assert(base == (uintptr_t)loaded.image_base && end - base == loaded.image_size);
    received = *info;
    longjmp(handoff, 1);
}

_Noreturn void zefite_test_efi_stop(uint64_t status) {
    stopped = status;
    longjmp(handoff, 2);
}

static struct efi_boot_services services = {
    .header = {.signature = EFI_BOOT_SIGNATURE, .header_size = sizeof(services)},
    .get_memory_map = get_map, .allocate_pool = allocate, .free_pool = release,
    .handle_protocol = get_loaded, .exit_boot_services = exit_boot
};
static struct efi_system_table system_table = {
    .header = {.signature = EFI_SYSTEM_SIGNATURE, .header_size = sizeof(system_table)},
    .boot_services = &services
};

static void expect_handoff(int expected) {
    switch (setjmp(handoff)) {
        case 0:
            zefite_efi_main(&image, &system_table);
            abort();
        case 1: assert(expected == 1); break;
        case 2: assert(expected == 2); break;
        default: abort();
    }
}

static struct efi_graphics_output gop;
static uint64_t gop_status;

static uint64_t EFI_CALL locate_gop(const struct efi_guid *id, void *registration, void **output) {
    static const uint8_t expected_guid[] = {
        0xde, 0xa9, 0x42, 0x90, 0xdc, 0x23, 0x38, 0x4a,
        0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a
    };
    assert(!memcmp(id, expected_guid, sizeof(expected_guid)));
    assert(!registration && !map_queries && !exits);
    ++lookups;
    if (!gop_status) *output = &gop;
    return gop_status;
}

static void check_display(bool supported) {
    reset();
    stale = true;
    expect_handoff(1);
    assert(exits == 2);
    if (supported) {
        assert(received.fb.base_address == gop.mode->fb_base);
        assert(received.fb.width == 800 && received.fb.height == 600);
        assert(received.fb.pitch == 832 * 4 && received.fb.bpp == 32);
    } else {
        const struct zefite_framebuffer empty = {0};
        assert(!memcmp(&received.fb, &empty, sizeof(empty)));
    }
}

static void test_graphics(void) {
    struct efi_graphics_info info = {.width = 800, .height = 600, .pixels_per_line = 832,
        .pixel_format = EFI_PIXEL_BGRX};
    struct efi_graphics_mode mode = {.max_mode = 2, .active_mode = 1, .info = &info,
        .info_size = sizeof(info), .fb_base = 0xc0000000, .fb_size = 832 * 4 * 600};
    gop.mode = &mode;
    services.locate_protocol = locate_gop;
    check_display(true);
    assert(lookups == 1);
    services.header.header_size = offsetof(struct efi_boot_services, locate_protocol);
    check_display(false);
    assert(!lookups);
    services.header.header_size = sizeof(services);
    gop_status = EFI_UNSUPPORTED;
    check_display(false);
    gop_status = 0;
    mode.info_size--;
    check_display(false);
    mode.info_size++;
    info.pixel_format = 0; /* RGBX */
    check_display(false);
    info.pixel_format = 3; /* Blt-only */
    check_display(false);
    info.pixel_format = EFI_PIXEL_BIT_MASK;
    info.red_mask = 0xff0000;
    info.green_mask = 0xff00;
    info.blue_mask = 0xff;
    info.reserved_mask = 0xff000000;
    check_display(true);
    info.reserved_mask = 0; /* Pixel element now has only 24 bits. */
    check_display(false);

    info.pixel_format = EFI_PIXEL_BGRX;
    mode.fb_size--;
    check_display(false);
    mode.fb_size++;
    mode.fb_base++;
    check_display(false);
    mode.fb_base = (UINT64_C(1) << 47) - 4;
    check_display(false);
    mode.fb_base = 0xc0000000;
    info.pixels_per_line = 799;
    check_display(false);
    info.pixels_per_line = UINT32_MAX;
    check_display(false);
    info.pixels_per_line = 832;
    info.height = UINT32_MAX;
    mode.fb_size = UINT64_C(1) << 40;
    check_display(false);
    services.locate_protocol = NULL;
    gop.mode = NULL;
}

static void test_loaded_image(void) {
    reset();
    services.handle_protocol = NULL;
    assert(zefite_efi_main(&image, &system_table) == EFI_INVALID_PARAMETER);
    services.handle_protocol = get_loaded;
    loaded_status = EFI_NOT_FOUND;
    assert(zefite_efi_main(&image, &system_table) == EFI_NOT_FOUND);
    loaded_status = 0;
    missing_image = true;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    missing_image = false;
    loaded.image_base = NULL;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    loaded.image_base = (void *)(TEST_IMAGE_BASE + EFI_PAGE_BYTES);
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    loaded.image_base = (void *)TEST_IMAGE_BASE;
    loaded.image_size = TEST_LINKED_BYTES - 1;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    loaded.image_size = UINT64_MAX;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    loaded.image_size = (UINT64_C(1) << 47) - (uintptr_t)loaded.image_base + 1;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    assert(!allocations && !map_queries && !exits);
    loaded.image_size = TEST_LINKED_BYTES;
    expect_handoff(1);
}

static void expect_map_rejection(void) {
    if (setjmp(handoff) != 0) {
        assert(0 && "invalid loader memory map reached the handoff");
        abort();
    }
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED);
    assert(generation == 1 && exits == 0 && frees == 1 && !pool);
}

static void test_image_map(void) {
    reset();
    loaded.image_size = TEST_LINKED_BYTES + 1;
    count = 2;
    input[0].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA,
        .physical_start = TEST_IMAGE_BASE + EFI_PAGE_BYTES, .pages = 3};
    input[1].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_CODE,
        .physical_start = TEST_IMAGE_BASE - EFI_PAGE_BYTES, .pages = 2};
    expect_handoff(1);
    assert(received.memory_map_count == 1 && received.memory_map[0].type == ZEFITE_MEM_RESERVED);

    reset();
    input[0].desc.physical_start += EFI_PAGE_BYTES;
    expect_map_rejection();
    reset();
    loaded.image_size = TEST_LINKED_BYTES + 1;
    input[0].desc.pages = 2;
    expect_map_rejection();
    reset();
    count = 2;
    input[0].desc.pages = 1;
    input[1].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA,
        .physical_start = TEST_IMAGE_BASE + 2 * EFI_PAGE_BYTES, .pages = 1};
    expect_map_rejection();
    reset();
    count = 2;
    input[0].desc.pages = 1;
    input[1].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA,
        .physical_start = TEST_IMAGE_BASE + EFI_PAGE_BYTES, .pages = 2,
        .attributes = EFI_MEMORY_RUNTIME};
    expect_map_rejection();
    reset();
    input[0].desc.type = EFI_CONVENTIONAL_MEMORY;
    expect_map_rejection();
    reset();
    stale = release_image_on_retry = true;
    expect_handoff(2);
    assert(stopped == EFI_UNSUPPORTED && generation == 2 && exits == 1 && !frees);
}

static void setup_snapshot_map(void) {
    reset();
    loaded.device = &snapshot_fixture;
    snapshot_fixture = (struct live_root_snapshot){(void *)(TEST_SNAPSHOT_PAGE + 512),
                                                 2 * EFI_PAGE_BYTES};
    count = 3;
    input[1].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA,
        .physical_start = TEST_SNAPSHOT_PAGE + 2 * EFI_PAGE_BYTES, .pages = 1};
    input[2].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA,
        .physical_start = TEST_SNAPSHOT_PAGE, .pages = 2};
}

static void test_snapshot_map(void) {
    setup_snapshot_map();
    count = 2;
    expect_map_rejection();
    assert(snapshot_freed && !live_root_snapshot.data && !live_root_snapshot.bytes);
    setup_snapshot_map();
    input[1] = input[2];
    count = 2;
    snapshot_fixture.bytes = 2 * EFI_PAGE_BYTES - 512 + 1;
    expect_map_rejection();
    assert(snapshot_freed);
    setup_snapshot_map();
    input[2].desc.pages = 1;
    expect_map_rejection();
    assert(snapshot_freed);
    setup_snapshot_map();
    input[1].desc.type = EFI_LOADER_CODE;
    expect_map_rejection();
    assert(snapshot_freed);
    setup_snapshot_map();
    input[2].desc.attributes = EFI_MEMORY_RUNTIME;
    expect_map_rejection();
    assert(snapshot_freed);
    setup_snapshot_map();
    snapshot_fixture.data = (void *)(TEST_IMAGE_BASE + 512);
    input[0].desc.type = EFI_LOADER_DATA;
    expect_map_rejection();
    assert(snapshot_freed);
    setup_snapshot_map();
    stale = release_snapshot_on_retry = true;
    expect_handoff(2);
    assert(stopped == EFI_UNSUPPORTED && exits == 1 && !frees && !snapshot_freed);
    assert(!live_root_snapshot.data && !live_root_snapshot.bytes);
    setup_snapshot_map();
    stale = true;
    expect_handoff(1);
    assert(exits == 2 && live_root_snapshot.data == snapshot_fixture.data &&
           live_root_snapshot.bytes == snapshot_fixture.bytes && !snapshot_freed);
}

int main(void) {
    test_snapshot_map();
    test_image_map();
    test_loaded_image();
    reset();
    assert(zefite_efi_main(NULL, &system_table) == EFI_INVALID_PARAMETER);
    system_table.header.header_size--;
    assert(zefite_efi_main(&image, &system_table) == EFI_INVALID_PARAMETER);
    system_table.header.header_size++;
    fail_alloc = true;
    assert(zefite_efi_main(&image, &system_table) == EFI_OUT_OF_RESOURCES && !exits && !pool);

    reset();
    count = 6;
    stale = grow_map = true;
    input[5] = input[0];
    input[0].desc = (struct efi_memory_descriptor){.type = EFI_CONVENTIONAL_MEMORY,
        .physical_start = 2 * EFI_PAGE_BYTES, .pages = 1};
    input[1].desc = (struct efi_memory_descriptor){.type = EFI_CONVENTIONAL_MEMORY, .pages = 2};
    input[2].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_DATA, .physical_start = 4 * EFI_PAGE_BYTES, .pages = 1};
    input[3].desc = (struct efi_memory_descriptor){.type = EFI_CONVENTIONAL_MEMORY, .physical_start = 5 * EFI_PAGE_BYTES,
                                                  .pages = 1, .attributes = EFI_MEMORY_RUNTIME};
    input[4].desc = (struct efi_memory_descriptor){.type = EFI_ACPI_RECLAIM_MEMORY, .physical_start = 8 * EFI_PAGE_BYTES, .pages = 1};
    expect_handoff(1);
    assert(allocations == 2 && frees == 1 && exits == 2 && generation == 2);
    assert(received.memory_map_count == 4 && received.total_memory_bytes == 10 * EFI_PAGE_BYTES);
    assert(bootinfo_get_usable_memory(&received) == 4 * EFI_PAGE_BYTES);
    assert(received.memory_map[1].type == ZEFITE_MEM_RESERVED && received.memory_map[1].length == 2 * EFI_PAGE_BYTES);
    assert(received.memory_map[2].type == ZEFITE_MEM_ACPI);
    assert(received.memory_map[3].base == TEST_IMAGE_BASE && received.memory_map[3].type == ZEFITE_MEM_RESERVED);

    reset();
    stride = sizeof(struct efi_memory_descriptor) - 1;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED && frees == 1 && !exits);
    reset();
    input[0].desc.physical_start = UINT64_MAX - (EFI_PAGE_BYTES - 1);
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED && frees == 1 && !exits);
    reset();
    count = 2;
    input[1].desc = input[0].desc;
    assert(zefite_efi_main(&image, &system_table) == EFI_UNSUPPORTED && frees == 1 && !exits);

    reset();
    count = ZEFITE_MAX_MMAP_ENTRIES + 1;
    for (size_t i = 0; i < count; ++i) {
        input[i].desc = (struct efi_memory_descriptor){.type = EFI_CONVENTIONAL_MEMORY,
            .physical_start = (count - i) * 2 * EFI_PAGE_BYTES, .pages = 1};
    }
    input[0].desc = (struct efi_memory_descriptor){.type = EFI_LOADER_CODE,
        .physical_start = TEST_IMAGE_BASE, .pages = 3};
    assert(zefite_efi_main(&image, &system_table) == EFI_OUT_OF_RESOURCES && frees == 1 && !exits);
    count--;
    expect_handoff(1);
    assert(received.memory_map_count == ZEFITE_MAX_MMAP_ENTRIES);

    reset();
    stale = fail_after_exit = true;
    expect_handoff(2);
    assert(stopped == EFI_UNSUPPORTED && exits == 1 && !frees);
    test_graphics();
    free(pool);
    return 0;
}
