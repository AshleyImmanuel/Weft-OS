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
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/net/socket.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/net/diag.h"
#include "zefite/drivers/loopback.h"
#include "zefite/device.h"
#include "zefite/fs/vfs.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"

/* Host Test Stubs */
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

/* Assertion Helper */
#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

/* 1. DHCP Client DISCOVER Construction */
static void test_dhcp_client_discover_construction(void) {
    net_device_t dev;
    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&dev, "eth0", &mac_addr, 1500, 1000, NET_FLAG_UP, NULL);

    dhcp_client_t client;
    dhcp_client_init(&client, &dev);
    TEST_ASSERT(client.state == DHCP_STATE_INIT);

    dhcp_packet_t pkt;
    size_t pkt_len = 0;
    int rc = dhcp_client_build_discover(&client, &pkt, &pkt_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt_len >= 300);

    /* Verify Base Fields */
    TEST_ASSERT(pkt.op == DHCP_OP_BOOTREQUEST);
    TEST_ASSERT(pkt.htype == DHCP_HTYPE_ETHERNET);
    TEST_ASSERT(pkt.hlen == DHCP_HLEN_ETHERNET);
    TEST_ASSERT(memcmp(pkt.chaddr, mac, 6) == 0);
    TEST_ASSERT(net_ntohl(pkt.magic) == DHCP_MAGIC_COOKIE);
    TEST_ASSERT(net_ntohs(pkt.flags) == DHCP_FLAG_BROADCAST);

    /* Verify Option 53 (Message Type = 1) */
    TEST_ASSERT(pkt.options[0] == DHCP_OPT_MESSAGE_TYPE);
    TEST_ASSERT(pkt.options[1] == 1);
    TEST_ASSERT(pkt.options[2] == DHCP_MSG_DISCOVER);

    /* Verify Option 55 (Parameter Request List) */
    TEST_ASSERT(pkt.options[3] == DHCP_OPT_PARAM_REQUEST_LIST);
    TEST_ASSERT(pkt.options[4] == 3);

    /* State transition check */
    TEST_ASSERT(client.state == DHCP_STATE_SELECTING);
    TEST_ASSERT(client.discovers_sent == 1);

    printf("[PASS] test_dhcp_client_discover_construction\n");
}

/* 2. DHCPOFFER Parsing and DHCPREQUEST Generation */
static void test_dhcp_offer_parsing_and_request_generation(void) {
    net_device_t dev;
    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&dev, "eth0", &mac_addr, 1500, 1000, NET_FLAG_UP, NULL);

    dhcp_client_t client;
    dhcp_client_init(&client, &dev);

    dhcp_packet_t disc_pkt;
    size_t disc_len = 0;
    dhcp_client_build_discover(&client, &disc_pkt, &disc_len);

    /* Synthesize DHCPOFFER from server */
    dhcp_packet_t offer_pkt;
    memset(&offer_pkt, 0, sizeof(offer_pkt));
    offer_pkt.op = DHCP_OP_BOOTREPLY;
    offer_pkt.htype = DHCP_HTYPE_ETHERNET;
    offer_pkt.hlen = DHCP_HLEN_ETHERNET;
    offer_pkt.xid = net_htonl(client.xid);
    offer_pkt.yiaddr = net_ipv4(192, 168, 1, 150);
    offer_pkt.magic = net_htonl(DHCP_MAGIC_COOKIE);

    size_t opt_idx = 0;
    /* Option 53: Offer */
    offer_pkt.options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    offer_pkt.options[opt_idx++] = 1;
    offer_pkt.options[opt_idx++] = DHCP_MSG_OFFER;

    /* Option 1: Subnet Mask (255.255.255.0) */
    offer_pkt.options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    offer_pkt.options[opt_idx++] = 4;
    uint32_t mask = net_ipv4(255, 255, 255, 0);
    memcpy(&offer_pkt.options[opt_idx], &mask, 4);
    opt_idx += 4;

    /* Option 3: Router (192.168.1.1) */
    offer_pkt.options[opt_idx++] = DHCP_OPT_ROUTER;
    offer_pkt.options[opt_idx++] = 4;
    uint32_t gw = net_ipv4(192, 168, 1, 1);
    memcpy(&offer_pkt.options[opt_idx], &gw, 4);
    opt_idx += 4;

    /* Option 6: DNS Server (192.168.1.1) */
    offer_pkt.options[opt_idx++] = DHCP_OPT_DNS_SERVERS;
    offer_pkt.options[opt_idx++] = 4;
    memcpy(&offer_pkt.options[opt_idx], &gw, 4);
    opt_idx += 4;

    /* Option 54: Server ID (192.168.1.1) */
    offer_pkt.options[opt_idx++] = DHCP_OPT_SERVER_ID;
    offer_pkt.options[opt_idx++] = 4;
    memcpy(&offer_pkt.options[opt_idx], &gw, 4);
    opt_idx += 4;

    /* Option 51: Lease Time (86400s) */
    offer_pkt.options[opt_idx++] = DHCP_OPT_LEASE_TIME;
    offer_pkt.options[opt_idx++] = 4;
    uint32_t lease_wire = net_htonl(86400);
    memcpy(&offer_pkt.options[opt_idx], &lease_wire, 4);
    opt_idx += 4;

    offer_pkt.options[opt_idx++] = DHCP_OPT_END;
    size_t offer_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;

    /* Process Offer */
    int rc = dhcp_client_process_offer(&client, &offer_pkt, offer_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client.offers_received == 1);
    TEST_ASSERT(client.lease.ip == net_ipv4(192, 168, 1, 150));
    TEST_ASSERT(client.lease.netmask == mask);
    TEST_ASSERT(client.lease.gateway == gw);
    TEST_ASSERT(client.lease.lease_time_secs == 86400);

    /* Build Request */
    dhcp_packet_t req_pkt;
    size_t req_len = 0;
    rc = dhcp_client_build_request(&client, &req_pkt, &req_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client.state == DHCP_STATE_REQUESTING);
    TEST_ASSERT(client.requests_sent == 1);

    /* Verify Request Options */
    TEST_ASSERT(req_pkt.options[0] == DHCP_OPT_MESSAGE_TYPE);
    TEST_ASSERT(req_pkt.options[2] == DHCP_MSG_REQUEST);
    TEST_ASSERT(req_pkt.options[3] == DHCP_OPT_REQUESTED_IP);
    uint32_t req_ip = 0;
    memcpy(&req_ip, &req_pkt.options[5], 4);
    TEST_ASSERT(req_ip == net_ipv4(192, 168, 1, 150));

    printf("[PASS] test_dhcp_offer_parsing_and_request_generation\n");
}

/* 3. DHCPACK Processing and IP Stack Configuration */
static void test_dhcp_ack_and_lease_configuration(void) {
    ipv4_init();
    dns_resolver_init(dns_get_default_resolver());

    net_device_t dev;
    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&dev, "eth0", &mac_addr, 1500, 1000, NET_FLAG_UP, NULL);

    dhcp_client_t client;
    dhcp_client_init(&client, &dev);

    dhcp_packet_t disc_pkt;
    size_t disc_len = 0;
    dhcp_client_build_discover(&client, &disc_pkt, &disc_len);

    /* Synthesize DHCPACK */
    dhcp_packet_t ack_pkt;
    memset(&ack_pkt, 0, sizeof(ack_pkt));
    ack_pkt.op = DHCP_OP_BOOTREPLY;
    ack_pkt.htype = DHCP_HTYPE_ETHERNET;
    ack_pkt.hlen = DHCP_HLEN_ETHERNET;
    ack_pkt.xid = net_htonl(client.xid);
    ack_pkt.yiaddr = net_ipv4(10, 0, 2, 15);
    ack_pkt.magic = net_htonl(DHCP_MAGIC_COOKIE);

    size_t opt_idx = 0;
    ack_pkt.options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    ack_pkt.options[opt_idx++] = 1;
    ack_pkt.options[opt_idx++] = DHCP_MSG_ACK;

    ack_pkt.options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    ack_pkt.options[opt_idx++] = 4;
    uint32_t mask = net_ipv4(255, 255, 255, 0);
    memcpy(&ack_pkt.options[opt_idx], &mask, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_ROUTER;
    ack_pkt.options[opt_idx++] = 4;
    uint32_t gw = net_ipv4(10, 0, 2, 2);
    memcpy(&ack_pkt.options[opt_idx], &gw, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_DNS_SERVERS;
    ack_pkt.options[opt_idx++] = 4;
    uint32_t dns_ip = net_ipv4(10, 0, 2, 3);
    memcpy(&ack_pkt.options[opt_idx], &dns_ip, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_SERVER_ID;
    ack_pkt.options[opt_idx++] = 4;
    memcpy(&ack_pkt.options[opt_idx], &gw, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_END;
    size_t ack_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;

    int rc = dhcp_client_process_ack(&client, &ack_pkt, ack_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client.state == DHCP_STATE_BOUND);
    TEST_ASSERT(client.acks_received == 1);
    TEST_ASSERT(client.lease.valid == true);

    /* Verify device IP assignment */
    TEST_ASSERT(dev.ipv4_addr == net_ipv4(10, 0, 2, 15));
    TEST_ASSERT(dev.ipv4_subnet == mask);
    TEST_ASSERT(dev.ipv4_gateway == gw);

    /* Verify routing table was populated */
    ipv4_route_entry_t r_entry;
    rc = ipv4_route_lookup(ipv4_get_default_routing_table(), net_ipv4(10, 0, 2, 50), &r_entry);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(r_entry.dev == &dev);

    /* Verify default gateway route lookup */
    rc = ipv4_route_lookup(ipv4_get_default_routing_table(), net_ipv4(8, 8, 8, 8), &r_entry);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(r_entry.gateway == gw);

    /* Verify DNS nameserver configuration */
    dns_resolver_t* resolver = dns_get_default_resolver();
    TEST_ASSERT(resolver->primary_server == dns_ip);

    printf("[PASS] test_dhcp_ack_and_lease_configuration\n");
}

/* 4. DHCPNAK and DHCPRELEASE Handling */
static void test_dhcp_nak_and_release(void) {
    dhcp_client_t client;
    dhcp_client_init(&client, NULL);

    dhcp_packet_t disc_pkt;
    size_t disc_len = 0;
    dhcp_client_build_discover(&client, &disc_pkt, &disc_len);

    /* Synthesize DHCPNAK */
    dhcp_packet_t nak_pkt;
    memset(&nak_pkt, 0, sizeof(nak_pkt));
    nak_pkt.op = DHCP_OP_BOOTREPLY;
    nak_pkt.htype = DHCP_HTYPE_ETHERNET;
    nak_pkt.hlen = DHCP_HLEN_ETHERNET;
    nak_pkt.xid = net_htonl(client.xid);
    nak_pkt.magic = net_htonl(DHCP_MAGIC_COOKIE);

    nak_pkt.options[0] = DHCP_OPT_MESSAGE_TYPE;
    nak_pkt.options[1] = 1;
    nak_pkt.options[2] = DHCP_MSG_NAK;
    nak_pkt.options[3] = DHCP_OPT_END;

    int rc = dhcp_client_process_ack(&client, &nak_pkt, sizeof(nak_pkt));
    TEST_ASSERT(rc == -EADDRNOTAVAIL);
    TEST_ASSERT(client.state == DHCP_STATE_INIT);
    TEST_ASSERT(client.naks_received == 1);
    TEST_ASSERT(client.lease.valid == false);

    /* Re-bind synthetic lease and test Release */
    client.state = DHCP_STATE_BOUND;
    client.lease.ip = net_ipv4(192, 168, 1, 10);
    client.lease.valid = true;

    dhcp_packet_t rel_pkt;
    size_t rel_len = 0;
    rc = dhcp_client_build_release(&client, &rel_pkt, &rel_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client.state == DHCP_STATE_INIT);
    TEST_ASSERT(client.lease.valid == false);
    TEST_ASSERT(client.releases_sent == 1);
    TEST_ASSERT(rel_pkt.ciaddr == net_ipv4(192, 168, 1, 10));

    printf("[PASS] test_dhcp_nak_and_release\n");
}

/* 5. DNS Name Encoding and RFC 1035 Compression */
static void test_dns_name_encoding_and_compression(void) {
    /* 1. Dotted hostname encoding */
    uint8_t qname[128];
    size_t qlen = 0;
    int rc = dns_encode_qname("kernel.zefite.org", qname, sizeof(qname), &qlen);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(qlen == 19); /* 1+6 + 1+6 + 1+3 + 1 = 19 */
    TEST_ASSERT(qname[0] == 6);
    TEST_ASSERT(memcmp(&qname[1], "kernel", 6) == 0);
    TEST_ASSERT(qname[7] == 6);
    TEST_ASSERT(memcmp(&qname[8], "zefite", 6) == 0);
    TEST_ASSERT(qname[14] == 3);
    TEST_ASSERT(memcmp(&qname[15], "org", 3) == 0);
    TEST_ASSERT(qname[18] == 0);

    /* 2. Decoding standard name */
    char decoded[128];
    size_t offset = 0;
    rc = dns_decode_qname(qname, qlen, &offset, decoded, sizeof(decoded));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(strcmp(decoded, "kernel.zefite.org") == 0);
    TEST_ASSERT(offset == 19);

    /* 3. Compression pointer chasing (0xC000) */
    uint8_t compressed_pkt[64];
    memset(compressed_pkt, 0, sizeof(compressed_pkt));
    /* Place "zefite.os" at offset 12 */
    size_t zlen = 0;
    dns_encode_qname("zefite.os", compressed_pkt + 12, sizeof(compressed_pkt) - 12, &zlen);
    /* At offset 30, place label "mail" followed by compression pointer to offset 12 */
    compressed_pkt[30] = 4;
    memcpy(&compressed_pkt[31], "mail", 4);
    compressed_pkt[35] = 0xC0;
    compressed_pkt[36] = 12;

    offset = 30;
    rc = dns_decode_qname(compressed_pkt, sizeof(compressed_pkt), &offset, decoded, sizeof(decoded));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(strcmp(decoded, "mail.zefite.os") == 0);
    TEST_ASSERT(offset == 37);

    /* 4. Infinite loop pointer prevention */
    uint8_t loop_pkt[32];
    memset(loop_pkt, 0, sizeof(loop_pkt));
    loop_pkt[0] = 0xC0;
    loop_pkt[1] = 0x00; /* Points back to offset 0 */
    offset = 0;
    rc = dns_decode_qname(loop_pkt, sizeof(loop_pkt), &offset, decoded, sizeof(decoded));
    TEST_ASSERT(rc == -ELOOP);

    printf("[PASS] test_dns_name_encoding_and_compression\n");
}

/* 6. DNS Query Construction and Response Parsing */
static void test_dns_query_and_response_parsing(void) {
    uint8_t qbuf[256];
    size_t qlen = 0;
    uint16_t test_xid = 0x7788;
    int rc = dns_build_query(test_xid, "api.zefite.org", DNS_TYPE_A, qbuf, sizeof(qbuf), &qlen);
    TEST_ASSERT(rc == EOK);

    dns_header_t* qhdr = (dns_header_t*)qbuf;
    TEST_ASSERT(net_ntohs(qhdr->id) == test_xid);
    TEST_ASSERT(net_ntohs(qhdr->qdcount) == 1);
    TEST_ASSERT(net_ntohs(qhdr->flags) == DNS_FLAG_RD);

    /* Synthesize DNS Response: Query + Answer */
    uint8_t resp_buf[256];
    memcpy(resp_buf, qbuf, qlen);
    dns_header_t* rhdr = (dns_header_t*)resp_buf;
    rhdr->flags = net_htons(DNS_FLAG_QR | DNS_FLAG_RD | DNS_FLAG_RA); /* Response, no error */
    rhdr->ancount = net_htons(1);

    /* Append Answer Record at tail of question */
    size_t tail = qlen;
    /* Name pointer to question at offset 12 */
    resp_buf[tail++] = 0xC0;
    resp_buf[tail++] = 12;

    /* TYPE = A (1), CLASS = IN (1) */
    uint16_t atype = net_htons(DNS_TYPE_A);
    uint16_t aclass = net_htons(DNS_CLASS_IN);
    uint32_t attl = 3600;
    uint32_t attl_wire = (uint32_t)(((attl & 0xFF) << 24) | ((attl & 0xFF00) << 8) |
                                   ((attl & 0xFF0000) >> 8) | ((attl & 0xFF000000) >> 24));
    uint16_t rdlen = net_htons(4);
    uint32_t resolved_ip = net_ipv4(93, 184, 216, 34);

    memcpy(&resp_buf[tail], &atype, 2); tail += 2;
    memcpy(&resp_buf[tail], &aclass, 2); tail += 2;
    memcpy(&resp_buf[tail], &attl_wire, 4); tail += 4;
    memcpy(&resp_buf[tail], &rdlen, 2); tail += 2;
    memcpy(&resp_buf[tail], &resolved_ip, 4); tail += 4;

    /* Parse Response */
    uint32_t parsed_ip = 0;
    uint32_t parsed_ttl = 0;
    rc = dns_parse_response(resp_buf, tail, test_xid, &parsed_ip, &parsed_ttl);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(parsed_ip == resolved_ip);
    TEST_ASSERT(parsed_ttl == attl);

    /* Negative test: Mismatched XID */
    rc = dns_parse_response(resp_buf, tail, 0x1111, &parsed_ip, &parsed_ttl);
    TEST_ASSERT(rc == -EINVAL);

    /* Negative test: NXDOMAIN */
    rhdr->flags = net_htons(DNS_FLAG_QR | DNS_RCODE_NXDOMAIN);
    rc = dns_parse_response(resp_buf, tail, test_xid, &parsed_ip, &parsed_ttl);
    TEST_ASSERT(rc == -ENOENT);

    printf("[PASS] test_dns_query_and_response_parsing\n");
}

/* 7. DNS In-Memory Cache Table and Eviction Policies */
static void test_dns_cache_lifecycle_and_eviction(void) {
    dns_cache_t cache;
    dns_cache_init(&cache);
    TEST_ASSERT(cache.count == 0);

    /* Insert test entries */
    int rc = dns_cache_insert(&cache, "alpha.zefite.org", net_ipv4(10, 0, 0, 1), 60);
    TEST_ASSERT(rc == EOK);
    rc = dns_cache_insert(&cache, "beta.zefite.org", net_ipv4(10, 0, 0, 2), 120);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(cache.count == 2);

    /* Cache Hits */
    uint32_t ip = 0;
    rc = dns_cache_lookup(&cache, "alpha.zefite.org", &ip);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ip == net_ipv4(10, 0, 0, 1));
    TEST_ASSERT(cache.hits == 1);

    rc = dns_cache_lookup(&cache, "beta.zefite.org", &ip);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ip == net_ipv4(10, 0, 0, 2));
    TEST_ASSERT(cache.hits == 2);

    /* Cache Miss */
    rc = dns_cache_lookup(&cache, "missing.zefite.org", &ip);
    TEST_ASSERT(rc == -ENOENT);
    TEST_ASSERT(cache.misses == 1);

    /* Fill cache to capacity (32 entries) */
    char hbuf[64];
    for (size_t i = 2; i < DNS_CACHE_CAPACITY; i++) {
        snprintf(hbuf, sizeof(hbuf), "node%zu.zefite.org", i);
        rc = dns_cache_insert(&cache, hbuf, net_ipv4(10, 0, (uint8_t)(i >> 8), (uint8_t)(i & 0xFF)), 300);
        TEST_ASSERT(rc == EOK);
    }
    TEST_ASSERT(cache.count == DNS_CACHE_CAPACITY);

    /* Insert 33rd entry triggering eviction */
    rc = dns_cache_insert(&cache, "overflow.zefite.org", net_ipv4(172, 16, 0, 1), 500);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(cache.evictions == 1);

    rc = dns_cache_lookup(&cache, "overflow.zefite.org", &ip);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ip == net_ipv4(172, 16, 0, 1));

    /* Flush Cache */
    dns_cache_flush(&cache);
    TEST_ASSERT(cache.count == 0);
    rc = dns_cache_lookup(&cache, "overflow.zefite.org", &ip);
    TEST_ASSERT(rc == -ENOENT);

    printf("[PASS] test_dns_cache_lifecycle_and_eviction\n");
}

/* 8. Network Diagnostics and Telemetry Aggregation */
static void test_network_diagnostics_snapshot(void) {
    vfs_init();
    ipv4_init();
    icmp_init();
    udp_init();
    tcp_init();
    socket_subsystem_init();
    dns_resolver_init(dns_get_default_resolver());
    dhcp_client_init(dhcp_get_default_client(), NULL);

    /* Create dummy socket to populate metrics */
    zefite_socket_t* s = NULL;
    int rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s);
    TEST_ASSERT(rc == EOK);

    /* Insert mock DNS entry */
    dns_cache_insert(&dns_get_default_resolver()->cache, "diag.zefite.os", net_ipv4(127, 0, 0, 1), 300);

    /* Capture Diagnostic Snapshot */
    net_diag_snapshot_t snap;
    rc = net_diag_get_snapshot(&snap);
    TEST_ASSERT(rc == EOK);

    TEST_ASSERT(snap.socket_table_count >= 1);
    TEST_ASSERT(snap.socket_dgram_count >= 1);
    TEST_ASSERT(snap.dns_cache_entries >= 1);

    /* Format ASCII diagnostic summary */
    char summary_buf[1024];
    rc = net_diag_format_summary(&snap, summary_buf, sizeof(summary_buf));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(strlen(summary_buf) > 100);
    TEST_ASSERT(strstr(summary_buf, "Zefite OS Network Subsystem Diagnostics") != NULL);
    TEST_ASSERT(strstr(summary_buf, "Sockets Total:") != NULL);
    TEST_ASSERT(strstr(summary_buf, "DNS Cache Entries:") != NULL);

    socket_close(s);
    printf("[PASS] test_network_diagnostics_snapshot\n");
}

/* 9. NT03 Regression: DNS QNAME Terminator and DHCP Lease Expiry Under Live Clock */
static void test_nt03_dns_truncation_and_dhcp_lease_expiry(void) {
    char decoded[128];
    size_t offset = 0;

    /* Truncated empty slice */
    const uint8_t single_byte[] = { 3 };
    offset = 1;
    TEST_ASSERT(dns_decode_qname(single_byte, sizeof(single_byte), &offset, decoded, sizeof(decoded)) == -EINVAL);

    /* Valid label followed by EOF without trailing root 0x00 octet */
    const uint8_t unterminated[] = { 3, 'w', 'w', 'w', 6, 'z', 'e', 'f', 'i', 't', 'e' };
    offset = 0;
    TEST_ASSERT(dns_decode_qname(unterminated, sizeof(unterminated), &offset, decoded, sizeof(decoded)) == -EINVAL);

    /* Compression pointer cycle: 0xC000 targets offset 0, whose labels lead
       back to the pointer at offset 4. The jump-depth guard reports -ELOOP. */
    const uint8_t bad_ptr_pkt[] = { 3, 'a', 'p', 'i', 0xC0, 0x00 };
    offset = 4;
    TEST_ASSERT(dns_decode_qname(bad_ptr_pkt, sizeof(bad_ptr_pkt), &offset, decoded, sizeof(decoded)) == -ELOOP);

    /* Pointer target runs labels to end of packet with no root 0x00 octet */
    const uint8_t ptr_unterminated[] = { 0xC0, 0x02, 2, 'w', 'w' };
    offset = 0;
    TEST_ASSERT(dns_decode_qname(ptr_unterminated, sizeof(ptr_unterminated), &offset, decoded, sizeof(decoded)) == -EINVAL);

    /* Invalid RFC 1035 label type bits (01 or 10) */
    const uint8_t bad_label_bits[] = { 0x41, 'a', 0x00 };
    offset = 0;
    TEST_ASSERT(dns_decode_qname(bad_label_bits, sizeof(bad_label_bits), &offset, decoded, sizeof(decoded)) == -EINVAL);

    /* Root name 0x00 still decodes cleanly */
    const uint8_t root_name[] = { 0x00 };
    offset = 0;
    TEST_ASSERT(dns_decode_qname(root_name, sizeof(root_name), &offset, decoded, sizeof(decoded)) == EOK);
    TEST_ASSERT(decoded[0] == '\0');
    TEST_ASSERT(offset == 1);

    /* DHCP lease expiry with controlled 100 Hz monotonic clock */
    timer_init(100);
    ipv4_init();
    dns_resolver_init(dns_get_default_resolver());

    net_device_t dev;
    uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xCC, 0xDD, 0xEE };
    net_mac_addr_t mac_addr;
    memcpy(mac_addr.addr, mac, 6);
    net_device_init(&dev, "eth1", &mac_addr, 1500, 1000, NET_FLAG_UP, NULL);

    dhcp_client_t client;
    dhcp_client_init(&client, &dev);

    dhcp_packet_t disc_pkt;
    size_t disc_len = 0;
    TEST_ASSERT(dhcp_client_build_discover(&client, &disc_pkt, &disc_len) == EOK);

    dhcp_packet_t ack_pkt;
    memset(&ack_pkt, 0, sizeof(ack_pkt));
    ack_pkt.op = DHCP_OP_BOOTREPLY;
    ack_pkt.htype = DHCP_HTYPE_ETHERNET;
    ack_pkt.hlen = DHCP_HLEN_ETHERNET;
    ack_pkt.xid = net_htonl(client.xid);
    ack_pkt.yiaddr = net_ipv4(10, 0, 5, 42);
    ack_pkt.magic = net_htonl(DHCP_MAGIC_COOKIE);

    size_t opt_idx = 0;
    ack_pkt.options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    ack_pkt.options[opt_idx++] = 1;
    ack_pkt.options[opt_idx++] = DHCP_MSG_ACK;

    ack_pkt.options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    ack_pkt.options[opt_idx++] = 4;
    uint32_t mask = net_ipv4(255, 255, 255, 0);
    memcpy(&ack_pkt.options[opt_idx], &mask, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_LEASE_TIME;
    ack_pkt.options[opt_idx++] = 4;
    uint32_t lease_secs_net = net_htonl(2U);
    memcpy(&ack_pkt.options[opt_idx], &lease_secs_net, 4);
    opt_idx += 4;

    ack_pkt.options[opt_idx++] = DHCP_OPT_END;
    size_t ack_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;

    TEST_ASSERT(dhcp_client_process_ack(&client, &ack_pkt, ack_len) == EOK);

    dhcp_lease_t lease;
    TEST_ASSERT(dhcp_client_get_state(&client) == DHCP_STATE_BOUND);
    TEST_ASSERT(dhcp_client_get_lease(&client, &lease) == EOK);
    TEST_ASSERT(lease.lease_time_secs == 2);

    /* Advance 199 ticks (1990 ms < 2000 ms): lease must stay valid */
    for (int i = 0; i < 199; i++) {
        timer_on_tick();
    }
    TEST_ASSERT(dhcp_client_get_state(&client) == DHCP_STATE_BOUND);
    TEST_ASSERT(dhcp_client_get_lease(&client, &lease) == EOK);

    /* Advance final 10 ms tick to reach 2000 ms expiry */
    timer_on_tick();
    TEST_ASSERT(dhcp_client_get_state(&client) == DHCP_STATE_INIT);
    TEST_ASSERT(dhcp_client_get_lease(&client, &lease) == -ENODATA);

    /* Payloads beyond the fixed dhcp_packet_t buffer are rejected before the
       option scan can read past the caller's packet memory (FZ01). */
    TEST_ASSERT(dhcp_client_process_ack(&client, &ack_pkt, sizeof(ack_pkt) + 1) == -EINVAL);
    TEST_ASSERT(dhcp_client_process_offer(&client, &ack_pkt, sizeof(ack_pkt) + 1) == -EINVAL);

    printf("[PASS] test_nt03_dns_truncation_and_dhcp_lease_expiry\n");
}

int main(void) {
    printf("==============================================================================\n");
    printf("Zefite OS - Automated Host Unit Tests (Phase N10: DHCP, DNS, & Net Diag)\n");
    printf("==============================================================================\n");

    test_dhcp_client_discover_construction();
    test_dhcp_offer_parsing_and_request_generation();
    test_dhcp_ack_and_lease_configuration();
    test_dhcp_nak_and_release();
    test_dns_name_encoding_and_compression();
    test_dns_query_and_response_parsing();
    test_dns_cache_lifecycle_and_eviction();
    test_network_diagnostics_snapshot();
    test_nt03_dns_truncation_and_dhcp_lease_expiry();

    printf("==============================================================================\n");
    printf("ALL 9 NETWORK SERVICE TEST SUITES PASSED (100%% Success Rate)\n");
    printf("==============================================================================\n");
    return 0;
}
