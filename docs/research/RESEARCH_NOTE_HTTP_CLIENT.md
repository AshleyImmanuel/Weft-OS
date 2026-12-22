# Research Note: Clean-Room HTTP/1.0 Message Codec (N14)

- Date: 2026-12-22
- Phase: N14 (`http` URL parser, GET request serializer, and response parser)
- Sources:
  - RFC 9110 (HTTP Semantics: status codes, `Host`, `Content-Length`, case-insensitive field names)
  - RFC 9112 (HTTP/1.1 Message Syntax: start line, CRLF header framing, conflicting `Content-Length` rejection)

## Concepts Used

1. **Request smuggling / CRLF injection defense**: reject control bytes (`<= 0x20`, `0x7F`) in URL host/path and reject conflicting duplicate `Content-Length` headers.
2. **Zero-copy response slicing**: locate `\r\n\r\n` within `HTTP_MAX_HEADER_BYTES` (`8192`), validate `HTTP/1.x NNN`, parse `Content-Length` with overflow check, and return body offset/length directly into the caller's buffer.

## Independent Design Decision for Zefite

Implement an original freestanding HTTP/1.0 codec (`http.h` / `http.c`) under `kernel/net/` (automatically excluded when `ZEFITE_COMPONENT_NET=OFF`). No external HTTP library code copied.
