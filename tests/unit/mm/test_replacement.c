#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/mm/replacement.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_fifo_basic_and_eviction(void) {
    fifo_state_t fifo;
    assert(fifo_policy_init(&fifo, 3) == 0);

    uint64_t victim = 0;

    /* Cold references: 1, 2, 3 */
    assert(fifo_policy_reference(&fifo, 0x1000, false, &victim) == 1);
    assert(victim == REPLACEMENT_INVALID_ADDR);

    assert(fifo_policy_reference(&fifo, 0x2000, false, &victim) == 1);
    assert(fifo_policy_reference(&fifo, 0x3000, false, &victim) == 1);

    page_replacement_stats_t stats;
    fifo_policy_get_stats(&fifo, &stats);
    assert(stats.total_references == 3);
    assert(stats.faults == 3);
    assert(stats.hits == 0);
    assert(stats.evictions == 0);

    /* Reference 4: Causes eviction of 1 */
    assert(fifo_policy_reference(&fifo, 0x4000, false, &victim) == 2);
    assert(victim == 0x1000);

    /* Reference 2: Cache Hit */
    assert(fifo_policy_reference(&fifo, 0x2000, true, &victim) == 0);

    /* Reference 5: Causes eviction of 2 (oldest loaded entry) */
    assert(fifo_policy_reference(&fifo, 0x5000, false, &victim) == 2);
    assert(victim == 0x2000);

    fifo_policy_get_stats(&fifo, &stats);
    assert(stats.total_references == 6);
    assert(stats.hits == 1);
    assert(stats.faults == 5);
    assert(stats.evictions == 2);

    fifo_policy_reset(&fifo);
    fifo_policy_get_stats(&fifo, &stats);
    assert(stats.total_references == 0);

    printf("[PASS] test_fifo_basic_and_eviction\n");
}

static void test_lru_recency_reordering(void) {
    lru_state_t lru;
    assert(lru_policy_init(&lru, 3) == 0);

    uint64_t victim = 0;

    /* Sequence: 1, 2, 3 (Cold) */
    assert(lru_policy_reference(&lru, 0x1000, false, &victim) == 1);
    assert(lru_policy_reference(&lru, 0x2000, false, &victim) == 1);
    assert(lru_policy_reference(&lru, 0x3000, false, &victim) == 1);

    /* Current LRU order: [3 (MRU), 2, 1 (LRU)] */

    /* Reference 1: Hit! Reorders to [1 (MRU), 3, 2 (LRU)] */
    assert(lru_policy_reference(&lru, 0x1000, false, &victim) == 0);

    /* Reference 4: Fault! Evicts least recently used: 2 */
    assert(lru_policy_reference(&lru, 0x4000, false, &victim) == 2);
    assert(victim == 0x2000);

    /* Order is now: [4 (MRU), 1, 3 (LRU)] */

    /* Reference 3: Hit! Reorders to [3 (MRU), 4, 1 (LRU)] */
    assert(lru_policy_reference(&lru, 0x3000, false, &victim) == 0);

    /* Reference 5: Fault! Evicts 1 */
    assert(lru_policy_reference(&lru, 0x5000, false, &victim) == 2);
    assert(victim == 0x1000);

    page_replacement_stats_t stats;
    lru_policy_get_stats(&lru, &stats);
    assert(stats.total_references == 7);
    assert(stats.hits == 2);
    assert(stats.faults == 5);
    assert(stats.evictions == 2);

    printf("[PASS] test_lru_recency_reordering\n");
}

static void test_clock_second_chance(void) {
    clock_state_t clock;
    assert(clock_policy_init(&clock, 3) == 0);

    uint64_t victim = 0;

    /* Sequence: 1, 2, 3 (All inserted with accessed = 1) */
    assert(clock_policy_reference(&clock, 0x1000, false, &victim) == 1);
    assert(clock_policy_reference(&clock, 0x2000, false, &victim) == 1);
    assert(clock_policy_reference(&clock, 0x3000, false, &victim) == 1);

    /* Reference 4: Hand sweeps across 1, 2, 3 (clearing accessed to 0), wraps to 0, evicts 1 */
    assert(clock_policy_reference(&clock, 0x4000, false, &victim) == 2);
    assert(victim == 0x1000);
    /* Clock entries: [4(accessed=1), 2(accessed=0), 3(accessed=0)], hand at 1 */

    /* Reference 2: Hit! Sets accessed=1 on entry 1 */
    assert(clock_policy_reference(&clock, 0x2000, false, &victim) == 0);
    /* Clock entries: [4(accessed=1), 2(accessed=1), 3(accessed=0)], hand at 1 */

    /* Reference 5: Hand checks entry 1 (2): accessed=1 -> set 0, advance to entry 2.
       Entry 2 (3): accessed=0 -> Evict 3! */
    assert(clock_policy_reference(&clock, 0x5000, false, &victim) == 2);
    assert(victim == 0x3000);

    page_replacement_stats_t stats;
    clock_policy_get_stats(&clock, &stats);
    assert(stats.total_references == 6);
    assert(stats.hits == 1);
    assert(stats.faults == 5);
    assert(stats.evictions == 2);

    printf("[PASS] test_clock_second_chance\n");
}

static void test_belady_opt_classic_trace(void) {
    /* Standard textbook reference trace */
    const uint64_t trace[20] = {
        0x7000, 0x0000, 0x1000, 0x2000, 0x0000,
        0x3000, 0x0000, 0x4000, 0x2000, 0x3000,
        0x0000, 0x3000, 0x2000, 0x1000, 0x2000,
        0x0000, 0x1000, 0x7000, 0x0000, 0x1000
    };

    page_replacement_stats_t opt_stats;
    int rc = opt_evaluate_trace(trace, 20, 3, &opt_stats);
    assert(rc == 0);

    /* In a 3-frame capacity, OPT produces exactly 9 page faults and 11 hits */
    assert(opt_stats.total_references == 20);
    assert(opt_stats.faults == 9);
    assert(opt_stats.hits == 11);
    assert(opt_stats.evictions == 6); /* 9 faults - 3 initial cold loads */

    printf("[PASS] test_belady_opt_classic_trace (Faults: %llu, Hits: %llu)\n",
           (unsigned long long)opt_stats.faults,
           (unsigned long long)opt_stats.hits);
}

static void test_comparative_policy_evaluation(void) {
    const uint64_t trace[20] = {
        0x7000, 0x0000, 0x1000, 0x2000, 0x0000,
        0x3000, 0x0000, 0x4000, 0x2000, 0x3000,
        0x0000, 0x3000, 0x2000, 0x1000, 0x2000,
        0x0000, 0x1000, 0x7000, 0x0000, 0x1000
    };

    /* 1. Evaluate OPT */
    page_replacement_stats_t opt_stats;
    assert(opt_evaluate_trace(trace, 20, 3, &opt_stats) == 0);

    /* 2. Evaluate FIFO */
    fifo_state_t fifo;
    assert(fifo_policy_init(&fifo, 3) == 0);
    for (size_t i = 0; i < 20; i++) {
        fifo_policy_reference(&fifo, trace[i], false, NULL);
    }
    page_replacement_stats_t fifo_stats;
    fifo_policy_get_stats(&fifo, &fifo_stats);

    /* 3. Evaluate LRU */
    lru_state_t lru;
    assert(lru_policy_init(&lru, 3) == 0);
    for (size_t i = 0; i < 20; i++) {
        lru_policy_reference(&lru, trace[i], false, NULL);
    }
    page_replacement_stats_t lru_stats;
    lru_policy_get_stats(&lru, &lru_stats);

    /* 4. Evaluate CLOCK */
    clock_state_t clock;
    assert(clock_policy_init(&clock, 3) == 0);
    for (size_t i = 0; i < 20; i++) {
        clock_policy_reference(&clock, trace[i], false, NULL);
    }
    page_replacement_stats_t clock_stats;
    clock_policy_get_stats(&clock, &clock_stats);

    /* Invariant: Optimal algorithm produces the minimum number of page faults */
    assert(opt_stats.faults <= fifo_stats.faults);
    assert(opt_stats.faults <= lru_stats.faults);
    assert(opt_stats.faults <= clock_stats.faults);

    printf("[COMPARISON] Trace: 20 refs, Capacity: 3 frames\n");
    printf("  OPT Faults:   %llu (Hits: %llu)\n",
           (unsigned long long)opt_stats.faults, (unsigned long long)opt_stats.hits);
    printf("  FIFO Faults:  %llu (Hits: %llu)\n",
           (unsigned long long)fifo_stats.faults, (unsigned long long)fifo_stats.hits);
    printf("  LRU Faults:   %llu (Hits: %llu)\n",
           (unsigned long long)lru_stats.faults, (unsigned long long)lru_stats.hits);
    printf("  CLOCK Faults: %llu (Hits: %llu)\n",
           (unsigned long long)clock_stats.faults, (unsigned long long)clock_stats.hits);

    printf("[PASS] test_comparative_policy_evaluation\n");
}

static void test_edge_cases_and_boundaries(void) {
    /* Capacity 1 */
    fifo_state_t fifo1;
    assert(fifo_policy_init(&fifo1, 1) == 0);
    uint64_t victim = 0;
    assert(fifo_policy_reference(&fifo1, 0x1000, false, &victim) == 1);
    assert(fifo_policy_reference(&fifo1, 0x2000, false, &victim) == 2);
    assert(victim == 0x1000);
    assert(fifo_policy_reference(&fifo1, 0x3000, false, &victim) == 2);
    assert(victim == 0x2000);

    /* All identical references */
    lru_state_t lru_idem;
    assert(lru_policy_init(&lru_idem, 3) == 0);
    for (int i = 0; i < 10; i++) {
        lru_policy_reference(&lru_idem, 0x1000, false, &victim);
    }
    page_replacement_stats_t idem_stats;
    lru_policy_get_stats(&lru_idem, &idem_stats);
    assert(idem_stats.total_references == 10);
    assert(idem_stats.faults == 1);
    assert(idem_stats.hits == 9);
    assert(idem_stats.evictions == 0);

    /* Invalid parameters */
    assert(fifo_policy_init(NULL, 3) == -1);
    assert(fifo_policy_init(&fifo1, 0) == -1);
    assert(fifo_policy_init(&fifo1, REPLACEMENT_MAX_CAPACITY + 1) == -1);
    assert(lru_policy_init(NULL, 3) == -1);
    assert(clock_policy_init(NULL, 3) == -1);
    assert(opt_evaluate_trace(NULL, 10, 3, &idem_stats) == -1);
    assert(opt_evaluate_trace((const uint64_t[]){0x1000}, 1, 0, &idem_stats) == -1);

    printf("[PASS] test_edge_cases_and_boundaries\n");
}

int main(void) {
    printf("Starting Zefite OS Unit Tests: Page Replacement Policies & OPT Evaluator...\n");

    test_fifo_basic_and_eviction();
    test_lru_recency_reordering();
    test_clock_second_chance();
    test_belady_opt_classic_trace();
    test_comparative_policy_evaluation();
    test_edge_cases_and_boundaries();

    printf("All Unit Tests Passed Successfully!\n");
    return 0;
}
