# ADR-0005: Per-Process Virtual Address Space Isolation and Lifecycle Model

- Status: ACCEPTED
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P04

## Context and Problem Statement

In Zefite OS, user-mode processes execute unprivileged code in Ring 3. To maintain strict fault isolation and security:
1. Every process must execute within its own private virtual address space.
2. No user process may read, write, or execute code or data from another user process without explicit shared-memory IPC capabilities.
3. User processes must not have direct access to kernel text, stacks, heaps, or sensitive hardware structures (e.g., page tables, APIC registers).
4. When a thread switches privilege into Ring 0 (via `SYSCALL` or hardware interrupts), the CPU continues executing with the current process's CR3. Therefore, the higher-half kernel virtual address space (`0xFFFF800000000000` to `0xFFFFFFFFFFFFFFFF`) must be identical and valid in every active address space.
5. When a process exits or is destroyed, all allocated user-level page tables and mapped physical frames must be systematically reclaimed without leaking memory or corrupting shared kernel structures.

## Decision Drivers

- **Security & Multi-Tenant Isolation**: Mutual user address space isolation is a foundational microkernel invariant.
- **Fail-Closed Validation**: Every virtual address mapped or unmapped by an address space operation must be strictly validated against user canonical boundaries (`0x0000000000001000` to `0x00007FFFFFFFFFFF`).
- **Resource Reclaimability**: Page tables are hierarchically allocated. Address space destruction must guarantee zero memory leaks across 4-level paging hierarchies.
- **Concurrency & Reference Counting**: Multiple threads (threads of the same process) share an address space. Address space destruction must be reference-counted and synchronized.
- **Zero Kernel Pollution**: Lower half (indices 0..255) is exclusively per-process; upper half (indices 256..511) is strictly shared from the kernel master PML4.

## Considered Alternatives

1. **Alternative 1: Single Shared Address Space with Ring 3 / Ring 0 Page Protection**:
   - Run all user processes in one global address space, isolating processes via memory protection keys or software segmentation.
   - *Drawback*: Vulnerable to speculative execution side channels (e.g., Spectre, Meltdown), lacking process-to-process isolation, and violating modern OS security standards.
2. **Alternative 2: Full Deep-Copy of All Kernel Page Tables on Each Fork/Creation**:
   - Deep copy PML4, PDPT, PD, and PT for kernel space.
   - *Drawback*: Enormous memory waste (hundreds of KiB/MiB per process), synchronization nightmare when kernel expands heap or mappings dynamically.
3. **Alternative 3: Higher-Half Shared PML4 Pointer Cloning with Private Lower-Half (Chosen)**:
   - Root PML4 table allocated per address space (4 KiB physical frame).
   - PML4 entries 0..255 are zeroed and dedicated to process-private user mappings.
   - PML4 entries 256..511 are shallow-copied from `kernel_pml4` on creation, sharing the upper 128 TiB (direct physical map, kernel text, heap).
   - Page table modifications in user space only affect private tables; kernel space updates remain shared.

## Decision Outcome

Adopt **Alternative 3: Higher-Half Shared PML4 Pointer Cloning with Private Lower-Half and Reference-Counted Lifecycle (`aspace_t`)**.

### 1. Address Space Geometry

| Region | PML4 Index Range | Virtual Address Range | Usage |
|---|---|---|---|
| Null Guard Page | Entry 0, Page 0 | `0x0000000000000000` - `0x0000000000000FFF` | Permanently unmapped (catches NULL dereferences) |
| User Canonical Space | 0..255 | `0x0000000000001000` - `0x00007FFFFFFFFFFF` | Isolated per process (code, data, heap, stack) |
| Non-Canonical Gap | N/A | `0x0000800000000000` - `0xFFFF7FFFFFFFFFFF` | CPU hardware GP fault if dereferenced |
| Kernel Canonical Space | 256..511 | `0xFFFF800000000000` - `0xFFFFFFFFFFFFFFFF` | Shared across all PML4s (Direct map, heap, drivers) |

### 2. Core Abstractions and API

```c
typedef struct aspace {
    uint64_t pml4_phys;          /* Physical base of root PML4 for CR3 */
    page_table_t *pml4_virt;     /* Virtual address of PML4 in kernel direct map */
    spinlock_t lock;             /* Spinlock protecting page table modifications */
    int32_t refcount;            /* Active references (threads / handles) */
    size_t mapped_pages;         /* Active user pages mapped */
} aspace_t;
```

#### Lifecycle Operations:
- `aspace_create()`: Allocates PML4 frame, zeroes lower 256 entries, clones upper 256 entries from `kernel_pml4`, initializes lock and refcount to 1.
- `aspace_ref(aspace_t *aspace)`: Safely increments refcount.
- `aspace_unref(aspace_t *aspace)`: Safely decrements refcount; if it reaches 0, invokes `aspace_destroy()`.
- `aspace_destroy(aspace_t *aspace)`: Recursively frees all user page tables (PT, PD, PDPT) in entries 0..255, optionally reclaims mapped user frames, frees root PML4 frame to PMM, and frees `aspace_t` structure.
- `aspace_map(aspace, virt, phys, size, flags)`: Enforces user bounds, adds `VMM_FLAG_USER | VMM_FLAG_PRESENT`, installs mappings.
- `aspace_unmap(aspace, virt, size, free_frames)`: Unmaps user pages and prunes empty page tables.
- `aspace_alloc(aspace, virt, size, flags)`: Allocates anonymous physical frames from PMM and maps them to contiguous user virtual memory.
- `aspace_switch(aspace)`: Sets CR3 register to `aspace->pml4_phys` (or tracks active address space in host tests).
- `aspace_get_current()`, `aspace_switch_kernel()`, `aspace_get_kernel()`.

### 3. Invariants and Safety Guarantees

1. **Upper-Half Immunity**: No user mapping, unmapping, or permission change may affect PML4 indices >= 256. Any operation targeting virtual address >= `0x0000800000000000` is rejected with `-EINVAL`.
2. **Null Guard Invariant**: Virtual addresses below `0x1000` are strictly forbidden from being mapped.
3. **No Execution of User Pages in Supervisor Mode**: User pages are marked with `VMM_FLAG_USER`. Kernel executes with `CR4.SMEP = 1` preventing execution of user code from Ring 0.
4. **Recursive Cleanup Completeness**: Address space destruction must traverse all populated branches of the lower 256 entries and return all intermediate table frames (PT, PD, PDPT) to the physical frame allocator (PMM).

## Test and Acceptance Plan

- Test `test_aspace_create`: Verify lower 256 entries are 0, upper 256 match `kernel_pml4`.
- Test `test_aspace_map_isolation`: Map addresses in Space A, verify they do not exist or collide in Space B.
- Test `test_aspace_boundary_enforcement`: Validate rejection of null page, canonical hole, and kernel space.
- Test `test_aspace_alloc_and_free`: Allocate anonymous memory, translate, verify data access, unmap, verify frame reclamation.
- Test `test_aspace_refcounting`: Multi-thread reference tracking; destruction only on final unref.
- Test `test_aspace_destruction_reclamation`: Measure PMM free frames before create/map and after destroy; verify complete zero-leak reclamation.
- Test `test_aspace_switching`: Verify CR3 context tracking across multiple spaces and back to kernel.
