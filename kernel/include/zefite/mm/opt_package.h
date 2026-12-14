#ifndef ZEFITE_MM_OPT_PACKAGE_H
#define ZEFITE_MM_OPT_PACKAGE_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/pattern.h"

#define OPT_MAX_CAPACITY 256
#define OPT_MAX_HORIZON 64
#define OPT_RIP_TABLE_SIZE 64
#define OPT_INVALID_ADDR (~0ULL)

/* Online OPT Operating Mode */
typedef enum opt_mode {
    OPT_MODE_TRACE_GUIDED = 0,    /* Driven by registered ahead-of-time trace manifest */
    OPT_MODE_PREDICTIVE_HORIZON,  /* Driven by rolling PRMS speculative future horizon */
    OPT_MODE_AFFINE_SOLVER,       /* Driven by exact O(1) algebraic Diophantine loop solving */
    OPT_MODE_RIP_LEARNER,         /* Driven by faulting RIP PC-confidence signature learning */
    OPT_MODE_HYBRID               /* Unified: Affine for registered domains, RIP learner for generic */
} opt_mode_t;

/* Affine loop domain specification for O(1) mathematical OPT */
typedef struct opt_affine_domain {
    uint64_t base_page;
    int64_t stride_pages;
    uint64_t total_iters;
    uint64_t current_iter;
    uint32_t period; /* 0 for single-pass, >0 for cyclic/nested loops */
    bool active;
} opt_affine_domain_t;

/* RIP signature entry for Hawkeye-style PC learning */
typedef struct opt_rip_entry {
    uint64_t rip_tag;
    uint8_t counter; /* 3-bit saturating counter: 0..7 (0..3 = streaming/dead, 4..7 = reuse) */
    uint8_t valid;
} opt_rip_entry_t;

/* Entry in the resident pool */
typedef struct opt_entry {
    uint64_t virt_addr;
    uint64_t faulting_rip;
    uint8_t accessed;
    uint8_t dirty;
    uint8_t pinned;
} opt_entry_t;

/* Online Belady OPT Package State */
typedef struct opt_state {
    opt_entry_t entries[OPT_MAX_CAPACITY];
    size_t capacity;
    size_t count;
    opt_mode_t mode;

    /* Trace-guided state */
    const uint64_t *trace;
    size_t trace_len;
    size_t current_step;

    /* Rolling predictive lookahead state */
    pattern_tracker_t tracker;
    uint64_t simulated_time;
    size_t horizon_depth;

    /* Algebraic Affine Loop Solver state */
    opt_affine_domain_t affine_domain;

    /* RIP-Signature Learner state */
    opt_rip_entry_t rip_table[OPT_RIP_TABLE_SIZE];

    /* Telemetry statistics */
    page_replacement_stats_t stats;
    uint64_t optimal_evictions;
    uint64_t infinite_distance_evictions;
    uint64_t affine_optimal_evictions;
    uint64_t rip_guided_evictions;

    page_backing_ops_t backing;
    spinlock_t lock;
} opt_state_t;

/* Public Package API */
int opt_package_init(opt_state_t *state, size_t capacity);
int opt_package_register_trace(opt_state_t *state, const uint64_t *trace, size_t len);
int opt_package_enable_predictive_horizon(opt_state_t *state, size_t horizon_depth);
int opt_package_register_affine_domain(opt_state_t *state, uint64_t base_addr, int64_t stride_bytes, uint64_t total_iters, uint32_t period);
int opt_package_enable_rip_learner(opt_state_t *state);
int opt_package_enable_hybrid(opt_state_t *state, uint64_t base_addr, int64_t stride_bytes, uint64_t total_iters, uint32_t period);

int opt_package_reference(opt_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
int opt_package_reference_rip(opt_state_t *state, uint64_t virt_addr, uint64_t rip, bool is_write, uint64_t *out_evicted);

void opt_package_get_stats(const opt_state_t *state, page_replacement_stats_t *out_stats);
void opt_package_reset(opt_state_t *state);
int opt_package_set_backing(opt_state_t *state, const page_backing_ops_t *backing);
int opt_package_set_pinned(opt_state_t *state, uint64_t virt_addr, bool pinned);
bool opt_package_is_pinned(const opt_state_t *state, uint64_t virt_addr);
bool opt_package_contains(const opt_state_t *state, uint64_t virt_addr);
int opt_package_preview_eviction(const opt_state_t *state, uint64_t virt_addr, bool is_write,
                                 bool *out_would_evict, uint64_t *out_victim_addr);
int opt_package_record_reload_rip(opt_state_t *state, uint64_t virt_addr, uint64_t rip, bool is_write);

#endif /* ZEFITE_MM_OPT_PACKAGE_H */
