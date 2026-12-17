# Zefite OS Release Candidate Acceptance Checklist (`RELEASE_CHECKLIST` - Phase R14)

- Candidate Version: `0.1.0-rc1`
- Date: `2026-12-06`
- Classification Rules (Strict Accuracy):
  - `TESTED`: Verified by automated build/test execution observed in this repository.
  - `PARTIAL`: Core logic/freestanding code passes host tests, with hardware/QEMU/runtime step still pending.
  - `UNSUPPORTED`: Explicitly refused by policy or unimplemented by design; documented in `docs/known-issues.md`.
  - `UNVERIFIED`: Not yet executed on the named target environment.

---

## 1. Stage K & Stage L Scenario Acceptance Matrix

| Scenario ID | Phase | Scenario Description | Label | Verification Evidence / Blocker |
|---|---|---|---|---|
| `RC-K01` | `H01`-`H02` | Deterministic 64 MiB UEFI GPT+ESP+Ext2 Live USB image build & 2-build SHA-256 bit-comparison | `TESTED` | `e2e_tests_stage_kl` (`KL-LIVE-01`) + `unit_tests_live_*` |
| `RC-K02` | `H03` | Wrong-target USB guard blocks internal/physical disk (`-EPERM`), allows confirmed disposable image | `TESTED` | `KL-LIVE-01` (`usb_guard_evaluate_target`) |
| `RC-K03` | `H04` | Non-destructive live boot forces `DEV_FLAG_READONLY` on internal disks (0-byte SHA-256 invariance) | `TESTED` | `KL-LIVE-01` (`live_boot_probe_and_verify`) |
| `RC-K04` | `H05`-`H06` | Hardware matrix registry + display (32-bpp BGRA) and input (`vinput`) non-destructive probe | `TESTED` | `KL-HW-01`, `test_hw_matrix` |
| `RC-K05` | `H07` | Single-path Ethernet connect/disconnect/recovery; unsupported Wi-Fi adapter refusal (`-ENOTSUP`) | `TESTED` / `UNSUPPORTED` (Wi-Fi) | `KL-HW-01` (`hw_net_path_connect`) |
| `RC-K06` | `H08` | Read-only storage identification + destructive write refusal without explicit disposable test plan | `TESTED` | `KL-HW-01` (`hw_storage_guarded_write_blocks` returns `-EPERM`) |
| `RC-K07` | `H09`-`H10` | Crash-safe shutdown flushing + dirty-boot recovery + secret-redacted diagnostic bundle export | `TESTED` | `KL-HW-01` (`hw_power_request`, `hw_diag_export_bundle`) |
| `RC-K08` | `H11` | Backup GPT recovery from corrupt primary GPT on disposable live media | `PARTIAL` | `unit_tests_live_boot` (host disposable image); physical USB recovery `UNVERIFIED` |
| `RC-L01` | `R01`-`R02` | Read-only disk inventory probing GPT/MBR/ESP and refusing encrypted/ambiguous/corrupt layouts | `TESTED` | `unit_tests_disk_inventory`, `KL-INST-01` |
| `RC-L02` | `R03`-`R04` | Deterministic side-effect-free install preview + verified backup & space gate enforcement | `TESTED` | `unit_tests_install_preview`, `unit_tests_backup_gate`, `KL-INST-01` |
| `RC-L03` | `R05`-`R06` | Image-only partition simulator (`physical_disk_ops == 0`) + `ZITX` journal crash recovery | `TESTED` | `unit_tests_part_simulator`, `unit_tests_installer_txn`, `test_installer_sim`, `KL-INST-01` |
| `RC-L04` | `R07` | Boot-entry manager adds Zefite primary + recovery preserving existing OS & firmware recovery | `TESTED` | `unit_tests_bootmgr`, `KL-BOOT-01` |
| `RC-L05` | `R08` | Dual-boot disposable VM/image matrix (GPT/MBR pass; low space, BitLocker/LUKS/FileVault, hybrid/unknown, RO ESP refused; mid-commit rollback) | `TESTED` (Host Image) | `tests/integration/test_dualboot_matrix.c` (3/3 suites); live QEMU VM `UNVERIFIED` |
| `RC-L06` | `R09` | Clean Zefite uninstall with explicit confirmation restoring prior OS default & boot order | `TESTED` | `unit_tests_bootmgr_uninstall`, `KL-BOOT-01` |
| `RC-L07` | `R10` | Update compatibility check & safe journaled apply preserving external OS & recovery route | `TESTED` | `unit_tests_bootmgr_update`, `KL-BOOT-01` |
| `RC-L08` | `R11` | Pre-release security boundary audit & cyber-mode removal verification | `TESTED` | `docs/security/SECURITY_AUDIT_R11.md` + `cyber-cleaner` full build/ctest pass |
| `RC-L09` | `R12` | Size accounting and performance baseline | `PARTIAL` | Kernel binary 12,477,228 B, disk image 33,554,432 B, live USB image 67,108,864 B. Guest boot time, clean desktop install size and idle RAM comparison with Windows 11 remain unmeasured. See [product requirements](../requirements/PRODUCT_REQUIREMENTS.md). |
| `RC-L10` | `R13` | Reproducible release archive + SHA-256 manifest + verification docs without autonomous signing keys | `PARTIAL` | `scripts/package_release.ps1` rebuilds the live USB image from the staged payloads and enforces the `mkzefite_usb` boot preflight before archiving; full signed distribution requires offline owner signing ceremony |
| `RC-L11` | `H05`/`H12` | QEMU OVMF / physical USB boot | `PARTIAL` | The rebuilt working-tree image passed USB firmware boot and kernel memory-map handoff under QEMU. The archived RC1 fails preflight. Physical hardware remains untested. [R14 evidence](../phase-reports/PHASE_REPORT_R14.md) |

---

## 2. Unsupported Layouts & Hardware (Explicit Refusal Contract)
- Encrypted OS disks: `BitLocker`, `LUKS`, `FileVault`, `LVM2`, `Linux RAID` -> `UNSUPPORTED` (refused without writes).
- Ambiguous / legacy layouts: Hybrid MBR, multiple ESPs, corrupt GPT CRC, unknown partition tables -> `UNSUPPORTED` (refused without writes).
- Hardware deferred post-RC: PCIe NVMe storage, 802.11 Wi-Fi adapters, AC97/HDA/`virtio-snd` audio codecs, USB HID boot protocol, multitouch, HDR/VRR/multi-GPU -> `UNSUPPORTED` / `PARTIAL`.

---

## 3. Release Candidate Owner Gate (`R14`)
Before promoting `0.1.0-rc1` beyond host-verified RC status:
1. Build the candidate with `scripts/build_usb_image.ps1` and run `scripts/test_qemu_usb.ps1 -OvmfCode <code.fd> -OvmfVars <vars.fd>` with QEMU and a matching OVMF pair. Verify the image inside any replacement release archive against the tested digest. The dual-boot VM scenario requires separate verification.
2. Execute `scripts/measure_release_baseline.ps1 -RunHostBaselineTests -IncludeQemu` to record repeated VM boot and host timing baselines.
3. Run `scripts/package_release.ps1` and perform offline owner cryptographic signing of `SHA256SUMS.txt` and `zefite-os-v0.1.0-rc1-x86_64.zip`.
4. Explicit owner sign-off required before any physical USB media write or physical dual-boot hardware trial.
