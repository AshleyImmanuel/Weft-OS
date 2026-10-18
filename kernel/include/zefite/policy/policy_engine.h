#ifndef ZEFITE_POLICY_POLICY_ENGINE_H
#define ZEFITE_POLICY_POLICY_ENGINE_H

#include "zefite/types.h"
#include "zefite/sync.h"

#define POLICY_ENGINE_MAX_POLICIES 16
#define POLICY_NAME_MAX_LEN        32
#define POLICY_INVALID_ID           0

/* Policy Classification Tiers */
typedef enum {
    POLICY_TIER_BASELINE     = 0, /* Conservative, known safe default policy */
    POLICY_TIER_EXPERIMENTAL = 1  /* Speculative, heuristic-driven optimization policy */
} policy_tier_t;

/* Policy Lifecycle State */
typedef enum {
    POLICY_STATE_INACTIVE    = 0, /* Registered but not currently in execution */
    POLICY_STATE_ACTIVE      = 1, /* Primary active execution policy */
    POLICY_STATE_DEGRADED    = 2, /* Incurring high cost or nearing safety bounds */
    POLICY_STATE_ROLLED_BACK = 3  /* Aborted due to safety violation; locked out */
} policy_state_t;

/* Cost-Aware Gate Decision */
typedef enum {
    COST_GATE_REJECT  = 0, /* Expected gain does not justify estimated cost */
    COST_GATE_PROCEED = 1  /* Expected gain strictly exceeds cost threshold + margin */
} cost_gate_decision_t;

/* Anomaly & Rollback Reason Codes */
typedef enum {
    ROLLBACK_REASON_NONE                  = 0,
    ROLLBACK_REASON_CONSECUTIVE_FAILURES  = 1, /* Repeated passes yielded zero/negative gain */
    ROLLBACK_REASON_EFFICIENCY_DEGRADED   = 2, /* Gain-to-cost ratio fell below minimum */
    ROLLBACK_REASON_LATENCY_EXCEEDED      = 3, /* Measured pass latency exceeded maximum budget */
    ROLLBACK_REASON_MANUAL                = 4  /* Explicit operator/test command */
} rollback_reason_t;

/* Callback Function Signatures */
typedef int (*policy_activate_fn)(void *context);
typedef int (*policy_deactivate_fn)(void *context);
typedef int (*policy_step_fn)(size_t target_work, void *context, size_t *out_work_done);

/* Safety Constraints Configuration */
typedef struct {
    uint32_t max_consecutive_failures; /* Default: 3 */
    uint32_t min_efficiency_permille;   /* Min (Gain * 1000 / Cost) required (e.g. 500 = 0.5x) */
    uint64_t max_latency_cycles;        /* Max permissible single-pass cycle cost */
} policy_constraints_t;

/* Policy Registration Descriptor */
typedef struct {
    uint32_t             policy_id;
    char                 name[POLICY_NAME_MAX_LEN];
    policy_tier_t        tier;
    policy_state_t       state;
    policy_activate_fn   activate_cb;
    policy_deactivate_fn deactivate_cb;
    policy_step_fn       step_cb;
    void                *context;
    policy_constraints_t constraints;

    /* Cost-Benefit Metrics */
    uint64_t             total_passes;
    uint64_t             total_cost_units;  /* Cumulative cost (cycles/us) */
    uint64_t             total_gain_units;  /* Cumulative gain (frames/items) */
    uint64_t             ewma_cost;         /* Exponentially weighted moving average cost */
    uint32_t             cost_multiplier;   /* Scaling factor permille (1000 = 1.0x) */
    uint64_t             safety_margin;     /* Hysteresis buffer units */

    /* Anomaly Tracking */
    uint32_t             consecutive_failures;
    uint64_t             last_pass_cost;
    uint64_t             last_pass_gain;
    uint64_t             last_active_ts;
    rollback_reason_t    last_rollback_reason;
    bool                 active;
} policy_desc_t;

/* Rollback Telemetry Event */
typedef struct {
    uint64_t          timestamp_ms;
    uint32_t          rolled_back_policy_id;
    uint32_t          restored_baseline_id;
    rollback_reason_t reason;
    uint64_t          details;
} policy_rollback_event_t;

/* Policy Engine Container */
typedef struct {
    policy_desc_t           policies[POLICY_ENGINE_MAX_POLICIES];
    size_t                  policy_count;
    uint32_t                active_policy_id;
    uint32_t                baseline_policy_id;
    uint64_t                total_switches;
    uint64_t                total_rollbacks;
    policy_rollback_event_t last_rollback;
    spinlock_t              lock;
} policy_engine_t;

/* Global Engine APIs */
void policy_engine_init(policy_engine_t *engine);
void policy_engine_reset(policy_engine_t *engine);

int policy_register(policy_engine_t *engine,
                    const char *name,
                    policy_tier_t tier,
                    policy_activate_fn activate_cb,
                    policy_deactivate_fn deactivate_cb,
                    policy_step_fn step_cb,
                    const policy_constraints_t *constraints,
                    void *context,
                    uint32_t *out_policy_id);

int policy_unregister(policy_engine_t *engine, uint32_t policy_id);

int policy_switch_active(policy_engine_t *engine, uint32_t policy_id, uint64_t timestamp_ms);

cost_gate_decision_t policy_eval_cost_gate(policy_engine_t *engine,
                                          uint32_t policy_id,
                                          uint64_t expected_gain);

int policy_record_pass(policy_engine_t *engine,
                       uint32_t policy_id,
                       uint64_t measured_cost,
                       uint64_t actual_gain,
                       bool success,
                       uint64_t timestamp_ms);

int policy_trigger_safety_rollback(policy_engine_t *engine,
                                   uint32_t policy_id,
                                   rollback_reason_t reason,
                                   uint64_t timestamp_ms);

uint32_t policy_get_active_id(policy_engine_t *engine);
uint32_t policy_get_baseline_id(policy_engine_t *engine);
int policy_get_policy_stats(policy_engine_t *engine, uint32_t policy_id, policy_desc_t *out_desc);

#endif /* ZEFITE_POLICY_POLICY_ENGINE_H */
