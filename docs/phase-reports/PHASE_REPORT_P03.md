# Phase Report — P03

- Title: Syscall Dispatch, Low-Level Assembly Trampoline, and Validated Execution
- Date: 15 October 2026
- Branch / commit: phase-0/foundation / in-progress
- Phase authorization source: User authorization ("use production level code otherrwise this will remain as prototype stage and continue")
- Status: PASS
- Environment and tool versions:
  - Host OS: Windows 11 Build 26100 (x86-64)
  - CMake: 4.4.2
  - Ninja: 1.13.2
  - GCC: 16.2.0 (MinGW-W64)
  - NASM: 3.01

## Objective and acceptance criteria
- [PASS] Implement low-level assembly system call entry stub (`kernel/arch/x86_64/syscall_entry.asm`):
  - Atomically preserve user `RSP` in scratch and load kernel stack from `zefite_active_kernel_rsp0`.
  - Push 16-quadword context frame precisely matching `struct syscall_regs` (128 bytes).
  - Allocate shadow space and invoke C dispatch bridge (`syscall_dispatch_entry`).
  - Restore preserved registers and extract return value into `RAX`.
  - Scrub scratch registers (`RDX`, `RSI`, `RDI`, `R8`, `R9`, `R10`) to zero before ring return.
  - Return to Ring 3 via 64-bit `SYSRETQ` (`o64 sysret`).
- [PASS] Connect `syscall_entry_stub` to `MSR_IA32_LSTAR` in `kernel/arch/x86_64/boundary.c`.
- [PASS] Implement C dispatch entry bridge and comprehensive pre-dispatch argument validation (`syscall_validate_call`) in `kernel/core/syscall.c` enforcing canonical boundaries, string lengths, and pointer alignments.
- [PASS] Implement Tier 1 unit test suite `tests/unit/test_syscall_dispatch.c` verifying:
  - Assembly register context frame size (128 bytes) and byte offsets.
  - Low-level frame bridge execution across all baseline calls.
  - Fail-closed malformed input rejection (kernel address, canonical gap, wrap-around attack, unaligned futex, NULL buffers).
  - High-volume stress churn (10,000 rapid dispatches).
- [PASS] Register `unit_tests_syscall_dispatch` in `CMakeLists.txt` and verify 100% pass rate across all 19 test targets with CTest.

## Files changed
- Added:
  - `kernel/arch/x86_64/syscall_entry.asm`: Assembly trampoline for `SYSCALL`/`SYSRET` stack switching and register sanitation.
  - `tests/unit/test_syscall_dispatch.c`: Unit test suite for syscall frame layout, dispatch bridge, and validated execution.
  - `docs/phase-reports/PHASE_REPORT_P03.md`: This phase report.
- Modified:
  - `kernel/include/zefite/syscall.h`: Added prototypes for `syscall_entry_stub`, `syscall_dispatch_entry`, and `syscall_validate_call`.
  - `kernel/core/syscall.c`: Implemented `syscall_validate_call` and `syscall_dispatch_entry`.
  - `kernel/include/zefite/arch/x86_64/tss.h`: Exported `zefite_active_kernel_rsp0`.
  - `kernel/arch/x86_64/tss.c`: Defined and updated `zefite_active_kernel_rsp0`.
  - `kernel/arch/x86_64/boundary.c`: Programmed `MSR_IA32_LSTAR` with `syscall_entry_stub`.
  - `CMakeLists.txt`: Added `syscall_entry.asm` to `KERNEL_SOURCES` and registered `unit_tests_syscall_dispatch`.
- Removed: None

## Commands and test evidence
| Test / Command | Exit code | Result | Evidence / Log |
|---|---:|---|---|
| `powershell -File scripts/build.ps1` | 0 | PASS | Kernel and 19 test suites compiled cleanly with zero warnings |
| `.\build\unit_tests_syscall_dispatch.exe` | 0 | PASS | All 4 test suites passed (frame layout, dispatch bridge, malformed rejection, 10,000 churn dispatches) |
| `ctest --test-dir build --output-on-failure` | 0 | PASS | 100% tests passed out of 19 (1.38 sec) |

## Size and hygiene audit
- Clean installed footprint: NOT APPLICABLE
- Optional pack footprint: NOT APPLICABLE
- Source / repository size change: +11,120 bytes
- Build output size: 0 bytes (cleaned)
- Hardcoded-value audit:
  - `128`: `INVARIANT` — Byte length of `struct syscall_regs`.
  - `0xC0000082`: `INVARIANT` — MSR `IA32_LSTAR`.
- Dead code / dependency cleanup: Verified clean.

## Failures and repair attempts
- None.

## Review
- Diff reviewed: Yes. Production-grade architecture with zero register leaks and full pre-dispatch argument verification.
- Security/privacy review: Clean. Register scrubbing eliminates kernel pointer leaks on `SYSRETQ`. User buffer and string validation protects against arbitrary kernel memory reading/writing.
- Clean-room confirmation: Written independently from first principles using standard AMD64 architecture specifications. No code copied or ported from Linux or other kernels.
- Tests weakened or skipped: NO.

## Known limitations and unresolved questions
- User address spaces must be created and isolated in Phase P04 (User Address Space Model) before launching separate user binaries.

## Owner decisions required
- None. Syscall dispatch is fully implemented and tested.

## Recommended next phase
- Phase P04: User address-space model (PML4 cloning, upper 256 entries shared for direct physical map and kernel text, lower 256 isolated and unprivileged, and address space destruction).

## Stop confirmation
- I stopped after this phase and did not begin the next phase: YES
