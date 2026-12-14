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
    identity_init();
}

/* Callbacks fixtures */
static uid_t g_unlocked_uid = 0xFFFFFFFF;
static bool  g_unlock_called = false;

static void test_unlock_handler(uid_t uid, void *user_data) {
    (void)user_data;
    g_unlocked_uid = uid;
    g_unlock_called = true;
}

static lockscreen_action_t g_power_action = LOCKSCREEN_ACTION_NONE;
static bool                g_power_called = false;

static void test_power_handler(lockscreen_action_t action, void *user_data) {
    (void)user_data;
    g_power_action = action;
    g_power_called = true;
}

/* 1. Test Initialization and Defaults */
static void test_lockscreen_init_and_defaults(void) {
    printf("[test_lockscreen] Running test_lockscreen_init_and_defaults...\n");

    lockscreen_t ls;
    int rc = lockscreen_init(&ls, NULL);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);
    TEST_ASSERT(!lockscreen_is_locked(&ls));
    TEST_ASSERT(ls.user_count >= 2);
    TEST_ASSERT(strcmp(ls.users[0].username, "user") == 0);
    TEST_ASSERT(strcmp(ls.users[1].username, "root") == 0);
    TEST_ASSERT(ls.active_user_idx == 0);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "user") == 0);
    TEST_ASSERT(ls.pass_len == 0);
    TEST_ASSERT(ls.failed_attempts == 0);

    lockscreen_destroy(&ls);
}

/* 2. Test State Transitions */
static void test_lockscreen_state_transitions(void) {
    printf("[test_lockscreen] Running test_lockscreen_state_transitions...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);

    /* Lock session */
    int rc = lockscreen_lock(&ls);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);
    TEST_ASSERT(lockscreen_is_locked(&ls));

    /* Activate screen saver */
    rc = lockscreen_activate_screensaver(&ls);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_SCREENSAVER);
    TEST_ASSERT(lockscreen_is_locked(&ls));

    /* Wake screen saver */
    rc = lockscreen_wake_screensaver(&ls);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);

    /* Manual unlock */
    rc = lockscreen_unlock_manual(&ls);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);
    TEST_ASSERT(!lockscreen_is_locked(&ls));

    lockscreen_destroy(&ls);
}

/* 3. Test User Roster and Switching */
static void test_lockscreen_user_roster_and_switching(void) {
    printf("[test_lockscreen] Running test_lockscreen_user_roster_and_switching...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);

    int rc = lockscreen_add_user(&ls, "developer", 1002);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ls.user_count == 3);

    /* Cycle user */
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "user") == 0);
    lockscreen_next_user(&ls);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "root") == 0);
    lockscreen_next_user(&ls);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "developer") == 0);
    lockscreen_next_user(&ls);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "user") == 0);

    /* Select specific user */
    rc = lockscreen_select_user(&ls, 2);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "developer") == 0);

    rc = lockscreen_select_user(&ls, 99);
    TEST_ASSERT(rc == -EINVAL);

    lockscreen_destroy(&ls);
}

/* 4. Test Password Entry and Backspace */
static void test_lockscreen_password_entry_and_backspace(void) {
    printf("[test_lockscreen] Running test_lockscreen_password_entry_and_backspace...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    lockscreen_lock(&ls);

    /* Type 'p', 'a', 's', 's' */
    lockscreen_handle_key(&ls, 0, 'p');
    lockscreen_handle_key(&ls, 0, 'a');
    lockscreen_handle_key(&ls, 0, 's');
    lockscreen_handle_key(&ls, 0, 's');

    TEST_ASSERT(ls.pass_len == 4);
    TEST_ASSERT(strcmp(ls.password, "pass") == 0);

    /* Backspace */
    lockscreen_handle_key(&ls, 0, '\b');
    TEST_ASSERT(ls.pass_len == 3);
    TEST_ASSERT(strcmp(ls.password, "pas") == 0);

    /* Escape clears password */
    lockscreen_handle_key(&ls, 0, 27);
    TEST_ASSERT(ls.pass_len == 0);
    TEST_ASSERT(ls.password[0] == '\0');

    lockscreen_destroy(&ls);
}

/* 5. Test Successful Authentication and Unlock Callback */
static void test_lockscreen_successful_authentication(void) {
    printf("[test_lockscreen] Running test_lockscreen_successful_authentication...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    lockscreen_lock(&ls);

    g_unlocked_uid = 0xFFFFFFFF;
    g_unlock_called = false;
    lockscreen_set_unlock_callback(&ls, test_unlock_handler, NULL);

    /* Active user is "user" whose default password in identity.c is "user" */
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "user") == 0);

    lockscreen_handle_key(&ls, 0, 'u');
    lockscreen_handle_key(&ls, 0, 's');
    lockscreen_handle_key(&ls, 0, 'e');
    lockscreen_handle_key(&ls, 0, 'r');

    /* Submit with Enter key */
    int handled = lockscreen_handle_key(&ls, 0, '\n');
    TEST_ASSERT(handled == 1);

    /* Should now be unlocked */
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);
    TEST_ASSERT(!lockscreen_is_locked(&ls));
    TEST_ASSERT(g_unlock_called);
    TEST_ASSERT(g_unlocked_uid == UID_USER);

    /* Password memory must be wiped */
    TEST_ASSERT(ls.pass_len == 0);
    TEST_ASSERT(ls.password[0] == '\0');

    lockscreen_destroy(&ls);
}

/* 6. Test Failed Authentication and Lockout Threshold */
static void test_lockscreen_failed_authentication_and_lockout(void) {
    printf("[test_lockscreen] Running test_lockscreen_failed_authentication_and_lockout...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    lockscreen_lock(&ls);

    /* Attempt 1: wrong password */
    lockscreen_handle_key(&ls, 0, 'b');
    lockscreen_handle_key(&ls, 0, 'a');
    lockscreen_handle_key(&ls, 0, 'd');
    int rc = lockscreen_submit_password(&ls);
    TEST_ASSERT(rc == -EACCES);
    TEST_ASSERT(ls.failed_attempts == 1);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);

    /* Attempt 2: wrong password */
    lockscreen_handle_key(&ls, 0, 'b');
    lockscreen_handle_key(&ls, 0, 'a');
    lockscreen_handle_key(&ls, 0, 'd');
    rc = lockscreen_submit_password(&ls);
    TEST_ASSERT(rc == -EACCES);
    TEST_ASSERT(ls.failed_attempts == 2);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);

    /* Attempt 3: threshold reached -> Lockout */
    lockscreen_handle_key(&ls, 0, 'b');
    lockscreen_handle_key(&ls, 0, 'a');
    lockscreen_handle_key(&ls, 0, 'd');
    rc = lockscreen_submit_password(&ls);
    TEST_ASSERT(rc == -EACCES);
    TEST_ASSERT(ls.failed_attempts == 3);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKOUT);
    TEST_ASSERT(ls.lockout_remaining_ms == LOCKSCREEN_DEFAULT_LOCKOUT_MS);

    /* Submitting during lockout is rejected */
    rc = lockscreen_submit_password(&ls);
    TEST_ASSERT(rc == -EPERM);

    lockscreen_destroy(&ls);
}

/* 7. Test Lockout Timer Expiration */
static void test_lockscreen_lockout_timer_expiration(void) {
    printf("[test_lockscreen] Running test_lockscreen_lockout_timer_expiration...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    lockscreen_lock(&ls);

    ls.state = LOCKSCREEN_STATE_LOCKOUT;
    ls.lockout_remaining_ms = 30000;

    /* Advance by 15000 ms */
    lockscreen_tick(&ls, 15000);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKOUT);
    TEST_ASSERT(ls.lockout_remaining_ms == 15000);

    /* Advance by remaining 15000 ms */
    lockscreen_tick(&ls, 15000);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);
    TEST_ASSERT(ls.lockout_remaining_ms == 0);

    lockscreen_destroy(&ls);
}

/* 8. Test Idle Timeout, Screen Saver, and Auto-Lock */
static void test_lockscreen_idle_timeout_and_screensaver(void) {
    printf("[test_lockscreen] Running test_lockscreen_idle_timeout_and_screensaver...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);

    ls.screensaver_timeout_ms = 5000;
    ls.autolock_timeout_ms = 10000;

    /* Tick 3000 ms: still unlocked */
    lockscreen_tick(&ls, 3000);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);

    /* Tick 2500 ms (total 5500 ms): enters screensaver */
    lockscreen_tick(&ls, 2500);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_SCREENSAVER);

    /* Tick 5000 ms (total 10500 ms): enters locked */
    lockscreen_tick(&ls, 5000);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);

    /* Reset idle */
    lockscreen_reset_idle(&ls);
    TEST_ASSERT(ls.idle_ms == 0);

    lockscreen_destroy(&ls);
}

/* 9. Test Pointer and Power Actions */
static void test_lockscreen_pointer_and_power_actions(void) {
    printf("[test_lockscreen] Running test_lockscreen_pointer_and_power_actions...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);
    lockscreen_lock(&ls);

    g_power_action = LOCKSCREEN_ACTION_NONE;
    g_power_called = false;
    lockscreen_set_power_callback(&ls, test_power_handler, NULL);

    /* Setup layout geometry by rendering to a surface */
    surface_t surf;
    surface_create(&surf, 1024, 768, PIXEL_FORMAT_BGRA8888);
    lockscreen_render(&ls, &surf);

    /* Click Reboot button */
    lockscreen_handle_pointer(&ls, ls.reboot_btn_rect.x + 4, ls.reboot_btn_rect.y + 4, 1, true);
    TEST_ASSERT(g_power_called);
    TEST_ASSERT(g_power_action == LOCKSCREEN_ACTION_REBOOT);

    /* Click Shutdown button */
    g_power_called = false;
    lockscreen_handle_pointer(&ls, ls.shutdown_btn_rect.x + 4, ls.shutdown_btn_rect.y + 4, 1, true);
    TEST_ASSERT(g_power_called);
    TEST_ASSERT(g_power_action == LOCKSCREEN_ACTION_SHUTDOWN);

    /* Click Switch User button */
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "user") == 0);
    lockscreen_handle_pointer(&ls, ls.switch_btn_rect.x + 4, ls.switch_btn_rect.y + 4, 1, true);
    TEST_ASSERT(strcmp(lockscreen_get_active_username(&ls), "root") == 0);

    surface_destroy(&surf);
    lockscreen_destroy(&ls);
}

/* 10. Test Full Surface Rendering in Locked and Screen Saver Modes */
static void test_lockscreen_rendering_overlay_and_screensaver(void) {
    printf("[test_lockscreen] Running test_lockscreen_rendering_overlay_and_screensaver...\n");

    lockscreen_t ls;
    lockscreen_init(&ls, NULL);

    surface_t surf;
    int rc = surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(rc == 0);

    /* Render while unlocked (no-op) */
    rc = lockscreen_render(&ls, &surf);
    TEST_ASSERT(rc == 0);

    /* Render in screensaver mode */
    lockscreen_activate_screensaver(&ls);
    rc = lockscreen_render(&ls, &surf);
    TEST_ASSERT(rc == 0);

    /* Render in locked mode with typed password */
    lockscreen_lock(&ls);
    lockscreen_handle_key(&ls, 0, 's');
    lockscreen_handle_key(&ls, 0, 'e');
    lockscreen_handle_key(&ls, 0, 'c');
    rc = lockscreen_render(&ls, &surf);
    TEST_ASSERT(rc == 0);

    surface_destroy(&surf);
    lockscreen_destroy(&ls);
}

int main(void) {
    printf("[test_lockscreen] Initializing test harness...\n");
    init_test_environment();

    test_lockscreen_init_and_defaults();
    test_lockscreen_state_transitions();
    test_lockscreen_user_roster_and_switching();
    test_lockscreen_password_entry_and_backspace();
    test_lockscreen_successful_authentication();
    test_lockscreen_failed_authentication_and_lockout();
    test_lockscreen_lockout_timer_expiration();
    test_lockscreen_idle_timeout_and_screensaver();
    test_lockscreen_pointer_and_power_actions();
    test_lockscreen_rendering_overlay_and_screensaver();

    printf("[test_lockscreen] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
