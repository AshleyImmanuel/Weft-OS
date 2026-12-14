#ifndef ZEFITE_MM_FAULT_H
#define ZEFITE_MM_FAULT_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/arch/x86_64/idt.h"
#include "zefite/mm/pattern.h"

struct aspace;

/* x86-64 Hardware Page Fault Error Code Bits */
#define PF_ERR_PRESENT      (1ULL << 0) /* 0 = Non-present page, 1 = Protection violation */
#define PF_ERR_WRITE        (1ULL << 1) /* 0 = Read access, 1 = Write access */
#define PF_ERR_USER         (1ULL << 2) /* 0 = CPL 0 (Kernel), 1 = CPL 3 (User) */
#define PF_ERR_RESERVED     (1ULL << 3) /* 1 = Reserved bit violation in paging structure */
#define PF_ERR_INSTRUCTION  (1ULL << 4) /* 1 = Instruction fetch (NX violation) */

/* Page Fault Handler Return Status Codes */
#define PAGE_FAULT_HANDLED     0
#define PAGE_FAULT_UNHANDLED  -1

/* Page Fault Telemetry Metrics for Research and Observability */
struct page_fault_stats {
    uint64_t total_faults;
    uint64_t handled_faults;
    uint64_t unhandled_faults;
    uint64_t read_faults;
    uint64_t write_faults;
    uint64_t user_faults;
    uint64_t kernel_faults;
    /* Sample population marker: page-fault events only, not full memory-reference traces */
    uint64_t fault_event_samples;
    /* PRMS Pattern-Directed Telemetry */
    uint64_t prms_evaluations;
    uint64_t prms_bypassed_lru;
    uint64_t prms_mru_defended;
    uint64_t prms_prefetch_hints;
    uint64_t prms_working_set_expansions;
    uint64_t prms_lir_retained;
};

/* Per-Address-Space Isolated Fault Telemetry and Pattern State */
typedef struct fault_telemetry {
    struct page_fault_stats stats;
    pattern_tracker_t pattern_tracker;
    uint64_t last_sample_timestamp_ms;
    spinlock_t lock;
} fault_telemetry_t;

/* Page Fault Handler & Clock Hook Types */
typedef int (*page_fault_handler_t)(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame);
typedef uint64_t (*page_fault_clock_fn)(void);

/* Core Dispatcher API */
int page_fault_register_handler(page_fault_handler_t handler);
void page_fault_unregister_handler(void);
page_fault_handler_t page_fault_get_handler(void);

void page_fault_telemetry_init(fault_telemetry_t *telemetry);
void page_fault_telemetry_reset(fault_telemetry_t *telemetry);
void page_fault_set_clock_hook(page_fault_clock_fn clock_fn);

int page_fault_dispatch(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame);
int page_fault_dispatch_for(struct aspace *aspace, uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame);
void page_fault_get_stats(struct page_fault_stats *out_stats);
void page_fault_reset_stats(void);
void page_fault_get_aspace_stats(const struct aspace *aspace, struct page_fault_stats *out_stats);
void page_fault_reset_aspace_stats(struct aspace *aspace);
pattern_tracker_t *page_fault_get_aspace_tracker(struct aspace *aspace);

void page_fault_enable_prms(bool enable);
bool page_fault_is_prms_enabled(void);

#endif /* ZEFITE_MM_FAULT_H */
