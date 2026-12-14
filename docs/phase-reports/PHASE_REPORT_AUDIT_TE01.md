# TE01 — evidence hierarchy, host-stub audit, and the CI register-observation gate

14 December 2026. Baseline `4c14e61` on `phase/e04-nt03-nt04-net-expiry`. This micro-phase implements the [TE01](../../audit/FINDINGS.md#te01--architectural-gap--high) proposed action: keep host coverage, add an independent post-boot observation to the QEMU acceptance harness, and audit every mocked production path.

## Change

- **CI register-observation gate** ([ci.yml](../../.github/workflows/ci.yml), `kernel-uefi-mingw-cross` job): after the headless and VGA boot steps, CI runs the committed observer — `python3 audit/observe_boot.py "$(command -v qemu-system-x86_64)" /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_VARS_4M.fd build/zefite_live_usb.img build/boot-observation`. The observer samples guest CPU registers through QMP at a bounded delay after the boot marker and exits non-zero unless hardware CR3 equals the serial-advertised kernel root. The firmware paths match the ones the boot harness itself resolves on the Ubuntu runner, and the observer copies the vars file into a per-run temp directory, so no CI artifact is written in place.
- **Evidence hierarchy codified** ([TEST_STRATEGY.md section 3](../../docs/testing/TEST_STRATEGY.md)): the owner-item-354 rule is now policy — a passing host suite is never cited as bare-metal proof; Tier 3 evidence against the production binary is required for bare-metal claims and Tier 4 for hardware claims.
- **Host-stub audit** (owner items 351, 352, 353, 355): the complete `ZEFITE_HOST_TEST` inventory — 83 conditionals across 36 production files, checked 14 December 2026 — is grouped into eight stub families (CPU state, paging, context switch, user memory, storage ports and DMA, device enumeration, panic sink, power/probe and misc), each mapped to the independent bare-metal counter-evidence that covers the replaced operation: QEMU register samples, the C01 switch probe, the UA01 Ring 3 fault probe, the BT01 failure fixture, the FS05 multibus policy test, and per-release determinism hashes.

## Verification

| Check | Result |
|---|---|
| Stub inventory count | PASS. 83 `ZEFITE_HOST_TEST` conditionals in `kernel/` (36 files) enumerated by scripted grep on the current tree; count and per-file distribution recorded. |
| Observer command contract | PASS (local). The exact positional invocation ran twice this session with exit 0 and matching CR3 samples; the vars file is copied to a temp run dir, so read-only sources are safe. |
| CI workflow syntax | PASS. The modified `ci.yml` parses (PyYAML) and contains the observer step in the job that builds the image, after the VGA boot step. |
| Observer step execution in CI | NOT RUN. Cannot execute GitHub Actions locally; the gate's first real verification is the next CI run on this branch. Labeled per the evidence standards rather than claimed. |
| Stale TE01 failure instance | CLOSED. The entry's observed failure (guest registers failing VM01 and BT02) was remediated by the VM01/BT02 phases; the December 14 observer runs returned exit 0 with `cr3=0x4000` twice. |

## Remaining limits (TE01 stays OPEN)

- No repeatable QEMU test drives a full production Ring 3 `syscall`/`sysretq` round trip. The UA01 probe covers Ring 3 fault containment; production Ring 3 user-task bring-up is a separate phase (also a SY01 caveat).
- Tier 4 physical-media evidence remains unavailable in this environment.
- The mocked-path audit documents coverage; it does not convert host tests into hardware tests.

## Reproduction

```bash
# stub inventory (count and per-file distribution)
grep -rn "ZEFITE_HOST_TEST" kernel/ --include="*.c" --include="*.h" | wc -l
# observer command contract (local, Windows runner paths differ)
python audit/observe_boot.py <qemu> <ovmf-code> <ovmf-vars> build/zefite_live_usb.img build/boot-observation
# CI step
sed -n '/Observe post-boot CPU registers/,/boot-observation/p' .github/workflows/ci.yml
```

Windows x86-64 host; PyYAML used only to validate workflow syntax. No kernel code or image changed; the 139/139 host-suite result carries over from the same tree.
