#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/video/workspace.h"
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
static void test_workspace_mgr_init_and_defaults(void) {
    printf("[test_workspace] Running test_workspace_mgr_init_and_defaults...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 0, 800, 568);
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, &wa) == 0);

    TEST_ASSERT(workspace_get_active(&mgr) == 0);

    rect_t out_wa;
    TEST_ASSERT(workspace_mgr_get_work_area(&mgr, &out_wa) == 0);
    TEST_ASSERT(out_wa.x == 0 && out_wa.y == 0 && out_wa.width == 800 && out_wa.height == 568);

    for (uint8_t i = 0; i < WORKSPACE_MAX; i++) {
        TEST_ASSERT(mgr.workspaces[i].window_count == 0);
        TEST_ASSERT(mgr.workspaces[i].tiling_mode == TILING_MODE_FLOAT);
    }

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 2. Window Assignment and Move */
static void test_workspace_window_assignment_and_move(void) {
    printf("[test_workspace] Running test_workspace_window_assignment_and_move...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Win1", 50, 50, 200, 150, 0, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Win2", 100, 100, 200, 150, 0, &win2) == 0);

    TEST_ASSERT(workspace_register_window(&mgr, win1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, win2, 2) == 0);

    TEST_ASSERT(workspace_get_window_workspace(&mgr, win1) == 0);
    TEST_ASSERT(workspace_get_window_workspace(&mgr, win2) == 2);
    TEST_ASSERT(mgr.workspaces[0].window_count == 1);
    TEST_ASSERT(mgr.workspaces[2].window_count == 1);

    /* Move win1 to workspace 1 */
    TEST_ASSERT(workspace_move_window(&mgr, win1, 1) == 0);
    TEST_ASSERT(workspace_get_window_workspace(&mgr, win1) == 1);
    TEST_ASSERT(mgr.workspaces[0].window_count == 0);
    TEST_ASSERT(mgr.workspaces[1].window_count == 1);

    /* Unregister win2 */
    TEST_ASSERT(workspace_unregister_window(&mgr, win2) == 0);
    TEST_ASSERT(mgr.workspaces[2].window_count == 0);

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 3. Workspace Switching and Window Visibility */
static void test_workspace_switching_and_visibility(void) {
    printf("[test_workspace] Running test_workspace_switching_and_visibility...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Win1", 50, 50, 200, 150, 0, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Win2", 100, 100, 200, 150, 0, &win2) == 0);

    TEST_ASSERT(workspace_register_window(&mgr, win1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, win2, 1) == 0);

    window_t *w1 = NULL, *w2 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win1, &w1) == 0);
    TEST_ASSERT(compositor_get_window(&comp, win2, &w2) == 0);

    /* On workspace 0: win1 visible, win2 hidden */
    TEST_ASSERT(w1->flags & WINDOW_FLAG_VISIBLE);
    TEST_ASSERT(!(w2->flags & WINDOW_FLAG_VISIBLE));

    /* Switch to workspace 1 */
    TEST_ASSERT(workspace_switch(&mgr, 1) == 0);
    TEST_ASSERT(workspace_get_active(&mgr) == 1);
    TEST_ASSERT(!(w1->flags & WINDOW_FLAG_VISIBLE));
    TEST_ASSERT(w2->flags & WINDOW_FLAG_VISIBLE);

    /* Next / Prev cycle */
    TEST_ASSERT(workspace_next(&mgr) == 0);
    TEST_ASSERT(workspace_get_active(&mgr) == 2);
    TEST_ASSERT(!(w1->flags & WINDOW_FLAG_VISIBLE));
    TEST_ASSERT(!(w2->flags & WINDOW_FLAG_VISIBLE));

    TEST_ASSERT(workspace_prev(&mgr) == 0);
    TEST_ASSERT(workspace_get_active(&mgr) == 1);
    TEST_ASSERT(w2->flags & WINDOW_FLAG_VISIBLE);

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 4. Sticky Window Behavior */
static void test_workspace_sticky_window_behavior(void) {
    printf("[test_workspace] Running test_workspace_sticky_window_behavior...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, NULL) == 0);

    uint32_t sticky_win = 0;
    TEST_ASSERT(compositor_create_window(&comp, "StickyApp", 20, 20, 150, 100, 0, &sticky_win) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, sticky_win, WORKSPACE_ALL) == 0);
    TEST_ASSERT(workspace_is_window_sticky(&mgr, sticky_win) == true);

    window_t *w = NULL;
    TEST_ASSERT(compositor_get_window(&comp, sticky_win, &w) == 0);

    /* Should remain visible across all 4 workspaces */
    for (uint8_t i = 0; i < WORKSPACE_MAX; i++) {
        TEST_ASSERT(workspace_switch(&mgr, i) == 0);
        TEST_ASSERT(w->flags & WINDOW_FLAG_VISIBLE);
    }

    /* Unset sticky */
    TEST_ASSERT(workspace_set_window_sticky(&mgr, sticky_win, false) == 0);
    TEST_ASSERT(workspace_is_window_sticky(&mgr, sticky_win) == false);

    /* Now moving to another workspace hides it */
    TEST_ASSERT(workspace_switch(&mgr, 0) == 0);
    /* Assigned workspace was 0, so visible on 0 */
    TEST_ASSERT(w->flags & WINDOW_FLAG_VISIBLE);
    TEST_ASSERT(workspace_switch(&mgr, 1) == 0);
    TEST_ASSERT(!(w->flags & WINDOW_FLAG_VISIBLE));

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 5. Window Snapping Edge and Corner Detection */
static void test_window_snapping_edge_detection(void) {
    printf("[test_workspace] Running test_window_snapping_edge_detection...\n");
    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 0, 800, 600);
    TEST_ASSERT(workspace_mgr_init(&mgr, NULL, &wa) == 0);

    /* Edges */
    TEST_ASSERT(workspace_detect_snap(&mgr, 10, 300) == SNAP_TARGET_LEFT_HALF);
    TEST_ASSERT(workspace_detect_snap(&mgr, 795, 300) == SNAP_TARGET_RIGHT_HALF);
    TEST_ASSERT(workspace_detect_snap(&mgr, 400, 5) == SNAP_TARGET_TOP_MAX);

    /* Corners */
    TEST_ASSERT(workspace_detect_snap(&mgr, 5, 5) == SNAP_TARGET_TOP_LEFT);
    TEST_ASSERT(workspace_detect_snap(&mgr, 795, 5) == SNAP_TARGET_TOP_RIGHT);
    TEST_ASSERT(workspace_detect_snap(&mgr, 5, 595) == SNAP_TARGET_BOTTOM_LEFT);
    TEST_ASSERT(workspace_detect_snap(&mgr, 795, 595) == SNAP_TARGET_BOTTOM_RIGHT);

    /* Center (no snap) */
    TEST_ASSERT(workspace_detect_snap(&mgr, 400, 300) == SNAP_TARGET_NONE);

    workspace_mgr_destroy(&mgr);
}

/* 6. Window Snapping Geometry Calculations */
static void test_window_snapping_geometry_calculation(void) {
    printf("[test_workspace] Running test_window_snapping_geometry_calculation...\n");
    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 32, 800, 568);
    TEST_ASSERT(workspace_mgr_init(&mgr, NULL, &wa) == 0);

    rect_t r;
    /* Left Half */
    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_LEFT_HALF, &r) == 0);
    TEST_ASSERT(r.x == 0 && r.y == 32 && r.width == 400 && r.height == 568);

    /* Right Half */
    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_RIGHT_HALF, &r) == 0);
    TEST_ASSERT(r.x == 400 && r.y == 32 && r.width == 400 && r.height == 568);

    /* Top Max */
    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_TOP_MAX, &r) == 0);
    TEST_ASSERT(r.x == 0 && r.y == 32 && r.width == 800 && r.height == 568);

    /* Quadrants */
    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_TOP_LEFT, &r) == 0);
    TEST_ASSERT(r.x == 0 && r.y == 32 && r.width == 400 && r.height == 284);

    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_TOP_RIGHT, &r) == 0);
    TEST_ASSERT(r.x == 400 && r.y == 32 && r.width == 400 && r.height == 284);

    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_BOTTOM_LEFT, &r) == 0);
    TEST_ASSERT(r.x == 0 && r.y == 316 && r.width == 400 && r.height == 284);

    TEST_ASSERT(workspace_calc_snap_rect(&mgr, SNAP_TARGET_BOTTOM_RIGHT, &r) == 0);
    TEST_ASSERT(r.x == 400 && r.y == 316 && r.width == 400 && r.height == 284);

    workspace_mgr_destroy(&mgr);
}

/* 7. Window Snapping Apply and Restore */
static void test_window_snapping_apply_and_restore(void) {
    printf("[test_workspace] Running test_window_snapping_apply_and_restore...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 0, 800, 600);
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, &wa) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Editor", 100, 100, 250, 200, 0, &win_id) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, win_id, 0) == 0);

    /* Snap to left half */
    TEST_ASSERT(workspace_apply_snap(&mgr, win_id, SNAP_TARGET_LEFT_HALF) == 0);

    window_t *w = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &w) == 0);
    TEST_ASSERT(w->bounds.x == 0 && w->bounds.y == 0 && w->bounds.width == 400 && w->bounds.height == 600);

    /* Restore snap */
    TEST_ASSERT(workspace_restore_snap(&mgr, win_id) == 0);
    TEST_ASSERT(w->bounds.x == 100 && w->bounds.y == 100 && w->bounds.width == 250 && w->bounds.height == 200);

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 8. Tiling Split Layouts (Vertical and Horizontal) */
static void test_tiling_split_and_grid_layouts(void) {
    printf("[test_workspace] Running test_tiling_split_and_grid_layouts...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 0, 800, 600);
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, &wa) == 0);

    uint32_t w1 = 0, w2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "W1", 10, 10, 100, 100, 0, &w1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "W2", 20, 20, 100, 100, 0, &w2) == 0);

    TEST_ASSERT(workspace_register_window(&mgr, w1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, w2, 0) == 0);

    /* Apply Split Vertical */
    TEST_ASSERT(workspace_set_tiling_mode(&mgr, 0, TILING_MODE_SPLIT_VERTICAL) == 0);
    TEST_ASSERT(workspace_apply_tiling_layout(&mgr, 0) == 0);

    window_t *win1 = NULL, *win2 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, w1, &win1) == 0);
    TEST_ASSERT(compositor_get_window(&comp, w2, &win2) == 0);

    /* Verify side-by-side positioning */
    TEST_ASSERT(win1->bounds.x < win2->bounds.x);
    TEST_ASSERT(win1->bounds.width > 300);
    TEST_ASSERT(win2->bounds.width > 300);

    /* Apply Split Horizontal */
    TEST_ASSERT(workspace_set_tiling_mode(&mgr, 0, TILING_MODE_SPLIT_HORIZONTAL) == 0);
    TEST_ASSERT(workspace_apply_tiling_layout(&mgr, 0) == 0);

    /* Verify top-and-bottom positioning */
    TEST_ASSERT(win1->bounds.y < win2->bounds.y);
    TEST_ASSERT(win1->bounds.height > 200);
    TEST_ASSERT(win2->bounds.height > 200);

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 9. Tiling Master-Stack Layout */
static void test_tiling_master_stack_layout(void) {
    printf("[test_workspace] Running test_tiling_master_stack_layout...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t mgr;
    rect_t wa = rect_make(0, 0, 800, 600);
    TEST_ASSERT(workspace_mgr_init(&mgr, &comp, &wa) == 0);

    uint32_t w1 = 0, w2 = 0, w3 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Master", 10, 10, 100, 100, 0, &w1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Stack1", 20, 20, 100, 100, 0, &w2) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Stack2", 30, 30, 100, 100, 0, &w3) == 0);

    TEST_ASSERT(workspace_register_window(&mgr, w1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, w2, 0) == 0);
    TEST_ASSERT(workspace_register_window(&mgr, w3, 0) == 0);

    TEST_ASSERT(workspace_set_tiling_mode(&mgr, 0, TILING_MODE_MASTER_STACK) == 0);
    TEST_ASSERT(workspace_apply_tiling_layout(&mgr, 0) == 0);

    window_t *win1 = NULL, *win2 = NULL, *win3 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, w1, &win1) == 0);
    TEST_ASSERT(compositor_get_window(&comp, w2, &win2) == 0);
    TEST_ASSERT(compositor_get_window(&comp, w3, &win3) == 0);

    /* Master should occupy ~55% width and full height */
    TEST_ASSERT(win1->bounds.width > 400);
    TEST_ASSERT(win1->bounds.height > 550);

    /* Stack windows should be to the right of master and stacked vertically */
    TEST_ASSERT(win2->bounds.x > win1->bounds.x);
    TEST_ASSERT(win3->bounds.x > win1->bounds.x);
    TEST_ASSERT(win2->bounds.y < win3->bounds.y);

    workspace_mgr_destroy(&mgr);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 10. Workspace Indicator Rendering & Hit Testing */
static void test_workspace_indicator_rendering_and_hit_test(void) {
    printf("[test_workspace] Running test_workspace_indicator_rendering_and_hit_test...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    workspace_mgr_t mgr;
    TEST_ASSERT(workspace_mgr_init(&mgr, NULL, NULL) == 0);

    rect_t strip = rect_make(100, 568, 200, 32);
    TEST_ASSERT(workspace_render_indicators(&mgr, &target, &strip, NULL) == 0);

    /* Hit testing */
    uint8_t hit_idx = 0xFF;
    TEST_ASSERT(workspace_hit_test_indicators(&mgr, &strip, 110, 580, &hit_idx) == 0);
    TEST_ASSERT(hit_idx == 0);

    TEST_ASSERT(workspace_hit_test_indicators(&mgr, &strip, 160, 580, &hit_idx) == 0);
    TEST_ASSERT(hit_idx == 1);

    TEST_ASSERT(workspace_hit_test_indicators(&mgr, &strip, 210, 580, &hit_idx) == 0);
    TEST_ASSERT(hit_idx == 2);

    TEST_ASSERT(workspace_hit_test_indicators(&mgr, &strip, 260, 580, &hit_idx) == 0);
    TEST_ASSERT(hit_idx == 3);

    /* Out of bounds */
    TEST_ASSERT(workspace_hit_test_indicators(&mgr, &strip, 50, 580, &hit_idx) == -ENOENT);

    /* Snap preview rendering */
    TEST_ASSERT(workspace_update_snap_preview(&mgr, 10, 10, true) == 0);
    TEST_ASSERT(mgr.show_snap_preview == true);
    TEST_ASSERT(workspace_render_snap_preview(&mgr, &target) == 0);

    workspace_mgr_destroy(&mgr);
    surface_destroy(&target);
}

int main(void) {
    printf("[test_workspace] Initializing test harness...\n");
    init_test_environment();

    test_workspace_mgr_init_and_defaults();
    test_workspace_window_assignment_and_move();
    test_workspace_switching_and_visibility();
    test_workspace_sticky_window_behavior();
    test_window_snapping_edge_detection();
    test_window_snapping_geometry_calculation();
    test_window_snapping_apply_and_restore();
    test_tiling_split_and_grid_layouts();
    test_tiling_master_stack_layout();
    test_workspace_indicator_rendering_and_hit_test();

    printf("[test_workspace] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
