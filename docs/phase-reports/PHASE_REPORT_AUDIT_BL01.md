# BL01 — Stack canaries: entropy, guard lifetime, fault-safe failure path

15 December 2026. Baseline `4d571fb` on `phase/e04-nt03-nt04-net-expiry`. This
micro-phase implements the [BL01](../../audit/FINDINGS.md#bl01--architectural-gap--medium)
proposed action: specify entropy, guard lifetime and a fault-safe panic
handler, then enable canaries and review the machine code at all assembly
entries.

## Change

- **Runtime** ([ssp.c](../../kernel/core/ssp.c),
  [ssp.h](../../kernel/include/zefite/core/ssp.h)): the contract lives where
  the runtime does. `__stack_chk_guard` is a single global in `.bss` — the
  freestanding image sets up no TLS, so the build uses
  `-mstack-protector-guard=global` instead of the default `%gs:0x28` model.
  `ssp_init_guard` draws the boot value from RDRAND (CPUID.01H:ECX bit 30,
  16 retries per draw) mixed with RDTSC samples taken around the draw; the
  no-RDRAND fallback mixes two RDTSC samples separated by an I/O-port delay.
  The value is forced nonzero and never baked into the binary, so the image
  leaks nothing about the boot-time guard. `__stack_chk_fail` is itself
  unprotected: it reports through the serial console and enters
  `kpanic_with_frame` (interrupts disabled, rbp-chained backtrace, halt).
- **Guard lifetime**: initialized exactly once per boot, as the first action
  of each image entry —
  [kernel_main](../../kernel/kernel_main.c) for the loaded kernel and
  [zefite_efi_main](../../kernel/arch/x86_64/uefi_entry.c) for the loader.
  Both entries carry `no_stack_protector`, so their own prologues never read
  the still-zero guard; no other protected C function can run before them in
  either image (the kernel's asm entry jumps straight to `kernel_main`).
- **Enablement** ([CMakeLists.txt](../../CMakeLists.txt)): the freestanding
  flags replace `-fno-stack-protector` with `-fstack-protector-strong` plus
  the global-guard model. Both the kernel and the UEFI loader link the same
  object library, so both images are instrumented by one flag set. Host test
  targets keep the toolchain default and get a trap-only `__stack_chk_fail`
  under `ZEFITE_HOST_TEST` (host tests do not use the global guard).
- **In-guest selftest** (`ZEFITE_SSP_SELFTEST`, off by default): a
  `noinline` protected frame overwrites its own canary slot (`rbp-8`,
  GCC's x86-64 placement) and returns; the epilogue must trip
  `__stack_chk_fail`, print `[SSP_SELFTEST_TRIGGERED]` and enter the panic
  halt. [test_qemu_usb.ps1](../../scripts/test_qemu_usb.ps1)
  `-ExpectSspSelftest` asserts the trigger marker, the absence of the
  returned-after-corruption line, and the panic message. A CI gate builds
  and boots the probe image in the cross-build job
  ([ci.yml](../../.github/workflows/ci.yml)).

## Verification

| Check | Result |
|---|---|
| Host suite | PASS. `ctest --test-dir build/b02 -j4` — 141/141 (the UEFI entry host test links the new `ssp.c`). |
| Machine-code review, asm entries | PASS. `syscall_entry_stub` and `thread_switch_asm` contain zero `__stack_chk_guard`/`__stack_chk_fail` references (pure asm, as required). |
| Machine-code review, entry exemptions | PASS. `kernel_main`'s prologue has no canary load (`sub $0xe8,%rsp` then straight-line init calls); `zefite_efi_main` carries the same exemption (verified via the shared compilation and the boot gates; the EFI binary is stripped). |
| Machine-code review, instrumentation | PASS. 455 kernel functions call `__stack_chk_fail`; a sample protected frame loads the guard through the PECOFF `.refptr` indirection, stores it at `rbp-8`, and re-verifies at the epilogue. `__stack_chk_guard` sits in `.bss` (B), `__stack_chk_fail` is unprotected and tail-jumps into `kpanic_with_frame`. |
| In-guest guard verification | PASS. Flag-gated selftest in QEMU: `[SSP_SELFTEST] corrupting canary` → `[SSP_SELFTEST_TRIGGERED]` → `stack-protector: canary mismatch detected` → panic banner → halt; the corrupted frame never returned. |
| QEMU boots | PASS. Standard headless and VGA (32-bpp framebuffer), Ring 3 syscall/sysretq round trip, drift probe — 20-second window: 19999 ms guest vs 20115 ms wall (ratio 0.99). |
| Determinism pairs | PASS. Standard kernel `4D6A7004`/EFI `5AB3705F` (`bl01-std`/`bl01-stdb`, new invariants), SSP probe `CB91D41C`/`F33AEF9F`, drift probe `7825E048`/`8111D607`, Ring 3 kernel `FEC90B88`/`6E4297A7`. |
| Image size | Installed kernel binary +32,768 bytes (13,611,712 → 13,644,480); BOOTX64.EFI +30,720 bytes (649,216 → 679,936). Within the existing budget gate. |
| CI gates execution | PASS on `9164cf7`. All six workflows green — Zefite OS CI (including the new stack-canary selftest gate's first execution and the binary-budget check on the instrumented images), Sanitizers & Static Analysis, CodeQL SAST, Live USB Reproducibility & E2E, Reproducibility/Docs/Policy, Security Boundaries & Hygiene. |

## Known limits

- The no-RDRAND fallback (two TSC samples around an I/O delay) is low
  entropy by itself; it is a first-line measure for CPUs or hypervisors
  without RDRAND. QEMU's default CPU model exercises this path
  transparently — the guard is nonzero either way, but no runtime check
  distinguishes the two sources.
- The selftest relies on GCC's x86-64 canary placement (`rbp-8`), verified
  in this build's disassembly; a future compiler change would move the
  check, and the selftest would catch it by failing the gate.
- Canaries detect linear stack overwrites that reach the slot; they do not
  stop writes that skip the canary, heap corruption, or control-flow
  hijack. They complement, not replace, the memory-map protections from
  ADR-0138.
- The EFI fail path writes a VGA-text alert at 0xB8000 before the serial
  dump; under a GOP-only firmware that physical page may not be VRAM. The
  path only runs on catastrophic loader corruption, where the handoff would
  not survive anyway.
