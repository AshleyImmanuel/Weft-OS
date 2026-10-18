#include "zefite/video/input_pipeline.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

static int queue_push(input_pipeline_t *pipe, const ui_event_t *ev) {
    if (pipe->queue_count >= INPUT_PIPELINE_QUEUE_CAPACITY) {
        /* Drop oldest event to guarantee non-blocking capacity */
        pipe->queue_head = (pipe->queue_head + 1) % INPUT_PIPELINE_QUEUE_CAPACITY;
        pipe->queue_count--;
        pipe->stats.events_dropped++;
    }
    pipe->queue[pipe->queue_tail] = *ev;
    pipe->queue_tail = (pipe->queue_tail + 1) % INPUT_PIPELINE_QUEUE_CAPACITY;
    pipe->queue_count++;
    pipe->stats.events_dispatched++;
    return 0;
}

int input_pipeline_init(input_pipeline_t *pipe, uint32_t screen_width, uint32_t screen_height) {
    if (!pipe) {
        return -EINVAL;
    }
    kmemset(pipe, 0, sizeof(*pipe));

    pipe->screen_width = (screen_width > 0) ? screen_width : 1024;
    pipe->screen_height = (screen_height > 0) ? screen_height : 768;

    pipe->pointer.x = (int32_t)(pipe->screen_width / 2);
    pipe->pointer.y = (int32_t)(pipe->screen_height / 2);
    pipe->pointer.buttons = 0;
    pipe->pointer.wheel = 0;

    pipe->modifiers = MOD_FLAG_NONE;
    pipe->focus_surface_id = 0;
    pipe->hover_surface_id = 0;
    pipe->grab_surface_id = 0;
    pipe->has_grab = false;

    pipe->surface_count = 0;
    pipe->queue_head = 0;
    pipe->queue_tail = 0;
    pipe->queue_count = 0;

    spinlock_init(&pipe->lock);
    return 0;
}

int input_pipeline_set_screen_size(input_pipeline_t *pipe, uint32_t width, uint32_t height) {
    if (!pipe || width == 0 || height == 0) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->screen_width = width;
    pipe->screen_height = height;

    /* Clamp pointer into new screen boundaries */
    if (pipe->pointer.x >= (int32_t)width) {
        pipe->pointer.x = (int32_t)width - 1;
    }
    if (pipe->pointer.y >= (int32_t)height) {
        pipe->pointer.y = (int32_t)height - 1;
    }
    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_register_surface(input_pipeline_t *pipe, uint32_t id, const rect_t *bounds, int32_t z_order) {
    if (!pipe || id == 0 || !bounds) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);

    /* Check if already registered */
    for (size_t i = 0; i < INPUT_MAX_SURFACES; i++) {
        if (pipe->surfaces[i].active && pipe->surfaces[i].id == id) {
            pipe->surfaces[i].bounds = *bounds;
            pipe->surfaces[i].z_order = z_order;
            spinlock_release(&pipe->lock);
            return 0;
        }
    }

    /* Find available slot */
    for (size_t i = 0; i < INPUT_MAX_SURFACES; i++) {
        if (!pipe->surfaces[i].active) {
            pipe->surfaces[i].id = id;
            pipe->surfaces[i].bounds = *bounds;
            pipe->surfaces[i].z_order = z_order;
            pipe->surfaces[i].active = true;
            pipe->surface_count++;
            spinlock_release(&pipe->lock);
            return 0;
        }
    }

    spinlock_release(&pipe->lock);
    return -ENOSPC;
}

int input_pipeline_unregister_surface(input_pipeline_t *pipe, uint32_t id) {
    if (!pipe || id == 0) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    for (size_t i = 0; i < INPUT_MAX_SURFACES; i++) {
        if (pipe->surfaces[i].active && pipe->surfaces[i].id == id) {
            pipe->surfaces[i].active = false;
            pipe->surface_count--;
            if (pipe->focus_surface_id == id) {
                pipe->focus_surface_id = 0;
            }
            if (pipe->hover_surface_id == id) {
                pipe->hover_surface_id = 0;
            }
            if (pipe->grab_surface_id == id) {
                pipe->has_grab = false;
                pipe->grab_surface_id = 0;
            }
            spinlock_release(&pipe->lock);
            return 0;
        }
    }
    spinlock_release(&pipe->lock);
    return -ENOENT;
}

int input_pipeline_update_surface_bounds(input_pipeline_t *pipe, uint32_t id, const rect_t *bounds) {
    if (!pipe || id == 0 || !bounds) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    for (size_t i = 0; i < INPUT_MAX_SURFACES; i++) {
        if (pipe->surfaces[i].active && pipe->surfaces[i].id == id) {
            pipe->surfaces[i].bounds = *bounds;
            spinlock_release(&pipe->lock);
            return 0;
        }
    }
    spinlock_release(&pipe->lock);
    return -ENOENT;
}

uint32_t input_pipeline_hit_test(const input_pipeline_t *pipe, int32_t x, int32_t y) {
    if (!pipe) {
        return 0;
    }
    uint32_t hit_id = 0;
    int32_t top_z = -2147483647;

    for (size_t i = 0; i < INPUT_MAX_SURFACES; i++) {
        if (pipe->surfaces[i].active) {
            if (rect_contains_point(&pipe->surfaces[i].bounds, x, y)) {
                if (pipe->surfaces[i].z_order >= top_z) {
                    top_z = pipe->surfaces[i].z_order;
                    hit_id = pipe->surfaces[i].id;
                }
            }
        }
    }
    return hit_id;
}

int input_pipeline_set_focus(input_pipeline_t *pipe, uint32_t surface_id) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    if (pipe->focus_surface_id == surface_id) {
        spinlock_release(&pipe->lock);
        return 0;
    }

    /* Notify lost focus */
    if (pipe->focus_surface_id != 0) {
        ui_event_t ev_lost;
        kmemset(&ev_lost, 0, sizeof(ev_lost));
        ev_lost.type = UI_EV_FOCUS_LOST;
        ev_lost.target_surface_id = pipe->focus_surface_id;
        queue_push(pipe, &ev_lost);
    }

    pipe->focus_surface_id = surface_id;

    /* Notify gained focus */
    if (surface_id != 0) {
        ui_event_t ev_gained;
        kmemset(&ev_gained, 0, sizeof(ev_gained));
        ev_gained.type = UI_EV_FOCUS_GAINED;
        ev_gained.target_surface_id = surface_id;
        queue_push(pipe, &ev_gained);
    }

    spinlock_release(&pipe->lock);
    return 0;
}

uint32_t input_pipeline_get_focus(const input_pipeline_t *pipe) {
    return pipe ? pipe->focus_surface_id : 0;
}

int input_pipeline_grab_pointer(input_pipeline_t *pipe, uint32_t surface_id) {
    if (!pipe || surface_id == 0) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->grab_surface_id = surface_id;
    pipe->has_grab = true;
    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_ungrab_pointer(input_pipeline_t *pipe) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->grab_surface_id = 0;
    pipe->has_grab = false;
    spinlock_release(&pipe->lock);
    return 0;
}

uint32_t input_pipeline_translate_key(uint16_t keycode, uint32_t modifiers) {
    bool shift = (modifiers & MOD_FLAG_SHIFT) != 0;
    bool caps = (modifiers & MOD_FLAG_CAPS) != 0;

    /* Letters KEY_A (30) to KEY_Z */
    static const struct { uint16_t code; char ch; } letters[] = {
        { KEY_A, 'a' }, { KEY_B, 'b' }, { KEY_C, 'c' }, { KEY_D, 'd' },
        { KEY_E, 'e' }, { KEY_F, 'f' }, { KEY_G, 'g' }, { KEY_H, 'h' },
        { KEY_I, 'i' }, { KEY_J, 'j' }, { KEY_K, 'k' }, { KEY_L, 'l' },
        { KEY_M, 'm' }, { KEY_N, 'n' }, { KEY_O, 'o' }, { KEY_P, 'p' },
        { KEY_Q, 'q' }, { KEY_R, 'r' }, { KEY_S, 's' }, { KEY_T, 't' },
        { KEY_U, 'u' }, { KEY_V, 'v' }, { KEY_W, 'w' }, { KEY_X, 'x' },
        { KEY_Y, 'y' }, { KEY_Z, 'z' }
    };

    for (size_t i = 0; i < sizeof(letters)/sizeof(letters[0]); i++) {
        if (letters[i].code == keycode) {
            char c = letters[i].ch;
            if (shift ^ caps) {
                c = (char)(c - 'a' + 'A');
            }
            return (uint32_t)c;
        }
    }

    /* Number row KEY_1 to KEY_0 */
    static const struct { uint16_t code; char normal; char shifted; } numbers[] = {
        { KEY_1, '1', '!' }, { KEY_2, '2', '@' }, { KEY_3, '3', '#' },
        { KEY_4, '4', '$' }, { KEY_5, '5', '%' }, { KEY_6, '6', '^' },
        { KEY_7, '7', '&' }, { KEY_8, '8', '*' }, { KEY_9, '9', '(' },
        { KEY_0, '0', ')' }
    };

    for (size_t i = 0; i < sizeof(numbers)/sizeof(numbers[0]); i++) {
        if (numbers[i].code == keycode) {
            return (uint32_t)(shift ? numbers[i].shifted : numbers[i].normal);
        }
    }

    /* Punctuation & Navigation Keys */
    switch (keycode) {
        case KEY_MINUS:      return (uint32_t)(shift ? '_' : '-');
        case KEY_EQUAL:      return (uint32_t)(shift ? '+' : '=');
        case KEY_LEFTBRACE:  return (uint32_t)(shift ? '{' : '[');
        case KEY_RIGHTBRACE: return (uint32_t)(shift ? '}' : ']');
        case KEY_SEMICOLON:  return (uint32_t)(shift ? ':' : ';');
        case KEY_APOSTROPHE: return (uint32_t)(shift ? '"' : '\'');
        case KEY_GRAVE:      return (uint32_t)(shift ? '~' : '`');
        case KEY_BACKSLASH:  return (uint32_t)(shift ? '|' : '\\');
        case KEY_COMMA:      return (uint32_t)(shift ? '<' : ',');
        case KEY_DOT:        return (uint32_t)(shift ? '>' : '.');
        case KEY_SLASH:      return (uint32_t)(shift ? '?' : '/');
        case KEY_SPACE:      return (uint32_t)' ';
        case KEY_TAB:        return (uint32_t)'\t';
        case KEY_ENTER:      return (uint32_t)'\n';
        case KEY_BACKSPACE:  return (uint32_t)'\b';
        case KEY_ESC:        return 27;
        default:             return 0;
    }
}

int input_pipeline_post_key(input_pipeline_t *pipe, uint16_t keycode, int32_t state, uint64_t timestamp_ms) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->stats.events_processed++;
    pipe->stats.key_events++;

    /* Update modifiers */
    switch (keycode) {
        case KEY_LEFTSHIFT:
        case KEY_RIGHTSHIFT:
            if (state == KEY_STATE_PRESS) pipe->modifiers |= MOD_FLAG_SHIFT;
            else if (state == KEY_STATE_RELEASE) pipe->modifiers &= ~MOD_FLAG_SHIFT;
            break;
        case KEY_LEFTCTRL:
        case KEY_RIGHTCTRL:
            if (state == KEY_STATE_PRESS) pipe->modifiers |= MOD_FLAG_CTRL;
            else if (state == KEY_STATE_RELEASE) pipe->modifiers &= ~MOD_FLAG_CTRL;
            break;
        case KEY_LEFTALT:
        case KEY_RIGHTALT:
            if (state == KEY_STATE_PRESS) pipe->modifiers |= MOD_FLAG_ALT;
            else if (state == KEY_STATE_RELEASE) pipe->modifiers &= ~MOD_FLAG_ALT;
            break;
        case KEY_LEFTMETA:
        case KEY_RIGHTMETA:
            if (state == KEY_STATE_PRESS) pipe->modifiers |= MOD_FLAG_META;
            else if (state == KEY_STATE_RELEASE) pipe->modifiers &= ~MOD_FLAG_META;
            break;
        case KEY_CAPSLOCK:
            if (state == KEY_STATE_PRESS) pipe->modifiers ^= MOD_FLAG_CAPS;
            break;
        case KEY_NUMLOCK:
            if (state == KEY_STATE_PRESS) pipe->modifiers ^= MOD_FLAG_NUM;
            break;
        default:
            break;
    }

    uint32_t target = pipe->focus_surface_id;

    /* Push Key Down / Up event */
    ui_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = (state == KEY_STATE_RELEASE) ? UI_EV_KEY_UP : UI_EV_KEY_DOWN;
    ev.target_surface_id = target;
    ev.timestamp_ms = timestamp_ms;
    ev.key.keycode = keycode;
    ev.key.modifiers = pipe->modifiers;
    ev.key.is_repeat = (state == KEY_STATE_REPEAT);
    queue_push(pipe, &ev);

    /* Generate character event on key press / repeat */
    if (state == KEY_STATE_PRESS || state == KEY_STATE_REPEAT) {
        uint32_t cp = input_pipeline_translate_key(keycode, pipe->modifiers);
        if (cp != 0) {
            ui_event_t char_ev;
            kmemset(&char_ev, 0, sizeof(char_ev));
            char_ev.type = UI_EV_CHAR;
            char_ev.target_surface_id = target;
            char_ev.timestamp_ms = timestamp_ms;
            char_ev.key.keycode = keycode;
            char_ev.key.codepoint = cp;
            char_ev.key.modifiers = pipe->modifiers;
            char_ev.key.is_repeat = (state == KEY_STATE_REPEAT);
            queue_push(pipe, &char_ev);
            pipe->stats.chars_generated++;
        }
    }

    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_post_mouse_motion(input_pipeline_t *pipe, int32_t dx, int32_t dy, int32_t wheel, uint64_t timestamp_ms) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->stats.events_processed++;
    pipe->stats.mouse_events++;

    pipe->pointer.x += dx;
    pipe->pointer.y += dy;

    /* Clamping to screen boundaries */
    if (pipe->pointer.x < 0) {
        pipe->pointer.x = 0;
    }
    if (pipe->pointer.x >= (int32_t)pipe->screen_width) {
        pipe->pointer.x = (int32_t)pipe->screen_width - 1;
    }
    if (pipe->pointer.y < 0) {
        pipe->pointer.y = 0;
    }
    if (pipe->pointer.y >= (int32_t)pipe->screen_height) {
        pipe->pointer.y = (int32_t)pipe->screen_height - 1;
    }

    /* Target determination */
    uint32_t target = pipe->has_grab ? pipe->grab_surface_id : input_pipeline_hit_test(pipe, pipe->pointer.x, pipe->pointer.y);
    pipe->hover_surface_id = target;

    /* Motion event */
    ui_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = UI_EV_MOUSE_MOVE;
    ev.target_surface_id = target;
    ev.timestamp_ms = timestamp_ms;
    ev.mouse.x = pipe->pointer.x;
    ev.mouse.y = pipe->pointer.y;
    ev.mouse.dx = dx;
    ev.mouse.dy = dy;
    ev.mouse.buttons = pipe->pointer.buttons;
    ev.mouse.modifiers = pipe->modifiers;
    queue_push(pipe, &ev);

    /* Wheel event */
    if (wheel != 0) {
        pipe->pointer.wheel += wheel;
        ui_event_t wheel_ev;
        kmemset(&wheel_ev, 0, sizeof(wheel_ev));
        wheel_ev.type = UI_EV_MOUSE_WHEEL;
        wheel_ev.target_surface_id = target;
        wheel_ev.timestamp_ms = timestamp_ms;
        wheel_ev.mouse.x = pipe->pointer.x;
        wheel_ev.mouse.y = pipe->pointer.y;
        wheel_ev.mouse.wheel_delta = wheel;
        wheel_ev.mouse.buttons = pipe->pointer.buttons;
        wheel_ev.mouse.modifiers = pipe->modifiers;
        queue_push(pipe, &wheel_ev);
    }

    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_post_mouse_button(input_pipeline_t *pipe, uint32_t button, int32_t state, uint64_t timestamp_ms) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    pipe->stats.events_processed++;
    pipe->stats.mouse_events++;

    if (state == KEY_STATE_PRESS) {
        pipe->pointer.buttons |= button;
    } else {
        pipe->pointer.buttons &= ~button;
    }

    uint32_t target = pipe->has_grab ? pipe->grab_surface_id : input_pipeline_hit_test(pipe, pipe->pointer.x, pipe->pointer.y);

    /* Auto-focus on click */
    if (state == KEY_STATE_PRESS && target != 0 && target != pipe->focus_surface_id) {
        if (pipe->focus_surface_id != 0) {
            ui_event_t ev_lost;
            kmemset(&ev_lost, 0, sizeof(ev_lost));
            ev_lost.type = UI_EV_FOCUS_LOST;
            ev_lost.target_surface_id = pipe->focus_surface_id;
            queue_push(pipe, &ev_lost);
        }
        pipe->focus_surface_id = target;
        ui_event_t ev_gained;
        kmemset(&ev_gained, 0, sizeof(ev_gained));
        ev_gained.type = UI_EV_FOCUS_GAINED;
        ev_gained.target_surface_id = target;
        queue_push(pipe, &ev_gained);
    }

    ui_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = (state == KEY_STATE_PRESS) ? UI_EV_MOUSE_DOWN : UI_EV_MOUSE_UP;
    ev.target_surface_id = target;
    ev.timestamp_ms = timestamp_ms;
    ev.mouse.x = pipe->pointer.x;
    ev.mouse.y = pipe->pointer.y;
    ev.mouse.button = button;
    ev.mouse.buttons = pipe->pointer.buttons;
    ev.mouse.modifiers = pipe->modifiers;
    queue_push(pipe, &ev);

    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_process_raw_event(input_pipeline_t *pipe, const input_event_t *raw_ev) {
    if (!pipe || !raw_ev) {
        return -EINVAL;
    }

    switch (raw_ev->type) {
        case INPUT_EV_KEY: {
            if (raw_ev->code >= BTN_MOUSE && raw_ev->code <= BTN_EXTRA) {
                uint32_t btn = MOUSE_BTN_LEFT;
                if (raw_ev->code == BTN_RIGHT) btn = MOUSE_BTN_RIGHT;
                else if (raw_ev->code == BTN_MIDDLE) btn = MOUSE_BTN_MIDDLE;
                else if (raw_ev->code == BTN_SIDE) btn = MOUSE_BTN_SIDE;
                else if (raw_ev->code == BTN_EXTRA) btn = MOUSE_BTN_EXTRA;
                return input_pipeline_post_mouse_button(pipe, btn, raw_ev->value, raw_ev->timestamp_ms);
            }
            return input_pipeline_post_key(pipe, raw_ev->code, raw_ev->value, raw_ev->timestamp_ms);
        }
        case INPUT_EV_REL: {
            if (raw_ev->code == REL_X) {
                return input_pipeline_post_mouse_motion(pipe, raw_ev->value, 0, 0, raw_ev->timestamp_ms);
            } else if (raw_ev->code == REL_Y) {
                return input_pipeline_post_mouse_motion(pipe, 0, raw_ev->value, 0, raw_ev->timestamp_ms);
            } else if (raw_ev->code == REL_WHEEL) {
                return input_pipeline_post_mouse_motion(pipe, 0, 0, raw_ev->value, raw_ev->timestamp_ms);
            }
            return 0;
        }
        default:
            return 0;
    }
}

int input_pipeline_poll_event(input_pipeline_t *pipe, ui_event_t *out_ev) {
    if (!pipe || !out_ev) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    if (pipe->queue_count == 0) {
        spinlock_release(&pipe->lock);
        return -EAGAIN;
    }
    *out_ev = pipe->queue[pipe->queue_head];
    pipe->queue_head = (pipe->queue_head + 1) % INPUT_PIPELINE_QUEUE_CAPACITY;
    pipe->queue_count--;
    spinlock_release(&pipe->lock);
    return 0;
}

int input_pipeline_peek_event(input_pipeline_t *pipe, ui_event_t *out_ev) {
    if (!pipe || !out_ev) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    if (pipe->queue_count == 0) {
        spinlock_release(&pipe->lock);
        return -EAGAIN;
    }
    *out_ev = pipe->queue[pipe->queue_head];
    spinlock_release(&pipe->lock);
    return 0;
}

size_t input_pipeline_pending_events(const input_pipeline_t *pipe) {
    return pipe ? pipe->queue_count : 0;
}

int input_pipeline_get_stats(const input_pipeline_t *pipe, input_pipeline_stats_t *out_stats) {
    if (!pipe || !out_stats) {
        return -EINVAL;
    }
    *out_stats = pipe->stats;
    return 0;
}

int input_pipeline_reset_stats(input_pipeline_t *pipe) {
    if (!pipe) {
        return -EINVAL;
    }
    spinlock_acquire(&pipe->lock);
    kmemset(&pipe->stats, 0, sizeof(pipe->stats));
    spinlock_release(&pipe->lock);
    return 0;
}
