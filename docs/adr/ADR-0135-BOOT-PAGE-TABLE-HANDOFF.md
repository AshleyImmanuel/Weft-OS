# ADR-0135: First switch to kernel-owned x86-64 page tables

Status: **Proposed for owner approval**, 10 December 2026. Scope: bootstrap on one x86-64 CPU. Related: [boot and toolchain](ADR-0001-BOOT-AND-TOOLCHAIN.md), [Phase A boot observations](../phase-reports/PHASE_REPORT_AUDIT_A.md).

## Decision requested

Build a private kernel root while executing on the loader's active root. Use four-level, 4 KiB supervisor mappings for the first transition. Keep the relocated image at its current virtual addresses during that switch. Establish an upper-half direct map for eligible RAM and use explicit mappings for devices. Enable user-root switching only after its separate isolation prerequisites pass.

| Resource | Mapping needed at the switch |
|---|---|
| Executing PE image, return address, kernel stack, GDT, IDT, TSS and emergency stacks | Discover actual load bounds and section flags. Keep the executing code executable and read-only, data and stacks writable and NX. Verify both ends of each live span. The raw entry needs an equivalent loader contract. |
| Loader handoff and live root snapshot | Retain validated boot info and the exact backing range of the externally allocated snapshot through its last reader. A reserved firmware range alone gives neither a usable pointer nor ownership. |
| PMM bitmap, early heap and page-table frames | Preserve existing live pointers until consumers move to verified aliases. Allocate each new paging structure from accessible RAM and keep its physical address distinct from its CPU pointer. Map only eligible RAM plus specifically owned boot allocations. Prevent writable aliases of read-only kernel pages. |
| Framebuffer and device apertures | Map only validated GOP ranges and discovered PCI BAR spans needed by a driver. Preserve appropriate memory types and avoid aliases with conflicting cache attributes. Exclude holes, firmware runtime regions and MMIO from the ordinary RAM direct map. |
| DMA and disk/network queues | Carry separate CPU virtual and device/physical addresses for rings and buffers. Existing AHCI, NVMe and VirtIO consumers need review before identity aliases can be retired. |

## Switch and failure contract

1. Check paging mode, physical address width and NX support. Reject unsupported configurations explicitly. Validate address additions, section boundaries and the direct-map window before allocating or modifying CPU state. Keep page zero unmapped in the new root.
2. Build the root in private. Walk it using accessible bootstrap memory and verify permissions at every level for the live set above. The set includes the code that performs and returns from the CR3 write. Preserve the loader root and all live transition mappings until verification finishes.
3. With interrupts masked, install the root, read CR3 back and verify the continuation under the new mappings. Publish the active root only on success. A failure before the write releases private paging frames and stops boot with a serial diagnostic. A post-switch stop path must have its own verified code, stack and serial access.
4. User roots cannot rely on copying upper-half entries while kernel code or stacks still need low supervisor mappings. Define, validate and test that transition separately before running user threads. Enable interrupts only after the IRQ-entry, EOI and scheduler contracts are ready.

## Acceptance for a future implementation

Use disposable OVMF guests with relocated images, fragmented RAM and usable RAM above the bootstrap window. Show that serial and hardware CR3 identify the same owned root, the stack and handoff survive, the live snapshot remains readable, and VGA and headless boot work. Exercise allocation failure at every construction level, permission checks including aliases, and unsupported CPU/geometry inputs. Validate the first user switch separately in QEMU.

Activating today's 16 MiB root would drop the observed relocated image and stack. Cloning firmware tables wholesale would import unknown ownership, device mappings and permissions. The proposed transition costs additional temporary mappings and requires explicit reservations, but gives those mappings a defined lifetime. B01 implements failure handling for the current constructor. Architecture approval and the later implementation are still pending.
