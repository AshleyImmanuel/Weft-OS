#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/timer.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/udp.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dhcp_auto.h"
#include "zefite/net/dns.h"

void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static const uint8_t CLIENT_MAC[6]   = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static const uint8_t SERVER_MAC[6]   = { 0x52, 0x54, 0x00, 0x12, 0x35, 0x02 };
static const uint8_t OFFERED_IP[4]   = { 10, 0, 2, 15 };
static const uint8_t SERVER_IP[4]    = { 10, 0, 2, 2 };
static const uint8_t RESOLVER_IP[4]  = { 10, 0, 2, 3 };
static const uint8_t NETMASK_IP[4]   = { 255, 255, 255, 0 };
static const uint8_t BROADCAST_IP[4] = { 255, 255, 255, 255 };

static struct {
    size_t   discovers;
    size_t   requests;
    size_t   tx_total;
    bool     respond_offer;
    bool     respond_ack;
    bool     send_nak_once;
    uint32_t lease_secs;
} g_mock;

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

static size_t build_dhcp_reply(uint8_t *frame, size_t cap,
                               uint8_t msg_type, const uint8_t xid[4],
                               uint32_t lease_secs) {
    enum { ETH_H = 14, IP_H = 20, UDP_H = 8, DHCP_BASE = 240, DHCP_MIN = 300 };
    const size_t opt_start = ETH_H + IP_H + UDP_H + DHCP_BASE;
    size_t opt_idx = 0;
    uint8_t msg_opt[1] = { msg_type };
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_MESSAGE_TYPE, msg_opt, 1);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_SUBNET_MASK, NETMASK_IP, 4);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_ROUTER, SERVER_IP, 4);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_DNS_SERVERS, RESOLVER_IP, 4);
    uint8_t lease_be[4] = {
        (uint8_t)((lease_secs >> 24) & 0xFFU),
        (uint8_t)((lease_secs >> 16) & 0xFFU),
        (uint8_t)((lease_secs >> 8) & 0xFFU),
        (uint8_t)(lease_secs & 0xFFU)
    };
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_LEASE_TIME, lease_be, 4);
    put_opt(&frame[opt_start], &opt_idx, DHCP_OPT_SERVER_ID, SERVER_IP, 4);
    frame[opt_start + opt_idx++] = DHCP_OPT_END;
    while (opt_idx < (DHCP_MIN - DHCP_BASE)) {
        frame[opt_start + opt_idx++] = DHCP_OPT_PAD;
    }
    const size_t dhcp_len = DHCP_BASE + opt_idx;

    uint8_t *dhcp = &frame[ETH_H + IP_H + UDP_H];
    memset(dhcp, 0, DHCP_BASE);
    dhcp[0] = DHCP_OP_BOOTREPLY;
    dhcp[1] = DHCP_HTYPE_ETHERNET;
    dhcp[2] = DHCP_HLEN_ETHERNET;
    memcpy(&dhcp[4], xid, 4);
    dhcp[10] = 0x80;
    dhcp[11] = 0x00;
    memcpy(&dhcp[16], OFFERED_IP, 4);
    memcpy(&dhcp[28], CLIENT_MAC, 6);
    dhcp[236] = 0x63;
    dhcp[237] = 0x82;
    dhcp[238] = 0x53;
    dhcp[239] = 0x63;

    uint8_t *udp = &frame[ETH_H + IP_H];
    const uint16_t udp_len = (uint16_t)(UDP_H + dhcp_len);
    udp[0] = 0x00; udp[1] = 67;
    udp[2] = 0x00; udp[3] = 68;
    udp[4] = (uint8_t)(udp_len >> 8);
    udp[5] = (uint8_t)(udp_len & 0xFF);
    udp[6] = 0; udp[7] = 0;

    uint8_t *ip = &frame[ETH_H];
    const uint16_t ip_total = (uint16_t)(IP_H + udp_len);
    ip[0] = 0x45; ip[1] = 0x00;
    ip[2] = (uint8_t)(ip_total >> 8);
    ip[3] = (uint8_t)(ip_total & 0xFF);
    ip[4] = 0; ip[5] = 0; ip[6] = 0; ip[7] = 0;
    ip[8] = 64; ip[9] = 17;
    ip[10] = 0; ip[11] = 0;
    memcpy(&ip[12], SERVER_IP, 4);
    memcpy(&ip[16], BROADCAST_IP, 4);
    uint16_t csum = wire_checksum(ip, IP_H);
    ip[10] = (uint8_t)(csum >> 8);
    ip[11] = (uint8_t)(csum & 0xFF);

    memset(&frame[0], 0xFF, 6);
    memcpy(&frame[6], SERVER_MAC, 6);
    frame[12] = 0x08; frame[13] = 0x00;

    TEST_ASSERT((size_t)(ETH_H + ip_total) <= cap);
    return (size_t)ETH_H + ip_total;
}

static uint8_t extract_dhcp_msg_type(const uint8_t *frame, size_t len) {
    enum { OPT_OFF = 14 + 20 + 8 + 240 };
    for (size_t i = OPT_OFF; i < len;) {
        uint8_t opt = frame[i++];
        if (opt == DHCP_OPT_PAD) continue;
        if (opt == DHCP_OPT_END) break;
        if (i >= len) break;
        uint8_t olen = frame[i++];
        if (i + olen > len) break;
        if (opt == DHCP_OPT_MESSAGE_TYPE && olen >= 1) {
            return frame[i];
        }
        i += olen;
    }
    return 0;
}

static int mock_tx(net_device_t *dev, const void *frame, size_t len) {
    const uint8_t *bytes = (const uint8_t *)frame;
    g_mock.tx_total++;

    uint8_t msg_type = extract_dhcp_msg_type(bytes, len);
    uint8_t xid[4];
    memcpy(xid, &bytes[14 + 20 + 8 + 4], 4);

    uint8_t reply[NET_PKT_BUFFER_SIZE];
    if (msg_type == DHCP_MSG_DISCOVER) {
        g_mock.discovers++;
        if (g_mock.respond_offer) {
            size_t rlen = build_dhcp_reply(reply, sizeof(reply), DHCP_MSG_OFFER,
                                           xid, g_mock.lease_secs);
            TEST_ASSERT(net_queue_push(&dev->rx_queue, reply, rlen, NET_PKT_F_NONE) == EOK);
        }
    } else if (msg_type == DHCP_MSG_REQUEST) {
        g_mock.requests++;
        if (g_mock.send_nak_once) {
            g_mock.send_nak_once = false;
            size_t rlen = build_dhcp_reply(reply, sizeof(reply), DHCP_MSG_NAK,
                                           xid, g_mock.lease_secs);
            TEST_ASSERT(net_queue_push(&dev->rx_queue, reply, rlen, NET_PKT_F_NONE) == EOK);
        } else if (g_mock.respond_ack) {
            size_t rlen = build_dhcp_reply(reply, sizeof(reply), DHCP_MSG_ACK,
                                           xid, g_mock.lease_secs);
            TEST_ASSERT(net_queue_push(&dev->rx_queue, reply, rlen, NET_PKT_F_NONE) == EOK);
        }
    }
    return EOK;
}

static int mock_rx(net_device_t *dev, void *buf, size_t max_len, size_t *actual_len) {
    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

static int mock_set_link(net_device_t *dev, bool up) {
    if (up) dev->net_flags |= NET_FLAG_UP;
    else dev->net_flags &= ~NET_FLAG_UP;
    return EOK;
}

static int mock_get_stats(net_device_t *dev, net_stats_t *out) {
    *out = dev->stats;
    return EOK;
}

static const net_device_ops_t g_mock_ops = {
    .transmit       = mock_tx,
    .receive        = mock_rx,
    .set_link_state = mock_set_link,
    .get_stats      = mock_get_stats
};

static void reset_stack(net_device_t *dev, uint32_t flags, uint32_t lease_secs) {
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.respond_offer = true;
    g_mock.respond_ack = true;
    g_mock.lease_secs = lease_secs;

    timer_init(100);
    eth_registry_init(eth_get_default_registry());
    arp_init();
    ipv4_init();
    icmp_init();
    udp_init();
    dns_resolver_init(dns_get_default_resolver());
    dhcp_auto_stop();

    net_mac_addr_t mac;
    memcpy(mac.addr, CLIENT_MAC, 6);
    TEST_ASSERT(net_device_init(dev, "net0", &mac, NET_DEFAULT_MTU, 1000U,
                                flags, &g_mock_ops) == EOK);
}

static void assert_port68_free(void) {
    udp_socket_t *probe = NULL;
    TEST_ASSERT(udp_socket_create(&probe) == EOK);
    TEST_ASSERT(udp_socket_bind(probe, 0, DHCP_CLIENT_PORT) == EOK);
    udp_socket_close(probe);
}

static void test_reject_invalid_devices(void) {
    net_device_t dev;
    reset_stack(&dev, NET_FLAG_UP | NET_FLAG_LOOPBACK, 3600U);
    TEST_ASSERT(dhcp_auto_start(NULL) == -EINVAL);
    TEST_ASSERT(dhcp_auto_start(&dev) == -EINVAL);

    reset_stack(&dev, NET_FLAG_NONE, 3600U);
    TEST_ASSERT(dhcp_auto_start(&dev) == -ENETDOWN);
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_IDLE);
}

static void test_happy_path_and_port_release(void) {
    net_device_t dev;
    reset_stack(&dev, NET_FLAG_UP, 3600U);

    TEST_ASSERT(dhcp_auto_start(&dev) == EOK);
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_DISCOVERING);
    TEST_ASSERT(g_mock.discovers == 1U);

    /* Tick 1 consumes OFFER and emits REQUEST. */
    dhcp_auto_tick(timer_get_uptime_ms());
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_REQUESTING);
    TEST_ASSERT(g_mock.requests == 1U);

    /* Tick 2 consumes ACK, marks BOUND, configures device/DNS, closes UDP 68. */
    dhcp_auto_tick(timer_get_uptime_ms());
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_BOUND);
    TEST_ASSERT(dev.ipv4_addr == net_ipv4(10, 0, 2, 15));
    TEST_ASSERT(dev.ipv4_subnet == net_ipv4(255, 255, 255, 0));
    TEST_ASSERT(dev.ipv4_gateway == net_ipv4(10, 0, 2, 2));
    TEST_ASSERT(dns_get_default_resolver()->primary_server == net_ipv4(10, 0, 2, 3));
    assert_port68_free();
}

static void test_retry_backoff_and_exhaustion(void) {
    net_device_t dev;
    reset_stack(&dev, NET_FLAG_UP, 3600U);
    g_mock.respond_offer = false;

    TEST_ASSERT(dhcp_auto_start(&dev) == EOK);
    TEST_ASSERT(g_mock.discovers == 1U);

    /* Too early: no retry before 1000 ms. */
    dhcp_auto_tick(500ULL);
    TEST_ASSERT(g_mock.discovers == 1U);

    /* Retry 1 at 1000 ms (next interval becomes 2000 ms). */
    dhcp_auto_tick(1000ULL);
    TEST_ASSERT(g_mock.discovers == 2U);
    dhcp_auto_tick(2500ULL);
    TEST_ASSERT(g_mock.discovers == 2U);

    /* Retry 2 at 3000 ms (next interval becomes 4000 ms). */
    dhcp_auto_tick(3000ULL);
    TEST_ASSERT(g_mock.discovers == 3U);

    /* Retry 3 at 7000 ms (next interval becomes 8000 ms). */
    dhcp_auto_tick(7000ULL);
    TEST_ASSERT(g_mock.discovers == 4U);

    /* After retry budget is spent, enter FAILED and release UDP 68. */
    dhcp_auto_tick(15000ULL);
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_FAILED);
    TEST_ASSERT(g_mock.discovers == 4U);
    dhcp_auto_tick(60000ULL);
    TEST_ASSERT(g_mock.discovers == 4U);
    assert_port68_free();
}

static void test_nak_retry_and_lease_expiry_reacquire(void) {
    net_device_t dev;
    reset_stack(&dev, NET_FLAG_UP, 2U);
    g_mock.send_nak_once = true;

    TEST_ASSERT(dhcp_auto_start(&dev) == EOK);
    dhcp_auto_tick(timer_get_uptime_ms()); /* OFFER -> REQUEST -> NAK queued */
    dhcp_auto_tick(timer_get_uptime_ms()); /* NAK -> INIT -> retry DISCOVER */
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_DISCOVERING);
    TEST_ASSERT(g_mock.discovers == 2U);

    dhcp_auto_tick(timer_get_uptime_ms()); /* OFFER -> REQUEST -> ACK queued */
    dhcp_auto_tick(timer_get_uptime_ms()); /* ACK -> BOUND */
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_BOUND);

    /* Advance PIT clock past the 2-second lease (100 Hz -> 200 ticks). */
    for (int i = 0; i < 200; i++) {
        timer_on_tick();
    }
    dhcp_auto_tick(timer_get_uptime_ms());
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_DISCOVERING);
    TEST_ASSERT(g_mock.discovers == 3U);

    dhcp_auto_tick(timer_get_uptime_ms());
    dhcp_auto_tick(timer_get_uptime_ms());
    TEST_ASSERT(dhcp_auto_get_state() == DHCP_AUTO_BOUND);
    assert_port68_free();
}

static void test_rx_pump_batch_cap(void) {
    net_device_t dev;
    reset_stack(&dev, NET_FLAG_UP, 3600U);
    g_mock.respond_offer = false;

    TEST_ASSERT(dhcp_auto_start(&dev) == EOK);
    uint8_t dummy[60];
    memset(dummy, 0, sizeof(dummy));
    /* Queue more frames than one tick allows. */
    for (uint32_t i = 0; i < DHCP_AUTO_MAX_FRAMES_PER_TICK + 4U; i++) {
        TEST_ASSERT(net_queue_push(&dev.rx_queue, dummy, sizeof(dummy), NET_PKT_F_NONE) == EOK);
    }
    dhcp_auto_tick(0ULL);
    TEST_ASSERT(dev.rx_queue.count == 4U);
    dhcp_auto_tick(0ULL);
    TEST_ASSERT(dev.rx_queue.count == 0U);
}

int main(void) {
    test_reject_invalid_devices();
    test_happy_path_and_port_release();
    test_retry_backoff_and_exhaustion();
    test_nak_retry_and_lease_expiry_reacquire();
    test_rx_pump_batch_cap();
    printf("unit_tests_dhcp_auto: all tests passed\n");
    return 0;
}
