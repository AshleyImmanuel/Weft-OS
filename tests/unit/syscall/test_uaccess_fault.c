#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/syscall.h"
#include "zefite/uaccess.h"
#include "zefite/errno.h"
#include "zefite/panic.h"
#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/fault.h"
#include "zefite/process.h"
#include "zefite/thread.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t test_pmm_pool[512 * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static uint8_t test_pmm_bitmap[64];
static uint8_t test_heap_arena[128 * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));

static int panic_hook_calls = 0;
static const char *last_panic_msg = NULL;

static void mock_panic_hook(const char *msg) {
    panic_hook_calls++;
    last_panic_msg = msg;
}

static void init_subsystems(void) {
    pmm_init(test_pmm_bitmap, 512);
    pmm_set_base_address((uint64_t)(uintptr_t)test_pmm_pool);
    for (int i = 1; i < 512; i++) {
        pmm_free_frame((uint64_t)(uintptr_t)test_pmm_pool + (uint64_t)i * PAGE_SIZE);
    }

    assert(kmalloc_init(test_heap_arena, sizeof(test_heap_arena)) == 0);
    vmm_init(NULL);
    assert(aspace_init_subsystem() == ASPACE_OK);
    assert(thread_init_subsystem() == 0);
    assert(process_init_subsystem() == 0);
}

static void test_uaccess_multipage_permissions_strict(void) {
    uint8_t *backing = (uint8_t *)malloc(5 * PAGE_SIZE);
    assert(backing != NULL);
    uintptr_t aligned_va = ((uintptr_t)backing + PAGE_SIZE - 1U) & ~((uintptr_t)PAGE_SIZE - 1U);
    uint64_t p0 = (uint64_t)aligned_va;
    uint64_t p1 = p0 + PAGE_SIZE;
    uint64_t p2 = p0 + 2 * PAGE_SIZE; /* Intentionally unmapped */
    uint64_t p3 = p0 + 3 * PAGE_SIZE; /* Supervisor-only (no VMM_FLAG_USER) */
    (void)p2;
    assert(boundary_is_user_range(p0, 4 * PAGE_SIZE));

    memset((void *)(uintptr_t)p0, 'A', PAGE_SIZE);
    memset((void *)(uintptr_t)p1, 'B', PAGE_SIZE);

    aspace_t *asp = aspace_create();
    assert(asp != NULL);
    uint64_t f0 = pmm_alloc_frame();
    uint64_t f1 = pmm_alloc_frame();
    uint64_t f3 = pmm_alloc_frame();
    assert(f0 != PMM_FRAME_INVALID && f1 != PMM_FRAME_INVALID && f3 != PMM_FRAME_INVALID);
    assert(aspace_map(asp, p0, f0,
                      PAGE_SIZE, VMM_FLAG_PRESENT | VMM_FLAG_USER | VMM_FLAG_WRITABLE) == ASPACE_OK);
    assert(aspace_map(asp, p1, f1,
                      PAGE_SIZE, VMM_FLAG_PRESENT | VMM_FLAG_USER) == ASPACE_OK);
    /* Use vmm_map_page directly because aspace_map forces VMM_FLAG_USER. */
    assert(vmm_map_page(asp->pml4_virt, p3, f3,
                        VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE) == VMM_OK);

    process_t *proc = process_create("ua01_perm", process_get_kernel_process(), asp);
    assert(proc != NULL);
    process_set_current(proc);
    uaccess_set_host_strict_paging(true);

    /* Span p0 (RW) -> p1 (RO): READ allowed, WRITE rejected */
    assert(validate_user_ptr((const void *)(uintptr_t)(p0 + PAGE_SIZE - 16), 32, UACCESS_READ) == 0);
    assert(validate_user_ptr((const void *)(uintptr_t)(p0 + PAGE_SIZE - 16), 32, UACCESS_WRITE) == -EFAULT);

    char kbuf[64];
    memset(kbuf, 0, sizeof(kbuf));
    assert(copy_from_user(kbuf, (const void *)(uintptr_t)(p0 + PAGE_SIZE - 16), 32) == 0);
    assert(kbuf[0] == 'A' && kbuf[15] == 'A' && kbuf[16] == 'B' && kbuf[31] == 'B');
    assert(copy_to_user((void *)(uintptr_t)(p0 + PAGE_SIZE - 16), kbuf, 32) == -EFAULT);

    /* Span p1 (RO) -> p2 (unmapped): both READ and WRITE rejected */
    assert(validate_user_ptr((const void *)(uintptr_t)(p1 + PAGE_SIZE - 8), 16, UACCESS_READ) == -EFAULT);
    assert(copy_from_user(kbuf, (const void *)(uintptr_t)(p1 + PAGE_SIZE - 8), 16) == -EFAULT);

    /* Supervisor-only page p3 (missing USER bit) rejected for user access */
    assert(validate_user_ptr((const void *)(uintptr_t)p3, 16, UACCESS_READ) == -EFAULT);
    assert(copy_from_user(kbuf, (const void *)(uintptr_t)p3, 16) == -EFAULT);

    /* Bounded string ending before unmapped p2 succeeds; crossing into p2 fails with -EFAULT */
    char *tail_str = (char *)(uintptr_t)(p1 + PAGE_SIZE - 10);
    memcpy(tail_str, "hello_ok", 9); /* NUL at p1 + PAGE_SIZE - 2 */
    size_t out_len = 0;
    assert(validate_user_string(tail_str, 64, &out_len) == 0);
    assert(out_len == 8);
    assert(copy_string_from_user(kbuf, tail_str, 64) == 8);
    assert(strcmp(kbuf, "hello_ok") == 0);

    memcpy(tail_str, "0123456789", 10); /* No NUL inside p1; next byte crosses into unmapped p2 */
    assert(validate_user_string(tail_str, 64, &out_len) == -EFAULT);
    assert(copy_string_from_user(kbuf, tail_str, 64) == -EFAULT);
    assert(kbuf[0] == '\0');

    /* Syscall path (SYS_write / SYS_channel_create) rejects RO/unmapped user buffers */
    assert(syscall_dispatch(SYS_write, CAP_STDOUT_HANDLE, p1 + PAGE_SIZE - 8, 16, 0, 0, 0) == -EFAULT);
    assert(syscall_dispatch(SYS_channel_create, p1, 0, 0, 0, 0, 0) == -EFAULT);

    uaccess_set_host_strict_paging(false);
    process_set_current(NULL);
    process_destroy(proc);
    free(backing);
    printf("[PASS] test_uaccess_multipage_permissions_strict\n");
}

static void test_uaccess_midcopy_fault_recovery(void) {
    assert(page_fault_register_handler(uaccess_page_fault_handler) == 0);
    page_fault_reset_stats();

    char user_buf[64];
    char kern_buf[64];
    memset(user_buf, 'Z', sizeof(user_buf));
    memset(kern_buf, 0, sizeof(kern_buf));

    /* Mid-copy concurrent fault during copy_from_user recovers to -EFAULT */
    uaccess_set_host_fault_after_bytes(12);
    assert(copy_from_user(kern_buf, user_buf, 32) == -EFAULT);
    assert(*uaccess_get_fault_fixup_slot() == 0);

    /* Mid-copy concurrent fault during copy_to_user recovers to -EFAULT */
    uaccess_set_host_fault_after_bytes(8);
    assert(copy_to_user(user_buf, kern_buf, 32) == -EFAULT);
    assert(*uaccess_get_fault_fixup_slot() == 0);

    /* Mid-scan concurrent fault during copy_string_from_user clears output & returns -EFAULT */
    memcpy(user_buf, "unmapped_midway", 16);
    uaccess_set_host_fault_after_bytes(5);
    assert(copy_string_from_user(kern_buf, user_buf, sizeof(kern_buf)) == -EFAULT);
    assert(kern_buf[0] == '\0');
    assert(*uaccess_get_fault_fixup_slot() == 0);

    struct page_fault_stats stats;
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 3);
    assert(stats.handled_faults == 3);
    assert(stats.unhandled_faults == 0);
    assert(stats.write_faults == 1);

    /* Guard against swallowing real kernel NULL or kernel-half bugs even if fixup is set */
    struct interrupt_frame bad_kern_frame;
    memset(&bad_kern_frame, 0, sizeof(bad_kern_frame));
    bad_kern_frame.int_no = 14;
    bad_kern_frame.cs = KERNEL_CS;
    bad_kern_frame.rip = 0xFFFFFFFF80005000ULL;

    uint64_t *slot = uaccess_get_fault_fixup_slot();
    *slot = 0xFFFFFFFF80009000ULL;
    assert(uaccess_try_recover_fault(0x0ULL, 0ULL, &bad_kern_frame) == PAGE_FAULT_UNHANDLED);
    assert(uaccess_try_recover_fault(KERNEL_SPACE_MIN_ADDR, 0ULL, &bad_kern_frame) == PAGE_FAULT_UNHANDLED);
    assert(bad_kern_frame.rip == 0xFFFFFFFF80005000ULL);
    *slot = 0;

    printf("[PASS] test_uaccess_midcopy_fault_recovery\n");
}

static void test_user_vs_kernel_exception_containment(void) {
    assert(page_fault_register_handler(uaccess_page_fault_handler) == 0);
    panic_hook_calls = 0;
    last_panic_msg = NULL;
    kpanic_set_test_hook(mock_panic_hook);

    aspace_t *asp_bad = aspace_create();
    aspace_t *asp_peer = aspace_create();
    assert(asp_bad != NULL && asp_peer != NULL);

    process_t *proc_bad = process_create("faulty_app", process_get_kernel_process(), asp_bad);
    process_t *proc_peer = process_create("healthy_peer", process_get_kernel_process(), asp_peer);
    assert(proc_bad != NULL && proc_peer != NULL);

    /* Peer state before faulty app crashes */
    assert(proc_peer->state == PROCESS_STATE_EMBRYO || proc_peer->state == PROCESS_STATE_READY);

    /* Case A: Ring 3 user page fault must contain/terminate offending process without kernel panic */
    thread_set_current(NULL);
    process_set_current(proc_bad);
    exception_set_mock_cr2(0x00000000DEADBEEFULL);

    struct interrupt_frame user_pf;
    memset(&user_pf, 0, sizeof(user_pf));
    user_pf.int_no = 14;
    user_pf.err_code = PF_ERR_USER | PF_ERR_WRITE;
    user_pf.cs = USER_CS_SELECTOR;
    user_pf.ss = USER_DS_SELECTOR;
    user_pf.rip = 0x0000000000401234ULL;

    uint64_t before_contained = exception_get_contained_user_faults();
    exception_handler(&user_pf);
    assert(panic_hook_calls == 0);
    assert(exception_get_contained_user_faults() == before_contained + 1);
    assert(proc_bad->state == PROCESS_STATE_ZOMBIE);
    assert(proc_bad->exit_code == -142);
    assert(proc_peer->state != PROCESS_STATE_ZOMBIE);

    /* Case B: Ring 3 invalid opcode (#UD) also contained cleanly */
    process_t *proc_bad2 = process_create("faulty_ud", process_get_kernel_process(), aspace_create());
    assert(proc_bad2 != NULL);
    process_set_current(proc_bad2);

    struct interrupt_frame user_ud;
    memset(&user_ud, 0, sizeof(user_ud));
    user_ud.int_no = 6;
    user_ud.cs = USER_CS_SELECTOR;
    user_ud.rip = 0x0000000000402000ULL;

    exception_handler(&user_ud);
    assert(panic_hook_calls == 0);
    assert(proc_bad2->state == PROCESS_STATE_ZOMBIE);
    assert(proc_bad2->exit_code == -134);

    /* Case C: Kernel-mode #PF during active uaccess fixup recovers without panic */
    process_set_current(NULL);
    uint64_t *slot = uaccess_get_fault_fixup_slot();
    *slot = 0xFFFFFFFF8000CAFEULL;
    exception_set_mock_cr2(0x0000000000500000ULL);

    struct interrupt_frame uaccess_pf;
    memset(&uaccess_pf, 0, sizeof(uaccess_pf));
    uaccess_pf.int_no = 14;
    uaccess_pf.err_code = 0; /* CPL 0 read fault */
    uaccess_pf.cs = KERNEL_CS;
    uaccess_pf.rip = 0xFFFFFFFF80001111ULL;

    exception_handler(&uaccess_pf);
    assert(panic_hook_calls == 0);
    assert(uaccess_pf.rip == 0xFFFFFFFF8000CAFEULL);
    assert(*slot == 0);

    /* Case D: Genuine unhandled Ring 0 kernel #PF STILL triggers kernel panic */
    exception_set_mock_cr2(0xFFFF8000DEADC0DEULL);
    struct interrupt_frame kern_pf;
    memset(&kern_pf, 0, sizeof(kern_pf));
    kern_pf.int_no = 14;
    kern_pf.err_code = 0;
    kern_pf.cs = KERNEL_CS;
    kern_pf.rip = 0xFFFFFFFF80002222ULL;

    exception_handler(&kern_pf);
    assert(panic_hook_calls == 1);
    assert(last_panic_msg != NULL);

    kpanic_set_test_hook(NULL);
    process_destroy(proc_bad);
    process_destroy(proc_bad2);
    process_destroy(proc_peer);
    printf("[PASS] test_user_vs_kernel_exception_containment\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: UA01 Fault-Safe Uaccess & Exception Containment\n");
    init_subsystems();
    test_uaccess_multipage_permissions_strict();
    test_uaccess_midcopy_fault_recovery();
    test_user_vs_kernel_exception_containment();
    printf("All UA01 Fault-Safe Uaccess & Exception Containment tests passed!\n");
    return 0;
}
