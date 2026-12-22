#ifndef ZEFITE_NET_HTTP_H
#define ZEFITE_NET_HTTP_H

#include "zefite/types.h"

#define HTTP_DEFAULT_PORT         80U
#define HTTP_HOST_MAX             128U
#define HTTP_PATH_MAX             256U
#define HTTP_MAX_HEADER_BYTES     8192U

typedef struct http_url {
    char     host[HTTP_HOST_MAX];
    uint16_t port;
    char     path[HTTP_PATH_MAX];
} http_url_t;

typedef struct http_response {
    uint16_t status_code;
    bool     has_content_length;
    size_t   content_length;
    bool     chunked;
    size_t   header_end_offset;   /* Byte offset immediately after "\r\n\r\n" */
    size_t   body_offset;
    size_t   body_len;            /* Available body bytes in caller buffer (clamped to Content-Length) */
} http_response_t;

/* Parse an "http://host[:port][/path]" URL with strict control-char rejection. */
int http_parse_url(const char *url, http_url_t *out_url);

/* Serialize an HTTP/1.0 GET request into out_buf with CRLF-injection checks. */
int http_build_get_request(const http_url_t *url,
                           char *out_buf,
                           size_t buf_cap,
                           size_t *out_len);

/* Parse an HTTP/1.x response buffer without copying payload bytes.
 * Returns -EAGAIN when headers are incomplete (missing "\r\n\r\n"),
 * -EBADMSG on malformed status/headers, or -ENODATA when require_complete is
 * true and fewer than Content-Length body bytes are present. */
int http_parse_response(const char *buf,
                        size_t len,
                        bool require_complete,
                        http_response_t *out_resp);

/* Decode an HTTP/1.1 Transfer-Encoding: chunked body (RFC 9112 Section 7.1).
 * Returns EOK on a complete terminating zero-length chunk, -EAGAIN when more
 * input bytes are required, -ENOSPC if out_cap is insufficient, or -EBADMSG
 * on malformed framing or size overflow. */
int http_decode_chunked(const char *src,
                        size_t src_len,
                        char *out_buf,
                        size_t out_cap,
                        size_t *out_len);

#endif /* ZEFITE_NET_HTTP_H */
