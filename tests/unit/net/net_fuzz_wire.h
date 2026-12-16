#pragma once

/* Shared harness pieces for the network dispatch fuzz targets: deterministic
   seed frames, the transmit-capture device and the mutation/revive helpers.
   Header-only on purpose: every fuzz executable is a single translation unit
   that includes this once, so the statics below are per-executable state. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/device.h"
#include "zefite/kstring.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/timer.h"

#define FUZZ_MAX_FRAME 640
#define FUZZ_TX_BOUND  8

/* FULL_CORE references the PIT tick source; host tests never program it. */
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define FUZZ_WIRE_CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "net_fuzz_wire check failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

/* Deterministic PRNG, same discipline as test_net_fuzz.c: fixed seed, fixed
   iteration counts, failures reproducible from the report line. */
static uint64_t fuzz_rng_state;

static inline uint64_t fuzz_rng_next(void) {
    fuzz_rng_state ^= fuzz_rng_state << 13;
    fuzz_rng_state ^= fuzz_rng_state >> 7;
    fuzz_rng_state ^= fuzz_rng_state << 17;
    return fuzz_rng_state;
}

static inline size_t fuzz_rng_below(size_t bound) {
    return (size_t)(fuzz_rng_next() % (uint64_t)bound);
}

typedef struct fuzz_frame {
    uint8_t data[FUZZ_MAX_FRAME];
    size_t  len;
} fuzz_frame_t;

/* Seed frames are assembled at explicit wire offsets with big-endian helpers.
   Packed-struct punning would overlay offset 0 inside the Ethernet header,
   so it must not be used to write L3/L4 fields. */
typedef uint8_t fuzz_frame_buf_t[FUZZ_MAX_FRAME];

static inline void fuzz_put16(uint8_t* buf, size_t off, uint16_t v) {
    buf[off] = (uint8_t)(v >> 8);
    buf[off + 1] = (uint8_t)v;
}

static inline void fuzz_put32(uint8_t* buf, size_t off, uint32_t v) {
    buf[off] = (uint8_t)(v >> 24);
    buf[off + 1] = (uint8_t)(v >> 16);
    buf[off + 2] = (uint8_t)(v >> 8);
    buf[off + 3] = (uint8_t)v;
}

static inline void fuzz_put_ipv4(uint8_t* buf, size_t off, uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    buf[off] = a;
    buf[off + 1] = b;
    buf[off + 2] = c;
    buf[off + 3] = d;
}

static inline size_t fuzz_write_eth_header(uint8_t* buf, const uint8_t* dest, uint16_t ethertype) {
    memcpy(buf, dest, 6);
    memcpy(&buf[6], "\x52\x54\x00\xf0\x02\x99", 6);
    fuzz_put16(buf, 12, ethertype);
    return 14;
}

/* Transmit capture: the kernel egress path hands frames here instead of a
   hardware queue. */
static unsigned long fuzz_tx_count; /* frames since the last fuzz_tx_reset */
static unsigned long fuzz_tx_total; /* frames since the last fuzz_tx_total_reset */
static uint8_t fuzz_tx_last[64];
static size_t fuzz_tx_last_len;

static inline void fuzz_tx_reset(void) {
    fuzz_tx_count = 0;
    fuzz_tx_last_len = 0;
}

static inline void fuzz_tx_total_reset(void) {
    fuzz_tx_total = 0;
}

static int fuzz_capture_transmit(struct net_device* dev, const void* frame, size_t length) {
    (void)dev;
    fuzz_tx_count++;
    fuzz_tx_total++;
    if (frame && length > 0 && length <= sizeof(fuzz_tx_last)) {
        memcpy(fuzz_tx_last, frame, length);
        fuzz_tx_last_len = length;
    }
    return EOK;
}

static int fuzz_ops_receive_stub(struct net_device* dev, void* buf, size_t max_len, size_t* actual_len) {
    (void)dev; (void)buf; (void)max_len;
    if (actual_len) {
        *actual_len = 0;
    }
    return -ENOSYS;
}

static int fuzz_ops_link_stub(struct net_device* dev, bool up) {
    (void)dev; (void)up;
    return EOK;
}

static int fuzz_ops_stats_stub(struct net_device* dev, net_stats_t* stats_out) {
    (void)dev;
    if (stats_out) {
        memset(stats_out, 0, sizeof(*stats_out));
    }
    return EOK;
}

static const net_device_ops_t fuzz_capture_ops = {
    fuzz_capture_transmit,
    fuzz_ops_receive_stub,
    fuzz_ops_link_stub,
    fuzz_ops_stats_stub,
};

static net_device_t fuzz_dev;
static udp_socket_t* fuzz_bound_sock;
static size_t fuzz_arp_reset_left;

static void fuzz_capture_init(void) {
    timer_init(100);
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());
    arp_init();
    ipv4_init();
    icmp_init();
    udp_init();
    tcp_init();

    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xF0, 0x02, 0x99 };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&fuzz_dev, "fz1", &mac_addr, 1500, 1000, NET_FLAG_UP,
                    &fuzz_capture_ops);
    net_device_set_ipv4(&fuzz_dev,
                        net_ipv4(10, 0, 0, 5),
                        net_ipv4(255, 255, 255, 0),
                        0);

    /* Default route through the capture device: egress reaches
       fuzz_capture_transmit instead of real hardware. */
    FUZZ_WIRE_CHECK(ipv4_route_add(ipv4_get_default_routing_table(),
                                   0, 0, 0,
                                   &fuzz_dev, 10, ROUTE_FLAG_UP) == EOK);
    FUZZ_WIRE_CHECK(udp_socket_create(&fuzz_bound_sock) == EOK);
    FUZZ_WIRE_CHECK(udp_socket_bind(fuzz_bound_sock, 0, 5353) == EOK);
    fuzz_arp_reset_left = 64;
}

static void fuzz_capture_drain_socket(void) {
    if (fuzz_bound_sock) {
        uint8_t sink[128];
        size_t got = 0;
        while (udp_socket_recv(fuzz_bound_sock, sink, sizeof(sink), &got) == EOK) {
            /* discard */
        }
    }
}

static void fuzz_arp_periodic_reset(void) {
    if (--fuzz_arp_reset_left == 0) {
        arp_table_clear(arp_get_default_table());
        fuzz_arp_reset_left = 64;
    }
}

static void fuzz_build_seeds(fuzz_frame_t* seeds, size_t* out_count) {
    size_t n = 0;
    fuzz_frame_buf_t b;
    size_t off;
    uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t devmac[6] = { 0x52, 0x54, 0x00, 0xF0, 0x02, 0x99 };
    uint32_t local_ip = net_ipv4(10, 0, 0, 5);
    uint32_t remote_ip = net_ipv4(10, 0, 0, 77);

    /* S0: ICMP echo request for us (echo reply egress path) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, bcast, ETHERTYPE_IPV4);
    b[off] = 0x45; off++;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 8 + 4); off += 2;         /* total length */
    fuzz_put16(b, off, 0x1234); off += 2;             /* id */
    fuzz_put16(b, off, 0x4000); off += 2;             /* DF, no fragment */
    b[off++] = 64;                                    /* TTL */
    b[off++] = IP_PROTO_ICMP;
    off += 2;                                         /* checksum placeholder */
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    /* ICMP echo request with valid checksum */
    size_t icmp_off = off;
    b[off] = ICMP_TYPE_ECHO_REQUEST; off++;
    b[off++] = 0;
    off += 2;                                         /* checksum placeholder */
    fuzz_put16(b, off, 0x2A01); off += 2;             /* identifier */
    fuzz_put16(b, off, 1); off += 2;                  /* sequence */
    b[off++] = 0xDE; b[off++] = 0xAD;
    b[off++] = 0xBE; b[off++] = 0xEF;
    fuzz_put16(b, icmp_off + 2, net_checksum(&b[icmp_off], off - icmp_off));
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S1: UDP to an unbound port (destination-unreachable egress path) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, ETHERTYPE_IPV4);
    b[off++] = 0x45;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 8 + 2); off += 2;
    fuzz_put16(b, off, 0x2222); off += 2;
    fuzz_put16(b, off, 0x4000); off += 2;
    b[off++] = 64;
    b[off++] = IP_PROTO_UDP;
    off += 2;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    fuzz_put16(b, off, 40000); off += 2;              /* src port */
    fuzz_put16(b, off, 9); off += 2;                  /* unbound dest port */
    fuzz_put16(b, off, 10); off += 2;                 /* UDP length */
    off += 2;                                         /* checksum 0 = none */
    off += 2;                                         /* payload */
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S2: TCP SYN to an unbound port with a valid checksum (RST path) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, ETHERTYPE_IPV4);
    b[off++] = 0x45;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 20); off += 2;
    fuzz_put16(b, off, 0x3333); off += 2;
    fuzz_put16(b, off, 0x4000); off += 2;
    b[off++] = 64;
    b[off++] = IP_PROTO_TCP;
    off += 2;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    {
        size_t tcp_off = off;
        fuzz_put16(b, off, 51000); off += 2;          /* src port */
        fuzz_put16(b, off, 80); off += 2;             /* unbound dest port */
        fuzz_put32(b, off, 0x1000); off += 4;         /* sequence */
        off += 4;                                     /* ack number */
        b[off++] = 0x50;                              /* data offset 5 words */
        b[off++] = TCP_FLAG_SYN;
        fuzz_put16(b, off, 1000); off += 2;           /* window */
        off += 2;                                     /* checksum placeholder */
        off += 2;                                     /* urgent pointer */
        fuzz_put16(b, tcp_off + 16, tcp_checksum(remote_ip, local_ip, &b[tcp_off], off - tcp_off));
    }
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S3: ARP request for our address (ARP reply egress path) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, bcast, ETHERTYPE_ARP);
    fuzz_put16(b, off, ARP_HTYPE_ETHERNET); off += 2;
    fuzz_put16(b, off, ARP_PTYPE_IPV4); off += 2;
    b[off++] = ARP_HLEN_ETHERNET;
    b[off++] = ARP_PLEN_IPV4;
    fuzz_put16(b, off, ARP_OP_REQUEST); off += 2;
    memcpy(&b[off], "\x52\x54\x00\x77\x88\x99", 6); off += 6;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;    /* sender protocol addr */
    off += 6;                                         /* target hardware addr */
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;     /* target: our address */
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S4: TCP RST/ACK to an unbound port */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, ETHERTYPE_IPV4);
    b[off++] = 0x45;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 20); off += 2;
    fuzz_put16(b, off, 0x4444); off += 2;
    fuzz_put16(b, off, 0x4000); off += 2;
    b[off++] = 64;
    b[off++] = IP_PROTO_TCP;
    off += 2;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    {
        size_t tcp_off = off;
        fuzz_put16(b, off, 51001); off += 2;          /* src port */
        fuzz_put16(b, off, 81); off += 2;             /* unbound dest port */
        off += 4;                                     /* sequence */
        fuzz_put32(b, off, 0x2000); off += 4;         /* ack number */
        b[off++] = 0x50;                              /* data offset 5 words */
        b[off++] = TCP_FLAG_RST | TCP_FLAG_ACK;
        fuzz_put16(b, off, 1000); off += 2;           /* window */
        off += 2;                                     /* checksum placeholder */
        off += 2;                                     /* urgent pointer */
        fuzz_put16(b, tcp_off + 16, tcp_checksum(remote_ip, local_ip, &b[tcp_off], off - tcp_off));
    }
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S5: UDP to our bound socket (socket delivery path) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, ETHERTYPE_IPV4);
    b[off++] = 0x45;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 8 + 3); off += 2;
    fuzz_put16(b, off, 0x5555); off += 2;
    fuzz_put16(b, off, 0x4000); off += 2;
    b[off++] = 64;
    b[off++] = IP_PROTO_UDP;
    off += 2;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    fuzz_put16(b, off, 40001); off += 2;              /* src port */
    fuzz_put16(b, off, 5353); off += 2;               /* bound dest port */
    fuzz_put16(b, off, 11); off += 2;                 /* UDP length */
    off += 2;                                         /* checksum 0 = none */
    b[off++] = 0xCA; b[off++] = 0xFE; b[off++] = 0xBA;
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S6: IPv4 with an unregistered protocol (L4 lookup miss) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, ETHERTYPE_IPV4);
    b[off++] = 0x45;
    b[off++] = 0;
    fuzz_put16(b, off, 20 + 2); off += 2;
    fuzz_put16(b, off, 0x6666); off += 2;
    fuzz_put16(b, off, 0x4000); off += 2;
    b[off++] = 64;
    b[off++] = 99;
    off += 2;
    fuzz_put_ipv4(b, off, 10, 0, 0, 77); off += 4;
    fuzz_put_ipv4(b, off, 10, 0, 0, 5); off += 4;
    fuzz_put16(b, 24, net_checksum(&b[14], 20));
    off += 2;
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    /* S7: frame with an unregistered ethertype (L2 lookup miss) */
    memset(b, 0, sizeof(b));
    off = fuzz_write_eth_header(b, devmac, 0x8137);
    for (size_t i = 14; i < 26; i++) {
        b[i] = 0x5A;
    }
    off += 12;
    memcpy(seeds[n].data, b, off);
    seeds[n].len = off;
    n++;

    *out_count = n;
}

/* Mutations: bit flips, byte overwrites, truncation and splices. */
static inline size_t fuzz_mutate(uint8_t* buf, size_t len) {
    size_t ops = 1 + fuzz_rng_below(4);
    for (size_t i = 0; i < ops; i++) {
        switch (fuzz_rng_below(4)) {
            case 0:
                buf[fuzz_rng_below(len)] ^= (uint8_t)(1u << fuzz_rng_below(8));
                break;
            case 1:
                buf[fuzz_rng_below(len)] = (uint8_t)fuzz_rng_next();
                break;
            case 2:
                if (len > 15) {
                    len = 15 + fuzz_rng_below(len - 15);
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
            default:
                break;
        }
    }
    return len;
}

/* Restores a coherent, checksummed IPv4 packet around mutated bytes so the
   deep L4 paths stay reachable under mutation, not just the ingress rejects. */
static inline void fuzz_revive_packet(uint8_t* buf, size_t len) {
    if (len < 14 + 20 + 1) {
        return;
    }
    uint8_t* ip = &buf[14];
    size_t ip_len = len - 14;

    fuzz_put16(buf, 12, ETHERTYPE_IPV4);
    ip[0] = 0x45;
    ip[1] = 0;
    ip[8] = 64;
    ip[6] = 0x40; ip[7] = 0x00;
    uint16_t total = (uint16_t)(ip_len > 0xFFFF ? 0xFFFF : ip_len);
    fuzz_put16(ip, 2, total);
    fuzz_put_ipv4(ip, 16, 10, 0, 0, 5);
    ip[10] = 0; ip[11] = 0;
    fuzz_put16(ip, 10, net_checksum(ip, 20));

    uint8_t* l4 = ip + 20;
    size_t l4_len = ip_len - 20;
    if (ip[9] == IP_PROTO_UDP && l4_len >= UDP_HEADER_LEN) {
        fuzz_put16(l4, 4, (uint16_t)l4_len);
        l4[6] = 0; l4[7] = 0;
    } else if (ip[9] == IP_PROTO_TCP && l4_len >= TCP_HEADER_MIN_LEN) {
        l4[12] = 0x50;
        uint32_t src, dst;
        memcpy(&src, &ip[12], 4);
        memcpy(&dst, &ip[16], 4);
        fuzz_put16(l4, 16, tcp_checksum(src, dst, l4, l4_len));
    } else if (ip[9] == IP_PROTO_ICMP && l4_len >= 8) {
        l4[2] = 0; l4[3] = 0;
        fuzz_put16(l4, 2, net_checksum(l4, l4_len));
    }
}
