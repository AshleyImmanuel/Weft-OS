# ADR-0128: Dual-Boot Disposable VM Compatibility Matrix (R08)

- Status: Accepted (Host Image Matrix PASS; Live QEMU VM UNVERIFIED)
- Date: 2026-12-06
- Owner: Zefite OS Installer & QA
- Related phase and requirements: Phase R08, `kernel/include/zefite/bootmgr/dualboot_matrix.h`, `kernel/bootmgr/dualboot_matrix.c`, `tests/integration/test_dualboot_matrix.c`

## Context
Dual-boot installation must be validated across realistic target scenarios—existing Windows/GPT and Linux/MBR layouts as well as unsupported or hazardous layouts (insufficient space, BitLocker/LUKS/FileVault encryption, hybrid/unknown tables, read-only ESP, non-disposable targets, and mid-commit interruptions).

## Decision drivers
- Refuse every unsupported, encrypted, non-disposable, or under-provisioned target before touching disk/ESP state.
- Prove mid-commit rollback preserves pre-existing OS and firmware recovery entries.
- Restrict autonomous testing strictly to disposable image targets (`is_disposable_image == true`).

## Options considered
1. **Test only happy-path GPT dual-boot**: Rejected; fails to prove safe refusal on encrypted or constrained targets.
2. **Structured `dualboot_matrix` preflight + transaction matrix harness (Chosen)**: Evaluates valid GPT/MBR dual-boot plus all mandatory negative and interruption cases.

## Decision
Implement `dualboot_preflight_validate()` and `dualboot_execute_install_matrix()` in `kernel/bootmgr/dualboot_matrix.c`:
- Refuses non-disposable targets (`-EPERM`), encrypted disks (`BitLocker`, `LUKS`, `FileVault`, unknown encryption -> `-EOPNOTSUPP`), hybrid/unknown partition tables (`-EOPNOTSUPP`), missing ESP (`-ENOENT`), read-only ESP (`-EROFS`), insufficient ESP space (`-ENOSPC`), and insufficient disk space (`-ENOSPC`) with `disk_unmodified = true` and `refused_safely = true`.
- Executes full dual-boot registration on valid disposable GPT (Windows Boot Manager + OEM recovery) and MBR (Linux Boot + OEM recovery) targets and verifies mid-commit rollback on fault injection.

## Consequences
- Positive: Clear, reproducible refusal matrix and zero-mutation guarantee on unsupported layouts.
- Negative: Live QEMU dual-boot OS VM runs remain `UNVERIFIED` until `qemu-system-x86_64` is available.

## Security and failure behavior
- All preflight refusals return prior to modifying `bootmgr_store_t`, ensuring `existing_os_intact` and `recovery_intact` remain `true`.

## Validation plan
- `integration_tests_dualboot_matrix` (`tests/integration/test_dualboot_matrix.c`, 3/3 test groups).

## Rollback or reconsideration trigger
- Add live QEMU OVMF dual-boot image scenarios once QEMU is provisioned on the test runner.

## Sources and provenance
- `docs/testing/RELEASE_CHECKLIST.md` (`RC-L05`); `docs/known-issues.md` (accessed 2026-12-06).
