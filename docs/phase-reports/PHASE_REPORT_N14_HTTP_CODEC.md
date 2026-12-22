# Phase Report: Clean-Room HTTP/1.0 URL & Message Codec (N14)

Date: 2026-12-22
Branch: `phase/n14-http-codec` (based on `phase/h21-usb-hid-boot`)
Scope: Add a freestanding HTTP/1.0 URL parser, GET request serializer, and zero-copy response header/body parser under `kernel/net/` (automatically excluded when `ZEFITE_COMPONENT_NET=OFF`).

## Objective

Provide a strict, bounds-checked HTTP/1.0 codec on top of Weft OS's existing TCP/DNS stack for future package-repo fetching and diagnostics, with CRLF-injection and `Content-Length` smuggling defenses.

## Changes

- `kernel/include/zefite/net/http.h` and `kernel/net/http.c`:
  - `http_parse_url`: parses `http://host[:port][/path]`, rejects non-`http://` schemes, empty hosts, control/space bytes, invalid ports (`0` or `> 65535`), and oversized paths.
  - `http_build_get_request`: formats `GET <path> HTTP/1.0\r\nHost: <host>[:port]\r\nConnection: close\r\n\r\n` omitting `:80`, rejecting CRLF injection and short buffers (`-ENOSPC`).
  - `http_parse_response`: enforces `\r\n\r\n` within `8192` bytes, validates `HTTP/1.x NNN` (`100..599`), performs case-insensitive `Content-Length` (overflow-safe, conflicting duplicates rejected) and `Transfer-Encoding: chunked` detection, and clamps/validates body length.
- `kernel/include/zefite/net/net.h`: included `zefite/net/http.h`.
- `CMakeLists.txt`: added `kernel/net/http.c` to `ZEFITE_NET_SOURCES`.
- `tests/unit/net/CMakeLists.txt` and `tests/unit/net/test_http.c`: registered `unit_tests_http` (`-Wall -Wextra`).
- `docs/research/RESEARCH_NOTE_HTTP_CLIENT.md`: recorded RFC 9110/9112 references and independent design decision.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http -j8 && ctest --test-dir build/b02 -R unit_tests_http --output-on-failure` | 0 | PASS (1/1, 0.10 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (153/153, 27.05 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,058,912 B SHA-256 `977DB26958DE7C9EB5A784839912080CC9F98CF2FE2389F06A1655CB122184D2`; `BOOTX64.EFI` 699,392 B SHA-256 `DFFFCB3A6867E3E93726FAD8438E3C35EA556CC3CE4102E376AD95A6F837D2D9`; zero warnings in `http.c`) |
| `cmake --build build/knonet --target zefite_kernel zefite_efi -j8` + `nm` | 0 | PASS (`2,226,912` B; zero `http_` symbols when `ZEFITE_COMPONENT_NET=OFF`; non-NET size delta of `+12,288` B reflects R15/H20/H21 additions) |

## Limits

- Codec only; no TCP fetch driver or TLS/HTTPS transport yet.
- Chunked responses are detected (`resp.chunked = true`) without decoding chunk frames.

## Next Step

Push branch stack (`H19 -> N13 -> AU01 -> CI02 -> NT05 -> R15 -> H20 -> H21 -> N14`) for CI QEMU verification, or explicitly authorize `ADR-0138` P1–P4 / `ADR-0137` Stage 2.
