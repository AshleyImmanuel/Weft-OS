#ifndef ZEFITE_MM_PATTERN_H
#define ZEFITE_MM_PATTERN_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

#define PATTERN_WINDOW_SIZE       16    /* Sliding reference window depth */
#define PATTERN_MIN_CONFIDENCE     3    /* Minimum consecutive samples to establish pattern */
#define PATTERN_MAX_PERIOD         8    /* Maximum period for cyclical loop detection */
#define PATTERN_FIXED_SCALE     1024    /* Fixed-point arithmetic scale factor */
#define PATTERN_INVALID_PAGE    (~0ULL)

/* Memory Access Pattern Classification */
typedef enum mem_pattern_type {
    MEM_PATTERN_UNKNOWN = 0,    /* Insufficient data (< PATTERN_MIN_CONFIDENCE) */
    MEM_PATTERN_LOCALIZED,      /* High temporal and spatial locality within compact working set */
    MEM_PATTERN_SEQUENTIAL,     /* Monotonic unit-stride streaming (+1 or -1 page) */
    MEM_PATTERN_STRIDED,        /* Non-unit linear stride (|S| > 1) */
    MEM_PATTERN_CYCLIC,         /* Periodic loop of length K (high thrashing risk under LRU) */
    MEM_PATTERN_RANDOM          /* High entropy, non-correlated accesses */
} mem_pattern_type_t;

/* Adaptive Memory Management Action Recommendations */
typedef enum mem_pattern_action {
    ACTION_DEFAULT = 0,         /* Standard LRU / Clock promotion */
    ACTION_BYPASS_LRU,          /* Scan detected: mark transient (HIR), prevent LRU pollution */
    ACTION_PREFETCH_STRIDE,     /* Constant stride: speculatively prefetch next page */
    ACTION_MRU_DEFENSE,         /* Loop > cache capacity: switch to MRU eviction to break thrash */
    ACTION_RETAIN_LIR,          /* High reuse: pin in core Low Inter-reference Recency working set */
    ACTION_EXPAND_WORKING_SET   /* Phase transition detected: dynamic working set window expansion */
} mem_pattern_action_t;

/* Integer Fixed-Point Welford Variance Estimator */
typedef struct fixed_welford {
    uint64_t count;
    int64_t  mean_scaled;       /* Running mean * PATTERN_FIXED_SCALE */
    int64_t  m2_scaled;         /* Sum of squared deviations * PATTERN_FIXED_SCALE */
} fixed_welford_t;

/* Page Reference Event Record */
typedef struct pattern_record {
    uint64_t virt_page;         /* Page number (virt_addr >> 12) */
    uint64_t timestamp;         /* Monotonic tick / cycle count */
    bool     is_write;
} pattern_record_t;

/* Pattern Recognition Engine State */
typedef struct pattern_tracker {
    pattern_record_t      window[PATTERN_WINDOW_SIZE];
    size_t                window_count;
    size_t                window_head;   /* Index of oldest entry in circular buffer */
    int64_t               detected_stride;
    uint32_t              stride_confidence;
    uint32_t              detected_period;
    uint32_t              period_confidence;
    mem_pattern_type_t    current_pattern;
    mem_pattern_action_t  recommended_action;
    uint64_t              prefetch_candidate_page;
    fixed_welford_t       interval_stats;
    uint64_t              last_fault_timestamp;
    uint64_t              total_references;
    uint64_t              phase_transitions_detected;
    spinlock_t            lock;
} pattern_tracker_t;

/* Pattern Recognition APIs */
void pattern_tracker_init(pattern_tracker_t* tracker);
void pattern_tracker_reset(pattern_tracker_t* tracker);

int pattern_tracker_record(pattern_tracker_t* tracker,
                           uint64_t virt_addr,
                           bool is_write,
                           uint64_t timestamp);

mem_pattern_type_t pattern_tracker_get_pattern(pattern_tracker_t* tracker);
mem_pattern_action_t pattern_tracker_get_action(pattern_tracker_t* tracker,
                                                uint64_t* out_prefetch_page);

void pattern_tracker_get_stats(pattern_tracker_t* tracker,
                               uint64_t* out_total_refs,
                               uint64_t* out_transitions,
                               int64_t* out_mean_interval,
                               int64_t* out_variance);

/* String Representation Utilities */
const char* pattern_type_to_string(mem_pattern_type_t type);
const char* pattern_action_to_string(mem_pattern_action_t action);

/* System-Wide Global Pattern Tracker */
int pattern_subsystem_init(void);
pattern_tracker_t* pattern_get_system_tracker(void);

#endif /* ZEFITE_MM_PATTERN_H */
