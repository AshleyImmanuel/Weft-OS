/* Ring 3 syscall/sysretq round-trip boot self-test (TE01).
   Compiled into the kernel only when ZEFITE_RING3_SELFTEST is defined; the
   production image never transitions to Ring 3 (ADR-0137, owner-gated).

   Address-space contract exercised here (see ADR-0138):
   - The kernel executes from its loaded image span (UEFI places it high in
     PML4 entry 0) and dereferences the PMM bitmap at its physical address,
     which only the retired low identity window covers. A fresh user root
     maps neither, so the test mirrors BOTH into the user root,
     supervisor-only, before switching CR3: the loaded kernel image span
     (code, data, stacks, GDT/IDT/TSS) and the low identity window (PMM
     bitmap and any remaining low-VA access). Mirroring instead of sharing
     matches the snapshot semantics documented in ADR-0138 P1(a).
   - The mirrors must never be freed as if they owned frames: teardown
     unmaps the payload and stack with frame release, unmaps both mirrors
     without release, and only then destroys the root.
   - The user payload is copied into a fresh PMM frame, never mapped from
     the kernel image, so every released frame is one this test allocated.
   - TSS RSP0 and the per-CPU syscall stack are re-pointed at a dedicated
     stack for the duration: an IRQ landing in Ring 3 (the syscall stub
     returns with IF=1) pushes onto unused stack instead of the live
     boot-thread frame.
   - The exit syscall handler is the only return path; if it never runs, the
     boot thread never resumes and the boot test times out (fail closed). */

#ifdef ZEFITE_RING3_SELFTEST

#include "zefite/arch/x86_64/ring3_selftest.h"
#include "zefite/arch/x86_64/tss.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/syscall.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/serial.h"
#include "zefite/kstring.h"

#include <stdint.h>

_Static_assert(SYS_selftest_ping == 90, "user payload hardcodes the ping number");
_Static_assert(SYS_selftest_exit == 91, "user payload hardcodes the exit number");

/* User payload pages live above the mirrored supervisor identity window
   (4 KiB..16 MiB) so the three ranges never overlap. */
#define RING3_SELFTEST_CODE_VA   0x02000000ULL
#define RING3_SELFTEST_STACK_VA  0x02080000ULL

static uint8_t selftest_kernel_stack[4096] __attribute__((aligned(16)));

static aspace_t *selftest_aspace;
static uint64_t selftest_ping_arg;
static int64_t selftest_ping_ret;
static uint64_t selftest_exit_arg;
static bool selftest_completed;
static bool selftest_frames_mapped;
static bool selftest_identity_mapped;
static bool selftest_image_mapped;
static uint64_t selftest_image_map_start;
static uint64_t selftest_image_map_size;

static void selftest_report_failure(const char *reason) {
    serial_puts("[RING3_SELFTEST_FAIL] ");
    serial_puts(reason);
    serial_puts("\n");
}

/* Unmap everything this test mapped, freeing only frames it owns, then
   destroy the container. Safe to call from any teardown point. */
static void selftest_teardown(void) {
    if (!selftest_aspace) {
        return;
    }
    if (selftest_frames_mapped) {
        (void)aspace_unmap(selftest_aspace, RING3_SELFTEST_CODE_VA, PAGE_SIZE, true);
        (void)aspace_unmap(selftest_aspace, RING3_SELFTEST_STACK_VA, PAGE_SIZE, true);
    }
    if (selftest_identity_mapped) {
        (void)aspace_unmap(selftest_aspace, PAGE_SIZE,
                           VMM_KERNEL_IDENTITY_MAP_SIZE - PAGE_SIZE, false);
        selftest_identity_mapped = false;
    }
    if (selftest_image_mapped) {
        (void)aspace_unmap(selftest_aspace, selftest_image_map_start,
                           selftest_image_map_size, false);
        selftest_image_mapped = false;
    }
    aspace_unref(selftest_aspace);
    selftest_aspace = NULL;
    selftest_frames_mapped = false;
}

void ring3_selftest_run(uint64_t image_start, uint64_t image_end) {
    selftest_aspace = aspace_create();
    if (!selftest_aspace) {
        selftest_report_failure("aspace_create failed");
        return;
    }

    uint64_t code_frame = pmm_alloc_frame();
    uint64_t stack_frame = pmm_alloc_frame();
    if (code_frame == PMM_FRAME_INVALID || stack_frame == PMM_FRAME_INVALID) {
        selftest_report_failure("frame allocation failed");
        selftest_teardown();
        return;
    }

    size_t blob_bytes = (size_t)(ring3_selftest_user_end - ring3_selftest_user_start);
    if (blob_bytes == 0 || blob_bytes > PAGE_SIZE) {
        selftest_report_failure("payload size invalid");
        selftest_teardown();
        return;
    }
    kmemcpy((void *)vmm_phys_to_virt(code_frame), ring3_selftest_user_start, blob_bytes);
    kmemset((void *)vmm_phys_to_virt(stack_frame), 0, PAGE_SIZE);

    /* Payload: user, present, executable, read-only. Stack: user, writable,
       non-executable. */
    int rc = aspace_map(selftest_aspace, RING3_SELFTEST_CODE_VA, code_frame, PAGE_SIZE,
                        VMM_FLAG_PRESENT);
    if (rc == ASPACE_OK) {
        rc = aspace_map(selftest_aspace, RING3_SELFTEST_STACK_VA, stack_frame, PAGE_SIZE,
                        VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_NO_EXEC);
    }
    if (rc != ASPACE_OK) {
        selftest_report_failure("user mapping failed");
        selftest_teardown();
        return;
    }
    selftest_frames_mapped = true;

    /* Mirror 1: the low identity window. The PMM dereferences its bitmap at
       the bitmap's physical address, and that address sits in the retired
       low window (page 0 stays unmapped: null-page guard). */
    rc = vmm_map_range(selftest_aspace->pml4_virt, PAGE_SIZE, PAGE_SIZE,
                       VMM_KERNEL_IDENTITY_MAP_SIZE - PAGE_SIZE,
                       VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        serial_puts("[RING3_SELFTEST_FAIL] identity window mirror rc=-");
        serial_put_hex((uint64_t)(-rc));
        serial_puts("\n");
        selftest_teardown();
        return;
    }
    selftest_identity_mapped = true;

    /* Mirror 2: the loaded kernel image span. UEFI places the image high in
       PML4 entry 0, outside the identity window; the kernel fetches
       instructions, data and its stacks from there while the user root is
       loaded. Supervisor-only, matching how the kernel root maps the span. */
    uint64_t map_start = image_start & ~(uint64_t)(PAGE_SIZE - 1);
    uint64_t map_end = (image_end + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    if (map_start < PAGE_SIZE || map_end <= map_start) {
        selftest_report_failure("image span invalid");
        selftest_teardown();
        return;
    }
    rc = vmm_map_range(selftest_aspace->pml4_virt, map_start, map_start,
                       (size_t)(map_end - map_start),
                       VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        serial_puts("[RING3_SELFTEST_FAIL] image span mirror rc=-");
        serial_put_hex((uint64_t)(-rc));
        serial_puts("\n");
        selftest_teardown();
        return;
    }
    selftest_image_mapped = true;
    selftest_image_map_start = map_start;
    selftest_image_map_size = map_end - map_start;

    uint64_t saved_rsp0 = tss_get_rsp0();
    uint64_t selftest_stack_top = (uint64_t)(selftest_kernel_stack + sizeof(selftest_kernel_stack));
    tss_set_rsp0(selftest_stack_top);

    if (aspace_switch(selftest_aspace) != ASPACE_OK) {
        tss_set_rsp0(saved_rsp0);
        selftest_report_failure("address space switch failed");
        selftest_teardown();
        return;
    }

    serial_puts("[RING3] selftest: user root active, entering Ring 3\n");
    ring3_selftest_enter(RING3_SELFTEST_CODE_VA,
                         RING3_SELFTEST_STACK_VA + PAGE_SIZE,
                         selftest_stack_top);

    /* Resumed only by ring3_selftest_finish from the exit syscall handler,
       which already restored the kernel address space. SYSRET left IF masked. */
    cpu_interrupts_enable();
    tss_set_rsp0(saved_rsp0);

    if (!selftest_completed) {
        selftest_report_failure("exit syscall never reached");
        return;
    }

    serial_puts("[RING3_SELFTEST_DONE] ping_arg=");
    serial_put_hex(selftest_ping_arg);
    serial_puts(" ping_ret=");
    serial_put_hex((uint64_t)selftest_ping_ret);
    serial_puts(" exit_arg=");
    serial_put_hex(selftest_exit_arg);
    serial_puts("\n");
}

int64_t ring3_selftest_sys_ping(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    selftest_ping_arg = a0;
    selftest_ping_ret = (int64_t)~a0;
    return selftest_ping_ret;
}

int64_t ring3_selftest_sys_exit(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    selftest_exit_arg = a0;
    selftest_completed = true;

    /* Return to the kernel root before any teardown: unmapping the user root
       frees page-table frames, and the PMM releases them by dereferencing its
       bitmap at the bitmap's physical address, which only the kernel root's
       low identity window covers. The syscall kernel stack is
       CR3-independent, so the switch is safe mid-handler. */
    (void)aspace_switch_kernel();
    selftest_teardown();

    if (a0 == 0) {
        serial_puts("[RING3_SELFTEST_OK] Ring 3 ping and exit completed through the production syscall stub\n");
    } else {
        serial_puts("[RING3_SELFTEST_FAIL] payload failure sentinel=");
        serial_put_hex(a0);
        serial_puts("\n");
    }

    ring3_selftest_finish();
    return 0; /* unreachable */
}

#else

typedef int ring3_selftest_disabled;

#endif /* ZEFITE_RING3_SELFTEST */
