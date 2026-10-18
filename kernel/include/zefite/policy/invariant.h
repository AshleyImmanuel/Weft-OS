#ifndef ZEFITE_POLICY_INVARIANT_H
#define ZEFITE_POLICY_INVARIANT_H

#include "zefite/types.h"
#include "zefite/sync.h"

#define INVARIANT_MAX_RULES      32
#define INVARIANT_NAME_MAX_LEN   32
#define INVARIANT_INVALID_RULE    0

/* State Domain Dependency Bitmasks */
typedef enum {
    INVARIANT_DEP_NONE   = 0,
    INVARIANT_DEP_PMM    = (1U << 0), /* Physical Memory Manager */
    INVARIANT_DEP_VMM    = (1U << 1), /* Virtual Memory Manager / Address Spaces */
    INVARIANT_DEP_SCHED  = (1U << 2), /* Scheduler and Thread Queues */
    INVARIANT_DEP_BCACHE = (1U << 3), /* Block Buffer Cache */
    INVARIANT_DEP_HEAP   = (1U << 4), /* Kernel Heap / Slabs */
    INVARIANT_DEP_IPC    = (1U << 5), /* IPC Channels and Capability Handles */
    INVARIANT_DEP_ALL    = 0xFFFFFFFF /* Matches all state transitions */
} invariant_dep_t;

/* Reaction on Invariant Violation */
typedef enum {
    INVARIANT_ACTION_RECORD = 0, /* Record telemetry, increment counters without crashing */
    INVARIANT_ACTION_LOG    = 1, /* Log warning and continue execution */
    INVARIANT_ACTION_PANIC  = 2  /* Kernel panic immediately */
} invariant_action_t;

/* Invariant Predicate Function Signature: returns true if invariant holds, false if violated */
typedef bool (*invariant_predicate_fn)(void *context);

/* Invariant Rule Descriptor */
typedef struct {
    uint32_t               rule_id;
    char                   name[INVARIANT_NAME_MAX_LEN];
    uint32_t               dependency_mask; /* Bitmask of invariant_dep_t */
    invariant_action_t     action;
    invariant_predicate_fn predicate;
    void                  *context;
    uint64_t               total_checks;
    uint64_t               total_violations;
    uint64_t               last_check_ts;
    uint64_t               last_violation_ts;
    bool                   active;
} invariant_rule_t;

/* Invariant Monitor State Container */
typedef struct {
    invariant_rule_t rules[INVARIANT_MAX_RULES];
    size_t           rule_count;
    uint64_t         total_transition_events;
    uint64_t         total_checks_dispatched;
    uint64_t         total_violations_detected;
    spinlock_t       lock;
} invariant_monitor_t;

/* APIs */
void invariant_monitor_init(invariant_monitor_t *mon);
void invariant_monitor_reset(invariant_monitor_t *mon);

int invariant_register(invariant_monitor_t *mon,
                       const char *name,
                       uint32_t dependency_mask,
                       invariant_action_t action,
                       invariant_predicate_fn predicate,
                       void *context,
                       uint32_t *out_rule_id);

int invariant_unregister(invariant_monitor_t *mon, uint32_t rule_id);

/* State Transition Trigger: Evaluates ONLY rules whose dependency_mask matches changed_mask */
size_t invariant_trigger(invariant_monitor_t *mon, uint32_t changed_mask, uint64_t timestamp_ms);

/* Periodic Polling Trigger: Evaluates ALL active rules regardless of dependencies (for comparison) */
size_t invariant_poll_all(invariant_monitor_t *mon, uint64_t timestamp_ms);

/* Query statistics for a specific rule */
int invariant_get_rule_stats(invariant_monitor_t *mon, uint32_t rule_id, invariant_rule_t *out_rule);

#endif /* ZEFITE_POLICY_INVARIANT_H */
