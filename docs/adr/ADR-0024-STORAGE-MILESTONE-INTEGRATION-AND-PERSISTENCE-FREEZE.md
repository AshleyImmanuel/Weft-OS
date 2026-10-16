# ADR-0024: Storage Milestone Integration and Persistence Freeze

- Status: ACCEPTED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: S14

## Context and Problem Statement

Stage D (Phases S01 through S14) establishes the storage, device driver, and filesystem foundation for Zefite OS:
1. Unified device abstraction (`device_t`, `device_ops_t`) and capability-gated device access.
2. Device topology manager (`devmgr`) maintaining parent-child hierarchical links and lifecycle queries.
3. ATA/IDE controller subsystem with PIO data transfers and mock backing buffers for host-side verification.
4. Partition block device driver (`part_device_t`) performing dynamic LBA translation and MBR auto-discovery.
5. Unified block buffer cache (`bcache`) with LRU page replacement, write barriers, and dirty page flush.
6. Freestanding Ext2 filesystem driver supporting direct, singly-indirect, and doubly-indirect block allocation.
7. Virtual Filesystem (VFS) with unified vnode abstraction, path resolution, mount table management, and read-only enforcement.
8. Virtual input subsystem (`vinput_device_t`) with ring-buffered keyboard and mouse event queues.
9. Storage failure injection harness (`fault_inject_t`) verifying sector read/write failure recovery.
10. Freestanding 32 MiB disk image builder (`image_builder`) generating deterministic MBR partition layouts and ext2 directory hierarchies.

To complete Stage D and provide a verified, immutable foundation for Stage E (Networking and Sockets), all prototype-level shortcuts must be remediated, all 39 cumulative unit/integration/stress test suites must pass without regressions, and the storage and device subsystem contracts must be frozen.

## Decision Drivers

- **Production Grade Quality**: Prototype-level shortcuts (dummy discards, unhandled return codes, missing partition block devices) must be eliminated and replaced with production-grade abstractions.
- **Unified Topology**: Every storage device, controller, partition, and input device must register into `devmgr` with clean parent-child relationship tracking and refcounting.
- **Data Integrity and Crash Consistency**: Block cache flush semantics, write barriers, and read-only mount enforcement guarantee zero corruptions during simulated power loss or dirty unmounts.
- **Deterministic Build & Boot Artifacts**: The freestanding image builder must produce bit-for-bit identical raw disk images for identical inputs with cryptographic SHA-256 verification.
- **Zero Regressions**: 100% pass rate across all 39 test suites covering the entire kernel baseline, process model, and storage subsystem.

## Remediated Prototype Implementations

In response to code quality audits:
1. **Partition Block Device Abstraction (`kernel/drivers/part.c`, `kernel/include/zefite/drivers/part.h`)**:
   - Replaced raw sector offsets with a dedicated `part_device_t` wrapping parent block devices.
   - Enforces LBA translation: `parent_lba = part->start_lba + lba` with strict boundary validation (`lba + count <= part->sector_count`).
   - Implemented `mbr_probe_partitions()` to scan sector 0, validate MBR partition entries, create child partition devices, and register them into `devmgr` attached to the parent drive (`hda` -> `hda1`).
2. **Image Builder Hardening (`kernel/lib/image_builder.c`)**:
   - Added `image_populate_file()` with fail-closed return code checks and exact byte size verification (`written == size`).
   - Checked return codes on all directory creations (`/boot`, `/etc`, `/bin`, `/dev`, `/var`, `/home`) and seed files.
   - Corrected ext2 manifest block group count calculation: `(total_blocks - first_data_block + blocks_per_group - 1) / blocks_per_group`.
   - Made manifest file listings dynamic, only listing `/boot/kernel.bin` when a kernel payload is supplied.
   - Added null-termination guarantees on volume label formatting.
3. **ATA Storage Driver Realism (`kernel/drivers/ata.c`, `kernel/include/zefite/drivers/ata.h`)**:
   - Replaced dummy discard/zero stubs with `ata_set_mock_buffer()` allowing host-side test harnesses to attach persistent backing memory buffers.
4. **Kernel Boot Storage Integration (`kernel/kernel_main.c`)**:
   - Initialized `device_subsystem_init()`, `bcache_init()`, `ata_subsystem_init()`, `mbr_probe_partitions()`, VFS root mount (`hda1` / `hda`), and virtual input devices (`kbd0`, `mouse0`) directly in the kernel boot path.

## Frozen Architectural Contracts

### 1. Device Manager & Lifecycle Contracts
- Device handle: `device_t` containing unique ID (`dev_id`), 32-character null-terminated name, class (`DEV_CLASS_BLOCK`, `DEV_CLASS_CHAR`, `DEV_CLASS_INPUT`, `DEV_CLASS_NET`), flags, atomic refcount, parent ID (`parent_id`), and operation table (`device_ops_t`).
- Operations table: `open`, `close`, `read`, `write`, `ioctl`.
- Registration: Devices registered via `devmgr_register()` must have unique names and are queryable by name or ID.
- Lifecycle: `devmgr_acquire()` increments refcount; `devmgr_release()` decrements refcount. Device unregistration succeeds only when refcount is 0.

### 2. Block Device Driver & Partition Contract
- Standard block size: 512 bytes per sector.
- Block I/O operations receive LBA address and sector count.
- Partition devices (`part_device_t`) wrap a parent `device_t`. All read/write calls translate sector addresses:
  `parent_lba = part->start_lba + child_lba`
- Out-of-bounds requests return `-EINVAL`. Unopened devices return `-EPERM`.

### 3. Block Cache (`bcache`) Contract
- Cache capacity: Bounded to 64 blocks (1024-byte cache blocks) with LRU replacement policy.
- Lookup: `bcache_get(dev, block_num)` returns cached block; if missing, reads from device.
- Dirty writeback: `bcache_put(buf, is_dirty)` marks buffer dirty.
- Write barrier: `bcache_sync()` flushes all dirty buffers to backing storage in LBA order and clears dirty flags.
- Invalidation: `bcache_invalidate(dev)` purges cached buffers for a given device upon unmount.

### 4. Ext2 Filesystem Contract
- Supported block sizes: 1024 bytes and 4096 bytes.
- Direct blocks: `i_block[0..11]` (12 direct blocks).
- Indirect blocks: `i_block[12]` (singly-indirect pointer block).
- Doubly-indirect blocks: `i_block[13]` (doubly-indirect pointer block, supporting files up to 64 MiB at 1024-byte blocks).
- Inode allocation: Dynamic allocation via block group inode bitmaps.
- Root directory: Inode 2 (`EXT2_ROOT_INO`).
- Directory entries: Linked list format with inode, record length, name length, file type, and name.

### 5. Virtual Filesystem (VFS) Contract
- Unified mount table: Up to 8 concurrent mounts (`vfs_mount_t`).
- Root mount: Mounted at `/`. Mount flags: `VFS_MNT_RDONLY` (0x01) enforces fail-closed `-EROFS` on write, create, truncate, or unlink operations.
- Path resolution: Lexical resolution splitting `/` path components, walking directory vnodes from `/` or relative root.
- File operations: `vfs_open`, `vfs_close`, `vfs_read`, `vfs_write`, `vfs_readdir`, `vfs_mkdir`, `vfs_stat`, `vfs_truncate`, `vfs_unlink`.

### 6. Deterministic Image & MBR Layout
- Total disk size: 32 MiB (33,554,432 bytes / 65,536 sectors).
- Alignment gap: Sectors 0..2047 (1 MiB alignment).
- Partition 1: Starts at LBA 2048, length 63,488 sectors (31 MiB), type `0x83` (Linux/Zefite native ext2), boot indicator `0x80`.
- Determinism: With `--deterministic`, filesystem creation timestamps are pinned to epoch 0, ensuring bit-for-bit reproducible output SHA-256 digests.

## Decision Outcome

Adopt **Freeze Storage Platform for Stage D (S01–S14)**.
The storage, device management, and filesystem subsystems are certified production-ready, fully integrated into the kernel baseline, and verified with zero regressions across 39 test suites. Stage E (Networking and Sockets) is authorized to begin upon project owner approval.
