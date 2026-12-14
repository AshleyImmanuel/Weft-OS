#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/ipc.h"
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

/* Action callback tracking fixture */
static uint32_t g_action_called_id = 0;
static void*    g_action_user_data = NULL;
static uint32_t g_action_invoke_count = 0;

static void test_action_handler(uint32_t id, void *user_data) {
    g_action_called_id = id;
    g_action_user_data = user_data;
    g_action_invoke_count++;
}

/* 1. Test Daemon Initialization and Defaults */
static void test_notification_init_and_defaults(void) {
    printf("[test_notification] Running test_notification_init_and_defaults...\n");

    notification_daemon_t daemon;
    int rc = notification_daemon_init(&daemon, NULL, NULL);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(daemon.count == 0);
    TEST_ASSERT(daemon.unread_count == 0);
    TEST_ASSERT(daemon.next_id == 0);
    TEST_ASSERT(!daemon.drawer_open);
    TEST_ASSERT(notification_get_unread_count(&daemon) == 0);

    notification_daemon_destroy(&daemon);
}

/* 2. Test Notification Post Across Levels */
static void test_notification_post_levels(void) {
    printf("[test_notification] Running test_notification_post_levels...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    uint32_t id1 = 0, id2 = 0, id3 = 0;
    int rc = notification_post(&daemon, "kernel.net", "Network Connected",
                               "Ethernet link established at 1 Gbps", NOTIF_LEVEL_INFO, 5000, &id1);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(id1 == 1);

    rc = notification_post(&daemon, "battery.daemon", "Low Battery",
                           "Battery level is at 15%", NOTIF_LEVEL_WARNING, 8000, &id2);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(id2 == 2);

    rc = notification_post(&daemon, "storage.vblk", "Filesystem Full",
                           "Root partition / has reached 99% capacity", NOTIF_LEVEL_CRITICAL, 0, &id3);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(id3 == 3);

    TEST_ASSERT(daemon.count == 3);
    TEST_ASSERT(notification_get_unread_count(&daemon) == 3);

    const notification_t *n1 = notification_get_by_id(&daemon, id1);
    TEST_ASSERT(n1 != NULL);
    TEST_ASSERT(n1->level == NOTIF_LEVEL_INFO);
    TEST_ASSERT(strcmp(n1->sender, "kernel.net") == 0);
    TEST_ASSERT(n1->flags & NOTIF_FLAG_ACTIVE);
    TEST_ASSERT(!(n1->flags & NOTIF_FLAG_STICKY));

    const notification_t *n3 = notification_get_by_id(&daemon, id3);
    TEST_ASSERT(n3 != NULL);
    TEST_ASSERT(n3->level == NOTIF_LEVEL_CRITICAL);
    TEST_ASSERT(n3->flags & NOTIF_FLAG_STICKY);

    notification_daemon_destroy(&daemon);
}

/* 3. Test Ring Buffer Capacity and Eviction */
static void test_notification_ring_buffer_eviction(void) {
    printf("[test_notification] Running test_notification_ring_buffer_eviction...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    /* Fill all 16 slots with INFO notifications */
    for (uint32_t i = 0; i < NOTIF_QUEUE_CAPACITY; i++) {
        char title[32];
        ksnprintf(title, sizeof(title), "Event %u", i + 1);
        uint32_t id = 0;
        int rc = notification_post(&daemon, "test.sender", title, "Message body",
                                   NOTIF_LEVEL_INFO, 4000, &id);
        TEST_ASSERT(rc == 0);
        TEST_ASSERT(id == i + 1);
    }
    TEST_ASSERT(daemon.count == NOTIF_QUEUE_CAPACITY);
    TEST_ASSERT(daemon.unread_count == NOTIF_QUEUE_CAPACITY);

    /* Dismiss notification 4 */
    int rc = notification_dismiss(&daemon, 4);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(daemon.unread_count == NOTIF_QUEUE_CAPACITY - 1);

    /* Post 17th notification - should evict dismissed entry 4 */
    uint32_t id17 = 0;
    rc = notification_post(&daemon, "test.sender", "Event 17", "Post eviction",
                           NOTIF_LEVEL_WARNING, 6000, &id17);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(id17 == 17);
    TEST_ASSERT(daemon.count == NOTIF_QUEUE_CAPACITY);

    /* Verify ID 4 is no longer in queue */
    TEST_ASSERT(notification_get_by_id(&daemon, 4) == NULL);
    /* Verify ID 17 is present */
    TEST_ASSERT(notification_get_by_id(&daemon, 17) != NULL);

    notification_daemon_destroy(&daemon);
}

/* 4. Test Expiration Timer and Tick */
static void test_notification_expiration_timer_tick(void) {
    printf("[test_notification] Running test_notification_expiration_timer_tick...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    uint32_t id = 0;
    notification_post(&daemon, "timer.test", "Expiring Alert", "Will expire in 3 seconds",
                      NOTIF_LEVEL_INFO, 3000, &id);

    const notification_t *n = notification_get_by_id(&daemon, id);
    TEST_ASSERT(n != NULL);
    TEST_ASSERT(n->flags & NOTIF_FLAG_ACTIVE);
    TEST_ASSERT(n->remaining_ms == 3000);

    /* Tick by 1500 ms */
    notification_daemon_tick(&daemon, 1500);
    TEST_ASSERT(n->flags & NOTIF_FLAG_ACTIVE);
    TEST_ASSERT(n->remaining_ms == 1500);

    /* Tick by another 1500 ms (total 3000 ms) */
    notification_daemon_tick(&daemon, 1500);
    TEST_ASSERT(!(n->flags & NOTIF_FLAG_ACTIVE));
    TEST_ASSERT(n->flags & NOTIF_FLAG_DISMISSED);
    TEST_ASSERT(n->remaining_ms == 0);

    notification_daemon_destroy(&daemon);
}

/* 5. Test Sticky Notification Persistence */
static void test_notification_sticky_persistence(void) {
    printf("[test_notification] Running test_notification_sticky_persistence...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    uint32_t id = 0;
    /* Timeout 0 => Sticky */
    notification_post(&daemon, "sec.auth", "Security Notice", "Administrator token expired",
                      NOTIF_LEVEL_CRITICAL, 0, &id);

    const notification_t *n = notification_get_by_id(&daemon, id);
    TEST_ASSERT(n != NULL);
    TEST_ASSERT(n->flags & NOTIF_FLAG_STICKY);
    TEST_ASSERT(n->flags & NOTIF_FLAG_ACTIVE);

    /* Advance by 120,000 ms (2 minutes) */
    notification_daemon_tick(&daemon, 120000);
    TEST_ASSERT(n->flags & NOTIF_FLAG_ACTIVE);
    TEST_ASSERT(!(n->flags & NOTIF_FLAG_DISMISSED));

    notification_daemon_destroy(&daemon);
}

/* 6. Test Single Dismiss and Clear All */
static void test_notification_dismiss_and_clear_all(void) {
    printf("[test_notification] Running test_notification_dismiss_and_clear_all...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    uint32_t id1 = 0, id2 = 0, id3 = 0;
    notification_post(&daemon, "app1", "Title 1", "Body 1", NOTIF_LEVEL_INFO, 5000, &id1);
    notification_post(&daemon, "app2", "Title 2", "Body 2", NOTIF_LEVEL_WARNING, 5000, &id2);
    notification_post(&daemon, "app3", "Title 3", "Body 3", NOTIF_LEVEL_CRITICAL, 5000, &id3);

    TEST_ASSERT(daemon.unread_count == 3);

    int rc = notification_dismiss(&daemon, id2);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(daemon.unread_count == 2);
    const notification_t *n2 = notification_get_by_id(&daemon, id2);
    TEST_ASSERT(n2 != NULL);
    TEST_ASSERT(!(n2->flags & NOTIF_FLAG_ACTIVE));
    TEST_ASSERT(n2->flags & NOTIF_FLAG_DISMISSED);

    /* Dismiss non-existent ID fails */
    rc = notification_dismiss(&daemon, 9999);
    TEST_ASSERT(rc == -ENOENT);

    /* Clear all */
    rc = notification_dismiss_all(&daemon);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(daemon.unread_count == 0);

    for (uint32_t i = 0; i < daemon.count; i++) {
        TEST_ASSERT(!(daemon.queue[i].flags & NOTIF_FLAG_ACTIVE));
        TEST_ASSERT(daemon.queue[i].flags & NOTIF_FLAG_DISMISSED);
    }

    notification_daemon_destroy(&daemon);
}

/* 7. Test Action Callback Execution */
static void test_notification_action_callback(void) {
    printf("[test_notification] Running test_notification_action_callback...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    g_action_called_id = 0;
    g_action_user_data = NULL;
    g_action_invoke_count = 0;

    int dummy_ctx = 42;
    uint32_t id = 0;
    int rc = notification_post_with_action(&daemon, "update.service", "System Update Ready",
                                          "Click to install build 0.2", NOTIF_LEVEL_INFO,
                                          0, "Install", test_action_handler, &dummy_ctx, &id);
    TEST_ASSERT(rc == 0);
    const notification_t *n = notification_get_by_id(&daemon, id);
    TEST_ASSERT(n != NULL);
    TEST_ASSERT(n->flags & NOTIF_FLAG_HAS_ACTION);
    TEST_ASSERT(strcmp(n->action_label, "Install") == 0);

    /* Setup layout by rendering to a mock surface */
    surface_t surf;
    surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888);
    notification_render_toasts(&daemon, &surf);

    /* Click action button */
    bool handled = notification_handle_click(&daemon, n->action_btn_rect.x + 4, n->action_btn_rect.y + 4);
    TEST_ASSERT(handled);
    TEST_ASSERT(g_action_invoke_count == 1);
    TEST_ASSERT(g_action_called_id == id);
    TEST_ASSERT(g_action_user_data == &dummy_ctx);

    /* Notification should now be dismissed */
    TEST_ASSERT(!(n->flags & NOTIF_FLAG_ACTIVE));
    TEST_ASSERT(n->flags & NOTIF_FLAG_DISMISSED);

    surface_destroy(&surf);
    notification_daemon_destroy(&daemon);
}

/* 8. Test Click Hit-Testing and Close Button */
static void test_notification_click_hit_testing(void) {
    printf("[test_notification] Running test_notification_click_hit_testing...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    uint32_t id = 0;
    notification_post(&daemon, "shell", "Welcome", "Welcome to Zefite OS", NOTIF_LEVEL_INFO, 5000, &id);

    surface_t surf;
    surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888);
    notification_render_toasts(&daemon, &surf);

    const notification_t *n = notification_get_by_id(&daemon, id);
    TEST_ASSERT(n != NULL);

    /* Click far away in top-left */
    bool handled = notification_handle_click(&daemon, 10, 10);
    TEST_ASSERT(!handled);

    /* Click close [x] button */
    handled = notification_handle_click(&daemon, n->close_btn_rect.x + 2, n->close_btn_rect.y + 2);
    TEST_ASSERT(handled);
    TEST_ASSERT(!(n->flags & NOTIF_FLAG_ACTIVE));
    TEST_ASSERT(n->flags & NOTIF_FLAG_DISMISSED);

    surface_destroy(&surf);
    notification_daemon_destroy(&daemon);
}

/* 9. Test Notification Center Drawer and Read Marking */
static void test_notification_drawer_toggle_and_read(void) {
    printf("[test_notification] Running test_notification_drawer_toggle_and_read...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    notification_post(&daemon, "net", "IP Assigned", "DHCP lease 192.168.1.50", NOTIF_LEVEL_INFO, 5000, NULL);
    notification_post(&daemon, "disk", "I/O Warning", "Read latency spike 12ms", NOTIF_LEVEL_WARNING, 5000, NULL);
    TEST_ASSERT(daemon.unread_count == 2);
    TEST_ASSERT(!daemon.drawer_open);

    /* Open drawer */
    int rc = notification_toggle_drawer(&daemon);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(daemon.drawer_open);
    /* Opening drawer marks all as read */
    TEST_ASSERT(daemon.unread_count == 0);

    /* Close drawer */
    rc = notification_set_drawer_open(&daemon, false);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(!daemon.drawer_open);

    notification_daemon_destroy(&daemon);
}

/* 10. Test Full Surface Rasterization */
static void test_notification_rendering_toasts_and_drawer(void) {
    printf("[test_notification] Running test_notification_rendering_toasts_and_drawer...\n");

    notification_daemon_t daemon;
    notification_daemon_init(&daemon, NULL, NULL);

    notification_post(&daemon, "kernel.net", "Ethernet Connected", "Link speed 1000 Mbps",
                      NOTIF_LEVEL_INFO, 5000, NULL);
    notification_post(&daemon, "power.mon", "Battery Caution", "Discharging at 15W",
                      NOTIF_LEVEL_WARNING, 8000, NULL);
    notification_post(&daemon, "kernel.panic", "Critical Memory Pressure", "Free pages below 5%",
                      NOTIF_LEVEL_CRITICAL, 0, NULL);

    surface_t surf;
    int rc = surface_create(&surf, 1024, 768, PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(rc == 0);

    /* Render toasts */
    rc = notification_render_toasts(&daemon, &surf);
    TEST_ASSERT(rc == 0);

    /* Open drawer and render drawer */
    daemon.drawer_open = true;
    rc = notification_render_drawer(&daemon, &surf);
    TEST_ASSERT(rc == 0);

    /* Render composite all */
    rc = notification_render_all(&daemon, &surf);
    TEST_ASSERT(rc == 0);

    /* Query active toasts */
    const notification_t *active[4];
    size_t active_count = notification_get_active_toasts(&daemon, active, 4);
    TEST_ASSERT(active_count == 3);

    surface_destroy(&surf);
    notification_daemon_destroy(&daemon);
}

int main(void) {
    printf("[test_notification] Initializing test harness...\n");
    init_test_environment();

    test_notification_init_and_defaults();
    test_notification_post_levels();
    test_notification_ring_buffer_eviction();
    test_notification_expiration_timer_tick();
    test_notification_sticky_persistence();
    test_notification_dismiss_and_clear_all();
    test_notification_action_callback();
    test_notification_click_hit_testing();
    test_notification_drawer_toggle_and_read();
    test_notification_rendering_toasts_and_drawer();

    printf("[test_notification] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
