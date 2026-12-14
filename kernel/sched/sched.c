#include "zefite/sched.h"
#include "zefite/sync.h"
#include "zefite/timer.h"
#include "zefite/irq.h"
#include "zefite/process.h"
#include "zefite/serial.h"

static thread_t *idle_thread = NULL;
static thread_t *ready_queue_head = NULL;
static thread_t *ready_queue_tail = NULL;
static size_t ready_count = 0;
static spinlock_t sched_lock = SPINLOCK_INIT;
static bool preemption_enabled = true;
static bool irq_resched_switch = false;
static sched_rsp0_hook_fn active_rsp0_hook = NULL;
static uint64_t fallback_kernel_rsp0 = 0;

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
        pause();
    }
}

int sched_init(void) {
    uint64_t flags = spinlock_irqsave(&sched_lock);

    ready_queue_head = NULL;
    ready_queue_tail = NULL;
    ready_count = 0;
    preemption_enabled = true;
    irq_resched_switch = false;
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
    thread->state = THREAD_STATE_READY;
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
        if (ready_count > 0) {
            ready_count--;
        }
    }
    return thread;
}

void sched_add_thread(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);
    enqueue_ready_locked(thread);
    spinlock_irqrestore(&sched_lock, flags);
}

void sched_remove_thread(thread_t *thread) {
    if (thread == NULL) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);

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
            if (ready_count > 0) {
                ready_count--;
            }
            break;
        }
        prev = curr;
        curr = curr->next;
    }

    spinlock_irqrestore(&sched_lock, flags);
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

    thread_t *next = dequeue_ready_locked();
    if (next == NULL) {
        next = idle_thread;
    }

    if (next != NULL) {
        next->state = THREAD_STATE_RUNNING;
        next->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
        thread_set_current(next);
        if (active_rsp0_hook != NULL) {
            uint64_t target_rsp0 = (next->kernel_stack_top != 0) ? next->kernel_stack_top : fallback_kernel_rsp0;
            if (target_rsp0 != 0) {
                active_rsp0_hook(target_rsp0);
            }
        }
#if !defined(ZEFITE_HOST_TEST)
        if (next->process != NULL && next->process->aspace != NULL) {
            aspace_switch(next->process->aspace);
        } else {
            aspace_switch_kernel();
        }
#endif
    }

    if (curr != NULL && next != NULL && curr != next) {
#if !defined(ZEFITE_HOST_TEST)
        spinlock_irqrestore(&sched_lock, flags);
        thread_switch_asm(&curr->rsp, next->rsp);
        return;
#endif
    }
    spinlock_irqrestore(&sched_lock, flags);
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
    bool was_irq = irq_resched_switch;
    irq_resched_switch = false;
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
    thread_t *curr = thread_get_current();
    if (curr == NULL) {
        return;
    }

    curr->runtime_ticks++;

    if (!preemption_enabled) {
        return;
    }

    if (curr->time_slice_remaining > 0) {
        curr->time_slice_remaining--;
    }

    if (curr->time_slice_remaining == 0) {
        curr->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
        if (ready_count > 0) {
            sched_yield();
        }
    }
}
