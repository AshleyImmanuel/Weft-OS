# NT01 TCP listener ownership

12 December 2026. Baseline `4e76a0a` on published `main`. A stream listener now keeps its bound endpoint while TCP queues an independent control block for each peer. The low-level single-connection passive-open API remains available to existing callers. [Socket contract](../adr/ADR-0036-SOCKET-API-AND-VFS-FILE-DESCRIPTOR-INTEGRATION.md#34-connection-handling-and-accept-semantics)

| Acceptance check | Observed result |
|---|---|
| Two clients before accept | PASS. Both peers sent different data to the same wildcard listener. Each accepted descriptor returned the corresponding byte and peer port. A peer that closed its sending side before accept delivered its buffered byte followed by EOF. |
| Capacity and readiness | PASS. Two incomplete handshakes filled a backlog of two. A third SYN received no reply. Poll became readable after handshake completion and cleared when drained. Empty accept returned `-EAGAIN`. |
| Allocation and reset | PASS. A rejected SYN-ACK and peer resets before and after handshake completion released pending slots. Descriptor exhaustion returned `-ENFILE` and allowed retry. Both accepts succeeded with all 32 TCP slots occupied. |
| Listener close | PASS. Closing with one half-open and one completed connection returned both pending slots to the table. An accepted stream subsequently received another byte. |
| Repository verification | PASS. Both focused targets and all 153 registered tests passed. The full run took 26.54 seconds. The independent production build matched both incremental binaries by SHA-256. The clean build reported the existing unused image-formatter parameter. |
| Boot | PASS. Two USB image builds matched by SHA-256. Headless and VGA QEMU read `/etc/version` from the live root and preserved the test disk digest. VGA initialized a 32-bpp framebuffer. |

Transport tests used host loopback. Hardware NIC and multiprocessor stress tests were not run. Half-open entries have no expiry timer. Handshake recovery, sender retransmission and initial sequence-number generation remain open under NT01. Direct descriptor close also has a pre-existing VFS lifetime issue: it releases the vnode without closing its file-table entry. This limits sustained socket creation independently of the TCP backlog.

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2 and NASM 3.01. All build, test, image and boot commands exited 0. Configure a fresh host build with `cmake -S . -B build -G Ninja`. Logs for this run are under `build/nt01-listener-*`.

```powershell
cmake --build build --target unit_tests_tcp unit_tests_socket -j 8
cmake --build build -j 8
ctest --test-dir build -R '^unit_tests_(tcp|socket)$' --timeout 15 --output-on-failure
ctest --test-dir build -j 4 --output-on-failure
cmake -S . -B build/nt01-listener-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt01-listener-clean --target zefite_efi zefite_kernel -j 6
1..2 | ForEach-Object {
    pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild
    Get-FileHash build/zefite_live_usb.img
}
$main = ((git worktree list --porcelain | Select-Object -First 1) -replace '^worktree ', '')
$env:Path = (Join-Path $main 'build/qemu-runner') + ';' + $env:Path
$code = Join-Path $main 'build/qemu-firmware/edk2-x86_64-code.fd'
$vars = Join-Path $main 'build/qemu-firmware/edk2-i386-vars.fd'
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| EFI | 649,216 | 650,240 | `C4EE1C2AEB5402AA5E985A279FBB43170BBBDF6D3DA6E31F20881202A6EAD4CC` |
| Raw kernel | 13,349,740 | 13,349,740 | `59AB575853B6A055F882C5BDDCBD442EF97F42739134E85EA69CE1420091E550` |
| Live USB | 67,108,864 | 67,108,864 | `8311B8D0B3BC26C9010181565B741E8AE05E3DE662F6A261C27A39823B1E3840` |

Before adding this report, tracked working-tree files totaled 6,246,478 bytes and files under `build/` totaled 501,872,680 bytes. CMake caches accounted for 207,054 bytes. Separate PDB, DWO and DEBUG files accounted for zero bytes. The two largest files were `build/zefite_live_usb.img` and `build/b01-failure/oom.img`, each 67,108,864 logical bytes. Measurements sum the file lengths from `git ls-files` and `Get-ChildItem build -Recurse -File`. Host disk allocation, installed-system size and optional packs were unmeasured.
