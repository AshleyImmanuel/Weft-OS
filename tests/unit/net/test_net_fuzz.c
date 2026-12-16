#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/timer.h"

void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

#define FUZZ_DNS_ITERATIONS   100000
#define FUZZ_DHCP_ITERATIONS  100000
/* 640 covers a full 544-byte dhcp_packet_t seed plus mutation headroom. */
#define FUZZ_MAX_PACKET       640

/* Deterministic PRNG: the corpus, mutation choices and iteration counts are
   fixed, so every run of this suite explores the same input distribution and
   a failure is reproducible by rerunning the binary (same target, same
   iteration index, same starting PRNG state). */
static uint64_t fuzz_rng_state;
static uint64_t fuzz_iter_start_state;
static const char* fuzz_current_target;
static unsigned long fuzz_current_iter;

static uint64_t fuzz_rng_next(void) {
    fuzz_rng_state ^= fuzz_rng_state << 13;
    fuzz_rng_state ^= fuzz_rng_state >> 7;
    fuzz_rng_state ^= fuzz_rng_state << 17;
    return fuzz_rng_state;
}

static size_t fuzz_rng_below(size_t bound) {
    return (size_t)(fuzz_rng_next() % (uint64_t)bound);
}

typedef struct fuzz_packet {
    uint8_t  data[FUZZ_MAX_PACKET];
    size_t   len;
} fuzz_packet_t;

/* Seed writers (RFC 1035 / RFC 2131 wire order) */
static void fuzz_put16(uint8_t* buf, size_t off, uint16_t v) {
    buf[off] = (uint8_t)(v >> 8);
    buf[off + 1] = (uint8_t)v;
}

static void fuzz_put32(uint8_t* buf, size_t off, uint32_t v) {
    buf[off] = (uint8_t)(v >> 24);
    buf[off + 1] = (uint8_t)(v >> 16);
    buf[off + 2] = (uint8_t)(v >> 8);
    buf[off + 3] = (uint8_t)v;
}

static size_t fuzz_write_dns_name(uint8_t* buf, size_t off, const char* label, size_t label_len) {
    buf[off++] = (uint8_t)label_len;
    memcpy(&buf[off], label, label_len);
    return off + label_len;
}

static void fuzz_build_dns_header(uint8_t* buf, uint16_t id, uint16_t flags,
                                  uint16_t qd, uint16_t an) {
    fuzz_put16(buf, 0, id);
    fuzz_put16(buf, 2, flags);
    fuzz_put16(buf, 4, qd);
    fuzz_put16(buf, 6, an);
    fuzz_put16(buf, 8, 0);
    fuzz_put16(buf, 10, 0);
}

static void fuzz_build_dns_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_packet_t* s;

    /* S0: valid A response, compression pointer in the answer name */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x1234, DNS_FLAG_QR | DNS_FLAG_RA, 1, 1);
    size_t off = 12;
    off = fuzz_write_dns_name(s->data, off, "www", 3);
    off = fuzz_write_dns_name(s->data, off, "zefite", 6);
    off = fuzz_write_dns_name(s->data, off, "local", 5);
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    s->data[off++] = 0xC0; s->data[off++] = 0x0C;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    fuzz_put32(s->data, off, 300); off += 4;
    fuzz_put16(s->data, off, 4); off += 2;
    fuzz_put32(s->data, off, 0x0A000001); off += 4;
    s->len = off;

    /* S1: inline (uncompressed) answer name */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x2222, DNS_FLAG_QR, 1, 1);
    off = 12;
    off = fuzz_write_dns_name(s->data, off, "api", 3);
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    off = fuzz_write_dns_name(s->data, off, "api", 3);
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    fuzz_put32(s->data, off, 60); off += 4;
    fuzz_put16(s->data, off, 4); off += 2;
    fuzz_put32(s->data, off, 0xC0A80001); off += 4;
    s->len = off;

    /* S2: two questions, one answer */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x3333, DNS_FLAG_QR, 2, 1);
    off = 12;
    off = fuzz_write_dns_name(s->data, off, "a", 1);
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    off = fuzz_write_dns_name(s->data, off, "b", 1);
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    s->data[off++] = 0xC0; s->data[off++] = 0x0C;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    fuzz_put32(s->data, off, 1); off += 4;
    fuzz_put16(s->data, off, 4); off += 2;
    fuzz_put32(s->data, off, 0x01020304); off += 4;
    s->len = off;

    /* S3: truncated header */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x4444, DNS_FLAG_QR, 1, 1);
    s->len = 20;

    /* S4: question name runs to end of packet with no root octet */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x5555, DNS_FLAG_QR, 1, 1);
    off = 12;
    off = fuzz_write_dns_name(s->data, off, "ww", 2);
    off = fuzz_write_dns_name(s->data, off, "w", 1);
    s->len = off;

    /* S5: answer name pointer that targets itself (decompression cycle) */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x6666, DNS_FLAG_QR, 1, 1);
    off = 12;
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    s->data[off] = 0xC0;
    s->data[off + 1] = (uint8_t)off; /* pointer at offset `off` targets itself */
    off += 2;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    fuzz_put32(s->data, off, 1); off += 4;
    fuzz_put16(s->data, off, 4); off += 2;
    fuzz_put32(s->data, off, 1); off += 4;
    s->len = off;

    /* S6: NXDOMAIN */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x7777, DNS_FLAG_QR | 3, 0, 0);
    s->len = 12;

    /* S7: maximum-length label */
    s = &seeds[n++];
    fuzz_build_dns_header(s->data, 0x8888, DNS_FLAG_QR, 1, 0);
    off = 12;
    s->data[off] = 63;
    memset(&s->data[off + 1], 'x', 63);
    off += 64;
    s->data[off++] = 0x00;
    fuzz_put16(s->data, off, DNS_TYPE_A); off += 2;
    fuzz_put16(s->data, off, DNS_CLASS_IN); off += 2;
    s->len = off;

    *out_count = n;
}

/* Mutations: bit flips, byte overwrites, truncation, splices and, for DNS,
   compression-pointer injection. All choices come from the fixed-seed PRNG. */
static size_t fuzz_mutate(uint8_t* buf, size_t len, bool dns) {
    size_t ops = 1 + fuzz_rng_below(4);
    for (size_t i = 0; i < ops; i++) {
        size_t op = fuzz_rng_below(dns ? 5 : 4);
        switch (op) {
            case 0:
                buf[fuzz_rng_below(len)] ^= (uint8_t)(1u << fuzz_rng_below(8));
                break;
            case 1:
                buf[fuzz_rng_below(len)] = (uint8_t)fuzz_rng_next();
                break;
            case 2:
                if (len > 1) {
                    len = 1 + fuzz_rng_below(len - 1);
                }
                break;
            case 3: {
                size_t run = 1 + fuzz_rng_below(16);
                size_t src = fuzz_rng_below(len);
                size_t dst = fuzz_rng_below(len);
                for (size_t j = 0; j < run && dst + j < len; j++) {
                    buf[dst + j] = buf[(src + j) % len];
                }
                break;
            }
            case 4: {
                size_t half = len / 2;
                if (half > 0) {
                    size_t pos = fuzz_rng_below(half) * 2;
                    if (pos + 1 < len) {
                        buf[pos] = 0xC0;
                        buf[pos + 1] = (uint8_t)fuzz_rng_next();
                    }
                }
                break;
            }
            default:
                break;
        }
    }
    return len;
}

static void fuzz_fail_report(void) {
    fprintf(stderr, "fuzz failure: target=%s iteration=%lu prng_state_at_iter_start=0x%016llx\n",
            fuzz_current_target, fuzz_current_iter,
            (unsigned long long)fuzz_iter_start_state);
}

static void fuzz_dns_once(const fuzz_packet_t* seed) {
    uint8_t buf[FUZZ_MAX_PACKET];
    size_t len = seed->len;
    memcpy(buf, seed->data, len);
    len = fuzz_mutate(buf, len, true);
    if (len < 1) {
        len = 1;
    }

    char name[DNS_MAX_HOSTNAME_LEN];
    size_t off = fuzz_rng_below(len);
    int rc = dns_decode_qname(buf, len, &off, name, sizeof(name));
    if (rc == EOK && (memchr(name, 0, sizeof(name)) == NULL || off > len)) {
        fuzz_fail_report();
        TEST_ASSERT(memchr(name, 0, sizeof(name)) != NULL);
        TEST_ASSERT(off <= len);
    }

    if (len >= 2) {
        uint16_t xid = (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
        if (fuzz_rng_next() & 1) {
            xid = (uint16_t)fuzz_rng_next();
        }
        uint32_t ip = 0;
        uint32_t ttl = 0;
        (void)dns_parse_response(buf, len, xid, &ip, &ttl);
    }
}

/* DHCP seeds are built through the real packet layout so the fixed base
   header, magic cookie and option area offsets match the kernel structure. */
typedef union {
    dhcp_packet_t pkt;
    uint8_t       bytes[sizeof(dhcp_packet_t)];
} fuzz_dhcp_buf_t;

static void fuzz_dhcp_seed_base(fuzz_dhcp_buf_t* b, uint8_t msg_type) {
    memset(b, 0, sizeof(*b));
    b->pkt.op = DHCP_OP_BOOTREPLY;
    b->pkt.htype = DHCP_HTYPE_ETHERNET;
    b->pkt.hlen = DHCP_HLEN_ETHERNET;
    b->pkt.magic = net_htonl(DHCP_MAGIC_COOKIE);
    size_t opt_idx = 0;
    b->pkt.options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    b->pkt.options[opt_idx++] = 1;
    b->pkt.options[opt_idx++] = msg_type;
    if (msg_type == DHCP_MSG_ACK) {
        b->pkt.yiaddr = net_ipv4(10, 0, 5, 42);
        b->pkt.options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
        b->pkt.options[opt_idx++] = 4;
        uint32_t mask = net_ipv4(255, 255, 255, 0);
        memcpy(&b->pkt.options[opt_idx], &mask, 4);
        opt_idx += 4;
        b->pkt.options[opt_idx++] = DHCP_OPT_LEASE_TIME;
        b->pkt.options[opt_idx++] = 4;
        uint32_t secs = net_htonl(3600);
        memcpy(&b->pkt.options[opt_idx], &secs, 4);
        opt_idx += 4;
    } else if (msg_type == DHCP_MSG_OFFER) {
        b->pkt.yiaddr = net_ipv4(10, 0, 5, 100);
        b->pkt.options[opt_idx++] = DHCP_OPT_SERVER_ID;
        b->pkt.options[opt_idx++] = 4;
        uint32_t sid = net_ipv4(10, 0, 5, 1);
        memcpy(&b->pkt.options[opt_idx], &sid, 4);
        opt_idx += 4;
    }
    b->pkt.options[opt_idx++] = DHCP_OPT_END;
}

static void fuzz_build_dhcp_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_dhcp_buf_t b;

    fuzz_dhcp_seed_base(&b, DHCP_MSG_ACK);
    memcpy(seeds[n].data, b.bytes, sizeof(b.bytes));
    seeds[n].len = sizeof(b.bytes);
    n++;

    fuzz_dhcp_seed_base(&b, DHCP_MSG_OFFER);
    memcpy(seeds[n].data, b.bytes, sizeof(b.bytes));
    seeds[n].len = sizeof(b.bytes);
    n++;

    fuzz_dhcp_seed_base(&b, DHCP_MSG_NAK);
    memcpy(seeds[n].data, b.bytes, sizeof(b.bytes));
    seeds[n].len = sizeof(b.bytes);
    n++;

    /* Truncated TLV: option length runs past the option area, no END */
    fuzz_dhcp_seed_base(&b, DHCP_MSG_ACK);
    b.pkt.options[3] = DHCP_OPT_ROUTER;
    b.pkt.options[4] = 0xFF;
    memcpy(seeds[n].data, b.bytes, sizeof(b.bytes));
    seeds[n].len = sizeof(b.bytes);
    n++;

    /* Pad-heavy option area */
    fuzz_dhcp_seed_base(&b, DHCP_MSG_ACK);
    for (size_t i = 0; i < 32; i++) {
        b.pkt.options[i] = DHCP_OPT_PAD;
    }
    b.pkt.options[32] = DHCP_OPT_MESSAGE_TYPE;
    b.pkt.options[33] = 1;
    b.pkt.options[34] = DHCP_MSG_ACK;
    b.pkt.options[35] = DHCP_OPT_END;
    memcpy(seeds[n].data, b.bytes, sizeof(b.bytes));
    seeds[n].len = sizeof(b.bytes);
    n++;

    *out_count = n;
}

static net_device_t fuzz_dev;
static size_t fuzz_dhcp_base_len;
static size_t fuzz_dhcp_route_reset_left;

static void fuzz_dhcp_once(const fuzz_packet_t* seed) {
    /* The ACK commit path inserts routes into the shared default table;
       reset it periodically so the table never saturates mid-run. */
    if (--fuzz_dhcp_route_reset_left == 0) {
        ipv4_route_init(ipv4_get_default_routing_table());
        fuzz_dhcp_route_reset_left = 64;
    }

    dhcp_client_t client;
    dhcp_client_init(&client, &fuzz_dev);

    fuzz_dhcp_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 4) {
        len = 4;
    }

    /* Every fourth iteration restores op, xid and magic so the option
       scanner and lease commit are reached, not only the header rejects. */
    if ((fuzz_rng_next() & 3) == 0 && len > fuzz_dhcp_base_len) {
        buf.bytes[0] = DHCP_OP_BOOTREPLY;
        uint32_t xid_net = net_htonl(client.xid);
        memcpy(&buf.bytes[4], &xid_net, 4);
        uint32_t magic_net = net_htonl(DHCP_MAGIC_COOKIE);
        memcpy(&buf.bytes[fuzz_dhcp_base_len - 4], &magic_net, 4);
    }

    /* Payloads past the fixed dhcp_packet_t buffer must be rejected before
       the option scan can read beyond the caller's packet memory (FZ01). */
    if ((fuzz_rng_next() % 16) == 0) {
        size_t bad = sizeof(dhcp_packet_t) + 1 + fuzz_rng_below(64);
        int rc = dhcp_client_process_ack(&client, &buf.pkt, bad);
        if (rc != -EINVAL) {
            fuzz_fail_report();
        }
        TEST_ASSERT(rc == -EINVAL);
        rc = dhcp_client_process_offer(&client, &buf.pkt, bad);
        TEST_ASSERT(rc == -EINVAL);
        return;
    }

    if (len < fuzz_dhcp_base_len) {
        len = fuzz_dhcp_base_len;
    }
    if (len > sizeof(dhcp_packet_t)) {
        len = sizeof(dhcp_packet_t);
    }

    bool is_ack = (fuzz_rng_next() & 1) != 0;
    int rc = is_ack
        ? dhcp_client_process_ack(&client, &buf.pkt, len)
        : dhcp_client_process_offer(&client, &buf.pkt, len);
    if (is_ack && rc == EOK && (client.state != DHCP_STATE_BOUND || !client.lease.valid)) {
        fuzz_fail_report();
        TEST_ASSERT(client.state == DHCP_STATE_BOUND);
        TEST_ASSERT(client.lease.valid);
    }
    if (is_ack && rc == -EADDRNOTAVAIL &&
        (client.state != DHCP_STATE_INIT || client.lease.valid)) {
        fuzz_fail_report();
        TEST_ASSERT(client.state == DHCP_STATE_INIT);
        TEST_ASSERT(!client.lease.valid);
    }
}

/* ==================== FZ02: Ethernet/ARP/IPv4/UDP/TCP stack parsers ==================== */

#define FUZZ_STACK_ITERATIONS 60000

/* Wire headers are dereferenced through these views inside the parsers; the
   union base keeps packed-struct member accesses well-aligned under UBSan. */
typedef union {
    ipv4_header_t ipv4;
    udp_header_t  udp;
    tcp_header_t  tcp;
    arp_header_t  arp;
    uint8_t       bytes[640];
} fuzz_stack_buf_t;

/* Reports the failing iteration only when an invariant is actually broken. */
#define FUZZ_ASSERT_INV(cond) do { \
    if (!(cond)) { \
        fuzz_fail_report(); \
        TEST_ASSERT(cond); \
    } \
} while(0)

static void fuzz_build_eth_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_packet_t* s;

    /* Broadcast IPv4 frame with payload */
    s = &seeds[n++];
    memset(s->data, 0, sizeof(s->data));
    memset(s->data, 0xFF, 6);
    memcpy(&s->data[6], "\x52\x54\x00\xf0\x01\x99", 6);
    s->data[12] = 0x08; s->data[13] = 0x00;
    for (size_t i = 14; i < 30; i++) {
        s->data[i] = (uint8_t)i;
    }
    s->len = 30;

    /* Unicast ARP frame */
    s = &seeds[n++];
    memcpy(s->data, "\x52\x54\x00\xaa\xbb\xcc", 6);
    memcpy(&s->data[6], "\x52\x54\x00\xf0\x01\x99", 6);
    s->data[12] = 0x08; s->data[13] = 0x06;
    for (size_t i = 14; i < 42; i++) {
        s->data[i] = (uint8_t)(i * 7);
    }
    s->len = 42;

    /* Multicast destination, IPv6 ethertype */
    s = &seeds[n++];
    memcpy(s->data, "\x01\x00\x5e\x00\x00\x01", 6);
    memcpy(&s->data[6], "\x52\x54\x00\xf0\x01\x99", 6);
    s->data[12] = 0x86; s->data[13] = 0xDD;
    for (size_t i = 14; i < 22; i++) {
        s->data[i] = 0xA5;
    }
    s->len = 22;

    /* Exact header length, zero payload */
    s = &seeds[n++];
    memcpy(s->data, "\x52\x54\x00\xaa\xbb\xcc", 6);
    memcpy(&s->data[6], "\x52\x54\x00\xf0\x01\x99", 6);
    s->data[12] = 0x08; s->data[13] = 0x00;
    s->len = 14;

    /* One payload byte */
    s = &seeds[n++];
    memcpy(s->data, "\x52\x54\x00\xaa\xbb\xcc", 6);
    memcpy(&s->data[6], "\x52\x54\x00\xf0\x01\x99", 6);
    s->data[12] = 0x08; s->data[13] = 0x00;
    s->data[14] = 0x01;
    s->len = 15;

    *out_count = n;
}

static void fuzz_build_arp_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_stack_buf_t b;

    /* Request targeted at our address (reply path, no transmit ops) */
    memset(&b, 0, sizeof(b));
    b.arp.htype = net_htons(ARP_HTYPE_ETHERNET);
    b.arp.ptype = net_htons(ARP_PTYPE_IPV4);
    b.arp.hlen = ARP_HLEN_ETHERNET;
    b.arp.plen = ARP_PLEN_IPV4;
    b.arp.opcode = net_htons(ARP_OP_REQUEST);
    memcpy(b.arp.sender_mac, "\x52\x54\x00\x11\x22\x33", 6);
    b.arp.sender_ip = net_ipv4(10, 0, 0, 1);
    b.arp.target_ip = net_ipv4(10, 0, 0, 5);
    memcpy(seeds[n].data, b.bytes, sizeof(arp_header_t));
    seeds[n].len = sizeof(arp_header_t);
    n++;

    /* Request for another host (learn-only path) */
    b.arp.target_ip = net_ipv4(10, 0, 0, 99);
    memcpy(seeds[n].data, b.bytes, sizeof(arp_header_t));
    seeds[n].len = sizeof(arp_header_t);
    n++;

    /* Reply (learn-only path) */
    b.arp.opcode = net_htons(ARP_OP_REPLY);
    b.arp.target_ip = net_ipv4(10, 0, 0, 5);
    memcpy(seeds[n].data, b.bytes, sizeof(arp_header_t));
    seeds[n].len = sizeof(arp_header_t);
    n++;

    /* Broadcast sender MAC is rejected */
    memset(b.arp.sender_mac, 0xFF, 6);
    b.arp.opcode = net_htons(ARP_OP_REQUEST);
    memcpy(seeds[n].data, b.bytes, sizeof(arp_header_t));
    seeds[n].len = sizeof(arp_header_t);
    n++;

    /* Truncated header */
    memcpy(seeds[n].data, seeds[0].data, 16);
    seeds[n].len = 16;
    n++;

    *out_count = n;
}

static void fuzz_build_ipv4_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_stack_buf_t b;

    /* Valid UDP-in-IPv4, checksum verified by the parser */
    memset(&b, 0, sizeof(b));
    b.bytes[0] = 0x45;
    b.bytes[2] = 0; b.bytes[3] = 32;
    b.bytes[8] = 64;
    b.bytes[9] = 17;
    b.ipv4.checksum = ipv4_header_checksum(&b.ipv4);
    memcpy(seeds[n].data, b.bytes, 32);
    seeds[n].len = 32;
    n++;

    /* Minimal ICMP packet, zero payload */
    memset(&b, 0, sizeof(b));
    b.bytes[0] = 0x45;
    b.bytes[2] = 0; b.bytes[3] = 20;
    b.bytes[8] = 64;
    b.bytes[9] = 1;
    b.ipv4.checksum = ipv4_header_checksum(&b.ipv4);
    memcpy(seeds[n].data, b.bytes, 20);
    seeds[n].len = 20;
    n++;

    /* IHL 6 with four option bytes */
    memset(&b, 0, sizeof(b));
    b.bytes[0] = 0x46;
    b.bytes[2] = 0; b.bytes[3] = 24;
    b.bytes[8] = 64;
    b.bytes[9] = 6;
    for (size_t i = 20; i < 24; i++) {
        b.bytes[i] = 0x01;
    }
    b.ipv4.checksum = ipv4_header_checksum(&b.ipv4);
    memcpy(seeds[n].data, b.bytes, 24);
    seeds[n].len = 24;
    n++;

    /* More-fragments flag set */
    memset(&b, 0, sizeof(b));
    b.bytes[0] = 0x45;
    b.bytes[2] = 0; b.bytes[3] = 20;
    b.bytes[6] = 0x20;
    b.bytes[8] = 64;
    b.bytes[9] = 17;
    b.ipv4.checksum = ipv4_header_checksum(&b.ipv4);
    memcpy(seeds[n].data, b.bytes, 20);
    seeds[n].len = 20;
    n++;

    /* Truncated header */
    memcpy(seeds[n].data, seeds[0].data, 16);
    seeds[n].len = 16;
    n++;

    *out_count = n;
}

static void fuzz_build_udp_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_stack_buf_t b;

    /* Valid 4-byte payload */
    memset(&b, 0, sizeof(b));
    b.udp.src_port = net_htons(53);
    b.udp.dest_port = net_htons(1234);
    b.udp.length = net_htons(12);
    memcpy(seeds[n].data, b.bytes, 12);
    seeds[n].data[8] = 0xDE; seeds[n].data[9] = 0xAD;
    seeds[n].data[10] = 0xBE; seeds[n].data[11] = 0xEF;
    seeds[n].len = 12;
    n++;

    /* Header only */
    b.udp.length = net_htons(8);
    memcpy(seeds[n].data, b.bytes, 8);
    seeds[n].len = 8;
    n++;

    /* Zero length is rejected */
    b.udp.length = 0;
    memcpy(seeds[n].data, b.bytes, 8);
    seeds[n].len = 8;
    n++;

    /* Truncated header */
    memcpy(seeds[n].data, seeds[0].data, 7);
    seeds[n].len = 7;
    n++;

    *out_count = n;
}

static void fuzz_build_tcp_seeds(fuzz_packet_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_stack_buf_t b;

    /* Bare SYN */
    memset(&b, 0, sizeof(b));
    b.tcp.src_port = net_htons(51000);
    b.tcp.dest_port = net_htons(80);
    b.tcp.seq_num = net_htonl(0x1000);
    b.tcp.data_offset_res = 0x50;
    b.tcp.flags = TCP_FLAG_SYN;
    b.tcp.window_size = net_htons(1000);
    memcpy(seeds[n].data, b.bytes, 20);
    seeds[n].len = 20;
    n++;

    /* Twelve option bytes plus payload */
    memset(&b, 0, sizeof(b));
    b.tcp.src_port = net_htons(51000);
    b.tcp.dest_port = net_htons(80);
    b.tcp.data_offset_res = 0x80;
    b.tcp.flags = TCP_FLAG_SYN | TCP_FLAG_ACK;
    b.tcp.window_size = net_htons(1000);
    for (size_t i = 20; i < 32; i++) {
        b.bytes[i] = 0x01;
    }
    memcpy(seeds[n].data, b.bytes, 36);
    seeds[n].data[32] = 0xCA; seeds[n].data[33] = 0xFE;
    seeds[n].data[34] = 0xBA; seeds[n].data[35] = 0xBE;
    seeds[n].len = 36;
    n++;

    /* RST/ACK with payload */
    memset(&b, 0, sizeof(b));
    b.tcp.src_port = net_htons(80);
    b.tcp.dest_port = net_htons(51000);
    b.tcp.data_offset_res = 0x50;
    b.tcp.flags = TCP_FLAG_RST | TCP_FLAG_ACK;
    memcpy(seeds[n].data, b.bytes, 26);
    seeds[n].data[20] = 0x01; seeds[n].data[21] = 0x02;
    seeds[n].data[22] = 0x03; seeds[n].data[23] = 0x04;
    seeds[n].data[24] = 0x05; seeds[n].data[25] = 0x06;
    seeds[n].len = 26;
    n++;

    /* Zero data offset is rejected */
    memset(&b, 0, sizeof(b));
    b.tcp.src_port = net_htons(51000);
    b.tcp.dest_port = net_htons(80);
    b.tcp.data_offset_res = 0x00;
    memcpy(seeds[n].data, b.bytes, 20);
    seeds[n].len = 20;
    n++;

    /* Truncated header */
    memcpy(seeds[n].data, seeds[0].data, 19);
    seeds[n].len = 19;
    n++;

    *out_count = n;
}

static arp_table_t fuzz_arp_table;
static size_t fuzz_arp_reset_left;

static void fuzz_eth_once(const fuzz_packet_t* seed) {
    fuzz_stack_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 1) {
        len = 1;
    }

    eth_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;
    if (eth_parse_header(buf.bytes, len, &hdr, &payload, &payload_len) == EOK) {
        FUZZ_ASSERT_INV((size_t)((const uint8_t*)payload - buf.bytes) == ETH_HLEN);
        FUZZ_ASSERT_INV(payload_len == len - ETH_HLEN);
    }
}

static void fuzz_arp_once(const fuzz_packet_t* seed) {
    /* Learned entries accumulate in the shared table; clear it periodically
       so capacity behavior stays uniform across the run. */
    if (--fuzz_arp_reset_left == 0) {
        arp_table_clear(&fuzz_arp_table);
        fuzz_arp_reset_left = 64;
    }

    fuzz_stack_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 1) {
        len = 1;
    }

    /* NULL device like the ARP unit tests: the reply transmit path is
       gated on dev->net_ops and skipped. */
    (void)arp_process_packet(NULL, buf.bytes, len, &fuzz_arp_table,
                             net_ipv4(10, 0, 0, 5));
    FUZZ_ASSERT_INV(fuzz_arp_table.count <= ARP_TABLE_CAPACITY);
}

static void fuzz_ipv4_once(const fuzz_packet_t* seed) {
    fuzz_stack_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 1) {
        len = 1;
    }

    ipv4_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;
    if (ipv4_parse_header(buf.bytes, len, &hdr, &payload, &payload_len) == EOK) {
        size_t off = (size_t)((const uint8_t*)payload - buf.bytes);
        FUZZ_ASSERT_INV(off >= IPV4_MIN_HEADER_LEN && off <= len);
        FUZZ_ASSERT_INV(off + payload_len <= len);
    }
}

static void fuzz_udp_once(const fuzz_packet_t* seed) {
    fuzz_stack_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 1) {
        len = 1;
    }

    udp_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;
    if (udp_parse_packet(buf.bytes, len, &hdr, &payload, &payload_len) == EOK) {
        size_t off = (size_t)((const uint8_t*)payload - buf.bytes);
        FUZZ_ASSERT_INV(off == UDP_HEADER_LEN && off <= len);
        FUZZ_ASSERT_INV(off + payload_len <= len);
    }
}

static void fuzz_tcp_once(const fuzz_packet_t* seed) {
    fuzz_stack_buf_t buf;
    size_t len = seed->len;
    memcpy(buf.bytes, seed->data, len);
    len = fuzz_mutate(buf.bytes, len, false);
    if (len < 1) {
        len = 1;
    }

    tcp_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;
    if (tcp_parse_segment(buf.bytes, len, &hdr, &payload, &payload_len) == EOK) {
        size_t off = (size_t)((const uint8_t*)payload - buf.bytes);
        FUZZ_ASSERT_INV(off >= TCP_HEADER_MIN_LEN && off <= len);
        FUZZ_ASSERT_INV(off + payload_len == len);
    }
}

static void fuzz_run_stack(void) {
    fuzz_packet_t eth_seeds[5];
    fuzz_packet_t arp_seeds[5];
    fuzz_packet_t ipv4_seeds[5];
    fuzz_packet_t udp_seeds[4];
    fuzz_packet_t tcp_seeds[5];
    size_t eth_n = 0, arp_n = 0, ipv4_n = 0, udp_n = 0, tcp_n = 0;
    fuzz_build_eth_seeds(eth_seeds, &eth_n);
    fuzz_build_arp_seeds(arp_seeds, &arp_n);
    fuzz_build_ipv4_seeds(ipv4_seeds, &ipv4_n);
    fuzz_build_udp_seeds(udp_seeds, &udp_n);
    fuzz_build_tcp_seeds(tcp_seeds, &tcp_n);

    arp_table_init(&fuzz_arp_table);
    fuzz_arp_reset_left = 64;

    fuzz_current_target = "eth";
    for (unsigned long i = 0; i < FUZZ_STACK_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_eth_once(&eth_seeds[fuzz_rng_below(eth_n)]);
    }
    printf("[PASS] fuzz_eth (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_STACK_ITERATIONS, eth_n);

    fuzz_current_target = "arp";
    for (unsigned long i = 0; i < FUZZ_STACK_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_arp_once(&arp_seeds[fuzz_rng_below(arp_n)]);
    }
    printf("[PASS] fuzz_arp (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_STACK_ITERATIONS, arp_n);

    fuzz_current_target = "ipv4";
    for (unsigned long i = 0; i < FUZZ_STACK_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_ipv4_once(&ipv4_seeds[fuzz_rng_below(ipv4_n)]);
    }
    printf("[PASS] fuzz_ipv4 (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_STACK_ITERATIONS, ipv4_n);

    fuzz_current_target = "udp";
    for (unsigned long i = 0; i < FUZZ_STACK_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_udp_once(&udp_seeds[fuzz_rng_below(udp_n)]);
    }
    printf("[PASS] fuzz_udp (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_STACK_ITERATIONS, udp_n);

    fuzz_current_target = "tcp";
    for (unsigned long i = 0; i < FUZZ_STACK_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_tcp_once(&tcp_seeds[fuzz_rng_below(tcp_n)]);
    }
    printf("[PASS] fuzz_tcp (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_STACK_ITERATIONS, tcp_n);
}

static void fuzz_run_dns(void) {
    fuzz_packet_t seeds[8];
    size_t seed_count = 0;
    fuzz_build_dns_seeds(seeds, &seed_count);

    fuzz_current_target = "dns";
    for (unsigned long i = 0; i < FUZZ_DNS_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_dns_once(&seeds[fuzz_rng_below(seed_count)]);
    }
    printf("[PASS] fuzz_dns (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_DNS_ITERATIONS, seed_count);
}

static void fuzz_run_dhcp(void) {
    fuzz_packet_t seeds[5];
    size_t seed_count = 0;
    fuzz_build_dhcp_seeds(seeds, &seed_count);

    fuzz_current_target = "dhcp";
    fuzz_dhcp_route_reset_left = 64;
    for (unsigned long i = 0; i < FUZZ_DHCP_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_dhcp_once(&seeds[fuzz_rng_below(seed_count)]);
    }
    printf("[PASS] fuzz_dhcp (%u iterations, %zu seeds)\n",
           (unsigned)FUZZ_DHCP_ITERATIONS, seed_count);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    fuzz_rng_state = 0x5A45464954454630ULL; /* "ZEFITEF0" */

    timer_init(100);
    ipv4_init();
    dns_resolver_init(dns_get_default_resolver());

    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xF0, 0x01, 0x99 };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&fuzz_dev, "fz0", &mac_addr, 1500, 1000, NET_FLAG_UP, NULL);
    fuzz_dhcp_base_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN;

    fuzz_run_dns();
    fuzz_run_dhcp();
    fuzz_run_stack();

    printf("[PASS] test_net_fuzz: no crashes, hangs or invariant violations\n");
    return 0;
}
