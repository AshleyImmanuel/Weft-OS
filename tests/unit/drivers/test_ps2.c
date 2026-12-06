#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/vinput.h"
#include "zefite/drivers/ps2.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

typedef struct mock_i8042 {
    uint8_t status_queue[32];
    uint8_t data_queue[32];
    size_t  head;
    size_t  tail;
    uint8_t config;
    uint8_t last_cmd;
    bool    absent;
    bool    stuck_ibf;
    bool    expect_mouse_cmd;
} mock_i8042_t;

static void mock_push_rx(mock_i8042_t *m, uint8_t status, uint8_t data) {
    if (m->tail < 32) {
        m->status_queue[m->tail] = status;
        m->data_queue[m->tail] = data;
        m->tail++;
    }
}

static uint8_t mock_read_status(void *ctx) {
    mock_i8042_t *m = (mock_i8042_t *)ctx;
    if (m->absent) {
        return 0xFFU;
    }
    if (m->stuck_ibf) {
        return PS2_STATUS_IBF;
    }
    if (m->head < m->tail) {
        return m->status_queue[m->head];
    }
    return 0x00U;
}

static uint8_t mock_read_data(void *ctx) {
    mock_i8042_t *m = (mock_i8042_t *)ctx;
    if (m->head < m->tail) {
        return m->data_queue[m->head++];
    }
    return 0x00U;
}

static void mock_write_cmd(void *ctx, uint8_t cmd) {
    mock_i8042_t *m = (mock_i8042_t *)ctx;
    m->last_cmd = cmd;
    if (cmd == PS2_CMD_READ_CONFIG) {
        mock_push_rx(m, PS2_STATUS_OBF, m->config);
    } else if (cmd == PS2_CMD_WRITE_PORT2) {
        m->expect_mouse_cmd = true;
    }
}

static void mock_write_data(void *ctx, uint8_t data) {
    mock_i8042_t *m = (mock_i8042_t *)ctx;
    if (m->last_cmd == PS2_CMD_WRITE_CONFIG) {
        m->config = data;
        m->last_cmd = 0;
    } else if (m->expect_mouse_cmd) {
        m->expect_mouse_cmd = false;
        mock_push_rx(m, PS2_STATUS_OBF | PS2_STATUS_AUX_DATA, PS2_ACK);
        (void)data;
    }
}

static void test_ps2_init_errors_and_absent_controller(void) {
    vinput_device_t kbd;
    TEST_ASSERT(vinput_device_create(&kbd, "ps2_kbd_err", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);

    mock_i8042_t m;
    memset(&m, 0, sizeof(m));
    ps2_io_ops_t ops = { mock_read_status, mock_read_data, mock_write_cmd, mock_write_data, &m };

    TEST_ASSERT(ps2_init_with_ops(NULL, NULL, &ops) == -EINVAL);
    TEST_ASSERT(ps2_init_with_ops(&kbd, NULL, NULL) == -EINVAL);

    m.absent = true;
    TEST_ASSERT(ps2_init_with_ops(&kbd, NULL, &ops) == -ENODEV);

    m.absent = false;
    m.stuck_ibf = true;
    TEST_ASSERT(ps2_init_with_ops(&kbd, NULL, &ops) == -ETIMEDOUT);

    vinput_device_destroy(&kbd);
}

static void test_ps2_init_poll_kbd_and_mouse(void) {
    vinput_device_t kbd, mouse;
    TEST_ASSERT(vinput_device_create(&kbd, "ps2_kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vinput_device_create(&mouse, "ps2_mouse0", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE) == EOK);

    mock_i8042_t m;
    memset(&m, 0, sizeof(m));
    m.config = PS2_CFG_PORT1_DISABLE | PS2_CFG_PORT2_DISABLE;
    ps2_io_ops_t ops = { mock_read_status, mock_read_data, mock_write_cmd, mock_write_data, &m };

    TEST_ASSERT(ps2_init_with_ops(&kbd, &mouse, &ops) == EOK);
    TEST_ASSERT((m.config & (PS2_CFG_IRQ1 | PS2_CFG_IRQ12 | PS2_CFG_TRANSLATE)) ==
                (PS2_CFG_IRQ1 | PS2_CFG_IRQ12 | PS2_CFG_TRANSLATE));
    TEST_ASSERT((m.config & (PS2_CFG_PORT1_DISABLE | PS2_CFG_PORT2_DISABLE)) == 0);

    ps2_stats_t stats;
    ps2_get_stats(&stats);
    TEST_ASSERT(stats.initialized);
    TEST_ASSERT(stats.mouse_enabled);

    /* Queue keyboard 'A' press (0x1E), extended Up Arrow (0xE0, 0x48), and an out-of-sync mouse byte + valid packet */
    mock_push_rx(&m, PS2_STATUS_OBF, 0x1E);
    mock_push_rx(&m, PS2_STATUS_OBF, 0xE0);
    mock_push_rx(&m, PS2_STATUS_OBF, 0x48);
    mock_push_rx(&m, PS2_STATUS_OBF | PS2_STATUS_AUX_DATA, 0x00); /* Bad sync bit -> ignored */
    mock_push_rx(&m, PS2_STATUS_OBF | PS2_STATUS_AUX_DATA, 0x09); /* Valid: bit3=1, left btn=1 */
    mock_push_rx(&m, PS2_STATUS_OBF | PS2_STATUS_AUX_DATA, 0x05); /* dx = +5 */
    mock_push_rx(&m, PS2_STATUS_OBF | PS2_STATUS_AUX_DATA, 0x0A); /* PS/2 dy = +10 -> screen -10 */

    int polled = ps2_poll();
    TEST_ASSERT(polled == 7);

    input_event_t ev;
    TEST_ASSERT(vinput_poll_event(&kbd, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_KEY && ev.code == KEY_A && ev.value == KEY_STATE_PRESS);

    TEST_ASSERT(vinput_poll_event(&kbd, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_KEY && ev.code == KEY_UP && ev.value == KEY_STATE_PRESS);

    TEST_ASSERT(vinput_poll_event(&mouse, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_REL && ev.code == REL_X && ev.value == 5);

    TEST_ASSERT(vinput_poll_event(&mouse, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_REL && ev.code == REL_Y && ev.value == -10);

    TEST_ASSERT(vinput_poll_event(&mouse, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_KEY && ev.code == BTN_LEFT && ev.value == KEY_STATE_PRESS);

    TEST_ASSERT(vinput_poll_event(&mouse, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_SYNC);

    ps2_get_stats(&stats);
    TEST_ASSERT(stats.kbd_bytes_rx == 3);
    TEST_ASSERT(stats.mouse_bytes_rx == 4);
    TEST_ASSERT(stats.mouse_packets_rx == 1);

    ps2_reset_state();
    vinput_device_destroy(&mouse);
    vinput_device_destroy(&kbd);
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: PS/2 (i8042) Input Driver ===\n");
    device_subsystem_init();
    test_ps2_init_errors_and_absent_controller();
    test_ps2_init_poll_kbd_and_mouse();
    printf("[PASS] unit_tests_ps2\n");
    return 0;
}
