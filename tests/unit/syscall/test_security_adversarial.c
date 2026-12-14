#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/syscall.h"
#include "zefite/identity.h"
#include "zefite/capability.h"
#include "zefite/ipc.h"
#include "zefite/service.h"
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/arch/x86_64/boundary.h"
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

static void test_adversarial_memory_isolation(void) {
    printf("[TEST] Memory Isolation: kernel probes, address wrapping, canonical holes... ");

    /* 1. Direct probe of high kernel virtual address space */
    uint64_t kernel_addr = 0xFFFF800000000000ULL;
    int64_t ret = syscall_dispatch(SYS_write, CAP_STDOUT_HANDLE, kernel_addr, 64, 0, 0, 0);
    assert(ret == -EFAULT);

    ret = syscall_dispatch(SYS_read, CAP_STDIN_HANDLE, kernel_addr, 64, 0, 0, 0);
    assert(ret == -EFAULT);

    /* 2. 64-bit integer overflow wrapping attack (addr + len wraps around 0) */
    uint64_t wrap_addr = 0xFFFFFFFFFFFFFFF0ULL;
    ret = syscall_dispatch(SYS_write, CAP_STDOUT_HANDLE, wrap_addr, 32, 0, 0, 0);
    assert(ret == -EFAULT);

    ret = syscall_dispatch(SYS_read, CAP_STDIN_HANDLE, wrap_addr, 32, 0, 0, 0);
    assert(ret == -EFAULT);

    /* 3. Non-canonical address hole (between user canonical limit and kernel space) */
    uint64_t non_canonical = 0x0000800000000000ULL;
    ret = syscall_dispatch(SYS_write, CAP_STDOUT_HANDLE, non_canonical, 64, 0, 0, 0);
    assert(ret == -EFAULT);

    /* 4. Mandatory buffer null pointer injection */
    ret = syscall_dispatch(SYS_sysinfo, 0, 0, 0, 0, 0, 0);
    assert(ret == -EFAULT);

    /* 5. Unaligned pointer injection where alignment is strictly required */
    uint64_t unaligned_addr = 0x1001ULL; /* Not 4-byte aligned */
    ret = syscall_dispatch(SYS_futex, unaligned_addr, 0, 0, 0, 0, 0);
    assert(ret == -EINVAL);

    /* 6. Zero length mmap / munmap */
    ret = syscall_dispatch(SYS_mmap, 0x200000, 0, 0, 0, 0, 0);
    assert(ret == -EINVAL);

    ret = syscall_dispatch(SYS_munmap, 0x200000, 0, 0, 0, 0, 0);
    assert(ret == -EINVAL);

    printf("PASS\n");
}

static void test_adversarial_handle_and_capabilities(void) {
    printf("[TEST] Capability Security: forged handles, right escalation, non-transfer tokens... ");

    process_t *proc = process_create("adv_cap_proc", process_get_kernel_process(), aspace_create());
    assert(proc != NULL);
    process_set_current(proc);

    /* 1. Forged handle identifiers */
    assert(syscall_dispatch(SYS_close, (uint64_t)-1, 0, 0, 0, 0, 0) == -EBADF);
    assert(syscall_dispatch(SYS_close, 256, 0, 0, 0, 0, 0) == -EBADF);
    assert(syscall_dispatch(SYS_close, 9999, 0, 0, 0, 0, 0) == -EBADF);

    char test_buf[64] = "adversarial payload";

    /* 2. Read-only handle attempting write operation (Right Escalation Attack) */
    capability_t ro_cap;
    ro_cap.type = CAP_TYPE_CONSOLE;
    ro_cap.rights = CAP_RIGHT_READ; /* Only read rights */
    ro_cap.object = NULL;

    handle_t ro_h = handle_allocate(&proc->handles, ro_cap);
    assert(ro_h != INVALID_HANDLE);

    /* Attempting write using read-only handle must return -EPERM */
    int64_t ret = syscall_dispatch(SYS_write, ro_h, (uint64_t)test_buf, 10, 0, 0, 0);
    assert(ret == -EPERM);

    /* 3. Write-only handle attempting read operation */
    capability_t wo_cap;
    wo_cap.type = CAP_TYPE_CONSOLE;
    wo_cap.rights = CAP_RIGHT_WRITE; /* Only write rights */
    wo_cap.object = NULL;

    handle_t wo_h = handle_allocate(&proc->handles, wo_cap);
    assert(wo_h != INVALID_HANDLE);

    ret = syscall_dispatch(SYS_read, wo_h, (uint64_t)test_buf, 10, 0, 0, 0);
    assert(ret == -EPERM);

    /* 4. Non-transferable capability token leakage over IPC channel */
    handle_t ends[2];
    assert(syscall_dispatch(SYS_channel_create, (uint64_t)ends, 0, 0, 0, 0, 0) == 0);

    /* Create capability WITHOUT CAP_RIGHT_TRANSFER */
    capability_t nontransfer_cap;
    nontransfer_cap.type = CAP_TYPE_MEMORY;
    nontransfer_cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE; /* No CAP_RIGHT_TRANSFER */
    nontransfer_cap.object = (void *)0xDEADBEEF;

    handle_t nontransfer_h = handle_allocate(&proc->handles, nontransfer_cap);
    assert(nontransfer_h != INVALID_HANDLE);

    zefite_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.opcode = 0x10;
    msg.payload_size = 8;
    memcpy(msg.payload, "exploit", 8);
    msg.handle_count = 1;
    msg.handles[0] = nontransfer_h;

    /* Attempting to send non-transferable handle over channel must fail closed with -EPERM */
    ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
    assert(ret == -EPERM);

    /* 5. Revocation enforcement: revoke specific right (write) from a read-write capability */
    capability_t rw_cap;
    rw_cap.type = CAP_TYPE_CONSOLE;
    rw_cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    rw_cap.object = NULL;

    handle_t rw_h = handle_allocate(&proc->handles, rw_cap);
    assert(rw_h != INVALID_HANDLE);

    assert(handle_revoke(&proc->handles, rw_h, CAP_RIGHT_WRITE) == 0);
    capability_t lookup_cap;
    assert(handle_lookup(&proc->handles, rw_h, CAP_RIGHT_READ, &lookup_cap) == 0);
    assert(handle_lookup(&proc->handles, rw_h, CAP_RIGHT_WRITE, &lookup_cap) == -EPERM);
    assert(syscall_dispatch(SYS_write, rw_h, (uint64_t)test_buf, 10, 0, 0, 0) == -EPERM);

    /* 6. Cross-process handle theft resistance */
    process_t *proc_victim = process_create("victim_proc", process_get_kernel_process(), aspace_create());
    assert(proc_victim != NULL);

    capability_t secret_cap;
    secret_cap.type = CAP_TYPE_CONSOLE;
    secret_cap.rights = CAP_RIGHT_WRITE;
    secret_cap.object = (void *)0xCAFEBABE;
    handle_t victim_h = handle_allocate_exact(&proc_victim->handles, 15, secret_cap);
    assert(victim_h == 15);

    /* Attacker (current process) attempts to use victim's handle 15 */
    ret = syscall_dispatch(SYS_write, 15, (uint64_t)test_buf, 10, 0, 0, 0);
    assert(ret == -EBADF);

    process_set_current(NULL);
    printf("PASS\n");
}

static void test_adversarial_ipc_channel_transport(void) {
    printf("[TEST] IPC Channel Transport: payload overflow, queue saturation, peer exit... ");

    process_t *proc = process_create("adv_ipc_proc", process_get_kernel_process(), aspace_create());
    assert(proc != NULL);
    process_set_current(proc);

    handle_t ends[2];
    assert(syscall_dispatch(SYS_channel_create, (uint64_t)ends, 0, 0, 0, 0, 0) == 0);

    /* 1. Oversized payload attack (payload_size > IPC_MAX_PAYLOAD_SIZE) */
    zefite_msg_t oversized_msg;
    memset(&oversized_msg, 0, sizeof(oversized_msg));
    oversized_msg.opcode = 1;
    oversized_msg.payload_size = IPC_MAX_PAYLOAD_SIZE + 1; /* 1025 bytes */

    int64_t ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&oversized_msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
    assert(ret == -EMSGSIZE);

    /* 2. Oversized handle count attack (handle_count > IPC_MAX_ATTACHED_HANDLES) */
    zefite_msg_t bad_handles_msg;
    memset(&bad_handles_msg, 0, sizeof(bad_handles_msg));
    bad_handles_msg.opcode = 1;
    bad_handles_msg.payload_size = 16;
    bad_handles_msg.handle_count = IPC_MAX_ATTACHED_HANDLES + 1; /* 5 handles */

    ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&bad_handles_msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
    assert(ret == -EINVAL);

    /* 3. Queue exhaustion attack (flooding channel beyond IPC_CHANNEL_QUEUE_CAPACITY) */
    zefite_msg_t valid_msg;
    memset(&valid_msg, 0, sizeof(valid_msg));
    valid_msg.opcode = 0xAA;
    valid_msg.payload_size = 16;
    memcpy(valid_msg.payload, "normal_message", 15);

    for (size_t i = 0; i < IPC_CHANNEL_QUEUE_CAPACITY; i++) {
        ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&valid_msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
        assert(ret == 0);
    }

    /* 17th non-blocking message must fail with -EAGAIN without blocking or crashing */
    ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&valid_msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
    assert(ret == -EAGAIN);

    /* 4. Peer disconnection attack (closed peer must return -EPIPE) */
    assert(syscall_dispatch(SYS_close, ends[1], 0, 0, 0, 0, 0) == 0);

    /* Send to disconnected endpoint returns -EPIPE */
    ret = syscall_dispatch(SYS_channel_send, ends[0], (uint64_t)&valid_msg, IPC_FLAG_NONBLOCK, 0, 0, 0);
    assert(ret == -EPIPE);

    process_set_current(NULL);
    printf("PASS\n");
}

static void test_adversarial_syscall_abi_fuzzing(void) {
    printf("[TEST] Syscall ABI Fuzzing: out-of-bounds numbers, unmapped slots, unbounded strings... ");

    /* 1. Syscall number at limit and beyond limit */
    assert(syscall_dispatch(SYS_MAX_SYSCALL, 0, 0, 0, 0, 0, 0) == -ENOSYS);
    assert(syscall_dispatch(SYS_MAX_SYSCALL + 10, 0, 0, 0, 0, 0, 0) == -ENOSYS);
    assert(syscall_dispatch(0x7FFFFFFF, 0, 0, 0, 0, 0, 0) == -ENOSYS);

    /* 2. Unregistered / unmapped syscall slots */
    assert(syscall_dispatch(8, 0, 0, 0, 0, 0, 0) == -ENOSYS);
    assert(syscall_dispatch(9, 0, 0, 0, 0, 0, 0) == -ENOSYS);
    assert(syscall_dispatch(13, 0, 0, 0, 0, 0, 0) == -ENOSYS);

    /* 3. Unbounded string attack (string exceeding SYS_MAX_PATH_LEN without null terminator) */
    char long_path[SYS_MAX_PATH_LEN + 128];
    memset(long_path, 'A', sizeof(long_path));
    /* long_path has no null terminator */

    int64_t ret = syscall_dispatch(SYS_spawn, (uint64_t)long_path, 0, 0, 0, 0, 0);
    assert(ret == -ENAMETOOLONG);

    ret = syscall_dispatch(SYS_open, (uint64_t)long_path, 0, 0, 0, 0, 0);
    assert(ret == -ENAMETOOLONG);

    /* 4. String pointer in kernel memory space */
    ret = syscall_dispatch(SYS_spawn, 0xFFFF800000000000ULL, 0, 0, 0, 0, 0);
    assert(ret == -EFAULT);

    printf("PASS\n");
}

static void test_adversarial_supervisor_crash_storm(void) {
    printf("[TEST] Supervisor Crash Storm: rapid crash bursts, unauthorized control ops... ");
    process_set_current(process_get_kernel_process());

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.storm_target", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_ON_FAILURE;
    cfg.max_restarts = 3;
    cfg.restart_window_ms = 5000;
    cfg.restart_delay_ms = 0;

    service_id_t id = 0;
    assert(service_register(&cfg, &id) == 0);
    assert(service_start(id) == 0);

    /* Rapid crash burst: 20 consecutive crashes */
    for (int i = 0; i < 20; i++) {
        service_status_t status;
        if (service_get_status(id, &status) == 0 && status.pid != PROCESS_INVALID_PID) {
            process_t *proc = process_lookup_ref(status.pid);
            if (proc != NULL) {
                process_exit(proc, -1);
                process_unref(proc);
            }
        }
    }

    /* Flapping defense must have arrested the storm: state is FAILED, is_flapping is true */
    service_status_t final_status;
    assert(service_get_status(id, &final_status) == 0);
    assert(final_status.state == SERVICE_STATE_FAILED);
    assert(final_status.is_flapping == true);
    assert(final_status.pid == PROCESS_INVALID_PID);

    /* Unauthorized / invalid service control operations */
    assert(syscall_dispatch(SYS_service_ctrl, 0, id, 0, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_service_ctrl, 999, id, 0, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_START, 0, 0, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_START, SERVICE_MAX_COUNT + 1, 0, 0, 0, 0) == -EINVAL);

    assert(service_unregister(id) == 0);
    printf("PASS\n");
}

static void test_waitpid_failed_status_preserves_reap(void) {
    printf("[TEST] Waitpid Atomicity: failed status delivery preserves zombie for valid reap... ");

    process_t *parent = process_create("wait_parent", NULL, NULL);
    assert(parent != NULL);
    process_set_current(parent);

    /* Read-only mapped user page: passes numeric range validation, fails effective write check */
    int64_t ro_addr = syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_READ, 0, 0, 0);
    assert(ro_addr == (int64_t)ASPACE_USER_MMAP_BASE);

    process_t *child1 = process_create("wait_child1", parent, NULL);
    assert(child1 != NULL);
    pid_t pid1 = child1->pid;
    process_exit(child1, 77);

    /* Unaligned / kernel / read-only status delivery must fail closed without reaping child1 */
    assert(syscall_dispatch(SYS_waitpid, (uint64_t)pid1, 0x1001ULL, 0, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_waitpid, (uint64_t)pid1, KERNEL_SPACE_MIN_ADDR, 0, 0, 0, 0) == -EFAULT);
    assert(syscall_dispatch(SYS_waitpid, (uint64_t)pid1, (uint64_t)ro_addr, 0, 0, 0, 0) == -EFAULT);

    /* Subsequent valid wait must still reap child1 and deliver its exit status */
    int reaped_status = -1;
    int64_t rc = syscall_dispatch(SYS_waitpid, (uint64_t)pid1, (uint64_t)&reaped_status, 0, 0, 0, 0);
    assert(rc == (int64_t)pid1);
    assert(reaped_status == 77);
    assert(syscall_dispatch(SYS_waitpid, (uint64_t)pid1, (uint64_t)&reaped_status, 0, 0, 0, 0) == -ECHILD);

    /* Repeat with wildcard waitpid(-1) against a second zombie child */
    process_t *child2 = process_create("wait_child2", parent, NULL);
    assert(child2 != NULL);
    pid_t pid2 = child2->pid;
    process_exit(child2, 91);

    assert(syscall_dispatch(SYS_waitpid, (uint64_t)-1, (uint64_t)ro_addr, 0, 0, 0, 0) == -EFAULT);
    reaped_status = -1;
    rc = syscall_dispatch(SYS_waitpid, (uint64_t)-1, (uint64_t)&reaped_status, 0, 0, 0, 0);
    assert(rc == (int64_t)pid2);
    assert(reaped_status == 91);
    assert(syscall_dispatch(SYS_waitpid, (uint64_t)-1, (uint64_t)&reaped_status, 0, 0, 0, 0) == -ECHILD);

    process_set_current(process_get_kernel_process());
    process_destroy(parent);
    printf("PASS\n");
}

static void test_mmap_process_isolation_and_wx_policy(void) {
    printf("[TEST] Mmap/Mprotect Policy: per-process free search and strict W^X... ");

    process_t *proc_a = process_create("mmap_proc_a", NULL, NULL);
    process_t *proc_b = process_create("mmap_proc_b", NULL, NULL);
    assert(proc_a != NULL && proc_b != NULL);

    /* W^X and unknown protection bits must be rejected by SYS_mmap without side effects */
    process_set_current(proc_a);
    assert(syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_WRITE | SYS_PROT_EXEC, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, 0x80, 0, 0, 0) == -EINVAL);

    /* Hintless allocation in proc_a starts at ASPACE_USER_MMAP_BASE */
    int64_t a1 = syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_READ | SYS_PROT_WRITE, 0, 0, 0);
    assert(a1 == (int64_t)ASPACE_USER_MMAP_BASE);

    /* Fixed allocation occupies next page; hintless allocation must skip over it */
    uint64_t occupied = ASPACE_USER_MMAP_BASE + PAGE_SIZE;
    assert(syscall_dispatch(SYS_mmap, occupied, PAGE_SIZE, SYS_PROT_READ, 0, 0, 0) == (int64_t)occupied);
    int64_t a2 = syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_EXEC, 0, 0, 0);
    assert(a2 == (int64_t)(occupied + PAGE_SIZE));

    /* Verify translated page permissions on proc_a mappings */
    uint64_t pflags = 0;
    assert(aspace_get_page_flags(proc_a->aspace, (uint64_t)a1, &pflags) == ASPACE_OK);
    assert((pflags & VMM_FLAG_WRITABLE) != 0);
    assert((pflags & VMM_FLAG_NO_EXEC) != 0);

    assert(aspace_get_page_flags(proc_a->aspace, (uint64_t)a2, &pflags) == ASPACE_OK);
    assert((pflags & VMM_FLAG_WRITABLE) == 0);
    assert((pflags & VMM_FLAG_NO_EXEC) == 0);

    /* SYS_mprotect must reject W^X and unknown bits, and allow valid read-only transition */
    assert(syscall_dispatch(SYS_mprotect, (uint64_t)a1, PAGE_SIZE, SYS_PROT_WRITE | SYS_PROT_EXEC, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_mprotect, (uint64_t)a1, PAGE_SIZE, 0x40, 0, 0, 0) == -EINVAL);
    assert(syscall_dispatch(SYS_mprotect, (uint64_t)a1, PAGE_SIZE, SYS_PROT_READ, 0, 0, 0) == 0);
    assert(aspace_get_page_flags(proc_a->aspace, (uint64_t)a1, &pflags) == ASPACE_OK);
    assert((pflags & VMM_FLAG_WRITABLE) == 0);
    assert((pflags & VMM_FLAG_NO_EXEC) != 0);

    /* Second process starts its own independent hintless sequence at ASPACE_USER_MMAP_BASE */
    process_set_current(proc_b);
    int64_t b1 = syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_READ | SYS_PROT_WRITE, 0, 0, 0);
    assert(b1 == (int64_t)ASPACE_USER_MMAP_BASE);
    int64_t b2 = syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_READ, 0, 0, 0);
    assert(b2 == (int64_t)(ASPACE_USER_MMAP_BASE + PAGE_SIZE));

    process_set_current(process_get_kernel_process());
    process_destroy(proc_a);
    process_destroy(proc_b);
    printf("PASS\n");
}

static void test_unprivileged_and_missing_current_isolation(void) {
    printf("[TEST] Process Credentials: missing-current and unprivileged parentless isolation... ");

    service_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.name, "sys.priv_guard", sizeof(cfg.name));
    cfg.restart_policy = SERVICE_RESTART_NEVER;
    service_id_t svc_id = 0;
    assert(service_register(&cfg, &svc_id) == 0);

    const char *dev = "/dev/vda";
    const char *mp = "/mnt/test";
    const char *fs = "ext2";
    const char *path = "/etc/version";

    /* Missing-current process must fail closed without falling back to kernel_process */
    process_set_current(NULL);
    assert(process_get_current() == NULL);
    assert(syscall_dispatch(SYS_open, (uint64_t)path, 0, 0, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_mmap, 0, PAGE_SIZE, SYS_PROT_READ, 0, 0, 0) == -ENOMEM);
    assert(syscall_dispatch(SYS_mount, (uint64_t)dev, (uint64_t)mp, (uint64_t)fs, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_umount, (uint64_t)mp, 0, 0, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_START, svc_id, 0, 0, 0, 0) == -EPERM);

    /* Parentless process defaults to UID_USER and cannot invoke privileged syscalls */
    process_t *unpriv = process_create("unpriv_proc", NULL, NULL);
    assert(unpriv != NULL);
    assert(process_get_uid(unpriv) == UID_USER);
    assert(process_get_gid(unpriv) == GID_USER);

    process_set_current(unpriv);
    assert(syscall_dispatch(SYS_mount, (uint64_t)dev, (uint64_t)mp, (uint64_t)fs, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_umount, (uint64_t)mp, 0, 0, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_START, svc_id, 0, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_STOP, svc_id, 0, 0, 0, 0) == -EPERM);
    assert(syscall_dispatch(SYS_service_ctrl, SERVICE_CTRL_RESTART, svc_id, 0, 0, 0, 0) == -EPERM);
    assert(process_set_credentials(unpriv, UID_ROOT, GID_ROOT) == -EPERM);

    process_set_current(process_get_kernel_process());
    process_destroy(unpriv);
    assert(service_unregister(svc_id) == 0);
    printf("PASS\n");
}

static void test_capability_clone_and_revoke_isolation(void) {
    printf("[TEST] Capability Lifetime: kernel-child cloning after supervisor churn and failed-send ref balance... ");

    /* Kernel process retains live supervisor channel handles from earlier tests;
     * cloning into child and destroying child must leave kernel handles intact. */
    process_t *child1 = process_create("cp01_kchild1", process_get_kernel_process(), NULL);
    process_t *child2 = process_create("cp01_kchild2", process_get_kernel_process(), NULL);
    assert(child1 != NULL && child2 != NULL);

    process_set_current(child1);
    handle_t ends[2] = { INVALID_HANDLE, INVALID_HANDLE };
    assert(syscall_dispatch(SYS_channel_create, (uint64_t)ends, 0, 0, 0, 0, 0) == 0);

    /* Transferable channel handle in child1 cloned into grandchild */
    process_t *grandchild = process_create("cp01_grandchild", child1, NULL);
    assert(grandchild != NULL);

    /* Closing ends[1] in child1 preserves peer because grandchild holds a clone */
    assert(syscall_dispatch(SYS_close, (uint64_t)ends[1], 0, 0, 0, 0, 0) == 0);
    zefite_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.opcode = 1;
    msg.handle_count = 1;
    msg.handles[0] = ends[0];
    assert(syscall_dispatch(SYS_channel_send, (uint64_t)ends[0], (uint64_t)&msg, IPC_FLAG_NONBLOCK, 0, 0, 0) == 0);

    /* Destroying grandchild closes the last reference to ends[1]; failed send (-EPIPE) must not leak */
    process_destroy(grandchild);
    assert(syscall_dispatch(SYS_channel_send, (uint64_t)ends[0], (uint64_t)&msg, IPC_FLAG_NONBLOCK, 0, 0, 0) == -EPIPE);

    process_set_current(process_get_kernel_process());
    process_destroy(child1);
    process_destroy(child2);
    printf("PASS\n");
}

int main(void) {
    printf("=== Zefite OS Unit Tests: Phase P11 Security Boundary Adversarial Testing ===\n");
    setup_test_environment();

    test_adversarial_memory_isolation();
    test_adversarial_handle_and_capabilities();
    test_adversarial_ipc_channel_transport();
    test_adversarial_syscall_abi_fuzzing();
    test_adversarial_supervisor_crash_storm();
    test_waitpid_failed_status_preserves_reap();
    test_mmap_process_isolation_and_wx_policy();
    test_unprivileged_and_missing_current_isolation();
    test_capability_clone_and_revoke_isolation();

    printf("All Phase P11 Security Boundary Adversarial Tests Passed Successfully!\n");
    return 0;
}
