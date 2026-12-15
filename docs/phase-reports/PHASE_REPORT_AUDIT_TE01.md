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

## Part 2 — production Ring 3 `syscall`/`sysretq` round trip (15 December 2026)

Baseline `5e1febf`. This closes the last TE01 residual: a repeatable QEMU test
that drives a full production Ring 3 `syscall`/`sysretq` round trip through the
real syscall entry stub, dispatch table, and `sysretq` return path.

### Design

- New build flag `ZEFITE_RING3_SELFTEST` (default OFF). The production image is
  bit-identical to before; the self-test code, its two syscall numbers (90/91,
  range-checked against `SYS_MAX_SYSCALL`), and the boot hook in
  `kernel_main.c` compile in only under the flag.
- After the boot marker, the test creates a fresh address space, copies a
  position-independent two-syscall payload into frames it owns (never mapped
  from the kernel image, per ADR-0138 P2), maps user code RX and stack RW/NX,
  mirrors the supervisor-only spans the kernel needs under a non-kernel root
  (the loaded image span and the low identity window — snapshot semantics of
  ADR-0138 P1(a)), points TSS RSP0 and the per-CPU syscall stack at dedicated
  stacks, and `iretq`s to Ring 3. The payload pings with `0x5A5AC123` (kernel
  must return the bitwise inverse through the production stub), then exits
  with a success sentinel. The exit syscall handler is the only return path;
  if it never runs, the boot test times out (fail closed).
- `scripts/test_qemu_usb.ps1` gained `-ExpectRing3Selftest`: the boot wait
  asserts `[RING3_SELFTEST_OK]` present, `[RING3_SELFTEST_FAIL]` absent, and
  `[RING3_SELFTEST_DONE]` with the exact ping argument, inverted return, and
  exit sentinel. CI runs the self-test build and boot as a new gate in the
  cross-build job.

### Defects found and fixed during bring-up

1. Triple fault on first entry: UEFI loads the kernel image high in PML4 entry
   0, and a fresh user root zeroes entries 0-255, so the first kernel
   instruction fetch after the CR3 switch faulted. Fixed by mirroring the
   image span and the low identity window into the user root (supervisor-only)
   before the switch — the same hazard ADR-0138 P1(a) documents.
2. Teardown page fault: unmapping the user root frees page-table frames, and
   `pmm_free_frame` dereferences its bitmap at the bitmap's physical address,
   which only the low identity window covers — the window teardown itself was
   removing. Fixed by returning to the kernel root (`aspace_switch_kernel`)
   before teardown; the syscall kernel stack is CR3-independent, so the switch
   is safe mid-handler.

### Verification

| Check | Result |
|---|---|
| Round trip in QEMU | PASS. `[RING3_SELFTEST_OK]` then `[RING3_SELFTEST_DONE] ping_arg=0x5A5AC123 ping_ret=0xFFFFFFFFA5A53EDC exit_arg=0x0` — argument reaches the kernel, inverted return reaches Ring 3, exit sentinel 0. |
| Selftest image boots, headless and VGA, with `-ExpectRing3Selftest` | PASS (both; markers asserted, FAIL absent). |
| Production image unchanged | PASS. Standard kernel `5AA4DCD3`, EFI `13042178` — the same determinism hashes HP03/VM08 recorded. |
| Host suite | PASS. `ctest --test-dir build/b02 -j4` — 141/141. |
| Selftest determinism pair | PASS. Independent build dirs bit-identical: kernel `16BF32BA`, EFI `C9C2B401`. |
| CI selftest gate execution | NOT RUN locally; first verified on the next CI run of this branch merged to main (push trigger). |

### Remaining limits (TE01 RESOLVED with limits)

- Tier 4 physical-media evidence remains unavailable in this environment.
- The round trip is a boot-time single-task probe through the production
  syscall stub; scheduler-integrated userland (full process teardown, signal
  delivery, user heap) stays with the future Ring 3 bring-up phase.
- Syscall numbers 90/91 and the self-test exist only in the flag-gated build;
  the production syscall table is unchanged.
- The CI register-observation gate and the new selftest gate first execute on
  CI with this branch merged; locally they ran with the same commands.

## Reproduction

```bash
# stub inventory (count and per-file distribution)
grep -rn "ZEFITE_HOST_TEST" kernel/ --include="*.c" --include="*.h" | wc -l
# observer command contract (local, Windows runner paths differ)
python audit/observe_boot.py <qemu> <ovmf-code> <ovmf-vars> build/zefite_live_usb.img build/boot-observation
# CI step
sed -n '/Observe post-boot CPU registers/,/boot-observation/p' .github/workflows/ci.yml
```

Part 2 (selftest build, image, and boot — MinGW-w64 and NASM on PATH):

```powershell
cmake -B build-selftest -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake -DZEFITE_BUILD_TESTS=OFF -DZEFITE_RING3_SELFTEST=ON
cmake --build build-selftest --target zefite_kernel zefite_efi -j
./scripts/build_usb_image.ps1 -KernelPath build-selftest/zefite_kernel.bin -EfiPath build-selftest/BOOTX64.EFI -SkipBuild
./scripts/test_qemu_usb.ps1 -SkipBuild -ExpectRing3Selftest -TimeoutSeconds 60
```

Windows x86-64 host; PyYAML used only to validate workflow syntax. Part 1 changed no kernel code; part 2's kernel changes are all gated behind `ZEFITE_RING3_SELFTEST` (production image hashes unchanged, see part 2 verification).
