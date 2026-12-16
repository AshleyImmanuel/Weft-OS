# TK01 — Contributor testing kit runbook

The master plan's testing requirement calls for useful tests plus a small
contributor testing kit. The strategy document described the tiers and the
evidence hierarchy but no practical entry points; a new contributor had to
reverse-engineer commands from CI workflows and phase reports.

## Change

`docs/testing/TEST_STRATEGY.md` gains a "Contributor testing kit" section as
the single source of truth for run commands, per the documentation policy
(no duplicate documents; link, do not restate). It covers:

- The host-only configure/build/CTest path, mirroring the CI `host-tests-linux`
  job exactly (gcc and clang).
- The deterministic fuzz targets and how failures reproduce (seed, iteration,
  PRNG state), with links to the FZ01-FZ04 reports for harness internals.
- The local libFuzzer reproduction command, mirroring the CI job, including
  the target-scoped `-fsanitize=fuzzer` layout from the FZ04 fix.
- The kernel image build and headless QEMU smoke script, with the verified
  no-QEMU BLOCKED behavior (exit 2), and the CI live-USB trigger rules.
- A table linking each GitHub workflow to the evidence it produces.

## Verification

- PASS: fresh host-only tree at this revision —
  `cmake -B build/host-only -DZEFITE_BUILD_KERNEL=OFF`, full build, CTest
  144/144 passed (111 s).
- PASS: `fuzz_dispatch_standalone` in that tree — 60k inputs, exit 0.
- PASS: `scripts/test_qemu.ps1` on a host without QEMU — prints
  `[STATUS: BLOCKED]`, exit code 2, as documented.
- NOT RUN: a full `scripts/build.ps1` invocation this phase (a kernel binary
  from an earlier build was present; the wrapped commands are the ones used
  for the b02 and libFuzzer trees, and CI's `kernel-uefi-mingw-cross` builds
  the kernel cross every push). QEMU boot was likewise not run locally — no
  QEMU in this environment; Tier 3 evidence comes from the CI runs.
- Documentation- and CI-gate result recorded after the push in the audit
  trail.

## Limits

- The kit documents entry points, not harness internals; those remain in the
  fuzzing phase reports and the scripts themselves.
- The 144-test count is revision-specific by design: the section states it
  "at this revision" so drift is expected and self-evident.
