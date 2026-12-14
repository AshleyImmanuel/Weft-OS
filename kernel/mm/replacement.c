#include "zefite/mm/replacement.h"
#include "zefite/kstring.h"

/* -------------------------------------------------------------------------- */
/* 1. FIFO (First-In, First-Out) Replacement Policy                           */
/* -------------------------------------------------------------------------- */

int fifo_policy_init(fifo_state_t *state, size_t capacity) {
    if (!state || capacity == 0 || capacity > REPLACEMENT_MAX_CAPACITY) {
        return -1;
    }

    kmemset(state, 0, sizeof(fifo_state_t));
    state->capacity = capacity;
    spinlock_init(&state->lock);
    return 0;
}

int fifo_policy_reference(fifo_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = REPLACEMENT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->stats.total_references++;

    /* Check if page already exists in active frames */
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            state->stats.hits++;
            state->entries[i].accessed = 1;
            if (is_write) {
                state->entries[i].dirty = 1;
            }
            spinlock_irqrestore(&state->lock, flags);
            return 0; /* Cache Hit */
        }
    }

    /* Page Fault */
    state->stats.faults++;

    if (state->count < state->capacity) {
        /* Cold allocation without eviction */
        size_t idx = state->count++;
        state->entries[idx].virt_addr = virt_addr;
        state->entries[idx].accessed = 1;
        state->entries[idx].dirty = is_write ? 1 : 0;
        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* FIFO Eviction: Evict entry at head */
    size_t victim_idx = state->head;
    uint64_t victim_addr = state->entries[victim_idx].virt_addr;

    state->entries[victim_idx].virt_addr = virt_addr;
    state->entries[victim_idx].accessed = 1;
    state->entries[victim_idx].dirty = is_write ? 1 : 0;
    state->head = (state->head + 1) % state->capacity;
    state->stats.evictions++;

    if (out_evicted) {
        *out_evicted = victim_addr;
    }

    spinlock_irqrestore(&state->lock, flags);
    return 2; /* Fault with eviction */
}

void fifo_policy_get_stats(const fifo_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    fifo_state_t *mut = (fifo_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void fifo_policy_reset(fifo_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    kmemset(state->entries, 0, sizeof(state->entries));
    state->count = 0;
    state->head = 0;
    state->tail = 0;
    kmemset(&state->stats, 0, sizeof(state->stats));
    spinlock_irqrestore(&state->lock, flags);
}

/* -------------------------------------------------------------------------- */
/* 2. True LRU (Least Recently Used) Replacement Policy                       */
/* -------------------------------------------------------------------------- */

int lru_policy_init(lru_state_t *state, size_t capacity) {
    if (!state || capacity == 0 || capacity > REPLACEMENT_MAX_CAPACITY) {
        return -1;
    }

    kmemset(state, 0, sizeof(lru_state_t));
    state->capacity = capacity;
    spinlock_init(&state->lock);
    return 0;
}

int lru_policy_reference(lru_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = REPLACEMENT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->stats.total_references++;

    /* Check if page already exists in active frames */
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            state->stats.hits++;
            page_frame_desc_t hit = state->entries[i];
            hit.accessed = 1;
            if (is_write) {
                hit.dirty = 1;
            }

            /* Shift entries down to move hit entry to index 0 (Most Recently Used) */
            for (size_t j = i; j > 0; j--) {
                state->entries[j] = state->entries[j - 1];
            }
            state->entries[0] = hit;

            spinlock_irqrestore(&state->lock, flags);
            return 0; /* Cache Hit */
        }
    }

    /* Page Fault */
    state->stats.faults++;

    if (state->count < state->capacity) {
        /* Cold insertion at head */
        for (size_t j = state->count; j > 0; j--) {
            state->entries[j] = state->entries[j - 1];
        }
        state->entries[0].virt_addr = virt_addr;
        state->entries[0].accessed = 1;
        state->entries[0].dirty = is_write ? 1 : 0;
        state->count++;

        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* LRU Eviction: Entry at index (capacity - 1) is Least Recently Used */
    uint64_t victim_addr = state->entries[state->capacity - 1].virt_addr;

    for (size_t j = state->capacity - 1; j > 0; j--) {
        state->entries[j] = state->entries[j - 1];
    }
    state->entries[0].virt_addr = virt_addr;
    state->entries[0].accessed = 1;
    state->entries[0].dirty = is_write ? 1 : 0;
    state->stats.evictions++;

    if (out_evicted) {
        *out_evicted = victim_addr;
    }

    spinlock_irqrestore(&state->lock, flags);
    return 2; /* Fault with eviction */
}

void lru_policy_get_stats(const lru_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    lru_state_t *mut = (lru_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void lru_policy_reset(lru_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    kmemset(state->entries, 0, sizeof(state->entries));
    state->count = 0;
    kmemset(&state->stats, 0, sizeof(state->stats));
    spinlock_irqrestore(&state->lock, flags);
}

/* -------------------------------------------------------------------------- */
/* 3. CLOCK (Second-Chance) Replacement Policy                                */
/* -------------------------------------------------------------------------- */

int clock_policy_init(clock_state_t *state, size_t capacity) {
    if (!state || capacity == 0 || capacity > REPLACEMENT_MAX_CAPACITY) {
        return -1;
    }

    kmemset(state, 0, sizeof(clock_state_t));
    state->capacity = capacity;
    spinlock_init(&state->lock);
    return 0;
}

int clock_policy_reference(clock_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = REPLACEMENT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);
    state->stats.total_references++;

    /* Check if page already exists in active frames */
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            state->stats.hits++;
            state->entries[i].accessed = 1; /* Second chance set */
            if (is_write) {
                state->entries[i].dirty = 1;
            }
            spinlock_irqrestore(&state->lock, flags);
            return 0; /* Cache Hit */
        }
    }

    /* Page Fault */
    state->stats.faults++;

    if (state->count < state->capacity) {
        /* Cold insertion */
        size_t idx = state->count++;
        state->entries[idx].virt_addr = virt_addr;
        state->entries[idx].accessed = 1;
        state->entries[idx].dirty = is_write ? 1 : 0;

        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* CLOCK Scan: Find entry with accessed == 0 */
    while (1) {
        if (state->entries[state->hand].accessed == 0) {
            /* Victim found */
            size_t victim_idx = state->hand;
            uint64_t victim_addr = state->entries[victim_idx].virt_addr;

            state->entries[victim_idx].virt_addr = virt_addr;
            state->entries[victim_idx].accessed = 1;
            state->entries[victim_idx].dirty = is_write ? 1 : 0;
            state->hand = (state->hand + 1) % state->capacity;
            state->stats.evictions++;

            if (out_evicted) {
                *out_evicted = victim_addr;
            }

            spinlock_irqrestore(&state->lock, flags);
            return 2; /* Fault with eviction */
        }

        /* Second chance: clear accessed bit and advance clock hand */
        state->entries[state->hand].accessed = 0;
        state->hand = (state->hand + 1) % state->capacity;
    }
}

void clock_policy_get_stats(const clock_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    clock_state_t *mut = (clock_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void clock_policy_reset(clock_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    kmemset(state->entries, 0, sizeof(state->entries));
    state->count = 0;
    state->hand = 0;
    kmemset(&state->stats, 0, sizeof(state->stats));
    spinlock_irqrestore(&state->lock, flags);
}

/* -------------------------------------------------------------------------- */
/* 4. Belady's Optimal (OPT) Offline Evaluator                                */
/* -------------------------------------------------------------------------- */

int opt_evaluate_trace(const uint64_t *trace, size_t trace_len, size_t capacity, page_replacement_stats_t *out_stats) {
    if (!trace || trace_len == 0 || capacity == 0 || capacity > REPLACEMENT_MAX_CAPACITY || !out_stats) {
        return -1;
    }

    kmemset(out_stats, 0, sizeof(page_replacement_stats_t));

    uint64_t frames[REPLACEMENT_MAX_CAPACITY];
    size_t frame_count = 0;

    for (size_t step = 0; step < trace_len; step++) {
        uint64_t page = trace[step] & ~(4095ULL);
        out_stats->total_references++;

        /* Check hit */
        bool hit = false;
        for (size_t i = 0; i < frame_count; i++) {
            if (frames[i] == page) {
                hit = true;
                out_stats->hits++;
                break;
            }
        }

        if (hit) {
            continue;
        }

        /* Fault */
        out_stats->faults++;

        if (frame_count < capacity) {
            frames[frame_count++] = page;
            continue;
        }

        /* OPT Eviction: Find frame referenced furthest in future */
        size_t victim_idx = 0;
        size_t furthest_distance = 0;

        for (size_t f = 0; f < frame_count; f++) {
            size_t next_use = (size_t)-1;
            for (size_t k = step + 1; k < trace_len; k++) {
                if ((trace[k] & ~(4095ULL)) == frames[f]) {
                    next_use = k;
                    break;
                }
            }

            if (next_use == (size_t)-1) {
                /* Never referenced again: ideal eviction victim */
                victim_idx = f;
                furthest_distance = (size_t)-1;
                break;
            }

            if (next_use > furthest_distance) {
                furthest_distance = next_use;
                victim_idx = f;
            }
        }

        frames[victim_idx] = page;
        out_stats->evictions++;
    }

    return 0;
}

/* -------------------------------------------------------------------------- */
/* 5. Adaptive Pattern-Aware Replacement Policy                               */
/* -------------------------------------------------------------------------- */

typedef enum adaptive_evict_kind {
    ADAPTIVE_EVICT_LRU_OR_LIR = 0,
    ADAPTIVE_EVICT_MRU,
    ADAPTIVE_EVICT_BYPASS,
    ADAPTIVE_EVICT_LIR_PROTECTED
} adaptive_evict_kind_t;

static size_t adaptive_find_entry_unlocked(const adaptive_state_t *state, uint64_t virt_addr) {
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            return i;
        }
    }
    return (size_t)-1;
}

static int adaptive_select_victim_unlocked(const adaptive_state_t *state,
                                         mem_pattern_action_t action,
                                         uint64_t virt_addr,
                                         size_t *out_victim_idx,
                                         uint64_t *out_victim_addr,
                                         adaptive_evict_kind_t *out_kind) {
    if (action == ACTION_BYPASS_LRU) {
        *out_victim_idx = (size_t)-1;
        *out_victim_addr = virt_addr;
        *out_kind = ADAPTIVE_EVICT_BYPASS;
        return 0;
    }

    if (action == ACTION_MRU_DEFENSE) {
        for (size_t k = 0; k < state->count; k++) {
            if ((state->entries[k].flags & REPLACEMENT_ENTRY_PINNED) == 0) {
                *out_victim_idx = k;
                *out_victim_addr = state->entries[k].virt_addr;
                *out_kind = ADAPTIVE_EVICT_MRU;
                return 0;
            }
        }
        return -2;
    }

    if (action == ACTION_RETAIN_LIR && state->capacity > 2 && state->count > 2) {
        size_t search_start = state->count / 2;
        for (size_t i = state->count; i > search_start; i--) {
            size_t k = i - 1;
            if (state->entries[k].accessed == 0 &&
                (state->entries[k].flags & REPLACEMENT_ENTRY_PINNED) == 0) {
                *out_victim_idx = k;
                *out_victim_addr = state->entries[k].virt_addr;
                *out_kind = ADAPTIVE_EVICT_LIR_PROTECTED;
                return 0;
            }
        }
    }

    for (size_t i = state->count; i > 0; i--) {
        size_t k = i - 1;
        if ((state->entries[k].flags & REPLACEMENT_ENTRY_PINNED) == 0) {
            *out_victim_idx = k;
            *out_victim_addr = state->entries[k].virt_addr;
            *out_kind = ADAPTIVE_EVICT_LRU_OR_LIR;
            return 0;
        }
    }

    return -2;
}

int adaptive_policy_init(adaptive_state_t *state, size_t capacity) {
    if (!state || capacity == 0 || capacity > REPLACEMENT_MAX_CAPACITY) {
        return -1;
    }

    kmemset(state, 0, sizeof(adaptive_state_t));
    state->capacity = capacity;
    pattern_tracker_init(&state->tracker);
    spinlock_init(&state->lock);
    return 0;
}

int adaptive_policy_reference(adaptive_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted) {
    if (!state || state->capacity == 0) {
        return -1;
    }

    virt_addr &= ~(4095ULL);
    if (out_evicted) {
        *out_evicted = REPLACEMENT_INVALID_ADDR;
    }

    uint64_t flags = spinlock_irqsave(&state->lock);

    /* Check if page already exists in active frames */
    size_t existing_idx = adaptive_find_entry_unlocked(state, virt_addr);
    if (existing_idx != (size_t)-1) {
        state->stats.total_references++;
        state->simulated_time += 10;
        pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
        state->stats.hits++;

        page_frame_desc_t hit = state->entries[existing_idx];
        hit.accessed = 1;
        if (is_write) {
            hit.dirty = 1;
        }

        /* MRU Promotion: shift down to position 0 */
        for (size_t j = existing_idx; j > 0; j--) {
            state->entries[j] = state->entries[j - 1];
        }
        state->entries[0] = hit;

        spinlock_irqrestore(&state->lock, flags);
        return 0; /* Cache Hit */
    }

    if (state->count < state->capacity) {
        state->stats.total_references++;
        state->simulated_time += 10;
        pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);
        state->stats.faults++;

        /* Cold insertion at MRU (index 0) */
        for (size_t j = state->count; j > 0; j--) {
            state->entries[j] = state->entries[j - 1];
        }
        kmemset(&state->entries[0], 0, sizeof(state->entries[0]));
        state->entries[0].virt_addr = virt_addr;
        state->entries[0].accessed = 1;
        state->entries[0].dirty = is_write ? 1 : 0;
        state->count++;

        spinlock_irqrestore(&state->lock, flags);
        return 1; /* Fault without eviction */
    }

    /* Eviction needed: compute action using temporary tracker so pinned failure never mutates state */
    pattern_tracker_t next_tracker = state->tracker;
    spinlock_init(&next_tracker.lock);
    uint64_t next_time = state->simulated_time + 10;
    pattern_tracker_record(&next_tracker, virt_addr, is_write, next_time);

    uint64_t prefetch_page = 0;
    mem_pattern_action_t action = pattern_tracker_get_action(&next_tracker, &prefetch_page);

    size_t victim_idx = (size_t)-1;
    uint64_t victim_addr = REPLACEMENT_INVALID_ADDR;
    adaptive_evict_kind_t evict_kind = ADAPTIVE_EVICT_LRU_OR_LIR;
    if (adaptive_select_victim_unlocked(state, action, virt_addr,
                                        &victim_idx, &victim_addr, &evict_kind) != 0) {
        spinlock_irqrestore(&state->lock, flags);
        return -2; /* All resident entries are pinned */
    }

    state->tracker = next_tracker;
    spinlock_init(&state->tracker.lock);
    state->simulated_time = next_time;
    state->stats.total_references++;
    state->stats.faults++;

    if (evict_kind == ADAPTIVE_EVICT_BYPASS) {
        state->scan_bypassed_evictions++;
    } else {
        if (evict_kind == ADAPTIVE_EVICT_MRU) {
            state->mru_defended_evictions++;
        } else if (evict_kind == ADAPTIVE_EVICT_LIR_PROTECTED) {
            state->lir_protected_evictions++;
        }
        for (size_t j = victim_idx; j > 0; j--) {
            state->entries[j] = state->entries[j - 1];
        }
        kmemset(&state->entries[0], 0, sizeof(state->entries[0]));
        state->entries[0].virt_addr = virt_addr;
        state->entries[0].accessed = 1;
        state->entries[0].dirty = is_write ? 1 : 0;
    }

    state->stats.evictions++;
    if (out_evicted) {
        *out_evicted = victim_addr;
    }

    spinlock_irqrestore(&state->lock, flags);
    return 2; /* Fault with eviction */
}

void adaptive_policy_get_stats(const adaptive_state_t *state, page_replacement_stats_t *out_stats) {
    if (!state || !out_stats) {
        return;
    }
    adaptive_state_t *mut = (adaptive_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    *out_stats = state->stats;
    spinlock_irqrestore(&mut->lock, flags);
}

void adaptive_policy_reset(adaptive_state_t *state) {
    if (!state) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&state->lock);
    kmemset(state->entries, 0, sizeof(state->entries));
    state->count = 0;
    pattern_tracker_reset(&state->tracker);
    kmemset(&state->stats, 0, sizeof(state->stats));
    state->simulated_time = 0;
    state->mru_defended_evictions = 0;
    state->scan_bypassed_evictions = 0;
    state->lir_protected_evictions = 0;
    spinlock_irqrestore(&state->lock, flags);
}

int adaptive_policy_set_backing(adaptive_state_t *state, const page_backing_ops_t *backing) {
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

int adaptive_policy_set_pinned(adaptive_state_t *state, uint64_t virt_addr, bool pinned) {
    if (!state) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    uint64_t flags = spinlock_irqsave(&state->lock);
    size_t idx = adaptive_find_entry_unlocked(state, virt_addr);
    if (idx == (size_t)-1) {
        spinlock_irqrestore(&state->lock, flags);
        return -1;
    }
    if (pinned) {
        state->entries[idx].flags |= REPLACEMENT_ENTRY_PINNED;
    } else {
        state->entries[idx].flags &= ~REPLACEMENT_ENTRY_PINNED;
    }
    spinlock_irqrestore(&state->lock, flags);
    return 0;
}

bool adaptive_policy_is_pinned(const adaptive_state_t *state, uint64_t virt_addr) {
    if (!state) {
        return false;
    }
    virt_addr &= ~(4095ULL);
    adaptive_state_t *mut = (adaptive_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    size_t idx = adaptive_find_entry_unlocked(state, virt_addr);
    bool pinned = (idx != (size_t)-1) && ((state->entries[idx].flags & REPLACEMENT_ENTRY_PINNED) != 0);
    spinlock_irqrestore(&mut->lock, flags);
    return pinned;
}

bool adaptive_policy_contains(const adaptive_state_t *state, uint64_t virt_addr) {
    if (!state) {
        return false;
    }
    virt_addr &= ~(4095ULL);
    adaptive_state_t *mut = (adaptive_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);
    bool present = (adaptive_find_entry_unlocked(state, virt_addr) != (size_t)-1);
    spinlock_irqrestore(&mut->lock, flags);
    return present;
}

int adaptive_policy_preview_eviction(const adaptive_state_t *state, uint64_t virt_addr, bool is_write,
                                     bool *out_would_evict, uint64_t *out_victim_addr) {
    if (!state || state->capacity == 0 || !out_would_evict || !out_victim_addr) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    *out_would_evict = false;
    *out_victim_addr = REPLACEMENT_INVALID_ADDR;

    adaptive_state_t *mut = (adaptive_state_t *)(uintptr_t)state;
    uint64_t flags = spinlock_irqsave(&mut->lock);

    if (adaptive_find_entry_unlocked(state, virt_addr) != (size_t)-1 || state->count < state->capacity) {
        spinlock_irqrestore(&mut->lock, flags);
        return 0;
    }

    pattern_tracker_t tmp_tracker = state->tracker;
    spinlock_init(&tmp_tracker.lock);
    pattern_tracker_record(&tmp_tracker, virt_addr, is_write, state->simulated_time + 10);

    uint64_t prefetch_page = 0;
    mem_pattern_action_t action = pattern_tracker_get_action(&tmp_tracker, &prefetch_page);

    size_t victim_idx = (size_t)-1;
    uint64_t victim_addr = REPLACEMENT_INVALID_ADDR;
    adaptive_evict_kind_t evict_kind = ADAPTIVE_EVICT_LRU_OR_LIR;
    int sel_rc = adaptive_select_victim_unlocked(state, action, virt_addr,
                                                 &victim_idx, &victim_addr, &evict_kind);
    spinlock_irqrestore(&mut->lock, flags);
    if (sel_rc != 0) {
        return -2;
    }

    *out_would_evict = true;
    *out_victim_addr = victim_addr;
    return 0;
}

int adaptive_policy_record_reload(adaptive_state_t *state, uint64_t virt_addr, bool is_write) {
    if (!state || state->capacity == 0) {
        return -1;
    }
    virt_addr &= ~(4095ULL);
    uint64_t flags = spinlock_irqsave(&state->lock);
    size_t idx = adaptive_find_entry_unlocked(state, virt_addr);
    if (idx == (size_t)-1) {
        spinlock_irqrestore(&state->lock, flags);
        return adaptive_policy_reference(state, virt_addr, is_write, NULL);
    }

    state->stats.total_references++;
    state->stats.faults++;
    state->simulated_time += 10;
    pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);

    page_frame_desc_t reloaded = state->entries[idx];
    reloaded.accessed = 1;
    if (is_write) {
        reloaded.dirty = 1;
    }
    for (size_t j = idx; j > 0; j--) {
        state->entries[j] = state->entries[j - 1];
    }
    state->entries[0] = reloaded;

    spinlock_irqrestore(&state->lock, flags);
    return 0;
}
