# ADR-0014: Filesystem Format Decision and Specification

## Status
Accepted

## Context
Phase S04 of the Zefite OS execution plan requires selecting and formally specifying an initial filesystem architecture for the operating system before proceeding to the read path (Phase S05) and write path (Phase S06).

The filesystem format must satisfy the following criteria:
1. **POSIX Compatibility**: Native support for inodes, regular files, directories, symlinks, file sizes up to gigabytes, permissions (rwx), and ownership (uid/gid).
2. **Clean-Room Implementability**: Must be implementable from open, published specifications and architectural documentation without borrowing, adapting, or mechanically translating GPL or proprietary kernel source code.
3. **Deterministic Host Tooling**: Ability to generate, inspect, and validate test disk images on developer host machines (Windows/Linux/macOS) using standard open tooling.
4. **Bounded Memory Footprint**: Must operate cleanly within the bounded block cache (`bcache`) framework developed in Phase S03 without unbounded heap allocations.
5. **Structural Robustness**: Well-defined layout, magic signatures, superblock counters, block allocation bitmaps, and corruption recovery paths.

## Decision Matrix and Evaluation

| Criterion | Custom ZefiteFS | FAT32 | ext2 (Selected) | ext4 |
| :--- | :--- | :--- | :--- | :--- |
| **POSIX Metadata** | Custom / Partial | Minimal (No UID/GID/Modes) | Complete (Inodes, Modes, UID/GID) | Complete (Inodes, Extents, ACLs) |
| **Implementation Complexity** | Very Low (~1,000 LOC) | Low (~1,500 LOC) | Moderate (~2,500 LOC) | Very High (>15,000 LOC) |
| **Host Tooling** | None (requires custom tools) | Ubiquitous (`mkfs.vfat`) | Ubiquitous (`mke2fs`, `genext2fs`) | Ubiquitous (`mkfs.ext4`) |
| **Clean-Room Feasibility** | 100% | 100% | 100% (Fully specified in standard literature) | Challenging (complex extent trees, jbd2) |
| **Crash Recovery & Invariants** | Untested in wild | Weak (FAT chain corruption) | Robust (Superblock, Bitmaps, Inode tables) | Robust (Journaled) |
| **Cache Integration** | Clean | Medium (FAT chaining latency) | Excellent (Direct block mapping) | Medium |

### Evaluation Summary:
- **FAT32** was rejected for the primary system root because it lacks Unix inode semantics, file mode bits, permissions, and POSIX ownership, requiring complex workarounds. (FAT32 will only be used for the EFI System Partition).
- **Custom ZefiteFS** was rejected because proprietary formats isolate the OS from host development tools, preventing developers from populating root filesystems with standard host utilities.
- **ext4** was deferred due to the excessive complexity of extent b-trees, delayed allocation, and journal recovery, which violates the microkernel rule of making the smallest correct step.
- **ext2** is selected as the primary initial filesystem format for Zefite OS. It provides complete POSIX inode semantics, direct and indirect block indexing, directory entry tables, and well-documented on-disk layouts, while remaining clean-room implementable in freestanding C.

## ext2 Architectural Layout and Invariants

An ext2 volume is divided into Block Groups:
```
+-------------+---------------+---------------+---------------+
| Boot Record | Block Group 0 | Block Group 1 | Block Group N |
| (1024 bytes)|               |               |               |
+-------------+---------------+---------------+---------------+
```
Each Block Group consists of:
1. **Superblock**: Offset 1024 bytes from disk start, length 1024 bytes. Magic number `0xEF53`. Contains volume metrics: `s_inodes_count`, `s_blocks_count`, `s_log_block_size`, `s_blocks_per_group`, `s_inodes_per_group`.
2. **Block Group Descriptor Table (GDT)**: Follows superblock. Array of `ext2_group_desc_t` recording block bitmap block, inode bitmap block, inode table starting block, and free counts.
3. **Block Allocation Bitmap**: 1 block representing allocated/free data blocks in the group.
4. **Inode Allocation Bitmap**: 1 block representing allocated/free inodes in the group.
5. **Inode Table**: Contiguous blocks containing `ext2_inode_t` structures (128 bytes each).
   - Inode 2: Always the root directory (`/`).
   - Inode fields: `i_mode`, `i_uid`, `i_size`, `i_atime`, `i_ctime`, `i_mtime`, `i_links_count`, `i_blocks`, `i_block[15]`.
   - `i_block[0..11]`: Direct block pointers.
   - `i_block[12]`: Singly indirect block pointer.
   - `i_block[13]`: Doubly indirect block pointer.
   - `i_block[14]`: Triply indirect block pointer.
6. **Data Blocks**: Actual file content and directory entry streams.
7. **Directory Entries**:
   - `inode` (uint32_t)
   - `rec_len` (uint16_t, displacement to next entry)
   - `name_len` (uint8_t)
   - `file_type` (uint8_t: 1=Regular, 2=Directory, 7=Symlink)
   - `name[EXT2_NAME_LEN]` (ASCII name, not null-terminated on disk)

## Consequences
- **Positive**: Complete POSIX directory and file structure compatibility from day one.
- **Positive**: Standard developer tooling (`genext2fs`, `mke2fs`) can create production disk images populated with user applications, configuration files, and services.
- **Positive**: Clean separation of read path (Phase S05) and write path (Phase S06).
- **Positive**: Clean integration with Phase S03 bounded block cache.
