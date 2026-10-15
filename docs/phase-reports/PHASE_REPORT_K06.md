# Phase Report — K06

- Title: Physical Page Allocator (PMM Bitmap Allocator)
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
- [PASS] Implement physical page frame bitmap allocator (`pmm.c` and `pmm.h`) operating at 4 KiB page frame granularity (`PAGE_SIZE = 4096`).
- [PASS] Implement allocation policies: single frame (`pmm_alloc_frame`) and contiguous block allocation (`pmm_alloc_frames`).
- [PASS] Implement frame deallocation policies (`pmm_free_frame`, `pmm_free_frames`) with alignment validation and double-free protection.
- [PASS] Implement dynamic memory map initialization (`pmm_init_from_mmap`) that dynamically locates memory for the bitmap from the first sufficient usable memory region, frees normalized usable frames, and reserves the bitmap's own pages.
- [PASS] Protect Page 0 (address 0x0) as permanently reserved, returning `PMM_FRAME_INVALID` (0) on allocator exhaustion.
- [PASS] Implement frame accounting counters (`total_frames_count`, `free_frames_count`, `used_frames_count`) and status check (`pmm_is_frame_used`).
- [PASS] Integrate physical page allocation and self-test verification into `kernel_main.c`.
- [PASS] Create Tier 1 host unit tests (`tests/unit/test_pmm.c`) verifying:
  - Single frame allocation, state verification, accounting updates, and release.
  - Multi-frame contiguous allocation and bulk release.
  - Complete memory exhaustion behavior returning `PMM_FRAME_INVALID` and re-allocation after release.
  - Invalid free handling (unaligned physical addresses, null address, out-of-bounds address, double frees).
  - Stress testing with pattern free and re-allocation preserving accounting consistency.
- [PASS] Compile kernel and all 6 test suites with zero warnings; achieve 100% CTest pass rate.

## Files changed
- Added:
  - `kernel/include/zefite/mm/pmm.h`: Physical page allocator contracts, frame status, and metrics.
  - `kernel/core/pmm.c`: 4 KiB bitmap allocator, frame reservation, contiguous allocation, and freeing.
  - `tests/unit/test_pmm.c`: Unit test suite covering single/multi-frame allocation, exhaustion, invalid frees, and stress.
  - `docs/phase-reports/PHASE_REPORT_K06.md`: This phase report.
- Modified:
  - `kernel/kernel_main.c`: Added `pmm_init_from_mmap` invocation and live allocation/free verification.
  - `CMakeLists.txt`: Added `pmm.c`, `unit_tests_pmm` target, and registered CTest target.
- Removed: None

## Commands and test evidence
| Test / Command | Exit code | Result | Evidence / Log |
|---|---:|---|---|
| `cmake --build build` | 0 | PASS | Kernel and 6 test suites compiled with zero warnings |
| `ctest --test-dir build --output-on-failure` | 0 | PASS | 100% tests passed (6/6 test suites passed in 0.41 sec) |
| `.\build\unit_tests_pmm.exe` | 0 | PASS | All 5 PMM test suites passed (`test_pmm_single_alloc_and_free`, `test_pmm_multi_contiguous_alloc`, `test_pmm_exhaustion`, `test_pmm_invalid_free`, `test_pmm_stress`) |
| `powershell -File scripts/clean.ps1` | 0 | PASS | Build directory cleaned |

## Size and hygiene audit
- Clean installed footprint: NOT APPLICABLE
- Optional pack footprint: NOT APPLICABLE
- Source / repository size change: +6,820 bytes
- Build output size: 0 bytes (cleaned)
- Hardcoded-value audit:
  - `0ULL`: `INVARIANT` — Sentinel address for invalid/exhausted frame allocation (`PMM_FRAME_INVALID`).
  - `4096ULL`: `INVARIANT` — Physical frame size.
- Dead code / dependency cleanup: Verified clean.

## Failures and repair attempts
- Failure: Initial compilation of `unit_tests_pmm` failed because `pmm.c` calls `mmap_get_summary` and `mmap.c` was missing from `unit_tests_pmm` source list in `CMakeLists.txt`.
- Repair: Added `kernel/core/mmap.c` to `unit_tests_pmm` in `CMakeLists.txt`. Build succeeded with zero warnings.

## Review
- Diff reviewed: Yes. Clean bitmap physical page allocator.
- Security/privacy review: Clean. Frame 0 is permanently reserved; invalid and unaligned frees fail closed without state corruption.
- Clean-room confirmation: Written independently from first principles. No code was copied or ported from Linux or other kernels.
