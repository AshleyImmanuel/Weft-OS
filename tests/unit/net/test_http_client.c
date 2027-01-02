#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/device.h"
#include "zefite/drivers/loopback.h"
#include "zefite/errno.h"
#include "zefite/net/dns.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/http_client.h"
#include "zefite/net/icmp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/tcp.h"
#include "zefite/net/udp.h"

void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

typedef struct mock_http_ctx {
    const uint8_t *resp_data;
    size_t         resp_len;
    size_t         resp_pos;
    size_t         max_recv_chunk;
    size_t         max_send_chunk;
    bool           send_eagain_once;
    bool           recv_eagain_once;
    bool           skip_eof;
    int            connect_rc;
    int            send_rc;
    int            recv_rc;
    uint32_t       connect_calls;
    uint32_t       close_calls;
    uint32_t       connected_ip;
    uint16_t       connected_port;
    char           sent_buf[512];
    size_t         sent_len;
    uint64_t       fake_ms;
    uint64_t       ms_per_poll;
} mock_http_ctx_t;

static int mock_connect(void *vctx, uint32_t remote_ip, uint16_t port, uint32_t timeout_ms) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    (void)timeout_ms;
    ctx->connect_calls++;
    ctx->connected_ip = remote_ip;
    ctx->connected_port = port;
    return ctx->connect_rc;
}

static int mock_send(void *vctx, const uint8_t *buf, size_t len, size_t *out_sent) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    if (ctx->send_rc != EOK) {
        return ctx->send_rc;
    }
    if (ctx->send_eagain_once) {
        ctx->send_eagain_once = false;
        return -EAGAIN;
    }
    size_t n = len;
    if (ctx->max_send_chunk > 0U && n > ctx->max_send_chunk) {
        n = ctx->max_send_chunk;
    }
    TEST_ASSERT(ctx->sent_len + n < sizeof(ctx->sent_buf));
    memcpy(ctx->sent_buf + ctx->sent_len, buf, n);
    ctx->sent_len += n;
    ctx->sent_buf[ctx->sent_len] = '\0';
    *out_sent = n;
    return EOK;
}

static int mock_recv(void *vctx, uint8_t *buf, size_t cap, size_t *out_recvd, bool *out_eof) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    *out_recvd = 0U;
    *out_eof = false;
    if (ctx->recv_rc != EOK) {
        return ctx->recv_rc;
    }
    if (ctx->recv_eagain_once) {
        ctx->recv_eagain_once = false;
        return -EAGAIN;
    }
    if (ctx->resp_pos >= ctx->resp_len) {
        if (ctx->skip_eof) {
            return -EAGAIN;
        }
        *out_eof = true;
        return EOK;
    }
    size_t n = ctx->resp_len - ctx->resp_pos;
    if (n > cap) {
        n = cap;
    }
    if (ctx->max_recv_chunk > 0U && n > ctx->max_recv_chunk) {
        n = ctx->max_recv_chunk;
    }
    memcpy(buf, ctx->resp_data + ctx->resp_pos, n);
    ctx->resp_pos += n;
    *out_recvd = n;
    return EOK;
}

static void mock_close(void *vctx) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    ctx->close_calls++;
}

static uint64_t mock_now_ms(void *vctx) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    return ctx->fake_ms;
}

static void mock_poll(void *vctx) {
    mock_http_ctx_t *ctx = (mock_http_ctx_t *)vctx;
    ctx->fake_ms += ctx->ms_per_poll;
}

static http_client_transport_t make_transport(mock_http_ctx_t *ctx) {
    http_client_transport_t t;
    t.ctx = ctx;
    t.connect = mock_connect;
    t.send = mock_send;
    t.recv = mock_recv;
    t.close = mock_close;
    t.now_ms = mock_now_ms;
    t.poll = mock_poll;
    return t;
}

static void test_content_length_fragmented(void) {
    const char *wire =
        "HTTP/1.1 200 OK\r\n"
        "Content-Length: 11\r\n"
        "Content-Type: text/plain\r\n\r\n"
        "hello worldTRAILING";
    mock_http_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)wire;
    ctx.resp_len = strlen(wire);
    ctx.max_send_chunk = 7U;
    ctx.max_recv_chunk = 3U;
    ctx.send_eagain_once = true;
    ctx.recv_eagain_once = true;
    ctx.skip_eof = true; /* Must complete as soon as Content-Length bytes arrive. */

    http_client_transport_t t = make_transport(&ctx);
    uint8_t raw[256];
    uint8_t body[64];
    http_client_config_t cfg = { 1000U, 200U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_with_transport("http://10.0.2.100:8080/index.txt",
                                            0x6402000AU, &t, &cfg,
                                            body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ctx.connected_ip == 0x6402000AU);
    TEST_ASSERT(ctx.connected_port == 8080U);
    TEST_ASSERT(ctx.close_calls == 1U);
    TEST_ASSERT(strcmp(ctx.sent_buf,
                       "GET /index.txt HTTP/1.0\r\nHost: 10.0.2.100:8080\r\nConnection: close\r\n\r\n") == 0);
    TEST_ASSERT(res.status_code == 200U);
    TEST_ASSERT(res.has_content_length && res.content_length == 11U);
    TEST_ASSERT(!res.chunked);
    TEST_ASSERT(res.body_len == 11U);
    TEST_ASSERT(memcmp(body, "hello world", 11U) == 0);
}

static void test_chunked_response(void) {
    const char *wire =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n\r\n"
        "6;ext=1\r\nzefite\r\n"
        "3\r\n-os\r\n"
        "0\r\nX-End: yes\r\n\r\n";
    mock_http_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)wire;
    ctx.resp_len = strlen(wire);
    ctx.max_recv_chunk = 5U;
    ctx.skip_eof = true; /* Must complete on terminating zero chunk. */

    http_client_transport_t t = make_transport(&ctx);
    uint8_t raw[256];
    uint8_t body[64];
    http_client_config_t cfg = { 1000U, 200U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_with_transport("http://example.local/pkg",
                                            0x01020304U, &t, &cfg,
                                            body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ctx.close_calls == 1U);
    TEST_ASSERT(res.status_code == 200U);
    TEST_ASSERT(res.chunked);
    TEST_ASSERT(res.body_len == 9U);
    TEST_ASSERT(memcmp(body, "zefite-os", 9U) == 0);
}

static void test_eof_delimited_and_no_content(void) {
    const char *eof_wire = "HTTP/1.0 200 OK\r\n\r\nplain-eof";
    mock_http_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)eof_wire;
    ctx.resp_len = strlen(eof_wire);

    http_client_transport_t t = make_transport(&ctx);
    uint8_t raw[128];
    uint8_t body[64];
    http_client_config_t cfg = { 1000U, 50U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_with_transport("http://example.local/raw",
                                            0x01020304U, &t, &cfg,
                                            body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ctx.close_calls == 1U);
    TEST_ASSERT(res.body_len == 9U);
    TEST_ASSERT(memcmp(body, "plain-eof", 9U) == 0);

    const char *nocontent_wire = "HTTP/1.1 204 No Content\r\n\r\n";
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)nocontent_wire;
    ctx.resp_len = strlen(nocontent_wire);
    ctx.skip_eof = true;
    t = make_transport(&ctx);
    rc = http_client_get_with_transport("http://example.local/empty",
                                        0x01020304U, &t, &cfg,
                                        body, 0U, &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ctx.close_calls == 1U);
    TEST_ASSERT(res.status_code == 204U);
    TEST_ASSERT(res.body_len == 0U);
}

static void test_error_paths(void) {
    mock_http_ctx_t ctx;
    http_client_transport_t t;
    uint8_t raw[128];
    uint8_t body[4];
    http_client_config_t cfg = { 100U, 20U, raw, sizeof(raw) };
    http_client_result_t res;

    /* Invalid args & CRLF URL rejected before connect. */
    memset(&ctx, 0, sizeof(ctx));
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport(NULL, 0, &t, &cfg, body, sizeof(body), &res) == -EINVAL);
    TEST_ASSERT(http_client_get_with_transport("http://bad\r\nhost/", 0, &t, &cfg, body, sizeof(body), &res) == -EINVAL);
    TEST_ASSERT(ctx.connect_calls == 0U);
    TEST_ASSERT(ctx.close_calls == 0U);

    /* Connect failure does not call close. */
    memset(&ctx, 0, sizeof(ctx));
    ctx.connect_rc = -ECONNREFUSED;
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -ECONNREFUSED);
    TEST_ASSERT(ctx.close_calls == 0U);

    /* Send failure closes once. */
    memset(&ctx, 0, sizeof(ctx));
    ctx.send_rc = -EPIPE;
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -EPIPE);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Truncated Content-Length body returns -ENODATA. */
    const char *trunc_cl = "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc";
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)trunc_cl;
    ctx.resp_len = strlen(trunc_cl);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -ENODATA);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Body buffer smaller than Content-Length returns -ENOSPC. */
    const char *big_cl = "HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\n12345678";
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)big_cl;
    ctx.resp_len = strlen(big_cl);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -ENOSPC);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Truncated chunked body returns -ENODATA. */
    const char *trunc_chk = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n";
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)trunc_chk;
    ctx.resp_len = strlen(trunc_chk);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -ENODATA);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Malformed chunked body returns -EBADMSG. */
    const char *bad_chk = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\nab\r\n";
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)bad_chk;
    ctx.resp_len = strlen(bad_chk);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -EBADMSG);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Timeout waiting for headers returns -ETIMEDOUT. */
    memset(&ctx, 0, sizeof(ctx));
    ctx.skip_eof = true;
    ctx.ms_per_poll = 50U;
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &cfg, body, sizeof(body), &res) == -ETIMEDOUT);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Raw buffer too small returns -ENOSPC. */
    http_client_config_t tiny_cfg = { 100U, 20U, raw, 8U };
    memset(&ctx, 0, sizeof(ctx));
    ctx.resp_data = (const uint8_t *)big_cl;
    ctx.resp_len = strlen(big_cl);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_with_transport("http://example.local/", 0, &t, &tiny_cfg, body, sizeof(body), &res) == -ENOSPC);
    TEST_ASSERT(ctx.close_calls == 1U);
}

typedef struct loopback_server_ctx {
    net_device_t *lo_dev;
    tcp_socket_t *server;
    bool          responded;
    char          req_seen[256];
    size_t        req_len;
} loopback_server_ctx_t;

static void loopback_server_poll(void *vctx) {
    loopback_server_ctx_t *ctx = (loopback_server_ctx_t *)vctx;
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0U;

    while (ctx->lo_dev->net_ops->receive(ctx->lo_dev, frame, sizeof(frame), &frame_len) == EOK &&
           frame_len > 0U) {
        (void)eth_dispatch_frame(eth_get_default_registry(), ctx->lo_dev, frame, frame_len);
        frame_len = 0U;
    }

    if (!ctx->responded && ctx->server->state == TCP_STATE_ESTABLISHED) {
        uint8_t tmp[128];
        size_t got = 0U;
        if (tcp_socket_recv(ctx->server, tmp, sizeof(tmp), &got) == EOK && got > 0U) {
            if (ctx->req_len + got < sizeof(ctx->req_seen)) {
                memcpy(ctx->req_seen + ctx->req_len, tmp, got);
                ctx->req_len += got;
                ctx->req_seen[ctx->req_len] = '\0';
            }
            if (strstr(ctx->req_seen, "\r\n\r\n") != NULL) {
                static const char resp[] =
                    "HTTP/1.0 200 OK\r\nContent-Length: 13\r\n\r\nloopback-http";
                TEST_ASSERT(tcp_socket_send(ctx->server, resp, sizeof(resp) - 1U) == EOK);
                ctx->responded = true;
            }
        }
    }
}

static void test_ipv4_loopback_get(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    tcp_socket_t *server = NULL;
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8088U) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);

    loopback_server_ctx_t sctx;
    memset(&sctx, 0, sizeof(sctx));
    sctx.lo_dev = &lo_dev;
    sctx.server = server;

    uint8_t raw[512];
    uint8_t body[64];
    http_client_config_t cfg = { 5000U, 2000U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_ipv4("http://127.0.0.1:8088/hello",
                                  net_ipv4(127, 0, 0, 1),
                                  &cfg,
                                  loopback_server_poll,
                                  &sctx,
                                  body,
                                  sizeof(body),
                                  &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sctx.responded);
    TEST_ASSERT(strcmp(sctx.req_seen,
                       "GET /hello HTTP/1.0\r\nHost: 127.0.0.1:8088\r\nConnection: close\r\n\r\n") == 0);
    TEST_ASSERT(res.status_code == 200U);
    TEST_ASSERT(res.has_content_length && res.content_length == 13U);
    TEST_ASSERT(res.body_len == 13U);
    TEST_ASSERT(memcmp(body, "loopback-http", 13U) == 0);

    (void)tcp_socket_close(server);
}

typedef struct mock_resolve_ctx {
    uint32_t calls;
    char     last_host[HTTP_HOST_MAX];
    int      rc;
    uint32_t ip;
} mock_resolve_ctx_t;

static int mock_resolve(void *vctx, const char *hostname, uint32_t *out_ip) {
    mock_resolve_ctx_t *rctx = (mock_resolve_ctx_t *)vctx;
    rctx->calls++;
    strncpy(rctx->last_host, hostname, sizeof(rctx->last_host) - 1U);
    rctx->last_host[sizeof(rctx->last_host) - 1U] = '\0';
    if (rctx->rc != EOK) {
        return rctx->rc;
    }
    *out_ip = rctx->ip;
    return EOK;
}

static void test_ipv4_literal_and_resolved(void) {
    uint32_t ip = 0U;
    TEST_ASSERT(http_client_parse_ipv4_literal("0.0.0.0", &ip) == EOK);
    TEST_ASSERT(ip == net_ipv4(0, 0, 0, 0));
    TEST_ASSERT(http_client_parse_ipv4_literal("127.0.0.1", &ip) == EOK);
    TEST_ASSERT(ip == net_ipv4(127, 0, 0, 1));
    TEST_ASSERT(http_client_parse_ipv4_literal("10.0.2.100", &ip) == EOK);
    TEST_ASSERT(ip == net_ipv4(10, 0, 2, 100));
    TEST_ASSERT(http_client_parse_ipv4_literal("255.255.255.255", &ip) == EOK);
    TEST_ASSERT(ip == net_ipv4(255, 255, 255, 255));

    static const char *const bad_ips[] = {
        "",
        "localhost",
        "256.0.0.1",
        "1.2.3",
        "1.2.3.4.5",
        "01.2.3.4",
        "1.02.3.4",
        "1.2.3.4a",
        "1..2.3",
        "1.2.3. 4",
        ".1.2.3.4",
        "1.2.3.4.",
        "999.999.999.999",
    };
    TEST_ASSERT(http_client_parse_ipv4_literal(NULL, &ip) == -EINVAL);
    TEST_ASSERT(http_client_parse_ipv4_literal("127.0.0.1", NULL) == -EINVAL);
    for (size_t i = 0U; i < sizeof(bad_ips) / sizeof(bad_ips[0]); i++) {
        TEST_ASSERT(http_client_parse_ipv4_literal(bad_ips[i], &ip) == -EINVAL);
    }

    static const char ok_resp[] = "HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok";
    uint8_t raw[128];
    uint8_t body[16];
    http_client_config_t cfg = { 1000U, 100U, raw, sizeof(raw) };
    http_client_result_t res;
    mock_http_ctx_t ctx;
    mock_resolve_ctx_t rctx;
    http_client_transport_t t;

    /* IPv4 literal bypasses resolver entirely. */
    memset(&ctx, 0, sizeof(ctx));
    memset(&rctx, 0, sizeof(rctx));
    ctx.resp_data = (const uint8_t *)ok_resp;
    ctx.resp_len = strlen(ok_resp);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("http://10.0.2.100:8080/ping",
                                         mock_resolve, &rctx, &t, &cfg,
                                         body, sizeof(body), &res) == EOK);
    TEST_ASSERT(rctx.calls == 0U);
    TEST_ASSERT(ctx.connect_calls == 1U);
    TEST_ASSERT(ctx.connected_ip == net_ipv4(10, 0, 2, 100));
    TEST_ASSERT(ctx.connected_port == 8080U);
    TEST_ASSERT(ctx.close_calls == 1U);
    TEST_ASSERT(res.status_code == 200U && res.body_len == 2U);
    TEST_ASSERT(memcmp(body, "ok", 2U) == 0);

    /* Hostname invokes resolver and connects to returned IP. */
    memset(&ctx, 0, sizeof(ctx));
    memset(&rctx, 0, sizeof(rctx));
    ctx.resp_data = (const uint8_t *)ok_resp;
    ctx.resp_len = strlen(ok_resp);
    rctx.ip = net_ipv4(10, 0, 2, 55);
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("http://api.zefite.local/status",
                                         mock_resolve, &rctx, &t, &cfg,
                                         body, sizeof(body), &res) == EOK);
    TEST_ASSERT(rctx.calls == 1U);
    TEST_ASSERT(strcmp(rctx.last_host, "api.zefite.local") == 0);
    TEST_ASSERT(ctx.connect_calls == 1U);
    TEST_ASSERT(ctx.connected_ip == net_ipv4(10, 0, 2, 55));
    TEST_ASSERT(ctx.connected_port == 80U);
    TEST_ASSERT(ctx.close_calls == 1U);

    /* Resolver error aborts before connect. */
    memset(&ctx, 0, sizeof(ctx));
    memset(&rctx, 0, sizeof(rctx));
    rctx.rc = -ENOENT;
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("http://missing.local/",
                                         mock_resolve, &rctx, &t, &cfg,
                                         body, sizeof(body), &res) == -ENOENT);
    TEST_ASSERT(rctx.calls == 1U);
    TEST_ASSERT(ctx.connect_calls == 0U);
    TEST_ASSERT(ctx.close_calls == 0U);

    /* Zero IP from resolver aborts with -ENOENT before connect. */
    memset(&ctx, 0, sizeof(ctx));
    memset(&rctx, 0, sizeof(rctx));
    rctx.ip = 0U;
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("http://zero.local/",
                                         mock_resolve, &rctx, &t, &cfg,
                                         body, sizeof(body), &res) == -ENOENT);
    TEST_ASSERT(ctx.connect_calls == 0U);

    /* NULL resolver rejects hostname before connect. */
    memset(&ctx, 0, sizeof(ctx));
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("http://example.local/",
                                         NULL, NULL, &t, &cfg,
                                         body, sizeof(body), &res) == -EINVAL);
    TEST_ASSERT(ctx.connect_calls == 0U);

    /* Invalid URL fails before resolver is called. */
    memset(&ctx, 0, sizeof(ctx));
    memset(&rctx, 0, sizeof(rctx));
    t = make_transport(&ctx);
    TEST_ASSERT(http_client_get_resolved("https://example.local/",
                                         mock_resolve, &rctx, &t, &cfg,
                                         body, sizeof(body), &res) == -EINVAL);
    TEST_ASSERT(rctx.calls == 0U);
    TEST_ASSERT(ctx.connect_calls == 0U);
}

static void test_ipv4_loopback_get_url(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    dns_resolver_t *dns = dns_get_default_resolver();
    dns_resolver_init(dns);
    TEST_ASSERT(dns_cache_insert(&dns->cache, "loop.zefite.test",
                                 net_ipv4(127, 0, 0, 1), 60U) == EOK);

    tcp_socket_t *server = NULL;
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8089U) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);

    loopback_server_ctx_t sctx;
    memset(&sctx, 0, sizeof(sctx));
    sctx.lo_dev = &lo_dev;
    sctx.server = server;

    uint8_t raw[512];
    uint8_t body[64];
    http_client_config_t cfg = { 5000U, 2000U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_url("http://loop.zefite.test:8089/cached",
                                 &cfg, loopback_server_poll, &sctx,
                                 body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sctx.responded);
    TEST_ASSERT(strcmp(sctx.req_seen,
                       "GET /cached HTTP/1.0\r\nHost: loop.zefite.test:8089\r\nConnection: close\r\n\r\n") == 0);
    TEST_ASSERT(res.status_code == 200U && res.body_len == 13U);
    TEST_ASSERT(memcmp(body, "loopback-http", 13U) == 0);

    (void)tcp_socket_close(server);

    /* Literal IPv4 URL works without DNS entry. */
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8090U) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);
    memset(&sctx, 0, sizeof(sctx));
    sctx.lo_dev = &lo_dev;
    sctx.server = server;

    rc = http_client_get_url("http://127.0.0.1:8090/lit",
                             &cfg, loopback_server_poll, &sctx,
                             body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sctx.responded);
    TEST_ASSERT(res.status_code == 200U && res.body_len == 13U);
    TEST_ASSERT(memcmp(body, "loopback-http", 13U) == 0);

    (void)tcp_socket_close(server);
}

typedef struct mock_dns_server_ctx {
    net_device_t *lo_dev;
    uint32_t      queries_seen;
    uint32_t      server_ip;
    uint32_t      answer_ip;
    uint16_t      rcode;
    bool          send_bad_xid_first;
    bool          send_wrong_port_first;
    bool          drop_all;
} mock_dns_server_ctx_t;

static int send_mock_udp_from(net_device_t *lo_dev,
                              uint32_t src_ip,
                              uint32_t dst_ip,
                              uint16_t src_port,
                              uint16_t dst_port,
                              const void *payload,
                              size_t len) {
    if (!lo_dev) {
        return udp_send(src_ip, dst_ip, src_port, dst_port, payload, len);
    }
    net_pkt_t udp_pkt;
    int rc = udp_build_packet(&udp_pkt, src_ip, dst_ip, src_port, dst_port, payload, len);
    if (rc != EOK) {
        return rc;
    }
    net_pkt_t ip_pkt;
    rc = ipv4_build_packet(&ip_pkt, src_ip, dst_ip, IP_PROTO_UDP, IPV4_DEFAULT_TTL,
                           udp_pkt.data, udp_pkt.length);
    if (rc != EOK) {
        return rc;
    }
    net_pkt_t eth_pkt;
    rc = eth_encapsulate(&eth_pkt, lo_dev->mac.addr, lo_dev->mac.addr,
                         ETHERTYPE_IPV4, ip_pkt.data, ip_pkt.length);
    if (rc != EOK) {
        return rc;
    }
    return lo_dev->net_ops->transmit(lo_dev, eth_pkt.data, eth_pkt.length);
}

static int build_dns_rcode_reply(uint16_t xid,
                                 uint16_t rcode,
                                 const uint8_t *query,
                                 size_t query_len,
                                 uint8_t *out,
                                 size_t out_cap,
                                 size_t *out_len) {
    if (query_len < sizeof(dns_header_t) || query_len > out_cap) {
        return -EINVAL;
    }
    memcpy(out, query, query_len);
    dns_header_t hdr;
    memcpy(&hdr, out, sizeof(hdr));
    hdr.id = net_htons(xid);
    hdr.flags = net_htons((uint16_t)(DNS_FLAG_QR | DNS_FLAG_RD | DNS_FLAG_RA | (rcode & DNS_RCODE_MASK)));
    hdr.qdcount = net_htons(1U);
    hdr.ancount = 0U;
    hdr.nscount = 0U;
    hdr.arcount = 0U;
    memcpy(out, &hdr, sizeof(hdr));
    *out_len = query_len;
    return EOK;
}

static int build_dns_a_reply(uint16_t xid,
                             const uint8_t *query,
                             size_t query_len,
                             uint32_t answer_ip,
                             uint8_t *out,
                             size_t out_cap,
                             size_t *out_len) {
    if (query_len < sizeof(dns_header_t) || query_len + 16U > out_cap) {
        return -EINVAL;
    }
    memcpy(out, query, query_len);
    dns_header_t hdr;
    memcpy(&hdr, out, sizeof(hdr));
    hdr.id = net_htons(xid);
    hdr.flags = net_htons(DNS_FLAG_QR | DNS_FLAG_RD | DNS_FLAG_RA);
    hdr.qdcount = net_htons(1U);
    hdr.ancount = net_htons(1U);
    hdr.nscount = 0U;
    hdr.arcount = 0U;
    memcpy(out, &hdr, sizeof(hdr));

    size_t off = query_len;
    out[off++] = 0xC0U;
    out[off++] = 0x0CU;
    out[off++] = 0x00U; out[off++] = 0x01U; /* TYPE A */
    out[off++] = 0x00U; out[off++] = 0x01U; /* CLASS IN */
    out[off++] = 0x00U; out[off++] = 0x00U; out[off++] = 0x00U; out[off++] = 0x3CU; /* TTL 60 */
    out[off++] = 0x00U; out[off++] = 0x04U; /* RDLENGTH 4 */
    memcpy(out + off, &answer_ip, 4U);
    off += 4U;
    *out_len = off;
    return EOK;
}

static int mock_dns_rx_cb(udp_socket_t *sock,
                          uint32_t src_ip,
                          uint16_t src_port,
                          const void *payload,
                          size_t len,
                          void *arg) {
    (void)sock;
    mock_dns_server_ctx_t *dctx = (mock_dns_server_ctx_t *)arg;
    if (!dctx || len < sizeof(dns_header_t)) {
        return -EINVAL;
    }
    dctx->queries_seen++;
    if (dctx->drop_all) {
        return EOK;
    }
    dns_header_t qhdr;
    memcpy(&qhdr, payload, sizeof(qhdr));
    uint16_t xid = net_ntohs(qhdr.id);
    uint32_t reply_src = dctx->server_ip ? dctx->server_ip : net_ipv4(127, 0, 0, 1);
    uint8_t reply[256];
    size_t reply_len = 0U;

    if (dctx->rcode != DNS_RCODE_OK) {
        TEST_ASSERT(build_dns_rcode_reply(xid, dctx->rcode, payload, len,
                                          reply, sizeof(reply), &reply_len) == EOK);
        return send_mock_udp_from(dctx->lo_dev, reply_src, src_ip, DNS_PORT, src_port, reply, reply_len);
    }

    if (dctx->send_wrong_port_first) {
        dctx->send_wrong_port_first = false;
        TEST_ASSERT(build_dns_a_reply(xid, payload, len, net_ipv4(10, 9, 9, 9),
                                      reply, sizeof(reply), &reply_len) == EOK);
        (void)send_mock_udp_from(dctx->lo_dev, reply_src, src_ip, 5353U, src_port, reply, reply_len);
    }
    if (dctx->send_bad_xid_first) {
        dctx->send_bad_xid_first = false;
        TEST_ASSERT(build_dns_a_reply((uint16_t)(xid ^ 0x1234U), payload, len,
                                      net_ipv4(10, 8, 8, 8), reply, sizeof(reply), &reply_len) == EOK);
        (void)send_mock_udp_from(dctx->lo_dev, reply_src, src_ip, DNS_PORT, src_port, reply, reply_len);
    }
    TEST_ASSERT(build_dns_a_reply(xid, payload, len, dctx->answer_ip,
                                  reply, sizeof(reply), &reply_len) == EOK);
    return send_mock_udp_from(dctx->lo_dev, reply_src, src_ip, DNS_PORT, src_port, reply, reply_len);
}

static void pump_loopback_only(void *vctx) {
    net_device_t *lo_dev = (net_device_t *)vctx;
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0U;
    while (lo_dev->net_ops->receive(lo_dev, frame, sizeof(frame), &frame_len) == EOK &&
           frame_len > 0U) {
        (void)eth_dispatch_frame(eth_get_default_registry(), lo_dev, frame, frame_len);
        frame_len = 0U;
    }
}

static void test_dns_polled_and_http_get_url(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    udp_init();
    tcp_init();
    tcp_reset_stats();

    dns_resolver_t *dns = dns_get_default_resolver();
    dns_resolver_init(dns);

    /* No DNS server configured returns -ENETUNREACH. */
    uint32_t out_ip = 0U;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "noserver.zefite.test",
                                           100U, 20U, pump_loopback_only, &lo_dev,
                                           &out_ip) == -ENETUNREACH);

    dns_resolver_set_servers(dns, net_ipv4(127, 0, 0, 1), 0U);

    udp_socket_t *dns_sock = NULL;
    TEST_ASSERT(udp_socket_create(&dns_sock) == EOK);
    TEST_ASSERT(udp_socket_bind(dns_sock, net_ipv4(127, 0, 0, 1), DNS_PORT) == EOK);

    mock_dns_server_ctx_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.answer_ip = net_ipv4(127, 0, 0, 1);
    dctx.send_wrong_port_first = true;
    dctx.send_bad_xid_first = true;
    TEST_ASSERT(udp_socket_set_callback(dns_sock, mock_dns_rx_cb, &dctx) == EOK);

    /* Uncached hostname resolves over loopback UDP DNS (ignoring bad port/XID)
     * and fetches over TCP HTTP/1.0 GET. */
    tcp_socket_t *server = NULL;
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8091U) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);

    loopback_server_ctx_t sctx;
    memset(&sctx, 0, sizeof(sctx));
    sctx.lo_dev = &lo_dev;
    sctx.server = server;

    uint8_t raw[512];
    uint8_t body[64];
    http_client_config_t cfg = { 5000U, 2000U, raw, sizeof(raw) };
    http_client_result_t res;

    int rc = http_client_get_url("http://polled.zefite.test:8091/e2e",
                                 &cfg, loopback_server_poll, &sctx,
                                 body, sizeof(body), &res);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(dctx.queries_seen == 1U);
    TEST_ASSERT(sctx.responded);
    TEST_ASSERT(strcmp(sctx.req_seen,
                       "GET /e2e HTTP/1.0\r\nHost: polled.zefite.test:8091\r\nConnection: close\r\n\r\n") == 0);
    TEST_ASSERT(res.status_code == 200U && res.body_len == 13U);
    TEST_ASSERT(memcmp(body, "loopback-http", 13U) == 0);

    (void)tcp_socket_close(server);

    /* Subsequent lookup hits DNS cache without sending another UDP query. */
    out_ip = 0U;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "polled.zefite.test",
                                           1000U, 200U, pump_loopback_only, &lo_dev,
                                           &out_ip) == EOK);
    TEST_ASSERT(out_ip == net_ipv4(127, 0, 0, 1));
    TEST_ASSERT(dctx.queries_seen == 1U);

    /* Dropped replies time out cleanly. */
    dctx.drop_all = true;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "timeout.zefite.test",
                                           100U, 20U, pump_loopback_only, &lo_dev,
                                           &out_ip) == -ETIMEDOUT);
    TEST_ASSERT(dctx.queries_seen == 2U);

    (void)udp_socket_close(dns_sock);
}

static void test_dns_secondary_failover(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    udp_init();

    dns_resolver_t *dns = dns_get_default_resolver();
    dns_resolver_init(dns);
    dns_resolver_set_servers(dns, net_ipv4(127, 0, 0, 1), net_ipv4(127, 0, 0, 2));

    udp_socket_t *primary_sock = NULL;
    udp_socket_t *secondary_sock = NULL;
    TEST_ASSERT(udp_socket_create(&primary_sock) == EOK);
    TEST_ASSERT(udp_socket_bind(primary_sock, net_ipv4(127, 0, 0, 1), DNS_PORT) == EOK);
    TEST_ASSERT(udp_socket_create(&secondary_sock) == EOK);
    TEST_ASSERT(udp_socket_bind(secondary_sock, net_ipv4(127, 0, 0, 2), DNS_PORT) == EOK);

    mock_dns_server_ctx_t pctx;
    mock_dns_server_ctx_t sctx;
    memset(&pctx, 0, sizeof(pctx));
    memset(&sctx, 0, sizeof(sctx));
    pctx.lo_dev = &lo_dev;
    sctx.lo_dev = &lo_dev;
    pctx.server_ip = net_ipv4(127, 0, 0, 1);
    sctx.server_ip = net_ipv4(127, 0, 0, 2);
    sctx.answer_ip = net_ipv4(10, 0, 2, 77);
    TEST_ASSERT(udp_socket_set_callback(primary_sock, mock_dns_rx_cb, &pctx) == EOK);
    TEST_ASSERT(udp_socket_set_callback(secondary_sock, mock_dns_rx_cb, &sctx) == EOK);

    /* 1. Primary timeout fails over to secondary and caches answer. */
    pctx.drop_all = true;
    uint32_t out_ip = 0U;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "failover-to.zefite.test",
                                           100U, 40U, pump_loopback_only, &lo_dev,
                                           &out_ip) == EOK);
    TEST_ASSERT(out_ip == net_ipv4(10, 0, 2, 77));
    TEST_ASSERT(pctx.queries_seen == 1U && sctx.queries_seen == 1U);

    /* 2. Primary SERVFAIL (-EIO) fails over to secondary. */
    pctx.drop_all = false;
    pctx.rcode = DNS_RCODE_SERVER_FAILURE;
    out_ip = 0U;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "failover-sf.zefite.test",
                                           100U, 40U, pump_loopback_only, &lo_dev,
                                           &out_ip) == EOK);
    TEST_ASSERT(out_ip == net_ipv4(10, 0, 2, 77));
    TEST_ASSERT(pctx.queries_seen == 2U && sctx.queries_seen == 2U);

    /* 3. Authoritative NXDOMAIN (-ENOENT) stops without querying secondary. */
    pctx.rcode = DNS_RCODE_NXDOMAIN;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "nxdomain.zefite.test",
                                           100U, 40U, pump_loopback_only, &lo_dev,
                                           &out_ip) == -ENOENT);
    TEST_ASSERT(pctx.queries_seen == 3U && sctx.queries_seen == 2U);

    /* 4. Duplicate primary == secondary queries only once. */
    dns_resolver_set_servers(dns, net_ipv4(127, 0, 0, 1), net_ipv4(127, 0, 0, 1));
    pctx.drop_all = true;
    pctx.rcode = DNS_RCODE_OK;
    TEST_ASSERT(dns_resolver_lookup_polled(dns, "dedup.zefite.test",
                                           100U, 40U, pump_loopback_only, &lo_dev,
                                           &out_ip) == -ETIMEDOUT);
    TEST_ASSERT(pctx.queries_seen == 4U && sctx.queries_seen == 2U);

    (void)udp_socket_close(primary_sock);
    (void)udp_socket_close(secondary_sock);
}

int main(void) {
    test_content_length_fragmented();
    test_chunked_response();
    test_eof_delimited_and_no_content();
    test_error_paths();
    test_ipv4_loopback_get();
    test_ipv4_literal_and_resolved();
    test_ipv4_loopback_get_url();
    test_dns_polled_and_http_get_url();
    test_dns_secondary_failover();
    printf("unit_tests_http_client: all tests passed\n");
    return 0;
}
