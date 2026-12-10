# Phase A audit report — published main

**Decision: remediation is required.** The release image reached the live desktop, then the observed vCPU halted with maskable interrupts disabled. The page-table root reported by the kernel differed from hardware CR3. A separate RAM-backed ext2 test recorded writes during a read-only mount and unmount. All three observations were made on the owner-selected revision.

- Date: 2026-12-10. Base: `a92b987b353db6fc8e9c8b90f7a4bbc8b4d0b27e`. Audit checkout: `codex/audit-phase-a`.
- Authorization: Phase A of the owner's comprehensive audit, with published main and checked-in Apache-2.0 selected explicitly. The branch matched remote main at inventory time.
- Phase result: **PASS** for revision identification, inventory, clean compilation, host regression baseline, normal QEMU smoke and initial defect triage. **FAIL** for the paging, interrupt and storage invariants measured below. Comprehensive defect verification remains **incomplete**.
- Scope boundary: this is a Phase A verification report. Runtime fixes, approval-gated designs and final Phase J acceptance are outstanding. No patch to kernel code or existing tests was made.

## Most consequential observations

| Finding | Direct evidence | What the result establishes |
|---|---|---|
| VM01 | Normal QEMU boot logged kernel PML4 `0x3000`. Two later QMP register samples each read `CR3=0x0f801000`. | On this guest the kernel announced a root it had not installed. Simply loading it would also require valid mappings for the executing kernel, stack, handoff and devices. |
| BT02 | After the hardware matrix completed, samples one second apart both showed `RIP=0x0d34f3b6`, `RFL=0x2`, `CPL=0`, `HLT=1`. | IF was clear while halted. The ordinary timer interrupt cannot wake this CPU in that state. Enabling it requires a correct IRQ-entry and scheduling path. |
| FS01 | On a writable RAM device holding a valid fixture filesystem, `vfs_mount(..., VFS_MNT_RDONLY)` returned success and changed bytes. Unmount changed bytes again. | Read-only VFS operations do not protect ext2's mount/unmount metadata writes. Both production QEMU smoke runs attached their internal test disk read-only at the emulator layer. |
| UA01, CP01, FS02 | Source traces show direct user-memory access after numeric validation, capability copies without retained object lifetime, and ext2 geometry accepted beyond local buffer capacity. | The source-level contracts are defective. Ring 3 effects, concurrent outcomes and malformed-storage effects were not exercised in this baseline. |

## Counts and coverage

The [findings ledger](../../audit/FINDINGS.md) contains **54 grouped records**: **32 confirmed defects, 7 potential defects, 8 architectural gaps, 2 performance concerns and 5 false positives**. Five confirmed records have critical severity: VM01, UA01, CP01, FS01 and FS02. **49 records remain open. Zero defects were repaired.** The five closed records reject a narrow claim about the published revision. Multiple questions can refer to one root cause.

The [coverage register](../../audit/COVERAGE.tsv) has one row for each of the 380 numbered requests. 281 rows link to a finding and 99 give a separate source check, limitation or outstanding proof. A link indicates relevant evidence, not closure of every aspect of that item. Section 17 has no numbered items. Its source inventory and review limits are below.

The earlier untracked working-copy ledger is historical context. Its warning-free claim did not reproduce. Its broad claim about absent NX flags is contradicted by `VMM_FLAG_NO_EXEC`; CPU feature detection and enablement remain a separate gap. The kernel-built root maps page zero, but null access under the active firmware root was not tested. The historical fault trace does not identify which instruction first triggered that incident.

## Repository and production inventory

Git listed **889 files**, totaling **5,945,225 bytes** in tracked blobs. The kernel directory has 158 C files, 184 headers, four assembly files, one linker script and one CMake file. The clean build database lists **156 kernel C files** in production targets. The two absent from all configured targets are `kernel/core/device.c` and `kernel/core/fault.c`. The linked versions live under `kernel/drivers/` and `kernel/mm/`. The repository also has 181 test-tree files and ten PowerShell scripts (nine under scripts/). The production targets include filesystem, network, desktop, AI and installer objects. ADR-0002 and the PRD describe a smaller privileged boundary.

The reproducible inventory lists every tracked file, blob ID, size, consuming compilation targets and direct preprocessor references to the host-test flag. It found 60 such conditionals in 25 files. This count excludes indirect substitutions through headers and build-system source selection. See `build/source-inventory.tsv`, regenerated with `python audit/inventory.py`.

| Section 17 area | Work done on this commit | Still open |
|---|---|---|
| Drivers, PCI, DMA, cache, live media | Followed boot enumeration and device flags, reviewed VirtIO completions, RAM-device writes, partition bounds and cache flush/error paths. | Driver teardown, DMA ownership over reset and bus-by-bus guest protection on writable virtual media. |
| Installer, boot manager, packages, cryptography | Traced diagnostic paths in GPT formatting and inventory sorting. Identified boot-manager integrity calls, package digest checks and Ed25519 verification entry. | Independent cryptographic implementation review, key provenance, power-failure recovery and end-to-end signature enforcement. |
| Desktop, input, power, identity, services and policy | VGA guest rendered one frame. Traced event pump, process credentials, worker creation, service publication and default power backend. | Input and power transitions over time, actual privilege isolation, restart/rollback and authorization across all services. |
| Source, tests, configuration, licensing | Git/compile inventory, clean C/assembly build, cppcheck over kernel and tools, script syntax, selected CI and packaging review, host suite and QEMU. | Full manual inspection of every file and assertion, indirect host exclusions, release pipeline and third-party provenance review. |

## Execution and evidence

Windows x86-64; GCC MinGW-w64 UCRT 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01, cppcheck 2.21.0, QEMU 11.1.93 (`v11.2.0-rc3-12135-g148a6f05c2`). Logs are under the audit checkout's ignored `build/` directory. QEMU used existing local firmware and runner binaries, a fresh writable copy of variable storage and image files.

| Check | Exit | Result and log |
|---|---:|---|
| Clean CMake configure and generate | 0 | PASS. `configure.log`. Existing CMake logic gated `e2e_tests_stage_i_ai` because three required headers are absent. Its source exists, but it is outside the 153 registered tests. |
| Full default build | 0 | PASS, 10,176 Ninja steps. `build.log`. 44 warning occurrences at two distinct source locations (BL02). |
| CTest | 0 | PASS, 153/153 in 24.77 seconds. `ctest.log`. Timing is the duration of a test run. |
| Cppcheck, kernel and tools | 0 | Three diagnostics in `cppcheck.xml`; manual disposition FP03 and FP04. The exit code means the scan completed. |
| PowerShell parse | 0 | PASS, zero scripts with parser errors. This establishes syntax only. |
| Deterministic USB image | 0 | PASS, both images had the same SHA-256 in this run. `audit-image.log`. |
| OVMF headless and VGA USB smoke | 0 each | PASS, mounted the live root and read `/etc/version`. VGA also initialized a 32-bpp framebuffer. The read-only internal fixture digest matched. `audit-headless.log`, `audit-qemu.log`. |
| Two late CPU samples in an independent normal boot | 1 | FAIL, both invariants failed. `observation.log`, `register-observation/serial.log`, `register-observation/registers.txt`. |
| Backing-byte equality during read-only mount/unmount | 1 | FAIL, bytes changed in each transition. `readonly.log`. The two exit-1 probes report unmet invariants. |
| ASan, UBSan, TSan, full fault injection, fuzzing, Ring 3 isolation, sustained benchmarks | — | NOT RUN in this phase. Host and QEMU results above do not establish these gates. |

The initial working-tree build was interrupted when the owner selected published main. No result from that build contributes to these counts. No tests were removed, weakened or given new skips during the audit.

### Reproduce the baseline

From PowerShell in this audit checkout with the recorded tools available:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
python audit/inventory.py
cppcheck --enable=warning,performance,portability --std=c17 --platform=win64 -D__x86_64__=1 -D_WIN32=1 -Ikernel/include --xml --xml-version=2 --quiet -j 4 kernel tools 2> build/cppcheck.xml
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
```

Set `$runner` to the directory containing the QEMU executable and `$firmware` to the directory containing the matching OVMF pair. In the original run these were `build/qemu-runner` and `build/qemu-firmware` of the owner's original checkout. Set these solely for the current shell.

```powershell
$env:PATH = "$runner;$env:PATH"
$code = Join-Path $firmware 'edk2-x86_64-code.fd'
$vars = Join-Path $firmware 'edk2-i386-vars.fd'
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -Graphics -SkipBuild -OvmfCode $code -OvmfVars $vars
python audit/observe_boot.py (Join-Path $runner 'qemu-system-x86_64.exe') $code $vars build/zefite_live_usb.img build/register-observation
```

To rerun the filesystem observation, compile against the registered VFS mount target's existing object files. The probe reuses its RAM-backed test fixture and substitutes its own entry point. It compares all backing bytes after both successful transitions.

```powershell
gcc -std=c17 -DZEFITE_HOST_TEST=1 -Ikernel/include -c audit/observe_readonly.c -o build/observe_readonly.obj
$objects = Get-ChildItem build/tests/unit/fs/CMakeFiles/unit_tests_vfs_mount.dir -Recurse -Filter *.obj | Where-Object Name -ne test_vfs_mount.c.obj
@('build/observe_readonly.obj') + @($objects.FullName | ForEach-Object { '"' + $_.Replace('\','/') + '"' }) | Set-Content build/observe_readonly.rsp -Encoding ascii
gcc '@build/observe_readonly.rsp' -o build/observe_readonly.exe
./build/observe_readonly.exe
```

## Size and provenance

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| BOOTX64.EFI | 645,120 | `B70C6517D319892CD9E9CDCABEE16CA6B1AC47A4EA6B83EC276F399A4C08C3FA` |
| Raw kernel binary | 13,345,652 | `89A6A706FABD2E40070FFA93444A732C9B191FCA7DB6C06C519CF49A54519758` |
| Live USB image | 67,108,864 | `68FBD3914439E897A30E0859A27976E0F1BCE8A32D6008500826CD1584E8817E` |

`git ls-tree -rl HEAD` gives tracked blob sizes. The largest three were the master plan document (77,621 bytes), the Stage I e2e source (67,710), and the technology decision document (56,321). At measurement time the ignored build directory contained 259,225,614 logical bytes across 10,270 files, including the image, raw kernel, 10,419,094-byte Ninja file and 7,215,563-byte compile database. This aggregate includes logs, binaries, intermediates and build metadata. Installed GP footprint, optional packs, separate debug symbols and physical disk allocation were not measured. The smoke harness created a 4 MiB logical dummy disk per run and removed it. These figures do not measure an installed OS or allocator performance.

Hashes for retained evidence: `build.log` 83089F2298C4483D226F40B50ECBC231D88D46C24548789EBCD31A9A797F30F7; `ctest.log` 6EDF03B31A9A5775D6CD632730410C010F2096D99557C69F61CF6CF22440D6DA; `cppcheck.xml` 0B811EBF20BB6C291CAB9ECC1E58605AB2541C3D91963BE0EBFBA9753217D5F3; `registers.txt` EAE4BD61513756559972F6D611AB00C8BF8805AB0C51BF8CB1927666CABF249E; `readonly.log` B4BB5848770E7C7D5F1D1DB5FF435E931399D69D4235593867DEB6ED2A61DE07.

## Review and phase boundary

Changes consist of this report, the findings and coverage registers, two observation probes, an inventory utility and a [reference note](../research/RESEARCH_NOTE_AUDIT_A.md). The checked-in license remains Apache-2.0, consistent with the owner's clarification and the superseded status of ADR-0003. Benchmark improvements, real-device safety, shutdown reliability and production readiness have no acceptance evidence here.

**Next phase for owner authorization: Phase B, boot and memory correctness.** Its first engineering decision is the boot mapping contract. A proposed ADR should enumerate mappings needed at handoff (including the relocated image, active stack, boot information, allocator metadata and live device access), the point at which CR3 changes, and failure handling before that point. Approve that design before changing memory architecture. Phase A stopped at the repository's phase boundary.
