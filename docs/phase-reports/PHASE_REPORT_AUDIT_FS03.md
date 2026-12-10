# FS03 — VFS mount lifetime during driver callbacks

11 December 2026. Starting revision `e7e5ddf` on `codex/phase-b-boot-init`. FS03 is resolved on the development branch. [Audit finding](../../audit/FINDINGS.md#fs03--potential-defect--high)

## Change

Previously, the VFS and ext2 each searched for a free slot and relied on the driver completing to mark the slot occupied. Unmount checked references, skipped all root references, and released the VFS lock before the driver finished. Source inspection identified both ownership gaps.

The VFS now reserves one slot under its lock before mount I/O. The built-in ext2 driver uses the corresponding context for the lifetime of that reservation. Successful mount publishes the root. Unmount checks external root references and marks the slot detaching in one critical section. Lookup under a transitioning prefix returns `-EBUSY`. Successful detach releases both owned vnode references before the slot becomes available. A sync or unmount error restores the active slot for retry. [Lifecycle contract](../adr/ADR-0018-VFS-MOUNT-LIFECYCLE-AND-READONLY-ENFORCEMENT.md)

## Verification

| Check | Result |
|---|---|
| Mount during another mount | PASS. During the first ext2 superblock read, a callback mounted a different RAM disk at a sibling path. Both mounts retained independent contexts pointing to the expected devices. |
| Reference ownership and reservations | PASS. An extra reference to the submount root blocked detach. During attach, pre-detach sync and final clean-marker I/O, lookup of the submount and a covered directory returned busy. Duplicate mount, sync, remount, unmount and parent unmount also returned busy. |
| Driver failure and retry | PASS. A failed clean-marker write returned `-EIO`. The sibling remained accessible during teardown. The failed mount teardown preserved a file on the original volume. A successful retry then exposed the underlying directory. The existing sync-fault and failed-attach tests also passed. |
| Host and production builds | PASS. The focused lifecycle suite and all 153 registered tests passed. The full run took 8.65 seconds. Clean and incremental production hashes matched. The clean build retained the existing unused-parameter warning in the image formatter. |
| Live USB | PASS. Two builds produced the same SHA-256. Headless and VGA QEMU guests read `/etc/version` from the read-only live root. Both disposable disk digests matched. VGA initialized at 1280×800, 32 bpp. |

The regression schedules the overlap through ordinary virtual-device callbacks. Multiprocessor stress, physical hardware and kernel-owned page-table activation were outside this run. [Host regression](../../tests/unit/fs/test_vfs_mount.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Each build, test, image and guest command below exited 0. The host build was already configured with Ninja. On a fresh checkout configure it with `cmake -S . -B build -G Ninja`.

```powershell
cmake -S . -B build/fs03-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/fs03-clean --clean-first --target zefite_efi zefite_kernel -j 6
cmake --build build -j 8
cmake --build build --target unit_tests_vfs_mount -j 8
ctest --test-dir build -R '^unit_tests_vfs_mount$' --timeout 15 --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
$main = ((git worktree list --porcelain | Select-Object -First 1) -replace '^worktree ', '')
$env:Path = (Join-Path $main 'build/qemu-runner') + ';' + $env:Path
$code = Join-Path $main 'build/qemu-firmware/edk2-x86_64-code.fd'
$vars = Join-Path $main 'build/qemu-firmware/edk2-i386-vars.fd'
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
```

Local logs use the prefix `build/fs03-`. The headless and VGA logs identify the guest serial captures.

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| Production EFI | 647,680 | 647,680 | `2E5FE9779C59612C025E8E8D0AEE1EE88193FFAA2ED02F9BE348B3F1AB7DF99A` |
| Raw kernel | 13,349,736 | 13,349,740 | `E6E4F0F7E9C88C4CD26AF8C96DD930F7771927498F86A532B3685BD1F21D77FD` |
| Live USB | 67,108,864 | 67,108,864 | `0279123ADC5CBEBA01261321A562B3D0C4A091CB83DA16CF6EE8D510D13F856E` |

Summing working-tree file lengths from `git ls-files` gave 6,195,538 bytes before adding this report. Recursive file lengths under `build/` totaled 433,065,981 bytes, including 16,790,788 in the clean build and 138,026 in CMake cache files across builds. Separate PDB, DWO and DEBUG files totaled zero bytes. The live image and `build/b01-failure/oom.img` were largest at 67,108,864 logical and host-allocated bytes each. Each guest used a disposable 4 MiB internal disk, removed after hashing. Its host allocation, installed footprint and optional capability packs were unmeasured.
