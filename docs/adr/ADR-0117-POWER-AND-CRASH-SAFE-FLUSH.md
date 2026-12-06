# ADR-0117: Repeatable Power Control, Flush Hooks, and Crash Recovery (H09)

- Status: Accepted (Host-Verified; QEMU/ACPI Port I/O Pending)
- Date: 2026-12-06
- Owner: Zefite OS Platform Reliability
- Related phase and requirements: Phase H09, `kernel/include/zefite/hw/hw_power.h`, `kernel/hw/hw_power.c`

## Context
Clean shutdown and reboot must flush critical caches and journals before signaling ACPI/8042 hardware poweroff/reset, while unexpected power loss or flush failures must be detected on the next boot without corrupting user data.

## Decision drivers
- Execute registered critical flush hooks deterministically before power transition.
- Abort non-forced shutdown/reboot if a critical flush hook fails.
- Detect unclean prior sessions (`RUNNING_DIRTY` or corrupt marker) at boot.

## Options considered
1. **Direct ACPI/8042 port writes without state persistence**: Rejected; cannot guarantee buffer flushing or detect unclean power loss on next boot.
2. **`hw_power` state machine with checksummed `ZFPW` marker and critical flush hooks (Chosen)**: Provides deterministic pre-shutdown flushing, failure abort, and unclean-boot detection.

## Decision
Implement `hw_power` (`kernel/hw/hw_power.c`):
- Persists `hw_power_marker_t` (`HW_POWER_MARKER_MAGIC = 0x5A465057U`, `"ZFPW"`, checksummed) via `hw_power_marker_store_ops_t`.
- `hw_power_boot_check()` flags `last_boot_was_unclean = true` and increments `unclean_recovery_count` if the prior marker was `RUNNING_DIRTY` or invalid, then transitions to `RUNNING_DIRTY`.
- `hw_power_register_flush_hook()` registers up to `16` hooks; `hw_power_request()` runs all active hooks, aborts (`force == false`) if any critical hook fails, writes `CLEAN` / `FLUSHED` marker, and invokes `acpi_shutdown`, `platform_reboot`, or `platform_halt` (`hw_power_default_backend()` provides ACPI `0x604` / 8042 `0x64` freestanding port paths).

## Consequences
- Positive: Repeatable shutdown/reboot sequencing and reliable crash-recovery telemetry.
- Negative: Bare-metal ACPI S5 (`0x604`) / 8042 reset ports are compiled freestanding (`PARTIAL`) and await QEMU/hardware runtime execution.

## Security and failure behavior
- Critical flush failure prevents unsafe power-off unless `force == true`, preserving unwritten state for inspection or recovery.
- Checksum mismatch on `hw_power_marker_t` triggers unclean recovery mode rather than trusting stale counters.

## Validation plan
- `unit_tests_hw_power` (`tests/unit/hw/test_hw_power.c`) verifying clean shutdown/reboot, flush-failure abort, and unclean crash-marker recovery.

## Rollback or reconsideration trigger
- Revisit when adding full ACPI FADT AML table parsing for diverse UEFI laptops.

## Sources and provenance
- `docs/testing/HARDWARE_MATRIX.md`; `kernel/include/zefite/hw/hw_power.h` (accessed 2026-12-06).
