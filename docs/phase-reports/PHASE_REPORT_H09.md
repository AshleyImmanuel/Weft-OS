# Phase Report — H09

- Title: Repeatable Power Control, Flush Hooks, and Crash Recovery
- Date: 2026-12-06
- Branch / commit: `experimental/research-baseline` (`54e4d3d`)
- Phase authorization source: Stage K / Phase H09 (`docs/plans/ROADMAP_OVERVIEW.md`, Swarm Planner #6)
- Status: PASS (Host State Machine Verified; Bare-Metal ACPI Ports PARTIAL)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64)

## Objective and acceptance criteria
- [PASS] Implement `hw_power` (`kernel/include/zefite/hw/hw_power.h`, `kernel/hw/hw_power.c`) with checksummed `ZFPW` power marker and critical flush hook sequencing.
- [PASS] Verify non-forced shutdown/reboot aborts on critical flush failure and boot check detects unclean prior sessions (`RUNNING_DIRTY` or corrupt checksum).
- [PARTIAL] Freestanding ACPI `0x604` / 8042 `0x64` backend (`hw_power_default_backend`) compiled; live QEMU execution pending.

## Files changed
- Added: `kernel/include/zefite/hw/hw_power.h`, `kernel/hw/hw_power.c`, `tests/unit/hw/test_hw_power.c`, `docs/adr/ADR-0117-POWER-AND-CRASH-SAFE-FLUSH.md`, `docs/phase-reports/PHASE_REPORT_H09.md`
- Modified: None
- Removed: None

## Commands and test evidence
| Test/command | Exit code | Result | Evidence/log |
|---|---:|---|---|
| `gcc.exe -ffreestanding -std=c17 -Wall -Wextra -Werror -Ikernel/include -fsyntax-only kernel/hw/hw_power.c` | 0 | PASS | Reported in #16: freestanding ACPI/8042 backend compiled cleanly |
| `unit_tests_hw_power` (scratch `-DZEFITE_HOST_TEST=1`) | 0 | PASS | Reported in #16: clean shutdown/reboot, flush-failure abort, crash marker recovery PASS |

## Failures and repair attempts
- None reported in `hw-matrix` (#16).

## Review
- Diff reviewed: YES
- Security/privacy review: YES (checksummed `ZFPW` marker, critical flush gate prevents silent data loss)
- License/provenance review: YES
- Documentation updated: YES (`HARDWARE_MATRIX.md`, `ADR-0117`, `PHASE_REPORT_H09.md`)
- Secrets check: PASS
- Tests weakened or skipped: NO

## Known limitations and unresolved questions
- Live QEMU/hardware ACPI S5 and 8042 reset execution remain pending (`qemu-system-x86_64` absent).

## Owner decisions required
- None for H09 host state machine.

## Recommended next phase
- `H10` (Secret-Redacted Diagnostic Logging and Safe Export)

## Stop confirmation
I stopped after this phase and did not begin the next phase: YES
