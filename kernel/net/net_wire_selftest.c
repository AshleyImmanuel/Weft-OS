#include "zefite/net/net_wire_selftest.h"

#include "zefite/drivers/virtio_net_pci.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/udp.h"
#include "zefite/serial.h"
#include "zefite/timer.h"

#ifdef ZEFITE_NET_SELFTEST

/* DHCP must work before any route exists, so requests leave as link-scope
 * broadcasts built directly over the device (IPv4 src 0.0.0.0, UDP 68->67,
 * Ethernet ff:ff:ff:ff:ff:ff) instead of going through the routing table. */
#define NET_SELFTEST_TIMEOUT_MS 10000ULL

static udp_socket_t *g_listener;
static net_device_t *g_self_dev;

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

    while (timer_get_uptime_ms() < deadline) {
        virtio_net_pci_poll_all();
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
        serial_puts("\n");
    } else {
        serial_puts("[NET_SELFTEST_OK]\n");
    }
    return EOK;
}

void net_wire_selftest_run(void) {
    const virtio_net_pci_nic_t *nic = virtio_net_pci_get_nic(0U);
    net_device_t *dev = nic ? &nic->base : NULL;
    if (!dev) {
        net_selftest_fail("no virtio-net NIC probed");
        return;
    }
    (void)net_wire_selftest_execute(dev);
}

#endif /* ZEFITE_NET_SELFTEST */
