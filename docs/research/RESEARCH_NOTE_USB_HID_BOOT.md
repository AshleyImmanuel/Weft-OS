# Research Note: USB HID 1.11 Boot Protocol Reports (H21)

- Date: 2026-12-22
- Phase: H21 (`usb_hid_boot` keyboard/mouse report codec)
- Sources:
  - USB Device Class Definition for Human Interface Devices (HID) Version 1.11, Appendix B.1 (Boot Interface Keyboard) and B.2 (Boot Interface Mouse)
  - USB HID Usage Tables 1.4, Section 10 (Keyboard/Keypad Page `0x07`)

## Concepts Used

1. **Boot keyboard report (8 bytes)**: byte 0 modifier bitmask (`LCtrl..RGui`), byte 1 reserved, bytes 2..7 up to six simultaneous Usage Page `0x07` key codes (`0x00` empty, `0x01` ErrorRollOver phantom state).
2. **Boot mouse report (3 bytes, optional 4th wheel byte)**: byte 0 button bitmask (`bit0` Left, `bit1` Right, `bit2` Middle), byte 1 signed X delta (`int8_t`), byte 2 signed Y delta (`int8_t`), optional byte 3 signed wheel delta.

## Independent Design Decision for Zefite

Implement an original freestanding decoder (`usb_hid_boot.h` / `usb_hid_boot.c`) translating Boot Protocol reports into Zefite's existing `input_event_t` / `input_queue_t` contract without duplicating event types or requiring xHCI hardware bring-up. ErrorRollOver (`0x01`) returns `-EOVERFLOW` without altering held state. No external USB/HID driver code copied.
