#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/sync.h"

static void test_spinlock_basic(void) {
    spinlock_t lock;
    spinlock_init(&lock);

    assert(!spinlock_is_locked(&lock));

    /* Test normal acquire and release */
    spinlock_acquire(&lock);
    assert(spinlock_is_locked(&lock));

    /* Try acquire while held must fail */
    bool acquired = spinlock_try_acquire(&lock);
    assert(!acquired);
    assert(spinlock_is_locked(&lock));

    spinlock_release(&lock);
    assert(!spinlock_is_locked(&lock));

    /* Try acquire while free must succeed */
    acquired = spinlock_try_acquire(&lock);
    assert(acquired);
    assert(spinlock_is_locked(&lock));

    spinlock_release(&lock);
    assert(!spinlock_is_locked(&lock));

    printf("[PASS] test_spinlock_basic\n");
}

static void test_spinlock_irqsave_restore(void) {
    spinlock_t lock = SPINLOCK_INIT;

    assert(!spinlock_is_locked(&lock));

    uint64_t flags = spinlock_irqsave(&lock);
    assert(spinlock_is_locked(&lock));

    spinlock_irqrestore(&lock, flags);
    assert(!spinlock_is_locked(&lock));

    printf("[PASS] test_spinlock_irqsave_restore\n");
}

static void test_spinlock_null_safety(void) {
    /* Passing NULL must fail closed gracefully without faulting */
    spinlock_init(NULL);
    spinlock_acquire(NULL);
    spinlock_release(NULL);
    assert(!spinlock_try_acquire(NULL));
    assert(!spinlock_is_locked(NULL));

    uint64_t flags = spinlock_irqsave(NULL);
    spinlock_irqrestore(NULL, flags);

    printf("[PASS] test_spinlock_null_safety\n");
}

static void test_spinlock_rapid_cycles(void) {
    spinlock_t lock = SPINLOCK_INIT;

    for (int i = 0; i < 10000; i++) {
        spinlock_acquire(&lock);
        assert(spinlock_is_locked(&lock));
        spinlock_release(&lock);
        assert(!spinlock_is_locked(&lock));
    }

    printf("[PASS] test_spinlock_rapid_cycles\n");
}

int main(void) {
    printf("=== Zefite OS Spinlock Unit Tests ===\n");
    test_spinlock_basic();
    test_spinlock_irqsave_restore();
    test_spinlock_null_safety();
    test_spinlock_rapid_cycles();
    printf("All Spinlock tests PASSED successfully.\n");
    return 0;
}
