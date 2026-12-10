# Phase B02 — relocated UEFI image bounds

10 December 2026. Branch `codex/phase-b-boot-init`, starting at `e3933af`. The owner requested continued development. This phase covers the running image extent needed by [ADR-0135](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md). The decision on activating new page tables remains open.

## Boot behavior

The firmware entry queries the Loaded Image Protocol once. Before allocating the live snapshot or exiting boot services, it checks that the reported base is nonzero, page-aligned and equal to the relocated linker base. The exclusive end must cover the linked kernel and fit within the supported lower four-level address space. The entry copies both addresses before firmware exit. The assembly entry passes them through to `kernel_main`, which reserves the range through `mmap_parse`. The raw binary continues to derive its bounds from linker symbols.

## Acceptance and evidence

| Check | Result |
|---|---|
| Clean production build | PASS, exit 0. Fresh EFI and raw binaries matched the incremental build byte for byte. One existing unused-parameter warning in `kernel/lib/image_builder.c`. |
| Image lookup, validation and handoff | PASS. The entry fixture covers missing service, failed lookup, missing protocol, null or mismatched base, undersized extent, arithmetic overflow and a one-byte overrun of the address window. These paths return before map acquisition, allocation or firmware exit. Exact coverage and an image with additional firmware-reported space reach the handoff. |
| All registered host tests | PASS, exit 0. 153/153 in 9.70 seconds. |
| Deterministic disposable USB image | PASS, exit 0. Two builds produced the same SHA-256. |
| Headless OVMF | PASS, exit 0. Image `[0xd2eb000, 0xdeab000)`, boot info `0xdea7b60`. The kernel read `/etc/version`. |
| VGA OVMF | PASS, exit 0. Image `[0xd2c0000, 0xde80000)`, boot info `0xde7cb60`. The kernel read `/etc/version` and initialized a 1280×800 framebuffer. |
| Hardware CR3 and interrupt progress | FAIL, exit 1. Both samples reported CR3 `0xf801000`, HLT=1, IF clear. The constructed kernel root was `0x3000`. |

The guest spans both measure `0xbc0000` bytes, matching the production PE's `SizeOfImage`. Its preferred base is `0x100000`. The QEMU regression now checks that the boot-info address falls within the reported image. Neither the raw-loader path nor physical hardware was booted. Section permissions, device cache attributes, live-root snapshot mappings and the eventual CR3 switch remain open.

The first host run failed because a new mock counted old map queries across two separate entry calls. It now checks the currently held allocation and firmware-exit state. Both initial QEMU boots returned EFI_UNSUPPORTED. Disassembly showed the C linker references used COFF pointer slots. With RIP-relative address calculations, both relocated guests passed the same coverage check.

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01, QEMU 11.1.93. From the checkout root with the Phase A QEMU runner on PATH, assign `$code` and `$vars` to its matching OVMF firmware paths.

```powershell
cmake -S . -B build/b02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/b02-clean --target zefite_efi zefite_kernel -j 6
cmake -S . -B build -G Ninja
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -Graphics -SkipBuild -OvmfCode $code -OvmfVars $vars
objdump -p build/BOOTX64.EFI | Select-String 'ImageBase|SizeOfImage'
$qemu = (Get-Command qemu-system-x86_64.exe).Source
python audit/observe_boot.py $qemu $code $vars build/zefite_live_usb.img build/b02-release-registers
```

Local logs are in `build/b02-clean-*.log` and `build/b02-release-*.log`. The smoke logs identify the corresponding serial captures. The hardware probe preserves both samples in `build/b02-release-registers/registers.txt`.

## Footprint

| Artifact | B01 bytes | B02 bytes | B02 SHA-256 |
|---|---:|---:|---|
| EFI | 645,632 | 645,632 | `120CAD79383E01CC4D79F7A5547F8FC0DA4300E626BE1DF0B79BF6AEAA47C666` |
| Raw kernel | 13,345,652 | 13,345,640 | `D31AFA719E9EE60BE5C0F54A0A4D78F4D4CDCB5E5E1B634F2C96FC80C48B95C7` |
| Live USB image | 67,108,864 | 67,108,864 | `726FA000946A61D6AEA2C3C9E0307163C032FA816D82171783830234E8C48AD0` |

Before this report and research note, tracked files totaled 6,137,320 bytes using working-tree file lengths from `git ls-files`. The ignored build tree, including caches, logs and the second clean build, totaled 348,020,591 logical bytes using `Get-ChildItem build -Recurse -File | Measure-Object Length -Sum`. The largest files were the production USB and B01 fault images, each 67,108,864 bytes. No separate PDB, DWO or DEBUG files were present. Installed footprint, physical allocation and optional packs were unmeasured.
