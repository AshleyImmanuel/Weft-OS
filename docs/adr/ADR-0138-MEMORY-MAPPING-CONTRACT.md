# ADR-0138: Memory mapping contract — private versus shared mappings, frame lifetime, TLB invalidation and CPU feature enablement

- Status: PROPOSED (records the verified current contract; implementation items in "Decision requested" await owner approval)
- Date: 15 December 2026
- Deciders: Project Owner
- Related: [ADR-0004](ADR-0004-KERNEL-USER-BOUNDARY-AND-PRIVILEGE-MODEL.md), [ADR-0135](ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md), [ADR-0137](ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md), audit finding [VM08](../../audit/FINDINGS.md#vm08--architectural-gap--high)
- Prerequisites: VM01-VM07 remediated and verified; PM04 base-address guard verified; HP03 heap benchmark landed.

## Context and problem statement

Audit finding VM08 records that user roots share upper-level entries, that mapping installs caller-supplied frames, that destruction frees user leaves, that aspace references protect the container rather than individual frames, and that TLB primitives act only on the executing CPU. It asks for a single documented contract before enabling SMP or relying on NX, and claims NX is defined but not enabled.

One claim is stale: NX has been enabled in the production boot path since the W^X boot remediation (vmm_init detects NX via CPUID and sets EFER.NXE before activating the kernel root). The remaining gaps are real: SMEP and SMAP are never enabled (no CR4 access exists in the tree), kernel upper-half sharing has snapshot semantics with no documented propagation rule, leaf-frame sharing between address spaces has no ownership protocol, and huge leaves leak on user-root destruction. This ADR records the measured current state and proposes the missing decisions. It decides nothing by itself.

## Measured current state (verified against `phase/e04-nt03-nt04-net-expiry` at 1dba712, 15 December 2026)

### Address-space layout, private versus shared mappings

- The kernel root is built by `vmm_init`: image spans with W^X from the PE headers, loader snapshot, allocator bitmap, validated framebuffer, identity window, direct map. Activation fails with `VMM_ERR_UNSUPPORTED` if page 0 is mapped (null-page guard, `kernel/mm/vmm.c:844-852`).
- `vmm_create_user_pml4` (`kernel/mm/vmm.c:989-1015`) allocates a frame, zeroes it, and clones PML4 entries 256..511 from the kernel root under `vmm_lock`. Entries 0..255 stay zero.
  - Private: the user lower half (entries 0..255), one per address space.
  - Shared: the kernel upper half, cloned by value at creation time — snapshot semantics. A kernel upper-half mapping installed after a user root is created is invisible to that root. Because SYSCALL does not switch CR3 (no `write_cr3` outside `kernel/mm/vmm.c`), the kernel executes on the loaded user root during syscalls and sees the kernel only through that snapshot.
  - The invariant that makes this safe today: every kernel upper-half mapping is installed before the first user root exists. The only post-boot kernel mapping API is `vmm_map_mmio` (`kernel/mm/vmm.c:919-963`), called by AHCI (`kernel/drivers/ahci.c:466`) and NVMe (`kernel/drivers/nvme.c:500`) during driver probe, which precedes user-process creation. No rule enforces this ordering today; it must become explicit before anything probes devices after user processes exist (P1 below).
  - `VMM_FLAG_USER` is propagated to intermediate entries (`kernel/mm/vmm.c:179`); kernel upper-half entries never carry it, so kernel mappings are supervisor-only and fault in Ring 3.
- `vmm_destroy_user_pml4(pml4, free_user_frames)` (`kernel/mm/vmm.c:1017-1117`): if the root being destroyed is active, CR3 is switched back to the kernel root first; walks user entries 0..255 only and never touches kernel entries; frees leaf frames only when `free_user_frames` is true; always frees the intermediate tables and the root itself; a huge leaf (PS bit) is skipped with a serial warning and its subtree is not freed (`kernel/mm/vmm.c:1060-1062,1077-1079`). No production user root creates huge leaves, so this is a documented leak path, not an active defect (P3 below).

### Frame ownership and lifetime

- Leaf mappings install caller-supplied physical frames (`vmm_map_page`, `vmm_map_range`, `aspace_map`); the VMM allocates only its own intermediate table frames. The caller owns the backing frame.
- `aspace_ref`/`aspace_unref` refcount the container only (`kernel/mm/aspace.c`); the last unref destroys the container, calls `vmm_destroy_user_pml4(pml4, true)` and frees it. Leaf frames are not refcounted: mapping one frame into two user roots and destroying both with `free_user_frames = true` double-frees it. No production path shares a user leaf frame between two address spaces today; until a sharing mechanism exists this must stay forbidden (P2 below).
- Every freed frame returns to the PMM free list immediately and can be reallocated at once. Correctness therefore depends on the unmap-then-invalidate ordering: the unmap paths invalidate the executing CPU before the caller can reuse the frame.

### TLB invalidation

- `vmm_invlpg` is a local `invlpg` (`kernel/include/zefite/mm/vmm.h:70-75`); `vmm_flush_tlb_all` is a local CR3 reload (`kernel/include/zefite/mm/vmm.h:78-82`).
- Unmap paths invalidate the executing CPU by default (`kernel/mm/vmm.c:194-241`); bulk unmap switches from per-page `invlpg` to one CR3 reload above `VMM_TLB_FLUSH_THRESHOLD` (`kernel/mm/vmm.c:377-391`). When the modified address space is not loaded, the flush is harmless over-invalidation of the currently loaded translations.
- No PTE sets `VMM_FLAG_GLOBAL` today, so a CR3 reload invalidates every cached translation on the executing CPU.
- Mapping changes to a non-active address space need no flush: the CPU caches translations only for the loaded CR3, and the next `vmm_switch_pml4` (`kernel/mm/vmm.c:966-981`) reloads CR3 (non-PCID), giving that address space a clean TLB on activation.
- Cross-CPU invalidation does not exist. The system is single-CPU (pre-SMP), so "remote invalidation before frame reuse" is vacuously satisfied; it becomes a hard requirement the moment a second CPU can hold stale translations (P5 below).

### CPU feature enablement

- NX: enabled in the production boot path. `vmm_init` calls `vmm_detect_cpu_features` (`kernel/mm/vmm.c:727`, `453-477`), which reads CPUID 0x80000001 EDX bit 20, sets EFER.NXE, and records `vmm_nx_on`; physical address width comes from CPUID 0x80000008. `VMM_FLAG_NO_EXEC` is applied only when NX is on (`kernel/mm/vmm.c:545,572`) and dropped otherwise. The boot log reports "NX enabled" or "NX unavailable".
- W^X for the kernel image: `vmm_parse_pe_sections` rejects any writable executable image section (`kernel/mm/vmm.c:533-537`); activation fails rather than mapping W+X.
- Syscall entry: EFER.SCE, STAR, LSTAR, FMASK and KERNEL_GS_BASE are set by `boundary_init` (`kernel/arch/x86_64/boundary.c:56`). EFER.SCE and EFER.NXE are independent MSR bits; VM08's "NX defined but not enabled" reflected the pre-W^X state and is corrected here.
- SMEP and SMAP: no CR4 access exists anywhere in the tree. Ring 0 can therefore execute and directly read or write user pages. SMAP would also require RFLAGS.AC staging in the uaccess copy paths that legitimately touch user memory.

## Decision requested

Approve the contract above as the normative description of current behavior, and approve the following PROPOSED items as separate owner-authorized phases. Each stage keeps the default image bootable and the full test suite green.

### P1 — Kernel upper-half propagation rule

Either (a) freeze kernel upper-half mappings after the first user root is created — new kernel mappings limited to pre-existing ranges, or (b) share kernel upper-half PML4 entries by reference (user root entries point at the same PDPT tables) so later kernel mappings propagate at the cost of per-root copy-on-write machinery for isolation-sensitive entries. Choice (a) matches current behavior and needs only an assertion plus a documented rule; choice (b) is required only if a future subsystem must install kernel mappings after user processes exist. Acceptance for (a): a host test creating a user root before and after a late kernel mapping demonstrates the frozen semantics; QEMU boot unchanged.

### P2 — Shared-frame ownership protocol

Codify: a user leaf frame has exactly one owning address space; mapping it into a second user root is rejected, or requires an explicit shared-mapping API with a frame refcount whose last reference triggers the free. Acceptance: a host test proving double-map rejection (or refcounted teardown), and destroy paths freeing each frame exactly once.

### P3 — Huge-leaf destroy accounting

Either forbid huge leaves in user roots at map time, or account for and free them in `vmm_destroy_user_pml4`. Acceptance: a host test destroying a user root holding a huge leaf returns `pmm_get_free_frames` to its baseline.

### P4 — SMEP/SMAP enablement

Detect SMEP (CPUID leaf 7, EBX bit 7) and SMAP (EBX bit 20) in `vmm_detect_cpu_features`, set CR4.SMEP/CR4.SMAP when present, and stage RFLAGS.AC in uaccess paths that legitimately touch user memory. When absent (older CPUs, some QEMU CPU models), boot continues without them and the fact is reported on the serial boot log. Acceptance: QEMU boot with a CPU model exposing both features shows both CR4 bits set, a kernel-side dereference of a user pointer faults under SMAP where supported, and the full host suite stays green.

### P5 — Cross-CPU invalidation (SMP prerequisite)

Before any SMP phase: an IPI-based TLB shootdown with ordering rules — unmap, then shootdown, then frame reuse, with frame reuse blocked until target acknowledgements arrive. Out of scope until SMP is authorized.

## Regression evidence

Recorded in [PHASE_REPORT_AUDIT_VM08.md](../phase-reports/PHASE_REPORT_AUDIT_VM08.md); summary:

- Effective permissions per level and address space: `unit_tests_vmm` (map/lookup, permission update, page-0 guard, canonical rejection) and `unit_tests_aspace` (two-space isolation, refcounted destruction) pass in the host suite; QEMU boot exercises kernel-root activation (W^X image spans, null-page guard, NX) on every boot test.
- Local invalidation before frame reuse: `unit_tests_vmm` unmap/remap cycles; bulk-unmap threshold path covered by the same suite.
- Remote invalidation: NOT RUN — requires SMP (P5); vacuously satisfied on the single-CPU configuration.
- Disjoint task ownership in QEMU: NOT RUN — gated on the TE01 Ring 3 residual; kernel-side isolation is exercised by the boot tests, user-task disjoint ownership is not yet exercised end-to-end.
