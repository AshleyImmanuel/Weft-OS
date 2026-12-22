#include "zefite/drivers/usb_hid_boot.h"
#include "zefite/kstring.h"

static const uint16_t g_mod_keycodes[8] = {
    KEY_LEFTCTRL,
    KEY_LEFTSHIFT,
    KEY_LEFTALT,
    KEY_LEFTMETA,
    KEY_RIGHTCTRL,
    KEY_RIGHTSHIFT,
    KEY_RIGHTALT,
    KEY_RIGHTMETA
};

void usb_hid_kbd_reset(usb_hid_kbd_state_t *state) {
    if (state) {
        kmemset(state, 0, sizeof(*state));
        state->initialized = true;
    }
}

void usb_hid_mouse_reset(usb_hid_mouse_state_t *state) {
    if (state) {
        kmemset(state, 0, sizeof(*state));
        state->initialized = true;
    }
}

uint32_t usb_hid_mods_to_flags(uint8_t mods) {
    uint32_t flags = MOD_FLAG_NONE;
    if ((mods & (USB_HID_MOD_LSHIFT | USB_HID_MOD_RSHIFT)) != 0U) {
        flags |= MOD_FLAG_SHIFT;
    }
    if ((mods & (USB_HID_MOD_LCTRL | USB_HID_MOD_RCTRL)) != 0U) {
        flags |= MOD_FLAG_CTRL;
    }
    if ((mods & (USB_HID_MOD_LALT | USB_HID_MOD_RALT)) != 0U) {
        flags |= MOD_FLAG_ALT;
    }
    if ((mods & (USB_HID_MOD_LGUI | USB_HID_MOD_RGUI)) != 0U) {
        flags |= MOD_FLAG_META;
    }
    return flags;
}

uint16_t usb_hid_usage_to_keycode(uint8_t usage) {
    static const uint16_t letters[26] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J,
        KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
        KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
    };
    static const uint16_t digits[10] = {
        KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0
    };
    static const uint16_t fn_keys[12] = {
        KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
        KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12
    };

    if (usage >= 0x04U && usage <= 0x1DU) {
        return letters[usage - 0x04U];
    }
    if (usage >= 0x1EU && usage <= 0x27U) {
        return digits[usage - 0x1EU];
    }
    if (usage >= 0x3AU && usage <= 0x45U) {
        return fn_keys[usage - 0x3AU];
    }

    switch (usage) {
    case 0x28U: return KEY_ENTER;
    case 0x29U: return KEY_ESC;
    case 0x2AU: return KEY_BACKSPACE;
    case 0x2BU: return KEY_TAB;
    case 0x2CU: return KEY_SPACE;
    case 0x2DU: return KEY_MINUS;
    case 0x2EU: return KEY_EQUAL;
    case 0x2FU: return KEY_LEFTBRACE;
    case 0x30U: return KEY_RIGHTBRACE;
    case 0x31U: return KEY_BACKSLASH;
    case 0x33U: return KEY_SEMICOLON;
    case 0x34U: return KEY_APOSTROPHE;
    case 0x35U: return KEY_GRAVE;
    case 0x36U: return KEY_COMMA;
    case 0x37U: return KEY_DOT;
    case 0x38U: return KEY_SLASH;
    case 0x39U: return KEY_CAPSLOCK;
    case 0x47U: return KEY_SCROLLLOCK;
    case 0x49U: return KEY_INSERT;
    case 0x4AU: return KEY_HOME;
    case 0x4BU: return KEY_PAGEUP;
    case 0x4CU: return KEY_DELETE;
    case 0x4DU: return KEY_END;
    case 0x4EU: return KEY_PAGEDOWN;
    case 0x4FU: return KEY_RIGHT;
    case 0x50U: return KEY_LEFT;
    case 0x51U: return KEY_DOWN;
    case 0x52U: return KEY_UP;
    case 0x53U: return KEY_NUMLOCK;
    default:    return KEY_RESERVED;
    }
}

static bool key_list_contains(const uint8_t keys[USB_HID_BOOT_KBD_MAX_KEYS], uint8_t usage) {
    for (size_t i = 0U; i < USB_HID_BOOT_KBD_MAX_KEYS; i++) {
        if (keys[i] == usage) {
            return true;
        }
    }
    return false;
}

static int emit_event(input_queue_t *q, uint64_t ts, uint16_t type,
                      uint16_t code, int32_t value, uint32_t flags) {
    input_event_t ev;
    ev.timestamp_ms = ts;
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ev.flags = flags;
    return input_queue_push(q, &ev);
}

int usb_hid_kbd_process_report(usb_hid_kbd_state_t *state,
                               const uint8_t *report,
                               size_t len,
                               uint64_t timestamp_ms,
                               input_queue_t *out_queue) {
    if (!state || !report || !out_queue || len < USB_HID_BOOT_KBD_REPORT_LEN) {
        return -EINVAL;
    }
    if (!state->initialized) {
        usb_hid_kbd_reset(state);
    }

    const uint8_t mods = report[0];
    const uint8_t *keys = &report[2];

    /* Phantom / rollover error state: ignore report so held keys stay consistent. */
    for (size_t i = 0U; i < USB_HID_BOOT_KBD_MAX_KEYS; i++) {
        if (keys[i] == USB_HID_USAGE_ERR_ROLLOVER) {
            return -EOVERFLOW;
        }
    }

    uint32_t mod_flags = usb_hid_mods_to_flags(mods);
    int pushed = 0;

    /* Modifier transitions. */
    uint8_t mod_diff = (uint8_t)(mods ^ state->prev_mods);
    for (uint8_t bit = 0U; bit < 8U; bit++) {
        if ((mod_diff & (uint8_t)(1U << bit)) != 0U) {
            int32_t val = ((mods & (uint8_t)(1U << bit)) != 0U)
                              ? KEY_STATE_PRESS
                              : KEY_STATE_RELEASE;
            if (emit_event(out_queue, timestamp_ms, INPUT_EV_KEY,
                           g_mod_keycodes[bit], val, mod_flags) == EOK) {
                pushed++;
            }
        }
    }

    /* Key releases (present previously, absent now). */
    for (size_t i = 0U; i < USB_HID_BOOT_KBD_MAX_KEYS; i++) {
        uint8_t u = state->prev_keys[i];
        if (u == USB_HID_USAGE_NONE) {
            continue;
        }
        if (!key_list_contains(keys, u)) {
            uint16_t kc = usb_hid_usage_to_keycode(u);
            if (kc != KEY_RESERVED &&
                emit_event(out_queue, timestamp_ms, INPUT_EV_KEY,
                           kc, KEY_STATE_RELEASE, mod_flags) == EOK) {
                pushed++;
            }
        }
    }

    /* Key presses (present now, absent previously). */
    for (size_t i = 0U; i < USB_HID_BOOT_KBD_MAX_KEYS; i++) {
        uint8_t u = keys[i];
        if (u == USB_HID_USAGE_NONE) {
            continue;
        }
        if (!key_list_contains(state->prev_keys, u)) {
            uint16_t kc = usb_hid_usage_to_keycode(u);
            if (kc != KEY_RESERVED &&
                emit_event(out_queue, timestamp_ms, INPUT_EV_KEY,
                           kc, KEY_STATE_PRESS, mod_flags) == EOK) {
                pushed++;
            }
        }
    }

    state->prev_mods = mods;
    kmemcpy(state->prev_keys, keys, USB_HID_BOOT_KBD_MAX_KEYS);
    return pushed;
}

int usb_hid_mouse_process_report(usb_hid_mouse_state_t *state,
                                 const uint8_t *report,
                                 size_t len,
                                 uint64_t timestamp_ms,
                                 input_queue_t *out_queue) {
    static const uint16_t btn_codes[3] = { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE };

    if (!state || !report || !out_queue || len < USB_HID_BOOT_MOUSE_MIN_LEN) {
        return -EINVAL;
    }
    if (!state->initialized) {
        usb_hid_mouse_reset(state);
    }

    uint8_t buttons = (uint8_t)(report[0] & 0x07U);
    int8_t dx = (int8_t)report[1];
    int8_t dy = (int8_t)report[2];
    int8_t wheel = (len >= USB_HID_BOOT_MOUSE_WHEEL_LEN) ? (int8_t)report[3] : 0;

    int pushed = 0;
    uint8_t diff = (uint8_t)(buttons ^ state->prev_buttons);
    for (uint8_t b = 0U; b < 3U; b++) {
        if ((diff & (uint8_t)(1U << b)) != 0U) {
            int32_t val = ((buttons & (uint8_t)(1U << b)) != 0U)
                              ? KEY_STATE_PRESS
                              : KEY_STATE_RELEASE;
            if (emit_event(out_queue, timestamp_ms, INPUT_EV_KEY,
                           btn_codes[b], val, MOD_FLAG_NONE) == EOK) {
                pushed++;
            }
        }
    }

    if (dx != 0 &&
        emit_event(out_queue, timestamp_ms, INPUT_EV_REL, REL_X, (int32_t)dx, MOD_FLAG_NONE) == EOK) {
        pushed++;
    }
    if (dy != 0 &&
        emit_event(out_queue, timestamp_ms, INPUT_EV_REL, REL_Y, (int32_t)dy, MOD_FLAG_NONE) == EOK) {
        pushed++;
    }
    if (wheel != 0 &&
        emit_event(out_queue, timestamp_ms, INPUT_EV_REL, REL_WHEEL, (int32_t)wheel, MOD_FLAG_NONE) == EOK) {
        pushed++;
    }

    state->prev_buttons = buttons;
    return pushed;
}
