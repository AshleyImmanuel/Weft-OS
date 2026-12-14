#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/multimon.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/timer.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

/* Stubs for kernel host test linkage */
void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t g_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t g_bitmap[MOCK_FRAMES / 8];
static uint8_t g_heap_pool[16 * 1024 * 1024]; /* 16 MiB heap */

static void init_test_environment(void) {
    pmm_init(g_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)g_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)g_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
}

/* 1. Initialization and Defaults */
static void test_display_mgr_init_and_defaults(void) {
    printf("[test_multimon] Running test_display_mgr_init_and_defaults...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    TEST_ASSERT(mgr.head_count == 0);
    TEST_ASSERT(mgr.primary_head_id == 0);
    TEST_ASSERT(display_mgr_get_topology_mode(&mgr) == DISPLAY_TOPOLOGY_SINGLE);

    rect_t ub;
    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &ub) == 0);
    TEST_ASSERT(ub.x == 0 && ub.y == 0 && ub.width == 0 && ub.height == 0);

    display_mgr_destroy(&mgr);
}

/* 2. Add and Query Display Heads */
static void test_display_mgr_add_and_get_heads(void) {
    printf("[test_multimon] Running test_display_mgr_add_and_get_heads...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t head1 = 0, head2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "eDP-1", 1024, 768, 60, NULL, &head1) == 0);
    TEST_ASSERT(head1 > 0);
    TEST_ASSERT(display_mgr_get_primary_head(&mgr) == head1);

    TEST_ASSERT(display_mgr_add_head(&mgr, "HDMI-1", 1920, 1080, 60, NULL, &head2) == 0);
    TEST_ASSERT(head2 > 0 && head2 != head1);
    TEST_ASSERT(mgr.head_count == 2);

    display_head_t *h1 = NULL, *h2 = NULL;
    TEST_ASSERT(display_mgr_get_head(&mgr, head1, &h1) == 0 && h1 != NULL);
    TEST_ASSERT(display_mgr_get_head(&mgr, head2, &h2) == 0 && h2 != NULL);

    TEST_ASSERT(strcmp(h1->name, "eDP-1") == 0);
    TEST_ASSERT(strcmp(h2->name, "HDMI-1") == 0);
    TEST_ASSERT(h1->width == 1024 && h1->height == 768);
    TEST_ASSERT(h2->width == 1920 && h2->height == 1080);

    display_head_t *by_name = NULL;
    TEST_ASSERT(display_mgr_get_head_by_name(&mgr, "HDMI-1", &by_name) == 0);
    TEST_ASSERT(by_name->head_id == head2);

    display_mgr_destroy(&mgr);
}

/* 3. Virtual Head Lifecycle and Emulation */
static void test_display_mgr_virtual_head_lifecycle(void) {
    printf("[test_multimon] Running test_display_mgr_virtual_head_lifecycle...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t virt_id = 0;
    TEST_ASSERT(display_mgr_create_virtual_head(&mgr, "VIRT-1", 800, 600, 60, &virt_id) == 0);
    TEST_ASSERT(virt_id > 0);

    display_head_t *vh = NULL;
    TEST_ASSERT(display_mgr_get_head(&mgr, virt_id, &vh) == 0);
    TEST_ASSERT(vh->flags & DISPLAY_HEAD_VIRTUAL);
    TEST_ASSERT(vh->framebuffer.pixels != NULL);
    TEST_ASSERT(vh->framebuffer.width == 800 && vh->framebuffer.height == 600);

    /* Clean destruction */
    TEST_ASSERT(display_mgr_destroy_virtual_head(&mgr, virt_id) == 0);
    TEST_ASSERT(mgr.head_count == 0);
    TEST_ASSERT(display_mgr_get_head(&mgr, virt_id, &vh) == -ENOENT);

    display_mgr_destroy(&mgr);
}

/* 4. Hotplug and Primary Head Failover */
static void test_display_mgr_hotplug_and_primary_failover(void) {
    printf("[test_multimon] Running test_display_mgr_hotplug_and_primary_failover...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 800, 600, 60, NULL, &h1) == 0);
    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 1024, 768, 60, NULL, &h2) == 0);
    TEST_ASSERT(display_mgr_get_primary_head(&mgr) == h1);

    /* Unplug primary display H1 */
    TEST_ASSERT(display_mgr_hotplug_head(&mgr, h1, false) == 0);

    display_head_t *head1 = NULL;
    TEST_ASSERT(display_mgr_get_head(&mgr, h1, &head1) == 0);
    TEST_ASSERT(!(head1->flags & DISPLAY_HEAD_CONNECTED));
    TEST_ASSERT(!(head1->flags & DISPLAY_HEAD_PRIMARY));

    /* H2 must have become the new primary display */
    TEST_ASSERT(display_mgr_get_primary_head(&mgr) == h2);

    /* Re-plug H1 */
    TEST_ASSERT(display_mgr_hotplug_head(&mgr, h1, true) == 0);
    TEST_ASSERT(head1->flags & DISPLAY_HEAD_CONNECTED);

    display_mgr_destroy(&mgr);
}

/* 5. Topology Modes (Single, Extended, Clone) */
static void test_display_mgr_topology_modes(void) {
    printf("[test_multimon] Running test_display_mgr_topology_modes...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 800, 600, 60, NULL, &h1) == 0);
    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 800, 600, 60, NULL, &h2) == 0);

    /* Extended Mode */
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_EXTENDED) == 0);
    TEST_ASSERT(display_mgr_get_topology_mode(&mgr) == DISPLAY_TOPOLOGY_EXTENDED);

    rect_t ext_bounds;
    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &ext_bounds) == 0);
    TEST_ASSERT(ext_bounds.width == 1600 && ext_bounds.height == 600);

    /* Single Mode */
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_SINGLE) == 0);
    rect_t single_bounds;
    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &single_bounds) == 0);
    TEST_ASSERT(single_bounds.width == 800 && single_bounds.height == 600);

    /* Clone Mode */
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_CLONE) == 0);
    rect_t clone_bounds;
    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &clone_bounds) == 0);
    TEST_ASSERT(clone_bounds.width == 800 && clone_bounds.height == 600);

    display_mgr_destroy(&mgr);
}

/* 6. Display Placement (Absolute and Relative) */
static void test_display_mgr_place_head_and_relative(void) {
    printf("[test_multimon] Running test_display_mgr_place_head_and_relative...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 1024, 768, 60, NULL, &h1) == 0);
    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 1920, 1080, 60, NULL, &h2) == 0);
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_EXTENDED) == 0);

    /* Relative placement: H2 to right of H1 */
    TEST_ASSERT(display_mgr_place_head_relative(&mgr, h2, h1, DISPLAY_PLACE_RIGHT_OF) == 0);

    display_head_t *head2 = NULL;
    TEST_ASSERT(display_mgr_get_head(&mgr, h2, &head2) == 0);
    TEST_ASSERT(head2->bounds.x == 1024 && head2->bounds.y == 0);

    rect_t ub;
    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &ub) == 0);
    TEST_ASSERT(ub.width == 2944 && ub.height == 1080);

    /* Relative placement: H2 below H1 */
    TEST_ASSERT(display_mgr_place_head_relative(&mgr, h2, h1, DISPLAY_PLACE_BELOW) == 0);
    TEST_ASSERT(head2->bounds.x == 0 && head2->bounds.y == 768);

    TEST_ASSERT(display_mgr_get_unified_bounds(&mgr, &ub) == 0);
    TEST_ASSERT(ub.width == 1920 && ub.height == 1848);

    display_mgr_destroy(&mgr);
}

/* 7. Coordinate Transformations (Global vs Local) */
static void test_display_mgr_coordinate_transformations(void) {
    printf("[test_multimon] Running test_display_mgr_coordinate_transformations...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 1024, 768, 60, NULL, &h1) == 0);
    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 1920, 1080, 60, NULL, &h2) == 0);
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_EXTENDED) == 0);
    TEST_ASSERT(display_mgr_place_head_relative(&mgr, h2, h1, DISPLAY_PLACE_RIGHT_OF) == 0);

    /* Find head at coordinates */
    uint32_t target_head = 0;
    TEST_ASSERT(display_mgr_find_head_at(&mgr, 500, 300, &target_head) == 0);
    TEST_ASSERT(target_head == h1);

    TEST_ASSERT(display_mgr_find_head_at(&mgr, 1200, 400, &target_head) == 0);
    TEST_ASSERT(target_head == h2);

    /* Global to Local */
    uint32_t out_hid = 0;
    int32_t lx = 0, ly = 0;
    TEST_ASSERT(display_mgr_global_to_local(&mgr, 1124, 100, &out_hid, &lx, &ly) == 0);
    TEST_ASSERT(out_hid == h2);
    TEST_ASSERT(lx == 100 && ly == 100);

    /* Local to Global */
    int32_t gx = 0, gy = 0;
    TEST_ASSERT(display_mgr_local_to_global(&mgr, h2, 100, 100, &gx, &gy) == 0);
    TEST_ASSERT(gx == 1124 && gy == 100);

    /* Out of bounds lookup */
    TEST_ASSERT(display_mgr_find_head_at(&mgr, 5000, 5000, &target_head) == -ENOENT);

    display_mgr_destroy(&mgr);
}

/* 8. Pointer Boundary Traversal and Clamping */
static void test_display_mgr_pointer_boundary_traversal(void) {
    printf("[test_multimon] Running test_display_mgr_pointer_boundary_traversal...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 800, 600, 60, NULL, &h1) == 0);
    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 800, 600, 60, NULL, &h2) == 0);
    TEST_ASSERT(display_mgr_set_topology_mode(&mgr, DISPLAY_TOPOLOGY_EXTENDED) == 0);
    TEST_ASSERT(display_mgr_place_head_relative(&mgr, h2, h1, DISPLAY_PLACE_RIGHT_OF) == 0);

    /* Start on H1 */
    TEST_ASSERT(display_mgr_move_pointer(&mgr, 400, 300) == 0);
    int32_t cur_x = 0, cur_y = 0;
    uint32_t cur_hid = 0;
    TEST_ASSERT(display_mgr_get_pointer(&mgr, &cur_x, &cur_y, &cur_hid) == 0);
    TEST_ASSERT(cur_x == 400 && cur_y == 300 && cur_hid == h1);

    /* Move seamlessly into H2 */
    TEST_ASSERT(display_mgr_move_pointer(&mgr, 900, 300) == 0);
    TEST_ASSERT(display_mgr_get_pointer(&mgr, &cur_x, &cur_y, &cur_hid) == 0);
    TEST_ASSERT(cur_x == 900 && cur_y == 300 && cur_hid == h2);

    /* Clamping when moving beyond right edge of extended space */
    TEST_ASSERT(display_mgr_move_pointer(&mgr, 2500, 300) == 0);
    TEST_ASSERT(display_mgr_get_pointer(&mgr, &cur_x, &cur_y, &cur_hid) == 0);
    TEST_ASSERT(cur_x == 1599 && cur_y == 300 && cur_hid == h2);

    display_mgr_destroy(&mgr);
}

/* 9. Topology Change Notification Callbacks */
static int g_cb_count = 0;
static void mock_topology_callback(void *ctx, display_mgr_t *mgr) {
    (void)ctx;
    (void)mgr;
    g_cb_count++;
}

static void test_display_mgr_topology_change_callback(void) {
    printf("[test_multimon] Running test_display_mgr_topology_change_callback...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);
    g_cb_count = 0;

    TEST_ASSERT(display_mgr_set_callback(&mgr, mock_topology_callback, NULL) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "H1", 800, 600, 60, NULL, &h1) == 0);
    TEST_ASSERT(g_cb_count == 1);

    TEST_ASSERT(display_mgr_add_head(&mgr, "H2", 800, 600, 60, NULL, &h2) == 0);
    TEST_ASSERT(g_cb_count == 2);

    TEST_ASSERT(display_mgr_set_primary_head(&mgr, h2) == 0);
    TEST_ASSERT(g_cb_count == 3);

    TEST_ASSERT(display_mgr_remove_head(&mgr, h1) == 0);
    TEST_ASSERT(g_cb_count == 4);

    display_mgr_destroy(&mgr);
}

/* 10. Boundary and Capacity Limits */
static void test_display_mgr_boundary_and_capacity_limits(void) {
    printf("[test_multimon] Running test_display_mgr_boundary_and_capacity_limits...\n");
    display_mgr_t mgr;
    TEST_ASSERT(display_mgr_init(&mgr) == 0);

    uint32_t heads[DISPLAY_MAX_HEADS];
    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        char name[16];
        snprintf(name, sizeof(name), "MON-%zu", i);
        TEST_ASSERT(display_mgr_add_head(&mgr, name, 800, 600, 60, NULL, &heads[i]) == 0);
    }
    TEST_ASSERT(mgr.head_count == DISPLAY_MAX_HEADS);

    /* Adding 5th head must fail with -ENOMEM */
    uint32_t extra = 0;
    TEST_ASSERT(display_mgr_add_head(&mgr, "MON-EXTRA", 800, 600, 60, NULL, &extra) == -ENOMEM);

    display_mgr_destroy(&mgr);
}

int main(void) {
    printf("[test_multimon] Initializing test harness...\n");
    init_test_environment();

    test_display_mgr_init_and_defaults();
    test_display_mgr_add_and_get_heads();
    test_display_mgr_virtual_head_lifecycle();
    test_display_mgr_hotplug_and_primary_failover();
    test_display_mgr_topology_modes();
    test_display_mgr_place_head_and_relative();
    test_display_mgr_coordinate_transformations();
    test_display_mgr_pointer_boundary_traversal();
    test_display_mgr_topology_change_callback();
    test_display_mgr_boundary_and_capacity_limits();

    printf("[test_multimon] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
