#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/socket.h"
#include "zefite/net/net.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/drivers/loopback.h"
#include "zefite/device.h"
#include "zefite/fs/vfs.h"
#include "zefite/capability.h"
#include "zefite/process.h"
#include "zefite/syscall.h"
#include "zefite/uaccess.h"

/* Host Test Stubs */
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

/* Assertion Helper */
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

/* 1. Socket Creation, Type Validation, and Invalid Argument Checks */
static void test_socket_creation_and_type_validation(void) {
    vfs_init();
    socket_subsystem_init();

    zefite_socket_t* s_stream = NULL;
    int rc = socket_create(AF_INET, SOCK_STREAM, 0, &s_stream);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_stream != NULL);
    TEST_ASSERT(s_stream->domain == AF_INET);
    TEST_ASSERT(s_stream->type == SOCK_STREAM);
    TEST_ASSERT(s_stream->active == true);
    TEST_ASSERT(s_stream->proto.tcp != NULL);
    TEST_ASSERT(s_stream->vnode != NULL);
    TEST_ASSERT(s_stream->vfile != NULL);
    TEST_ASSERT(s_stream->vnode->type == VFS_NODE_SOCKET);

    zefite_socket_t* s_dgram = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s_dgram);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_dgram != NULL);
    TEST_ASSERT(s_dgram->type == SOCK_DGRAM);
    TEST_ASSERT(s_dgram->proto.udp != NULL);

    zefite_socket_t* s_raw = NULL;
    rc = socket_create(AF_INET, SOCK_RAW, IPPROTO_ICMP, &s_raw);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_raw != NULL);
    TEST_ASSERT(s_raw->type == SOCK_RAW);
    TEST_ASSERT(s_raw->proto.raw.protocol == IPPROTO_ICMP);

    /* Test Non-blocking flag */
    zefite_socket_t* s_nb = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0, &s_nb);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_nb != NULL);
    TEST_ASSERT(s_nb->nonblocking == true);
    TEST_ASSERT(s_nb->type == SOCK_DGRAM);

    /* Invalid domain / type checks */
    zefite_socket_t* s_bad = NULL;
    rc = socket_create(AF_UNIX, SOCK_STREAM, 0, &s_bad);
    TEST_ASSERT(rc == -EAFNOSUPPORT);

    rc = socket_create(AF_INET, 999, 0, &s_bad);
    TEST_ASSERT(rc == -EPROTONOSUPPORT);

    rc = socket_create(AF_INET, SOCK_STREAM, IPPROTO_UDP, &s_bad);
    TEST_ASSERT(rc == -EPROTONOSUPPORT);

    rc = socket_create(AF_INET, SOCK_DGRAM, IPPROTO_TCP, &s_bad);
    TEST_ASSERT(rc == -EPROTONOSUPPORT);

    /* Clean up */
    rc = socket_close(s_stream);
    TEST_ASSERT(rc == EOK);
    rc = socket_close(s_dgram);
    TEST_ASSERT(rc == EOK);
    rc = socket_close(s_raw);
    TEST_ASSERT(rc == EOK);
    rc = socket_close(s_nb);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_socket_creation_and_type_validation\n");
}

/* 2. Socket Options Get and Set */
static void test_socket_options(void) {
    vfs_init();
    socket_subsystem_init();

    zefite_socket_t* sock = NULL;
    int rc = socket_create(AF_INET, SOCK_DGRAM, 0, &sock);
    TEST_ASSERT(rc == EOK);

    /* SO_TYPE query */
    int type_val = 0;
    socklen_t optlen = sizeof(type_val);
    rc = socket_getsockopt(sock, SOL_SOCKET, SO_TYPE, &type_val, &optlen);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(type_val == SOCK_DGRAM);
    TEST_ASSERT(optlen == sizeof(int));

    /* SO_REUSEADDR set and get */
    int reuse = 1;
    rc = socket_setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    TEST_ASSERT(rc == EOK);
    reuse = 0;
    rc = socket_getsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, &optlen);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(reuse == 1);

    /* SO_ERROR inspect and clear */
    sock->error = -ECONNRESET;
    int err_val = 0;
    rc = socket_getsockopt(sock, SOL_SOCKET, SO_ERROR, &err_val, &optlen);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(err_val == -ECONNRESET);
    TEST_ASSERT(sock->error == 0); /* Auto-cleared by SO_ERROR query */

    /* SO_RCVTIMEO / SO_SNDTIMEO */
    struct timeval tv = { .tv_sec = 2, .tv_usec = 500000 };
    rc = socket_setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sock->rcvtimeo_ms == 2500);

    struct timeval tv_out;
    optlen = sizeof(tv_out);
    rc = socket_getsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv_out, &optlen);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(tv_out.tv_sec == 2);
    TEST_ASSERT(tv_out.tv_usec == 500000);

    /* Invalid level */
    rc = socket_setsockopt(sock, 99, SO_REUSEADDR, &reuse, sizeof(reuse));
    TEST_ASSERT(rc == -ENOPROTOOPT);

    rc = socket_close(sock);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_socket_options\n");
}

/* 3. UDP Socket Communication over Loopback */
static void test_udp_socket_communication_loopback(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    udp_init();
    vfs_init();
    socket_subsystem_init();

    /* Server socket on 127.0.0.1:9000 */
    zefite_socket_t* s_srv = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s_srv);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in srv_addr;
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET;
    srv_addr.sin_port = net_htons(9000);
    srv_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    rc = socket_bind(s_srv, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);

    /* Client socket on 127.0.0.1:9001 */
    zefite_socket_t* s_cli = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s_cli);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in cli_addr;
    memset(&cli_addr, 0, sizeof(cli_addr));
    cli_addr.sin_family = AF_INET;
    cli_addr.sin_port = net_htons(9001);
    cli_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    rc = socket_bind(s_cli, (struct sockaddr*)&cli_addr, sizeof(cli_addr));
    TEST_ASSERT(rc == EOK);

    /* Send datagram from client to server */
    const char* msg1 = "PING_UDP_SOCKET";
    size_t sent_bytes = 0;
    rc = socket_sendto(s_cli, msg1, strlen(msg1), 0, (struct sockaddr*)&srv_addr, sizeof(srv_addr), &sent_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent_bytes == strlen(msg1));

    /* Pump loopback device */
    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* Receive datagram on server */
    char rx_buf[64];
    memset(rx_buf, 0, sizeof(rx_buf));
    size_t recvd_bytes = 0;
    struct sockaddr_in from_addr;
    socklen_t from_len = sizeof(from_addr);

    rc = socket_recvfrom(s_srv, rx_buf, sizeof(rx_buf) - 1, 0, (struct sockaddr*)&from_addr, &from_len, &recvd_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd_bytes == strlen(msg1));
    TEST_ASSERT(strcmp(rx_buf, msg1) == 0);
    TEST_ASSERT(net_ntohs(from_addr.sin_port) == 9001);
    TEST_ASSERT(from_addr.sin_addr.s_addr == net_ipv4(127, 0, 0, 1));

    /* Reply back from server to client */
    const char* msg2 = "PONG_UDP_SOCKET";
    rc = socket_sendto(s_srv, msg2, strlen(msg2), 0, (struct sockaddr*)&from_addr, sizeof(from_addr), &sent_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent_bytes == strlen(msg2));

    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    memset(rx_buf, 0, sizeof(rx_buf));
    rc = socket_recvfrom(s_cli, rx_buf, sizeof(rx_buf) - 1, 0, NULL, NULL, &recvd_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd_bytes == strlen(msg2));
    TEST_ASSERT(strcmp(rx_buf, msg2) == 0);

    /* Connected UDP send/recv */
    rc = socket_connect(s_cli, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);

    rc = socket_send(s_cli, "CONNECTED_UDP", 13, 0, &sent_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent_bytes == 13);

    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    memset(rx_buf, 0, sizeof(rx_buf));
    rc = socket_recv(s_srv, rx_buf, sizeof(rx_buf) - 1, 0, &recvd_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd_bytes == 13);
    TEST_ASSERT(strcmp(rx_buf, "CONNECTED_UDP") == 0);

    /* Close sockets */
    rc = socket_close(s_srv);
    TEST_ASSERT(rc == EOK);
    rc = socket_close(s_cli);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_udp_socket_communication_loopback\n");
}

/* 4. TCP Stream Handshake, Accept, Data Exchange, and Teardown */
static int deliver_before_send_returns(net_device_t* dev, const void* frame, size_t len) {
    zefite_socket_t* sender = dev->base.driver_data;
    size_t sent = 1;
    TEST_ASSERT(socket_send(sender, "b", 1, 0, &sent) == -EAGAIN && sent == 0);
    TEST_ASSERT(tcp_socket_send(sender->proto.tcp, "b", 1) == -EAGAIN);
    dev->net_ops = loopback_get_ops();
    TEST_ASSERT(loopback_transmit(dev, frame, len) == EOK);
    TEST_ASSERT(pump_loopback(dev) == EOK);
    TEST_ASSERT(pump_loopback(dev) == EOK);
    return EOK;
}

static void check_stream_send_retry(net_device_t* lo, zefite_socket_t* sender,
                                    zefite_socket_t* receiver) {
    const char payload[] = "retry";
    const size_t len = sizeof(payload) - 1;
    tcp_socket_t* tcp = sender->proto.tcp;
    /* The idle loopback pair has no outstanding data. Exercise a retry across sequence wrap. */
    tcp->snd_una = tcp->snd_nxt = UINT32_MAX - 2;
    receiver->proto.tcp->rcv_nxt = tcp->snd_nxt;
    uint32_t seq = tcp->snd_nxt;
    size_t sent = len;
    tcp_stats_t before, after;
    tcp_get_stats(&before);
    uint8_t oversized[NET_PKT_BUFFER_SIZE] = {0};
    TEST_ASSERT(socket_send(sender, oversized, sizeof(oversized), 0, &sent) == -EMSGSIZE && sent == 0);
    TEST_ASSERT(loopback_set_link_state(lo, false) == EOK);
    TEST_ASSERT(socket_send(sender, payload, len, 0, &sent) == -ENETDOWN && sent == 0);
    TEST_ASSERT(loopback_set_link_state(lo, true) == EOK);
    for (size_t i = 0; i < NET_MAX_QUEUE_DEPTH; i++)
        TEST_ASSERT(net_queue_push(&lo->rx_queue, "q", 1, 0) == EOK);
    sent = len;
    TEST_ASSERT(socket_send(sender, payload, len, 0, &sent) == -ENOBUFS && sent == 0);
    TEST_ASSERT(tcp->snd_nxt == seq && tcp->snd_una == seq);
    TEST_ASSERT(tcp->tx_bytes == 0 && tcp->tx_segments == 0);
    TEST_ASSERT(sender->tx_bytes == 0 && sender->tx_packets == 0);
    tcp_get_stats(&after);
    TEST_ASSERT(after.tx_bytes == before.tx_bytes && after.tx_segments == before.tx_segments);
    for (size_t i = 0; i < NET_MAX_QUEUE_DEPTH; i++) {
        char queued;
        size_t n;
        TEST_ASSERT(loopback_receive(lo, &queued, 1, &n) == EOK && n == 1 && queued == 'q');
    }

    net_device_ops_t ops = *loopback_get_ops();
    ops.transmit = deliver_before_send_returns;
    lo->base.driver_data = sender;
    lo->net_ops = &ops;
    TEST_ASSERT(socket_send(sender, payload, len, 0, &sent) == EOK && sent == len);
    TEST_ASSERT(tcp->snd_nxt == seq + (uint32_t)len && tcp->snd_una == tcp->snd_nxt);
    TEST_ASSERT(tcp->tx_bytes == len && tcp->tx_segments == 1);
    TEST_ASSERT(sender->tx_bytes == len && sender->tx_packets == 1);
    tcp_get_stats(&after);
    TEST_ASSERT(after.tx_bytes == before.tx_bytes + len && after.tx_segments == before.tx_segments + 2);
    char received[sizeof(payload)];
    size_t n;
    TEST_ASSERT(socket_recv(receiver, received, sizeof(received), 0, &n) == EOK);
    TEST_ASSERT(n == len && memcmp(received, payload, len) == 0);
    lo->base.driver_data = NULL;
}

static int close_during_rejected_send(net_device_t* dev, const void* frame, size_t len) {
    (void)frame;
    (void)len;
    zefite_socket_t* sender = dev->base.driver_data;
    dev->net_ops = loopback_get_ops();
    TEST_ASSERT(socket_shutdown(sender, SHUT_WR) == EOK);
    TEST_ASSERT(sender->proto.tcp->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(socket_close(sender) == EOK);
    zefite_socket_t* other;
    TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &other) == EOK && other != sender);
    TEST_ASSERT(socket_close(other) == EOK);
    return -ENOBUFS;
}

static void test_tcp_socket_handshake_and_stream_transfer(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    tcp_init();
    vfs_init();
    socket_subsystem_init();

    /* Server stream socket listening on 127.0.0.1:8080 */
    zefite_socket_t* s_listen = NULL;
    rc = socket_create(AF_INET, SOCK_STREAM, 0, &s_listen);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in srv_addr;
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET;
    srv_addr.sin_port = net_htons(8080);
    srv_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    rc = socket_bind(s_listen, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);

    rc = socket_listen(s_listen, 5);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_listen->proto.tcp->state == TCP_STATE_LISTEN);

    /* Client stream socket connecting from 127.0.0.1:54321 */
    zefite_socket_t* s_cli = NULL;
    rc = socket_create(AF_INET, SOCK_STREAM, 0, &s_cli);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in cli_addr;
    memset(&cli_addr, 0, sizeof(cli_addr));
    cli_addr.sin_family = AF_INET;
    cli_addr.sin_port = net_htons(54321);
    cli_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    rc = socket_bind(s_cli, (struct sockaddr*)&cli_addr, sizeof(cli_addr));
    TEST_ASSERT(rc == EOK);

    /* Client initiates connection (sends SYN) */
    rc = socket_connect(s_cli, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_cli->proto.tcp->state == TCP_STATE_SYN_SENT);

    /* Pump 3 packets for 3-way handshake */
    rc = pump_loopback(&lo_dev); /* SYN: cli -> srv */
    TEST_ASSERT(rc == EOK);
    rc = pump_loopback(&lo_dev); /* SYN-ACK: srv -> cli */
    TEST_ASSERT(rc == EOK);
    rc = pump_loopback(&lo_dev); /* ACK: cli -> srv */
    TEST_ASSERT(rc == EOK);

    TEST_ASSERT(s_cli->proto.tcp->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(s_listen->proto.tcp->state == TCP_STATE_LISTEN);
    int16_t events;
    TEST_ASSERT(socket_poll(s_listen, POLLIN | POLLOUT, &events) == EOK && events == POLLIN);

    /* Server accepts connection */
    struct sockaddr_in peer_addr;
    socklen_t peer_len = sizeof(peer_addr);
    zefite_socket_t* s_accepted = NULL;

    rc = socket_accept(s_listen, (struct sockaddr*)&peer_addr, &peer_len, &s_accepted);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_accepted != NULL);
    TEST_ASSERT(s_accepted->proto.tcp->state == TCP_STATE_ESTABLISHED);
    TEST_ASSERT(net_ntohs(peer_addr.sin_port) == 54321);
    TEST_ASSERT(peer_addr.sin_addr.s_addr == net_ipv4(127, 0, 0, 1));

    /* Accept leaves the listening endpoint on its original port. */
    TEST_ASSERT(s_listen->proto.tcp != NULL);
    TEST_ASSERT(s_listen->proto.tcp->state == TCP_STATE_LISTEN);
    TEST_ASSERT(s_listen->proto.tcp->local_port == 8080);
    check_stream_send_retry(&lo_dev, s_cli, s_accepted);

    /* Send stream data from client to accepted server socket */
    const char* http_req = "GET /index.html HTTP/1.1\r\n\r\n";
    size_t sent_bytes = 0;
    rc = socket_send(s_cli, http_req, strlen(http_req), 0, &sent_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent_bytes == strlen(http_req));

    rc = pump_loopback(&lo_dev); /* Data: cli -> accepted */
    TEST_ASSERT(rc == EOK);
    rc = pump_loopback(&lo_dev); /* ACK: accepted -> cli */
    TEST_ASSERT(rc == EOK);

    char rx_buf[128];
    memset(rx_buf, 0, sizeof(rx_buf));
    size_t recvd_bytes = 0;
    rc = socket_recv(s_accepted, rx_buf, sizeof(rx_buf) - 1, 0, &recvd_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd_bytes == strlen(http_req));
    TEST_ASSERT(strcmp(rx_buf, http_req) == 0);

    /* Reply from accepted server socket to client */
    const char* http_resp = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK";
    rc = socket_send(s_accepted, http_resp, strlen(http_resp), 0, &sent_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent_bytes == strlen(http_resp));

    rc = pump_loopback(&lo_dev); /* Data: accepted -> cli */
    TEST_ASSERT(rc == EOK);
    rc = pump_loopback(&lo_dev); /* ACK: cli -> accepted */
    TEST_ASSERT(rc == EOK);

    memset(rx_buf, 0, sizeof(rx_buf));
    rc = socket_recv(s_cli, rx_buf, sizeof(rx_buf) - 1, 0, &recvd_bytes);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd_bytes == strlen(http_resp));
    TEST_ASSERT(strcmp(rx_buf, http_resp) == 0);

    /* A close during a rejected write must place FIN after the last accepted byte. */
    tcp_socket_t* closing = s_cli->proto.tcp;
    uint32_t fin_seq = closing->snd_nxt;
    net_device_ops_t ops = *loopback_get_ops();
    ops.transmit = close_during_rejected_send;
    lo_dev.base.driver_data = s_cli;
    lo_dev.net_ops = &ops;
    TEST_ASSERT(socket_send(s_cli, "x", 1, 0, &sent_bytes) == -ENOBUFS && sent_bytes == 0);
    TEST_ASSERT(closing->state == TCP_STATE_FIN_WAIT_1 && closing->snd_nxt == fin_seq + 1);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK);
    TEST_ASSERT(s_accepted->proto.tcp->state == TCP_STATE_CLOSE_WAIT);
    TEST_ASSERT(pump_loopback(&lo_dev) == EOK && closing->state == TCP_STATE_FIN_WAIT_2);

    /* Teardown */
    rc = socket_close(s_accepted);
    TEST_ASSERT(rc == EOK);
    rc = socket_close(s_listen);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_tcp_socket_handshake_and_stream_transfer\n");
}

static void pump_packets(net_device_t* dev, size_t count) {
    for (size_t i = 0; i < count; i++) TEST_ASSERT(pump_loopback(dev) == EOK);
}

static int reject_syn_ack(net_device_t* dev, const void* frame, size_t len) {
    (void)frame;
    (void)len;
    dev->net_ops = loopback_get_ops();
    return -ENOBUFS;
}

static void test_tcp_listener_backlog(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());
    net_device_t lo;
    TEST_ASSERT(loopback_init(&lo) == EOK);
    ipv4_init();
    tcp_init();
    vfs_init();
    socket_subsystem_init();

    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = net_htons(8081) };
    zefite_socket_t* listener;
    TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &listener) == EOK);
    TEST_ASSERT(socket_bind(listener, (struct sockaddr*)&address, sizeof(address)) == EOK);
    TEST_ASSERT(socket_listen(listener, 2) == EOK);
    address.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    zefite_socket_t* failed;
    TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &failed) == EOK);
    TEST_ASSERT(socket_connect(failed, (struct sockaddr*)&address, sizeof(address)) == EOK);
    net_device_ops_t ops = *loopback_get_ops();
    ops.transmit = reject_syn_ack;
    lo.net_ops = &ops;
    TEST_ASSERT(pump_loopback(&lo) == -ENOBUFS);
    TEST_ASSERT(socket_close(failed) == EOK);

    /* Reset before and after handshake completion must release the pending slot. */
    for (int complete = 0; complete <= 1; complete++) {
        TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &failed) == EOK);
        TEST_ASSERT(socket_connect(failed, (struct sockaddr*)&address, sizeof(address)) == EOK);
        pump_packets(&lo, complete ? 3 : 1);
        tcp_socket_t* peer = failed->proto.tcp;
        net_pkt_t reset;
        TEST_ASSERT(tcp_build_segment(&reset, peer->local_ip, peer->remote_ip, peer->local_port,
                                      peer->remote_port, peer->snd_nxt, 0, TCP_FLAG_RST,
                                      0, NULL, 0) == EOK);
        ipv4_header_t ip = { .src_ip = peer->local_ip, .dest_ip = peer->remote_ip };
        TEST_ASSERT(tcp_rx_handler(&lo, &ip, reset.data, reset.length) == EOK);
        TEST_ASSERT(!tcp_socket_accept_ready(listener->proto.tcp));
        if (!complete) pump_packets(&lo, 3);
        TEST_ASSERT(socket_close(failed) == EOK);
        if (complete) pump_packets(&lo, 2);
    }

    zefite_socket_t* clients[3];
    for (size_t i = 0; i < 3; i++) {
        TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &clients[i]) == EOK);
        TEST_ASSERT(socket_connect(clients[i], (struct sockaddr*)&address, sizeof(address)) == EOK);
    }
    pump_packets(&lo, 3);
    int16_t events;
    zefite_socket_t* child;
    TEST_ASSERT(socket_poll(listener, POLLIN | POLLOUT, &events) == EOK && events == 0);
    TEST_ASSERT(socket_accept(listener, NULL, NULL, &child) == -EAGAIN && child == NULL);
    pump_packets(&lo, 4);
    TEST_ASSERT(clients[2]->proto.tcp->state == TCP_STATE_SYN_SENT && lo.rx_queue.count == 0);
    TEST_ASSERT(socket_poll(listener, POLLIN | POLLOUT, &events) == EOK && events == POLLIN);

    size_t bytes;
    TEST_ASSERT(socket_send(clients[1], "B", 1, 0, &bytes) == EOK && bytes == 1);
    TEST_ASSERT(socket_send(clients[0], "A", 1, 0, &bytes) == EOK && bytes == 1);
    pump_packets(&lo, 4);
    TEST_ASSERT(socket_shutdown(clients[1], SHUT_WR) == EOK);
    pump_packets(&lo, 2);

    /* Descriptor pressure must leave both completed handshakes queued for retry. */
    zefite_socket_t* fillers[SOCKET_MAX_TABLE - 4];
    for (size_t i = 0; i < sizeof(fillers) / sizeof(*fillers); i++)
        TEST_ASSERT(socket_create(AF_INET, SOCK_RAW, IPPROTO_ICMP, &fillers[i]) == EOK);
    TEST_ASSERT(socket_accept(listener, NULL, NULL, &child) == -ENFILE && child == NULL);
    for (size_t i = 0; i < sizeof(fillers) / sizeof(*fillers); i++)
        TEST_ASSERT(vfs_close(fillers[i]->vfile) == EOK);

    /* Accept must succeed even when there is no free TCP control block. */
    tcp_socket_t* reserved[TCP_MAX_SOCKETS];
    size_t count = 0;
    tcp_socket_t* spare;
    while (tcp_socket_create(&spare) == EOK) reserved[count++] = spare;
    TEST_ASSERT(count == TCP_MAX_SOCKETS - 6);
    zefite_socket_t* accepted[2];
    for (size_t i = 0; i < 2; i++) {
        struct sockaddr_in peer;
        socklen_t length = sizeof(peer);
        TEST_ASSERT(socket_accept(listener, (struct sockaddr*)&peer, &length, &accepted[i]) == EOK);
        TEST_ASSERT(net_ntohs(peer.sin_port) == clients[i]->proto.tcp->local_port);
        TEST_ASSERT(accepted[i]->proto.tcp->local_ip == address.sin_addr.s_addr);
        char value;
        TEST_ASSERT(socket_recv(accepted[i], &value, 1, 0, &bytes) == EOK);
        TEST_ASSERT(bytes == 1 && value == "AB"[i]);
    }
    TEST_ASSERT(socket_poll(listener, POLLIN, &events) == EOK && events == 0);
    TEST_ASSERT(socket_accept(listener, NULL, NULL, &child) == -EAGAIN && child == NULL);
    for (size_t i = 0; i < count; i++) TEST_ASSERT(tcp_socket_close(reserved[i]) == EOK);

    /* A new completed handshake and a half-open both belong to the listener. */
    zefite_socket_t* later[2];
    for (size_t i = 0; i < 2; i++) {
        TEST_ASSERT(socket_create(AF_INET, SOCK_STREAM, 0, &later[i]) == EOK);
        TEST_ASSERT(socket_connect(later[i], (struct sockaddr*)&address, sizeof(address)) == EOK);
        pump_packets(&lo, i == 0 ? 3 : 1);
    }
    TEST_ASSERT(socket_poll(listener, POLLIN, &events) == EOK && events == POLLIN);
    TEST_ASSERT(socket_close(listener) == EOK);
    count = 0;
    while (tcp_socket_create(&spare) == EOK) reserved[count++] = spare;
    TEST_ASSERT(count == TCP_MAX_SOCKETS - 7);
    for (size_t i = 0; i < count; i++) TEST_ASSERT(tcp_socket_close(reserved[i]) == EOK);
    pump_packets(&lo, 3); /* Outstanding SYN-ACK, final ACK, then closed-port reset. */
    TEST_ASSERT(socket_send(clients[0], "C", 1, 0, &bytes) == EOK);
    pump_packets(&lo, 2);
    char value;
    TEST_ASSERT(socket_recv(accepted[0], &value, 1, 0, &bytes) == EOK && bytes == 1 && value == 'C');
    TEST_ASSERT(socket_recv(accepted[1], &value, 1, 0, &bytes) == EOK && bytes == 0);
    printf("[PASS] test_tcp_listener_backlog\n");
}

/* 5. Transparent Virtual Filesystem (VFS) Integration */
static void test_vfs_file_descriptor_integration(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    udp_init();
    vfs_init();
    socket_subsystem_init();

    /* Create UDP sockets */
    zefite_socket_t* s1 = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s1);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in srv_addr;
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET;
    srv_addr.sin_port = net_htons(7777);
    srv_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);
    rc = socket_bind(s1, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);

    zefite_socket_t* s2 = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s2);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in cli_addr;
    memset(&cli_addr, 0, sizeof(cli_addr));
    cli_addr.sin_family = AF_INET;
    cli_addr.sin_port = net_htons(8888);
    cli_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);
    rc = socket_bind(s2, (struct sockaddr*)&cli_addr, sizeof(cli_addr));
    TEST_ASSERT(rc == EOK);

    rc = socket_connect(s2, (struct sockaddr*)&srv_addr, sizeof(srv_addr));
    TEST_ASSERT(rc == EOK);

    /* Write via standard VFS API on open file session */
    const char* vfs_data = "VFS_TRANSPARENT_PAYLOAD";
    size_t bytes_written = 0;
    rc = vfs_write(s2->vfile, vfs_data, strlen(vfs_data), &bytes_written);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(bytes_written == strlen(vfs_data));

    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* Read via standard VFS API on receiving socket's open file session */
    char vfs_read_buf[64];
    memset(vfs_read_buf, 0, sizeof(vfs_read_buf));
    size_t bytes_read = 0;
    rc = vfs_read(s1->vfile, vfs_read_buf, sizeof(vfs_read_buf) - 1, &bytes_read);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(bytes_read == strlen(vfs_data));
    TEST_ASSERT(strcmp(vfs_read_buf, vfs_data) == 0);

    /* Close via VFS API */
    rc = vfs_close(s1->vfile);
    TEST_ASSERT(rc == EOK);
    rc = vfs_close(s2->vfile);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_vfs_file_descriptor_integration\n");
}

/* 6. Event Polling (POLLIN, POLLOUT, POLLHUP, POLLNVAL) */
static void test_socket_event_polling(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    udp_init();
    vfs_init();
    socket_subsystem_init();

    zefite_socket_t* s_rx = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s_rx);
    TEST_ASSERT(rc == EOK);

    struct sockaddr_in rx_addr;
    memset(&rx_addr, 0, sizeof(rx_addr));
    rx_addr.sin_family = AF_INET;
    rx_addr.sin_port = net_htons(4444);
    rx_addr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);
    rc = socket_bind(s_rx, (struct sockaddr*)&rx_addr, sizeof(rx_addr));
    TEST_ASSERT(rc == EOK);

    /* 1. Empty socket polling: writable (POLLOUT) but NOT readable (POLLIN) */
    int16_t revents = 0;
    rc = socket_poll(s_rx, POLLIN | POLLOUT, &revents);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT((revents & POLLOUT) != 0);
    TEST_ASSERT((revents & POLLIN) == 0);

    /* 2. Dispatch datagram to socket */
    zefite_socket_t* s_tx = NULL;
    rc = socket_create(AF_INET, SOCK_DGRAM, 0, &s_tx);
    TEST_ASSERT(rc == EOK);

    size_t sent = 0;
    rc = socket_sendto(s_tx, "POLLDATA", 8, 0, (struct sockaddr*)&rx_addr, sizeof(rx_addr), &sent);
    TEST_ASSERT(rc == EOK);

    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    /* 3. Socket has buffered datagram: both POLLIN and POLLOUT active */
    revents = 0;
    rc = socket_poll(s_rx, POLLIN | POLLOUT, &revents);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT((revents & POLLIN) != 0);
    TEST_ASSERT((revents & POLLOUT) != 0);

    /* 4. Multi-descriptor polling via socket_poll_fds */
    struct pollfd fds[2];
    fds[0].fd = s_rx->id;
    fds[0].events = POLLIN;
    fds[0].revents = 0;

    fds[1].fd = s_tx->id;
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    int ready = 0;
    rc = socket_poll_fds(fds, 2, 0, &ready);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(ready == 1);
    TEST_ASSERT(fds[0].revents == POLLIN);
    TEST_ASSERT(fds[1].revents == 0);

    /* Drain s_rx */
    char buf[16];
    size_t recvd = 0;
    rc = socket_recv(s_rx, buf, sizeof(buf), 0, &recvd);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(recvd == 8);

    /* After draining, s_rx has no POLLIN */
    rc = socket_poll(s_rx, POLLIN, &revents);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(revents == 0);

    /* Closed socket returns POLLNVAL */
    rc = socket_close(s_tx);
    TEST_ASSERT(rc == EOK);
    rc = socket_poll(s_tx, POLLIN | POLLOUT, &revents);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(revents == POLLNVAL);

    rc = socket_close(s_rx);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_socket_event_polling\n");
}

/* 7. Syscall ABI Dispatch and Capability Handle Binding */
static void test_syscall_abi_socket_dispatch(void) {
    vfs_init();
    socket_subsystem_init();

    process_t mock_proc;
    memset(&mock_proc, 0, sizeof(mock_proc));
    mock_proc.pid = 42;
    handle_table_init_standard(&mock_proc.handles);

    process_set_current(&mock_proc);

    /* 1. SYS_socket */
    int64_t sock_h = syscall_dispatch(SYS_socket, AF_INET, SOCK_DGRAM, 0, 0, 0, 0);
    TEST_ASSERT(sock_h >= 0);

    capability_t cap;
    int rc = handle_lookup(&mock_proc.handles, (handle_t)sock_h, CAP_RIGHT_NONE, &cap);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(cap.type == CAP_TYPE_SOCKET);
    TEST_ASSERT(cap.object != NULL);

    /* 2. SYS_bind */
    struct sockaddr_in saddr;
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_port = net_htons(5555);
    saddr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);

    int64_t bind_rc = syscall_dispatch(SYS_bind, (uint64_t)sock_h, (uint64_t)&saddr, sizeof(saddr), 0, 0, 0);
    TEST_ASSERT(bind_rc == 0);

    /* 3. SYS_setsockopt and SYS_getsockopt */
    int reuse_val = 1;
    int64_t sopt_rc = syscall_dispatch(SYS_setsockopt, (uint64_t)sock_h, SOL_SOCKET, SO_REUSEADDR, (uint64_t)&reuse_val, sizeof(reuse_val), 0);
    TEST_ASSERT(sopt_rc == 0);

    int get_reuse = 0;
    socklen_t get_len = sizeof(get_reuse);
    int64_t gopt_rc = syscall_dispatch(SYS_getsockopt, (uint64_t)sock_h, SOL_SOCKET, SO_REUSEADDR, (uint64_t)&get_reuse, (uint64_t)&get_len, 0);
    TEST_ASSERT(gopt_rc == 0);
    TEST_ASSERT(get_reuse == 1);

    /* 4. SYS_poll */
    struct pollfd pfd;
    pfd.fd = (int)sock_h;
    pfd.events = POLLOUT;
    pfd.revents = 0;

    int64_t poll_rc = syscall_dispatch(SYS_poll, (uint64_t)&pfd, 1, 0, 0, 0, 0);
    TEST_ASSERT(poll_rc == 1);
    TEST_ASSERT((pfd.revents & POLLOUT) != 0);

    /* 5. Rights attenuation check: strip CAP_RIGHT_WRITE and verify sendto fails */
    handle_revoke(&mock_proc.handles, (handle_t)sock_h, CAP_RIGHT_WRITE);
    const char* test_payload = "SHOULD_FAIL";
    int64_t send_rc = syscall_dispatch(SYS_sendto, (uint64_t)sock_h, (uint64_t)test_payload, 11, 0, (uint64_t)&saddr, sizeof(saddr));
    TEST_ASSERT(send_rc == -EPERM);

    /* 6. SYS_close */
    int64_t close_rc = syscall_dispatch(SYS_close, (uint64_t)sock_h, 0, 0, 0, 0, 0);
    TEST_ASSERT(close_rc == 0);

    /* Post-close lookup must return -EBADF */
    rc = handle_lookup(&mock_proc.handles, (handle_t)sock_h, CAP_RIGHT_NONE, &cap);
    TEST_ASSERT(rc == -EBADF);

    handle_table_destroy(&mock_proc.handles);
    process_set_current(NULL);

    printf("[PASS] test_syscall_abi_socket_dispatch\n");
}

/* 8. Raw Socket Dispatch and Diagnostics */
static void test_raw_socket_layer(void) {
    device_subsystem_init();
    eth_registry_init(eth_get_default_registry());

    net_device_t lo_dev;
    int rc = loopback_init(&lo_dev);
    TEST_ASSERT(rc == EOK);

    ipv4_init();
    icmp_init();
    vfs_init();
    socket_subsystem_init();

    zefite_socket_t* s_raw = NULL;
    rc = socket_create(AF_INET, SOCK_RAW, IPPROTO_ICMP, &s_raw);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s_raw != NULL);
    TEST_ASSERT(s_raw->type == SOCK_RAW);

    struct sockaddr_in saddr;
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = net_ipv4(127, 0, 0, 1);
    rc = socket_bind(s_raw, (struct sockaddr*)&saddr, sizeof(saddr));
    TEST_ASSERT(rc == EOK);

    /* Send ICMP echo-like payload via SOCK_RAW */
    uint8_t icmp_raw_payload[8] = { 8, 0, 0, 0, 1, 2, 3, 4 };
    uint16_t csum = net_checksum(icmp_raw_payload, sizeof(icmp_raw_payload));
    icmp_raw_payload[2] = (uint8_t)(csum >> 8);
    icmp_raw_payload[3] = (uint8_t)(csum & 0xFF);

    size_t sent = 0;
    rc = socket_sendto(s_raw, icmp_raw_payload, sizeof(icmp_raw_payload), 0,
                       (struct sockaddr*)&saddr, sizeof(saddr), &sent);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(sent == sizeof(icmp_raw_payload));

    rc = pump_loopback(&lo_dev);
    TEST_ASSERT(rc == EOK);

    rc = socket_close(s_raw);
    TEST_ASSERT(rc == EOK);

    printf("[PASS] test_raw_socket_layer\n");
}

int main(void) {
    printf("==============================================================================\n");
    printf("Zefite OS - Automated Host Unit Tests (Phase N09: Sockets & VFS Integration)\n");
    printf("==============================================================================\n");

    test_socket_creation_and_type_validation();
    test_socket_options();
    test_udp_socket_communication_loopback();
    test_tcp_socket_handshake_and_stream_transfer();
    test_tcp_listener_backlog();
    test_vfs_file_descriptor_integration();
    test_socket_event_polling();
    test_syscall_abi_socket_dispatch();
    test_raw_socket_layer();

    printf("==============================================================================\n");
    printf("ALL 9 SOCKET UNIT TEST SUITES PASSED (100%% Success Rate)\n");
    printf("==============================================================================\n");
    return 0;
}
