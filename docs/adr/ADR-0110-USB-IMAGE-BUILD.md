# ADR-0110: Deterministic Bootable USB Image Build (H02)

- Status: Accepted (Host-Verified; QEMU Pending)
- Date: 2026-12-06
- Owner: Zefite OS Release & Build
- Related phase and requirements: Phase H02, `ADR-0109`, `tools/mkusb/main.c`, `scripts/build_usb_image.ps1`

## Context
Bootable live USB artifacts must be reproducible bit-for-bit across repeated builds, record exact size, SHA-256 digest, and source revision, and validate cleanly without relying on host-specific timestamps.

## Decision drivers
- Bit-for-bit determinism across independent build runs.
- Cryptographic binding between the generated image, embedded kernel/EFI payloads, and manifest metadata.
- Clean separation from existing `tools/mkimage` VM disk workflow.

## Options considered
1. **Non-deterministic host filesystem image assembly**: Rejected; timestamps and padding prevent bit-comparison.
2. **Dedicated `mkzefite_usb` builder with pinned timestamp and `live_usb_image_create()` (Chosen)**: Produces identical byte streams, verifies payload SHA-256 digests, and emits JSON manifest metadata.

## Decision
Implement `live_usb_image_create()` and `live_usb_image_verify()` in `kernel/live/live_boot.c`, exposed via `tools/mkusb/main.c` (`mkzefite_usb`) and orchestrated by `scripts/build_usb_image.ps1`:
- Pins default deterministic timestamp `LIVE_USB_DETERMINISTIC_TIME` (`1700000000U`), deterministic GUIDs, and zeroed padding.
- Embeds `/EFI/BOOT/BOOTX64.EFI` (supplied or minimal valid PE32+ stub), `/EFI/ZEFITE/LIVE.MAN`, `/EFI/ZEFITE/BOOT.CFG`, and `/boot/kernel.bin` into Ext2 root.
- Runs two consecutive builds and compares SHA-256 digests in `scripts/build_usb_image.ps1`, plus `--verify` structural and cryptographic checks.

## Consequences
- Positive: Reproducible 64 MiB image (`67,108,864` bytes) with deterministic SHA-256 verification.
- Negative: Requires re-running verification whenever embedded kernel or manifest schema changes.

## Security and failure behavior
- `live_usb_image_verify()` checks Protective MBR, Primary/Backup GPT CRC32, ESP BPB/FAT consistency, `ZFLM` manifest CRC32, and SHA-256 digests of `BOOTX64.EFI` and `/boot/kernel.bin`.
- Non-matching two-build hashes fail the build script immediately.

## Validation plan
- `scripts/build_usb_image.ps1` two-build SHA-256 bit-comparison and `mkzefite_usb --verify`.
- `tests/integration/test_live_usb.c` deterministic creation and tamper detection tests.

## Rollback or reconsideration trigger
- Reconsider if kernel binary size exceeds default 29 MiB Ext2 live root capacity (adjust `--size-mb`).

## Sources and provenance
- `docs/research/IMAGE_RECIPE.md`; `docs/research/USB_BOOT_DESIGN.md` (accessed 2026-12-06).
