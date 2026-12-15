#include "zefite/sched/waitq.h"
#include "zefite/sched.h"
#include "zefite/irq.h"
#include "zefite/errno.h"
#include "zefite/timer.h"

void wait_queue_init(wait_queue_t *wq) {
    if (wq == NULL) {
        return;
    }
    spinlock_init(&wq->lock);
    wq->head = NULL;
    wq->tail = NULL;
}

static void unlink_locked(wait_queue_t *wq, thread_t *thread) {
    thread_t *curr = wq->head;
    thread_t *prev = NULL;

    while (curr != NULL) {
        if (curr == thread) {
            if (prev == NULL) {
                wq->head = curr->wait_next;
            } else {
                prev->wait_next = curr->wait_next;
            }
            if (wq->tail == curr) {
                wq->tail = prev;
            }
            curr->wait_next = NULL;
            curr->wait_queue = NULL;
            return;
        }
        prev = curr;
        curr = curr->wait_next;
    }
}

int wait_queue_prepare_to_wait(wait_queue_t *wq) {
    if (wq == NULL) {
        return -EINVAL;
    }

    thread_t *curr = thread_get_current();
    if (curr == NULL || curr->wait_queue != NULL) {
        return -EINVAL;
    }
    if (!sched_can_block()) {
        return -EWOULDBLOCK;
    }

    /* The caller's condition lock (interrupt-disabling) is held here, so
       no tick can preempt between the state change and the link. */
    sched_set_thread_blocked(curr);

    uint64_t wflags = spinlock_irqsave(&wq->lock);
    curr->wait_queue = wq;
    curr->wait_next = NULL;
    if (wq->tail == NULL) {
        wq->head = curr;
        wq->tail = curr;
    } else {
        wq->tail->wait_next = curr;
        wq->tail = curr;
    }
    spinlock_irqrestore(&wq->lock, wflags);
    return 0;
}

void wait_queue_cancel_prepare(wait_queue_t *wq) {
    if (wq == NULL) {
        return;
    }

    thread_t *curr = thread_get_current();
    if (curr == NULL) {
        return;
    }

    uint64_t wflags = spinlock_irqsave(&wq->lock);
    unlink_locked(wq, curr);
    spinlock_irqrestore(&wq->lock, wflags);

    sched_set_thread_running(curr);
}

void wait_queue_unlink(thread_t *thread) {
    if (thread == NULL || thread->wait_queue == NULL) {
        return;
    }

    wait_queue_t *wq = thread->wait_queue;
    uint64_t wflags = spinlock_irqsave(&wq->lock);
    if (thread->wait_queue == wq) {
        unlink_locked(wq, thread);
    }
    spinlock_irqrestore(&wq->lock, wflags);
}

thread_t *wait_queue_dequeue_one(wait_queue_t *wq) {
    if (wq == NULL) {
        return NULL;
    }

    uint64_t wflags = spinlock_irqsave(&wq->lock);
    thread_t *thread = wq->head;
    if (thread != NULL) {
        wq->head = thread->wait_next;
        if (wq->head == NULL) {
            wq->tail = NULL;
        }
        thread->wait_next = NULL;
        thread->wait_queue = NULL;
    }
    spinlock_irqrestore(&wq->lock, wflags);
    return thread;
}

int wait_queue_wake_one(wait_queue_t *wq) {
    thread_t *thread = wait_queue_dequeue_one(wq);
    if (thread == NULL) {
        return 0;
    }
    if (thread->state == THREAD_STATE_BLOCKED) {
        sched_wake_thread(thread);
        return 1;
    }
    /* TERMINATED while blocked: already unlinked; the owner subsystem's
       reclaim walk destroys it. Never destroy from a foreign drain. */
    return 0;
}

int wait_queue_wake_all(wait_queue_t *wq) {
    int woken = 0;
    while (wait_queue_wake_one(wq) > 0) {
        woken++;
    }
    return woken;
}

static void wait_timeout_callback(void *context) {
    thread_t *thread = (thread_t *)context;
    if (thread == NULL) {
        return;
    }

    /* Stale backpointer reads are safe: the unlink below re-validates
       membership under the queue lock before touching the thread. */
    wait_queue_t *wq = thread->wait_queue;
    if (wq != NULL) {
        uint64_t wflags = spinlock_irqsave(&wq->lock);
        bool linked = (thread->wait_queue == wq);
        if (linked) {
            unlink_locked(wq, thread);
        }
        spinlock_irqrestore(&wq->lock, wflags);
        if (!linked) {
            return; /* A waker or another timeout got there first */
        }
    }

    sched_wake_thread(thread);
}

int wait_queue_arm_timeout(thread_t *thread, uint64_t timeout_ms) {
    if (thread == NULL || timeout_ms == 0 || timeout_ms == UINT64_MAX) {
        return (thread == NULL) ? -1 : 0;
    }
    return timer_register_event(&thread->wait_timer, timeout_ms, 0,
                                wait_timeout_callback, thread);
}

void wait_queue_disarm_timeout(thread_t *thread) {
    if (thread == NULL) {
        return;
    }
    timer_cancel_event(&thread->wait_timer);
}

int sched_block_timed(uint64_t timeout_ms) {
    thread_t *curr = thread_get_current();
    if (curr == NULL || !sched_can_block()) {
        return -EWOULDBLOCK;
    }

    sched_set_thread_blocked(curr);

    if (timeout_ms != UINT64_MAX &&
        timer_register_event(&curr->wait_timer, timeout_ms, 0,
                             wait_timeout_callback, curr) != 0) {
        /* The deadline cannot be enforced; restore RUNNING and report. */
        sched_set_thread_running(curr);
        return -ETIMEDOUT;
    }

    sched_block_current();
    wait_queue_disarm_timeout(curr);
    return 0;
}
