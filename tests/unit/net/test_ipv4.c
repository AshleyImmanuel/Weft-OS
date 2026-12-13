#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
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

/* Mock L4 Protocol Handlers */
static int g_mock_icmp_invocations = 0;
static uint32_t g_mock_icmp_last_src = 0;
static size_t g_mock_icmp_last_len = 0;
static uint8_t g_mock_icmp_last_payload[128];

static int mock_icmp_rx_handler(net_device_t* dev,
                                const ipv4_header_t* ip_hdr,
                                const void* payload,
                                size_t len) {
    (void)dev;
    g_mock_icmp_invocations++;
    g_mock_icmp_last_src = ip_hdr->src_ip;
    g_mock_icmp_last_len = len;
    if (len > 0 && len <= sizeof(g_mock_icmp_last_payload)) {
        memcpy(g_mock_icmp_last_payload, payload, len);
    }
    return EOK;
}

static int g_mock_udp_invocations = 0;
static int mock_udp_rx_handler(net_device_t* dev,
                               const ipv4_header_t* ip_hdr,
                               const void* payload,
                               size_t len) {
    (void)dev;
    (void)ip_hdr;
    (void)payload;
    (void)len;
    g_mock_udp_invocations++;
    return EOK;
}

/* 1. Header Layout, Offsets, and Field Accessors */
static void test_ipv4_wire_header_layout_and_constants(void) {
    TEST_ASSERT(sizeof(ipv4_header_t) == 20);

    ipv4_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));

    ipv4_set_version_ihl(&hdr, 4, 5);
    TEST_ASSERT(ipv4_get_version(&hdr) == 4);
    TEST_ASSERT(ipv4_get_ihl(&hdr) == 5);
    TEST_ASSERT(ipv4_get_header_len(&hdr) == 20);

    /* Verify offsets */
    uint8_t* base = (uint8_t*)&hdr;
    TEST_ASSERT((uint8_t*)&hdr.version_ihl - base == 0);
    TEST_ASSERT((uint8_t*)&hdr.tos - base == 1);
    TEST_ASSERT((uint8_t*)&hdr.total_len - base == 2);
    TEST_ASSERT((uint8_t*)&hdr.id - base == 4);
    TEST_ASSERT((uint8_t*)&hdr.flags_frag - base == 6);
    TEST_ASSERT((uint8_t*)&hdr.ttl - base == 8);
    TEST_ASSERT((uint8_t*)&hdr.protocol - base == 9);
    TEST_ASSERT((uint8_t*)&hdr.checksum - base == 10);
    TEST_ASSERT((uint8_t*)&hdr.src_ip - base == 12);
    TEST_ASSERT((uint8_t*)&hdr.dest_ip - base == 16);

    printf("[PASS] test_ipv4_wire_header_layout_and_constants\n");
}

/* 2. Internet Checksum Computation and Verification */
static void test_ipv4_checksum_computation_and_verification(void) {
    /* Known standard RFC 791 IPv4 header vector with pre-computed checksum 0xB1E6 */
    uint8_t valid_packet[20] = {
        0x45, 0x00, 0x00, 0x3c,
        0x1c, 0x46, 0x40, 0x00,
        0x40, 0x06, 0xb1, 0xe6,
        0xac, 0x10, 0x0a, 0x63,
        0xac, 0x10, 0x0a, 0x0c
    };

    /* Verification of valid header checksum should return 0 */
    uint16_t csum = net_checksum(valid_packet, sizeof(valid_packet));
    TEST_ASSERT(csum == 0x0000);

    /* Recompute checksum on same header with zeroed checksum field */
    valid_packet[10] = 0x00;
    valid_packet[11] = 0x00;
    uint16_t computed = ipv4_header_checksum((const ipv4_header_t*)valid_packet);
    /* Big-endian wire byte order: 0xB1 in byte 10, 0xE6 in byte 11 */
    TEST_ASSERT(computed == net_htons(0xB1E6));

    /* Restore checksum and verify it validates again */
    valid_packet[10] = 0xb1;
    valid_packet[11] = 0xe6;
    TEST_ASSERT(net_checksum(valid_packet, sizeof(valid_packet)) == 0);

    /* Odd byte length checksum handling */
    uint8_t odd_buffer[5] = { 0x01, 0x02, 0x03, 0x04, 0x05 };
    uint16_t odd_csum = net_checksum(odd_buffer, sizeof(odd_buffer));
    TEST_ASSERT(odd_csum != 0);

    /* Null and zero length edge cases */
    TEST_ASSERT(net_checksum(NULL, 10) == 0xFFFF);
    TEST_ASSERT(net_checksum(odd_buffer, 0) == 0xFFFF);

    printf("[PASS] test_ipv4_checksum_computation_and_verification\n");
}

/* 3. Ingress Header Validation and Malformed Packet Rejection */
static void test_ipv4_packet_validation_and_malformed_rejection(void) {
    uint8_t buffer[64];
    memset(buffer, 0, sizeof(buffer));

    /* Build clean 20-byte IPv4 packet */
    ipv4_header_t* hdr = (ipv4_header_t*)buffer;
    ipv4_set_version_ihl(hdr, 4, 5);
    hdr->total_len = net_htons(20);
    hdr->ttl = 64;
    hdr->protocol = IP_PROTO_ICMP;
    hdr->src_ip = net_ipv4(192, 168, 1, 10);
    hdr->dest_ip = net_ipv4(192, 168, 1, 20);
    hdr->checksum = ipv4_header_checksum(hdr);

    ipv4_header_t parsed_hdr;
    const void* payload = NULL;
    size_t payload_len = 0;

    /* A. Clean packet must pass */
    int rc = ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(payload_len == 0);
    TEST_ASSERT(parsed_hdr.protocol == IP_PROTO_ICMP);

    /* B. Truncated buffer (< 20 bytes) */
    TEST_ASSERT(ipv4_parse_header(buffer, 19, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    /* C. Invalid version (e.g. 5 or 6) */
    ipv4_set_version_ihl(hdr, 6, 5);
    hdr->checksum = ipv4_header_checksum(hdr);
    TEST_ASSERT(ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len) == -EINVAL);
    ipv4_set_version_ihl(hdr, 4, 5);

    /* D. Invalid IHL (< 5) */
    ipv4_set_version_ihl(hdr, 4, 4);
    hdr->checksum = ipv4_header_checksum(hdr);
    TEST_ASSERT(ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len) == -EINVAL);
    ipv4_set_version_ihl(hdr, 4, 5);

    /* E. Total length < header length */
    hdr->total_len = net_htons(16);
    hdr->checksum = ipv4_header_checksum(hdr);
    TEST_ASSERT(ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    /* F. Total length > buffer length */
    hdr->total_len = net_htons(100);
    hdr->checksum = ipv4_header_checksum(hdr);
    TEST_ASSERT(ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    /* G. Corrupted checksum (1-bit flip) */
    hdr->total_len = net_htons(20);
    hdr->checksum = ipv4_header_checksum(hdr);
    buffer[10] ^= 0x01; /* Corrupt checksum byte */
    TEST_ASSERT(ipv4_parse_header(buffer, 20, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    printf("[PASS] test_ipv4_packet_validation_and_malformed_rejection\n");
}

/* 4. Routing Table Lifecycle and Longest Prefix Match (LPM) */
static void test_ipv4_routing_table_lifecycle_and_lpm(void) {
    ipv4_route_table_t table;
    ipv4_route_init(&table);

    /* Create dummy mock devices */
    net_device_t dev_default;
    net_device_t dev_subnet;
    net_device_t dev_host;
    net_device_t dev_alt;

    memset(&dev_default, 0, sizeof(dev_default));
    memset(&dev_subnet, 0, sizeof(dev_subnet));
    memset(&dev_host, 0, sizeof(dev_host));
    memset(&dev_alt, 0, sizeof(dev_alt));

    /* Route 1: Default Gateway 0.0.0.0/0 via gateway 10.0.0.1 on dev_default (metric 100) */
    int rc = ipv4_route_add(&table,
                            net_ipv4(0, 0, 0, 0),
                            net_ipv4(0, 0, 0, 0),
                            net_ipv4(10, 0, 0, 1),
                            &dev_default,
                            100,
                            ROUTE_FLAG_GATEWAY);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(table.count == 1);

    /* Route 2: Subnet 192.168.1.0/24 on dev_subnet (metric 20) */
    rc = ipv4_route_add(&table,
                        net_ipv4(192, 168, 1, 0),
                        net_ipv4(255, 255, 255, 0),
                        0,
                        &dev_subnet,
                        20,
                        ROUTE_FLAG_STATIC);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(table.count == 2);

    /* Route 3: Host Route 192.168.1.50/32 on dev_host (metric 5) */
    rc = ipv4_route_add(&table,
                        net_ipv4(192, 168, 1, 50),
                        net_ipv4(255, 255, 255, 255),
                        0,
                        &dev_host,
                        5,
                        ROUTE_FLAG_HOST);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(table.count == 3);

    /* A. Lookup 192.168.1.50 -> must match host route (dev_host) */
    ipv4_route_entry_t matched;
    rc = ipv4_route_lookup(&table, net_ipv4(192, 168, 1, 50), &matched);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(matched.dev == &dev_host);
    TEST_ASSERT(matched.metric == 5);

    /* B. Lookup 192.168.1.99 -> must match subnet route (dev_subnet) */
    rc = ipv4_route_lookup(&table, net_ipv4(192, 168, 1, 99), &matched);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(matched.dev == &dev_subnet);
    TEST_ASSERT(matched.metric == 20);

    /* C. Lookup 8.8.8.8 -> must match default gateway (dev_default) */
    rc = ipv4_route_lookup(&table, net_ipv4(8, 8, 8, 8), &matched);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(matched.dev == &dev_default);
    TEST_ASSERT(matched.gateway == net_ipv4(10, 0, 0, 1));
    TEST_ASSERT(matched.metric == 100);

    /* D. Metric tie-breaking: add another 192.168.1.0/24 with lower metric (10) */
    rc = ipv4_route_add(&table,
                        net_ipv4(192, 168, 1, 0),
                        net_ipv4(255, 255, 255, 0),
                        0,
                        &dev_alt,
                        10,
                        ROUTE_FLAG_STATIC);
    TEST_ASSERT(rc == EOK);
    /* Same subnet+netmask updates existing route in-place */
    TEST_ASSERT(table.count == 3);
    rc = ipv4_route_lookup(&table, net_ipv4(192, 168, 1, 99), &matched);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(matched.dev == &dev_alt);
    TEST_ASSERT(matched.metric == 10);

    /* E. Delete host route and verify fallback to subnet route */
    rc = ipv4_route_del(&table, net_ipv4(192, 168, 1, 50), net_ipv4(255, 255, 255, 255));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(table.count == 2);

    rc = ipv4_route_lookup(&table, net_ipv4(192, 168, 1, 50), &matched);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(matched.dev == &dev_alt); /* Fell back to subnet route */

    /* F. Clear table and verify unreachable */
    ipv4_route_clear(&table);
    TEST_ASSERT(table.count == 0);
    rc = ipv4_route_lookup(&table, net_ipv4(8, 8, 8, 8), &matched);
    TEST_ASSERT(rc == -ENETUNREACH);

    /* G. Table capacity enforcement */
    for (size_t i = 0; i < IPV4_MAX_ROUTES; i++) {
        uint32_t subnet = net_ipv4(10, (uint8_t)i, 0, 0);
        rc = ipv4_route_add(&table, subnet, net_ipv4(255, 255, 0, 0), 0, &dev_default, 1, 0);
        TEST_ASSERT(rc == EOK);
    }
    TEST_ASSERT(table.count == IPV4_MAX_ROUTES);
    /* 33rd route must return -ENOSPC */
    rc = ipv4_route_add(&table, net_ipv4(11, 0, 0, 0), net_ipv4(255, 0, 0, 0), 0, &dev_default, 1, 0);
    TEST_ASSERT(rc == -ENOSPC);

    printf("[PASS] test_ipv4_routing_table_lifecycle_and_lpm\n");
}

/* 5. Layer 4 Protocol Registry and Ingress Demultiplexing */
static void test_ipv4_l4_protocol_registry_and_demux(void) {
    ipv4_registry_t reg;
    ipv4_registry_init(&reg);

    g_mock_icmp_invocations = 0;
    g_mock_udp_invocations = 0;

    /* Register ICMP and UDP */
    int rc = ipv4_register_handler(&reg, IP_PROTO_ICMP, mock_icmp_rx_handler);
    TEST_ASSERT(rc == EOK);
    rc = ipv4_register_handler(&reg, IP_PROTO_UDP, mock_udp_rx_handler);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(reg.handler_count == 2);

    /* Setup mock device */
    net_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.ipv4_addr = net_ipv4(192, 168, 1, 20);
    dev.ipv4_subnet = net_ipv4(255, 255, 255, 0);
    dev.net_flags = NET_FLAG_UP;

    /* Build ICMP packet with payload */
    net_pkt_t pkt;
    const char* ping_data = "PING_REQUEST_DATA";
    rc = ipv4_build_packet(&pkt,
                           net_ipv4(192, 168, 1, 100),
                           dev.ipv4_addr,
                           IP_PROTO_ICMP,
                           64,
                           ping_data,
                           strlen(ping_data));
    TEST_ASSERT(rc == EOK);

    /* Dispatch through registry */
    rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(g_mock_icmp_invocations == 1);
    TEST_ASSERT(g_mock_icmp_last_src == net_ipv4(192, 168, 1, 100));
    TEST_ASSERT(g_mock_icmp_last_len == strlen(ping_data));
    TEST_ASSERT(memcmp(g_mock_icmp_last_payload, ping_data, strlen(ping_data)) == 0);

    /* Dispatch UDP packet */
    rc = ipv4_build_packet(&pkt,
                           net_ipv4(192, 168, 1, 100),
                           dev.ipv4_addr,
                           IP_PROTO_UDP,
                           64,
                           NULL,
                           0);
    TEST_ASSERT(rc == EOK);
    rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(g_mock_udp_invocations == 1);

    /* Test unregistered protocol (TCP = 6) -> -EPROTONOSUPPORT */
    rc = ipv4_build_packet(&pkt,
                           net_ipv4(192, 168, 1, 100),
                           dev.ipv4_addr,
                           IP_PROTO_TCP,
                           64,
                           NULL,
                           0);
    TEST_ASSERT(rc == EOK);
    rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
    TEST_ASSERT(rc == -EPROTONOSUPPORT);

    /* Test packet targeting foreign IP -> -EADDRNOTAVAIL */
    rc = ipv4_build_packet(&pkt,
                           net_ipv4(192, 168, 1, 100),
                           net_ipv4(10, 0, 0, 1),
                           IP_PROTO_ICMP,
                           64,
                           NULL,
                           0);
    TEST_ASSERT(rc == EOK);
    rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
    TEST_ASSERT(rc == -EADDRNOTAVAIL);

    /* Test TTL == 0 rejection */
    rc = ipv4_build_packet(&pkt,
                           net_ipv4(192, 168, 1, 100),
                           dev.ipv4_addr,
                           IP_PROTO_ICMP,
                           1,
                           NULL,
                           0);
    TEST_ASSERT(rc == EOK);
    /* Manually zero TTL in header */
    ((ipv4_header_t*)pkt.data)->ttl = 0;
    ((ipv4_header_t*)pkt.data)->checksum = ipv4_header_checksum((ipv4_header_t*)pkt.data);
    rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
    TEST_ASSERT(rc == -EINVAL);

    /* Unregister ICMP */
    rc = ipv4_unregister_handler(&reg, IP_PROTO_ICMP);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(reg.handler_count == 1);

    printf("[PASS] test_ipv4_l4_protocol_registry_and_demux\n");
}

/* 6. Packet Serialization and Header Verification */
static void test_ipv4_packet_construction(void) {
    net_pkt_t pkt;
    const char* payload = "ZEFITE_IPV4_PAYLOAD_TEST";
    size_t payload_len = strlen(payload);

    uint32_t src = net_ipv4(10, 0, 0, 2);
    uint32_t dest = net_ipv4(10, 0, 0, 1);

    int rc = ipv4_build_packet(&pkt, src, dest, IP_PROTO_UDP, 128, payload, payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == 20 + payload_len);

    const ipv4_header_t* hdr = (const ipv4_header_t*)pkt.data;
    TEST_ASSERT(ipv4_get_version(hdr) == 4);
    TEST_ASSERT(ipv4_get_ihl(hdr) == 5);
    TEST_ASSERT(net_ntohs(hdr->total_len) == 20 + payload_len);
    TEST_ASSERT(hdr->ttl == 128);
    TEST_ASSERT(hdr->protocol == IP_PROTO_UDP);
    TEST_ASSERT(hdr->src_ip == src);
    TEST_ASSERT(hdr->dest_ip == dest);
    TEST_ASSERT(net_ntohs(hdr->flags_frag) == IPV4_FLAG_DF);

    /* Verify checksum validates cleanly */
    TEST_ASSERT(net_checksum(pkt.data, 20) == 0);

    /* Verify payload data */
    TEST_ASSERT(memcmp(pkt.data + 20, payload, payload_len) == 0);

    printf("[PASS] test_ipv4_packet_construction\n");
}

/* 7. End-to-End Loopback Transmission and Demux Reflection */
static void test_ipv4_send_packet_loopback_reflection(void) {
    /* Initialize subsystems */
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();

    /* Register mock ICMP handler with global IPv4 registry */
    g_mock_icmp_invocations = 0;
    rc = ipv4_register_handler(ipv4_get_default_registry(), IP_PROTO_ICMP, mock_icmp_rx_handler);
    TEST_ASSERT(rc == EOK);

    /* Send packet targeting loopback address 127.0.0.1 */
    const char* ping_msg = "LOOPBACK_ECHO";
    rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                          arp_get_default_table(),
                          net_ipv4(127, 0, 0, 1),
                          IP_PROTO_ICMP,
                          ping_msg,
                          strlen(ping_msg));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(lo_dev.stats.tx_packets == 1);
    TEST_ASSERT(lo_dev.stats.rx_packets == 1);

    /* Pop frame from loopback RX queue */
    uint8_t rx_buf[NET_PKT_BUFFER_SIZE];
    size_t rx_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, rx_buf, sizeof(rx_buf), &rx_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(rx_len > 0);

    /* Dispatch frame through Ethernet layer */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, rx_buf, rx_len);
    TEST_ASSERT(rc == EOK);

    /* Verify L4 ICMP handler received the reflected packet */
    TEST_ASSERT(g_mock_icmp_invocations == 1);
    TEST_ASSERT(g_mock_icmp_last_len == strlen(ping_msg));
    TEST_ASSERT(memcmp(g_mock_icmp_last_payload, ping_msg, strlen(ping_msg)) == 0);

    printf("[PASS] test_ipv4_send_packet_loopback_reflection\n");
}

/* 8. Outbound Ethernet Transmission with ARP Next-Hop Resolution */
static void test_ipv4_send_packet_with_arp_resolution(void) {
    /* Create a simulated Ethernet device */
    net_device_t eth_dev;
    net_mac_addr_t eth_mac = { .addr = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC } };
    int init_rc = net_device_init(&eth_dev,
                                  "eth0",
                                  &eth_mac,
                                  1500,
                                  1000,
                                  NET_FLAG_UP,
                                  loopback_get_ops());
    TEST_ASSERT(init_rc == EOK);
    net_device_set_ipv4(&eth_dev, net_ipv4(192, 168, 1, 10), net_ipv4(255, 255, 255, 0), 0);

    /* Setup routing table */
    ipv4_route_table_t route_tbl;
    ipv4_route_init(&route_tbl);
    ipv4_route_add(&route_tbl,
                   net_ipv4(192, 168, 1, 0),
                   net_ipv4(255, 255, 255, 0),
                   0,
                   &eth_dev,
                   10,
                   ROUTE_FLAG_STATIC);

    /* Setup ARP table */
    arp_table_t arp_tbl;
    arp_table_init(&arp_tbl);

    uint32_t target_ip = net_ipv4(192, 168, 1, 55);

    /* A. Without ARP resolution, transmission fails with -EHOSTUNREACH and emits ARP request */
    int rc = ipv4_send_packet(&route_tbl, &arp_tbl, target_ip, IP_PROTO_UDP, "DATA", 4);
    TEST_ASSERT(rc == -EHOSTUNREACH);

    /* Pop and verify emitted broadcast ARP request */
    uint8_t arp_buf[NET_PKT_BUFFER_SIZE];
    size_t arp_len = 0;
    rc = eth_dev.net_ops->receive(&eth_dev, arp_buf, sizeof(arp_buf), &arp_len);
    TEST_ASSERT(rc == EOK);
    eth_header_t req_eth_hdr;
    const void* req_payload = NULL;
    size_t req_payload_len = 0;
    rc = eth_parse_header(arp_buf, arp_len, &req_eth_hdr, &req_payload, &req_payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(eth_is_broadcast(req_eth_hdr.dest));
    TEST_ASSERT(req_eth_hdr.ethertype == ETHERTYPE_ARP);

    /* B. Resolve target MAC in ARP table */
    uint8_t resolved_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    rc = arp_table_insert(&arp_tbl, target_ip, resolved_mac, true, 300);
    TEST_ASSERT(rc == EOK);

    /* C. Transmission should now succeed */
    rc = ipv4_send_packet(&route_tbl, &arp_tbl, target_ip, IP_PROTO_UDP, "DATA", 4);
    TEST_ASSERT(rc == EOK);

    /* Read frame and verify Ethernet destination MAC */
    uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;
    rc = eth_dev.net_ops->receive(&eth_dev, frame_buf, sizeof(frame_buf), &frame_len);
    TEST_ASSERT(rc == EOK);

    eth_header_t eth_hdr;
    const void* ip_payload = NULL;
    size_t ip_len = 0;
    rc = eth_parse_header(frame_buf, frame_len, &eth_hdr, &ip_payload, &ip_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(memcmp(eth_hdr.dest, resolved_mac, ETH_ALEN) == 0);
    TEST_ASSERT(memcmp(eth_hdr.src, eth_mac.addr, ETH_ALEN) == 0);
    TEST_ASSERT(eth_hdr.ethertype == ETHERTYPE_IPV4);

    /* Verify parsed IPv4 header */
    ipv4_header_t ip_hdr;
    const void* l4_data = NULL;
    size_t l4_len = 0;
    rc = ipv4_parse_header(ip_payload, ip_len, &ip_hdr, &l4_data, &l4_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ip_hdr.dest_ip == target_ip);
    TEST_ASSERT(ip_hdr.src_ip == eth_dev.ipv4_addr);
    TEST_ASSERT(l4_len == 4);
    TEST_ASSERT(memcmp(l4_data, "DATA", 4) == 0);

    printf("[PASS] test_ipv4_send_packet_with_arp_resolution\n");
}

/* 9. Builder Bounds, Null-Payload Rejection, and Fragment Drop Policy (NT02) */
static void test_ipv4_builder_bounds_and_fragment_rejection(void) {
    net_pkt_t pkt;
    memset(&pkt, 0xA5, sizeof(pkt));

    uint32_t src = net_ipv4(192, 168, 1, 10);
    uint32_t dst = net_ipv4(192, 168, 1, 20);

    /* Empty payload with NULL pointer is valid */
    int rc = ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, NULL, 0);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == IPV4_MIN_HEADER_LEN);

    /* Nonzero payload length with NULL pointer must fail without mutating pkt */
    memset(&pkt, 0xA5, sizeof(pkt));
    pkt.length = 777U;
    rc = ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, NULL, 16);
    TEST_ASSERT(rc == -EINVAL);
    TEST_ASSERT(pkt.length == 777U);
    TEST_ASSERT(pkt.data[0] == 0xA5);

    /* Exact maximum payload fits; +1 and SIZE_MAX must reject without overflow */
    size_t max_payload = NET_PKT_BUFFER_SIZE - IPV4_MIN_HEADER_LEN;
    uint8_t max_buf[NET_PKT_BUFFER_SIZE];
    memset(max_buf, 0x3C, sizeof(max_buf));
    rc = ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, max_buf, max_payload);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == NET_PKT_BUFFER_SIZE);

    memset(&pkt, 0xA5, sizeof(pkt));
    pkt.length = 888U;
    rc = ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, max_buf, max_payload + 1U);
    TEST_ASSERT(rc == -EMSGSIZE);
    TEST_ASSERT(pkt.length == 888U);
    TEST_ASSERT(pkt.data[0] == 0xA5);

    rc = ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, max_buf, SIZE_MAX);
    TEST_ASSERT(rc == -EMSGSIZE);
    TEST_ASSERT(pkt.length == 888U);

    /* Fragmented packets must be dropped before invoking L4 handlers */
    ipv4_registry_t reg;
    ipv4_registry_init(&reg);
    g_mock_udp_invocations = 0;
    TEST_ASSERT(ipv4_register_handler(&reg, IP_PROTO_UDP, mock_udp_rx_handler) == EOK);

    net_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.ipv4_addr = dst;
    dev.ipv4_subnet = net_ipv4(255, 255, 255, 0);
    dev.net_flags = NET_FLAG_UP;

    const uint16_t frag_cases[3] = {
        IPV4_FLAG_MF,
        1U,
        (uint16_t)(IPV4_FLAG_MF | 4U)
    };
    for (size_t i = 0; i < 3; i++) {
        uint8_t payload[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
        TEST_ASSERT(ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, payload, sizeof(payload)) == EOK);
        ipv4_header_t* fhdr = (ipv4_header_t*)pkt.data;
        fhdr->flags_frag = net_htons(frag_cases[i]);
        fhdr->checksum = 0;
        fhdr->checksum = ipv4_header_checksum(fhdr);
        TEST_ASSERT(ipv4_is_fragment(fhdr));

        uint64_t dropped_before = reg.dropped_packets;
        rc = ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length);
        TEST_ASSERT(rc == -EOPNOTSUPP);
        TEST_ASSERT(reg.dropped_packets == dropped_before + 1U);
        TEST_ASSERT(g_mock_udp_invocations == 0);
    }

    /* Non-fragmented packet with flags_frag == 0 still dispatches normally */
    TEST_ASSERT(ipv4_build_packet(&pkt, src, dst, IP_PROTO_UDP, 64, "OK", 2) == EOK);
    ipv4_header_t* ok_hdr = (ipv4_header_t*)pkt.data;
    ok_hdr->flags_frag = 0;
    ok_hdr->checksum = 0;
    ok_hdr->checksum = ipv4_header_checksum(ok_hdr);
    TEST_ASSERT(!ipv4_is_fragment(ok_hdr));
    TEST_ASSERT(ipv4_dispatch_packet(&reg, &dev, pkt.data, pkt.length) == EOK);
    TEST_ASSERT(g_mock_udp_invocations == 1);

    printf("[PASS] test_ipv4_builder_bounds_and_fragment_rejection\n");
}

int main(void) {
    printf("=== Zefite OS Phase N05: IPv4 Protocol Stack & Routing Engine Unit Tests ===\n");
    test_ipv4_wire_header_layout_and_constants();
    test_ipv4_checksum_computation_and_verification();
    test_ipv4_packet_validation_and_malformed_rejection();
    test_ipv4_routing_table_lifecycle_and_lpm();
    test_ipv4_l4_protocol_registry_and_demux();
    test_ipv4_packet_construction();
    test_ipv4_send_packet_loopback_reflection();
    test_ipv4_send_packet_with_arp_resolution();
    test_ipv4_builder_bounds_and_fragment_rejection();
    printf("All Phase N05 IPv4 Protocol Stack tests passed successfully.\n");
    return 0;
}
