# Zefite OS Release Security Audit (`SECURITY_AUDIT_R11`)

## 1. Metadata and Scope
- Phase: `R11` (Pre-Release Security Audit)
- Date: `2026-12-06`
- Scope:
  - Kernel & Syscall/IPC boundary (`kernel/core/`, `kernel/mm/`, `kernel/syscall/`, `kernel/arch/x86_64/boundary.c`)
  - Capability Packaging, Signatures, Sandbox & Updater (`kernel/apps/`, `kernel/gp/gp_updater_ui.c`, `kernel/gp/gp_recovery_ui.c`)
  - Live USB & Hardware Safety Boundaries (`kernel/live/`, `kernel/hw/`, `kernel/drivers/hw_probe.c`)
  - Dual-Boot Installer & Boot-Entry Manager (`kernel/installer/`, `kernel/bootmgr/`)
  - Build & Release Tooling (`scripts/package_release.ps1`, `scripts/measure_release_baseline.ps1`)
- Out of Scope / Removed:
  - Cybersecurity Mode (`kernel/cyber/`, `kernel/include/zefite/cyber/`) was removed prior to Stage K/L freeze; zero cybersecurity mode hooks remain in active source or E2E acceptance gates.

---

## 2. Boundary Audit Matrix

| Boundary ID | Subsystem / Contract | Security Invariant Audited | Code & Verification Evidence | Audit Status |
|---|---|---|---|---|
| `SEC-KRN-01` | Syscall & User Pointer Boundary (`uaccess.c`, `boundary.c`, `capability.c`) | Non-canonical/kernel-space user pointers rejected; capability rights required before handle dispatch; no ambient escalation | `unit_tests_syscall_*`, `test_u14_sbx_01_sandbox_isolation` (`app_sandbox_broker_raw_kernel_addr` returns `-EPERM`) | `PASS` (Host Test) |
| `SEC-IPC-01` | IPC Channel & App Envelope (`channel.c`, `app_contract.c`) | Bounded message payloads (`APP_IPC_MAX_PAYLOAD`), magic/checksum validation, no cross-domain memory disclosure | `unit_tests_channel`, `unit_tests_app_contract` | `PASS` (Host Test) |
| `SEC-PKG-01` | Package Signatures & Trust Store (`pkg_signature.c`, `pkg_repo_cache.c`) | Ed25519 manifest + repo metadata signatures required; anti-rollback `min_repo_serial`; SHA-256 payload verification | `test_u14_pkg_01_sig_and_txn_recovery` (`-EACCES` on tampered sig, `-EILSEQ` on tampered payload) | `PASS` (Host Test) |
| `SEC-UPD-01` | Package & Boot Updater (`pkg_txn.c`, `pkg_update.c`, `bootmgr_update.c`) | Atomic write-ahead journal + rollback on fault; dual-boot compatibility blocks touching unrelated OS entries (`-EPERM`) or downgrades without override | `unit_tests_pkg_update`, `unit_tests_bootmgr_update`, `KL-BOOT-01` | `PASS` (Host Test) |
| `SEC-SBX-01` | App Capability Sandbox (`app_sandbox.c`) | Rejects `..` path traversal (`-EPERM`), unauthorized paths (`-EACCES`), raw kernel addresses (`-EPERM`); supports attenuation & sealing | `test_u14_sbx_01_sandbox_isolation` | `PASS` (Host Test) |
| `SEC-AI-01` | Optional AI Pack & Broker (`ai_broker.c`, `kernel/ai/`, `gp_mode.c`) | Strictly optional (`GP_PROFILE_GENERAL_PURPOSE` clean install has `ai_pack_installed == false`); typed allowlist, metachar rejection, secret redaction, confirmation + preview SHA-256 gate | `e2e_tests_stage_i_ai`, `test_u14_aib_01..04`, `KL-NOGATE-01` | `PASS` (Host Test) |
| `SEC-USB-01` | Live USB Guard & RO Internal Policy (`usb_guard.c`, `live_policy.c`) | Raw physical OS disks blocked by default (`-EPERM`); live boot forces `DEV_FLAG_READONLY` on internal disks with SHA-256 zero-mutation proof | `KL-LIVE-01`, `unit_tests_live_*` | `PASS` (Host Test) |
| `SEC-HW-01` | Diagnostic Log Redaction & Storage Guard (`hw_diag_log.c`, `hw_storage_guard.c`) | Credentials (`token=`, `password=`, `psk=`, `secret=`, `api_key=`, `bearer `) scrubbed to `[REDACTED]`; unsafe export paths (`..`, `/dev/`, `/etc/`) rejected; destructive disk writes blocked unless explicitly planned | `KL-HW-01`, `test_hw_matrix` | `PASS` (Host Test) |
| `SEC-INS-01` | Installer Inventory, Backup Gate, Sim & Txn (`disk_inventory.c`, `backup_gate.c`, `part_simulator.c`, `installer_txn.c`) | Ambiguous/corrupt/encrypted (`LUKS`, `BitLocker`, `LVM`, hybrid MBR) layouts refused; never assumes backup without verified digest; simulator enforces `physical_disk_ops == 0`; `ZITX` undo log restores pre-image SHA-256 | `KL-INST-01`, `test_installer_sim` | `PASS` (Host Test) |
| `SEC-BM-01` | Boot-Entry Manager & Uninstall (`bootmgr.c`, `bootmgr_uninstall.c`, `dualboot_matrix.c`) | `protected_external` OS and firmware recovery entries immutable during add/update/uninstall; corrupted ESP catalog refused (`-EILSEQ`); uninstall requires `BOOTMGR_UNINSTALL_CONFIRM_TOKEN`; `ZBMJ` journal rolls back on mid-commit fault | `unit_tests_bootmgr*`, `test_dualboot_matrix`, `KL-BOOT-01` | `PASS` (Host Test) |
| `SEC-REL-01` | Release Packaging & Signing Hygiene (`scripts/package_release.ps1`) | Deterministic SHA-256 manifest + reproducible pinned UTC timestamps; zero autonomous production signing keys in repo or scripts | Script inspection + `VERIFY_RELEASE.md` | `PASS` (Scripted Policy) |

---

## 3. Findings Register (Critical / High / Medium / Low)

| Finding ID | Severity | Area | Description | Status / Disposition |
|---|---|---|---|---|
| `R11-F01` | `HIGH` (Prototype Scope Boundary) | Hardware / Firmware Execution (`kernel/bootmgr/`, `kernel/installer/`, `kernel/hw/`) | Host test harness (`ZEFITE_HOST_TEST=1`) executes all installer, bootmgr, and hardware-guard logic in memory on disposable images; bare-metal UEFI NVRAM variable writes (`Boot####`/`BootOrder`) and physical AHCI/NVMe execution are not yet verified in QEMU OVMF or on physical hardware because `qemu-system-x86_64` is absent on the build host. | `OPEN - BLOCKING FULL BARE-METAL GA` (Acceptable for R14 RC only with explicit `PARTIAL`/`UNVERIFIED` matrix labels and disposable-VM-only scope; blocks physical disk deployment). |
| `R11-F02` | `MEDIUM` | Release Signing (`scripts/package_release.ps1`) | Release artifacts are SHA-256 checksummed without an automated cryptographic signature because production signing keys are intentionally excluded from autonomous agent workflows. | `MITIGATED BY POLICY` (Offline owner signature ceremony required prior to public distribution; documented in `VERIFY_RELEASE.md`). |
| `R11-F03` | `MEDIUM` | Cryptographic Randomness / Host Stubs (`ZEFITE_HOST_TEST`) | Software RAM boundary in host test mode assumes caller-supplied key material and does not provide hardware TPM/HSM sealing. | `DOCUMENTED LIMITATION` (Tracked in `THREAT_MODEL_AI.md` and `docs/known-issues.md`). |
| `R11-F04` | `LOW` | Compiler Warning Hygiene (`kernel/lib/image_builder.c`, `kernel/live/usb_esp.c`) | Minor non-functional compiler warnings (`-Wunused-parameter` in `image_builder.c`, `-Wunused-function` in `usb_esp.c`) observed under `-Wall -Wextra`. Zero warnings in `kernel/bootmgr/*.c` and `kernel/installer/*.c`. | `TRACKED` (Non-security; cleanup deferred to post-RC hygiene pass). |

---

## 4. Release Gate Assessment
- **Critical Defects**: `0`
- **High Defects in Host/Logic Scope**: `0`
- **Open High Scope Constraint (`R11-F01`)**: Physical hardware and QEMU OVMF boot verification remain unexecuted (`BLOCKED` / `UNVERIFIED`). Therefore, Release Candidate (`0.1.0-rc1`) is cleared **strictly as a host-verified software & disposable-image RC** and **NOT** cleared for unattended physical-disk installation or production end-user deployment until Tier 3 (QEMU) and Tier 4 (disposable USB / named hardware) gates pass.
