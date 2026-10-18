#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/net/arp.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/netdev.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

/* Mock device transmit tracking */
static uint8_t  g_mock_tx_buf[ETH_TOTAL_MAX_LEN];
static size_t   g_mock_tx_len = 0;
static uint32_t g_mock_tx_count = 0;

static int mock_tx_op(net_device_t* dev, const void* frame, size_t length) {
    (void)dev;
    if (length > sizeof(g_mock_tx_buf)) {
        return -EMSGSIZE;
    }
    kmemcpy(g_mock_tx_buf, frame, length);
    g_mock_tx_len = length;
    g_mock_tx_count++;
    return EOK;
}

static net_device_ops_t g_mock_ops = {
    .transmit = mock_tx_op,
    .receive = NULL,
    .set_link_state = NULL,
    .get_stats = NULL
};

static void reset_mock_tx(void) {
    kmemset(g_mock_tx_buf, 0, sizeof(g_mock_tx_buf));
    g_mock_tx_len = 0;
    g_mock_tx_count = 0;
}

static void test_arp_wire_header_layout_and_constants(void) {
    assert(sizeof(arp_header_t) == 28);
    assert(ARP_PACKET_LEN == 28);
    assert(ARP_HTYPE_ETHERNET == 1);
    assert(ARP_PTYPE_IPV4 == 0x0800);
    assert(ARP_HLEN_ETHERNET == 6);
    assert(ARP_PLEN_IPV4 == 4);
    assert(ARP_OP_REQUEST == 1);
    assert(ARP_OP_REPLY == 2);
    assert(ARP_TABLE_CAPACITY == 64);

    /* Test net_ipv4 helper */
    uint32_t test_ip = net_ipv4(192, 168, 1, 100);
    uint8_t* raw = (uint8_t*)&test_ip;
    assert(raw[0] == 192);
    assert(raw[1] == 168);
    assert(raw[2] == 1);
    assert(raw[3] == 100);

    printf("[PASS] test_arp_wire_header_layout_and_constants\n");
}

static void test_arp_table_basic_lifecycle(void) {
    arp_table_t table;
    arp_table_init(&table);

    assert(table.count == 0);
    assert(table.lookups == 0);
    assert(table.hits == 0);
    assert(table.misses == 0);

    uint32_t ip1 = net_ipv4(10, 0, 0, 1);
    uint8_t mac1[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    uint8_t out_mac[ETH_ALEN];

    /* Lookup before insert should fail with -ENOENT */
    assert(arp_table_lookup(&table, ip1, out_mac) == -ENOENT);
    assert(table.lookups == 1);
    assert(table.misses == 1);

    /* Insert dynamic entry */
    assert(arp_table_insert(&table, ip1, mac1, false, 300) == EOK);
    assert(table.count == 1);

    /* Lookup after insert should succeed */
    kmemset(out_mac, 0, ETH_ALEN);
    assert(arp_table_lookup(&table, ip1, out_mac) == EOK);
    assert(table.lookups == 2);
    assert(table.hits == 1);
    assert(eth_addr_equal(out_mac, mac1) == true);

    /* Update existing entry */
    uint8_t mac1_updated[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x99, 0x88, 0x77 };
    assert(arp_table_insert(&table, ip1, mac1_updated, false, 300) == EOK);
    assert(table.count == 1);

    assert(arp_table_lookup(&table, ip1, out_mac) == EOK);
    assert(eth_addr_equal(out_mac, mac1_updated) == true);

    /* Delete entry */
    assert(arp_table_delete(&table, ip1) == EOK);
    assert(table.count == 0);
    assert(arp_table_lookup(&table, ip1, out_mac) == -ENOENT);

    /* Deleting non-existent entry returns -ENOENT */
    assert(arp_table_delete(&table, ip1) == -ENOENT);

    printf("[PASS] test_arp_table_basic_lifecycle\n");
}

static void test_arp_table_static_entries_and_protection(void) {
    arp_table_t table;
    arp_table_init(&table);

    uint32_t ip_static = net_ipv4(192, 168, 1, 1);
    uint8_t mac_static[ETH_ALEN] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
    uint8_t mac_dynamic[ETH_ALEN] = { 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB };

    /* Insert static entry */
    assert(arp_table_insert(&table, ip_static, mac_static, true, 0) == EOK);
    assert(table.count == 1);

    /* Dynamic insert with same IP should be ignored (anti-spoof protection) */
    assert(arp_table_insert(&table, ip_static, mac_dynamic, false, 300) == EOK);

    uint8_t out_mac[ETH_ALEN];
    assert(arp_table_lookup(&table, ip_static, out_mac) == EOK);
    assert(eth_addr_equal(out_mac, mac_static) == true);

    /* Static insert with same IP CAN update the entry */
    assert(arp_table_insert(&table, ip_static, mac_dynamic, true, 0) == EOK);
    assert(arp_table_lookup(&table, ip_static, out_mac) == EOK);
    assert(eth_addr_equal(out_mac, mac_dynamic) == true);

    printf("[PASS] test_arp_table_static_entries_and_protection\n");
}

static void test_arp_table_eviction_and_capacity(void) {
    arp_table_t table;
    arp_table_init(&table);

    /* Fill all 64 table slots */
    for (uint32_t i = 1; i <= ARP_TABLE_CAPACITY; i++) {
        uint32_t ip = net_ipv4(10, 0, 0, (uint8_t)i);
        uint8_t mac[ETH_ALEN] = { 0x02, 0x00, 0x00, 0x00, 0x00, (uint8_t)i };
        /* Set varying TTL: entry 1 has lowest TTL = 10, entry 64 has TTL = 640 */
        assert(arp_table_insert(&table, ip, mac, false, i * 10) == EOK);
    }
    assert(table.count == ARP_TABLE_CAPACITY);
    assert(table.evictions == 0);

    /* 65th entry should evict the entry with the lowest TTL (entry 1) */
    uint32_t ip65 = net_ipv4(10, 0, 1, 1);
    uint8_t mac65[ETH_ALEN] = { 0x02, 0xFF, 0x00, 0x00, 0x00, 0x65 };
    assert(arp_table_insert(&table, ip65, mac65, false, 300) == EOK);

    assert(table.count == ARP_TABLE_CAPACITY);
    assert(table.evictions == 1);

    /* Entry 1 should now be evicted */
    uint8_t out_mac[ETH_ALEN];
    assert(arp_table_lookup(&table, net_ipv4(10, 0, 0, 1), out_mac) == -ENOENT);

    /* Entry 65 must be present */
    assert(arp_table_lookup(&table, ip65, out_mac) == EOK);
    assert(eth_addr_equal(out_mac, mac65) == true);

    /* If all 64 entries are static, capacity exhaustion must return -ENOSPC */
    arp_table_clear(&table);
    for (uint32_t i = 1; i <= ARP_TABLE_CAPACITY; i++) {
        uint32_t ip = net_ipv4(172, 16, 0, (uint8_t)i);
        uint8_t mac[ETH_ALEN] = { 0x02, 0xAA, 0x00, 0x00, 0x00, (uint8_t)i };
        assert(arp_table_insert(&table, ip, mac, true, 0) == EOK);
    }
    assert(table.count == ARP_TABLE_CAPACITY);
    assert(arp_table_insert(&table, ip65, mac65, false, 300) == -ENOSPC);

    printf("[PASS] test_arp_table_eviction_and_capacity\n");
}

static void test_arp_table_ttl_aging(void) {
    arp_table_t table;
    arp_table_init(&table);

    uint32_t ip1 = net_ipv4(10, 0, 0, 1);
    uint32_t ip2 = net_ipv4(10, 0, 0, 2);
    uint32_t ip3 = net_ipv4(10, 0, 0, 3);
    uint32_t ip_static = net_ipv4(10, 0, 0, 4);

    uint8_t mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };

    assert(arp_table_insert(&table, ip1, mac, false, 10) == EOK);
    assert(arp_table_insert(&table, ip2, mac, false, 30) == EOK);
    assert(arp_table_insert(&table, ip3, mac, false, 60) == EOK);
    assert(arp_table_insert(&table, ip_static, mac, true, 0) == EOK);
    assert(table.count == 4);

    /* Age by 15 seconds: ip1 (ttl 10) expires */
    size_t expired = arp_table_age(&table, 15);
    assert(expired == 1);
    assert(table.count == 3);

    uint8_t out[ETH_ALEN];
    assert(arp_table_lookup(&table, ip1, out) == -ENOENT);
    assert(arp_table_lookup(&table, ip2, out) == EOK);
    assert(arp_table_lookup(&table, ip3, out) == EOK);
    assert(arp_table_lookup(&table, ip_static, out) == EOK);

    /* Age by another 20 seconds: ip2 (remaining 15) expires */
    expired = arp_table_age(&table, 20);
    assert(expired == 1);
    assert(table.count == 2);
    assert(arp_table_lookup(&table, ip2, out) == -ENOENT);
    assert(arp_table_lookup(&table, ip3, out) == EOK);
    assert(arp_table_lookup(&table, ip_static, out) == EOK);

    printf("[PASS] test_arp_table_ttl_aging\n");
}

static void test_arp_request_and_reply_construction(void) {
    net_pkt_t pkt;
    net_pkt_init(&pkt);

    uint8_t sender_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    uint8_t target_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0xAB, 0xCD, 0xEF };
    uint32_t sender_ip = net_ipv4(192, 168, 1, 10);
    uint32_t target_ip = net_ipv4(192, 168, 1, 1);

    /* 1. Build ARP Request */
    assert(arp_build_request(&pkt, sender_mac, sender_ip, target_ip) == EOK);
    assert(pkt.length == ETH_ZLEN); /* 60 bytes with runt padding */

    eth_header_t eth_hdr;
    const void* payload = NULL;
    size_t payload_len = 0;
    assert(eth_parse_header(pkt.data, pkt.length, &eth_hdr, &payload, &payload_len) == EOK);
    assert(eth_is_broadcast(eth_hdr.dest) == true);
    assert(eth_addr_equal(eth_hdr.src, sender_mac) == true);
    assert(eth_hdr.ethertype == ETHERTYPE_ARP);
    assert(payload_len >= sizeof(arp_header_t));

    const arp_header_t* arp = (const arp_header_t*)payload;
    assert(net_ntohs(arp->htype) == ARP_HTYPE_ETHERNET);
    assert(net_ntohs(arp->ptype) == ARP_PTYPE_IPV4);
    assert(arp->hlen == ARP_HLEN_ETHERNET);
    assert(arp->plen == ARP_PLEN_IPV4);
    assert(net_ntohs(arp->opcode) == ARP_OP_REQUEST);
    assert(eth_addr_equal(arp->sender_mac, sender_mac) == true);
    assert(arp->sender_ip == sender_ip);
    assert(eth_is_zero(arp->target_mac) == true);
    assert(arp->target_ip == target_ip);

    /* 2. Build ARP Reply */
    net_pkt_init(&pkt);
    assert(arp_build_reply(&pkt, sender_mac, sender_ip, target_mac, target_ip) == EOK);
    assert(pkt.length == ETH_ZLEN);

    assert(eth_parse_header(pkt.data, pkt.length, &eth_hdr, &payload, &payload_len) == EOK);
    assert(eth_addr_equal(eth_hdr.dest, target_mac) == true);
    assert(eth_addr_equal(eth_hdr.src, sender_mac) == true);
    assert(eth_hdr.ethertype == ETHERTYPE_ARP);

    arp = (const arp_header_t*)payload;
    assert(net_ntohs(arp->opcode) == ARP_OP_REPLY);
    assert(eth_addr_equal(arp->sender_mac, sender_mac) == true);
    assert(arp->sender_ip == sender_ip);
    assert(eth_addr_equal(arp->target_mac, target_mac) == true);
    assert(arp->target_ip == target_ip);

    printf("[PASS] test_arp_request_and_reply_construction\n");
}

static void test_arp_packet_validation_and_malformed_rejection(void) {
    arp_table_t table;
    arp_table_init(&table);

    uint8_t buf[64];
    kmemset(buf, 0, sizeof(buf));

    /* Short packet (< 28 bytes) */
    assert(arp_process_packet(NULL, buf, 27, &table, 0) == -EINVAL);

    /* Setup valid ARP request payload */
    arp_header_t* arp = (arp_header_t*)buf;
    arp->htype = net_htons(ARP_HTYPE_ETHERNET);
    arp->ptype = net_htons(ARP_PTYPE_IPV4);
    arp->hlen = ARP_HLEN_ETHERNET;
    arp->plen = ARP_PLEN_IPV4;
    arp->opcode = net_htons(ARP_OP_REQUEST);
    uint8_t sender_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x11, 0x22, 0x33 };
    kmemcpy(arp->sender_mac, sender_mac, ETH_ALEN);
    arp->sender_ip = net_ipv4(10, 0, 0, 1);
    arp->target_ip = net_ipv4(10, 0, 0, 2);

    /* Valid processing */
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == EOK);

    /* Invalid htype (e.g. 2) */
    arp->htype = net_htons(2);
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EPROTONOSUPPORT);
    arp->htype = net_htons(ARP_HTYPE_ETHERNET);

    /* Invalid ptype (e.g. 0x0806) */
    arp->ptype = net_htons(0x0806);
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EPROTONOSUPPORT);
    arp->ptype = net_htons(ARP_PTYPE_IPV4);

    /* Invalid hlen (e.g. 8) */
    arp->hlen = 8;
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EINVAL);
    arp->hlen = ARP_HLEN_ETHERNET;

    /* Invalid plen (e.g. 16) */
    arp->plen = 16;
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EINVAL);
    arp->plen = ARP_PLEN_IPV4;

    /* Broadcast sender MAC must be rejected */
    kmemset(arp->sender_mac, 0xFF, ETH_ALEN);
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EINVAL);

    /* Multicast sender MAC must be rejected */
    arp->sender_mac[0] = 0x01;
    arp->sender_mac[1] = 0x00;
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EINVAL);

    /* Zero sender MAC must be rejected */
    kmemset(arp->sender_mac, 0x00, ETH_ALEN);
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EINVAL);
    kmemcpy(arp->sender_mac, sender_mac, ETH_ALEN);

    /* Unsupported opcode (e.g. RARP 3) */
    arp->opcode = net_htons(ARP_OP_RREQUEST);
    assert(arp_process_packet(NULL, buf, sizeof(arp_header_t), &table, 0) == -EOPNOTSUPP);

    printf("[PASS] test_arp_packet_validation_and_malformed_rejection\n");
}

static void test_arp_inbound_processing_and_automatic_reply(void) {
    reset_mock_tx();

    net_device_t dev;
    net_mac_addr_t local_mac = { .addr = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
    assert(net_device_init(&dev, "eth0", &local_mac, 1500, 1000, NET_FLAG_UP, &g_mock_ops) == EOK);
    uint32_t my_ip = net_ipv4(192, 168, 1, 50);
    assert(net_device_set_ipv4(&dev, my_ip, net_ipv4(255, 255, 255, 0), 0) == EOK);

    arp_table_t table;
    arp_table_init(&table);

    /* Prepare an inbound ARP request from 192.168.1.1 asking for 192.168.1.50 */
    uint8_t remote_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC };
    uint32_t remote_ip = net_ipv4(192, 168, 1, 1);

    arp_header_t req;
    req.htype = net_htons(ARP_HTYPE_ETHERNET);
    req.ptype = net_htons(ARP_PTYPE_IPV4);
    req.hlen = ARP_HLEN_ETHERNET;
    req.plen = ARP_PLEN_IPV4;
    req.opcode = net_htons(ARP_OP_REQUEST);
    kmemcpy(req.sender_mac, remote_mac, ETH_ALEN);
    req.sender_ip = remote_ip;
    kmemset(req.target_mac, 0, ETH_ALEN);
    req.target_ip = my_ip;

    /* Process the request */
    assert(arp_process_packet(&dev, &req, sizeof(req), &table, my_ip) == EOK);

    /* 1. Sender must be learned into table */
    uint8_t learned_mac[ETH_ALEN];
    assert(arp_table_lookup(&table, remote_ip, learned_mac) == EOK);
    assert(eth_addr_equal(learned_mac, remote_mac) == true);

    /* 2. An automatic unicast ARP reply must have been transmitted */
    assert(g_mock_tx_count == 1);
    assert(g_mock_tx_len == ETH_ZLEN);

    eth_header_t eth_hdr;
    const void* reply_payload = NULL;
    size_t reply_payload_len = 0;
    assert(eth_parse_header(g_mock_tx_buf, g_mock_tx_len, &eth_hdr, &reply_payload, &reply_payload_len) == EOK);

    assert(eth_addr_equal(eth_hdr.dest, remote_mac) == true);
    assert(eth_addr_equal(eth_hdr.src, local_mac.addr) == true);
    assert(eth_hdr.ethertype == ETHERTYPE_ARP);

    const arp_header_t* reply_arp = (const arp_header_t*)reply_payload;
    assert(net_ntohs(reply_arp->opcode) == ARP_OP_REPLY);
    assert(eth_addr_equal(reply_arp->sender_mac, local_mac.addr) == true);
    assert(reply_arp->sender_ip == my_ip);
    assert(eth_addr_equal(reply_arp->target_mac, remote_mac) == true);
    assert(reply_arp->target_ip == remote_ip);

    /* 3. Inbound request for an unknown IP does NOT trigger a reply */
    reset_mock_tx();
    req.target_ip = net_ipv4(192, 168, 1, 99);
    assert(arp_process_packet(&dev, &req, sizeof(req), &table, my_ip) == EOK);
    assert(g_mock_tx_count == 0);

    /* 4. Inbound ARP reply updates cache */
    uint8_t peer_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x77, 0x88, 0x99 };
    uint32_t peer_ip = net_ipv4(192, 168, 1, 200);

    arp_header_t rep;
    rep.htype = net_htons(ARP_HTYPE_ETHERNET);
    rep.ptype = net_htons(ARP_PTYPE_IPV4);
    rep.hlen = ARP_HLEN_ETHERNET;
    rep.plen = ARP_PLEN_IPV4;
    rep.opcode = net_htons(ARP_OP_REPLY);
    kmemcpy(rep.sender_mac, peer_mac, ETH_ALEN);
    rep.sender_ip = peer_ip;
    kmemcpy(rep.target_mac, local_mac.addr, ETH_ALEN);
    rep.target_ip = my_ip;

    assert(arp_process_packet(&dev, &rep, sizeof(rep), &table, my_ip) == EOK);
    assert(arp_table_lookup(&table, peer_ip, learned_mac) == EOK);
    assert(eth_addr_equal(learned_mac, peer_mac) == true);

    printf("[PASS] test_arp_inbound_processing_and_automatic_reply\n");
}

int main(void) {
    printf("=== Zefite OS Phase N04: Address Resolution Protocol (ARP) Unit Tests ===\n");
    test_arp_wire_header_layout_and_constants();
    test_arp_table_basic_lifecycle();
    test_arp_table_static_entries_and_protection();
    test_arp_table_eviction_and_capacity();
    test_arp_table_ttl_aging();
    test_arp_request_and_reply_construction();
    test_arp_packet_validation_and_malformed_rejection();
    test_arp_inbound_processing_and_automatic_reply();
    printf("All Phase N04 Address Resolution Protocol (ARP) tests passed successfully.\n");
    return 0;
}
