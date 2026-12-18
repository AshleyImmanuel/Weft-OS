/* Host unit test for the AR04 DHCP wire self-test glue (AR04): drives
 * net_wire_selftest_execute() against a mock NIC whose transmit output is
 * captured and answered with synthesized DHCPOFFER/DHCPACK frames, proving
 * the DISCOVER->OFFER->REQUEST->ACK->BOUND wire path end to end. */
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
#include "zefite/net/udp.h"
#include "zefite/net/dhcp.h"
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

#define MOCK_TX_CAPACITY 8

static uint8_t  g_tx_frames[MOCK_TX_CAPACITY][NET_PKT_BUFFER_SIZE];
static size_t   g_tx_len[MOCK_TX_CAPACITY];
static size_t   g_tx_count;

static const uint8_t CLIENT_MAC[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static const uint8_t SERVER_MAC[6] = { 0x52, 0x54, 0x00, 0x12, 0x35, 0x03 };
/* Offered lease 10.0.2.15, server/router 10.0.2.2, mask 255.255.255.0 */
static const uint8_t OFFERED_IP[4]   = { 10, 0, 2, 15 };
static const uint8_t SERVER_IP[4]    = { 10, 0, 2, 2 };
static const uint8_t NETMASK_IP[4]   = { 255, 255, 255, 0 };
static const uint8_t BROADCAST_IP[4] = { 255, 255, 255, 255 };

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

    TEST_ASSERT(ETH_H + ip_total <= frame_cap);
    return (size_t)ETH_H + ip_total;
}

static void inject_rx(net_device_t *dev, const uint8_t *frame, size_t len) {
    TEST_ASSERT(net_queue_push(&dev->rx_queue, frame, len, NET_PKT_F_NONE) == EOK);
}

static int mock_transmit(net_device_t *dev, const void *frame, size_t length) {
    TEST_ASSERT(g_tx_count < MOCK_TX_CAPACITY);
    TEST_ASSERT(length <= NET_PKT_BUFFER_SIZE && length >= 42);
    memcpy(g_tx_frames[g_tx_count], frame, length);
    g_tx_len[g_tx_count] = length;
    g_tx_count++;

    /* Echo the captured xid; DISCOVER is answered with an OFFER, the
     * REQUEST with an ACK, mirroring the QEMU slirp server. */
    const uint8_t *xid = &g_tx_frames[g_tx_count - 1][42 + 4];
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
}

static void test_wire_exchange_reaches_bound(void) {
    reset_mock();

    /* The execute path dispatches through the live eth/IPv4/UDP registries. */
    eth_registry_init(eth_get_default_registry());
    arp_init();
    ipv4_init();
    udp_init();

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

    TEST_ASSERT(g_tx_count == 2);
    TEST_ASSERT(dhcp_msg_type(g_tx_frames[0], g_tx_len[0]) == DHCP_MSG_DISCOVER);
    TEST_ASSERT(dhcp_msg_type(g_tx_frames[1], g_tx_len[1]) == DHCP_MSG_REQUEST);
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
