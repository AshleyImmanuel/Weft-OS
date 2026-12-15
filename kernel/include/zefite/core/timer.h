#ifndef ZEFITE_CORE_TIMER_H
#define ZEFITE_CORE_TIMER_H

#include "zefite/types.h"

#define TIMER_DEFAULT_FREQ_HZ 100 /* 100 Hz = 10 ms per tick */

typedef void (*timer_callback_t)(void *context);

typedef struct timer_event {
    uint64_t trigger_tick;
    uint64_t interval_ticks; /* 0 for one-shot */
    uint64_t dispatch_seq;   /* Sequence stamp guarding single-tick re-scans */
    timer_callback_t callback;
    void *context;
    bool is_active;
    struct timer_event *next;
} timer_event_t;

typedef struct timer_clock_source {
    const char *name;
    int (*init)(uint32_t frequency_hz);
    uint64_t (*get_ticks)(void);
    uint64_t (*get_uptime_ms)(void);
} timer_clock_source_t;

void timer_init(uint32_t frequency_hz);
void timer_on_tick(void);

uint64_t timer_get_ticks(void);
uint64_t timer_get_uptime_ms(void);
uint32_t timer_get_frequency(void);

int      timer_ms_to_ticks(uint64_t ms, uint32_t frequency_hz, uint64_t *out_ticks);
uint64_t timer_ticks_to_uptime_ms(uint64_t ticks, uint32_t frequency_hz);
/* Exact conversion when the rate is known as a PIT divisor (on-wire rate is
   PIT_BASE_FREQ / divisor); avoids the accumulated drift of an integer-Hz
   approximation of the programmed rate. */
uint64_t timer_ticks_to_uptime_ms_divisor(uint64_t ticks, uint16_t divisor);
uint64_t timer_compute_sleep_deadline(uint64_t now_ms, uint64_t delay_ms);

int  timer_register_event(timer_event_t *event, uint64_t delay_ms, uint64_t interval_ms, timer_callback_t callback, void *context);
int  timer_cancel_event(timer_event_t *event);

typedef void (*timer_tick_hook_fn)(void);
void timer_set_tick_hook(timer_tick_hook_fn hook);

void timer_sleep_ms(uint64_t ms);

#endif /* ZEFITE_CORE_TIMER_H */
