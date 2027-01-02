#include "zefite/net/dns.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/net/socket.h"
#include "zefite/net/udp.h"

#define DNS_POLLED_RETRY_ITERS 2000U
#define DNS_POLLED_PORT_BASE  40000U

static dns_resolver_t g_default_dns_resolver;
static bool           g_dns_resolver_initialized = false;

/* Encode dotted hostname (e.g. "www.zefite.os") to DNS wire format */
int dns_encode_qname(const char* hostname, uint8_t* out_buf, size_t max_len, size_t* out_len) {
    if (!hostname || !out_buf || !out_len || max_len < 2) {
        return -EINVAL;
    }

    size_t in_len = kstrlen(hostname);
    if (in_len == 0 || in_len > DNS_MAX_HOSTNAME_LEN) {
        return -EINVAL;
    }

    size_t out_idx = 0;
    size_t label_start = 0;

    for (size_t i = 0; i <= in_len; i++) {
        if (hostname[i] == '.' || hostname[i] == '\0') {
            size_t label_len = i - label_start;
            if (label_len == 0 || label_len > DNS_MAX_LABEL_LEN) {
                return -EINVAL;
            }
            if (out_idx + 1 + label_len >= max_len) {
                return -ENOSPC;
            }
            out_buf[out_idx++] = (uint8_t)label_len;
            kmemcpy(&out_buf[out_idx], &hostname[label_start], label_len);
            out_idx += label_len;
            label_start = i + 1;
        }
    }

    if (out_idx >= max_len) {
        return -ENOSPC;
    }
    out_buf[out_idx++] = 0; /* Root label terminator */
    *out_len = out_idx;

    return EOK;
}

/* Decode DNS wire format domain name with compression pointer chasing */
int dns_decode_qname(const uint8_t* packet, size_t packet_len, size_t* offset, char* out_name, size_t max_name_len) {
    if (!packet || !offset || !out_name || max_name_len == 0) {
        return -EINVAL;
    }

    size_t curr_off = *offset;
    size_t out_idx = 0;
    size_t jumps = 0;
    size_t orig_len_offset = 0;
    bool jumped = false;
    bool terminated = false;

    while (curr_off < packet_len) {
        uint8_t len = packet[curr_off];

        /* Check for RFC 1035 compression pointer (top 2 bits 11) */
        if ((len & 0xC0) == 0xC0) {
            if (curr_off + 1 >= packet_len) {
                return -EINVAL;
            }
            if (jumps++ > DNS_MAX_COMPRESSION_DEPTH) {
                return -ELOOP; /* Decompression loop detected */
            }
            uint16_t ptr_offset = (uint16_t)(((len & 0x3F) << 8) | packet[curr_off + 1]);
            if (ptr_offset >= packet_len) {
                return -EINVAL;
            }
            if (!jumped) {
                orig_len_offset = curr_off + 2;
                jumped = true;
            }
            curr_off = ptr_offset;
            continue;
        }

        if ((len & 0xC0) != 0) {
            return -EINVAL;
        }

        curr_off++;
        if (len == 0) {
            terminated = true;
            break; /* Zero octet indicates root domain */
        }

        if (curr_off + len > packet_len) {
            return -EINVAL;
        }

        if (out_idx > 0) {
            if (out_idx + 1 >= max_name_len) {
                return -ENOSPC;
            }
            out_name[out_idx++] = '.';
        }

        if (out_idx + len >= max_name_len) {
            return -ENOSPC;
        }
        kmemcpy(&out_name[out_idx], &packet[curr_off], len);
        out_idx += len;
        curr_off += len;
    }

    if (!terminated) {
        return -EINVAL;
    }

    out_name[out_idx] = '\0';
    *offset = jumped ? orig_len_offset : curr_off;
    return EOK;
}

/* Construct DNS Query Packet */
int dns_build_query(uint16_t xid, const char* hostname, uint16_t qtype, void* out_buf, size_t max_len, size_t* out_len) {
    if (!hostname || !out_buf || !out_len || max_len < sizeof(dns_header_t) + 5) {
        return -EINVAL;
    }

    uint8_t* buf = (uint8_t*)out_buf;
    dns_header_t* hdr = (dns_header_t*)buf;
    hdr->id = net_htons(xid);
    hdr->flags = net_htons(DNS_FLAG_RD); /* Standard query with Recursion Desired */
    hdr->qdcount = net_htons(1);
    hdr->ancount = 0;
    hdr->nscount = 0;
    hdr->arcount = 0;

    size_t qname_len = 0;
    int rc = dns_encode_qname(hostname, buf + sizeof(dns_header_t), max_len - sizeof(dns_header_t) - 4, &qname_len);
    if (rc != EOK) {
        return rc;
    }

    size_t tail = sizeof(dns_header_t) + qname_len;
    uint16_t wire_qtype = net_htons(qtype);
    uint16_t wire_qclass = net_htons(DNS_CLASS_IN);

    kmemcpy(buf + tail, &wire_qtype, 2);
    tail += 2;
    kmemcpy(buf + tail, &wire_qclass, 2);
    tail += 2;

    *out_len = tail;
    return EOK;
}

/* Parse DNS Ingress Response */
int dns_parse_response(const void* buf, size_t len, uint16_t expected_xid, uint32_t* out_ip, uint32_t* out_ttl) {
    if (!buf || !out_ip || len < sizeof(dns_header_t)) {
        return -EINVAL;
    }

    const uint8_t* p = (const uint8_t*)buf;
    const dns_header_t* hdr = (const dns_header_t*)p;

    if (net_ntohs(hdr->id) != expected_xid) {
        return -EINVAL;
    }

    uint16_t flags = net_ntohs(hdr->flags);
    if ((flags & DNS_FLAG_QR) == 0) {
        return -EINVAL; /* Not a response */
    }

    uint16_t rcode = flags & DNS_RCODE_MASK;
    if (rcode != DNS_RCODE_OK) {
        if (rcode == DNS_RCODE_NXDOMAIN) {
            return -ENOENT;
        }
        return -EIO;
    }

    uint16_t qdcount = net_ntohs(hdr->qdcount);
    uint16_t ancount = net_ntohs(hdr->ancount);
    if (ancount == 0) {
        return -ENODATA;
    }

    size_t offset = sizeof(dns_header_t);

    /* Skip Question Section */
    char qname_dummy[DNS_MAX_HOSTNAME_LEN];
    for (uint16_t q = 0; q < qdcount; q++) {
        int rc = dns_decode_qname(p, len, &offset, qname_dummy, sizeof(qname_dummy));
        if (rc != EOK) {
            return rc;
        }
        if (offset + 4 > len) {
            return -EINVAL;
        }
        offset += 4; /* Skip QTYPE and QCLASS */
    }

    /* Iterate Answer Records */
    for (uint16_t a = 0; a < ancount; a++) {
        char aname[DNS_MAX_HOSTNAME_LEN];
        int rc = dns_decode_qname(p, len, &offset, aname, sizeof(aname));
        if (rc != EOK) {
            return rc;
        }

        if (offset + 10 > len) {
            return -EINVAL;
        }

        uint16_t atype = (uint16_t)(((uint16_t)p[offset] << 8) | p[offset + 1]);
        uint16_t aclass = (uint16_t)(((uint16_t)p[offset + 2] << 8) | p[offset + 3]);
        uint32_t attl = (uint32_t)(((uint32_t)p[offset + 4] << 24) |
                                  ((uint32_t)p[offset + 5] << 16) |
                                  ((uint32_t)p[offset + 6] << 8) |
                                  p[offset + 7]);
        uint16_t rdlength = (uint16_t)(((uint16_t)p[offset + 8] << 8) | p[offset + 9]);
        offset += 10;

        if (offset + rdlength > len) {
            return -EINVAL;
        }

        if (atype == DNS_TYPE_A && aclass == DNS_CLASS_IN && rdlength == 4) {
            uint32_t resolved_ip = 0;
            kmemcpy(&resolved_ip, &p[offset], 4);
            *out_ip = resolved_ip;
            if (out_ttl) {
                *out_ttl = attl;
            }
            return EOK;
        }

        offset += rdlength;
    }

    return -ENOENT;
}

/* Cache Subsystem */
void dns_cache_init(dns_cache_t* cache) {
    if (!cache) {
        return;
    }
    spinlock_init(&cache->lock);
    cache->count = 0;
    cache->queries = 0;
    cache->hits = 0;
    cache->misses = 0;
    cache->evictions = 0;
    for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
        cache->entries[i].active = false;
        cache->entries[i].hits = 0;
    }
}

int dns_cache_insert(dns_cache_t* cache, const char* hostname, uint32_t ip, uint32_t ttl_secs) {
    if (!cache || !hostname || ip == 0) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&cache->lock);
    uint64_t now_ms = timer_get_uptime_ms();
    uint32_t effective_ttl = (ttl_secs > 0) ? ttl_secs : DNS_DEFAULT_TTL;

    /* 1. Check existing entry */
    for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
        if (cache->entries[i].active && kstrcmp(cache->entries[i].hostname, hostname) == 0) {
            cache->entries[i].ip = ip;
            cache->entries[i].ttl_secs = effective_ttl;
            cache->entries[i].expires_ms = now_ms + ((uint64_t)effective_ttl * 1000);
            spinlock_irqrestore(&cache->lock, irq_flags);
            return EOK;
        }
    }

    /* 2. Find empty slot */
    for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
        if (!cache->entries[i].active) {
            kstrncpy(cache->entries[i].hostname, hostname, DNS_MAX_HOSTNAME_LEN - 1);
            cache->entries[i].hostname[DNS_MAX_HOSTNAME_LEN - 1] = '\0';
            cache->entries[i].ip = ip;
            cache->entries[i].ttl_secs = effective_ttl;
            cache->entries[i].expires_ms = now_ms + ((uint64_t)effective_ttl * 1000);
            cache->entries[i].active = true;
            cache->entries[i].hits = 0;
            cache->count++;
            spinlock_irqrestore(&cache->lock, irq_flags);
            return EOK;
        }
    }

    /* 3. Evict oldest/expired slot */
    size_t evict_idx = 0;
    uint64_t oldest_expiry = cache->entries[0].expires_ms;
    for (size_t i = 1; i < DNS_CACHE_CAPACITY; i++) {
        if (cache->entries[i].expires_ms < oldest_expiry) {
            oldest_expiry = cache->entries[i].expires_ms;
            evict_idx = i;
        }
    }

    kstrncpy(cache->entries[evict_idx].hostname, hostname, DNS_MAX_HOSTNAME_LEN - 1);
    cache->entries[evict_idx].hostname[DNS_MAX_HOSTNAME_LEN - 1] = '\0';
    cache->entries[evict_idx].ip = ip;
    cache->entries[evict_idx].ttl_secs = effective_ttl;
    cache->entries[evict_idx].expires_ms = now_ms + ((uint64_t)effective_ttl * 1000);
    cache->entries[evict_idx].active = true;
    cache->entries[evict_idx].hits = 0;
    cache->evictions++;

    spinlock_irqrestore(&cache->lock, irq_flags);
    return EOK;
}

int dns_cache_lookup(dns_cache_t* cache, const char* hostname, uint32_t* out_ip) {
    if (!cache || !hostname || !out_ip) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&cache->lock);
    cache->queries++;
    uint64_t now_ms = timer_get_uptime_ms();

    for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
        if (cache->entries[i].active && kstrcmp(cache->entries[i].hostname, hostname) == 0) {
            if (now_ms < cache->entries[i].expires_ms) {
                *out_ip = cache->entries[i].ip;
                cache->entries[i].hits++;
                cache->hits++;
                spinlock_irqrestore(&cache->lock, irq_flags);
                return EOK;
            } else {
                /* Expired entry */
                cache->entries[i].active = false;
                if (cache->count > 0) {
                    cache->count--;
                }
                break;
            }
        }
    }

    cache->misses++;
    spinlock_irqrestore(&cache->lock, irq_flags);
    return -ENOENT;
}

void dns_cache_flush(dns_cache_t* cache) {
    if (!cache) {
        return;
    }
    uint64_t irq_flags = spinlock_irqsave(&cache->lock);
    for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
        cache->entries[i].active = false;
    }
    cache->count = 0;
    spinlock_irqrestore(&cache->lock, irq_flags);
}

/* DNS Stub Resolver Subsystem */
void dns_resolver_init(dns_resolver_t* res) {
    if (!res) {
        return;
    }
    spinlock_init(&res->lock);
    res->primary_server = 0;
    res->secondary_server = 0;
    res->next_xid = 0x1000;
    dns_cache_init(&res->cache);
}

void dns_resolver_set_servers(dns_resolver_t* res, uint32_t primary, uint32_t secondary) {
    if (!res) {
        return;
    }
    spinlock_acquire(&res->lock);
    res->primary_server = primary;
    res->secondary_server = secondary;
    spinlock_release(&res->lock);
}

int dns_resolver_lookup(dns_resolver_t* res, const char* hostname, uint32_t* out_ip) {
    if (!res || !hostname || !out_ip) {
        return -EINVAL;
    }

    /* 1. Fast Path: In-memory cache query */
    int rc = dns_cache_lookup(&res->cache, hostname, out_ip);
    if (rc == EOK) {
        return EOK;
    }

    /* 2. Verify server configuration */
    spinlock_acquire(&res->lock);
    uint32_t server = res->primary_server ? res->primary_server : res->secondary_server;
    uint16_t xid = ++res->next_xid;
    spinlock_release(&res->lock);

    if (server == 0) {
        return -ENETUNREACH;
    }

    /* 3. Build Query and query server via UDP socket */
    zefite_socket_t* sock = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &sock);
    if (rc != EOK) {
        return rc;
    }

    uint8_t qbuf[512];
    size_t qlen = 0;
    rc = dns_build_query(xid, hostname, DNS_TYPE_A, qbuf, sizeof(qbuf), &qlen);
    if (rc != EOK) {
        socket_close(sock);
        return rc;
    }

    struct sockaddr_in srv_addr;
    kmemset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET;
    srv_addr.sin_port = net_htons(DNS_PORT);
    srv_addr.sin_addr.s_addr = server;

    size_t sent = 0;
    rc = socket_sendto(sock, qbuf, qlen, 0, (struct sockaddr*)&srv_addr, sizeof(srv_addr), &sent);
    if (rc != EOK) {
        socket_close(sock);
        return rc;
    }

    /* Receive Response */
    uint8_t rbuf[512];
    size_t recvd = 0;
    struct sockaddr_in from_addr;
    socklen_t from_len = sizeof(from_addr);

    rc = socket_recvfrom(sock, rbuf, sizeof(rbuf), 0, (struct sockaddr*)&from_addr, &from_len, &recvd);
    socket_close(sock);

    if (rc != EOK) {
        return rc;
    }

    uint32_t resolved_ip = 0;
    uint32_t ttl = 0;
    rc = dns_parse_response(rbuf, recvd, xid, &resolved_ip, &ttl);
    if (rc == EOK) {
        *out_ip = resolved_ip;
        dns_cache_insert(&res->cache, hostname, resolved_ip, ttl);
        return EOK;
    }

    return rc;
}

typedef struct dns_polled_wait {
    uint32_t expected_server;
    uint16_t expected_xid;
    bool     seen;
    int      rc;
    uint32_t ip;
    uint32_t ttl;
} dns_polled_wait_t;

static int dns_polled_rx_callback(udp_socket_t* sock,
                                  uint32_t src_ip,
                                  uint16_t src_port,
                                  const void* payload,
                                  size_t len,
                                  void* arg) {
    (void)sock;
    dns_polled_wait_t* wait = (dns_polled_wait_t*)arg;
    if (!wait || wait->seen) {
        return EOK;
    }
    if (src_ip != wait->expected_server || src_port != DNS_PORT) {
        return -EINVAL;
    }
    if (!payload || len < sizeof(dns_header_t)) {
        return -EINVAL;
    }
    dns_header_t hdr;
    kmemcpy(&hdr, payload, sizeof(hdr));
    if (net_ntohs(hdr.id) != wait->expected_xid ||
        (net_ntohs(hdr.flags) & DNS_FLAG_QR) == 0U) {
        return -EINVAL;
    }
    wait->rc = dns_parse_response(payload, len, wait->expected_xid,
                                  &wait->ip, &wait->ttl);
    wait->seen = true;
    return wait->rc;
}

static int dns_polled_query_server(dns_resolver_t* res,
                                   uint32_t server,
                                   const char* hostname,
                                   uint32_t timeout_ms,
                                   uint32_t max_iters,
                                   dns_resolver_poll_fn poll_fn,
                                   void* poll_ctx,
                                   uint32_t* out_ip,
                                   uint32_t* out_ttl) {
    spinlock_acquire(&res->lock);
    uint16_t xid = ++res->next_xid;
    spinlock_release(&res->lock);

    uint8_t qbuf[512];
    size_t qlen = 0U;
    int rc = dns_build_query(xid, hostname, DNS_TYPE_A, qbuf, sizeof(qbuf), &qlen);
    if (rc != EOK) {
        return rc;
    }

    udp_socket_t* sock = NULL;
    rc = udp_socket_create(&sock);
    if (rc != EOK || !sock) {
        return (rc != EOK) ? rc : -EIO;
    }

    uint16_t local_port = (uint16_t)(DNS_POLLED_PORT_BASE + (xid & 0x0FFFU));
    rc = udp_socket_bind(sock, 0U, local_port);
    if (rc != EOK) {
        (void)udp_socket_close(sock);
        return rc;
    }

    dns_polled_wait_t wait;
    kmemset(&wait, 0, sizeof(wait));
    wait.expected_server = server;
    wait.expected_xid = xid;

    rc = udp_socket_set_callback(sock, dns_polled_rx_callback, &wait);
    if (rc != EOK) {
        (void)udp_socket_close(sock);
        return rc;
    }

    uint64_t deadline = timer_get_uptime_ms() + timeout_ms;
    uint64_t last_send_ms = 0ULL;
    uint32_t iters_since_send = 0U;
    bool sent_once = false;

    for (uint32_t iter = 0U; iter < max_iters; iter++) {
        uint64_t now = timer_get_uptime_ms();
        if (now >= deadline || wait.seen) {
            break;
        }
        if (poll_fn) {
            poll_fn(poll_ctx);
        }
        iters_since_send++;
        if (wait.seen) {
            break;
        }
        if (!sent_once || (now - last_send_ms) >= 1000ULL ||
            iters_since_send >= DNS_POLLED_RETRY_ITERS) {
            (void)udp_send(0U, server, local_port, DNS_PORT, qbuf, qlen);
            last_send_ms = now;
            iters_since_send = 0U;
            sent_once = true;
        }
    }

    (void)udp_socket_close(sock);

    if (!wait.seen) {
        return -ETIMEDOUT;
    }
    if (wait.rc != EOK) {
        return wait.rc;
    }
    if (wait.ip == 0U) {
        return -ENOENT;
    }
    *out_ip = wait.ip;
    *out_ttl = wait.ttl;
    return EOK;
}

int dns_resolver_lookup_polled(dns_resolver_t* res,
                               const char* hostname,
                               uint32_t timeout_ms,
                               uint32_t max_iters,
                               dns_resolver_poll_fn poll_fn,
                               void* poll_ctx,
                               uint32_t* out_ip) {
    if (!res || !hostname || !out_ip) {
        return -EINVAL;
    }

    int rc = dns_cache_lookup(&res->cache, hostname, out_ip);
    if (rc == EOK) {
        return EOK;
    }

    spinlock_acquire(&res->lock);
    uint32_t primary = res->primary_server;
    uint32_t secondary = res->secondary_server;
    spinlock_release(&res->lock);

    uint32_t servers[2];
    size_t server_count = 0U;
    if (primary != 0U) {
        servers[server_count++] = primary;
    }
    if (secondary != 0U && secondary != primary) {
        servers[server_count++] = secondary;
    }
    if (server_count == 0U) {
        return -ENETUNREACH;
    }

    uint32_t eff_timeout = (timeout_ms > 0U) ? timeout_ms : DNS_DEFAULT_TIMEOUT_MS;
    uint32_t eff_iters = (max_iters > 0U) ? max_iters : DNS_DEFAULT_MAX_ITERS;
    uint32_t per_timeout = eff_timeout / (uint32_t)server_count;
    uint32_t per_iters = eff_iters / (uint32_t)server_count;
    if (per_timeout == 0U) {
        per_timeout = 1U;
    }
    if (per_iters == 0U) {
        per_iters = 1U;
    }

    int last_rc = -ETIMEDOUT;
    for (size_t i = 0U; i < server_count; i++) {
        uint32_t ip = 0U;
        uint32_t ttl = 0U;
        rc = dns_polled_query_server(res, servers[i], hostname,
                                     per_timeout, per_iters,
                                     poll_fn, poll_ctx, &ip, &ttl);
        if (rc == EOK) {
            *out_ip = ip;
            (void)dns_cache_insert(&res->cache, hostname, ip, ttl);
            return EOK;
        }
        last_rc = rc;
        /* Only fail over on timeout or transient server error (-EIO).
         * Authoritative NXDOMAIN (-ENOENT) and validation errors stop now. */
        if (rc != -ETIMEDOUT && rc != -EIO) {
            return rc;
        }
    }

    return last_rc;
}

dns_resolver_t* dns_get_default_resolver(void) {
    if (!g_dns_resolver_initialized) {
        dns_resolver_init(&g_default_dns_resolver);
        g_dns_resolver_initialized = true;
    }
    return &g_default_dns_resolver;
}
