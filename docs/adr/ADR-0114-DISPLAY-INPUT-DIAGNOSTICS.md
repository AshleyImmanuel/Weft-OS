# ADR-0114: Non-Destructive Display and Input Diagnostics (H06)

- Status: Accepted (Host-Verified; Physical Hardware Unverified)
- Date: 2026-12-06
- Owner: Zefite OS Hardware Enablement
- Related phase and requirements: Phase H06, `kernel/include/zefite/hw/hw_display_input.h`, `kernel/hw/hw_display_input.c`

## Context
Live boot and hardware matrix validation require verifying GPU/framebuffer display geometry and keyboard/mouse input queues without corrupting active desktop modes, dropping silently on overflow, or leaking raw device errors.

## Decision drivers
- Verify 24/32-bpp framebuffer health, double buffering, and MMIO presence non-destructively.
- Validate `vinput` connection state, queue overflow telemetry, and deterministic scancode injection/readback.
- Record structured per-device pass/fail diagnostics and update `hw_matrix` state.

## Options considered
1. **Direct modesetting probe**: Rejected; mutating display timings during diagnostics risks black-screening live sessions.
2. **Read-only framebuffer geometry check + bounded `fb_present_rect` and `vinput` queue diagnostics (Chosen)**: Exercises real render/input paths safely and rejects unsupported pixel formats (`16-bpp`).

## Decision
Implement `hw_display_probe_device()`, `hw_display_run_diag()`, `hw_input_probe_device()`, `hw_input_probe_generic()`, `hw_input_run_diag()`, and `hw_display_input_format_report()` in `kernel/hw/hw_display_input.c`:
- Enforces `24` or `32` bpp (`BGRA8888`) and valid pitch/resolution bounds; refuses `16-bpp` modes.
- Probes `vinput` keyboard (`0x1E` scancode vector) and mouse (3-byte PS/2 decoder) connection and overflow status.
- Logs results into `hw_diag_log` and updates `hw_matrix` per target (`qemu-fb0`, `qemu-vinput-kbd`, `qemu-vinput-mouse`).

## Consequences
- Positive: Clear per-device pass/fail report and explicit refusal of unsupported HDR/VRR/multi-GPU/16-bpp/USB-HID-boot/multitouch features.
- Negative: Physical UEFI GOP/PS2 bare-metal behavior remains `UNVERIFIED` until Tier 3/4 boot runs.

## Security and failure behavior
- Null pointers, disconnected devices, zero-dimension framebuffers, or queue overflows return explicit error codes (`-EINVAL`, `-ENODEV`, `-ENOTSUP`) and mark `passed = false` in `hw_display_input_report_t`.

## Validation plan
- `unit_tests_hw_display_input` (`tests/unit/hw/test_hw_display_input.c`) and `integration_tests_hw_matrix`.

## Rollback or reconsideration trigger
- Revisit when adding native USB HID boot protocol or hardware GPU acceleration drivers.

## Sources and provenance
- `kernel/include/zefite/video/framebuffer.h`; `kernel/include/zefite/drivers/vinput.h`; `docs/testing/HARDWARE_MATRIX.md` (accessed 2026-12-06).
