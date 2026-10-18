#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/invariant.h"

/* Serial stubs for host test execution */
static char g_serial_log[2048];
static size_t g_serial_pos = 0;

void serial_puts(const char *str) {
    if (!str) return;
    while (*str && g_serial_pos < sizeof(g_serial_log) - 1) {
        g_serial_log[g_serial_pos++] = *str++;
    }
    g_serial_log[g_serial_pos] = '\0';
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

static int g_panic_calls = 0;
static char g_last_panic[128];

void kpanic(const char *message) {
    g_panic_calls++;
    if (message) {
        strncpy(g_last_panic, message, sizeof(g_last_panic) - 1);
        g_last_panic[sizeof(g_last_panic) - 1] = '\0';
    }
}

/* Predicate helpers */
static bool mock_always_true(void *context) {
    (void)context;
    return true;
}

static bool mock_always_false(void *context) {
    (void)context;
    return false;
}

typedef struct {
    uint32_t val_a;
    uint32_t val_b;
    uint32_t expected_sum;
} sum_context_t;

static bool mock_sum_predicate(void *context) {
    sum_context_t *ctx = (sum_context_t *)context;
    if (!ctx) return false;
    return (ctx->val_a + ctx->val_b) == ctx->expected_sum;
}

static void test_invariant_init_and_empty(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    assert(mon.rule_count == 0);
    assert(mon.total_transition_events == 0);
    assert(mon.total_checks_dispatched == 0);
    assert(mon.total_violations_detected == 0);

    /* Empty trigger and poll */
    assert(invariant_trigger(&mon, INVARIANT_DEP_PMM, 1000) == 0);
    assert(invariant_poll_all(&mon, 1000) == 0);

    printf("[PASS] test_invariant_init_and_empty\n");
}

static void test_invariant_registration_and_capacity(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    uint32_t ids[INVARIANT_MAX_RULES];

    /* Fill to capacity */
    for (size_t i = 0; i < INVARIANT_MAX_RULES; i++) {
        char name[32];
        snprintf(name, sizeof(name), "rule_%zu", i + 1);
        assert(invariant_register(&mon, name, INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD,
                                  mock_always_true, NULL, &ids[i]) == 0);
        assert(ids[i] == (uint32_t)(i + 1));
    }
    assert(mon.rule_count == INVARIANT_MAX_RULES);

    /* Exceed capacity */
    uint32_t overflow_id = 0;
    assert(invariant_register(&mon, "overflow_rule", INVARIANT_DEP_VMM, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, &overflow_id) == -1);

    /* Unregister rule 5 */
    assert(invariant_unregister(&mon, 5) == 0);
    assert(mon.rule_count == INVARIANT_MAX_RULES - 1);

    /* Re-register should occupy slot 5 */
    uint32_t new_id = 0;
    assert(invariant_register(&mon, "reclaimed_slot_5", INVARIANT_DEP_SCHED, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, &new_id) == 0);
    assert(new_id == 5);
    assert(mon.rule_count == INVARIANT_MAX_RULES);

    printf("[PASS] test_invariant_registration_and_capacity\n");
}

static void test_invariant_dependency_filtering(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    uint32_t id_pmm = 0, id_sched = 0, id_both = 0, id_bcache = 0;

    /* Rule 1: Depends on PMM */
    assert(invariant_register(&mon, "pmm_frames", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, &id_pmm) == 0);

    /* Rule 2: Depends on SCHED */
    assert(invariant_register(&mon, "sched_threads", INVARIANT_DEP_SCHED, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, &id_sched) == 0);

    /* Rule 3: Depends on PMM | VMM */
    assert(invariant_register(&mon, "aspace_mappings", INVARIANT_DEP_PMM | INVARIANT_DEP_VMM,
                              INVARIANT_ACTION_RECORD, mock_always_true, NULL, &id_both) == 0);

    /* Rule 4: Depends on BCACHE */
    assert(invariant_register(&mon, "bcache_buffers", INVARIANT_DEP_BCACHE, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, &id_bcache) == 0);

    assert(mon.rule_count == 4);

    /* Transition in PMM only: Should trigger Rule 1 and Rule 3 (2 checks) */
    size_t checks = invariant_trigger(&mon, INVARIANT_DEP_PMM, 1000);
    assert(checks == 2);

    /* Transition in SCHED only: Should trigger Rule 2 only (1 check) */
    checks = invariant_trigger(&mon, INVARIANT_DEP_SCHED, 1100);
    assert(checks == 1);

    /* Transition in VMM only: Should trigger Rule 3 only (1 check) */
    checks = invariant_trigger(&mon, INVARIANT_DEP_VMM, 1200);
    assert(checks == 1);

    /* Transition in HEAP (no rules): Should trigger 0 checks */
    checks = invariant_trigger(&mon, INVARIANT_DEP_HEAP, 1300);
    assert(checks == 0);

    /* Transition in PMM | SCHED: Should trigger Rule 1, Rule 2, Rule 3 (3 checks) */
    checks = invariant_trigger(&mon, INVARIANT_DEP_PMM | INVARIANT_DEP_SCHED, 1400);
    assert(checks == 3);

    /* Verify check counts for each rule */
    invariant_rule_t stats;
    assert(invariant_get_rule_stats(&mon, id_pmm, &stats) == 0);
    assert(stats.total_checks == 2); /* Triggered in batch 1 and batch 5 */

    assert(invariant_get_rule_stats(&mon, id_sched, &stats) == 0);
    assert(stats.total_checks == 2); /* Triggered in batch 2 and batch 5 */

    assert(invariant_get_rule_stats(&mon, id_both, &stats) == 0);
    assert(stats.total_checks == 3); /* Triggered in batch 1, batch 3, and batch 5 */

    assert(invariant_get_rule_stats(&mon, id_bcache, &stats) == 0);
    assert(stats.total_checks == 0); /* Never triggered */

    printf("[PASS] test_invariant_dependency_filtering\n");
}

static void test_invariant_violation_detection_and_action(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    sum_context_t sum_data = { 10, 20, 30 }; /* 10 + 20 == 30 -> Holds */

    uint32_t id_rec = 0, id_log = 0, id_panic = 0;

    assert(invariant_register(&mon, "inv_record", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD,
                              mock_sum_predicate, &sum_data, &id_rec) == 0);
    assert(invariant_register(&mon, "inv_log", INVARIANT_DEP_PMM, INVARIANT_ACTION_LOG,
                              mock_sum_predicate, &sum_data, &id_log) == 0);
    assert(invariant_register(&mon, "inv_panic", INVARIANT_DEP_PMM, INVARIANT_ACTION_PANIC,
                              mock_sum_predicate, &sum_data, &id_panic) == 0);

    /* Normal trigger with holding invariant */
    assert(invariant_trigger(&mon, INVARIANT_DEP_PMM, 1000) == 3);
    assert(mon.total_violations_detected == 0);
    assert(g_panic_calls == 0);

    /* Corrupt sum data: 10 + 20 != 999 */
    sum_data.expected_sum = 999;
    g_panic_calls = 0;
    g_serial_pos = 0;
    g_serial_log[0] = '\0';

    assert(invariant_trigger(&mon, INVARIANT_DEP_PMM, 2000) == 3);

    /* Verify violations recorded */
    assert(mon.total_violations_detected == 3);

    /* Verify log action */
    assert(strstr(g_serial_log, "[INVARIANT VIOLATION] inv_log") != NULL);

    /* Verify panic action */
    assert(g_panic_calls == 1);
    assert(strcmp(g_last_panic, "inv_panic") == 0);

    /* Inspect rule stats */
    invariant_rule_t st;
    assert(invariant_get_rule_stats(&mon, id_rec, &st) == 0);
    assert(st.total_checks == 2);
    assert(st.total_violations == 1);
    assert(st.last_violation_ts == 2000);

    printf("[PASS] test_invariant_violation_detection_and_action\n");
}

static void test_invariant_comparative_benchmark(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    /* Setup 5 rules spanning 5 independent subsystems */
    sum_context_t pmm_state = { 100, 200, 300 }; /* PMM invariant */
    assert(invariant_register(&mon, "pmm_inv", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD,
                              mock_sum_predicate, &pmm_state, NULL) == 0);
    assert(invariant_register(&mon, "vmm_inv", INVARIANT_DEP_VMM, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&mon, "sched_inv", INVARIANT_DEP_SCHED, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&mon, "bcache_inv", INVARIANT_DEP_BCACHE, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&mon, "ipc_inv", INVARIANT_DEP_IPC, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);

    /*
     * Research Question D Simulation:
     * 100 state transitions occur exclusively within PMM (e.g. frame allocations).
     * At step 50, memory metadata corruption occurs in PMM.
     */
    size_t transition_checks_total = 0;
    size_t step_detected_transition = 0;

    for (size_t step = 1; step <= 100; step++) {
        if (step == 50) {
            pmm_state.val_a = 999; /* Corrupt state */
        }

        size_t c = invariant_trigger(&mon, INVARIANT_DEP_PMM, step * 10);
        transition_checks_total += c;

        if (mon.total_violations_detected > 0 && step_detected_transition == 0) {
            step_detected_transition = step;
        }
    }

    /* Transition evaluation executed exactly 100 checks (1 check per transition) */
    assert(transition_checks_total == 100);
    /* Immediate detection at the exact step where corruption occurred */
    assert(step_detected_transition == 50);

    /*
     * Now evaluate Periodic Polling over the same 100 time intervals:
     * Polling checks ALL 5 registered rules on every tick.
     */
    invariant_monitor_t poll_mon;
    invariant_monitor_init(&poll_mon);
    sum_context_t poll_pmm = { 100, 200, 300 };
    assert(invariant_register(&poll_mon, "pmm_inv", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD,
                              mock_sum_predicate, &poll_pmm, NULL) == 0);
    assert(invariant_register(&poll_mon, "vmm_inv", INVARIANT_DEP_VMM, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&poll_mon, "sched_inv", INVARIANT_DEP_SCHED, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&poll_mon, "bcache_inv", INVARIANT_DEP_BCACHE, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);
    assert(invariant_register(&poll_mon, "ipc_inv", INVARIANT_DEP_IPC, INVARIANT_ACTION_RECORD,
                              mock_always_true, NULL, NULL) == 0);

    size_t poll_checks_total = 0;
    for (size_t step = 1; step <= 100; step++) {
        poll_checks_total += invariant_poll_all(&poll_mon, step * 10);
    }

    /* Polling checked 5 rules * 100 ticks = 500 checks (5x overhead!) */
    assert(poll_checks_total == 500);

    printf("[PASS] test_invariant_comparative_benchmark (Transition: %zu checks vs Polling: %zu checks)\n",
           transition_checks_total, poll_checks_total);
}

static void test_invariant_edge_cases(void) {
    invariant_monitor_t mon;
    invariant_monitor_init(&mon);

    /* NULL parameters */
    assert(invariant_register(NULL, "test", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD, mock_always_true, NULL, NULL) == -1);
    assert(invariant_register(&mon, "test", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD, NULL, NULL, NULL) == -1);
    assert(invariant_register(&mon, "test", 0, INVARIANT_ACTION_RECORD, mock_always_true, NULL, NULL) == -1);

    /* Invalid unregister */
    assert(invariant_unregister(NULL, 1) == -1);
    assert(invariant_unregister(&mon, 0) == -1);
    assert(invariant_unregister(&mon, 99) == -1);

    /* Invalid get stats */
    invariant_rule_t st;
    assert(invariant_get_rule_stats(NULL, 1, &st) == -1);
    assert(invariant_get_rule_stats(&mon, 1, NULL) == -1);
    assert(invariant_get_rule_stats(&mon, 1, &st) == -1); /* Rule 1 not active */

    /* Reset verification */
    uint32_t id = 0;
    assert(invariant_register(&mon, "r1", INVARIANT_DEP_PMM, INVARIANT_ACTION_RECORD, mock_always_true, NULL, &id) == 0);
    assert(mon.rule_count == 1);
    invariant_monitor_reset(&mon);
    assert(mon.rule_count == 0);
    assert(invariant_get_rule_stats(&mon, id, &st) == -1);

    printf("[PASS] test_invariant_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS EXP05: Dependency-Aware Runtime Invariant Monitoring Unit Tests ===\n");

    test_invariant_init_and_empty();
    test_invariant_registration_and_capacity();
    test_invariant_dependency_filtering();
    test_invariant_violation_detection_and_action();
    test_invariant_comparative_benchmark();
    test_invariant_edge_cases();

    printf("All EXP05 Runtime Invariant Monitoring tests passed successfully.\n");
    return 0;
}
