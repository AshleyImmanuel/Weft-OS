#include "zefite/policy_engine.h"
#include "zefite/kstring.h"

#define DEFAULT_MAX_CONSECUTIVE_FAILURES 3
#define DEFAULT_MIN_EFFICIENCY_PERMILLE  500  /* 0.5x minimum return */
#define DEFAULT_MAX_LATENCY_CYCLES       100000000ULL
#define DEFAULT_COST_MULTIPLIER          1000 /* 1.0x */
#define DEFAULT_SAFETY_MARGIN            10

void policy_engine_init(policy_engine_t *engine) {
    if (!engine) {
        return;
    }

    kmemset(engine, 0, sizeof(policy_engine_t));
    spinlock_init(&engine->lock);
}

void policy_engine_reset(policy_engine_t *engine) {
    if (!engine) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    kmemset(engine->policies, 0, sizeof(engine->policies));
    engine->policy_count = 0;
    engine->active_policy_id = POLICY_INVALID_ID;
    engine->baseline_policy_id = POLICY_INVALID_ID;
    engine->total_switches = 0;
    engine->total_rollbacks = 0;
    kmemset(&engine->last_rollback, 0, sizeof(engine->last_rollback));
    spinlock_irqrestore(&engine->lock, flags);
}

int policy_register(policy_engine_t *engine,
                    const char *name,
                    policy_tier_t tier,
                    policy_activate_fn activate_cb,
                    policy_deactivate_fn deactivate_cb,
                    policy_step_fn step_cb,
                    const policy_constraints_t *constraints,
                    void *context,
                    uint32_t *out_policy_id) {
    if (!engine) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);

    /* Locate available slot */
    size_t slot = POLICY_ENGINE_MAX_POLICIES;
    for (size_t i = 0; i < POLICY_ENGINE_MAX_POLICIES; i++) {
        if (!engine->policies[i].active) {
            slot = i;
            break;
        }
    }

    if (slot == POLICY_ENGINE_MAX_POLICIES) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1; /* Engine capacity reached */
    }

    uint32_t policy_id = (uint32_t)(slot + 1);
    policy_desc_t *p = &engine->policies[slot];

    p->policy_id = policy_id;
    if (name) {
        kstrlcpy(p->name, name, POLICY_NAME_MAX_LEN);
    } else {
        kstrlcpy(p->name, "unnamed_policy", POLICY_NAME_MAX_LEN);
    }

    p->tier = tier;
    p->state = POLICY_STATE_INACTIVE;
    p->activate_cb = activate_cb;
    p->deactivate_cb = deactivate_cb;
    p->step_cb = step_cb;
    p->context = context;

    if (constraints) {
        p->constraints = *constraints;
    } else {
        p->constraints.max_consecutive_failures = DEFAULT_MAX_CONSECUTIVE_FAILURES;
        p->constraints.min_efficiency_permille = DEFAULT_MIN_EFFICIENCY_PERMILLE;
        p->constraints.max_latency_cycles = DEFAULT_MAX_LATENCY_CYCLES;
    }

    p->total_passes = 0;
    p->total_cost_units = 0;
    p->total_gain_units = 0;
    p->ewma_cost = 0;
    p->cost_multiplier = DEFAULT_COST_MULTIPLIER;
    p->safety_margin = DEFAULT_SAFETY_MARGIN;
    p->consecutive_failures = 0;
    p->last_pass_cost = 0;
    p->last_pass_gain = 0;
    p->last_active_ts = 0;
    p->last_rollback_reason = ROLLBACK_REASON_NONE;
    p->active = true;

    engine->policy_count++;

    /* If first baseline policy, assign as designated default */
    if (tier == POLICY_TIER_BASELINE && engine->baseline_policy_id == POLICY_INVALID_ID) {
        engine->baseline_policy_id = policy_id;
    }

    /* If no policy is active yet and this is a baseline policy, make it active */
    if (engine->active_policy_id == POLICY_INVALID_ID && tier == POLICY_TIER_BASELINE) {
        p->state = POLICY_STATE_ACTIVE;
        engine->active_policy_id = policy_id;
    }

    if (out_policy_id) {
        *out_policy_id = policy_id;
    }

    spinlock_irqrestore(&engine->lock, flags);
    return 0;
}

int policy_unregister(policy_engine_t *engine, uint32_t policy_id) {
    if (!engine || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    size_t slot = (size_t)(policy_id - 1);

    if (!engine->policies[slot].active) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1;
    }

    if (engine->active_policy_id == policy_id && engine->policy_count > 1) {
        /* Cannot unregister active policy without first switching */
        spinlock_irqrestore(&engine->lock, flags);
        return -1;
    }

    engine->policies[slot].active = false;
    engine->policies[slot].state = POLICY_STATE_INACTIVE;
    if (engine->policy_count > 0) {
        engine->policy_count--;
    }

    if (engine->active_policy_id == policy_id) {
        engine->active_policy_id = POLICY_INVALID_ID;
    }
    if (engine->baseline_policy_id == policy_id) {
        engine->baseline_policy_id = POLICY_INVALID_ID;
    }

    spinlock_irqrestore(&engine->lock, flags);
    return 0;
}

int policy_switch_active(policy_engine_t *engine, uint32_t policy_id, uint64_t timestamp_ms) {
    if (!engine || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return -1;
    }

    policy_deactivate_fn old_deact = NULL;
    void *old_ctx = NULL;
    policy_activate_fn new_act = NULL;
    void *new_ctx = NULL;

    uint64_t flags = spinlock_irqsave(&engine->lock);

    size_t new_slot = (size_t)(policy_id - 1);
    if (!engine->policies[new_slot].active ||
        engine->policies[new_slot].state == POLICY_STATE_ROLLED_BACK) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1; /* Policy inactive or previously locked out due to rollback */
    }

    if (engine->active_policy_id == policy_id) {
        spinlock_irqrestore(&engine->lock, flags);
        return 0; /* Already active */
    }

    /* Snapshot old deactivation callback */
    if (engine->active_policy_id != POLICY_INVALID_ID) {
        size_t old_slot = (size_t)(engine->active_policy_id - 1);
        if (engine->policies[old_slot].active) {
            old_deact = engine->policies[old_slot].deactivate_cb;
            old_ctx = engine->policies[old_slot].context;
            engine->policies[old_slot].state = POLICY_STATE_INACTIVE;
        }
    }

    /* Snapshot new activation callback */
    new_act = engine->policies[new_slot].activate_cb;
    new_ctx = engine->policies[new_slot].context;
    engine->policies[new_slot].state = POLICY_STATE_ACTIVE;
    engine->policies[new_slot].last_active_ts = timestamp_ms;
    engine->active_policy_id = policy_id;
    engine->total_switches++;

    spinlock_irqrestore(&engine->lock, flags);

    /* Invoke callbacks outside the spinlock */
    if (old_deact) {
        old_deact(old_ctx);
    }
    if (new_act) {
        new_act(new_ctx);
    }

    return 0;
}

cost_gate_decision_t policy_eval_cost_gate(policy_engine_t *engine,
                                          uint32_t policy_id,
                                          uint64_t expected_gain) {
    if (!engine || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return COST_GATE_REJECT;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    size_t slot = (size_t)(policy_id - 1);

    if (!engine->policies[slot].active) {
        spinlock_irqrestore(&engine->lock, flags);
        return COST_GATE_REJECT;
    }

    policy_desc_t *p = &engine->policies[slot];

    /* If no history yet, allow initialization pass */
    if (p->ewma_cost == 0) {
        spinlock_irqrestore(&engine->lock, flags);
        return COST_GATE_PROCEED;
    }

    /* Cost threshold formula: (EWMA_Cost * CostMultiplier / 1000) + SafetyMargin */
    uint64_t cost_threshold = (p->ewma_cost * (uint64_t)p->cost_multiplier / 1000ULL) +
                              p->safety_margin;

    cost_gate_decision_t decision = (expected_gain >= cost_threshold) ?
                                    COST_GATE_PROCEED : COST_GATE_REJECT;

    spinlock_irqrestore(&engine->lock, flags);
    return decision;
}

static int rollback_unlocked(policy_engine_t *engine,
                             uint32_t policy_id,
                             rollback_reason_t reason,
                             uint64_t timestamp_ms,
                             policy_deactivate_fn *out_old_deact,
                             void **out_old_ctx,
                             policy_activate_fn *out_base_act,
                             void **out_base_ctx) {
    size_t slot = (size_t)(policy_id - 1);
    uint32_t baseline_id = engine->baseline_policy_id;

    if (baseline_id == POLICY_INVALID_ID || baseline_id == policy_id) {
        return -1; /* No distinct baseline policy available to restore */
    }

    size_t base_slot = (size_t)(baseline_id - 1);
    if (!engine->policies[base_slot].active) {
        return -1;
    }

    /* Mark faulty experimental policy as rolled back */
    engine->policies[slot].state = POLICY_STATE_ROLLED_BACK;
    engine->policies[slot].last_rollback_reason = reason;

    /* Prepare callback snapshots */
    *out_old_deact = engine->policies[slot].deactivate_cb;
    *out_old_ctx = engine->policies[slot].context;

    *out_base_act = engine->policies[base_slot].activate_cb;
    *out_base_ctx = engine->policies[base_slot].context;

    /* Switch active policy back to baseline */
    engine->policies[base_slot].state = POLICY_STATE_ACTIVE;
    engine->policies[base_slot].last_active_ts = timestamp_ms;
    engine->active_policy_id = baseline_id;
    engine->total_rollbacks++;

    engine->last_rollback.timestamp_ms = timestamp_ms;
    engine->last_rollback.rolled_back_policy_id = policy_id;
    engine->last_rollback.restored_baseline_id = baseline_id;
    engine->last_rollback.reason = reason;
    engine->last_rollback.details = 0;

    return 0;
}

int policy_record_pass(policy_engine_t *engine,
                       uint32_t policy_id,
                       uint64_t measured_cost,
                       uint64_t actual_gain,
                       bool success,
                       uint64_t timestamp_ms) {
    if (!engine || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return -1;
    }

    policy_deactivate_fn old_deact = NULL;
    void *old_ctx = NULL;
    policy_activate_fn base_act = NULL;
    void *base_ctx = NULL;
    bool need_rollback = false;
    rollback_reason_t rollback_reason = ROLLBACK_REASON_NONE;

    uint64_t flags = spinlock_irqsave(&engine->lock);
    size_t slot = (size_t)(policy_id - 1);

    if (!engine->policies[slot].active) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1;
    }

    policy_desc_t *p = &engine->policies[slot];

    p->total_passes++;
    p->total_cost_units += measured_cost;
    p->total_gain_units += actual_gain;
    p->last_pass_cost = measured_cost;
    p->last_pass_gain = actual_gain;

    /* Update EWMA cost: (7/8 * old) + (1/8 * new) */
    if (p->ewma_cost == 0) {
        p->ewma_cost = measured_cost;
    } else {
        p->ewma_cost = (p->ewma_cost * 7ULL + measured_cost) / 8ULL;
    }

    if (!success || actual_gain == 0) {
        p->consecutive_failures++;
    } else {
        p->consecutive_failures = 0;
    }

    /* Check safety invariants for experimental policies */
    if (p->tier == POLICY_TIER_EXPERIMENTAL) {
        if (p->consecutive_failures >= p->constraints.max_consecutive_failures) {
            need_rollback = true;
            rollback_reason = ROLLBACK_REASON_CONSECUTIVE_FAILURES;
        } else if (p->constraints.max_latency_cycles > 0 &&
                   measured_cost > p->constraints.max_latency_cycles) {
            need_rollback = true;
            rollback_reason = ROLLBACK_REASON_LATENCY_EXCEEDED;
        }
    }

    if (need_rollback && engine->active_policy_id == policy_id) {
        rollback_unlocked(engine, policy_id, rollback_reason, timestamp_ms,
                          &old_deact, &old_ctx, &base_act, &base_ctx);
    }

    spinlock_irqrestore(&engine->lock, flags);

    /* If rollback was triggered, execute callbacks outside spinlock */
    if (need_rollback) {
        if (old_deact) old_deact(old_ctx);
        if (base_act) base_act(base_ctx);
    }

    return 0;
}

int policy_trigger_safety_rollback(policy_engine_t *engine,
                                   uint32_t policy_id,
                                   rollback_reason_t reason,
                                   uint64_t timestamp_ms) {
    if (!engine || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return -1;
    }

    policy_deactivate_fn old_deact = NULL;
    void *old_ctx = NULL;
    policy_activate_fn base_act = NULL;
    void *base_ctx = NULL;

    uint64_t flags = spinlock_irqsave(&engine->lock);

    if (engine->active_policy_id != policy_id) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1;
    }

    int rc = rollback_unlocked(engine, policy_id, reason, timestamp_ms,
                               &old_deact, &old_ctx, &base_act, &base_ctx);

    spinlock_irqrestore(&engine->lock, flags);

    if (rc == 0) {
        if (old_deact) old_deact(old_ctx);
        if (base_act) base_act(base_ctx);
    }

    return rc;
}

uint32_t policy_get_active_id(policy_engine_t *engine) {
    if (!engine) {
        return POLICY_INVALID_ID;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    uint32_t id = engine->active_policy_id;
    spinlock_irqrestore(&engine->lock, flags);
    return id;
}

uint32_t policy_get_baseline_id(policy_engine_t *engine) {
    if (!engine) {
        return POLICY_INVALID_ID;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    uint32_t id = engine->baseline_policy_id;
    spinlock_irqrestore(&engine->lock, flags);
    return id;
}

int policy_get_policy_stats(policy_engine_t *engine, uint32_t policy_id, policy_desc_t *out_desc) {
    if (!engine || !out_desc || policy_id == POLICY_INVALID_ID || policy_id > POLICY_ENGINE_MAX_POLICIES) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&engine->lock);
    size_t slot = (size_t)(policy_id - 1);

    if (!engine->policies[slot].active) {
        spinlock_irqrestore(&engine->lock, flags);
        return -1;
    }

    *out_desc = engine->policies[slot];
    spinlock_irqrestore(&engine->lock, flags);
    return 0;
}
