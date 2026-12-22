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

#if defined(ZEFITE_HOST_TEST)
void thread_set_next_tid_for_test(tid_t tid) {
    uint64_t flags = spinlock_irqsave(&thread_subsystem_lock);
    next_tid = tid;
    spinlock_irqrestore(&thread_subsystem_lock, flags);
}
#endif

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
    thread_t *curr = NULL;
    uint64_t flags = spinlock_irqsave(&thread_subsystem_lock);
    curr = current_thread;
    if (curr != NULL) {
        curr->state = THREAD_STATE_TERMINATED;
    }
    spinlock_irqrestore(&thread_subsystem_lock, flags);

    if (curr != NULL) {
        sched_remove_thread(curr);
    }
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
    } else if (stack_size < THREAD_MIN_STACK_SIZE) {
        return NULL;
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
    bool tid_exhausted = (next_tid == THREAD_INVALID_TID);
    if (!tid_exhausted) {
        thread->tid = next_tid++;
    }
    spinlock_irqrestore(&thread_subsystem_lock, flags);

    if (tid_exhausted) {
        /* 32-bit TID space exhausted: fail creation rather than wrap onto
           the invalid TID or collide with live threads. */
        kfree(stack);
        kfree(thread);
        serial_puts("[SCHED] Thread ID space exhausted; thread creation refused\n");
        return NULL;
    }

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

    /* Setup initial execution context on thread's stack obeying Microsoft x64 ABI:
       stack_top is 16-byte aligned; reserve 32 bytes shadow space + 8-byte
       dummy return slot so RSP is (8 mod 16) at entry to thread_trampoline. */
    uint64_t *stack_top = (uint64_t *)(((uintptr_t)stack + stack_size) & ~(uintptr_t)0xF);
    thread->kernel_stack_top = (uint64_t)(uintptr_t)stack_top;

    thread_context_t *ctx = (thread_context_t *)(stack_top - (sizeof(thread_context_t) / sizeof(uint64_t)));
    kmemset(ctx, 0, sizeof(*ctx));
    ctx->rip = (uint64_t)(uintptr_t)thread_trampoline;

    thread->rsp = (uint64_t *)ctx;

    return thread;
}

void thread_destroy(thread_t *thread) {
    if (thread == NULL || thread == &kernel_main_thread) {
        return;
    }

    /* A thread terminated while its wake timer was still armed would
       otherwise leave a tick callback pointing at freed memory. */
    timer_cancel_event(&thread->wait_timer);

    if (thread->stack_base != NULL) {
        kfree(thread->stack_base);
        thread->stack_base = NULL;
    }

    kfree(thread);
}
