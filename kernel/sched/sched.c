#include "zefite/sched.h"
#include "zefite/sched/waitq.h"
#include "zefite/sync.h"
#include "zefite/timer.h"
#include "zefite/irq.h"
#include "zefite/process.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"

static thread_t *idle_thread = NULL;
static thread_t *ready_queue_head = NULL;
static thread_t *ready_queue_tail = NULL;
static thread_t *reap_queue_head = NULL;
static size_t ready_count = 0;
static spinlock_t sched_lock = SPINLOCK_INIT;
static bool preemption_enabled = true;
static bool irq_resched_switch = false;
static bool switch_enable_irq = false;
static sched_rsp0_hook_fn active_rsp0_hook = NULL;
static uint64_t fallback_kernel_rsp0 = 0;

#if defined(ZEFITE_HOST_TEST)
static bool host_blocking_enabled = false;
void sched_host_set_blocking_enabled(bool enabled) {
    host_blocking_enabled = enabled;
}
#endif

static void sched_on_irq_exit(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    irq_resched_switch = true;
    spinlock_irqrestore(&sched_lock, flags);

    sched_yield();

    flags = spinlock_irqsave(&sched_lock);
    irq_resched_switch = false;
    spinlock_irqrestore(&sched_lock, flags);
}

static void idle_worker(void *arg) {
    (void)arg;
    while (1) {
        sched_reap_terminated();
        if (cpu_interrupts_enabled()) {
            hlt();
        } else {
            pause();
        }
    }
}

int sched_init(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);

    ready_queue_head = NULL;
    ready_queue_tail = NULL;
    reap_queue_head = NULL;
    ready_count = 0;
    preemption_enabled = true;
    irq_resched_switch = false;
    switch_enable_irq = false;
    active_rsp0_hook = NULL;
    fallback_kernel_rsp0 = 0;

    idle_thread = thread_create("idle", idle_worker, NULL, THREAD_DEFAULT_STACK_SIZE);
    if (idle_thread != NULL) {
        idle_thread->priority = 0;
        idle_thread->state = THREAD_STATE_READY;
        idle_thread->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
    }

    timer_set_tick_hook(sched_on_timer_tick);
    irq_set_resched_hook(sched_on_irq_exit);

    spinlock_irqrestore(&sched_lock, flags);
    return (idle_thread != NULL) ? 0 : -1;
}

static void enqueue_ready_locked(thread_t *thread) {
    if (thread->in_ready_queue || thread->in_reap_queue ||
        thread->state == THREAD_STATE_TERMINATED) {
        return;
    }
    thread->state = THREAD_STATE_READY;
    thread->in_ready_queue = true;
    thread->next = NULL;
    if (ready_queue_tail == NULL) {
        ready_queue_head = thread;
        ready_queue_tail = thread;
    } else {
        ready_queue_tail->next = thread;
        ready_queue_tail = thread;
    }
    ready_count++;
}

static thread_t *dequeue_ready_locked(void) {
    thread_t *thread = ready_queue_head;
    if (thread != NULL) {
        ready_queue_head = thread->next;
        if (ready_queue_head == NULL) {
            ready_queue_tail = NULL;
        }
        thread->next = NULL;
        thread->in_ready_queue = false;
        if (ready_count > 0) {
            ready_count--;
        }
    }
    return thread;
}

static void remove_ready_locked(thread_t *thread) {
    if (!thread || !thread->in_ready_queue) {
        return;
    }
    thread_t *curr = ready_queue_head;
    thread_t *prev = NULL;

    while (curr != NULL) {
        if (curr == thread) {
            if (prev == NULL) {
                ready_queue_head = curr->next;
            } else {
                prev->next = curr->next;
            }
            if (curr == ready_queue_tail) {
                ready_queue_tail = prev;
            }
            curr->next = NULL;
            curr->in_ready_queue = false;
            if (ready_count > 0) {
                ready_count--;
            }
            return;
        }
        prev = curr;
        curr = curr->next;
    }
    thread->in_ready_queue = false;
}

void sched_add_thread(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    if (!thread->in_ready_queue && !thread->in_reap_queue &&
        thread->state != THREAD_STATE_TERMINATED &&
        thread->state != THREAD_STATE_RUNNING) {
        enqueue_ready_locked(thread);
    }
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_remove_thread(thread_t *thread) {
    if (thread == NULL) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    remove_ready_locked(thread);
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_reclaim_thread(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    /* Detach from any wait queue first so no wake or timeout callback can
       reach this thread after reclamation. */
    wait_queue_unlink(thread);

    bool destroy_now = false;
    uint64_t flags = spinlock_irqsave(&sched_lock);
    thread->state = THREAD_STATE_TERMINATED;
    remove_ready_locked(thread);
    if (thread != thread_get_current() && !thread->in_reap_queue) {
        destroy_now = true;
    } else if (!thread->in_reap_queue) {
        thread->in_reap_queue = true;
        thread->next = reap_queue_head;
        reap_queue_head = thread;
    }
    spinlock_irqrestore(&sched_lock, flags);

    if (destroy_now) {
        thread_destroy(thread);
    }
}

size_t sched_reap_terminated(void) {
    thread_t *to_free = NULL;
    uint64_t flags = spinlock_irqsave(&sched_lock);
    thread_t *curr_active = thread_get_current();
    thread_t *prev = NULL;
    thread_t *node = reap_queue_head;

    while (node != NULL) {
        thread_t *next = node->next;
        if (node != curr_active) {
            if (prev == NULL) {
                reap_queue_head = next;
            } else {
                prev->next = next;
            }
            node->in_reap_queue = false;
            node->next = to_free;
            to_free = node;
        } else {
            prev = node;
        }
        node = next;
    }
    spinlock_irqrestore(&sched_lock, flags);

    size_t reaped = 0;
    while (to_free != NULL) {
        thread_t *next = to_free->next;
        to_free->next = NULL;
        thread_destroy(to_free);
        reaped++;
        to_free = next;
    }
    return reaped;
}

thread_t *sched_get_idle_thread(void) {
    return idle_thread;
}

size_t sched_get_ready_count(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    size_t count = ready_count;
    spinlock_irqrestore(&sched_lock, flags);
    return count;
}

bool sched_can_block(void) {
#if defined(ZEFITE_HOST_TEST)
    /* Host builds have no stack switch: blocking is disabled by default.
       Wait-queue unit tests enable it to exercise the state machine. */
    return host_blocking_enabled;
#else
    if (irq_in_dispatch()) {
        return false;
    }
    uint64_t flags = spinlock_irqsave(&sched_lock);
    bool can = (idle_thread != NULL);
    spinlock_irqrestore(&sched_lock, flags);
    return can;
#endif
}

void sched_block_current(void) {
    sched_yield();
}

void sched_wake_thread(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    if (thread->state == THREAD_STATE_BLOCKED) {
        thread->state = THREAD_STATE_READY;
        enqueue_ready_locked(thread);
    }
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_set_thread_blocked(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    thread->state = THREAD_STATE_BLOCKED;
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_set_thread_running(thread_t *thread) {
    if (thread == NULL) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    if (thread->state == THREAD_STATE_BLOCKED) {
        thread->state = THREAD_STATE_RUNNING;
    }
    spinlock_irqrestore(&sched_lock, flags);
}

static int switch_kernel_aspace(void) {
#if defined(ZEFITE_HOST_TEST)
    return ASPACE_OK;
#else
    return aspace_switch_kernel();
#endif
}

static int switch_thread_aspace(thread_t *next) {
#if defined(ZEFITE_HOST_TEST)
    (void)next;
    return ASPACE_OK;
#else
    if (next->process != NULL && next->process->aspace != NULL) {
        return aspace_switch(next->process->aspace);
    }
    return switch_kernel_aspace();
#endif
}

void sched_yield(void) {
    if (irq_in_dispatch()) {
        irq_request_reschedule();
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);

    thread_t *curr = thread_get_current();
    if (curr != NULL && curr->state == THREAD_STATE_RUNNING && curr != idle_thread) {
        enqueue_ready_locked(curr);
    }

    thread_t *next = NULL;
    while (ready_queue_head != NULL) {
        thread_t *cand = dequeue_ready_locked();
        if (cand != NULL && cand->state == THREAD_STATE_READY) {
            next = cand;
            break;
        }
    }
    if (next == NULL) {
        next = idle_thread;
    }

    if (next == NULL || next == curr) {
        if (next != NULL && next == curr) {
            /* Dispatched ourselves: the thread was woken between prepare
               and yield, so it is READY but not RUNNING. Re-enter RUNNING
               or the tick handler would never re-enqueue this thread. */
            next->state = THREAD_STATE_RUNNING;
            next->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
        } else if (curr != NULL && curr->state == THREAD_STATE_RUNNING) {
            curr->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
        }
        spinlock_irqrestore(&sched_lock, flags);
        sched_reap_terminated();
        return;
    }

    /* Switch address space before publishing next or updating RSP0 (SC01). */
    if (switch_thread_aspace(next) != ASPACE_OK) {
        if (next != idle_thread && next->state == THREAD_STATE_READY) {
            enqueue_ready_locked(next);
        }
        if (curr != NULL && curr->state == THREAD_STATE_READY && curr != idle_thread) {
            remove_ready_locked(curr);
            curr->state = THREAD_STATE_RUNNING;
            curr->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
            spinlock_irqrestore(&sched_lock, flags);
            return;
        }
        if (idle_thread != NULL && switch_kernel_aspace() == ASPACE_OK) {
            next = idle_thread;
        } else {
            spinlock_irqrestore(&sched_lock, flags);
            return;
        }
    }

    next->state = THREAD_STATE_RUNNING;
    next->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
    thread_set_current(next);
    if (active_rsp0_hook != NULL) {
        uint64_t target_rsp0 = (next->kernel_stack_top != 0) ? next->kernel_stack_top : fallback_kernel_rsp0;
        if (target_rsp0 != 0) {
            active_rsp0_hook(target_rsp0);
        }
    }
    switch_enable_irq = irq_resched_switch || ((flags & (1ULL << 9)) != 0);

    if (curr != NULL) {
#if !defined(ZEFITE_HOST_TEST)
        /* Keep interrupts masked until thread_switch_asm finishes on next's stack. */
        spinlock_release(&sched_lock);
        thread_switch_asm(&curr->rsp, next->rsp);
        cpu_interrupts_restore(flags);
        sched_reap_terminated();
        return;
#endif
    }
    spinlock_irqrestore(&sched_lock, flags);
    sched_reap_terminated();
}

void sched_schedule(void) {
    sched_yield();
}

void sched_set_preemption_enabled(bool enabled) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    preemption_enabled = enabled;
    spinlock_irqrestore(&sched_lock, flags);
}

bool sched_is_preemption_enabled(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    bool enabled = preemption_enabled;
    spinlock_irqrestore(&sched_lock, flags);
    return enabled;
}

bool sched_consume_irq_resched_switch(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    bool was_irq = irq_resched_switch || switch_enable_irq;
    irq_resched_switch = false;
    switch_enable_irq = false;
    spinlock_irqrestore(&sched_lock, flags);
    return was_irq;
}

void sched_set_rsp0_hook(sched_rsp0_hook_fn hook, uint64_t fallback_rsp0) {
    uint64_t flags = spinlock_irqsave(&sched_lock);
    active_rsp0_hook = hook;
    fallback_kernel_rsp0 = fallback_rsp0;
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_on_timer_tick(void) {
    bool should_yield = false;
    uint64_t flags = spinlock_irqsave(&sched_lock);
    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        curr->runtime_ticks++;
        if (preemption_enabled) {
            if (curr->time_slice_remaining > 0) {
                curr->time_slice_remaining--;
            }
            if (curr->time_slice_remaining == 0) {
                curr->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
                should_yield = (ready_count > 0);
            }
        }
    }
    spinlock_irqrestore(&sched_lock, flags);

    if (should_yield) {
        sched_yield();
    }
}
