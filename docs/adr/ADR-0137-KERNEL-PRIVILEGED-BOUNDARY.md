# ADR-0137: Kernel privileged boundary — current inventory and staged isolation proposal

- Status: PARTIALLY ACCEPTED. Stage 1 (severable build components) approved by the owner and implemented on 17 December 2026 — see [phase report](../phase-reports/PHASE_REPORT_AUDIT_AR01_STAGE1.md). Stages 2 and 3 and the minimal privileged set remain PROPOSED, awaiting the owner decision each stage gate requires.
- Date: 14 December 2026
- Deciders: Project Owner
- Related: [ADR-0002](ADR-0002-STANDALONE-KERNEL-DISTRIBUTION.md), [ADR-0004](ADR-0004-KERNEL-USER-BOUNDARY-AND-PRIVILEGE-MODEL.md), [ADR-0133](ADR-0133-RELEASE-PACKAGING.md), [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md), audit finding [AR01](../../audit/FINDINGS.md#ar01--architectural-gap--high)
- Prerequisites: memory (VM01-VM07), boot entry (BT01/BT02), scheduling (SC01-SC03), capability/IPC lifetime (CP01/CP02), service launch rollback (SV01) — all remediated and verified.

## Context and problem statement

Zefite is described as a microkernel, but the shipped privileged image is a monolith: one object library (`zefite_kernel_objects`) links drivers, filesystems, live-root policy, networking, the hardware matrix, the boot manager, the desktop session and the installer into both `zefite_kernel` and `BOOTX64.EFI`. Every line runs in Ring 0. Packaging a separate archive does not establish a privilege boundary, and no compile-time or runtime mechanism exists to exclude optional subsystems from the privileged image.

This ADR records the measured current state and proposes a staged boundary. It decides nothing by itself.

## Measured current state (link inventory, `build/b02`, 14 December 2026)

146 objects, 4,690,088 object-code bytes linked into the privileged image:

| Subsystem | Objects | Object bytes | Notes |
|---|---:|---:|---|
| core (kernel_main, irq, timer, sync, panic) | 51 | 1,683,616 | includes capability manifest (89,120 B object) |
| network | 18 | 633,111 | TCP, UDP, IPv4, ARP, DHCP, DNS, netcli, loopback |
| drivers | 14 | 394,255 | ATA, AHCI, NVMe, VirtIO block/net, PCI, PS/2 |
| filesystem/live | 10 | 419,276 | VFS, ext2, bcache, live policy/snapshot |
| mm | 10 | 370,109 | PMM, VMM, heap, aspace, replacement |
| bootmgr | 4 | 212,401 | install/update/uninstall logic |
| installer | 5 | 173,404 | installer stages |
| desktop/session | 3 | 142,400 | desktop session, compositor (video/compositor.c, 69,390 B) |
| syscall/IPC | 5 | 196,898 | syscall dispatch, uaccess, capability, channel |
| hw | 5 | 137,187 | hardware matrix and probes |
| sched | 4 | 119,467 | scheduler, process, service |
| arch | 11 | 113,800 | x86-64 entry, IDT, TSS, switch, UEFI handoff |
| other core | 6 | 94,163 | |

AI platform code is absent from the inventory: ADR-0136 (accepted 12 December 2026) retired it, and no AI object remains in the privileged image.

Additional facts:

- All privileged code executes in Ring 0 (CPL 0). Ring 3 exists for user tasks through the SYSCALL/SYSRET boundary (ADR-0004, UA01 remediation), but no production system service runs in Ring 3 today.
- The service subsystem (`service_register`/`service_launch_locked`) provides launch, supervisor channels, and fail-closed rollback (SV01 remediation), but no production caller registers through it; boot-time "services" are direct C calls from `kernel_main` initialization.
- The IPC contract for out-of-kernel services exists: channels plus capability transfer with lifetime refcounting (CP01/CP02), documented in [ABI_AND_SERVICE_CONTRACTS.md](../architecture/ABI_AND_SERVICE_CONTRACTS.md).
- Build configuration offers no component granularity: the only options are `ZEFITE_BUILD_KERNEL` and `ZEFITE_BUILD_TESTS`.

## Decision requested

Approve a staged boundary with the following target classification. Stages land as separate owner-authorized phases; each stage keeps the default image bootable and the full test suite green.

### Stage 1 — severability without image change (build system only)

Add per-subsystem CMake component switches (`ZEFITE_COMPONENT_INSTALLER`, `ZEFITE_COMPONENT_DESKTOP`, `ZEFITE_COMPONENT_BOOTMGR`, `ZEFITE_COMPONENT_NET`, default ON) and guard the corresponding `kernel_main` call sites. Acceptance: a build with installer, desktop and bootmgr excluded links, boots in QEMU to `[ZEFITE_KERNEL_BOOT_OK]`, mounts the read-only live root, and passes the host suite; the default build remains byte-identical to today's image.

### Stage 2 — least-privileged subsystems become Ring 3 services

The installer, desktop session/compositor and boot manager move out of the privileged image into user services over channels and capabilities. They need no direct hardware access: storage goes through VFS handles, the framebuffer through a kernel display driver exposing a capability, and boot decisions through a minimal in-kernel boot-policy stub.

### Stage 3 — driver isolation behind a kernel DMA/IRQ shim

Storage and network drivers move to user-mode servers; the kernel retains a minimal shim owning interrupt lines, DMA buffer ownership and the block/network dispatch tables. Filesystem and networking stacks follow the drivers.

### Minimal privileged set (target end state)

Scheduler, address spaces and VMM, PMM and heap, syscall/capability/channel core, interrupt and timer core, exception containment, the UEFI boot handoff, the live-root read-only policy, and the driver shim. Everything else is a restartable service.

### Supervision and crash isolation

The existing service lifecycle (registered config, supervisor channel, fail-closed rollback per SV01) becomes the launch path for Stage 2 services. Crash isolation proposal: a service fault is contained by the Ring 3 fault path (UA01), the supervisor is notified over its channel, the service's capabilities are revoked, and restart follows a bounded-retry policy with the service's own persistent state untouched. Restart policy details (retry counts, watchdog) are deferred to the Stage 2 phase report for owner sign-off.

## Consequences

- Positive: a measured, enforceable privilege boundary; smaller attack surface in Ring 0; independently distributable kernel per ADR-0002 with optional packs per ADR-0133; future architectural changes cannot silently reintroduce privileged functionality because Stage 1 switches make the composition explicit in CI.
- Negative: each stage adds IPC latency on its boundary paths; driver isolation (Stage 3) requires DMA buffer lifetime rules that do not exist yet; service restart semantics need careful capability-revocation design to avoid the CP01/CP02 class of lifetime defects.
- Neutral: the default image is unchanged until a stage is approved and implemented.

## Acceptance for a future implementation

Per the AR01 regression check: the final link inventory is re-inspected per stage (object list diff in the phase report), actual CPL of the remaining privileged set is documented, service liveness is proven by the SV01 execution-acknowledgement contract, and QEMU boots with optional services absent pass the standard harness. No stage claims completion without these.
