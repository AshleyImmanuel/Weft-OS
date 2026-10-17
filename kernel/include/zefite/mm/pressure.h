#ifndef ZEFITE_MM_PRESSURE_H
#define ZEFITE_MM_PRESSURE_H

#include "zefite/types.h"
#include "zefite/sync.h"

/* Fixed-size circular buffer capacity for historical telemetry */
#define PRESSURE_HISTORY_CAPACITY 64

/* Pressure Assessment Severity Levels */
typedef enum {
    PRESSURE_LEVEL_NORMAL   = 0, /* Healthy free memory, low consumption velocity */
    PRESSURE_LEVEL_MODERATE = 1, /* Approaching advisory watermark or sustained allocation */
    PRESSURE_LEVEL_HIGH     = 2, /* Serious exhaustion risk or rapid depletion rate */
    PRESSURE_LEVEL_CRITICAL = 3  /* Imminent exhaustion (< 1s to OOM) or acute frame shortage */
} pressure_level_t;

/* Workload Execution Phase Classification */
typedef enum {
    WORKLOAD_PHASE_STEADY    = 0, /* Predictable consumption, low page fault churn */
    WORKLOAD_PHASE_BURST     = 1, /* Rapid allocation spike over short observation window */
    WORKLOAD_PHASE_THRASHING = 2, /* Elevated page fault rate with high memory churn */
    WORKLOAD_PHASE_IDLE      = 3  /* Minimal allocation activity, low fault rate, idle threads */
} workload_phase_t;

/* Individual Point-in-Time Telemetry Snapshot */
typedef struct {
    uint64_t timestamp_ms;
    size_t   free_frames;
    size_t   total_frames;
    uint64_t page_faults;
    uint32_t ready_threads;
} pressure_sample_t;

/* Comprehensive Pressure and Workload Assessment Result */
typedef struct {
    pressure_level_t level;
    workload_phase_t phase;
    int64_t          alloc_velocity_fps;      /* Frames consumed/sec (>0 = consuming, <0 = freeing) */
    uint32_t         fault_rate_hz;           /* Page faults per second */
    uint64_t         projected_exhaustion_ms; /* Estimated ms to 0 free frames (UINT64_MAX if <= 0) */
    uint8_t          confidence_pct;          /* Assessment confidence percentage (0-100) */
    size_t           sample_count;            /* Number of valid history samples considered */
    size_t           free_frames_latest;      /* Current snapshot of free frames */
    size_t           total_frames_latest;     /* Total physical frames registered */
    uint8_t          free_frames_pct;         /* Percentage of physical memory free */
} pressure_assessment_t;

/* Ring Buffer State and Configuration */
typedef struct {
    pressure_sample_t samples[PRESSURE_HISTORY_CAPACITY];
    size_t            head;                   /* Next insertion slot in circular array */
    size_t            count;                  /* Number of valid active samples (capped at CAPACITY) */
    uint64_t          total_recorded;         /* Monotonic count of samples recorded */
    spinlock_t        lock;

    /* Configurable Watermarks (% of total RAM) */
    uint8_t           watermark_moderate_pct; /* Default: 25 */
    uint8_t           watermark_high_pct;     /* Default: 10 */
    uint8_t           watermark_critical_pct; /* Default: 5 */

    /* Configurable Velocity & Churn Thresholds */
    int64_t           burst_threshold_fps;    /* Default: 500 frames/sec */
    uint32_t          thrashing_threshold_hz; /* Default: 500 faults/sec */
} pressure_tracker_t;

/* Management and Telemetry Recording APIs */
void pressure_tracker_init(pressure_tracker_t *tracker);
void pressure_tracker_reset(pressure_tracker_t *tracker);

void pressure_tracker_set_watermarks(pressure_tracker_t *tracker,
                                     uint8_t moderate_pct,
                                     uint8_t high_pct,
                                     uint8_t critical_pct);

void pressure_tracker_set_thresholds(pressure_tracker_t *tracker,
                                     int64_t burst_fps,
                                     uint32_t thrashing_hz);

int pressure_tracker_record(pressure_tracker_t *tracker,
                            uint64_t timestamp_ms,
                            size_t free_frames,
                            size_t total_frames,
                            uint64_t page_faults,
                            uint32_t ready_threads);

int pressure_tracker_record_auto(pressure_tracker_t *tracker,
                                 uint64_t timestamp_ms,
                                 uint32_t ready_threads);

/* Evaluator API */
pressure_assessment_t pressure_tracker_assess(pressure_tracker_t *tracker);

/* Helper Accessors */
size_t pressure_tracker_get_count(pressure_tracker_t *tracker);
int pressure_tracker_get_sample(pressure_tracker_t *tracker, size_t index_from_oldest, pressure_sample_t *out_sample);

#endif /* ZEFITE_MM_PRESSURE_H */
