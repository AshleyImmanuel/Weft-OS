#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/policy_engine.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

/* Callback counters and contexts */
typedef struct {
    uint32_t activate_count;
    uint32_t deactivate_count;
    uint32_t step_count;
} mock_policy_ctx_t;

static int mock_activate(void *context) {
    mock_policy_ctx_t *ctx = (mock_policy_ctx_t *)context;
    if (ctx) ctx->activate_count++;
    return 0;
}

static int mock_deactivate(void *context) {
    mock_policy_ctx_t *ctx = (mock_policy_ctx_t *)context;
    if (ctx) ctx->deactivate_count++;
    return 0;
}

static int mock_step(size_t target_work, void *context, size_t *out_work_done) {
    mock_policy_ctx_t *ctx = (mock_policy_ctx_t *)context;
    if (ctx) ctx->step_count++;
    if (out_work_done) *out_work_done = target_work;
    return 0;
}

static void test_policy_init_and_registration(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    assert(engine.policy_count == 0);
    assert(engine.active_policy_id == POLICY_INVALID_ID);
    assert(engine.baseline_policy_id == POLICY_INVALID_ID);
    assert(engine.total_switches == 0);
    assert(engine.total_rollbacks == 0);

    /* Register Baseline Policy */
    mock_policy_ctx_t base_ctx = { 0, 0, 0 };
    uint32_t base_id = 0;
    assert(policy_register(&engine, "base_fifo", POLICY_TIER_BASELINE,
                           mock_activate, mock_deactivate, mock_step,
                           NULL, &base_ctx, &base_id) == 0);
    assert(base_id == 1);
    assert(engine.baseline_policy_id == 1);
    /* First baseline auto-becomes active */
    assert(engine.active_policy_id == 1);

    /* Register Experimental Policy */
    mock_policy_ctx_t exp_ctx = { 0, 0, 0 };
    uint32_t exp_id = 0;
    assert(policy_register(&engine, "exp_adaptive_clock", POLICY_TIER_EXPERIMENTAL,
                           mock_activate, mock_deactivate, mock_step,
                           NULL, &exp_ctx, &exp_id) == 0);
    assert(exp_id == 2);
    assert(engine.policy_count == 2);

    /* Fill to capacity */
    for (size_t i = 3; i <= POLICY_ENGINE_MAX_POLICIES; i++) {
        uint32_t id = 0;
        assert(policy_register(&engine, "extra_policy", POLICY_TIER_EXPERIMENTAL,
                               NULL, NULL, NULL, NULL, NULL, &id) == 0);
        assert(id == i);
    }
    assert(engine.policy_count == POLICY_ENGINE_MAX_POLICIES);

    /* Overflow rejection */
    uint32_t overflow_id = 0;
    assert(policy_register(&engine, "overflow", POLICY_TIER_EXPERIMENTAL,
                           NULL, NULL, NULL, NULL, NULL, &overflow_id) == -1);

    /* Unregister inactive policy 3 and re-register */
    assert(policy_unregister(&engine, 3) == 0);
    assert(engine.policy_count == POLICY_ENGINE_MAX_POLICIES - 1);

    uint32_t new_id = 0;
    assert(policy_register(&engine, "reclaimed_slot_3", POLICY_TIER_EXPERIMENTAL,
                           NULL, NULL, NULL, NULL, NULL, &new_id) == 0);
    assert(new_id == 3);
    assert(engine.policy_count == POLICY_ENGINE_MAX_POLICIES);

    printf("[PASS] test_policy_init_and_registration\n");
}

static void test_policy_switching_and_callbacks(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    mock_policy_ctx_t base_ctx = { 0, 0, 0 };
    mock_policy_ctx_t exp_ctx = { 0, 0, 0 };

    uint32_t base_id = 0, exp_id = 0;
    assert(policy_register(&engine, "baseline", POLICY_TIER_BASELINE,
                           mock_activate, mock_deactivate, mock_step,
                           NULL, &base_ctx, &base_id) == 0);
    assert(policy_register(&engine, "experimental", POLICY_TIER_EXPERIMENTAL,
                           mock_activate, mock_deactivate, mock_step,
                           NULL, &exp_ctx, &exp_id) == 0);

    assert(engine.active_policy_id == base_id);

    /* Switch to Experimental Policy */
    assert(policy_switch_active(&engine, exp_id, 1000) == 0);

    assert(engine.active_policy_id == exp_id);
    assert(base_ctx.deactivate_count == 1);
    assert(exp_ctx.activate_count == 1);
    assert(engine.total_switches == 1);

    /* Switch back to Baseline Policy */
    assert(policy_switch_active(&engine, base_id, 2000) == 0);

    assert(engine.active_policy_id == base_id);
    assert(exp_ctx.deactivate_count == 1);
    assert(base_ctx.activate_count == 1);
    assert(engine.total_switches == 2);

    /* Redundant switch to current active policy */
    assert(policy_switch_active(&engine, base_id, 3000) == 0);
    assert(engine.total_switches == 2); /* No switch increment */

    printf("[PASS] test_policy_switching_and_callbacks\n");
}

static void test_policy_cost_aware_decision_gate(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    uint32_t pol_id = 0;
    assert(policy_register(&engine, "compactor", POLICY_TIER_EXPERIMENTAL,
                           NULL, NULL, NULL, NULL, NULL, &pol_id) == 0);

    /* Initial pass with EWMA = 0: must allow initialization pass */
    assert(policy_eval_cost_gate(&engine, pol_id, 5) == COST_GATE_PROCEED);

    /*
     * Record pass 1:
     * Measured cost = 100 cycles, actual gain = 150 frames.
     * EWMA cost becomes 100.
     * Default threshold = (100 * 1000 / 1000) + 10 = 110 units.
     */
    assert(policy_record_pass(&engine, pol_id, 100, 150, true, 1000) == 0);

    /* Expected Gain 120 >= 110 -> PROCEED */
    assert(policy_eval_cost_gate(&engine, pol_id, 120) == COST_GATE_PROCEED);

    /* Expected Gain 90 < 110 -> REJECT (cost outweighs benefit) */
    assert(policy_eval_cost_gate(&engine, pol_id, 90) == COST_GATE_REJECT);

    /*
     * Record pass 2 with high latency cost:
     * Measured cost = 300 cycles, gain = 200.
     * EWMA updates: (100 * 7 + 300) / 8 = 125 cycles.
     * Threshold becomes: 125 + 10 = 135 units.
     */
    assert(policy_record_pass(&engine, pol_id, 300, 200, true, 2000) == 0);

    /* Expected Gain 130 < 135 -> REJECT */
    assert(policy_eval_cost_gate(&engine, pol_id, 130) == COST_GATE_REJECT);

    /* Expected Gain 140 >= 135 -> PROCEED */
    assert(policy_eval_cost_gate(&engine, pol_id, 140) == COST_GATE_PROCEED);

    policy_desc_t stats;
    assert(policy_get_policy_stats(&engine, pol_id, &stats) == 0);
    assert(stats.total_passes == 2);
    assert(stats.total_cost_units == 400);
    assert(stats.total_gain_units == 350);
    assert(stats.ewma_cost == 125);

    printf("[PASS] test_policy_cost_aware_decision_gate\n");
}

static void test_policy_automatic_safety_rollback(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    mock_policy_ctx_t base_ctx = { 0, 0, 0 };
    mock_policy_ctx_t exp_ctx = { 0, 0, 0 };

    uint32_t base_id = 0, exp_id = 0;
    assert(policy_register(&engine, "safe_baseline", POLICY_TIER_BASELINE,
                           mock_activate, mock_deactivate, mock_step,
                           NULL, &base_ctx, &base_id) == 0);

    policy_constraints_t constraints = {
        .max_consecutive_failures = 3,
        .min_efficiency_permille = 500,
        .max_latency_cycles = 1000000ULL
    };

    assert(policy_register(&engine, "faulty_exp", POLICY_TIER_EXPERIMENTAL,
                           mock_activate, mock_deactivate, mock_step,
                           &constraints, &exp_ctx, &exp_id) == 0);

    /* Switch to Experimental */
    assert(policy_switch_active(&engine, exp_id, 1000) == 0);
    assert(engine.active_policy_id == exp_id);

    /* Failure pass 1 (gain = 0) */
    assert(policy_record_pass(&engine, exp_id, 50, 0, false, 1100) == 0);
    assert(engine.active_policy_id == exp_id);

    /* Failure pass 2 (gain = 0) */
    assert(policy_record_pass(&engine, exp_id, 50, 0, false, 1200) == 0);
    assert(engine.active_policy_id == exp_id);

    /* Failure pass 3 (gain = 0) -> Breaches max_consecutive_failures (3) */
    assert(policy_record_pass(&engine, exp_id, 50, 0, false, 1300) == 0);

    /* Automatic rollback must restore baseline! */
    assert(engine.active_policy_id == base_id);
    assert(engine.total_rollbacks == 1);
    assert(exp_ctx.deactivate_count >= 1);
    assert(base_ctx.activate_count >= 1);

    /* Experimental policy must now be in ROLLED_BACK state */
    policy_desc_t exp_stats;
    assert(policy_get_policy_stats(&engine, exp_id, &exp_stats) == 0);
    assert(exp_stats.state == POLICY_STATE_ROLLED_BACK);
    assert(exp_stats.last_rollback_reason == ROLLBACK_REASON_CONSECUTIVE_FAILURES);

    /* Re-switching to rolled-back experimental policy must be rejected */
    assert(policy_switch_active(&engine, exp_id, 1400) == -1);

    printf("[PASS] test_policy_automatic_safety_rollback\n");
}

static void test_policy_latency_overrun_rollback(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    uint32_t base_id = 0, exp_id = 0;
    assert(policy_register(&engine, "safe_baseline", POLICY_TIER_BASELINE,
                           NULL, NULL, NULL, NULL, NULL, &base_id) == 0);

    policy_constraints_t constraints = {
        .max_consecutive_failures = 5,
        .min_efficiency_permille = 500,
        .max_latency_cycles = 5000 /* Max permissible latency: 5000 cycles */
    };

    assert(policy_register(&engine, "slow_policy", POLICY_TIER_EXPERIMENTAL,
                           NULL, NULL, NULL, &constraints, NULL, &exp_id) == 0);

    assert(policy_switch_active(&engine, exp_id, 1000) == 0);
    assert(engine.active_policy_id == exp_id);

    /* Pass within latency limit: 4000 cycles */
    assert(policy_record_pass(&engine, exp_id, 4000, 100, true, 1100) == 0);
    assert(engine.active_policy_id == exp_id);

    /* Pass exceeding latency limit: 8000 cycles -> triggers immediate rollback */
    assert(policy_record_pass(&engine, exp_id, 8000, 100, true, 1200) == 0);

    assert(engine.active_policy_id == base_id);
    assert(engine.total_rollbacks == 1);

    policy_desc_t stats;
    assert(policy_get_policy_stats(&engine, exp_id, &stats) == 0);
    assert(stats.state == POLICY_STATE_ROLLED_BACK);
    assert(stats.last_rollback_reason == ROLLBACK_REASON_LATENCY_EXCEEDED);

    printf("[PASS] test_policy_latency_overrun_rollback\n");
}

static void test_policy_edge_cases(void) {
    policy_engine_t engine;
    policy_engine_init(&engine);

    /* NULL / Invalid registration */
    assert(policy_register(NULL, "test", POLICY_TIER_BASELINE, NULL, NULL, NULL, NULL, NULL, NULL) == -1);

    uint32_t b_id = 0, e_id = 0;
    assert(policy_register(&engine, "base", POLICY_TIER_BASELINE, NULL, NULL, NULL, NULL, NULL, &b_id) == 0);
    assert(policy_register(&engine, "exp", POLICY_TIER_EXPERIMENTAL, NULL, NULL, NULL, NULL, NULL, &e_id) == 0);

    /* Cannot unregister active policy when multiple policies exist */
    assert(policy_unregister(&engine, b_id) == -1);

    /* Invalid policy ID queries */
    assert(policy_switch_active(&engine, 99, 1000) == -1);
    assert(policy_eval_cost_gate(&engine, 99, 100) == COST_GATE_REJECT);
    assert(policy_record_pass(&engine, 99, 100, 100, true, 1000) == -1);

    policy_desc_t st;
    assert(policy_get_policy_stats(&engine, 99, &st) == -1);

    /* Manual rollback trigger */
    assert(policy_switch_active(&engine, e_id, 2000) == 0);
    assert(engine.active_policy_id == e_id);
    assert(policy_trigger_safety_rollback(&engine, e_id, ROLLBACK_REASON_MANUAL, 2100) == 0);
    assert(engine.active_policy_id == b_id);

    printf("[PASS] test_policy_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS EXP06: Cost-Aware Optimization and Dynamic Policy Switching Unit Tests ===\n");

    test_policy_init_and_registration();
    test_policy_switching_and_callbacks();
    test_policy_cost_aware_decision_gate();
    test_policy_automatic_safety_rollback();
    test_policy_latency_overrun_rollback();
    test_policy_edge_cases();

    printf("All EXP06 Policy Engine tests passed successfully.\n");
    return 0;
}
