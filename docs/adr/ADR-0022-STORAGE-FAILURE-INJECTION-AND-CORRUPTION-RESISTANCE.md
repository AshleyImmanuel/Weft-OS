# ADR-0022: Storage Failure Injection and Metadata Corruption Resistance

## Status
Accepted

## Context
In Stage D (Storage and Devices), Zefite OS operates across diverse storage mediums and virtual devices. In real-world environments, block storage media and filesystems inevitably experience physical read/write errors, bad sectors, transient communication faults, medium exhaustion, hardware power cutoffs, and corrupted on-disk metadata (whether from cosmic rays, filesystem driver bugs, or hostile disk images).

A resilient microkernel storage stack must guarantee that:
1. **No Silent Data Corruption**: I/O errors must be caught, prevented, and explicitly propagated to callers rather than returning uninitialized or corrupt buffers.
2. **Deterministic Fault Simulation**: Testing error-handling code paths requires programmatic, controllable fault injection into the virtual block driver (`vblk`), simulating read errors, write errors, flush failures, localized bad sectors, and transient recoverable faults.
3. **Storage Boundary Enforcement**: Out-of-bounds requests and capacity exhaustion must fail closed (`-ENOSPC` for writes past capacity or exhausted allocation bitmaps; EOF / 0-byte read for reads past capacity).
4. **Read-Only Media Protection**: Storage devices configured with `DEV_FLAG_READONLY` must unconditionally reject writes and filesystem mutations with `-EROFS` without modifying underlying storage or page cache lines.
5. **Filesystem Superblock Hardening**: Malformed superblocks (invalid magic `0xEF53`, log block size > 64 KiB, zero block/inode counts, or data block pointers exceeding total blocks) must be rejected at mount time with `-EINVAL` or `-EIO`.
6. **Directory Entry Parsing Integrity**: Corrupted directory structures (zero `rec_len` causing infinite loops, unaligned `rec_len`, record lengths extending past block boundaries, or `name_len` overflowing records) must abort cleanly with `-EIO`.
7. **Pointer Out-of-Bounds Defense**: Inode block pointers (direct, singly indirect, doubly indirect) pointing beyond filesystem capacity must fail closed with `-EIO` rather than addressing out-of-bounds sectors.

## Decision

We implement an end-to-end storage fault injection engine in `kernel/drivers/vblk.c` and comprehensive corruption resistance across `kernel/fs/ext2.c`:

### 1. Granular Fault Injection Modes in Virtual Block Driver
Defined in `kernel/include/zefite/drivers/vblk.h`:
- `VBLK_FAULT_NONE`: Normal error-free operation.
- `VBLK_FAULT_IO_ERROR`: Immediate unconditional `-EIO` on all reads, writes, and flushes.
- `VBLK_FAULT_CORRUPT`: Bit-level corruption simulation (inverts first byte of read payload).
- `VBLK_FAULT_READ_ERROR`: Rejects all read operations with `-EIO`; writes succeed.
- `VBLK_FAULT_WRITE_ERROR`: Rejects all write operations with `-EIO`; reads succeed.
- `VBLK_FAULT_FLUSH_ERROR`: Rejects hardware flush commands with `-EIO` to test dirty cache handling.
- `VBLK_FAULT_BAD_SECTOR`: Simulates defective LBA ranges (`bad_lba_start` to `bad_lba_start + bad_lba_count`). Reads and writes inside or overlapping the range fail with `-EIO`; adjacent good sectors succeed bit-for-bit.
- `VBLK_FAULT_TRANSIENT`: Simulates intermittent hardware faults by rejecting the next $N$ operations (`fail_countdown`), after which the device automatically heals and resumes normal operation.

### 2. Device IOCTL Control and Telemetry
Virtual block devices expose dedicated IOCTL control codes:
- `VBLK_IOCTL_GET_BUFFER_PTR` (`0x5601`): Retrieve in-memory backing buffer pointer for inspection.
- `VBLK_IOCTL_GET_FLUSH_COUNT` (`0x5602`): Retrieve hardware flush counter.
- `VBLK_IOCTL_SET_FAULT_MODE` (`0x5603`): Dynamically reconfigure fault injection modes.
- `VBLK_IOCTL_SET_BAD_SECTORS` (`0x5604`): Dynamically configure defective sector ranges.
- `VBLK_IOCTL_GET_FAILED_OPS` (`0x5605`): Retrieve cumulative count of rejected I/O operations (`ops_failed_count`).

### 3. Read-Only Protection Guards
- Virtual block write layer checks `dev->flags & DEV_FLAG_READONLY` and returns `-EROFS`.
- Ext2 mutating operations (`ext2_write_file`, `ext2_create`, `ext2_mkdir`, `ext2_mkdir_entry`, `ext2_add_dir_entry`, `ext2_alloc_block`, `ext2_alloc_inode`, `ext2_write_inode`) check `fs->dev->flags & DEV_FLAG_READONLY` and fail closed with `-EROFS` before any disk or cache modifications.

### 4. Filesystem Superblock Hardening
In `ext2_mount()`:
- Verifies `sb.s_magic == EXT2_SUPER_MAGIC` (`0xEF53`).
- Rejects `sb.s_blocks_count == 0` or `sb.s_inodes_count == 0` with `-EINVAL`.
- Rejects `sb.s_first_data_block >= sb.s_blocks_count` with `-EINVAL`.
- Rejects `sb.s_log_block_size > 6` (block size > 64 KiB) with `-EINVAL`.
- Propagates `-EIO` if reading raw superblock or block group descriptor table encounters hardware errors.

### 5. Directory Record Parsing Hardening
In `ext2_lookup()` and `ext2_add_dir_entry()`:
- Validates `rec_len >= 8` (prevents zero-length records that cause infinite traversal loops).
- Validates `(rec_len % 4) == 0` (4-byte alignment requirement).
- Validates `offset + rec_len <= fs->block_size` (bounds check against block boundary).
- Validates `entry->name_len <= entry->rec_len - 8` (guards against heap/buffer over-read from forged name lengths).
- Returns `-EIO` immediately upon detecting any invariant violation.

### 6. Block Mapping and Inode Pointer Validation
In `ext2_bmap()`, `ext2_read_raw_block()`, and `ext2_write_raw_block()`:
- Validates that every physical block number is strictly less than `fs->sb.s_blocks_count`.
- Direct blocks (0..11), singly indirect blocks (12), and doubly indirect blocks (13) validate both pointer table block addresses and resolved physical block addresses.
- Corrupted pointers fail closed with `-EIO` before issuing device reads.

### 7. Cache Coherence under Flush Failure
- When `bcache_flush_device()` encounters a hardware flush failure (`VBLK_FAULT_FLUSH_ERROR`), `-EIO` is propagated to the caller.
- Dirty cache lines remain tracked in the cache, enabling caller retry or controlled unmount once transient hardware errors clear.

## Consequences
- **Positive**: Complete fault simulation toolkit available for automated CI/CD and stress test harnesses without needing physical faulty drives.
- **Positive**: Guaranteed detection of corrupted directory entries, eliminating risk of kernel hangs or infinite loops during path resolution.
- **Positive**: Hardened against malicious or damaged disk images with out-of-bounds block pointers.
- **Positive**: Consistent, POSIX-compliant error codes (`-EIO`, `-ENOSPC`, `-EROFS`, `-EINVAL`) surfaced to user-space and kernel callers.
