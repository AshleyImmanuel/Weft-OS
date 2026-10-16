#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/input.h"
#include "zefite/drivers/vinput.h"
#include "zefite/device.h"
#include "zefite/errno.h"

/* ========================================================================= */
/* Test 1: Bounded FIFO Ring Buffer Queue Mechanics                          */
/* ========================================================================= */
static void test_input_queue_fifo_and_overflow(void) {
    printf("  [TEST] Bounded FIFO queue operations and overflow handling...\n");

    input_queue_t q;
    input_queue_init(&q);

    assert(input_queue_is_empty(&q) == true);
    assert(input_queue_is_full(&q) == false);
    assert(input_queue_count(&q) == 0);
    assert(input_queue_dropped(&q) == 0);

    /* Popping from empty queue returns -ENOENT */
    input_event_t out_ev;
    int err = input_queue_pop(&q, &out_ev);
    assert(err == -ENOENT);

    err = input_queue_peek(&q, &out_ev);
    assert(err == -ENOENT);

    /* Push up to capacity (64 events) */
    for (size_t i = 0; i < INPUT_QUEUE_CAPACITY; i++) {
        input_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = INPUT_EV_KEY;
        ev.code = (uint16_t)(i + 1);
        ev.value = KEY_STATE_PRESS;
        ev.timestamp_ms = (uint64_t)(1000 + i);

        err = input_queue_push(&q, &ev);
        assert(err == EOK);
        assert(input_queue_count(&q) == i + 1);
    }

    assert(input_queue_is_full(&q) == true);
    assert(input_queue_is_empty(&q) == false);
    assert(input_queue_count(&q) == INPUT_QUEUE_CAPACITY);

    /* Verify overflow handling when queue is full */
    input_event_t overflow_ev;
    memset(&overflow_ev, 0, sizeof(overflow_ev));
    overflow_ev.type = INPUT_EV_KEY;
    overflow_ev.code = 999;
    overflow_ev.value = KEY_STATE_PRESS;

    err = input_queue_push(&q, &overflow_ev);
    assert(err == -ENOSPC);
    assert(input_queue_dropped(&q) == 1);
    assert(q.overflow_flag == true);
    assert(input_queue_count(&q) == INPUT_QUEUE_CAPACITY);

    /* Verify FIFO order during pop */
    for (size_t i = 0; i < INPUT_QUEUE_CAPACITY; i++) {
        /* Peek should reveal front without consuming */
        err = input_queue_peek(&q, &out_ev);
        assert(err == EOK);
        assert(out_ev.code == (uint16_t)(i + 1));
        assert(out_ev.timestamp_ms == (uint64_t)(1000 + i));

        err = input_queue_pop(&q, &out_ev);
        assert(err == EOK);
        assert(out_ev.type == INPUT_EV_KEY);
        assert(out_ev.code == (uint16_t)(i + 1));
        assert(out_ev.value == KEY_STATE_PRESS);
        assert(out_ev.timestamp_ms == (uint64_t)(1000 + i));
    }

    assert(input_queue_is_empty(&q) == true);
    assert(input_queue_count(&q) == 0);

    /* Clear resets all state including dropped count */
    input_queue_clear(&q);
    assert(input_queue_dropped(&q) == 0);
    assert(q.overflow_flag == false);

    printf("    -> Bounded FIFO queue tests passed.\n");
}

/* ========================================================================= */
/* Test 2: Virtual Keyboard Creation and Event Injection                     */
/* ========================================================================= */
static void test_vinput_keyboard_events(void) {
    printf("  [TEST] Virtual keyboard lifecycle and key event streaming...\n");

    vinput_device_t kbd;
    int err = vinput_device_create(&kbd, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE);
    assert(err == EOK);
    assert(kbd.base.dev_id != DEVICE_ID_INVALID);
    assert(kbd.base.dev_class == DEV_CLASS_INPUT);
    assert(kbd.base.status == DEV_STATUS_ONLINE);
    assert(kbd.input_type == VINPUT_TYPE_KEYBOARD);

    /* Inject sequence of key presses and releases */
    err = vinput_inject_key(&kbd, KEY_A, KEY_STATE_PRESS);
    assert(err == EOK);
    err = vinput_inject_key(&kbd, KEY_A, KEY_STATE_RELEASE);
    assert(err == EOK);
    err = vinput_inject_key(&kbd, KEY_ENTER, KEY_STATE_PRESS);
    assert(err == EOK);

    assert(input_queue_count(&kbd.queue) == 3);
    assert(kbd.events_injected == 3);

    /* Poll events one by one */
    input_event_t ev;
    err = vinput_poll_event(&kbd, &ev);
    assert(err == EOK);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_A);
    assert(ev.value == KEY_STATE_PRESS);

    err = vinput_poll_event(&kbd, &ev);
    assert(err == EOK);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_A);
    assert(ev.value == KEY_STATE_RELEASE);

    err = vinput_poll_event(&kbd, &ev);
    assert(err == EOK);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_ENTER);
    assert(ev.value == KEY_STATE_PRESS);

    assert(vinput_poll_event(&kbd, &ev) == -ENOENT);
    assert(kbd.events_read == 3);

    err = vinput_device_destroy(&kbd);
    assert(err == EOK);

    printf("    -> Virtual keyboard lifecycle and key event tests passed.\n");
}

/* ========================================================================= */
/* Test 3: Virtual Mouse Motion, Scroll Wheel, and Button Clicks             */
/* ========================================================================= */
static void test_vinput_mouse_motion_and_buttons(void) {
    printf("  [TEST] Virtual mouse relative motion, buttons, and sync markers...\n");

    vinput_device_t mouse;
    int err = vinput_device_create(&mouse, "mouse0", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE);
    assert(err == EOK);

    /* Inject mouse movement: dx=+15, dy=-20, wheel=+1 */
    err = vinput_inject_mouse_motion(&mouse, 15, -20, 1);
    assert(err == EOK);

    /* Should generate REL_X, REL_Y, REL_WHEEL, and INPUT_EV_SYNC */
    assert(input_queue_count(&mouse.queue) == 4);

    input_event_t events[4];
    for (int i = 0; i < 4; i++) {
        err = vinput_poll_event(&mouse, &events[i]);
        assert(err == EOK);
    }

    assert(events[0].type == INPUT_EV_REL && events[0].code == REL_X && events[0].value == 15);
    assert(events[1].type == INPUT_EV_REL && events[1].code == REL_Y && events[1].value == -20);
    assert(events[2].type == INPUT_EV_REL && events[2].code == REL_WHEEL && events[2].value == 1);
    assert(events[3].type == INPUT_EV_SYNC);

    /* Inject left button press and release */
    err = vinput_inject_mouse_button(&mouse, BTN_LEFT, KEY_STATE_PRESS);
    assert(err == EOK);
    assert((mouse.mouse_buttons_down & 0x01) != 0);

    err = vinput_inject_mouse_button(&mouse, BTN_LEFT, KEY_STATE_RELEASE);
    assert(err == EOK);
    assert((mouse.mouse_buttons_down & 0x01) == 0);

    /* Clean up */
    err = vinput_device_destroy(&mouse);
    assert(err == EOK);

    printf("    -> Virtual mouse tests passed.\n");
}

/* ========================================================================= */
/* Test 4: Device Abstraction Integration (`device_read`)                    */
/* ========================================================================= */
static void test_vinput_device_read_interface(void) {
    printf("  [TEST] Standard device abstraction integration via device_read()...\n");

    vinput_device_t kbd;
    int err = vinput_device_create(&kbd, "kbd_stream", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE);
    assert(err == EOK);

    /* Acquire device through registry lookup */
    device_t* dev = device_acquire_by_name("kbd_stream");
    assert(dev != NULL);
    assert(dev->dev_class == DEV_CLASS_INPUT);

    /* Inject 5 keystrokes */
    for (uint16_t k = KEY_1; k <= KEY_5; k++) {
        vinput_inject_key(&kbd, k, KEY_STATE_PRESS);
    }

    /* Read multiple events into a buffer using device_read */
    input_event_t read_buf[8];
    size_t bytes_read = 0;
    err = device_read(dev, 0, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 5 * sizeof(input_event_t));

    for (size_t i = 0; i < 5; i++) {
        assert(read_buf[i].type == INPUT_EV_KEY);
        assert(read_buf[i].code == KEY_1 + (uint16_t)i);
        assert(read_buf[i].value == KEY_STATE_PRESS);
    }

    /* Subsequent read on empty queue yields 0 bytes */
    err = device_read(dev, 0, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 0);

    /* Device writes are denied (read-only input device) */
    size_t written = 0;
    err = device_write(dev, 0, read_buf, sizeof(input_event_t), &written);
    assert(err == -EROFS);

    /* Test ioctl querying */
    uint32_t queried_type = 0;
    err = device_ioctl(dev, VINPUT_IOCTL_GET_TYPE, &queried_type);
    assert(err == EOK);
    assert(queried_type == VINPUT_TYPE_KEYBOARD);

    device_release(dev);
    err = vinput_device_destroy(&kbd);
    assert(err == EOK);

    printf("    -> Standard device abstraction integration tests passed.\n");
}

/* ========================================================================= */
/* Test 5: PS/2 Keyboard Set 1 Scancode Decoding                             */
/* ========================================================================= */
static void test_vinput_ps2_scancode_decoding(void) {
    printf("  [TEST] PS/2 Set 1 scancode parsing and extended sequences...\n");

    bool in_ext = false;
    input_event_t ev;

    /* Key Press: 'A' (0x1E) */
    int err = ps2_decode_scancode(0x1E, &in_ext, &ev);
    assert(err == EOK);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_A);
    assert(ev.value == KEY_STATE_PRESS);

    /* Key Release: 'A' (0x1E | 0x80 = 0x9E) */
    err = ps2_decode_scancode(0x9E, &in_ext, &ev);
    assert(err == EOK);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_A);
    assert(ev.value == KEY_STATE_RELEASE);

    /* Extended sequence: Arrow UP (0xE0, 0x48) */
    err = ps2_decode_scancode(0xE0, &in_ext, &ev);
    assert(err == -EAGAIN);
    assert(in_ext == true);

    err = ps2_decode_scancode(0x48, &in_ext, &ev);
    assert(err == EOK);
    assert(in_ext == false);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_UP);
    assert(ev.value == KEY_STATE_PRESS);

    /* Extended sequence: Right Super / Windows key release (0xE0, 0xDC = 0x5C | 0x80) */
    err = ps2_decode_scancode(0xE0, &in_ext, &ev);
    assert(err == -EAGAIN);
    assert(in_ext == true);

    err = ps2_decode_scancode(0xDC, &in_ext, &ev);
    assert(err == EOK);
    assert(in_ext == false);
    assert(ev.type == INPUT_EV_KEY);
    assert(ev.code == KEY_RIGHTMETA);
    assert(ev.value == KEY_STATE_RELEASE);

    /* Malformed / unassigned scancode */
    err = ps2_decode_scancode(0x7F, &in_ext, &ev);
    assert(err == -EINVAL);

    printf("    -> PS/2 Set 1 scancode decoding tests passed.\n");
}

/* ========================================================================= */
/* Test 6: PS/2 3-Byte Mouse Packet Decoding                                 */
/* ========================================================================= */
static void test_vinput_ps2_mouse_packet_decoding(void) {
    printf("  [TEST] PS/2 3-byte mouse packet parsing and sign extensions...\n");

    input_event_t out_events[4];
    size_t num_events = 0;

    /* Case 1: Positive X movement (+5), Positive Y movement (+10), Left button pressed
       Byte 0: 0x09 (0000 1001b: Left button = 1, Bit 3 = 1)
       Byte 1: 0x05 (dx = +5)
       Byte 2: 0x0A (dy = +10) */
    uint8_t pkt1[3] = { 0x09, 0x05, 0x0A };
    int err = ps2_decode_mouse_packet(pkt1, out_events, &num_events);
    assert(err == EOK);
    assert(num_events == 4);
    assert(out_events[0].type == INPUT_EV_REL && out_events[0].code == REL_X && out_events[0].value == 5);
    assert(out_events[1].type == INPUT_EV_REL && out_events[1].code == REL_Y && out_events[1].value == 10);
    assert(out_events[2].type == INPUT_EV_KEY && out_events[2].code == BTN_LEFT && out_events[2].value == KEY_STATE_PRESS);
    assert(out_events[3].type == INPUT_EV_SYNC);

    /* Case 2: Negative X movement (-5), Negative Y movement (-8), Right button pressed
       Byte 0: 0x3A (0011 1010b: Right btn = 1, Bit 3 = 1, X sign = 1, Y sign = 1)
       Byte 1: 0xFB (-5 in two's complement)
       Byte 2: 0xF8 (-8 in two's complement) */
    uint8_t pkt2[3] = { 0x3A, 0xFB, 0xF8 };
    err = ps2_decode_mouse_packet(pkt2, out_events, &num_events);
    assert(err == EOK);
    assert(num_events == 4);
    assert(out_events[0].type == INPUT_EV_REL && out_events[0].code == REL_X && out_events[0].value == -5);
    assert(out_events[1].type == INPUT_EV_REL && out_events[1].code == REL_Y && out_events[1].value == -8);
    assert(out_events[2].type == INPUT_EV_KEY && out_events[2].code == BTN_LEFT && out_events[2].value == KEY_STATE_RELEASE);
    assert((out_events[2].flags & 0x02) != 0); /* Right button flag */

    /* Case 3: Missing sync bit (Bit 3 == 0) indicates corrupt stream */
    uint8_t bad_sync[3] = { 0x00, 0x05, 0x05 };
    err = ps2_decode_mouse_packet(bad_sync, out_events, &num_events);
    assert(err == -EILSEQ);

    /* Case 4: Hardware overflow bit set */
    uint8_t overflow_pkt[3] = { 0x48, 0x00, 0x00 }; /* Bit 6 = X overflow */
    err = ps2_decode_mouse_packet(overflow_pkt, out_events, &num_events);
    assert(err == -EOVERFLOW);

    printf("    -> PS/2 mouse packet decoding tests passed.\n");
}

/* ========================================================================= */
/* Test 7: Disconnect, Reconnect, and Hardware Error Lifecycle               */
/* ========================================================================= */
static void test_vinput_disconnect_and_reconnect(void) {
    printf("  [TEST] Device unplug/disconnect, recovery, and fault injection...\n");

    vinput_device_t dev;
    int err = vinput_device_create(&dev, "removable_kbd", VINPUT_TYPE_KEYBOARD, DEV_FLAG_REMOVABLE);
    assert(err == EOK);

    /* Inject event while online */
    err = vinput_inject_key(&dev, KEY_Q, KEY_STATE_PRESS);
    assert(err == EOK);

    /* Simulate device unplug */
    err = vinput_disconnect(&dev);
    assert(err == EOK);
    assert(dev.is_connected == false);
    assert(dev.base.status == DEV_STATUS_OFFLINE);

    /* Injections and reads fail with -ENODEV */
    err = vinput_inject_key(&dev, KEY_W, KEY_STATE_PRESS);
    assert(err == -ENODEV);

    input_event_t ev;
    err = vinput_poll_event(&dev, &ev);
    assert(err == -ENODEV);

    /* Through device_read it also fails with -ENODEV */
    size_t read_bytes = 0;
    err = device_read(&dev.base, 0, &ev, sizeof(ev), &read_bytes);
    assert(err == -ENODEV);

    /* Simulate reconnect */
    err = vinput_reconnect(&dev);
    assert(err == EOK);
    assert(dev.is_connected == true);
    assert(dev.base.status == DEV_STATUS_ONLINE);

    /* Pending events before disconnect are still safely queued */
    err = vinput_poll_event(&dev, &ev);
    assert(err == EOK);
    assert(ev.code == KEY_Q);

    /* Test I/O Error fault mode */
    vinput_set_fault(&dev, VINPUT_FAULT_IO_ERROR);
    err = vinput_inject_key(&dev, KEY_E, KEY_STATE_PRESS);
    assert(err == -EIO);
    err = vinput_poll_event(&dev, &ev);
    assert(err == -EIO);

    /* Test Corrupt fault mode */
    vinput_set_fault(&dev, VINPUT_FAULT_NONE);
    vinput_inject_key(&dev, KEY_R, KEY_STATE_PRESS);
    vinput_set_fault(&dev, VINPUT_FAULT_CORRUPT);

    err = device_read(&dev.base, 0, &ev, sizeof(ev), &read_bytes);
    assert(err == EOK);
    assert(ev.type == 0xFFFF); /* Verified corruption simulation */

    /* Teardown */
    err = vinput_device_destroy(&dev);
    assert(err == EOK);

    printf("    -> Disconnect, recovery, and fault injection tests passed.\n");
}

/* ========================================================================= */
/* Test 8: Multi-Device Concurrency and Isolation                            */
/* ========================================================================= */
static void test_vinput_multi_device_isolation(void) {
    printf("  [TEST] Multi-device concurrency and queue isolation...\n");

    vinput_device_t kbd;
    vinput_device_t mouse;
    vinput_device_t tablet;

    assert(vinput_device_create(&kbd, "sys_kbd", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);
    assert(vinput_device_create(&mouse, "sys_mouse", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE) == EOK);
    assert(vinput_device_create(&tablet, "sys_tablet", VINPUT_TYPE_TABLET, DEV_FLAG_NONE) == EOK);

    /* Inject distinct events into each device */
    vinput_inject_key(&kbd, KEY_ESC, KEY_STATE_PRESS);
    vinput_inject_mouse_motion(&mouse, 50, -50, 0);

    input_event_t tab_ev;
    memset(&tab_ev, 0, sizeof(tab_ev));
    tab_ev.type = INPUT_EV_ABS;
    tab_ev.code = ABS_X;
    tab_ev.value = 1920;
    vinput_inject_event(&tablet, &tab_ev);

    /* Verify kbd receives only its key event */
    input_event_t ev;
    assert(vinput_poll_event(&kbd, &ev) == EOK);
    assert(ev.type == INPUT_EV_KEY && ev.code == KEY_ESC);
    assert(vinput_poll_event(&kbd, &ev) == -ENOENT);

    /* Verify mouse receives only motion */
    assert(vinput_poll_event(&mouse, &ev) == EOK);
    assert(ev.type == INPUT_EV_REL && ev.code == REL_X && ev.value == 50);

    /* Verify tablet receives only absolute coord */
    assert(vinput_poll_event(&tablet, &ev) == EOK);
    assert(ev.type == INPUT_EV_ABS && ev.code == ABS_X && ev.value == 1920);

    assert(vinput_device_destroy(&kbd) == EOK);
    assert(vinput_device_destroy(&mouse) == EOK);
    assert(vinput_device_destroy(&tablet) == EOK);

    printf("    -> Multi-device isolation tests passed.\n");
}

/* ========================================================================= */
/* Main Test Runner                                                          */
/* ========================================================================= */
int main(void) {
    printf("=== Zefite OS Unit Test Suite: Virtual Input Devices (Phase S10) ===\n");

    device_subsystem_init();

    test_input_queue_fifo_and_overflow();
    test_vinput_keyboard_events();
    test_vinput_mouse_motion_and_buttons();
    test_vinput_device_read_interface();
    test_vinput_ps2_scancode_decoding();
    test_vinput_ps2_mouse_packet_decoding();
    test_vinput_disconnect_and_reconnect();
    test_vinput_multi_device_isolation();

    printf("=== All Virtual Input Device (Phase S10) Tests PASSED ===\n");
    return 0;
}
