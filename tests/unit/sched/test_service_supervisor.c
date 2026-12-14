#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/service.h"
#include "zefite/capability.h"
#include "zefite/syscall.h"
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/errno.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[4 * 1024 * 1024] __attribute__((aligned(16)));

static void setup_test_environment(void) {
    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    service_supervisor_init();
}

static void test_supervisor_initialization(void) {
    printf("[TEST] Supervisor initialization and registry limits... ");

    assert(service_get_registered_count() == 0);
    assert(service_get_active_count() == 0);

    service_id_t id = 999;
    assert(service_lookup_by_name("nonexistent", &id) == -ENOENT);
    assert(service_lookup_by_pid(1234, &id) == -ENOENT);

    service_status_t status;
    assert(service_get_status(SERVICE_INVALID_ID, &status) == -EINVAL);
    assert(service_get_status(SERVICE_MAX_COUNT + 1, &status) == -EINVAL);
    assert(service_get_status(1, &status) == -ENOENT);

    printf("PASS\n");
}

static void test_service_registration_validation(void) {
    printf("[TEST] Service registration validation and name uniqueness... ");

    service_id_t id = 0;
    assert(service_register(NULL, &id) == -EINVAL);
    assert(service_register(NULL, NULL) == -EINVAL);

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    assert(service_register(&cfg, &id) == -EINVAL);

    /* Invalid restart policy */
    strncpy(cfg.name, "sys.test", sizeof(cfg.name));
    cfg.restart_policy = (service_restart_policy_t)99;
    assert(service_register(&cfg, &id) == -EINVAL);

    /* Valid registration */
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(id == 1);
    assert(service_get_registered_count() == 1);

    /* Duplicate registration returns -EEXIST */
    service_id_t dup_id = 0;
    assert(service_register(&cfg, &dup_id) == -EEXIST);

    /* Lookup by name */
    service_id_t looked_up = 0;
    assert(service_lookup_by_name("sys.test", &looked_up) == 0);
    assert(looked_up == 1);

    /* Unregister */
    assert(service_unregister(1) == 0);
    assert(service_get_registered_count() == 0);
    assert(service_lookup_by_name("sys.test", &looked_up) == -ENOENT);

    printf("PASS\n");
}

static void test_service_start_and_stop(void) {
    printf("[TEST] Service start, PID assignment, control channel, and stop... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.vfs", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_NEVER;
    cfg.max_restarts = 2;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t vfs_id = 0;
    assert(service_register(&cfg, &vfs_id) == 0);
    assert(vfs_id == 1);

    service_status_t status;
    assert(service_get_status(vfs_id, &status) == 0);
    assert(status.state == SERVICE_STATE_STOPPED);
    assert(status.pid == PROCESS_INVALID_PID);

    /* Start the service */
    assert(service_start(vfs_id) == 0);
    assert(service_get_active_count() == 1);

    assert(service_get_status(vfs_id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.pid > 0);
    assert(status.supervisor_channel != INVALID_HANDLE);
    assert(status.service_channel == HANDLE_SERVICE_CONTROL);

    /* Double start returns -EALREADY */
    assert(service_start(vfs_id) == -EALREADY);

    /* Stop the service */
    assert(service_stop(vfs_id, 0) == 0);
    assert(service_get_active_count() == 0);

    assert(service_get_status(vfs_id, &status) == 0);
    assert(status.state == SERVICE_STATE_STOPPED);
    assert(status.pid == PROCESS_INVALID_PID);

    /* Stop on stopped service is idempotent */
    assert(service_stop(vfs_id, 0) == 0);

    assert(service_unregister(vfs_id) == 0);
    printf("PASS\n");
}

static void test_restart_policy_never(void) {
    printf("[TEST] Restart policy RESTART_NEVER (no restart on exit/crash)... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.oneshot", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_NEVER;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    pid_t pid = status.pid;
    assert(pid > 0);

    /* Simulate crash termination */
    process_t *proc = process_lookup(pid);
    assert(proc != NULL);
    process_exit(proc, -1);

    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_STOPPED);
    assert(status.pid == PROCESS_INVALID_PID);
    assert(status.restart_count == 0);
    assert(status.total_restarts == 0);

    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_restart_policy_on_failure(void) {
    printf("[TEST] Restart policy RESTART_ON_FAILURE (clean exit stays stopped, crash restarts)... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.worker", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    pid_t pid1 = status.pid;

    /* Clean exit (code 0) should NOT trigger restart */
    process_t *proc1 = process_lookup(pid1);
    assert(proc1 != NULL);
    process_exit(proc1, 0);

    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_STOPPED);
    assert(status.pid == PROCESS_INVALID_PID);
    assert(status.restart_count == 0);

    /* Start again and simulate crash (code -1) */
    assert(service_start(id) == 0);
    assert(service_get_status(id, &status) == 0);
    pid_t pid2 = status.pid;
    assert(pid2 != pid1);

    process_t *proc2 = process_lookup(pid2);
    assert(proc2 != NULL);
    process_exit(proc2, -1);

    /* Supervisor should have triggered automatic restart! */
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 1);
    assert(status.total_restarts == 1);
    assert(status.pid != pid2);
    assert(status.pid > 0);

    assert(service_stop(id, 0) == 0);
    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_restart_policy_always(void) {
    printf("[TEST] Restart policy RESTART_ALWAYS (restarts even on exit code 0)... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.always", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ALWAYS;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    pid_t pid1 = status.pid;

    /* Clean exit code 0 under RESTART_ALWAYS triggers restart */
    process_t *proc1 = process_lookup(pid1);
    assert(proc1 != NULL);
    process_exit(proc1, 0);

    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 1);
    assert(status.pid != pid1);

    assert(service_stop(id, 0) == 0);
    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_flapping_loop_prevention(void) {
    printf("[TEST] Flapping detection and restart loop prevention... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.flapper", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 3; /* Max 3 restarts within window */
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    /* Crash 1: restarts (restart_count = 1) */
    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 1);
    assert(status.is_flapping == false);

    /* Crash 2: restarts (restart_count = 2) */
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 2);
    assert(status.is_flapping == false);

    /* Crash 3: restarts (restart_count = 3) */
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 3);
    assert(status.is_flapping == false);

    /* Crash 4: Exceeds max_restarts=3 within window! Must trigger flapping defense */
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_FAILED);
    assert(status.is_flapping == true);
    assert(status.pid == PROCESS_INVALID_PID);

    /* Verify subsequent ticks do not start it */
    service_supervisor_tick(timer_get_uptime_ms());
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_FAILED);
    assert(status.is_flapping == true);

    /* Manual restart resets flapping flag */
    assert(service_restart(id) == 0);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.is_flapping == false);
    assert(status.restart_count == 0);

    assert(service_stop(id, 0) == 0);
    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_restart_window_reset(void) {
    printf("[TEST] Restart window expiry resets flapping counter... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.windowed", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 2;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    /* Crash 1: restart_count = 1 */
    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.restart_count == 1);
    assert(status.state == SERVICE_STATE_RUNNING);

    /* Advance time by 600 ticks (6000 ms at 100 Hz), exceeding 5000 ms window */
    for (int i = 0; i < 600; i++) {
        timer_on_tick();
    }

    /* Crash 2: Since window expired, this starts a new window: restart_count should be 1, NOT 2 */
    process_exit(process_lookup(status.pid), -1);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.restart_count == 1);
    assert(status.total_restarts == 2);
    assert(status.is_flapping == false);

    assert(service_stop(id, 0) == 0);
    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_delayed_restart_via_tick(void) {
    printf("[TEST] Delayed restart backoff handled by supervisor tick... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.delayed", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ALWAYS;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 200; /* 200 ms backoff delay */

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    pid_t pid1 = status.pid;

    /* Crash */
    process_exit(process_lookup(pid1), -1);

    /* Immediately after exit, state is CRASHED with pending restart */
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_CRASHED);
    assert(status.pid == PROCESS_INVALID_PID);

    /* Advance by 10 ticks (100 ms) - less than 200 ms */
    for (int i = 0; i < 10; i++) {
        timer_on_tick();
    }
    service_supervisor_tick(timer_get_uptime_ms());
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_CRASHED);

    /* Advance by another 15 ticks (150 ms, total 250 ms >= 200 ms) */
    for (int i = 0; i < 15; i++) {
        timer_on_tick();
    }
    service_supervisor_tick(timer_get_uptime_ms());
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.pid > 0);
    assert(status.pid != pid1);

    assert(service_stop(id, 0) == 0);
    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_service_control_syscall_integration(void) {
    printf("[TEST] SYS_service_ctrl syscall dispatch and status validation... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.syscall_test", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);

    /* Start service via syscall */
    int64_t ret = syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_START, id, 0, 0, 0, 0);
    assert(ret == 0);

    /* Query status via syscall */
    service_status_t status_buf;
    memset(&status_buf, 0, sizeof(status_buf));
    ret = syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_STATUS, id, (uint64_t)&status_buf, 0, 0, 0);
    assert(ret == 0);
    assert(status_buf.id == id);
    assert(status_buf.state == SERVICE_STATE_RUNNING);
    assert(strcmp(status_buf.name, "sys.syscall_test") == 0);

    /* Stop service via syscall */
    ret = syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_STOP, id, 0, 0, 0, 0);
    assert(ret == 0);

    ret = syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_STATUS, id, (uint64_t)&status_buf, 0, 0, 0);
    assert(ret == 0);
    assert(status_buf.state == SERVICE_STATE_STOPPED);

    /* Invalid op */
    ret = syscall_dispatch(SYS_service_ctrl, 999, id, 0, 0, 0, 0);
    assert(ret == -EINVAL);

    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void sv01_dummy_worker(void *arg) {
    (void)arg;
}

static void test_worker_creation_failure_rollback_and_handle_cleanup(void) {
    printf("[TEST] SV01 worker allocation failure rollback and handle/frame cleanup... ");

    size_t base_procs = process_get_count();
    size_t base_active = service_get_active_count();
    uint64_t base_free_frames = pmm_get_free_frames();

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.sv01_worker", sizeof(cfg.name));
    cfg.entry_fn = sv01_dummy_worker;
    cfg.entry_arg = NULL;
    cfg.restart_policy = SERVICE_RESTART_NEVER;
    cfg.max_restarts = 2;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);

    /* Force worker thread allocation failure inside service_launch_locked */
    service_set_host_fail_next_worker_create(true);
    assert(service_start(id) == -ENOMEM);

    service_status_t status;
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_FAILED);
    assert(status.pid == PROCESS_INVALID_PID);
    assert(status.supervisor_channel == INVALID_HANDLE);
    assert(status.service_channel == INVALID_HANDLE);
    assert(service_get_active_count() == base_active);
    assert(process_get_count() == base_procs);
    assert(pmm_get_free_frames() == base_free_frames);

    /* Subsequent start with worker enabled succeeds and attaches a runnable thread */
    assert(service_start(id) == 0);
    assert(service_get_status(id, &status) == 0);
    assert(status.state == SERVICE_STATE_RUNNING);
    assert(status.pid > 0);
    assert(status.supervisor_channel != INVALID_HANDLE);
    assert(status.service_channel == HANDLE_SERVICE_CONTROL);
    assert(service_get_active_count() == base_active + 1);

    process_t *proc = process_lookup(status.pid);
    assert(proc != NULL);
    assert(proc->thread_count == 1);
    assert(proc->aspace != NULL && proc->aspace->refcount == 1);

    assert(service_stop(id, 0) == 0);
    assert(service_get_status(id, &status) == 0);
    assert(status.supervisor_channel == INVALID_HANDLE);

    /* Cleanly exercise repeated start/stop cycles without exhausting kproc handles */
    for (int i = 0; i < 20; i++) {
        assert(service_start(id) == 0);
        assert(service_stop(id, 0) == 0);
    }

    assert(service_unregister(id) == 0);
    assert(service_get_active_count() == base_active);
    printf("PASS\n");
}

int main(void) {
    printf("=== Zefite OS Unit Tests: Phase P10 Service Supervisor Subsystem ===\n");
    setup_test_environment();

    test_supervisor_initialization();
    test_service_registration_validation();
    test_service_start_and_stop();
    test_restart_policy_never();
    test_restart_policy_on_failure();
    test_restart_policy_always();
    test_flapping_loop_prevention();
    test_restart_window_reset();
    test_delayed_restart_via_tick();
    test_service_control_syscall_integration();
    test_worker_creation_failure_rollback_and_handle_cleanup();

    printf("All Phase P10 Service Supervisor Unit Tests Passed Successfully!\n");
    return 0;
}
