# NT01 — TCP receive-window accounting

11 December 2026. Starting revision `4c0c604` on `codex/phase-b-boot-init`. This micro-phase fixes cumulative receive acknowledgments and FIN handling at the buffer boundary. NT01 remains open for transmit failure accounting, sender retransmission, listener child ownership and initial sequence numbers. [Audit finding](../../audit/FINDINGS.md#nt01--confirmed-defect--high)

## Change and verification

Previously the receive sequence advanced by the payload length even when only a prefix fit in the ring. Now it advances by the retained byte count. A retry that overlaps the accepted prefix delivers the new suffix to both the ring and the callback. Closing the advertised window prevents further sequence advancement until a read frees space. An in-order FIN consumes one sequence position after its preceding data fits. [Protocol decision](../adr/ADR-0035-TCP-PROTOCOL-ENGINE-AND-STATE-MACHINE.md)

| Check | Result |
|---|---|
| Receive boundary | PASS. The regression filled all but two bytes of the 8 KiB ring and supplied four bytes with FIN across sequence wraparound. The serialized ACK advanced two positions and advertised zero space. A retry while full repeated the same ACK. |
| Reopen and retry | PASS. An application read returned the expected bytes and emitted a full-window update. An early FIN elicited the current ACK. Retrying the original segment delivered just the suffix and consumed FIN once. The callback received the four bytes once in order. The next read after draining the suffix returned EOF. |
| Host tests | PASS. Both TCP and socket targets passed. All 153 registered tests passed in 16.72 seconds. |
| Build and boot | PASS. Clean and incremental kernel and EFI hashes matched. Two USB builds matched. Both QEMU guests read `/etc/version` on the read-only root and preserved the disposable disk digest. VGA also initialized the framebuffer. |

The receive regression feeds the established TCP state machine and decodes its emitted Ethernet, IPv4 and TCP headers on host loopback. It explicitly resubmits the segment. Automatic sender retry, network interoperability and hardware NIC operation were outside the test. The existing production build warning for the unused image formatter parameter remains. [Registered tests](../../tests/unit/net/test_tcp.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Each listed build, test, image and guest command exited 0. Use `cmake -S . -B build -G Ninja` to initialize a fresh host build. Local logs have the prefix `build/nt01-rx-`.

```powershell
cmake -S . -B build/nt01-rx-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt01-rx-clean --target zefite_kernel zefite_efi -j 6
cmake --build build -j 8
ctest --test-dir build -R '^unit_tests_(tcp|socket)$' --output-on-failure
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
| Production EFI | 647,680 | 648,192 | `5AFB0E85359E85EB8FB7650356681CA5E327512682B5C937A4C47C475884E3FB` |
| Raw kernel | 13,349,740 | 13,349,740 | `CBE6EB058751F03A20C792136E05292CD91AF07E53362B71A8203BA76BD9251F` |
| Live USB | 67,108,864 | 67,108,864 | `22603A4719444983C78D2E0E198C3DBF00A37EACE05130E16F51CBA35029951F` |

Before staging the new documents, file lengths from `git ls-files` totaled 6,214,049 bytes. Recursive file lengths under `build/` totaled 467,077,619 bytes, including 16,750,232 in the clean build and 172,522 across CMake cache files. Separate PDB, DWO and DEBUG files totaled zero bytes. The largest artifacts were the live USB and `build/b01-failure/oom.img`, each 67,108,864 logical and host-allocated bytes. Each guest used a disposable 4 MiB disk. Its host allocation, installed footprint and optional packs were unmeasured.
