#include "zefite/mm/opt_package.h"
#include "zefite/kstring.h"

int opt_package_init(opt_state_t *state, size_t capacity) {
    if (!state || capacity == 0 || capacity > OPT_MAX_CAPACITY) {
        return -1;
    }

    kmemset(state, 0, sizeof(opt_state_t));
    state->capacity = capacity;
    state->mode = OPT_MODE_TRACE_GUIDED;
    pattern_tracker_init(&state->tracker);
    spinlock_init(&state->lock);
    return 0;
}

int opt_package_register_trace(opt_state_t *state, const uint64_t *trace, size_t len) {
    if (!state || !trace || len == 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->trace = trace;
    state->trace_len = len;
    state->current_step = 0;
    state->mode = OPT_MODE_TRACE_GUIDED;
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

int opt_package_enable_predictive_horizon(opt_state_t *state, size_t horizon_depth) {
    if (!state) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    if (horizon_depth == 0 || horizon_depth > OPT_MAX_HORIZON) {
        horizon_depth = 16;
    }
    state->horizon_depth = horizon_depth;
    state->mode = OPT_MODE_PREDICTIVE_HORIZON;
    pattern_tracker_init(&state->tracker);
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

static size_t select_victim_trace_guided(opt_state_t *state, bool *out_is_infinite) {
    size_t victim_idx = 0;
    size_t furthest_distance = 0;
    *out_is_infinite = false;

    if (!state->trace || state->current_step >= state->trace_len) {
        return state->count - 1; /* Fallback to LRU tail */
    }

    for (size_t f = 0; f < state->count; f++) {
        uint64_t candidate_page = state->entries[f].virt_addr;
        size_t next_use = (size_t)-1;

        for (size_t k = state->current_step + 1; k < state->trace_len; k++) {
            if ((state->trace[k] & ~(4095ULL)) == candidate_page) {
                next_use = k;
                break;
            }
        }

        if (next_use == (size_t)-1) {
            /* Page is never referenced again in the trace: ideal victim */
            *out_is_infinite = true;
            return f;
        }

        size_t distance = next_use - state->current_step;
        if (distance > furthest_distance) {
            furthest_distance = distance;
            victim_idx = f;
        }
    }

    return victim_idx;
}

static size_t select_victim_predictive(opt_state_t *state, uint64_t current_page, bool *out_is_infinite) {
    size_t victim_idx = 0;
    size_t furthest_distance = 0;
    *out_is_infinite = false;

    uint64_t projected_horizon[OPT_MAX_HORIZON];
    size_t depth = state->horizon_depth;
    if (depth > OPT_MAX_HORIZON) {
        depth = OPT_MAX_HORIZON;
    }

    mem_pattern_type_t pattern = pattern_tracker_get_pattern(&state->tracker);
    uint64_t prefetch_page = 0;
    pattern_tracker_get_action(&state->tracker, &prefetch_page);

    int64_t stride = state->tracker.detected_stride;
    if (stride == 0) {
        stride = 1;
    }

    /* Build projected future horizon */
    if (pattern == MEM_PATTERN_SEQUENTIAL || pattern == MEM_PATTERN_STRIDED) {
        uint64_t curr = current_page >> 12;
        for (size_t i = 0; i < depth; i++) {
            curr = (uint64_t)((int64_t)curr + stride);
            projected_horizon[i] = curr << 12;
        }
    } else if (pattern == MEM_PATTERN_CYCLIC && state->tracker.detected_period > 0) {
        /* Repeat cyclic sequence into future */
        uint32_t period = state->tracker.detected_period;
        for (size_t i = 0; i < depth; i++) {
            size_t hist_offset = (i % period);
            size_t slot;
            if (state->tracker.window_count < PATTERN_WINDOW_SIZE) {
                slot = (state->tracker.window_count >= period) ? (state->tracker.window_count - period + hist_offset) : 0;
            } else {
                slot = (state->tracker.window_head + PATTERN_WINDOW_SIZE - period + hist_offset) % PATTERN_WINDOW_SIZE;
            }
            projected_horizon[i] = state->tracker.window[slot].virt_page << 12;
        }
    } else {
        /* Unknown or random: default LRU */
        return state->count - 1;
    }

    /* Run Belady selection over the projected future horizon */
    for (size_t f = 0; f < state->count; f++) {
        uint64_t candidate_page = state->entries[f].virt_addr;
        size_t next_use = (size_t)-1;

        for (size_t k = 0; k < depth; k++) {
            if (projected_horizon[k] == candidate_page) {
                next_use = k;
                break;
            }
        }

        if (next_use == (size_t)-1) {
            *out_is_infinite = true;
            return f;
        }

        if (next_use > furthest_distance) {
            furthest_distance = next_use;
            victim_idx = f;
        }
    }

    return victim_idx;
}

int opt_package_reference(opt_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = OPT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->stats.total_references++;
    state->simulated_time += 10;

    if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
        pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
    }

    /* Check for cache hit */
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            state->stats.hits++;
            state->entries[i].accessed = 1;
            if (is_write) {
                state->entries[i].dirty = 1;
            }
            state->current_step++;
            spinlock_irqrestore(&state->lock, flags);
            return 0; /* Cache Hit */
        }
    }

    /* Page Fault */
    state->stats.faults++;

    if (state->count < state->capacity) {
        /* Cold insertion without eviction */
        size_t idx = state->count++;
        state->entries[idx].virt_addr = virt_addr;
        state->entries[idx].accessed = 1;
        state->entries[idx].dirty = is_write ? 1 : 0;
        state->current_step++;
        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* Eviction needed: execute online Belady MIN selection */
    bool is_infinite = false;
    size_t victim_idx;

    if (state->mode == OPT_MODE_TRACE_GUIDED) {
        victim_idx = select_victim_trace_guided(state, &is_infinite);
    } else {
        victim_idx = select_victim_predictive(state, virt_addr, &is_infinite);
    }

    uint64_t victim_addr = state->entries[victim_idx].virt_addr;
    state->entries[victim_idx].virt_addr = virt_addr;
    state->entries[victim_idx].accessed = 1;
    state->entries[victim_idx].dirty = is_write ? 1 : 0;

    state->stats.evictions++;
    state->optimal_evictions++;
    if (is_infinite) {
        state->infinite_distance_evictions++;
    }

    if (out_evicted) {
        *out_evicted = victim_addr;
    }

    state->current_step++;
    spinlock_irqrestore(&state->lock, flags);
    return 2; /* Fault with eviction */
}

void opt_package_get_stats(const opt_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    opt_state_t *mut = (opt_state_t *)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void opt_package_reset(opt_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    size_t cap = state->capacity;
    const uint64_t *tr = state->trace;
    size_t tr_len = state->trace_len;
    opt_mode_t m = state->mode;
    size_t h_depth = state->horizon_depth;

    kmemset(state, 0, sizeof(opt_state_t));
    state->capacity = cap;
    state->trace = tr;
    state->trace_len = tr_len;
    state->mode = m;
    state->horizon_depth = h_depth;
    pattern_tracker_init(&state->tracker);
    spinlock_init(&state->lock);
    spinlock_irqrestore(&state->lock, flags);
}
