# ADR-0111: Disposable Media and Wrong-Target USB Guard (H03)

- Status: Accepted (Physical USB Gated on Owner Authorization)
- Date: 2026-12-06
- Owner: Zefite OS Safety & Tooling
- Related phase and requirements: Phase H03, `kernel/include/zefite/live/usb_guard.h`, `kernel/live/usb_guard.c`

## Context
Writing raw bootable USB images carries severe risk of overwriting an internal OS drive or non-disposable disk if a path or device identifier is mis-specified. Autonomous workflows and test runners must be restricted to disposable image files or disposable VMs unless the owner explicitly authorizes physical USB media.

## Decision drivers
- Fail closed on ambiguous, internal, system/boot, mounted, or mismatched targets.
- Require explicit confirmation token and target identity match before allowing writes.
- Prevent autonomous physical USB writes without explicit owner authorization.

## Options considered
1. **CLI flag warning only**: Rejected; does not prevent accidental raw device overwrites in library or script calls.
2. **Kernel/tooling `usb_guard` policy engine with fail-closed defaults (Chosen)**: Classifies paths conservatively and gates physical USB on `owner_authorized_real_usb`.

## Decision
Implement `usb_guard_policy_init_default()`, `usb_guard_classify_device_path()`, and `usb_guard_evaluate_target()` in `kernel/live/usb_guard.c` and integrate into `tools/mkusb/main.c` and `scripts/test_qemu_usb.ps1`:
- Rejects null descriptors, internal disks, non-removable devices, system/boot disks, mounted partitions, unknown buses, target ID mismatches, capacity overflows (`> 128 GiB` default cap) or underflows, and missing `USB_GUARD_CONFIRM_TOKEN` (`"CONFIRM_DISPOSABLE_TARGET"`).
- Conservative path classifier flags Windows `\\.\PhysicalDrive*` / `\\?\Volume*` and POSIX `/dev/sd*` / `/dev/nvme*` / `/dev/disk*` as non-file system-risk targets.
- Real removable USB writes remain blocked (`USB_GUARD_ERR_NO_OWNER_AUTH`, `-EPERM`) unless `owner_authorized_real_usb == true` (`--allow-real-usb`).

## Consequences
- Positive: Disposable `.img` targets and VM smoke images pass safely while raw OS drives are blocked unconditionally by default.
- Negative: Operators intending to flash real USB hardware must pass both target confirmation and explicit owner authorization.

## Security and failure behavior
- Any violation returns `-EPERM`, `-EBUSY`, `-EINVAL`, or `-ENOSPC` with a structured `usb_guard_decision_t` reason code and zero bytes written.

## Validation plan
- `unit_tests_usb_guard` (`tests/unit/live/test_usb_guard.c`) covering all denial reasons and valid disposable `.img` acceptance.
- `mkzefite_usb` CLI rejection tests on `\\.\PhysicalDrive0` and missing `--confirm-target`.

## Rollback or reconsideration trigger
- Reconsider default `USB_GUARD_DEFAULT_MAX_BYTES` (`128 GiB`) if larger disposable test media is standardized.

## Sources and provenance
- `AGENTS.md` safety rules; `docs/research/USB_BOOT_DESIGN.md` (accessed 2026-12-06).
