#ifndef ZEFITE_SCHED_H
#define ZEFITE_SCHED_H

#include "zefite/types.h"
#include "zefite/thread.h"

int sched_init(void);
void sched_add_thread(thread_t *thread);
void sched_remove_thread(thread_t *thread);
void sched_yield(void);
void sched_schedule(void);
thread_t *sched_get_idle_thread(void);
size_t sched_get_ready_count(void);

#endif /* ZEFITE_SCHED_H */
