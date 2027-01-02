# Phase Report: Polled DNS A Resolver & HTTP End-to-End Integration (N19)

Date: 2027-01-03
Branch: `phase/n19-polled-dns-http` (based on `main` `6c4a916`)
Scope: Add a cache-first polled UDP DNS A resolver (`dns_resolver_lookup_polled`), wire `http_client_get_url` through it for hardware NIC RX pumping on DNS cache misses, and record N18 PR #16 CI pass evidence.

## Objective

N18 wired `http_client_get_url` to `dns_resolver_lookup`, which called `socket_recvfrom` without a hardware NIC RX poll callback, so uncached hostnames could not pump frames on single-CPU polled drivers. N19 adds `dns_resolver_lookup_polled` over UDP with bounded timeout/retry/XID/source filtering and connects `http_client_get_url` to it.

## Changes

- `kernel/include/zefite/net/dns.h` and `kernel/net/dns.c`:
  - Added `DNS_DEFAULT_TIMEOUT_MS` (`5000`), `DNS_DEFAULT_MAX_ITERS` (`1000000`), `dns_resolver_poll_fn`, and `dns_resolver_lookup_polled`.
  - Uses cache-first lookup (`dns_cache_lookup`), server selection (`primary_server` else `secondary_server`, `-ENETUNREACH` if unset), stack-local `dns_polled_wait_t` context (cleared synchronously by `udp_socket_close`), ephemeral local port `40000 + (xid & 0x0FFF)`, bounded deadline/iteration/retry loop (`1000 ms` or `2000` iterations), and `dns_cache_insert` on valid response.
  - `dns_polled_rx_callback` reads `dns_header_t` via `kmemcpy` and ignores packets with wrong source IP, non-53 source port, short length, mismatched XID, or missing `QR` flag without aborting the wait.
- `kernel/net/http_client.c`:
  - Stored `timeout_ms` on `tcp_http_ctx_t` and passed `&ctx` as `resolve_ctx` to `default_dns_resolve`, invoking `dns_resolver_lookup_polled` with `tcp_http_poll` and caller bounds.
- `tests/unit/net/test_http_client.c`:
  - Added `test_dns_polled_and_http_get_url` verifying `-ENETUNREACH` with no server, uncached `http_client_get_url("http://polled.zefite.test:8091/e2e")` over loopback UDP DNS (ignoring wrong source port and bad XID replies first) + TCP HTTP/1.0 GET, cache hit on repeat lookup (no second UDP query), and `-ETIMEDOUT` when replies are dropped.
- `docs/phase-reports/PHASE_REPORT_N18_HTTP_DNS_RESOLVE.md`:
  - Recorded PR #16 (`2669e1e`) 14/14 CI pass run IDs and merge commit `6c4a916`.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http_client unit_tests_net_wire_selftest unit_tests_net_services -j8 && ctest --test-dir build/b02 -R "^unit_tests_(http_client|net_wire_selftest|net_services)$" --output-on-failure` | 0 | PASS (3/3, 0.79 s, zero warnings) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,079,040 B SHA-256 `602f4c89df2610df53b2f0b8a9fb651a7ec567335da076789d69debb9c993300`; `BOOTX64.EFI` 714,240 B SHA-256 `9e682e3da5df076e216630eefb178c1b8f7f0108a563ae0fbed3105bef820fb9`) |
| GitHub Actions CI (PR #17 `a4c5be1`) | 0 | PASS (all 14/14 checks green: `53340925450`, `53340925438`, `53340925437`, `53340925430`, `53340925519`, `53340925462`; merged to `main` as `cf0bc68`) |

## Limits

- Live QEMU uncached DNS-to-HTTP probe over slirp (`10.0.2.3:53` -> `10.0.2.100:8080`) is NOT RUN locally (`qemu-system-x86_64` absent).
- Single DNS A record lookup only (no CNAME chaining, secondary server failover, or IPv6 AAAA).

## Files changed

- Modified: `kernel/include/zefite/net/dns.h`, `kernel/net/dns.c`, `kernel/net/http_client.c`, `tests/unit/net/test_http_client.c`, `docs/phase-reports/PHASE_REPORT_N18_HTTP_DNS_RESOLVE.md`
- Added: `docs/phase-reports/PHASE_REPORT_N19_POLLED_DNS_HTTP.md`
