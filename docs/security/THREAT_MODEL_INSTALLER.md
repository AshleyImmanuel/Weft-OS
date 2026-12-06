# Zefite OS Dual-Boot Installer Threat Model (`THREAT_MODEL_INSTALLER`)

## 1. Document Metadata and Scope
- Version: 1.0
- Date: 2026-12-06
- Applicable Phases: Phase R (`R01` through `R06`: Installer Threat Model, Read-Only Disk Inventory, Plan Preview, Backup Gate, Image-Only Partition Simulator, Journaled Installer Transaction)
- Governing Rules & Invariants: `AGENTS.md`, `docs/plans/ROADMAP_OVERVIEW.md`
- Core Safety Invariants:
  - Read-only discovery must precede any mutation planning; ambiguous, encrypted, or unrecognized layouts are refused without modifying disk state.
  - Partition simulation executes exclusively on disposable in-memory image buffers (`0` physical disk operations).
  - No installation write may begin without verified backup prerequisites, sufficient contiguous storage, explicit operator confirmation token, design/security approval, and a SHA-256-sealed write-ahead recovery journal.
  - Any injected fault, verification mismatch, or operator cancellation before final commit triggers atomic rollback restoring pre-transaction sectors byte-for-byte.

---

## 2. Protected Assets (`A1`-`A6`)

| Asset ID | Asset Description | Primary Protection Mechanism |
|---|---|---|
| `A1` | Existing host OS partitions and user data volumes | Read-only target inventory (`R02`), unallocated contiguous extent selection (`R03`), strict refusal of overlap/overwrite |
| `A2` | Partition tables (Protective MBR, Primary/Backup GPT headers and arrays, MBR partition entries) | CRC32 and bounds validation (`R02`), pre-write undo sector snapshots (`R06`), atomic rollback |
| `A3` | EFI System Partition (`ESP`) and foreign OS bootloaders/boot entries | Reuse-first non-destructive ESP policy (`R03`), preservation of existing OS boot artifacts (`R07`/`R09`/`R10`) |
| `A4` | Encrypted containers and unrecognized/hybrid disk layouts (LUKS, BitLocker, LVM, hybrid MBR) | Signature and layout ambiguity detectors (`R02`), unconditional refusal (`-EACCES` / `-ENOTSUP` / `-EBADMSG`) |
| `A5` | Installer transaction journal and pre-modification sector undo log | `ZITX` magic (`0x5A495458U`), SHA-256 journal sealing, `crypto_ct_equal` verification, boot/recovery repair (`R06`) |
| `A6` | Backup verification integrity and operator confirmation state | Cryptographic digest comparison (`crypto_ct_equal`), freshness/scope checks (`R04`), exact confirmation token + plan SHA-256 TOCTOU binding (`R06`) |

---

## 3. Trust Boundaries (`T1`-`T5`)

```text
[T1: Raw Block Media] ---> [T2: RO Disk Inventory (R02)] ---> [T3: Plan Preview (R03)] ---> [T4: Backup Gate (R04)] ---> [T5: Simulator / Txn (R05-R06)]
  Unvalidated MBR/GPT,       Read-only callback probe,          Side-effect-free extent      Verified backup digest,      Disposable image buffer,
  foreign OS, encrypted      CRC32 + overlap + magic checks,    & step sizing, sealed        space & freshness checks,    explicit confirm + SHA-256
  or corrupt headers         strict ambiguity refusal           plan_sha256                  verdict_sha256               journaled undo + rollback
```

- `T1 -> T2 (Raw Media -> Read-Only Disk Inventory)`: Raw disk sectors are untrusted binary input. `disk_inventory` reads solely through a read-only block callback (`installer_ro_read_fn`) with zero write capability, validates MBR/GPT bounds, CRC32 checksums, protective MBR consistency, primary/backup GPT parity, and container signatures.
- `T2 -> T3 (Inventory -> Plan Preview)`: `install_preview` consumes a `const installer_disk_inventory_t *` and produces a deterministic `installer_plan_preview_t` sealed with `plan_sha256`, performing zero I/O.
- `T3 -> T4 (Plan Preview -> Backup Gate)`: `backup_gate` never assumes a backup exists; it requires positive verification of backup payload digest (`crypto_ct_equal`), timestamp freshness, required scope flags (partition table + ESP + user data), recovery media check (when configured), and sufficient disk headroom.
- `T4 -> T5 (Gate Verdict -> Partition Simulator & Journaled Transaction)`: `part_simulator` (`R05`) runs strictly on caller-supplied disposable memory buffers with `physical_disk_ops == 0`. `installer_txn` (`R06`) re-verifies `plan_sha256`, `verdict_sha256`, `design_security_approved`, and `INSTALLER_CONFIRM_TOKEN` before recording pre-image sector undo snapshots and sealing the `ZITX` write-ahead journal.

---

## 4. Hazard and Adversary Model (`HAZ-1`-`HAZ-6`)

| Hazard ID | Hazard / Threat Vector | Impact if Unmitigated | Concrete Mitigation |
|---|---|---|---|
| `HAZ-1` | Corrupt, truncated, overlapping, or misaligned partition table (bad GPT CRC32, primary/backup GPT divergence, LBA overflow, hybrid MBR) | Silent corruption of adjacent partitions or unbootable disk | `R02` flags `INSTALLER_HAZARD_*` and sets `ambiguous = true`, `safe_to_target = false`; `R03`/`R06` refuse with `-EBADMSG` or `-EINVAL` |
| `HAZ-2` | Encrypted volume (`LUKS`, `BitLocker`, `LVM2`) or unrecognized filesystem/table misidentified as free space | Irreversible destruction of encrypted user data | `R02` scans volume headers and refuses with `INSTALLER_HAZARD_ENCRYPTED_CONTAINER` / `INSTALLER_HAZARD_UNKNOWN_TABLE` (`-EACCES` / `-ENOTSUP`) |
| `HAZ-3` | ESP destruction, insufficient ESP capacity, or overwriting foreign OS boot files | Loss of existing OS boot path in dual-boot setup | `R03` preserves existing ESP (`INSTALLER_OP_VERIFY_EXISTING_ESP`) and refuses if ESP creation has no space or multiple conflicting ESPs exist |
| `HAZ-4` | Stale, forged, unverified, or missing backup claimed as valid ("implied backup") | User loses data during install with no recovery path | `R04` defaults `backup_verified = false`; passes only when digest matches via `crypto_ct_equal` and freshness/scope gates pass |
| `HAZ-5` | TOCTOU tampering between preview approval and transaction execution, or missing confirmation | Unauthorized or altered disk layout written | `R06` binds `expected_plan_sha256`, `verdict.plan_sha256`, `INSTALLER_CONFIRM_TOKEN`, and `design_security_approved` |
| `HAZ-6` | Mid-operation crash, power loss, I/O error, or cancellation during partition write or boot staging | Half-written GPT/MBR leaving disk unbootable | `R06` captures original 512-byte undo records for every modified LBA in `ZITX` journal before writing; automatic or boot-time `installer_txn_recover` restores exact pre-image bytes |

---

## 5. Mandatory Safety Invariants (`INV-1`-`INV-8`)

1. **`INV-1` (Zero Writes During Discovery & Preview)**: `R02` and `R03` accept only read-only inputs and never invoke write operations.
2. **`INV-2` (Ambiguity Refusal)**: Any disk with hybrid MBR, GPT header/entry CRC32 mismatch, primary/backup GPT mismatch, overlapping partitions, out-of-bounds extents, multiple ESPs, encrypted containers, or unknown partition tables is marked `safe_to_target = false` and refused.
3. **`INV-3` (Contiguous Unallocated Space Only)**: `R03` allocates Zefite partitions strictly from verified unallocated LBA extents aligned to 2048-sector (1 MiB) boundaries; existing partitions are never shrunk or moved automatically.
4. **`INV-4` (No Implied Backup)**: `R04` blocks installation unless a verified backup digest, valid scope coverage, and sufficient space headroom are explicitly proven.
5. **`INV-5` (Zero Physical Disk I/O in Simulator)**: `R05` operates solely on disposable memory buffers; `sim->physical_disk_ops` must remain `0`.
6. **`INV-6` (Explicit Dual-Gate Confirmation)**: `R06` refuses execution unless `design_security_approved == true`, `user_confirmed == true`, `confirm_token` equals `"CONFIRM_ZEFITE_INSTALL"`, and `plan_sha256` matches `expected_plan_sha256` in constant time.
7. **`INV-7` (Write-Ahead Undo Completeness)**: Every LBA modified during an `R06` transaction must first have its pre-image 512-byte sector persisted in the sealed `ZITX` undo log; exceeding undo capacity aborts before any mutation.
8. **`INV-8` (Idempotent Crash Recovery)**: `installer_txn_recover` verifies journal integrity (`ZITX` + SHA-256), restores all undo sectors in reverse order, verifies post-rollback image SHA-256 equals `pre_image_sha256`, and seals the journal as `INSTALLER_TXN_ROLLED_BACK`.

---

## 6. Refusal Error Contract

| Condition | Subsystem | Expected Status Code |
|---|---|---|
| Null pointer, bad sector size, zero size, bad token | `R02`-`R06` | `-EINVAL` |
| Corrupt GPT CRC32, primary/backup GPT mismatch, tampered journal/verdict | `R02`, `R04`, `R06` | `-EBADMSG` |
| Ambiguous layout, hybrid MBR, unknown partition table, encrypted container | `R02`, `R03` | `-ENOTSUP` / `-EACCES` |
| Missing/unverified backup, missing design/security approval, unconfirmed | `R04`, `R06` | `-EACCES` / `-EPERM` |
| Expired backup beyond `max_backup_age_secs` | `R04` | `-ETIMEDOUT` |
| Insufficient contiguous free extent or disk headroom | `R02`, `R03`, `R04` | `-ENOSPC` |
| Read-only simulator target | `R05` | `-EROFS` |
| Injected I/O fault or mid-transaction interruption | `R05`, `R06` | `-EIO` / `-EINTR` |

---

## 7. Recovery Guarantees and Verification Matrix

- **Pre-Transaction State Preservation**: Before sector 0, GPT headers, GPT arrays, or partition headers are modified, `installer_txn` records `pre_image_sha256` and snapshots every target LBA into `journal.undo_sectors`.
- **Automatic vs. Deferred Crash Recovery**:
  - When `auto_recover_on_failure == true`, any fault (`MID_PTABLE_WRITE`, `MID_BOOT_STAGE`, `VERIFY_FAIL`, `USER_CANCEL`) immediately rolls back all undo sectors and asserts `post_image_sha256 == pre_image_sha256`.
  - When `auto_recover_on_failure == false` (simulating sudden power loss), the journal remains in its active in-flight state; calling `installer_txn_recover` verifies the journal digest, replays the undo log, and restores `pre_image_sha256`.
- **Verification Coverage**:
  - `unit_tests_disk_inventory` (`R02`): GPT, MBR, ESP, unknown, hybrid MBR, corrupt CRC, encrypted LUKS/BitLocker refusal.
  - `unit_tests_install_preview` (`R03`): deterministic sizing, ESP reuse vs creation, insufficient space refusal, preview digest stability.
  - `unit_tests_backup_gate` (`R04`): unverified backup block, tampered digest block, expired backup block, headroom check, valid gate pass.
  - `unit_tests_part_simulator` (`R05`): GPT/MBR disposable image partitioning, `physical_disk_ops == 0`, fault injection.
  - `unit_tests_installer_txn` (`R06`): missing confirmation/approval block, TOCTOU plan mismatch block, mid-write interruption + auto rollback, simulated power loss + `installer_txn_recover` byte-identical restoration.
  - `integration_tests_installer_sim` (`R02`-`R06`): end-to-end dual-boot disposable image flow from probe -> preview -> backup gate -> simulation -> interrupted install -> recovery -> clean confirmed install.

---

## 8. Explicit Prototype Limitations

1. **In-Memory Disposable Image Boundary**: In host tests and the current kernel baseline, `R05` and `R06` operate on caller-provided disposable RAM disk images rather than physical AHCI/NVMe hardware controllers.
2. **Firmware NVRAM Boot Variable Persistence**: Actual UEFI `BootOrder` / `Boot####` NVRAM mutation and bootloader payload installation belong to Phase `R07`-`R10` (`kernel/bootmgr/`), consuming the verified partition geometry and transaction primitives defined here.
3. **Partition Resizing Out of Scope**: `R03` and `R05` do not shrink existing NTFS/ext4/APFS filesystems in-place; dual-boot installation requires pre-existing unallocated contiguous space.
