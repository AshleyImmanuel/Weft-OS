#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/errno.h"
#include "zefite/net/http.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static void test_url_parsing(void) {
    http_url_t u;
    TEST_ASSERT(http_parse_url("http://example.com", &u) == EOK);
    TEST_ASSERT(strcmp(u.host, "example.com") == 0);
    TEST_ASSERT(u.port == 80U);
    TEST_ASSERT(strcmp(u.path, "/") == 0);

    TEST_ASSERT(http_parse_url("http://repo.local:8080/pkg/index.json?v=1", &u) == EOK);
    TEST_ASSERT(strcmp(u.host, "repo.local") == 0);
    TEST_ASSERT(u.port == 8080U);
    TEST_ASSERT(strcmp(u.path, "/pkg/index.json?v=1") == 0);

    TEST_ASSERT(http_parse_url("https://example.com/", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url("http:///nohost", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url("http://example.com:0/", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url("http://example.com:70000/", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url("http://example.com/a\r\nX-Inject: 1", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url("http://bad\r\nhost/", &u) == -EINVAL);
    TEST_ASSERT(http_parse_url(NULL, &u) == -EINVAL);
}

static void test_request_building(void) {
    http_url_t u;
    char req[256];
    size_t len = 0U;

    TEST_ASSERT(http_parse_url("http://example.com/status", &u) == EOK);
    TEST_ASSERT(http_build_get_request(&u, req, sizeof(req), &len) == EOK);
    TEST_ASSERT(strcmp(req, "GET /status HTTP/1.0\r\nHost: example.com\r\nConnection: close\r\n\r\n") == 0);
    TEST_ASSERT(len == strlen(req));

    TEST_ASSERT(http_parse_url("http://10.0.2.2:9000/hello", &u) == EOK);
    TEST_ASSERT(http_build_get_request(&u, req, sizeof(req), &len) == EOK);
    TEST_ASSERT(strcmp(req, "GET /hello HTTP/1.0\r\nHost: 10.0.2.2:9000\r\nConnection: close\r\n\r\n") == 0);

    /* Short buffer rejected. */
    TEST_ASSERT(http_build_get_request(&u, req, 16U, &len) == -ENOSPC);

    /* CRLF injection directly in struct rejected. */
    strcpy(u.path, "/ok\r\nEvil: yes");
    TEST_ASSERT(http_build_get_request(&u, req, sizeof(req), &len) == -EINVAL);
}

static void test_response_parsing(void) {
    const char *ok_resp =
        "HTTP/1.1 200 OK\r\n"
        "content-length: 5\r\n"
        "Content-Type: text/plain\r\n\r\n"
        "helloEXTRA";
    http_response_t r;
    TEST_ASSERT(http_parse_response(ok_resp, strlen(ok_resp), true, &r) == EOK);
    TEST_ASSERT(r.status_code == 200U);
    TEST_ASSERT(r.has_content_length && r.content_length == 5U);
    TEST_ASSERT(!r.chunked);
    TEST_ASSERT(r.body_len == 5U);
    TEST_ASSERT(memcmp(ok_resp + r.body_offset, "hello", 5U) == 0);

    /* Truncated body fails when require_complete is true, succeeds when false. */
    const char *short_body = "HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\n1234";
    TEST_ASSERT(http_parse_response(short_body, strlen(short_body), true, &r) == -ENODATA);
    TEST_ASSERT(http_parse_response(short_body, strlen(short_body), false, &r) == EOK);
    TEST_ASSERT(r.body_len == 4U);

    /* Incomplete headers return -EAGAIN. */
    const char *partial_hdr = "HTTP/1.0 200 OK\r\nContent-Length: 2\r\n";
    TEST_ASSERT(http_parse_response(partial_hdr, strlen(partial_hdr), true, &r) == -EAGAIN);

    /* Malformed status line and conflicting Content-Length rejected. */
    const char *bad_status = "HTXP/1.0 200 OK\r\n\r\n";
    TEST_ASSERT(http_parse_response(bad_status, strlen(bad_status), true, &r) == -EBADMSG);

    const char *dup_cl = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 3\r\n\r\nabc";
    TEST_ASSERT(http_parse_response(dup_cl, strlen(dup_cl), true, &r) == -EBADMSG);

    const char *chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
    TEST_ASSERT(http_parse_response(chunked, strlen(chunked), false, &r) == EOK);
    TEST_ASSERT(r.chunked);
}

static void test_chunked_decoding(void) {
    char out[64];
    size_t out_len = 0U;

    const char *multi = "5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nX-Trail: ok\r\n\r\n";
    TEST_ASSERT(http_decode_chunked(multi, strlen(multi), out, sizeof(out), &out_len) == EOK);
    TEST_ASSERT(out_len == 11U);
    TEST_ASSERT(memcmp(out, "hello world", 11U) == 0);

    const char *empty = "0\r\n\r\n";
    TEST_ASSERT(http_decode_chunked(empty, strlen(empty), out, sizeof(out), &out_len) == EOK);
    TEST_ASSERT(out_len == 0U);

    /* Incomplete payload / missing terminator returns -EAGAIN. */
    const char *trunc = "5\r\nhel";
    TEST_ASSERT(http_decode_chunked(trunc, strlen(trunc), out, sizeof(out), &out_len) == -EAGAIN);
    const char *no_end = "2\r\nok\r\n0\r\n";
    TEST_ASSERT(http_decode_chunked(no_end, strlen(no_end), out, sizeof(out), &out_len) == -EAGAIN);

    /* Output capacity check. */
    TEST_ASSERT(http_decode_chunked(multi, strlen(multi), out, 4U, &out_len) == -ENOSPC);

    /* Invalid hex / missing CRLF / overflow. */
    const char *bad_hex = "ZZ\r\nab\r\n0\r\n\r\n";
    TEST_ASSERT(http_decode_chunked(bad_hex, strlen(bad_hex), out, sizeof(out), &out_len) == -EBADMSG);
    const char *bad_crlf = "2\r\nabXX0\r\n\r\n";
    TEST_ASSERT(http_decode_chunked(bad_crlf, strlen(bad_crlf), out, sizeof(out), &out_len) == -EBADMSG);
    const char *huge = "FFFFFFFFFFFFFFFFF\r\n";
    TEST_ASSERT(http_decode_chunked(huge, strlen(huge), out, sizeof(out), &out_len) == -EOVERFLOW);
}

int main(void) {
    test_url_parsing();
    test_request_building();
    test_response_parsing();
    test_chunked_decoding();
    printf("unit_tests_http: all tests passed\n");
    return 0;
}
