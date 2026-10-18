#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/udp.h"
#include "zefite/net/icmp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/drivers/loopback.h"
#include "zefite/device.h"

/* Test Assertion Helper */
#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

/* 1. Header Layout, Field Offsets, and Constants */
static void test_udp_wire_header_layout_and_constants(void) {
    TEST_ASSERT(sizeof(udp_header_t) == 8);
    TEST_ASSERT(sizeof(udp_pseudo_header_t) == 12);

    udp_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));

    hdr.src_port = net_htons(53);
    hdr.dest_port = net_htons(1024);
    hdr.length = net_htons(8 + 32);
    hdr.checksum = net_htons(0xABCD);

    uint8_t* base = (uint8_t*)&hdr;
    TEST_ASSERT((uint8_t*)&hdr.src_port - base == 0);
    TEST_ASSERT((uint8_t*)&hdr.dest_port - base == 2);
    TEST_ASSERT((uint8_t*)&hdr.length - base == 4);
    TEST_ASSERT((uint8_t*)&hdr.checksum - base == 6);

    printf("[PASS] test_udp_wire_header_layout_and_constants\n");
}

/* 2. Packet Serialization and Deserialization */
static void test_udp_serialization_and_parsing(void) {
    net_pkt_t pkt;
    const char* payload = "ZEFITE_UDP_TEST_PAYLOAD";
    size_t payload_len = strlen(payload);

    uint32_t src_ip = net_ipv4(192, 168, 1, 10);
    uint32_t dest_ip = net_ipv4(192, 168, 1, 20);
    uint16_t src_port = 5000;
    uint16_t dest_port = 6000;

    int rc = udp_build_packet(&pkt, src_ip, dest_ip, src_port, dest_port, payload, payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == UDP_HEADER_LEN + payload_len);

    const udp_header_t* wire_hdr = (const udp_header_t*)pkt.data;
    TEST_ASSERT(net_ntohs(wire_hdr->src_port) == 5000);
    TEST_ASSERT(net_ntohs(wire_hdr->dest_port) == 6000);
    TEST_ASSERT(net_ntohs(wire_hdr->length) == UDP_HEADER_LEN + payload_len);
    TEST_ASSERT(wire_hdr->checksum != 0);

    /* Parse packet */
    udp_header_t parsed_hdr;
    const void* out_payload = NULL;
    size_t out_len = 0;

    rc = udp_parse_packet(pkt.data, pkt.length, &parsed_hdr, &out_payload, &out_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(net_ntohs(parsed_hdr.src_port) == 5000);
    TEST_ASSERT(net_ntohs(parsed_hdr.dest_port) == 6000);
    TEST_ASSERT(out_len == payload_len);
    TEST_ASSERT(memcmp(out_payload, payload, payload_len) == 0);

    printf("[PASS] test_udp_serialization_and_parsing\n");
}

/* 3. RFC 768 Pseudo-Header Checksum Verification */
static void test_udp_checksum_rfc768(void) {
    uint32_t src = net_ipv4(10, 0, 0, 1);
    uint32_t dest = net_ipv4(10, 0, 0, 2);

    /* Test 1: Even length datagram */
    net_pkt_t pkt_even;
    const char* even_data = "1234"; /* 4 bytes data + 8 bytes hdr = 12 bytes */
    int rc = udp_build_packet(&pkt_even, src, dest, 1234, 5678, even_data, 4);
    TEST_ASSERT(rc == EOK);

    uint16_t csum_even = udp_checksum(src, dest, pkt_even.data, pkt_even.length);
    udp_header_t* hdr_even = (udp_header_t*)pkt_even.data;
    TEST_ASSERT(net_ntohs(hdr_even->checksum) == csum_even);

    /* Test 2: Odd length datagram (padding zero byte) */
    net_pkt_t pkt_odd;
    const char* odd_data = "12345"; /* 5 bytes data + 8 bytes hdr = 13 bytes */
    rc = udp_build_packet(&pkt_odd, src, dest, 1234, 5678, odd_data, 5);
    TEST_ASSERT(rc == EOK);

    uint16_t csum_odd = udp_checksum(src, dest, pkt_odd.data, pkt_odd.length);
    udp_header_t* hdr_odd = (udp_header_t*)pkt_odd.data;
    TEST_ASSERT(net_ntohs(hdr_odd->checksum) == csum_odd);

    /* Test 3: RFC 768 Zero Checksum: Zero denotes transmitter generated no checksum */
    /* When incoming packet has checksum == 0, it must be accepted */
    net_pkt_t pkt_zero;
    rc = udp_build_packet(&pkt_zero, src, dest, 1234, 5678, "NO_CSUM", 7);
    TEST_ASSERT(rc == EOK);
    udp_header_t* hdr_zero = (udp_header_t*)pkt_zero.data;
    hdr_zero->checksum = 0; /* Clear checksum */

    /* Verify rx_handler accepts 0 checksum */
    udp_init();
    udp_socket_t* sock = NULL;
    rc = udp_socket_create(&sock);
    TEST_ASSERT(rc == EOK);
    rc = udp_socket_bind(sock, dest, 5678);
    TEST_ASSERT(rc == EOK);

    ipv4_header_t ip_hdr;
    memset(&ip_hdr, 0, sizeof(ip_hdr));
    ip_hdr.src_ip = src;
    ip_hdr.dest_ip = dest;
    ip_hdr.protocol = IP_PROTO_UDP;

    net_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.ipv4_addr = dest;

    rc = udp_rx_handler(&dev, &ip_hdr, pkt_zero.data, pkt_zero.length);
    TEST_ASSERT(rc == EOK);

    uint8_t rx_buf[64];
    size_t rx_len = 0;
    rc = udp_socket_recv(sock, rx_buf, sizeof(rx_buf), &rx_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(rx_len == 7);
    TEST_ASSERT(memcmp(rx_buf, "NO_CSUM", 7) == 0);

    /* Test 4: Corrupted checksum must be rejected */
    hdr_zero->checksum = net_htons(0x1234); /* Wrong checksum */
    rc = udp_rx_handler(&dev, &ip_hdr, pkt_zero.data, pkt_zero.length);
    TEST_ASSERT(rc == -EINVAL);

    udp_stats_t stats;
    udp_get_stats(&stats);
    TEST_ASSERT(stats.bad_checksum == 1);

    udp_socket_close(sock);
    printf("[PASS] test_udp_checksum_rfc768\n");
}

/* 4. Socket Allocation, Ephemeral Ports, and Port Conflict Detection */
static void test_udp_socket_lifecycle_and_binding(void) {
    udp_init();

    udp_socket_t* sockets[UDP_MAX_SOCKETS];
    for (size_t i = 0; i < UDP_MAX_SOCKETS; i++) {
        int rc = udp_socket_create(&sockets[i]);
        TEST_ASSERT(rc == EOK);
        TEST_ASSERT(sockets[i]->active == true);
    }

    /* Table full: next allocation must fail */
    udp_socket_t* overflow = NULL;
    int rc = udp_socket_create(&overflow);
    TEST_ASSERT(rc == -ENOSPC);

    /* Bind socket 0 to port 8080 */
    rc = udp_socket_bind(sockets[0], 0, 8080);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sockets[0]->local_port == 8080);

    /* Binding socket 1 to port 8080 on same wildcard IP must fail with -EADDRINUSE */
    rc = udp_socket_bind(sockets[1], 0, 8080);
    TEST_ASSERT(rc == -EADDRINUSE);

    /* Ephemeral port binding (port 0) */
    rc = udp_socket_bind(sockets[1], 0, 0);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sockets[1]->local_port >= UDP_EPHEMERAL_PORT_MIN);
    TEST_ASSERT(sockets[1]->local_port <= UDP_EPHEMERAL_PORT_MAX);

    /* Close sockets */
    for (size_t i = 0; i < UDP_MAX_SOCKETS; i++) {
        rc = udp_socket_close(sockets[i]);
        TEST_ASSERT(rc == EOK);
        TEST_ASSERT(sockets[i]->active == false);
    }

    /* Slots must now be reusable */
    udp_socket_t* reused = NULL;
    rc = udp_socket_create(&reused);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(reused != NULL);
    udp_socket_close(reused);

    printf("[PASS] test_udp_socket_lifecycle_and_binding\n");
}

/* 5. End-to-End Loopback Datagram Transmission and Reception */
static void test_udp_loopback_roundtrip(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    udp_init();
    udp_reset_stats();

    /* Create Socket A (Sender) bound to 127.0.0.1:5000 */
    udp_socket_t* sock_a = NULL;
    rc = udp_socket_create(&sock_a);
    TEST_ASSERT(rc == EOK);
    rc = udp_socket_bind(sock_a, net_ipv4(127, 0, 0, 1), 5000);
    TEST_ASSERT(rc == EOK);

    /* Create Socket B (Receiver) bound to 127.0.0.1:6000 */
    udp_socket_t* sock_b = NULL;
    rc = udp_socket_create(&sock_b);
    TEST_ASSERT(rc == EOK);
    rc = udp_socket_bind(sock_b, net_ipv4(127, 0, 0, 1), 6000);
    TEST_ASSERT(rc == EOK);

    /* Connect Socket A to Socket B */
    rc = udp_socket_connect(sock_a, net_ipv4(127, 0, 0, 1), 6000);
    TEST_ASSERT(rc == EOK);

    /* Send datagram from A to B */
    const char* msg = "HELLO_ZEFITE_UDP_LOOPBACK";
    size_t msg_len = strlen(msg);

    rc = udp_socket_send(sock_a, msg, msg_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sock_a->tx_packets == 1);
    TEST_ASSERT(sock_a->tx_bytes == msg_len);
    TEST_ASSERT(lo_dev.stats.tx_packets == 1);
    TEST_ASSERT(lo_dev.stats.rx_packets == 1);

    /* Pop frame from loopback queue */
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, frame, sizeof(frame), &frame_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(frame_len > 0);

    /* Dispatch frame through Ethernet -> IPv4 -> UDP */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, frame, frame_len);
    TEST_ASSERT(rc == EOK);

    /* Receiver Socket B pops datagram */
    uint8_t rx_buf[128];
    size_t actual_rx = 0;
    uint32_t peer_ip = 0;
    uint16_t peer_port = 0;

    rc = udp_socket_recvfrom(sock_b, rx_buf, sizeof(rx_buf), &actual_rx, &peer_ip, &peer_port);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(actual_rx == msg_len);
    TEST_ASSERT(memcmp(rx_buf, msg, msg_len) == 0);
    TEST_ASSERT(peer_ip == net_ipv4(127, 0, 0, 1));
    TEST_ASSERT(peer_port == 5000);

    TEST_ASSERT(sock_b->rx_packets == 1);
    TEST_ASSERT(sock_b->rx_bytes == msg_len);

    /* Global UDP stats */
    udp_stats_t stats;
    udp_get_stats(&stats);
    TEST_ASSERT(stats.tx_datagrams == 1);
    TEST_ASSERT(stats.rx_datagrams == 1);
    TEST_ASSERT(stats.tx_bytes == msg_len);
    TEST_ASSERT(stats.rx_bytes == msg_len);

    udp_socket_close(sock_a);
    udp_socket_close(sock_b);

    printf("[PASS] test_udp_loopback_roundtrip\n");
}

/* 6. Asynchronous Callback Notification Dispatch */
static bool g_cb_invoked = false;
static uint32_t g_cb_src_ip = 0;
static uint16_t g_cb_src_port = 0;
static char g_cb_buf[64];
static size_t g_cb_len = 0;

static int test_rx_cb(udp_socket_t* sock,
                      uint32_t src_ip,
                      uint16_t src_port,
                      const void* payload,
                      size_t len,
                      void* arg) {
    (void)sock;
    (void)arg;
    g_cb_invoked = true;
    g_cb_src_ip = src_ip;
    g_cb_src_port = src_port;
    g_cb_len = len;
    if (len < sizeof(g_cb_buf)) {
        memcpy(g_cb_buf, payload, len);
        g_cb_buf[len] = '\0';
    }
    return EOK;
}

static void test_udp_callback_dispatch(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    loopback_init(&lo_dev);
    ipv4_init();
    udp_init();

    udp_socket_t* sock_server = NULL;
    udp_socket_create(&sock_server);
    udp_socket_bind(sock_server, net_ipv4(127, 0, 0, 1), 7777);

    g_cb_invoked = false;
    udp_socket_set_callback(sock_server, test_rx_cb, NULL);

    /* Send to server */
    udp_send(net_ipv4(127, 0, 0, 1), net_ipv4(127, 0, 0, 1), 8888, 7777, "CB_TRIGGER", 10);

    /* Drain and dispatch */
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;
    lo_dev.net_ops->receive(&lo_dev, frame, sizeof(frame), &frame_len);
    eth_dispatch_frame(eth_get_default_registry(), &lo_dev, frame, frame_len);

    TEST_ASSERT(g_cb_invoked == true);
    TEST_ASSERT(g_cb_src_ip == net_ipv4(127, 0, 0, 1));
    TEST_ASSERT(g_cb_src_port == 8888);
    TEST_ASSERT(g_cb_len == 10);
    TEST_ASSERT(strcmp(g_cb_buf, "CB_TRIGGER") == 0);

    udp_socket_close(sock_server);
    printf("[PASS] test_udp_callback_dispatch\n");
}

/* 7. Unbound Port Handling & RFC 792 ICMP Port Unreachable Generation */
static void test_udp_unbound_port_icmp_port_unreachable(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    loopback_init(&lo_dev);
    ipv4_init();
    icmp_init();
    udp_init();

    icmp_reset_stats();
    udp_reset_stats();

    /* Send datagram to an unbound port (9999) */
    const char* dead_letter = "UNBOUND_TEST";
    int rc = udp_send(net_ipv4(127, 0, 0, 1),
                      net_ipv4(127, 0, 0, 1),
                      4321,
                      9999,
                      dead_letter,
                      strlen(dead_letter));
    TEST_ASSERT(rc == EOK);

    /* Loopback queue now contains the transmitted UDP datagram */
    uint8_t udp_frame[NET_PKT_BUFFER_SIZE];
    size_t udp_frame_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, udp_frame, sizeof(udp_frame), &udp_frame_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(udp_frame_len > 0);

    /* Dispatching this frame to eth_dispatch_frame -> ipv4_rx_handler -> udp_rx_handler */
    /* udp_rx_handler finds no socket on port 9999 and automatically emits ICMP Port Unreachable! */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, udp_frame, udp_frame_len);
    /* udp_rx_handler returns -ECONNREFUSED for unbound port */
    TEST_ASSERT(rc == -ECONNREFUSED);

    /* Verify UDP statistics recorded port unreachable */
    udp_stats_t udp_st;
    udp_get_stats(&udp_st);
    TEST_ASSERT(udp_st.port_unreach == 1);

    /* Verify ICMP statistics recorded transmission of Destination Unreachable */
    icmp_stats_t icmp_st;
    icmp_get_stats(&icmp_st);
    TEST_ASSERT(icmp_st.dest_unreach_tx == 1);

    /* Now, verify the reflected ICMP Port Unreachable error frame on loopback */
    uint8_t icmp_frame[NET_PKT_BUFFER_SIZE];
    size_t icmp_frame_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, icmp_frame, sizeof(icmp_frame), &icmp_frame_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(icmp_frame_len > 0);

    /* Dispatch the ICMP error frame through the stack */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, icmp_frame, icmp_frame_len);
    TEST_ASSERT(rc == EOK);

    /* ICMP receive counter must now be 1 */
    icmp_get_stats(&icmp_st);
    TEST_ASSERT(icmp_st.dest_unreach_rx == 1);

    printf("[PASS] test_udp_unbound_port_icmp_port_unreachable\n");
}

/* 8. Broadcast ICMP Suppression Verification (RFC 1122) */
static void test_udp_broadcast_suppression(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    loopback_init(&lo_dev);
    ipv4_init();
    icmp_init();
    udp_init();

    icmp_reset_stats();
    udp_reset_stats();

    /* Synthesize an inbound broadcast UDP packet to unbound port 9999 */
    net_pkt_t bcast_udp;
    udp_build_packet(&bcast_udp,
                     net_ipv4(10, 0, 0, 1),
                     IPV4_ADDR_BROADCAST,
                     1111,
                     9999,
                     "BCAST",
                     5);

    ipv4_header_t bcast_ip;
    memset(&bcast_ip, 0, sizeof(bcast_ip));
    bcast_ip.src_ip = net_ipv4(10, 0, 0, 1);
    bcast_ip.dest_ip = IPV4_ADDR_BROADCAST;
    bcast_ip.protocol = IP_PROTO_UDP;

    int rc = udp_rx_handler(&lo_dev, &bcast_ip, bcast_udp.data, bcast_udp.length);
    TEST_ASSERT(rc == -ECONNREFUSED);

    /* UDP port_unreach is incremented, but ICMP dest_unreach_tx MUST remain 0! */
    udp_stats_t udp_st;
    udp_get_stats(&udp_st);
    TEST_ASSERT(udp_st.port_unreach == 1);

    icmp_stats_t icmp_st;
    icmp_get_stats(&icmp_st);
    TEST_ASSERT(icmp_st.dest_unreach_tx == 0);

    printf("[PASS] test_udp_broadcast_suppression\n");
}

int main(void) {
    printf("=== Zefite OS Phase N07: UDP Protocol Engine Unit Tests ===\n");
    test_udp_wire_header_layout_and_constants();
    test_udp_serialization_and_parsing();
    test_udp_checksum_rfc768();
    test_udp_socket_lifecycle_and_binding();
    test_udp_loopback_roundtrip();
    test_udp_callback_dispatch();
    test_udp_unbound_port_icmp_port_unreachable();
    test_udp_broadcast_suppression();
    printf("All Phase N07 UDP Protocol Engine tests passed successfully.\n");
    return 0;
}
