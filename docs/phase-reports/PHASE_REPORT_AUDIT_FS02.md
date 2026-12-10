# FS02 — ext2 mount geometry

11 December 2026. Starting revision `a115147` on `codex/phase-b-boot-init`. FS02 is resolved on this branch. [Audit finding](../../audit/FINDINGS.md#fs02--confirmed-defect--critical)

## Scope

Mount now validates block, sector, bitmap and inode geometry against the device and the kernel's fixed buffers. It checks every primary group descriptor before the first mount-state write. The reader and writer traverse the full descriptor table and preserve trailing bytes in the last descriptor block. Block and inode allocation stop at the actual end of a partial final group. [Mount contract](../adr/ADR-0015-EXT2-FILESYSTEM-READ-PATH-AND-INTEGRITY.md)

The formatter sizes the primary descriptor table before placing bitmaps. It reserves the root directory block relative to the group's first block, records its fragment geometry and directory-entry format, and checks for space in the final group before clearing the caller's partition buffer. Older Weft images with zero feature and fragment fields are covered by the mount tests.

## Verification

| Check | Result |
|---|---|
| Unsupported geometry on a writable RAM disk | PASS. Rejections left the mount inactive. Write-fault and flush counters stayed zero and every backing byte matched. |
| Group and inode allocation boundaries | PASS. A 33-group fixture allocated the last valid block, exhausted the block and inode maps within the partial final group, and rejected freeing the first block beyond the volume. After unmount and cache reset, the second descriptor block retained its new count and sentinel padding byte. |
| Supported blocks and formatting | PASS. The host tests cover a 1 KiB image, a 2 KiB read-only mount, and file creation and lookup across a cold 4 KiB remount. Formatting a partition with an undersized final group returned `-ENOSPC` with every output byte intact. |
| Full-size formatter boundary | PASS. A supplementary in-memory probe formatted 32 and 33 groups with 1 KiB blocks and exactly 66 blocks in the last group. The first bitmap moved from block 3 to 4, and the last group's inode table ended at the partition boundary in both cases. |
| Production build and host suite | PASS. Clean and incremental production hashes matched. All seven focused tests and all 153 registered tests passed. Full suite time was 7.17 seconds. The clean build retained the existing unused `deterministic` parameter warning. |
| Bootable image | PASS. Two independent image builds matched byte-for-byte by SHA-256. Headless and VGA QEMU guests read `/etc/version` from the read-only live root. The disposable disk digests matched. VGA initialized at 1280×800, 32 bpp. |

FS02 covers mount geometry. Bitmap contents, inode ownership, backup metadata consistency and crash recovery require separate checks. Hardware boot and the proposed page-table activation in ADR-0135 were outside this run.

## Reproduction

Windows x86-64, GCC 16.2.0, CMake and CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. These commands use the existing local QEMU and matching OVMF firmware pair. Each listed build, test, image and boot command exited 0.

```powershell
cmake -S . -B build/fs02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/fs02-clean --clean-first --target zefite_efi zefite_kernel -j 6
# On a fresh checkout, configure the host build with cmake -S . -B build -G Ninja first.
cmake --build build -j 8
cmake --build build --target unit_tests_ext2_read unit_tests_image_builder -j 8
ctest --test-dir build -R '(ext2|vfs|image_builder|storage_fault|persistence)' --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
$main = ((git worktree list --porcelain | Select-Object -First 1) -replace '^worktree ', '')
$env:Path = (Join-Path $main 'build/qemu-runner') + ';' + $env:Path
$code = Join-Path $main 'build/qemu-firmware/edk2-x86_64-code.fd'
$vars = Join-Path $main 'build/qemu-firmware/edk2-i386-vars.fd'
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
```

Local build, test, image and QEMU logs use the prefix `build/fs02-`. The supplementary probe source and executable are `build/fs02-boundary.c` and `build/fs02-boundary.exe`. It calls `image_builder_format_ext2` with `(1 + (groups - 1) * 8192 + 66) * 1024` bytes per image. The smaller 33-group regression is part of the registered suite.

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| Production EFI | 647,168 | 647,680 | `990CCC05D434478C42C93767C3B1A2849E2FAAACDB3599DCA10D040CF052DD97` |
| Raw kernel | 13,349,736 | 13,349,736 | `BE2BD49DA803BA2AABDDC6C0EAF73C9CE806ED177916AD91B6BE0D2FBE030F03` |
| Live USB | 67,108,864 | 67,108,864 | `FFD9A7BBEAAB3566DE927888BC813BA64C9090148F06D69F71B49E2DBC1A2EA4` |

Before adding this report, tracked files measured 6,185,476 bytes by summing file lengths from `git ls-files`. Recursive file lengths under `build/` totaled 415,839,321 bytes, including 16,832,617 in the clean build and 120,784 in CMake cache files across builds. Separate PDB, DWO and DEBUG files totaled zero bytes. The live USB image and `build/b01-failure/oom.img` were the largest at 67,108,864 bytes each, both logical and host-allocated. The QEMU harness creates a 4 MiB internal disk per guest and removes it after hashing. Its host allocation was unmeasured. Installed footprint and optional capability packs were unmeasured.
