# Zefite OS Disk Image Recipe and Build Specification

## 1. Overview
This document specifies the authoritative, deterministic build recipe for generating bootable virtual machine raw disk images (`zefite_disk.img`) for Zefite OS. The disk image builder is clean-room, freestanding, self-contained, and host-tool independent, requiring no root privileges, loopback kernel devices, or external formatting utilities (`mkfs.ext2`, `fdisk`, `parted`).

## 2. Disk Geometry and Partition Layout

### 2.1 Storage Geometry
- **Format**: Flat raw uncompressed disk image (`.img`).
- **Standard Image Capacity**: 32 MiB (33,554,432 bytes).
- **Sector Size**: 512 bytes (`MBR_SECTOR_SIZE`).
- **Total Sectors**: 65,536 sectors.
- **Partition Alignment**: 1 MiB boundary (`LBA 2048`), following modern SSD and virtualization alignment standards.

### 2.2 Master Boot Record (MBR) Layout
- **Sector 0 (LBA 0)**:
  - Offset `0x000` to `0x1BD` (446 bytes): Bootstrap code / empty placeholder.
  - Offset `0x1BE` to `0x1CD` (16 bytes): Primary Partition 1 entry.
  - Offset `0x1CE` to `0x1FD` (48 bytes): Unused partition entries 2, 3, 4 (zeroed).
  - Offset `0x1FE` to `0x1FF` (2 bytes): Boot signature `0x55 0xAA` (Little Endian: `0xAA55`).

### 2.3 Partition 1 Table Parameters
- **Status / Boot Indicator**: `0x80` (Active / Bootable).
- **Partition Type**: `0x83` (Linux / Ext2 native partition).
- **Starting LBA**: `2048` (Offset 1,048,576 bytes / 1 MiB).
- **Partition Sector Count**: `63,488` sectors (32,505,856 bytes / 31 MiB).
- **Ending LBA**: `65,535` (Last sector of disk).

```
+-----------------------------------------------------------------------------------+
| LBA 0         | LBA 1 .. 2047       | LBA 2048 .. 65535                           |
| MBR (512 B)   | Alignment Gap (1MB) | Partition 1: Ext2 Filesystem (31 MiB)       |
| Signature AA55| Reserved Padding    | Primary Boot & Root Volume ('zefite_root')  |
+-----------------------------------------------------------------------------------+
```

## 3. Ext2 Filesystem Parameters
- **Block Size**: 1024 bytes (`s_log_block_size = 0`).
- **Superblock Location**: Physical offset 1024 bytes within Partition 1 (LBA 2050).
- **Volume Label**: `zefite_root`.
- **First Data Block**: Block 1 (standard for 1024-byte block ext2).
- **Blocks Per Group**: 8,192 blocks.
- **Inodes Per Group**: 512 inodes (128 bytes per inode).
- **Number of Block Groups**: 4 block groups.
- **Reserved Blocks**: 5% reserved for system stability (`s_r_blocks_count = total_blocks / 20`).
- **Filesystem State**: `0x0001` (`EXT2_VALID_FS` / clean unmounted state).
- **Mount Count**: `0` (`s_mnt_count = 0`, normalized upon image finalization).

## 4. Directory Hierarchy and File Manifest

### 4.1 System Directories
The image builder initializes standard system directories with permissions `0755`:
- `/boot`: Core kernel binary and boot configuration.
- `/etc`: System configuration files and host identification.
- `/bin`: Userland system binaries and tools.
- `/dev`: Device node namespace.
- `/var`: Transient runtime and logging storage.
- `/home`: User home profiles and application state.

### 4.2 Seed System Files
- `/etc/hostname`: `zefite-os\n` (`0644`).
- `/etc/version`: `0.1.0\n` (`0644`).
- `/etc/os-release`: System identification key-value pairs (`0644`).
- `/boot/config.txt`: Kernel command line parameters (`console=ttyS0 root=/dev/vda1 quiet\n`).
- `/boot/kernel.bin`: Freestanding compiled kernel binary payload.

## 5. Deterministic Reproducibility Specification
To guarantee bit-for-bit identical disk image construction across clean checkouts and disparate build hosts:
1. **Pinned Timestamp**: All timestamps (`s_mtime`, `s_wtime`, inode `i_atime`, `i_mtime`, `i_ctime`) default to `1700000000` (Unix epoch: 2023-11-14 22:13:20 UTC) under deterministic mode.
2. **Mount Normalization**: Mount count `s_mnt_count` is forcibly normalized to `0`.
3. **Clean Unmount Invariant**: Filesystem status is transitioned to `EXT2_VALID_FS`.
4. **Buffer Determinism**: Unallocated block and inode sectors are zero-initialized prior to format.
5. **Rebuild Variance Isolation**: Non-deterministic image variations stem strictly from wall-clock timestamps (`time(NULL)`). When timestamps are equal, outputs are mathematically invariant.

## 6. Cryptographic Verification (SHA-256)
Every generated image produces a telemetry manifest (`image_manifest.json`) recording:
- Disk image SHA-256 checksum.
- Embedded kernel payload SHA-256 checksum.
- Exact byte counts and sector geometry.
- Timestamp and deterministic configuration state.
