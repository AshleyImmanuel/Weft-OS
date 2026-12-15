#ifdef ZEFITE_TIMER_DRIFT_SELFTEST

#include "zefite/core/timer_drift.h"
#include "zefite/core/timer.h"
#include "zefite/drivers/serial.h"

static timer_event_t drift_event;

static void timer_drift_tick(void *context) {
    (void)context;
    kprintf("[TIMER_DRIFT] uptime_ms=%llu\n", (unsigned long long)timer_get_uptime_ms());
}

void timer_drift_probe_start(void) {
    if (timer_register_event(&drift_event, 1000, 1000, timer_drift_tick, NULL) != 0) {
        kprintf("[TIMER_DRIFT] probe registration failed\n");
    } else {
        kprintf("[TIMER_DRIFT] probe armed at uptime_ms=%llu\n",
                (unsigned long long)timer_get_uptime_ms());
    }
}

#else

typedef int timer_drift_disabled;

#endif /* ZEFITE_TIMER_DRIFT_SELFTEST */
