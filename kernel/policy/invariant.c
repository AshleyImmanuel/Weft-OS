#include "zefite/invariant.h"
#include "zefite/kstring.h"
#include "zefite/panic.h"
#include "zefite/serial.h"

void invariant_monitor_init(invariant_monitor_t *mon) {
    if (!mon) {
        return;
    }

    kmemset(mon, 0, sizeof(invariant_monitor_t));
    spinlock_init(&mon->lock);
}

void invariant_monitor_reset(invariant_monitor_t *mon) {
    if (!mon) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&mon->lock);
    kmemset(mon->rules, 0, sizeof(mon->rules));
    mon->rule_count = 0;
    mon->total_transition_events = 0;
    mon->total_checks_dispatched = 0;
    mon->total_violations_detected = 0;
    spinlock_irqrestore(&mon->lock, flags);
}

int invariant_register(invariant_monitor_t *mon,
                       const char *name,
                       uint32_t dependency_mask,
                       invariant_action_t action,
                       invariant_predicate_fn predicate,
                       void *context,
                       uint32_t *out_rule_id) {
    if (!mon || !predicate || dependency_mask == 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&mon->lock);

    /* Locate first available rule slot */
    size_t slot = INVARIANT_MAX_RULES;
    for (size_t i = 0; i < INVARIANT_MAX_RULES; i++) {
        if (!mon->rules[i].active) {
            slot = i;
            break;
        }
    }

    if (slot == INVARIANT_MAX_RULES) {
        spinlock_irqrestore(&mon->lock, flags);
        return -1; /* Rule capacity reached */
    }

    uint32_t rule_id = (uint32_t)(slot + 1);
    mon->rules[slot].rule_id = rule_id;
    if (name) {
        kstrlcpy(mon->rules[slot].name, name, INVARIANT_NAME_MAX_LEN);
    } else {
        kstrlcpy(mon->rules[slot].name, "unnamed_invariant", INVARIANT_NAME_MAX_LEN);
    }
    mon->rules[slot].dependency_mask = dependency_mask;
    mon->rules[slot].action = action;
    mon->rules[slot].predicate = predicate;
    mon->rules[slot].context = context;
    mon->rules[slot].total_checks = 0;
    mon->rules[slot].total_violations = 0;
    mon->rules[slot].last_check_ts = 0;
    mon->rules[slot].last_violation_ts = 0;
    mon->rules[slot].active = true;

    mon->rule_count++;

    if (out_rule_id) {
        *out_rule_id = rule_id;
    }

    spinlock_irqrestore(&mon->lock, flags);
    return 0;
}

int invariant_unregister(invariant_monitor_t *mon, uint32_t rule_id) {
    if (!mon || rule_id == 0 || rule_id > INVARIANT_MAX_RULES) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&mon->lock);
    size_t slot = (size_t)(rule_id - 1);

    if (!mon->rules[slot].active) {
        spinlock_irqrestore(&mon->lock, flags);
        return -1;
    }

    mon->rules[slot].active = false;
    if (mon->rule_count > 0) {
        mon->rule_count--;
    }

    spinlock_irqrestore(&mon->lock, flags);
    return 0;
}

static size_t evaluate_rules_internal(invariant_monitor_t *mon,
                                      uint32_t match_mask,
                                      bool filter_by_mask,
                                      uint64_t timestamp_ms) {
    if (!mon) {
        return 0;
    }

    /* Temporary snapshot buffer to avoid executing callbacks under the spinlock */
    struct {
        uint32_t               rule_id;
        invariant_predicate_fn predicate;
        void                  *context;
        invariant_action_t     action;
        char                   name[INVARIANT_NAME_MAX_LEN];
    } snapshot[INVARIANT_MAX_RULES];

    size_t snapshot_count = 0;

    uint64_t flags = spinlock_irqsave(&mon->lock);

    mon->total_transition_events++;

    for (size_t i = 0; i < INVARIANT_MAX_RULES; i++) {
        if (!mon->rules[i].active) {
            continue;
        }

        if (filter_by_mask && ((mon->rules[i].dependency_mask & match_mask) == 0)) {
            continue;
        }

        snapshot[snapshot_count].rule_id = mon->rules[i].rule_id;
        snapshot[snapshot_count].predicate = mon->rules[i].predicate;
        snapshot[snapshot_count].context = mon->rules[i].context;
        snapshot[snapshot_count].action = mon->rules[i].action;
        kstrlcpy(snapshot[snapshot_count].name, mon->rules[i].name, INVARIANT_NAME_MAX_LEN);
        snapshot_count++;
    }

    spinlock_irqrestore(&mon->lock, flags);

    if (snapshot_count == 0) {
        return 0;
    }

    /* Execute predicates outside the spinlock to eliminate lock contention */
    bool violation_results[INVARIANT_MAX_RULES];
    for (size_t i = 0; i < snapshot_count; i++) {
        bool ok = snapshot[i].predicate(snapshot[i].context);
        violation_results[i] = !ok;

        if (!ok) {
            if (snapshot[i].action == INVARIANT_ACTION_PANIC) {
                kpanic(snapshot[i].name);
            } else if (snapshot[i].action == INVARIANT_ACTION_LOG) {
                serial_puts("[INVARIANT VIOLATION] ");
                serial_puts(snapshot[i].name);
                serial_puts("\n");
            }
        }
    }

    /* Re-acquire lock to commit check and violation statistics */
    flags = spinlock_irqsave(&mon->lock);

    for (size_t i = 0; i < snapshot_count; i++) {
        size_t slot = (size_t)(snapshot[i].rule_id - 1);
        if (slot < INVARIANT_MAX_RULES && mon->rules[slot].active) {
            mon->rules[slot].total_checks++;
            mon->rules[slot].last_check_ts = timestamp_ms;
            mon->total_checks_dispatched++;

            if (violation_results[i]) {
                mon->rules[slot].total_violations++;
                mon->rules[slot].last_violation_ts = timestamp_ms;
                mon->total_violations_detected++;
            }
        }
    }

    spinlock_irqrestore(&mon->lock, flags);

    return snapshot_count;
}

size_t invariant_trigger(invariant_monitor_t *mon, uint32_t changed_mask, uint64_t timestamp_ms) {
    if (!mon || changed_mask == 0) {
        return 0;
    }
    return evaluate_rules_internal(mon, changed_mask, true, timestamp_ms);
}

size_t invariant_poll_all(invariant_monitor_t *mon, uint64_t timestamp_ms) {
    if (!mon) {
        return 0;
    }
    return evaluate_rules_internal(mon, 0, false, timestamp_ms);
}

int invariant_get_rule_stats(invariant_monitor_t *mon, uint32_t rule_id, invariant_rule_t *out_rule) {
    if (!mon || !out_rule || rule_id == 0 || rule_id > INVARIANT_MAX_RULES) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&mon->lock);
    size_t slot = (size_t)(rule_id - 1);

    if (!mon->rules[slot].active) {
        spinlock_irqrestore(&mon->lock, flags);
        return -1;
    }

    *out_rule = mon->rules[slot];
    spinlock_irqrestore(&mon->lock, flags);
    return 0;
}
