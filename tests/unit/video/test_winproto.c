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
    device_subsystem_init();
}

/* 1. Protocol Message Sizing and Payload Constraints */
static void test_winproto_message_sizing_and_opcodes(void) {
    TEST_ASSERT(sizeof(winproto_req_create_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_resp_create_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_destroy_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_title_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_move_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_resize_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_resp_resize_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_damage_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_req_visibility_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_resp_status_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_event_ui_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_event_configure_t) <= IPC_MAX_PAYLOAD_SIZE);
    TEST_ASSERT(sizeof(winproto_event_close_t) <= IPC_MAX_PAYLOAD_SIZE);

    TEST_ASSERT(WINPROTO_REQ_CREATE_WINDOW == 0x0001);
    TEST_ASSERT(WINPROTO_RESP_CREATE_WINDOW == 0x8001);
    TEST_ASSERT(WINPROTO_EVENT_UI == 0x9001);
}

/* 2. Compositor Service Initialization and Client Registration */
static void test_service_init_and_client_registration(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);
    TEST_ASSERT(svc.client_count == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);
    TEST_ASSERT(client_id == 1);
    TEST_ASSERT(svc.client_count == 1);

    /* Unregister */
    TEST_ASSERT(compositor_service_unregister_client(&svc, client_id) == 0);
    TEST_ASSERT(svc.client_count == 0);

    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 3. Client Window Creation Handshake */
static void test_client_window_create_handshake(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    /* Client sends request */
    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "MyClientApp", 40, 60, 300, 200, WINDOW_FLAG_DECORATED, &seq) == 0);

    /* Service processes request */
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);

    /* Client receives reply */
    uint32_t win_id = 0;
    rect_t client_bounds;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, &client_bounds, 100) == 0);
    TEST_ASSERT(win_id == 1);
    TEST_ASSERT(client_bounds.width == 300 - 4);
    TEST_ASSERT(client_bounds.height == 200 - 4 - 24);

    /* Verify compositor state */
    TEST_ASSERT(comp.window_count == 1);
    TEST_ASSERT(comp.active_window_id == win_id);

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 4. Client Window Title and Position Updates */
static void test_client_window_title_and_movement(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "OldTitle", 10, 20, 150, 100, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, NULL, 100) == 0);

    /* Update title */
    TEST_ASSERT(winclient_set_title(&client, win_id, "NewTitle") == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    window_t *w = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &w) == 0);
    TEST_ASSERT(strcmp(w->title, "NewTitle") == 0);

    /* Update position */
    TEST_ASSERT(winclient_move_window(&client, win_id, 100, 150) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    TEST_ASSERT(w->bounds.x == 100 && w->bounds.y == 150);

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 5. Client Window Resize Handshake */
static void test_client_window_resize_handshake(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "ResizingApp", 0, 0, 100, 100, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, NULL, 100) == 0);

    /* Resize */
    uint16_t rseq = 0;
    TEST_ASSERT(winclient_send_resize_window(&client, win_id, 250, 180, &rseq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);

    rect_t new_client_bounds;
    TEST_ASSERT(winclient_recv_resize_resp(&client, rseq, &new_client_bounds, 100) == 0);
    TEST_ASSERT(new_client_bounds.width == 250 - 4);
    TEST_ASSERT(new_client_bounds.height == 180 - 4 - 24);

    window_t *w = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win_id, &w) == 0);
    TEST_ASSERT(w->bounds.width == 250 && w->bounds.height == 180);

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 6. Client Damage Commit and Screen Accumulation */
static void test_client_commit_damage(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    damage_region_t target_dmg;
    TEST_ASSERT(damage_region_init(&target_dmg) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, &target_dmg, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "DamageApp", 50, 50, 200, 150, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, NULL, 100) == 0);

    /* Reset target damage after creation */
    damage_region_reset(&target_dmg);
    TEST_ASSERT(damage_region_is_empty(&target_dmg));

    /* Client commits damage */
    rect_t dirty = rect_make(5, 5, 30, 20);
    TEST_ASSERT(winclient_commit_damage(&client, win_id, &dirty) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);

    /* Target damage must now contain the dirty area */
    TEST_ASSERT(!damage_region_is_empty(&target_dmg));

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 7. Compositor Service Dispatches UI Events to Client */
static void test_service_dispatch_ui_event_to_client(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "EventApp", 0, 0, 100, 100, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, NULL, 100) == 0);

    /* Dispatch mock UI keyboard event */
    ui_event_t ui_ev;
    memset(&ui_ev, 0, sizeof(ui_ev));
    ui_ev.type = UI_EV_KEY_DOWN;
    ui_ev.target_surface_id = win_id;
    ui_ev.key.keycode = 30; /* 'A' */
    ui_ev.key.codepoint = 'a';

    TEST_ASSERT(compositor_service_dispatch_ui_event(&svc, &ui_ev) == 0);

    /* Client polls event */
    winclient_event_t client_ev;
    TEST_ASSERT(winclient_poll_event(&client, &client_ev) == 0);
    TEST_ASSERT(client_ev.type == WINCLIENT_EVENT_UI);
    TEST_ASSERT(client_ev.window_id == win_id);
    TEST_ASSERT(client_ev.ui.type == UI_EV_KEY_DOWN);
    TEST_ASSERT(client_ev.ui.key.keycode == 30);
    TEST_ASSERT(client_ev.ui.key.codepoint == 'a');

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 8. Window Configure and Close Request Event Notifications */
static void test_service_window_configure_and_close_notifications(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "NotifApp", 10, 10, 200, 150, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, seq, &win_id, NULL, 100) == 0);

    /* 1. Configure event notification */
    TEST_ASSERT(compositor_service_notify_configure(&svc, win_id) == 0);
    winclient_event_t ev1;
    TEST_ASSERT(winclient_poll_event(&client, &ev1) == 0);
    TEST_ASSERT(ev1.type == WINCLIENT_EVENT_CONFIGURE);
    TEST_ASSERT(ev1.window_id == win_id);
    TEST_ASSERT(ev1.configure.bounds.width == 200);

    /* 2. Close request notification */
    TEST_ASSERT(compositor_service_notify_close_request(&svc, win_id) == 0);
    winclient_event_t ev2;
    TEST_ASSERT(winclient_poll_event(&client, &ev2) == 0);
    TEST_ASSERT(ev2.type == WINCLIENT_EVENT_CLOSE_REQ);
    TEST_ASSERT(ev2.window_id == win_id);

    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 9. Window Destruction and Multi-Client Ownership Isolation */
static void test_client_window_destroy_and_permission_check(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    /* Client A */
    channel_endpoint_t *srv_a = NULL, *cli_a = NULL;
    TEST_ASSERT(channel_create_pair(&srv_a, &cli_a) == 0);
    uint32_t cid_a = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_a, &cid_a) == 0);
    winclient_t client_a;
    TEST_ASSERT(winclient_init(&client_a, cli_a) == 0);

    /* Client B */
    channel_endpoint_t *srv_b = NULL, *cli_b = NULL;
    TEST_ASSERT(channel_create_pair(&srv_b, &cli_b) == 0);
    uint32_t cid_b = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_b, &cid_b) == 0);
    winclient_t client_b;
    TEST_ASSERT(winclient_init(&client_b, cli_b) == 0);

    /* Client A creates window */
    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&client_a, "WinA", 0, 0, 100, 100, WINDOW_FLAG_DECORATED, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t win_id = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client_a, seq, &win_id, NULL, 100) == 0);
    TEST_ASSERT(comp.window_count == 1);

    /* Client B tries to destroy Client A's window */
    uint16_t seq_b = 0;
    TEST_ASSERT(winclient_send_destroy_window(&client_b, win_id, &seq_b) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    int status_b = winclient_recv_status_resp(&client_b, seq_b, 100);
    TEST_ASSERT(status_b == -EACCES);
    TEST_ASSERT(comp.window_count == 1); /* Still exists */

    /* Client A destroys its own window */
    uint16_t seq_a2 = 0;
    TEST_ASSERT(winclient_send_destroy_window(&client_a, win_id, &seq_a2) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    int status_a = winclient_recv_status_resp(&client_a, seq_a2, 100);
    TEST_ASSERT(status_a == 0);
    TEST_ASSERT(comp.window_count == 0); /* Successfully removed */

    winclient_destroy(&client_a);
    winclient_destroy(&client_b);
    channel_endpoint_close(cli_a);
    channel_endpoint_close(cli_b);
    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 10. Client Disconnection and Automatic Orphan Window Cleanup */
static void test_client_disconnect_automatic_orphan_cleanup(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t svc;
    TEST_ASSERT(compositor_service_init(&svc, &comp) == 0);

    channel_endpoint_t *srv_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    TEST_ASSERT(channel_create_pair(&srv_ep, &cli_ep) == 0);

    uint32_t client_id = 0;
    TEST_ASSERT(compositor_service_register_client(&svc, srv_ep, &client_id) == 0);

    winclient_t client;
    TEST_ASSERT(winclient_init(&client, cli_ep) == 0);

    /* Client creates two windows */
    uint16_t s1 = 0, s2 = 0;
    TEST_ASSERT(winclient_send_create_window(&client, "Win1", 0, 0, 100, 100, WINDOW_FLAG_DECORATED, &s1) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t w1 = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, s1, &w1, NULL, 100) == 0);

    TEST_ASSERT(winclient_send_create_window(&client, "Win2", 50, 50, 100, 100, WINDOW_FLAG_DECORATED, &s2) == 0);
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);
    uint32_t w2 = 0;
    TEST_ASSERT(winclient_recv_create_window_resp(&client, s2, &w2, NULL, 100) == 0);

    TEST_ASSERT(comp.window_count == 2);
    TEST_ASSERT(svc.client_count == 1);

    /* Abruptly close client endpoint (simulating process crash / exit) */
    winclient_destroy(&client);
    channel_endpoint_close(cli_ep);

    /* Process messages in service: service should detect -EPIPE and clean up */
    TEST_ASSERT(compositor_service_process_messages(&svc) == 0);

    /* Windows must be cleaned up and client session removed */
    TEST_ASSERT(comp.window_count == 0);
    TEST_ASSERT(svc.client_count == 0);

    compositor_service_destroy(&svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    init_test_environment();

    printf("=== Starting Phase G06 Application Surface Protocol & Window IPC Tests ===\n");
    test_winproto_message_sizing_and_opcodes();
    printf("[PASS] test_winproto_message_sizing_and_opcodes\n");
    test_service_init_and_client_registration();
    printf("[PASS] test_service_init_and_client_registration\n");
    test_client_window_create_handshake();
    printf("[PASS] test_client_window_create_handshake\n");
    test_client_window_title_and_movement();
    printf("[PASS] test_client_window_title_and_movement\n");
    test_client_window_resize_handshake();
    printf("[PASS] test_client_window_resize_handshake\n");
    test_client_commit_damage();
    printf("[PASS] test_client_commit_damage\n");
    test_service_dispatch_ui_event_to_client();
    printf("[PASS] test_service_dispatch_ui_event_to_client\n");
    test_service_window_configure_and_close_notifications();
    printf("[PASS] test_service_window_configure_and_close_notifications\n");
    test_client_window_destroy_and_permission_check();
    printf("[PASS] test_client_window_destroy_and_permission_check\n");
    test_client_disconnect_automatic_orphan_cleanup();
    printf("[PASS] test_client_disconnect_automatic_orphan_cleanup\n");
    printf("=== All Phase G06 Application Surface Protocol & Window IPC Tests Passed Successfully ===\n");

    return 0;
}
