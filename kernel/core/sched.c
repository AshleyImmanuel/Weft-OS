#include "zefite/sched.h"
#include "zefite/sync.h"
#include "zefite/timer.h"
#include "zefite/serial.h"

static thread_t *idle_thread = NULL;
static thread_t *ready_queue_head = NULL;
static thread_t *ready_queue_tail = NULL;
static size_t ready_count = 0;
static spinlock_t sched_lock = SPINLOCK_INIT;
static bool preemption_enabled = true;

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

    idle_thread = thread_create("idle", idle_worker, NULL, THREAD_DEFAULT_STACK_SIZE);
    if (idle_thread != NULL) {
        idle_thread->priority = 0;
        idle_thread->state = THREAD_STATE_READY;
        idle_thread->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
    }

    timer_set_tick_hook(sched_on_timer_tick);

    spinlock_irqrestore(&sched_lock, flags);
    return (idle_thread != NULL) ? 0 : -1;
}

void sched_add_thread(thread_t *thread) {
    if (thread == NULL || thread == idle_thread) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&sched_lock);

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
    uint64_t flags = spinlock_irqsave(&sched_lock);

    thread_t *curr = thread_get_current();

    /* If current thread is still running and not idle, requeue at tail */
    if (curr != NULL && curr->state == THREAD_STATE_RUNNING && curr != idle_thread) {
        curr->state = THREAD_STATE_READY;
        curr->next = NULL;
        if (ready_queue_tail == NULL) {
            ready_queue_head = curr;
            ready_queue_tail = curr;
        } else {
            ready_queue_tail->next = curr;
            ready_queue_tail = curr;
        }
        ready_count++;
    }

    /* Dequeue next ready thread */
    thread_t *next = ready_queue_head;
    if (next != NULL) {
        ready_queue_head = next->next;
        if (ready_queue_head == NULL) {
            ready_queue_tail = NULL;
        }
        next->next = NULL;
        if (ready_count > 0) {
            ready_count--;
        }
    } else {
        /* Runqueue empty: switch to idle thread */
        next = idle_thread;
    }

    if (next != NULL) {
        next->state = THREAD_STATE_RUNNING;
        next->time_slice_remaining = SCHED_DEFAULT_QUANTUM;
        thread_set_current(next);
    }

    if (curr != NULL && next != NULL && curr != next) {
#if !defined(ZEFITE_HOST_TEST)
        spinlock_irqrestore(&sched_lock, flags);
        thread_switch_asm(&curr->rsp, next->rsp);
#else
        spinlock_irqrestore(&sched_lock, flags);
#endif
    } else {
        spinlock_irqrestore(&sched_lock, flags);
    }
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
