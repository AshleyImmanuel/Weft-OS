# Phase B03 — EFI image coverage in the final memory map

10 December 2026. Branch `codex/phase-b-boot-init`, based on `60d5841`. The owner requested continued development after [B02](PHASE_REPORT_AUDIT_B02.md). B03 covers one boot invariant. Every byte of the reported running EFI image must lie in a non-runtime loader-code or loader-data descriptor before the kernel takes control.

## Result

B02 accepted a map whose first descriptor started one page into the image. The new host fixture reproduced that handoff against B02. The EFI entry now verifies the raw descriptor types and advances through the sorted map while building the existing boot-info table. It repeats the check on each new map key. This adds no allocations and uses the existing firmware exit and cleanup paths.

| Check | Result |
|---|---|
| Regression against B02 | Expected FAIL, CTest exit 8. The kernel-start mock was called with the first page missing. |
| Valid coverage | PASS. Unsorted adjacent loader-code and loader-data spans cover an image ending one byte into its last page. The handoff preserves its exact extent. |
| Invalid coverage | PASS. Missing first, middle or final bytes, conventional RAM, and runtime-marked loader data cause EFI_UNSUPPORTED before the first exit attempt. The map buffer is released. |
| Stale exit key | PASS. The mock changes an image descriptor to conventional RAM on retry. The second map is rejected and the post-exit stop runs without a second exit attempt. |
| Builds and host suite | PASS, exit 0. Fresh and incremental production binaries matched. All 153 registered tests passed in 7.40 seconds. The clean build reported one existing unused-parameter warning in `kernel/lib/image_builder.c`. |
| Disposable OVMF boots | PASS, exit 0 for both. The headless image ran at `0xd2eb000`, the VGA image at `0xd2c0000`. Both read `/etc/version` and the disposable internal disk digest matched. VGA initialized at 1280×800. |
| CR3 and interrupt probe | FAIL, exit 1. Both samples had CR3 `0xf801000`, IF clear and HLT=1. The constructed root was `0x3000`. |

The map establishes the firmware type of the covered pages. It cannot identify which individual allocation owns every loader-data page or establish page-table permissions. The live-root snapshot and the first CR3 switch remain separate work under [ADR-0135](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md). Physical hardware and raw-loader boots were not run.

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Run from the checkout with the Phase A runner on PATH and its OVMF code and variables files in `$code` and `$vars`.

```powershell
cmake -S . -B build/b03-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/b03-clean --target zefite_efi zefite_kernel -j 6
cmake -S . -B build -G Ninja
cmake --build build -j 8
ctest --test-dir build -R '^unit_tests_uefi_entry$' --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
$qemu = (Get-Command qemu-system-x86_64.exe).Source
python audit/observe_boot.py $qemu $code $vars build/zefite_live_usb.img build/b03-registers
```

The initial failing fixture and final command logs are in `build/b03-*.log`. The two smoke logs name their serial captures. The probe saved both register dumps in `build/b03-registers/registers.txt`.

## Size

| Artifact | B02 bytes | B03 bytes | B03 SHA-256 |
|---|---:|---:|---|
| EFI | 645,632 | 646,144 | `059EC92DA04A953469486674AEE22D7BC7D1702C3EABA0426AD88AFE0C1A49A1` |
| Raw kernel | 13,345,640 | 13,345,640 | `D31AFA719E9EE60BE5C0F54A0A4D78F4D4CDCB5E5E1B634F2C96FC80C48B95C7` |
| Live USB | 67,108,864 | 67,108,864 | `3323231035C03D72C5B0D14100618432437A982051E689BB85E375281922A5EE` |

Before the report and research update, working-tree file lengths from `git ls-files` totaled 6,146,146 bytes. The build tree, including all caches and previous phases, totaled 364,831,283 logical bytes. Its two largest files were the production USB and B01 fault images at 67,108,864 bytes each. The build tree contained no separate PDB, DWO or DEBUG files. The deterministic image builder produced identical hashes twice. Installed footprint, optional packs and physical disk allocation were unmeasured.
