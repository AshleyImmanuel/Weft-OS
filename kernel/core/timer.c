#include "zefite/timer.h"
#include "zefite/arch/x86_64/pit.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"

static uint64_t monotonic_ticks = 0;
static uint32_t configured_frequency = TIMER_DEFAULT_FREQ_HZ;
static timer_event_t *event_list_head = NULL;
static timer_tick_hook_fn global_tick_hook = NULL;

void timer_set_tick_hook(timer_tick_hook_fn hook) {
    global_tick_hook = hook;
}

void timer_init(uint32_t frequency_hz) {
    if (frequency_hz == 0) {
        frequency_hz = TIMER_DEFAULT_FREQ_HZ;
    }
    configured_frequency = frequency_hz;
    monotonic_ticks = 0;
    event_list_head = NULL;

    pit_init(frequency_hz);
    serial_puts("[TIMER] Subsystem initialized\n");
}

void timer_on_tick(void) {
    monotonic_ticks++;

    timer_event_t *curr = event_list_head;
    while (curr) {
        if (curr->is_active && monotonic_ticks >= curr->trigger_tick) {
            if (curr->callback) {
                curr->callback(curr->context);
            }

            if (curr->interval_ticks > 0) {
                curr->trigger_tick += curr->interval_ticks;
            } else {
                curr->is_active = false;
            }
        }
        curr = curr->next;
    }

    if (global_tick_hook) {
        global_tick_hook();
    }
}

uint64_t timer_get_ticks(void) {
    return monotonic_ticks;
}

uint64_t timer_get_uptime_ms(void) {
    if (configured_frequency == 0) {
        return 0;
    }
    return (monotonic_ticks * 1000ULL) / configured_frequency;
}

uint32_t timer_get_frequency(void) {
    return configured_frequency;
}

int timer_register_event(timer_event_t *event, uint64_t delay_ms, uint64_t interval_ms, timer_callback_t callback, void *context) {
    if (!event || !callback || configured_frequency == 0) {
        return -1;
    }

    uint64_t delay_ticks = (delay_ms * configured_frequency + 999ULL) / 1000ULL;
    if (delay_ticks == 0) {
        delay_ticks = 1;
    }

    uint64_t interval_ticks = 0;
    if (interval_ms > 0) {
        interval_ticks = (interval_ms * configured_frequency + 999ULL) / 1000ULL;
        if (interval_ticks == 0) {
            interval_ticks = 1;
        }
    }

    event->trigger_tick = monotonic_ticks + delay_ticks;
    event->interval_ticks = interval_ticks;
    event->callback = callback;
    event->context = context;
    event->is_active = true;
    event->next = event_list_head;
    event_list_head = event;

    return 0;
}

int timer_cancel_event(timer_event_t *event) {
    if (!event) {
        return -1;
    }

    event->is_active = false;

    if (event_list_head == event) {
        event_list_head = event->next;
        event->next = NULL;
        return 0;
    }

    timer_event_t *curr = event_list_head;
    while (curr && curr->next) {
        if (curr->next == event) {
            curr->next = event->next;
            event->next = NULL;
            return 0;
        }
        curr = curr->next;
    }

    return 0;
}

void timer_sleep_ms(uint64_t ms) {
    uint64_t target = timer_get_uptime_ms() + ms;
    while (timer_get_uptime_ms() < target) {
        pause();
    }
}
