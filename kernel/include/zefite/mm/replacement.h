#ifndef ZEFITE_MM_REPLACEMENT_H
#define ZEFITE_MM_REPLACEMENT_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/mm/pattern.h"

#define REPLACEMENT_MAX_CAPACITY 256
#define REPLACEMENT_INVALID_ADDR (~0ULL)

/* Page Descriptor in Replacement Pools */
typedef struct page_frame_desc {
    uint64_t virt_addr;
    uint64_t phys_frame;
    uint32_t flags;
    uint8_t accessed;
    uint8_t dirty;
} page_frame_desc_t;

/* Telemetry Metrics for Replacement Evaluation */
typedef struct page_replacement_stats {
    uint64_t total_references;
    uint64_t hits;
    uint64_t faults;
    uint64_t evictions;
} page_replacement_stats_t;

/* FIFO Replacement State */
typedef struct fifo_state {
    page_frame_desc_t entries[REPLACEMENT_MAX_CAPACITY];
    size_t capacity;
    size_t count;
    size_t head;
    size_t tail;
    page_replacement_stats_t stats;
    spinlock_t lock;
} fifo_state_t;

/* LRU Replacement State */
typedef struct lru_state {
    page_frame_desc_t entries[REPLACEMENT_MAX_CAPACITY];
    size_t capacity;
    size_t count;
    page_replacement_stats_t stats;
    spinlock_t lock;
} lru_state_t;

/* CLOCK (Second-Chance) Replacement State */
typedef struct clock_state {
    page_frame_desc_t entries[REPLACEMENT_MAX_CAPACITY];
    size_t capacity;
    size_t count;
    size_t hand;
    page_replacement_stats_t stats;
    spinlock_t lock;
} clock_state_t;

/* Adaptive Pattern-Aware Replacement State */
typedef struct adaptive_state {
    page_frame_desc_t entries[REPLACEMENT_MAX_CAPACITY];
    size_t capacity;
    size_t count;
    pattern_tracker_t tracker;
    page_replacement_stats_t stats;
    uint64_t simulated_time;
    uint64_t mru_defended_evictions;
    uint64_t scan_bypassed_evictions;
    uint64_t lir_protected_evictions;
    spinlock_t lock;
} adaptive_state_t;

/* Unified Policy Operations Interface */
typedef struct page_replacement_ops {
    const char *name;
    int (*reference)(void *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
    void (*get_stats)(const void *state, page_replacement_stats_t *out_stats);
    void (*reset)(void *state);
} page_replacement_ops_t;

/* FIFO Policy API */
int fifo_policy_init(fifo_state_t *state, size_t capacity);
int fifo_policy_reference(fifo_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
void fifo_policy_get_stats(const fifo_state_t *state, page_replacement_stats_t *out_stats);
void fifo_policy_reset(fifo_state_t *state);

/* True LRU Policy API */
int lru_policy_init(lru_state_t *state, size_t capacity);
int lru_policy_reference(lru_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
void lru_policy_get_stats(const lru_state_t *state, page_replacement_stats_t *out_stats);
void lru_policy_reset(lru_state_t *state);

/* CLOCK (Second-Chance) Policy API */
int clock_policy_init(clock_state_t *state, size_t capacity);
int clock_policy_reference(clock_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
void clock_policy_get_stats(const clock_state_t *state, page_replacement_stats_t *out_stats);
void clock_policy_reset(clock_state_t *state);

/* Adaptive Pattern-Aware Policy API */
int adaptive_policy_init(adaptive_state_t *state, size_t capacity);
int adaptive_policy_reference(adaptive_state_t *state, uint64_t virt_addr, bool is_write, uint64_t *out_evicted);
void adaptive_policy_get_stats(const adaptive_state_t *state, page_replacement_stats_t *out_stats);
void adaptive_policy_reset(adaptive_state_t *state);

/* Belady's Optimal (OPT) Offline Evaluator */
int opt_evaluate_trace(const uint64_t *trace, size_t trace_len, size_t capacity, page_replacement_stats_t *out_stats);

#endif /* ZEFITE_MM_REPLACEMENT_H */
