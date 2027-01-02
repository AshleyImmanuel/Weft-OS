#ifndef ZEFITE_NET_HTTP_CLIENT_H
#define ZEFITE_NET_HTTP_CLIENT_H

#include "zefite/net/http.h"
#include "zefite/types.h"

#define HTTP_CLIENT_DEFAULT_TIMEOUT_MS 5000U
#define HTTP_CLIENT_DEFAULT_MAX_ITERS  1000000U
#define HTTP_CLIENT_REQ_BUF_SIZE       512U

typedef void (*http_client_poll_fn)(void *poll_ctx);

typedef int (*http_client_resolve_fn)(void *resolve_ctx, const char *hostname, uint32_t *out_ip);

typedef struct http_client_transport {
    void *ctx;
    int (*connect)(void *ctx, uint32_t remote_ip, uint16_t port, uint32_t timeout_ms);
    int (*send)(void *ctx, const uint8_t *buf, size_t len, size_t *out_sent);
    int (*recv)(void *ctx, uint8_t *buf, size_t cap, size_t *out_recvd, bool *out_eof);
    void (*close)(void *ctx);
    uint64_t (*now_ms)(void *ctx);
    http_client_poll_fn poll;
} http_client_transport_t;

typedef struct http_client_config {
    uint32_t timeout_ms;
    uint32_t max_iters;
    uint8_t *raw_buf;
    size_t   raw_cap;
} http_client_config_t;

typedef struct http_client_result {
    uint16_t status_code;
    size_t   body_len;
    size_t   raw_bytes;
    bool     chunked;
    bool     has_content_length;
    size_t   content_length;
} http_client_result_t;

/* Execute an HTTP/1.0 GET request over an injectable stream transport.
 * Caller supplies both cfg->raw_buf (staging for headers + wire body) and
 * out_body (destination for decoded/copied body bytes).
 * Always calls transport->close once transport->connect has succeeded. */
int http_client_get_with_transport(const char *url,
                                   uint32_t remote_ip,
                                   const http_client_transport_t *transport,
                                   const http_client_config_t *cfg,
                                   uint8_t *out_body,
                                   size_t out_cap,
                                   http_client_result_t *out_result);

/* Parse a strict dotted-quad IPv4 literal ("a.b.c.d", no leading zeros or
 * trailing characters) into network byte order (net_ipv4(a, b, c, d)). */
int http_client_parse_ipv4_literal(const char *host, uint32_t *out_ip);

/* Execute an HTTP/1.0 GET request over an injectable stream transport,
 * resolving URL hostnames via resolve_fn unless host is an IPv4 literal. */
int http_client_get_resolved(const char *url,
                             http_client_resolve_fn resolve_fn,
                             void *resolve_ctx,
                             const http_client_transport_t *transport,
                             const http_client_config_t *cfg,
                             uint8_t *out_body,
                             size_t out_cap,
                             http_client_result_t *out_result);

/* Execute an HTTP/1.0 GET request over Zefite's IPv4 TCP stack.
 * poll_fn is invoked between retries/reads to pump hardware NIC frames. */
int http_client_get_ipv4(const char *url,
                         uint32_t remote_ip,
                         const http_client_config_t *cfg,
                         http_client_poll_fn poll_fn,
                         void *poll_ctx,
                         uint8_t *out_body,
                         size_t out_cap,
                         http_client_result_t *out_result);

/* Execute an HTTP/1.0 GET request over Zefite's IPv4 TCP stack, parsing
 * IPv4 literal hosts directly or resolving hostnames via the default DNS
 * resolver. */
int http_client_get_url(const char *url,
                        const http_client_config_t *cfg,
                        http_client_poll_fn poll_fn,
                        void *poll_ctx,
                        uint8_t *out_body,
                        size_t out_cap,
                        http_client_result_t *out_result);

#endif /* ZEFITE_NET_HTTP_CLIENT_H */
