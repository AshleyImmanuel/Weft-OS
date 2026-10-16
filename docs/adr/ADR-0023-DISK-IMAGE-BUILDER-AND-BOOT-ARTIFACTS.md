# ADR-0023: Disk Image Builder, MBR Partition Table, and Deterministic Boot Artifacts

## Status
Accepted

## Context
Deploying and booting Zefite OS in QEMU virtualized environments or bare metal targets requires an automated, robust, and reproducible disk packaging pipeline. Prior to Phase S13, tests validated block drivers and ext2 filesystem behavior on transient in-memory structures, but no end-to-end mechanism existed to construct a complete, partitioned raw disk image containing the kernel binary, configuration directives, and standard system directory hierarchy.

Historically, OS development projects rely on host-level Linux utilities (such as `losetup`, `fdisk`, `mkfs.ext2`, or `mke2fs -d`) to create and populate raw disk images. However, this approach introduces severe friction and security vulnerabilities:
1. It necessitates root/administrator privileges (`sudo`) on the host system to mount loopback devices.
2. It breaks cross-platform builds, preventing Windows and macOS developers from creating bootable images without dedicated Linux virtualization.
3. Differences across GNU coreutils, e2fsprogs versions, and filesystem defaults introduce rebuild variance and break bit-for-bit reproducibility.
4. Host toolchains may inject unexpected ext2/ext3/ext4 feature flags (such as 64-bit inodes, dir_index, extents, or metadata checksums) that are unsupported by the microkernel's lightweight clean-room ext2 driver.

Furthermore, writing kernel binaries into ext2 images requires supporting files larger than the 12 direct block pointers (12 KiB for 1024-byte blocks) and 1 singly-indirect block (256 KiB for 1024-byte blocks). Inodes must support doubly-indirect block allocation to seamlessly host multi-megabyte kernel executables.

## Decision
We implemented a self-contained, clean-room, host-independent Image Builder library (`kernel/lib/image_builder.c`) and CLI tool (`tools/mkimage/main.c`, compiled as `mkzefite_image.exe`).

### 1. Master Boot Record (MBR) Engine (`kernel/lib/mbr.c`, `kernel/include/zefite/mbr.h`)
- Implemented standard 512-byte MBR sector structure with 446-byte bootstrap area, four 16-byte partition entries, and `0xAA55` Little-Endian boot signature.
- Primary Partition 1 is configured starting at LBA 2048 (1 MiB alignment boundary) with partition type `0x83` (Linux/Ext2) and boot indicator `0x80` (Active).
- Partitions 2, 3, and 4 are zeroed.
- Provided verification APIs (`mbr_validate`, `mbr_get_partition`) that enforce structural invariants, boundary checks, and signature validity.

### 2. Doubly-Indirect Ext2 Allocation (`kernel/fs/ext2.c`)
- Extended `ext2_write_file()` with full doubly-indirect block allocation (`i_block[13]`).
- For 1024-byte block sizes, `ext2_alloc_file_block()` routes:
  - Blocks 0..11: Direct block pointers.
  - Blocks 12..267: Singly-indirect block table (256 pointers).
  - Blocks 268..65803: Doubly-indirect pointer table (256 first-level tables * 256 second-level data blocks = 65,536 data blocks / 64 MiB).
- Intermediate pointer blocks are zero-initialized upon allocation to preserve on-disk block graph integrity.

### 3. In-Memory Filesystem Population and Loopback Virtual Block Device
- The image builder allocates a contiguous memory buffer representing the full disk image (e.g. 32 MiB).
- Formats Partition 1 starting at LBA 2048 with ext2 superblocks, group descriptor tables, block/inode bitmaps, and root directory inode (inode 2).
- Wraps the partition memory slice into a `vblk_device_t` virtual block device and attaches it to the Phase S03 Block Cache subsystem.
- Mounts the partition via `ext2_mount()` and programmatically executes standard POSIX-like directory and file operations:
  - Creates directories: `/boot`, `/etc`, `/bin`, `/dev`, `/var`, `/home`.
  - Creates files: `/etc/hostname`, `/etc/version`, `/etc/os-release`, `/boot/config.txt`.
  - Embeds the compiled freestanding kernel binary into `/boot/kernel.bin`.
- Syncs and unmounts the filesystem, flushing all dirty cache buffers into the underlying disk image slice.

### 4. Deterministic Reproducibility and Timestamp Normalization
- All timestamps (`s_mtime`, `s_wtime`, inode `i_atime`, `i_mtime`, `i_ctime`) are pinned to a fixed timestamp (`1700000000` / Unix epoch 2023-11-14 22:13:20 UTC) under deterministic mode.
- Post-unmount normalization resets `s_mnt_count = 0` and reaffirms valid filesystem status (`s_state = EXT2_VALID_FS`).
- Ensures that two builds generated from identical inputs yield 100% bit-for-bit identical disk images and identical SHA-256 hashes.
- Rebuild variance is isolated strictly to wall-clock timestamps in non-deterministic mode.

### 5. Embedded FIPS 180-4 SHA-256 Cryptographic Engine (`kernel/lib/sha256.c`, `kernel/include/zefite/sha256.h`)
- Implemented clean-room, freestanding SHA-256 algorithm with standard message scheduling, round constants, and Big-Endian padding.
- Emits cryptographic digests for the embedded kernel binary and the completed raw disk image.
- Records all geometry, partition metrics, and cryptographic hashes into an automated JSON manifest (`build/image_manifest.json`).

### 6. Automated Orchestration Script (`scripts/build_image.ps1`)
- Orchestrates compilation of build targets (`zefite_kernel.bin`, `mkzefite_image.exe`).
- Executes the image builder with pinned arguments.
- Verifies output file size strictly equals 33,554,432 bytes (32 MiB).

## Consequences

### Positive
- **Complete Host Independence**: Disk image generation runs uniformly on Windows, Linux, and macOS without requiring elevated privileges (`sudo`), loopback devices, or external formatting binaries.
- **Bit-for-Bit Determinism**: Ensures reproducible builds across continuous integration systems and independent developers.
- **Verification Integrity**: Cryptographic SHA-256 telemetry provides end-to-end verification that the kernel binary embedded on disk matches the build target.
- **Boot Readiness**: Establishes the exact disk geometry and partition slice required for Phase S14 QEMU booting and kernel self-test automation.

### Negative / Trade-offs
- In-memory disk builder allocates a RAM buffer proportional to the disk size (e.g., 32 MiB RAM for a 32 MiB disk). For standard VM disks (8 to 64 MiB), host memory consumption is negligible.
