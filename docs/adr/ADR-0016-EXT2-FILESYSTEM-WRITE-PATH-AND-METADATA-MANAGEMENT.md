# ADR-0016: ext2 Filesystem Write Path and Metadata Management

## Status
Accepted

## Context
Phase S06 extends the ext2 filesystem implementation to support creating and writing files and directories on block devices. Filesystem writes introduce critical invariants:
1. Block and inode allocation must be tracked accurately in on-disk bitmaps and group descriptors.
2. Modifying file contents must allocate blocks dynamically (including direct and indirect block pointers) and update inode sizes and timestamps.
3. Adding directory records must pack entries conforming to 4-byte alignment and directory entry record length constraints.
4. Storage space exhaustion (full disk or exhausted inodes) must fail closed with `-ENOSPC` without corrupting volume metadata.

## Decision
We implement the ext2 write path in `kernel/fs/ext2.c` and declare public interfaces in `kernel/include/zefite/fs/ext2.h`:

### 1. Allocation Mechanics (`ext2_alloc_block`, `ext2_alloc_inode`)
- **Block Allocation**:
  - Scans the block allocation bitmap (`bg_block_bitmap`) for the first clear bit.
  - Sets the bit, updates `bg_free_blocks_count` and `s_free_blocks_count`, and zeroes the newly allocated block in cache.
  - If all blocks are allocated across all groups, fails closed with `-ENOSPC`.
- **Inode Allocation**:
  - Scans the inode allocation bitmap (`bg_inode_bitmap`) starting from non-reserved inodes (`s_first_ino >= 11`).
  - Sets the bit, updates free counters, and initializes the on-disk inode table slot.

### 2. Directory Entry Insertion (`ext2_add_dir_entry`)
- Scans existing directory blocks for entry slack:
  - An entry whose `rec_len` exceeds its actual required space (`8 + name_len`, padded to 4 bytes) is split into two entries.
  - The preceding entry's `rec_len` is truncated to its minimum required size, and the new entry is appended with the remaining record length.
- If no existing block contains sufficient slack, a new data block is allocated to the directory inode, formatted with the new entry, and linked into `i_block`.

### 3. File Writing Pipeline (`ext2_write_file`)
- Checks target inode mode: regular files only.
- Iterates through requested byte range:
  - Computes logical block indices.
  - Allocates blocks on-demand via `ext2_bmap_alloc()` for sparse or unallocated regions.
  - Splices payload into the block cache.
- Updates `i_size`, `i_mtime`, and `i_blocks`.
- Writes updated inode back to the inode table.

### 4. File and Directory Creation (`ext2_create`, `ext2_mkdir`)
- `ext2_create`: Allocates an unreserved inode, initializes it as a regular file (`EXT2_S_IFREG`), and links it into the parent directory.
- `ext2_mkdir`: Allocates an inode, initializes it as a directory (`EXT2_S_IFDIR`), allocates an initial data block populated with `.` and `..` entries, links it into the parent directory, and increments the parent's `i_links_count`.

## Consequences
- **Positive**: Complete read/write capability on ext2 filesystems.
- **Positive**: Direct compatibility with user-space binaries and configuration files created on virtual disks.
- **Positive**: Integration with `bcache` ensures all metadata writes are batched and flushed safely.
- **Positive**: Strict `-ENOSPC` rollback prevents partial metadata corruption on full volumes.
