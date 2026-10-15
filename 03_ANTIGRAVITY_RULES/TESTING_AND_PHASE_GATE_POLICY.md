# Testing and Phase Gate Policy

## Required status labels
- **PASS:** test/review actually executed and evidence supports success.
- **FAIL:** test executed and acceptance criterion failed.
- **BLOCKED:** cannot run or complete due to a named dependency, decision or environment issue.
- **NOT RUN:** not executed. It is never equivalent to PASS.

## Minimum evidence for a phase
1. Exact phase ID and commit/branch.
2. Exact commands executed and exit codes.
3. Tool versions and environment details relevant to the result.
4. Test names, outcomes and logs.
5. Failure-path and regression tests relevant to the change.
6. Diff review and safety/security check.
7. Known limitations and unresolved issues.
8. Owner decision required and explicit stop confirmation.

## Repair loop
1. Reproduce the failure.
2. Identify the likely root cause using logs/debugging.
3. Make the smallest fix.
4. Rerun the failing test.
5. Rerun relevant regression tests.
6. Record the evidence.
After three unsuccessful repair cycles, stop and report the blocker.

## Kernel-specific minimums
- Build from a clean checkout.
- Run host-side unit tests for algorithms that can be tested without booting.
- Run bounded QEMU tests for boot/runtime behavior.
- Capture serial output and timeout/exit status.
- Test invalid inputs, boundary conditions, resource exhaustion and failure paths where relevant.
- Never claim real hardware behavior based solely on QEMU.
- Security-critical boundaries require review beyond a passing happy-path test.

## Release/installer safety
- Use disposable VM disks and generated disk-image fixtures for destructive operations.
- Never test destructive partitioning on the owner's actual system disk.
- Dual-boot release gate requires backup/recovery scenarios, failure injection, rollback and explicit owner approval.
