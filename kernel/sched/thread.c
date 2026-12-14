#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static thread_t *current_thread = NULL;
static thread_t kernel_main_thread;
static tid_t next_tid = 1;
static spinlock_t thread_subsystem_lock = SPINLOCK_INIT;

int thread_init_subsystem(void) {
    uint64_t flags = spinlock_irqsave(&thread_subsystem_lock);

    kmemset(&kernel_main_thread, 0, sizeof(thread_t));
    kernel_main_thread.tid = next_tid++;
    kstrlcpy(kernel_main_thread.name, "kernel_main", THREAD_NAME_MAX);
    kernel_main_thread.state = THREAD_STATE_RUNNING;
    kernel_main_thread.priority = THREAD_KERNEL_PRIORITY;
    kernel_main_thread.time_slice_remaining = SCHED_DEFAULT_QUANTUM;
    kernel_main_thread.runtime_ticks = 0;
    kernel_main_thread.next = NULL;

    current_thread = &kernel_main_thread;

    spinlock_irqrestore(&thread_subsystem_lock, flags);
    return 0;
}

thread_t *thread_get_current(void) {
    return current_thread;
}

void thread_set_current(thread_t *thread) {
    current_thread = thread;
}

void thread_trampoline(void) {
    if (sched_consume_irq_resched_switch()) {
        cpu_interrupts_enable();
    }
    /* Upon context switch into a new thread, trampoline calls entry */
    thread_t *curr = thread_get_current();
    if (curr != NULL && curr->entry != NULL) {
        curr->entry(curr->arg);
    }
    thread_exit();
}

void thread_exit(void) {
    uint64_t flags = spinlock_irqsave(&thread_subsystem_lock);
    if (current_thread != NULL) {
        current_thread->state = THREAD_STATE_TERMINATED;
    }
    spinlock_irqrestore(&thread_subsystem_lock, flags);

    sched_yield();

    while (1) {
        pause();
    }
}

thread_t *thread_create(const char *name, thread_entry_fn entry, void *arg, size_t stack_size) {
    if (entry == NULL) {
        return NULL;
    }

    if (stack_size == 0) {
        stack_size = THREAD_DEFAULT_STACK_SIZE;
    }

    /* Allocate Thread Control Block */
    thread_t *thread = (thread_t *)kmalloc(sizeof(thread_t));
    if (thread == NULL) {
        return NULL;
    }
    kmemset(thread, 0, sizeof(thread_t));

    /* Allocate Kernel Stack */
    void *stack = kmalloc(stack_size);
    if (stack == NULL) {
        kfree(thread);
        return NULL;
    }
    kmemset(stack, 0, stack_size);

    uint64_t flags = spinlock_irqsave(&thread_subsystem_lock);
    thread->tid = next_tid++;
    spinlock_irqrestore(&thread_subsystem_lock, flags);

    kstrlcpy(thread->name, (name != NULL) ? name : "unnamed", THREAD_NAME_MAX);

    thread->state = THREAD_STATE_READY;
    thread->stack_base = stack;
    thread->stack_size = stack_size;
    thread->entry = entry;
    thread->arg = arg;
    thread->priority = THREAD_DEFAULT_PRIORITY;
    thread->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
    thread->runtime_ticks = 0;
    thread->next = NULL;

    /* Setup initial execution context on thread's stack */
    uint64_t *stack_top = (uint64_t *)(((uintptr_t)stack + stack_size) & ~(uintptr_t)0xF);
    thread->kernel_stack_top = (uint64_t)(uintptr_t)stack_top;

    /*
     * Stack layout matching thread_switch_asm:
     * [stack_top - 1] = thread_trampoline (RIP returned to via ret)
     * [stack_top - 2] = rbp (0)
     * [stack_top - 3] = rbx (0)
     * [stack_top - 4] = r12 (0)
     * [stack_top - 5] = r13 (0)
     * [stack_top - 6] = r14 (0)
     * [stack_top - 7] = r15 (0)
     * [stack_top - 8] = rdi (0)
     * [stack_top - 9] = rsi (0)
     */
    stack_top[-1] = (uint64_t)thread_trampoline;
    stack_top[-2] = 0; /* rbp */
    stack_top[-3] = 0; /* rbx */
    stack_top[-4] = 0; /* r12 */
    stack_top[-5] = 0; /* r13 */
    stack_top[-6] = 0; /* r14 */
    stack_top[-7] = 0; /* r15 */
    stack_top[-8] = 0; /* rdi */
    stack_top[-9] = 0; /* rsi */

    thread->rsp = &stack_top[-9];

    return thread;
}

void thread_destroy(thread_t *thread) {
    if (thread == NULL || thread == &kernel_main_thread) {
        return;
    }

    if (thread->stack_base != NULL) {
        kfree(thread->stack_base);
        thread->stack_base = NULL;
    }

    kfree(thread);
}
