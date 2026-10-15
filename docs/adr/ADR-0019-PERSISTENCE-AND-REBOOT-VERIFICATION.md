# ADR-0019: Filesystem Persistence, Reboot Lifecycle, and Crash Detection

## Status
Accepted

## Context
In Stage D of the Zefite OS kernel roadmap, previous micro-phases established block devices (S02), the write-back block cache (S03), ext2 read and write paths (S05, S06), and the Virtual Filesystem layer with mount lifecycle control (S07, S08). Micro-phase S09 requires proving that filesystem data, directory hierarchies, file attributes, inode allocations, and block allocations survive complete system restarts, simulated reboots, and storage reload from raw disk images.

In an operating system kernel, volatile state and persistent storage must be strictly decoupled:
1. **Volatile Memory**: Kernel heap allocations, file descriptor tables, open vnode caches, mount tables, block cache LRU lists, and driver internal tracking structures reside in system RAM. Upon a system restart, power outage, or reboot, this volatile state is completely lost.
2. **Persistent Non-Volatile Storage**: The physical or virtual block media (ATA drives, virtual block buffers, or raw disk image files) retains all written sectors.

To guarantee production reliability, the persistence framework must prove:
- **Multi-Generational Reboot Persistence**: Data written in generation $N$ is preserved bit-for-bit across a cold reboot in generation $N+1$, and incremental modifications made in generation $N+1$ persist safely into generation $N+2$.
- **Clean Unmount vs. Unclean Shutdown Detection**: If a system experiences a sudden power loss or kernel panic before unmounting, the on-disk metadata must flag that the volume was not cleanly unmounted.
- **Allocation Bitmap Consistency**: Free and allocated block and inode counters in the superblock and group descriptors must exactly match the bitmasks in on-disk bitmaps across repeated reboot cycles, with zero leaked or orphaned blocks.
- **Explicit Flush Barrier Guarantees**: A call to `vfs_sync()` or `ext2_sync()` must flush all dirty cache blocks to the underlying storage media before returning.

## Decision

### 1. Ext2 Superblock State and Mount Telemetry
In compliance with the standard ext2 specification:
- Define filesystem state constants:
  - `EXT2_VALID_FS` (`0x0001`): The filesystem was cleanly unmounted.
  - `EXT2_ERROR_FS` (`0x0002`): The filesystem is actively mounted read-write or experienced an unclean shutdown.
- When `ext2_mount()` mounts a volume in read-write mode (`!(dev->flags & DEV_FLAG_READONLY)`):
  - Increment `fs->sb.s_mnt_count`.
  - Set `fs->sb.s_state = EXT2_ERROR_FS`.
  - Commit the updated superblock to storage and flush the cache.
- When `ext2_unmount()` unmounts a read-write volume:
  - Set `fs->sb.s_state = EXT2_VALID_FS`.
  - Commit updated metadata and flush the block cache.
- On read-only devices (`dev->flags & DEV_FLAG_READONLY`), superblock write-backs and state transitions are bypassed, preserving read-only media invariants.

### 2. Cold Reboot Simulation Protocol
A simulated cold reboot in the test framework consists of:
1. Performing a clean unmount (`vfs_unmount("/")`).
2. Unregistering all devices from the device manager (`device_unregister()`).
3. Calling `device_subsystem_init()`, `bcache_init()`, and `vfs_init()` to completely wipe all volatile kernel memory tables, hash buckets, cache pools, and mount slots.
4. Ensuring `vfs_init()` resets `g_ext2_mount_pool` and `g_ext2_mount_used` so no stale mount contexts leak across reboot cycles.
5. Re-registering the storage device against the persistent sector image and mounting the filesystem anew via `vfs_mount()`.

### 3. File-Backed Disk Image Persistence
To provide non-synthetic evidence that persistence works against external storage, the test framework includes a test utilizing host filesystem I/O to create an actual disk image file (`build/zefite_persisted_disk.img`). The file is written, closed, detached, and subsequently loaded by an independent verification sequence to prove raw binary image persistence.

### 4. Allocation Bitmap Audit
Following multi-generation mutations, the persistence test inspects the raw on-disk block and inode bitmaps:
- Counts allocated bits in `bg_block_bitmap` and asserts equality with `sb.s_blocks_count - sb.s_free_blocks_count`.
- Counts allocated bits in `bg_inode_bitmap` and asserts equality with `sb.s_inodes_count - sb.s_free_inodes_count`.
- Confirms zero bitmap drift and zero orphaned resources.

## Consequences
- Guaranteed data preservation across reboots and cold starts.
- Detection of dirty/unclean shutdowns through on-disk superblock state.
- Zero state leakage across kernel re-initialization cycles.
- Absolute confidence in file content, metadata, directory hierarchies, and block allocation integrity.
