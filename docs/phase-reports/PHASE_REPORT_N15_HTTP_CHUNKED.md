# Phase Report: HTTP/1.1 Chunked Transfer-Encoding Decoder (N15)

Date: 2026-12-22
Branch: `phase/n15-http-chunked` (based on `phase/n14-http-codec`)
Scope: Add strict RFC 9112 Section 7.1 `http_decode_chunked` decoding to `kernel/net/http.c` with overflow-safe hex chunk sizes, extension skipping, trailer consumption, and exact bounds checks.

## Objective

N14 detected `Transfer-Encoding: chunked` headers without decoding chunked payloads. N15 completes the HTTP codec layer so chunked responses can be decoded safely into caller-provided buffers.

## Changes

- `kernel/include/zefite/net/http.h` and `kernel/net/http.c`:
  - Added `parse_hex_size` (rejects empty/non-hex input with `-EBADMSG`, overflow with `-EOVERFLOW`).
  - Added `http_decode_chunked(src, src_len, out_buf, out_cap, out_len)` supporting multi-chunk payloads, chunk extensions (`;ext`), optional trailer lines, and empty (`0\r\n\r\n`) bodies; returns `-EAGAIN` on truncated input or missing terminator, `-ENOSPC` if `out_cap` is too small, and `-EBADMSG` on missing trailing `\r\n`.
- `tests/unit/net/test_http.c`: added `test_chunked_decoding` covering multi-chunk + extension + trailer, empty body, truncated payload, missing terminating CRLF, short output buffer, invalid hex, malformed chunk terminator, and hex overflow.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_http -j8 && ctest --test-dir build/b02 -R unit_tests_http --output-on-failure` | 0 | PASS (1/1, 0.10 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (153/153, 22.12 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` SHA-256 `FD3A1F23DA6823D9E2D873267AD331120C64F9B4A2095F5A0D0DCF471068245A`; `BOOTX64.EFI` SHA-256 `39085474E6FA67A09E279FA356A5676BD16FEEA941983343EE6000F49D50B79E`; zero warnings in `http.c`) |

## Limits

- Pure decoder; callers supply complete buffered response bodies or retry on `-EAGAIN`.
- Trailer header fields are skipped rather than parsed.

## Next Step

Rebase the branch stack (`e99d641..HEAD`) onto `origin/main` (`2a56663`) so PR #6 becomes mergeable and triggers all 6 GitHub Actions workflows including the live QEMU probes for H19, N13, and NT05.
