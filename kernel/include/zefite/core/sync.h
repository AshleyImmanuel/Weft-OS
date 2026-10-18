#ifndef ZEFITE_CORE_SYNC_H
#define ZEFITE_CORE_SYNC_H

#include "zefite/types.h"
#include "zefite/arch/x86_64/cpu.h"

typedef struct spinlock {
    volatile uint32_t lock;
} spinlock_t;

#define SPINLOCK_INIT { .lock = 0 }

void spinlock_init(spinlock_t *lock);
void spinlock_acquire(spinlock_t *lock);
void spinlock_release(spinlock_t *lock);
bool spinlock_try_acquire(spinlock_t *lock);
bool spinlock_is_locked(const spinlock_t *lock);
uint64_t spinlock_irqsave(spinlock_t *lock);
void spinlock_irqrestore(spinlock_t *lock, uint64_t flags);

#endif /* ZEFITE_CORE_SYNC_H */
