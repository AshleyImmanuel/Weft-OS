# Phase Report: Secondary DNS Server Failover (N20)

Date: 2027-01-03
Branch: `phase/n20-dns-failover` (based on `main` `cf0bc68`)
Scope: Add primary-to-secondary DNS server failover to `dns_resolver_lookup_polled` and record N19 PR #17 CI pass evidence.

## Objective

N19 added `dns_resolver_lookup_polled`, but it only queried `primary_server ? primary_server : secondary_server`. N20 splits out `dns_polled_query_server` so timeouts (`-ETIMEDOUT`) and transient server errors (`-EIO`, e.g., `SERVFAIL`/`REFUSED`/`NOTIMP`) fail over to `secondary_server`, while authoritative negative answers (`-ENOENT` NXDOMAIN) stop immediately.

## Changes

- `kernel/net/dns.c`:
  - Extracted `dns_polled_query_server` for a single UDP DNS A query attempt.
  - Updated `dns_resolver_lookup_polled` to build a deduplicated `[primary, secondary]` list (skipping zeros and duplicate secondary), split `timeout_ms` and `max_iters` evenly across configured servers (clamped to >= 1), cache successful answers, and only fail over on `-ETIMEDOUT` or `-EIO`.
- `tests/unit/net/test_http_client.c`:
  - Extended `mock_dns_server_ctx_t` with `lo_dev`, `server_ip`, and `rcode`, plus `send_mock_udp_from` so secondary server replies arrive on the wire with the true `127.0.0.2` IPv4 source address and valid UDP checksum (avoiding `ipv4_send_packet` rewriting `src_ip` to `lo0`'s `127.0.0.1`).
  - Added `test_dns_secondary_failover` verifying primary timeout failover, primary `SERVFAIL` (`-EIO`) failover, authoritative `NXDOMAIN` (`-ENOENT`) immediate stop, and duplicate `primary == secondary` deduplication.
- `docs/phase-reports/PHASE_REPORT_N19_POLLED_DNS_HTTP.md`:
  - Recorded PR #17 (`a4c5be1`) 14/14 CI pass run IDs and merge commit `cf0bc68`.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http_client unit_tests_net_wire_selftest unit_tests_net_services -j8 && ctest --test-dir build/b02 -R "^unit_tests_(http_client|net_wire_selftest|net_services)$" --output-on-failure` (pre-test-fix) | 1 | FAIL (`test_dns_secondary_failover` caught `ipv4_send_packet` rewriting mock reply `src_ip` to `127.0.0.1`) |
| `cmake --build build/b02 --target unit_tests_http_client -j8 && ctest --test-dir build/b02 -R "^unit_tests_http_client$" --output-on-failure` | 0 | PASS (1/1, 0.34 s, zero warnings) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,079,040 B SHA-256 `6fb4c5b8130f8d240d0a8bc60833e871b98a497005df999c6e095b628dc18af3`; `BOOTX64.EFI` 714,752 B SHA-256 `e56dce0a70594fcf8b1785593e1ecf4a08eaa33d9b3525abe2d53a2f74a7d7ce`) |
| GitHub Actions CI (PR) | PENDING | Will run after push and PR creation |

## Limits

- Only `dns_resolver_lookup_polled` implements secondary failover; legacy blocking `dns_resolver_lookup` is unchanged.
- `CNAME` chasing and `AAAA` IPv6 resolution remain deferred.
- Live QEMU DNS failover probe is NOT RUN locally (`qemu-system-x86_64` absent).

## Files changed

- Modified: `kernel/net/dns.c`, `tests/unit/net/test_http_client.c`, `docs/phase-reports/PHASE_REPORT_N19_POLLED_DNS_HTTP.md`
- Added: `docs/phase-reports/PHASE_REPORT_N20_DNS_FAILOVER.md`
