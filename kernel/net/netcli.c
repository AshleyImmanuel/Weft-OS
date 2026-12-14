#include "zefite/net/netcli.h"
#include "zefite/net/arp.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/socket.h"
#include "zefite/net/tcp.h"
#include "zefite/net/udp.h"
#include "zefite/drivers/device.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"
#include "zefite/timer.h"
#include "zefite/service.h"

static netd_status_t g_netd_status = {
    .running = false,
    .uptime_ticks = 0,
    .maintenance_cycles = 0,
    .leases_managed = 0,
    .dns_evictions = 0,
    .arp_evictions = 0
};
static spinlock_t g_netd_lock = SPINLOCK_INIT;
static timer_event_t g_netd_timer_event;
static uint64_t g_netd_last_arp_age_ms = 0;

static uint32_t parse_ipv4_string(const char *str) {
    if (str == NULL) {
        return 0;
    }
    uint32_t b[4] = {0, 0, 0, 0};
    int idx = 0;
    const char *p = str;
    while (*p != '\0') {
        if (*p >= '0' && *p <= '9') {
            b[idx] = b[idx] * 10 + (uint32_t)(*p - '0');
            if (b[idx] > 255) {
                return 0;
            }
        } else if (*p == '.') {
            idx++;
            if (idx > 3) {
                return 0;
            }
        } else {
            return 0;
        }
        p++;
    }
    if (idx != 3) {
        return 0;
    }
    /* Return in network byte order */
    return (b[3] << 24) | (b[2] << 16) | (b[1] << 8) | b[0];
}

static void format_ipv4_string(uint32_t ip, char *buf, size_t max_len) {
    uint8_t b0 = (uint8_t)(ip & 0xFF);
    uint8_t b1 = (uint8_t)((ip >> 8) & 0xFF);
    uint8_t b2 = (uint8_t)((ip >> 16) & 0xFF);
    uint8_t b3 = (uint8_t)((ip >> 24) & 0xFF);
    ksnprintf(buf, max_len, "%u.%u.%u.%u", b0, b1, b2, b3);
}

typedef struct ifconfig_dump_ctx {
    char *buf;
    size_t size;
    size_t offset;
} ifconfig_dump_ctx_t;

static bool ifconfig_device_iter(device_t *dev, void *ctx_ptr) {
    ifconfig_dump_ctx_t *ctx = (ifconfig_dump_ctx_t *)ctx_ptr;
    if (dev == NULL || dev->dev_class != DEV_CLASS_NET || ctx == NULL) {
        return true;
    }

    net_device_t *netdev = (net_device_t *)dev;
    char ip_str[32], mask_str[32], gw_str[32], mac_str[32];
    format_ipv4_string(netdev->ipv4_addr, ip_str, sizeof(ip_str));
    format_ipv4_string(netdev->ipv4_subnet, mask_str, sizeof(mask_str));
    format_ipv4_string(netdev->ipv4_gateway, gw_str, sizeof(gw_str));
    net_mac_format(&netdev->mac, mac_str, sizeof(mac_str));

    char flags_str[64];
    flags_str[0] = '\0';
    if (netdev->net_flags & NET_FLAG_UP) {
        kstrlcat(flags_str, "UP,", sizeof(flags_str));
    } else {
        kstrlcat(flags_str, "DOWN,", sizeof(flags_str));
    }
    if (netdev->net_flags & NET_FLAG_LOOPBACK) {
        kstrlcat(flags_str, "LOOPBACK,", sizeof(flags_str));
    }
    size_t flen = kstrlen(flags_str);
    if (flen > 0 && flags_str[flen - 1] == ',') {
        flags_str[flen - 1] = '\0';
    }

    char line[512];
    int written = ksnprintf(line, sizeof(line),
        "%s: flags=<%s> mtu %u\n"
        "        inet %s netmask %s gateway %s\n"
        "        ether %s\n"
        "        RX packets %u bytes %u errors %u dropped %u\n"
        "        TX packets %u bytes %u errors %u dropped %u\n\n",
        dev->name, flags_str, netdev->mtu,
        ip_str, mask_str, gw_str,
        mac_str,
        (uint32_t)netdev->stats.rx_packets, (uint32_t)netdev->stats.rx_bytes,
        (uint32_t)netdev->stats.rx_errors, (uint32_t)netdev->stats.rx_dropped,
        (uint32_t)netdev->stats.tx_packets, (uint32_t)netdev->stats.tx_bytes,
        (uint32_t)netdev->stats.tx_errors, (uint32_t)netdev->stats.tx_dropped
    );

    if (written > 0 && ctx->offset < ctx->size) {
        size_t available = ctx->size - ctx->offset;
        size_t to_copy = ((size_t)written < available) ? (size_t)written : available - 1;
        kmemcpy(ctx->buf + ctx->offset, line, to_copy);
        ctx->offset += to_copy;
        ctx->buf[ctx->offset] = '\0';
    }

    return true;
}

int netcli_ifconfig(int argc, char **argv, char *out_buf, size_t out_size, uid_t caller_uid) {
    if (out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    /* Query all devices */
    if (argc <= 1) {
        ifconfig_dump_ctx_t ctx = { .buf = out_buf, .size = out_size, .offset = 0 };
        device_iterate(ifconfig_device_iter, &ctx);
        if (ctx.offset == 0) {
            ksnprintf(out_buf, out_size, "No network devices registered.\n");
        }
        return 0;
    }

    /* Mutation operations require NET_ADMIN rights */
    if (!identity_has_rights(caller_uid, IDENTITY_RIGHT_NET_ADMIN)) {
        ksnprintf(out_buf, out_size, "ifconfig: permission denied (UID %u lacks net admin rights)\n", caller_uid);
        return -EPERM;
    }

    const char *ifname = argv[1];
    device_t *dev = device_lookup_by_name(ifname);
    if (dev == NULL || dev->dev_class != DEV_CLASS_NET) {
        ksnprintf(out_buf, out_size, "ifconfig: interface '%s' not found\n", ifname);
        return -ENOENT;
    }
    net_device_t *netdev = (net_device_t *)dev;

    /* Up / Down toggling */
    if (argc == 3) {
        if (kstrcmp(argv[2], "up") == 0) {
            netdev->net_flags |= NET_FLAG_UP;
            dev->status = DEV_STATUS_ONLINE;
            ksnprintf(out_buf, out_size, "%s: interface brought UP\n", ifname);
            return 0;
        } else if (kstrcmp(argv[2], "down") == 0) {
            netdev->net_flags &= ~NET_FLAG_UP;
            dev->status = DEV_STATUS_OFFLINE;
            ksnprintf(out_buf, out_size, "%s: interface brought DOWN\n", ifname);
            return 0;
        }
    }

    /* Configuration: ifconfig <ifname> <ip> [netmask <mask>] [gateway <gw>] */
    uint32_t ip = parse_ipv4_string(argv[2]);
    if (ip == 0 && kstrcmp(argv[2], "0.0.0.0") != 0) {
        ksnprintf(out_buf, out_size, "ifconfig: invalid IPv4 address '%s'\n", argv[2]);
        return -EINVAL;
    }

    uint32_t netmask = netdev->ipv4_subnet ? netdev->ipv4_subnet : 0x00FFFFFF; /* 255.255.255.0 */
    uint32_t gateway = netdev->ipv4_gateway;

    for (int i = 3; i < argc; i++) {
        if (kstrcmp(argv[i], "netmask") == 0 && i + 1 < argc) {
            netmask = parse_ipv4_string(argv[++i]);
        } else if (kstrcmp(argv[i], "gateway") == 0 && i + 1 < argc) {
            gateway = parse_ipv4_string(argv[++i]);
        }
    }

    net_device_set_ipv4(netdev, ip, netmask, gateway);
    netdev->net_flags |= NET_FLAG_UP;
    dev->status = DEV_STATUS_ONLINE;

    if (ip != 0 && netmask != 0) {
        ipv4_route_add(ipv4_get_default_routing_table(),
                       ip & netmask,
                       netmask,
                       0,
                       netdev,
                       1,
                       ROUTE_FLAG_UP);
    }
    if (gateway != 0) {
        ipv4_route_add(ipv4_get_default_routing_table(),
                       0,
                       0,
                       gateway,
                       netdev,
                       1,
                       ROUTE_FLAG_UP);
    }

    char ip_str[32], mask_str[32], gw_str[32];
    format_ipv4_string(ip, ip_str, sizeof(ip_str));
    format_ipv4_string(netmask, mask_str, sizeof(mask_str));
    format_ipv4_string(gateway, gw_str, sizeof(gw_str));

    ksnprintf(out_buf, out_size,
              "%s: configured IP %s, netmask %s, gateway %s (state UP)\n",
              ifname, ip_str, mask_str, gw_str);
    return 0;
}

int netcli_ping(const char *target, uint32_t count, char *out_buf, size_t out_size, uid_t caller_uid) {
    (void)caller_uid;
    if (target == NULL || out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    if (count == 0) {
        count = 4;
    }
    if (count > 20) {
        count = 20;
    }

    uint32_t target_ip = parse_ipv4_string(target);
    if (target_ip == 0) {
        /* Try DNS hostname resolution */
        dns_resolver_t *res = dns_get_default_resolver();
        if (res != NULL) {
            dns_resolver_lookup(res, target, &target_ip);
        }
        if (target_ip == 0) {
            ksnprintf(out_buf, out_size, "ping: unknown host '%s'\n", target);
            return -EHOSTUNREACH;
        }
    }

    char target_ip_str[32];
    format_ipv4_string(target_ip, target_ip_str, sizeof(target_ip_str));

    size_t offset = 0;
    offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                                "PING %s (%s): 32 data bytes\n", target, target_ip_str);

    uint32_t sent = 0;
    uint32_t received = 0;
    uint64_t min_rtt_us = 0xFFFFFFFF;
    uint64_t max_rtt_us = 0;
    uint64_t total_rtt_us = 0;

    const char ping_payload[] = "ZEFITE_ECHO_PAYLOAD_PING_N11";
    size_t payload_len = sizeof(ping_payload);

    uint16_t ping_id = 0x5A00;

    for (uint32_t seq = 1; seq <= count && offset < out_size; seq++) {
        icmp_register_ping_session(ping_id, (uint16_t)seq, target_ip);
        sent++;

        int send_rc = icmp_send_echo(target_ip, ping_id, (uint16_t)seq, ping_payload, payload_len);
        if (send_rc == 0) {
            /* In synchronous CLI execution, pump loopback device if frames are queued */
            device_t *lo_dev_base = device_lookup_by_name("lo0");
            if (lo_dev_base != NULL && lo_dev_base->dev_class == DEV_CLASS_NET) {
                net_device_t *lo_dev = (net_device_t *)lo_dev_base;
                uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
                size_t frame_len = 0;
                for (int pump = 0; pump < 4; pump++) {
                    if (lo_dev->net_ops && lo_dev->net_ops->receive &&
                        lo_dev->net_ops->receive(lo_dev, frame_buf, sizeof(frame_buf), &frame_len) == 0 &&
                        frame_len > 0) {
                        eth_dispatch_frame(eth_get_default_registry(), lo_dev, frame_buf, frame_len);
                    } else {
                        break;
                    }
                }
            }

            bool got_reply = false;
            uint64_t rtt_us = 0;
            icmp_check_ping_reply(ping_id, (uint16_t)seq, &got_reply, &rtt_us);

            if (got_reply) {
                received++;
                if (rtt_us < min_rtt_us) min_rtt_us = rtt_us;
                if (rtt_us > max_rtt_us) max_rtt_us = rtt_us;
                total_rtt_us += rtt_us;

                uint32_t rtt_ms = (uint32_t)(rtt_us / 1000);
                uint32_t rtt_frac = (uint32_t)(rtt_us % 1000);

                offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                    "%u bytes from %s: icmp_seq=%u ttl=64 time=%u.%03u ms\n",
                    (uint32_t)payload_len, target_ip_str, seq, rtt_ms, rtt_frac);
            } else {
                offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                    "Request timeout for icmp_seq %u\n", seq);
            }
        } else {
            offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                "Send error for icmp_seq %u (rc=%d)\n", seq, send_rc);
        }
    }

    uint32_t loss_pct = (sent > 0) ? (((sent - received) * 100) / sent) : 0;
    offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
        "\n--- %s ping statistics ---\n"
        "%u packets transmitted, %u received, %u%% packet loss\n",
        target, sent, received, loss_pct);

    if (received > 0) {
        uint64_t avg_rtt_us = total_rtt_us / received;
        offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
            "rtt min/avg/max = %u.%03u/%u.%03u/%u.%03u ms\n",
            (uint32_t)(min_rtt_us / 1000), (uint32_t)(min_rtt_us % 1000),
            (uint32_t)(avg_rtt_us / 1000), (uint32_t)(avg_rtt_us % 1000),
            (uint32_t)(max_rtt_us / 1000), (uint32_t)(max_rtt_us % 1000));
    }

    return 0;
}

int netcli_netstat(const char *options, char *out_buf, size_t out_size, uid_t caller_uid) {
    (void)caller_uid;
    if (out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    bool show_routing = (options != NULL && kstrchr(options, 'r') != NULL);
    bool show_all = (options == NULL || kstrchr(options, 'a') != NULL);

    size_t offset = 0;

    if (show_routing) {
        offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
            "Kernel IPv4 routing table\n"
            "Destination     Gateway         Genmask         Flags   Metric Iface\n");

        ipv4_route_table_t *rt = ipv4_get_default_routing_table();
        if (rt != NULL) {
            uint64_t flags = spinlock_irqsave(&rt->lock);
            for (size_t i = 0; i < IPV4_MAX_ROUTES && offset < out_size; i++) {
                if (rt->entries[i].active) {
                    char dst_str[32], gw_str[32], mask_str[32];
                    format_ipv4_string(rt->entries[i].dest_subnet, dst_str, sizeof(dst_str));
                    format_ipv4_string(rt->entries[i].gateway, gw_str, sizeof(gw_str));
                    format_ipv4_string(rt->entries[i].netmask, mask_str, sizeof(mask_str));

                    const char *dev_name = (rt->entries[i].dev != NULL) ? rt->entries[i].dev->base.name : "*";
                    const char *rflags = (rt->entries[i].gateway == 0) ? "U" : "UG";

                    offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                        "%-15s %-15s %-15s %-7s %-6u %s\n",
                        dst_str, gw_str, mask_str, rflags, rt->entries[i].metric, dev_name);
                }
            }
            spinlock_irqrestore(&rt->lock, flags);
        }
        return 0;
    }

    offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
        "Active Internet connections (servers and established)\n"
        "Proto Recv-Q Send-Q Local Address           Foreign Address         State\n");

    for (int i = 0; i < SOCKET_MAX_TABLE && offset < out_size; i++) {
        zefite_socket_t *sock = socket_get_by_id(i);
        if (sock == NULL || !sock->active) {
            continue;
        }

        if (sock->type == SOCK_STREAM && sock->proto.tcp != NULL) {
            char loc_ip[32], rem_ip[32];
            format_ipv4_string(sock->proto.tcp->local_ip, loc_ip, sizeof(loc_ip));
            format_ipv4_string(sock->proto.tcp->remote_ip, rem_ip, sizeof(rem_ip));

            char loc_addr[48], rem_addr[48];
            ksnprintf(loc_addr, sizeof(loc_addr), "%s:%u", loc_ip, sock->proto.tcp->local_port);
            ksnprintf(rem_addr, sizeof(rem_addr), "%s:%u", rem_ip, sock->proto.tcp->remote_port);

            const char *state_str = "UNKNOWN";
            switch (sock->proto.tcp->state) {
                case TCP_STATE_CLOSED:      state_str = "CLOSED"; break;
                case TCP_STATE_LISTEN:      state_str = "LISTEN"; break;
                case TCP_STATE_SYN_SENT:    state_str = "SYN_SENT"; break;
                case TCP_STATE_SYN_RECEIVED:state_str = "SYN_RECV"; break;
                case TCP_STATE_ESTABLISHED: state_str = "ESTABLISHED"; break;
                case TCP_STATE_FIN_WAIT_1:  state_str = "FIN_WAIT1"; break;
                case TCP_STATE_FIN_WAIT_2:  state_str = "FIN_WAIT2"; break;
                case TCP_STATE_CLOSE_WAIT:  state_str = "CLOSE_WAIT"; break;
                case TCP_STATE_CLOSING:     state_str = "CLOSING"; break;
                case TCP_STATE_LAST_ACK:    state_str = "LAST_ACK"; break;
                case TCP_STATE_TIME_WAIT:   state_str = "TIME_WAIT"; break;
            }

            offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                "tcp   %-6u %-6u %-23s %-23s %s\n",
                (uint32_t)sock->rx_packets, (uint32_t)sock->tx_packets,
                loc_addr, rem_addr, state_str);
        } else if (sock->type == SOCK_DGRAM && sock->proto.udp != NULL) {
            char loc_ip[32];
            format_ipv4_string(sock->proto.udp->local_ip, loc_ip, sizeof(loc_ip));
            char loc_addr[48];
            ksnprintf(loc_addr, sizeof(loc_addr), "%s:%u", loc_ip, sock->proto.udp->local_port);

            offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                "udp   %-6u %-6u %-23s %-23s %s\n",
                (uint32_t)sock->rx_packets, (uint32_t)sock->tx_packets,
                loc_addr, "*:*", "");
        } else if (sock->type == SOCK_RAW && show_all) {
            char loc_ip[32];
            format_ipv4_string(sock->proto.raw.local_ip, loc_ip, sizeof(loc_ip));
            char loc_addr[48];
            ksnprintf(loc_addr, sizeof(loc_addr), "%s:proto%u", loc_ip, sock->proto.raw.protocol);

            offset += (size_t)ksnprintf(out_buf + offset, out_size - offset,
                "raw   %-6u %-6u %-23s %-23s %s\n",
                (uint32_t)sock->rx_packets, (uint32_t)sock->tx_packets,
                loc_addr, "*:*", "");
        }
    }

    return 0;
}

int netcli_nslookup(const char *hostname, const char *server_override, char *out_buf, size_t out_size, uid_t caller_uid) {
    (void)caller_uid;
    if (hostname == NULL || out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    dns_resolver_t *res = dns_get_default_resolver();
    uint32_t dns_server = 0;
    if (server_override != NULL) {
        dns_server = parse_ipv4_string(server_override);
    }
    if (dns_server == 0 && res != NULL) {
        dns_server = res->primary_server ? res->primary_server : res->secondary_server;
    }
    if (dns_server == 0) {
        dns_server = 0x0101A8C0; /* Default 192.168.1.1 */
    }

    char srv_str[32];
    format_ipv4_string(dns_server, srv_str, sizeof(srv_str));

    uint32_t resolved_ip = 0;
    int rc = -ENOENT;
    if (res != NULL) {
        rc = dns_resolver_lookup(res, hostname, &resolved_ip);
    }

    if (rc == 0 && resolved_ip != 0) {
        char ip_str[32];
        format_ipv4_string(resolved_ip, ip_str, sizeof(ip_str));

        ksnprintf(out_buf, out_size,
            "Server:         %s\n"
            "Address:        %s#53\n\n"
            "Name:   %s\n"
            "Address: %s\n"
            "TTL:    300\n",
            srv_str, srv_str, hostname, ip_str);
        return 0;
    } else {
        ksnprintf(out_buf, out_size,
            "Server:         %s\n"
            "Address:        %s#53\n\n"
            "** server can't find %s: NXDOMAIN (error %d)\n",
            srv_str, srv_str, hostname, rc);
        return rc;
    }
}

int netcli_dhcpclient(int argc, char **argv, char *out_buf, size_t out_size, uid_t caller_uid) {
    if (out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    const char *action = (argc > 1) ? argv[1] : "status";
    const char *ifname = (argc > 2) ? argv[2] : "net0";

    device_t *dev = device_lookup_by_name(ifname);
    net_device_t *netdev = (dev != NULL && dev->dev_class == DEV_CLASS_NET) ? (net_device_t *)dev : NULL;
    dhcp_client_t *client = dhcp_get_default_client();

    if (kstrcmp(action, "status") == 0) {
        dhcp_lease_t lease;
        int rc = (client != NULL) ? dhcp_client_get_lease(client, &lease) : -ENODEV;
        const char *state_str = "INIT";
        if (client != NULL) {
            switch (dhcp_client_get_state(client)) {
                case DHCP_STATE_INIT:       state_str = "INIT"; break;
                case DHCP_STATE_SELECTING:  state_str = "SELECTING"; break;
                case DHCP_STATE_REQUESTING: state_str = "REQUESTING"; break;
                case DHCP_STATE_BOUND:      state_str = "BOUND"; break;
                case DHCP_STATE_RENEWING:   state_str = "RENEWING"; break;
            }
        }

        if (rc == 0 && lease.ip != 0) {
            char ip[32], mask[32], gw[32], dns1[32], srv[32];
            format_ipv4_string(lease.ip, ip, sizeof(ip));
            format_ipv4_string(lease.netmask, mask, sizeof(mask));
            format_ipv4_string(lease.gateway, gw, sizeof(gw));
            format_ipv4_string(lease.dns_servers[0], dns1, sizeof(dns1));
            format_ipv4_string(lease.server_id, srv, sizeof(srv));

            ksnprintf(out_buf, out_size,
                "DHCP Client Status: %s\n"
                "Interface:          %s\n"
                "Assigned IP:        %s\n"
                "Subnet Mask:        %s\n"
                "Router / Gateway:   %s\n"
                "DNS Server:         %s\n"
                "DHCP Server ID:     %s\n"
                "Lease Time:         %u seconds\n",
                state_str, ifname, ip, mask, gw, dns1, srv, lease.lease_time_secs);
        } else {
            ksnprintf(out_buf, out_size,
                "DHCP Client Status: %s (No active lease)\n"
                "Interface:          %s\n",
                state_str, ifname);
        }
        return 0;
    }

    /* Modifying lease requires NET_ADMIN */
    if (!identity_has_rights(caller_uid, IDENTITY_RIGHT_NET_ADMIN)) {
        ksnprintf(out_buf, out_size, "dhcpclient: permission denied (UID %u lacks net admin rights)\n", caller_uid);
        return -EPERM;
    }

    if (kstrcmp(action, "discover") == 0 || kstrcmp(action, "lease") == 0) {
        if (netdev == NULL) {
            ksnprintf(out_buf, out_size, "dhcpclient: interface '%s' not found\n", ifname);
            return -ENOENT;
        }
        dhcp_packet_t pkt;
        size_t len = 0;
        int rc = (client != NULL) ? dhcp_client_build_discover(client, &pkt, &len) : -ENODEV;
        if (rc == 0) {
            ksnprintf(out_buf, out_size, "dhcpclient: DISCOVER dispatched on %s\n", ifname);
        } else {
            ksnprintf(out_buf, out_size, "dhcpclient: DISCOVER failed on %s (rc=%d)\n", ifname, rc);
        }
        return rc;
    } else if (kstrcmp(action, "release") == 0) {
        if (netdev == NULL) {
            ksnprintf(out_buf, out_size, "dhcpclient: interface '%s' not found\n", ifname);
            return -ENOENT;
        }
        dhcp_packet_t pkt;
        size_t len = 0;
        int rc = (client != NULL) ? dhcp_client_build_release(client, &pkt, &len) : -ENODEV;
        ksnprintf(out_buf, out_size, "dhcpclient: RELEASE dispatched on %s (rc=%d)\n", ifname, rc);
        return rc;
    }

    ksnprintf(out_buf, out_size, "dhcpclient: unknown action '%s' (usage: dhcpclient [status|discover|release] [ifname])\n", action);
    return -EINVAL;
}

int netcli_dispatch(const char *cmdline, char *out_buf, size_t out_size, uid_t caller_uid) {
    if (cmdline == NULL || out_buf == NULL || out_size == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    /* Tokenize command line buffer */
    char copy[256];
    kstrlcpy(copy, cmdline, sizeof(copy));

    char *argv[16];
    int argc = 0;
    char *p = copy;

    while (*p != '\0' && argc < 16) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            p++;
        }
    }

    if (argc == 0) {
        return 0;
    }

    const char *cmd = argv[0];
    if (kstrcmp(cmd, "ifconfig") == 0) {
        return netcli_ifconfig(argc, argv, out_buf, out_size, caller_uid);
    } else if (kstrcmp(cmd, "ping") == 0) {
        if (argc < 2) {
            ksnprintf(out_buf, out_size, "usage: ping <host_or_ip> [count]\n");
            return -EINVAL;
        }
        uint32_t cnt = 4;
        if (argc > 2) {
            cnt = 0;
            const char *c = argv[2];
            while (*c >= '0' && *c <= '9') {
                cnt = cnt * 10 + (uint32_t)(*c++ - '0');
            }
        }
        return netcli_ping(argv[1], cnt, out_buf, out_size, caller_uid);
    } else if (kstrcmp(cmd, "netstat") == 0) {
        const char *opt = (argc > 1) ? argv[1] : "-a";
        return netcli_netstat(opt, out_buf, out_size, caller_uid);
    } else if (kstrcmp(cmd, "nslookup") == 0) {
        if (argc < 2) {
            ksnprintf(out_buf, out_size, "usage: nslookup <hostname> [server]\n");
            return -EINVAL;
        }
        const char *srv = (argc > 2) ? argv[2] : NULL;
        return netcli_nslookup(argv[1], srv, out_buf, out_size, caller_uid);
    } else if (kstrcmp(cmd, "dhcpclient") == 0) {
        return netcli_dhcpclient(argc, argv, out_buf, out_size, caller_uid);
    }

    ksnprintf(out_buf, out_size, "netcli: command not found: %s\n", cmd);
    return -ENOENT;
}

static void netd_timer_callback(void *context) {
    (void)context;
    (void)netd_periodic_maintenance();
}

int netd_init(void) {
    (void)timer_cancel_event(&g_netd_timer_event);
    g_netd_timer_event.is_active = false;
    g_netd_timer_event.next = NULL;

    uint64_t now_ms = timer_get_uptime_ms();
    uint64_t irq_flags = spinlock_irqsave(&g_netd_lock);
    g_netd_status.running = true;
    g_netd_status.uptime_ticks = now_ms;
    g_netd_status.maintenance_cycles = 0;
    g_netd_status.leases_managed = 0;
    g_netd_status.dns_evictions = 0;
    g_netd_status.arp_evictions = 0;
    g_netd_last_arp_age_ms = now_ms;
    spinlock_irqrestore(&g_netd_lock, irq_flags);

    (void)timer_register_event(&g_netd_timer_event, 1000ULL, 1000ULL, netd_timer_callback, NULL);
    return 0;
}

int netd_periodic_maintenance(void) {
    uint64_t now_ms = timer_get_uptime_ms();
    uint32_t arp_delta_secs = 0;

    uint64_t irq_flags = spinlock_irqsave(&g_netd_lock);
    if (!g_netd_status.running) {
        spinlock_irqrestore(&g_netd_lock, irq_flags);
        return -ENETDOWN;
    }

    g_netd_status.uptime_ticks = now_ms;
    g_netd_status.maintenance_cycles++;

    if (now_ms >= g_netd_last_arp_age_ms) {
        uint64_t elapsed_ms = now_ms - g_netd_last_arp_age_ms;
        if (elapsed_ms >= 1000ULL) {
            uint64_t secs64 = elapsed_ms / 1000ULL;
            arp_delta_secs = (secs64 > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)secs64;
            g_netd_last_arp_age_ms += (uint64_t)arp_delta_secs * 1000ULL;
        }
    } else {
        g_netd_last_arp_age_ms = now_ms;
    }
    spinlock_irqrestore(&g_netd_lock, irq_flags);

    /* 1. DHCP Lease Expiry & Health Check */
    uint32_t lease_managed_inc = 0;
    dhcp_client_t *client = dhcp_get_default_client();
    if (client != NULL) {
        (void)dhcp_client_check_expiry(client);
        if (dhcp_client_get_state(client) == DHCP_STATE_BOUND) {
            lease_managed_inc = 1;
        }
    }

    /* 2. DNS Cache Expired Sweep */
    uint32_t dns_evicted_inc = 0;
    dns_resolver_t *res = dns_get_default_resolver();
    if (res != NULL) {
        uint64_t cache_flags = spinlock_irqsave(&res->cache.lock);
        for (size_t i = 0; i < DNS_CACHE_CAPACITY; i++) {
            if (res->cache.entries[i].active && res->cache.entries[i].expires_ms <= now_ms) {
                res->cache.entries[i].active = false;
                if (res->cache.count > 0) {
                    res->cache.count--;
                }
                dns_evicted_inc++;
            }
        }
        spinlock_irqrestore(&res->cache.lock, cache_flags);
    }

    /* 3. ARP Cache Live Clock Ageing */
    uint32_t arp_evicted_inc = 0;
    if (arp_delta_secs > 0) {
        arp_evicted_inc = (uint32_t)arp_table_age(arp_get_default_table(), arp_delta_secs);
    }

    irq_flags = spinlock_irqsave(&g_netd_lock);
    g_netd_status.leases_managed += lease_managed_inc;
    g_netd_status.dns_evictions += dns_evicted_inc;
    g_netd_status.arp_evictions += arp_evicted_inc;
    spinlock_irqrestore(&g_netd_lock, irq_flags);

    return 0;
}

void netd_get_status(netd_status_t *out_status) {
    if (out_status != NULL) {
        uint64_t irq_flags = spinlock_irqsave(&g_netd_lock);
        *out_status = g_netd_status;
        spinlock_irqrestore(&g_netd_lock, irq_flags);
    }
}
