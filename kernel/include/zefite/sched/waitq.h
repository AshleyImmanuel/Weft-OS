#ifndef ZEFITE_SCHED_WAITQ_H
#define ZEFITE_SCHED_WAITQ_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/sched/thread.h"

/*
 * Intrusive sleep/wakeup queues.
 *
 * A wait queue holds threads blocked on one predicate. Membership is
 * guarded by the queue's own lock; the caller's condition lock (the lock
 * protecting the predicate) must be held across the condition check and
 * the prepare call so a wakeup cannot slip between check and sleep.
 * Established lock order: condition lock -> wait queue lock -> scheduler
 * lock -> timer lock. The timeout callback runs from timer tick context
 * and takes only the wait queue and scheduler locks.
 */

typedef struct wait_queue {
    spinlock_t lock;   /* Guards head/tail and the linked threads' wait fields */
    thread_t *head;
    thread_t *tail;
} wait_queue_t;

void wait_queue_init(wait_queue_t *wq);

/* Link the current thread and mark it BLOCKED. Call with the condition
   lock held. Returns 0, -EINVAL on bad arguments or double-prepare, or
   -EWOULDBLOCK when the caller's context cannot block (interrupt context
   or host-test build). */
int wait_queue_prepare_to_wait(wait_queue_t *wq);

/* Undo a prepare before blocking: unlink the current thread and restore
   it to RUNNING. Used when timeout arming fails after a prepare. */
void wait_queue_cancel_prepare(wait_queue_t *wq);

/* Unlink a thread from the wait queue recorded in thread->wait_queue, if
   any. Used before thread reclamation so no wake or timeout callback can
   reach a freed thread. */
void wait_queue_unlink(thread_t *thread);

/* Remove and return the head waiter, or NULL if empty. The caller owns
   the returned thread's wake/reclaim decision. */
thread_t *wait_queue_dequeue_one(wait_queue_t *wq);

/* Wake waiters. BLOCKED threads are made READY and enqueued; TERMINATED
   threads are only unlinked (destruction stays with the owner subsystem's
   reclaim walk). Returns the number of threads woken. */
int wait_queue_wake_one(wait_queue_t *wq);
int wait_queue_wake_all(wait_queue_t *wq);

/* Arm a one-shot timeout that unlinks and wakes the thread at expiry.
   thread->wait_queue selects the queue; a thread blocked without a queue
   (sched-style timed sleep) is woken directly. Returns 0 on success,
   -1 when the timer subsystem cannot arm the event. */
int wait_queue_arm_timeout(thread_t *thread, uint64_t timeout_ms);

/* Cancel an armed timeout. Safe on never-armed or already-fired events. */
void wait_queue_disarm_timeout(thread_t *thread);

/* Block the current thread without a wait queue until timeout_ms elapses.
   Returns 0 after the deadline wake, -ETIMEDOUT when the deadline cannot
   be enforced, or -EWOULDBLOCK when the context cannot block. */
int sched_block_timed(uint64_t timeout_ms);

#endif /* ZEFITE_SCHED_WAITQ_H */
