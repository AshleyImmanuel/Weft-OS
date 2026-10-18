#include "zefite/arbitration.h"
#include "zefite/kstring.h"

#define DEFAULT_OSCILLATION_THRESHOLD 4
#define DAMPEN_DURATION_CYCLES        5

static void record_event_unlocked(arbitration_bus_t *bus,
                                  uint64_t timestamp_ms,
                                  arbitration_event_type_t event_type,
                                  size_t domain_id,
                                  policy_domain_type_t domain_type,
                                  size_t requested,
                                  size_t yielded,
                                  uint32_t details) {
    size_t slot = bus->history_head;
    bus->history[slot].timestamp_ms = timestamp_ms;
    bus->history[slot].event_type = event_type;
    bus->history[slot].domain_id = domain_id;
    bus->history[slot].domain_type = domain_type;
    bus->history[slot].units_requested = requested;
    bus->history[slot].units_yielded = yielded;
    bus->history[slot].details = details;

    bus->history_head = (bus->history_head + 1) % ARBITRATION_HISTORY_CAPACITY;
    if (bus->history_count < ARBITRATION_HISTORY_CAPACITY) {
        bus->history_count++;
    }
    bus->total_events++;
}

static void check_oscillation_unlocked(arbitration_bus_t *bus, uint64_t timestamp_ms) {
    if (bus->history_count < bus->oscillation_threshold || bus->oscillation_threshold < 2) {
        return;
    }

    /* Trace backwards through recent reclaim events */
    size_t threshold = bus->oscillation_threshold;
    size_t reclaims_found = 0;
    size_t domain_history[ARBITRATION_HISTORY_CAPACITY];

    for (size_t i = 0; i < bus->history_count && reclaims_found < threshold; i++) {
        size_t idx = (bus->history_head + ARBITRATION_HISTORY_CAPACITY - 1 - i) % ARBITRATION_HISTORY_CAPACITY;
        if (bus->history[idx].event_type == ARBITRATION_EVENT_RECLAIM) {
            domain_history[reclaims_found++] = bus->history[idx].domain_id;
        }
    }

    if (reclaims_found < threshold) {
        return;
    }

    /* Check if recent reclaims alternate strictly between two distinct domains */
    size_t domain_a = domain_history[0];
    size_t domain_b = domain_history[1];

    if (domain_a == domain_b || domain_a == 0 || domain_b == 0) {
        return;
    }

    bool alternates = true;
    for (size_t i = 2; i < threshold; i++) {
        size_t expected = (i % 2 == 0) ? domain_a : domain_b;
        if (domain_history[i] != expected) {
            alternates = false;
            break;
        }
    }

    if (!alternates) {
        return;
    }

    /* Oscillation detected! Select the domain with higher cost (or lower priority) to dampen */
    size_t idx_a = domain_a - 1;
    size_t idx_b = domain_b - 1;
    size_t victim_domain = domain_a;

    if (idx_a < ARBITRATION_MAX_DOMAINS && idx_b < ARBITRATION_MAX_DOMAINS) {
        uint32_t cost_a = bus->domains[idx_a].cost_weight;
        uint32_t cost_b = bus->domains[idx_b].cost_weight;
        arbitration_priority_t prio_a = bus->domains[idx_a].priority;
        arbitration_priority_t prio_b = bus->domains[idx_b].priority;

        if (prio_a > prio_b) {
            victim_domain = domain_b;
        } else if (prio_b > prio_a) {
            victim_domain = domain_a;
        } else {
            /* Same priority: dampen the higher cost domain */
            victim_domain = (cost_a >= cost_b) ? domain_a : domain_b;
        }
    }

    bus->dampened_mask |= (1U << victim_domain);
    bus->dampen_cycles_left = DAMPEN_DURATION_CYCLES;
    bus->oscillations_detected++;

    record_event_unlocked(bus,
                          timestamp_ms,
                          ARBITRATION_EVENT_OSCILLATION_DETECTED,
                          victim_domain,
                          POLICY_DOMAIN_UNKNOWN,
                          0,
                          0,
                          (uint32_t)victim_domain);
}

void arbitration_bus_init(arbitration_bus_t *bus) {
    if (!bus) {
        return;
    }

    kmemset(bus, 0, sizeof(arbitration_bus_t));
    spinlock_init(&bus->lock);
    bus->oscillation_threshold = DEFAULT_OSCILLATION_THRESHOLD;
}

void arbitration_bus_reset(arbitration_bus_t *bus) {
    if (!bus) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    kmemset(bus->domains, 0, sizeof(bus->domains));
    bus->domain_count = 0;
    kmemset(bus->history, 0, sizeof(bus->history));
    bus->history_head = 0;
    bus->history_count = 0;
    bus->total_events = 0;
    bus->dampened_mask = 0;
    bus->dampen_cycles_left = 0;
    bus->oscillations_detected = 0;
    bus->oscillation_threshold = DEFAULT_OSCILLATION_THRESHOLD;
    spinlock_irqrestore(&bus->lock, flags);
}

int arbitration_register_domain(arbitration_bus_t *bus,
                                policy_domain_type_t type,
                                arbitration_priority_t priority,
                                uint32_t cost_weight,
                                policy_reclaim_fn reclaim_cb,
                                policy_notify_fn notify_cb,
                                void *context,
                                size_t *out_domain_id) {
    if (!bus || type == POLICY_DOMAIN_UNKNOWN) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);

    /* Locate first free slot */
    size_t slot = ARBITRATION_MAX_DOMAINS;
    for (size_t i = 0; i < ARBITRATION_MAX_DOMAINS; i++) {
        if (!bus->domains[i].active) {
            slot = i;
            break;
        }
    }

    if (slot == ARBITRATION_MAX_DOMAINS) {
        spinlock_irqrestore(&bus->lock, flags);
        return -1; /* Bus domain capacity reached */
    }

    size_t id = slot + 1;
    bus->domains[slot].domain_id = id;
    bus->domains[slot].domain_type = type;
    bus->domains[slot].priority = priority;
    bus->domains[slot].cost_weight = (cost_weight == 0) ? 1 : cost_weight;
    bus->domains[slot].reclaim_cb = reclaim_cb;
    bus->domains[slot].notify_cb = notify_cb;
    bus->domains[slot].context = context;
    bus->domains[slot].reclaimable_units = 0;
    bus->domains[slot].total_reclaimed = 0;
    bus->domains[slot].times_reclaimed = 0;
    bus->domains[slot].active = true;

    bus->domain_count++;

    if (out_domain_id) {
        *out_domain_id = id;
    }

    spinlock_irqrestore(&bus->lock, flags);
    return 0;
}

int arbitration_unregister_domain(arbitration_bus_t *bus, size_t domain_id) {
    if (!bus || domain_id == 0 || domain_id > ARBITRATION_MAX_DOMAINS) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    size_t slot = domain_id - 1;

    if (!bus->domains[slot].active) {
        spinlock_irqrestore(&bus->lock, flags);
        return -1;
    }

    bus->domains[slot].active = false;
    bus->dampened_mask &= ~(1U << domain_id);
    if (bus->domain_count > 0) {
        bus->domain_count--;
    }

    spinlock_irqrestore(&bus->lock, flags);
    return 0;
}

int arbitration_update_reclaimable(arbitration_bus_t *bus, size_t domain_id, size_t reclaimable_units) {
    if (!bus || domain_id == 0 || domain_id > ARBITRATION_MAX_DOMAINS) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    size_t slot = domain_id - 1;

    if (!bus->domains[slot].active) {
        spinlock_irqrestore(&bus->lock, flags);
        return -1;
    }

    bus->domains[slot].reclaimable_units = reclaimable_units;
    spinlock_irqrestore(&bus->lock, flags);
    return 0;
}

int arbitration_broadcast_pressure(arbitration_bus_t *bus, pressure_level_t level, uint64_t timestamp_ms) {
    if (!bus) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);

    /* Record broadcast event */
    record_event_unlocked(bus,
                          timestamp_ms,
                          ARBITRATION_EVENT_PRESSURE_UPDATE,
                          0,
                          POLICY_DOMAIN_UNKNOWN,
                          0,
                          0,
                          (uint32_t)level);

    /* Snapshot active domain listeners */
    policy_notify_fn notifiers[ARBITRATION_MAX_DOMAINS];
    void *contexts[ARBITRATION_MAX_DOMAINS];
    size_t active_count = 0;

    for (size_t i = 0; i < ARBITRATION_MAX_DOMAINS; i++) {
        if (bus->domains[i].active && bus->domains[i].notify_cb) {
            notifiers[active_count] = bus->domains[i].notify_cb;
            contexts[active_count] = bus->domains[i].context;
            active_count++;
        }
    }

    spinlock_irqrestore(&bus->lock, flags);

    /* Broadcast notifications to callbacks outside the global lock */
    for (size_t i = 0; i < active_count; i++) {
        notifiers[i](ARBITRATION_EVENT_PRESSURE_UPDATE, (void *)(uintptr_t)level, contexts[i]);
    }

    return 0;
}

size_t arbitration_request_reclaim(arbitration_bus_t *bus,
                                   size_t target_units,
                                   uint64_t timestamp_ms,
                                   size_t *out_domains_contacted) {
    if (!bus || target_units == 0) {
        if (out_domains_contacted) {
            *out_domains_contacted = 0;
        }
        return 0;
    }

    size_t total_reclaimed_batch = 0;
    size_t contacted = 0;

    while (total_reclaimed_batch < target_units) {
        uint64_t flags = spinlock_irqsave(&bus->lock);

        /* Decrement dampening cycle counter if active */
        if (bus->dampen_cycles_left > 0) {
            bus->dampen_cycles_left--;
            if (bus->dampen_cycles_left == 0) {
                bus->dampened_mask = 0;
            }
        }

        /* Rank active domains with available reclaimable quota */
        size_t best_slot = ARBITRATION_MAX_DOMAINS;
        uint64_t best_score = UINT64_MAX;

        for (size_t i = 0; i < ARBITRATION_MAX_DOMAINS; i++) {
            if (!bus->domains[i].active || bus->domains[i].reclaimable_units == 0) {
                continue;
            }

            size_t id = bus->domains[i].domain_id;
            if (bus->dampened_mask & (1U << id)) {
                continue; /* Domain is temporarily dampened to prevent thrashing */
            }

            /* Score calculation: lowest score is reclaimed first.
             * Score = (priority * 1000) + cost_weight.
             */
            uint64_t score = ((uint64_t)bus->domains[i].priority * 1000ULL) +
                             (uint64_t)bus->domains[i].cost_weight;

            if (score < best_score) {
                best_score = score;
                best_slot = i;
            }
        }

        if (best_slot == ARBITRATION_MAX_DOMAINS) {
            /* No more eligible domains available to reclaim from */
            spinlock_irqrestore(&bus->lock, flags);
            break;
        }

        size_t remaining_needed = target_units - total_reclaimed_batch;
        size_t to_request = (remaining_needed < bus->domains[best_slot].reclaimable_units) ?
                            remaining_needed : bus->domains[best_slot].reclaimable_units;

        policy_reclaim_fn cb = bus->domains[best_slot].reclaim_cb;
        void *ctx = bus->domains[best_slot].context;
        size_t domain_id = bus->domains[best_slot].domain_id;
        policy_domain_type_t domain_type = bus->domains[best_slot].domain_type;

        spinlock_irqrestore(&bus->lock, flags);

        /* Invoke domain callback without holding the bus lock */
        size_t yielded = 0;
        if (cb) {
            yielded = cb(to_request, ctx);
        } else {
            yielded = to_request;
        }

        contacted++;
        total_reclaimed_batch += yielded;

        /* Re-acquire lock to update domain quotas and history */
        flags = spinlock_irqsave(&bus->lock);
        if (bus->domains[best_slot].active) {
            if (yielded <= bus->domains[best_slot].reclaimable_units) {
                bus->domains[best_slot].reclaimable_units -= yielded;
            } else {
                bus->domains[best_slot].reclaimable_units = 0;
            }
            bus->domains[best_slot].total_reclaimed += yielded;
            bus->domains[best_slot].times_reclaimed++;
        }

        record_event_unlocked(bus,
                              timestamp_ms,
                              ARBITRATION_EVENT_RECLAIM,
                              domain_id,
                              domain_type,
                              to_request,
                              yielded,
                              (uint32_t)total_reclaimed_batch);

        check_oscillation_unlocked(bus, timestamp_ms);
        spinlock_irqrestore(&bus->lock, flags);

        if (yielded == 0) {
            /* Domain failed to yield requested units; prevent infinite spin */
            break;
        }
    }

    if (out_domains_contacted) {
        *out_domains_contacted = contacted;
    }
    return total_reclaimed_batch;
}

bool arbitration_is_domain_dampened(arbitration_bus_t *bus, size_t domain_id) {
    if (!bus || domain_id == 0 || domain_id > ARBITRATION_MAX_DOMAINS) {
        return false;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    bool dampened = (bus->dampened_mask & (1U << domain_id)) != 0;
    spinlock_irqrestore(&bus->lock, flags);
    return dampened;
}

void arbitration_clear_dampening(arbitration_bus_t *bus) {
    if (!bus) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    bus->dampened_mask = 0;
    bus->dampen_cycles_left = 0;
    spinlock_irqrestore(&bus->lock, flags);
}

void arbitration_set_oscillation_threshold(arbitration_bus_t *bus, uint32_t threshold) {
    if (!bus || threshold < 2) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    bus->oscillation_threshold = threshold;
    spinlock_irqrestore(&bus->lock, flags);
}

size_t arbitration_get_history_count(arbitration_bus_t *bus) {
    if (!bus) {
        return 0;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    size_t count = bus->history_count;
    spinlock_irqrestore(&bus->lock, flags);
    return count;
}

int arbitration_get_event(arbitration_bus_t *bus, size_t index_from_oldest, arbitration_event_t *out_event) {
    if (!bus || !out_event) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&bus->lock);
    if (index_from_oldest >= bus->history_count) {
        spinlock_irqrestore(&bus->lock, flags);
        return -1;
    }

    size_t slot;
    if (bus->history_count < ARBITRATION_HISTORY_CAPACITY) {
        slot = index_from_oldest;
    } else {
        slot = (bus->history_head + index_from_oldest) % ARBITRATION_HISTORY_CAPACITY;
    }

    *out_event = bus->history[slot];
    spinlock_irqrestore(&bus->lock, flags);
    return 0;
}
