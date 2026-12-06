# Phase Report — G16: Live Desktop Session Bring-Up

- Title: Live Desktop Session Coordinator (`desktop_session`) and Kernel `fb0` Bring-Up
- Date: 2026-12-06
- Branch: `experimental/research-baseline`
- Status: PASS (Host unit/integration/E2E suite `147/147` and QEMU OVMF headless + `-Graphics` boot verified)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64), CMake, Ninja, QEMU + OVMF (`build/qemu-runner`, `build/qemu-firmware`)

## Objective and Acceptance Criteria

Bind the kernel framebuffer (`fb0`) initialized from UEFI GOP boot information to `input_pipeline_t`, `compositor_t`, `compositor_service_t`, `app_launcher_t`, `desktop_shell_t`, and `lockscreen_t` so graphical boots compose and present a live desktop frame instead of halting with an unrendered framebuffer.

- `desktop_session_init()` validates arguments, initializes the desktop stack, creates a bounded welcome status window, damages the full screen, renders the first frame, and presents it to `fb0`.
- `desktop_session_render_frame()`, `desktop_session_lock()`, and `desktop_session_unlock()` handle normal desktop vs lockscreen overlay presentation and restore full-screen desktop rendering on unlock.
- `kernel_main()` wires `desktop_session` when `fb0` initializes and gracefully skips it in headless mode.
- `unit_tests_desktop_session` passes boundary, render, lock/unlock, and teardown checks.
- Full CTest suite and QEMU OVMF Live USB headless and `-Graphics` boots pass.

## Files Changed

- Added:
  - `kernel/include/zefite/video/desktop_session.h`
  - `kernel/video/desktop_session.c`
  - `tests/unit/video/test_desktop_session.c`
  - `docs/phase-reports/PHASE_REPORT_G16_DESKTOP_SESSION.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/video/desktop_session.c` to `ZEFITE_VIDEO_SOURCES`)
  - `tests/unit/video/CMakeLists.txt` (registered `unit_tests_desktop_session`)
  - `kernel/kernel_main.c` (wired `g_boot_root_status`, `app_registry_init`, and `desktop_session_init`)
  - `docs/known-issues.md` (updated QEMU VGA graphics status)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` & `cmake --build build -j 4` | 0 | PASS (`zefite_kernel.bin`: `12,505,900` B; `BOOTX64.EFI`: `616,960` B) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`147/147` tests passed in `20.91` s, including `unit_tests_desktop_session`) |
| `scripts/build_usb_image.ps1` | 0 | PASS (`67,108,864` B, two-build SHA-256 `dba454d99db2291441370fa951b052b6b265709da5a0a1f054619b5f2a7ba42a`) |
| `scripts/test_qemu_usb.ps1` (headless) | 0 | PASS (`[ZEFITE_KERNEL_BOOT_OK]`, `Boot Info Validated.`, `/etc/version: 0.1.0-live`, RO disk digest matched) |
| `scripts/test_qemu_usb.ps1 -Graphics` | 0 | PASS (`[FB] Framebuffer device fb0 initialized (1280x800, 32 bpp)`, `[DESKTOP] Live desktop session rendered (1 frame(s))`, RO disk digest matched) |

## Known Limitations

- Initial frame composition and lockscreen overlay rendering are verified on `fb0`; hardware PS/2 IRQ1/IRQ12 input routing into `desktop_session.input_pipe`, interactive sign-in, and idle desktop RAM telemetry remain for subsequent modules.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
