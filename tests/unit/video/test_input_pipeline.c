#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/drivers/vinput.h"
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

static uint8_t g_heap_pool[1024 * 1024];

static void init_test_environment(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
}

/* 1. Pipeline Initialization and Screen Geometry Clamping */
static void test_pipeline_init_and_screen_bounds(void) {
    input_pipeline_t pipe;
    TEST_ASSERT(input_pipeline_init(NULL, 1024, 768) == -EINVAL);
    TEST_ASSERT(input_pipeline_init(&pipe, 800, 600) == 0);

    TEST_ASSERT(pipe.screen_width == 800);
    TEST_ASSERT(pipe.screen_height == 600);
    TEST_ASSERT(pipe.pointer.x == 400);
    TEST_ASSERT(pipe.pointer.y == 300);
    TEST_ASSERT(pipe.pointer.buttons == 0);
    TEST_ASSERT(pipe.pointer.wheel == 0);
    TEST_ASSERT(pipe.modifiers == MOD_FLAG_NONE);
    TEST_ASSERT(pipe.focus_surface_id == 0);
    TEST_ASSERT(pipe.hover_surface_id == 0);
    TEST_ASSERT(pipe.has_grab == false);
    TEST_ASSERT(pipe.surface_count == 0);
    TEST_ASSERT(pipe.queue_count == 0);

    /* Resize screen and clamp pointer */
    pipe.pointer.x = 750;
    pipe.pointer.y = 550;
    TEST_ASSERT(input_pipeline_set_screen_size(&pipe, 640, 480) == 0);
    TEST_ASSERT(pipe.screen_width == 640);
    TEST_ASSERT(pipe.screen_height == 480);
    TEST_ASSERT(pipe.pointer.x == 639);
    TEST_ASSERT(pipe.pointer.y == 479);

    /* Invalid resize */
    TEST_ASSERT(input_pipeline_set_screen_size(&pipe, 0, 480) == -EINVAL);

    printf("[PASS] test_pipeline_init_and_screen_bounds\n");
}

/* 2. Key Translation and Modifier Evaluation */
static void test_key_translation_and_modifiers(void) {
    /* Lowercase letters */
    TEST_ASSERT(input_pipeline_translate_key(KEY_A, MOD_FLAG_NONE) == 'a');
    TEST_ASSERT(input_pipeline_translate_key(KEY_Z, MOD_FLAG_NONE) == 'z');

    /* Uppercase with Shift */
    TEST_ASSERT(input_pipeline_translate_key(KEY_A, MOD_FLAG_SHIFT) == 'A');
    TEST_ASSERT(input_pipeline_translate_key(KEY_M, MOD_FLAG_SHIFT) == 'M');

    /* Uppercase with CapsLock */
    TEST_ASSERT(input_pipeline_translate_key(KEY_A, MOD_FLAG_CAPS) == 'A');

    /* Shift + CapsLock cancels to lowercase */
    TEST_ASSERT(input_pipeline_translate_key(KEY_A, MOD_FLAG_SHIFT | MOD_FLAG_CAPS) == 'a');

    /* Number row: normal vs shifted */
    TEST_ASSERT(input_pipeline_translate_key(KEY_1, MOD_FLAG_NONE) == '1');
    TEST_ASSERT(input_pipeline_translate_key(KEY_1, MOD_FLAG_SHIFT) == '!');
    TEST_ASSERT(input_pipeline_translate_key(KEY_2, MOD_FLAG_SHIFT) == '@');
    TEST_ASSERT(input_pipeline_translate_key(KEY_3, MOD_FLAG_SHIFT) == '#');
    TEST_ASSERT(input_pipeline_translate_key(KEY_4, MOD_FLAG_SHIFT) == '$');
    TEST_ASSERT(input_pipeline_translate_key(KEY_5, MOD_FLAG_SHIFT) == '%');
    TEST_ASSERT(input_pipeline_translate_key(KEY_0, MOD_FLAG_SHIFT) == ')');

    /* Punctuation and control characters */
    TEST_ASSERT(input_pipeline_translate_key(KEY_SPACE, MOD_FLAG_NONE) == ' ');
    TEST_ASSERT(input_pipeline_translate_key(KEY_ENTER, MOD_FLAG_NONE) == '\n');
    TEST_ASSERT(input_pipeline_translate_key(KEY_TAB, MOD_FLAG_NONE) == '\t');
    TEST_ASSERT(input_pipeline_translate_key(KEY_BACKSPACE, MOD_FLAG_NONE) == '\b');
    TEST_ASSERT(input_pipeline_translate_key(KEY_ESC, MOD_FLAG_NONE) == 27);
    TEST_ASSERT(input_pipeline_translate_key(KEY_SLASH, MOD_FLAG_NONE) == '/');
    TEST_ASSERT(input_pipeline_translate_key(KEY_SLASH, MOD_FLAG_SHIFT) == '?');

    /* Non-character keys return 0 */
    TEST_ASSERT(input_pipeline_translate_key(KEY_F1, MOD_FLAG_NONE) == 0);
    TEST_ASSERT(input_pipeline_translate_key(KEY_UP, MOD_FLAG_NONE) == 0);
    TEST_ASSERT(input_pipeline_translate_key(KEY_LEFTCTRL, MOD_FLAG_NONE) == 0);

    printf("[PASS] test_key_translation_and_modifiers\n");
}

/* 3. Keyboard Event Posting & Character Generation */
static void test_keyboard_event_posting_and_char_generation(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);

    input_pipeline_set_focus(&pipe, 101);
    /* Flush focus events */
    ui_event_t ev;
    while (input_pipeline_poll_event(&pipe, &ev) == 0);

    /* Post Left Shift press */
    TEST_ASSERT(input_pipeline_post_key(&pipe, KEY_LEFTSHIFT, KEY_STATE_PRESS, 1000) == 0);
    TEST_ASSERT((pipe.modifiers & MOD_FLAG_SHIFT) != 0);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_KEY_DOWN);
    TEST_ASSERT(ev.key.keycode == KEY_LEFTSHIFT);
    TEST_ASSERT(ev.target_surface_id == 101);

    /* Post 'A' key press while shift is active */
    TEST_ASSERT(input_pipeline_post_key(&pipe, KEY_A, KEY_STATE_PRESS, 1010) == 0);

    /* First event must be UI_EV_KEY_DOWN */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_KEY_DOWN);
    TEST_ASSERT(ev.key.keycode == KEY_A);

    /* Second event must be UI_EV_CHAR with codepoint 'A' */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_CHAR);
    TEST_ASSERT(ev.key.keycode == KEY_A);
    TEST_ASSERT(ev.key.codepoint == 'A');

    /* Release 'A' */
    TEST_ASSERT(input_pipeline_post_key(&pipe, KEY_A, KEY_STATE_RELEASE, 1020) == 0);
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_KEY_UP);
    TEST_ASSERT(ev.key.keycode == KEY_A);

    /* Release Left Shift */
    TEST_ASSERT(input_pipeline_post_key(&pipe, KEY_LEFTSHIFT, KEY_STATE_RELEASE, 1030) == 0);
    TEST_ASSERT((pipe.modifiers & MOD_FLAG_SHIFT) == 0);
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_KEY_UP);
    TEST_ASSERT(ev.key.keycode == KEY_LEFTSHIFT);

    /* Verify no remaining events */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == -EAGAIN);

    printf("[PASS] test_keyboard_event_posting_and_char_generation\n");
}

/* 4. Pointer Motion, Wheel, and Display Bounds Clamping */
static void test_pointer_motion_and_display_clamping(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600); /* Center is (400, 300) */

    /* Move within bounds */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, 50, -100, 0, 2000) == 0);
    TEST_ASSERT(pipe.pointer.x == 450);
    TEST_ASSERT(pipe.pointer.y == 200);

    ui_event_t ev;
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_MOVE);
    TEST_ASSERT(ev.mouse.x == 450);
    TEST_ASSERT(ev.mouse.y == 200);
    TEST_ASSERT(ev.mouse.dx == 50);
    TEST_ASSERT(ev.mouse.dy == -100);

    /* Test clamping to positive bounds */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, 2000, 2000, 0, 2010) == 0);
    TEST_ASSERT(pipe.pointer.x == 799);
    TEST_ASSERT(pipe.pointer.y == 599);

    /* Test clamping to negative bounds */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, -3000, -3000, 0, 2020) == 0);
    TEST_ASSERT(pipe.pointer.x == 0);
    TEST_ASSERT(pipe.pointer.y == 0);

    /* Drain queue */
    while (input_pipeline_poll_event(&pipe, &ev) == 0);

    /* Test Mouse Wheel delta */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, 0, 0, 3, 2030) == 0);
    TEST_ASSERT(pipe.pointer.wheel == 3);

    /* Should produce both move and wheel events */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_MOVE);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_WHEEL);
    TEST_ASSERT(ev.mouse.wheel_delta == 3);

    printf("[PASS] test_pointer_motion_and_display_clamping\n");
}

/* 5. Surface Registration and Hit-Testing */
static void test_surface_registration_and_hit_testing(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 1024, 768);

    /* Register surface 10: [0, 0, 200, 200], z = 1 */
    rect_t r1 = rect_make(0, 0, 200, 200);
    TEST_ASSERT(input_pipeline_register_surface(&pipe, 10, &r1, 1) == 0);

    /* Register surface 20: [100, 100, 200, 200], z = 2 */
    rect_t r2 = rect_make(100, 100, 200, 200);
    TEST_ASSERT(input_pipeline_register_surface(&pipe, 20, &r2, 2) == 0);

    /* Register surface 30: [50, 50, 60, 60], z = 3 */
    rect_t r3 = rect_make(50, 50, 60, 60);
    TEST_ASSERT(input_pipeline_register_surface(&pipe, 30, &r3, 3) == 0);

    TEST_ASSERT(pipe.surface_count == 3);

    /* Point in surface 10 only */
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 10, 10) == 10);

    /* Point in overlap of 10 and 30 -> 30 has higher z-order */
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 60, 60) == 30);

    /* Point in overlap of 10 and 20 -> 20 has higher z-order */
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 150, 150) == 20);

    /* Point outside all surfaces */
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 500, 500) == 0);

    /* Update surface 10 bounds */
    rect_t r1_new = rect_make(450, 450, 100, 100);
    TEST_ASSERT(input_pipeline_update_surface_bounds(&pipe, 10, &r1_new) == 0);
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 500, 500) == 10);
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 10, 10) == 0);

    /* Unregister surface 30 */
    TEST_ASSERT(input_pipeline_unregister_surface(&pipe, 30) == 0);
    TEST_ASSERT(pipe.surface_count == 2);
    TEST_ASSERT(input_pipeline_hit_test(&pipe, 60, 60) == 0);

    printf("[PASS] test_surface_registration_and_hit_testing\n");
}

/* 6. Focus Management and Focus Transition Events */
static void test_focus_management_and_events(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);

    /* Initial focus is 0 */
    TEST_ASSERT(input_pipeline_get_focus(&pipe) == 0);

    /* Set focus to surface 1 */
    TEST_ASSERT(input_pipeline_set_focus(&pipe, 1) == 0);
    TEST_ASSERT(input_pipeline_get_focus(&pipe) == 1);

    ui_event_t ev;
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_FOCUS_GAINED);
    TEST_ASSERT(ev.target_surface_id == 1);

    /* Switch focus to surface 2 */
    TEST_ASSERT(input_pipeline_set_focus(&pipe, 2) == 0);
    TEST_ASSERT(input_pipeline_get_focus(&pipe) == 2);

    /* First event: surface 1 lost focus */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_FOCUS_LOST);
    TEST_ASSERT(ev.target_surface_id == 1);

    /* Second event: surface 2 gained focus */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_FOCUS_GAINED);
    TEST_ASSERT(ev.target_surface_id == 2);

    /* Setting same focus produces no redundant events */
    TEST_ASSERT(input_pipeline_set_focus(&pipe, 2) == 0);
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == -EAGAIN);

    printf("[PASS] test_focus_management_and_events\n");
}

/* 7. Mouse Click Auto-Focus Transition */
static void test_mouse_click_auto_focus(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);

    rect_t r1 = rect_make(50, 50, 100, 100);
    rect_t r2 = rect_make(200, 50, 100, 100);
    TEST_ASSERT(input_pipeline_register_surface(&pipe, 1, &r1, 1) == 0);
    TEST_ASSERT(input_pipeline_register_surface(&pipe, 2, &r2, 1) == 0);

    /* Surface 1 starts with focus */
    input_pipeline_set_focus(&pipe, 1);
    ui_event_t ev;
    while (input_pipeline_poll_event(&pipe, &ev) == 0);

    /* Move pointer over surface 2 at (250, 100) */
    pipe.pointer.x = 250;
    pipe.pointer.y = 100;

    /* Click left mouse button */
    TEST_ASSERT(input_pipeline_post_mouse_button(&pipe, MOUSE_BTN_LEFT, KEY_STATE_PRESS, 3000) == 0);
    TEST_ASSERT((pipe.pointer.buttons & MOUSE_BTN_LEFT) != 0);

    /* Focus must automatically switch to surface 2! */
    TEST_ASSERT(input_pipeline_get_focus(&pipe) == 2);

    /* Events generated: 1 lost, 2 gained, mouse down on 2 */
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_FOCUS_LOST);
    TEST_ASSERT(ev.target_surface_id == 1);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_FOCUS_GAINED);
    TEST_ASSERT(ev.target_surface_id == 2);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_DOWN);
    TEST_ASSERT(ev.target_surface_id == 2);
    TEST_ASSERT(ev.mouse.button == MOUSE_BTN_LEFT);

    /* Release button */
    TEST_ASSERT(input_pipeline_post_mouse_button(&pipe, MOUSE_BTN_LEFT, KEY_STATE_RELEASE, 3010) == 0);
    TEST_ASSERT((pipe.pointer.buttons & MOUSE_BTN_LEFT) == 0);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_UP);
    TEST_ASSERT(ev.target_surface_id == 2);

    printf("[PASS] test_mouse_click_auto_focus\n");
}

/* 8. Pointer Grab and Continuous Event Capture */
static void test_pointer_grab_and_release(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);

    rect_t r1 = rect_make(0, 0, 100, 100);
    rect_t r2 = rect_make(200, 200, 100, 100);
    input_pipeline_register_surface(&pipe, 1, &r1, 1);
    input_pipeline_register_surface(&pipe, 2, &r2, 1);

    /* Pointer is at (50, 50) over surface 1 */
    pipe.pointer.x = 50;
    pipe.pointer.y = 50;

    /* Surface 1 grabs pointer (e.g. window dragging) */
    TEST_ASSERT(input_pipeline_grab_pointer(&pipe, 1) == 0);
    TEST_ASSERT(pipe.has_grab == true);
    TEST_ASSERT(pipe.grab_surface_id == 1);

    /* Move pointer to (250, 250) which is inside surface 2 */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, 200, 200, 0, 4000) == 0);

    ui_event_t ev;
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_MOVE);
    /* Target must still be surface 1 due to grab! */
    TEST_ASSERT(ev.target_surface_id == 1);
    TEST_ASSERT(ev.mouse.x == 250);
    TEST_ASSERT(ev.mouse.y == 250);

    /* Release pointer grab */
    TEST_ASSERT(input_pipeline_ungrab_pointer(&pipe) == 0);
    TEST_ASSERT(pipe.has_grab == false);

    /* Move pointer slightly inside surface 2 */
    TEST_ASSERT(input_pipeline_post_mouse_motion(&pipe, 5, 5, 0, 4010) == 0);
    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    /* Target must now resolve to surface 2! */
    TEST_ASSERT(ev.target_surface_id == 2);

    printf("[PASS] test_pointer_grab_and_release\n");
}

/* 9. Raw Low-Level Event Ingestion */
static void test_raw_hardware_event_ingestion(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);
    input_pipeline_set_focus(&pipe, 5);

    ui_event_t ev;
    while (input_pipeline_poll_event(&pipe, &ev) == 0);

    /* 1. Low-level keyboard event */
    input_event_t raw_key;
    raw_key.timestamp_ms = 5000;
    raw_key.type = INPUT_EV_KEY;
    raw_key.code = KEY_C;
    raw_key.value = KEY_STATE_PRESS;
    raw_key.flags = 0;
    TEST_ASSERT(input_pipeline_process_raw_event(&pipe, &raw_key) == 0);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_KEY_DOWN);
    TEST_ASSERT(ev.key.keycode == KEY_C);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_CHAR);
    TEST_ASSERT(ev.key.codepoint == 'c');

    /* 2. Low-level mouse motion (REL_X, REL_Y) */
    input_event_t raw_rel_x;
    raw_rel_x.timestamp_ms = 5010;
    raw_rel_x.type = INPUT_EV_REL;
    raw_rel_x.code = REL_X;
    raw_rel_x.value = 25;
    TEST_ASSERT(input_pipeline_process_raw_event(&pipe, &raw_rel_x) == 0);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_MOVE);
    TEST_ASSERT(ev.mouse.dx == 25);

    /* 3. Low-level mouse button (BTN_LEFT) */
    input_event_t raw_btn;
    raw_btn.timestamp_ms = 5020;
    raw_btn.type = INPUT_EV_KEY;
    raw_btn.code = BTN_LEFT;
    raw_btn.value = KEY_STATE_PRESS;
    TEST_ASSERT(input_pipeline_process_raw_event(&pipe, &raw_btn) == 0);

    TEST_ASSERT(input_pipeline_poll_event(&pipe, &ev) == 0);
    TEST_ASSERT(ev.type == UI_EV_MOUSE_DOWN);
    TEST_ASSERT(ev.mouse.button == MOUSE_BTN_LEFT);

    printf("[PASS] test_raw_hardware_event_ingestion\n");
}

/* 10. Queue Saturation, Drop Telemetry, and Non-Blocking Invariant */
static void test_queue_overflow_and_telemetry(void) {
    input_pipeline_t pipe;
    input_pipeline_init(&pipe, 800, 600);

    /* Queue capacity is 64. Post 100 events to trigger overflow dropping */
    for (int i = 0; i < 100; i++) {
        TEST_ASSERT(input_pipeline_post_key(&pipe, KEY_A, KEY_STATE_PRESS, 6000 + i) == 0);
    }

    input_pipeline_stats_t stats;
    TEST_ASSERT(input_pipeline_get_stats(&pipe, &stats) == 0);
    TEST_ASSERT(stats.events_processed == 100);
    TEST_ASSERT(stats.events_dispatched == 200); /* KEY_DOWN + CHAR = 2 per press */
    TEST_ASSERT(stats.events_dropped > 0);

    /* Verify queue count is bounded at capacity (64) */
    TEST_ASSERT(input_pipeline_pending_events(&pipe) == INPUT_PIPELINE_QUEUE_CAPACITY);

    /* Drain all events and verify queue becomes empty */
    ui_event_t ev;
    size_t polled = 0;
    while (input_pipeline_poll_event(&pipe, &ev) == 0) {
        polled++;
    }
    TEST_ASSERT(polled == INPUT_PIPELINE_QUEUE_CAPACITY);
    TEST_ASSERT(input_pipeline_pending_events(&pipe) == 0);

    /* Reset telemetry */
    TEST_ASSERT(input_pipeline_reset_stats(&pipe) == 0);
    TEST_ASSERT(input_pipeline_get_stats(&pipe, &stats) == 0);
    TEST_ASSERT(stats.events_processed == 0);
    TEST_ASSERT(stats.events_dropped == 0);

    printf("[PASS] test_queue_overflow_and_telemetry\n");
}

int main(void) {
    printf("=== Starting Phase G04 Input Pipeline & Event Dispatch Tests ===\n");
    init_test_environment();

    test_pipeline_init_and_screen_bounds();
    test_key_translation_and_modifiers();
    test_keyboard_event_posting_and_char_generation();
    test_pointer_motion_and_display_clamping();
    test_surface_registration_and_hit_testing();
    test_focus_management_and_events();
    test_mouse_click_auto_focus();
    test_pointer_grab_and_release();
    test_raw_hardware_event_ingestion();
    test_queue_overflow_and_telemetry();

    printf("=== All Phase G04 Input Pipeline & Event Dispatch Tests Passed Successfully ===\n");
    return 0;
}
