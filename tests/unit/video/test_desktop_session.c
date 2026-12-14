#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/desktop_session.h"
#include "zefite/video/app_manifest.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/timer.h"
#include "zefite/drivers/device.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t g_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t g_bitmap[MOCK_FRAMES / 8];
static uint8_t g_heap_pool[16 * 1024 * 1024];

static void init_test_env(void) {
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
    device_subsystem_init();
    app_registry_init();
}

static void test_desktop_session_invalid_args(void) {
    desktop_session_t sess;
    fb_device_t uninit_fb;
    memset(&uninit_fb, 0, sizeof(uninit_fb));

    TEST_ASSERT(desktop_session_init(NULL, &uninit_fb, NULL) == -EINVAL);
    TEST_ASSERT(desktop_session_init(&sess, NULL, NULL) == -EINVAL);
    TEST_ASSERT(desktop_session_init(&sess, &uninit_fb, NULL) == -EINVAL);

    memset(&sess, 0, sizeof(sess));
    TEST_ASSERT(desktop_session_render_frame(NULL) == -EINVAL);
    TEST_ASSERT(desktop_session_render_frame(&sess) == -EINVAL);
    TEST_ASSERT(desktop_session_lock(NULL) == -EINVAL);
    TEST_ASSERT(desktop_session_lock(&sess) == -EINVAL);
    TEST_ASSERT(desktop_session_unlock(NULL) == -EINVAL);
    TEST_ASSERT(desktop_session_unlock(&sess) == -EINVAL);
    desktop_session_destroy(NULL);
    desktop_session_destroy(&sess);
}

static void test_desktop_session_boot_render_and_lock(void) {
    const uint32_t w = 800;
    const uint32_t h = 600;
    const uint32_t pitch = w * 4U;
    uint32_t *front = (uint32_t *)calloc((size_t)w * h, sizeof(uint32_t));
    TEST_ASSERT(front != NULL);

    fb_device_t fb;
    TEST_ASSERT(fb_device_init(&fb, w, h, pitch, PIXEL_FORMAT_BGRA8888, front, NULL) == EOK);

    desktop_session_t sess;
    TEST_ASSERT(desktop_session_init(&sess, &fb, "Live USB 0.1.0-live") == EOK);
    TEST_ASSERT(sess.initialized);
    TEST_ASSERT(sess.frames_rendered == 1);
    TEST_ASSERT(sess.welcome_win_id != 0);
    TEST_ASSERT(sess.comp.window_count == 1);

    /* Verify frontbuffer received non-zero desktop background, welcome window, and bottom panel */
    TEST_ASSERT(front[10 * w + 10] != 0);
    TEST_ASSERT(front[(h / 2) * w + (w / 2)] != 0);
    TEST_ASSERT(front[(h - 8) * w + 16] != 0);

    uint32_t center_unlocked = front[(h / 2) * w + (w / 2)];
    uint32_t corner_unlocked = front[10 * w + 10];

    /* Locking renders the lockscreen overlay onto frontbuffer */
    TEST_ASSERT(desktop_session_lock(&sess) == EOK);
    TEST_ASSERT(sess.frames_rendered == 2);
    TEST_ASSERT(sess.lockscreen.state == LOCKSCREEN_STATE_LOCKED);
    TEST_ASSERT(front[10 * w + 10] != corner_unlocked || front[(h / 2) * w + (w / 2)] != center_unlocked);

    /* Unlocking restores desktop + shell */
    TEST_ASSERT(desktop_session_unlock(&sess) == EOK);
    TEST_ASSERT(sess.frames_rendered == 3);
    TEST_ASSERT(sess.lockscreen.state == LOCKSCREEN_STATE_UNLOCKED);
    TEST_ASSERT(front[(h / 2) * w + (w / 2)] == center_unlocked);
    TEST_ASSERT(front[10 * w + 10] == corner_unlocked);

    /* Inject mouse motion + key press through vinput and pump into desktop session */
    vinput_device_t kbd, mouse;
    TEST_ASSERT(vinput_device_create(&kbd, "ds_kbd", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vinput_device_create(&mouse, "ds_mouse", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE) == EOK);

    int32_t old_x = sess.comp.cursor_pos.x;
    int32_t old_y = sess.comp.cursor_pos.y;
    TEST_ASSERT(vinput_inject_mouse_motion(&mouse, 24, -12, 0) == EOK);
    TEST_ASSERT(vinput_inject_key(&kbd, KEY_A, KEY_STATE_PRESS) == EOK);

    int pumped = desktop_session_poll_input(&sess, &kbd, &mouse);
    TEST_ASSERT(pumped >= 2);
    TEST_ASSERT(sess.frames_rendered == 4);
    TEST_ASSERT(sess.comp.cursor_pos.x == old_x + 24);
    TEST_ASSERT(sess.comp.cursor_pos.y == old_y - 12);

    vinput_device_destroy(&mouse);
    vinput_device_destroy(&kbd);

    desktop_session_destroy(&sess);
    TEST_ASSERT(!sess.initialized);
    free(front);
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Desktop Session Coordinator ===\n");
    init_test_env();
    test_desktop_session_invalid_args();
    test_desktop_session_boot_render_and_lock();
    printf("[PASS] unit_tests_desktop_session\n");
    return 0;
}
