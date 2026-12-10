# Phase B01 — boot initialization and allocation failure

10 December 2026. Branch `codex/phase-b-boot-init`, based on the published-main audit `ddfc012`. Owner authorization: continue development from Phase A. **B01 PASS** for the construction and failure-handling criteria below. Phase B remains open. The separate CR3 and interrupt-liveness checks still fail.

## Changes and acceptance

| Criterion | Result |
|---|---|
| A failed page-table construction exposes no new kernel root and returns all frames it acquired. | PASS. Host tests exhaust the allocator at root, PDPT, PD and PT allocation, check free counts, then retry successfully. A range straddling two PTs rolls back its new leaf and preserves an existing neighbor. |
| Boot uses validated initialization results. | PASS. `vmm_init` and `kmalloc_init` return status. Address-space initialization rejects a missing root. Invalid heap arenas preserve the existing allocator, including a range whose end cannot be represented. |
| A mandatory memory failure cannot reach tasks or emit boot success. | PASS. A separate QEMU fixture forces contiguous allocation to fail. The guest logs the heap diagnostic and memory-stage failure, returns to the assembly halt and reaches HLT=1. The serial trace contains no task, VFS or success marker. |
| A production success marker follows mandatory initialization and platform probing. | PASS. The headless and VGA images read `/etc/version`. In the independent VGA trace, the matrix completed on line 88 and the marker appeared on line 89. The marker describes completion of this boot sequence; optional device availability and later interrupt progress have separate checks. |
| Report the actual paging state. | PASS for diagnostics. Bootstrap built root `0x3000`, while the active-root diagnostic and two hardware samples all showed `0x0f801000`. The system still uses the firmware root. |
| Hardware progress after initialization. | FAIL, existing BT02. Both late samples still showed HLT=1 with IF clear. Safe interrupt enablement depends on IRQ and scheduler work. |

BT01's early marker, silent heap failure and fall-through to the event loop are corrected. VM03's intermediate allocation leak is fixed on the covered mapping paths. VM01's root construction and reporting are improved; root activation, direct mapping and user isolation remain open. FS01 remains open from Phase A. No storage or isolation fixes are claimed by B01.

Source changes are in `kernel/kernel_main.c`, `kernel/mm/{vmm,aspace,heap}.c` and the VMM/heap headers. Tests extend the corresponding three MM unit suites and add a dedicated EFI failure fixture. The fixture uses linker wrapping in a separate build tree. The production build has no injection switch. Original tests and acceptance checks remain enabled.

## Evidence

Windows x86-64, GCC 16.2.0 MinGW UCRT, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Build artifacts and logs are local to the ignored `build/` directory.

| Run | Exit | Evidence |
|---|---:|---|
| Production EFI, raw kernel and focused MM builds; three MM suites | 0 | `b01-focused-build.log`, `b01-focused-ctest.log` |
| Incremental build of all targets; final full CTest | 0 | `b01-build.log`, `b01-last-build.log`, `b01-ctest.log`. 153/153 passed in 7.44 seconds. Existing GP test initializer warning appeared on rebuild. |
| Deterministic image build and two USB smoke tests | 0 | `b01-image.log`, `b01-headless.log`, `b01-vga.log` |
| Heap-failure EFI build and guest observation | 0 | `b01-failure/{configure,build,image,probe}.log`, `b01-failure/observation/{serial,registers}.log` |
| Phase A hardware acceptance probe against updated production image | 1 | `b01-registers.log`, `b01-registers/{serial.log,registers.txt}`. The probe still requires the built root to be active and IF enabled. |

The initial fault-fixture driver saw the guest diagnostic but timed out on the human-monitor pipe. The probe was changed to QMP with a bounded wait; the rerun independently confirmed the CPU halted. No kernel change or weakened assertion was used to obtain that result.

### Reproduction

Start with the Phase A tools, the existing QEMU runner on PATH, and the matching OVMF code and vars paths in `$code` and `$vars`. Run from the checkout root.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -Graphics -SkipBuild -OvmfCode $code -OvmfVars $vars
$qemu = (Get-Command qemu-system-x86_64.exe).Source
python audit/observe_boot.py $qemu $code $vars build/zefite_live_usb.img build/b01-registers
```

Build the fault fixture in a separate directory, then boot its image with the same firmware. All generated images are disposable regular files.

```powershell
$b = 'build/b01-failure'
New-Item -Force -ItemType Directory -Path $b | Out-Null
gcc -std=c17 -ffreestanding -Ikernel/include -c tests/e2e/fixtures/boot_heap_exhaustion.c -o "$b/oom.obj"
$obj = (Resolve-Path "$b/oom.obj").Path.Replace('\','/')
cmake -S . -B "$b/efi" -G Ninja -DZEFITE_BUILD_TESTS=OFF "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--wrap,pmm_alloc_frames `"$obj`""
cmake --build "$b/efi" --target zefite_efi -j 6
./build/mkzefite_usb.exe --kernel build/zefite_kernel.bin --efi "$b/efi/BOOTX64.EFI" --output "$b/oom.img" --manifest "$b/manifest.json" --size-mb 64 --revision b01-heap-oom --deterministic --confirm-target CONFIRM_DISPOSABLE_TARGET
python tests/e2e/test_boot_heap_exhaustion.py $qemu $code $vars "$b/oom.img" "$b/observation"
```

## Size and limits

| Artifact | Phase A bytes | B01 bytes | SHA-256 for B01 |
|---|---:|---:|---|
| Production BOOTX64.EFI | 645,120 | 645,632 | `426CC8B3B756F14AEEE35E66E7D54D55F9F4FEE61C3C2243FD7492758000E8CD` |
| Raw kernel | 13,345,652 | 13,345,652 | `5F44D2BF600E8982408CEECBC4851B79862A988634D17B740F3C4E872D1D7D78` |
| Production live USB image | 67,108,864 | 67,108,864 | `9EBFA905409CD86965CD8E6E862ED0997FAD3A04A8AA03ACE7F2F9690FAE78D4` |

Build output, caches, evidence and fixture together occupied 331,135,348 logical file bytes at measurement time. The largest files were the production and fixture USB images (67,108,864 bytes each) and the raw kernel. The fixture tree accounted for 69,747,492 logical bytes. No separate .pdb, .debug or .dwo files were present. Installed footprint, optional packs and on-disk allocation of sparse files were not measured. QEMU used image files only.

The published early identity map still covers 16 MiB. If the bootstrap allocator supplies a table frame outside the accessible low window, construction now reports failure before dereferencing an unestablished high alias. No raw-loader boot or physical hardware run was performed. Windows, macOS and Linux comparisons remain unmeasured. Future comparisons should name the release, hardware and workload and report task success and data integrity alongside latency, memory and installed size.

## Owner decision

[ADR-0135](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md) proposes the transition to a kernel-owned root and lists the required mappings and hardware checks. Owner approval is required before implementing the switch under the repository's memory-architecture gate. B01 stops here.
