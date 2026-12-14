#include "zefite/mm/fault.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pattern.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

static page_fault_handler_t active_handler = NULL;
static page_fault_clock_fn active_clock_fn = NULL;
static spinlock_t fault_lock = SPINLOCK_INIT;
static struct page_fault_stats global_stats;
static bool prms_tracking_enabled = false;

static void fault_record_base_stats(struct page_fault_stats *stats, uint64_t err_code) {
    stats->total_faults++;
    stats->fault_event_samples++;
    if (err_code & PF_ERR_WRITE) {
        stats->write_faults++;
    } else {
        stats->read_faults++;
    }

    if (err_code & PF_ERR_USER) {
        stats->user_faults++;
    } else {
        stats->kernel_faults++;
    }
}

static void fault_record_prms_action(struct page_fault_stats *stats, mem_pattern_action_t action) {
    stats->prms_evaluations++;
    switch (action) {
        case ACTION_BYPASS_LRU:
            stats->prms_bypassed_lru++;
            break;
        case ACTION_MRU_DEFENSE:
            stats->prms_mru_defended++;
            break;
        case ACTION_PREFETCH_STRIDE:
            stats->prms_prefetch_hints++;
            break;
        case ACTION_EXPAND_WORKING_SET:
            stats->prms_working_set_expansions++;
            break;
        case ACTION_RETAIN_LIR:
            stats->prms_lir_retained++;
            break;
        default:
            break;
    }
}

void page_fault_telemetry_init(fault_telemetry_t *telemetry) {
    if (!telemetry) {
        return;
    }
    kmemset(&telemetry->stats, 0, sizeof(telemetry->stats));
    pattern_tracker_init(&telemetry->pattern_tracker);
    telemetry->last_sample_timestamp_ms = 0;
    spinlock_init(&telemetry->lock);
}

void page_fault_telemetry_reset(fault_telemetry_t *telemetry) {
    if (!telemetry) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&telemetry->lock);
    kmemset(&telemetry->stats, 0, sizeof(telemetry->stats));
    pattern_tracker_reset(&telemetry->pattern_tracker);
    telemetry->last_sample_timestamp_ms = 0;
    spinlock_irqrestore(&telemetry->lock, flags);
}

void page_fault_set_clock_hook(page_fault_clock_fn clock_fn) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    active_clock_fn = clock_fn;
    spinlock_irqrestore(&fault_lock, flags);
}

void page_fault_enable_prms(bool enable) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    prms_tracking_enabled = enable;
    spinlock_irqrestore(&fault_lock, flags);
}

bool page_fault_is_prms_enabled(void) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    bool en = prms_tracking_enabled;
    spinlock_irqrestore(&fault_lock, flags);
    return en;
}

int page_fault_register_handler(page_fault_handler_t handler) {
    if (!handler) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&fault_lock);
    active_handler = handler;
    spinlock_irqrestore(&fault_lock, flags);
    return 0;
}

void page_fault_unregister_handler(void) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    active_handler = NULL;
    spinlock_irqrestore(&fault_lock, flags);
}

page_fault_handler_t page_fault_get_handler(void) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    page_fault_handler_t h = active_handler;
    spinlock_irqrestore(&fault_lock, flags);
    return h;
}

int page_fault_dispatch_for(struct aspace *aspace, uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    fault_record_base_stats(&global_stats, err_code);
    bool prms_enabled = prms_tracking_enabled;
    page_fault_clock_fn clock_fn = active_clock_fn;
    page_fault_handler_t h = active_handler;
    spinlock_irqrestore(&fault_lock, flags);

    uint64_t sample_ts_ms = (clock_fn != NULL) ? clock_fn() : 0ULL;
    bool is_write = (err_code & PF_ERR_WRITE) != 0;
    fault_telemetry_t *telemetry = aspace ? &aspace->fault_telemetry : NULL;
    mem_pattern_action_t recorded_action = ACTION_DEFAULT;
    bool did_prms_eval = false;

    if (telemetry != NULL) {
        uint64_t tflags = spinlock_irqsave(&telemetry->lock);
        fault_record_base_stats(&telemetry->stats, err_code);
        telemetry->last_sample_timestamp_ms = sample_ts_ms;
        if (prms_enabled) {
            pattern_tracker_record(&telemetry->pattern_tracker, fault_addr, is_write, sample_ts_ms);
            uint64_t prefetch_page = 0;
            recorded_action = pattern_tracker_get_action(&telemetry->pattern_tracker, &prefetch_page);
            fault_record_prms_action(&telemetry->stats, recorded_action);
            did_prms_eval = true;
        }
        spinlock_irqrestore(&telemetry->lock, tflags);
    } else if (prms_enabled) {
        pattern_tracker_t *tracker = pattern_get_system_tracker();
        if (tracker) {
            pattern_tracker_record(tracker, fault_addr, is_write, sample_ts_ms);
            uint64_t prefetch_page = 0;
            recorded_action = pattern_tracker_get_action(tracker, &prefetch_page);
            did_prms_eval = true;
        }
    }

    if (did_prms_eval) {
        flags = spinlock_irqsave(&fault_lock);
        fault_record_prms_action(&global_stats, recorded_action);
        spinlock_irqrestore(&fault_lock, flags);
    }

    if (!h) {
        if (telemetry != NULL) {
            uint64_t tflags = spinlock_irqsave(&telemetry->lock);
            telemetry->stats.unhandled_faults++;
            spinlock_irqrestore(&telemetry->lock, tflags);
        }
        flags = spinlock_irqsave(&fault_lock);
        global_stats.unhandled_faults++;
        spinlock_irqrestore(&fault_lock, flags);
        return PAGE_FAULT_UNHANDLED;
    }

    int rc = h(fault_addr, err_code, frame);

    if (telemetry != NULL) {
        uint64_t tflags = spinlock_irqsave(&telemetry->lock);
        if (rc == PAGE_FAULT_HANDLED) {
            telemetry->stats.handled_faults++;
        } else {
            telemetry->stats.unhandled_faults++;
        }
        spinlock_irqrestore(&telemetry->lock, tflags);
    }

    flags = spinlock_irqsave(&fault_lock);
    if (rc == PAGE_FAULT_HANDLED) {
        global_stats.handled_faults++;
    } else {
        global_stats.unhandled_faults++;
    }
    spinlock_irqrestore(&fault_lock, flags);

    return rc;
}

int page_fault_dispatch(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    return page_fault_dispatch_for(aspace_get_current(), fault_addr, err_code, frame);
}

void page_fault_get_stats(struct page_fault_stats *out_stats) {
    if (!out_stats) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&fault_lock);
    *out_stats = global_stats;
    spinlock_irqrestore(&fault_lock, flags);
}

void page_fault_reset_stats(void) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    kmemset(&global_stats, 0, sizeof(global_stats));
    spinlock_irqrestore(&fault_lock, flags);

    struct aspace *curr = aspace_get_current();
    if (curr != NULL) {
        page_fault_telemetry_reset(&curr->fault_telemetry);
    }
    pattern_tracker_reset(pattern_get_system_tracker());
}

void page_fault_get_aspace_stats(const struct aspace *aspace, struct page_fault_stats *out_stats) {
    if (!out_stats) {
        return;
    }
    if (!aspace) {
        kmemset(out_stats, 0, sizeof(*out_stats));
        return;
    }
    fault_telemetry_t *telemetry = (fault_telemetry_t *)(uintptr_t)&aspace->fault_telemetry;
    uint64_t flags = spinlock_irqsave(&telemetry->lock);
    *out_stats = telemetry->stats;
    spinlock_irqrestore(&telemetry->lock, flags);
}

void page_fault_reset_aspace_stats(struct aspace *aspace) {
    if (!aspace) {
        return;
    }
    page_fault_telemetry_reset(&aspace->fault_telemetry);
}

pattern_tracker_t *page_fault_get_aspace_tracker(struct aspace *aspace) {
    if (!aspace) {
        return NULL;
    }
    return &aspace->fault_telemetry.pattern_tracker;
}

