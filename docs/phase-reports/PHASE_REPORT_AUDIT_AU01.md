# Phase Report: Audit Test-Coverage Limit Closure & VM02 Residual Fix (AU01)

Date: 2026-12-22
Branch: `phase/au01-audit-test-limits` (based on `phase/n13-auto-dhcp`)
Scope: Close the three remaining source-verified-only host-test limits documented in `audit/FINDINGS.md` (`VM02`, `PM01`, `SC04`), and fix the real residual defect uncovered in `vmm_set_permissions` when testing synthetic huge leaves.

## Defect Found & Fixed

- **VM02 residual (`kernel/mm/vmm.c`, `vmm_set_permissions`)**: `vmm_set_permissions` checked `VMM_FLAG_HUGE` only on the caller's input flags, not on the existing leaf entry. Calling `vmm_set_permissions(pml4, va_2m, VMM_FLAG_PRESENT)` on a pre-existing 2 MiB PDE or 1 GiB PDPTE leaf silently stripped the PS bit, turning the leaf into a bogus page-table pointer. Fixed by capturing `level` from `vmm_walk_leaf_unlocked` and returning `VMM_ERR_UNSUPPORTED` when `level != 0 || (*pte & VMM_FLAG_HUGE) != 0`, before any mutation.

## Changes

- `kernel/mm/vmm.c`: rejected modifying existing huge leaves (`level != 0 || (*pte & VMM_FLAG_HUGE) != 0`) in `vmm_set_permissions`.
- `tests/unit/mm/test_vmm.c`: added `test_vmm_synthetic_huge_leaves` exercising synthetic 2 MiB PDE and 1 GiB PDPTE leaves for offset translation, flags lookup, `VMM_ERR_UNSUPPORTED` on `vmm_set_permissions`/`vmm_unmap_page`, `VMM_ERR_ALREADY_MAPPED` on `vmm_map_page`, unchanged entry verification, and safe `vmm_destroy_user_pml4` skipping (3 table frames reclaimed, huge backing frames untouched).
- `kernel/include/zefite/mm/pmm.h`, `kernel/mm/pmm.c`: added host-test-only `pmm_reserve_frame_range_for_test` (matching `pmm_get_last_scan_bits`).
- `tests/unit/mm/test_pmm.c`: added `test_pmm_reserved_release_rejected` directly asserting `PMM_FREE_ERR_RESERVED` on single-frame and atomic multi-frame releases touching a reserved frame while keeping accounting intact and neighbor frames releasable.
- `kernel/include/zefite/sched/thread.h`, `kernel/sched/thread.c`: added host-test-only `thread_set_next_tid_for_test`.
- `tests/unit/sched/test_thread.c`: added `test_thread_tid_exhaustion` verifying `0xFFFFFFFFU` assignment, fail-closed `NULL` on wrap to `THREAD_INVALID_TID`, and exact heap free-byte restoration.
- `audit/FINDINGS.md`: updated `VM02`, `PM01`, and `SC04` limit notes.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_vmm -j8 && ctest --test-dir build/b02 -R "^(unit_tests_vmm\|unit_tests_pmm\|unit_tests_thread)$" --output-on-failure` | 0 | PASS (`unit_tests_pmm` 0.02 s, `unit_tests_vmm` 0.12 s, `unit_tests_thread` 0.02 s) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (149/149, 21.43 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,050,720 B SHA-256 `38753C6B2EC7DBCA6E658948B6EA92FED4BC837888DDD007394193619F627E9D`; `BOOTX64.EFI` 688,128 B SHA-256 `ED56DDE93A422A3FC7E601C2D672AA45AE2D7118A106C1D865A85BB7E1B7E23F`; only pre-existing `-Wundef` warning on `pmm.c:29`) |

## Limits

- Host unit tests only; no bare-metal QEMU change was required because production code never creates huge leaves and the new hooks are `#if defined(ZEFITE_HOST_TEST)` only.
- Note: initial `test_vmm_synthetic_huge_leaves` run caught both the real `vmm_set_permissions` bug and a test-setup collision with `kernel_pml4` (resolved by calling `vmm_init(NULL)` + `vmm_create_user_pml4` and asserting `vmm_destroy_user_pml4 == VMM_OK`).

## Next Step

Authorize the next single micro-phase (e.g., CI QEMU probes for H19 `e1000` and N13 auto-DHCP, TCP wire self-test, or owner sign-off on `ADR-0138` P1–P4 / `ADR-0137` Stage 2).
