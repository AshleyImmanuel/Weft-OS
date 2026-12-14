#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/ipc.h"
#include "zefite/identity.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/video/winproto.h"
#include "zefite/video/compositor_service.h"
#include "zefite/video/winclient.h"
#include "zefite/video/app_manifest.h"
#include "zefite/video/app_launch.h"
#include "zefite/video/shell.h"
#include "zefite/video/accessories.h"
#include "zefite/video/settings.h"
#include "zefite/video/notification.h"
#include "zefite/video/lockscreen.h"
#include "zefite/video/clipboard.h"
#include "zefite/lib/kstring.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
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
static uint8_t g_heap_pool[16 * 1024 * 1024];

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
    process_init_subsystem();
    thread_init_subsystem();
}

/* 1. Test Initialization and Default State */
static void test_clipboard_init_and_defaults(void) {
    printf("[test_clipboard] Running test_clipboard_init_and_defaults...\n");

    clipboard_t cb;
    int rc = clipboard_init(&cb, NULL);
    TEST_ASSERT(rc == 0);

    TEST_ASSERT(!clipboard_has_data(&cb, CLIPBOARD_TYPE_REGULAR));
    TEST_ASSERT(!clipboard_has_data(&cb, CLIPBOARD_TYPE_PRIMARY));
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 0);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_PRIMARY) == 0);
    TEST_ASSERT(clipboard_get_owner(&cb, CLIPBOARD_TYPE_REGULAR) == 0);
    TEST_ASSERT(!dnd_is_active(&cb));

    clipboard_destroy(&cb);
}

/* 2. Test Regular Selection Set and Get Text */
static void test_clipboard_regular_set_and_get_text(void) {
    printf("[test_clipboard] Running test_clipboard_regular_set_and_get_text...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    const char *text = "Hello Zefite OS Desktop!";
    int rc = clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, text, 42);
    TEST_ASSERT(rc == 0);

    TEST_ASSERT(clipboard_has_data(&cb, CLIPBOARD_TYPE_REGULAR));
    TEST_ASSERT(clipboard_get_owner(&cb, CLIPBOARD_TYPE_REGULAR) == 42);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 1);
    TEST_ASSERT(strcmp(clipboard_get_mime_type(&cb, CLIPBOARD_TYPE_REGULAR), "text/plain") == 0);

    char out_buf[64];
    rc = clipboard_get_text(&cb, CLIPBOARD_TYPE_REGULAR, out_buf, sizeof(out_buf));
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(strcmp(out_buf, text) == 0);

    clipboard_destroy(&cb);
}

/* 3. Test Primary Selection Independence */
static void test_clipboard_primary_selection_independence(void) {
    printf("[test_clipboard] Running test_clipboard_primary_selection_independence...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, "Regular Copy", 10);
    clipboard_set_text(&cb, CLIPBOARD_TYPE_PRIMARY, "Highlighted Text", 20);

    TEST_ASSERT(clipboard_has_data(&cb, CLIPBOARD_TYPE_REGULAR));
    TEST_ASSERT(clipboard_has_data(&cb, CLIPBOARD_TYPE_PRIMARY));

    char reg_buf[32];
    char pri_buf[32];
    clipboard_get_text(&cb, CLIPBOARD_TYPE_REGULAR, reg_buf, sizeof(reg_buf));
    clipboard_get_text(&cb, CLIPBOARD_TYPE_PRIMARY, pri_buf, sizeof(pri_buf));

    TEST_ASSERT(strcmp(reg_buf, "Regular Copy") == 0);
    TEST_ASSERT(strcmp(pri_buf, "Highlighted Text") == 0);

    /* Clearing primary selection does not affect regular clipboard */
    int rc = clipboard_clear(&cb, CLIPBOARD_TYPE_PRIMARY);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(!clipboard_has_data(&cb, CLIPBOARD_TYPE_PRIMARY));
    TEST_ASSERT(clipboard_has_data(&cb, CLIPBOARD_TYPE_REGULAR));

    clipboard_destroy(&cb);
}

/* 4. Test MIME Type Negotiation and Filtering */
static void test_clipboard_mime_type_filtering(void) {
    printf("[test_clipboard] Running test_clipboard_mime_type_filtering...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    const char *uri_payload = "file:///home/user/document.txt\nfile:///home/user/notes.txt";
    int rc = clipboard_set(&cb, CLIPBOARD_TYPE_REGULAR, "text/uri-list",
                           uri_payload, strlen(uri_payload) + 1, 101);
    TEST_ASSERT(rc == 0);

    char out_buf[128];
    size_t out_len = 0;
    char out_mime[64];

    /* Requesting wrong MIME returns error */
    rc = clipboard_get(&cb, CLIPBOARD_TYPE_REGULAR, "text/plain", out_buf, sizeof(out_buf), &out_len, out_mime);
    TEST_ASSERT(rc == -EINVAL);

    /* Requesting exact MIME succeeds */
    rc = clipboard_get(&cb, CLIPBOARD_TYPE_REGULAR, "text/uri-list", out_buf, sizeof(out_buf), &out_len, out_mime);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(strcmp(out_buf, uri_payload) == 0);
    TEST_ASSERT(strcmp(out_mime, "text/uri-list") == 0);

    /* Requesting wildcard */
    rc = clipboard_get(&cb, CLIPBOARD_TYPE_REGULAR, "*/*", out_buf, sizeof(out_buf), &out_len, out_mime);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(strcmp(out_buf, uri_payload) == 0);

    clipboard_destroy(&cb);
}

/* 5. Test Sequence Freshness Tracking */
static void test_clipboard_sequence_tracking(void) {
    printf("[test_clipboard] Running test_clipboard_sequence_tracking...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 0);

    clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, "Item 1", 1);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 1);

    clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, "Item 2", 1);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 2);

    clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, "Item 3", 2);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 3);

    clipboard_clear(&cb, CLIPBOARD_TYPE_REGULAR);
    TEST_ASSERT(clipboard_get_sequence(&cb, CLIPBOARD_TYPE_REGULAR) == 4);

    clipboard_destroy(&cb);
}

/* 6. Test Buffer Boundary Limits */
static void test_clipboard_buffer_boundary_limits(void) {
    printf("[test_clipboard] Running test_clipboard_buffer_boundary_limits...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    /* Exceed buffer capacity */
    char huge_buffer[CLIPBOARD_BUFFER_MAX + 64];
    memset(huge_buffer, 'A', sizeof(huge_buffer));

    int rc = clipboard_set(&cb, CLIPBOARD_TYPE_REGULAR, "application/octet-stream",
                           huge_buffer, sizeof(huge_buffer), 1);
    TEST_ASSERT(rc == -ENOSPC);

    /* Exact capacity */
    rc = clipboard_set(&cb, CLIPBOARD_TYPE_REGULAR, "application/octet-stream",
                       huge_buffer, CLIPBOARD_BUFFER_MAX, 1);
    TEST_ASSERT(rc == 0);

    clipboard_destroy(&cb);
}

/* 7. Test Drag-and-Drop Session Lifecycle */
static void test_dnd_session_lifecycle(void) {
    printf("[test_clipboard] Running test_dnd_session_lifecycle...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    const char *drag_data = "file:///bin/terminal";
    int rc = dnd_start_session(&cb, 5, 100, 150, "text/uri-list",
                               drag_data, strlen(drag_data) + 1, DND_ACTION_COPY);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(dnd_is_active(&cb));
    TEST_ASSERT(cb.dnd.source_win_id == 5);
    TEST_ASSERT(cb.dnd.current_x == 100);
    TEST_ASSERT(cb.dnd.current_y == 150);
    TEST_ASSERT(cb.dnd.action == DND_ACTION_COPY);

    /* Cancel session */
    rc = dnd_cancel_session(&cb);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(!dnd_is_active(&cb));

    clipboard_destroy(&cb);
}

/* 8. Test Drag Position and Target Acceptance */
static void test_dnd_position_and_target_acceptance(void) {
    printf("[test_clipboard] Running test_dnd_position_and_target_acceptance...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    const char *payload = "clip data";
    dnd_start_session(&cb, 1, 50, 50, "text/plain", payload, strlen(payload) + 1, DND_ACTION_MOVE);
    TEST_ASSERT(dnd_is_active(&cb));

    /* Move drag position */
    int rc = dnd_update_position(&cb, 250, 300);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(cb.dnd.current_x == 250);
    TEST_ASSERT(cb.dnd.current_y == 300);

    /* Target acceptance */
    rc = dnd_set_target_accepted(&cb, 4, true);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(cb.dnd.target_win_id == 4);
    TEST_ASSERT(cb.dnd.target_accepted == true);

    rc = dnd_set_target_accepted(&cb, 4, false);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(cb.dnd.target_accepted == false);

    clipboard_destroy(&cb);
}

/* 9. Test Drop Execution and Data Delivery */
static void test_dnd_perform_drop_transfer(void) {
    printf("[test_clipboard] Running test_dnd_perform_drop_transfer...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    const char *payload = "Transferred Document Content";
    size_t payload_len = strlen(payload) + 1;
    dnd_start_session(&cb, 2, 80, 80, "text/plain", payload, payload_len, DND_ACTION_COPY);

    /* Attempt drop before target accepts - should fail */
    char recv_buf[64];
    size_t recv_len = 0;
    uint32_t target_win = 0;
    int rc = dnd_perform_drop(&cb, 120, 120, recv_buf, sizeof(recv_buf), &recv_len, &target_win);
    TEST_ASSERT(rc == -EACCES);

    /* Restart session and accept */
    dnd_start_session(&cb, 2, 80, 80, "text/plain", payload, payload_len, DND_ACTION_COPY);
    dnd_set_target_accepted(&cb, 7, true);

    rc = dnd_perform_drop(&cb, 120, 120, recv_buf, sizeof(recv_buf), &recv_len, &target_win);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(target_win == 7);
    TEST_ASSERT(recv_len == payload_len);
    TEST_ASSERT(strcmp(recv_buf, payload) == 0);
    TEST_ASSERT(!dnd_is_active(&cb));

    clipboard_destroy(&cb);
}

/* 10. Test Visual Drag Badge Rendering */
static void test_dnd_render_drag_badge(void) {
    printf("[test_clipboard] Running test_dnd_render_drag_badge...\n");

    clipboard_t cb;
    clipboard_init(&cb, NULL);

    surface_t surf;
    int rc = surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(rc == 0);

    /* Render while idle (no-op) */
    rc = dnd_render_drag_badge(&cb, &surf);
    TEST_ASSERT(rc == 0);

    /* Start drag and render */
    const char *msg = "Badge text";
    dnd_start_session(&cb, 1, 200, 200, "text/plain", msg, strlen(msg) + 1, DND_ACTION_COPY);
    rc = dnd_render_drag_badge(&cb, &surf);
    TEST_ASSERT(rc == 0);

    /* Target accepted and render */
    dnd_set_target_accepted(&cb, 3, true);
    rc = dnd_render_drag_badge(&cb, &surf);
    TEST_ASSERT(rc == 0);

    dnd_cancel_session(&cb);
    surface_destroy(&surf);
    clipboard_destroy(&cb);
}

int main(void) {
    printf("[test_clipboard] Initializing test harness...\n");
    init_test_environment();

    test_clipboard_init_and_defaults();
    test_clipboard_regular_set_and_get_text();
    test_clipboard_primary_selection_independence();
    test_clipboard_mime_type_filtering();
    test_clipboard_sequence_tracking();
    test_clipboard_buffer_boundary_limits();
    test_dnd_session_lifecycle();
    test_dnd_position_and_target_acceptance();
    test_dnd_perform_drop_transfer();
    test_dnd_render_drag_badge();

    printf("[test_clipboard] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
