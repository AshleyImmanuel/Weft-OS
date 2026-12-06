#include "zefite/drivers/ps2.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/irq.h"
#include "zefite/timer.h"
#include "zefite/kstring.h"

#define PS2_IO_TIMEOUT    100000U
#define PS2_FLUSH_MAX     64U
#define PS2_POLL_BUDGET   64U

typedef struct ps2_driver_state {
    vinput_device_t *kbd_dev;
    vinput_device_t *mouse_dev;
    ps2_io_ops_t     ops;
    bool             has_ops;
    bool             kbd_ext;
    uint8_t          mouse_pkt[3];
    uint8_t          mouse_cycle;
    uint32_t         mouse_prev_buttons;
    uint64_t         kbd_bytes_rx;
    uint64_t         mouse_bytes_rx;
    uint64_t         mouse_packets_rx;
    bool             initialized;
    bool             mouse_enabled;
} ps2_driver_state_t;

static ps2_driver_state_t g_ps2;

#if !defined(ZEFITE_HOST_TEST)
static uint8_t hw_read_status(void *ctx) {
    (void)ctx;
    return inb(PS2_PORT_STATUS);
}

static uint8_t hw_read_data(void *ctx) {
    (void)ctx;
    return inb(PS2_PORT_DATA);
}

static void hw_write_cmd(void *ctx, uint8_t cmd) {
    (void)ctx;
    outb(PS2_PORT_CMD, cmd);
}

static void hw_write_data(void *ctx, uint8_t data) {
    (void)ctx;
    outb(PS2_PORT_DATA, data);
}

static const ps2_io_ops_t g_hw_ps2_ops = {
    .read_status = hw_read_status,
    .read_data   = hw_read_data,
    .write_cmd   = hw_write_cmd,
    .write_data  = hw_write_data,
    .ctx         = NULL
};
#endif

static int ps2_wait_write(const ps2_io_ops_t *ops) {
    for (uint32_t i = 0; i < PS2_IO_TIMEOUT; i++) {
        if ((ops->read_status(ops->ctx) & PS2_STATUS_IBF) == 0) {
            return EOK;
        }
    }
    return -ETIMEDOUT;
}

static int ps2_wait_read(const ps2_io_ops_t *ops) {
    for (uint32_t i = 0; i < PS2_IO_TIMEOUT; i++) {
        if ((ops->read_status(ops->ctx) & PS2_STATUS_OBF) != 0) {
            return EOK;
        }
    }
    return -ETIMEDOUT;
}

static int ps2_send_cmd(const ps2_io_ops_t *ops, uint8_t cmd) {
    int rc = ps2_wait_write(ops);
    if (rc != EOK) {
        return rc;
    }
    ops->write_cmd(ops->ctx, cmd);
    return EOK;
}

static int ps2_send_data(const ps2_io_ops_t *ops, uint8_t data) {
    int rc = ps2_wait_write(ops);
    if (rc != EOK) {
        return rc;
    }
    ops->write_data(ops->ctx, data);
    return EOK;
}

static int ps2_mouse_cmd(const ps2_io_ops_t *ops, uint8_t cmd) {
    int rc = ps2_send_cmd(ops, PS2_CMD_WRITE_PORT2);
    if (rc != EOK) {
        return rc;
    }
    rc = ps2_send_data(ops, cmd);
    if (rc != EOK) {
        return rc;
    }
    if (ps2_wait_read(ops) == EOK) {
        (void)ops->read_data(ops->ctx);
    }
    return EOK;
}

static void ps2_flush(const ps2_io_ops_t *ops) {
    for (uint32_t i = 0; i < PS2_FLUSH_MAX; i++) {
        if ((ops->read_status(ops->ctx) & PS2_STATUS_OBF) == 0) {
            break;
        }
        (void)ops->read_data(ops->ctx);
    }
}

static void ps2_emit_mouse_button(vinput_device_t *dev, uint32_t prev, uint32_t curr,
                                  uint32_t mask, uint16_t btn_code, uint64_t ts) {
    if ((prev & mask) == (curr & mask)) {
        return;
    }
    input_event_t btn_ev;
    kmemset(&btn_ev, 0, sizeof(btn_ev));
    btn_ev.timestamp_ms = ts;
    btn_ev.type = INPUT_EV_KEY;
    btn_ev.code = btn_code;
    btn_ev.value = (curr & mask) ? KEY_STATE_PRESS : KEY_STATE_RELEASE;
    btn_ev.flags = curr;
    vinput_inject_event(dev, &btn_ev);
}

int ps2_handle_kbd_byte(uint8_t scancode) {
    if (!g_ps2.kbd_dev) {
        return -ENODEV;
    }

    g_ps2.kbd_bytes_rx++;

    input_event_t ev;
    int rc = ps2_decode_scancode(scancode, &g_ps2.kbd_ext, &ev);
    if (rc != EOK) {
        return rc;
    }

    ev.timestamp_ms = timer_get_uptime_ms();
    return vinput_inject_event(g_ps2.kbd_dev, &ev);
}

int ps2_handle_mouse_byte(uint8_t byte) {
    if (!g_ps2.mouse_dev) {
        return -ENODEV;
    }

    g_ps2.mouse_bytes_rx++;

    if (g_ps2.mouse_cycle == 0 && (byte & 0x08U) == 0) {
        /* Resynchronize on missing always-1 bit in PS/2 packet byte 0 */
        return -EILSEQ;
    }

    g_ps2.mouse_pkt[g_ps2.mouse_cycle++] = byte;
    if (g_ps2.mouse_cycle < 3) {
        return -EAGAIN;
    }

    g_ps2.mouse_cycle = 0;

    input_event_t decoded[4];
    size_t num_events = 0;
    int rc = ps2_decode_mouse_packet(g_ps2.mouse_pkt, decoded, &num_events);
    if (rc != EOK) {
        return rc;
    }

    g_ps2.mouse_packets_rx++;
    uint64_t ts = timer_get_uptime_ms();

    for (size_t i = 0; i < num_events; i++) {
        if (decoded[i].type == INPUT_EV_REL) {
            if (decoded[i].code == REL_Y) {
                /* PS/2 +Y is upward; screen coordinates use downward +Y */
                decoded[i].value = -decoded[i].value;
            }
            decoded[i].timestamp_ms = ts;
            vinput_inject_event(g_ps2.mouse_dev, &decoded[i]);
        }
    }

    uint32_t curr_buttons = (uint32_t)(g_ps2.mouse_pkt[0] & 0x07U);
    uint32_t prev_buttons = g_ps2.mouse_prev_buttons;
    ps2_emit_mouse_button(g_ps2.mouse_dev, prev_buttons, curr_buttons, 0x01U, BTN_LEFT, ts);
    ps2_emit_mouse_button(g_ps2.mouse_dev, prev_buttons, curr_buttons, 0x02U, BTN_RIGHT, ts);
    ps2_emit_mouse_button(g_ps2.mouse_dev, prev_buttons, curr_buttons, 0x04U, BTN_MIDDLE, ts);
    g_ps2.mouse_prev_buttons = curr_buttons;

    input_event_t sync_ev;
    kmemset(&sync_ev, 0, sizeof(sync_ev));
    sync_ev.timestamp_ms = ts;
    sync_ev.type = INPUT_EV_SYNC;
    vinput_inject_event(g_ps2.mouse_dev, &sync_ev);

    return EOK;
}

int ps2_poll(void) {
    if (!g_ps2.initialized || !g_ps2.has_ops) {
        return 0;
    }

    int count = 0;
    for (uint32_t i = 0; i < PS2_POLL_BUDGET; i++) {
        uint8_t status = g_ps2.ops.read_status(g_ps2.ops.ctx);
        if (status == 0xFFU || (status & PS2_STATUS_OBF) == 0) {
            break;
        }
        uint8_t data = g_ps2.ops.read_data(g_ps2.ops.ctx);
        if (status & PS2_STATUS_AUX_DATA) {
            (void)ps2_handle_mouse_byte(data);
        } else {
            (void)ps2_handle_kbd_byte(data);
        }
        count++;
    }
    return count;
}

#if !defined(ZEFITE_HOST_TEST)
static void ps2_irq1_handler(const struct interrupt_frame *frame) {
    (void)frame;
    if (!g_ps2.has_ops) {
        return;
    }
    uint8_t status = g_ps2.ops.read_status(g_ps2.ops.ctx);
    if ((status & PS2_STATUS_OBF) != 0 && (status & PS2_STATUS_AUX_DATA) == 0) {
        uint8_t sc = g_ps2.ops.read_data(g_ps2.ops.ctx);
        (void)ps2_handle_kbd_byte(sc);
    }
}

static void ps2_irq12_handler(const struct interrupt_frame *frame) {
    (void)frame;
    if (!g_ps2.has_ops) {
        return;
    }
    uint8_t status = g_ps2.ops.read_status(g_ps2.ops.ctx);
    if ((status & PS2_STATUS_OBF) != 0 && (status & PS2_STATUS_AUX_DATA) != 0) {
        uint8_t byte = g_ps2.ops.read_data(g_ps2.ops.ctx);
        (void)ps2_handle_mouse_byte(byte);
    }
}
#endif

int ps2_init_with_ops(vinput_device_t *kbd_dev, vinput_device_t *mouse_dev, const ps2_io_ops_t *ops) {
    if ((!kbd_dev && !mouse_dev) || !ops ||
        !ops->read_status || !ops->read_data || !ops->write_cmd || !ops->write_data) {
        return -EINVAL;
    }

    ps2_reset_state();
    g_ps2.kbd_dev = kbd_dev;
    g_ps2.mouse_dev = mouse_dev;
    g_ps2.ops = *ops;
    g_ps2.has_ops = true;

    /* 0xFF on status port indicates absent i8042 controller */
    if (ops->read_status(ops->ctx) == 0xFFU) {
        ps2_reset_state();
        return -ENODEV;
    }

    if (ps2_send_cmd(ops, PS2_CMD_DISABLE_PORT1) != EOK) {
        ps2_reset_state();
        return -ETIMEDOUT;
    }
    (void)ps2_send_cmd(ops, PS2_CMD_DISABLE_PORT2);
    ps2_flush(ops);

    uint8_t cfg = 0;
    if (ps2_send_cmd(ops, PS2_CMD_READ_CONFIG) == EOK && ps2_wait_read(ops) == EOK) {
        cfg = ops->read_data(ops->ctx);
    }

    cfg |= PS2_CFG_IRQ1 | PS2_CFG_TRANSLATE;
    cfg &= (uint8_t)~PS2_CFG_PORT1_DISABLE;
    if (mouse_dev) {
        cfg |= PS2_CFG_IRQ12;
        cfg &= (uint8_t)~PS2_CFG_PORT2_DISABLE;
    } else {
        cfg &= (uint8_t)~PS2_CFG_IRQ12;
    }

    if (ps2_send_cmd(ops, PS2_CMD_WRITE_CONFIG) == EOK) {
        (void)ps2_send_data(ops, cfg);
    }

    (void)ps2_send_cmd(ops, PS2_CMD_ENABLE_PORT1);

    if (mouse_dev) {
        if (ps2_send_cmd(ops, PS2_CMD_ENABLE_PORT2) == EOK &&
            ps2_mouse_cmd(ops, PS2_MOUSE_SET_DEFAULTS) == EOK &&
            ps2_mouse_cmd(ops, PS2_MOUSE_ENABLE) == EOK) {
            g_ps2.mouse_enabled = true;
        }
    }

    ps2_flush(ops);
    g_ps2.initialized = true;
    return EOK;
}

int ps2_init(vinput_device_t *kbd_dev, vinput_device_t *mouse_dev) {
#if defined(ZEFITE_HOST_TEST)
    (void)kbd_dev;
    (void)mouse_dev;
    return -ENODEV;
#else
    int rc = ps2_init_with_ops(kbd_dev, mouse_dev, &g_hw_ps2_ops);
    if (rc != EOK) {
        return rc;
    }
    if (kbd_dev) {
        irq_register_handler(PS2_IRQ_KEYBOARD, ps2_irq1_handler);
        irq_enable(PS2_IRQ_KEYBOARD);
    }
    if (mouse_dev && g_ps2.mouse_enabled) {
        irq_register_handler(PS2_IRQ_MOUSE, ps2_irq12_handler);
        irq_enable(PS2_IRQ_MOUSE);
    }
    return EOK;
#endif
}

void ps2_reset_state(void) {
    kmemset(&g_ps2, 0, sizeof(g_ps2));
}

void ps2_get_stats(ps2_stats_t *out_stats) {
    if (!out_stats) {
        return;
    }
    out_stats->kbd_bytes_rx = g_ps2.kbd_bytes_rx;
    out_stats->mouse_bytes_rx = g_ps2.mouse_bytes_rx;
    out_stats->mouse_packets_rx = g_ps2.mouse_packets_rx;
    out_stats->initialized = g_ps2.initialized;
    out_stats->mouse_enabled = g_ps2.mouse_enabled;
}
