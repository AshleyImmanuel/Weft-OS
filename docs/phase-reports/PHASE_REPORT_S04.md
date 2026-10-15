# Phase Report: Phase S04 - Filesystem Format Decision and Specifications

## 1. Executive Summary
Phase S04 concludes the filesystem strategy evaluation and architecture selection for Zefite OS. Following a comparative analysis across custom microkernel filesystems, FAT32, ext2, and ext4, the second extended filesystem (**ext2**) was formally approved and specified as the primary root filesystem format. Inode layouts, superblock parameters, block group descriptor mechanics, directory entry records, and binary test fixtures were fully accepted. All 29 kernel test suites passed with 100% pass rate.

## 2. Decision Matrix and Architectural Invariants
- **Selected Format**: ext2 (Second Extended Filesystem).
- **Rationale**:
  - Full POSIX metadata fidelity: Inodes, Unix permissions (`rwxr-xr-x`), UID/GID tracking, file types (regular, directory, symlink, block/character device), and nanosecond/second timestamps.
  - Clean-room implementation feasibility: Fully documented public specifications without relying on derivative GPL kernel source code.
  - Universal developer tooling: Compatible with standard host tools (`mke2fs`, `genext2fs`, `debugfs`) for offline disk generation, population, and validation.
  - Memory friendliness: Direct and indirect block addressing integrates with the bounded block cache (`bcache`) without recursive B-tree overhead.
- **On-Disk Layout**:
  - Superblock (`ext2_superblock_t`, 1024 bytes) at offset 1024 with signature `0xEF53`.
  - Block Group Descriptor Table (`ext2_group_desc_t`, 32 bytes) at block 2.
  - Block and Inode allocation bitmaps.
  - Inode table containing 128-byte `ext2_inode_t` structures (Root Inode = 2).
  - Directory entry stream (`ext2_dir_entry_t`) with 4-byte aligned variable-length name records.

## 3. Verification and Evidence
- **Unit Test Suite**: `tests/unit/test_fs_decision.c`
  - `test_ext2_struct_invariants`: Verifies binary sizes (`sizeof(ext2_superblock_t) == 1024`, `sizeof(ext2_group_desc_t) == 32`, `sizeof(ext2_inode_t) == 128`) and critical field offsets.
  - `test_ext2_format_and_validate_fixture`: Programmatically constructs a valid 128-block ext2 filesystem in memory, verifies superblock parameters, group descriptors, root inode (inode 2), and directory records (`.` and `..`).
  - `test_ext2_corrupt_superblock_detection`: Verifies detection and fail-closed rejection of invalid magic signatures and corrupt block size exponents.
- **Regression Execution**:
  - Command: `ctest --test-dir build --output-on-failure`
  - Result: 29/29 tests passed (100% pass rate in 0.44 seconds).
- **Binary Footprint**:
  - `zefite_kernel.bin`: 1,450,304 bytes.

## 4. Architectural Documents
- ADR: `docs/adr/ADR-0014-FILESYSTEM-FORMAT-DECISION-AND-SPECIFICATION.md`
- Header: `kernel/include/zefite/fs/ext2.h`
- Tests: `tests/unit/test_fs_decision.c`
