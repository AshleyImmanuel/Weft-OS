#include "zefite/sync.h"

void spinlock_init(spinlock_t *lock) {
    if (lock) {
        __atomic_store_n(&lock->lock, 0, __ATOMIC_RELAXED);
    }
}

bool spinlock_try_acquire(spinlock_t *lock) {
    if (!lock) {
        return false;
    }
    return __atomic_exchange_n(&lock->lock, 1, __ATOMIC_ACQUIRE) == 0;
}

void spinlock_acquire(spinlock_t *lock) {
    if (!lock) {
        return;
    }
    while (__atomic_exchange_n(&lock->lock, 1, __ATOMIC_ACQUIRE) != 0) {
        while (__atomic_load_n(&lock->lock, __ATOMIC_RELAXED) != 0) {
            pause();
        }
    }
}

void spinlock_release(spinlock_t *lock) {
    if (!lock) {
        return;
    }
    __atomic_store_n(&lock->lock, 0, __ATOMIC_RELEASE);
}

bool spinlock_is_locked(const spinlock_t *lock) {
    if (!lock) {
        return false;
    }
    return __atomic_load_n(&lock->lock, __ATOMIC_RELAXED) != 0;
}

uint64_t spinlock_irqsave(spinlock_t *lock) {
    uint64_t flags = cpu_interrupts_save_and_disable();
    spinlock_acquire(lock);
    return flags;
}

void spinlock_irqrestore(spinlock_t *lock, uint64_t flags) {
    spinlock_release(lock);
    cpu_interrupts_restore(flags);
}
