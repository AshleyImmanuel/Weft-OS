/* Host unit test for the AR04/AR05 DHCP wire self-test glue: drives
 * net_wire_selftest_execute() against a mock NIC whose transmit output is
 * captured and answered with synthesized DHCP, ARP, ICMP, and DNS frames,
 * proving the DISCOVER->OFFER->REQUEST->ACK->BOUND exchange plus the
 * route/ARP/unicast path (ICMP echo) and a DNS A query round trip. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/tcp.h"
#include "zefite/net/udp.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/net/net_wire_selftest.h"
#include "zefite/kstring.h"

/* Host Test Stubs */
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

#define MOCK_TX_CAPACITY 64

static uint8_t  g_tx_frames[MOCK_TX_CAPACITY][NET_PKT_BUFFER_SIZE];
static size_t   g_tx_len[MOCK_TX_CAPACITY];
static size_t   g_tx_count;
static size_t   g_tx_arp_requests;
static size_t   g_tx_icmp_requests;
static size_t   g_tx_dns_queries;
static size_t   g_tx_tcp_syn;
static size_t   g_tx_tcp_data;
static size_t   g_tx_tcp_fin;
static size_t   g_tx_http_syn;
static size_t   g_tx_http_req;
static size_t   g_tx_http_fin;
static uint32_t g_tcp_srv_seq;
static uint32_t g_http_srv_seq;

static const uint8_t CLIENT_MAC[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static const uint8_t SERVER_MAC[6] = { 0x52, 0x54, 0x00, 0x12, 0x35, 0x02 };
/* Offered lease 10.0.2.15, server/router 10.0.2.2, resolver 10.0.2.3,
 * mask 255.255.255.0, loopback answer 127.0.0.1 */
static const uint8_t OFFERED_IP[4]   = { 10, 0, 2, 15 };
static const uint8_t SERVER_IP[4]    = { 10, 0, 2, 2 };
static const uint8_t RESOLVER_IP[4]  = { 10, 0, 2, 3 };
static const uint8_t NETMASK_IP[4]   = { 255, 255, 255, 0 };
static const uint8_t BROADCAST_IP[4] = { 255, 255, 255, 255 };
static const uint8_t LOOPBACK_IP[4]  = { 127, 0, 0, 1 };

static uint16_t wire_checksum(const uint8_t *buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += (uint32_t)((buf[i] << 8) | buf[i + 1]);
    }
    if (len & 1U) {
        sum += (uint32_t)(buf[len - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

static void put_opt(uint8_t *opts, size_t *idx, uint8_t code, const uint8_t *data, uint8_t len) {
    opts[(*idx)++] = code;
    opts[(*idx)++] = len;
    memcpy(&opts[*idx], data, len);
    *idx += len;
}

static void inject_rx(net_device_t *dev, const uint8_t *frame, size_t len) {
    TEST_ASSERT(net_queue_push(&dev->rx_queue, frame, len, NET_PKT_F_NONE) == EOK);
}

/* Builds a full Ethernet/IPv4/UDP/DHCP reply frame addressed to the client. */
static size_t build_dhcp_reply(uint8_t *frame, size_t frame_cap,
                               uint8_t msg_type, const uint8_t xid[4],
                               const uint8_t *payload_ip) {
    enum { ETH_H = 14, IP_H = 20, UDP_H = 8, DHCP_BASE = 240, DHCP_MIN = 300 };
    const size_t opt_start = ETH_H + IP_H + UDP_H + DHCP_BASE;
    size_t opt_idx = 0;
    uint8_t msg_opt[1] = { msg_type };
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_MESSAGE_TYPE, msg_opt, 1);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_SUBNET_MASK, NETMASK_IP, 4);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_ROUTER, SERVER_IP, 4);
    uint8_t lease_secs[4] = { 0, 0, 0x0E, 0x10 }; /* 3600 */
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_LEASE_TIME, lease_secs, 4);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_SERVER_ID, SERVER_IP, 4);
    frame[opt_start + opt_idx++] = DHCP_OPT_END;
    while (opt_idx < (DHCP_MIN - DHCP_BASE)) {
        frame[opt_start + opt_idx++] = DHCP_OPT_PAD;
    }
    const size_t dhcp_len = DHCP_BASE + opt_idx;

    /* BOOTREPLY header (240 octets) */
    uint8_t *dhcp = &frame[ETH_H + IP_H + UDP_H];
    memset(dhcp, 0, DHCP_BASE);
    dhcp[0] = DHCP_OP_BOOTREPLY;
    dhcp[1] = DHCP_HTYPE_ETHERNET;
    dhcp[2] = DHCP_HLEN_ETHERNET;
    memcpy(&dhcp[4], xid, 4);          /* xid echoed from the request */
    dhcp[10] = 0x80; dhcp[11] = 0x00;  /* flags = broadcast */
    memcpy(&dhcp[16], payload_ip, 4);  /* yiaddr */
    memcpy(&dhcp[28], CLIENT_MAC, 6);  /* chaddr */
    dhcp[236] = 0x63; dhcp[237] = 0x82; dhcp[238] = 0x53; dhcp[239] = 0x63;

    /* UDP header with checksum 0 (allowed: no checksum generated) */
    uint8_t *udp = &frame[ETH_H + IP_H];
    const uint16_t udp_len = (uint16_t)(UDP_H + dhcp_len);
    udp[0] = 0x00; udp[1] = 67;       /* src port 67 */
    udp[2] = 0x00; udp[3] = 68;       /* dst port 68 */
    udp[4] = (uint8_t)(udp_len >> 8); udp[5] = (uint8_t)(udp_len & 0xFF);
    udp[6] = 0; udp[7] = 0;

    /* IPv4 header */
    uint8_t *ip = &frame[ETH_H];
    const uint16_t ip_total = (uint16_t)(IP_H + udp_len);
    ip[0] = 0x45; ip[1] = 0x00;
    ip[2] = (uint8_t)(ip_total >> 8); ip[3] = (uint8_t)(ip_total & 0xFF);
    ip[4] = 0; ip[5] = 0; ip[6] = 0; ip[7] = 0;
    ip[8] = 64; ip[9] = 17; /* proto UDP */
    ip[10] = 0; ip[11] = 0;
    memcpy(&ip[12], SERVER_IP, 4);
    memcpy(&ip[16], BROADCAST_IP, 4);
    uint16_t csum = wire_checksum(ip, IP_H);
    ip[10] = (uint8_t)(csum >> 8); ip[11] = (uint8_t)(csum & 0xFF);

    /* Ethernet broadcast frame */
    memset(&frame[0], 0xFF, 6);
    memcpy(&frame[6], SERVER_MAC, 6);
    frame[12] = 0x08; frame[13] = 0x00;

    TEST_ASSERT((size_t)(ETH_H + ip_total) <= frame_cap);
    return (size_t)ETH_H + ip_total;
}

/* Answers a captured ARP request for one of the virtual host addresses. */
static void reply_to_arp(net_device_t *dev, const uint8_t *frame, size_t len) {
    TEST_ASSERT(len >= 14 + 28);
    const uint8_t *arp = &frame[14];
    const uint8_t *sender_mac = &arp[8];
    const uint8_t *sender_ip = &arp[14];
    const uint8_t *target_ip = &arp[24];

    net_pkt_t reply;
    TEST_ASSERT(arp_build_reply(&reply, SERVER_MAC,
                                net_ipv4(target_ip[0], target_ip[1], target_ip[2], target_ip[3]),
                                sender_mac,
                                net_ipv4(sender_ip[0], sender_ip[1], sender_ip[2], sender_ip[3])) == EOK);
    /* arp_build_reply already eth-encapsulates (dst = requester MAC). */
    inject_rx(dev, reply.data, reply.length);
}

/* Answers a captured ICMP echo request with a reflected reply. */
static void reply_to_icmp(net_device_t *dev, const uint8_t *frame, size_t len) {
    TEST_ASSERT(len >= 14 + 20 + 8);
    const uint8_t *icmp = &frame[14 + 20];
    TEST_ASSERT(icmp[0] == 8); /* echo request */
    uint16_t id = (uint16_t)((icmp[4] << 8) | icmp[5]);
    uint16_t seq = (uint16_t)((icmp[6] << 8) | icmp[7]);
    const uint8_t *data = &icmp[8];
    size_t data_len = len - 14 - 20 - 8;

    net_pkt_t reply;
    TEST_ASSERT(icmp_build_echo_reply(&reply, id, seq, data, data_len) == EOK);

    uint32_t dst_ip;
    memcpy(&dst_ip, &frame[14 + 12], 4); /* outer IPv4 source = client */
    net_pkt_t ip_pkt;
    TEST_ASSERT(ipv4_build_packet(&ip_pkt,
                                  net_ipv4(SERVER_IP[0], SERVER_IP[1], SERVER_IP[2], SERVER_IP[3]),
                                  dst_ip, IP_PROTO_ICMP, 64,
                                  reply.data, reply.length) == EOK);
    net_pkt_t out;
    TEST_ASSERT(eth_encapsulate(&out, CLIENT_MAC, SERVER_MAC, ETHERTYPE_IPV4,
                                ip_pkt.data, ip_pkt.length) == EOK);
    inject_rx(dev, out.data, out.length);
}

/* Answers a captured DNS A query with a compressed-name response. */
static void reply_to_dns(net_device_t *dev, const uint8_t *frame, size_t len) {
    enum { ETH_H = 14, IP_H = 20, UDP_H = 8 };
    TEST_ASSERT(len >= ETH_H + IP_H + UDP_H + 12);
    const uint8_t *dns = &frame[ETH_H + IP_H + UDP_H];
    const size_t dns_len = len - ETH_H - IP_H - UDP_H;

    /* Copy the question section verbatim: qname (labels to root) + type + class */
    size_t qname_end = 12;
    while (qname_end < dns_len && dns[qname_end] != 0) {
        qname_end += (size_t)dns[qname_end] + 1;
    }
    qname_end++; /* root octet */
    TEST_ASSERT(qname_end + 4 <= dns_len);
    size_t question_len = (qname_end - 12) + 4;

    uint8_t resp[256];
    size_t off = 0;
    memcpy(&resp[off], dns, 2);            /* echo transaction id */
    off += 2;
    resp[off++] = 0x81; resp[off++] = 0x80; /* QR|RD|RA, RCODE 0 */
    resp[off++] = 0x00; resp[off++] = 0x01; /* qdcount */
    resp[off++] = 0x00; resp[off++] = 0x01; /* ancount */
    resp[off++] = 0x00; resp[off++] = 0x00; /* nscount */
    resp[off++] = 0x00; resp[off++] = 0x00; /* arcount */
    memcpy(&resp[off], &dns[12], question_len); /* question */
    off += question_len;
    /* Answer: compressed name pointer to offset 12, A, IN, TTL, RDLENGTH 4 */
    resp[off++] = 0xC0; resp[off++] = 0x0C;
    resp[off++] = 0x00; resp[off++] = 1;    /* type A */
    resp[off++] = 0x00; resp[off++] = 1;    /* class IN */
    resp[off++] = 0x00; resp[off++] = 0x00; resp[off++] = 0x00; resp[off++] = 60;
    resp[off++] = 0x00; resp[off++] = 4;    /* rdlength */
    memcpy(&resp[off], LOOPBACK_IP, 4);
    off += 4;

    /* UDP header with checksum 0 */
    const uint8_t *udp = &frame[ETH_H + IP_H];
    uint16_t client_port = (uint16_t)(((uint16_t)udp[0] << 8) | udp[1]);

    uint8_t out[NET_PKT_BUFFER_SIZE];
    memcpy(&out[0], CLIENT_MAC, 6);        /* eth header: dst client, src server */
    memcpy(&out[6], SERVER_MAC, 6);
    out[12] = 0x08; out[13] = 0x00;

    uint8_t *o_ip = &out[ETH_H];
    uint16_t ip_total = (uint16_t)(IP_H + UDP_H + off);
    o_ip[0] = 0x45; o_ip[1] = 0x00;
    o_ip[2] = (uint8_t)(ip_total >> 8); o_ip[3] = (uint8_t)(ip_total & 0xFF);
    o_ip[4] = 0; o_ip[5] = 0; o_ip[6] = 0; o_ip[7] = 0;
    o_ip[8] = 64; o_ip[9] = IP_PROTO_UDP;
    o_ip[10] = 0; o_ip[11] = 0;
    memcpy(&o_ip[12], RESOLVER_IP, 4);
    memcpy(&o_ip[16], &frame[ETH_H + 12], 4); /* dst = client leased IP */
    uint16_t csum = wire_checksum(o_ip, IP_H);
    o_ip[10] = (uint8_t)(csum >> 8); o_ip[11] = (uint8_t)(csum & 0xFF);

    uint8_t *o_udp = &out[ETH_H + IP_H];
    uint16_t udp_len = (uint16_t)(UDP_H + off);
    o_udp[0] = 0x00; o_udp[1] = 53;
    o_udp[2] = (uint8_t)(client_port >> 8); o_udp[3] = (uint8_t)(client_port & 0xFF);
    o_udp[4] = (uint8_t)(udp_len >> 8); o_udp[5] = (uint8_t)(udp_len & 0xFF);
    o_udp[6] = 0; o_udp[7] = 0;
    memcpy(&out[ETH_H + IP_H + UDP_H], resp, off);

    inject_rx(dev, out, (size_t)ETH_H + ip_total);
}

/* Answers captured TCP segments for echo (10.0.2.100:7777) and HTTP (10.0.2.100:8080). */
static void send_tcp_reply(net_device_t *dev, uint32_t client_ip,
                           uint16_t srv_port, uint16_t client_port,
                           uint32_t seq, uint32_t ack, uint8_t flags,
                           const void *payload, size_t payload_len) {
    uint32_t srv_ip = net_ipv4(10, 0, 2, 100);
    net_pkt_t seg;
    TEST_ASSERT(tcp_build_segment(&seg, srv_ip, client_ip, srv_port, client_port,
                                  seq, ack, flags, TCP_DEFAULT_WINDOW,
                                  payload, payload_len) == EOK);
    net_pkt_t ip_pkt;
    TEST_ASSERT(ipv4_build_packet(&ip_pkt, srv_ip, client_ip, IP_PROTO_TCP, 64,
                                  seg.data, seg.length) == EOK);
    net_pkt_t out;
    TEST_ASSERT(eth_encapsulate(&out, CLIENT_MAC, SERVER_MAC, ETHERTYPE_IPV4,
                                ip_pkt.data, ip_pkt.length) == EOK);
    inject_rx(dev, out.data, out.length);
}

static void reply_to_tcp(net_device_t *dev, const uint8_t *frame, size_t len) {
    enum { ETH_H = 14, IP_H = 20 };
    TEST_ASSERT(len >= ETH_H + IP_H + TCP_HEADER_MIN_LEN);
    /* Slice strictly to IPv4 total length so Ethernet 60-byte padding is not
     * mistaken for TCP payload octets. */
    uint16_t ip_total = (uint16_t)(((uint16_t)frame[ETH_H + 2] << 8) | frame[ETH_H + 3]);
    TEST_ASSERT(ip_total >= IP_H + TCP_HEADER_MIN_LEN && (size_t)ETH_H + ip_total <= len);
    uint32_t client_ip = 0;
    memcpy(&client_ip, &frame[ETH_H + 12], 4);
    tcp_header_t hdr;
    const void *payload = NULL;
    size_t payload_len = 0;
    TEST_ASSERT(tcp_parse_segment(&frame[ETH_H + IP_H], (size_t)(ip_total - IP_H),
                                  &hdr, &payload, &payload_len) == EOK);
    uint16_t client_port = hdr.src_port;
    uint16_t srv_port = hdr.dest_port;
    uint32_t c_seq = hdr.seq_num;

    if (srv_port == 8080U) {
        if ((hdr.flags & TCP_FLAG_SYN) != 0U && (hdr.flags & TCP_FLAG_ACK) == 0U) {
            g_tx_http_syn++;
            g_http_srv_seq = 0x20304050U;
            send_tcp_reply(dev, client_ip, srv_port, client_port, g_http_srv_seq, c_seq + 1U,
                           TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0U);
            g_http_srv_seq++;
        } else if (payload_len > 0U) {
            static const char http_resp[] =
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: text/plain\r\n\r\n"
                "7\r\nzefite-\r\n7\r\nhttp-ok\r\n0\r\n\r\n";
            g_tx_http_req++;
            TEST_ASSERT(payload_len >= 22U);
            TEST_ASSERT(memcmp(payload, "GET /health HTTP/1.0\r\n", 22U) == 0);
            send_tcp_reply(dev, client_ip, srv_port, client_port, g_http_srv_seq,
                           c_seq + (uint32_t)payload_len,
                           TCP_FLAG_ACK | TCP_FLAG_PSH,
                           http_resp, sizeof(http_resp) - 1U);
            g_http_srv_seq += (uint32_t)(sizeof(http_resp) - 1U);
        } else if ((hdr.flags & TCP_FLAG_FIN) != 0U) {
            g_tx_http_fin++;
            send_tcp_reply(dev, client_ip, srv_port, client_port, g_http_srv_seq, c_seq + 1U,
                           TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0U);
            g_http_srv_seq++;
        }
        return;
    }

    if ((hdr.flags & TCP_FLAG_SYN) != 0U && (hdr.flags & TCP_FLAG_ACK) == 0U) {
        g_tx_tcp_syn++;
        g_tcp_srv_seq = 0x10203040U;
        send_tcp_reply(dev, client_ip, srv_port, client_port, g_tcp_srv_seq, c_seq + 1U,
                       TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0U);
        g_tcp_srv_seq++;
    } else if (payload_len > 0U) {
        g_tx_tcp_data++;
        send_tcp_reply(dev, client_ip, srv_port, client_port, g_tcp_srv_seq,
                       c_seq + (uint32_t)payload_len,
                       TCP_FLAG_ACK | TCP_FLAG_PSH, payload, payload_len);
        g_tcp_srv_seq += (uint32_t)payload_len;
    } else if ((hdr.flags & TCP_FLAG_FIN) != 0U) {
        g_tx_tcp_fin++;
        send_tcp_reply(dev, client_ip, srv_port, client_port, g_tcp_srv_seq, c_seq + 1U,
                       TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0U);
        g_tcp_srv_seq++;
    }
}

static int mock_transmit(net_device_t *dev, const void *frame, size_t length) {
    TEST_ASSERT(g_tx_count < MOCK_TX_CAPACITY);
    TEST_ASSERT(length <= NET_PKT_BUFFER_SIZE && length >= 42);
    memcpy(g_tx_frames[g_tx_count], frame, length);
    g_tx_len[g_tx_count] = length;
    const uint8_t *cur = g_tx_frames[g_tx_count];
    size_t cur_len = length;
    g_tx_count++;

    uint16_t ethertype = (uint16_t)((cur[12] << 8) | cur[13]);
    if (ethertype == ETHERTYPE_ARP) {
        g_tx_arp_requests++;
        reply_to_arp(dev, cur, cur_len);
        return EOK;
    }
    if (ethertype == ETHERTYPE_IPV4) {
        uint8_t proto = cur[14 + 9];
        if (proto == IP_PROTO_ICMP) {
            g_tx_icmp_requests++;
            reply_to_icmp(dev, cur, cur_len);
            return EOK;
        }
        if (proto == IP_PROTO_UDP) {
            const uint8_t *udp = &cur[14 + 20];
            uint16_t dport = (uint16_t)((udp[2] << 8) | udp[3]);
            if (dport == 53) {
                g_tx_dns_queries++;
                reply_to_dns(dev, cur, cur_len);
                return EOK;
            }
        }
        if (proto == IP_PROTO_TCP) {
            reply_to_tcp(dev, cur, cur_len);
            return EOK;
        }
    }

    /* DHCP: echo the captured xid; DISCOVER is answered with an OFFER, the
     * REQUEST with an ACK, mirroring the QEMU slirp server. */
    const uint8_t *xid = &cur[42 + 4];
    uint8_t reply[NET_PKT_BUFFER_SIZE];
    size_t reply_len = build_dhcp_reply(reply, sizeof(reply),
                                        g_tx_count == 1 ? DHCP_MSG_OFFER : DHCP_MSG_ACK,
                                        xid, OFFERED_IP);
    inject_rx(dev, reply, reply_len);
    return EOK;
}

static int mock_receive(net_device_t *dev, void *buf, size_t max_len, size_t *actual_len) {
    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

static uint8_t dhcp_msg_type(const uint8_t *frame, size_t len) {
    /* DHCP options begin at 42 + 240; scan for option 53. */
    const size_t opts_off = 42 + 240;
    if (len <= opts_off) {
        return 0;
    }
    size_t i = opts_off;
    while (i < len) {
        uint8_t opt = frame[i++];
        if (opt == DHCP_OPT_PAD) {
            continue;
        }
        if (opt == DHCP_OPT_END || i >= len) {
            break;
        }
        uint8_t opt_len = frame[i++];
        if (i + opt_len > len) {
            break;
        }
        if (opt == DHCP_OPT_MESSAGE_TYPE && opt_len >= 1) {
            return frame[i];
        }
        i += opt_len;
    }
    return 0;
}

static void find_dhcp_opt(const uint8_t *frame, size_t len, uint8_t code, uint8_t out[4]) {
    const size_t opts_off = 42 + 240;
    size_t i = opts_off;
    memset(out, 0, 4);
    TEST_ASSERT(len > opts_off);
    while (i < len) {
        uint8_t opt = frame[i++];
        if (opt == DHCP_OPT_PAD) {
            continue;
        }
        if (opt == DHCP_OPT_END || i >= len) {
            break;
        }
        uint8_t opt_len = frame[i++];
        if (i + opt_len > len) {
            break;
        }
        if (opt == code && opt_len == 4) {
            memcpy(out, &frame[i], 4);
            return;
        }
        i += opt_len;
    }
    TEST_ASSERT(!"option not found");
}

static void reset_mock(void) {
    memset(g_tx_frames, 0, sizeof(g_tx_frames));
    memset(g_tx_len, 0, sizeof(g_tx_len));
    g_tx_count = 0;
    g_tx_arp_requests = 0;
    g_tx_icmp_requests = 0;
    g_tx_dns_queries = 0;
    g_tx_tcp_syn = 0;
    g_tx_tcp_data = 0;
    g_tx_tcp_fin = 0;
    g_tx_http_syn = 0;
    g_tx_http_req = 0;
    g_tx_http_fin = 0;
    g_tcp_srv_seq = 0;
    g_http_srv_seq = 0;
}

static void test_wire_exchange_reaches_bound(void) {
    reset_mock();

    /* The execute path dispatches through the live eth/ARP/IPv4/UDP/TCP/ICMP
     * registries. */
    eth_registry_init(eth_get_default_registry());
    arp_init();
    ipv4_init();
    icmp_init();
    udp_init();
    tcp_init();

    net_device_t dev;
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, CLIENT_MAC, 6);
    static const net_device_ops_t ops = {
        .transmit = mock_transmit,
        .receive  = mock_receive,
    };
    TEST_ASSERT(net_device_init(&dev, "net0", &mac_addr, 1500, 1000,
                                NET_FLAG_UP, &ops) == EOK);

    TEST_ASSERT(net_wire_selftest_execute(&dev) == EOK);

    TEST_ASSERT(g_tx_arp_requests >= 1);
    TEST_ASSERT(g_tx_icmp_requests >= 1);
    TEST_ASSERT(g_tx_dns_queries == 1);
    TEST_ASSERT(g_tx_tcp_syn == 1);
    TEST_ASSERT(g_tx_tcp_data == 1);
    TEST_ASSERT(g_tx_tcp_fin == 1);
    TEST_ASSERT(g_tx_http_syn == 1);
    TEST_ASSERT(g_tx_http_req == 1);
    TEST_ASSERT(g_tx_http_fin == 1);
    TEST_ASSERT(g_tx_count >= 3);
    TEST_ASSERT(dhcp_msg_type(g_tx_frames[0], g_tx_len[0]) == DHCP_MSG_DISCOVER);

    /* Exactly one REQUEST and one echo exchange: the mock answers every
     * frame, so no transport-level retry is needed after ARP resolves. */
    size_t requests = 0;
    for (size_t i = 0; i < g_tx_count; i++) {
        if (dhcp_msg_type(g_tx_frames[i], g_tx_len[i]) == DHCP_MSG_REQUEST) {
            requests++;
        }
    }
    TEST_ASSERT(requests == 1);
    TEST_ASSERT(g_tx_icmp_requests == 1);

    /* The REQUEST must repeat the offered address and server identifier. */
    uint8_t wire_opt[4];
    find_dhcp_opt(g_tx_frames[1], g_tx_len[1], DHCP_OPT_REQUESTED_IP, wire_opt);
    TEST_ASSERT(memcmp(wire_opt, OFFERED_IP, 4) == 0);
    find_dhcp_opt(g_tx_frames[1], g_tx_len[1], DHCP_OPT_SERVER_ID, wire_opt);
    TEST_ASSERT(memcmp(wire_opt, SERVER_IP, 4) == 0);

    dhcp_client_t *client = dhcp_get_default_client();
    TEST_ASSERT(dhcp_client_get_state(client) == DHCP_STATE_BOUND);

    dhcp_lease_t lease;
    TEST_ASSERT(dhcp_client_get_lease(client, &lease) == EOK);
    TEST_ASSERT(lease.valid);
    TEST_ASSERT(memcmp(&lease.ip, OFFERED_IP, 4) == 0);
    TEST_ASSERT(memcmp(&lease.server_id, SERVER_IP, 4) == 0);
    TEST_ASSERT(memcmp(&lease.gateway, SERVER_IP, 4) == 0);
    TEST_ASSERT(memcmp(&lease.netmask, NETMASK_IP, 4) == 0);

    /* The ACK path applies the lease to the device. */
    TEST_ASSERT(memcmp(&dev.ipv4_addr, OFFERED_IP, 4) == 0);
    TEST_ASSERT(memcmp(&dev.ipv4_gateway, SERVER_IP, 4) == 0);
    TEST_ASSERT(memcmp(&dev.ipv4_subnet, NETMASK_IP, 4) == 0);

    /* The ICMP leg learned the gateway MAC through the wire ARP exchange. */
    uint8_t gw_mac[ETH_ALEN];
    TEST_ASSERT(arp_table_lookup(arp_get_default_table(),
                                 net_ipv4(10, 0, 2, 2), gw_mac) == EOK);
    TEST_ASSERT(memcmp(gw_mac, SERVER_MAC, ETH_ALEN) == 0);
}

static void test_unusable_device_fails_fast(void) {
    reset_mock();

    net_device_t dev;
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, CLIENT_MAC, 6);
    static const net_device_ops_t ops = {
        .transmit = mock_transmit,
        .receive  = mock_receive,
    };
    /* Link down: nothing may be transmitted. */
    TEST_ASSERT(net_device_init(&dev, "net0", &mac_addr, 1500, 1000,
                                NET_FLAG_NONE, &ops) == EOK);
    TEST_ASSERT(net_wire_selftest_execute(&dev) == -ENODEV);
    TEST_ASSERT(g_tx_count == 0);

    /* Missing device entirely. */
    TEST_ASSERT(net_wire_selftest_execute(NULL) == -ENODEV);
}

int main(void) {
    test_wire_exchange_reaches_bound();
    test_unusable_device_fails_fast();
    printf("net_wire_selftest host tests passed\n");
    return 0;
}
