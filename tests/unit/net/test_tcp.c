#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/tcp.h"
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

/* Helper: Loopback Packet Pump */
static int pump_loopback(net_device_t* dev) {
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;
    int rc = dev->net_ops->receive(dev, frame, sizeof(frame), &frame_len);
    if (rc != EOK) {
        return rc;
    }
    return eth_dispatch_frame(eth_get_default_registry(), dev, frame, frame_len);
}

/* 1. Header Layout, Field Offsets, and Sequence Macros */
static void test_tcp_wire_header_and_sequence_macros(void) {
    TEST_ASSERT(sizeof(tcp_header_t) == 20);
    TEST_ASSERT(sizeof(tcp_pseudo_header_t) == 12);

    tcp_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));

    hdr.src_port = net_htons(80);
    hdr.dest_port = net_htons(49152);
    hdr.seq_num = net_htonl(1000);
    hdr.ack_num = net_htonl(2000);
    tcp_set_header_len(&hdr, 20);
    hdr.flags = TCP_FLAG_SYN | TCP_FLAG_ACK;
    hdr.window_size = net_htons(8192);

    uint8_t* base = (uint8_t*)&hdr;
    TEST_ASSERT((uint8_t*)&hdr.src_port - base == 0);
    TEST_ASSERT((uint8_t*)&hdr.dest_port - base == 2);
    TEST_ASSERT((uint8_t*)&hdr.seq_num - base == 4);
    TEST_ASSERT((uint8_t*)&hdr.ack_num - base == 8);
    TEST_ASSERT((uint8_t*)&hdr.data_offset_res - base == 12);
    TEST_ASSERT((uint8_t*)&hdr.flags - base == 13);
    TEST_ASSERT((uint8_t*)&hdr.window_size - base == 14);
    TEST_ASSERT((uint8_t*)&hdr.checksum - base == 16);
    TEST_ASSERT((uint8_t*)&hdr.urgent_ptr - base == 18);

    TEST_ASSERT(tcp_header_len(&hdr) == 20);

    /* Test RFC 793 Modular Sequence Number Comparison */
    uint32_t s1 = 100;
    uint32_t s2 = 200;
    TEST_ASSERT(TCP_SEQ_LT(s1, s2));
    TEST_ASSERT(TCP_SEQ_LEQ(s1, s2));
    TEST_ASSERT(!TCP_SEQ_GT(s1, s2));
    TEST_ASSERT(!TCP_SEQ_GEQ(s1, s2));

    /* Wrap-around boundary: 0xFFFFFFF0 < 0x00000010 */
    uint32_t near_max = 0xFFFFFFF0U;
    uint32_t near_zero = 0x00000010U;
    TEST_ASSERT(TCP_SEQ_LT(near_max, near_zero));
    TEST_ASSERT(TCP_SEQ_LEQ(near_max, near_zero));
    TEST_ASSERT(TCP_SEQ_GT(near_zero, near_max));
    TEST_ASSERT(TCP_SEQ_GEQ(near_zero, near_max));

    printf("[PASS] test_tcp_wire_header_and_sequence_macros\n");
}

/* 2. Checksum Calculation and Validation */
static void test_tcp_checksum_calculation_and_validation(void) {
    uint32_t src_ip = net_ipv4(10, 0, 0, 1);
    uint32_t dest_ip = net_ipv4(10, 0, 0, 2);

    net_pkt_t pkt;
    const char* payload = "ZEFITE_TCP_CHECKSUM_TEST";
    size_t payload_len = strlen(payload);

    int rc = tcp_build_segment(&pkt, src_ip, dest_ip, 1234, 80, 500, 0, TCP_FLAG_SYN, 4096, payload, payload_len);
    TEST_ASSERT(rc == EOK);

    /* Verify RFC 1071 checksum over segment + pseudo header matches generated checksum */
    tcp_header_t* hdr = (tcp_header_t*)pkt.data;
    uint16_t expected_csum = net_ntohs(hdr->checksum);
    uint16_t verify_csum = tcp_checksum(src_ip, dest_ip, pkt.data, pkt.length);
    TEST_ASSERT(verify_csum == expected_csum);

    /* Independent RFC 1071 golden vector (guards against strict-aliasing elision
     * of the pseudo-header fields on optimized builds). */
    net_pkt_t syn_pkt;
    rc = tcp_build_segment(&syn_pkt, net_ipv4(10, 0, 2, 15), net_ipv4(10, 0, 2, 100),
                           49200U, 7777U, 0x12345678U, 0U, TCP_FLAG_SYN, 8192U, NULL, 0U);
    TEST_ASSERT(rc == EOK);
    const tcp_header_t* syn_hdr = (const tcp_header_t*)syn_pkt.data;
    TEST_ASSERT(net_ntohs(syn_hdr->checksum) == 0x3032U);

    /* Corrupt one byte of payload */
    pkt.data[TCP_HEADER_MIN_LEN + 2] ^= 0x55;
    uint16_t corrupt_csum = tcp_checksum(src_ip, dest_ip, pkt.data, pkt.length);
    TEST_ASSERT(corrupt_csum != expected_csum);

    printf("[PASS] test_tcp_checksum_calculation_and_validation\n");
}

/* 3. Segment Serialization and Deserialization */
static void test_tcp_serialization_and_parsing(void) {
    net_pkt_t pkt;
    const char* payload = "SEGMENT_TEST_DATA";
    size_t payload_len = strlen(payload);

    uint32_t src_ip = net_ipv4(192, 168, 1, 50);
    uint32_t dest_ip = net_ipv4(192, 168, 1, 100);
    uint16_t src_port = 45000;
    uint16_t dest_port = 22;
    uint32_t seq = 0x55AA1122;
    uint32_t ack = 0x99887766;
    uint8_t flags = TCP_FLAG_ACK | TCP_FLAG_PSH;
    uint16_t window = 16384;

    int rc = tcp_build_segment(&pkt, src_ip, dest_ip, src_port, dest_port,
                               seq, ack, flags, window, payload, payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == TCP_HEADER_MIN_LEN + payload_len);

    tcp_header_t parsed_hdr;
    const void* parsed_payload = NULL;
    size_t parsed_payload_len = 0;

    rc = tcp_parse_segment(pkt.data, pkt.length, &parsed_hdr, &parsed_payload, &parsed_payload_len);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(parsed_hdr.src_port == src_port);
    TEST_ASSERT(parsed_hdr.dest_port == dest_port);
    TEST_ASSERT(parsed_hdr.seq_num == seq);
    TEST_ASSERT(parsed_hdr.ack_num == ack);
    TEST_ASSERT(parsed_hdr.flags == flags);
    TEST_ASSERT(parsed_hdr.window_size == window);
    TEST_ASSERT(parsed_payload_len == payload_len);
    TEST_ASSERT(memcmp(parsed_payload, payload, payload_len) == 0);

    /* Malformed header detection */
    rc = tcp_parse_segment(pkt.data, 15, &parsed_hdr, &parsed_payload, &parsed_payload_len);
    TEST_ASSERT(rc == -EINVAL);

    printf("[PASS] test_tcp_serialization_and_parsing\n");
}

/* 4. Socket Creation, Binding, and Port Collision */
static void test_tcp_socket_lifecycle_and_binding(void) {
    tcp_init();

    tcp_socket_t* s1 = NULL;
    int rc = tcp_socket_create(&s1);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s1 != NULL);
    TEST_ASSERT(s1->state == TCP_STATE_CLOSED);

    /* Bind s1 to 127.0.0.1:8080 */
    rc = tcp_socket_bind(s1, net_ipv4(127, 0, 0, 1), 8080);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s1->local_port == 8080);

    /* Create s2 and try to bind same port on same IP -> must fail with -EADDRINUSE */
    tcp_socket_t* s2 = NULL;
    rc = tcp_socket_create(&s2);
    TEST_ASSERT(rc == EOK);
    rc = tcp_socket_bind(s2, net_ipv4(127, 0, 0, 1), 8080);
    TEST_ASSERT(rc == -EADDRINUSE);

    /* Bind s2 to ephemeral port (0) */
    rc = tcp_socket_bind(s2, net_ipv4(127, 0, 0, 1), 0);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s2->local_port >= TCP_EPHEMERAL_PORT_MIN);
    TEST_ASSERT(s2->local_port <= TCP_EPHEMERAL_PORT_MAX);

    /* Close sockets */
    rc = tcp_socket_close(s1);
    TEST_ASSERT(rc == EOK);
    rc = tcp_socket_close(s2);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_tcp_socket_lifecycle_and_binding\n");
}

/* 5. End-to-End Three-Way Handshake (RFC 793) */
static void test_tcp_three_way_handshake(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    /* Server socket on 127.0.0.1:80 */
    tcp_socket_t* server_sock = NULL;
    rc = tcp_socket_create(&server_sock);
    TEST_ASSERT(rc == EOK);
    rc = tcp_socket_bind(server_sock, net_ipv4(127, 0, 0, 1), 80);
    TEST_ASSERT(rc == EOK);
    rc = tcp_socket_listen(server_sock);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server_sock->state == TCP_STATE_LISTEN);

    /* Client socket on 127.0.0.1:50000 connects to server */
    tcp_socket_t* client_sock = NULL;
    rc = tcp_socket_create(&client_sock);
    TEST_ASSERT(rc == EOK);
    rc = tcp_socket_bind(client_sock, net_ipv4(127, 0, 0, 1), 50000);
    TEST_ASSERT(rc == EOK);

    /* Client initiates connection (sends SYN) */
    rc = tcp_socket_connect(client_sock, net_ipv4(127, 0, 0, 1), 80);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client_sock->state == TCP_STATE_SYN_SENT);

    /* 1. Loopback delivers client SYN to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server_sock->state == TCP_STATE_SYN_RECEIVED);

    /* 2. Loopback delivers server SYN-ACK to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client_sock->state == TCP_STATE_ESTABLISHED);

    /* 3. Loopback delivers client final ACK to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server_sock->state == TCP_STATE_ESTABLISHED);

    /* Verify Sequence Number Synchronization */
    TEST_ASSERT(client_sock->snd_nxt == client_sock->iss + 1);
    TEST_ASSERT(server_sock->rcv_nxt == client_sock->snd_nxt);
    TEST_ASSERT(server_sock->snd_nxt == server_sock->iss + 1);
    TEST_ASSERT(client_sock->rcv_nxt == server_sock->snd_nxt);

    tcp_stats_t stats;
    tcp_get_stats(&stats);
    TEST_ASSERT(stats.conn_opened == 2); /* Both client and server marked ESTABLISHED */

    printf("[PASS] test_tcp_three_way_handshake\n");
}

/* 6. Bidirectional Data Exchange and Stream Buffering */
static int g_callback_invoked = 0;
static int test_stream_callback(tcp_socket_t* sock, const void* data, size_t len, void* arg) {
    (void)sock;
    (void)data;
    (void)len;
    (void)arg;
    g_callback_invoked++;
    return EOK;
}

static void test_tcp_data_exchange_and_stream_buffering(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    tcp_init();

    tcp_socket_t* server = NULL;
    tcp_socket_t* client = NULL;
    tcp_socket_create(&server);
    tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 7777);
    tcp_socket_listen(server);

    tcp_socket_create(&client);
    tcp_socket_bind(client, net_ipv4(127, 0, 0, 1), 40000);
    tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 7777);

    /* Complete 3-way handshake */
    pump_loopback(&lo_dev); /* SYN */
    pump_loopback(&lo_dev); /* SYN-ACK */
    pump_loopback(&lo_dev); /* ACK */

    TEST_ASSERT(server->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(client->state == TCP_STATE_ESTABLISHED);

    /* Register callback on server */
    g_callback_invoked = 0;
    tcp_socket_set_callback(server, test_stream_callback, NULL);

    /* Client sends message to server */
    const char* client_msg = "RFC_793_STREAM_PAYLOAD_TEST";
    size_t client_msg_len = strlen(client_msg);

    rc = tcp_socket_send(client, client_msg, client_msg_len);
    TEST_ASSERT(rc == EOK);

    /* Loopback delivers data segment from client to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(g_callback_invoked == 1);

    /* Loopback delivers server ACK back to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* Server reads received stream from buffer */
    uint8_t rx_buf[128];
    size_t bytes_read = 0;
    rc = tcp_socket_recv(server, rx_buf, sizeof(rx_buf), &bytes_read);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(bytes_read == client_msg_len);
    TEST_ASSERT(memcmp(rx_buf, client_msg, client_msg_len) == 0);

    /* Now server sends response back to client */
    const char* server_msg = "SERVER_OK_200";
    size_t server_msg_len = strlen(server_msg);

    rc = tcp_socket_send(server, server_msg, server_msg_len);
    TEST_ASSERT(rc == EOK);

    /* Loopback delivers data segment from server to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* Loopback delivers client ACK back to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* Client reads server message */
    memset(rx_buf, 0, sizeof(rx_buf));
    rc = tcp_socket_recv(client, rx_buf, sizeof(rx_buf), &bytes_read);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(bytes_read == server_msg_len);
    TEST_ASSERT(memcmp(rx_buf, server_msg, server_msg_len) == 0);

    printf("[PASS] test_tcp_data_exchange_and_stream_buffering\n");
}

static void expect_receive_ack(net_device_t* dev, uint32_t next, uint16_t window) {
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t length;
    const void* layer;
    eth_header_t eth;
    ipv4_header_t ip;
    tcp_header_t tcp;
    TEST_ASSERT(dev->net_ops->receive(dev, frame, sizeof(frame), &length) == EOK);
    TEST_ASSERT(eth_parse_header(frame, length, &eth, &layer, &length) == EOK);
    TEST_ASSERT(ipv4_parse_header(layer, length, &ip, &layer, &length) == EOK);
    TEST_ASSERT(tcp_parse_segment(layer, length, &tcp, NULL, &length) == EOK);
    TEST_ASSERT(length == 0 && tcp.flags == TCP_FLAG_ACK);
    TEST_ASSERT(tcp.ack_num == next && tcp.window_size == window);
}

typedef struct {
    char data[4];
    size_t length;
} delivered_stream_t;

static int collect_delivery(tcp_socket_t* sock, const void* data, size_t len, void* arg) {
    (void)sock;
    delivered_stream_t* stream = arg;
    TEST_ASSERT(len > 0 && len <= sizeof(stream->data) - stream->length);
    memcpy(stream->data + stream->length, data, len);
    stream->length += len;
    return EOK;
}

static void test_receive_window_and_retry(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());
    net_device_t lo;
    TEST_ASSERT(loopback_init(&lo) == EOK);
    ipv4_init();
    tcp_init();

    tcp_socket_t* receiver;
    TEST_ASSERT(tcp_socket_create(&receiver) == EOK);
    receiver->state = TCP_STATE_ESTABLISHED;
    receiver->local_ip = receiver->remote_ip = net_ipv4(127, 0, 0, 1);
    receiver->local_port = 8000;
    receiver->remote_port = 40000;
    receiver->rcv_nxt = UINT32_MAX - (TCP_RX_BUFFER_SIZE - 2);
    tcp_header_t segment = { .flags = TCP_FLAG_ACK, .src_port = receiver->remote_port };
    uint8_t data[1024];
    memset(data, 'x', sizeof(data));
    size_t remaining = TCP_RX_BUFFER_SIZE - 2;
    while (remaining) {
        size_t len = remaining < sizeof(data) ? remaining : sizeof(data);
        segment.seq_num = receiver->rcv_nxt;
        TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &segment, data, len) == EOK);
        remaining -= len;
        expect_receive_ack(&lo, segment.seq_num + (uint32_t)len, (uint16_t)(remaining + 2));
    }

    delivered_stream_t stream = {0};
    TEST_ASSERT(tcp_socket_set_callback(receiver, collect_delivery, &stream) == EOK);
    segment.seq_num = UINT32_MAX;
    segment.flags |= TCP_FLAG_FIN;
    TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &segment, "abcd", 4) == EOK);
    expect_receive_ack(&lo, 1, 0);
    TEST_ASSERT(receiver->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &segment, "abcd", 4) == EOK);
    expect_receive_ack(&lo, 1, 0);

    uint8_t drained[TCP_RX_BUFFER_SIZE];
    size_t n;
    TEST_ASSERT(tcp_socket_recv(receiver, drained, sizeof(drained), &n) == EOK && n == sizeof(drained));
    for (size_t i = 0; i < n - 2; i++) TEST_ASSERT(drained[i] == 'x');
    TEST_ASSERT(memcmp(drained + n - 2, "ab", 2) == 0);
    expect_receive_ack(&lo, 1, TCP_RX_BUFFER_SIZE);

    tcp_header_t future = segment;
    future.seq_num = 3;
    TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &future, NULL, 0) == EOK);
    expect_receive_ack(&lo, 1, TCP_RX_BUFFER_SIZE);
    TEST_ASSERT(receiver->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &segment, "abcd", 4) == EOK);
    expect_receive_ack(&lo, 4, TCP_RX_BUFFER_SIZE - 2);
    TEST_ASSERT(receiver->state == TCP_STATE_CLOSE_WAIT);
    TEST_ASSERT(tcp_process_segment(receiver, receiver->remote_ip, &segment, "abcd", 4) == EOK);
    expect_receive_ack(&lo, 4, TCP_RX_BUFFER_SIZE - 2);
    TEST_ASSERT(receiver->rx_bytes == TCP_RX_BUFFER_SIZE + 2);
    TEST_ASSERT(stream.length == 4 && memcmp(stream.data, "abcd", 4) == 0);
    TEST_ASSERT(tcp_socket_recv(receiver, drained, sizeof(drained), &n) == EOK && n == 2);
    TEST_ASSERT(memcmp(drained, "cd", 2) == 0);
    TEST_ASSERT(tcp_socket_recv(receiver, drained, sizeof(drained), &n) == EOK && n == 0);
}

/* 7. Connection Teardown (FIN/ACK Handshake) */
static void test_tcp_connection_teardown(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    tcp_init();

    tcp_socket_t* server = NULL;
    tcp_socket_t* client = NULL;
    tcp_socket_create(&server);
    tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 9000);
    tcp_socket_listen(server);

    tcp_socket_create(&client);
    tcp_socket_bind(client, net_ipv4(127, 0, 0, 1), 55555);
    tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 9000);

    /* Complete 3-way handshake */
    pump_loopback(&lo_dev); /* SYN */
    pump_loopback(&lo_dev); /* SYN-ACK */
    pump_loopback(&lo_dev); /* ACK */

    TEST_ASSERT(client->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(server->state == TCP_STATE_ESTABLISHED);

    /* Client initiates active close */
    rc = tcp_socket_close(client);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client->state == TCP_STATE_FIN_WAIT_1);

    /* 1. Loopback delivers client FIN to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server->state == TCP_STATE_CLOSE_WAIT);

    /* 2. Loopback delivers server ACK of FIN to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client->state == TCP_STATE_FIN_WAIT_2);

    /* 3. Server closes passive connection (sends FIN) */
    rc = tcp_socket_close(server);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server->state == TCP_STATE_LAST_ACK);

    /* 4. Loopback delivers server FIN to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client->state == TCP_STATE_TIME_WAIT);

    /* 5. Loopback delivers client final ACK to server */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(server->state == TCP_STATE_CLOSED);

    tcp_stats_t stats;
    tcp_get_stats(&stats);
    TEST_ASSERT(stats.conn_closed >= 1);

    printf("[PASS] test_tcp_connection_teardown\n");
}

/* 8. Reset (RST) Generation for Non-Existent Ports */
static void test_tcp_reset_generation_and_processing(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    /* Send SYN to unassigned port 9999 */
    tcp_socket_t* client = NULL;
    tcp_socket_create(&client);
    tcp_socket_bind(client, net_ipv4(127, 0, 0, 1), 44444);
    tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 9999);
    TEST_ASSERT(client->state == TCP_STATE_SYN_SENT);

    /* Loopback delivers SYN to port 9999 (should trigger autonomous RST) */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    tcp_stats_t stats;
    tcp_get_stats(&stats);
    TEST_ASSERT(stats.rst_sent >= 1);

    /* Loopback delivers RST back to client */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(client->state == TCP_STATE_CLOSED);

    tcp_get_stats(&stats);
    TEST_ASSERT(stats.conn_aborted >= 1);

    printf("[PASS] test_tcp_reset_generation_and_processing\n");
}

/* 9. Bad Checksum and Malformed Segment Drops */
static void test_tcp_bad_checksum_and_malformed_drops(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    /* Create listener */
    tcp_socket_t* server = NULL;
    tcp_socket_create(&server);
    tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 12345);
    tcp_socket_listen(server);

    /* Build segment with corrupt checksum manually */
    net_pkt_t pkt;
    uint32_t src_ip = net_ipv4(127, 0, 0, 1);
    uint32_t dest_ip = net_ipv4(127, 0, 0, 1);
    tcp_build_segment(&pkt, src_ip, dest_ip, 50000, 12345, 100, 0, TCP_FLAG_SYN, 4096, NULL, 0);

    /* Corrupt checksum in header */
    tcp_header_t* hdr = (tcp_header_t*)pkt.data;
    hdr->checksum = net_htons(0xBEEF);

    /* Send through IPv4 layer directly */
    ipv4_header_t ip_hdr;
    ip_hdr.src_ip = src_ip;
    ip_hdr.dest_ip = dest_ip;
    ip_hdr.protocol = IP_PROTO_TCP;

    rc = tcp_rx_handler(&lo_dev, &ip_hdr, pkt.data, pkt.length);
    TEST_ASSERT(rc == -EINVAL);

    tcp_stats_t stats;
    tcp_get_stats(&stats);
    TEST_ASSERT(stats.bad_checksum == 1);
    TEST_ASSERT(server->state == TCP_STATE_LISTEN); /* Unaffected */

    printf("[PASS] test_tcp_bad_checksum_and_malformed_drops\n");
}

/* 11. Segment Builder Bounds and Null-Payload Rejection (NT02) */
static void test_tcp_builder_bounds_and_null_payload_rejection(void) {
    net_pkt_t pkt;
    memset(&pkt, 0x5A, sizeof(pkt));

    uint32_t src_ip = net_ipv4(10, 0, 0, 1);
    uint32_t dst_ip = net_ipv4(10, 0, 0, 2);

    /* Empty payload with NULL pointer is valid */
    int rc = tcp_build_segment(&pkt, src_ip, dst_ip, 1234, 80, 100, 0, TCP_FLAG_SYN, 4096, NULL, 0);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == TCP_HEADER_MIN_LEN);

    /* Nonzero payload length with NULL pointer must fail without mutating pkt */
    memset(&pkt, 0x5A, sizeof(pkt));
    pkt.length = 654U;
    rc = tcp_build_segment(&pkt, src_ip, dst_ip, 1234, 80, 100, 0, TCP_FLAG_ACK, 4096, NULL, 8);
    TEST_ASSERT(rc == -EINVAL);
    TEST_ASSERT(pkt.length == 654U);
    TEST_ASSERT(pkt.data[0] == 0x5A);

    /* Exact maximum payload fits; +1 and SIZE_MAX must reject without overflow */
    size_t max_payload = NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN;
    uint8_t max_buf[NET_PKT_BUFFER_SIZE];
    memset(max_buf, 0x7E, sizeof(max_buf));
    rc = tcp_build_segment(&pkt, src_ip, dst_ip, 1234, 80, 100, 1, TCP_FLAG_ACK, 4096, max_buf, max_payload);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(pkt.length == NET_PKT_BUFFER_SIZE);

    memset(&pkt, 0x5A, sizeof(pkt));
    pkt.length = 765U;
    rc = tcp_build_segment(&pkt, src_ip, dst_ip, 1234, 80, 100, 1, TCP_FLAG_ACK, 4096, max_buf, max_payload + 1U);
    TEST_ASSERT(rc == -EMSGSIZE);
    TEST_ASSERT(pkt.length == 765U);
    TEST_ASSERT(pkt.data[0] == 0x5A);

    rc = tcp_build_segment(&pkt, src_ip, dst_ip, 1234, 80, 100, 1, TCP_FLAG_ACK, 4096, max_buf, SIZE_MAX);
    TEST_ASSERT(rc == -EMSGSIZE);
    TEST_ASSERT(pkt.length == 765U);

    printf("[PASS] test_tcp_builder_bounds_and_null_payload_rejection\n");
}

static int g_reject_tx_err = 0;

static int reject_tx_if_configured(net_device_t* dev, const void* frame, size_t len) {
    if (g_reject_tx_err != 0) {
        return g_reject_tx_err;
    }
    return loopback_get_ops()->transmit(dev, frame, len);
}

static void drain_loopback_queue(net_device_t* dev) {
    uint8_t frame[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;
    while (dev->net_ops->receive(dev, frame, sizeof(frame), &frame_len) == EOK) {
    }
}

/* 12. Keyed 4-Tuple ISN Generation and Re-init Separation (NT01) */
static void test_tcp_isn_generation_and_4tuple_separation(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    tcp_init();

    tcp_socket_t* s1 = NULL;
    tcp_socket_t* s2 = NULL;
    TEST_ASSERT(tcp_socket_create(&s1) == EOK);
    TEST_ASSERT(tcp_socket_create(&s2) == EOK);
    TEST_ASSERT(tcp_socket_bind(s1, net_ipv4(127, 0, 0, 1), 50001) == EOK);
    TEST_ASSERT(tcp_socket_bind(s2, net_ipv4(127, 0, 0, 1), 50002) == EOK);

    TEST_ASSERT(tcp_socket_connect(s1, net_ipv4(127, 0, 0, 1), 8080) == EOK);
    TEST_ASSERT(tcp_socket_connect(s2, net_ipv4(127, 0, 0, 1), 8081) == EOK);

    uint32_t iss1 = s1->iss;
    uint32_t iss2 = s2->iss;
    TEST_ASSERT(iss1 != 0U && iss1 != 0x12345679U);
    TEST_ASSERT(iss2 != 0U && iss2 != iss1 && iss2 != iss1 + 1U);

    /* Duplicate connect while SYN_SENT must be rejected */
    TEST_ASSERT(tcp_socket_connect(s1, net_ipv4(127, 0, 0, 1), 8080) == -EALREADY);

    /* Re-initializing TCP must reseed secret/clock so same 4-tuple gets a new ISN */
    tcp_init();
    drain_loopback_queue(&lo_dev);

    tcp_socket_t* s3 = NULL;
    TEST_ASSERT(tcp_socket_create(&s3) == EOK);
    TEST_ASSERT(tcp_socket_bind(s3, net_ipv4(127, 0, 0, 1), 50001) == EOK);
    TEST_ASSERT(tcp_socket_connect(s3, net_ipv4(127, 0, 0, 1), 8080) == EOK);
    TEST_ASSERT(s3->iss != iss1);

    TEST_ASSERT(tcp_socket_close(s3) == EOK);
    drain_loopback_queue(&lo_dev);
    printf("[PASS] test_tcp_isn_generation_and_4tuple_separation\n");
}

/* 13. Handshake Failure Rollback, Duplicate Recovery, and Half-Open Expiry (NT01) */
static void test_tcp_handshake_failure_rollback_and_recovery(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);

    net_device_ops_t mock_ops = *loopback_get_ops();
    mock_ops.transmit = reject_tx_if_configured;
    lo_dev.net_ops = &mock_ops;

    ipv4_init();
    icmp_init();
    tcp_init();

    tcp_socket_t* server = NULL;
    tcp_socket_t* client = NULL;
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8100) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);

    TEST_ASSERT(tcp_socket_create(&client) == EOK);
    TEST_ASSERT(tcp_socket_bind(client, 0, 51001) == EOK);

    /* A. Connect failure rolls back SYN_SENT so caller can retry cleanly */
    g_reject_tx_err = -ENETDOWN;
    TEST_ASSERT(tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 8100) == -ENETDOWN);
    TEST_ASSERT(client->state == TCP_STATE_CLOSED);
    TEST_ASSERT(client->remote_ip == 0U && client->remote_port == 0U);
    TEST_ASSERT(client->iss == 0U && client->snd_nxt == 0U);
    TEST_ASSERT(client->local_ip == 0U);

    g_reject_tx_err = 0;
    TEST_ASSERT(tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 8100) == EOK);
    TEST_ASSERT(client->state == TCP_STATE_SYN_SENT);

    /* B. Blind RST without ACK in SYN_SENT must be ignored */
    net_pkt_t blind_rst;
    TEST_ASSERT(tcp_build_segment(&blind_rst, net_ipv4(127, 0, 0, 1), client->local_ip,
                                  8100, client->local_port, 100, 0, TCP_FLAG_RST, 0, NULL, 0) == EOK);
    ipv4_header_t fake_ip = { .src_ip = net_ipv4(127, 0, 0, 1), .dest_ip = client->local_ip, .protocol = IP_PROTO_TCP };
    TEST_ASSERT(tcp_rx_handler(&lo_dev, &fake_ip, blind_rst.data, blind_rst.length) == EOK);
    TEST_ASSERT(client->state == TCP_STATE_SYN_SENT);

    /* C. Single-socket LISTEN rolls back to LISTEN if SYN-ACK send fails */
    g_reject_tx_err = -ENOBUFS;
    TEST_ASSERT(pump_loopback(&lo_dev) == -ENOBUFS);
    TEST_ASSERT(server->state == TCP_STATE_LISTEN);
    TEST_ASSERT(server->remote_ip == 0U && server->remote_port == 0U);

    /* D. Retry SYN from client, drop SYN-ACK, resend via duplicate SYN, drop ACK, recover via duplicate SYN-ACK */
    g_reject_tx_err = 0;
    TEST_ASSERT(tcp_socket_retry_handshake(client) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* SYN -> server (SYN_RECEIVED) */
    TEST_ASSERT(server->state == TCP_STATE_SYN_RECEIVED);
    drain_loopback_queue(&lo_dev); /* Drop server's first SYN-ACK */

    TEST_ASSERT(tcp_socket_retry_handshake(client) == EOK); /* Duplicate SYN */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* server resends SYN-ACK */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* client -> ESTABLISHED, emits ACK */
    TEST_ASSERT(client->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 8100) == -EISCONN);
    drain_loopback_queue(&lo_dev); /* Drop client's first ACK */

    TEST_ASSERT(tcp_socket_retry_handshake(server) == EOK); /* Server resends SYN-ACK */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Established client re-ACKs duplicate SYN-ACK */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Server receives ACK -> ESTABLISHED */
    TEST_ASSERT(server->state == TCP_STATE_ESTABLISHED);

    TEST_ASSERT(tcp_socket_close(client) == EOK);
    TEST_ASSERT(tcp_socket_close(server) == EOK);
    drain_loopback_queue(&lo_dev);

    /* E. Half-open backlog slot and SYN_SENT exhaustion via tcp_handshake_tick */
    tcp_init();
    lo_dev.net_ops = loopback_get_ops();
    tcp_socket_t* listener = NULL;
    tcp_socket_t* c1 = NULL;
    tcp_socket_t* c2 = NULL;
    TEST_ASSERT(tcp_socket_create(&listener) == EOK);
    TEST_ASSERT(tcp_socket_bind(listener, net_ipv4(127, 0, 0, 1), 8200) == EOK);
    TEST_ASSERT(tcp_socket_listen_backlog(listener, 1) == EOK);

    TEST_ASSERT(tcp_socket_create(&c1) == EOK);
    TEST_ASSERT(tcp_socket_connect(c1, net_ipv4(127, 0, 0, 1), 8200) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Child enters SYN_RECEIVED, fills backlog=1 */
    TEST_ASSERT(listener->pending_count == 1U);
    drain_loopback_queue(&lo_dev);

    for (uint8_t round = 0; round <= TCP_HANDSHAKE_MAX_RETRIES; round++) {
        TEST_ASSERT(tcp_handshake_tick() >= 1);
        drain_loopback_queue(&lo_dev);
    }
    TEST_ASSERT(c1->state == TCP_STATE_CLOSED);
    TEST_ASSERT(listener->pending_count == 0U);

    /* Freed backlog slot accepts a fresh connection */
    TEST_ASSERT(tcp_socket_create(&c2) == EOK);
    TEST_ASSERT(tcp_socket_connect(c2, net_ipv4(127, 0, 0, 1), 8200) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(c2->state == TCP_STATE_ESTABLISHED);
    tcp_socket_t* child = NULL;
    TEST_ASSERT(tcp_socket_accept(listener, &child) == EOK && child != NULL);
    TEST_ASSERT(tcp_socket_close(c2) == EOK);
    TEST_ASSERT(tcp_socket_close(child) == EOK);
    TEST_ASSERT(tcp_socket_close(listener) == EOK);

    printf("[PASS] test_tcp_handshake_failure_rollback_and_recovery\n");
}

/* 14. Unacknowledged Data/FIN Retransmission and Exhaustion (NT01) */
static void test_tcp_data_and_fin_retransmission(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    TEST_ASSERT(loopback_init(&lo_dev) == EOK);
    ipv4_init();
    icmp_init();
    tcp_init();
    tcp_reset_stats();

    tcp_socket_t* server = NULL;
    tcp_socket_t* client = NULL;
    TEST_ASSERT(tcp_socket_create(&server) == EOK);
    TEST_ASSERT(tcp_socket_bind(server, net_ipv4(127, 0, 0, 1), 8300) == EOK);
    TEST_ASSERT(tcp_socket_listen(server) == EOK);

    TEST_ASSERT(tcp_socket_create(&client) == EOK);
    TEST_ASSERT(tcp_socket_connect(client, net_ipv4(127, 0, 0, 1), 8300) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(client->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(server->state == TCP_STATE_ESTABLISHED);

    /* A. Drop two data segments, retransmit coalesced unacked data, and verify ACK clears tx_buf */
    uint32_t seq0 = client->snd_nxt;
    TEST_ASSERT(tcp_socket_send(client, "PART1-", 6) == EOK);
    drain_loopback_queue(&lo_dev);
    TEST_ASSERT(tcp_socket_send(client, "PART2", 5) == EOK);
    drain_loopback_queue(&lo_dev);
    TEST_ASSERT(client->tx_count == 11U);
    TEST_ASSERT(client->snd_una == seq0);
    TEST_ASSERT(client->snd_nxt == seq0 + 11U);

    tcp_stats_t before;
    tcp_get_stats(&before);
    TEST_ASSERT(tcp_retransmit_tick() == 1);
    tcp_stats_t after;
    tcp_get_stats(&after);
    TEST_ASSERT(after.retransmitted_segments == before.retransmitted_segments + 1U);

    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Server receives retransmitted data */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Client receives ACK */
    TEST_ASSERT(client->tx_count == 0U);
    TEST_ASSERT(client->snd_una == client->snd_nxt);
    TEST_ASSERT(client->tx_retries == 0U);

    uint8_t rx_buf[64];
    size_t rx_len = 0;
    TEST_ASSERT(tcp_socket_recv(server, rx_buf, sizeof(rx_buf), &rx_len) == EOK);
    TEST_ASSERT(rx_len == 11U && memcmp(rx_buf, "PART1-PART2", 11) == 0);

    /* B. Partial ACK + 32-bit wraparound retransmission of remaining unacked suffix */
    client->snd_una = client->snd_nxt = UINT32_MAX - 2U;
    server->rcv_nxt = client->snd_nxt;
    TEST_ASSERT(tcp_socket_send(client, "ABCD", 4) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Deliver ABCD */
    TEST_ASSERT(tcp_socket_send(client, "EFGH", 4) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Deliver server ACK for ABCD */
    drain_loopback_queue(&lo_dev); /* Drop EFGH */

    TEST_ASSERT(client->snd_una == (uint32_t)(UINT32_MAX - 2U + 4U));
    TEST_ASSERT(client->tx_count == 4U);
    TEST_ASSERT(client->tx_retries == 0U);
    TEST_ASSERT(tcp_socket_retransmit(client) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Server receives retransmitted EFGH */
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Client receives cumulative ACK */
    TEST_ASSERT(client->tx_count == 0U);
    TEST_ASSERT(client->snd_una == client->snd_nxt);

    TEST_ASSERT(tcp_socket_recv(server, rx_buf, sizeof(rx_buf), &rx_len) == EOK);
    TEST_ASSERT(rx_len == 8U && memcmp(rx_buf, "ABCDEFGH", 8) == 0);

    /* C. Lost FIN retransmission advances FIN_WAIT_1 -> FIN_WAIT_2 */
    TEST_ASSERT(tcp_socket_close(client) == EOK);
    TEST_ASSERT(client->state == TCP_STATE_FIN_WAIT_1 && client->tx_fin_pending);
    drain_loopback_queue(&lo_dev); /* Drop FIN */

    TEST_ASSERT(tcp_retransmit_tick() == 1);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Server receives retransmitted FIN -> CLOSE_WAIT */
    TEST_ASSERT(server->state == TCP_STATE_CLOSE_WAIT);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK); /* Client receives ACK -> FIN_WAIT_2 */
    TEST_ASSERT(client->state == TCP_STATE_FIN_WAIT_2 && !client->tx_fin_pending);

    TEST_ASSERT(tcp_socket_close(server) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);

    /* D. Exhausting TCP_DATA_MAX_RETRIES aborts with -ETIMEDOUT */
    tcp_init();
    tcp_socket_t* srv2 = NULL;
    tcp_socket_t* cli2 = NULL;
    TEST_ASSERT(tcp_socket_create(&srv2) == EOK);
    TEST_ASSERT(tcp_socket_bind(srv2, net_ipv4(127, 0, 0, 1), 8301) == EOK);
    TEST_ASSERT(tcp_socket_listen(srv2) == EOK);
    TEST_ASSERT(tcp_socket_create(&cli2) == EOK);
    TEST_ASSERT(tcp_socket_connect(cli2, net_ipv4(127, 0, 0, 1), 8301) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);

    TEST_ASSERT(tcp_socket_send(cli2, "DROP", 4) == EOK);
    drain_loopback_queue(&lo_dev);
    for (uint8_t r = 0; r < TCP_DATA_MAX_RETRIES; r++) {
        TEST_ASSERT(tcp_socket_retransmit(cli2) == EOK);
        drain_loopback_queue(&lo_dev);
    }
    TEST_ASSERT(tcp_socket_retransmit(cli2) == -ETIMEDOUT);
    TEST_ASSERT(cli2->state == TCP_STATE_CLOSED && cli2->tx_count == 0U);
    TEST_ASSERT(tcp_socket_close(cli2) == EOK);
    TEST_ASSERT(tcp_socket_close(srv2) == EOK);

    printf("[PASS] test_tcp_data_and_fin_retransmission\n");
}

int main(void) {
    printf("=== Zefite OS Phase N08: TCP Protocol Engine Unit Tests ===\n");

    test_tcp_wire_header_and_sequence_macros();
    test_tcp_checksum_calculation_and_validation();
    test_tcp_serialization_and_parsing();
    test_tcp_socket_lifecycle_and_binding();
    test_tcp_three_way_handshake();
    test_tcp_data_exchange_and_stream_buffering();
    test_receive_window_and_retry();
    test_tcp_connection_teardown();
    test_tcp_reset_generation_and_processing();
    test_tcp_bad_checksum_and_malformed_drops();
    test_tcp_builder_bounds_and_null_payload_rejection();
    test_tcp_isn_generation_and_4tuple_separation();
    test_tcp_handshake_failure_rollback_and_recovery();
    test_tcp_data_and_fin_retransmission();

    printf("All Phase N08 TCP Protocol Engine tests passed successfully.\n");
    return 0;
}
