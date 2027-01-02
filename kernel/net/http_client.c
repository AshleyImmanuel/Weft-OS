#include "zefite/net/http_client.h"

#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/net/arp.h"
#include "zefite/net/dns.h"
#include "zefite/net/tcp.h"
#include "zefite/timer.h"

#define HTTP_CLIENT_RETRY_ITERS 2000U

static bool deadline_expired(const http_client_transport_t *t,
                             bool has_deadline,
                             uint64_t deadline_ms) {
    if (!has_deadline || !t->now_ms) {
        return false;
    }
    return t->now_ms(t->ctx) >= deadline_ms;
}

static int send_all(const http_client_transport_t *t,
                    const uint8_t *data,
                    size_t len,
                    bool has_deadline,
                    uint64_t deadline_ms,
                    uint32_t max_iters) {
    size_t offset = 0U;
    uint32_t iters = 0U;

    while (offset < len) {
        if (iters >= max_iters || deadline_expired(t, has_deadline, deadline_ms)) {
            return -ETIMEDOUT;
        }
        size_t sent = 0U;
        int rc = t->send(t->ctx, data + offset, len - offset, &sent);
        if (rc == EOK) {
            if (sent > len - offset) {
                return -EIO;
            }
            if (sent > 0U) {
                offset += sent;
                continue;
            }
            if (t->poll) {
                t->poll(t->ctx);
            }
            iters++;
            continue;
        }
        if (rc == -EAGAIN) {
            if (t->poll) {
                t->poll(t->ctx);
            }
            iters++;
            continue;
        }
        return rc;
    }
    return EOK;
}

int http_client_parse_ipv4_literal(const char *host, uint32_t *out_ip) {
    if (!host || !out_ip || host[0] == '\0') {
        return -EINVAL;
    }

    uint8_t octets[4];
    size_t idx = 0U;

    for (size_t part = 0U; part < 4U; part++) {
        if (host[idx] < '0' || host[idx] > '9') {
            return -EINVAL;
        }
        uint32_t val = 0U;
        size_t digits = 0U;
        bool leading_zero = (host[idx] == '0');
        while (host[idx] >= '0' && host[idx] <= '9') {
            if (digits > 0U && leading_zero) {
                return -EINVAL;
            }
            val = val * 10U + (uint32_t)(host[idx] - '0');
            if (val > 255U) {
                return -EINVAL;
            }
            idx++;
            digits++;
        }
        octets[part] = (uint8_t)val;

        if (part < 3U) {
            if (host[idx] != '.') {
                return -EINVAL;
            }
            idx++;
        } else if (host[idx] != '\0') {
            return -EINVAL;
        }
    }

    *out_ip = net_ipv4(octets[0], octets[1], octets[2], octets[3]);
    return EOK;
}

static int http_client_get_parsed(const http_url_t *parsed,
                                  uint32_t remote_ip,
                                  const http_client_transport_t *transport,
                                  const http_client_config_t *cfg,
                                  uint8_t *out_body,
                                  size_t out_cap,
                                  http_client_result_t *out_result) {
    char req_buf[HTTP_CLIENT_REQ_BUF_SIZE];
    size_t req_len = 0U;
    int rc = http_build_get_request(parsed, req_buf, sizeof(req_buf), &req_len);
    if (rc != EOK) {
        return rc;
    }

    uint32_t timeout_ms = (cfg->timeout_ms > 0U) ? cfg->timeout_ms : HTTP_CLIENT_DEFAULT_TIMEOUT_MS;
    uint32_t max_iters = (cfg->max_iters > 0U) ? cfg->max_iters : HTTP_CLIENT_DEFAULT_MAX_ITERS;

    rc = transport->connect(transport->ctx, remote_ip, parsed->port, timeout_ms);
    if (rc != EOK) {
        return rc;
    }

    bool has_deadline = (transport->now_ms != NULL);
    uint64_t deadline_ms = has_deadline ? (transport->now_ms(transport->ctx) + timeout_ms) : 0ULL;

    rc = send_all(transport, (const uint8_t *)req_buf, req_len,
                  has_deadline, deadline_ms, max_iters);
    if (rc != EOK) {
        goto cleanup;
    }

    size_t raw_len = 0U;
    bool eof = false;
    bool headers_parsed = false;
    http_response_t resp;
    kmemset(&resp, 0, sizeof(resp));

    uint32_t iters = 0U;
    while (!eof) {
        if (raw_len >= cfg->raw_cap) {
            rc = -ENOSPC;
            goto cleanup;
        }
        if (iters >= max_iters || deadline_expired(transport, has_deadline, deadline_ms)) {
            rc = -ETIMEDOUT;
            goto cleanup;
        }

        size_t got = 0U;
        bool got_eof = false;
        rc = transport->recv(transport->ctx, cfg->raw_buf + raw_len,
                             cfg->raw_cap - raw_len, &got, &got_eof);
        if (rc == EOK) {
            if (got > cfg->raw_cap - raw_len) {
                rc = -EIO;
                goto cleanup;
            }
            raw_len += got;
            if (got_eof) {
                eof = true;
            } else if (got == 0U) {
                if (transport->poll) {
                    transport->poll(transport->ctx);
                }
                iters++;
                continue;
            }
        } else if (rc == -EAGAIN) {
            if (transport->poll) {
                transport->poll(transport->ctx);
            }
            iters++;
            continue;
        } else {
            goto cleanup;
        }

        if (!headers_parsed && raw_len > 0U) {
            int prc = http_parse_response((const char *)cfg->raw_buf, raw_len, false, &resp);
            if (prc == EOK) {
                headers_parsed = true;
            } else if (prc != -EAGAIN) {
                rc = prc;
                goto cleanup;
            }
        }

        if (headers_parsed) {
            size_t wire_body = raw_len - resp.body_offset;
            if (resp.status_code == 204U || resp.status_code == 304U) {
                break;
            }
            if (resp.chunked) {
                size_t decoded = 0U;
                int drc = http_decode_chunked((const char *)(cfg->raw_buf + resp.body_offset),
                                              wire_body,
                                              (char *)out_body,
                                              out_cap,
                                              &decoded);
                if (drc == EOK) {
                    out_result->status_code = resp.status_code;
                    out_result->body_len = decoded;
                    out_result->raw_bytes = raw_len;
                    out_result->chunked = true;
                    out_result->has_content_length = resp.has_content_length;
                    out_result->content_length = resp.content_length;
                    rc = EOK;
                    goto cleanup;
                }
                if (drc != -EAGAIN) {
                    rc = drc;
                    goto cleanup;
                }
            } else if (resp.has_content_length && wire_body >= resp.content_length) {
                break;
            }
        }
    }

    if (!headers_parsed) {
        rc = (raw_len == 0U) ? -ENODATA : http_parse_response((const char *)cfg->raw_buf,
                                                              raw_len, false, &resp);
        if (rc == -EAGAIN) {
            rc = -ENODATA;
        }
        goto cleanup;
    }

    out_result->status_code = resp.status_code;
    out_result->raw_bytes = raw_len;
    out_result->chunked = resp.chunked;
    out_result->has_content_length = resp.has_content_length;
    out_result->content_length = resp.content_length;

    if (resp.status_code == 204U || resp.status_code == 304U) {
        out_result->body_len = 0U;
        rc = EOK;
        goto cleanup;
    }

    size_t wire_body = raw_len - resp.body_offset;
    if (resp.chunked) {
        size_t decoded = 0U;
        int drc = http_decode_chunked((const char *)(cfg->raw_buf + resp.body_offset),
                                      wire_body,
                                      (char *)out_body,
                                      out_cap,
                                      &decoded);
        if (drc != EOK) {
            rc = (drc == -EAGAIN) ? -ENODATA : drc;
            goto cleanup;
        }
        out_result->body_len = decoded;
        rc = EOK;
        goto cleanup;
    }

    if (resp.has_content_length) {
        if (wire_body < resp.content_length) {
            rc = -ENODATA;
            goto cleanup;
        }
        wire_body = resp.content_length;
    }

    if (wire_body > out_cap) {
        rc = -ENOSPC;
        goto cleanup;
    }
    if (wire_body > 0U) {
        kmemcpy(out_body, cfg->raw_buf + resp.body_offset, wire_body);
    }
    out_result->body_len = wire_body;
    rc = EOK;

cleanup:
    transport->close(transport->ctx);
    return rc;
}

static int http_client_validate_args(const char *url,
                                     const http_client_transport_t *transport,
                                     const http_client_config_t *cfg,
                                     const uint8_t *out_body,
                                     size_t out_cap,
                                     http_client_result_t *out_result) {
    if (!url || !transport || !cfg || !out_result ||
        !transport->connect || !transport->send || !transport->recv ||
        !transport->close || !cfg->raw_buf || cfg->raw_cap == 0U ||
        (out_cap > 0U && !out_body)) {
        return -EINVAL;
    }
    kmemset(out_result, 0, sizeof(*out_result));
    return EOK;
}

int http_client_get_with_transport(const char *url,
                                   uint32_t remote_ip,
                                   const http_client_transport_t *transport,
                                   const http_client_config_t *cfg,
                                   uint8_t *out_body,
                                   size_t out_cap,
                                   http_client_result_t *out_result) {
    int rc = http_client_validate_args(url, transport, cfg, out_body, out_cap, out_result);
    if (rc != EOK) {
        return rc;
    }

    http_url_t parsed;
    rc = http_parse_url(url, &parsed);
    if (rc != EOK) {
        return rc;
    }

    return http_client_get_parsed(&parsed, remote_ip, transport, cfg,
                                  out_body, out_cap, out_result);
}

int http_client_get_resolved(const char *url,
                             http_client_resolve_fn resolve_fn,
                             void *resolve_ctx,
                             const http_client_transport_t *transport,
                             const http_client_config_t *cfg,
                             uint8_t *out_body,
                             size_t out_cap,
                             http_client_result_t *out_result) {
    int rc = http_client_validate_args(url, transport, cfg, out_body, out_cap, out_result);
    if (rc != EOK) {
        return rc;
    }

    http_url_t parsed;
    rc = http_parse_url(url, &parsed);
    if (rc != EOK) {
        return rc;
    }

    uint32_t remote_ip = 0U;
    if (http_client_parse_ipv4_literal(parsed.host, &remote_ip) != EOK) {
        if (!resolve_fn) {
            return -EINVAL;
        }
        rc = resolve_fn(resolve_ctx, parsed.host, &remote_ip);
        if (rc != EOK) {
            return rc;
        }
        if (remote_ip == 0U) {
            return -ENOENT;
        }
    }

    return http_client_get_parsed(&parsed, remote_ip, transport, cfg,
                                  out_body, out_cap, out_result);
}

typedef struct tcp_http_ctx {
    tcp_socket_t       *sock;
    http_client_poll_fn poll_fn;
    void               *poll_ctx;
    uint32_t            timeout_ms;
    uint32_t            max_iters;
} tcp_http_ctx_t;

static void tcp_http_poll(void *vctx) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    if (ctx && ctx->poll_fn) {
        ctx->poll_fn(ctx->poll_ctx);
    }
}

static uint64_t tcp_http_now_ms(void *vctx) {
    (void)vctx;
    return timer_get_uptime_ms();
}

static int tcp_http_connect(void *vctx, uint32_t remote_ip, uint16_t port, uint32_t timeout_ms) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    int rc = tcp_socket_create(&ctx->sock);
    if (rc != EOK || !ctx->sock) {
        ctx->sock = NULL;
        return (rc != EOK) ? rc : -EIO;
    }

    uint64_t deadline = timer_get_uptime_ms() + timeout_ms;
    uint64_t last_send_ms = 0ULL;
    uint32_t iters_since_send = 0U;
    bool attempted = false;
    uint32_t max_iters = (ctx->max_iters > 0U) ? ctx->max_iters : HTTP_CLIENT_DEFAULT_MAX_ITERS;

    for (uint32_t iter = 0U; iter < max_iters; iter++) {
        uint64_t now = timer_get_uptime_ms();
        if (now >= deadline) {
            break;
        }
        tcp_http_poll(ctx);
        iters_since_send++;

        if (ctx->sock->state == TCP_STATE_ESTABLISHED) {
            return EOK;
        }
        if (ctx->sock->state == TCP_STATE_CLOSED) {
            if (!attempted || (now - last_send_ms) >= 1000ULL ||
                iters_since_send >= HTTP_CLIENT_RETRY_ITERS) {
                (void)tcp_socket_connect(ctx->sock, remote_ip, port);
                last_send_ms = now;
                iters_since_send = 0U;
                attempted = true;
            }
        }
    }

    (void)tcp_socket_close(ctx->sock);
    ctx->sock = NULL;
    return -ETIMEDOUT;
}

static int tcp_http_send(void *vctx, const uint8_t *buf, size_t len, size_t *out_sent) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    size_t chunk = len;
    const size_t max_seg = NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN;
    if (chunk > max_seg) {
        chunk = max_seg;
    }
    int rc = tcp_socket_send(ctx->sock, buf, chunk);
    if (rc == EOK) {
        *out_sent = chunk;
        return EOK;
    }
    return rc;
}

static int tcp_http_recv(void *vctx, uint8_t *buf, size_t cap, size_t *out_recvd, bool *out_eof) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    size_t got = 0U;
    *out_recvd = 0U;
    *out_eof = false;
    int rc = tcp_socket_recv(ctx->sock, buf, cap, &got);
    if (rc == EOK) {
        *out_recvd = got;
        if (got == 0U) {
            *out_eof = true;
        }
        return EOK;
    }
    return rc;
}

static void tcp_http_close(void *vctx) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    if (ctx && ctx->sock) {
        (void)tcp_socket_close(ctx->sock);
        ctx->sock = NULL;
    }
}

static void init_tcp_transport(tcp_http_ctx_t *ctx,
                               http_client_transport_t *t,
                               const http_client_config_t *cfg,
                               http_client_poll_fn poll_fn,
                               void *poll_ctx) {
    kmemset(ctx, 0, sizeof(*ctx));
    ctx->poll_fn = poll_fn;
    ctx->poll_ctx = poll_ctx;
    ctx->timeout_ms = cfg->timeout_ms;
    ctx->max_iters = cfg->max_iters;

    t->ctx = ctx;
    t->connect = tcp_http_connect;
    t->send = tcp_http_send;
    t->recv = tcp_http_recv;
    t->close = tcp_http_close;
    t->now_ms = tcp_http_now_ms;
    t->poll = tcp_http_poll;
}

static int default_dns_resolve(void *vctx, const char *hostname, uint32_t *out_ip) {
    tcp_http_ctx_t *ctx = (tcp_http_ctx_t *)vctx;
    dns_resolver_t *res = dns_get_default_resolver();
    if (!res) {
        return -ENETUNREACH;
    }
    uint32_t timeout_ms = ctx ? ctx->timeout_ms : HTTP_CLIENT_DEFAULT_TIMEOUT_MS;
    uint32_t max_iters = ctx ? ctx->max_iters : HTTP_CLIENT_DEFAULT_MAX_ITERS;
    return dns_resolver_lookup_polled(res, hostname, timeout_ms, max_iters,
                                      tcp_http_poll, ctx, out_ip);
}

int http_client_get_ipv4(const char *url,
                         uint32_t remote_ip,
                         const http_client_config_t *cfg,
                         http_client_poll_fn poll_fn,
                         void *poll_ctx,
                         uint8_t *out_body,
                         size_t out_cap,
                         http_client_result_t *out_result) {
    if (!cfg) {
        return -EINVAL;
    }
    tcp_http_ctx_t ctx;
    http_client_transport_t t;
    init_tcp_transport(&ctx, &t, cfg, poll_fn, poll_ctx);

    return http_client_get_with_transport(url, remote_ip, &t, cfg,
                                          out_body, out_cap, out_result);
}

int http_client_get_url(const char *url,
                        const http_client_config_t *cfg,
                        http_client_poll_fn poll_fn,
                        void *poll_ctx,
                        uint8_t *out_body,
                        size_t out_cap,
                        http_client_result_t *out_result) {
    if (!cfg) {
        return -EINVAL;
    }
    tcp_http_ctx_t ctx;
    http_client_transport_t t;
    init_tcp_transport(&ctx, &t, cfg, poll_fn, poll_ctx);

    return http_client_get_resolved(url, default_dns_resolve, &ctx, &t, cfg,
                                    out_body, out_cap, out_result);
}
