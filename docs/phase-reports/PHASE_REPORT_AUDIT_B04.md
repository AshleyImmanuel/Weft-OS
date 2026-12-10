# Phase B04 — live-root snapshot memory at firmware exit

10 December 2026. Branch `codex/phase-b-boot-init`, starting at `9f3abd2`. The owner requested continued development after [B03](PHASE_REPORT_AUDIT_B03.md). B04 covers the firmware-allocated buffer used by the live filesystem.

## Handoff

`read_root` allocates loader data and aligns the buffer for the block device. It checks that the aligned payload fits the lower four-level address window before issuing the disk read. The final map must cover every payload byte with non-runtime loader data and keep the payload disjoint from the image. Image and snapshot coverage are checked during the same descriptor scan on every map-key retry.

The EFI entry holds the verified payload locally until firmware exit succeeds. A rejection before the first exit attempt releases the original pool allocation, which can start before the aligned payload. A failed retry takes the existing post-exit stop path. Once the kernel starts, its virtual block device references the snapshot directly throughout the live session.

## Evidence

| Check | Result |
|---|---|
| Regression against B03 | Expected FAIL, CTest exit 8. With the snapshot's first two pages absent from the mock map, the kernel-start callback ran. |
| Buffer address before I/O | PASS. The producer rejected an alignment-induced overrun and a near-wrap allocation before calling the block reader. An extent ending exactly at the address limit reached the mock reader. The pool allocations were released. |
| Snapshot map and release | PASS. The entry fixture rejected missing leading pages, an interior gap, a missing final byte, loader code, runtime-marked data and overlap with the kernel image. Each pre-exit failure released the original snapshot allocation and the map buffer. |
| Retry and publication | PASS. A stale key followed by a valid fragmented map published the original payload after exit. Changing the final page to conventional RAM on retry stopped boot without publishing the snapshot or releasing firmware memory. |
| Build and tests | PASS, exit 0. The clean and incremental EFI and raw binaries matched. All 153 host tests passed in 8.66 seconds. The clean build emitted one existing unused-parameter warning in `kernel/lib/image_builder.c`. |
| Disposable QEMU boots | PASS, exit 0 for headless and VGA. Both guests read `0.1.0-live` from `/etc/version` after allocator initialization. VGA also initialized a 1280×800 framebuffer. The disposable internal disk digest matched in each run. |
| Hardware paging and interrupt probe | FAIL, exit 1. Both samples showed CR3 `0xf801000`, IF clear and HLT=1. The kernel had constructed root `0x3000`. |

The entry unit fixture supplies synthetic snapshots for malformed map cases. The producer fixture exercises actual alignment, disk-read dispatch and hash checks. QEMU exercises both production components together. Coverage uses the firmware allocator's normal contract that a successful allocation denotes separate writable storage. This phase establishes the memory type at handoff. Snapshot access under kernel-owned page tables remains unverified. Physical hardware and the raw loader were not booted. [Pending page-table decision](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01, QEMU 11.1.93. From the checkout root with the QEMU runner on PATH, set `$code` and `$vars` to the matching OVMF files used in B03.

```powershell
cmake -S . -B build/b04-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/b04-clean --target zefite_efi zefite_kernel -j 6
cmake -S . -B build -G Ninja
cmake --build build -j 8
ctest --test-dir build -R '^unit_tests_uefi_(entry|live_root)$' --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
$qemu = (Get-Command qemu-system-x86_64.exe).Source
python audit/observe_boot.py $qemu $code $vars build/zefite_live_usb.img build/b04-registers
```

Local logs are in `build/b04-*.log`. The two smoke logs identify their serial captures. Both register samples are in `build/b04-registers/registers.txt`.

## Footprint

| Artifact | B03 bytes | B04 bytes | B04 SHA-256 |
|---|---:|---:|---|
| EFI | 646,144 | 646,144 | `690E94D2DC92A2901ADFD21C9D964F16A946CAB632796ED6800D4E660984CFCC` |
| Raw kernel | 13,345,640 | 13,345,640 | `D31AFA719E9EE60BE5C0F54A0A4D78F4D4CDCB5E5E1B634F2C96FC80C48B95C7` |
| Live USB | 67,108,864 | 67,108,864 | `027FC1953218B552BE1F7373FDE18242459B3BE5351CD66BBF992FD6AADE9B7D` |

The USB builder reproduced the digest twice. Working-tree lengths from `git ls-files` totaled 6,156,980 bytes before this report. The build tree totaled 379,727,353 logical bytes, including the 16,738,939-byte B04 clean build and 86,304 bytes of CMake cache files across all builds. The live USB and earlier B01 fault image were the largest files. Each occupied 67,108,864 bytes on the host according to Windows FileStandardInfo. No separate PDB, DWO or DEBUG files were present. Installed footprint and optional packs were unmeasured.
