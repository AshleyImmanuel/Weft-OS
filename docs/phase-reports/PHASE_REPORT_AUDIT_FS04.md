# FS04 — Partition I/O bounds

11 December 2026. Starting revision `f4e8bad` on `codex/phase-b-boot-init`. FS04 is resolved on the development branch. [Audit finding](../../audit/FINDINGS.md#fs04--potential-defect--high)

## Change

The partition driver used unchecked sector addition at creation and byte addition during reads and writes. It now checks the requested sector count against the sectors remaining after the start LBA. It also rejects a parent whose byte capacity cannot be represented by the 64-bit device I/O interface. These checks establish that the child length and translated parent offsets are representable for the lifetime of the registered geometry.

Reads are clipped to the remaining partition length. A write must fit in full before the driver calls its parent. The same driver serves directly created live-root partitions and MBR-discovered partitions. [Storage contract](../architecture/STORAGE_AND_DEVICE_SUBSYSTEM.md#32-address-translation--boundary-enforcement)

## Verification

| Check | Result |
|---|---|
| Invalid geometry | PASS. Invalid start, overflowing range, empty slice, zero sector size and unrepresentable parent capacity were rejected. No child was registered and no parent I/O occurred. |
| Boundary transfers | PASS. A recording parent advertised the maximum representable number of 4 KiB sectors. With one sector outside each end of the slice, a read crossing the end reached the parent as one byte at the correct offset. Reads at and past the end made no further call. The last byte was writable, and rejected writes returned zero bytes without reaching the parent. The final whole-sector read had the expected offset and length. A two-sector write spanning the end was rejected. |
| Existing users | PASS. The partition suite also exercised 512-byte sectors, MBR probing, ATA mock persistence and an ext2 mount on a partition. All 153 registered host tests passed in 16.44 seconds. |
| Builds and boot | PASS. Fresh and incremental production hashes matched. Two USB builds had the same digest. Headless and VGA QEMU guests read `/etc/version` from the read-only live root and preserved their disposable disk digests. VGA initialized at 1280×800, 32 bpp. |

The large geometry is simulated with ordinary host buffers. Physical disks, controller limits and general raw-device I/O outside partition slices were outside this phase. The production build retained the existing unused-parameter warning in the image formatter. [Registered regression](../../tests/unit/drivers/test_part.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. The host build was already configured with Ninja. On a fresh checkout, configure it with `cmake -S . -B build -G Ninja`. All commands below that build, test, generate the image or run a guest exited 0. Logs use the prefix `build/fs04-`. The headless and VGA logs give the paths to their serial captures.

```powershell
cmake --build build --target unit_tests_part -j 8
ctest --test-dir build -R '^unit_tests_part$' --output-on-failure
cmake -S . -B build/fs04-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/fs04-clean --target zefite_efi zefite_kernel -j 6
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
$main = ((git worktree list --porcelain | Select-Object -First 1) -replace '^worktree ', '')
$env:Path = (Join-Path $main 'build/qemu-runner') + ';' + $env:Path
$code = Join-Path $main 'build/qemu-firmware/edk2-x86_64-code.fd'
$vars = Join-Path $main 'build/qemu-firmware/edk2-i386-vars.fd'
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| Production EFI | 647,680 | 647,680 | `3906D97C3868C5B5C0AAD0DF3CA8CB7547D047DCB27F50DB63EB23DD98011B3C` |
| Raw kernel | 13,349,740 | 13,349,740 | `49878AB93BFBDF07164DD5A82D95040EC45948C0181271A3DBA1651316F6ED9A` |
| Live USB | 67,108,864 | 67,108,864 | `918A0DA47F2A9330C9F7AA9BC90063D28F369BD380F67B637EF59DDE8AECF250` |

Before adding this report, file lengths from `git ls-files` totaled 6,204,570 bytes. Recursive file lengths under `build/` totaled 449,936,921 bytes, including 16,748,661 in the clean build and 155,268 in CMake cache files across builds. Separate PDB, DWO and DEBUG files totaled zero bytes. The live USB and `build/b01-failure/oom.img` were the largest at 67,108,864 bytes each, both logical and host-allocated. The boot harness removes its 4 MiB disposable disk after each check. Its host allocation, installed footprint and optional capability packs were unmeasured.
