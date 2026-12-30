#include "zefite/net/net_wire_selftest.h"

#include "zefite/drivers/e1000_pci.h"
#include "zefite/drivers/virtio_net_pci.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/net/arp.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/http_client.h"
#include "zefite/net/icmp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/tcp.h"
#include "zefite/net/udp.h"
#include "zefite/serial.h"
#include "zefite/timer.h"

#ifdef ZEFITE_NET_SELFTEST

/* DHCP must work before any route exists, so requests leave as link-scope
 * broadcasts built directly over the device (IPv4 src 0.0.0.0, UDP 68->67,
 * Ethernet ff:ff:ff:ff:ff:ff) instead of going through the routing table. */
#define NET_SELFTEST_TIMEOUT_MS 10000ULL

/* The poll loops run under two termination bounds: a wall-clock deadline for
 * the live kernel and an iteration cap for environments whose monotonic clock
 * does not advance (host unit tests with a stubbed PIT). Retries likewise
 * fire on either elapsed time or exhausted pump iterations. */
#define NET_SELFTEST_MAX_ITERATIONS 10000000ULL
#define NET_SELFTEST_RETRY_ITERATIONS 2000ULL

/* QEMU user-mode networking (slirp) fixture constants: the virtual gateway
 * 10.0.2.2 answers ICMP echo and ARP, the virtual resolver 10.0.2.3 answers
 * DNS A queries, and the guest always leases 10.0.2.15. */
#define NET_SELFTEST_GATEWAY_IP net_ipv4(10, 0, 2, 2)
#define NET_SELFTEST_RESOLVER_IP net_ipv4(10, 0, 2, 3)
#define NET_SELFTEST_TCP_IP net_ipv4(10, 0, 2, 100)
#define NET_SELFTEST_LOOPBACK_IP net_ipv4(127, 0, 0, 1)
#define NET_SELFTEST_PING_ID 0x5A17U
#define NET_SELFTEST_PING_SEQ 1U
#define NET_SELFTEST_DNS_XID 0x2E4DU
#define NET_SELFTEST_DNS_PORT 40000U
#define NET_SELFTEST_TCP_PORT 7777U
#define NET_SELFTEST_TCP_LOCAL_PORT 49200U
#define NET_SELFTEST_HTTP_PORT 8080U
#define NET_SELFTEST_HTTP_URL "http://10.0.2.100:8080/health"

static udp_socket_t *g_listener;
static net_device_t *g_self_dev;
static uint8_t g_http_raw[512];
static uint8_t g_http_body[64];

static int dhcp_rx_callback(udp_socket_t *sock, uint32_t src_ip, uint16_t src_port,
                            const void *payload, size_t len, void *arg) {
    (void)sock;
    (void)src_ip;
    (void)src_port;
    (void)arg;
    return dhcp_client_process_packet(dhcp_get_default_client(), payload, len);
}

static int dhcp_send_broadcast(const dhcp_packet_t *pkt, size_t len) {
    net_device_t *dev = g_self_dev;
    if (!dev || !dev->net_ops || !dev->net_ops->transmit) {
        return -ENODEV;
    }

    net_pkt_t udp_pkt;
    int rc = udp_build_packet(&udp_pkt, 0, IPV4_ADDR_BROADCAST,
                              DHCP_CLIENT_PORT, DHCP_SERVER_PORT, pkt, len);
    if (rc != EOK) {
        return rc;
    }

    net_pkt_t ip_pkt;
    rc = ipv4_build_packet(&ip_pkt, 0, IPV4_ADDR_BROADCAST, IP_PROTO_UDP,
                           IPV4_DEFAULT_TTL, udp_pkt.data, udp_pkt.length);
    if (rc != EOK) {
        return rc;
    }

    uint8_t bcast_mac[ETH_ALEN];
    kmemset(bcast_mac, 0xFF, sizeof(bcast_mac));

    net_pkt_t frame;
    rc = eth_encapsulate(&frame, bcast_mac, dev->mac.addr, ETHERTYPE_IPV4,
                         ip_pkt.data, ip_pkt.length);
    if (rc != EOK) {
        return rc;
    }

    return dev->net_ops->transmit(dev, frame.data, frame.length);
}

static void poll_hardware_nics(void) {
    virtio_net_pci_poll_all();
    e1000_pci_poll_all();
}

static void pump_device_frames(net_device_t *dev) {
    uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
    size_t frame_len = 0;

    if (!dev->net_ops || !dev->net_ops->receive) {
        return;
    }
    while (dev->net_ops->receive(dev, frame_buf, sizeof(frame_buf), &frame_len) == EOK &&
           frame_len > 0) {
        (void)eth_dispatch_frame(eth_get_default_registry(), dev, frame_buf, frame_len);
        frame_len = 0;
    }
}

static void net_selftest_fail(const char *step) {
    serial_puts("[NET_SELFTEST_FAIL] ");
    serial_puts(step);
    serial_puts("\n");
}

/* Exercises the configured unicast path end to end: ipv4_send_packet misses
 * the ARP cache on the first attempt (the request goes out, -EHOSTUNREACH is
 * expected), the reply fills the cache, and the retried echo is answered. */
static int icmp_wire_check(net_device_t *dev) {
    static const char ping_payload[8] = "zefite1";
    uint64_t last_send_ms = 0;
    uint64_t iters_since_send = 0;
    bool sent_once = false;
    uint64_t deadline = timer_get_uptime_ms() + NET_SELFTEST_TIMEOUT_MS;

    for (uint64_t iteration = 0; iteration < NET_SELFTEST_MAX_ITERATIONS; iteration++) {
        uint64_t now = timer_get_uptime_ms();
        if (now >= deadline) {
            break;
        }
        poll_hardware_nics();
        pump_device_frames(dev);
        iters_since_send++;

        bool received = false;
        uint64_t rtt_us = 0;
        if (icmp_check_ping_reply(NET_SELFTEST_PING_ID, NET_SELFTEST_PING_SEQ,
                                  &received, &rtt_us) == EOK &&
            received) {
            /* The echo reply proves the ARP exchange filled the cache. */
            uint8_t resolved_mac[ETH_ALEN];
            if (arp_table_lookup(arp_get_default_table(), NET_SELFTEST_GATEWAY_IP,
                                 resolved_mac) != EOK) {
                return -EADDRNOTAVAIL;
            }
            return EOK;
        }

        if (!sent_once || now - last_send_ms >= 1000ULL ||
            iters_since_send >= NET_SELFTEST_RETRY_ITERATIONS) {
            (void)icmp_send_echo(NET_SELFTEST_GATEWAY_IP, NET_SELFTEST_PING_ID,
                                 NET_SELFTEST_PING_SEQ, ping_payload,
                                 sizeof(ping_payload));
            last_send_ms = now;
            iters_since_send = 0;
            sent_once = true;
        }
    }
    return -ETIMEDOUT;
}

static struct {
    bool     seen;
    int      rc;
    uint32_t ip;
} g_dns_result;

static int dns_rx_callback(udp_socket_t *sock, uint32_t src_ip, uint16_t src_port,
                           const void *payload, size_t len, void *arg) {
    (void)sock;
    (void)src_ip;
    (void)src_port;
    (void)arg;
    g_dns_result.seen = true;
    g_dns_result.rc = dns_parse_response(payload, len, NET_SELFTEST_DNS_XID,
                                         &g_dns_result.ip, NULL);
    return g_dns_result.rc;
}

static int dns_wire_check(net_device_t *dev) {
    udp_socket_t *sock = NULL;
    int rc = udp_socket_create(&sock);
    if (rc != EOK || !sock) {
        return rc != EOK ? rc : -EIO;
    }
    rc = udp_socket_bind(sock, 0, NET_SELFTEST_DNS_PORT);
    if (rc != EOK) {
        udp_socket_close(sock);
        return rc;
    }
    rc = udp_socket_set_callback(sock, dns_rx_callback, NULL);
    if (rc != EOK) {
        udp_socket_close(sock);
        return rc;
    }

    uint8_t query[128];
    size_t query_len = 0;
    rc = dns_build_query(NET_SELFTEST_DNS_XID, "localhost", DNS_TYPE_A,
                         query, sizeof(query), &query_len);
    if (rc != EOK) {
        udp_socket_close(sock);
        return rc;
    }

    kmemset(&g_dns_result, 0, sizeof(g_dns_result));
    uint64_t last_send_ms = 0;
    uint64_t iters_since_send = 0;
    bool sent_once = false;
    uint64_t deadline = timer_get_uptime_ms() + NET_SELFTEST_TIMEOUT_MS;

    for (uint64_t iteration = 0; iteration < NET_SELFTEST_MAX_ITERATIONS; iteration++) {
        uint64_t now = timer_get_uptime_ms();
        if (now >= deadline || g_dns_result.seen) {
            break;
        }
        poll_hardware_nics();
        pump_device_frames(dev);
        iters_since_send++;

        if (!sent_once || now - last_send_ms >= 1000ULL ||
            iters_since_send >= NET_SELFTEST_RETRY_ITERATIONS) {
            (void)udp_send(0, NET_SELFTEST_RESOLVER_IP, NET_SELFTEST_DNS_PORT,
                           DNS_PORT, query, query_len);
            last_send_ms = now;
            iters_since_send = 0;
            sent_once = true;
        }
    }

    udp_socket_close(sock);

    if (!g_dns_result.seen) {
        return -ETIMEDOUT;
    }
    if (g_dns_result.rc != EOK) {
        return g_dns_result.rc;
    }
    if (g_dns_result.ip != NET_SELFTEST_LOOPBACK_IP) {
        return -EADDRNOTAVAIL;
    }
    return EOK;
}

static void tcp_selftest_diag(const char *stage, int rc, tcp_state_t state,
                              size_t rx_total) {
    tcp_stats_t st;
    tcp_get_stats(&st);
    ipv4_registry_t *ipr = ipv4_get_default_registry();
    uint8_t mac[ETH_ALEN];
    int arp_ok = (arp_table_lookup(arp_get_default_table(), NET_SELFTEST_TCP_IP, mac) == EOK) ? 1 : 0;
    char buf[224];
    ksnprintf(buf, sizeof(buf),
              "[NET_SELFTEST_TCP_DIAG] stage=%s rc=%d state=%d rx=%u arp=%d tx=%llu rxseg=%llu badcsum=%llu abort=%llu iprx=%llu ipdrop=%llu ipdisp=%llu\n",
              stage, rc, (int)state, (unsigned)rx_total, arp_ok,
              (unsigned long long)st.tx_segments,
              (unsigned long long)st.rx_segments,
              (unsigned long long)st.bad_checksum,
              (unsigned long long)st.conn_aborted,
              (unsigned long long)(ipr ? ipr->rx_packets : 0ULL),
              (unsigned long long)(ipr ? ipr->dropped_packets : 0ULL),
              (unsigned long long)(ipr ? ipr->dispatched_packets : 0ULL));
    serial_puts(buf);
}

static int tcp_wire_check(net_device_t *dev) {
    static const char echo_payload[] = "zefite-tcp-wire";
    const size_t payload_len = sizeof(echo_payload) - 1U;

    tcp_socket_t *sock = NULL;
    int rc = tcp_socket_create(&sock);
    if (rc != EOK || !sock) {
        tcp_selftest_diag("create", rc, TCP_STATE_CLOSED, 0);
        return rc != EOK ? rc : -EIO;
    }
    rc = tcp_socket_bind(sock, 0, NET_SELFTEST_TCP_LOCAL_PORT);
    if (rc != EOK) {
        tcp_selftest_diag("bind", rc, sock->state, 0);
        (void)tcp_socket_close(sock);
        return rc;
    }

    uint64_t last_send_ms = 0;
    uint64_t iters_since_send = 0;
    bool connect_attempted = false;
    int last_connect_rc = EOK;
    uint64_t deadline = timer_get_uptime_ms() + NET_SELFTEST_TIMEOUT_MS;

    for (uint64_t iteration = 0; iteration < NET_SELFTEST_MAX_ITERATIONS; iteration++) {
        uint64_t now = timer_get_uptime_ms();
        if (now >= deadline) {
            break;
        }
        poll_hardware_nics();
        pump_device_frames(dev);
        iters_since_send++;

        if (sock->state == TCP_STATE_ESTABLISHED) {
            break;
        }
        if (sock->state == TCP_STATE_CLOSED) {
            if (!connect_attempted || now - last_send_ms >= 1000ULL ||
                iters_since_send >= NET_SELFTEST_RETRY_ITERATIONS) {
                last_connect_rc = tcp_socket_connect(sock, NET_SELFTEST_TCP_IP, NET_SELFTEST_TCP_PORT);
                last_send_ms = now;
                iters_since_send = 0;
                connect_attempted = true;
            }
        }
    }

    if (sock->state != TCP_STATE_ESTABLISHED) {
        tcp_selftest_diag("connect", last_connect_rc, sock->state, 0);
        (void)tcp_socket_close(sock);
        return -ETIMEDOUT;
    }

    rc = tcp_socket_send(sock, echo_payload, payload_len);
    if (rc != (int)payload_len && rc != EOK) {
        tcp_selftest_diag("send", rc, sock->state, 0);
        (void)tcp_socket_close(sock);
        return rc;
    }

    uint8_t rx_buf[64];
    size_t rx_total = 0;
    deadline = timer_get_uptime_ms() + NET_SELFTEST_TIMEOUT_MS;
    for (uint64_t iteration = 0; iteration < NET_SELFTEST_MAX_ITERATIONS; iteration++) {
        if (timer_get_uptime_ms() >= deadline || rx_total >= payload_len) {
            break;
        }
        poll_hardware_nics();
        pump_device_frames(dev);

        size_t chunk = 0;
        if (tcp_socket_recv(sock, rx_buf + rx_total, payload_len - rx_total, &chunk) == EOK &&
            chunk > 0) {
            rx_total += chunk;
        }
    }

    tcp_state_t end_state = sock->state;
    (void)tcp_socket_close(sock);
    /* Pump briefly so FIN-ACK/FIN from peer drains cleanly. */
    for (uint64_t i = 0; i < 64ULL; i++) {
        poll_hardware_nics();
        pump_device_frames(dev);
    }

    if (rx_total != payload_len) {
        tcp_selftest_diag("recv", -ETIMEDOUT, end_state, rx_total);
        return -ETIMEDOUT;
    }
    if (kmemcmp(rx_buf, echo_payload, payload_len) != 0) {
        tcp_selftest_diag("cmp", -EBADMSG, end_state, rx_total);
        return -EBADMSG;
    }
    return EOK;
}

static void http_selftest_poll(void *poll_ctx) {
    net_device_t *dev = (net_device_t *)poll_ctx;
    poll_hardware_nics();
    pump_device_frames(dev);
}

static int http_wire_check(net_device_t *dev) {
    static const char expected_body[] = "zefite-http-ok";
    const size_t expected_len = sizeof(expected_body) - 1U;
    http_client_config_t cfg;
    http_client_result_t res;

    cfg.timeout_ms = (uint32_t)NET_SELFTEST_TIMEOUT_MS;
    cfg.max_iters = 1000000U;
    cfg.raw_buf = g_http_raw;
    cfg.raw_cap = sizeof(g_http_raw);

    int rc = http_client_get_ipv4(NET_SELFTEST_HTTP_URL, NET_SELFTEST_TCP_IP,
                                  &cfg, http_selftest_poll, dev,
                                  g_http_body, sizeof(g_http_body), &res);
    if (rc != EOK) {
        char buf[128];
        ksnprintf(buf, sizeof(buf), "[NET_SELFTEST_HTTP_DIAG] rc=%d raw=%u\n",
                  rc, (unsigned)res.raw_bytes);
        serial_puts(buf);
        return rc;
    }
    if (res.status_code != 200U || !res.chunked ||
        res.body_len != expected_len ||
        kmemcmp(g_http_body, expected_body, expected_len) != 0) {
        char buf[128];
        ksnprintf(buf, sizeof(buf),
                  "[NET_SELFTEST_HTTP_DIAG] status=%u chunked=%d body_len=%u\n",
                  (unsigned)res.status_code, res.chunked ? 1 : 0, (unsigned)res.body_len);
        serial_puts(buf);
        return -EBADMSG;
    }
    return EOK;
}

int net_wire_selftest_execute(net_device_t *dev) {
    if (!dev || !(dev->net_flags & NET_FLAG_UP) ||
        !dev->net_ops || !dev->net_ops->transmit || !dev->net_ops->receive) {
        net_selftest_fail("no usable NIC");
        return -ENODEV;
    }
    g_self_dev = dev;

    serial_puts("[NET_SELFTEST_TRIGGERED] dhcp discover over ");
    serial_puts(dev->base.name);
    serial_puts("\n");

    dhcp_client_t *client = dhcp_get_default_client();
    dhcp_client_init(client, dev);

    int rc = udp_socket_create(&g_listener);
    if (rc != EOK || !g_listener) {
        net_selftest_fail("udp socket create");
        g_listener = NULL;
        return rc != EOK ? rc : -EIO;
    }
    rc = udp_socket_bind(g_listener, 0, DHCP_CLIENT_PORT);
    if (rc != EOK) {
        net_selftest_fail("udp bind 68");
        goto cleanup;
    }
    rc = udp_socket_set_callback(g_listener, dhcp_rx_callback, NULL);
    if (rc != EOK) {
        net_selftest_fail("udp set callback");
        goto cleanup;
    }

    dhcp_packet_t discover;
    size_t discover_len = 0;
    rc = dhcp_client_build_discover(client, &discover, &discover_len);
    if (rc != EOK) {
        net_selftest_fail("build discover");
        goto cleanup;
    }
    rc = dhcp_send_broadcast(&discover, discover_len);
    if (rc != EOK) {
        net_selftest_fail("tx discover");
        goto cleanup;
    }

    bool request_sent = false;
    uint64_t deadline = timer_get_uptime_ms() + NET_SELFTEST_TIMEOUT_MS;

    for (uint64_t iteration = 0; iteration < NET_SELFTEST_MAX_ITERATIONS; iteration++) {
        if (timer_get_uptime_ms() >= deadline) {
            break;
        }
        poll_hardware_nics();
        pump_device_frames(dev);

        dhcp_state_t state = dhcp_client_get_state(client);
        if (state == DHCP_STATE_BOUND) {
            rc = EOK;
            break;
        }
        if (!request_sent && state == DHCP_STATE_SELECTING &&
            client->offers_received > 0) {
            dhcp_packet_t request;
            size_t request_len = 0;
            if (dhcp_client_build_request(client, &request, &request_len) != EOK ||
                dhcp_send_broadcast(&request, request_len) != EOK) {
                net_selftest_fail("tx request");
                rc = -EIO;
                goto cleanup;
            }
            request_sent = true;
        }
    }

    if (rc != EOK) {
        net_selftest_fail("dhcp exchange timed out");
        rc = -ETIMEDOUT;
        goto cleanup;
    }

    if (icmp_wire_check(dev) != EOK) {
        net_selftest_fail("icmp echo over arp path");
        rc = -EIO;
        goto cleanup;
    }
    if (dns_wire_check(dev) != EOK) {
        net_selftest_fail("dns a query");
        rc = -EIO;
        goto cleanup;
    }
    if (tcp_wire_check(dev) != EOK) {
        net_selftest_fail("tcp handshake echo");
        rc = -EIO;
        goto cleanup;
    }
    if (http_wire_check(dev) != EOK) {
        net_selftest_fail("http chunked get");
        rc = -EIO;
        goto cleanup;
    }

cleanup:
    if (g_listener) {
        udp_socket_close(g_listener);
        g_listener = NULL;
    }

    if (rc != EOK) {
        return rc;
    }

    dhcp_lease_t lease;
    if (dhcp_client_get_lease(client, &lease) == EOK && lease.valid) {
        uint32_t ip = net_ntohl(lease.ip);
        char ip_str[16];
        ksnprintf(ip_str, sizeof(ip_str), "%u.%u.%u.%u",
                  (unsigned)((ip >> 24) & 0xFFU), (unsigned)((ip >> 16) & 0xFFU),
                  (unsigned)((ip >> 8) & 0xFFU), (unsigned)(ip & 0xFFU));
        serial_puts("[NET_SELFTEST_OK] lease=");
        serial_puts(ip_str);
        serial_puts(" icmp=ok dns=ok tcp=ok http=ok\n");
    } else {
        serial_puts("[NET_SELFTEST_OK] icmp=ok dns=ok tcp=ok http=ok\n");
    }
    return EOK;
}

void net_wire_selftest_run(void) {
    virtio_net_pci_nic_t *vnic = virtio_net_pci_get_nic(0U);
    net_device_t *dev = vnic ? &vnic->base : NULL;
    if (!dev) {
        e1000_pci_nic_t *enic = e1000_pci_get_nic(0U);
        dev = enic ? &enic->base : NULL;
    }
    if (!dev) {
        net_selftest_fail("no hardware NIC probed");
        return;
    }
    (void)net_wire_selftest_execute(dev);
}

#endif /* ZEFITE_NET_SELFTEST */
