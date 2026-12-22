# Phase Report: ARP/ICMP Echo and DNS Wire Self-Test (AR05)

Date: 2026-12-20
Branch: `phase/e04-nt03-nt04-net-expiry`
Scope: Extend the CI-only `ZEFITE_NET_SELFTEST` boot self-test from AR04 (DHCP broadcast exchange) to exercise the post-lease unicast wire path (ARP resolution, ICMP echo, and DNS A query) against QEMU user-mode networking, without changing production behavior.

## Objective

AR04 verified `DISCOVER -> OFFER -> REQUEST -> ACK -> BOUND` over link-scope broadcast, leaving the post-lease routed unicast path and DNS-over-the-wire unverified. AR05 adds ARP/ICMP echo to the slirp gateway (`10.0.2.2`) and a DNS A query for `localhost` to the slirp resolver (`10.0.2.3`) inside the existing `ZEFITE_NET_SELFTEST` build option.

## Design

- `kernel/net/net_wire_selftest.c` (compiled only when `ZEFITE_NET_SELFTEST` is ON):
  - Poll loops use both a 10 s monotonic wall-clock deadline and a bounded iteration cap (`10000000`), with retries on 1 s elapsed time or `2000` iterations so environments with a stubbed PIT still terminate and retry cleanly.
  - `icmp_wire_check(dev)`: sends an ICMP echo request (`id=0x5A17`, `seq=1`, payload `"zefite1"`) to `10.0.2.2` via `icmp_send_echo` (first call misses ARP, emits an ARP request, and returns `-EHOSTUNREACH`; after the reply populates the ARP table, the retry transmits the echo). Succeeds only when `icmp_check_ping_reply` confirms receipt and `arp_table_lookup` resolves `10.0.2.2`.
  - `dns_wire_check(dev)`: binds a UDP listener socket on port `40000`, builds an A query (`xid=0x2E4D`, `"localhost"`), transmits to `10.0.2.3:53` via `udp_send`, parses the response with `dns_parse_response`, and verifies the resolved address equals `127.0.0.1`. Closes the socket on all exit paths.
  - Success marker updated to `[NET_SELFTEST_OK] lease=<ip> icmp=ok dns=ok`.
- `tests/unit/net/test_net_wire_selftest.c`:
  - Initializes the live `eth`, `arp`, `ipv4`, `icmp`, and `udp` registries.
  - Extends the mock NIC transmit handler to answer ARP requests (`arp_build_reply`), ICMP echo requests (`icmp_build_echo_reply`), and DNS A queries (compressed-name response pointing to `127.0.0.1`).
  - Asserts `g_tx_arp_requests >= 1`, `g_tx_icmp_requests == 1`, `g_tx_dns_queries == 1`, single DHCP `REQUEST`, `DHCP_STATE_BOUND`, device lease fields, and cached gateway MAC `SERVER_MAC` for `10.0.2.2`.
- `scripts/test_qemu_usb.ps1`:
  - Tightens `-ExpectNetSelftest` to match `\[NET_SELFTEST_OK\] lease=10\.0\.2\.15 icmp=ok dns=ok`.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_net_wire_selftest` | 0 | PASS (zero warnings) |
| `ctest --test-dir build/b02 -R unit_tests_net_wire_selftest --output-on-failure` | 0 | PASS (1/1, 0.33 s) |
| `ctest --test-dir build/b02 --output-on-failure` | 0 | PASS (147/147, 136.82 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi` + `Get-FileHash -Algorithm SHA256` | 0 | PASS: `zefite_kernel.bin` `5E53F18D42B203732697614990B8E0FC83896D0789EB77AEB68D65B98E0D0F24`, `BOOTX64.EFI` `132FBB9F06F6400ECD7ADF211BDFD366A19C2F1BC5CDF6267C1957AC52019602` (byte-identical to recorded baselines) |
| `cmake --build build/knet --target zefite_kernel zefite_efi` | 0 | PASS (`zefite_kernel.bin` 13644512 B, `BOOTX64.EFI` 683520 B) |
| `./scripts/build_usb_image.ps1 -MkUsbPath build/b02/mkzefite_usb.exe -KernelPath build/knet/zefite_kernel.bin -EfiPath build/knet/BOOTX64.EFI -SkipBuild` | 0 | PASS, deterministic SHA-256 `D92137EA717D22F543C0D113ACB4CC1F20F311953A4E990DC63C97FF30956E70` |
| `./scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -ExpectNetSelftest -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/b02/mkzefite_usb.exe -SkipBuild` | 0 | PASS: serial logged `[NET_SELFTEST_OK] lease=10.0.2.15 icmp=ok dns=ok` (`build/qemu-usb-51a8b022-63c7-46fa-9a3f-2f494701f2dd/serial.log`) and re-verified after tightening the script assertion (`build/qemu-usb-bbf3c148-d9f9-47a6-9ce0-39bb63fec8b1`) |
| GitHub Actions CI | — | NOT RUN: `362e25b` is pushed to `origin/phase/e04-nt03-nt04-net-expiry`, but `gh run list --commit 362e25b586a7e60391e7c3829c8104bdcad0cf21` and `gh run list --branch phase/e04-nt03-nt04-net-expiry` both returned `[]` (exit 0), and `gh pr list --head phase/e04-nt03-nt04-net-expiry --state all` returned `[]` (exit 0). Push triggers target `main` (and `ci.yml` matches `phase-*/**`, not `phase/**`). Latest CI runs on `main` are for AR04 (`de2c193`, runs `50267927052`–`50267927162` and scheduled `50776644551`/`50790035747`/`50791946558`, all `success`). |

## Debug iterations (recorded honestly)

1. Local host test initially hit `g_tx_count < MOCK_TX_CAPACITY` in a loop of repeated ARP requests. `reply_to_arp` passed manual host-endian shifts instead of network-byte-order `net_ipv4(...)`, so the reply advertised `02 02 00 0a` instead of `0a 00 02 02` and `arp_table_insert` cached the wrong IP. Fixed by switching to `net_ipv4(...)` and removing the unused `client_mac` variable.
2. Inspection and rerun caught four additional mock bugs in `test_net_wire_selftest.c`:
   - `reply_to_icmp` read the client IP from request destination offset `14 + 16` instead of source `14 + 12`.
   - `reply_to_dns` copied the Ethernet header with the server MAC as destination instead of `CLIENT_MAC`.
   - `reply_to_dns` read the client UDP port from `udp[2..3]` (destination port 53) instead of `udp[0..1]`, omitted copying `resp` into `out`, and wrote the client IP from `frame[ETH_H + 16]` instead of `frame[ETH_H + 12]`.
   - `reply_to_dns` initialized `qname_len = 12` instead of tracking `qname_end` and subtracting `12`, reading 12 bytes past the DNS question section.
   - Temporary `fprintf` debug traces were removed.
3. After fixing the mock, `unit_tests_net_wire_selftest`, the full 147-test CTest suite, and the live QEMU slirp boot passed on the first run.

## Limits

- The wire path remains self-test-only (`ZEFITE_NET_SELFTEST=OFF` by default); production boots still do not run automatic DHCP acquisition.
- Modern virtio-net MMIO transport (`0x1041`), MSI-X, and TCP-over-the-wire verification remain deferred.
- Physical hardware wire evidence remains owner-gated (Tier 4).

## Files changed

- Modified: `kernel/net/net_wire_selftest.c`, `tests/unit/net/test_net_wire_selftest.c`, `scripts/test_qemu_usb.ps1`, `docs/known-issues.md`, `docs/testing/TEST_STRATEGY.md`
- Added: `docs/phase-reports/PHASE_REPORT_AUDIT_AR05_ICMP_DNS_WIRE.md`
