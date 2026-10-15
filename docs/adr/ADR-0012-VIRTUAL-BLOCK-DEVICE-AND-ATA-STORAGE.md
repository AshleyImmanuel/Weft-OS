# ADR-0012: Virtual Block Device and ATA Storage Driver Architecture

## Status
Accepted

## Context
Persistent storage in an operating system requires a concrete block device implementation that interfaces with physical or virtual disk controllers. In QEMU, basic storage is presented via either IDE/ATA controllers (standard PC ISA/PCI ports `0x1F0`-`0x1F7`), VirtIO-Blk, or RAM-backed virtual disks (`vblk`).

To establish a resilient, testable, and production-ready storage stack for Zefite OS:
1. We must support both virtual in-memory block devices (`vblk`) for deterministic hermetic testing and high-speed execution.
2. We must provide an ATA PIO driver that runs directly on QEMU virtualized IDE controllers (`-hda`, `-drive file=...,format=raw,if=ide`) and real hardware.
3. Both virtual and hardware-backed drivers must implement the uniform `device_t` interface introduced in ADR-0011, ensuring higher layers (block cache, filesystems, VFS) remain completely agnostic of underlying storage media.

## Decision
We implement a dual-driver storage architecture:

### 1. Virtual Block Device Driver (`vblk`)
Defined in `kernel/include/zefite/drivers/vblk.h` and implemented in `kernel/drivers/vblk.c`:
- Represents an in-memory block storage device backed by contiguous or paged kernel buffers.
- Implements `device_ops_t`: `read`, `write`, `ioctl`, and `flush`.
- Supports sub-sector unaligned access through a verified read-modify-write pipeline.
- Integrates a hardware fault simulation harness (`VBLK_FAULT_NONE`, `VBLK_FAULT_IO_ERROR`, `VBLK_FAULT_CORRUPT`) to test failure-path recovery in block caches and filesystems.
- Enforces strict sector bounds, preventing buffer overruns and integer overflow during LBA translation.

### 2. Standard ATA/IDE PIO Storage Driver (`ata`)
Defined in `kernel/include/zefite/drivers/ata.h` and implemented in `kernel/drivers/ata.c`:
- Interfaces with the primary ATA controller at base I/O port `0x1F0` and control port `0x3F6`.
- Drives disk detection using the standard ATA `IDENTIFY` command (`0xEC`), parsing total sector capacity and model metadata.
- Implements 28-bit and 48-bit LBA sector reading (`0x20` / `0x24`) and sector writing (`0x30` / `0x34`) using standard port I/O (`inw`/`outw`).
- Polls status registers (`BSY`, `DRQ`, `ERR`, `DF`) with bounded busy-wait loops and millisecond timeouts to prevent kernel hangs on degraded media.
- Registers identified drives as `blk0`, `blk1`, etc. in the unified device registry.
- In host test mode (`ZEFITE_HOST_TEST`), port I/O operations are mocked or conditionally bypassed so all unit tests execute hermetically on host development machines.

## Consequences
- **Positive**: Seamless dual support: QEMU boots with real disk images via ATA PIO, while unit tests run fast, isolated, and with fault injection via `vblk`.
- **Positive**: Strict decoupling: Upper-level filesystems and block caches interact only with `device_t` and `block_dev_info_t`.
- **Positive**: Fail-closed security: Comprehensive bounds checking and read-only protection prevent silent disk corruption.
- **Neutral**: ATA PIO uses CPU-driven polling. While simple, reliable, and universal across all PC virtualization platforms, DMA (Bus Master IDE) will be introduced in future optimization phases.
