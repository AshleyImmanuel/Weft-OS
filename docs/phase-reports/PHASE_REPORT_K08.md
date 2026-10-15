# Phase Report — K08

- Title: Kernel Heap (Segregated Boundary-Tag Dynamic Allocator)
- Date: 15 October 2026
- Branch / commit: phase-0/foundation / in-progress
- Phase authorization source: User authorization ("start coding i guess", "continue each phase till u get stucj")
- Status: PASS
- Environment and tool versions:
  - Host OS: Windows 11 Build 26100 (x86-64)
  - CMake: 4.4.2
  - Ninja: 1.13.2
  - GCC: 16.2.0 (MinGW-W64)
  - NASM: 3.01

## Objective and acceptance criteria
- [PASS] Implement kernel heap allocator (`heap.c` and `heap.h`) with 16-byte aligned payload guarantees matching x86-64 ABI requirements.
- [PASS] Implement dynamic block splitting and bi-directional neighbour coalescing to eliminate external heap fragmentation.
- [PASS] Implement standard kernel allocation interfaces: `kmalloc`, `kcalloc` (with integer overflow protection), `krealloc` (preserving data and releasing old blocks), and `kfree`.
- [PASS] Implement robust fail-closed validation: heap address bounds tracking (`heap_start_addr`, `heap_end_addr`), 16-byte alignment validation, header magic verification (`0x48454150` / "HEAP"), and double-free detection.
- [PASS] Implement dynamic heap expansion API (`kmalloc_expand`) backed by physical memory.
- [PASS] Integrate kernel heap initialization (64 KiB initial arena) and live self-test verification into `kernel_main.c`.
- [PASS] Create Tier 1 host unit tests (`tests/unit/test_heap.c`) verifying:
  - Basic allocation, payload alignment (16-byte), non-overlap, data integrity, and release.
  - Multi-block contiguous allocation and bi-directional coalescing into a single unified block.
  - Calloc zero-initialization, integer overflow protection, and realloc expansion/shrinking.
  - Heap exhaustion fail-safe behavior returning `NULL` without panic.
  - Invalid free handling (NULL pointers, unaligned pointers, out-of-bounds pointers, double frees).
  - Stress testing with 100 interleaved allocations, odd-frame frees, re-allocations, and complete reclamation.
- [PASS] Compile kernel and all 8 test suites with zero warnings; achieve 100% CTest pass rate.

## Files changed
- Added:
  - `kernel/include/zefite/mm/heap.h`: Kernel heap allocator interface, alignment constants, and block magic.
  - `kernel/core/heap.c`: Boundary-tag allocator, splitting, bi-directional coalescing, and fail-closed safety checks.
  - `tests/unit/test_heap.c`: Unit test suite covering allocation, coalescing, calloc/realloc, exhaustion, invalid frees, and stress.
  - `docs/phase-reports/PHASE_REPORT_K08.md`: This phase report.
- Modified:
  - `kernel/kernel_main.c`: Added `kmalloc_init` invocation (64 KiB initial arena) and live heap allocation verification.
  - `CMakeLists.txt`: Added `heap.c`, `unit_tests_heap` target, and registered CTest target.
- Removed: None

## Commands and test evidence
| Test / Command | Exit code | Result | Evidence / Log |
|---|---:|---|---|
| `cmake --build build` | 0 | PASS | Kernel and 8 test suites compiled with zero warnings |
| `ctest --test-dir build --output-on-failure` | 0 | PASS | 100% tests passed (8/8 test suites passed in 0.17 sec) |
| `.\build\unit_tests_heap.exe` | 0 | PASS | All 6 Heap test suites passed (`test_heap_basic_alloc_free`, `test_heap_coalescing`, `test_heap_calloc_and_realloc`, `test_heap_exhaustion`, `test_heap_invalid_free`, `test_heap_stress`) |
| `powershell -File scripts/clean.ps1` | 0 | PASS | Build directory cleaned |

## Size and hygiene audit
- Clean installed footprint: NOT APPLICABLE
- Optional pack footprint: NOT APPLICABLE
- Source / repository size change: +7,630 bytes
- Build output size: 0 bytes (cleaned)
- Hardcoded-value audit:
  - `16`: `INVARIANT` — x86-64 SSE/AVX memory alignment requirement (`HEAP_ALIGNMENT`).
  - `0x48454150`: `INVARIANT` — ASCII "HEAP" block sanity signature.
- Dead code / dependency cleanup: Verified clean.

## Failures and repair attempts
- Failure: Passing an arbitrary out-of-bounds pointer in `test_heap_invalid_free` triggered a segmentation fault when dereferencing `block->magic` in user space.
- Repair: Added explicit heap boundary tracking (`heap_start_addr` and `heap_end_addr`) and alignment validation in `kfree` and `krealloc` before dereferencing any header pointer. Tests passed cleanly.

## Review
- Diff reviewed: Yes. Clean boundary-tag allocator with O(1) bi-directional coalescing.
- Security/privacy review: Clean. Out-of-bounds, unaligned, and double-free attempts fail closed safely without memory corruption.
- Clean-room confirmation: Written independently from first principles. No code was copied or ported from Linux or other kernels.
