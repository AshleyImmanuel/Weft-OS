#include "zefite/drivers/vinput.h"
#include "zefite/kstring.h"

static int vinput_open(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    vinput_device_t* vdev = (vinput_device_t*)dev;
    if (!vdev->is_connected || vdev->fault_mode == VINPUT_FAULT_DISCONNECT) {
        return -ENODEV;
    }
    if (vdev->fault_mode == VINPUT_FAULT_IO_ERROR) {
        return -EIO;
    }
    return EOK;
}

static int vinput_close(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int vinput_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    (void)offset;
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }

    *bytes_read = 0;
    vinput_device_t* vdev = (vinput_device_t*)dev;

    if (!vdev->is_connected || vdev->fault_mode == VINPUT_FAULT_DISCONNECT) {
        return -ENODEV;
    }
    if (vdev->fault_mode == VINPUT_FAULT_IO_ERROR) {
        return -EIO;
    }

    size_t max_events = count / sizeof(input_event_t);
    if (max_events == 0) {
        return EOK;
    }

    input_event_t* out_buf = (input_event_t*)buf;
    size_t popped = 0;

    while (popped < max_events) {
        int err = input_queue_pop(&vdev->queue, &out_buf[popped]);
        if (err != EOK) {
            break;
        }
        popped++;
    }

    if (popped > 0 && vdev->fault_mode == VINPUT_FAULT_CORRUPT) {
        out_buf[0].type = 0xFFFF;
        out_buf[0].code = 0xFFFF;
        out_buf[0].value = -1;
    }

    *bytes_read = popped * sizeof(input_event_t);
    vdev->events_read += popped;
    return EOK;
}

static int vinput_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    (void)dev;
    (void)offset;
    (void)buf;
    (void)count;
    if (bytes_written) {
        *bytes_written = 0;
    }
    return -EROFS; /* Input event stream is read-only */
}

static int vinput_ioctl(device_t* dev, uint32_t cmd, void* arg) {
    if (!dev) {
        return -EINVAL;
    }
    vinput_device_t* vdev = (vinput_device_t*)dev;

    switch (cmd) {
        case VINPUT_IOCTL_GET_TYPE:
            if (!arg) return -EINVAL;
            *(uint32_t*)arg = (uint32_t)vdev->input_type;
            return EOK;

        case VINPUT_IOCTL_GET_QUEUE_COUNT:
            if (!arg) return -EINVAL;
            *(uint32_t*)arg = (uint32_t)input_queue_count(&vdev->queue);
            return EOK;

        case VINPUT_IOCTL_GET_DROPPED_COUNT:
            if (!arg) return -EINVAL;
            *(uint32_t*)arg = (uint32_t)input_queue_dropped(&vdev->queue);
            return EOK;

        case VINPUT_IOCTL_CLEAR_QUEUE:
            input_queue_clear(&vdev->queue);
            return EOK;

        case VINPUT_IOCTL_SET_FAULT:
            if (!arg) return -EINVAL;
            vdev->fault_mode = (vinput_fault_t)(uintptr_t)arg;
            return EOK;

        case VINPUT_IOCTL_DISCONNECT:
            return vinput_disconnect(vdev);

        case VINPUT_IOCTL_RECONNECT:
            return vinput_reconnect(vdev);

        default:
            return -ENOSYS;
    }
}

static int vinput_flush(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static const device_ops_t g_vinput_ops = {
    .open = vinput_open,
    .close = vinput_close,
    .read = vinput_read,
    .write = vinput_write,
    .ioctl = vinput_ioctl,
    .flush = vinput_flush
};

const device_ops_t* vinput_get_ops(void) {
    return &g_vinput_ops;
}

int vinput_device_create(vinput_device_t* dev, const char* name, vinput_type_t type, uint32_t flags) {
    if (!dev || !name || name[0] == '\0') {
        return -EINVAL;
    }
    if (type < VINPUT_TYPE_KEYBOARD || type > VINPUT_TYPE_TABLET) {
        return -EINVAL;
    }

    kmemset(dev, 0, sizeof(*dev));
    kstrlcpy(dev->base.name, name, DEVICE_NAME_MAX_LEN);
    dev->base.dev_class = DEV_CLASS_INPUT;
    dev->base.flags = flags | DEV_FLAG_VIRTUAL | DEV_FLAG_READONLY;
    dev->base.ops = &g_vinput_ops;

    input_queue_init(&dev->queue);
    dev->input_type = type;
    dev->fault_mode = VINPUT_FAULT_NONE;
    dev->is_connected = true;
    dev->events_injected = 0;
    dev->events_read = 0;
    dev->mouse_buttons_down = 0;
    dev->current_abs_x = 0;
    dev->current_abs_y = 0;

    return device_register(&dev->base);
}

int vinput_device_destroy(vinput_device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    return device_unregister(&dev->base);
}

int vinput_inject_event(vinput_device_t* dev, const input_event_t* ev) {
    if (!dev || !ev) {
        return -EINVAL;
    }
    if (!dev->is_connected || dev->fault_mode == VINPUT_FAULT_DISCONNECT) {
        return -ENODEV;
    }
    if (dev->fault_mode == VINPUT_FAULT_IO_ERROR) {
        return -EIO;
    }
    if (dev->fault_mode == VINPUT_FAULT_OVERFLOW) {
        dev->queue.dropped_count++;
        return -ENOSPC;
    }

    int err = input_queue_push(&dev->queue, ev);
    if (err == EOK) {
        dev->events_injected++;
    }
    return err;
}

int vinput_inject_key(vinput_device_t* dev, uint16_t keycode, int32_t state) {
    if (!dev) {
        return -EINVAL;
    }
    input_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = INPUT_EV_KEY;
    ev.code = keycode;
    ev.value = state;
    ev.timestamp_ms = dev->events_injected + 1;
    return vinput_inject_event(dev, &ev);
}

int vinput_inject_mouse_motion(vinput_device_t* dev, int32_t dx, int32_t dy, int32_t wheel) {
    if (!dev) {
        return -EINVAL;
    }

    uint64_t ts = dev->events_injected + 1;

    if (dx != 0) {
        input_event_t ev_x;
        kmemset(&ev_x, 0, sizeof(ev_x));
        ev_x.type = INPUT_EV_REL;
        ev_x.code = REL_X;
        ev_x.value = dx;
        ev_x.timestamp_ms = ts;
        int err = vinput_inject_event(dev, &ev_x);
        if (err != EOK) return err;
    }

    if (dy != 0) {
        input_event_t ev_y;
        kmemset(&ev_y, 0, sizeof(ev_y));
        ev_y.type = INPUT_EV_REL;
        ev_y.code = REL_Y;
        ev_y.value = dy;
        ev_y.timestamp_ms = ts;
        int err = vinput_inject_event(dev, &ev_y);
        if (err != EOK) return err;
    }

    if (wheel != 0) {
        input_event_t ev_w;
        kmemset(&ev_w, 0, sizeof(ev_w));
        ev_w.type = INPUT_EV_REL;
        ev_w.code = REL_WHEEL;
        ev_w.value = wheel;
        ev_w.timestamp_ms = ts;
        int err = vinput_inject_event(dev, &ev_w);
        if (err != EOK) return err;
    }

    /* Send batch synchronization marker */
    input_event_t ev_sync;
    kmemset(&ev_sync, 0, sizeof(ev_sync));
    ev_sync.type = INPUT_EV_SYNC;
    ev_sync.code = 0;
    ev_sync.value = 0;
    ev_sync.timestamp_ms = ts;
    return vinput_inject_event(dev, &ev_sync);
}

int vinput_inject_mouse_button(vinput_device_t* dev, uint16_t button, int32_t state) {
    if (!dev) {
        return -EINVAL;
    }

    uint32_t btn_bit = 0;
    if (button >= BTN_MOUSE) {
        btn_bit = (1U << ((button - BTN_MOUSE) & 0x1F));
    } else {
        btn_bit = (1U << (button & 0x1F));
    }

    if (state == KEY_STATE_PRESS) {
        dev->mouse_buttons_down |= btn_bit;
    } else if (state == KEY_STATE_RELEASE) {
        dev->mouse_buttons_down &= ~btn_bit;
    }

    input_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = INPUT_EV_KEY;
    ev.code = button;
    ev.value = state;
    ev.timestamp_ms = dev->events_injected + 1;

    int err = vinput_inject_event(dev, &ev);
    if (err != EOK) {
        return err;
    }

    /* Send sync marker */
    input_event_t ev_sync;
    kmemset(&ev_sync, 0, sizeof(ev_sync));
    ev_sync.type = INPUT_EV_SYNC;
    ev_sync.code = 0;
    ev_sync.value = 0;
    ev_sync.timestamp_ms = ev.timestamp_ms;
    return vinput_inject_event(dev, &ev_sync);
}

int vinput_poll_event(vinput_device_t* dev, input_event_t* out_ev) {
    if (!dev || !out_ev) {
        return -EINVAL;
    }
    if (!dev->is_connected || dev->fault_mode == VINPUT_FAULT_DISCONNECT) {
        return -ENODEV;
    }
    if (dev->fault_mode == VINPUT_FAULT_IO_ERROR) {
        return -EIO;
    }

    int err = input_queue_pop(&dev->queue, out_ev);
    if (err == EOK) {
        dev->events_read++;
    }
    return err;
}

int vinput_disconnect(vinput_device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    dev->is_connected = false;
    dev->fault_mode = VINPUT_FAULT_DISCONNECT;
    dev->base.status = DEV_STATUS_OFFLINE;
    return EOK;
}

int vinput_reconnect(vinput_device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    dev->is_connected = true;
    dev->fault_mode = VINPUT_FAULT_NONE;
    dev->base.status = DEV_STATUS_ONLINE;
    return EOK;
}

void vinput_set_fault(vinput_device_t* dev, vinput_fault_t fault) {
    if (dev) {
        dev->fault_mode = fault;
        if (fault == VINPUT_FAULT_DISCONNECT) {
            dev->is_connected = false;
            dev->base.status = DEV_STATUS_OFFLINE;
        } else if (fault == VINPUT_FAULT_NONE) {
            dev->is_connected = true;
            dev->base.status = DEV_STATUS_ONLINE;
        }
    }
}

/* ========================================================================= */
/* PS/2 Scan Code Set 1 Translation Table and Parser                         */
/* ========================================================================= */

static const uint16_t g_ps2_set1_map[128] = {
    [0x00] = KEY_RESERVED,
    [0x01] = KEY_ESC,
    [0x02] = KEY_1,
    [0x03] = KEY_2,
    [0x04] = KEY_3,
    [0x05] = KEY_4,
    [0x06] = KEY_5,
    [0x07] = KEY_6,
    [0x08] = KEY_7,
    [0x09] = KEY_8,
    [0x0A] = KEY_9,
    [0x0B] = KEY_0,
    [0x0C] = KEY_MINUS,
    [0x0D] = KEY_EQUAL,
    [0x0E] = KEY_BACKSPACE,
    [0x0F] = KEY_TAB,
    [0x10] = KEY_Q,
    [0x11] = KEY_W,
    [0x12] = KEY_E,
    [0x13] = KEY_R,
    [0x14] = KEY_T,
    [0x15] = KEY_Y,
    [0x16] = KEY_U,
    [0x17] = KEY_I,
    [0x18] = KEY_O,
    [0x19] = KEY_P,
    [0x1A] = KEY_LEFTBRACE,
    [0x1B] = KEY_RIGHTBRACE,
    [0x1C] = KEY_ENTER,
    [0x1D] = KEY_LEFTCTRL,
    [0x1E] = KEY_A,
    [0x1F] = KEY_S,
    [0x20] = KEY_D,
    [0x21] = KEY_F,
    [0x22] = KEY_G,
    [0x23] = KEY_H,
    [0x24] = KEY_J,
    [0x25] = KEY_K,
    [0x26] = KEY_L,
    [0x27] = KEY_SEMICOLON,
    [0x28] = KEY_APOSTROPHE,
    [0x29] = KEY_GRAVE,
    [0x2A] = KEY_LEFTSHIFT,
    [0x2B] = KEY_BACKSLASH,
    [0x2C] = KEY_Z,
    [0x2D] = KEY_X,
    [0x2E] = KEY_C,
    [0x2F] = KEY_V,
    [0x30] = KEY_B,
    [0x31] = KEY_N,
    [0x32] = KEY_M,
    [0x33] = KEY_COMMA,
    [0x34] = KEY_DOT,
    [0x35] = KEY_SLASH,
    [0x36] = KEY_RIGHTSHIFT,
    [0x37] = KEY_KPASTERISK,
    [0x38] = KEY_LEFTALT,
    [0x39] = KEY_SPACE,
    [0x3A] = KEY_CAPSLOCK,
    [0x3B] = KEY_F1,
    [0x3C] = KEY_F2,
    [0x3D] = KEY_F3,
    [0x3E] = KEY_F4,
    [0x3F] = KEY_F5,
    [0x40] = KEY_F6,
    [0x41] = KEY_F7,
    [0x42] = KEY_F8,
    [0x43] = KEY_F9,
    [0x44] = KEY_F10,
    [0x45] = KEY_NUMLOCK,
    [0x46] = KEY_SCROLLLOCK,
    [0x57] = KEY_F11,
    [0x58] = KEY_F12
};

int ps2_decode_scancode(uint8_t scancode, bool* in_ext, input_event_t* out_ev) {
    if (!in_ext || !out_ev) {
        return -EINVAL;
    }

    if (scancode == 0xE0) {
        *in_ext = true;
        return -EAGAIN;
    }

    bool is_break = (scancode & 0x80) != 0;
    uint8_t base_code = scancode & 0x7F;
    uint16_t mapped_key = KEY_RESERVED;

    if (*in_ext) {
        *in_ext = false;
        switch (base_code) {
            case 0x1C: mapped_key = KEY_ENTER; break;     /* Keypad Enter */
            case 0x1D: mapped_key = KEY_RIGHTCTRL; break;
            case 0x38: mapped_key = KEY_RIGHTALT; break;
            case 0x47: mapped_key = KEY_HOME; break;
            case 0x48: mapped_key = KEY_UP; break;
            case 0x49: mapped_key = KEY_PAGEUP; break;
            case 0x4B: mapped_key = KEY_LEFT; break;
            case 0x4D: mapped_key = KEY_RIGHT; break;
            case 0x4F: mapped_key = KEY_END; break;
            case 0x50: mapped_key = KEY_DOWN; break;
            case 0x51: mapped_key = KEY_PAGEDOWN; break;
            case 0x52: mapped_key = KEY_INSERT; break;
            case 0x53: mapped_key = KEY_DELETE; break;
            case 0x5B: mapped_key = KEY_LEFTMETA; break;  /* Super / Win */
            case 0x5C: mapped_key = KEY_RIGHTMETA; break;
            default:   mapped_key = KEY_RESERVED; break;
        }
    } else {
        mapped_key = g_ps2_set1_map[base_code];
    }

    if (mapped_key == KEY_RESERVED) {
        return -EINVAL;
    }

    kmemset(out_ev, 0, sizeof(*out_ev));
    out_ev->type = INPUT_EV_KEY;
    out_ev->code = mapped_key;
    out_ev->value = is_break ? KEY_STATE_RELEASE : KEY_STATE_PRESS;
    out_ev->timestamp_ms = 0;
    return EOK;
}

int ps2_decode_mouse_packet(const uint8_t packet[3], input_event_t out_events[4], size_t* num_events) {
    if (!packet || !out_events || !num_events) {
        return -EINVAL;
    }

    *num_events = 0;

    /* Bit 3 of byte 0 in standard PS/2 packet must always be 1 */
    if ((packet[0] & 0x08) == 0) {
        return -EILSEQ;
    }

    /* Check for hardware overflow */
    if (packet[0] & 0xC0) {
        return -EOVERFLOW;
    }

    /* Extract 9-bit signed X delta */
    int32_t dx = (int32_t)packet[1];
    if (packet[0] & 0x10) { /* Negative sign bit */
        dx |= (int32_t)0xFFFFFF00;
    }

    /* Extract 9-bit signed Y delta */
    int32_t dy = (int32_t)packet[2];
    if (packet[0] & 0x20) { /* Negative sign bit */
        dy |= (int32_t)0xFFFFFF00;
    }

    size_t count = 0;

    /* Emit X movement if non-zero */
    if (dx != 0) {
        kmemset(&out_events[count], 0, sizeof(input_event_t));
        out_events[count].type = INPUT_EV_REL;
        out_events[count].code = REL_X;
        out_events[count].value = dx;
        count++;
    }

    /* Emit Y movement if non-zero */
    if (dy != 0) {
        kmemset(&out_events[count], 0, sizeof(input_event_t));
        out_events[count].type = INPUT_EV_REL;
        out_events[count].code = REL_Y;
        out_events[count].value = dy;
        count++;
    }

    /* Emit button states */
    uint32_t buttons = packet[0] & 0x07;
    kmemset(&out_events[count], 0, sizeof(input_event_t));
    out_events[count].type = INPUT_EV_KEY;
    out_events[count].code = BTN_LEFT;
    out_events[count].value = (buttons & 0x01) ? KEY_STATE_PRESS : KEY_STATE_RELEASE;
    out_events[count].flags = buttons;
    count++;

    /* Synchronization marker */
    kmemset(&out_events[count], 0, sizeof(input_event_t));
    out_events[count].type = INPUT_EV_SYNC;
    out_events[count].code = 0;
    out_events[count].value = 0;
    count++;

    *num_events = count;
    return EOK;
}
