#ifndef ZEFITE_POLICY_ARBITRATION_H
#define ZEFITE_POLICY_ARBITRATION_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/mm/pressure.h"

#define ARBITRATION_MAX_DOMAINS       8
#define ARBITRATION_HISTORY_CAPACITY 32
#define ARBITRATION_INVALID_DOMAIN    0

/* Policy Domains Participating in Cross-Subsystem Coordination */
typedef enum {
    POLICY_DOMAIN_UNKNOWN   = 0,
    POLICY_DOMAIN_MM_PAGE   = 1, /* Page frame cache / user address space replacement */
    POLICY_DOMAIN_FS_BCACHE = 2, /* Filesystem block buffer cache */
    POLICY_DOMAIN_HEAP      = 3, /* Kernel heap cache / slab arenas */
    POLICY_DOMAIN_SCHED     = 4, /* Thread scheduler (CPU throttling / backpressure) */
    POLICY_DOMAIN_NET       = 5  /* Network packet queue buffers */
} policy_domain_type_t;

/* Domain Priority Levels (higher number = higher priority to protect from reclaim) */
typedef enum {
    ARBITRATION_PRIO_LOW      = 1, /* Disposable cache, reclaimed first */
    ARBITRATION_PRIO_MEDIUM   = 2, /* Standard kernel buffer */
    ARBITRATION_PRIO_HIGH     = 3, /* Essential system service data */
    ARBITRATION_PRIO_CRITICAL = 4  /* Invariant kernel structures, reclaimed last */
} arbitration_priority_t;

/* Event Types Transmitted on the Arbitration Bus */
typedef enum {
    ARBITRATION_EVENT_PRESSURE_UPDATE      = 1, /* Global or local pressure level transition */
    ARBITRATION_EVENT_RECLAIM              = 2, /* Resource reclaim dispatched to domain */
    ARBITRATION_EVENT_THROTTLE             = 3, /* CPU throttling or backpressure applied */
    ARBITRATION_EVENT_OSCILLATION_DETECTED = 4  /* Mutual contention / thrashing detected */
} arbitration_event_type_t;

/* Arbitration Bus Event Record */
typedef struct {
    uint64_t                 timestamp_ms;
    arbitration_event_type_t event_type;
    size_t                   domain_id;
    policy_domain_type_t     domain_type;
    size_t                   units_requested;
    size_t                   units_yielded;
    uint32_t                 details;
} arbitration_event_t;

/* Callback Function Signatures for Participating Subsystems */
typedef size_t (*policy_reclaim_fn)(size_t requested_units, void *context);
typedef int (*policy_notify_fn)(arbitration_event_type_t event_type, void *event_data, void *context);

/* Domain Registration Descriptor */
typedef struct {
    size_t                 domain_id;         /* Assigned unique ID (1..ARBITRATION_MAX_DOMAINS) */
    policy_domain_type_t   domain_type;       /* Subsystem classification */
    arbitration_priority_t priority;          /* Domain protection priority */
    size_t                 reclaimable_units; /* Currently reclaimable items/frames/bytes */
    uint32_t               cost_weight;       /* Latency/IO cost to reclaim 1 unit (1..1000) */
    policy_reclaim_fn      reclaim_cb;        /* Function to invoke during reclaim */
    policy_notify_fn       notify_cb;         /* Function to broadcast bus events */
    void                  *context;           /* Subsystem private state pointer */
    size_t                 total_reclaimed;   /* Cumulative units yielded */
    uint32_t               times_reclaimed;   /* Invocations count */
    bool                   active;            /* Registered and active */
} policy_domain_t;

/* Arbitration Bus Coordinator State */
typedef struct {
    policy_domain_t     domains[ARBITRATION_MAX_DOMAINS];
    size_t              domain_count;
    arbitration_event_t history[ARBITRATION_HISTORY_CAPACITY];
    size_t              history_head;
    size_t              history_count;
    uint64_t            total_events;
    spinlock_t          lock;

    /* Oscillation Detection & Dampening */
    uint32_t            oscillation_threshold; /* Alternating evictions within window (default: 4) */
    uint32_t            dampened_mask;         /* Bitmask of temporarily dampened domains (1 << domain_id) */
    uint32_t            dampen_cycles_left;    /* Remaining cycles until dampening expires */
    size_t              oscillations_detected; /* Cumulative count of thrashing cycles broken */
} arbitration_bus_t;

/* Global Bus API */
void arbitration_bus_init(arbitration_bus_t *bus);
void arbitration_bus_reset(arbitration_bus_t *bus);

int arbitration_register_domain(arbitration_bus_t *bus,
                                policy_domain_type_t type,
                                arbitration_priority_t priority,
                                uint32_t cost_weight,
                                policy_reclaim_fn reclaim_cb,
                                policy_notify_fn notify_cb,
                                void *context,
                                size_t *out_domain_id);

int arbitration_unregister_domain(arbitration_bus_t *bus, size_t domain_id);

int arbitration_update_reclaimable(arbitration_bus_t *bus, size_t domain_id, size_t reclaimable_units);

int arbitration_broadcast_pressure(arbitration_bus_t *bus, pressure_level_t level, uint64_t timestamp_ms);

size_t arbitration_request_reclaim(arbitration_bus_t *bus,
                                   size_t target_units,
                                   uint64_t timestamp_ms,
                                   size_t *out_domains_contacted);

bool arbitration_is_domain_dampened(arbitration_bus_t *bus, size_t domain_id);
void arbitration_clear_dampening(arbitration_bus_t *bus);
void arbitration_set_oscillation_threshold(arbitration_bus_t *bus, uint32_t threshold);

size_t arbitration_get_history_count(arbitration_bus_t *bus);
int arbitration_get_event(arbitration_bus_t *bus, size_t index_from_oldest, arbitration_event_t *out_event);

#endif /* ZEFITE_POLICY_ARBITRATION_H */
