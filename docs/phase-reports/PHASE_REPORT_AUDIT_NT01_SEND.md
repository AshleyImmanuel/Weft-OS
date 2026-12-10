# NT01 — TCP stream send-failure accounting

11 December 2026. Starting revision `b07d9e6`. This micro-phase covers established stream data writes through the socket and TCP interfaces. The receive-window work is recorded separately. [Audit finding](../../audit/FINDINGS.md#nt01--confirmed-defect--high)

## Result

Previously, TCP advanced the next sequence number and incremented its counters before IPv4 returned. A failed write could therefore leave a hole in the stream when the caller retried. TCP now reserves a single pending write, calls the network layer with its locks released, and commits the sequence number and counters on success. The socket reports zero accepted bytes on rejection. No payload buffer is allocated for a pending send. [Protocol contract](../adr/ADR-0035-TCP-PROTOCOL-ENGINE-AND-STATE-MACHINE.md#35-local-acceptance-of-stream-writes)

| Check | Result |
|---|---|
| Local rejection | PASS. An oversized write, a down loopback interface and a full interface queue returned `-EMSGSIZE`, `-ENETDOWN` and `-ENOBUFS` respectively. The send sequence and transport, descriptor and global transmit counters retained their original values. The full queue contained only its original entries. |
| Retry and early ACK | PASS. Retry across 32-bit sequence wrap delivered the five-byte payload once. A driver callback delivered the data and its ACK before returning success. The next and acknowledged sequence positions agreed. Two overlapping send attempts returned `-EAGAIN`. |
| Close during rejection | PASS. A callback requested shutdown and closed the descriptor during submission. Another socket obtained a distinct descriptor. The rejected payload consumed zero bytes, and the peer accepted the subsequent FIN at the last committed byte boundary. |
| Builds and tests | PASS. Clean and incremental production binaries matched by SHA-256. The focused TCP and socket targets passed, followed by all 153 registered tests in 7.09 seconds. The clean build retained the existing unused-parameter warning in the image formatter. |
| Boot smoke tests | PASS. Two live USB builds had identical digests. Both QEMU guests read `/etc/version` from the read-only root and preserved the disposable disk digest. VGA initialized at 1280×800, 32 bpp. |

Transport tests used host loopback. QEMU exercised boot. Hardware NICs and multiprocessor stress were untested. This change covers immediate rejection of stream payloads. Sender retransmission after local acceptance, control-segment recovery, independent listener children and initial sequence-number generation remain open. [Regression tests](../../tests/unit/net/test_socket.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01 and QEMU 11.1.93. Each build, test, image and guest command below exited 0. On a fresh checkout configure the host build with `cmake -S . -B build -G Ninja`. Local logs use the prefix `build/nt01-tx-`.

```powershell
cmake -S . -B build/nt01-tx-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt01-tx-clean --clean-first --target zefite_efi zefite_kernel -j 6
cmake --build build -j 8
cmake --build build --target unit_tests_tcp unit_tests_socket -j 8
ctest --test-dir build -R '^unit_tests_(tcp|socket)$' --timeout 15 --output-on-failure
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
| Production EFI | 648,192 | 649,216 | `54F929A9F6F4F956E942DC65826A59708E2C1A7A0A00DB74E33D4C2DB9425A36` |
| Raw kernel | 13,349,740 | 13,349,740 | `9A7D0C33E9731CAC38D5B9947E9FD77AB0F02C4886125116F3E8CF901C8D7B3D` |
| Live USB | 67,108,864 | 67,108,864 | `FE2DE37142917E29A95249D4BE4906B6DF2092AB88CD0A07C46C54464A9538E0` |

Before adding this report, working-tree lengths from `git ls-files` totaled 6,226,978 bytes. Recursive file lengths under `build/` totaled 484,361,781 bytes, including 16,795,369 in the clean build and 189,776 in CMake caches across builds. Separate PDB, DWO and DEBUG files totaled zero bytes. The live USB and `build/b01-failure/oom.img` were the largest artifacts at 67,108,864 logical and host-allocated bytes each. Each guest used a temporary 4 MiB disk. Its host allocation, installed footprint and optional packs were unmeasured.
