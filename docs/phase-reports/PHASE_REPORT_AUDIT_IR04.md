# IR04 — PIT programmed-rate reporting, exact uptime conversion, and the sustained drift gate

15 December 2026. Baseline `6ac57f9` on `phase/e04-nt03-nt04-net-expiry`. This
micro-phase implements the [IR04](../../audit/FINDINGS.md#ir04--architectural-gap--medium)
proposed action: define supported PIT frequencies, report the programmed rate,
gate APIC selection on actual implementation, and run the focused regression
comparing elapsed guest ticks against an independent time reference over a
sustained run.

## Change

- **Supported-frequency contract** ([pit.h](../../kernel/include/zefite/arch/x86_64/pit.h)):
  the divisor bounds and their meaning are documented where the math lives.
  A requested rate below ~18.2 Hz saturates the divisor (0xFFFF), above
  `PIT_BASE_FREQ` it clamps to 1; the programmed divisor, not the request,
  defines the on-wire rate. New `pit_effective_frequency_hz(divisor)` returns
  the on-wire rate rounded to the nearest Hz.
- **Programmed-rate reporting** ([pit.c](../../kernel/arch/x86_64/pit.c)):
  `pit_init` returns the effective rate and the boot line prints the divisor
  and both rates, for example
  `[PIT] 8254 Timer on IRQ0: divisor=11931, effective 100 Hz (requested 100 Hz)`.
  A clamped request is now visible at boot instead of silently misreporting.
- **Exact uptime conversion** ([timer.c](../../kernel/core/timer.c)): the
  timer stores the programmed divisor and converts ticks to milliseconds as
  `ticks * divisor * 1000 / PIT_BASE_FREQ` (rounded), removing the
  cumulative drift of converting through an integer-Hz approximation. The
  public `timer_ticks_to_uptime_ms_divisor` makes the conversion host-
  testable; `timer_get_uptime_ms` uses it whenever a divisor is known.
  `timer_get_frequency` now reports the effective on-wire rate.
- **APIC gate** ([kernel_main.c](../../kernel/kernel_main.c)): the boot
  message no longer implies the Local APIC drives anything — no APIC timer or
  IPI implementation exists, so the system tick stays on the 8254 PIT
  regardless of the CPUID result.
- **Sustained drift gate** (`ZEFITE_TIMER_DRIFT_SELFTEST`, off by default;
  [timer_drift.c](../../kernel/core/timer_drift.c)): a flag-gated probe emits
  one `[TIMER_DRIFT] uptime_ms=` line per second.
  [test_qemu_usb.ps1](../../scripts/test_qemu_usb.ps1) `-TimerDriftSeconds N`
  measures a wall-clock window after boot and requires the guest uptime
  advance to stay within 0.5-1.5x of the wall clock over at least three
  samples. CI builds and boots the probe image as a new gate in the
  cross-build job.

## Verification

| Check | Result |
|---|---|
| Host suite | PASS. `ctest --test-dir build/b02 -j4` — 141/141, including the extended `unit_tests_timer` (divisor math, effective-rate bounds, exact-vs-Hz conversion, clamped-request uptime). |
| Register programming vs request | PASS. Host assertions pin divisors for known requests (100→11931, 1000→1193, 1024→1165, saturating→0xFFFF, above-base→1); the boot line shows the programmed divisor and effective rate. |
| Sustained run vs independent reference | PASS. 20-second QEMU window: guest uptime advanced 19999 ms against a 20071 ms wall-clock window (ratio 1.00, tolerance 0.5-1.5). |
| Determinism pair, standard kernel | PASS. Independent build dirs bit-identical: kernel `3CAE8EEA`, EFI `A80CE581` (new invariants; the PIT/timer change intentionally moves the previous `5AA4DCD3`/`13042178`). |
| Determinism pair, drift probe kernel | PASS. kernel `8EE298E3`, EFI `4A109FA7` across `ir04-drift`/`ir04-driftb`. |
| Ring 3 selftest unaffected | PASS. Rebuilt with the new kernel (pair kernel `7A7C7AE0`, EFI `8223E63C`); `-ExpectRing3Selftest` boot passes. |
| QEMU boots | PASS. Standard headless and VGA, drift probe with the 20-second window, Ring 3 selftest. |
| CI gates execution | NOT RUN locally; the new CI steps first execute on the next run of this branch merged to main. |

## Known limits

- The exact conversion is exact only while `ticks * divisor * 1000` fits in
  64 bits (roughly 480,000 years at 100 Hz); beyond that it falls back to the
  integer-Hz conversion with its documented rounding.
- The drift gate tolerates 0.5-1.5x because TCG wall-clock pacing on shared
  runners is coarse; it catches gross errors (wrong divisor, stopped or
  runaway tick source), not sub-percent drift. The local run measured 1.00.
- Sub-tick deadline quantization (events fire within one tick of their
  deadline) is inherent to a tick-based timer and unchanged.
- Tier 4 physical-media evidence remains unavailable in this environment.

## Reproduction

```powershell
# host suite
ctest --test-dir build/b02 -j4
# drift probe kernel + sustained run (MinGW-w64 and NASM on PATH)
cmake -B build-ir04 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake -DZEFITE_BUILD_TESTS=OFF -DZEFITE_TIMER_DRIFT_SELFTEST=ON
cmake --build build-ir04 --target zefite_kernel zefite_efi -j
./scripts/build_usb_image.ps1 -KernelPath build-ir04/zefite_kernel.bin -EfiPath build-ir04/BOOTX64.EFI -SkipBuild
./scripts/test_qemu_usb.ps1 -SkipBuild -TimerDriftSeconds 20 -TimeoutSeconds 60
# programmed-rate boot line
Select-String -Path build/qemu-usb-*/serial.log -Pattern '\[PIT\]'
```

Windows x86-64 host. Build directories used for the determinism pairs:
`build/b02` vs `build/ir04-clean` (standard), `build/ir04-drift` vs
`build/ir04-driftb` (probe), `build/b02r3` vs `build/b02r3b` (Ring 3
selftest). Local builds resolve the toolchain's `x86_64-w64-mingw32-objcopy`
through a build-local shim (`build/objcopy-shim` on PATH) because the local
MinGW-w64 install names the binary `objcopy.exe`; CI runners ship the
prefixed name.
