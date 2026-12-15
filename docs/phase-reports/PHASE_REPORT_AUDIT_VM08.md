# Phase Report: Audit VM08 — Memory Mapping Contract ADR

Phase ID: VM08 (owner items 19-26, 28, 37-41, 104, 160)
Branch: `phase/e04-nt03-nt04-net-expiry`
Status: RESOLVED on the development branch (contract documented; future hardening owner-gated)

## Objective

Define private versus shared mappings, frame lifetime and CPU feature
enablement in a single memory ADR, per the ledger's proposed action, and run
the regression check that is executable today: effective access per level and
address space, and local invalidation before frame reuse.

## Survey findings (verified against 1dba712)

- The finding's NX claim is stale. `vmm_init` calls `vmm_detect_cpu_features`
  (`kernel/mm/vmm.c:727`, `453-477`) in the production boot path: CPUID
  0x80000001 EDX bit 20, EFER.NXE, `VMM_FLAG_NO_EXEC` honored only when NX is
  on. The PE span parser rejects writable executable image sections
  (`kernel/mm/vmm.c:533-537`). EFER.SCE (`boundary.c:56`) and EFER.NXE are
  independent MSR bits.
- User roots (`vmm_create_user_pml4`, `kernel/mm/vmm.c:989-1015`) clone PML4
  entries 256..511 from the kernel root by value under `vmm_lock` — snapshot
  semantics. A kernel upper-half mapping installed after a user root exists
  is invisible to that root.
- SYSCALL does not switch CR3 (no `write_cr3` outside `kernel/mm/vmm.c`), so
  the kernel runs on the loaded user root during syscalls and sees the kernel
  upper half only through the snapshot. Safety rests on the ordering "all
  kernel upper-half mappings before the first user root". It holds today: the
  only post-boot kernel mapping API, `vmm_map_mmio`
  (`kernel/mm/vmm.c:919-963`), is called by AHCI (`ahci.c:466`) and NVMe
  (`nvme.c:500`) during probe, which precedes user-process creation. Nothing
  enforces the ordering.
- `vmm_destroy_user_pml4` (`kernel/mm/vmm.c:1017-1117`): switches back to the
  kernel root if the destroyed root is active, walks user entries 0..255
  only, frees leaf frames only when `free_user_frames` is true, always frees
  intermediate tables and the root, and skips huge leaves with a serial
  warning without freeing their subtree (documented leak path; no production
  huge user leaves).
- `aspace_ref`/`aspace_unref` refcount the container only
  (`kernel/mm/aspace.c`); leaf frames are not refcounted. Mapping one frame
  into two user roots and destroying both would double-free it. No production
  path shares user leaf frames.
- TLB invalidation is local-only: `vmm_invlpg` and the CR3-reload
  `vmm_flush_tlb_all` (`kernel/include/zefite/mm/vmm.h:70-82`); bulk unmap
  switches to one CR3 reload above `VMM_TLB_FLUSH_THRESHOLD`
  (`kernel/mm/vmm.c:377-391`). No PTE sets `VMM_FLAG_GLOBAL`, so a CR3 reload
  invalidates all translations on the executing CPU. Non-PCID CR3 switches
  give a fresh TLB per activation, so editing a non-active address space
  needs no flush. Cross-CPU shootdown does not exist (single CPU).
- SMEP/SMAP are not enabled: grep for CR4/SMEP/SMAP over `kernel/` returns
  nothing. Ring 0 can execute and directly access user pages.
- Null-page guard at activation: `vmm_init` fails with `VMM_ERR_UNSUPPORTED`
  if page 0 is mapped (`kernel/mm/vmm.c:844-852`).

## Changes

- `docs/adr/ADR-0138-MEMORY-MAPPING-CONTRACT.md` (new): records the measured
  contract (address-space layout, private versus shared mappings, frame
  ownership and lifetime, TLB invalidation, CPU feature enablement) and
  proposes owner-gated items P1-P5: kernel upper-half propagation rule,
  shared-frame ownership protocol, huge-leaf destroy accounting, SMEP/SMAP
  enablement with RFLAGS.AC staging in uaccess, and IPI TLB shootdown as an
  SMP prerequisite. Status PROPOSED; no implementation under this ADR.
- `audit/FINDINGS.md`: VM08 updated to RESOLVED with the stale NX claim
  corrected, the measured contract summarized, and the NOT RUN items named.
- This report.

No kernel, driver or test code changed in this phase.

## Evidence

- Build: `cmake --build build/b02 -j4` — up to date (docs-only change).
- Tests: `ctest --test-dir build/b02 -j4` — 141/141 pass.
- Determinism: independent build dirs bit-identical — kernel `5AA4DCD3`,
  EFI `13042178`; live USB image SHA-256
  `F604DDE425FD631EE34D77D3DA5BEA944068A8086F80EDDC7E57E35A031467CE`
  reproduced by the build script's determinism check.
- QEMU: headless boot PASS (firmware handoff, read-only live root,
  `/etc/version` read, disk digest match) and VGA boot PASS (32-bpp
  framebuffer initialized).

## Regression check disposition

- Effective permissions per level and address space: PASS —
  `unit_tests_vmm` (map/lookup, permission update, page-0 guard, canonical
  rejection) and `unit_tests_aspace` (two-space isolation, refcounted
  destruction) in the 141-test suite; kernel-root activation (W^X, null-page
  guard, NX) exercised on every QEMU boot.
- Local invalidation before frame reuse: PASS — unmap/remap cycles and the
  bulk-unmap threshold path in `unit_tests_vmm`; PMM immediate reuse with
  pre-reuse invalidation documented in ADR-0138.
- Remote invalidation before frame reuse: NOT RUN — requires SMP (ADR-0138
  P5); vacuously satisfied on the single-CPU configuration.
- Disjoint task ownership in QEMU: NOT RUN — gated on the TE01 Ring 3
  residual; kernel-side isolation is exercised by the boot tests, user-task
  disjoint ownership is not yet exercised end-to-end.

## Remaining limitations

- ADR-0138 is PROPOSED: the contract sections are verified fact; P1-P5 await
  owner approval and are not implemented.
- The "kernel upper-half mappings before the first user root" ordering is
  verified by call-site inspection only; nothing enforces it at runtime until
  P1 is approved.
- Ring 3 evidence (SMEP/SMAP effect, user-task ownership) remains gated on
  the TE01 residual and P4.
