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
    size_t cap = state->capacity;
    kmemset(state, 0, sizeof(fifo_state_t));
    state->capacity = cap;
    spinlock_init(&state->lock);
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
    size_t cap = state->capacity;
    kmemset(state, 0, sizeof(lru_state_t));
    state->capacity = cap;
    spinlock_init(&state->lock);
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
    size_t cap = state->capacity;
    kmemset(state, 0, sizeof(clock_state_t));
    state->capacity = cap;
    spinlock_init(&state->lock);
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
    state->stats.total_references++;
    state->simulated_time += 10;

    /* Feed access to the pattern tracker */
    pattern_tracker_record(&state->tracker, virt_addr, is_write, state->simulated_time);

    uint64_t prefetch_page = 0;
    mem_pattern_action_t action = pattern_tracker_get_action(&state->tracker, &prefetch_page);

    /* Check if page already exists in active frames */
    for (size_t i = 0; i < state->count; i++) {
        if (state->entries[i].virt_addr == virt_addr) {
            state->stats.hits++;
            page_frame_desc_t hit = state->entries[i];
            hit.accessed = 1;
            if (is_write) {
                hit.dirty = 1;
            }

            /* MRU Promotion: shift down to position 0 */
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
        /* Cold insertion at MRU (index 0) */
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

    /* Eviction needed: Determine victim based on PRMS recommendation */
    uint64_t victim_addr = REPLACEMENT_INVALID_ADDR;

    if (action == ACTION_BYPASS_LRU) {
        /*
         * Scan detected: Mark transient (HIR).
         * Evict the newly referenced page directly to prevent polluting resident cache.
         */
        victim_addr = virt_addr;
        state->scan_bypassed_evictions++;
    } else if (action == ACTION_MRU_DEFENSE) {
        /*
         * Cyclical loop scan larger than cache detected (N > C).
         * Under pure LRU, every reference misses (0% hit rate).
         * Under MRU defense, evict the Most Recently Used page (index 0),
         * preserving the older resident (C - 1) pages in cache.
         */
        victim_addr = state->entries[0].virt_addr;
        state->entries[0].virt_addr = virt_addr;
        state->entries[0].accessed = 1;
        state->entries[0].dirty = is_write ? 1 : 0;
        state->mru_defended_evictions++;
    } else {
        /*
         * Default / Localized / Strided:
         * If ACTION_RETAIN_LIR, try to evict an entry from the older half
         * whose accessed bit is zero, retaining low inter-reference recency pages.
         */
        size_t victim_idx = state->capacity - 1; /* Default LRU tail */

        if (action == ACTION_RETAIN_LIR && state->capacity > 2) {
            size_t search_start = state->capacity / 2;
            for (size_t k = state->capacity - 1; k >= search_start; k--) {
                if (state->entries[k].accessed == 0) {
                    victim_idx = k;
                    state->lir_protected_evictions++;
                    break;
                }
            }
        }

        victim_addr = state->entries[victim_idx].virt_addr;

        /* Shift entries down to victim_idx and insert new page at MRU (index 0) */
        for (size_t j = victim_idx; j > 0; j--) {
            state->entries[j] = state->entries[j - 1];
        }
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
    size_t cap = state->capacity;
    kmemset(state, 0, sizeof(adaptive_state_t));
    state->capacity = cap;
    pattern_tracker_init(&state->tracker);
    spinlock_init(&state->lock);
    spinlock_irqrestore(&state->lock, flags);
}
