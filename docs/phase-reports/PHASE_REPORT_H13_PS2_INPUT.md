# Phase Report — H13: PS/2 (i8042) Hardware Input Driver and Desktop Input Pump

- Title: PS/2 (i8042) Keyboard/Mouse Driver and Live Desktop Input Pump
- Date: 2026-12-06
- Branch: `experimental/research-baseline`
- Status: PASS (Host suite `148/148` and QEMU OVMF headless + `-Graphics` boot verified)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64), CMake, Ninja, QEMU + OVMF (`build/qemu-runner`, `build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an x86-64 i8042 PS/2 controller driver (`ps2.h` / `ps2.c`) wired to IRQ1/IRQ12 and `vinput` (`kbd0` / `mouse0`), and add `desktop_session_poll_input()` so hardware and virtual input events route through `input_pipeline_t` into `compositor_t`, `desktop_shell_t`, and `lockscreen_t` and trigger frame presentation on `fb0`.

- `ps2_init_with_ops()` and `ps2_init()` perform bounded i8042 port/status polling, gracefully return `-ENODEV`/`-ETIMEDOUT` when hardware is absent or stuck, configure IRQ1 + IRQ12 + Set 1 translation, enable the auxiliary mouse, and register IRQ handlers.
- `ps2_handle_kbd_byte()` decodes Set 1 and `0xE0` extended scan codes into `kbd0`.
- `ps2_handle_mouse_byte()` synchronizes on byte-0 bit 3 (`0x08`), flips PS/2 `+Y` to screen `+Y`, emits left/right/middle button transitions, and injects `mouse0` events.
- `desktop_session_poll_input()` drains `kbd0` and `mouse0` into `input_pipeline`, dispatches events to `compositor`/`shell` or `lockscreen`, and re-renders `fb0` when events occur.
- `unit_tests_ps2` and `unit_tests_desktop_session` pass, full CTest (`148/148`) passes, and QEMU OVMF boot logs `[PS2] i8042 keyboard (IRQ1) and mouse (IRQ12) initialized`.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/ps2.h`
  - `kernel/drivers/ps2.c`
  - `tests/unit/drivers/test_ps2.c`
  - `docs/phase-reports/PHASE_REPORT_H13_PS2_INPUT.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/ps2.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_ps2`)
  - `kernel/include/zefite/video/desktop_session.h` (declared `desktop_session_poll_input`)
  - `kernel/video/desktop_session.c` (implemented `desktop_session_poll_input`)
  - `kernel/kernel_main.c` (initialized `ps2_init(&g_kbd0, &g_mouse0)` and added `ps2_poll()` + `desktop_session_poll_input()` to idle loop)
  - `tests/unit/video/test_desktop_session.c` (added input pump test)
  - `docs/known-issues.md` (updated display/input note)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` & `cmake --build build -j 4` | 0 | PASS (`zefite_kernel.bin`: `12,514,108` B; `BOOTX64.EFI`: `620,544` B) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`148/148` tests in `23.49` s, including `unit_tests_ps2` and `unit_tests_desktop_session`) |
| `scripts/build_usb_image.ps1` | 0 | PASS (`67,108,864` B, two-build SHA-256 `d0cfa8d6e749b8832747994260b2fae768eb359963e8c530294eee7776a42755`) |
| `scripts/test_qemu_usb.ps1` (headless + `-Graphics`) | 0 | PASS (`[PS2] i8042 keyboard (IRQ1) and mouse (IRQ12) initialized`, `[DESKTOP] Live desktop session rendered (1 frame(s))`, RO disk digest matched) |

## Known Limitations

- Interactive user keystroke/mouse injection inside live QEMU GUI and USB HID boot-protocol keyboard/mouse support remain for future work.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
