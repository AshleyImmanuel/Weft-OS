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
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/mm/heap.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

void serial_puts(const char *str) {
    (void)str;
}

static uint8_t g_heap_pool[16 * 1024 * 1024]; /* 16 MiB heap for host test surfaces */

static void init_test_environment(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
}

/* 1. Compositor Initialization, Background Fill, and Theme Customization */
static void test_compositor_init_and_theme(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    damage_region_t target_dmg;
    TEST_ASSERT(damage_region_init(&target_dmg) == 0);

    input_pipeline_t pipe;
    TEST_ASSERT(input_pipeline_init(&pipe, 800, 600) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(NULL, &target, &target_dmg, &pipe) == -EINVAL);
    TEST_ASSERT(compositor_init(&comp, &target, &target_dmg, &pipe) == 0);

    TEST_ASSERT(comp.target_surface == &target);
    TEST_ASSERT(comp.target_damage == &target_dmg);
    TEST_ASSERT(comp.input_pipe == &pipe);
    TEST_ASSERT(comp.window_count == 0);
    TEST_ASSERT(comp.active_window_id == 0);
    TEST_ASSERT(comp.cursor_visible == true);
    TEST_ASSERT(comp.cursor_pos.x == 400);
    TEST_ASSERT(comp.cursor_pos.y == 300);

    /* Modify Background Color */
    TEST_ASSERT(compositor_set_background_color(&comp, COLOR_RED) == 0);
    TEST_ASSERT(comp.background_color == COLOR_RED);

    /* Customize Theme */
    window_theme_t custom_theme = comp.theme;
    custom_theme.titlebar_height = 30;
    custom_theme.border_width = 3;
    TEST_ASSERT(compositor_set_theme(&comp, &custom_theme) == 0);
    TEST_ASSERT(comp.theme.titlebar_height == 30);
    TEST_ASSERT(comp.theme.border_width == 3);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 2. Window Creation, Client Surface Allocation, and Backing Store Isolation */
static void test_window_creation_and_client_surface(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Terminal", 50, 50, 300, 200, WINDOW_FLAG_DECORATED, &win_id) == 0);
    TEST_ASSERT(win_id == 1);
    TEST_ASSERT(comp.window_count == 1);
    TEST_ASSERT(comp.active_window_id == 1);

    window_t *win = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &win) == 0);
    TEST_ASSERT(win != NULL);
    TEST_ASSERT(strcmp(win->title, "Terminal") == 0);
    TEST_ASSERT(win->bounds.x == 50 && win->bounds.y == 50);
    TEST_ASSERT(win->bounds.width == 300 && win->bounds.height == 200);

    /* Verify client bounds considering 2px border and 24px titlebar */
    TEST_ASSERT(win->client_bounds.x == 52);
    TEST_ASSERT(win->client_bounds.y == 50 + 2 + 24);
    TEST_ASSERT(win->client_bounds.width == 300 - 4);
    TEST_ASSERT(win->client_bounds.height == 200 - 4 - 24);

    /* Verify isolated client surface exists and matches dimensions */
    TEST_ASSERT(win->client_surface.width == (uint32_t)win->client_bounds.width);
    TEST_ASSERT(win->client_surface.height == (uint32_t)win->client_bounds.height);
    TEST_ASSERT(win->client_surface.pixels != NULL);

    /* Destroy window */
    TEST_ASSERT(compositor_destroy_window(&comp, win_id) == 0);
    TEST_ASSERT(comp.window_count == 0);
    TEST_ASSERT(comp.active_window_id == 0);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 3. Window Movement, Coordinate Translation, and Bounds Synchronization */
static void test_window_movement_and_bounds_sync(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    input_pipeline_t pipe;
    TEST_ASSERT(input_pipeline_init(&pipe, 800, 600) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, &pipe) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Editor", 100, 100, 200, 150, WINDOW_FLAG_DECORATED, &win_id) == 0);

    window_t *win = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &win) == 0);

    int32_t orig_client_x = win->client_bounds.x;
    int32_t orig_client_y = win->client_bounds.y;

    /* Move window */
    TEST_ASSERT(compositor_move_window(&comp, win_id, 150, 220) == 0);
    TEST_ASSERT(win->bounds.x == 150);
    TEST_ASSERT(win->bounds.y == 220);
    TEST_ASSERT(win->client_bounds.x == orig_client_x + 50);
    TEST_ASSERT(win->client_bounds.y == orig_client_y + 120);

    /* Verify input pipeline surface bounds updated */
    uint32_t hit = input_pipeline_hit_test(&pipe, 160, 230);
    TEST_ASSERT(hit == win_id);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 4. Window Resize and Dynamic Backing Store Reallocation */
static void test_window_resize(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Browser", 50, 50, 200, 150, WINDOW_FLAG_DECORATED, &win_id) == 0);

    window_t *win = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &win) == 0);

    /* Resize window to larger geometry */
    TEST_ASSERT(compositor_resize_window(&comp, win_id, 400, 300) == 0);
    TEST_ASSERT(win->bounds.width == 400);
    TEST_ASSERT(win->bounds.height == 300);
    TEST_ASSERT(win->client_bounds.width == 400 - 4);
    TEST_ASSERT(win->client_bounds.height == 300 - 4 - 24);

    /* Verify client surface adjusted */
    TEST_ASSERT(win->client_surface.width == (uint32_t)win->client_bounds.width);
    TEST_ASSERT(win->client_surface.height == (uint32_t)win->client_bounds.height);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 5. Window Minimize, Maximize, and Restore Lifecycles */
static void test_window_minimize_maximize_restore(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "App", 60, 80, 250, 180, WINDOW_FLAG_DECORATED, &win_id) == 0);

    window_t *win = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &win) == 0);

    /* Maximize */
    TEST_ASSERT(compositor_maximize_window(&comp, win_id) == 0);
    TEST_ASSERT(win->flags & WINDOW_FLAG_MAXIMIZED);
    TEST_ASSERT(win->bounds.x == 0 && win->bounds.y == 0);
    TEST_ASSERT(win->bounds.width == 800 && win->bounds.height == 600);
    TEST_ASSERT(win->saved_bounds.x == 60 && win->saved_bounds.y == 80);

    /* Minimize */
    TEST_ASSERT(compositor_minimize_window(&comp, win_id) == 0);
    TEST_ASSERT(win->flags & WINDOW_FLAG_MINIMIZED);
    TEST_ASSERT(!(win->flags & WINDOW_FLAG_VISIBLE));

    /* Restore */
    TEST_ASSERT(compositor_restore_window(&comp, win_id) == 0);
    TEST_ASSERT(!(win->flags & WINDOW_FLAG_MINIMIZED));
    TEST_ASSERT(!(win->flags & WINDOW_FLAG_MAXIMIZED));
    TEST_ASSERT(win->flags & WINDOW_FLAG_VISIBLE);
    TEST_ASSERT(win->bounds.x == 60 && win->bounds.y == 80);
    TEST_ASSERT(win->bounds.width == 250 && win->bounds.height == 180);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 6. Z-Order Stacking Hierarchy, Raising, and Lowering */
static void test_z_order_stacking_and_focus(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t id1 = 0, id2 = 0, id3 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Win1", 10, 10, 100, 100, WINDOW_FLAG_DECORATED, &id1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Win2", 20, 20, 100, 100, WINDOW_FLAG_DECORATED, &id2) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Win3", 30, 30, 100, 100, WINDOW_FLAG_DECORATED, &id3) == 0);

    TEST_ASSERT(comp.window_count == 3);
    TEST_ASSERT(comp.window_ids_z[0] == id1);
    TEST_ASSERT(comp.window_ids_z[1] == id2);
    TEST_ASSERT(comp.window_ids_z[2] == id3);
    TEST_ASSERT(comp.active_window_id == id3);

    /* Lower id3 to bottom */
    TEST_ASSERT(compositor_lower_to_bottom(&comp, id3) == 0);
    TEST_ASSERT(comp.window_ids_z[0] == id3);
    TEST_ASSERT(comp.window_ids_z[1] == id1);
    TEST_ASSERT(comp.window_ids_z[2] == id2);

    /* Raise id1 to top */
    TEST_ASSERT(compositor_raise_to_top(&comp, id1) == 0);
    TEST_ASSERT(comp.window_ids_z[0] == id3);
    TEST_ASSERT(comp.window_ids_z[1] == id2);
    TEST_ASSERT(comp.window_ids_z[2] == id1);
    TEST_ASSERT(comp.active_window_id == id1);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 7. Comprehensive Window Region Hit-Testing */
static void test_window_hit_testing(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win_id = 0;
    /* Window at (100, 100) with size 200x150, titlebar height 24, border 2 */
    TEST_ASSERT(compositor_create_window(&comp, "TestHit", 100, 100, 200, 150, WINDOW_FLAG_DECORATED, &win_id) == 0);

    uint32_t hit_id = 0;
    int hit_type = WINDOW_HIT_NONE;

    /* 1. Outside Window */
    TEST_ASSERT(compositor_hit_test(&comp, 50, 50, &hit_id, &hit_type) == -ENOENT);
    TEST_ASSERT(hit_id == 0 && hit_type == WINDOW_HIT_NONE);

    /* 2. Titlebar Middle */
    TEST_ASSERT(compositor_hit_test(&comp, 150, 110, &hit_id, &hit_type) == 0);
    TEST_ASSERT(hit_id == win_id);
    TEST_ASSERT(hit_type == WINDOW_HIT_TITLEBAR);

    /* 3. Close Button (top-right of titlebar: x approx 100+200-2-18 = 280, y approx 100+2+3 = 105) */
    TEST_ASSERT(compositor_hit_test(&comp, 285, 110, &hit_id, &hit_type) == 0);
    TEST_ASSERT(hit_id == win_id);
    TEST_ASSERT(hit_type == WINDOW_HIT_CLOSE);

    /* 4. Client Area */
    TEST_ASSERT(compositor_hit_test(&comp, 150, 160, &hit_id, &hit_type) == 0);
    TEST_ASSERT(hit_id == win_id);
    TEST_ASSERT(hit_type == WINDOW_HIT_CLIENT);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 8. Interactive Window Dragging and UI Event Pipeline Dispatch */
static void test_input_pipeline_integration_and_dragging(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    input_pipeline_t pipe;
    TEST_ASSERT(input_pipeline_init(&pipe, 800, 600) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, &pipe) == 0);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Draggable", 100, 100, 200, 150, WINDOW_FLAG_DECORATED, &win_id) == 0);

    /* 1. Mouse Down on Titlebar -> Start Drag */
    ui_event_t ev_down;
    memset(&ev_down, 0, sizeof(ev_down));
    ev_down.type = UI_EV_MOUSE_DOWN;
    ev_down.mouse.x = 150;
    ev_down.mouse.y = 110;
    ev_down.mouse.button = MOUSE_BTN_LEFT;

    TEST_ASSERT(compositor_handle_ui_event(&comp, &ev_down) == 0);
    TEST_ASSERT(comp.is_dragging == true);
    TEST_ASSERT(comp.drag_window_id == win_id);
    TEST_ASSERT(comp.drag_offset_x == 50); /* 150 - 100 */
    TEST_ASSERT(comp.drag_offset_y == 10); /* 110 - 100 */

    /* 2. Mouse Move -> Window Moves with Cursor */
    ui_event_t ev_move;
    memset(&ev_move, 0, sizeof(ev_move));
    ev_move.type = UI_EV_MOUSE_MOVE;
    ev_move.mouse.x = 180;
    ev_move.mouse.y = 130;

    TEST_ASSERT(compositor_handle_ui_event(&comp, &ev_move) == 0);
    window_t *win = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &win) == 0);
    TEST_ASSERT(win->bounds.x == 180 - 50); /* 130 */
    TEST_ASSERT(win->bounds.y == 130 - 10); /* 120 */

    /* 3. Mouse Up -> Release Drag */
    ui_event_t ev_up;
    memset(&ev_up, 0, sizeof(ev_up));
    ev_up.type = UI_EV_MOUSE_UP;
    ev_up.mouse.x = 180;
    ev_up.mouse.y = 130;
    ev_up.mouse.button = MOUSE_BTN_LEFT;

    TEST_ASSERT(compositor_handle_ui_event(&comp, &ev_up) == 0);
    TEST_ASSERT(comp.is_dragging == false);
    TEST_ASSERT(comp.drag_window_id == 0);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 9. Multi-Window Composition, Overlap Blitting, and Z-Order Integrity */
static void test_multi_surface_composition_and_overlap(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);
    compositor_set_background_color(&comp, COLOR_BLACK);

    /* Create Window 1 (Red Client) at (50, 50, 200, 200) */
    uint32_t id1 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "WinRed", 50, 50, 200, 200, WINDOW_FLAG_DECORATED, &id1) == 0);
    window_t *w1 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, id1, &w1) == 0);
    surface_clear(&w1->client_surface, COLOR_RED);

    /* Create Window 2 (Blue Client) at (150, 150, 200, 200) partially overlapping Window 1 */
    uint32_t id2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "WinBlue", 150, 150, 200, 200, WINDOW_FLAG_DECORATED, &id2) == 0);
    window_t *w2 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, id2, &w2) == 0);
    surface_clear(&w2->client_surface, COLOR_BLUE);

    /* Turn off cursor during pixel sampling */
    comp.cursor_visible = false;

    /* Execute Full Composition */
    TEST_ASSERT(compositor_compose(&comp) == 0);

    /* 1. Desktop background area outside both windows (e.g. 10, 10) must be BLACK */
    color_t c_bg = surface_get_pixel(&target, 10, 10);
    TEST_ASSERT((c_bg & 0x00FFFFFF) == 0x000000);

    /* 2. Client area of Window 1 only (e.g. 100, 100) must be RED */
    color_t c_w1 = surface_get_pixel(&target, 100, 100);
    TEST_ASSERT((c_w1 & 0x00FFFFFF) == 0xFF0000);

    /* 3. Overlap area covered by Window 2 (e.g. 200, 200) must be BLUE (Window 2 is top) */
    color_t c_overlap = surface_get_pixel(&target, 200, 200);
    TEST_ASSERT((c_overlap & 0x00FFFFFF) == 0x0000FF);

    /* 4. Telemetry Verification */
    compositor_stats_t stats;
    TEST_ASSERT(compositor_get_stats(&comp, &stats) == 0);
    TEST_ASSERT(stats.frames_composited == 1);
    TEST_ASSERT(stats.windows_drawn == 2);
    TEST_ASSERT(stats.pixels_blitted > 0);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 10. Damage-Driven Incremental Composition and Software Cursor Overlay */
static void test_damage_driven_composition_and_cursor(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    damage_region_t target_dmg;
    TEST_ASSERT(damage_region_init(&target_dmg) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, &target_dmg, NULL) == 0);
    compositor_set_background_color(&comp, COLOR_BLACK);

    uint32_t win_id = 0;
    TEST_ASSERT(compositor_create_window(&comp, "DamagedWin", 100, 100, 200, 150, WINDOW_FLAG_DECORATED, &win_id) == 0);

    /* Position cursor at (10, 10) */
    TEST_ASSERT(compositor_set_cursor(&comp, 10, 10, true) == 0);

    /* Initial full compose */
    TEST_ASSERT(compositor_compose(&comp) == 0);

    /* Verify cursor rendered at (10, 10) */
    color_t c_cursor = surface_get_pixel(&target, 10, 10);
    TEST_ASSERT((c_cursor & 0x00FFFFFF) == 0xFFFFFF);

    /* Report partial damage on window client area */
    rect_t sub_damage = rect_make(10, 10, 20, 20);
    TEST_ASSERT(compositor_damage_window(&comp, win_id, &sub_damage) == 0);

    /* Target damage region should now be non-empty */
    TEST_ASSERT(!damage_region_is_empty(&target_dmg));

    /* Reset telemetry */
    compositor_reset_stats(&comp);

    /* Execute incremental composition */
    TEST_ASSERT(compositor_compose(&comp) == 0);

    /* Verify telemetry indicates incremental processing */
    compositor_stats_t stats;
    TEST_ASSERT(compositor_get_stats(&comp, &stats) == 0);
    TEST_ASSERT(stats.frames_composited == 1);
    TEST_ASSERT(stats.dirty_rects_processed >= 1);
    TEST_ASSERT(damage_region_is_empty(&target_dmg));

    compositor_destroy(&comp);
    surface_destroy(&target);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    init_test_environment();

    printf("=== Starting Phase G05 Compositor & Window Surface Tests ===\n");
    test_compositor_init_and_theme();
    printf("[PASS] test_compositor_init_and_theme\n");
    test_window_creation_and_client_surface();
    printf("[PASS] test_window_creation_and_client_surface\n");
    test_window_movement_and_bounds_sync();
    printf("[PASS] test_window_movement_and_bounds_sync\n");
    test_window_resize();
    printf("[PASS] test_window_resize\n");
    test_window_minimize_maximize_restore();
    printf("[PASS] test_window_minimize_maximize_restore\n");
    test_z_order_stacking_and_focus();
    printf("[PASS] test_z_order_stacking_and_focus\n");
    test_window_hit_testing();
    printf("[PASS] test_window_hit_testing\n");
    test_input_pipeline_integration_and_dragging();
    printf("[PASS] test_input_pipeline_integration_and_dragging\n");
    test_multi_surface_composition_and_overlap();
    printf("[PASS] test_multi_surface_composition_and_overlap\n");
    test_damage_driven_composition_and_cursor();
    printf("[PASS] test_damage_driven_composition_and_cursor\n");
    printf("=== All Phase G05 Compositor & Window Surface Tests Passed Successfully ===\n");

    return 0;
}
