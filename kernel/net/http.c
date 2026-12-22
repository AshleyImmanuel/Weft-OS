#include "zefite/net/http.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"

static bool is_ctl_or_space(unsigned char ch) {
    return (ch <= 0x20U) || (ch == 0x7FU);
}

static char to_lower_ascii(char ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return (char)(ch + ('a' - 'A'));
    }
    return ch;
}

static bool starts_with_ci(const char *s, size_t len, const char *prefix) {
    size_t plen = kstrlen(prefix);
    if (len < plen) {
        return false;
    }
    for (size_t i = 0U; i < plen; i++) {
        if (to_lower_ascii(s[i]) != to_lower_ascii(prefix[i])) {
            return false;
        }
    }
    return true;
}

static bool contains_ci(const char *s, size_t len, const char *needle) {
    size_t nlen = kstrlen(needle);
    if (nlen == 0U || len < nlen) {
        return false;
    }
    for (size_t i = 0U; i <= len - nlen; i++) {
        if (starts_with_ci(s + i, len - i, needle)) {
            return true;
        }
    }
    return false;
}

static bool validate_token_chars(const char *s, size_t len, bool allow_slash) {
    for (size_t i = 0U; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (is_ctl_or_space(ch)) {
            return false;
        }
        if (!allow_slash && (ch == '/' || ch == '?' || ch == '#')) {
            return false;
        }
    }
    return true;
}

static int parse_decimal_size(const char *s, size_t len, size_t *out_val) {
    size_t start = 0U;
    size_t end = len;
    while (start < end && (s[start] == ' ' || s[start] == '\t')) {
        start++;
    }
    while (end > start && (s[end - 1U] == ' ' || s[end - 1U] == '\t')) {
        end--;
    }
    if (start == end) {
        return -EBADMSG;
    }
    size_t val = 0U;
    for (size_t i = start; i < end; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return -EBADMSG;
        }
        size_t digit = (size_t)(s[i] - '0');
        if (val > (SIZE_MAX - digit) / 10U) {
            return -EOVERFLOW;
        }
        val = val * 10U + digit;
    }
    *out_val = val;
    return EOK;
}

int http_parse_url(const char *url, http_url_t *out_url) {
    static const char scheme[] = "http://";
    const size_t scheme_len = sizeof(scheme) - 1U;

    if (!url || !out_url) {
        return -EINVAL;
    }
    kmemset(out_url, 0, sizeof(*out_url));

    size_t url_len = kstrlen(url);
    if (url_len <= scheme_len || !starts_with_ci(url, url_len, scheme)) {
        return -EINVAL;
    }

    const char *authority = url + scheme_len;
    const char *path_start = authority;
    while (*path_start != '\0' && *path_start != '/' &&
           *path_start != '?' && *path_start != '#') {
        path_start++;
    }

    size_t auth_len = (size_t)(path_start - authority);
    if (auth_len == 0U || !validate_token_chars(authority, auth_len, false)) {
        return -EINVAL;
    }

    /* Split optional :port */
    const char *colon = NULL;
    for (size_t i = 0U; i < auth_len; i++) {
        if (authority[i] == ':') {
            if (colon != NULL) {
                return -EINVAL;
            }
            colon = authority + i;
        }
    }

    size_t host_len = colon ? (size_t)(colon - authority) : auth_len;
    if (host_len == 0U || host_len >= HTTP_HOST_MAX) {
        return -EINVAL;
    }
    kmemcpy(out_url->host, authority, host_len);
    out_url->host[host_len] = '\0';

    if (colon) {
        size_t port_len = auth_len - host_len - 1U;
        size_t port_val = 0U;
        if (port_len == 0U || parse_decimal_size(colon + 1U, port_len, &port_val) != EOK ||
            port_val == 0U || port_val > 65535U) {
            return -EINVAL;
        }
        out_url->port = (uint16_t)port_val;
    } else {
        out_url->port = HTTP_DEFAULT_PORT;
    }

    if (*path_start == '\0') {
        out_url->path[0] = '/';
        out_url->path[1] = '\0';
        return EOK;
    }

    size_t path_len = kstrlen(path_start);
    if (!validate_token_chars(path_start, path_len, true)) {
        return -EINVAL;
    }
    if (*path_start == '/') {
        if (path_len >= HTTP_PATH_MAX) {
            return -ENOSPC;
        }
        kmemcpy(out_url->path, path_start, path_len);
        out_url->path[path_len] = '\0';
    } else {
        if (path_len + 1U >= HTTP_PATH_MAX) {
            return -ENOSPC;
        }
        out_url->path[0] = '/';
        kmemcpy(out_url->path + 1U, path_start, path_len);
        out_url->path[path_len + 1U] = '\0';
    }
    return EOK;
}

int http_build_get_request(const http_url_t *url,
                           char *out_buf,
                           size_t buf_cap,
                           size_t *out_len) {
    if (!url || !out_buf || !out_len || buf_cap == 0U) {
        return -EINVAL;
    }
    size_t host_len = kstrlen(url->host);
    size_t path_len = kstrlen(url->path);
    if (host_len == 0U || host_len >= HTTP_HOST_MAX ||
        path_len == 0U || path_len >= HTTP_PATH_MAX ||
        url->port == 0U || url->path[0] != '/') {
        return -EINVAL;
    }
    if (!validate_token_chars(url->host, host_len, false) ||
        !validate_token_chars(url->path, path_len, true)) {
        return -EINVAL;
    }

    int written = 0;
    if (url->port == HTTP_DEFAULT_PORT) {
        written = ksnprintf(out_buf, buf_cap,
                            "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
                            url->path, url->host);
    } else {
        written = ksnprintf(out_buf, buf_cap,
                            "GET %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n\r\n",
                            url->path, url->host, (unsigned int)url->port);
    }
    if (written < 0 || (size_t)written >= buf_cap) {
        return -ENOSPC;
    }
    *out_len = (size_t)written;
    return EOK;
}

int http_parse_response(const char *buf,
                        size_t len,
                        bool require_complete,
                        http_response_t *out_resp) {
    if (!buf || !out_resp || len == 0U) {
        return -EINVAL;
    }
    kmemset(out_resp, 0, sizeof(*out_resp));

    /* Find end of header section ("\r\n\r\n") within HTTP_MAX_HEADER_BYTES. */
    size_t search_limit = (len < HTTP_MAX_HEADER_BYTES) ? len : HTTP_MAX_HEADER_BYTES;
    size_t hdr_end = 0U;
    bool found_end = false;
    for (size_t i = 0U; i + 3U < search_limit; i++) {
        if (buf[i] == '\r' && buf[i + 1U] == '\n' &&
            buf[i + 2U] == '\r' && buf[i + 3U] == '\n') {
            hdr_end = i + 4U;
            found_end = true;
            break;
        }
    }
    if (!found_end) {
        return (len >= HTTP_MAX_HEADER_BYTES) ? -EBADMSG : -EAGAIN;
    }

    /* Parse status line: "HTTP/1.x NNN" */
    size_t line_end = 0U;
    while (line_end + 1U < hdr_end &&
           !(buf[line_end] == '\r' && buf[line_end + 1U] == '\n')) {
        line_end++;
    }
    if (line_end < 12U ||
        kmemcmp(buf, "HTTP/1.", 7U) != 0 ||
        (buf[7] != '0' && buf[7] != '1') ||
        buf[8] != ' ' ||
        buf[9] < '1' || buf[9] > '5' ||
        buf[10] < '0' || buf[10] > '9' ||
        buf[11] < '0' || buf[11] > '9') {
        return -EBADMSG;
    }
    if (line_end > 12U && buf[12] != ' ') {
        return -EBADMSG;
    }
    out_resp->status_code = (uint16_t)((buf[9] - '0') * 100 +
                                       (buf[10] - '0') * 10 +
                                       (buf[11] - '0'));

    /* Walk header lines up to hdr_end - 2 (the blank terminating line). */
    size_t pos = line_end + 2U;
    while (pos + 2U < hdr_end) {
        size_t end = pos;
        while (end + 1U < hdr_end &&
               !(buf[end] == '\r' && buf[end + 1U] == '\n')) {
            end++;
        }
        size_t hlen = end - pos;
        const char *line = buf + pos;

        size_t colon = 0U;
        while (colon < hlen && line[colon] != ':') {
            colon++;
        }
        if (colon == 0U || colon == hlen) {
            return -EBADMSG;
        }
        const char *val = line + colon + 1U;
        size_t val_len = hlen - colon - 1U;

        if (colon == 14U && starts_with_ci(line, 14U, "content-length")) {
            size_t cl = 0U;
            int rc = parse_decimal_size(val, val_len, &cl);
            if (rc != EOK) {
                return rc;
            }
            if (out_resp->has_content_length && out_resp->content_length != cl) {
                return -EBADMSG;
            }
            out_resp->has_content_length = true;
            out_resp->content_length = cl;
        } else if (colon == 17U && starts_with_ci(line, 17U, "transfer-encoding")) {
            if (contains_ci(val, val_len, "chunked")) {
                out_resp->chunked = true;
            }
        }

        pos = end + 2U;
    }

    out_resp->header_end_offset = hdr_end;
    out_resp->body_offset = hdr_end;
    size_t avail_body = len - hdr_end;
    if (out_resp->has_content_length) {
        if (require_complete && avail_body < out_resp->content_length) {
            return -ENODATA;
        }
        out_resp->body_len = (avail_body < out_resp->content_length)
                                 ? avail_body
                                 : out_resp->content_length;
    } else {
        out_resp->body_len = avail_body;
    }
    return EOK;
}

static int parse_hex_size(const char *s, size_t len, size_t *out_val) {
    if (len == 0U) {
        return -EBADMSG;
    }
    size_t val = 0U;
    for (size_t i = 0U; i < len; i++) {
        char c = s[i];
        size_t nibble = 0U;
        if (c >= '0' && c <= '9') {
            nibble = (size_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            nibble = (size_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            nibble = (size_t)(c - 'A' + 10);
        } else {
            return -EBADMSG;
        }
        if (val > (SIZE_MAX - nibble) / 16U) {
            return -EOVERFLOW;
        }
        val = val * 16U + nibble;
    }
    *out_val = val;
    return EOK;
}

int http_decode_chunked(const char *src,
                        size_t src_len,
                        char *out_buf,
                        size_t out_cap,
                        size_t *out_len) {
    if (!src || !out_len || (out_cap > 0U && !out_buf)) {
        return -EINVAL;
    }
    *out_len = 0U;

    size_t pos = 0U;
    size_t written = 0U;

    for (;;) {
        size_t line_end = pos;
        while (line_end + 1U < src_len &&
               !(src[line_end] == '\r' && src[line_end + 1U] == '\n')) {
            line_end++;
        }
        if (line_end + 1U >= src_len) {
            return -EAGAIN;
        }

        /* Optional chunk extension starts at ';' */
        size_t size_end = pos;
        while (size_end < line_end && src[size_end] != ';' &&
               src[size_end] != ' ' && src[size_end] != '\t') {
            size_end++;
        }
        size_t chunk_size = 0U;
        int rc = parse_hex_size(src + pos, size_end - pos, &chunk_size);
        if (rc != EOK) {
            return rc;
        }
        pos = line_end + 2U;

        if (chunk_size == 0U) {
            /* Consume optional trailer lines until the terminating empty CRLF. */
            for (;;) {
                if (pos + 1U >= src_len) {
                    return -EAGAIN;
                }
                if (src[pos] == '\r' && src[pos + 1U] == '\n') {
                    *out_len = written;
                    return EOK;
                }
                size_t tend = pos;
                while (tend + 1U < src_len &&
                       !(src[tend] == '\r' && src[tend + 1U] == '\n')) {
                    tend++;
                }
                if (tend + 1U >= src_len) {
                    return -EAGAIN;
                }
                pos = tend + 2U;
            }
        }

        if (chunk_size > src_len - pos || src_len - pos - chunk_size < 2U) {
            return -EAGAIN;
        }
        if (chunk_size > out_cap - written) {
            return -ENOSPC;
        }
        if (src[pos + chunk_size] != '\r' || src[pos + chunk_size + 1U] != '\n') {
            return -EBADMSG;
        }

        kmemcpy(out_buf + written, src + pos, chunk_size);
        written += chunk_size;
        pos += chunk_size + 2U;
    }
}
