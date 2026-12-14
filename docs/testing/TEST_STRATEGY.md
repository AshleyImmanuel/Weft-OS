# Zefite OS — Testing Strategy & Quality Gates

Version 1.0 | 15 October 2026

## 1. Test Levels & Execution Tiers
Zefite OS enforces a four-tiered test strategy to verify correctness before advancing across micro-phases:

```text
[ Tier 4: Hardware Matrix & Live USB ]  (Physical machines, disposable USB media)
       ^
[ Tier 3: QEMU Emulation Tests ]       (Automated headless boots, serial markers, timeouts)
       ^
[ Tier 2: Subsystem Integration ]      (IPC loopback, virtual block caching, VFS operations)
       ^
[ Tier 1: Host-Side Unit Tests ]       (Data structures, allocators, parsers, cryptographic hashing)
```

### Tier 1: Host-Side Unit Tests
- Fast, deterministic tests running on the development host.
- Targets standalone algorithmic logic: memory bitmap math, page table structures, list manipulation, capability token validation, message serialization.
- Executed via standard build scripts without emulator overhead.

### Tier 2: Subsystem Integration Tests
- Validates interfaces between kernel subsystems or user-mode daemons.
- Tests service supervisor crash/restart behavior, message queue overflow handling, block cache flush mechanics.

### Tier 3: QEMU Headless Emulation Tests
- The primary automated gate for OS runtime execution (starting in Phase Z08).
- Launches `qemu-system-x86_64` headlessly (`-nographic -serial stdio -display none`).
- Captures serial output, asserts expected milestone markers, and enforces an automatic timeout to prevent hangs.
- Returns explicit exit codes (0 for PASS, non-zero for failure).
- **Register observation gate (revised 14 December 2026):** after the boot harness, CI runs [`audit/observe_boot.py`](../../audit/observe_boot.py), which samples guest CPU registers through QMP at a bounded delay after the boot marker and fails unless hardware CR3 equals the serial-advertised kernel root. This adds a time-separated, post-boot hardware observation to the Tier 3 gate instead of relying on serial markers alone (audit finding TE01, owner item 354).

### Tier 4: Hardware & Live USB Tests
- Late-stage physical media tests (H-series and R-series).
- Strictly tested on disposable media and virtualized test disks before any dual-boot installer experiments.

---

## 2. Test Evidence Standards
Every phase report must present verifiable test records:
- **Exact command lines** and **process exit codes**.
- **Tool versions** and execution context.
- **Captured logs** (including serial console output for boot tests).
- Explicit labeling: `PASS`, `FAIL`, `BLOCKED`, or `NOT RUN`.
- Any unrun test is strictly recorded as `NOT RUN` and cannot satisfy a phase gate.

## 3. Host-Stub Boundary and Evidence Hierarchy (revised 14 December 2026)

**Rule (owner item 354):** a passing host-suite result must never be presented as proof of bare-metal correctness. Host results establish algorithms and contracts only. Bare-metal claims require Tier 3 evidence against the production binary, and hardware claims require Tier 4 evidence.

Production sources carry 83 `ZEFITE_HOST_TEST` conditionals across 36 files (inventory checked 14 December 2026). The host build replaces real operations in these groups; each row lists the independent counter-evidence that covers the replaced operation outside the host build:

| Host-stub group (files) | What the host build replaces | Bare-metal counter-evidence |
|---|---|---|
| CPU state ([cpu.h](../../kernel/include/zefite/arch/x86_64/cpu.h), gdt.c, tss.c, idt.h, boundary.c) | `cli`/`sti`/`hlt`/`lgdt`/`ltr` and descriptor tables become no-ops | QEMU register samples (`if_enabled`, `hlted`, CR3); C01 switch probe; BT02 PIT-tick gate |
| Paging ([vmm.h](../../kernel/include/zefite/mm/vmm.h), vmm.c) | CR3/`vmm_phys_to_virt` assume a host direct map; mock "physical" addresses are native pointers (item 353) | `observe_boot.py` CR3 identity sample; B02 QEMU boots logging the active kernel root |
| Context switch ([sched.c](../../kernel/sched/sched.c), thread.h, process.c) | Aspace switch returns `ASPACE_OK` without a switch; stack switch is cooperative (item 352) | C01 QEMU switch/preemption probe (`[C01_QEMU_SWITCH_PASS]`: stack alignment, IF, `TSS.RSP0`, CR3 at resume) |
| User memory ([uaccess.c](../../kernel/syscall/uaccess.c), uaccess.h, syscall.c) | Real fixup recovery is compiled out; hosts use a strict-paging flag and simulated mid-copy faults | UA01 bare-metal Ring 3 #PF probe (`handled_faults=3/unhandled=0`) |
| Storage ports and DMA (ata.c, ahci.c, nvme.c, virtio_blk.c, dma_io.h) | Port I/O, BSY/DRQ polling and DMA descriptors run against mock buffers | FS05 multibus provenance test plus QEMU live-USB boots with disposable read-only disks |
| Device enumeration (pci.c, ps2.c, serial.c, virtio_net_pci.c) | PCI config cycles, i8042 and UART I/O are stubbed | QEMU boots enumerate real PCI functions; PS/2 input reaches the desktop session |
| Panic sink ([panic.c](../../kernel/core/panic.c), panic.h) | VGA text output and test hooks replace the fault path | BT01 QEMU heap-exhaustion fixture reaches `HLT=1` with the failure marker and no success marker |
| Power/probe and misc (hw_matrix.c, hw_power.c, image_builder.c, kstring) | Probes return canned results; image building and string helpers run natively | HW matrix honesty verified in every boot log; image determinism hashes per release |

**Residual gaps (tracked, not closed by this revision):** no repeatable QEMU test yet drives a full production Ring 3 syscall/sysretq round trip (the UA01 probe covers fault containment; production Ring 3 user-task bring-up is a separate phase); Tier 4 physical-media tests remain unavailable in this environment.
