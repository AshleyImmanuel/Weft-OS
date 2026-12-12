# Retirement of the optional AI platform

12 December 2026. The owner approved retiring the AI feature from published `main`. This phase removes the broker, adapters, settings, optional profile and dedicated tests. General Purpose mode, the application sandbox and package verification remain in the build. Compatibility rules for existing package repositories are recorded in [ADR-0136](../adr/ADR-0136-RETIRE-AI-PLATFORM.md).

## Verification

| Check | Result |
|---|---|
| Package compatibility | PASS. The manifest and index tests accept signed-metadata class 4 as a driver and reject class 3. Manifest validation rejects permission bit 7, and the text parser rejects the retired class name. |
| Host coverage | PASS. All 138 registered tests passed in 19.28 seconds. Compared with `4db9000`, the 15 removed targets were the action broker, 12 Stage I units and two AI integration suites. General Purpose, package, sandbox and installer suites still run. |
| Production build | PASS. The fresh MinGW build produced the kernel and EFI loader. The existing image-formatter warning about the unused deterministic parameter remains. |
| Live boot | PASS. Both USB builds produced the same SHA-256. Headless and VGA guests read `/etc/version` from the live root and preserved the disposable disk digest. VGA initialized a 32-bpp framebuffer. |
| Related repository changes | Nine Ubuntu jobs use the shared APT installer. Bash syntax and simulated success, retry and persistent failure passed. CMake consumers use `kernel/drivers/device.c` and `kernel/mm/fault.c`. Removing their obsolete copies under `kernel/core/` required no build changes. |

## Reproduction

All listed verification commands exited 0. Toolchain was GCC 16.2.0, NASM 3.01, Ninja 1.13.2 and CMake/CTest 4.4.2 on Windows x86-64. Local logs use the prefix `build/retirement-`.

```powershell
cmake -S . -B build/retirement-clean -G Ninja
cmake --build build/retirement-clean -j 10
ctest --test-dir build/retirement-clean -j 4 --output-on-failure
ctest --test-dir build/retirement-clean -R '^unit_tests_(cap_manifest|pkg_repo|gp_mode|tcp|socket)$' --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild -EfiPath build/retirement-clean/BOOTX64.EFI -KernelPath build/retirement-clean/zefite_kernel.bin -MkUsbPath build/retirement-clean/mkzefite_usb.exe
```

With QEMU on PATH and `$code` and `$vars` pointing to OVMF firmware, run both variants:

```powershell
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -MkUsbPath build/retirement-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -MkUsbPath build/retirement-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| EFI | 650,240 | 601,600 | `A7AF963467D41E805BBD7FF3B475179C7ECB99E84D28B3051DBD2927FC88CD86` |
| Raw kernel | 13,349,740 | 13,304,604 | `911DA13C3CBA87D879CD2F0196E80DEB49C0538044F1AB4DC9A04A37662A0FB0` |
| USB image | 67,108,864 | 67,108,864 | `2EB4EDC74973C82FF06FD2702B5591ADD208D8935F6C07F5C5570913DF9D6DBD` |

Existing tracked files totaled 5,886,388 working-tree bytes before adding the retirement ADR and this report to the index. The clean build directory totaled 138,947,275 bytes, including its 17,266-byte CMake cache and zero separate PDB, DEBUG or DWO files. The largest clean outputs were the raw kernel and the 7,546,049-byte build.ninja. These are logical file lengths from `git ls-files` and `Get-ChildItem -Recurse -File`. Installed disk usage, optional package sizes and host allocation of the disposable guest disks were unmeasured. Physical hardware and in-place upgrades were outside this phase.
