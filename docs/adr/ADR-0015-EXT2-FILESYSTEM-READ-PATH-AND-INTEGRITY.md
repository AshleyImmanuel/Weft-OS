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
- `s_log_block_size` is verified to be within supported bounds (`0 <= s_log_block_size <= 6`, corresponding to 1024 to 65536 byte blocks).
- `s_blocks_per_group` and `s_inodes_per_group` must be strictly non-zero.
- The block group descriptor table is parsed and cached.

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
- **Positive**: Complete read capability for files and directories on standard ext2 images.
- **Positive**: Strict bounded validation prevents kernel crashes, hangs, or memory leaks on corrupt media.
- **Positive**: Fully integrated with Phase S03 `bcache` for performance.
- **Neutral**: Read-only semantics; file/directory creation and modification are handled in Phase S06.
