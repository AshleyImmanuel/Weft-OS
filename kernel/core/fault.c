#include "zefite/mm/fault.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

static page_fault_handler_t active_handler = NULL;
static spinlock_t fault_lock = SPINLOCK_INIT;
static struct page_fault_stats global_stats;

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
    spinlock_irqrestore(&fault_lock, flags);
}
