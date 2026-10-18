#include "zefite/mm/pattern.h"
#include "zefite/kstring.h"

static pattern_tracker_t g_system_pattern_tracker;
static bool g_pattern_subsystem_initialized = false;

static inline uint64_t get_history_page(const pattern_tracker_t* t, size_t index) {
    if (index >= t->window_count) {
        return PATTERN_INVALID_PAGE;
    }
    size_t slot;
    if (t->window_count < PATTERN_WINDOW_SIZE) {
        slot = index;
    } else {
        slot = (t->window_head + index) % PATTERN_WINDOW_SIZE;
    }
    return t->window[slot].virt_page;
}

void pattern_tracker_init(pattern_tracker_t* tracker) {
    if (!tracker) {
        return;
    }
    kmemset(tracker, 0, sizeof(pattern_tracker_t));
    tracker->prefetch_candidate_page = PATTERN_INVALID_PAGE;
    tracker->current_pattern = MEM_PATTERN_UNKNOWN;
    tracker->recommended_action = ACTION_DEFAULT;
    spinlock_init(&tracker->lock);
}

void pattern_tracker_reset(pattern_tracker_t* tracker) {
    if (!tracker) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&tracker->lock);
    kmemset(tracker->window, 0, sizeof(tracker->window));
    tracker->window_count = 0;
    tracker->window_head = 0;
    tracker->detected_stride = 0;
    tracker->stride_confidence = 0;
    tracker->detected_period = 0;
    tracker->period_confidence = 0;
    tracker->current_pattern = MEM_PATTERN_UNKNOWN;
    tracker->recommended_action = ACTION_DEFAULT;
    tracker->prefetch_candidate_page = PATTERN_INVALID_PAGE;
    tracker->last_fault_timestamp = 0;
    tracker->total_references = 0;
    tracker->phase_transitions_detected = 0;
    kmemset(&tracker->interval_stats, 0, sizeof(tracker->interval_stats));
    spinlock_irqrestore(&tracker->lock, flags);
}

/* Internal evaluation routine executed while holding tracker spinlock */
static void evaluate_patterns_unlocked(pattern_tracker_t* tracker) {
    size_t n = tracker->window_count;
    if (n < PATTERN_MIN_CONFIDENCE + 1) {
        tracker->current_pattern = MEM_PATTERN_UNKNOWN;
        tracker->recommended_action = ACTION_DEFAULT;
        tracker->prefetch_candidate_page = PATTERN_INVALID_PAGE;
        return;
    }

    /* 1. Cyclical Loop / Recurrence Evaluation (Period K from 2 to PATTERN_MAX_PERIOD) */
    for (uint32_t k = 2; k <= PATTERN_MAX_PERIOD && (k * 2) <= n; k++) {
        bool loop_match = true;
        for (size_t i = 0; i < k; i++) {
            uint64_t val_curr = get_history_page(tracker, n - 1 - i);
            uint64_t val_prev = get_history_page(tracker, n - 1 - i - k);
            if (val_curr != val_prev) {
                loop_match = false;
                break;
            }
        }

        if (loop_match) {
            tracker->detected_period = k;
            tracker->period_confidence = k * 2;
            tracker->current_pattern = MEM_PATTERN_CYCLIC;
            tracker->recommended_action = ACTION_MRU_DEFENSE;
            tracker->prefetch_candidate_page = get_history_page(tracker, n - k);
            return;
        }
    }

    /* 2. Stride and Sequential Scan Evaluation */
    uint64_t p_last = get_history_page(tracker, n - 1);
    uint64_t p_prev = get_history_page(tracker, n - 2);
    int64_t last_stride = (int64_t)p_last - (int64_t)p_prev;

    if (last_stride != 0) {
        size_t stride_matches = 1;
        for (size_t i = n - 2; i > 0; i--) {
            int64_t s = (int64_t)get_history_page(tracker, i) - (int64_t)get_history_page(tracker, i - 1);
            if (s == last_stride) {
                stride_matches++;
            } else {
                break;
            }
        }

        if (stride_matches >= PATTERN_MIN_CONFIDENCE) {
            tracker->detected_stride = last_stride;
            tracker->stride_confidence = (uint32_t)stride_matches;
            tracker->prefetch_candidate_page = (uint64_t)((int64_t)p_last + last_stride);

            if (last_stride == 1 || last_stride == -1) {
                tracker->current_pattern = MEM_PATTERN_SEQUENTIAL;
                tracker->recommended_action = ACTION_BYPASS_LRU;
            } else {
                tracker->current_pattern = MEM_PATTERN_STRIDED;
                tracker->recommended_action = ACTION_PREFETCH_STRIDE;
            }
            return;
        }
    }

    /* 3. Unique Page Counting for Localized vs Random Classification */
    uint64_t unique_pages[PATTERN_WINDOW_SIZE];
    size_t unique_count = 0;

    for (size_t i = 0; i < n; i++) {
        uint64_t pg = get_history_page(tracker, i);
        bool found = false;
        for (size_t u = 0; u < unique_count; u++) {
            if (unique_pages[u] == pg) {
                found = true;
                break;
            }
        }
        if (!found) {
            unique_pages[unique_count++] = pg;
        }
    }

    /* Localized Working Set: less than or equal to 1/3 distinct pages in window */
    if (unique_count <= (n / 3) + 1) {
        tracker->current_pattern = MEM_PATTERN_LOCALIZED;
        tracker->recommended_action = ACTION_RETAIN_LIR;
        tracker->prefetch_candidate_page = PATTERN_INVALID_PAGE;
        return;
    }

    /* Random Noise */
    tracker->current_pattern = MEM_PATTERN_RANDOM;
    tracker->recommended_action = ACTION_DEFAULT;
    tracker->prefetch_candidate_page = PATTERN_INVALID_PAGE;
}

int pattern_tracker_record(pattern_tracker_t* tracker,
                           uint64_t virt_addr,
                           bool is_write,
                           uint64_t timestamp) {
    if (!tracker) {
        return -EINVAL;
    }

    uint64_t page_num = virt_addr >> 12;
    uint64_t flags = spinlock_irqsave(&tracker->lock);

    bool phase_transition = false;
    tracker->total_references++;

    /* 1. Update Statistical Inter-Fault Interval (Welford) */
    if (tracker->last_fault_timestamp != 0 && timestamp > tracker->last_fault_timestamp) {
        int64_t delta_t = (int64_t)(timestamp - tracker->last_fault_timestamp);
        tracker->interval_stats.count++;
        int64_t count = (int64_t)tracker->interval_stats.count;

        int64_t delta_scaled = (delta_t * PATTERN_FIXED_SCALE) - tracker->interval_stats.mean_scaled;
        tracker->interval_stats.mean_scaled += delta_scaled / count;

        int64_t delta2_scaled = (delta_t * PATTERN_FIXED_SCALE) - tracker->interval_stats.mean_scaled;
        tracker->interval_stats.m2_scaled += (delta_scaled * delta2_scaled) / (PATTERN_FIXED_SCALE * PATTERN_FIXED_SCALE);

        /* Phase transition detection: sudden fault rate spike (inter-fault time << historical mean) */
        if (count >= 8 && tracker->interval_stats.mean_scaled > 0) {
            if ((delta_t * PATTERN_FIXED_SCALE) < (tracker->interval_stats.mean_scaled / 4)) {
                tracker->phase_transitions_detected++;
                phase_transition = true;
            }
        }
    }
    tracker->last_fault_timestamp = timestamp;

    /* 2. Insert into circular sliding window */
    if (tracker->window_count < PATTERN_WINDOW_SIZE) {
        size_t slot = tracker->window_count++;
        tracker->window[slot].virt_page = page_num;
        tracker->window[slot].timestamp = timestamp;
        tracker->window[slot].is_write = is_write;
    } else {
        tracker->window[tracker->window_head].virt_page = page_num;
        tracker->window[tracker->window_head].timestamp = timestamp;
        tracker->window[tracker->window_head].is_write = is_write;
        tracker->window_head = (tracker->window_head + 1) % PATTERN_WINDOW_SIZE;
    }

    /* 3. Run online pattern analysis */
    evaluate_patterns_unlocked(tracker);

    if (phase_transition) {
        tracker->recommended_action = ACTION_EXPAND_WORKING_SET;
    }

    spinlock_irqrestore(&tracker->lock, flags);
    return EOK;
}

mem_pattern_type_t pattern_tracker_get_pattern(pattern_tracker_t* tracker) {
    if (!tracker) {
        return MEM_PATTERN_UNKNOWN;
    }
    uint64_t flags = spinlock_irqsave(&tracker->lock);
    mem_pattern_type_t pat = tracker->current_pattern;
    spinlock_irqrestore(&tracker->lock, flags);
    return pat;
}

mem_pattern_action_t pattern_tracker_get_action(pattern_tracker_t* tracker,
                                                uint64_t* out_prefetch_page) {
    if (!tracker) {
        if (out_prefetch_page) {
            *out_prefetch_page = PATTERN_INVALID_PAGE;
        }
        return ACTION_DEFAULT;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    mem_pattern_action_t act = tracker->recommended_action;
    if (out_prefetch_page) {
        *out_prefetch_page = tracker->prefetch_candidate_page;
    }
    spinlock_irqrestore(&tracker->lock, flags);
    return act;
}

void pattern_tracker_get_stats(pattern_tracker_t* tracker,
                               uint64_t* out_total_refs,
                               uint64_t* out_transitions,
                               int64_t* out_mean_interval,
                               int64_t* out_variance) {
    if (!tracker) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&tracker->lock);
    if (out_total_refs) {
        *out_total_refs = tracker->total_references;
    }
    if (out_transitions) {
        *out_transitions = tracker->phase_transitions_detected;
    }
    if (out_mean_interval) {
        *out_mean_interval = tracker->interval_stats.mean_scaled / PATTERN_FIXED_SCALE;
    }
    if (out_variance) {
        if (tracker->interval_stats.count > 1) {
            *out_variance = tracker->interval_stats.m2_scaled / ((int64_t)tracker->interval_stats.count - 1);
        } else {
            *out_variance = 0;
        }
    }
    spinlock_irqrestore(&tracker->lock, flags);
}

const char* pattern_type_to_string(mem_pattern_type_t type) {
    switch (type) {
        case MEM_PATTERN_LOCALIZED:  return "LOCALIZED";
        case MEM_PATTERN_SEQUENTIAL: return "SEQUENTIAL";
        case MEM_PATTERN_STRIDED:    return "STRIDED";
        case MEM_PATTERN_CYCLIC:     return "CYCLIC";
        case MEM_PATTERN_RANDOM:     return "RANDOM";
        case MEM_PATTERN_UNKNOWN:
        default:                     return "UNKNOWN";
    }
}

const char* pattern_action_to_string(mem_pattern_action_t action) {
    switch (action) {
        case ACTION_BYPASS_LRU:        return "BYPASS_LRU";
        case ACTION_PREFETCH_STRIDE:   return "PREFETCH_STRIDE";
        case ACTION_MRU_DEFENSE:       return "MRU_DEFENSE";
        case ACTION_RETAIN_LIR:        return "RETAIN_LIR";
        case ACTION_EXPAND_WORKING_SET:return "EXPAND_WORKING_SET";
        case ACTION_DEFAULT:
        default:                       return "DEFAULT";
    }
}

int pattern_subsystem_init(void) {
    pattern_tracker_init(&g_system_pattern_tracker);
    g_pattern_subsystem_initialized = true;
    return EOK;
}

pattern_tracker_t* pattern_get_system_tracker(void) {
    if (!g_pattern_subsystem_initialized) {
        pattern_subsystem_init();
    }
    return &g_system_pattern_tracker;
}
