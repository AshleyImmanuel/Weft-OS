# AR02 — Parallel device/fault implementations: consumer review and closure

Audit finding AR02 (Low, architectural gap) flagged `kernel/core/device.c` and
`kernel/core/fault.c` as parallel, uncompiled duplicates of the authoritative
`kernel/drivers/device.c` and `kernel/mm/fault.c`. Proposed action: review
non-CMake consumers before any removal, keep the compiled implementation
authoritative, and run the compile-database vs `git ls-files` regression while
preserving the historical source checkout.

## Objective and scope

Verify the finding against the current tree, review every consumer of all four
paths, and either remove genuinely unused duplicates or document the state.
Docs-only verification phase; no code change was authorized beyond what the
evidence justified.

## Finding

The parallel pair is already gone from `main`. Audit commit `ddfc012`
(Dec 10, 2026) recorded the finding while the files existed; commit `5be6178`
(Dec 12, 2026) removed `kernel/core/device.c` (444 lines) and
`kernel/core/fault.c` (131 lines) under the message "Remove obsolete copies of
the device registry and page-fault handler". The historical source checkout is
preserved at `5be6178^`, satisfying the finding's preservation requirement
through git history. The FINDINGS.md entry was never updated, so the phase
closed it.

## Evidence

- `git merge-base --is-ancestor 5be6178 origin/main` confirms the removal is
  on `main`; `git show --stat 5be6178` shows exactly the two deletions.
- Consumer review: `grep -rn "core/device\.c|core/fault\.c"` across the tree
  (excluding build dirs) matches only historical phase reports (A02-A15,
  EXP, I, S series), the audit entry itself, and ignored local `.wake/`
  backups. No source, CMake, script or tool reference remains.
- All CMake targets (root `CMakeLists.txt:94,149,336`, `tests/unit/*`,
  `tests/integration/CMakeLists.txt:81`, `tools/CMakeLists.txt:14`,
  `tools/mkusb/CMakeLists.txt:21`) reference only the authoritative pair.
- Single definitions: `device_unregister` at `kernel/drivers/device.c:138`
  (declared in `zefite/drivers/device.h:77`); `page_fault_dispatch` in
  `kernel/mm/fault.c` (declared in `zefite/mm/fault.h`), called from
  `kernel/arch/x86_64/exceptions.c` and `kernel/syscall/uaccess.c`. No
  `core/device.h` or `core/fault.h` exists.
- Focused regression (the one the finding marked as not yet run), against
  `build/b02/compile_commands.json` (292 TUs): only `kernel/drivers/device.c`
  and `kernel/mm/fault.c` appear for this class. Comparing all 274 tracked
  `kernel/`, `tests/unit/`, `tools/` `.c` files against the database leaves
  exactly `kernel/arch/x86_64/ring3_selftest.c` and `kernel/core/timer_drift.c`,
  both wired under the `ZEFITE_RING3_SELFTEST` and `ZEFITE_TIMER_DRIFT_SELFTEST`
  option gates (`CMakeLists.txt:77,129`) and QEMU-proven in TE01 and IR04.
  Intentional flag-gated selftests, not orphans; no true orphans remain.

## Verification

- PASS: 141/141 CTest re-run at the closure commit (`build/b02`, 99.9 s).
- PASS: all six CI workflows green on `20f81e1` (Zefite OS CI, CodeQL SAST
  Analysis, Sanitizers & Static Analysis, Security Boundaries & Hygiene,
  Reproducibility Docs & Policy Gates, Live USB Reproducibility & E2E),
  confirmed via `gh run list` during this phase.
- Commands: standard `ctest` in the existing host-test build dir; no rebuild
  required (docs-only change).

## Outcome

FINDINGS.md AR02 entry updated OPEN to RESOLVED with the evidence above. This
was the last non-owner-gated finding; AR01 remains owner-gated on the ADR-0137
privileged-boundary decision.
