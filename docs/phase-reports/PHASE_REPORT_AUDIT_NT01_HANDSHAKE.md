# NT01 — TCP initial sequence numbers and handshake recovery

13 December 2026. Baseline `9bee44a` on `main`. This micro-phase resolves initial sequence number (ISN) generation and handshake failure/retry recovery under [NT01](../../audit/FINDINGS.md#nt01--confirmed-defect--high).

## Change

- Replaced the fixed sequential `g_iss_counter` (`0x12345678`) with keyed 4-tuple ISN generation (`ISN = M + F(local_ip, local_port, remote_ip, remote_port, secret)`) using `sha256` and `rdtsc` + monotonic clock state (`g_isn_clock`, `g_isn_secret`, `g_isn_epoch`). Re-initializing TCP reseeds the secret and advances the monotonic clock.
- Added state guards and rollback on handshake dispatch failures: `tcp_socket_connect` rejects non-`CLOSED` sockets (`-EISCONN`, `-EALREADY`, `-EBUSY`, `-EINVAL`) and rolls back `SYN_SENT`, peer tuple, sequence state, and auto-resolved `local_ip` if initial `SYN` transmission fails. Single-socket `LISTEN` rolls back to `LISTEN` if initial `SYN-ACK` dispatch fails.
- Hardened `SYN_SENT`, `SYN_RECEIVED`, and `ESTABLISHED` handshake transitions: non-ACK `RST` in `SYN_SENT` and out-of-window `RST` in `SYN_RECEIVED` are ignored; simultaneous open (`SYN` without `ACK` in `SYN_SENT`) transitions to `SYN_RECEIVED`; duplicate `SYN` in `SYN_RECEIVED` resends `SYN-ACK`; invalid `ACK` in `SYN_RECEIVED` emits `RST`; duplicate `SYN-ACK` in `ESTABLISHED` resends `ACK`.
- Added `tcp_socket_retry_handshake` and `tcp_handshake_tick` with `TCP_HANDSHAKE_MAX_RETRIES = 4` to retransmit unacknowledged `SYN`/`SYN-ACK` segments and reclaim expired `SYN_SENT` sockets and listener half-open `pending[]` slots (`-ETIMEDOUT`). [TCP contract](../adr/ADR-0035-TCP-PROTOCOL-ENGINE-AND-STATE-MACHINE.md#36-initial-sequence-numbers-and-handshake-recovery)

## Verification

| Check | Result |
|---|---|
| Keyed 4-tuple ISN | PASS. Distinct 4-tuples produced distinct non-sequential ISNs; re-running `tcp_init()` produced a new ISN for the same 4-tuple; duplicate connect in `SYN_SENT` returned `-EALREADY` and in `ESTABLISHED` returned `-EISCONN`. |
| Connect & listener rollback | PASS. Failing initial `SYN` (`-ENETDOWN`) restored `CLOSED` and cleared peer/sequence state, allowing retry on the same socket. Failing `SYN-ACK` (`-ENOBUFS`) on a single-socket listener restored `LISTEN`. |
| Duplicate & blind-RST recovery | PASS. Blind non-ACK `RST` in `SYN_SENT` left state intact; duplicate `SYN` in `SYN_RECEIVED` resent `SYN-ACK`; duplicate `SYN-ACK` in `ESTABLISHED` resent `ACK` to complete the peer handshake. |
| Half-open retry exhaustion | PASS. Exhausting `TCP_HANDSHAKE_MAX_RETRIES` via `tcp_handshake_tick()` aborted `SYN_SENT`, freed the `backlog = 1` listener child slot, and allowed a subsequent client to connect and accept. |
| Host build & CTest | PASS. Focused `unit_tests_udp`, `unit_tests_tcp`, and `unit_tests_socket` passed (`0.61` s). All `138` registered CTest targets passed in `12.71` s with zero compiler warnings. |
| Production build & boot | PASS. Incremental and clean (`build/nt01-hs-clean`, `-DZEFITE_BUILD_TESTS=OFF`) `BOOTX64.EFI` and `zefite_kernel.bin` matched by SHA-256. Two deterministic USB builds matched (`C2167F3EBDB97D31C1D1938B8CEF242854F8A3AED9C11AA9FAA5CB1C9496AE9D`). Headless and VGA QEMU guests read `/etc/version` from the read-only live root and preserved the disposable disk digest; VGA initialized a 32-bpp framebuffer. |

Tests used host loopback and explicit `tcp_handshake_tick()` stepping. Automatic PIT/timer-driven handshake ticks, physical NICs, and sender data retransmission after local acceptance remain outside this micro-phase; sender data retransmission remains open under `NT01`. [TCP tests](../../tests/unit/net/test_tcp.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake -S . -B build/verify-commit -G Ninja
cmake --build build/verify-commit --target unit_tests_tcp unit_tests_socket unit_tests_udp -j 8
ctest --test-dir build/verify-commit -R '^unit_tests_(tcp|socket|udp)$' --output-on-failure
cmake --build build/verify-commit -j 8
ctest --test-dir build/verify-commit -j 4 --output-on-failure
cmake -S . -B build/nt01-hs-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt01-hs-clean --target zefite_efi zefite_kernel mkzefite_usb -j 8
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild -EfiPath build/nt01-hs-clean/BOOTX64.EFI -KernelPath build/nt01-hs-clean/zefite_kernel.bin -MkUsbPath build/nt01-hs-clean/mkzefite_usb.exe
$env:Path = (Resolve-Path 'build/qemu-runner').Path + ';' + $env:Path
$code = (Resolve-Path 'build/qemu-firmware/edk2-x86_64-code.fd').Path
$vars = (Resolve-Path 'build/qemu-firmware/edk2-i386-vars.fd').Path
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -MkUsbPath build/nt01-hs-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -MkUsbPath build/nt01-hs-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 605,696 | 608,768 | `1B42EF679D61BBB389B3A9151DC3D12DCEE621F6AE2DF10125A04F3ED5E6A6BE` |
| `zefite_kernel.bin` | 13,308,700 | 13,312,796 | `948285848A552D3B8CBD5638124172FF96108D4586AE31D09428B60706913914` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `C2167F3EBDB97D31C1D1938B8CEF242854F8A3AED9C11AA9FAA5CB1C9496AE9D` |

Before adding this report, tracked working-tree files totaled `5,914,806` logical bytes (`git ls-files`) and `build/nt01-hs-clean` totaled `16,888,409` logical bytes.
