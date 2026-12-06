# ADR-0113: Hardware Compatibility Matrix Registry (H05)

- Status: Accepted (Host-Verified; Physical Targets Unverified)
- Date: 2026-12-06
- Owner: Zefite OS Hardware Enablement
- Related phase and requirements: Phase H05, `kernel/include/zefite/hw/hw_matrix.h`, `docs/testing/HARDWARE_MATRIX.md`

## Context
Zefite OS runs across virtual QEMU environments and future named hardware targets. Claims of hardware support must strictly separate what has been tested from partial, unsupported, or unverified targets.

## Decision drivers
- Prevent overclaiming hardware compatibility across untested devices or architectures.
- Enforce machine-readable status tracking (`TESTED`, `PARTIAL`, `UNSUPPORTED`, `UNVERIFIED`) inside the kernel.
- Keep matrix storage bounded and spinlock-protected in freestanding C17.

## Options considered
1. **Static Markdown table only**: Rejected; kernel drivers and runtime probes could not refuse unsupported devices programmatically.
2. **In-kernel `hw_matrix` registry synchronized with `docs/testing/HARDWARE_MATRIX.md` (Chosen)**: Provides runtime lookup by target ID or PCI vendor/device ID and strict policy return codes.

## Decision
Implement `hw_matrix` (`kernel/hw/hw_matrix.c`) and `hw_probe_run_all()` (`kernel/drivers/hw_probe.c`), paired with `docs/testing/HARDWARE_MATRIX.md`:
- Supports up to `HW_MATRIX_MAX_ENTRIES` (`32`) entries with `hw_support_state_t` (`HW_SUPPORT_UNVERIFIED`, `HW_SUPPORT_TESTED`, `HW_SUPPORT_PARTIAL`, `HW_SUPPORT_UNSUPPORTED`).
- `hw_matrix_check_supported()` returns `EOK` for `TESTED`/`PARTIAL`, `-ENOTSUP` for `UNSUPPORTED`, `-EAGAIN` for `UNVERIFIED`, and `-ENOENT` if unknown.
- Default matrix (`hw_matrix_load_defaults`) explicitly classifies `nvme-pcie` (`0x1B36:0x0010`) and `wifi-generic` (`0x8086:0x2723`) as `UNSUPPORTED`, `qemu-ata-pio`, `acpi-pm-fadt`, `virt-pcm-audio` as `PARTIAL`, and `baremetal-laptop-x64` as `UNVERIFIED`.

## Consequences
- Positive: Kernel subsystems and diagnostic exports share one consistent compatibility truth source.
- Negative: Requires disciplined updates to both `hw_matrix_load_defaults` and `HARDWARE_MATRIX.md` as new targets are tested.

## Security and failure behavior
- Unregistered or unsupported hardware fails closed (`-ENOENT`, `-ENOTSUP`, or `-EAGAIN`) rather than probing arbitrary MMIO/PCI registers unsafely.

## Validation plan
- `unit_tests_hw_matrix` (`tests/unit/hw/test_hw_matrix.c`) and `integration_tests_hw_matrix` (`tests/integration/test_hw_matrix.c`).

## Rollback or reconsideration trigger
- Expand `HW_MATRIX_MAX_ENTRIES` or add dynamic manifest loading if supported target count exceeds 32.

## Sources and provenance
- `docs/testing/HARDWARE_MATRIX.md`; `kernel/include/zefite/hw/hw_matrix.h` (accessed 2026-12-06).
