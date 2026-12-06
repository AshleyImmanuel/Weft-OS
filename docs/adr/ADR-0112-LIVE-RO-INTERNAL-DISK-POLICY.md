# ADR-0112: Live Boot Non-Destructive Read-Only Internal Disk Policy (H04)

- Status: Accepted (Host-Verified; QEMU Smoke Pending)
- Date: 2026-12-06
- Owner: Zefite OS Kernel Storage Policy
- Related phase and requirements: Phase H04, `kernel/include/zefite/live/live_policy.h`, `kernel/live/live_policy.c`

## Context
Booting Zefite OS from live USB media must allow inspection and live operation without ever mutating internal fixed storage devices, partition tables, or host OS filesystems.

## Decision drivers
- Guarantee zero-byte mutation on all internal fixed disks during live boot.
- Enforce read-only flags both at the block device layer (`DEV_FLAG_READONLY`) and VFS mount layer (`VFS_MNT_RDONLY`).
- Provide cryptographic pre/post verification hooks to prove zero mutation in tests.

## Options considered
1. **Rely solely on `VFS_MNT_RDONLY` at mount time**: Rejected; raw block writes could still reach internal disks before or outside VFS mounts.
2. **Dual-layer `live_policy` registry enforcing block RO flags and mount/remount refusal (Chosen)**: Protects internal devices immediately upon discovery and blocks all write/remount-RW paths.

## Decision
Implement `live_policy` (`kernel/live/live_policy.c`):
- `live_policy_activate(state, enforce_ro_internal)` activates non-destructive live mode.
- `live_policy_register_device(state, dev, LIVE_MEDIA_INTERNAL_FIXED)` records up to `LIVE_POLICY_MAX_PROTECTED_DEVS` (`16`) devices and forces `DEV_FLAG_READONLY` on internal disks.
- `live_policy_check_device_write()` rejects writes to protected internal disks with `-EROFS` and increments `blocked_writes` / `total_blocked_writes`.
- `live_policy_validate_mount_flags()` enforces `VFS_MNT_RDONLY` on internal disks, and `live_policy_check_remount()` rejects RW remounts (`-EROFS`).
- `live_policy_snapshot_digest()` computes read-only SHA-256 over the full device for zero-mutation proof.

## Consequences
- Positive: Internal disks remain provably unmodified across live boot and storage probes.
- Negative: Intentional dual-boot installation requires transitioning out of live-RO enforcement under the separate Stage L installer transaction gates (`R01`-`R06`).

## Security and failure behavior
- Attempts to write or remount RW fail closed with `-EROFS` and record audit counters.
- Live USB root mounts also operate read-only in live boot (`LIVE_STATE_MOUNTING_LIVE_ROOT`).

## Validation plan
- `unit_tests_live_policy_and_recovery` (`tests/unit/live/test_live_policy_and_recovery.c`) verifying `-EROFS` on write and remount plus identical pre/post SHA-256 digests.
- `scripts/test_qemu_usb.ps1` dummy internal disk SHA-256 invariance check when `qemu-system-x86_64` is available.

## Rollback or reconsideration trigger
- Reconsider `LIVE_POLICY_MAX_PROTECTED_DEVS` if reference machines exceed 16 internal block devices.

## Sources and provenance
- `kernel/include/zefite/drivers/device.h`; `kernel/include/zefite/fs/vfs.h`; `docs/research/USB_BOOT_DESIGN.md` (accessed 2026-12-06).
