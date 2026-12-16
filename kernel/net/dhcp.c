#include "zefite/net/dhcp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/dns.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"

static dhcp_client_t g_default_dhcp_client;
static bool          g_dhcp_client_initialized = false;
static uint32_t      g_dhcp_xid_counter = 0x1A2B3C00U;

void dhcp_client_init(dhcp_client_t* client, net_device_t* dev) {
    if (!client) {
        return;
    }
    spinlock_init(&client->lock);
    client->state = DHCP_STATE_INIT;
    client->xid = ++g_dhcp_xid_counter;
    client->dev = dev;
    kmemset(&client->lease, 0, sizeof(client->lease));
    client->discovers_sent = 0;
    client->offers_received = 0;
    client->requests_sent = 0;
    client->acks_received = 0;
    client->naks_received = 0;
    client->releases_sent = 0;
}

dhcp_client_t* dhcp_get_default_client(void) {
    if (!g_dhcp_client_initialized) {
        dhcp_client_init(&g_default_dhcp_client, NULL);
        g_dhcp_client_initialized = true;
    }
    return &g_default_dhcp_client;
}

static bool dhcp_expire_if_needed_locked(dhcp_client_t* client, uint64_t now_ms) {
    if (!client->lease.valid || client->lease.lease_time_secs == 0) {
        return false;
    }

    uint64_t lease_ms = (uint64_t)client->lease.lease_time_secs * 1000ULL;
    if (now_ms < client->lease.acquired_timestamp_ms ||
        (now_ms - client->lease.acquired_timestamp_ms) >= lease_ms) {
        client->lease.valid = false;
        if (client->state == DHCP_STATE_BOUND || client->state == DHCP_STATE_RENEWING) {
            client->state = DHCP_STATE_INIT;
        }
        return true;
    }

    return false;
}

dhcp_state_t dhcp_client_get_state(dhcp_client_t* client) {
    if (!client) {
        return DHCP_STATE_INIT;
    }
    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    dhcp_expire_if_needed_locked(client, timer_get_uptime_ms());
    dhcp_state_t s = client->state;
    spinlock_irqrestore(&client->lock, irq_flags);
    return s;
}

bool dhcp_client_check_expiry(dhcp_client_t* client) {
    if (!client) {
        return false;
    }
    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    bool expired = dhcp_expire_if_needed_locked(client, timer_get_uptime_ms());
    spinlock_irqrestore(&client->lock, irq_flags);
    return expired;
}

int dhcp_client_get_lease(dhcp_client_t* client, dhcp_lease_t* out_lease) {
    if (!client || !out_lease) {
        return -EINVAL;
    }
    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    dhcp_expire_if_needed_locked(client, timer_get_uptime_ms());
    if (!client->lease.valid) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -ENODATA;
    }
    kmemcpy(out_lease, &client->lease, sizeof(dhcp_lease_t));
    spinlock_irqrestore(&client->lock, irq_flags);
    return EOK;
}

void dhcp_client_reset(dhcp_client_t* client) {
    if (!client) {
        return;
    }
    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    client->state = DHCP_STATE_INIT;
    client->xid = ++g_dhcp_xid_counter;
    kmemset(&client->lease, 0, sizeof(client->lease));
    spinlock_irqrestore(&client->lock, irq_flags);
}

/* Base Packet Initializer */
static void dhcp_init_base_header(dhcp_packet_t* pkt, uint8_t op, uint32_t xid, const uint8_t* mac) {
    kmemset(pkt, 0, sizeof(dhcp_packet_t));
    pkt->op = op;
    pkt->htype = DHCP_HTYPE_ETHERNET;
    pkt->hlen = DHCP_HLEN_ETHERNET;
    pkt->hops = 0;
    pkt->xid = net_htonl(xid);
    pkt->secs = 0;
    pkt->flags = net_htons(DHCP_FLAG_BROADCAST);
    if (mac) {
        kmemcpy(pkt->chaddr, mac, ETH_ALEN);
    }
    pkt->magic = net_htonl(DHCP_MAGIC_COOKIE);
}

/* Construct DHCPDISCOVER */
int dhcp_client_build_discover(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len) {
    if (!client || !out_pkt || !out_len) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    client->xid = ++g_dhcp_xid_counter;
    const uint8_t* mac = client->dev ? client->dev->mac.addr : NULL;
    dhcp_init_base_header(out_pkt, DHCP_OP_BOOTREQUEST, client->xid, mac);

    size_t opt_idx = 0;

    /* Option 53: Message Type = DHCPDISCOVER (1) */
    out_pkt->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    out_pkt->options[opt_idx++] = 1;
    out_pkt->options[opt_idx++] = DHCP_MSG_DISCOVER;

    /* Option 55: Parameter Request List (Subnet, Router, DNS) */
    out_pkt->options[opt_idx++] = DHCP_OPT_PARAM_REQUEST_LIST;
    out_pkt->options[opt_idx++] = 3;
    out_pkt->options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    out_pkt->options[opt_idx++] = DHCP_OPT_ROUTER;
    out_pkt->options[opt_idx++] = DHCP_OPT_DNS_SERVERS;

    /* Option 255: End */
    out_pkt->options[opt_idx++] = DHCP_OPT_END;

    size_t total_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;
    if (total_len < 300) {
        /* Ensure minimum standard BOOTP transmission length of 300 octets */
        total_len = 300;
    }

    client->state = DHCP_STATE_SELECTING;
    client->discovers_sent++;
    *out_len = total_len;
    spinlock_irqrestore(&client->lock, irq_flags);

    return EOK;
}

/* Construct DHCPREQUEST */
int dhcp_client_build_request(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len) {
    if (!client || !out_pkt || !out_len) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    const uint8_t* mac = client->dev ? client->dev->mac.addr : NULL;
    dhcp_init_base_header(out_pkt, DHCP_OP_BOOTREQUEST, client->xid, mac);

    size_t opt_idx = 0;

    /* Option 53: Message Type = DHCPREQUEST (3) */
    out_pkt->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    out_pkt->options[opt_idx++] = 1;
    out_pkt->options[opt_idx++] = DHCP_MSG_REQUEST;

    /* Option 50: Requested IP Address */
    out_pkt->options[opt_idx++] = DHCP_OPT_REQUESTED_IP;
    out_pkt->options[opt_idx++] = 4;
    kmemcpy(&out_pkt->options[opt_idx], &client->lease.ip, 4);
    opt_idx += 4;

    /* Option 54: Server Identifier */
    if (client->lease.server_id != 0) {
        out_pkt->options[opt_idx++] = DHCP_OPT_SERVER_ID;
        out_pkt->options[opt_idx++] = 4;
        kmemcpy(&out_pkt->options[opt_idx], &client->lease.server_id, 4);
        opt_idx += 4;
    }

    /* Option 55: Parameter Request List */
    out_pkt->options[opt_idx++] = DHCP_OPT_PARAM_REQUEST_LIST;
    out_pkt->options[opt_idx++] = 3;
    out_pkt->options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    out_pkt->options[opt_idx++] = DHCP_OPT_ROUTER;
    out_pkt->options[opt_idx++] = DHCP_OPT_DNS_SERVERS;

    /* Option 255: End */
    out_pkt->options[opt_idx++] = DHCP_OPT_END;

    size_t total_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;
    if (total_len < 300) {
        total_len = 300;
    }

    client->state = DHCP_STATE_REQUESTING;
    client->requests_sent++;
    *out_len = total_len;
    spinlock_irqrestore(&client->lock, irq_flags);

    return EOK;
}

/* Construct DHCPRELEASE */
int dhcp_client_build_release(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len) {
    if (!client || !out_pkt || !out_len) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    const uint8_t* mac = client->dev ? client->dev->mac.addr : NULL;
    dhcp_init_base_header(out_pkt, DHCP_OP_BOOTREQUEST, client->xid, mac);
    out_pkt->ciaddr = client->lease.ip;
    out_pkt->flags = 0;

    size_t opt_idx = 0;

    /* Option 53: Message Type = DHCPRELEASE (7) */
    out_pkt->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    out_pkt->options[opt_idx++] = 1;
    out_pkt->options[opt_idx++] = DHCP_MSG_RELEASE;

    /* Option 54: Server Identifier */
    if (client->lease.server_id != 0) {
        out_pkt->options[opt_idx++] = DHCP_OPT_SERVER_ID;
        out_pkt->options[opt_idx++] = 4;
        kmemcpy(&out_pkt->options[opt_idx], &client->lease.server_id, 4);
        opt_idx += 4;
    }

    out_pkt->options[opt_idx++] = DHCP_OPT_END;

    size_t total_len = sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN + opt_idx;
    if (total_len < 300) {
        total_len = 300;
    }

    client->state = DHCP_STATE_INIT;
    client->lease.valid = false;
    client->releases_sent++;
    *out_len = total_len;
    spinlock_irqrestore(&client->lock, irq_flags);

    return EOK;
}

/* Inbound Option Scanner Helper */
static int dhcp_parse_options(const uint8_t* options, size_t opt_len, dhcp_lease_t* lease, uint8_t* out_msg_type) {
    size_t idx = 0;
    *out_msg_type = 0;

    while (idx < opt_len) {
        uint8_t opt = options[idx++];
        if (opt == DHCP_OPT_PAD) {
            continue;
        }
        if (opt == DHCP_OPT_END) {
            break;
        }
        if (idx >= opt_len) {
            return -EINVAL;
        }
        uint8_t len = options[idx++];
        if (idx + len > opt_len) {
            return -EINVAL;
        }

        switch (opt) {
            case DHCP_OPT_MESSAGE_TYPE:
                if (len >= 1) {
                    *out_msg_type = options[idx];
                }
                break;
            case DHCP_OPT_SUBNET_MASK:
                if (len >= 4) {
                    kmemcpy(&lease->netmask, &options[idx], 4);
                }
                break;
            case DHCP_OPT_ROUTER:
                if (len >= 4) {
                    kmemcpy(&lease->gateway, &options[idx], 4);
                }
                break;
            case DHCP_OPT_DNS_SERVERS:
                lease->dns_server_count = 0;
                for (size_t d = 0; d < len && lease->dns_server_count < DHCP_MAX_DNS_SERVERS; d += 4) {
                    if (d + 4 <= len) {
                        kmemcpy(&lease->dns_servers[lease->dns_server_count++], &options[idx + d], 4);
                    }
                }
                break;
            case DHCP_OPT_SERVER_ID:
                if (len >= 4) {
                    kmemcpy(&lease->server_id, &options[idx], 4);
                }
                break;
            case DHCP_OPT_LEASE_TIME:
                if (len >= 4) {
                    uint32_t raw_lease = 0;
                    kmemcpy(&raw_lease, &options[idx], 4);
                    lease->lease_time_secs = net_ntohl(raw_lease);
                }
                break;
            default:
                break;
        }
        idx += len;
    }
    return EOK;
}

/* Process Inbound DHCPOFFER */
int dhcp_client_process_offer(dhcp_client_t* client, const dhcp_packet_t* pkt, size_t len) {
    if (!client || !pkt ||
        len < sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN ||
        len > sizeof(dhcp_packet_t)) {
        return -EINVAL;
    }

    if (pkt->op != DHCP_OP_BOOTREPLY || net_ntohl(pkt->magic) != DHCP_MAGIC_COOKIE) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    if (net_ntohl(pkt->xid) != client->xid) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EINVAL;
    }

    dhcp_lease_t pending_lease;
    kmemset(&pending_lease, 0, sizeof(pending_lease));
    pending_lease.ip = pkt->yiaddr;

    uint8_t msg_type = 0;
    size_t opt_len = len - (sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN);
    int rc = dhcp_parse_options(pkt->options, opt_len, &pending_lease, &msg_type);
    if (rc != EOK || msg_type != DHCP_MSG_OFFER) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EINVAL;
    }

    client->lease = pending_lease;
    client->offers_received++;
    spinlock_irqrestore(&client->lock, irq_flags);

    return EOK;
}

/* Process Inbound DHCPACK / DHCPNAK */
int dhcp_client_process_ack(dhcp_client_t* client, const dhcp_packet_t* pkt, size_t len) {
    if (!client || !pkt ||
        len < sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN ||
        len > sizeof(dhcp_packet_t)) {
        return -EINVAL;
    }

    if (pkt->op != DHCP_OP_BOOTREPLY || net_ntohl(pkt->magic) != DHCP_MAGIC_COOKIE) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&client->lock);
    if (net_ntohl(pkt->xid) != client->xid) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EINVAL;
    }

    dhcp_lease_t ack_lease = client->lease;
    if (pkt->yiaddr != 0) {
        ack_lease.ip = pkt->yiaddr;
    }

    uint8_t msg_type = 0;
    size_t opt_len = len - (sizeof(dhcp_packet_t) - DHCP_OPTIONS_BUF_LEN);
    int rc = dhcp_parse_options(pkt->options, opt_len, &ack_lease, &msg_type);
    if (rc != EOK) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EINVAL;
    }

    if (msg_type == DHCP_MSG_NAK) {
        client->state = DHCP_STATE_INIT;
        client->lease.valid = false;
        client->naks_received++;
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EADDRNOTAVAIL;
    }

    if (msg_type != DHCP_MSG_ACK) {
        spinlock_irqrestore(&client->lock, irq_flags);
        return -EINVAL;
    }

    ack_lease.valid = true;
    ack_lease.acquired_timestamp_ms = timer_get_uptime_ms();
    client->lease = ack_lease;
    client->state = DHCP_STATE_BOUND;
    client->acks_received++;

    /* Apply IP Configuration to Network Device */
    if (client->dev) {
        net_device_set_ipv4(client->dev, ack_lease.ip, ack_lease.netmask, ack_lease.gateway);
        ipv4_route_add(ipv4_get_default_routing_table(),
                       ack_lease.ip & ack_lease.netmask,
                       ack_lease.netmask,
                       0,
                       client->dev,
                       10,
                       ROUTE_FLAG_UP);
        if (ack_lease.gateway != 0) {
            ipv4_route_add(ipv4_get_default_routing_table(),
                           0,
                           0,
                           ack_lease.gateway,
                           client->dev,
                           20,
                           ROUTE_FLAG_UP | ROUTE_FLAG_GATEWAY);
        }
    }

    /* Configure DNS Resolver Nameservers if available */
    if (ack_lease.dns_server_count > 0) {
        uint32_t p = ack_lease.dns_servers[0];
        uint32_t s = (ack_lease.dns_server_count > 1) ? ack_lease.dns_servers[1] : 0;
        dns_resolver_set_servers(dns_get_default_resolver(), p, s);
    }

    spinlock_irqrestore(&client->lock, irq_flags);
    return EOK;
}

/* Dispatch Generic Incoming Packet */
int dhcp_client_process_packet(dhcp_client_t* client, const void* buf, size_t len) {
    if (!client || !buf) {
        return -EINVAL;
    }
    const dhcp_packet_t* pkt = (const dhcp_packet_t*)buf;
    if (client->state == DHCP_STATE_SELECTING) {
        return dhcp_client_process_offer(client, pkt, len);
    } else if (client->state == DHCP_STATE_REQUESTING) {
        return dhcp_client_process_ack(client, pkt, len);
    }
    return -EINVAL;
}
