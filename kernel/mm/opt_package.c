#include "zefite/mm/opt_package.h"
#include "zefite/kstring.h"

static inline size_t rip_hash(uint64_t rip) {
    return (size_t)((rip ^ (rip >> 6) ^ (rip >> 12)) % OPT_RIP_TABLE_SIZE);
}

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

int opt_package_register_affine_domain(opt_state_t *state, uint64_t base_addr, int64_t stride_bytes, uint64_t total_iters, uint32_t period) {
    if (!state || total_iters == 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->mode = OPT_MODE_AFFINE_SOLVER;
    state->affine_domain.base_page = base_addr & ~(4095ULL);
    int64_t stride_pages = stride_bytes / 4096;
    if (stride_pages == 0) {
        stride_pages = (stride_bytes >= 0) ? 1 : -1;
    }
    state->affine_domain.stride_pages = stride_pages;
    state->affine_domain.total_iters = total_iters;
    state->affine_domain.current_iter = 0;
    state->affine_domain.period = period;
    state->affine_domain.active = true;
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

int opt_package_enable_rip_learner(opt_state_t *state) {
    if (!state) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->mode = OPT_MODE_RIP_LEARNER;
    for (size_t i = 0; i < OPT_RIP_TABLE_SIZE; i++) {
        state->rip_table[i].rip_tag = 0;
        state->rip_table[i].counter = 2; /* Speculative streaming / non-reuse until proven */
        state->rip_table[i].valid = 0;
    }
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

int opt_package_enable_hybrid(opt_state_t *state, uint64_t base_addr, int64_t stride_bytes, uint64_t total_iters, uint32_t period) {
    if (!state || total_iters == 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->mode = OPT_MODE_HYBRID;
    state->affine_domain.base_page = base_addr & ~(4095ULL);
    int64_t stride_pages = stride_bytes / 4096;
    if (stride_pages == 0) {
        stride_pages = (stride_bytes >= 0) ? 1 : -1;
    }
    state->affine_domain.stride_pages = stride_pages;
    state->affine_domain.total_iters = total_iters;
    state->affine_domain.current_iter = 0;
    state->affine_domain.period = period;
    state->affine_domain.active = true;

    for (size_t i = 0; i < OPT_RIP_TABLE_SIZE; i++) {
        state->rip_table[i].rip_tag = 0;
        state->rip_table[i].counter = 2;
        state->rip_table[i].valid = 0;
    }
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

typedef enum opt_hybrid_reason {
    OPT_HYBRID_NONE = 0,
    OPT_HYBRID_AFFINE,
    OPT_HYBRID_RIP
} opt_hybrid_reason_t;

static size_t opt_find_entry_unlocked(const opt_state_t *state, uint64_t virt_addr) {
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            return i;
        }
    }
    return (size_t)-1;
}

static size_t opt_fallback_unpinned(const opt_state_t *state) {
    for (size_t i = state->count; i > 0; i--) {
        size_t k = i - 1;
        if (!state->entries[k].pinned) {
            return k;
        }
    }
    return (size_t)-1;
}

static size_t select_victim_trace_guided(const opt_state_t *state, bool *out_is_infinite) {
    size_t victim_idx = (size_t)-1;
    size_t furthest_distance = 0;
    *out_is_infinite = false;

    if (!state->trace || state->current_step >= state->trace_len) {
        return opt_fallback_unpinned(state);
    }

    for (size_t f = 0; f < state->count; f++) {
        if (state->entries[f].pinned) {
            continue;
        }
        uint64_t candidate_page = state->entries[f].virt_addr;
        size_t next_use = (size_t)-1;

        for (size_t k = state->current_step + 1; k < state->trace_len; k++) {
            if ((state->trace[k] & ~(4095ULL)) == candidate_page) {
                next_use = k;
                break;
            }
        }

        if (next_use == (size_t)-1) {
            *out_is_infinite = true;
            return f;
        }

        size_t distance = next_use - state->current_step;
        if (victim_idx == (size_t)-1 || distance > furthest_distance) {
            furthest_distance = distance;
            victim_idx = f;
        }
    }

    return victim_idx;
}

static size_t select_victim_predictive(const opt_state_t *state, pattern_tracker_t *tracker,
                                       uint64_t current_page, bool *out_is_infinite) {
    size_t victim_idx = (size_t)-1;
    size_t furthest_distance = 0;
    *out_is_infinite = false;

    uint64_t projected_horizon[OPT_MAX_HORIZON];
    size_t depth = state->horizon_depth;
    if (depth > OPT_MAX_HORIZON) {
        depth = OPT_MAX_HORIZON;
    }

    mem_pattern_type_t pattern = pattern_tracker_get_pattern(tracker);
    int64_t stride = tracker->detected_stride;
    if (stride == 0) {
        stride = 1;
    }

    if (pattern == MEM_PATTERN_SEQUENTIAL || pattern == MEM_PATTERN_STRIDED) {
        uint64_t curr = current_page >> 12;
        for (size_t i = 0; i < depth; i++) {
            curr = (uint64_t)((int64_t)curr + stride);
            projected_horizon[i] = curr << 12;
        }
    } else if (pattern == MEM_PATTERN_CYCLIC && tracker->detected_period > 0) {
        uint32_t period = tracker->detected_period;
        for (size_t i = 0; i < depth; i++) {
            size_t hist_offset = (i % period);
            size_t slot;
            if (tracker->window_count < PATTERN_WINDOW_SIZE) {
                slot = (tracker->window_count >= period) ? (tracker->window_count - period + hist_offset) : 0;
            } else {
                slot = (tracker->window_head + PATTERN_WINDOW_SIZE - period + hist_offset) % PATTERN_WINDOW_SIZE;
            }
            projected_horizon[i] = tracker->window[slot].virt_page << 12;
        }
    } else {
        return opt_fallback_unpinned(state);
    }

    for (size_t f = 0; f < state->count; f++) {
        if (state->entries[f].pinned) {
            continue;
        }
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

        if (victim_idx == (size_t)-1 || next_use > furthest_distance) {
            furthest_distance = next_use;
            victim_idx = f;
        }
    }

    return victim_idx;
}

static size_t calculate_affine_distance(const opt_affine_domain_t *dom, uint64_t page) {
    if (!dom->active || dom->current_iter >= dom->total_iters) {
        return (size_t)-1;
    }

    int64_t diff = (int64_t)(page >> 12) - (int64_t)(dom->base_page >> 12);
    if (dom->stride_pages == 0) {
        return (diff == 0) ? 1 : (size_t)-1;
    }

    if (diff % dom->stride_pages != 0) {
        return (size_t)-1;
    }

    int64_t iter = diff / dom->stride_pages;
    if (dom->period > 0) {
        /* Cyclic/nested loop: pages recur every period iterations */
        if (iter < 0 || iter >= (int64_t)dom->period) {
            return (size_t)-1;
        }
        int64_t cur_phase = (int64_t)(dom->current_iter % dom->period);
        if (iter > cur_phase) {
            return (size_t)(iter - cur_phase);
        } else {
            return (size_t)((int64_t)dom->period - cur_phase + iter);
        }
    } else {
        /* Single-pass linear domain */
        if (iter <= (int64_t)dom->current_iter || iter >= (int64_t)dom->total_iters) {
            return (size_t)-1;
        }
        return (size_t)(iter - (int64_t)dom->current_iter);
    }
}

static size_t select_victim_affine(const opt_state_t *state, bool *out_is_infinite) {
    size_t victim_idx = (size_t)-1;
    size_t furthest_distance = 0;
    *out_is_infinite = false;

    for (size_t f = 0; f < state->count; f++) {
        if (state->entries[f].pinned) {
            continue;
        }
        uint64_t page = state->entries[f].virt_addr;
        size_t dist = calculate_affine_distance(&state->affine_domain, page);

        if (dist == (size_t)-1) {
            *out_is_infinite = true;
            return f;
        }

        if (victim_idx == (size_t)-1 || dist > furthest_distance) {
            furthest_distance = dist;
            victim_idx = f;
        }
    }

    return victim_idx;
}

static size_t select_victim_rip_learner(const opt_state_t *state, bool *out_is_infinite) {
    size_t victim_idx = (size_t)-1;
    uint8_t min_counter = 8;
    *out_is_infinite = false;

    for (size_t f = 0; f < state->count; f++) {
        if (state->entries[f].pinned) {
            continue;
        }
        uint64_t rip = state->entries[f].faulting_rip;
        uint8_t c = 4;
        if (rip != 0) {
            size_t idx = rip_hash(rip);
            if (state->rip_table[idx].valid && state->rip_table[idx].rip_tag == rip) {
                c = state->rip_table[idx].counter;
            }
        }
        if (victim_idx == (size_t)-1 || c < min_counter) {
            min_counter = c;
            victim_idx = f;
        }
    }

    if (victim_idx != (size_t)-1 && min_counter <= 3) {
        *out_is_infinite = true;
    }

    return victim_idx;
}

static size_t select_victim_hybrid(const opt_state_t *state, bool *out_is_infinite, opt_hybrid_reason_t *out_reason) {
    *out_reason = OPT_HYBRID_NONE;

    /* 1. Try Affine Loop Solver first */
    if (state->affine_domain.active) {
        size_t aff_victim = select_victim_affine(state, out_is_infinite);
        if (aff_victim == (size_t)-1) {
            return (size_t)-1;
        }
        if (*out_is_infinite) {
            *out_reason = OPT_HYBRID_AFFINE;
            return aff_victim;
        }
    }

    /* 2. Try RIP Learner */
    size_t rip_victim = select_victim_rip_learner(state, out_is_infinite);
    if (rip_victim == (size_t)-1) {
        return (size_t)-1;
    }
    if (*out_is_infinite) {
        *out_reason = OPT_HYBRID_RIP;
        return rip_victim;
    }

    /* 3. Fallback to Affine furthest distance */
    if (state->affine_domain.active) {
        return select_victim_affine(state, out_is_infinite);
    }

    return opt_fallback_unpinned(state);
}

static size_t opt_select_victim_unlocked(const opt_state_t *state,
                                         pattern_tracker_t *tracker,
                                         uint64_t virt_addr,
                                         bool *out_is_infinite,
                                         opt_hybrid_reason_t *out_hybrid_reason) {
    *out_hybrid_reason = OPT_HYBRID_NONE;
    switch (state->mode) {
    case OPT_MODE_TRACE_GUIDED:
        return select_victim_trace_guided(state, out_is_infinite);
    case OPT_MODE_PREDICTIVE_HORIZON:
        return select_victim_predictive(state, tracker, virt_addr, out_is_infinite);
    case OPT_MODE_AFFINE_SOLVER:
        return select_victim_affine(state, out_is_infinite);
    case OPT_MODE_RIP_LEARNER:
        return select_victim_rip_learner(state, out_is_infinite);
    case OPT_MODE_HYBRID:
    default:
        return select_victim_hybrid(state, out_is_infinite, out_hybrid_reason);
    }
}

int opt_package_reference_rip(opt_state_t *state, uint64_t virt_addr, uint64_t rip, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = OPT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);

    /* Check for cache hit */
    size_t existing_idx = opt_find_entry_unlocked(state, virt_addr);
    if (existing_idx != (size_t)-1) {
        state->stats.total_references++;
        state->simulated_time += 10;
        if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
            pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
        }

        state->stats.hits++;
        state->entries[existing_idx].accessed = 1;
        if (is_write) {
            state->entries[existing_idx].dirty = 1;
        }

        /* Reward RIP for cache hit */
        if (state->entries[existing_idx].faulting_rip != 0) {
            size_t h = rip_hash(state->entries[existing_idx].faulting_rip);
            if (state->rip_table[h].valid && state->rip_table[h].rip_tag == state->entries[existing_idx].faulting_rip) {
                if (state->rip_table[h].counter < 7) {
                    state->rip_table[h].counter += 2;
                    if (state->rip_table[h].counter > 7) {
                        state->rip_table[h].counter = 7;
                    }
                }
            }
        }

        state->current_step++;
        if (state->affine_domain.active) {
            state->affine_domain.current_iter++;
        }
        spinlock_irqrestore(&state->lock, flags);
        return 0; /* Cache Hit */
    }

    if (state->count < state->capacity) {
        state->stats.total_references++;
        state->simulated_time += 10;
        if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
            pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
        }
        state->stats.faults++;

        /* Cold insertion without eviction */
        size_t idx = state->count++;
        state->entries[idx].virt_addr = virt_addr;
        state->entries[idx].faulting_rip = rip;
        state->entries[idx].accessed = 1;
        state->entries[idx].dirty = is_write ? 1 : 0;
        state->entries[idx].pinned = 0;

        if (rip != 0) {
            size_t h = rip_hash(rip);
            if (!state->rip_table[h].valid || state->rip_table[h].rip_tag != rip) {
                state->rip_table[h].rip_tag = rip;
                state->rip_table[h].counter = 2;
                state->rip_table[h].valid = 1;
            }
        }

        state->current_step++;
        if (state->affine_domain.active) {
            state->affine_domain.current_iter++;
        }
        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* Eviction needed: compute victim first so all-pinned failure leaves state intact */
    pattern_tracker_t next_tracker = state->tracker;
    spinlock_init(&next_tracker.lock);
    uint64_t next_time = state->simulated_time + 10;
    if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
        pattern_tracker_record(&next_tracker, virt_addr, is_write, next_time);
    }

    bool is_infinite = false;
    opt_hybrid_reason_t hybrid_reason = OPT_HYBRID_NONE;
    size_t victim_idx = opt_select_victim_unlocked(state, &next_tracker, virt_addr,
                                                   &is_infinite, &hybrid_reason);
    if (victim_idx == (size_t)-1) {
        spinlock_irqrestore(&state->lock, flags);
        return -2; /* All resident entries are pinned */
    }

    if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
        state->tracker = next_tracker;
        spinlock_init(&state->tracker.lock);
    }
    state->simulated_time = next_time;
    state->stats.total_references++;
    state->stats.faults++;

    if (state->mode == OPT_MODE_AFFINE_SOLVER ||
        (state->mode == OPT_MODE_HYBRID && hybrid_reason == OPT_HYBRID_AFFINE)) {
        state->affine_optimal_evictions++;
    } else if (state->mode == OPT_MODE_RIP_LEARNER ||
               (state->mode == OPT_MODE_HYBRID && hybrid_reason == OPT_HYBRID_RIP)) {
        state->rip_guided_evictions++;
    }

    /* Penalize victim RIP if evicted without sufficient reuses */
    uint64_t v_rip = state->entries[victim_idx].faulting_rip;
    if (v_rip != 0) {
        size_t vh = rip_hash(v_rip);
        if (state->rip_table[vh].valid && state->rip_table[vh].rip_tag == v_rip) {
            if (state->rip_table[vh].counter > 0) {
                state->rip_table[vh].counter--;
            }
        }
    }

    uint64_t victim_addr = state->entries[victim_idx].virt_addr;
    state->entries[victim_idx].virt_addr = virt_addr;
    state->entries[victim_idx].faulting_rip = rip;
    state->entries[victim_idx].accessed = 1;
    state->entries[victim_idx].dirty = is_write ? 1 : 0;
    state->entries[victim_idx].pinned = 0;

    if (rip != 0) {
        size_t h = rip_hash(rip);
        if (!state->rip_table[h].valid || state->rip_table[h].rip_tag != rip) {
            state->rip_table[h].rip_tag = rip;
            state->rip_table[h].counter = 2;
            state->rip_table[h].valid = 1;
        }
    }

    state->stats.evictions++;
    state->optimal_evictions++;
    if (is_infinite) {
        state->infinite_distance_evictions++;
    }

    if (out_evicted) {
        *out_evicted = victim_addr;
    }

    state->current_step++;
    if (state->affine_domain.active) {
        state->affine_domain.current_iter++;
    }
    spinlock_irqrestore(&state->lock, flags);
    return 2; /* Fault with eviction */
}

int opt_package_reference(opt_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    return opt_package_reference_rip(state, virt_addr, 0, is_write, out_evicted);
}

void opt_package_get_stats(const opt_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    opt_state_t *mut = (opt_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void opt_package_reset(opt_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    state->count = 0;
    state->current_step = 0;
    state->simulated_time = 0;
    kmemset(state->entries, 0, sizeof(state->entries));
    kmemset(&state->stats, 0, sizeof(state->stats));
    state->optimal_evictions = 0;
    state->infinite_distance_evictions = 0;
    state->affine_optimal_evictions = 0;
    state->rip_guided_evictions = 0;
    state->affine_domain.active = false;
    spinlock_irqrestore(&state->lock, flags);
}

int opt_package_set_backing(opt_state_t *state, const page_backing_ops_t *backing) {
    if (!state) {
        return -1;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    if (backing) {
        state->backing = *backing;
    } else {
        kmemset(&state->backing, 0, sizeof(state->backing));
    }
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

int opt_package_set_pinned(opt_state_t *state, uint64_t virt_addr, bool pinned) {
    if (!state) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    uint64_t flags = spinlock_irqsave(&state->lock);
    size_t idx = opt_find_entry_unlocked(state, virt_addr);
    if (idx == (size_t)-1) {
        spinlock_irqrestore(&state->lock, flags);
        return -1;
    }
    state->entries[idx].pinned = pinned ? 1 : 0;
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

bool opt_package_is_pinned(const opt_state_t *state, uint64_t virt_addr) {
    if (!state) {
        return false;
    }
    virt_addr &= ~(4095ULL);
    opt_state_t *mut = (opt_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    size_t idx = opt_find_entry_unlocked(state, virt_addr);
    bool pinned = (idx != (size_t)-1) && (state->entries[idx].pinned != 0);
    spinlock_irqrestore(&mut->lock, flags);
    return pinned;
}

bool opt_package_contains(const opt_state_t *state, uint64_t virt_addr) {
    if (!state) {
        return false;
    }
    virt_addr &= ~(4095ULL);
    opt_state_t *mut = (opt_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    bool present = (opt_find_entry_unlocked(state, virt_addr) != (size_t)-1);
    spinlock_irqrestore(&mut->lock, flags);
    return present;
}

int opt_package_preview_eviction(const opt_state_t *state, uint64_t virt_addr, bool is_write,
                                 bool *out_would_evict, uint64_t *out_victim_addr) {
    if (!state || state->capacity == 0 || !out_would_evict || !out_victim_addr) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    *out_would_evict = false;
    *out_victim_addr = OPT_INVALID_ADDR;

    opt_state_t *mut = (opt_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);

    if (opt_find_entry_unlocked(state, virt_addr) != (size_t)-1 || state->count < state->capacity) {
        spinlock_irqrestore(&mut->lock, flags);
        return 0;
    }

    pattern_tracker_t tmp_tracker = state->tracker;
    spinlock_init(&tmp_tracker.lock);
    if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
        pattern_tracker_record(&tmp_tracker, virt_addr, is_write, state->simulated_time + 10);
    }

    bool is_infinite = false;
    opt_hybrid_reason_t hybrid_reason = OPT_HYBRID_NONE;
    size_t victim_idx = opt_select_victim_unlocked(state, &tmp_tracker, virt_addr,
                                                   &is_infinite, &hybrid_reason);
    if (victim_idx == (size_t)-1) {
        spinlock_irqrestore(&mut->lock, flags);
        return -2;
    }

    *out_would_evict = true;
    *out_victim_addr = state->entries[victim_idx].virt_addr;
    spinlock_irqrestore(&mut->lock, flags);
    return 0;
}

int opt_package_record_reload_rip(opt_state_t *state, uint64_t virt_addr, uint64_t rip, bool is_write) {
    if (!state || state->capacity == 0) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    uint64_t flags = spinlock_irqsave(&state->lock);
    size_t idx = opt_find_entry_unlocked(state, virt_addr);
    if (idx == (size_t)-1) {
        spinlock_irqrestore(&state->lock, flags);
        return opt_package_reference_rip(state, virt_addr, rip, is_write, NULL);
    }

    state->stats.total_references++;
    state->stats.faults++;
    state->simulated_time += 10;
    if (state->mode == OPT_MODE_PREDICTIVE_HORIZON) {
        pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
    }

    state->entries[idx].accessed = 1;
    if (is_write) {
        state->entries[idx].dirty = 1;
    }
    if (rip != 0) {
        state->entries[idx].faulting_rip = rip;
        size_t h = rip_hash(rip);
        if (!state->rip_table[h].valid || state->rip_table[h].rip_tag != rip) {
            state->rip_table[h].rip_tag = rip;
            state->rip_table[h].counter = 2;
            state->rip_table[h].valid = 1;
        }
    }

    state->current_step++;
    if (state->affine_domain.active) {
        state->affine_domain.current_iter++;
    }
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}
