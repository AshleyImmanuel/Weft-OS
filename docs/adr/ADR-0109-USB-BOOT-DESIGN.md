# ADR-0109: UEFI GPT+ESP+Ext2 USB Boot Design (H01)

- Status: Proposed (Pending Owner H01 Gate)
- Date: 2026-12-06
- Owner: Zefite OS Architecture
- Related phase and requirements: Phase H01, Stage K USB Live Boot, `ADR-0001`, `docs/research/USB_BOOT_DESIGN.md`

## Context
Zefite OS previously built only a 32 MiB MBR + single Ext2 raw VM disk image (`tools/mkimage`, `kernel/lib/image_builder.c`) booted via QEMU `-kernel`. That layout cannot boot native UEFI firmware (`ADR-0001`) or carry backup partition metadata for live recovery.

## Decision drivers
- Support standard UEFI x86_64 firmware (`\EFI\BOOT\BOOTX64.EFI`) without modifying internal disks.
- Maintain a compact, deterministic image footprint compatible with CI and disposable VMs.
- Comply with freestanding C17 zero-stdlib kernel implementation rules.

## Options considered
1. **MBR-only live image**: Rejected; lacks UEFI ESP and backup partition table redundancy.
2. **GPT + Protective MBR + FAT32/16 ESP + Ext2 Live Root (Chosen)**: Satisfies UEFI v2.10 GPT/ESP contracts, reuses `image_builder_format_ext2`, and supports backup-to-primary GPT recovery.

## Decision
Adopt a dual-partition GPT layout implemented in `kernel/include/zefite/live/{usb_gpt.h,usb_esp.h,live_manifest.h}` and `kernel/live/{usb_gpt.c,usb_esp.c,live_manifest.c}`:
- Default 64 MiB image (`131,072` x 512-byte sectors): LBA 0 Protective MBR (`0xEE`), LBA 1 Primary GPT header, LBA 2..33 Primary GPT entries, LBA 2048..71679 Partition 1 (34 MiB FAT32 ESP holding `/EFI/BOOT/BOOTX64.EFI`, `/EFI/ZEFITE/LIVE.MAN`, `/EFI/ZEFITE/BOOT.CFG`), LBA 71680..131038 Partition 2 (Ext2 Live Root `ZEFITE_LIVE`), LBA 131039..131071 Backup GPT entries and header.
- Compact test images (`>= 16 MiB`) automatically select FAT16 when cluster count is `< 65525`.

## Consequences
- Positive: Native UEFI layout with clean-room IEEE 802.3 CRC32 GPT and FAT16/FAT32 ESP support.
- Negative: Requires explicit owner H01 safety approval and QEMU OVMF / hardware testing before physical USB boot claims.

## Security and failure behavior
- Validates PE32+ EFI headers (`esp_validate_efi_pe32plus`), GPT CRC32, FAT1/FAT2 consistency, and `ZFLM` manifest CRC32 + SHA-256 payload digests.
- Invalid geometry, truncated buffers, or bad magic fail closed with `-EINVAL` or `-EBADMSG`.

## Validation plan
- `unit_tests_usb_gpt_esp` (`tests/unit/live/test_usb_gpt_esp.c`) and `integration_tests_live_usb` (`tests/integration/test_live_usb.c`).
- Owner H01 design safety review gate.

## Rollback or reconsideration trigger
- Reconsider if target UEFI firmware requires ISO9660 El Torito hybrid images or larger ESP allocations.

## Sources and provenance
- UEFI Specification v2.10 (Ch. 5 & 13); Microsoft FATGEN103; `docs/research/USB_BOOT_DESIGN.md` (accessed 2026-12-06). Clean-room C17 implementation.
