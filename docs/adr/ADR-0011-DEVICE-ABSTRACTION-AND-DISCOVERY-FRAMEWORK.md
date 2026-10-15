# ADR-0011: Device Abstraction and Discovery Framework

## Status
Accepted

## Context
As Zefite OS advances into Stage D (Storage and Devices), the operating system requires a uniform, robust, and extensible mechanism to represent, discover, and operate on physical and virtual devices. Without a standardized device abstraction layer:
1. Drivers would interact directly with higher-level subsystems (filesystems, network stacks, user-space servers), causing tight coupling and architectural leakage.
2. Hardware drivers would hardcode device assumptions, breaking hardware agnosticism and clean portability between QEMU virtualized environments and bare-metal targets.
3. Uncontrolled concurrent access, device hot-unplugging, or asynchronous teardown could trigger use-after-free conditions and race conditions in kernel memory.

A microkernel-oriented device framework must decouple device classification, lifecycle management, reference counting, and capability-checked I/O operations from specific hardware implementations.

## Decision
We implement a unified, clean-room Device Abstraction and Discovery Framework in `kernel/include/zefite/device.h` and `kernel/core/device.c` based on the following architectural invariants:

### 1. Device Classification and Identity
Every device registered in Zefite OS is classified into a defined `device_class_t`:
- `DEV_CLASS_UNKNOWN`: Uninitialized or generic peripheral.
- `DEV_CLASS_BLOCK`: Sector-addressable storage media (SATA, IDE, NVMe, VirtIO-Blk, RAM disk).
- `DEV_CLASS_CHAR`: Stream-oriented character devices (UART serial, virtual TTY, random number generator).
- `DEV_CLASS_NET`: Packet-oriented network interface cards (VirtIO-Net, e1000, Realtek).
- `DEV_CLASS_INPUT`: Event-driven human interface devices (PS/2 keyboard, mouse, VirtIO-Input).
- `DEV_CLASS_BUS`: Bus controllers managing child devices (PCI, PCIe, USB, ACPI).

Each device has:
- A unique numerical identifier (`device_id_t dev_id`).
- A canonical ASCII name (`name[DEVICE_NAME_MAX_LEN]`, maximum 32 bytes including null terminator), e.g., `blk0`, `ttyS0`, `net0`. Names must be unique across the entire registry.
- Device state flags (`DEV_STATUS_OFFLINE`, `DEV_STATUS_ONLINE`, `DEV_STATUS_BUSY`, `DEV_STATUS_ERROR`).
- Device operational flags (`DEV_FLAG_READONLY`, `DEV_FLAG_REMOVABLE`, `DEV_FLAG_VIRTUAL`).

### 2. Typed Device Operations (`device_ops_t`)
Device operations are abstracted via a standard function pointer table:
- `open(dev)`: Initialize and prepare the device for access.
- `close(dev)`: Release resources acquired during open.
- `read(dev, offset, buffer, count, bytes_read)`: Read byte stream or sector data with strict bounds verification.
- `write(dev, offset, buffer, count, bytes_written)`: Write data with read-only protection checks.
- `ioctl(dev, cmd, arg)`: Device-specific control commands and querying.
- `flush(dev)`: Commit volatile write caches to underlying persistent media.

Kernel wrapper functions (`device_read()`, `device_write()`, `device_ioctl()`, `device_flush()`) validate all input arguments, buffer pointers, operational states, and `NULL` function pointers, returning standard `errno` codes (`ENOSYS`, `EINVAL`, `EROFS`, `ENODEV`, `EFAULT`) without risking null-pointer dereference crashes.

### 3. Block Device Specialization (`block_dev_info_t`)
Devices classified as `DEV_CLASS_BLOCK` embed block storage geometry:
- `sector_size`: Typically 512, 2048, or 4096 bytes (must be power of two).
- `total_sectors`: Total 64-bit addressable sector count.
- `block_size`: Logical filesystem block size (multiple of sector size).
- Helper routines `device_read_blocks()` and `device_write_blocks()` translate logical block indices into byte offsets and enforce sector alignment constraints.

### 4. Lifecycle and Reference-Counted Isolation
- Devices are registered into a centralized device table guarded by kernel synchronization locks (`spinlock_t`).
- To prevent race conditions during device removal (e.g. unplugging a drive or terminating a virtual driver), devices maintain an atomic reference counter (`refcount`).
- Higher-level callers must acquire devices via `device_acquire()` and release them via `device_release()`.
- Deregistering a device transitions its status immediately to `DEV_STATUS_OFFLINE`. Subsequent lookup or acquisition attempts fail with `ENODEV`. Physical destruction only occurs once the active reference count reaches zero.

## Consequences
- **Positive**: Strict decoupling between filesystem implementations and physical/virtual block storage hardware.
- **Positive**: Hardcoded hardware assumptions are eliminated; discovery is handled dynamically via bus scanners or platform initialization tables.
- **Positive**: Thread-safe, reference-counted design eliminates use-after-free and race conditions during device teardown.
- **Neutral**: Device registry capacity is statically bounded to `DEVICE_MAX_COUNT = 64` during early stages to maintain predictable memory usage, expandable to dynamic hash tables in later phases.
