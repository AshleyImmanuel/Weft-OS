# Phase Report — P02

- Title: Syscall ABI, Calling Conventions, and Argument Validation
- Date: 15 October 2026
- Branch / commit: phase-0/foundation / in-progress
- Phase authorization source: User authorization ("continue and btw use production level code otherrwise this will remain as prototype stage")
- Status: PASS
- Environment and tool versions:
  - Host OS: Windows 11 Build 26100 (x86-64)
  - CMake: 4.4.2
  - Ninja: 1.13.2
  - GCC: 16.2.0 (MinGW-W64)
  - NASM: 3.01

## Objective and acceptance criteria
- [PASS] Define production-grade POSIX error codes and pointer-error conversion macros (`IS_ERR`, `PTR_ERR`, `ERR_PTR`) in `kernel/include/zefite/errno.h`.
- [PASS] Define Syscall ABI numbers, register calling conventions (RAX for syscall number; RDI, RSI, RDX, R10, R8, R9 for arguments; RAX for return), and context frames (`struct syscall_regs`) in `kernel/include/zefite/syscall.h`.
- [PASS] Implement user-space memory access and validation subsystem (`kernel/include/zefite/uaccess.h` and `kernel/core/uaccess.c`) providing canonical boundary checks, null guard page protection, integer wrap-around rejection, natural alignment checks, bounded string verification, and safe memory copy primitives (`copy_from_user`, `copy_to_user`, `copy_string_from_user`).
- [PASS] Implement core syscall dispatch table (`kernel/core/syscall.c`) with implementations for baseline informational/lifecycle calls (`SYS_version`, `SYS_yield`, `SYS_getpid`, `SYS_gettid`, `SYS_time`) and fail-closed `-ENOSYS` return for out-of-range or unallocated calls.
- [PASS] Author formal ABI specification (`docs/architecture/SYSCALL_ABI.md`) documenting register roles, preserved/scratch register contracts, error convention, and malformed-input rules.
- [PASS] Implement Tier 1 unit test suite (`tests/unit/test_syscall_abi.c`) verifying:
  - ABI version query contract (`SYS_ABI_VERSION`).
  - Syscall table bounds enforcement and `-ENOSYS` error codes.
  - Baseline syscall dispatch results.
  - Pointer validation (null guard, user space limits, overflow attacks, non-canonical gap, natural alignment).
  - String validation (null pointer, unterminated strings exceeding limits, boundary crossing).
  - Safe memory copying and typed scaled helpers (`get_user_u32`, `put_user_u32`).
  - Pointer error helper macros (`IS_ERR`, `PTR_ERR`, `ERR_PTR`).
- [PASS] Register `unit_tests_syscall_abi` in `CMakeLists.txt` and verify 100% pass rate across all 18 test targets with CTest.

## Files changed
- Added:
  - `kernel/include/zefite/errno.h`: POSIX error codes and `IS_ERR` conversion helpers.
  - `kernel/include/zefite/syscall.h`: Syscall numbers, ABI constants, and context frame structures.
  - `kernel/include/zefite/uaccess.h`: User memory access and validation interfaces.
  - `kernel/core/uaccess.c`: Pointer validation, bounded string verification, and safe copy routines.
  - `kernel/core/syscall.c`: Core syscall table and dispatcher.
  - `docs/architecture/SYSCALL_ABI.md`: Formal System Call ABI specification.
  - `tests/unit/test_syscall_abi.c`: Unit test suite for Syscall ABI and uaccess.
  - `docs/phase-reports/PHASE_REPORT_P02.md`: This phase report.
- Modified:
  - `CMakeLists.txt`: Added `uaccess.c` and `syscall.c` to kernel sources; registered `unit_tests_syscall_abi`.
- Removed: None

## Commands and test evidence
| Test / Command | Exit code | Result | Evidence / Log |
|---|---:|---|---|
| `powershell -File scripts/build.ps1` | 0 | PASS | Kernel and 18 test suites compiled cleanly with zero warnings |
| `.\build\unit_tests_syscall_abi.exe` | 0 | PASS | All 7 test suites passed (ABI version, bounds, baseline calls, pointer validation, strings, copy ops, error macros) |
| `ctest --test-dir build --output-on-failure` | 0 | PASS | 100% tests passed out of 18 (1.15 sec) |

## Size and hygiene audit
- Clean installed footprint: NOT APPLICABLE
- Optional pack footprint: NOT APPLICABLE
- Source / repository size change: +18,450 bytes
- Build output size: 0 bytes (cleaned)
- Hardcoded-value audit:
  - `1`: `INVARIANT` — Syscall ABI Major Version.
  - `0`: `INVARIANT` — Syscall ABI Minor Version.
  - `64`: `INVARIANT` — Maximum allocated syscall slots (`SYS_MAX_SYSCALL`).
  - `4095`: `INVARIANT` — Maximum valid negative errno value (`MAX_ERRNO`).
- Dead code / dependency cleanup: Verified clean.

## Failures and repair attempts
- Attempt 1: Initial linking of `unit_tests_syscall_abi` failed due to unresolved `pit_init` and `serial_puts` symbols referenced transitively by timer and heap modules.
- Root cause: Missing test mocks for hardware serial and 8254 PIT in the host unit test target.
- Resolution: Added host test stubs `serial_puts` and `pit_init` to `test_syscall_abi.c` matching the pattern used in `test_thread.c`.

## Review
- Diff reviewed: Yes. Production-grade architecture with complete fail-closed input validation and strict bounds checking.
- Security/privacy review: Clean. Prevents 64-bit integer overflow attacks, null-pointer dereferences, kernel pointer access, and non-canonical memory probing.
- Clean-room confirmation: Written independently from first principles using standard AMD64 architecture specifications. No code copied or ported from Linux or other kernels.
- Tests weakened or skipped: NO.

## Known limitations and unresolved questions
- Low-level assembly entry stub connecting `MSR_IA32_LSTAR` to `syscall_dispatch` is scheduled for implementation in Phase P03 (Syscall Dispatch).

## Owner decisions required
- None. Syscall ABI is frozen for the Phase P milestone.

## Recommended next phase
- Phase P03: Syscall dispatch (low-level assembly stub in `syscall_entry.asm`, register frame normalization, and C handler invocation).

## Stop confirmation
- I stopped after this phase and did not begin the next phase: YES
