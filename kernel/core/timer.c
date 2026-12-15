#include "zefite/timer.h"
#include "zefite/arch/x86_64/pit.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"
#include "zefite/sync.h"

static uint64_t monotonic_ticks = 0;
static uint64_t dispatch_seq = 0;
static uint32_t configured_frequency = TIMER_DEFAULT_FREQ_HZ;
static uint16_t configured_divisor = 0;
static timer_event_t *event_list_head = NULL;
static timer_tick_hook_fn global_tick_hook = NULL;
static spinlock_t timer_lock = SPINLOCK_INIT;

static void unlink_event_locked(timer_event_t *prev, timer_event_t *node) {
    if (prev) {
        prev->next = node->next;
    } else {
        event_list_head = node->next;
    }
    node->next = NULL;
}

int timer_ms_to_ticks(uint64_t ms, uint32_t frequency_hz, uint64_t *out_ticks) {
    if (frequency_hz == 0 || out_ticks == NULL) {
        return -1;
    }
    if (ms == 0) {
        *out_ticks = 0;
        return 0;
    }

    uint64_t freq = (uint64_t)frequency_hz;
    uint64_t q = ms / 1000ULL;
    uint64_t r = ms % 1000ULL;
    uint64_t rem_ticks = (r * freq + 999ULL) / 1000ULL;

    if (q > UINT64_MAX / freq) {
        return -1;
    }
    uint64_t base_ticks = q * freq;
    if (base_ticks > UINT64_MAX - rem_ticks) {
        return -1;
    }

    *out_ticks = base_ticks + rem_ticks;
    return 0;
}

uint64_t timer_ticks_to_uptime_ms(uint64_t ticks, uint32_t frequency_hz) {
    if (frequency_hz == 0) {
        return 0;
    }

    uint64_t freq = (uint64_t)frequency_hz;
    uint64_t q = ticks / freq;
    uint64_t r = ticks % freq;
    uint64_t rem_ms = (r * 1000ULL) / freq;
    if (q > (UINT64_MAX - rem_ms) / 1000ULL) {
        return UINT64_MAX;
    }

    return q * 1000ULL + rem_ms;
}

/* Exact tick-to-millisecond conversion for a rate known only as a PIT
   divisor: the on-wire frequency is PIT_BASE_FREQ / divisor, which rounds
   badly when stored as an integer Hz and accumulates drift. Falls back to
   the Hz-based conversion if the scaled product would overflow. */
uint64_t timer_ticks_to_uptime_ms_divisor(uint64_t ticks, uint16_t divisor) {
    if (divisor == 0) {
        return 0;
    }

    uint64_t scaled = (uint64_t)divisor * 1000ULL;
    if (ticks > (UINT64_MAX - PIT_BASE_FREQ / 2U) / scaled) {
        return timer_ticks_to_uptime_ms(ticks, pit_effective_frequency_hz(divisor));
    }

    return (ticks * scaled + (uint64_t)(PIT_BASE_FREQ / 2U)) / (uint64_t)PIT_BASE_FREQ;
}

uint64_t timer_compute_sleep_deadline(uint64_t now_ms, uint64_t delay_ms) {
    if (delay_ms > UINT64_MAX - now_ms) {
        return UINT64_MAX;
    }
    return now_ms + delay_ms;
}

void timer_set_tick_hook(timer_tick_hook_fn hook) {
    uint64_t flags = spinlock_irqsave(&timer_lock);
    global_tick_hook = hook;
    spinlock_irqrestore(&timer_lock, flags);
}

void timer_init(uint32_t frequency_hz) {
    if (frequency_hz == 0) {
        frequency_hz = TIMER_DEFAULT_FREQ_HZ;
    }

    /* The divisor and effective rate come from the same pure computations
       pit_init applies, so the stored conversion rate matches the hardware
       programming exactly. Ticks are reset before the channel is
       programmed, as before. */
    uint16_t divisor = pit_compute_divisor(frequency_hz);
    uint32_t effective_hz = pit_effective_frequency_hz(divisor);

    uint64_t flags = spinlock_irqsave(&timer_lock);
    configured_frequency = effective_hz;
    configured_divisor = divisor;
    monotonic_ticks = 0;
    dispatch_seq++;
    if (dispatch_seq == 0) {
        dispatch_seq = 1;
    }
    event_list_head = NULL;
    spinlock_irqrestore(&timer_lock, flags);

    pit_init(frequency_hz);
    serial_puts("[TIMER] Subsystem initialized\n");
}

void timer_on_tick(void) {
    uint64_t flags = spinlock_irqsave(&timer_lock);
    if (monotonic_ticks < UINT64_MAX) {
        monotonic_ticks++;
    }
    uint64_t now_ticks = monotonic_ticks;
    dispatch_seq++;
    if (dispatch_seq == 0) {
        dispatch_seq = 1;
    }
    uint64_t seq = dispatch_seq;

    for (;;) {
        timer_event_t *prev = NULL;
        timer_event_t *curr = event_list_head;
        timer_event_t *due = NULL;

        while (curr) {
            if (curr->is_active &&
                curr->dispatch_seq != seq &&
                now_ticks >= curr->trigger_tick) {
                due = curr;
                break;
            }
            prev = curr;
            curr = curr->next;
        }

        if (!due) {
            break;
        }

        timer_callback_t cb = due->callback;
        void *ctx = due->context;
        due->dispatch_seq = seq;

        if (due->interval_ticks > 0) {
            if (due->trigger_tick > UINT64_MAX - due->interval_ticks) {
                /* Periodic deadline cannot represent next interval without wrap; deactivate and unlink. */
                due->is_active = false;
                unlink_event_locked(prev, due);
            } else {
                due->trigger_tick += due->interval_ticks;
            }
        } else {
            due->is_active = false;
            unlink_event_locked(prev, due);
        }

        if (cb) {
            /* Release spinlock during callback execution; list re-scans from head after lock re-entry. */
            spinlock_irqrestore(&timer_lock, flags);
            cb(ctx);
            flags = spinlock_irqsave(&timer_lock);
        }
    }

    timer_tick_hook_fn hook = global_tick_hook;
    spinlock_irqrestore(&timer_lock, flags);

    if (hook) {
        hook();
    }
}

uint64_t timer_get_ticks(void) {
    uint64_t flags = spinlock_irqsave(&timer_lock);
    uint64_t t = monotonic_ticks;
    spinlock_irqrestore(&timer_lock, flags);
    return t;
}

uint64_t timer_get_uptime_ms(void) {
    uint64_t flags = spinlock_irqsave(&timer_lock);
    uint64_t ticks = monotonic_ticks;
    uint16_t divisor = configured_divisor;
    uint32_t freq = configured_frequency;
    spinlock_irqrestore(&timer_lock, flags);

    if (divisor != 0) {
        return timer_ticks_to_uptime_ms_divisor(ticks, divisor);
    }
    return timer_ticks_to_uptime_ms(ticks, freq);
}

uint32_t timer_get_frequency(void) {
    uint64_t flags = spinlock_irqsave(&timer_lock);
    uint32_t freq = configured_frequency;
    spinlock_irqrestore(&timer_lock, flags);
    return freq;
}

int timer_register_event(timer_event_t *event, uint64_t delay_ms, uint64_t interval_ms, timer_callback_t callback, void *context) {
    if (!event || !callback) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&timer_lock);
    uint32_t freq = configured_frequency;

    if (freq == 0) {
        spinlock_irqrestore(&timer_lock, flags);
        return -1;
    }

    /* Reject duplicate registration of a node already present in the event list */
    for (timer_event_t *it = event_list_head; it != NULL; it = it->next) {
        if (it == event) {
            spinlock_irqrestore(&timer_lock, flags);
            return -1;
        }
    }

    uint64_t delay_ticks = 0;
    if (timer_ms_to_ticks(delay_ms, freq, &delay_ticks) != 0) {
        spinlock_irqrestore(&timer_lock, flags);
        return -1;
    }
    if (delay_ticks == 0) {
        delay_ticks = 1;
    }

    uint64_t interval_ticks = 0;
    if (interval_ms > 0) {
        if (timer_ms_to_ticks(interval_ms, freq, &interval_ticks) != 0) {
            spinlock_irqrestore(&timer_lock, flags);
            return -1;
        }
        if (interval_ticks == 0) {
            interval_ticks = 1;
        }
    }

    if (delay_ticks > UINT64_MAX - monotonic_ticks) {
        spinlock_irqrestore(&timer_lock, flags);
        return -1;
    }

    event->trigger_tick = monotonic_ticks + delay_ticks;
    event->interval_ticks = interval_ticks;
    event->dispatch_seq = dispatch_seq;
    event->callback = callback;
    event->context = context;
    event->is_active = true;
    event->next = event_list_head;
    event_list_head = event;

    spinlock_irqrestore(&timer_lock, flags);
    return 0;
}

int timer_cancel_event(timer_event_t *event) {
    if (!event) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&timer_lock);
    event->is_active = false;

    if (event_list_head == event) {
        event_list_head = event->next;
        event->next = NULL;
        spinlock_irqrestore(&timer_lock, flags);
        return 0;
    }

    timer_event_t *curr = event_list_head;
    while (curr && curr->next) {
        if (curr->next == event) {
            curr->next = event->next;
            event->next = NULL;
            spinlock_irqrestore(&timer_lock, flags);
            return 0;
        }
        curr = curr->next;
    }

    spinlock_irqrestore(&timer_lock, flags);
    return 0;
}

void timer_sleep_ms(uint64_t ms) {
    if (ms == 0) {
        return;
    }

    uint64_t target = timer_compute_sleep_deadline(timer_get_uptime_ms(), ms);
    while (timer_get_uptime_ms() < target) {
        if (cpu_interrupts_enabled()) {
            hlt();
        } else {
            pause();
        }
    }
}
