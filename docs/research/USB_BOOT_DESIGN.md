# Research Note - USB Live Boot, Non-Destructive Media, and Recovery (H01-H04, H11-H12)

- Phase ID: H01-H04, H11-H12
- Date: 2026-12-06
- Problem statement: Define and implement a clean-room, deterministic, UEFI-bootable USB live media layout, wrong-target USB write guard, non-destructive read-only internal disk policy, and boot/recovery state machine for Zefite OS without touching physical disks.
- Reproduction details / logs: Existing repo builds an MBR + single Ext2 raw VM image (`tools/mkimage`, `kernel/lib/image_builder.c`) and probes only ATA `hda` in `kernel/kernel_main.c`. No GPT/ESP/FAT32 builder, UEFI manifest validator, wrong-target guard, RO internal disk policy, or live recovery workflow existed.

## Sources
| Source/document | URL or identifier | Access date | License notes |
|---|---|---|---|
| UEFI Specification (GPT & EFI System Partition) | UEFI Forum Specification v2.10, Ch. 5 & 13 | 2026-12-06 | Public specification; conceptual study only |
| FAT32 File System Specification | Microsoft FATGEN103 hardware white paper | 2026-12-06 | Public specification; clean-room implementation |
| Zefite OS ADR-0001 | `docs/adr/ADR-0001-BOOT-AND-TOOLCHAIN.md` | 2026-12-06 | Internal repo ADR (UEFI PE32+ handoff) |
| Zefite OS Image Recipe | `docs/research/IMAGE_RECIPE.md` | 2026-12-06 | Internal repo spec (deterministic Ext2) |

## Concepts learned
1. **GPT + Protective MBR**: Sector 0 carries a protective MBR (`0xEE` partition spanning LBA `1..N-1`). Primary GPT header lives at LBA 1 with array at LBA 2..33 (128 entries x 128 bytes); Backup GPT array lives at LBA `N-33..N-2` with Backup GPT header at LBA `N-1`. Both headers and the partition entry array are protected by IEEE 802.3 CRC32.
2. **EFI System Partition (ESP) and FAT Sizing**: UEFI firmware expects an ESP (`C12A7328-F81F-11D2-BA4B-00A0C93EC93B`) formatted with FAT containing `\EFI\BOOT\BOOTX64.EFI`. Per FATGEN103, cluster count strictly selects FAT12 (`<4085`), FAT16 (`4085..65524`), or FAT32 (`>=65525`). Using 512-byte sectors and 1 sector/cluster, a 34 MiB ESP yields `>65525` clusters (true FAT32), while compact test images (e.g., 16 MiB) can use FAT16 cleanly.
3. **Wrong-Target Guard (H03)**: Any image-writing tool or target selector must fail closed unless the target is explicitly identified, disposable or owner-authorized, non-internal, non-system/boot, unmounted, within capacity bounds, and accompanied by an explicit confirmation token.
4. **Non-Destructive Live Boot (H04)**: Booting live media must never mutate internal fixed storage. Internal block devices and child partitions are forced read-only (`DEV_FLAG_READONLY` + `VFS_MNT_RDONLY`), write/remount-RW requests return `-EROFS`, and pre/post cryptographic digests prove zero-byte mutation.
5. **Live Recovery Workflow (H11)**: Corrupt primary GPT can be diagnosed and repaired from a verified backup GPT on disposable media; corrupt ESP, missing `BOOTX64.EFI`, corrupt manifest, or SHA-256 kernel mismatch fail closed into `LIVE_STATE_RECOVERY_MODE` with secret-free diagnostics and safe media recreation guidance.

## Alternatives and trade-offs
- **MBR-only vs GPT + Protective MBR + ESP**: MBR-only works with QEMU `-kernel` direct boot, but cannot boot natively on modern UEFI firmware or provide backup partition metadata for recovery. Choosing GPT + ESP + Ext2 Live Root satisfies ADR-0001 while reusing Zefite's existing deterministic `ext2` builder (`image_builder_format_ext2`).
- **Fixed 64 MiB vs Variable Image Size**: A 64 MiB default image (`34 MiB` FAT32 ESP + `~28 MiB` Ext2 Live Root) satisfies true FAT32 cluster counts while remaining compact for fast CI/VM generation and verification. Smaller sizes (>= 12 MiB) fall back to FAT16 ESP for fast in-memory unit tests.

## Independent Zefite design proposal
All interfaces live under `kernel/include/zefite/live/` with freestanding C17 implementations under `kernel/live/`:
- `usb_gpt.h` / `usb_gpt.c`: Protective MBR, Primary/Backup GPT creation, IEEE CRC32 verification, and Backup-to-Primary GPT recovery.
- `usb_esp.h` / `usb_esp.c`: Clean-room FAT16/FAT32 ESP formatter, `/EFI/BOOT/BOOTX64.EFI` + `/EFI/ZEFITE/{LIVE.MAN,BOOT.CFG}` writer, BPB/FAT consistency validator, and file reader.
- `live_manifest.h` / `live_manifest.c`: `live_usb_manifest_t` (`ZFLM` magic, CRC32, EFI/kernel/root SHA-256 digests, revision, deterministic timestamp), text serializer/parser, and cryptographic payload verification.
- `usb_guard.h` / `usb_guard.c`: Wrong-target USB guard (`usb_guard_evaluate_target`, `usb_guard_classify_device_path`) rejecting internal, system, mounted, unknown-bus, oversized, mismatched, or unauthorized physical targets.
- `live_policy.h` / `live_policy.c`: Non-destructive read-only internal disk policy enforcement (`live_policy_protect_internal_disk`, `live_policy_validate_mount_flags`, `live_policy_check_remount`, `live_policy_snapshot_digest`).
- `live_boot.h` / `live_boot.c`: Live boot & recovery state machine (`live_boot_probe_and_verify`, `live_boot_recover_gpt_from_backup`, `live_boot_format_diagnostics`) and full image builder/verifier (`live_usb_image_create`, `live_usb_image_verify`).

### Layout Diagram (Default 64 MiB Live USB Image, 131,072 sectors x 512 B)
```
LBA 0             : Protective MBR (type 0xEE, signature 0xAA55)
LBA 1             : Primary GPT Header ("EFI PART", CRC32)
LBA 2 .. 33       : Primary GPT Partition Entries (128 x 128 B)
LBA 34 .. 2047    : 1 MiB alignment gap (zeroed)
LBA 2048 .. 71679 : Partition 1 - EFI System Partition (34 MiB FAT32)
                      /EFI/BOOT/BOOTX64.EFI
                      /EFI/ZEFITE/LIVE.MAN
                      /EFI/ZEFITE/BOOT.CFG
LBA 71680 .. 131038: Partition 2 - Zefite Live Root (~29 MiB Ext2, label ZEFITE_LIVE)
                      /boot/kernel.bin, /boot/config.txt, /boot/live.manifest
                      /etc/{hostname,version,os-release}, /bin, /dev, /var, /home
LBA 131039 .. 131070: Backup GPT Partition Entries
LBA 131071        : Backup GPT Header
```

## Tests needed
- **Positive**:
  - Deterministic two-build bit-for-bit SHA-256 match (H02).
  - Full GPT + FAT32 ESP + Ext2 creation and end-to-end verification (H01/H02/H12).
  - Disposable `.img` file target allowed with matching ID + confirmation token (H03).
  - Live boot probes USB media, enforces RO on internal disk, mounts live root RO, reaches `LIVE_STATE_READY`, and preserves 0-byte mutation SHA-256 on internal disk (H04).
- **Negative / Boundary / Recovery**:
  - Wrong-target guard rejects internal disk, non-removable disk, mounted disk, system/boot disk, ID mismatch, missing token, physical USB without owner authorization, and too-small/oversized targets (H03).
  - Internal disk write attempt and RW remount attempt rejected with `-EROFS` / `-EPERM`, blocked counter incremented, backing bytes unchanged (H04).
  - Corrupt Primary GPT detected and recovered from valid Backup GPT on disposable media; corrupt Backup+Primary GPT, missing `BOOTX64.EFI`, corrupt `LIVE.MAN`, or tampered `kernel.bin` transitions cleanly into `LIVE_STATE_RECOVERY_MODE` with diagnostic code and remediation guidance (H11).

## Outcome
- Decision / open question: Proposed independent design ready for H01-H04, H11-H12 implementation; real physical USB burning and QEMU OVMF smoke execution remain gated on owner authorization (H03) and `qemu-system-x86_64` host availability.
- Owner approval required: Yes (H01 design safety review, H03 physical USB gate, H12 milestone freeze).
- No source code copied or adapted into Zefite: YES
