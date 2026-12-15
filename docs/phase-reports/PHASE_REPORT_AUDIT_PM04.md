# Phase Report: Audit PM04 — PMM Base Rebase Guard

Phase ID: PM04 (owner item 56)
Branch: `phase/e04-nt03-nt04-net-expiry`
Status: RESOLVED on the development branch

## Objective

Constrain `pmm_set_base_address` rebasing to initialization so a rebase can
never silently reinterpret outstanding frame identities, and run the ledger's
focused regression (rebase across a live host allocation with frame identity
and accounting comparison).

## Survey findings

- `pmm_set_base_address` (kernel/mm/pmm.c) redefines frame identity: every
  address the allocator issues or accepts is
  `pmm_base_address + frame_index * PAGE_SIZE`. Changing the base after any
  allocation or release silently reinterprets every outstanding frame and
  breaks release-path arithmetic for addresses computed under the old base.
- Call-site census (33 sites): production code never calls it. The
  production path is `pmm_init_from_mmap` -> `pmm_init`, which leaves the
  base at 0; that is correct for the normalized memory map, where the frame
  index equals the absolute physical page number
  (`start_frame = region->base / PAGE_SIZE`).
- Every caller is a host test fixture that calls `pmm_set_base_address`
  immediately after `pmm_init` (while the bitmap is all-used and no frame
  has been issued) with a page-aligned host pool, then releases frames by
  pool-derived addresses. No fixture rebases after allocator activity; the
  re-init loops (for example `tests/unit/mm/test_vmm.c`) call `pmm_init`
  again before each rebase.

## Changes

### `kernel/mm/pmm.c`, `kernel/include/zefite/mm/pmm.h`

- New `pmm_identity_established` flag, set under `pmm_lock` by every
  successful public allocation path (`pmm_alloc_frame`,
  `pmm_alloc_frame_below`, `pmm_alloc_frames`) and every successful release
  path (`pmm_free_frame`, `pmm_free_frames`); reset by `pmm_init`.
- `pmm_set_base_address` now returns `int` and refuses, leaving the previous
  base and all accounting untouched:
  - `PMM_BASE_ERR_ACTIVE` once frame identity is established (no rebase
    across live or released allocations);
  - `PMM_BASE_ERR_UNALIGNED` for non-page-aligned bases, which would break
    the frame-address arithmetic.
  The check runs inside the `pmm_lock` critical section, so a concurrent
  allocation cannot slip between the check and the base change.
- Contract documented in `pmm.h`: production initializes with base 0 via
  `pmm_init_from_mmap`; rebasing is an initialization-time operation for the
  host test harness.

### Tests (`tests/unit/mm/test_pmm.c`)

- New `test_pmm_rebase_identity_guard`:
  - rebase accepted immediately after `pmm_init`;
  - rebase across a live allocation refused with base, frame identity
    (`pmm_is_frame_used`), and accounting (`free`/`used` counts) preserved,
    and the next allocation still maps to the same physical frame;
  - rebase after a release refused (identity persists once any
    base-relative address was issued or accepted);
  - unaligned base rejected with the base unchanged;
  - fresh `pmm_init` re-enables rebasing (harness re-setup keeps working).

## Evidence

- Build: clean, gcc 16.2.0 MinGW UCRT, CMake+Ninja (`build/b02`).
- Tests: `ctest --test-dir build/b02 -j4` — 140/140 pass, including
  `unit_tests_pmm` with the new guard test (`[PASS]
  test_pmm_rebase_identity_guard`). All 33 fixture call sites retain their
  init-then-rebase ordering, so no fixture behavior changed.
- Determinism: independent build dirs produce bit-identical images —
  kernel `34A0ACD9`, EFI `46E55DA9`; live USB image SHA-256
  `0FD329F4F5566FBDEB496BB04EC4E558F1DFA9954F54DD00F8BE4950BBE95C09`
  reproduced twice (build script determinism check).
- QEMU: headless boot PASS (firmware handoff, read-only live root,
  `/etc/version` read, disk digest match) and VGA boot PASS (32-bpp
  framebuffer initialized). Serial log contains no PMM errors.

## Remaining limitations

- Callers that ignore the new `int` return keep the old base silently;
  the contract is documented in `pmm.h` and every current caller is a
  fixture whose ordering is proven by the survey and the suite.
- The rebase guard is exercised on host builds only; the production kernel
  never rebases, so QEMU coverage proves no boot regression rather than
  the guard itself.
- The concurrency exclusion of the check-and-set window follows from the
  `pmm_lock` critical section by inspection; no multi-threaded rebase race
  test was added (no caller rebases concurrently).
