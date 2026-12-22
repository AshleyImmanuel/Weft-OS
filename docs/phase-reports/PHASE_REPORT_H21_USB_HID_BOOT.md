# Phase Report: USB HID 1.11 Boot Protocol Report Codec (H21)

Date: 2026-12-22
Branch: `phase/h21-usb-hid-boot` (based on `phase/h20-virtio-modern-caps`)
Scope: Add a clean-room USB HID 1.11 Boot Protocol keyboard (8-byte) and mouse (3-/4-byte) report decoder feeding canonical `input_event_t` events into `input_queue_t`.

## Objective

Display/input previously supported only virtual input (`vinput`) and i8042 PS/2 (`ps2`). H21 implements the reusable USB HID Boot Protocol report decoding layer ahead of future xHCI USB host-controller bring-up.

## Changes

- `kernel/include/zefite/drivers/usb_hid_boot.h` and `kernel/drivers/usb_hid_boot.c`:
  - `usb_hid_usage_to_keycode`: maps Usage Page `0x07` keys (`A–Z`, `0–9`, punctuation, `Enter`/`Esc`/`Backspace`/`Tab`/`Space`, `F1–F12`, navigation/arrows, lock keys) to canonical `KEY_*` constants.
  - `usb_hid_mods_to_flags`: maps modifier byte bits to `MOD_FLAG_*`.
  - `usb_hid_kbd_process_report`: validates non-NULL and `>= 8` bytes, drops `ErrorRollOver` (`0x01`) with `-EOVERFLOW` without altering held state, emits modifier transitions and 6KRO key release/press deltas.
  - `usb_hid_mouse_process_report`: validates non-NULL and `>= 3` bytes, emits `BTN_LEFT`/`BTN_RIGHT`/`BTN_MIDDLE` transitions, nonzero signed `REL_X`/`REL_Y`, and optional 4th-byte `REL_WHEEL`.
- `CMakeLists.txt`: added `kernel/drivers/usb_hid_boot.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`.
- `tests/unit/drivers/CMakeLists.txt` and `tests/unit/drivers/test_usb_hid_boot.c`: registered `unit_tests_usb_hid_boot` (`-Wall -Wextra`).
- `docs/research/RESEARCH_NOTE_USB_HID_BOOT.md` and `docs/known-issues.md`: recorded USB HID 1.11 spec references and updated item 9.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_usb_hid_boot -j8 && ctest --test-dir build/b02 -R unit_tests_usb_hid_boot --output-on-failure` | 0 | PASS (1/1, 0.08 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (152/152, 23.10 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,058,912 B SHA-256 `9169ABF1D36B8520C4054D3ACD36167C855EAADC09EE884F6C8C3BD3738BBF12`; `BOOTX64.EFI` 696,320 B SHA-256 `593FB9A556174A2430608CED3E9A90232838EA7885F2B0094855C3620328769B`; zero warnings) |

## Limits

- Codec only; xHCI controller enumeration and USB interrupt-IN transfers remain unimplemented.
- Boot Protocol reports only (no arbitrary HID report descriptor parsing, no multitouch).

## Next Step

Push branch stack (`H19 -> N13 -> AU01 -> CI02 -> NT05 -> R15 -> H20 -> H21`) for CI QEMU verification, or authorize the next single micro-phase (e.g., modern VirtIO-Blk/Net MMIO transport, or explicit approval for `ADR-0138` P1–P4 / `ADR-0137` Stage 2).
