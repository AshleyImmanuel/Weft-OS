# Phase Report: TCP Wire Self-Test Leg & Slirp Echo Harness (NT05)

Date: 2026-12-22
Branch: `phase/nt05-tcp-wire-selftest` (based on `phase/ci02-qemu-net-probes`)
Scope: Extend the CI-only `ZEFITE_NET_SELFTEST` boot self-test from AR05 (DHCP, ARP, ICMP echo, DNS A query) to also verify a full TCP 3-way handshake, payload echo, and FIN teardown through the production Ethernet/ARP/IPv4/TCP stack, using QEMU slirp `guestfwd` backed by an ephemeral loopback echo listener in `scripts/test_qemu_usb.ps1`.

## Objective

AR05 left TCP-over-the-wire verification deferred. NT05 adds `tcp_wire_check(dev)` to `ZEFITE_NET_SELFTEST` without modifying production behavior (`ZEFITE_NET_SELFTEST=OFF` by default) or adding any external network dependency.

## Changes

- `kernel/net/net_wire_selftest.c`:
  - Added `tcp_wire_check(dev)`: creates a `tcp_socket_t`, binds port `49200`, connects to `10.0.2.100:7777` (retrying after ARP-miss `-EHOSTUNREACH` rollback while `state == TCP_STATE_CLOSED`), transmits `"zefite-tcp-wire"` (15 bytes), reads and compares the exact echoed payload, closes with `FIN`, and pumps briefly so the peer's `FIN+ACK` drains.
  - Updated success marker to `[NET_SELFTEST_OK] lease=<ip> icmp=ok dns=ok tcp=ok`.
- `tests/unit/net/test_net_wire_selftest.c`:
  - Initialized `tcp_init()`, raised `MOCK_TX_CAPACITY` to `32`, and added `reply_to_tcp` / `send_tcp_reply` answering `SYN`, data echo, and `FIN` using `tcp_build_segment` / `ipv4_build_packet` / `eth_encapsulate`.
  - Asserted `g_tx_tcp_syn == 1`, `g_tx_tcp_data == 1`, and `g_tx_tcp_fin == 1`.
- `scripts/test_qemu_usb.ps1`:
  - When `-ExpectNetSelftest` is set, starts a `[System.Net.Sockets.TcpListener]` on `127.0.0.1:0`, passes `guestfwd=tcp:10.0.2.100:7777-tcp:127.0.0.1:$echoPort` to QEMU slirp, polls/echoes bytes inside the existing loop (50 ms cadence while active), disposes socket resources in `finally`, and tightens the marker check to `\[NET_SELFTEST_OK\] lease=10\.0\.2\.15 icmp=ok dns=ok tcp=ok`.
- `docs/known-issues.md`: updated networking line to note the new TCP wire self-test leg (pending CI QEMU execution).

## Debug Iterations (Recorded Honestly)

1. Initial `unit_tests_net_wire_selftest` run hit `g_tx_count < MOCK_TX_CAPACITY`: `reply_to_tcp` double-swapped `hdr.src_port` and `hdr.seq_num` (`tcp_parse_segment` already converts header fields to host byte order).
2. Second run captured the exact frame trace showing `SYN` -> `ACK` handshake succeeded, then an ACK storm occurred because `reply_to_tcp` passed `len - ETH_H - IP_H` (including 60-byte Ethernet padding zeros) instead of slicing to the IPv4 header `total_length`. Slicing strictly to `ip_total - IP_H` made `unit_tests_net_wire_selftest` and all 149 CTest targets pass on the next run. Temporary diagnostic `fprintf` lines were removed.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_net_wire_selftest -j8 && ctest --test-dir build/b02 -R unit_tests_net_wire_selftest --output-on-failure` | 0 | PASS (1/1, 0.23 s) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (149/149, 37.14 s) |
| `cmake --build build/knet --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,050,752 B SHA-256 `5F3C41E5C7545FD1C1338FB20EADD21F60A6E6CC2E3983E9D2AFD1E8A78DFFC7`; `BOOTX64.EFI` 692,224 B SHA-256 `2B8F42849D1DA34B55B2099B7ADEA933DF54A4C892FE7952F4A37A805CC820E7`; only pre-existing `-Wundef` on `pmm.c:29`) |
| PowerShell `Parser::ParseFile` on `scripts/test_qemu_usb.ps1` | 0 | PASS (`PS1 AST OK`) |
| QEMU slirp `guestfwd` TCP echo boot probe | N/A | BLOCKED / NOT RUN locally (`qemu-system-x86_64` missing on host; executes in CI `live-usb-and-e2e.yml`) |

## Limits

- Live QEMU slirp `guestfwd` execution has not run locally yet (`qemu-system-x86_64` absent); CI will verify the wire exchange on push/PR.
- `ZEFITE_NET_SELFTEST` remains CI-only (`OFF` by default).

## Next Step

Push the stacked branches as a PR to verify H19 (`e1000`), N13 (production auto-DHCP), CI02 (QEMU net probes), and NT05 (TCP wire echo) together in GitHub Actions, or authorize the next single micro-phase (e.g., `ADR-0138` P1–P4 or `ADR-0137` Stage 2).
