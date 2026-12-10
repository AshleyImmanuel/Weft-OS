# FS01 — ext2 read-only mount lifecycle

10 December 2026. Starting revision `690a852` on `codex/phase-b-boot-init`. Following the live-root snapshot work, this micro-phase resolves the confirmed FS01 defect on the filesystem path used by live boot. The boot and memory architecture phase remains open. [Audit finding](../../audit/FINDINGS.md#fs01--confirmed-defect--critical)

## Change

The VFS previously discarded the mount policy when calling ext2. On a writable device, mounting read-only still incremented the superblock mount count and unmounting wrote the clean state. VFS sync also issued a redundant device-cache flush. The Phase A byte-comparison probe reproduced both changes before this fix.

The ext2 instance now retains its mount mode. Read-only sync and unmount complete without issuing writes or flushes. The same mode protects direct ext2 mutation APIs. The original two-argument mount remains available to standalone callers. The live-image verifier explicitly requests a read-only mount. [ext2 lifecycle](../../kernel/fs/ext2.c#L95) · [VFS adapter](../../kernel/fs/vfs.c#L916)

A writable transition persists the active marker before enabling mutations. Returning to read-only drains dirty blocks before writing and flushing the clean marker. Errors propagate to VFS callers and a failed unmount retains the mount. If restoring the previous active marker also fails, ext2 blocks mutations until sync confirms its restoration. The VFS driver interface gained an optional remount callback; drivers without one retain the existing sync-on-read-only transition. [VFS contract](../adr/ADR-0018-VFS-MOUNT-LIFECYCLE-AND-READONLY-ENFORCEMENT.md)

## Verification

| Check | Result |
|---|---|
| Original writable RAM-disk byte comparison | Before, exit 1 with changes on both mount and unmount. After, exit 0 with neither operation changing any byte. |
| Read-only lifecycle on a writable RAM disk | PASS. The write-fault counter and flush counter both stayed zero through mount, attempted allocation and free, sync and unmount. All backing bytes matched. |
| Writable lifecycle faults | PASS. Tests rejected a failed mount and failed read-write remount. A write fault on an inode bitmap sector left its bytes pending until a successful retry. Failed flushes and a short superblock write returned errors and retained the mount. After a failed clean-marker flush and failed recovery flush, mutations were rejected until sync succeeded. |
| Builds and host suite | PASS. Clean and incremental production EFI and raw kernel hashes matched. All 153 registered tests passed in 16.44 seconds. The clean build emitted the existing unused-parameter warning in `kernel/lib/image_builder.c`. |
| Headless and VGA guests | PASS. Both read `/etc/version` from the read-only live root. The disposable internal disk digest matched in each guest. VGA initialized at 1280×800. |
| Paging and interrupt progress | FAIL, exit 1. Both hardware samples showed CR3 `0xf801000`, IF clear and HLT=1. The constructed root was `0x3000`. |

The fault tests exercise the RAM block driver. Controller durability across physical power loss and simultaneous mount operations were not tested. General ext2 allocation transaction recovery and malformed-volume geometry remain outside this finding. [Registered regression cases](../../tests/unit/fs/test_vfs_mount.c#L210)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Use the OVMF configuration from B04. The Phase A report gives the standalone probe build command using the registered mount target's objects. [Phase A reproduction](PHASE_REPORT_AUDIT_A.md)

```powershell
cmake -S . -B build/b05-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/b05-clean --clean-first --target zefite_efi zefite_kernel -j 6
cmake -S . -B build -G Ninja
cmake --build build -j 8
ctest --test-dir build -R '^unit_tests_vfs_mount$' --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
python audit/observe_boot.py $qemu $code $vars build/zefite_live_usb.img build/b05-registers
```

Local logs use the prefix `build/b05-`. The baseline and corrected byte comparisons are in `b05-baseline.log` and `b05-observe.log`. The headless and VGA logs identify their serial captures.

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| Production EFI | 646,144 | 647,168 | `EEBE0CC78936496892C9DADD00F1423B695D6D29C2BF44CDC2D61AFA75337CCB` |
| Raw kernel | 13,345,640 | 13,349,736 | `22D3C58E3B173B662C99413BAAC25FDBBF1893EBCB8F600E914198ED7E6DEC89` |
| Live USB image | 67,108,864 | 67,108,864 | `88AFB1603A666655828AEC1F41CC24D340EA077DE5DDD839583332C425CA73B4` |

Two USB builds produced the same digest. Before the report and register probe, tracked files totaled 6,169,720 bytes using file lengths from `git ls-files`. The build tree totaled 398,457,350 logical bytes, including 16,788,769 in the clean build and 103,542 in CMake cache files across builds. The production USB and B01 fault disk were largest at 67,108,864 logical and host-allocated bytes each. No separate PDB, DWO or DEBUG files were present. Installed footprint and optional packs were unmeasured.
