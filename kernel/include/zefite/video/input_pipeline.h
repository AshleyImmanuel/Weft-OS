#ifndef ZEFITE_VIDEO_INPUT_PIPELINE_H
#define ZEFITE_VIDEO_INPUT_PIPELINE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/drivers/input.h"
#include "zefite/video/surface.h"

#define INPUT_MAX_SURFACES              32
#define INPUT_PIPELINE_QUEUE_CAPACITY   64

/* Mouse Button Masks */
#define MOUSE_BTN_LEFT    0x0001
#define MOUSE_BTN_RIGHT   0x0002
#define MOUSE_BTN_MIDDLE  0x0004
#define MOUSE_BTN_SIDE    0x0008
#define MOUSE_BTN_EXTRA   0x0010

/* High-Level Normalized UI Event Types */
typedef enum ui_event_type {
    UI_EV_NONE         = 0,
    UI_EV_KEY_DOWN     = 1,
    UI_EV_KEY_UP       = 2,
    UI_EV_CHAR         = 3,  /* Translated character codepoint */
    UI_EV_MOUSE_MOVE   = 4,  /* Absolute cursor motion */
    UI_EV_MOUSE_DOWN   = 5,  /* Button press transition */
    UI_EV_MOUSE_UP     = 6,  /* Button release transition */
    UI_EV_MOUSE_WHEEL  = 7,  /* Wheel scroll delta */
    UI_EV_FOCUS_GAINED = 8,
    UI_EV_FOCUS_LOST   = 9
} ui_event_type_t;

/* High-Level Normalized UI Event Structure (40 bytes) */
typedef struct ui_event {
    ui_event_type_t type;
    uint32_t target_surface_id;
    uint64_t timestamp_ms;
    union {
        struct {
            uint16_t keycode;
            uint32_t codepoint;
            uint32_t modifiers;
            bool is_repeat;
        } key;
        struct {
            int32_t x;
            int32_t y;
            int32_t dx;
            int32_t dy;
            uint32_t button;      /* Affected button for DOWN/UP */
            uint32_t buttons;     /* Current aggregate button mask */
            int32_t wheel_delta;
            uint32_t modifiers;
        } mouse;
    };
} ui_event_t;

/* Registered Surface Target for Hit-Testing & Focus */
typedef struct surface_target {
    uint32_t id;
    rect_t   bounds;
    int32_t  z_order;
    bool     active;
} surface_target_t;

/* Pointer State Tracker */
typedef struct pointer_state {
    int32_t  x;
    int32_t  y;
    uint32_t buttons;
    int32_t  wheel;
} pointer_state_t;

/* Pipeline Telemetry Metrics */
typedef struct input_pipeline_stats {
    uint64_t events_processed;
    uint64_t key_events;
    uint64_t mouse_events;
    uint64_t chars_generated;
    uint64_t events_dispatched;
    uint64_t events_dropped;
} input_pipeline_stats_t;

/* Integrated Input Pipeline */
typedef struct input_pipeline {
    uint32_t screen_width;
    uint32_t screen_height;
    pointer_state_t pointer;
    uint32_t modifiers;

    uint32_t focus_surface_id;
    uint32_t hover_surface_id;
    uint32_t grab_surface_id;
    bool     has_grab;

    surface_target_t surfaces[INPUT_MAX_SURFACES];
    size_t surface_count;

    ui_event_t queue[INPUT_PIPELINE_QUEUE_CAPACITY];
    size_t queue_head;
    size_t queue_tail;
    size_t queue_count;

    input_pipeline_stats_t stats;
    spinlock_t lock;
} input_pipeline_t;

/* Pipeline Lifecycle */
int input_pipeline_init(input_pipeline_t *pipe, uint32_t screen_width, uint32_t screen_height);
int input_pipeline_set_screen_size(input_pipeline_t *pipe, uint32_t width, uint32_t height);

/* Surface Registration & Hit-Testing */
int      input_pipeline_register_surface(input_pipeline_t *pipe, uint32_t id, const rect_t *bounds, int32_t z_order);
int      input_pipeline_unregister_surface(input_pipeline_t *pipe, uint32_t id);
int      input_pipeline_update_surface_bounds(input_pipeline_t *pipe, uint32_t id, const rect_t *bounds);
uint32_t input_pipeline_hit_test(const input_pipeline_t *pipe, int32_t x, int32_t y);

/* Focus and Pointer Capture Management */
int      input_pipeline_set_focus(input_pipeline_t *pipe, uint32_t surface_id);
uint32_t input_pipeline_get_focus(const input_pipeline_t *pipe);
int      input_pipeline_grab_pointer(input_pipeline_t *pipe, uint32_t surface_id);
int      input_pipeline_ungrab_pointer(input_pipeline_t *pipe);

/* Low-Level Event Ingestion & Normalization */
int      input_pipeline_process_raw_event(input_pipeline_t *pipe, const input_event_t *raw_ev);
int      input_pipeline_post_key(input_pipeline_t *pipe, uint16_t keycode, int32_t state, uint64_t timestamp_ms);
int      input_pipeline_post_mouse_motion(input_pipeline_t *pipe, int32_t dx, int32_t dy, int32_t wheel, uint64_t timestamp_ms);
int      input_pipeline_post_mouse_button(input_pipeline_t *pipe, uint32_t button, int32_t state, uint64_t timestamp_ms);

/* Character Mapping */
uint32_t input_pipeline_translate_key(uint16_t keycode, uint32_t modifiers);

/* Normalized Event Queue */
int      input_pipeline_poll_event(input_pipeline_t *pipe, ui_event_t *out_ev);
int      input_pipeline_peek_event(input_pipeline_t *pipe, ui_event_t *out_ev);
size_t   input_pipeline_pending_events(const input_pipeline_t *pipe);

/* Telemetry & Metrics */
int      input_pipeline_get_stats(const input_pipeline_t *pipe, input_pipeline_stats_t *out_stats);
int      input_pipeline_reset_stats(input_pipeline_t *pipe);

#endif /* ZEFITE_VIDEO_INPUT_PIPELINE_H */
