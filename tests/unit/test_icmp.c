#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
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
static void test_icmp_wire_header_layout_and_constants(void) {
    TEST_ASSERT(sizeof(icmp_header_t) == 8);

    icmp_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));

    hdr.type = ICMP_TYPE_ECHO_REQUEST;
    hdr.code = 0;
    hdr.rest.echo.id = net_htons(0x1234);
    hdr.rest.echo.seq = net_htons(0x0001);

    uint8_t* base = (uint8_t*)&hdr;
    TEST_ASSERT((uint8_t*)&hdr.type - base == 0);
    TEST_ASSERT((uint8_t*)&hdr.code - base == 1);
    TEST_ASSERT((uint8_t*)&hdr.checksum - base == 2);
    TEST_ASSERT((uint8_t*)&hdr.rest.echo.id - base == 4);
    TEST_ASSERT((uint8_t*)&hdr.rest.echo.seq - base == 6);

    printf("[PASS] test_icmp_wire_header_layout_and_constants\n");
}

/* 2. Checksum Computation and Verification */
static void test_icmp_checksum_computation_and_verification(void) {
    /* Standard Echo Request test datagram: 8-byte header + 4-byte payload */
    uint8_t packet[12] = {
        0x08, 0x00, 0x00, 0x00, /* Type 8 (Echo Req), Code 0, Checksum 0 */
        0x12, 0x34, 0x00, 0x01, /* ID 0x1234, Seq 0x0001 */
        'T',  'E',  'S',  'T'   /* Data payload */
    };

    uint16_t csum = net_checksum(packet, sizeof(packet));
    TEST_ASSERT(csum != 0);

    /* Write checksum into packet (in network byte order) */
    uint16_t wire_csum = net_htons(csum);
    memcpy(&packet[2], &wire_csum, sizeof(uint16_t));

    /* Verification should now yield exactly 0 */
    TEST_ASSERT(net_checksum(packet, sizeof(packet)) == 0);

    /* Odd byte length handling */
    uint8_t odd_packet[9] = { 0x08, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0xAA };
    uint16_t odd_csum = net_checksum(odd_packet, sizeof(odd_packet));
    uint16_t odd_wire = net_htons(odd_csum);
    memcpy(&odd_packet[2], &odd_wire, sizeof(uint16_t));
    TEST_ASSERT(net_checksum(odd_packet, sizeof(odd_packet)) == 0);

    printf("[PASS] test_icmp_checksum_computation_and_verification\n");
}

/* 3. Echo Request and Echo Reply Construction */
static void test_icmp_echo_request_and_reply_construction(void) {
    net_pkt_t pkt;
    const char* ping_data = "PING_PAYLOAD_12345";
    size_t data_len = strlen(ping_data);

    /* A. Build Echo Request */
    int rc = icmp_build_echo_request(&pkt, 0x55AA, 42, ping_data, data_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == ICMP_HEADER_LEN + data_len);

    const icmp_header_t* hdr = (const icmp_header_t*)pkt.data;
    TEST_ASSERT(hdr->type == ICMP_TYPE_ECHO_REQUEST);
    TEST_ASSERT(hdr->code == 0);
    TEST_ASSERT(net_ntohs(hdr->rest.echo.id) == 0x55AA);
    TEST_ASSERT(net_ntohs(hdr->rest.echo.seq) == 42);
    TEST_ASSERT(net_checksum(pkt.data, pkt.length) == 0);
    TEST_ASSERT(memcmp(pkt.data + ICMP_HEADER_LEN, ping_data, data_len) == 0);

    /* B. Build Echo Reply */
    net_pkt_t reply_pkt;
    rc = icmp_build_echo_reply(&reply_pkt, 0x55AA, 42, ping_data, data_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(reply_pkt.length == ICMP_HEADER_LEN + data_len);

    const icmp_header_t* rep_hdr = (const icmp_header_t*)reply_pkt.data;
    TEST_ASSERT(rep_hdr->type == ICMP_TYPE_ECHO_REPLY);
    TEST_ASSERT(rep_hdr->code == 0);
    TEST_ASSERT(net_ntohs(rep_hdr->rest.echo.id) == 0x55AA);
    TEST_ASSERT(net_ntohs(rep_hdr->rest.echo.seq) == 42);
    TEST_ASSERT(net_checksum(reply_pkt.data, reply_pkt.length) == 0);
    TEST_ASSERT(memcmp(reply_pkt.data + ICMP_HEADER_LEN, ping_data, data_len) == 0);

    printf("[PASS] test_icmp_echo_request_and_reply_construction\n");
}

/* 4. Ingress Parsing and Validation */
static void test_icmp_packet_parsing_and_validation(void) {
    net_pkt_t pkt;
    const char* data = "DIAGNOSTIC";
    icmp_build_echo_request(&pkt, 0x0102, 10, data, strlen(data));

    icmp_header_t parsed_hdr;
    const void* payload = NULL;
    size_t payload_len = 0;

    /* A. Valid packet passes */
    int rc = icmp_parse_packet(pkt.data, pkt.length, &parsed_hdr, &payload, &payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(parsed_hdr.type == ICMP_TYPE_ECHO_REQUEST);
    TEST_ASSERT(payload_len == strlen(data));
    TEST_ASSERT(memcmp(payload, data, payload_len) == 0);

    /* B. Truncated buffer (< 8 bytes) */
    TEST_ASSERT(icmp_parse_packet(pkt.data, 7, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    /* C. Corrupted checksum */
    pkt.data[2] ^= 0xFF;
    TEST_ASSERT(icmp_parse_packet(pkt.data, pkt.length, &parsed_hdr, &payload, &payload_len) == -EINVAL);

    printf("[PASS] test_icmp_packet_parsing_and_validation\n");
}

/* 5. Destination Unreachable and Time Exceeded Construction */
static void test_icmp_dest_unreach_and_time_exceeded_construction(void) {
    /* Build a dummy offending IPv4 UDP packet */
    net_pkt_t offending_pkt;
    const char* udp_data = "OFFENDING_UDP_PACKET";
    int rc = ipv4_build_packet(&offending_pkt,
                               net_ipv4(192, 168, 1, 50),
                               net_ipv4(192, 168, 1, 100),
                               IP_PROTO_UDP,
                               64,
                               udp_data,
                               strlen(udp_data));
    TEST_ASSERT(rc == EOK);

    /* A. Destination Unreachable (Code 1 = Host Unreachable) */
    net_pkt_t unreach_pkt;
    rc = icmp_build_dest_unreach(&unreach_pkt, ICMP_CODE_HOST_UNREACH, offending_pkt.data, offending_pkt.length);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(unreach_pkt.length >= ICMP_HEADER_LEN + IPV4_MIN_HEADER_LEN + 8);

    const icmp_header_t* unreach_hdr = (const icmp_header_t*)unreach_pkt.data;
    TEST_ASSERT(unreach_hdr->type == ICMP_TYPE_DEST_UNREACH);
    TEST_ASSERT(unreach_hdr->code == ICMP_CODE_HOST_UNREACH);
    TEST_ASSERT(net_checksum(unreach_pkt.data, unreach_pkt.length) == 0);

    /* Verify embedded original IP header */
    const ipv4_header_t* embedded_ip = (const ipv4_header_t*)(unreach_pkt.data + ICMP_HEADER_LEN);
    TEST_ASSERT(embedded_ip->protocol == IP_PROTO_UDP);
    TEST_ASSERT(embedded_ip->src_ip == net_ipv4(192, 168, 1, 50));
    TEST_ASSERT(embedded_ip->dest_ip == net_ipv4(192, 168, 1, 100));

    /* B. Time Exceeded (Code 0 = TTL Exceeded in Transit) */
    net_pkt_t ttl_pkt;
    rc = icmp_build_time_exceeded(&ttl_pkt, ICMP_CODE_TTL_EXCEEDED, offending_pkt.data, offending_pkt.length);
    TEST_ASSERT(rc == EOK);

    const icmp_header_t* ttl_hdr = (const icmp_header_t*)ttl_pkt.data;
    TEST_ASSERT(ttl_hdr->type == ICMP_TYPE_TIME_EXCEEDED);
    TEST_ASSERT(ttl_hdr->code == ICMP_CODE_TTL_EXCEEDED);
    TEST_ASSERT(net_checksum(ttl_pkt.data, ttl_pkt.length) == 0);

    printf("[PASS] test_icmp_dest_unreach_and_time_exceeded_construction\n");
}

/* 6. RFC 1122 Error Loop Suppression */
static void test_icmp_error_loop_suppression_rfc1122(void) {
    net_pkt_t pkt;

    /* A. Offending packet is an ICMP error packet */
    uint8_t icmp_err_body[ICMP_HEADER_LEN + 28];
    memset(icmp_err_body, 0, sizeof(icmp_err_body));
    icmp_header_t* err_hdr = (icmp_header_t*)icmp_err_body;
    err_hdr->type = ICMP_TYPE_DEST_UNREACH;
    err_hdr->code = ICMP_CODE_PORT_UNREACH;

    net_pkt_t icmp_err_ip;
    int rc = ipv4_build_packet(&icmp_err_ip,
                               net_ipv4(10, 0, 0, 1),
                               net_ipv4(10, 0, 0, 2),
                               IP_PROTO_ICMP,
                               64,
                               icmp_err_body,
                               sizeof(icmp_err_body));
    TEST_ASSERT(rc == EOK);

    /* Building an ICMP error in response to an ICMP error must be rejected with -EPERM */
    rc = icmp_build_dest_unreach(&pkt, ICMP_CODE_HOST_UNREACH, icmp_err_ip.data, icmp_err_ip.length);
    TEST_ASSERT(rc == -EPERM);
    rc = icmp_build_time_exceeded(&pkt, ICMP_CODE_TTL_EXCEEDED, icmp_err_ip.data, icmp_err_ip.length);
    TEST_ASSERT(rc == -EPERM);

    /* B. Offending packet destined to broadcast address */
    net_pkt_t bcast_ip;
    rc = ipv4_build_packet(&bcast_ip,
                           net_ipv4(10, 0, 0, 1),
                           IPV4_ADDR_BROADCAST,
                           IP_PROTO_UDP,
                           64,
                           "DATA",
                           4);
    TEST_ASSERT(rc == EOK);
    rc = icmp_build_dest_unreach(&pkt, ICMP_CODE_PORT_UNREACH, bcast_ip.data, bcast_ip.length);
    TEST_ASSERT(rc == -EPERM);

    /* C. Offending packet destined to multicast address (224.0.0.1) */
    net_pkt_t mcast_ip;
    rc = ipv4_build_packet(&mcast_ip,
                           net_ipv4(10, 0, 0, 1),
                           net_ipv4(224, 0, 0, 1),
                           IP_PROTO_UDP,
                           64,
                           "DATA",
                           4);
    TEST_ASSERT(rc == EOK);
    rc = icmp_build_dest_unreach(&pkt, ICMP_CODE_PORT_UNREACH, mcast_ip.data, mcast_ip.length);
    TEST_ASSERT(rc == -EPERM);

    /* D. Offending packet is a non-initial fragment (offset != 0) */
    net_pkt_t frag_ip;
    rc = ipv4_build_packet(&frag_ip,
                           net_ipv4(10, 0, 0, 1),
                           net_ipv4(10, 0, 0, 2),
                           IP_PROTO_UDP,
                           64,
                           "DATA",
                           4);
    TEST_ASSERT(rc == EOK);
    ipv4_header_t* fhdr = (ipv4_header_t*)frag_ip.data;
    fhdr->flags_frag = net_htons(10); /* Fragment offset = 10 (80 bytes) */
    fhdr->checksum = ipv4_header_checksum(fhdr);

    rc = icmp_build_dest_unreach(&pkt, ICMP_CODE_PORT_UNREACH, frag_ip.data, frag_ip.length);
    TEST_ASSERT(rc == -EPERM);

    printf("[PASS] test_icmp_error_loop_suppression_rfc1122\n");
}

/* 7. Ping Session State Tracking */
static void test_icmp_ping_session_management(void) {
    icmp_init();

    uint16_t id = 0x1234;
    uint16_t seq = 1;
    uint32_t target = net_ipv4(192, 168, 1, 1);

    /* A. Register ping session */
    int rc = icmp_register_ping_session(id, seq, target);
    TEST_ASSERT(rc == EOK);

    /* Initially not received */
    bool received = false;
    uint64_t rtt = 0;
    rc = icmp_check_ping_reply(id, seq, &received, &rtt);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(received == false);

    /* Simulate arrival of Echo Reply */
    net_pkt_t reply_pkt;
    icmp_build_echo_reply(&reply_pkt, id, seq, "PONG", 4);

    net_device_t mock_dev;
    memset(&mock_dev, 0, sizeof(mock_dev));
    mock_dev.ipv4_addr = target;

    ipv4_header_t mock_ip_hdr;
    memset(&mock_ip_hdr, 0, sizeof(mock_ip_hdr));
    mock_ip_hdr.src_ip = target;
    mock_ip_hdr.dest_ip = net_ipv4(192, 168, 1, 50);
    mock_ip_hdr.protocol = IP_PROTO_ICMP;

    rc = icmp_rx_handler(&mock_dev, &mock_ip_hdr, reply_pkt.data, reply_pkt.length);
    TEST_ASSERT(rc == EOK);

    /* Session must now indicate reply received */
    rc = icmp_check_ping_reply(id, seq, &received, &rtt);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(received == true);

    printf("[PASS] test_icmp_ping_session_management\n");
}

/* 8. End-to-End Loopback Ping Diagnostics (Request -> Reflection -> Reply -> Reflection) */
static void test_icmp_loopback_ping_end_to_end(void) {
    /* Initialize subsystems */
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    icmp_reset_stats();

    uint16_t ping_id = 0xAA55;
    uint16_t ping_seq = 100;
    const char* ping_data = "LOOPBACK_ECHO_PING_TEST";

    /* Step 1: Send ICMP Echo Request to local address 127.0.0.1 */
    rc = icmp_send_echo(net_ipv4(127, 0, 0, 1), ping_id, ping_seq, ping_data, strlen(ping_data));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(lo_dev.stats.tx_packets == 1);
    TEST_ASSERT(lo_dev.stats.rx_packets == 1);

    /* Step 2: Pop reflected Echo Request frame from loopback queue */
    uint8_t req_frame[NET_PKT_BUFFER_SIZE];
    size_t req_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, req_frame, sizeof(req_frame), &req_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(req_len > 0);

    /* Step 3: Dispatch frame through Ethernet layer */
    /* This dispatches to ipv4_rx_handler -> icmp_rx_handler, which detects Echo Request */
    /* and automatically generates & transmits an Echo Reply back onto lo0! */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, req_frame, req_len);
    TEST_ASSERT(rc == EOK);

    /* Loopback now has transmitted 2 packets (Request + Reply) and received 2 packets */
    TEST_ASSERT(lo_dev.stats.tx_packets == 2);
    TEST_ASSERT(lo_dev.stats.rx_packets == 2);

    /* Step 4: Pop reflected Echo Reply frame from loopback queue */
    uint8_t rep_frame[NET_PKT_BUFFER_SIZE];
    size_t rep_len = 0;
    rc = lo_dev.net_ops->receive(&lo_dev, rep_frame, sizeof(rep_frame), &rep_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(rep_len > 0);

    /* Step 5: Dispatch Echo Reply frame through Ethernet layer */
    /* This dispatches to ipv4_rx_handler -> icmp_rx_handler, which records reply received! */
    rc = eth_dispatch_frame(eth_get_default_registry(), &lo_dev, rep_frame, rep_len);
    TEST_ASSERT(rc == EOK);

    /* Step 6: Verify ping session status */
    bool ping_received = false;
    uint64_t ping_rtt = 0;
    rc = icmp_check_ping_reply(ping_id, ping_seq, &ping_received, &ping_rtt);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ping_received == true);

    /* Step 7: Verify ICMP metrics */
    icmp_stats_t stats;
    icmp_get_stats(&stats);
    TEST_ASSERT(stats.echo_requests_tx == 1);
    TEST_ASSERT(stats.echo_requests_rx == 1);
    TEST_ASSERT(stats.echo_replies_tx == 1);
    TEST_ASSERT(stats.echo_replies_rx == 1);

    printf("[PASS] test_icmp_loopback_ping_end_to_end\n");
}

int main(void) {
    printf("=== Zefite OS Phase N06: ICMPv4 Protocol Engine Unit Tests ===\n");
    test_icmp_wire_header_layout_and_constants();
    test_icmp_checksum_computation_and_verification();
    test_icmp_echo_request_and_reply_construction();
    test_icmp_packet_parsing_and_validation();
    test_icmp_dest_unreach_and_time_exceeded_construction();
    test_icmp_error_loop_suppression_rfc1122();
    test_icmp_ping_session_management();
    test_icmp_loopback_ping_end_to_end();
    printf("All Phase N06 ICMPv4 Protocol Engine tests passed successfully.\n");
    return 0;
}
