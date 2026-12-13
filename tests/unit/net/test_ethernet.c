#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/net/ethernet.h"
#include "zefite/net/netdev.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

/* Handler callbacks for protocol demux tests */
static uint32_t g_ipv4_rx_count = 0;
static uint32_t g_arp_rx_count = 0;
static uint16_t g_last_ethertype = 0;
static size_t   g_last_payload_len = 0;

static int mock_ipv4_handler(net_device_t* dev, const eth_header_t* hdr, const void* payload, size_t len) {
    (void)dev;
    (void)payload;
    g_ipv4_rx_count++;
    g_last_ethertype = hdr->ethertype;
    g_last_payload_len = len;
    return EOK;
}

static int mock_arp_handler(net_device_t* dev, const eth_header_t* hdr, const void* payload, size_t len) {
    (void)dev;
    (void)payload;
    g_arp_rx_count++;
    g_last_ethertype = hdr->ethertype;
    g_last_payload_len = len;
    return EOK;
}

static void test_ethernet_mac_address_classifiers(void) {
    uint8_t bcast[ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t zero[ETH_ALEN]  = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    uint8_t unicast[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    uint8_t mcast_ipv4[ETH_ALEN] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    uint8_t mcast_ipv6[ETH_ALEN] = { 0x33, 0x33, 0x00, 0x00, 0x00, 0x01 };

    /* Equality */
    assert(eth_addr_equal(unicast, unicast) == true);
    assert(eth_addr_equal(unicast, bcast) == false);

    /* Broadcast */
    assert(eth_is_broadcast(bcast) == true);
    assert(eth_is_broadcast(unicast) == false);
    assert(eth_is_broadcast(zero) == false);

    /* Multicast */
    assert(eth_is_multicast(mcast_ipv4) == true);
    assert(eth_is_multicast(mcast_ipv6) == true);
    assert(eth_is_multicast(bcast) == false); /* Broadcast is not plain multicast */
    assert(eth_is_multicast(unicast) == false);

    /* Unicast */
    assert(eth_is_unicast(unicast) == true);
    assert(eth_is_unicast(mcast_ipv4) == false);
    assert(eth_is_unicast(bcast) == false);
    assert(eth_is_unicast(zero) == false);

    /* Zero */
    assert(eth_is_zero(zero) == true);
    assert(eth_is_zero(unicast) == false);

    printf("[PASS] test_ethernet_mac_address_classifiers\n");
}

static void test_ethernet_frame_filtering(void) {
    net_device_t dev;
    net_mac_addr_t local_mac = { .addr = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC } };
    assert(net_device_init(&dev, "eth0", &local_mac, 1500, 1000, NET_FLAG_UP, NULL) == EOK);

    uint8_t dest_match[ETH_ALEN] = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC };
    uint8_t dest_mismatch[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    uint8_t dest_bcast[ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t dest_mcast[ETH_ALEN] = { 0x01, 0x00, 0x5E, 0x01, 0x02, 0x03 };

    /* Standard Mode */
    assert(eth_should_accept(&dev, dest_match) == true);
    assert(eth_should_accept(&dev, dest_bcast) == true);
    assert(eth_should_accept(&dev, dest_mcast) == true);
    assert(eth_should_accept(&dev, dest_mismatch) == false);

    /* Promiscuous Mode */
    dev.net_flags |= NET_FLAG_PROMISC;
    assert(eth_should_accept(&dev, dest_mismatch) == true);

    printf("[PASS] test_ethernet_frame_filtering\n");
}

static void test_ethernet_encapsulation_and_padding(void) {
    uint8_t dst[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    uint8_t src[ETH_ALEN] = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC };
    uint8_t bcast_dst[ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

    net_pkt_t pkt;

    /* 1. Short Payload (10 bytes): Must be padded to 46 bytes payload -> 60 bytes total */
    const char short_data[10] = { '1', '2', '3', '4', '5', '6', '7', '8', '9', '0' };
    assert(eth_encapsulate(&pkt, dst, src, ETHERTYPE_IPV4, short_data, 10) == EOK);
    assert(pkt.length == ETH_ZLEN); /* 60 bytes */
    assert(memcmp(&pkt.data[0], dst, ETH_ALEN) == 0);
    assert(memcmp(&pkt.data[ETH_ALEN], src, ETH_ALEN) == 0);

    uint16_t ethertype_wire = 0;
    memcpy(&ethertype_wire, &pkt.data[ETH_ALEN * 2], sizeof(uint16_t));
    assert(net_ntohs(ethertype_wire) == ETHERTYPE_IPV4);
    assert(memcmp(&pkt.data[ETH_HLEN], short_data, 10) == 0);

    /* Verify runt padding is zeroed */
    for (size_t i = ETH_HLEN + 10; i < ETH_ZLEN; i++) {
        assert(pkt.data[i] == 0);
    }

    /* 2. Standard Payload (100 bytes): Total 114 bytes */
    uint8_t standard_data[100];
    memset(standard_data, 0x77, sizeof(standard_data));
    assert(eth_encapsulate(&pkt, dst, src, ETHERTYPE_ARP, standard_data, 100) == EOK);
    assert(pkt.length == ETH_HLEN + 100);

    /* 3. Broadcast Payload */
    assert(eth_encapsulate(&pkt, bcast_dst, src, ETHERTYPE_ARP, standard_data, 100) == EOK);
    assert(pkt.flags & NET_PKT_F_BROADCAST);

    /* 4. Oversized Payload (> 1500 bytes): Must return -EMSGSIZE */
    uint8_t oversized[1501];
    assert(eth_encapsulate(&pkt, dst, src, ETHERTYPE_IPV4, oversized, sizeof(oversized)) == -EMSGSIZE);

    printf("[PASS] test_ethernet_encapsulation_and_padding\n");
}

static void test_ethernet_parsing_and_endianness(void) {
    uint8_t raw_frame[128];
    uint8_t dst[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    uint8_t src[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x44, 0x55, 0x66 };

    memcpy(&raw_frame[0], dst, ETH_ALEN);
    memcpy(&raw_frame[ETH_ALEN], src, ETH_ALEN);
    uint16_t wire_type = net_htons(ETHERTYPE_IPV4);
    memcpy(&raw_frame[ETH_ALEN * 2], &wire_type, sizeof(uint16_t));

    const char test_str[] = "Ethernet Header Deserialization Payload";
    size_t test_len = strlen(test_str);
    memcpy(&raw_frame[ETH_HLEN], test_str, test_len);
    size_t total_len = ETH_HLEN + test_len;

    eth_header_t hdr;
    const void *payload = NULL;
    size_t payload_len = 0;

    assert(eth_parse_header(raw_frame, total_len, &hdr, &payload, &payload_len) == EOK);
    assert(memcmp(hdr.dest, dst, ETH_ALEN) == 0);
    assert(memcmp(hdr.src, src, ETH_ALEN) == 0);
    assert(hdr.ethertype == ETHERTYPE_IPV4); /* Converted to host byte order */
    assert(payload_len == test_len);
    assert(memcmp(payload, test_str, test_len) == 0);

    /* Truncated frame check */
    assert(eth_parse_header(raw_frame, 13, &hdr, &payload, &payload_len) == -EINVAL);

    printf("[PASS] test_ethernet_parsing_and_endianness\n");
}

static void test_ethernet_protocol_demux_dispatch(void) {
    eth_registry_t reg;
    eth_registry_init(&reg);

    assert(eth_register_handler(&reg, ETHERTYPE_IPV4, mock_ipv4_handler) == EOK);
    assert(eth_register_handler(&reg, ETHERTYPE_ARP, mock_arp_handler) == EOK);

    net_device_t dev;
    net_mac_addr_t local_mac = { .addr = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC } };
    assert(net_device_init(&dev, "eth0", &local_mac, 1500, 1000, NET_FLAG_UP, NULL) == EOK);

    /* Construct IPv4 frame */
    net_pkt_t ipv4_pkt;
    const char ip_data[] = "IPv4 Packet Data 12345";
    assert(eth_encapsulate(&ipv4_pkt, local_mac.addr, local_mac.addr, ETHERTYPE_IPV4, ip_data, strlen(ip_data)) == EOK);

    /* Dispatch IPv4 Frame */
    g_ipv4_rx_count = 0;
    assert(eth_dispatch_frame(&reg, &dev, ipv4_pkt.data, ipv4_pkt.length) == EOK);
    assert(g_ipv4_rx_count == 1);
    assert(g_last_ethertype == ETHERTYPE_IPV4);

    /* Construct ARP frame */
    net_pkt_t arp_pkt;
    const char arp_data[] = "ARP Request Frame";
    assert(eth_encapsulate(&arp_pkt, local_mac.addr, local_mac.addr, ETHERTYPE_ARP, arp_data, strlen(arp_data)) == EOK);

    /* Dispatch ARP Frame */
    g_arp_rx_count = 0;
    assert(eth_dispatch_frame(&reg, &dev, arp_pkt.data, arp_pkt.length) == EOK);
    assert(g_arp_rx_count == 1);
    assert(g_last_ethertype == ETHERTYPE_ARP);

    /* Dispatch Unsupported EtherType (0x88CC LLDP) */
    net_pkt_t lldp_pkt;
    assert(eth_encapsulate(&lldp_pkt, local_mac.addr, local_mac.addr, 0x88CC, "LLDP", 4) == EOK);
    assert(eth_dispatch_frame(&reg, &dev, lldp_pkt.data, lldp_pkt.length) == -EPROTONOSUPPORT);

    /* Dispatch Frame Destined to Another MAC on Non-Promiscuous Interface */
    uint8_t other_mac[ETH_ALEN] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
    net_pkt_t other_pkt;
    assert(eth_encapsulate(&other_pkt, other_mac, local_mac.addr, ETHERTYPE_IPV4, ip_data, strlen(ip_data)) == EOK);
    assert(eth_dispatch_frame(&reg, &dev, other_pkt.data, other_pkt.length) == -EADDRNOTAVAIL);

    assert(reg.total_frames_received == 4);
    assert(reg.total_frames_dispatched == 2);
    assert(reg.total_frames_dropped == 2);

    printf("[PASS] test_ethernet_protocol_demux_dispatch\n");
}

static void test_ethernet_edge_cases(void) {
    eth_registry_t reg;
    eth_registry_init(&reg);

    /* Fill handler capacity (8 handlers) */
    for (size_t i = 0; i < ETH_MAX_PROTOCOL_HANDLERS; i++) {
        uint16_t proto = (uint16_t)(0x8000 + i);
        assert(eth_register_handler(&reg, proto, mock_ipv4_handler) == EOK);
    }

    /* 9th handler registration must be rejected with -ENOBUFS */
    assert(eth_register_handler(&reg, 0x8099, mock_ipv4_handler) == -ENOBUFS);

    /* Unregister handler */
    assert(eth_unregister_handler(&reg, 0x8000) == EOK);
    /* Unregister non-existent handler */
    assert(eth_unregister_handler(&reg, 0x8000) == -ENOENT);

    /* Reset registry */
    eth_registry_reset(&reg);
    assert(reg.handler_count == 0);
    assert(reg.total_frames_received == 0);

    /* Null parameter checks */
    assert(eth_encapsulate(NULL, NULL, NULL, 0, NULL, 0) == -EINVAL);
    assert(eth_parse_header(NULL, 0, NULL, NULL, NULL) == -EINVAL);
    assert(eth_dispatch_frame(NULL, NULL, NULL, 0) == -EINVAL);

    printf("[PASS] test_ethernet_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS Phase N03: Ethernet Framing and IEEE 802.3 Frame Processing Unit Tests ===\n");

    test_ethernet_mac_address_classifiers();
    test_ethernet_frame_filtering();
    test_ethernet_encapsulation_and_padding();
    test_ethernet_parsing_and_endianness();
    test_ethernet_protocol_demux_dispatch();
    test_ethernet_edge_cases();

    printf("All Phase N03 Ethernet Framing tests passed successfully.\n");
    return 0;
}
