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
    app_registry_init();
}

static void dummy_entry_fn(void *arg) {
    (void)arg;
}

/* 1. Manifest Initialization and Defaults */
static void test_manifest_initialization_defaults(void) {
    app_manifest_t m;
    TEST_ASSERT(app_manifest_init_defaults(&m, "org.zefite.terminal", "Terminal") == 0);

    TEST_ASSERT(strcmp(m.app_id, "org.zefite.terminal") == 0);
    TEST_ASSERT(strcmp(m.name, "Terminal") == 0);
    TEST_ASSERT(strcmp(m.version, "1.0.0") == 0);
    TEST_ASSERT(m.category == APP_CATEGORY_UTILITY);
    TEST_ASSERT(m.default_width == 640);
    TEST_ASSERT(m.default_height == 480);
    TEST_ASSERT(m.min_width == 200);
    TEST_ASSERT(m.min_height == 150);
    TEST_ASSERT(m.max_width == 1920);
    TEST_ASSERT(m.max_height == 1080);
    TEST_ASSERT((m.window_flags & APP_WINDOW_FLAG_RESIZABLE) != 0);
    TEST_ASSERT((m.window_flags & APP_WINDOW_FLAG_DECORATED) != 0);
    TEST_ASSERT((m.required_capabilities & CAP_RIGHT_READ) != 0);
    TEST_ASSERT((m.required_capabilities & CAP_RIGHT_WRITE) != 0);

    /* Setting binary path validates successfully */
    strcpy(m.binary_path, "/bin/term");
    TEST_ASSERT(app_manifest_validate(&m) == 0);
}

/* 2. Manifest Validation Rules and Boundary Handling */
static void test_manifest_validation_failures(void) {
    TEST_ASSERT(app_manifest_validate(NULL) == -EINVAL);

    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.calc", "Calculator");
    strcpy(m.binary_path, "/bin/calc");

    /* Missing dot in reverse-DNS identifier */
    strcpy(m.app_id, "calculator");
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Consecutive dots */
    strcpy(m.app_id, "org..calc");
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Leading dot */
    strcpy(m.app_id, ".org.calc");
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Trailing dot */
    strcpy(m.app_id, "org.calc.");
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Invalid symbol character */
    strcpy(m.app_id, "org.calc$1");
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Reset app_id to valid */
    strcpy(m.app_id, "org.zefite.calc");

    /* Empty name */
    m.name[0] = '\0';
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    strcpy(m.name, "Calculator");

    /* No binary path and no entrypoint */
    m.binary_path[0] = '\0';
    m.entry_fn = NULL;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);

    /* Valid with entry_fn alone */
    m.entry_fn = dummy_entry_fn;
    TEST_ASSERT(app_manifest_validate(&m) == 0);

    /* Geometry checks: zero default width */
    m.default_width = 0;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    m.default_width = 640;

    /* Inverted minimum/default bounds */
    m.min_width = 800;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    m.min_width = 200;

    /* Inverted default/maximum bounds */
    m.max_width = 500;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    m.max_width = 1920;

    /* Inverted height bounds */
    m.default_height = 1200;
    m.max_height = 1080;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    m.default_height = 480;

    /* Invalid capabilities */
    m.required_capabilities = 0x80000000;
    TEST_ASSERT(app_manifest_validate(&m) == -EINVAL);
    m.required_capabilities = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    TEST_ASSERT(app_manifest_validate(&m) == 0);
}

/* 3. Application Registry Registration and Query */
static void test_registry_registration_and_lookup(void) {
    app_registry_clear();
    TEST_ASSERT(app_registry_get_count() == 0);

    app_manifest_t m1, m2, m3;
    app_manifest_init_defaults(&m1, "org.zefite.terminal", "Terminal");
    strcpy(m1.binary_path, "/bin/term");
    m1.category = APP_CATEGORY_UTILITY;

    app_manifest_init_defaults(&m2, "org.zefite.calc", "Calculator");
    strcpy(m2.binary_path, "/bin/calc");
    m2.category = APP_CATEGORY_UTILITY;

    app_manifest_init_defaults(&m3, "org.zefite.settings", "Settings");
    strcpy(m3.binary_path, "/bin/settings");
    m3.category = APP_CATEGORY_SETTINGS;

    TEST_ASSERT(app_registry_register(&m1) == 0);
    TEST_ASSERT(app_registry_register(&m2) == 0);
    TEST_ASSERT(app_registry_register(&m3) == 0);
    TEST_ASSERT(app_registry_get_count() == 3);

    /* Lookup by ID */
    const app_manifest_t *ret1 = app_registry_lookup_by_id("org.zefite.terminal");
    TEST_ASSERT(ret1 != NULL);
    TEST_ASSERT(strcmp(ret1->name, "Terminal") == 0);

    const app_manifest_t *ret2 = app_registry_lookup_by_id("org.zefite.calc");
    TEST_ASSERT(ret2 != NULL);
    TEST_ASSERT(strcmp(ret2->name, "Calculator") == 0);

    const app_manifest_t *ret_bad = app_registry_lookup_by_id("org.zefite.unknown");
    TEST_ASSERT(ret_bad == NULL);

    /* Lookup by Index */
    const app_manifest_t *idx0 = app_registry_lookup_by_index(0);
    const app_manifest_t *idx1 = app_registry_lookup_by_index(1);
    const app_manifest_t *idx2 = app_registry_lookup_by_index(2);
    const app_manifest_t *idx3 = app_registry_lookup_by_index(3);

    TEST_ASSERT(idx0 != NULL);
    TEST_ASSERT(idx1 != NULL);
    TEST_ASSERT(idx2 != NULL);
    TEST_ASSERT(idx3 == NULL);
}

/* 4. Registry Duplicate Rejection and Capacity Limits */
static void test_registry_duplicate_rejection_and_capacity(void) {
    app_registry_clear();

    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.term", "Terminal");
    strcpy(m.binary_path, "/bin/term");
    TEST_ASSERT(app_registry_register(&m) == 0);

    /* Duplicate registration returns -EEXIST */
    TEST_ASSERT(app_registry_register(&m) == -EEXIST);

    /* Fill remaining slots up to APP_REGISTRY_MAX_APPS (32) */
    for (size_t i = 1; i < APP_REGISTRY_MAX_APPS; i++) {
        char id_buf[APP_ID_MAX];
        snprintf(id_buf, sizeof(id_buf), "org.zefite.app%zu", i);
        app_manifest_t extra;
        app_manifest_init_defaults(&extra, id_buf, "App");
        strcpy(extra.binary_path, "/bin/app");
        TEST_ASSERT(app_registry_register(&extra) == 0);
    }

    TEST_ASSERT(app_registry_get_count() == APP_REGISTRY_MAX_APPS);

    /* 33rd registration fails with -ENOSPC */
    app_manifest_t overflow;
    app_manifest_init_defaults(&overflow, "org.zefite.overflow", "Overflow");
    strcpy(overflow.binary_path, "/bin/overflow");
    TEST_ASSERT(app_registry_register(&overflow) == -ENOSPC);
}

/* 5. Registry Deregistration */
static void test_registry_deregistration(void) {
    app_registry_clear();

    app_manifest_t m1, m2;
    app_manifest_init_defaults(&m1, "org.zefite.app1", "App One");
    strcpy(m1.binary_path, "/bin/app1");
    app_manifest_init_defaults(&m2, "org.zefite.app2", "App Two");
    strcpy(m2.binary_path, "/bin/app2");

    TEST_ASSERT(app_registry_register(&m1) == 0);
    TEST_ASSERT(app_registry_register(&m2) == 0);
    TEST_ASSERT(app_registry_get_count() == 2);

    /* Deregister m1 */
    TEST_ASSERT(app_registry_unregister("org.zefite.app1") == 0);
    TEST_ASSERT(app_registry_get_count() == 1);
    TEST_ASSERT(app_registry_lookup_by_id("org.zefite.app1") == NULL);
    TEST_ASSERT(app_registry_lookup_by_id("org.zefite.app2") != NULL);

    /* Deregister nonexistent */
    TEST_ASSERT(app_registry_unregister("org.zefite.app1") == -ENOENT);

    /* Re-registration of m1 succeeds */
    TEST_ASSERT(app_registry_register(&m1) == 0);
    TEST_ASSERT(app_registry_get_count() == 2);
    TEST_ASSERT(app_registry_lookup_by_id("org.zefite.app1") != NULL);
}

/* 6. Application Launcher Initialization and Spawn Lifecycle */
static void test_launcher_initialization_and_spawn_lifecycle(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    /* Register manifest */
    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.terminal", "Terminal");
    m.entry_fn = dummy_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    /* Spawn instance */
    uint32_t inst_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.terminal", &inst_id) == 0);
    TEST_ASSERT(inst_id > 0);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 1);

    /* Query instance */
    app_instance_t *inst = app_launcher_get_instance(&launcher, inst_id);
    TEST_ASSERT(inst != NULL);
    TEST_ASSERT(inst->active == true);
    TEST_ASSERT(inst->state == APP_STATE_RUNNING);
    TEST_ASSERT(strcmp(inst->app_id, "org.zefite.terminal") == 0);
    TEST_ASSERT(inst->client_id > 0);
    TEST_ASSERT(inst->client_ep != NULL);
    TEST_ASSERT(channel_endpoint_is_connected(inst->client_ep));

    /* Query by app_id */
    app_instance_t *by_id = app_launcher_get_instance_by_app_id(&launcher, "org.zefite.terminal");
    TEST_ASSERT(by_id == inst);

    /* Query by pid */
    app_instance_t *by_pid = app_launcher_get_instance_by_pid(&launcher, inst->pid);
    TEST_ASSERT(by_pid == inst);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 7. Single-Instance Application Enforcement */
static void test_launcher_single_instance_enforcement(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.settings", "Settings");
    m.entry_fn = dummy_entry_fn;
    m.window_flags |= APP_WINDOW_FLAG_SINGLE_INSTANCE;
    TEST_ASSERT(app_registry_register(&m) == 0);

    /* First spawn succeeds */
    uint32_t id1 = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.settings", &id1) == 0);
    TEST_ASSERT(id1 > 0);

    /* Second spawn returns -EEXIST with out_instance_id matching id1 */
    uint32_t id2 = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.settings", &id2) == -EEXIST);
    TEST_ASSERT(id2 == id1);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 1);

    /* Terminate instance 1 */
    TEST_ASSERT(app_launcher_terminate(&launcher, id1, 0) == 0);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    /* Third spawn succeeds with new instance id */
    uint32_t id3 = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.settings", &id3) == 0);
    TEST_ASSERT(id3 > id1);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 1);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 8. Graceful Application Termination and Compositor Reclamation */
static void test_launcher_graceful_termination_and_compositor_reclamation(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.term", "Terminal");
    m.entry_fn = dummy_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    uint32_t inst_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.term", &inst_id) == 0);

    app_instance_t *inst = app_launcher_get_instance(&launcher, inst_id);
    TEST_ASSERT(inst != NULL);

    /* Application creates a window through its client library */
    uint32_t win_id = 0;
    rect_t bounds;
    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&inst->client, "Terminal", 50, 50, 400, 300, 0, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&comp_svc) >= 0);
    TEST_ASSERT(winclient_recv_create_window_resp(&inst->client, seq, &win_id, &bounds, 100) == 0);
    TEST_ASSERT(win_id > 0);
    TEST_ASSERT(comp.window_count == 1);

    /* Terminate application */
    TEST_ASSERT(app_launcher_terminate(&launcher, inst_id, 0) == 0);
    TEST_ASSERT(inst->state == APP_STATE_EXITED);
    TEST_ASSERT(inst->exit_code == 0);
    TEST_ASSERT(inst->active == false);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    /* Compositor windows registered to the client session must be purged */
    TEST_ASSERT(comp.window_count == 0);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 9. Process Crash Detection and Orphan Window Reclamation */
static void test_launcher_process_crash_and_orphan_cleanup(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.editor", "Editor");
    m.entry_fn = dummy_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    uint32_t inst_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.editor", &inst_id) == 0);

    app_instance_t *inst = app_launcher_get_instance(&launcher, inst_id);
    TEST_ASSERT(inst != NULL);
    pid_t target_pid = inst->pid;

    /* Create two windows */
    uint32_t win1 = 0, win2 = 0;
    rect_t b1, b2;
    uint16_t seq1 = 0, seq2 = 0;
    TEST_ASSERT(winclient_send_create_window(&inst->client, "Doc 1", 10, 10, 200, 200, 0, &seq1) == 0);
    TEST_ASSERT(winclient_send_create_window(&inst->client, "Doc 2", 30, 30, 200, 200, 0, &seq2) == 0);
    TEST_ASSERT(compositor_service_process_messages(&comp_svc) >= 0);
    TEST_ASSERT(winclient_recv_create_window_resp(&inst->client, seq1, &win1, &b1, 100) == 0);
    TEST_ASSERT(winclient_recv_create_window_resp(&inst->client, seq2, &win2, &b2, 100) == 0);
    TEST_ASSERT(comp.window_count == 2);

    /* Simulate process segmentation fault / crash notification (SIGSEGV = 139) */
    TEST_ASSERT(app_launcher_on_process_exit(&launcher, target_pid, 139, true /* is_crash */) == 0);

    TEST_ASSERT(inst->state == APP_STATE_CRASHED);
    TEST_ASSERT(inst->exit_code == 139);
    TEST_ASSERT(inst->active == false);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    /* All orphan windows from the crashed process must be destroyed */
    TEST_ASSERT(comp.window_count == 0);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 10. Launcher Kill and Concurrent Instance Capacity */
static void test_launcher_kill_and_capacity_limits(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.task", "Task App");
    m.entry_fn = dummy_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    /* Spawn one and kill it */
    uint32_t k_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.task", &k_id) == 0);
    TEST_ASSERT(app_launcher_kill(&launcher, k_id) == 0);
    app_instance_t *k_inst = app_launcher_get_instance(&launcher, k_id);
    TEST_ASSERT(k_inst->state == APP_STATE_KILLED);
    TEST_ASSERT(k_inst->active == false);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    /* Spawn up to APP_LAUNCHER_MAX_INSTANCES (16) */
    uint32_t spawned_ids[APP_LAUNCHER_MAX_INSTANCES];
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.task", &spawned_ids[i]) == 0);
    }
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == APP_LAUNCHER_MAX_INSTANCES);

    /* 17th spawn fails with -ENOSPC */
    uint32_t overflow_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.task", &overflow_id) == -ENOSPC);

    /* Terminate one instance */
    TEST_ASSERT(app_launcher_terminate(&launcher, spawned_ids[0], 0) == 0);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == APP_LAUNCHER_MAX_INSTANCES - 1);

    /* Now a new instance can be spawned */
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.task", &overflow_id) == 0);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == APP_LAUNCHER_MAX_INSTANCES);

    /* Destroy launcher cleanly */
    app_launcher_destroy(&launcher);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 0);

    compositor_service_destroy(&comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

int main(void) {
    printf("[test_app_launch] Initializing test harness...\n");
    init_test_environment();

    printf("[test_app_launch] Running test_manifest_initialization_defaults...\n");
    test_manifest_initialization_defaults();

    printf("[test_app_launch] Running test_manifest_validation_failures...\n");
    test_manifest_validation_failures();

    printf("[test_app_launch] Running test_registry_registration_and_lookup...\n");
    test_registry_registration_and_lookup();

    printf("[test_app_launch] Running test_registry_duplicate_rejection_and_capacity...\n");
    test_registry_duplicate_rejection_and_capacity();

    printf("[test_app_launch] Running test_registry_deregistration...\n");
    test_registry_deregistration();

    printf("[test_app_launch] Running test_launcher_initialization_and_spawn_lifecycle...\n");
    test_launcher_initialization_and_spawn_lifecycle();

    printf("[test_app_launch] Running test_launcher_single_instance_enforcement...\n");
    test_launcher_single_instance_enforcement();

    printf("[test_app_launch] Running test_launcher_graceful_termination_and_compositor_reclamation...\n");
    test_launcher_graceful_termination_and_compositor_reclamation();

    printf("[test_app_launch] Running test_launcher_process_crash_and_orphan_cleanup...\n");
    test_launcher_process_crash_and_orphan_cleanup();

    printf("[test_app_launch] Running test_launcher_kill_and_capacity_limits...\n");
    test_launcher_kill_and_capacity_limits();

    printf("[test_app_launch] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
