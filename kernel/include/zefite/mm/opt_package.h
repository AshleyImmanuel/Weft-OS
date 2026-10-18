#ifndef ZEFITE_MM_OPT_PACKAGE_H
#define ZEFITE_MM_OPT_PACKAGE_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/pattern.h"

#define OPT_MAX_CAPACITY 256
#define OPT_MAX_HORIZON 64
#define OPT_INVALID_ADDR (~0ULL)

/* Online OPT Operating Mode */
typedef enum opt_mode {
    OPT_MODE_TRACE_GUIDED = 0,    /* Driven by registered ahead-of-time trace manifest */
    OPT_MODE_PREDICTIVE_HORIZON   /* Driven by rolling PRMS speculative future horizon */
} opt_mode_t;

/* Online Belady OPT Package State */
typedef struct opt_state {
    page_frame_desc_t entries[OPT_MAX_CAPACITY];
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

    /* Telemetry statistics */
    page_replacement_stats_t stats;
    uint64_t optimal_evictions;
    uint64_t infinite_distance_evictions;

    spinlock_t lock;
} opt_state_t;

/* Public Package API */
int opt_package_init(opt_state_t *state, size_t capacity);
int opt_package_register_trace(opt_state_t *state, const uint64_t *trace, size_t len);
int opt_package_enable_predictive_horizon(opt_state_t *state, size_t horizon_depth);

int opt_package_reference(opt_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
void opt_package_get_stats(const opt_state_t *state, page_replacement_stats_t *out_stats);
void opt_package_reset(opt_state_t *state);

#endif /* ZEFITE_MM_OPT_PACKAGE_H */
