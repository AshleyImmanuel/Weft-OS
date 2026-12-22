# Published-main audit findings

Scope: `a92b987b353db6fc8e9c8b90f7a4bbc8b4d0b27e`. IDs refer to grouped engineering findings. The numbered references are questions from the owner, and one finding can inform several questions. A classification applies to the observed behavior, not to every possible consequence listed in a question.

## How to read the records

For a source finding, reproduce the review by checking out the revision above and following the functions and lines in the order described. The expected contract and consequence, proposed correction, regression check and result are given for each record. **Implemented solution for every open record: none in Phase A.** A proposed check is not a passing test. Unless an individual result says otherwise, runtime reachability, concurrency and hardware effects remain unverified. See the [phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_A.md) for executable commands and measurements and the [coverage register](COVERAGE.tsv) for the 380 individual questions.

### Earlier ledger identifiers

The development checkout used these identifiers for its review of `a92b987`. Use the published finding for the disposition and verification record.

| Earlier ID | Subject | Published ID |
|---|---|---|
| ZEF-A-001 | Interrupt entry ABI | IR03 |
| ZEF-A-002 | Active page-table root | VM01 |
| ZEF-A-003 | Large-page operations and unmap errors | VM02, VM05 |
| ZEF-A-004 | Null page mapping | VM07 |
| ZEF-A-005 | Range arithmetic and physical address width | VM04 |

## VM01 · Confirmed defect · Critical

- Owner items: 1-8,29-33,42,292. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:315,322,328,348,375; kernel/include/zefite/mm/vmm.h:37,81; kernel/mm/aspace.c:26,85; kernel/kernel_main.c:131.
- Functions or target: vmm_init, vmm_phys_to_virt, vmm_create_user_pml4, vmm_switch_pml4, aspace_init_subsystem.
- Execution path, root cause and observed behavior: vmm_init publishes a root before mapping succeeds. It builds a 16 MiB low identity range, while the physical-address helper returns a high alias for later frames. Only vmm_switch_pml4 loads CR3. aspace_init_subsystem accepts the published root and a user root copies only the upper half.
- Expected behavior and consequence: All live code, stacks, metadata and MMIO used after a switch must be mapped. Boot code and hardware must agree on the active root. A failed construction can be mistaken for a usable root.
- Fix: Build and activate a verified kernel root per [ADR-0135](../docs/adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md): `vmm_init` builds a private root ([`struct vmm_handoff`](../kernel/include/zefite/mm/vmm.h)), physically verifies every required span, activates with `cli`/`write_cr3` plus a CR3 readback, and publishes globals only after activation (construction tree freed on failure); `kernel_main` propagates the failure and gates `[ZEFITE_KERNEL_BOOT_OK]` on it.
- Regression check: Compare hardware CR3 to the advertised root and verify continued execution through a supported context switch. Exercise allocation failure before publication.
- Result and limits: PASS. QEMU boots log `[VMM] Kernel root active: 0x0000000000004000` and the [`observe_boot.py`](../audit/observe_boot.py) QMP probe sampled `cr3=0x4000` on both samples, matching the serial-advertised root; host suite passed 138/138 at report time and 139/139 on the current HEAD; live re-sampling in the December 14 session reproduced the match. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## VM02 · Confirmed defect · High

- Owner items: 9-11. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:125,249,269,426,442.
- Functions or target: vmm_virt_to_phys, vmm_unmap_page_unlocked, vmm_set_permissions, vmm_destroy_user_pml4.
- Execution path, root cause and observed behavior: vmm_virt_to_phys recognizes a 2 MiB leaf. Other walks, including vmm_set_permissions, descend as if every directory were a table. The destruction branches release one base frame for a huge leaf.
- Expected behavior and consequence: Walkers must agree on leaf size and ownership. With large leaves these operations can touch unrelated data or leak frames. The normal mapper builds 4 KiB leaves.
- Fix: Shared level-aware walker `vmm_walk_leaf_unlocked` with level-indexed `vmm_leaf_phys` translation; `vmm_set_permissions` and the unmap paths reject `VMM_FLAG_HUGE` before mutation; `vmm_destroy_user_pml4` warns and skips huge subtrees instead of freeing one base frame.
- Regression check: Use synthetic page tables with each supported leaf size and assert permissions, translation and frame accounting.
- Result and limits: PASS. `test_vmm_huge_flag_rejected` ([test_vmm.c:263](../tests/unit/mm/test_vmm.c)) asserts entry-point rejection without corruption; `test_vmm_synthetic_huge_leaves` (AU01) verifies synthetic 2 MiB PDE and 1 GiB PDPTE leaf translation, flags lookup, `VMM_ERR_UNSUPPORTED` on `vmm_set_permissions`/`vmm_unmap_page`, `VMM_ERR_ALREADY_MAPPED` on `vmm_map_page`, and safe `vmm_destroy_user_pml4` skipping. AU01 caught and fixed a real residual bug: `vmm_set_permissions` previously checked `VMM_FLAG_HUGE` only on input flags and would have stripped the PS bit from an existing huge leaf; it now checks `level != 0 || (*pte & VMM_FLAG_HUGE) != 0` before mutation. 149/149 CTest. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md), [AU01 report](../docs/phase-reports/PHASE_REPORT_AUDIT_AU01.md)

## VM03 · Confirmed defect · Medium

- Owner items: 12-13. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:36,44,73,78,186.
- Functions or target: get_or_create_table, vmm_map_page_unlocked, vmm_map_range.
- Execution path, root cause and observed behavior: get_or_create_table links each successful allocation immediately. vmm_map_page_unlocked returns on subsequent allocation failure. Range rollback visits earlier mapped leaves and misses intermediate tables of the failing page.
- Expected behavior and consequence: A failed mapping should restore its starting page-table state. Repeated allocation failures can consume table frames.
- Fix: `vmm_map_page_unlocked` tracks newly linked parent tables (`first_new`) and unwinds only those on allocation failure; `vmm_map_range` rolls back via `vmm_unmap_page_unlocked`, which reclaims emptied intermediate tables.
- Regression check: Fail each intermediate allocation separately and compare the root and free-frame count before and after.
- Result and limits: PASS. The B01 criterion exhausted the allocator at root/PDPT/PD/PT levels with exact free-count checks and then completed a successful retry; a range straddling two page tables rolled back its new leaf and preserved the neighbor. `test_bootstrap_allocation_failure` ([test_vmm.c:31](../tests/unit/mm/test_vmm.c)) and `test_range_failure_preserves_neighbor` ([test_vmm.c:73](../tests/unit/mm/test_vmm.c)); 153/153 CTest at report time. The B01 scope note about root activation is closed by the B02 report. [Remediation reports](../docs/phase-reports/PHASE_REPORT_AUDIT_B01.md)

## VM04 · Potential defect · High

- Owner items: 14-16. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:177,181,184,201,205; kernel/include/zefite/mm/vmm.h:21.
- Functions or target: vmm_map_range, vmm_unmap_range, vmm_map_page_unlocked.
- Execution path, root cause and observed behavior: Range operations round lengths by addition and form per-page addresses without first validating the entire interval. PTE construction masks address bits instead of checking the CPU's supported physical width.
- Expected behavior and consequence: An unrepresentable range must fail before any mapping changes. Reachability depends on the caller and CPU.
- Fix: `vmm_range_pages` performs overflow-safe page rounding with canonical half-open bounds; `vmm_check_phys_range` rejects physical addresses beyond the CPUID 0x80000008 width; `vmm_align_span` uses checked rounding; map and unmap run both preflights before any mutation.
- Regression check: Boundary tests on the mapping contract should check rejection and unchanged page tables.
- Result and limits: PASS. `test_vmm_range_overflow_checks` ([test_vmm.c:285](../tests/unit/mm/test_vmm.c)) asserts rejection with unchanged page tables; 138/138 CTest and QEMU boots at report time. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## VM05 · Confirmed defect · High

- Owner items: 17-18,34-35. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:201,211,219; kernel/mm/aspace.c:169,174,179,180.
- Functions or target: vmm_unmap_range, aspace_unmap.
- Execution path, root cause and observed behavior: aspace_unmap frees frames before removing translations. vmm_unmap_range discards individual results. The caller decrements mapped_pages using the requested range even if some pages were absent.
- Expected behavior and consequence: Mapping removal and accounting must refer to mappings actually removed. A hole can conceal failure or reduce unrelated accounting.
- Fix: `aspace_unmap` removes each translation with `vmm_unmap_page_ex` before releasing the frame, counts actual removals, and adjusts `mapped_pages` by what was really removed; `vmm_unmap_range` tracks per-page results in `first_error` instead of discarding them.
- Regression check: Unmap resident, mixed and missing ranges and compare page-table state, ownership and mapped_pages.
- Result and limits: PASS. `test_aspace_unmap_holes_and_perm_preflight` ([test_aspace.c:294](../tests/unit/mm/test_aspace.c)) matches the finding's regression check; 138/138 CTest, headless and VGA QEMU boots, deterministic image SHA-256 at report time. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## VM06 · Confirmed defect · Medium

- Owner items: 36. Status: RESOLVED on the development branch.
- Source: kernel/mm/aspace.c:268,289,291,294.
- Functions or target: aspace_set_permissions.
- Execution path, root cause and observed behavior: aspace_set_permissions changes each page before checking the next. A later lookup failure leaves an already-modified prefix.
- Expected behavior and consequence: Failure must preserve the documented protection contract. The caller cannot tell which earlier pages changed.
- Fix: `aspace_set_permissions` preflights the full range through `vmm_get_page_flags` under the same spinlock before any mutation.
- Regression check: A range with a missing final page should preserve the initial permissions on failure.
- Result and limits: PASS. The regression at [test_aspace.c:313](../tests/unit/mm/test_aspace.c) asserts a three-page update whose final page is missing returns `ASPACE_ERR_NOT_FOUND` and preserves the initial flags. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## VM07 · Confirmed defect · Medium

- Owner items: 27. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:328; kernel/mm/mmap.c:37.
- Functions or target: vmm_init.
- Execution path, root cause and observed behavior: vmm_init requests a present, writable identity mapping starting at VA zero, although the allocator reserves physical page zero.
- Expected behavior and consequence: The constructed kernel root should guard null access. Runtime behavior under firmware CR3 is a separate question.
- Fix: The host identity map starts at `PAGE_SIZE`, excluding virtual address zero, and the live path fails with `VMM_ERR_UNSUPPORTED` before the CR3 switch if any leaf PTE exists at VA 0.
- Regression check: Inspect the constructed PTE present bit directly. A zero translation result alone is ambiguous.
- Result and limits: PASS. [test_vmm.c:51](../tests/unit/mm/test_vmm.c) inspects the constructed root and asserts the guard page at VA 0 remains unmapped; QEMU boots show the root active and the CR3 probe matching. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## PM01 · Confirmed defect · High

- Owner items: 43-47,57. Status: RESOLVED on the development branch.
- Source: kernel/mm/pmm.c:27,57,122,229,240.
- Functions or target: pmm_init_from_mmap, pmm_free_frame, pmm_free_frames, mark_frame_free_unlocked.
- Execution path, root cause and observed behavior: pmm_init marks all frames used and selectively frees usable frames. pmm_free_frame clears the same bit for any in-range nonzero used frame. pmm_free_frames checks individual resulting indices but does not validate the complete range before mutation.
- Expected behavior and consequence: Only live, allocator-owned frames may return to the pool. A reservation can be lost and partial releases can change accounting. Repeated free of an already clear bit does not decrement twice.
- Fix: Dedicated PMM free-status codes ([pmm.h](../kernel/include/zefite/mm/pmm.h)); `validate_release_unlocked` checks frame zero, range, reservation and allocation state; `pmm_free_frame`/`pmm_free_frames` validate the complete range before any mutation; page 0 and the bitmap backing are registered as permanent reservations.
- Regression check: Test reserved, allocated, already-free and partially invalid ranges. Compare allocator counts and reservation state.
- Result and limits: PASS. `test_pmm_invalid_free` ([test_pmm.c:110](../tests/unit/mm/test_pmm.c)) covers unaligned, zero, out-of-bounds, double-free (`ERR_STATE`) and partially invalid ranges; `test_pmm_reserved_release_rejected` (AU01) directly asserts `PMM_FREE_ERR_RESERVED` on both single-frame and multi-frame atomic releases touching a reserved frame while preserving accounting and neighbor releasability; 149/149 CTest. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md), [AU01 report](../docs/phase-reports/PHASE_REPORT_AUDIT_AU01.md)

## PM02 · False positive · Low

- Owner items: 48. Status: CLOSED for this narrow claim. No correction required.
- Source: kernel/mm/mmap.c:16,19,20,87; kernel/mm/pmm.c:83,110; tests/unit/mm/test_mmap.c:137.
- Functions or target: emit_region, mmap_parse, pmm_init_from_mmap.
- Execution path, root cause and observed behavior: mmap_parse emits usable spans rounded inward before pmm_init_from_mmap computes frame indices. Alignment is enforced at the producer of the production boot map.
- Expected behavior and consequence: Only complete usable frames enter the free pool on this path.
- Proposed action: Retain the producer contract.
- Regression check: Existing page-alignment and overlapping-region host tests.
- Result and limits: PASS for the host memory-map tests, including page alignment and overlap. This disposition is limited to normalized boot-map input.

## PM03 · Performance concern · Medium

- Owner items: 52-55. Status: RESOLVED on the development branch.
- Source: kernel/mm/pmm.c:88,153,189,199,225.
- Functions or target: pmm_init_from_mmap, pmm_alloc_frame, pmm_alloc_frames.
- Execution path, root cause and observed behavior: The bitmap spans the highest usable address. Contiguous allocation starts scanning at frame one with interrupts masked. Single-frame allocation already uses a search hint.
- Expected behavior and consequence: Sparse maps and fragmented contiguous requests can increase memory and latency. No measured regression or replacement algorithm is established.
- Fix: Single-frame allocation resumes at a persistent cursor (`last_search_idx`) with wrap-around instead of restarting at bit zero; `pmm_alloc_frame_below` enforces ceiling-constrained scans; bitmap introspection helpers expose the allocator's footprint.
- Regression check: Compare contiguous and single-frame requests on dense, sparse and fragmented maps.
- Result and limits: PASS. `test_pmm_cursor_wrap_and_alloc_below` ([test_pmm.c:206](../tests/unit/mm/test_pmm.c)) preserves a straddling run and enforces the ceiling. The measured bitmap-bytes and worst interrupt-disabled-time study the finding proposed has since been produced: [PMM_SCALABILITY_MEASUREMENT.md](../docs/architecture/PMM_SCALABILITY_MEASUREMENT.md) records a scale-invariant bitmap footprint of 0.0031% of RAM (64 MiB-16 GiB asserted, 1 GiB live-map cross-check), algorithm-exact scan lengths (worst single-frame 100% of N on a stranded-tail map, under 60 bits at up to 90% occupancy otherwise; contiguous-8 bounded by N+count-2 bits, not 2N) and an analytic interrupt-disabled bound of roughly 1-2 ms at 4 GiB, with hardware cycle timing NOT RUN. Fragmentation finding: at 90% occupancy, 8-frame contiguous requests succeeded on 0 of 200 random maps, walking the full scan bound before failing. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md), [measurement phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_PM03.md)

## HP01 · Confirmed defect · High

- Owner items: 59-61,65-68. Status: RESOLVED on the development branch.
- Source: kernel/mm/heap.c:40,51,78,89,128,137,151,227,261.
- Functions or target: kmalloc_expand, heap_coalesce_block_unlocked, ptr_to_valid_block, kfree, krealloc.
- Execution path, root cause and observed behavior: kmalloc_expand appends an arena to the block list without checking overlap or adjacency. Coalescing uses list neighbors, and pointer lookup uses global bounds and a magic value. krealloc does not require an allocated block.
- Expected behavior and consequence: Coalescing must stay within contiguous storage. Only a live allocation may be resized. The current bookkeeping can claim a gap as usable heap.
- Fix: Heap arenas are registered with overlap rejection (`arena_overlaps`/`arena_register`) and `kmalloc_expand` validates the extent before writing headers; coalescing merges only physically adjacent blocks and clears absorbed magic values; `kfree`/`krealloc` require live block-membership proof via `lookup_block_unlocked`.
- Regression check: Use disjoint and overlapping test arenas. Check that allocations stay within one arena and resizing a freed allocation fails.
- Result and limits: PASS. [test_heap.c:212-248](../tests/unit/mm/test_heap.c) covers disjoint and overlapping arenas, cross-gap non-coalescing, and freed-pointer `krealloc` returning NULL; CTest 138/138, clean build byte-identical, headless and VGA QEMU boots at report time. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## HP02 · Confirmed defect · High

- Owner items: 62-64. Status: RESOLVED on the development branch.
- Source: kernel/mm/heap.c:15,29,59,117,158,175,233.
- Functions or target: align_memory_region, heap_split_block_unlocked, kmalloc, krealloc.
- Execution path, root cause and observed behavior: Alignment, split thresholds and region ends use unchecked addition. An oversized request can have a much smaller rounded size.
- Expected behavior and consequence: Every successful allocation must cover the full request. Overflow must leave the arena untouched.
- Fix: `align_memory_region` uses checked addition, `checked_align_up` bounds rounding, `kmalloc` rejects sizes above `SIZE_MAX/2` before arithmetic, and block splitting uses a subtraction-based threshold.
- Regression check: Boundary tests for align, split and region end must check unchanged accounting.
- Result and limits: PASS. [test_heap.c:250-267](../tests/unit/mm/test_heap.c) asserts `SIZE_MAX` and `SIZE_MAX-8` allocation and reallocation are rejected with unchanged free-byte accounting; align-boundary initialization rejections are covered at [test_heap.c:20](../tests/unit/mm/test_heap.c). [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## BT01 · Confirmed defect · High

- Owner items: 70,290-291,293-295. Status: RESOLVED on the development branch.
- Source: kernel/kernel_main.c:58,117,148,157,180,442,455; kernel/mm/heap.c:100.
- Functions or target: init_arch, init_memory, init_tasks, kernel_main, kmalloc_init.
- Execution path, root cause and observed behavior: init_arch emits BOOT_OK before memory validation. init_memory skips heap setup on contiguous allocation failure and still returns success. kernel_main enters its polling/halt loop even when memory or task setup fails.
- Expected behavior and consequence: Readiness must follow essential stages. Failure should identify the stage and stop before dependent work.
- Fix: `init_memory`/`init_tasks` failures print `[ZEFITE_KERNEL_BOOT_FAILED] memory/tasks` and return before the event loop; `vmm_init` and heap allocation failures propagate as errors; `[ZEFITE_KERNEL_BOOT_OK]` is emitted only after memory and task setup succeed and no longer from `init_arch`.
- Regression check: Boot normally and with controlled failed stages. Check the last stage, absence of readiness on failure, and event-loop entry.
- Result and limits: PASS. The QEMU heap-exhaustion fixture reaches `HLT=1` with no task, VFS or boot-success markers in the serial trace ([PHASE_REPORT_AUDIT_B01.md](../docs/phase-reports/PHASE_REPORT_AUDIT_B01.md)); the fixture driver `tests/e2e/test_boot_heap_exhaustion.py` prints `PASS: heap allocation failure stopped boot before tasks and readiness; guest halted`, reproduced again in the December 14 session. [Remediation report](../docs/phase-reports/PHASE_REPORT_B02_VMM_ACTIVATION.md)

## BT02 · Confirmed defect · High

- Owner items: 126-127. Status: RESOLVED on the development branch.
- Source: kernel/arch/x86_64/boot.asm:12; kernel/arch/x86_64/pit.c:25; kernel/core/sync.c:35; kernel/kernel_main.c:455,461.
- Functions or target: _start, pit_init, spinlock_irqrestore, kernel_main.
- Execution path, root cause and observed behavior: _start clears IF. PIT setup unmasks its PIC line. Lock exit restores saved flags. The normal event loop executes HLT with no explicit global interrupt-enable step on this path.
- Expected behavior and consequence: After safe initialization, timer interrupts must make observable progress and wake the idle CPU.
- Fix: `kernel_main` calls `cpu_interrupts_enable` only after all boot and IRQ initialization, then verifies PIT tick progress across `hlt()`; no progress prints `[ZEFITE_KERNEL_BOOT_FAILED] irq` and returns; `[IRQ] Interrupts enabled (PIT tick verified)` precedes `[ZEFITE_KERNEL_BOOT_OK]`.
- Regression check: Sample actual IF, halt state and progress after initialization in a disposable guest.
- Result and limits: PASS. The C01 verification row `Hardware CR3 & BT02 interrupt probe` returned exit 0 with `if_enabled=true, halted=1`; the observer ([observe_boot.py](../audit/observe_boot.py)) fails when IF reads disabled; serial log ordering matches code order at [kernel_main.c:509](../kernel/kernel_main.c). [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_C01.md)

## SC01 · Confirmed defect · High

- Owner items: 77-81,94-95,101-102,352. Status: RESOLVED on the development branch.
- Source: kernel/sched/sched.c:124,140,143,152,153,185,195; kernel/arch/x86_64/switch.asm:15; kernel/sched/thread.c:7.
- Functions or target: sched_yield, sched_on_timer_tick, thread_switch_asm.
- Execution path, root cause and observed behavior: sched_yield publishes next and ignores address-space switch status before restoring interrupt state on the old stack. The host branch omits the hardware operations. Timer-hook readers also bypass the setter locks.
- Expected behavior and consequence: Current thread, stack and address space must describe one execution context. Conditional interrupt restoration creates a transition window when IF was set.
- Fix: The scheduler completes the address-space switch before publishing the next current thread, restores interrupts only after the assembly stack switch on the resumed stack, and runs the timer tick under `spinlock_irqsave`.
- Regression check: Exercise actual switch-and-resume with a timer and verify stack owner, address space and flags at resumption.
- Result and limits: PASS. `unit_tests_sched` 7/7 and the QEMU switch/preemption probe `[C01_QEMU_SWITCH_PASS]` verifying stack alignment, IF=1, `TSS.RSP0` and CR3 at resume ([PHASE_REPORT_AUDIT_C01.md](../docs/phase-reports/PHASE_REPORT_AUDIT_C01.md)). Limit: per-CPU scheduler state for future SMP remains tracked under SC04.

## SC02 · Confirmed defect · High

- Owner items: 82-85,96,163-166. Status: RESOLVED on the development branch.
- Source: kernel/sched/sched.c:42,70,132; kernel/sched/process.c:267,364,378; kernel/sched/thread.c:131.
- Functions or target: sched_add_thread, sched_yield, process_exit, process_destroy, thread_destroy.
- Execution path, root cause and observed behavior: Enqueue overwrites state without checking membership. Process exit marks threads terminated without dequeuing them. Selection marks the head running without a state check. Process destruction releases handles and address space without reclaiming its threads.
- Expected behavior and consequence: An exited thread must never run again and its resources must outlive the last scheduler reference.
- Fix: Ready-queue and reap-queue membership flags plus enqueue guards prevent duplicate insertion and queueing of terminated threads; `sched_reclaim_thread` defers freeing the current thread; process exit and destroy detach and reclaim their threads; the boot loop reaps terminated threads each iteration.
- Regression check: Test duplicate enqueue, exit while queued, and final resource counts after reap.
- Result and limits: PASS. `test_sched_membership_and_deferred_reclaim` and `test_process_exit_detaches_and_destroy_reclaims_threads` confirmed in the C01 PASS table; idle-loop reap at [kernel_main.c:514](../kernel/kernel_main.c). [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_C01.md)

## SC03 · Confirmed defect · High

- Owner items: 86-91,313. Status: RESOLVED on the development branch.
- Source: kernel/sched/thread.c:61,78,102,116,126; kernel/arch/x86_64/switch.asm:15,31; CMakeLists.txt:18.
- Functions or target: thread_create, thread_switch_asm, thread_trampoline.
- Execution path, root cause and observed behavior: A new thread restores eight GPRs and returns to a C trampoline at the aligned top of the allocation. The initial frame lacks normal C-entry alignment and caller home space. A small nonzero stack size is accepted. The switch saves no XMM state.
- Expected behavior and consequence: New stacks must fit the bootstrap frame and obey the Microsoft x64 ABI. Nonvolatile state must survive a switch.
- Fix: `THREAD_MIN_STACK_SIZE` (4096 bytes) is enforced at thread creation; the initial frame carries `caller_ret` plus a 32-byte shadow space with entry RSP congruent to 8 mod 16; the kernel compiles with `-mgeneral-regs-only` so no XMM state crosses the switch.
- Regression check: Check assembly-to-C entry alignment, minimum-size rejection and preservation of nonvolatile register values.
- Result and limits: PASS. `test_thread_min_stack_and_abi_frame` ([test_thread.c:131](../tests/unit/sched/test_thread.c)) checks min-size rejection and the 8-mod-16 alignment plus shadow space; a clean-build objdump scan found zero SSE/XMM instructions in the switch path; QEMU boots pass. Limits: stack guard pages and Ring 3 extended-state saving remain deferred to VM08 and Ring 3 bring-up. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_C01.md)

## IR01 · Confirmed defect · High

- Owner items: 105-106. Status: RESOLVED on the development branch.
- Source: kernel/arch/x86_64/pit.c:7; kernel/core/irq.c:124,129; kernel/core/timer.c:63; kernel/sched/sched.c:195.
- Functions or target: irq_dispatch, pit_interrupt_handler, timer_on_tick, sched_on_timer_tick, sched_yield, thread_trampoline.
- Execution path, root cause and observed behavior: irq_dispatch previously ran the handler before ctrl->send_eoi(irq), allowing pit_interrupt_handler -> timer_on_tick -> sched_on_timer_tick -> sched_yield -> thread_switch_asm to context-switch away before controller EOI.
- Fix: Added irq_in_dispatch, irq_request_reschedule, irq_is_resched_pending, and irq_set_resched_hook in kernel/core/irq.c; sched_init registers sched_on_irq_exit and sched_yield defers switches while irq_in_dispatch() is true so ctrl->send_eoi(irq) completes before post-EOI rescheduling (preserving direct non-IRQ sched_on_timer_tick switches), and thread_trampoline re-enables interrupts on first IRQ-triggered entry into a newly spawned thread.
- Regression check: Record handler, EOI and switch order with a runnable peer, then verify repeated hardware ticks.
- Result and limits: PASS. test_irq_deferred_reschedule_after_eoi in unit_tests_irq verified 1. handler -> 2. EOI -> 3. reschedule ordering (including nested dispatch); test_preemption_deferred_until_after_eoi in unit_tests_preempt verified 1. handler -> 2. EOI -> 3. switch ordering across repeated PIT timer ticks with runnable peer threads. All 138 registered CTest targets plus headless and VGA QEMU live-USB boots passed.

## IR02 · Confirmed defect · High

- Owner items: 107-113. Status: RESOLVED on the development branch.
- Source: kernel/core/timer.c:33,48,52,56,80,92,117,122,159.
- Functions or target: timer_on_tick, timer_register_event, timer_cancel_event, timer_get_uptime_ms, timer_sleep_ms.
- Execution path, root cause and observed behavior: timer_on_tick previously dropped timer_lock around callbacks while holding raw curr->next pointers; one-shot nodes remained linked after expiry; timer_register_event allowed duplicate active registration and unchecked tick/deadline arithmetic; timer_get_uptime_ms and timer_sleep_ms used unchecked arithmetic and busy-spun with pause.
- Fix: Added dispatch_seq stamp guarding single-tick re-scans in timer_on_tick so due one-shots unlink before callback invocation and lock re-entry re-scans from event_list_head safely across callback self-cancel, peer-cancel, and self-re-registration; rejected duplicate linked registration in timer_register_event; added overflow-checked timer_ms_to_ticks, timer_ticks_to_uptime_ms, and timer_compute_sleep_deadline helpers plus hlt-capable timer_sleep_ms.
- Regression check: Exercise ordinary cancellation, callback cancellation, re-registration, one-shot expiry and time boundaries.
- Result and limits: PASS. unit_tests_timer (test_timer_duplicate_and_oneshot_unlink, test_timer_callback_self_and_peer_cancel, test_timer_callback_self_reregister, test_timer_overflow_guards), unit_tests_preempt, all 138 registered CTest targets, and headless/VGA QEMU live-USB boots passed.

## IR03 · Confirmed defect · High

- Owner items: 115-117. Status: RESOLVED on the development branch.
- Source: kernel/arch/x86_64/interrupts.asm:12,39,46,111,135,162,181; CMakeLists.txt:18.
- Functions or target: isr_common_stub, irq_common_stub.
- Execution path, root cause and observed behavior: Long-mode hardware aligns the interrupted stack before building its frame. With five hardware slots and a normalized vector/error pair, 15 GPR pushes leave RSP aligned. Subtracting 40 then misaligns the pre-call stack. No CLD or extended-state save precedes C.
- Expected behavior and consequence: Each IRQ/exception C call needs an aligned pre-call stack, home space, clear DF and a documented register-preservation policy. Prior ledger attribution to random interrupted-stack parity is unsupported.
- Proposed action: Specify the frame and verify emitted assembly against the ABI. Couple extended-state handling with the compiler policy.
- Regression check: Use a benign instrumented QEMU IRQ to observe C-entry alignment, DF and preserved state. Prior QEMU fault trace is a historical observation only.
- Phase A identified the ABI alignment, DF, and SSE-policy defects by source inspection. IR03 now uses a shared `COMMON_STUB` in `interrupts.asm` (`and rsp, -16`, `sub rsp, 32`, `cld`, `mov rsp, rbx`) and compiles all kernel/EFI C with `-mgeneral-regs-only`. `objdump` confirmed zero vector/SSE instructions in `BOOTX64.EFI` and `zefite_kernel.exe`, `test_interrupt_frame_abi_layout` verified the 176-byte frame contract, and a standalone QEMU/OVMF probe verified `DF=0`, 16-byte frame alignment, and full GPR/`DF` preservation across aligned/misaligned `int $0x20` and a recoverable hardware `#PF`. All 138 registered tests passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_IR03.md)

## UA01 · Confirmed defect · Critical

- Owner items: 128-131,133-139. Status: RESOLVED on the development branch.
- Source: kernel/syscall/uaccess.c:5,34,51,63,77,81,95; kernel/arch/x86_64/exceptions.c:51,60; kernel/mm/fault.c:6,94.
- Functions or target: validate_user_ptr, validate_user_string, copy_from_user, copy_to_user, exception_handler, page_fault_dispatch.
- Execution path, root cause and observed behavior: Range and alignment checks precede direct user-memory accesses. They do not establish mapping, effective write access or fault recovery. Unhandled exceptions reach kpanic_with_frame. No production registration of a recovery handler was found in the linked boot path.
- Expected behavior and consequence: An invalid user buffer should give a bounded syscall error. An ordinary app fault must remain local to that process.
- Fix: `uaccess_validate_range_in_aspace` validates page-by-page PTE permissions, [`uaccess_asm.asm`](../kernel/arch/x86_64/uaccess_asm.asm) provides fault-safe copy and string helpers with fixup-slot recovery, Ring 3 page faults are contained via `exception_contain_user_fault` while Ring 0 faults still panic, and the handler is registered during `init_memory`.
- Regression check: Check inaccessible, cross-page and read-only buffers with isolated user tasks. A peer and the kernel must keep making progress.
- Result and limits: PASS. `unit_tests_uaccess_fault` and a bare-metal Ring 3 #PF probe with `handled_faults=3/unhandled=0`; 139/139 CTest; QEMU live-USB boot and determinism hashes ([PHASE_REPORT_AUDIT_UA01.md](../docs/phase-reports/PHASE_REPORT_AUDIT_UA01.md))

## SY01 · Confirmed defect · High

- Owner items: 140-145,150. Status: RESOLVED on the development branch.
- Source: kernel/arch/x86_64/syscall_entry.asm:11,22,41,47,78; kernel/arch/x86_64/tss.c:6,14; kernel/sched/sched.c:140.
- Functions or target: syscall_entry_stub, tss_set_rsp0, sched_yield.
- Execution path, root cause and observed behavior: Fast entry previously relied on static early RSP0 and global scratch state without per-thread stack updates across scheduler switches, reserved 40 bytes after 16 pushes (misaligning the C call), lacked DF=0, and did not validate Ring 3 RCX/RSP before restoring user RSP and executing sysretq.
- Fix: Added `kernel_stack_top` in [thread.h](../kernel/include/zefite/sched/thread.h) / [thread.c](../kernel/sched/thread.c) and `sched_set_rsp0_hook` in [sched.h](../kernel/include/zefite/sched/sched.h) / [sched.c](../kernel/sched/sched.c), wired to `tss_set_rsp0` in [kernel_main.c](../kernel/kernel_main.c) so `sched_yield` updates both `TSS.RSP0` and `zefite_active_kernel_rsp0`. Updated [syscall_entry.asm](../kernel/arch/x86_64/syscall_entry.asm) to reject zero `zefite_active_kernel_rsp0`, clear `user_rsp_scratch`, enforce `and rsp, -16` + `sub rsp, 32` + `cld` before `syscall_dispatch_entry`, validate lower-half Ring 3 `RCX` and `[RSP]` (`[0x1000, 0x00007FFFFFFFFFFF]`, aborting via `syscall_invalid_return_abort`), sanitize `R11`, and documented the contract in [SYSCALL_ABI.md](../docs/architecture/SYSCALL_ABI.md). Added `syscall_validate_sysret_frame` in [syscall.c](../kernel/syscall/syscall.c).
- Regression check: Inspect C entry and user return via a supported Ring 3 test and check stack ownership across switches.
- Result and limits: PASS (with Ring 3 hardware execution caveat). `test_sched_rsp0_hook_updates_on_switch` (`unit_tests_sched`), `test_assembly_frame_layout` and `test_sysret_frame_validation` (`unit_tests_syscall_dispatch`), `138/138` CTest targets, `objdump` disassembly of `syscall_entry_stub`, and headless/VGA QEMU live-USB boots passed; live Ring 3 `syscall`/`sysretq` hardware transition awaits Ring 3 user-task bring-up. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_SY01_SY02.md)

## SY02 · Confirmed defect · High

- Owner items: 151-156. Status: RESOLVED on the development branch.
- Source: kernel/syscall/syscall.c:58,70,72,85,101,107,138,151,181; kernel/sched/process.c:315.
- Functions or target: sys_waitpid_handler, sys_mmap_handler, sys_mprotect_handler, sys_sleep_handler, process_wait.
- Execution path, root cause and observed behavior: `sys_waitpid_handler` previously called `process_wait` before `copy_to_user`, destroying a zombie child even if status delivery failed; `sys_mmap_handler` used a process-global `next_user_mmap_addr`; `sys_mmap_handler` and `sys_mprotect_handler` translated `SYS_PROT_WRITE` and `SYS_PROT_EXEC` independently without enforcing W^X or rejecting unknown bits; `sys_sleep_handler` busy-yielded in a loop.
- Fix: Added non-consuming `process_wait_peek` in [process.h](../kernel/include/zefite/sched/process.h) / [process.c](../kernel/sched/process.c) and `check_user_write_mapping` in [syscall.c](../kernel/syscall/syscall.c) so `sys_waitpid_handler` checks alignment/range/mapped write permissions and copies status before reaping. Added per-process `mmap_next_addr`, `aspace_get_page_flags`, and `aspace_find_free_region` in [aspace.h](../kernel/include/zefite/mm/aspace.h) / [aspace.c](../kernel/mm/aspace.c) for isolated hintless `SYS_mmap` allocation; unified protection translation in `syscall_prot_to_vmm_flags` enforcing strict W^X (`-EINVAL` on unknown bits or `SYS_PROT_WRITE | SYS_PROT_EXEC`); updated `sys_sleep_handler` to use `timer_compute_sleep_deadline` and `hlt()`/`pause()` when idle. Documented in [SYSCALL_ABI.md](../docs/architecture/SYSCALL_ABI.md).
- Regression check: Check a failed status delivery followed by a valid wait and independent mmap sequences in two processes.
- Result and limits: PASS. `test_waitpid_failed_status_preserves_reap` and `test_mmap_process_isolation_and_wx_policy` (`unit_tests_security_adversarial`), `138/138` CTest targets, and headless/VGA QEMU live-USB boots passed. Unmapped-address fault recovery in `copy_to_user` remains tracked under UA01. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_SY01_SY02.md)

## PR01 · Confirmed defect · High

- Owner items: 162,167-169,172,176,179-180. Status: RESOLVED on the development branch.
- Source: kernel/sched/process.c:65,119,135,139,149,153,179,184.
- Functions or target: process_create, process_lookup, process_get_current.
- Execution path, root cause and observed behavior: `process_create` previously inserted `proc` into `process_table` and incremented `active_process_count` before initializing credentials, handles, address space, and parent linkage; `process_lookup` returned an unretained borrowed pointer after unlocking; `process_get_current` silently fell back to `&kernel_process` on missing-current paths, parentless `process_create` assigned `uid=0`/`gid=0`, and privileged syscalls (`SYS_mount`, `SYS_umount`, `SYS_service_ctrl`) and `process_set_credentials` lacked strict root checks.
- Fix: Updated [process.h](../kernel/include/zefite/sched/process.h) and [process.c](../kernel/sched/process.c) so `process_create` initializes PCB state, handles, credentials, and `aspace` in `PROCESS_STATE_EMBRYO` and links/publishes into `process_table` only on complete success; added retained-lifetime APIs (`process_lookup_ref`, `process_ref`, `process_unref`, `process_get_ref_count`) and gated `process_free_resources` on `ref_count == 0 && !published`; defaulted parentless `process_create` to `UID_USER`/`GID_USER` while adding trusted `process_create_kernel` (`UID_ROOT`/`GID_ROOT`); removed the `&kernel_process` fallback from `process_get_current`; updated [service.c](../kernel/sched/service.c) to launch via `process_create_kernel` and look up via `process_lookup_ref`/`process_unref`; enforced `curr != NULL && curr->uid == UID_ROOT` in `process_set_credentials` and in [syscall.c](../kernel/syscall/syscall.c) (`sys_mount_handler`, `sys_umount_handler`, `sys_service_ctrl_handler` mutating ops, plus non-NULL `proc` / `proc->aspace` in `sys_open_handler` and `sys_mmap`/`sys_munmap`/`sys_mprotect`).
- Regression check: Observe visibility across failed creation and concurrent lookup/reap. Verify credentials at each legitimate entry.
- Result and limits: PASS. `unit_tests_process` (including `test_process_deferred_publication_and_failed_creation`, `test_process_retained_lookup_across_reap`, `test_process_credential_defaults_and_current_isolation`), `unit_tests_security_adversarial` (including `test_unprivileged_and_missing_current_isolation`), `138/138` CTest targets, clean production build, and headless/VGA QEMU live-USB boots passed. Existing borrowed `process_lookup` remains for synchronous single-thread unit tests; kernel callers should use `process_lookup_ref`/`process_unref`. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_PR01.md)

## CP01 · Confirmed defect · Critical

- Owner items: 181-187,190-193,203. Status: RESOLVED on the development branch.
- Source: kernel/syscall/capability.c:47,60,115,139,170,198; kernel/syscall/channel.c:96,126,160,189.
- Functions or target: handle_table_clone, handle_lookup, handle_close, handle_revoke, channel_endpoint_close, channel_send.
- Execution path, root cause and observed behavior: `handle_table_clone` and `channel_send` previously copied `capability_t` object pointers without retaining references; `channel_endpoint_close` immediately closed and freed the endpoint on first handle close; `handle_lookup` returned raw pointers without retaining across in-flight syscalls; `handle_revoke` cleared an entry when rights reached zero without invoking object release; and closing a channel endpoint discarded queued attached capabilities without releasing them.
- Fix: Added per-object retain/release (`channel_endpoint_ref` / `channel_endpoint_get_ref_count` and ref-counted `channel_endpoint_close` in [ipc.h](../kernel/include/zefite/syscall/ipc.h) / [channel.c](../kernel/syscall/channel.c), `vfs_file_ref` / `vfs_file_get_ref_count` in [vfs.h](../kernel/include/zefite/fs/vfs.h) / [vfs.c](../kernel/fs/vfs.c), and `socket_ref` / `socket_get_ref_count` + ref-counted `socket_close` in [socket.h](../kernel/include/zefite/net/socket.h) / [socket.c](../kernel/net/socket.c)). Added `capability_retain`, `capability_release`, and `handle_lookup_retain` in [capability.h](../kernel/include/zefite/syscall/capability.h) / [capability.c](../kernel/syscall/capability.c); updated `handle_table_clone` to retain cloned capabilities (with rollback on error) and `handle_revoke` to release the reference when stripping all remaining rights. Updated `channel_send` / `channel_recv` / `channel_endpoint_close` to retain queued handles, release on failed sends/queue drain, and unlock before `handle_allocate`. Migrated transient handle consumers in [syscall.c](../kernel/syscall/syscall.c) to `handle_lookup_retain` + `capability_release`, and retained duplicated endpoint handles in [service.c](../kernel/sched/service.c) and [app_launch.c](../kernel/video/app_launch.c).
- Regression check: Exercise clone, transfer, close and revoke in different orders on the same object and verify final resource counts.
- Result and limits: PASS. `unit_tests_capability` (`test_capability_retain_release_and_revoke_lifetime`), `unit_tests_ipc_channel` (`test_channel_endpoint_clone_transfer_and_revoke_lifetime`), `unit_tests_security_adversarial` (`test_capability_clone_and_revoke_isolation`), `138/138` CTest targets, freestanding C17 `-Wall -Wextra -Werror`, clean production build, and headless/VGA QEMU live-USB boots passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_CP01.md)

## CP02 · Confirmed defect · High

- Owner items: 188-189,194-195,198,202. Status: RESOLVED on the development branch.
- Source: kernel/syscall/channel.c:136,137,217,226,231,235,254.
- Functions or target: channel_recv, channel_send, handle_allocate.
- Execution path, root cause and observed behavior: `channel_recv` previously popped the queue entry and copied the message before allocating attached handles one by one, discarding failed allocations and losing the queue entry while still returning `0`; waiting loops unconditionally called `sched_yield()`; and `channel_send` ignored its `flags` parameter.
- Fix: Added `reserved[CAP_MAX_HANDLES]` tracking and atomic batch reservation APIs (`handle_reserve`, `handle_commit_reserved`, `handle_unreserve`) in [capability.h](../kernel/include/zefite/syscall/capability.h) and [capability.c](../kernel/syscall/capability.c), preventing `handle_allocate`/`handle_allocate_exact` from claiming reserved slots. Updated `channel_recv` in [channel.c](../kernel/syscall/channel.c) to reserve all required receiver slots before popping the head queue entry (`-ENFILE` on insufficient capacity preserves queue order, refcounts, and handle-table state), commit handles atomically outside `chan->lock`, compute deadlines with `timer_compute_sleep_deadline`, and wait via `sched_yield()` only when peers are ready (`hlt()`/`pause()` otherwise). Added `IPC_FLAG_VALID_MASK` in [ipc.h](../kernel/include/zefite/syscall/ipc.h) and rejected unsupported `channel_send` flags with `-EINVAL`. Updated `sys_channel_recv_handler` in [syscall.c](../kernel/syscall/syscall.c) to validate mapped write access before `channel_recv` and close received handles if `copy_to_user` fails. Documented semantics in [ADR-0007](../docs/adr/ADR-0007-INTER-PROCESS-COMMUNICATION-AND-CHANNELS.md).
- Regression check: Exhaust the receiver handle table, then free capacity and retry. Check queue order and all object counts.
- Result and limits: PASS. `unit_tests_capability` (`test_handle_batch_reservation_and_commit`), `unit_tests_ipc_channel` (`test_channel_recv_exhausted_table_preserves_queue_and_flags`), `138/138` CTest targets, freestanding C17 `-Wall -Wextra -Werror`, clean production build, and headless/VGA QEMU live-USB boots passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_CP02.md)

## EX01 · Confirmed defect · High

- Owner items: 204-216,223-225. Status: RESOLVED on the development branch.
- Source: kernel/mm/vmm.c:638,647,659,669,683,708,729,739,748; kernel/mm/fault.c:94.
- Functions or target: vmm_demand_page_adaptive, vmm_demand_page_opt_rip.
- Execution path, root cause and observed behavior: Both experimental demand paths previously mutated policy before allocation or mapping, returned on policy hits without checking hardware PML4 residency, evicted victims without preserving dirty contents, and mapped newly allocated frames without zeroing them.
- Fix: Added `page_backing_ops_t` (`write_page`/`read_page`) and pinning/preview/contains/reload policy APIs across [replacement.h](../kernel/include/zefite/mm/replacement.h), [replacement.c](../kernel/mm/replacement.c), [opt_package.h](../kernel/include/zefite/mm/opt_package.h), and [opt_package.c](../kernel/mm/opt_package.c), plus `VMM_ERR_BUSY`, `VMM_ERR_NO_BACKING`, `VMM_ERR_IO`, and `VMM_ERR_POLICY` in [vmm.h](../kernel/include/zefite/mm/vmm.h). Unified both paths in `vmm_demand_page_tx` in [vmm.c](../kernel/mm/vmm.c) to verify `vmm_virt_to_phys` independently of policy state, zero-fill newly allocated frames (and restore via `backing.read_page` when registered), preflight eviction/pinning/dirty-backing before allocation, commit `vmm_map_page` and dirty victim writeback before mutating policy state or unmapping/freeing the victim, and roll back new mappings/frames on writeback or policy failure. Documented the contract in [ADR-0030](../docs/adr/ADR-0030-ADAPTIVE-DEMAND-PAGING-AND-PRMS-EVICTION-INTEGRATION.md) and [ADR-0031](../docs/adr/ADR-0031-ONLINE-BELADY-OPT-PACKAGE-AND-LOOKAHEAD-ENGINE.md); `page_fault_dispatch()` remains decoupled until user-fault policy integration is explicitly authorized.
- Regression check: Use simulated allocation failures and known page contents. Verify real mappings separately from policy hit counters.
- Result and limits: PASS. `unit_tests_adaptive_demand_paging` (`9/9` sub-tests), `unit_tests_opt_package` (`11/11` sub-tests), `unit_tests_vmm` (`7/7`), `unit_tests_replacement` (`6/6`), `unit_tests_page_fault` (`6/6`), `138/138` CTest targets, freestanding C17 `-Wall -Wextra -Werror`, clean production build, and headless/VGA QEMU live-USB boots passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_EX01.md)

## EX02 · Confirmed defect · Medium

- Owner items: 217-220,222. Status: RESOLVED on the development branch.
- Source: kernel/mm/fault.c:6,64,65,68; kernel/mm/replacement.c:86,90,92,193,199.
- Functions or target: page_fault_dispatch, fifo_policy_reset, lru_policy_reset.
- Execution path, root cause and observed behavior: Fault telemetry previously relied on a global pattern tracker and synthetic `+= 10` ticks, while `fifo_policy_reset`, `lru_policy_reset`, `clock_policy_reset`, and `adaptive_policy_reset` zeroed their entire state structures (including held spinlocks) under lock.
- Fix: Added `fault_telemetry_t` and `fault_event_samples` in [fault.h](../kernel/include/zefite/mm/fault.h), embedded per-address-space telemetry in `aspace_t` in [aspace.h](../kernel/include/zefite/mm/aspace.h) and [aspace.c](../kernel/mm/aspace.c), and added `page_fault_set_clock_hook`, `page_fault_dispatch_for`, `page_fault_get_aspace_stats`, `page_fault_reset_aspace_stats`, and `page_fault_get_aspace_tracker` in [fault.c](../kernel/mm/fault.c) so `page_fault_dispatch` isolates per-address-space stats and pattern tracking (when `aspace_get_current()` is active) and samples real elapsed milliseconds via `page_fault_set_clock_hook(timer_get_uptime_ms)` wired in [kernel_main.c](../kernel/kernel_main.c). Updated `fifo_policy_reset`, `lru_policy_reset`, `clock_policy_reset`, and `adaptive_policy_reset` in [replacement.c](../kernel/mm/replacement.c) to reset data fields under lock without overwriting held spinlocks. Documented sample scope and clock semantics in [ADR-0029](../docs/adr/ADR-0029-PATTERN-RECOGNIZING-MEMORY-MANAGEMENT-AND-ADAPTIVE-PAGING.md).
- Regression check: Test resetting populated state and verify separate task telemetry and elapsed-time semantics.
- Result and limits: PASS. `unit_tests_page_fault` (`7/7`, including `test_per_aspace_fault_isolation_and_real_clock`), `unit_tests_replacement` (`7/7`, including multi-threaded `test_policy_reset_preserves_lock_and_mutual_exclusion`), `unit_tests_adaptive_demand_paging` (`9/9`), `unit_tests_memory_deadlock_and_concurrency` (`5/5`), `unit_tests_aspace` (`7/7`), `unit_tests_pressure` (`10/10`), `138/138` CTest targets, freestanding C17 `-Wall -Wextra -Werror`, clean production build, and headless/VGA QEMU live-USB boots passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_EX02.md)

## FS01 · Confirmed defect · Critical

- Owner items: 229-231,239-241,254,257. Status: RESOLVED on the development branch.
- Source: kernel/fs/vfs.c:345,894,896,911,937,942; kernel/fs/ext2.c:53,60,163,166,173,179.
- Functions or target: ext2_vfs_mount, ext2_mount, ext2_unmount, ext2_commit_metadata, ext2_vfs_unmount.
- Execution path, root cause and observed behavior: The VFS adapter discards flags. On a writable device, ext2 mount and unmount issue metadata writes and ignore commit and flush failures. VFS checks on ordinary writes occur after the mount has already performed I/O.
- Expected behavior and consequence: Read-only mount and unmount must issue zero writes, including metadata. A failed persistence operation must not report a clean unmount.
- Fix: The effective read-only policy lives in `ext2_read_only()` (`fs->read_only || fs->active_marker_pending || (fs->dev->flags & DEV_FLAG_READONLY)`) and gates every metadata path with `-EROFS`; `ext2_set_read_only` retains dirty state through `active_marker_pending` when a clean-marker restore fails; commit and flush failures propagate and keep the mount in a state that rejects mutations until a successful sync. The VFS adapter carries mount flags into the filesystem.
- Regression check: Count writes on writable disposable backing through a read-only mount/unmount. Inject failed commits and retain dirty state.
- Result and limits: PASS. The original FAIL observation (changed backing bytes on a writable RAM-backed virtual block device at `VFS_MNT_RDONLY` mount and unmount) was resolved by the follow-up remediation: the same probe reports zero changes at mount and unmount, fault injection covers cache writeback, device flush, short clean-marker writes and retry, and the read-only lifecycle test kept write-fault and flush counters at zero through mount, allocation, sync and unmount. The report's `Paging and interrupt progress FAIL` row described the pre-activation boot state (constructed root `0x3000`), closed by VM01/BT02 (CR3 probe now returns `0x4000` active with IF enabled). [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_FS01.md)

## FS02 · Confirmed defect · Critical

- Owner items: 232-238,251. Status: RESOLVED on the development branch.
- Source: kernel/fs/ext2.c:7,24,116,133,147,155,219,225,282,287,356; kernel/include/zefite/fs/bcache.h:7.
- Functions or target: ext2_mount, ext2_read_raw_block, ext2_read_inode, ext2_write_inode, ext2_alloc_block, ext2_alloc_inode.
- Execution path, root cause and observed behavior: Mount accepts logical block sizes larger than its scratch buffers. Descriptor copying truncates at one block. Inode stride and bitmap geometry lack bounds against the copy/index sizes. Unsupported layout features are not rejected here.
- Expected behavior and consequence: Mount must validate every supported on-disk geometry before block copies or metadata access. Invalid layouts threaten kernel memory.
- Proposed action: Explicitly restrict supported formats and verify logical sizes, inode extents, descriptor coverage, bitmap capacity and feature masks.
- Regression check: Use disposable image fixtures and assert early rejection, zero writes and unchanged buffers for unsupported layouts.
- Phase A identified the defect by source inspection. FS02 regression tests now cover rejection before writes, a two-block descriptor table across a cold remount, partial-group allocation bounds and formatter compatibility. All 153 registered tests passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_FS02.md)

## FS03 · Potential defect · High

- Owner items: 242-244. Status: RESOLVED on the development branch.
- Source: kernel/fs/vfs.c:360,408,423,900,915.
- Functions or target: vfs_unmount, ext2_vfs_mount.
- Execution path, root cause and observed behavior: Unmount counts references before an unlocked driver callback. The ext2 pool claims a slot only after ext2_mount returns.
- Expected behavior and consequence: Unmount must stop new reference acquisition and parallel mounts must not reuse a slot. Concurrent reachability needs a scheduling test.
- Proposed action: Add an explicit mount lifecycle and reserve slots under the owning lock before filesystem calls.
- Regression check: Interleave lookup with unmount and two mounts. Verify exclusive slot ownership and references.
- Phase A identified the race windows by source inspection. FS03 reserves each slot across driver callbacks and counts external root references. On the corrected implementation, deterministic callback tests cover overlapping ext2 mounts, lookup during detach, failed unmount and retry. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_FS03.md)

## FS04 · Potential defect · High

- Owner items: 249-250. Status: RESOLVED on the development branch.
- Source: kernel/drivers/part.c:9,19,24,28,32,44,45,50.
- Functions or target: part_dev_read, part_dev_write.
- Execution path, root cause and observed behavior: Partition read and write derive byte limits and parent offsets using unchecked addition and multiplication. Out-of-range requests near representation limits can defeat an arithmetic comparison.
- Expected behavior and consequence: Only operations entirely inside the partition may reach its parent. Device geometry and caller constraints limit reachability.
- Proposed action: Validate geometry and use subtraction-based range checks before delegating I/O.
- Regression check: Test boundary geometry using a recording in-memory parent and assert no out-of-range delegation.
- Phase A identified the arithmetic defect by source inspection. FS04 now rejects unrepresentable parent capacity and invalid slices at creation. On the corrected driver, a recording parent confirmed exact final-byte and final-sector translation, read clipping and zero delegated writes on rejection. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_FS04.md)

## NT01 · Confirmed defect · High

- Owner items: 261-262,265,268-275. Status: RESOLVED on the development branch.
- Source: kernel/net/tcp.c:375,395,401,532,548,550,663,671,840; kernel/net/socket.c:319,331,339.
- Functions or target: tcp_socket_send, tcp_process_segment, socket_accept.
- Execution path, root cause and observed behavior: tcp_socket_send increments sequence and counters before the raw send returns. The listener itself changes connection state. Receive can advance by the entire segment after buffering only a prefix. The ISN counter starts at a fixed value. socket_accept later moves the established control block and tries to bind a new listener, ignoring bind/listen errors.
- Expected behavior and consequence: TCP must account for bytes actually accepted or retained for retransmission. A listener should support independent connections. The current paths can lose stream data or impair subsequent connections.
- Proposed action: Define child sockets, send/retransmit ownership, receive-window accounting and ISN generation against RFC 9293.
- Regression check: Check ordinary lower-layer failures, a small receive buffer, retransmission and two independent clients.
- The receive-window defect is resolved on the development branch. A loopback regression checks cumulative ACKs, overlap, a closed and reopened window, and FIN ordering. [Receive-path report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT01_RECEIVE.md)
- Stream data writes now commit sequence and counters after local acceptance. Host tests cover link-down and full-queue errors, retry, an ACK during dispatch and an overlapping close. [Send-accounting report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT01_SEND.md)
- Stream listeners retain their bound endpoint across accepts. Loopback tests cover multiple pending clients, descriptor and transport capacity, local SYN-ACK failure, resets and listener close. NT01 remains open for retransmission, handshake recovery and initial sequence numbers. [Listener report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT01_LISTENER.md)
- Keyed 4-tuple ISN generation and handshake recovery are resolved on the development branch. Host tests cover 4-tuple and re-init ISN separation, connect and single-listener `SYN-ACK` failure rollback, duplicate `SYN`/`SYN-ACK` recovery, blind non-ACK `RST` rejection in `SYN_SENT`, and bounded half-open retry exhaustion. NT01 remains open solely for sender data retransmission after local acceptance. [Handshake and ISN report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT01_HANDSHAKE.md)
- Sender data and `FIN` retransmission are resolved on the development branch. Locally accepted bytes are retained in an 8 KiB circular send buffer (`tx_fin_pending` for `FIN`), cleared by cumulative ACKs across wraparound, and retransmitted via `tcp_socket_retransmit` / `tcp_retransmit_tick` up to `TCP_DATA_MAX_RETRIES`. Host tests cover coalesced retransmission, partial ACK + 32-bit wraparound suffix retransmission, lost `FIN` recovery, and retry exhaustion (`-ETIMEDOUT`). All 138 registered tests passed. [Retransmission report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT01_RETRANSMIT.md)

## NT02 · Confirmed defect · High

- Owner items: 263-264,276,278. Status: RESOLVED on the development branch.
- Source: kernel/net/tcp.c:123,128,146; kernel/net/ipv4.c:261,315,378,389,410.
- Functions or target: tcp_build_segment, ipv4_build_packet, ipv4_parse_header, ipv4_dispatch_packet.
- Execution path, root cause and observed behavior: Packet builders add headers before checking capacity and silently skip copying when a nonzero payload has a null pointer. The IPv4 receive path validates lengths and checksum but dispatches payload without reassembly or explicit fragment rejection.
- Expected behavior and consequence: Reject inconsistent lengths and unsupported fragments before handing data to the next layer. Reachability of oversized lengths depends on each caller.
- Proposed action: Use capacity-minus-header checks, validate pointer/length pairs and define an explicit fragment policy.
- Regression check: Test normal empty payloads and rejected invalid lengths. Check fragment policy before transport dispatch.
- Phase A identified the defects by source inspection. NT02 now validates `(payload == NULL && payload_len > 0)` and overflow-safe capacity-minus-header bounds in `ipv4_build_packet` and `tcp_build_segment`, and drops fragmented IPv4 datagrams (`MF` or nonzero fragment offset) before L4 dispatch in `ipv4_dispatch_packet`. Focused IPv4 and TCP unit tests and all 138 registered tests passed. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT02.md)

## AR01 · Architectural gap · High

- Owner items: 335-340,346-349. Status: OPEN (Stage 1 of the ADR-0137 boundary approved by the owner and implemented; Stages 2-3 remain owner-gated).
- Source: kernel/CMakeLists.txt:5,19,30,45; CMakeLists.txt:283,290,302,305,308; kernel/sched/service.c:44,104,118; kernel/kernel_main.c:442.
- Functions or target: service_launch_locked, kernel_main, zefite_kernel_objects (CMake target).
- Execution path, root cause and observed behavior: Both kernel images consume one privileged object set containing drivers, filesystems, networking, desktop, AI and installer code. Service launch takes a kernel function pointer and can report running without a runnable worker.
- Expected behavior and consequence: PRD invariants 3, 4 and 13 and ADR-0002 require isolation and an independent core. Packaging a separate archive does not establish a privilege boundary.
- Progress on the development branch: The link inventory was measured from the compiled object tree (146 objects, 4,690,088 object bytes; per-subsystem table in the proposal). The AI platform is already absent (ADR-0136 retirement verified in the inventory). Service liveness is enforced by the SV01 remediation (`SERVICE_STATE_RUNNING` only after a worker exists, fail-closed rollback). Component granularity is confirmed absent (only `ZEFITE_BUILD_KERNEL`/`ZEFITE_BUILD_TESTS` options exist). [ADR-0137](../docs/adr/ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md) proposes a three-stage boundary (severable build components; installer/desktop/bootmgr as Ring 3 services; driver isolation behind a kernel DMA/IRQ shim) with a target minimal privileged set and supervision/crash-isolation policy, marked PROPOSED pending the owner decision the architecture gate requires.
- Regression check: Inspect the final link inventory, actual CPL and service liveness. Verify operation with optional services absent.
- Result and limits: Inventory, CPL documentation and service-liveness evidence complete. Stage 1 (severable build components) was approved by the owner and implemented: `ZEFITE_COMPONENT_INSTALLER/DESKTOP/BOOTMGR/NET` CMake switches (default ON) with guarded call sites; a build excluding installer, desktop and bootmgr links with 29 fewer objects (150 to 121; -195,616 kernel bytes) and the default image is byte-identical (SHA-256 verified); `ZEFITE_COMPONENT_NET=OFF` also links (kernel image 13,644,480 to 2,214,624 bytes; the `kernel/drivers/net/` devices and the `gp_net_ui` settings surface are excluded with the component). The "optional services absent" QEMU boot executes in the new CI job on push; locally QEMU is unavailable (NOT RUN locally). The finding remains OPEN because Stages 2-3 (Ring 3 services, driver isolation) and the minimal privileged set are still owner-gated. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_AR01.md), [Stage 1 phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_AR01_STAGE1.md)

## TE01 · Architectural gap · High

- Owner items: 351-355,358,369,380. Status: RESOLVED with limits.
- Source: kernel/include/zefite/arch/x86_64/cpu.h:6,17; kernel/include/zefite/mm/vmm.h:35,81; kernel/sched/sched.c:141,151; scripts/test_qemu_usb.ps1:110,114.
- Functions or target: sched_yield, vmm_phys_to_virt, cpu_interrupts_enabled, test_qemu_usb.ps1.
- Execution path, root cause and observed behavior: Host builds replace CPU state and paging operations. The USB smoke probe can stop as soon as early boot, live-root and optional framebuffer markers appear.
- Expected behavior and consequence: Host tests can establish algorithms and contracts. Hardware switch, Ring 3, writable-media policy and post-boot liveness need independent proofs.
- Progress on the development branch: The observed VM01/BT02 guest-register failure is remediated upstream (CR3 probe PASS, BT02 PIT gate PASS). CI now runs the committed register observer ([observe_boot.py](../audit/observe_boot.py)) after the boot harness, failing unless hardware CR3 matches the serial-advertised kernel root at a bounded post-boot delay (time-separated guest progress, owner item 354). [TEST_STRATEGY.md section 3](../docs/testing/TEST_STRATEGY.md) codifies the evidence-hierarchy rule (host results never cited as bare-metal proof) and the complete host-stub audit: 83 `ZEFITE_HOST_TEST` conditionals across 36 files, grouped into eight stub families, each mapped to its independent bare-metal counter-evidence (QEMU register samples, C01 switch probe, UA01 Ring 3 fault probe, BT01 failure fixture, FS05 multibus policy test, determinism hashes). Production-binary verification (owner item 380) is the Tier 3 harness itself plus the new register gate. The Ring 3 residual is closed by a flag-gated boot self-test (`ZEFITE_RING3_SELFTEST`, off by default): a payload copied into frames the test owns runs in Ring 3 and pings/exits through the production syscall entry stub and dispatch table under a fresh user root that mirrors the supervisor-only image span and low identity window (ADR-0138 P1(a) snapshot semantics); `test_qemu_usb.ps1 -ExpectRing3Selftest` asserts the OK/DONE markers and exact round-trip values, and CI builds and boots the selftest image as a new gate.
- Regression check: Compare host suite, smoke assertions, hardware register snapshot, time-separated guest progress, and the Ring 3 selftest markers.
- Result and limits: RESOLVED with limits. Verified: QEMU round trip `[RING3_SELFTEST_OK]` + `[RING3_SELFTEST_DONE] ping_arg=0x5A5AC123 ping_ret=0xFFFFFFFFA5A53EDC exit_arg=0x0` (headless and VGA); production image unchanged — kernel `5AA4DCD3`, EFI `13042178` (the HP03/VM08 determinism hashes); selftest determinism pair kernel `16BF32BA`, EFI `C9C2B401`; 141/141 CTest. Residuals: the boot self-test is a single-task probe through the syscall stub — scheduler-integrated userland (process teardown, signals, user heap) stays with the future Ring 3 bring-up phase; the CI register-observation and selftest gates first execute on CI with this branch merged (locally the same commands ran; labeled NOT RUN for CI until then); Tier 4 physical-media evidence remains unavailable in this environment. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_TE01.md)

## FP02 · False positive · Low

- Owner items: 299. Status: CLOSED for this narrow claim. No correction required.
- Source: kernel/arch/x86_64/uefi_entry.c:135,160,163,166; tests/unit/arch/test_uefi_entry.c:139,222,253.
- Functions or target: zefite_efi_main.
- Execution path, root cause and observed behavior: zefite_efi_main reacquires the map after a stale key and retries ExitBootServices. The host firmware fixture asserts two exits and the received normalized map.
- Expected behavior and consequence: A stale-key retry exists for this path.
- Proposed action: Retain the retry behavior and tests.
- Regression check: Existing UEFI entry host fixture covers stale keys and post-attempt failure.
- Result and limits: PASS for the registered host UEFI entry test, including the stale-key retry. Normal UEFI boot also reached the kernel in QEMU.

## FP03 · False positive · Low

- Owner items: Section 17. Status: CLOSED for this narrow claim. No correction required.
- Source: kernel/live/usb_gpt.c:81,85,86,201,211.
- Functions or target: gpt_write_utf16_name, gpt_format_live_layout.
- Execution path, root cause and observed behavior: Cppcheck reports two possible reads past a literal in gpt_write_utf16_name. Both callers supply terminated literals and the loop condition stops at their terminators.
- Expected behavior and consequence: Current callers cannot take the reported read past their strings.
- Proposed action: Preserve the termination and capacity checks.
- Regression check: Inspect both call sites and the loop bounds. The existing image builder exercises both names.
- Result and limits: The two analyzer diagnostics share this unreachable read on the current callers. The deterministic image-generation run completed.

## FP04 · False positive · Low

- Owner items: Section 17. Status: CLOSED for this narrow claim. No correction required.
- Source: kernel/installer/disk_inventory.c:184,188,198,204,208,210.
- Functions or target: compute_free_extents, sort_partitions_by_lba.
- Execution path, root cause and observed behavior: Cppcheck reports uninitialized sorted entries. compute_free_extents caps n, copies entries [0,n), and passes the same n to the insertion sort, which reads within that prefix.
- Expected behavior and consequence: The reported uninitialized local slot is unreachable on this path.
- Proposed action: Retain the common count for initialization and sorting.
- Regression check: Compare the copy and sort loop bounds including zero and one partition.
- Result and limits: The initialized-prefix argument rules out this analyzer warning. No executable reproduction was necessary.

## VM08 · Architectural gap · High

- Owner items: 19-26,28,37-41,104,160. Status: RESOLVED on the development branch (contract documented; future hardening owner-gated).
- Source: kernel/mm/vmm.c:44,140,375,388,426,522; kernel/include/zefite/mm/vmm.h:60,70; kernel/mm/aspace.c:6,77,95,115; kernel/arch/x86_64/boundary.c:56.
- Functions or target: vmm_create_user_pml4, vmm_destroy_user_pml4, vmm_get_page_flags, aspace_ref, aspace_unref, boundary_init.
- Execution path, root cause and observed behavior: User roots share upper-level entries. Mapping installs caller-supplied frames, destruction can free user leaves, and aspace references protect the container rather than individual frames. TLB primitives act on the executing CPU. NX is defined, but the boundary initializer requests EFER.SCE only.
- Expected behavior and consequence: User-root sharing, frame ownership, effective permissions and cross-CPU invalidation require a single documented contract before enabling SMP or relying on NX. Firmware state is machine-specific.
- Proposed action: Define private versus shared mappings, lifetime and CPU feature enablement in an approved memory ADR.
- Progress on the development branch: The contract is documented in [ADR-0138](../docs/adr/ADR-0138-MEMORY-MAPPING-CONTRACT.md) (PROPOSED, verified against 1dba712). The NX claim is stale: `vmm_init` calls `vmm_detect_cpu_features` (kernel/mm/vmm.c:727,453-477), which reads CPUID 0x80000001 EDX bit 20, sets EFER.NXE and honors `VMM_FLAG_NO_EXEC`; the PE span parser rejects writable executable image sections (kernel/mm/vmm.c:533-537). EFER.SCE (boundary.c:56) and EFER.NXE are independent MSR bits. Measured contract: user roots clone PML4 entries 256..511 by value (snapshot semantics); SYSCALL does not switch CR3, so the kernel runs on the loaded user root and the ordering "all kernel upper-half mappings before the first user root" is what makes this safe — it holds today because the only post-boot kernel mapping API, `vmm_map_mmio`, is called by AHCI/NVMe probe before user processes exist, but no rule enforces it (P1). Destroy frees user leaves only when requested, always frees intermediate tables and the root, and skips huge leaves with a warning — a documented leak path with no production huge user leaves (P3). Aspace refcounts the container only; leaf frames are single-owner by convention with no production sharing (P2). TLB invalidation is local-only (`invlpg`, non-PCID CR3 reload, no `VMM_FLAG_GLOBAL` user) — correct on the single-CPU configuration; cross-CPU shootdown is an SMP prerequisite (P5). SMEP/SMAP are not enabled: no CR4 access exists in the tree (P4).
- Regression check: Verify effective access for each level and address space, local and remote invalidation before frame reuse, and disjoint task ownership in QEMU.
- Result and limits: RESOLVED with limits. Verified: effective permissions per level and address space (`unit_tests_vmm` map/lookup, permission update, page-0 guard, canonical rejection; `unit_tests_aspace` two-space isolation and refcounted destruction; 141/141 CTest), local invalidation before frame reuse (unmap/remap cycles and the bulk-unmap threshold path), kernel-root activation on every boot (W^X image spans, null-page guard, NX) — determinism pair (kernel `5AA4DCD3`, EFI `13042178`), image SHA `F604DDE4...31467CE` reproduced, headless+VGA QEMU live-USB boots. NOT RUN: remote invalidation (requires SMP, P5; vacuously satisfied single-CPU) and Ring 3 disjoint-task ownership in QEMU (gated on the TE01 residual). ADR-0138's proposed decisions P1-P5 are owner-gated; no implementation was made under this finding. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_VM08.md)

## PM04 · Potential defect · Medium

- Owner items: 56. Status: RESOLVED on the development branch.
- Source: kernel/mm/pmm.c:14,57,65,169,230; tests/unit/fs/test_vfs_mount.c:42.
- Functions or target: pmm_set_base_address, pmm_alloc_frame, pmm_free_frame.
- Execution path, root cause and observed behavior: pmm_set_base_address changes address interpretation without checking for outstanding frames. The host fixture uses it during setup.
- Expected behavior and consequence: Existing allocations must keep the same physical addresses. No production rebase call was established.
- Proposed action: Constrain rebasing to initialization or expose it only in the test harness after checking consumers.
- Fix: Call-site census (33 sites): production never calls it — `pmm_init_from_mmap` initializes with base 0, correct for the normalized map where the frame index equals the absolute physical page number; every caller is a host fixture rebasing immediately after `pmm_init` with a page-aligned pool. Added an initialization-time rebase guard: a `pmm_identity_established` flag is set under `pmm_lock` by every successful allocation (`pmm_alloc_frame`, `pmm_alloc_frame_below`, `pmm_alloc_frames`) and release (`pmm_free_frame`, `pmm_free_frames`) path and reset by `pmm_init`; `pmm_set_base_address` now returns `int` and refuses with `PMM_BASE_ERR_ACTIVE` once identity is established and with `PMM_BASE_ERR_UNALIGNED` for non-page-aligned bases, leaving the previous base and accounting untouched.
- Regression check: Attempt a rebase across a live host allocation and compare frame identity and accounting.
- Result and limits: PASS. New `test_pmm_rebase_identity_guard` in `unit_tests_pmm` (rebase accepted at init, refused across a live allocation with identity and accounting preserved, refused after a release, unaligned base rejected, `pmm_init` re-enables rebasing) plus the full 140/140 CTest suite, bit-for-bit determinism pair (kernel `34A0ACD9`, EFI `46E55DA9`), image SHA `0FD329F4...BBE95C09` reproduced twice, and headless+VGA QEMU live-USB boots ([PHASE_REPORT_AUDIT_PM04.md](../docs/phase-reports/PHASE_REPORT_AUDIT_PM04.md)). Limits: callers ignoring the int return keep the old base (contract documented in `pmm.h`); production path unchanged (base 0); the rebase guard is host-exercised only since the production kernel never rebases.

## HP03 · Performance concern · Low

- Owner items: 69,71-76. Status: RESOLVED on the development branch.
- Source: kernel/mm/heap.c:23,78,170,184,276,297; tests/unit/mm/test_heap.c:34,43,75; tests/stress/test_stress.c.
- Functions or target: kmalloc, heap_coalesce_block_unlocked, kmalloc_get_block_count.
- Execution path, root cause and observed behavior: kmalloc scans a single list under an IRQ-saving lock. Existing tests check alignment, payload preservation and some coalescing and stress behavior.
- Expected behavior and consequence: Search latency, fragmentation and special alignments require workload evidence. The general heap contract alone does not promise DMA or page alignment.
- Proposed action: Measure before choosing another allocator. Define any specialized alignment contract at the consumer.
- Fix: Items 69-70 were already implemented by HP01's membership proof and covered by existing tests. Added `kmalloc_get_largest_free_bytes()` introspection, documented the 16-byte payload alignment contract in `heap.h` (page/DMA alignment stays with PMM consumers, item 75), and added `unit_tests_heap_bench` (production heap.c, fixed-seed workloads): uniform 64B churn, mixed 16B..4KiB churn, fill/drain/expand across discontiguous arenas, and a 32767-node scan-tail worst case, with accounting invariants (byte conservation, `used >= live + blocks*H` under load, exact `used == blocks*H` at drain, largest free extent bounds) checked at every sample.
- Regression check: Measure live bytes, largest free extent and scan latency on controlled workloads. Baseline host tests cover only their own arena shapes.
- Result and limits: PASS. Measured: uniform churn 1.3-1.5 us/op with zero fragmentation; mixed churn 10-11 us/op at ~1300 blocks with largest/free 0.95-0.98; fill to 26214 blocks drains back to exactly one coalesced block; discontiguous arenas never merge (largest = max arena payload, not the sum); failing 4096B first-fit scan 0.2996 ms vs 128B hit 0.0004 ms (749x, ~9 ns/node). Evidence supports keeping first-fit and the single lock (pre-SMP, single-threaded). Full 141/141 CTest, determinism pair (kernel `5AA4DCD3`, EFI `13042178`), image SHA `F604DDE4...31467CE` reproduced twice, headless+VGA QEMU boots ([PHASE_REPORT_AUDIT_HP03.md](../docs/phase-reports/PHASE_REPORT_AUDIT_HP03.md)). Limits: host-arena timing only, no bare-metal latency; lock contention unmeasured until SMP (item 73 remains an architectural note); no allocator change justified by the data.

## SC04 · Architectural gap · Medium

- Owner items: 92-93,98-100,103,173. Status: RESOLVED on the development branch.
- Source: kernel/sched/sched.c:14,42,55,132; kernel/sched/thread.c:9,86; kernel/sched/process.c:284,323,346; kernel/syscall/channel.c:254.
- Functions or target: idle_worker, enqueue_ready_locked, sched_yield, thread_create, process_wait, channel_recv.
- Execution path, root cause and observed behavior: Ready selection is FIFO, the idle worker executes pause, TIDs increment without an exhaustion check, and process_wait returns zero for live children. Channel receive yields while waiting.
- Expected behavior and consequence: Documented waiting and scheduling behavior must remain live. Real fairness, TID reuse and wake-up latency have not been demonstrated.
- Fix: Added `kernel/sched/waitq.c` with intrusive wait queues (`wait_queue_prepare_to_wait` links the caller under its condition lock, wake/timeout paths dequeue under the queue lock) plus `sched_wake_thread`, `sched_block_current`, `sched_block_timed`, and `sched_can_block`. `process_wait` blocks until a matching child exits and child exit wakes the parent queue under `parent->lock` (no lost wakeup); `sys_waitpid` keeps the UA01 peek-copy-consume order with a blocking retry loop; `channel_recv` blocks instead of yield-spinning, holds a channel reference for the call, and endpoint close drains both receive queues (woken waiters drop their own reference, terminated-while-blocked waiters have their reference dropped by the drain); `sys_sleep` blocks with a deadline wake instead of spinning; TID exhaustion fails thread creation instead of wrapping; `sched_yield` re-enters RUNNING when it redispatches the just-woken current thread; `thread_destroy` cancels a still-armed wake timer; reclamation detaches threads from any wait queue before destruction.
- Regression check: Measure fairness and test no-ready, wakeup and ID exhaustion with working hardware ticks.
- Result and limits: PASS. `unit_tests_waitq` (8 host tests: prepare/link state, double-prepare rejection, cancel-restore, terminated-waiter skip, timer-driven deadline wake via `timer_on_tick`, host non-blocking gate, woken-thread redispatch as RUNNING), `test_thread_tid_exhaustion` in `unit_tests_thread` (AU01, verifying `0xFFFFFFFFU` assignment followed by fail-closed `NULL` and exact heap restoration on wrap to `THREAD_INVALID_TID`), plus 149/149 CTest. Limits: FIFO policy and unused priority field are unchanged by design (ledger's proposed action defers policy expansion); a live Ring 3 wake-latency measurement on hardware is NOT RUN (covered by the TE01 residual); a terminated-while-blocked channel waiter whose peer never closes its endpoint leaks one channel reference (bounded, no UAF). [SC04 report](../docs/phase-reports/PHASE_REPORT_AUDIT_SC04.md), [AU01 report](../docs/phase-reports/PHASE_REPORT_AUDIT_AU01.md)

## IR04 · Architectural gap · Medium

- Owner items: 114,296-297. Status: RESOLVED with limits.
- Source: kernel/core/timer.c:19,24,80; kernel/arch/x86_64/pit.c:12,18; kernel/include/zefite/arch/x86_64/pit.h:20; kernel/kernel_main.c:68,73.
- Functions or target: timer_init, pit_init, pit_compute_divisor, timer_get_uptime_ms, init_arch.
- Execution path, root cause and observed behavior: Boot selects the PIC before the APIC probe. PIT divides its clock using an integer divisor, while uptime uses the requested frequency.
- Expected behavior and consequence: The documented controller and effective timer frequency must match the active hardware. Unsupported frequencies can accumulate timing error.
- Proposed action: Define supported PIT frequencies and report the programmed rate. Gate APIC selection on actual implementation.
- Fix: `pit.h` documents the divisor bounds (requested rates below ~18.2 Hz saturate at 0xFFFF, above `PIT_BASE_FREQ` clamp to 1) and adds `pit_effective_frequency_hz`; `pit_init` returns the effective on-wire rate and the boot line prints divisor plus requested and effective rates; the timer stores the programmed divisor and `timer_get_uptime_ms` converts exactly through `timer_ticks_to_uptime_ms_divisor` (`ticks*divisor*1000/PIT_BASE_FREQ`), removing the integer-Hz drift; `timer_get_frequency` reports the effective rate; the Local APIC boot message states detection only — the system tick stays on the 8254 PIT because no APIC timer is implemented.
- Regression check: Compare register programming and elapsed guest ticks against an independent time reference over a sustained run.
- Result and limits: RESOLVED with limits. PASS: extended `unit_tests_timer` (divisor pins for known requests, effective-rate bounds, exact-vs-Hz conversion at 1024 Hz — 102419 ticks read 100000 ms exactly where the integer-Hz path reads 100018 ms, clamped-request uptime at the saturating rate); 141/141 CTest; the sustained-run regression ran in QEMU — a flag-gated probe (`ZEFITE_TIMER_DRIFT_SELFTEST`, off by default) emitted one uptime sample per second and `test_qemu_usb.ps1 -TimerDriftSeconds 20` compared guest advance against a wall-clock window (19999 ms guest vs 20071 ms wall, ratio 1.00, gate 0.5-1.5); determinism pairs kernel `3CAE8EEA`/EFI `A80CE581` (standard, new invariants) and `8EE298E3`/`4A109FA7` (probe); headless+VGA boots; the Ring 3 selftest re-verified on the new kernel. Limits: the drift gate catches gross rate errors, not sub-percent drift (TCG pacing is coarse; the gate tolerates 0.5-1.5x); the exact conversion falls back to the integer-Hz path beyond 64-bit scaling range (~480,000 years at 100 Hz); sub-tick deadline quantization is inherent and unchanged; the CI drift gate first executes on the next run of this branch merged to main. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_IR04.md)

## FS05 · Potential defect · High

- Owner items: 258-259,305,309-310. Status: RESOLVED on the development branch.
- Source: kernel/kernel_main.c:193,201,205,210,229,237,320,365; kernel/drivers/device.c:313; kernel/live/live_policy.c:59,69.
- Functions or target: mount_legacy_root, init_storage_and_devices, live_policy_register_device, device_write.
- Execution path, root cause and observed behavior: The legacy path classifies internal devices by fixed names. AHCI, NVMe and VirtIO write paths honor device flags, but that does not show every disk receives the policy. A software NIC fallback can also print a successful NIC initialization.
- Expected behavior and consequence: Internal storage must default to the intended policy across discovery, attach and mount lifetimes. Boot messages should distinguish emulated software devices from a usable external link.
- Fix: Device write policy is enforced by provenance classification (`live_policy_classify_device`) applied before the `DEV_FLAG_READONLY` check; the policy is armed before ATA, AHCI, NVMe and VirtIO block initialization; the name-based hda/hdb internal-disk registration was removed.
- Regression check: Use disposable writable backends for each bus with write counters. A QEMU read-only attachment cannot establish guest-side enforcement.
- Result and limits: PASS. `test_fs05_multibus_provenance_enforcement` covers ahci0, nvme0n1 and vdblk0 backends with `total_blocked_writes==4` under a `-Werror` gate; QEMU headless and VGA boots with determinism hashes ([PHASE_REPORT_AUDIT_FS05.md](../docs/phase-reports/PHASE_REPORT_AUDIT_FS05.md))

## NT03 · Confirmed defect · Medium

- Owner items: 280-281. Status: RESOLVED on the development branch.
- Source: kernel/net/dns.c:49,60,69,82,108; kernel/net/dhcp.c:46,51,280,369.
- Functions or target: dns_decode_qname, dhcp_client_get_lease.
- Execution path, root cause and observed behavior: dns_decode_qname checks compression depth and packet bounds, but reaching the end of a packet without a terminating root label can exit the loop successfully. DHCP records a lease duration and acquisition time, while its lease getter tests a valid flag.
- Expected behavior and consequence: Truncated names should fail. Lease usability must follow expiry on the live client path.
- Fix: `dns_decode_qname` now tracks a completed terminator and returns `-EINVAL` when the label chain reaches end of packet without the root `0x00` octet, and rejects RFC 1035 label type bits `01`/`10`; the DNS cache lock uses irqsave variants. `dhcp_client_get_state` and `dhcp_client_get_lease` expire the lease lazily through `dhcp_expire_if_needed_locked` on the live monotonic clock (lease past `acquired_timestamp_ms + lease_time_secs*1000` invalidates the lease and returns `BOUND`/`RENEWING` to `DHCP_STATE_INIT`), with `dhcp_client_check_expiry` exposed for the maintenance path; DHCP client locks use irqsave variants.
- Regression check: Unit-test name completion and lease expiry with a controlled clock. Full packet-parser fuzzing was closed by FZ01 for the DNS/DHCP decoders, extended by FZ02 to the Ethernet/ARP/IPv4/UDP/TCP header parsers, extended by FZ03 to the ingress dispatch layer (`unit_tests_fuzz_dispatch`: echo reply, ICMP destination-unreachable, TCP RST and ARP reply egress reached through a transmit-capture device, 60k iterations per run), and extended by FZ04 to coverage-guided fuzzing (`fuzz_dispatch_libfuzzer` under clang with libFuzzer+ASan+UBSan in a dedicated CI job, plus a standalone deterministic driver in the host suite); the deterministic fuzzer (`unit_tests_fuzz_net`, 500k iterations per run across seven targets) runs in the host suite and under the CI ASan+UBSan job.
- Result and limits: PASS. `test_nt03_dns_truncation_and_dhcp_lease_expiry` covers truncated slices, unterminated chains, a compression-pointer cycle returning `-ELOOP` per the established jump-depth contract, a pointer target that runs labels to end of packet returning `-EINVAL`, invalid label bits, the root name, and a crafted DISCOVER/ACK with a 2-second lease that stays valid through 199 ticks and expires on the 200th (`DHCP_STATE_INIT`, `-ENODATA`). 139/139 host tests pass; the live USB guest boots, reads `/etc/version` from the read-only root and preserves the disposable disk digest. Packet-parser fuzzing for these decoders landed in FZ01 (`unit_tests_fuzz_net`, deterministic seeded mutation, also run under CI ASan+UBSan) and FZ02 extended it to the Ethernet/ARP/IPv4/UDP/TCP header parsers (500k iterations per run across seven targets); FZ03 extended it to the dispatch layer with a transmit-capture device (60k iterations, egress paths for echo reply, unreachable, RST and ARP reply wired to produce traffic); FZ04 added coverage-guided fuzzing of the same dispatch path (`fuzz_dispatch_libfuzzer`, clang `-fsanitize=fuzzer,address,undefined`, dedicated CI job) with a standalone deterministic driver in the host suite. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT03_NT04.md) [FZ01 report](../docs/phase-reports/PHASE_REPORT_AUDIT_FZ01.md) [FZ02 report](../docs/phase-reports/PHASE_REPORT_AUDIT_FZ02.md) [FZ03 report](../docs/phase-reports/PHASE_REPORT_AUDIT_FZ03.md) [FZ04 report](../docs/phase-reports/PHASE_REPORT_AUDIT_FZ04.md)

## AR02 · Architectural gap · Low

- Owner items: 344-345. Status: RESOLVED. The remediation pre-dated this closure: the parallel pair was already removed on main by `5be6178` and no code change was required.
- Source: kernel/core/device.c:1; kernel/drivers/device.c:1; kernel/core/fault.c:1; kernel/mm/fault.c:1; CMakeLists.txt:71,119 (line numbers as recorded at audit commit `ddfc012`).
- Functions or target: device_unregister, page_fault_dispatch (parallel implementations).
- Execution path, root cause and observed behavior: The tree audited in `ddfc012` (Dec 10, 2026) contained two extra C implementations for device/fault, absent from the generated compile database. The production variants are drivers/device.c and mm/fault.c. `5be6178` (Dec 12, 2026) removed `kernel/core/device.c` (444 lines) and `kernel/core/fault.c` (131 lines); the historical source checkout is preserved at `5be6178^`.
- Expected behavior and consequence: Parallel, divergent implementations obscure which code is shipped and tested.
- Proposed action: Review non-CMake consumers before any removal. Keep the compiled implementation authoritative in audits.
- Regression check: Compare per-target compile database paths with git ls-files. Preserve the historical source checkout.
- Result and limits: PASS, docs-only closure. Removal verified on main; no tracked reference to either removed path remains outside historical phase reports and this audit entry (`.wake/` backups are local ignored artifacts). Consumer review: every CMake target (root, tests/unit/*, tests/integration, tools) references only the authoritative pair; `device_unregister` is defined once (kernel/drivers/device.c:138), `page_fault_dispatch` once (kernel/mm/fault.c) with callers in arch/x86_64/exceptions.c and syscall/uaccess.c. Focused regression run against build/b02 compile_commands.json (292 TUs): only kernel/drivers/device.c and kernel/mm/fault.c appear for this class; comparing all 274 tracked kernel/tests/tools .c files against the database leaves exactly kernel/arch/x86_64/ring3_selftest.c and kernel/core/timer_drift.c, both wired under the ZEFITE_RING3_SELFTEST and ZEFITE_TIMER_DRIFT_SELFTEST option gates (CMakeLists.txt:77,129) and QEMU-proven in TE01/IR04 — intentional flag-gated selftests, not orphans. 141/141 CTest at the closure commit; all six CI workflows green on `20f81e1`. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_AR02.md)

## BL01 · Architectural gap · Medium

- Owner items: 311-312,314-318. Status: RESOLVED with limits.
- Source: CMakeLists.txt:18,21; kernel/CMakeLists.txt:21,45; kernel/arch/x86_64/switch.asm:15; kernel/arch/x86_64/syscall_entry.asm:48.
- Functions or target: thread_switch_asm, syscall_entry_stub, zefite_kernel_objects (CMake target).
- Execution path, root cause and observed behavior: The freestanding C flags explicitly disable stack protection. The actual compiled EFI image has executable and read-only PE sections, but the page-table permissions and stack-protector runtime are separate concerns.
- Expected behavior and consequence: Stack protection, SIMD state and ABI rules require kernel-compatible implementations and binary verification.
- Proposed action: Specify entropy, guard lifetime and a fault-safe panic handler before enabling canaries. Review machine code at all assembly entries.
- Fix: kernel and UEFI loader compile with `-fstack-protector-strong -mstack-protector-guard=global` (freestanding image has no TLS). New runtime `kernel/core/ssp.c` + contract in `zefite/core/ssp.h`: global `__stack_chk_guard` in `.bss`, drawn at boot from RDRAND (CPUID-gated, 16 retries) mixed with RDTSC samples, no-RDRAND fallback mixes two TSC samples around an I/O delay; value forced nonzero and never baked into the binary. Guard lifetime: initialized exactly once as the first action of each image entry (`kernel_main`, `zefite_efi_main`), both entries `no_stack_protector` so their prologues never read the zero guard. `__stack_chk_fail` is unprotected, reports via serial and enters `kpanic_with_frame` (interrupts disabled, backtrace, halt). Flag-gated selftest (`ZEFITE_SSP_SELFTEST`, off by default) corrupts a protected frame's canary at `rbp-8` and must trip the panic halt; `test_qemu_usb.ps1 -ExpectSspSelftest` asserts the trigger, and a CI cross-build gate boots the probe image.
- Regression check: Inspect emitted code and section map and verify approved runtime guards in the guest.
- Result and limits: RESOLVED with limits. PASS: machine-code review — `syscall_entry_stub` and `thread_switch_asm` carry zero guard references, 455 C functions call `__stack_chk_fail`, `kernel_main` prologue has no canary load, guard sits in `.bss` via the PECOFF `.refptr` indirection; in-guest QEMU selftest — corrupted canary tripped `__stack_chk_fail` into the panic halt without the corrupted frame returning; standard headless+VGA, Ring 3 and drift boots re-verified on the instrumented kernel; determinism pairs standard `4D6A7004`/`5AB3705F`, SSP probe `CB91D41C`/`F33AEF9F`, drift `7825E048`/`8111D607`, Ring 3 `FEC90B88`/`6E4297A7`; 141/141 CTest; kernel +32,768 bytes, EFI +30,720 bytes within the budget gate. Limits: the no-RDRAND fallback (two TSC samples around an I/O delay) is low entropy on its own; canaries do not stop canary-skipping writes, heap corruption or control-flow hijack; the selftest pins GCC's `rbp-8` canary placement (a compiler change would fail the gate); the EFI fail path's VGA-text alert assumes 0xB8000 is VRAM, which a GOP-only firmware may not map. CI: all six workflows green on `9164cf7`, including the new selftest gate's first execution. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_BL01.md)

## TE02 · False positive · Low

- Owner items: 359-361,364,366. Status: CLOSED for this narrow claim. No correction required.
- Source: .github/workflows/sanitizers-and-static-analysis.yml:29,35,67; tests/unit/drivers/test_storage_fault.c:121,184; tests/stress/test_stress.c:1.
- Functions or target: test_bad_sector_fault_injection, test_transient_fault_injection, test_heap_stress.
- Execution path, root cause and observed behavior: Published CI defines an ASan/UBSan build and a cppcheck invocation. The tree also contains real I/O-failure fixtures and allocator stress tests. The cppcheck job ends with || true.
- Expected behavior and consequence: These facilities already exist. Availability does not prove a clean sanitizer run on this revision or coverage of every subsystem.
- Proposed action: Retain existing jobs and fixtures. Distinguish advisory analyzer output from a gating check.
- Regression check: The clean host suite exercised registered storage and stress tests. Review the separate local cppcheck XML; sanitizer jobs were not run here.
- Result and limits: Registered CTest suite passed. Local cppcheck ran. ASan/UBSan runtime and CI status were not verified.

## BL02 · Confirmed defect · Low

- Owner items: Section 17. Status: RESOLVED on the development branch.
- Source: kernel/lib/image_builder.c:30,226,236; tests/unit/gp/test_gp_storage_ui.c:40,42.
- Functions or target: image_builder_format_ext2 and GP storage test fixture.
- Execution path, root cause and observed behavior: A fresh default build emits repeated warnings about an unused deterministic parameter plus a fixed-length byte fixture initialized from a longer terminated literal. The fixture hashes four explicit bytes.
- Expected behavior and consequence: The prior warning-free baseline cannot be reproduced. No critical compiler error follows from these two diagnostics.
- Fix: The `bool deterministic` parameter was removed from `image_builder_format_ext2` — the timestamp argument alone expresses the caller's choice, so the interface now says who chooses the timestamp instead of suppressing a dead parameter with a `(void)` cast; the declaration, both kernel callers ([image_builder.c](../kernel/lib/image_builder.c), [live_boot.c](../kernel/live/live_boot.c)) and five test call sites were updated, with the compiler verifying every site. The GP storage fixture already uses explicit byte initialization.
- Regression check: Rebuild from an empty directory and compare diagnostics per unique source site.
- Result and limits: PASS. A fresh configure-and-build from an empty directory (`build/bl02-warn`, 7512 steps, 1.82 MB captured output) completed with zero warnings and zero errors on the current tree — the prior 43 unused-parameter and one fixed-length-initializer diagnostics no longer reproduce. After the interface change: 139/139 CTest, two USB image builds both SHA-256 `AAD7F02A6028D7B97B169E12A53BEF481E68291F9B91AB64E75A51EAA27756AF`, headless and VGA QEMU boots pass with the disposable disk digest preserved. [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_BL02.md)

## FS06 · Potential defect · High

- Owner items: 245-246. Status: RESOLVED on the development branch.
- Source: kernel/fs/vfs.c:590,613,629,631,638,657,661,663,669; kernel/syscall/capability.c:60.
- Functions or target: vfs_read, vfs_write, vfs_seek, handle_table_clone.
- Execution path, root cause and observed behavior: vfs_read and vfs_write use the current file offset across a driver call and then increment it. Seek and append change the same field. Cloned capabilities can share the file object.
- Expected behavior and consequence: Concurrent operations on one file description need defined position and reference semantics. The current read-update pair is unsynchronized.
- Fix: Each `vfs_file` carries an `io_lock`; read, write and seek snapshot the offset, run the driver operation, and update the offset serialized under the lock with the file reference retained throughout; seek target computation is overflow-safe.
- Regression check: Interleave reads, append, seek and close on a shared file description using a RAM device.
- Result and limits: PASS. `test_vfs_shared_description_and_inflight_close` ([test_vfs.c:499](../tests/unit/fs/test_vfs.c)) and `unit_tests_vfs` 10/10; QEMU boot and determinism hashes ([PHASE_REPORT_AUDIT_FS06.md](../docs/phase-reports/PHASE_REPORT_AUDIT_FS06.md))

## NT04 · Architectural gap · Medium

- Owner items: 279. Status: RESOLVED on the development branch.
- Source: kernel/net/arp.c:108,124,155,165; kernel/net/net.c.
- Functions or target: arp_table_age.
- Execution path, root cause and observed behavior: arp_table_age can expire entries, but the production kernel has no call site for this routine. Bounded capacity and replacement exist.
- Expected behavior and consequence: An entry learned from the network should expire according to the active clock. Host calls to the helper do not age production entries.
- Fix: `netd_init` in [netcli.c](../kernel/net/netcli.c) cancels any prior event and registers a repeating one-second `timer_event_t` whose callback runs `netd_periodic_maintenance`. Maintenance converts elapsed monotonic milliseconds into whole seconds (capped at `UINT32_MAX`, drift-free by advancing the last-aged marker by exactly the applied delta) and calls `arp_table_age` on the default table, alongside DHCP lease expiry via `dhcp_client_check_expiry` and the DNS cache expired sweep. The netd status, ARP table, DNS cache and DHCP client locks use irqsave variants because maintenance now runs in timer context, and status counters are published under the netd lock.
- Regression check: Advance the guest timer and check that a learned neighbor expires without a test directly calling the ageing helper.
- Result and limits: PASS. `test_nt04_timer_driven_arp_and_dhcp_expiry` inserts a dynamic entry (2-second TTL) and a static entry, drives `timer_on_tick()` only, and asserts `maintenance_cycles >= 2`, `arp_evictions >= 1`, dynamic lookup `-ENOENT` and static lookup intact. 139/139 host tests pass; the live USB guest boots with the maintenance timer active and preserves the disposable disk digest. [Remediation report](../docs/phase-reports/PHASE_REPORT_AUDIT_NT03_NT04.md)

## SV01 · Confirmed defect · High

- Owner items: 339-340. Status: RESOLVED on the development branch.
- Source: kernel/sched/service.c:59,61,103,105,118; kernel/sched/process.c:147.
- Functions or target: service_launch_locked, process_create.
- Execution path, root cause and observed behavior: service_launch_locked can mark the service running when a requested worker could not be created. When the caller supplies an address space, process_create takes a further reference and successful launch retains the original one.
- Expected behavior and consequence: A running service must have a runnable worker and an owner for each retained allocation.
- Fix: `service_launch_locked` rolls back failed starts (closing the supervisor channel and endpoint, cleaning up process and thread) and marks the service running only after a worker is created; kernel services are created directly without a temporary address-space reference.
- Regression check: Force a failed worker allocation and verify service status, endpoint owners and free resources.
- Result and limits: PASS. `test_worker_creation_failure_rollback_and_handle_cleanup` forces `-ENOMEM` worker failures and verifies rollback, zero leaks and 20 start/stop cycles; `unit_tests_service_supervisor` 11/11 ([PHASE_REPORT_AUDIT_SV01.md](../docs/phase-reports/PHASE_REPORT_AUDIT_SV01.md))

## IR05 · Potential defect · Medium

- Owner items: 121-122. Status: RESOLVED with limits.
- Source: kernel/core/irq.c:53,87,124,172; kernel/include/zefite/core/irq.h:26.
- Functions or target: irq_dispatch, irq_unregister_handler, irq_synchronize_unregister, irq_get_inflight_count.
- Execution path, root cause and observed behavior: Dispatch snapshots the handler under a lock and invokes it after dropping the lock. Unregister removes the slot without waiting for callbacks already selected.
- Expected behavior and consequence: Removal alone does not establish quiescence. Whether this is a defect for a given caller depends on the handler lifetime and teardown contract.
- Proposed action: Define and test whether unregister synchronizes with in-flight handlers before retiring callback state.
- Fix: the lifetime contract is defined in `zefite/core/irq.h`. `irq_unregister_handler` retires the slot atomically and never waits — after it returns no new dispatch invokes the retired handler, and it stays safe from any context including self-unregister, whose in-flight invocation completes normally with EOI and epilogue. New `irq_synchronize_unregister` blocks until every in-flight invocation of the IRQ drains and is the required step before freeing handler state (thread context only: waiting from dispatch context can deadlock against a nested in-flight dispatch on the same stack). Dispatch tracks a per-IRQ in-flight depth (`irq_inflight[]`, incremented with the handler snapshot, decremented at the epilogue) with a `irq_get_inflight_count` diagnostics getter; `irq_init` resets it.
- Regression check: Check registration, removal and device detach during an in-flight benign handler.
- Result and limits: RESOLVED with limits. PASS: `unit_tests_irq` extended to nine scenarios — self-unregister from the handler (no deadlock, in-flight count observed as 1 inside the handler, EOI and epilogue complete, retired handler never invoked again, EOI still sent for the unhandled dispatch); dispatch-context unregister of another IRQ returns without waiting; thread-context detach order (register, dispatch, unregister, synchronize, dispatch -> unhandled + EOI); and a threaded in-flight regression in which a worker thread dispatches a blocking handler, the main thread retires the slot, observes the invocation still in flight (`irq_get_inflight_count == 1`), then blocks in `irq_synchronize_unregister` until a deterministic handshake releases the handler and the count drains (POSIX threads via CMake `Threads` detection, `ZEFITE_IRQ_TEST_PTHREAD`). 141/141 CTest. Limits: on the single-CPU kernel thread context structurally never overlaps interrupt context, so `irq_synchronize_unregister` returns immediately on bare metal today — the wait is exercised by the host test that simulates the in-flight window with a second thread; the single-CPU global dispatch state (`irq_dispatch_depth`, `irq_inflight[]`) must become per-CPU at an SMP conversion (tracked under AR01); a handler unregistering a different currently in-flight IRQ defers quiescence to that dispatch's completion and must not free that handler's state from dispatch context. CI: all five triggered workflows green on `8a2ef94` (the first run on `1939d1e` failed only the Linux clang host build — glibc hides `nanosleep` under strict ANSI; fixed by requesting `_POSIX_C_SOURCE`, the HP03 pattern); the Live USB E2E workflow's push filter does not list `kernel/core/**` or `kernel/include/**` (pre-existing gap, noted for the CI owner; the boot path ran in the main CI's QEMU gate) — fixed in CI01: the push filter now covers `kernel/**`, `cmake/**` and the root `CMakeLists.txt` ([PHASE_REPORT_AUDIT_CI01.md](../docs/phase-reports/PHASE_REPORT_AUDIT_CI01.md)). [Phase report](../docs/phase-reports/PHASE_REPORT_AUDIT_IR05.md)
