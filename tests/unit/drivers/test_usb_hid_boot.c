#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/usb_hid_boot.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static void test_usage_mapping(void) {
    TEST_ASSERT(usb_hid_usage_to_keycode(0x04U) == KEY_A);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x1DU) == KEY_Z);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x1EU) == KEY_1);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x27U) == KEY_0);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x28U) == KEY_ENTER);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x29U) == KEY_ESC);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x3AU) == KEY_F1);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x45U) == KEY_F12);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x4FU) == KEY_RIGHT);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x52U) == KEY_UP);
    TEST_ASSERT(usb_hid_usage_to_keycode(0x00U) == KEY_RESERVED);
    TEST_ASSERT(usb_hid_usage_to_keycode(0xFFU) == KEY_RESERVED);
}

static void test_keyboard_deltas_mods_and_rollover(void) {
    usb_hid_kbd_state_t st;
    input_queue_t q;
    usb_hid_kbd_reset(&st);
    input_queue_init(&q);

    /* Reject bad args and short report. */
    uint8_t rpt[8] = {0};
    TEST_ASSERT(usb_hid_kbd_process_report(NULL, rpt, 8U, 1ULL, &q) == -EINVAL);
    TEST_ASSERT(usb_hid_kbd_process_report(&st, NULL, 8U, 1ULL, &q) == -EINVAL);
    TEST_ASSERT(usb_hid_kbd_process_report(&st, rpt, 7U, 1ULL, &q) == -EINVAL);

    /* Press LeftShift + 'A'. */
    rpt[0] = USB_HID_MOD_LSHIFT;
    rpt[2] = 0x04U; /* KEY_A */
    TEST_ASSERT(usb_hid_kbd_process_report(&st, rpt, 8U, 10ULL, &q) == 2);

    input_event_t ev;
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_KEY && ev.code == KEY_LEFTSHIFT && ev.value == KEY_STATE_PRESS);
    TEST_ASSERT((ev.flags & MOD_FLAG_SHIFT) != 0U);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK);
    TEST_ASSERT(ev.type == INPUT_EV_KEY && ev.code == KEY_A && ev.value == KEY_STATE_PRESS);

    /* Identical report produces zero duplicate events. */
    TEST_ASSERT(usb_hid_kbd_process_report(&st, rpt, 8U, 11ULL, &q) == 0);
    TEST_ASSERT(input_queue_is_empty(&q));

    /* Phantom rollover error leaves held state intact and emits nothing. */
    uint8_t err_rpt[8] = { 0, 0, 1, 1, 1, 1, 1, 1 };
    TEST_ASSERT(usb_hid_kbd_process_report(&st, err_rpt, 8U, 12ULL, &q) == -EOVERFLOW);
    TEST_ASSERT(input_queue_is_empty(&q));

    /* Release 'A', press 'B', keep LeftShift held. */
    rpt[2] = 0x05U; /* KEY_B */
    TEST_ASSERT(usb_hid_kbd_process_report(&st, rpt, 8U, 20ULL, &q) == 2);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK);
    TEST_ASSERT(ev.code == KEY_A && ev.value == KEY_STATE_RELEASE);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK);
    TEST_ASSERT(ev.code == KEY_B && ev.value == KEY_STATE_PRESS);

    /* Unknown usage is silently ignored. */
    rpt[3] = 0xFEU;
    TEST_ASSERT(usb_hid_kbd_process_report(&st, rpt, 8U, 21ULL, &q) == 0);
}

static void test_mouse_buttons_deltas_and_wheel(void) {
    usb_hid_mouse_state_t st;
    input_queue_t q;
    usb_hid_mouse_reset(&st);
    input_queue_init(&q);

    uint8_t rpt[4] = { 0 };
    TEST_ASSERT(usb_hid_mouse_process_report(&st, rpt, 2U, 1ULL, &q) == -EINVAL);
    TEST_ASSERT(usb_hid_mouse_process_report(NULL, rpt, 3U, 1ULL, &q) == -EINVAL);

    /* Left press, dx=-5, dy=12, wheel=-1. */
    rpt[0] = USB_HID_MOUSE_BTN_LEFT;
    rpt[1] = (uint8_t)(int8_t)(-5);
    rpt[2] = (uint8_t)(int8_t)(12);
    rpt[3] = (uint8_t)(int8_t)(-1);
    TEST_ASSERT(usb_hid_mouse_process_report(&st, rpt, 4U, 30ULL, &q) == 4);

    input_event_t ev;
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK && ev.type == INPUT_EV_KEY &&
                ev.code == BTN_LEFT && ev.value == KEY_STATE_PRESS);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK && ev.type == INPUT_EV_REL &&
                ev.code == REL_X && ev.value == -5);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK && ev.type == INPUT_EV_REL &&
                ev.code == REL_Y && ev.value == 12);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK && ev.type == INPUT_EV_REL &&
                ev.code == REL_WHEEL && ev.value == -1);

    /* 3-byte release report with zero movement emits only button release. */
    rpt[0] = 0U;
    rpt[1] = 0U;
    rpt[2] = 0U;
    TEST_ASSERT(usb_hid_mouse_process_report(&st, rpt, 3U, 40ULL, &q) == 1);
    TEST_ASSERT(input_queue_pop(&q, &ev) == EOK && ev.code == BTN_LEFT && ev.value == KEY_STATE_RELEASE);
}

int main(void) {
    test_usage_mapping();
    test_keyboard_deltas_mods_and_rollover();
    test_mouse_buttons_deltas_and_wheel();
    printf("unit_tests_usb_hid_boot: all tests passed\n");
    return 0;
}
