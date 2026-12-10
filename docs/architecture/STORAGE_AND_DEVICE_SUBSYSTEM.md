# Zefite OS Storage and Device Subsystem Architecture

- Subsystem: Storage, Devices, and Filesystems (Stage D: Phases S01–S14)
- Status: FROZEN
- Architecture: x86-64 freestanding kernel and user-space filesystem services

## 1. Subsystem Architecture Overview

The Zefite storage and device architecture follows a layered, decoupled design separating low-level hardware controllers, partition slicing, block caching, filesystem logic, and uniform file access.

```
+-----------------------------------------------------------------------+
|                         User Applications & POSIX ABI                 |
|                   (sys_open, sys_read, sys_write, sys_close)           |
+-----------------------------------------------------------------------+
                                   |
+-----------------------------------------------------------------------+
|                       Virtual Filesystem (VFS)                        |
|       - Path Resolution ("/boot/kernel.bin", "/etc/hostname")          |
|       - Mount Table (Root "/", "/mnt/data", VFS_MNT_RDONLY)           |
|       - Vnode Management & File Descriptors                           |
+-----------------------------------------------------------------------+
                                   |
+-----------------------------------------------------------------------+
|                      Filesystem Drivers (Ext2)                        |
|       - Inode Allocation & Lookup (Inode 2 root)                      |
|       - Direct, Indirect, and Doubly-Indirect Blocks                  |
|       - Directory Entries & Truncation Semantics                      |
+-----------------------------------------------------------------------+
                                   |
+-----------------------------------------------------------------------+
|                     Unified Block Buffer Cache                        |
|       - Bounded LRU Cache (64 x 1024-byte buffers)                    |
|       - Dirty Writeback & Write Barriers (bcache_sync)                |
|       - Device Invalidation upon unmount                              |
+-----------------------------------------------------------------------+
                                   |
+-----------------------------------------------------------------------+
|                     Partition Translation Layer                       |
|       - part_device_t (LBA translation: parent_lba = start + lba)     |
|       - MBR Sector 0 Partition Table Auto-Probing                     |
|       - Bounds & Alignment Verification                               |
+-----------------------------------------------------------------------+
                                   |
+-----------------------------------------------------------------------+
|                 Device Manager & Topology Engine (devmgr)             |
|       - Unified device_t abstraction & Reference Counting             |
|       - Device Classes (BLOCK, CHAR, INPUT, NET)                      |
|       - Hierarchical Parent-Child Tree (hda -> hda1)                  |
+-----------------------------------------------------------------------+
            |                                           |
+-----------------------+                   +-----------------------+
|   Block Drivers       |                   |   Input Drivers       |
| - ATA/IDE Controller  |                   | - vinput_device_t     |
| - Virtual Block (vblk)|                   | - Keyboard (kbd0)     |
| - Mock Buffer Storage |                   | - Mouse (mouse0)      |
+-----------------------+                   +-----------------------+
```

---

## 2. Device Abstraction and Topology Engine

### 2.1 Unified Device Structure (`device_t`)
Every device registered within Zefite exposes a standardized interface:
```c
typedef struct device {
    uint32_t dev_id;
    char name[DEVICE_NAME_MAX];       /* 32 bytes max */
    uint32_t dev_class;              /* BLOCK, CHAR, INPUT, NET */
    uint32_t flags;                  /* DEV_FLAG_READONLY, DEV_FLAG_REMOVABLE */
    uint32_t ref_count;              /* Atomic usage counter */
    uint32_t parent_id;              /* Topology parent device ID */
    const device_ops_t* ops;         /* open, close, read, write, ioctl */
    void* private_data;              /* Driver-specific context */
} device_t;
```

### 2.2 Device Manager Invariants
1. **Name Uniqueness**: Every device registered into `devmgr` has a unique name (e.g., `hda`, `hda1`, `kbd0`, `mouse0`).
2. **Lifecycle Safety**: Devices cannot be unregistered while `ref_count > 0`. Acquiring a device via `devmgr_acquire()` or `device_acquire_by_name()` increments `ref_count`.
3. **Hierarchical Topology**: Child devices (e.g., partitions) record their parent device ID via `devmgr_attach_child(parent, child)`. Traversing the tree allows discovering all partition slices attached to a physical controller.

---

## 3. Partition Subsystem and MBR Engine

### 3.1 Partition Block Device (`part_device_t`)
Each partition is a block device with a starting LBA and sector count on its parent. Creation requires a nonempty slice wholly inside the parent and a nonzero sector size. If the parent's byte capacity exceeds `UINT64_MAX`, creation returns `-EOVERFLOW` before registering the child. [Partition interface](../../kernel/include/zefite/drivers/part.h)

### 3.2 Address Translation & Boundary Enforcement
The driver translates a valid byte offset using `start_lba * sector_size + offset`. It checks the requested byte count against the remaining partition length before forwarding I/O.

- Byte reads crossing the end return the available prefix. Reads starting at or beyond the end return zero bytes.
- On a writable partition, byte writes crossing the end or starting at or beyond it return `-ENOSPC` with zero bytes written. A read-only partition or parent rejects writes with `-EROFS`.
- Block I/O requires a whole in-range sector request. An out-of-range sector request returns `-EINVAL`.

### 3.3 MBR Auto-Probing (`mbr_probe_partitions`)
At boot, the storage subsystem queries sector 0 of each discovered block device:
1. Validates the 2-byte boot signature `0xAA55` at byte offset 510.
2. Inspects all 4 standard 16-byte partition entries in the partition table (offsets 446 to 509).
3. Rejects entries with invalid partition types (`0x00`) or zero sector counts.
4. Allocates a `part_device_t`, registers the child device (e.g., `hda1`) into `devmgr`, and attaches it to the parent device.

---

## 4. Unified Block Buffer Cache (`bcache`)

The block cache minimizes physical controller I/O while maintaining crash consistency.

### 4.1 Cache Topology
- Capacity: 64 cache buffers (1024-byte cache block size).
- Replacement: Least-Recently-Used (LRU) eviction. When all cache slots are occupied, the oldest non-dirty unpinned buffer is evicted. If the oldest buffer is dirty, it is flushed to storage prior to eviction.
- Concurrency: Thread-safe locking per buffer slot and globally for the buffer pool.

### 4.2 Write Barriers and Flush Semantics
- `bcache_get(dev, block_num)`: Returns buffer reference, fetching from disk on cache miss.
- `bcache_put(buf, is_dirty)`: Marks buffer as modified.
- `bcache_sync()`: Write barrier. Flushes all dirty cache buffers across all active devices to backing storage in sequential LBA order, clearing dirty flags.
- `bcache_invalidate(dev)`: Flushes and purges all cache entries for a specific device during unmount.

---

## 5. Ext2 Filesystem Driver

The Zefite ext2 driver is an independent, freestanding clean-room implementation of the Ext2 filesystem standard.

### 5.1 On-Disk Data Structures
- **Superblock**: Located at byte offset 1024 (LBA 2). Contains magic number `0xEF53`, total inodes, total blocks, block size (`1024 << s_log_block_size`), blocks per group, inodes per group, mount count, and volume label.
- **Block Group Descriptors**: Table of 32-byte descriptors immediately following the superblock describing block bitmap, inode bitmap, inode table start, and free block counts.
- **Inode Structure**: 128-byte inode record containing mode (`i_mode`), user/group IDs, 32-bit size (`i_size`), access/change/modification timestamps, link count (`i_links_count`), and 15 block pointers (`i_block[0..14]`).

### 5.2 Block Allocation Geometry
- **Direct Blocks (`i_block[0..11]`)**: 12 direct block pointers addressing up to 12 KiB (1024-byte blocks).
- **Singly-Indirect Block (`i_block[12]`)**: Points to an indirect block containing 256 block pointers, addressing an additional 256 KiB.
- **Doubly-Indirect Block (`i_block[13]`)**: Points to a block of 256 first-level indirect pointers, each addressing 256 block pointers. Addresses up to 64 MiB (1024-byte blocks), enabling storage of large kernel binaries and system distributions.

---

## 6. Virtual Filesystem (VFS)

The VFS provides a uniform POSIX-compatible abstraction layer over concrete filesystems.

### 6.1 Unified Vnode Model
Each open file, directory, or special file is represented by a `vnode_t`:
- Inode number and filesystem driver pointer.
- File type: `VFS_TYPE_REG`, `VFS_TYPE_DIR`, `VFS_TYPE_DEV`.
- Reference count: Prevents resource release while active handles exist.

### 6.2 Mount Management & Read-Only Enforcement
- Up to 8 concurrent filesystem mount points (`vfs_mount_t`).
- Root filesystem is mounted at `/`.
- Flag `VFS_MNT_RDONLY` (0x01) enforces strict read-only semantics. Any attempt to invoke `vfs_write`, `vfs_create`, `vfs_mkdir`, `vfs_truncate`, or `vfs_unlink` on a read-only mount immediately returns `-EROFS`.

---

## 7. Virtual Input Subsystem

The input subsystem handles keyboard and mouse events via lock-free or spinlock-protected circular ring buffers:
- Keyboard device (`kbd0`): Stores raw scancodes and key event packets (`vinput_event_t`).
- Mouse device (`mouse0`): Stores relative motion packets ($\Delta x$, $\Delta y$, button states).
- Bounded Queues: Input queues enforce fixed capacity (128 events). Overflows are handled gracefully by dropping the oldest unprocessed events to prevent kernel heap exhaustion.

---

## 8. Failure Injection and Corruption Resistance

Stage D incorporates a dedicated fault injection framework (`fault_inject_t`) to certify storage stability under adverse conditions:
1. **Simulated Read/Write Errors**: Intercepts sector I/O and injects `-EIO` or timeout errors. Verifies that filesystem drivers fail gracefully without kernel panics or data corruption.
2. **Corrupted Superblock / Inode Headers**: Tests rejection of non-ext2 magic numbers, out-of-bounds inode counts, and invalid block pointers.
3. **Dirty Unmount Recovery**: Verifies that unwritten cache buffers can be synced or discarded cleanly upon crash reboot.

---

## 9. Deterministic Image Builder

The freestanding image builder (`mkzefite_image.exe` / `image_builder.c`) provides 100% reproducible OS disk image creation:
- **Disk Geometry**: 32 MiB (33,554,432 bytes) raw disk.
- **MBR Sector 0**: Standard MBR signature `0xAA55`, Partition 1 configured at LBA 2048 with 63,488 sectors.
- **Deterministic Ext2 Formatting**: When `--deterministic` is passed, filesystem creation timestamps are pinned to epoch 0 and UUIDs are generated deterministically.
- **Cryptographic Telemetry**: Generates `image_manifest.json` recording disk geometry, populated paths, and FIPS 180-4 compliant SHA-256 checksums of the disk image and embedded kernel.
