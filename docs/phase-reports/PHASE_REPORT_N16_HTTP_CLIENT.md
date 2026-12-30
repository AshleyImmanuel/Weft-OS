# Phase Report: HTTP/1.0-1.1 Client Transport Integration (N16)

Date: 2026-12-30
Branch: `phase/n16-http-client` (based on `main` `d842080`)
Scope: Add a clean-room freestanding HTTP/1.0 GET client (`http_client.{h,c}`) layered over the N14/N15 codecs (`http.{h,c}`), an injectable stream transport interface, and a default IPv4 TCP adapter (`http_client_get_ipv4`).

## Objective

N14 and N15 implemented pure URL parsing, GET serialization, response framing, and chunked transfer-encoding decoding without a transport loop. N16 wires those codecs to an injectable transport contract and Zefite's IPv4 TCP stack so callers can perform bounded, zero-heap HTTP GET requests.

## Changes

- `kernel/include/zefite/net/http_client.h` and `kernel/net/http_client.c`:
  - Added `http_client_transport_t`, `http_client_config_t`, `http_client_result_t`, `http_client_poll_fn`, `HTTP_CLIENT_DEFAULT_TIMEOUT_MS` (`5000`), `HTTP_CLIENT_DEFAULT_MAX_ITERS` (`1000000`), and `HTTP_CLIENT_REQ_BUF_SIZE` (`512`).
  - Implemented `http_client_get_with_transport`: validates inputs and URLs before connecting, sends full requests across partial writes/`-EAGAIN`, stages wire bytes in caller-supplied `cfg->raw_buf`, parses headers incrementally, handles `Content-Length`, `Transfer-Encoding: chunked` (via `http_decode_chunked`), EOF-delimited HTTP/1.0 bodies, and `204`/`304` empty responses, enforces timeout and iteration bounds, and always calls `transport->close` once connected.
  - Implemented `http_client_get_ipv4`: adapts `tcp_socket_create`/`connect`/`send`/`recv`/`close` plus caller `poll_fn` and `timer_get_uptime_ms()` with ARP-miss retry parity to `net_wire_selftest.c`.
- `CMakeLists.txt`: added `kernel/net/http_client.c` to `ZEFITE_NET_SOURCES` (excluded when `ZEFITE_COMPONENT_NET=OFF`).
- `tests/unit/net/CMakeLists.txt` and `tests/unit/net/test_http_client.c`:
  - Registered `unit_tests_http_client` (`-Wall -Wextra`).
  - Verified fragmented `Content-Length` reads/partial sends/`-EAGAIN`/trailing bytes, chunked multi-chunk decoding with extension and trailer, EOF-delimited HTTP/1.0, `204 No Content` with `out_cap == 0`, failure paths (`-EINVAL`, `-ECONNREFUSED`, `-EPIPE`, `-ENODATA`, `-ENOSPC`, `-EBADMSG`, `-ETIMEDOUT`) with exact `close_calls` accounting, and end-to-end `http_client_get_ipv4` over Zefite's real loopback + IPv4 + TCP stack.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http_client -j8 && ctest --test-dir build/b02 -R "^unit_tests_http" --output-on-failure` | 0 | PASS (2/2, 0.43 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (154/154, 43.67 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,074,944 B SHA-256 `591c996d4e40d16776cf138f8545c6c1675fa602900277e62543310228c18593`; `BOOTX64.EFI` 711,680 B SHA-256 `7c942dafa079a93d54316fe8fcaaa062406d2e7612016a8aea29ff8a3aa714dd`) |
| GitHub Actions CI (PR #14 `54c5b4e`) | 0 | PASS (all 14/14 checks green, including `ASan + UBSan` run `52621397526`, `CodeQL` run `52621397136`, and `Live USB Reproducibility & E2E` run `52621397505`; merged to `main` as `6aa5cfd`) |
| GitHub Actions CI (`main` `6aa5cfd`) | 0 | PASS (all 6/6 workflows green: `52621996127`, `52621995997`, `52621996007`, `52621995994`, `52621996024`, `52621996078`) |
| Live QEMU HTTP `guestfwd` probe | N/A | NOT RUN in N16 (`qemu-system-x86_64` absent locally; added to CI in N17) |

## Debug iterations

- Initial `unit_tests_http_client` link failed with undefined `pit_init` from `timer.c`; added the standard 1-line `pit_init` test stub matching the other net tests.
- Initial `test_ipv4_loopback_get` compile used `zefite/drivers/net/loopback.h`; corrected to `zefite/drivers/loopback.h`.

## Limits

- HTTP/1.0 GET over plain IPv4 TCP only (no TLS/HTTPS, DNS lookup inside client, redirects, POST, or streaming body callbacks).
- Caller supplies `raw_buf` and `out_body`; responses larger than `raw_cap` return `-ENOSPC`.
- Live QEMU `guestfwd` HTTP verification is NOT RUN on this host (tested over real loopback + IPv4 + TCP in host tests).

## Files changed

- Added: `kernel/include/zefite/net/http_client.h`, `kernel/net/http_client.c`, `tests/unit/net/test_http_client.c`, `docs/phase-reports/PHASE_REPORT_N16_HTTP_CLIENT.md`
- Modified: `CMakeLists.txt`, `tests/unit/net/CMakeLists.txt`
