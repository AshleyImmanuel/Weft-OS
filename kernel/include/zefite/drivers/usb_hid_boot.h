#ifndef ZEFITE_DRIVERS_USB_HID_BOOT_H
#define ZEFITE_DRIVERS_USB_HID_BOOT_H

#include "zefite/types.h"
#include "zefite/drivers/input.h"

/* USB HID 1.11 Boot Protocol Report Sizes (Appendix B) */
#define USB_HID_BOOT_KBD_REPORT_LEN     8U
#define USB_HID_BOOT_KBD_MAX_KEYS       6U
#define USB_HID_BOOT_MOUSE_MIN_LEN      3U
#define USB_HID_BOOT_MOUSE_WHEEL_LEN    4U

/* USB HID Keyboard Special Usages (Usage Page 0x07) */
#define USB_HID_USAGE_NONE              0x00U
#define USB_HID_USAGE_ERR_ROLLOVER      0x01U

/* Modifier Byte Bits (Report Byte 0) */
#define USB_HID_MOD_LCTRL               (1U << 0)
#define USB_HID_MOD_LSHIFT              (1U << 1)
#define USB_HID_MOD_LALT                (1U << 2)
#define USB_HID_MOD_LGUI                (1U << 3)
#define USB_HID_MOD_RCTRL               (1U << 4)
#define USB_HID_MOD_RSHIFT              (1U << 5)
#define USB_HID_MOD_RALT                (1U << 6)
#define USB_HID_MOD_RGUI                (1U << 7)

/* Mouse Button Byte Bits (Report Byte 0) */
#define USB_HID_MOUSE_BTN_LEFT          (1U << 0)
#define USB_HID_MOUSE_BTN_RIGHT         (1U << 1)
#define USB_HID_MOUSE_BTN_MIDDLE        (1U << 2)

typedef struct usb_hid_kbd_state {
    uint8_t prev_mods;
    uint8_t prev_keys[USB_HID_BOOT_KBD_MAX_KEYS];
    bool    initialized;
} usb_hid_kbd_state_t;

typedef struct usb_hid_mouse_state {
    uint8_t prev_buttons;
    bool    initialized;
} usb_hid_mouse_state_t;

void usb_hid_kbd_reset(usb_hid_kbd_state_t *state);
void usb_hid_mouse_reset(usb_hid_mouse_state_t *state);

/* Map a USB HID Usage Page 0x07 code to a canonical Zefite KEY_* code. */
uint16_t usb_hid_usage_to_keycode(uint8_t usage);

/* Convert a USB HID modifier bitmask into canonical MOD_FLAG_* flags. */
uint32_t usb_hid_mods_to_flags(uint8_t mods);

/* Decode an 8-byte boot keyboard report into press/release input events.
 * Returns count of events pushed (>= 0), -EOVERFLOW on phantom rollover, or -EINVAL. */
int usb_hid_kbd_process_report(usb_hid_kbd_state_t *state,
                               const uint8_t *report,
                               size_t len,
                               uint64_t timestamp_ms,
                               input_queue_t *out_queue);

/* Decode a 3- or 4-byte boot mouse report into button/relative input events.
 * Returns count of events pushed (>= 0), or -EINVAL on bad arguments/short report. */
int usb_hid_mouse_process_report(usb_hid_mouse_state_t *state,
                                 const uint8_t *report,
                                 size_t len,
                                 uint64_t timestamp_ms,
                                 input_queue_t *out_queue);

#endif /* ZEFITE_DRIVERS_USB_HID_BOOT_H */
