#ifndef ZEFITE_SCHED_SCHED_H
#define ZEFITE_SCHED_SCHED_H

#include "zefite/types.h"
#include "zefite/thread.h"

#define SCHED_DEFAULT_QUANTUM 5 /* 5 ticks per scheduling slice */

int sched_init(void);
void sched_add_thread(thread_t *thread);
void sched_remove_thread(thread_t *thread);
void sched_reclaim_thread(thread_t *thread);
size_t sched_reap_terminated(void);
void sched_yield(void);
void sched_schedule(void);
thread_t *sched_get_idle_thread(void);
size_t sched_get_ready_count(void);

/* True when the current context may block on a wait queue: running in
   thread context with the idle thread available. Host-test builds never
   block (no stack switch exists), so callers keep their historical
   polling behavior there. */
bool sched_can_block(void);

/* Park the current thread until a wakeup makes it READY again. Requires
   a prior successful wait_queue_prepare_to_wait; on return the thread has
   been dequeued by its waker. */
void sched_block_current(void);

/* Make a BLOCKED thread READY and enqueue it. Safe from interrupt
   context. Threads in any other state are left untouched. */
void sched_wake_thread(thread_t *thread);

/* State transitions used by the wait-queue primitives. The caller must
   hold an interrupt-disabling condition lock across prepare so no tick
   can observe the BLOCKED state before the thread is linked. */
void sched_set_thread_blocked(thread_t *thread);
void sched_set_thread_running(thread_t *thread);

#if defined(ZEFITE_HOST_TEST)
/* Host-only switch used by wait-queue unit tests to exercise the block
   state machine; production host behavior keeps blocking disabled. */
void sched_host_set_blocking_enabled(bool enabled);
#endif

void sched_on_timer_tick(void);
void sched_set_preemption_enabled(bool enabled);
bool sched_is_preemption_enabled(void);
bool sched_consume_irq_resched_switch(void);

typedef void (*sched_rsp0_hook_fn)(uint64_t rsp0);
void sched_set_rsp0_hook(sched_rsp0_hook_fn hook, uint64_t fallback_rsp0);

#endif /* ZEFITE_SCHED_SCHED_H */
