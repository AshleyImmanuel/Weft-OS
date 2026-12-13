#ifndef ZEFITE_SCHED_SCHED_H
#define ZEFITE_SCHED_SCHED_H

#include "zefite/types.h"
#include "zefite/thread.h"

#define SCHED_DEFAULT_QUANTUM 5 /* 5 ticks per scheduling slice */

int sched_init(void);
void sched_add_thread(thread_t *thread);
void sched_remove_thread(thread_t *thread);
void sched_yield(void);
void sched_schedule(void);
thread_t *sched_get_idle_thread(void);
size_t sched_get_ready_count(void);

void sched_on_timer_tick(void);
void sched_set_preemption_enabled(bool enabled);
bool sched_is_preemption_enabled(void);
bool sched_consume_irq_resched_switch(void);

#endif /* ZEFITE_SCHED_SCHED_H */
