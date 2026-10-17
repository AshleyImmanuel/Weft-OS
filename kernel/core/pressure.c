#include "zefite/mm/pressure.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/fault.h"
#include "zefite/kstring.h"

/* Default Configuration Constants */
#define DEFAULT_WATERMARK_MODERATE_PCT  25
#define DEFAULT_WATERMARK_HIGH_PCT      10
#define DEFAULT_WATERMARK_CRITICAL_PCT   5
#define DEFAULT_BURST_THRESHOLD_FPS    500
#define DEFAULT_THRASHING_THRESHOLD_HZ 500

void pressure_tracker_init(pressure_tracker_t *tracker) {
    if (!tracker) {
        return;
    }

    kmemset(tracker, 0, sizeof(pressure_tracker_t));
    spinlock_init(&tracker->lock);

    tracker->watermark_moderate_pct = DEFAULT_WATERMARK_MODERATE_PCT;
    tracker->watermark_high_pct = DEFAULT_WATERMARK_HIGH_PCT;
    tracker->watermark_critical_pct = DEFAULT_WATERMARK_CRITICAL_PCT;
    tracker->burst_threshold_fps = DEFAULT_BURST_THRESHOLD_FPS;
    tracker->thrashing_threshold_hz = DEFAULT_THRASHING_THRESHOLD_HZ;
}

void pressure_tracker_reset(pressure_tracker_t *tracker) {
    if (!tracker) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    tracker->head = 0;
    tracker->count = 0;
    tracker->total_recorded = 0;
    kmemset(tracker->samples, 0, sizeof(tracker->samples));
    spinlock_irqrestore(&tracker->lock, flags);
}

void pressure_tracker_set_watermarks(pressure_tracker_t *tracker,
                                     uint8_t moderate_pct,
                                     uint8_t high_pct,
                                     uint8_t critical_pct) {
    if (!tracker) {
        return;
    }

    if (critical_pct > high_pct || high_pct > moderate_pct || moderate_pct > 100) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    tracker->watermark_moderate_pct = moderate_pct;
    tracker->watermark_high_pct = high_pct;
    tracker->watermark_critical_pct = critical_pct;
    spinlock_irqrestore(&tracker->lock, flags);
}

void pressure_tracker_set_thresholds(pressure_tracker_t *tracker,
                                     int64_t burst_fps,
                                     uint32_t thrashing_hz) {
    if (!tracker) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    tracker->burst_threshold_fps = burst_fps;
    tracker->thrashing_threshold_hz = thrashing_hz;
    spinlock_irqrestore(&tracker->lock, flags);
}

int pressure_tracker_record(pressure_tracker_t *tracker,
                            uint64_t timestamp_ms,
                            size_t free_frames,
                            size_t total_frames,
                            uint64_t page_faults,
                            uint32_t ready_threads) {
    if (!tracker) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);

    size_t idx = tracker->head;
    tracker->samples[idx].timestamp_ms = timestamp_ms;
    tracker->samples[idx].free_frames = free_frames;
    tracker->samples[idx].total_frames = total_frames;
    tracker->samples[idx].page_faults = page_faults;
    tracker->samples[idx].ready_threads = ready_threads;

    tracker->head = (tracker->head + 1) % PRESSURE_HISTORY_CAPACITY;
    if (tracker->count < PRESSURE_HISTORY_CAPACITY) {
        tracker->count++;
    }
    tracker->total_recorded++;

    spinlock_irqrestore(&tracker->lock, flags);
    return 0;
}

int pressure_tracker_record_auto(pressure_tracker_t *tracker,
                                 uint64_t timestamp_ms,
                                 uint32_t ready_threads) {
    if (!tracker) {
        return -1;
    }

    size_t free_frames = (size_t)pmm_get_free_frames();
    size_t total_frames = (size_t)pmm_get_total_frames();

    struct page_fault_stats pf_stats;
    page_fault_get_stats(&pf_stats);
    uint64_t page_faults = pf_stats.total_faults;

    return pressure_tracker_record(tracker, timestamp_ms, free_frames, total_frames, page_faults, ready_threads);
}

size_t pressure_tracker_get_count(pressure_tracker_t *tracker) {
    if (!tracker) {
        return 0;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    size_t cnt = tracker->count;
    spinlock_irqrestore(&tracker->lock, flags);
    return cnt;
}

int pressure_tracker_get_sample(pressure_tracker_t *tracker, size_t index_from_oldest, pressure_sample_t *out_sample) {
    if (!tracker || !out_sample) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);
    if (index_from_oldest >= tracker->count) {
        spinlock_irqrestore(&tracker->lock, flags);
        return -1;
    }

    size_t slot;
    if (tracker->count < PRESSURE_HISTORY_CAPACITY) {
        slot = index_from_oldest;
    } else {
        slot = (tracker->head + index_from_oldest) % PRESSURE_HISTORY_CAPACITY;
    }

    *out_sample = tracker->samples[slot];
    spinlock_irqrestore(&tracker->lock, flags);
    return 0;
}

pressure_assessment_t pressure_tracker_assess(pressure_tracker_t *tracker) {
    pressure_assessment_t result;
    kmemset(&result, 0, sizeof(pressure_assessment_t));
    result.level = PRESSURE_LEVEL_NORMAL;
    result.phase = WORKLOAD_PHASE_IDLE;
    result.projected_exhaustion_ms = UINT64_MAX;

    if (!tracker) {
        return result;
    }

    uint64_t flags = spinlock_irqsave(&tracker->lock);

    size_t count = tracker->count;
    if (count == 0) {
        spinlock_irqrestore(&tracker->lock, flags);
        return result;
    }

    /* Locate oldest and newest samples in the circular buffer */
    size_t latest_slot = (tracker->head + PRESSURE_HISTORY_CAPACITY - 1) % PRESSURE_HISTORY_CAPACITY;
    size_t oldest_slot = (count < PRESSURE_HISTORY_CAPACITY) ? 0 : tracker->head;

    pressure_sample_t latest = tracker->samples[latest_slot];
    pressure_sample_t oldest = tracker->samples[oldest_slot];

    uint8_t watermark_mod = tracker->watermark_moderate_pct;
    uint8_t watermark_hi = tracker->watermark_high_pct;
    uint8_t watermark_crit = tracker->watermark_critical_pct;
    int64_t burst_fps_thresh = tracker->burst_threshold_fps;
    uint32_t thrash_hz_thresh = tracker->thrashing_threshold_hz;

    spinlock_irqrestore(&tracker->lock, flags);

    result.sample_count = count;
    result.free_frames_latest = latest.free_frames;
    result.total_frames_latest = latest.total_frames;

    if (latest.total_frames > 0) {
        result.free_frames_pct = (uint8_t)((latest.free_frames * 100ULL) / latest.total_frames);
    } else {
        result.free_frames_pct = 0;
    }

    /* Single sample evaluation */
    if (count == 1) {
        result.confidence_pct = 10;
        result.alloc_velocity_fps = 0;
        result.fault_rate_hz = 0;
        result.projected_exhaustion_ms = UINT64_MAX;

        if (result.free_frames_pct <= watermark_crit || latest.free_frames == 0) {
            result.level = PRESSURE_LEVEL_CRITICAL;
        } else if (result.free_frames_pct <= watermark_hi) {
            result.level = PRESSURE_LEVEL_HIGH;
        } else if (result.free_frames_pct <= watermark_mod) {
            result.level = PRESSURE_LEVEL_MODERATE;
        } else {
            result.level = PRESSURE_LEVEL_NORMAL;
        }

        result.phase = (latest.ready_threads <= 1) ? WORKLOAD_PHASE_IDLE : WORKLOAD_PHASE_STEADY;
        return result;
    }

    /* Multi-sample sliding window telemetry */
    uint64_t dt_ms = (latest.timestamp_ms >= oldest.timestamp_ms) ?
                     (latest.timestamp_ms - oldest.timestamp_ms) : 0;

    int64_t alloc_velocity = 0;
    uint32_t fault_rate = 0;

    if (dt_ms > 0) {
        int64_t frame_delta = (int64_t)oldest.free_frames - (int64_t)latest.free_frames;
        alloc_velocity = (frame_delta * 1000LL) / (int64_t)dt_ms;

        uint64_t fault_delta = (latest.page_faults >= oldest.page_faults) ?
                               (latest.page_faults - oldest.page_faults) : 0;
        fault_rate = (uint32_t)((fault_delta * 1000ULL) / dt_ms);
    }

    result.alloc_velocity_fps = alloc_velocity;
    result.fault_rate_hz = fault_rate;

    /* Dynamic exhaustion projection: time until free_frames reaches zero */
    if (alloc_velocity > 0 && latest.free_frames > 0) {
        result.projected_exhaustion_ms = ((uint64_t)latest.free_frames * 1000ULL) / (uint64_t)alloc_velocity;
    } else if (latest.free_frames == 0) {
        result.projected_exhaustion_ms = 0;
    } else {
        result.projected_exhaustion_ms = UINT64_MAX;
    }

    /* Confidence computation: scales with sample depth and time span */
    uint32_t base_conf = (count >= 10) ? 100 : (uint32_t)(count * 10);
    if (dt_ms < 50) {
        base_conf = (base_conf * 75) / 100;
    }
    result.confidence_pct = (uint8_t)base_conf;

    /* Base pressure level from static watermarks */
    pressure_level_t evaluated_level = PRESSURE_LEVEL_NORMAL;
    if (result.free_frames_pct <= watermark_mod) {
        evaluated_level = PRESSURE_LEVEL_MODERATE;
    }
    if (result.free_frames_pct <= watermark_hi) {
        evaluated_level = PRESSURE_LEVEL_HIGH;
    }
    if (result.free_frames_pct <= watermark_crit || latest.free_frames == 0) {
        evaluated_level = PRESSURE_LEVEL_CRITICAL;
    }

    /* Predictive elevation (Research Question B):
     * If historical consumption velocity indicates imminent exhaustion before
     * raw frame count crosses static thresholds, proactively escalate severity.
     */
    if (alloc_velocity > 0) {
        if (result.projected_exhaustion_ms <= 1000) {
            evaluated_level = PRESSURE_LEVEL_CRITICAL;
        } else if (result.projected_exhaustion_ms <= 5000 && evaluated_level < PRESSURE_LEVEL_HIGH) {
            evaluated_level = PRESSURE_LEVEL_HIGH;
        } else if (result.projected_exhaustion_ms <= 15000 && evaluated_level < PRESSURE_LEVEL_MODERATE) {
            evaluated_level = PRESSURE_LEVEL_MODERATE;
        }
    }

    result.level = evaluated_level;

    /* Workload phase classification */
    if (fault_rate >= thrash_hz_thresh && latest.page_faults > oldest.page_faults) {
        result.phase = WORKLOAD_PHASE_THRASHING;
    } else if (alloc_velocity >= burst_fps_thresh) {
        result.phase = WORKLOAD_PHASE_BURST;
    } else if (alloc_velocity >= -5 && alloc_velocity <= 5 && fault_rate <= 10 && latest.ready_threads <= 1) {
        result.phase = WORKLOAD_PHASE_IDLE;
    } else {
        result.phase = WORKLOAD_PHASE_STEADY;
    }

    return result;
}
