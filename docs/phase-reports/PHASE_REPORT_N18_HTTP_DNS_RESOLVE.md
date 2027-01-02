# Phase Report: HTTP Client Hostname Resolution & IPv4 Literal Parser (N18)

Date: 2027-01-02
Branch: `phase/n18-http-dns-resolve` (based on `main` `2c1a41a`)
Scope: Add strict dotted-quad IPv4 literal parsing, injectable resolver integration, and default DNS-backed URL fetching to `http_client.{h,c}`, and record N17 PR #15 / `main` CI pass evidence.

## Objective

N16 and N17 required callers to pre-resolve every URL host into `remote_ip` before invoking `http_client_get_ipv4`. N18 parses IPv4 literals directly and resolves hostnames through an injectable callback or Zefite's default DNS resolver before opening the TCP connection.

## Changes

- `kernel/include/zefite/net/http_client.h`:
  - Added `http_client_resolve_fn`, `http_client_parse_ipv4_literal`, `http_client_get_resolved`, and `http_client_get_url`.
- `kernel/net/http_client.c`:
  - Implemented strict `http_client_parse_ipv4_literal` (four decimal octets `0..255`, rejects empty strings, leading zeros, trailing characters, whitespace, and overflow) returning `net_ipv4(a, b, c, d)`.
  - Extracted shared `http_client_validate_args`, `http_client_get_parsed`, and `init_tcp_transport` helpers so URL parsing executes once per call and `transport->close` semantics stay unchanged.
  - Implemented `http_client_get_resolved` (bypasses `resolve_fn` for IPv4 literals, rejects `NULL` resolver or `0.0.0.0` result before `connect`).
  - Implemented `http_client_get_url` backed by `default_dns_resolve` (`dns_get_default_resolver()` + `dns_resolver_lookup`).
- `tests/unit/net/test_http_client.c`:
  - Added `test_ipv4_literal_and_resolved` covering valid/boundary/invalid IPv4 literals, resolver bypass, hostname forwarding, resolver failure, zero-IP rejection, `NULL` resolver rejection, and malformed URL short-circuit.
  - Added `test_ipv4_loopback_get_url` exercising `http_client_get_url` over real loopback + IPv4 + TCP for both a DNS-cached hostname (`loop.zefite.test`) and an IPv4 literal (`127.0.0.1`).
- `docs/phase-reports/PHASE_REPORT_N17_HTTP_WIRE_CI.md` and `docs/known-issues.md`:
  - Recorded N17 PR #15 (`fb3d202`, 14/14 checks green, merged as `2c1a41a`) and post-merge `main` 6/6 green workflow run IDs (`52712572511`, `52712572713`, `52712572531`, `52712572560`, `52712572693`, `52712572667`) plus observed `[PASS]` lines.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http_client unit_tests_http unit_tests_net_wire_selftest -j8 && ctest --test-dir build/b02 -R "^unit_tests_(http|http_client|net_wire_selftest)$" --output-on-failure` | 0 | PASS (3/3, 1.09 s, zero warnings) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,074,944 B SHA-256 `a7cad3403836ab03eed3aa47e0dd84e5efcfead22e2048cdae7ca78d8d77e6b8`; `BOOTX64.EFI` 712,704 B SHA-256 `9c81eb1e9ac2fc0f0c2d19c2adadef2463175ad4e16c8552cccc05532703d8c8`) |
| GitHub Actions CI (PR #16 `2669e1e`) | 0 | PASS (all 14/14 checks green: `53337656751`, `53337656792`, `53337656763`, `53337656865`, `53337656785`, `53337656854`; merged to `main` as `6c4a916`) |

## Limits

- `dns_resolver_lookup` calls `socket_recvfrom` without a hardware NIC RX poll callback; cache misses require an active RX path or caller-supplied `resolve_fn`.
- Host loopback test exercises `dns_cache_insert` hits; live QEMU uncached DNS-to-HTTP probe is NOT RUN in N18 (`qemu-system-x86_64` absent locally).
- Plain HTTP/1.0 GET over IPv4 TCP only (no IPv6 literals, TLS/HTTPS, redirects, or POST).

## Files changed

- Modified: `kernel/include/zefite/net/http_client.h`, `kernel/net/http_client.c`, `tests/unit/net/test_http_client.c`, `docs/phase-reports/PHASE_REPORT_N17_HTTP_WIRE_CI.md`, `docs/known-issues.md`
- Added: `docs/phase-reports/PHASE_REPORT_N18_HTTP_DNS_RESOLVE.md`
