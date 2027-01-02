# Phase Report: Live QEMU HTTP Chunked Wire Probe (N17)

Date: 2026-12-30
Branch: `phase/n17-http-wire-ci` (based on `main` `6aa5cfd`)
Scope: Extend the CI-only `ZEFITE_NET_SELFTEST` wire test and `scripts/test_qemu_usb.ps1` with a QEMU slirp `guestfwd` HTTP/1.1 chunked GET probe over `virtio-net-pci`, `virtio-net-modern`, and `e1000`, and record N16 PR #14 / `main` CI pass evidence.

## Objective

N16 verified `http_client.{h,c}` over host mock transports and loopback IPv4/TCP. N17 adds live QEMU wire verification for `http_client_get_ipv4` across all three hardware PCI NIC models by extending the existing `ZEFITE_NET_SELFTEST` sequence (`DORA -> ARP/ICMP -> DNS -> TCP echo -> HTTP chunked GET`).

## Changes

- `kernel/net/net_wire_selftest.c`:
  - Added `http_wire_check(dev)` invoking `http_client_get_ipv4("http://10.0.2.100:8080/health", NET_SELFTEST_TCP_IP, ...)` with static BSS buffers (`g_http_raw[512]`, `g_http_body[64]`).
  - Asserts HTTP `200`, `chunked == true`, and decoded body `"zefite-http-ok"` (`14` bytes), emitting `[NET_SELFTEST_HTTP_DIAG]` on failure and appending `http=ok` to `[NET_SELFTEST_OK]`.
- `scripts/test_qemu_usb.ps1`:
  - Added a second ephemeral loopback `TcpListener` (`$httpListener`) exposed to the guest at `10.0.2.100:8080` via `chardev=zfhttp` and `guestfwd=tcp:10.0.2.100:8080-chardev:zfhttp` alongside the existing TCP echo `guestfwd` (`10.0.2.100:7777`).
  - Replies once to `GET /health HTTP/1.0\r\n` with `HTTP/1.1 200 OK` and two-chunk `Transfer-Encoding: chunked` body (`7\r\nzefite-\r\n7\r\nhttp-ok\r\n0\r\n\r\n`), disposes sockets in `finally`, logs `http_accepted`/`http_responded` on failure, and checks `http=ok` in `[NET_SELFTEST_OK]`.
- `tests/unit/net/test_net_wire_selftest.c`:
  - Raised `MOCK_TX_CAPACITY` from `32` to `64`, generalized `send_tcp_reply` with `srv_port`, added `10.0.2.100:8080` mock HTTP chunked responder, and asserted `g_tx_http_syn == 1`, `g_tx_http_req == 1`, `g_tx_http_fin == 1`.
- `docs/phase-reports/PHASE_REPORT_N16_HTTP_CLIENT.md`:
  - Recorded PR #14 14/14 CI pass, merge commit `6aa5cfd`, and post-merge `main` 6/6 green workflows.

## Verification

| Command | Exit | Result |
|---|---:|---|
| PowerShell parser check on `scripts/test_qemu_usb.ps1` | 0 | PASS (`test_qemu_usb.ps1 syntax OK`) |
| `cmake --build build/b02 --target unit_tests_net_wire_selftest -j8 && ctest --test-dir build/b02 -R "^unit_tests_net_wire_selftest$" --output-on-failure` | 0 | PASS (1/1, 0.31 s, zero warnings) |
| `cmake --build build/knet --target zefite_kernel zefite_efi -j8` | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,079,680 B SHA-256 `c0a4266b9cf80156a1ba911502ca6b5db89a97ad6531ed4867b42aaa5e062a6c`; `BOOTX64.EFI` 716,800 B SHA-256 `f24483c9f23c89cf978aeb32779735bb5c0e74d0114891430e70ea89ef97e3dd`) |
| GitHub Actions `Live USB Reproducibility & E2E` (PR #15 `fb3d202`) | 0 | PASS (run `52711296384`, 2m41s; all 14/14 PR #15 checks green; merged to `main` as `2c1a41a`) |
| GitHub Actions CI (`main` `2c1a41a`) | 0 | PASS (all 6/6 workflows green: `52712572511`, `52712572713`, `52712572531`, `52712572560`, `52712572693` 2m37s, `52712572667`) |

Observed `[PASS]` lines in both runs `52711296384` and `52712572693`:

- `[PASS] The kernel completed DHCP DISCOVER..BOUND (10.0.2.15), ARP/ICMP echo, DNS A query, TCP echo, and HTTP chunked GET over the emulated virtio-net-pci NIC.`
- `[PASS] The kernel completed DHCP DISCOVER..BOUND (10.0.2.15), ARP/ICMP echo, DNS A query, TCP echo, and HTTP chunked GET over the emulated virtio-net-modern NIC.`
- `[PASS] The kernel completed DHCP DISCOVER..BOUND (10.0.2.15), ARP/ICMP echo, DNS A query, TCP echo, and HTTP chunked GET over the emulated e1000 NIC.`

## Limits

- Live QEMU `guestfwd` HTTP probes run in GitHub Actions (`ubuntu-24.04` QEMU/OVMF) rather than locally (`qemu-system-x86_64` absent on host).
- Plain HTTP/1.0 GET with chunked HTTP/1.1 response over IPv4 TCP only (no TLS/HTTPS or DNS lookup inside `http_client`).

## Files changed

- Modified: `kernel/net/net_wire_selftest.c`, `scripts/test_qemu_usb.ps1`, `tests/unit/net/test_net_wire_selftest.c`, `docs/phase-reports/PHASE_REPORT_N16_HTTP_CLIENT.md`
- Added: `docs/phase-reports/PHASE_REPORT_N17_HTTP_WIRE_CI.md`
