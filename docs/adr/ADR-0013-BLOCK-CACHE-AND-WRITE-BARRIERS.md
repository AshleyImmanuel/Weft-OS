# ADR-0013: Bounded Block Cache and Write Barrier Semantics

## Status
Accepted

## Context
Persistent storage operations on physical (SATA, IDE, NVMe) and virtual media are high-latency compared to system RAM. Filesystem operations frequently read and modify identical metadata blocks (superblocks, block allocation bitmaps, inode tables, directory index nodes) across adjacent operations. Without a caching layer:
1. Every metadata lookup triggers redundant sector reads from the storage controller.
2. Every minor directory or file update issues immediate synchronous writes, inducing severe write amplification and performance degradation.
3. Lack of write barriers and cache consistency semantics risks filesystem inconsistency across unexpected power losses or system crashes.

Zefite OS requires a bounded, thread-safe Block Cache (`bcache`) with explicit write-back semantics and flush barriers.

## Decision
We implement a bounded, write-back Block Cache subsystem in `kernel/include/zefite/bcache.h` and `kernel/core/bcache.c` with the following architectural invariants:

### 1. Bounded Resource Budget
- The block cache maintains a fixed pool of cache entries (`BCACHE_CAPACITY = 64` entries, configurable up to 256).
- Each entry allocates a fixed buffer matching the device's sector or block size (typically 512 to 4096 bytes), bounding total cache memory usage to under 256 KB.
- Uncontrolled dynamic heap consumption during heavy disk I/O is eliminated.

### 2. Hash Lookup and LRU Eviction
- Entries are indexed via a fast hash table on `(device_ptr, block_lba)` to achieve O(1) cache hits.
- A doubly linked Least Recently Used (LRU) list tracks cache age.
- When all cache slots are exhausted and a new block is requested:
  - The cache scans from the tail of the LRU list for an unpinned entry (`pin_count == 0`).
  - If the candidate is clean (`is_dirty == false`), it is immediately repurposed.
  - If the candidate is dirty (`is_dirty == true`), it is synchronously written back to storage via `device_write_blocks()` before eviction.
  - Pinned entries (`pin_count > 0`) are strictly immune to eviction.

### 3. Pin / Unpin Lifecycle
Callers interact with cached blocks using an explicit reference leasing protocol:
- `bcache_get(dev, lba, &entry)`: Finds or loads the block from the block device into cache, increments `entry->pin_count`, and returns a pointer to the cached memory.
- `bcache_put(entry, mark_dirty)`: Decrements `entry->pin_count`. If `mark_dirty` is true, sets `entry->is_dirty = true` and relocates the block to the MRU (head) of the LRU chain.

### 4. Flush Semantics and Barriers
- `bcache_flush_device(dev)`: Scans all entries belonging to `dev`, writes all dirty blocks to media in ascending LBA order (minimizing disk seek latency), clears their dirty bits, and issues a hardware cache flush (`device_flush(dev)`).
- `bcache_flush_all()`: Flushes all dirty entries across all registered block devices.
- Fail-closed error handling: If a disk write fails during flush (e.g. media error `EIO`), the dirty bit remains set, the error code is surfaced, and the block is not evicted, ensuring data recovery can be attempted.

## Consequences
- **Positive**: High metadata access performance for filesystem operations.
- **Positive**: Strict bounded memory footprint adheres to kernel memory budgets.
- **Positive**: Pinning eliminates race conditions where an active buffer is evicted while being read or modified by another thread.
- **Positive**: Explicit flush barriers ensure crash consistency before completing transaction commits.
