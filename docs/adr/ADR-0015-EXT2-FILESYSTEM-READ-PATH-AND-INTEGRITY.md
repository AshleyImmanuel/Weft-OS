# ADR-0015: ext2 Filesystem Read Path and Integrity Verification

## Status
Accepted

## Context
Following the formal approval of the ext2 filesystem format in Phase S04 (ADR-0014), Zefite OS requires an implementation of the filesystem read path. Operating on untrusted or corrupted storage volumes presents significant security and reliability risks:
1. Malformed or crafted superblocks could induce divide-by-zero or wild pointer arithmetic (e.g. invalid `s_log_block_size` or zero blocks/inodes per group).
2. Corrupted directory entry streams with zero or overflowing `rec_len` could trigger infinite loops or kernel buffer overflows.
3. Out-of-bounds inode requests or indirect block loops could exhaust kernel resources.

The read path must enforce fail-closed integrity checks, robust error reporting (`zefite/errno.h`), and clean-room block mapping through the bounded block cache (`bcache`).

## Decision
We implement the ext2 filesystem read path in `kernel/fs/ext2.c` and `kernel/include/zefite/fs/ext2.h`:

### 1. Filesystem Mount Verification (`ext2_mount`)
During volume mount:
- The superblock is loaded from byte offset 1024.
- Magic signature `0xEF53` is strictly verified.
- The cache supports 1, 2 and 4 KiB filesystem blocks. A block must hold a whole number of device sectors, and the declared volume must fit on the device.
- Each group bitmap must fit in one block. The inode stride must fit the 128-byte inode record and divide the block size. The block and inode counts must describe the same number of groups.
- Mount reads the entire primary descriptor table, up to 64 groups. Each group's two bitmaps and full inode table must be disjoint and inside the group. Group zero must also leave room for the primary superblock and descriptor table.
- Supported revisions are 0 and 1. Feature masks may advertise directory-entry file types. Other advertised features and separate fragment layouts return `-EOPNOTSUPP`. Earlier Weft images with both fragment fields zero remain supported.

### 2. Inode Resolution and Bounds (`ext2_read_inode`)
- Inode numbers are 1-indexed. Inode number 0 is rejected with `-EINVAL`.
- Inode numbers exceeding `s_inodes_count` are rejected with `-EINVAL`.
- Physical block index of the target inode is computed from the group descriptor table (`bg_inode_table`).
- The 128-byte inode record is extracted via the block cache.

### 3. Block Mapping (`ext2_bmap`)
- Direct blocks (`0..11`) are mapped directly from `i_block[logical_block]`.
- Singly indirect blocks (`12..12 + N - 1`) are resolved through `i_block[12]`.
- Doubly indirect blocks are resolved through `i_block[13]`.
- Sparse holes (block pointer `0`) return physical block `0`, which the reader fills with zeroes without issuing disk I/O.

### 4. Directory Traversal and Path Lookup (`ext2_lookup`, `ext2_resolve_path`)
- Traversal verifies that target inodes possess `EXT2_S_IFDIR`.
- For each directory block, directory entry parsing validates:
  - `rec_len >= 8` (header size).
  - `rec_len <= remaining_bytes_in_block`.
  - Non-zero inode numbers for active entries.
  - Fail-closed abort on malformed or looping records with `-EIO`.
- `ext2_resolve_path()` decomposes normalized paths (e.g. `/`, `/bin/init`, `/etc/config`) and iteratively steps from root Inode 2.

## Consequences
- Mount checks supported volume geometry before enabling writes. Individual inode and directory contents are checked as they are accessed.
- **Positive**: Fully integrated with Phase S03 `bcache` for performance.
- **Neutral**: Read-only semantics; file/directory creation and modification are handled in Phase S06.
