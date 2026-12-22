#include "zefite/net/dhcp_auto.h"

#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/udp.h"
#include "zefite/serial.h"
#include "zefite/timer.h"

typedef struct dhcp_auto_ctx {
    dhcp_auto_state_t state;
    net_device_t     *dev;
    udp_socket_t     *listener;
    uint64_t          last_tx_ms;
    uint64_t          retry_interval_ms;
    uint32_t          retries_used;
    bool              bound_logged;
} dhcp_auto_ctx_t;

static dhcp_auto_ctx_t g_auto;

static void format_ipv4(uint32_t net_ip, char *buf, size_t len) {
    uint32_t ip = net_ntohl(net_ip);
    ksnprintf(buf, len, "%u.%u.%u.%u",
              (unsigned)((ip >> 24) & 0xFFU), (unsigned)((ip >> 16) & 0xFFU),
              (unsigned)((ip >> 8) & 0xFFU), (unsigned)(ip & 0xFFU));
}

static void dhcp_auto_close_listener(void) {
    if (g_auto.listener) {
        udp_socket_close(g_auto.listener);
        g_auto.listener = NULL;
    }
}

static int dhcp_auto_rx_callback(udp_socket_t *sock, uint32_t src_ip, uint16_t src_port,
                                 const void *payload, size_t len, void *arg) {
    (void)sock;
    (void)src_ip;
    (void)src_port;
    (void)arg;
    return dhcp_client_process_packet(dhcp_get_default_client(), payload, len);
}

static int dhcp_auto_open_listener(void) {
    if (g_auto.listener) {
        return EOK;
    }
    udp_socket_t *sock = NULL;
    int rc = udp_socket_create(&sock);
    if (rc != EOK || !sock) {
        return rc != EOK ? rc : -EIO;
    }
    rc = udp_socket_bind(sock, 0, DHCP_CLIENT_PORT);
    if (rc != EOK) {
        udp_socket_close(sock);
        return rc;
    }
    rc = udp_socket_set_callback(sock, dhcp_auto_rx_callback, NULL);
    if (rc != EOK) {
        udp_socket_close(sock);
        return rc;
    }
    g_auto.listener = sock;
    return EOK;
}

static int dhcp_auto_send_broadcast(net_device_t *dev, const dhcp_packet_t *pkt, size_t len) {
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

static int dhcp_auto_begin_discover(uint64_t now_ms) {
    int rc = dhcp_auto_open_listener();
    if (rc != EOK) {
        return rc;
    }

    dhcp_client_t *client = dhcp_get_default_client();
    dhcp_client_init(client, g_auto.dev);

    dhcp_packet_t discover;
    size_t discover_len = 0;
    rc = dhcp_client_build_discover(client, &discover, &discover_len);
    if (rc != EOK) {
        dhcp_auto_close_listener();
        return rc;
    }

    rc = dhcp_auto_send_broadcast(g_auto.dev, &discover, discover_len);
    if (rc != EOK) {
        dhcp_auto_close_listener();
        return rc;
    }

    g_auto.state = DHCP_AUTO_DISCOVERING;
    g_auto.last_tx_ms = now_ms;
    g_auto.bound_logged = false;
    return EOK;
}

static int dhcp_auto_send_request(uint64_t now_ms) {
    dhcp_client_t *client = dhcp_get_default_client();
    dhcp_packet_t request;
    size_t request_len = 0;
    int rc = dhcp_client_build_request(client, &request, &request_len);
    if (rc != EOK) {
        return rc;
    }
    rc = dhcp_auto_send_broadcast(g_auto.dev, &request, request_len);
    if (rc != EOK) {
        return rc;
    }
    g_auto.state = DHCP_AUTO_REQUESTING;
    g_auto.last_tx_ms = now_ms;
    return EOK;
}

static void dhcp_auto_pump_rx(net_device_t *dev) {
    if (!dev || !(dev->net_flags & NET_FLAG_UP) ||
        !dev->net_ops || !dev->net_ops->receive) {
        return;
    }

    uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
    for (uint32_t i = 0; i < DHCP_AUTO_MAX_FRAMES_PER_TICK; i++) {
        size_t frame_len = 0;
        if (dev->net_ops->receive(dev, frame_buf, sizeof(frame_buf), &frame_len) != EOK ||
            frame_len == 0) {
            break;
        }
        (void)eth_dispatch_frame(eth_get_default_registry(), dev, frame_buf, frame_len);
    }
}

static void dhcp_auto_log_bound(dhcp_client_t *client) {
    dhcp_lease_t lease;
    if (dhcp_client_get_lease(client, &lease) != EOK || !lease.valid) {
        return;
    }
    char ip_str[16];
    char gw_str[16];
    format_ipv4(lease.ip, ip_str, sizeof(ip_str));
    format_ipv4(lease.gateway, gw_str, sizeof(gw_str));
    serial_puts("[NET] DHCP lease acquired: ");
    serial_puts(ip_str);
    serial_puts(" gw=");
    serial_puts(gw_str);
    serial_puts("\n");
}

static void dhcp_auto_fail(void) {
    dhcp_auto_close_listener();
    g_auto.state = DHCP_AUTO_FAILED;
    serial_puts("[NET] DHCP auto-configuration failed after retries\n");
}

int dhcp_auto_start(net_device_t *dev) {
    if (!dev || !dev->net_ops || !dev->net_ops->transmit || !dev->net_ops->receive) {
        return -EINVAL;
    }
    if ((dev->net_flags & NET_FLAG_LOOPBACK) != 0U) {
        return -EINVAL;
    }
    if ((dev->net_flags & NET_FLAG_UP) == 0U) {
        return -ENETDOWN;
    }

    dhcp_auto_stop();

    g_auto.dev = dev;
    g_auto.retry_interval_ms = DHCP_AUTO_INITIAL_RETRY_MS;
    g_auto.retries_used = 0U;

    int rc = dhcp_auto_begin_discover(timer_get_uptime_ms());
    if (rc != EOK) {
        g_auto.state = DHCP_AUTO_FAILED;
        g_auto.dev = NULL;
        return rc;
    }
    return EOK;
}

void dhcp_auto_stop(void) {
    dhcp_auto_close_listener();
    kmemset(&g_auto, 0, sizeof(g_auto));
}

void dhcp_auto_tick(uint64_t now_ms) {
    net_device_t *dev = g_auto.dev;
    if (!dev || g_auto.state == DHCP_AUTO_IDLE) {
        return;
    }

    dhcp_auto_pump_rx(dev);

    dhcp_client_t *client = dhcp_get_default_client();
    dhcp_state_t cstate = dhcp_client_get_state(client);

    if (g_auto.state == DHCP_AUTO_BOUND) {
        if (cstate == DHCP_STATE_INIT) {
            /* Lease expired: restart discovery with a fresh retry budget. */
            g_auto.retry_interval_ms = DHCP_AUTO_INITIAL_RETRY_MS;
            g_auto.retries_used = 0U;
            if (dhcp_auto_begin_discover(now_ms) != EOK) {
                dhcp_auto_fail();
            }
        }
        return;
    }

    if (g_auto.state == DHCP_AUTO_FAILED) {
        return;
    }

    if (cstate == DHCP_STATE_BOUND) {
        dhcp_auto_close_listener();
        g_auto.state = DHCP_AUTO_BOUND;
        if (!g_auto.bound_logged) {
            g_auto.bound_logged = true;
            dhcp_auto_log_bound(client);
        }
        return;
    }

    if (g_auto.state == DHCP_AUTO_DISCOVERING &&
        cstate == DHCP_STATE_SELECTING &&
        client->offers_received > 0) {
        if (dhcp_auto_send_request(now_ms) == EOK) {
            g_auto.retry_interval_ms = DHCP_AUTO_INITIAL_RETRY_MS;
            return;
        }
    }

    /* NAK returned client to INIT: retry discovery within the bounded budget. */
    if (g_auto.state == DHCP_AUTO_REQUESTING && cstate == DHCP_STATE_INIT) {
        if (g_auto.retries_used >= DHCP_AUTO_MAX_RETRIES) {
            dhcp_auto_fail();
            return;
        }
        g_auto.retries_used++;
        if (dhcp_auto_begin_discover(now_ms) != EOK) {
            dhcp_auto_fail();
        }
        return;
    }

    if (now_ms < g_auto.last_tx_ms ||
        (now_ms - g_auto.last_tx_ms) < g_auto.retry_interval_ms) {
        return;
    }

    if (g_auto.retries_used >= DHCP_AUTO_MAX_RETRIES) {
        dhcp_auto_fail();
        return;
    }

    g_auto.retries_used++;
    g_auto.retry_interval_ms *= 2U;

    int rc = (g_auto.state == DHCP_AUTO_REQUESTING)
                 ? dhcp_auto_send_request(now_ms)
                 : dhcp_auto_begin_discover(now_ms);
    if (rc != EOK) {
        dhcp_auto_fail();
    }
}

dhcp_auto_state_t dhcp_auto_get_state(void) {
    return g_auto.state;
}

net_device_t *dhcp_auto_get_device(void) {
    return g_auto.dev;
}
