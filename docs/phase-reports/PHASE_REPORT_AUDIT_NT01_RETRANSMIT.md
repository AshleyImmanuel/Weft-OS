# NT01 — TCP sender data and FIN retransmission

13 December 2026. Baseline `add03f2` on `main`. This micro-phase completes sender data and `FIN` retransmission after local acceptance, resolving [NT01](../../audit/FINDINGS.md#nt01--confirmed-defect--high).

## Change

- Added a bounded static circular unacknowledged send buffer (`tx_buf[TCP_TX_BUFFER_SIZE]`, `8192` bytes per socket) plus `tx_head`, `tx_tail`, `tx_count`, `tx_fin_pending`, and `tx_retries` in `tcp_socket_t`, and `retransmitted_segments` in `tcp_stats_t` (zero dynamic heap allocation per [ADR-0035](../adr/ADR-0035-TCP-PROTOCOL-ENGINE-AND-STATE-MACHINE.md#35-local-acceptance-of-stream-writes)).
- `tcp_socket_send` checks segment capacity (`NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN`) and unacknowledged buffer space (`TCP_TX_BUFFER_SIZE - sock->tx_count`, returning `-ENOBUFS`) before dispatch. On `EOK`, it advances `snd_nxt` and appends only bytes not already acknowledged synchronously during driver dispatch (`pending.ack`). Failed dispatch commits nothing.
- Cumulative ACKs in `tcp_process_segment` advance `tx_tail` / `snd_una`, decrement `tx_count`, clear `tx_fin_pending` when `ack == snd_nxt`, and reset `tx_retries` across 32-bit sequence wraparound.
- Added `tcp_socket_retransmit` and `tcp_retransmit_tick` (`TCP_DATA_MAX_RETRIES = 4`) to retransmit the oldest unacknowledged span at `snd_una` (bounded by `mss` and `snd_wnd`, using 1-byte zero-window probing when `snd_wnd == 0`) or a pending `FIN`, and abort exhausted connections with `-ETIMEDOUT`.

## Verification

| Check | Result |
|---|---|
| Coalesced data retransmit | PASS. Dropped two consecutive writes (`"PART1-"` and `"PART2"`), verified `tx_count == 11`, retransmitted via `tcp_retransmit_tick()`, delivered all 11 bytes once to peer, and verified ACK cleared `tx_count == 0`, `snd_una == snd_nxt`, and `tx_retries == 0`. |
| Partial ACK & wraparound | PASS. Positioned sequence at `UINT32_MAX - 2`, delivered `"ABCD"` and dropped `"EFGH"`, verified ACK for `"ABCD"` left `tx_count == 4` and reset `tx_retries`, retransmitted `"EFGH"` across wraparound, and verified cumulative ACK + 8-byte receive. |
| Lost `FIN` recovery | PASS. Dropped `FIN` in `FIN_WAIT_1`, retransmitted via `tcp_retransmit_tick()`, verified peer transition to `CLOSE_WAIT` and local transition to `FIN_WAIT_2` with `tx_fin_pending == false`. |
| Retry exhaustion | PASS. Exhausted `TCP_DATA_MAX_RETRIES` retries on unacknowledged data and verified `-ETIMEDOUT` and transition to `TCP_STATE_CLOSED` with `tx_count == 0`. |
| Host build & CTest | PASS. Focused `unit_tests_udp`, `unit_tests_tcp`, and `unit_tests_socket` passed (`0.39` s). All `138` registered CTest targets passed in `12.98` s with zero compiler warnings. |
| Production build & boot | PASS. Incremental and clean (`build/nt01-rtx-clean`, `-DZEFITE_BUILD_TESTS=OFF`) `BOOTX64.EFI` and `zefite_kernel.bin` matched by SHA-256. Two deterministic USB builds matched (`B893E390FB392F582250FDA5A2C9238864250F48B9EE4735A85B337B86CB334C`). Headless and VGA QEMU guests read `/etc/version` from the read-only live root and preserved the disposable disk digest; VGA initialized a 32-bpp framebuffer. |

Tests used host loopback and explicit `tcp_retransmit_tick()` stepping. Automatic PIT/timer-driven RTO scheduling and physical NICs were outside this micro-phase. [TCP tests](../../tests/unit/net/test_tcp.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake -S . -B build/verify-commit -G Ninja
cmake --build build/verify-commit --target unit_tests_tcp unit_tests_socket unit_tests_udp -j 8
ctest --test-dir build/verify-commit -R '^unit_tests_(tcp|socket|udp)$' --output-on-failure
cmake --build build/verify-commit -j 8
ctest --test-dir build/verify-commit -j 4 --output-on-failure
cmake -S . -B build/nt01-rtx-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt01-rtx-clean --target zefite_efi zefite_kernel mkzefite_usb -j 8
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild -EfiPath build/nt01-rtx-clean/BOOTX64.EFI -KernelPath build/nt01-rtx-clean/zefite_kernel.bin -MkUsbPath build/nt01-rtx-clean/mkzefite_usb.exe
$env:Path = (Resolve-Path 'build/qemu-runner').Path + ';' + $env:Path
$code = (Resolve-Path 'build/qemu-firmware/edk2-x86_64-code.fd').Path
$vars = (Resolve-Path 'build/qemu-firmware/edk2-i386-vars.fd').Path
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -MkUsbPath build/nt01-rtx-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -MkUsbPath build/nt01-rtx-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 608,768 | 610,304 | `D2937AB4D96656D154A09FA3AD0E9C0D90FB1E7998FE2AB708127792866F1836` |
| `zefite_kernel.bin` | 13,312,796 | 13,574,940 | `9961B4793C84929058AE5DFF55BF092B71E791DCEEE0054C88C3920677FDA171` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `B893E390FB392F582250FDA5A2C9238864250F48B9EE4735A85B337B86CB334C` |

`zefite_kernel.bin` grew by `262,144` bytes (`32 * 8192` static `tx_buf` array in `g_tcp_sockets`). Before adding this report, tracked working-tree files totaled `5,933,583` logical bytes (`git ls-files`) and `build/nt01-rtx-clean` totaled `17,155,928` logical bytes.
