#include "zefite/mm/fault.h"
#include "zefite/mm/pattern.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

static page_fault_handler_t active_handler = NULL;
static spinlock_t fault_lock = SPINLOCK_INIT;
static struct page_fault_stats global_stats;
static bool prms_tracking_enabled = false;
static uint64_t fault_telemetry_ticks = 0;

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

int page_fault_dispatch(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    uint64_t flags = spinlock_irqsave(&fault_lock);
    global_stats.total_faults++;
    if (err_code & PF_ERR_WRITE) {
        global_stats.write_faults++;
    } else {
        global_stats.read_faults++;
    }

    if (err_code & PF_ERR_USER) {
        global_stats.user_faults++;
    } else {
        global_stats.kernel_faults++;
    }

    if (prms_tracking_enabled) {
        fault_telemetry_ticks += 10;
        pattern_tracker_t *tracker = pattern_get_system_tracker();
        if (tracker) {
            pattern_tracker_record(tracker, fault_addr, (err_code & PF_ERR_WRITE) != 0, fault_telemetry_ticks);
            uint64_t prefetch_page = 0;
            mem_pattern_action_t action = pattern_tracker_get_action(tracker, &prefetch_page);
            global_stats.prms_evaluations++;
            switch (action) {
                case ACTION_BYPASS_LRU:
                    global_stats.prms_bypassed_lru++;
                    break;
                case ACTION_MRU_DEFENSE:
                    global_stats.prms_mru_defended++;
                    break;
                case ACTION_PREFETCH_STRIDE:
                    global_stats.prms_prefetch_hints++;
                    break;
                case ACTION_EXPAND_WORKING_SET:
                    global_stats.prms_working_set_expansions++;
                    break;
                case ACTION_RETAIN_LIR:
                    global_stats.prms_lir_retained++;
                    break;
                default:
                    break;
            }
        }
    }

    page_fault_handler_t h = active_handler;
    spinlock_irqrestore(&fault_lock, flags);

    if (!h) {
        flags = spinlock_irqsave(&fault_lock);
        global_stats.unhandled_faults++;
        spinlock_irqrestore(&fault_lock, flags);
        return PAGE_FAULT_UNHANDLED;
    }

    int rc = h(fault_addr, err_code, frame);

    flags = spinlock_irqsave(&fault_lock);
    if (rc == PAGE_FAULT_HANDLED) {
        global_stats.handled_faults++;
    } else {
        global_stats.unhandled_faults++;
    }
    spinlock_irqrestore(&fault_lock, flags);

    return rc;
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
    fault_telemetry_ticks = 0;
    spinlock_irqrestore(&fault_lock, flags);
}

