#include "zefite/net/ipv4.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/drivers/loopback.h"
#include "zefite/device.h"
#include "zefite/kstring.h"

/* Static Global Default Routing Table and Protocol Registry */
static ipv4_route_table_t g_default_route_table;
static ipv4_registry_t    g_default_ipv4_registry;
static uint16_t           g_ipv4_id_counter = 1;

/* Count number of set bits in 32-bit netmask */
static inline uint32_t count_netmask_bits(uint32_t netmask) {
    uint32_t count = 0;
    while (netmask) {
        count += (netmask & 1U);
        netmask >>= 1;
    }
    return count;
}

/* RFC 1071 16-Bit One's Complement Internet Checksum */
uint16_t net_checksum(const void* buf, size_t len) {
    if (!buf || len == 0) {
        return 0xFFFFU;
    }

    const uint8_t* ptr = (const uint8_t*)buf;
    uint32_t sum = 0;

    while (len > 1) {
        uint16_t word = (uint16_t)(((uint16_t)ptr[0] << 8) | (uint16_t)ptr[1]);
        sum += word;
        ptr += 2;
        len -= 2;
    }

    if (len == 1) {
        uint16_t word = (uint16_t)((uint16_t)ptr[0] << 8);
        sum += word;
    }

    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }

    return (uint16_t)(~sum);
}

/* Compute IPv4 Header Checksum with checksum field treated as zero */
uint16_t ipv4_header_checksum(const ipv4_header_t* hdr) {
    if (!hdr) {
        return 0;
    }

    size_t hlen = ipv4_get_header_len(hdr);
    if (hlen < IPV4_MIN_HEADER_LEN || hlen > IPV4_MAX_HEADER_LEN) {
        hlen = IPV4_MIN_HEADER_LEN;
    }

    uint8_t copy[IPV4_MAX_HEADER_LEN];
    kmemcpy(copy, hdr, hlen);
    ipv4_header_t* tmp = (ipv4_header_t*)copy;
    tmp->checksum = 0;

    uint16_t csum = net_checksum(copy, hlen);
    return net_htons(csum);
}

/* Routing Table Management */
void ipv4_route_init(ipv4_route_table_t* table) {
    if (!table) {
        return;
    }
    kmemset(table, 0, sizeof(ipv4_route_table_t));
    spinlock_init(&table->lock);
}

void ipv4_route_clear(ipv4_route_table_t* table) {
    if (!table) {
        return;
    }
    spinlock_acquire(&table->lock);
    kmemset(table->entries, 0, sizeof(table->entries));
    table->count = 0;
    spinlock_release(&table->lock);
}

int ipv4_route_add(ipv4_route_table_t* table,
                   uint32_t dest_subnet,
                   uint32_t netmask,
                   uint32_t gateway,
                   net_device_t* dev,
                   uint32_t metric,
                   uint32_t flags) {
    if (!table || !dev) {
        return -EINVAL;
    }

    spinlock_acquire(&table->lock);

    /* Update existing route if matching dest_subnet and netmask */
    for (size_t i = 0; i < IPV4_MAX_ROUTES; i++) {
        if (table->entries[i].active &&
            table->entries[i].dest_subnet == dest_subnet &&
            table->entries[i].netmask == netmask) {
            table->entries[i].gateway = gateway;
            table->entries[i].dev = dev;
            table->entries[i].metric = metric;
            table->entries[i].flags = flags | ROUTE_FLAG_UP;
            spinlock_release(&table->lock);
            return EOK;
        }
    }

    /* Allocate free slot */
    for (size_t i = 0; i < IPV4_MAX_ROUTES; i++) {
        if (!table->entries[i].active) {
            table->entries[i].dest_subnet = dest_subnet;
            table->entries[i].netmask = netmask;
            table->entries[i].gateway = gateway;
            table->entries[i].dev = dev;
            table->entries[i].metric = metric;
            table->entries[i].flags = flags | ROUTE_FLAG_UP;
            table->entries[i].active = true;
            table->count++;
            spinlock_release(&table->lock);
            return EOK;
        }
    }

    spinlock_release(&table->lock);
    return -ENOSPC;
}

int ipv4_route_del(ipv4_route_table_t* table, uint32_t dest_subnet, uint32_t netmask) {
    if (!table) {
        return -EINVAL;
    }

    spinlock_acquire(&table->lock);
    for (size_t i = 0; i < IPV4_MAX_ROUTES; i++) {
        if (table->entries[i].active &&
            table->entries[i].dest_subnet == dest_subnet &&
            table->entries[i].netmask == netmask) {
            table->entries[i].active = false;
            table->entries[i].flags = 0;
            table->entries[i].dev = NULL;
            table->count--;
            spinlock_release(&table->lock);
            return EOK;
        }
    }

    spinlock_release(&table->lock);
    return -ENOENT;
}

int ipv4_route_lookup(ipv4_route_table_t* table, uint32_t dest_ip, ipv4_route_entry_t* out_route) {
    if (!table || !out_route) {
        return -EINVAL;
    }

    spinlock_acquire(&table->lock);
    table->lookups++;

    int best_idx = -1;
    uint32_t best_prefix_len = 0;
    uint32_t best_metric = 0xFFFFFFFFU;

    for (size_t i = 0; i < IPV4_MAX_ROUTES; i++) {
        ipv4_route_entry_t* r = &table->entries[i];
        if (!r->active || !(r->flags & ROUTE_FLAG_UP) || !r->dev) {
            continue;
        }

        if ((dest_ip & r->netmask) == (r->dest_subnet & r->netmask)) {
            uint32_t prefix_len = count_netmask_bits(r->netmask);
            if (best_idx == -1 ||
                prefix_len > best_prefix_len ||
                (prefix_len == best_prefix_len && r->metric < best_metric)) {
                best_idx = (int)i;
                best_prefix_len = prefix_len;
                best_metric = r->metric;
            }
        }
    }

    if (best_idx >= 0) {
        *out_route = table->entries[best_idx];
        table->hits++;
        spinlock_release(&table->lock);
        return EOK;
    }

    table->misses++;
    spinlock_release(&table->lock);
    return -ENETUNREACH;
}

/* Protocol Dispatch Registry */
void ipv4_registry_init(ipv4_registry_t* reg) {
    if (!reg) {
        return;
    }
    kmemset(reg, 0, sizeof(ipv4_registry_t));
    spinlock_init(&reg->lock);
}

int ipv4_register_handler(ipv4_registry_t* reg, uint8_t protocol, ipv4_rx_handler_fn handler) {
    if (!reg || !handler) {
        return -EINVAL;
    }

    spinlock_acquire(&reg->lock);
    for (size_t i = 0; i < IPV4_MAX_L4_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].protocol == protocol) {
            reg->handlers[i].handler = handler;
            spinlock_release(&reg->lock);
            return EOK;
        }
    }

    for (size_t i = 0; i < IPV4_MAX_L4_HANDLERS; i++) {
        if (!reg->handlers[i].active) {
            reg->handlers[i].protocol = protocol;
            reg->handlers[i].handler = handler;
            reg->handlers[i].active = true;
            reg->handler_count++;
            spinlock_release(&reg->lock);
            return EOK;
        }
    }

    spinlock_release(&reg->lock);
    return -ENOSPC;
}

int ipv4_unregister_handler(ipv4_registry_t* reg, uint8_t protocol) {
    if (!reg) {
        return -EINVAL;
    }

    spinlock_acquire(&reg->lock);
    for (size_t i = 0; i < IPV4_MAX_L4_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].protocol == protocol) {
            reg->handlers[i].active = false;
            reg->handlers[i].handler = NULL;
            reg->handler_count--;
            spinlock_release(&reg->lock);
            return EOK;
        }
    }

    spinlock_release(&reg->lock);
    return -ENOENT;
}

/* Packet Ingress Header Validation and Parsing */
int ipv4_parse_header(const void* packet,
                      size_t packet_len,
                      ipv4_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len) {
    if (!packet || packet_len < IPV4_MIN_HEADER_LEN) {
        return -EINVAL;
    }

    const ipv4_header_t* hdr = (const ipv4_header_t*)packet;

    /* 1. Version check */
    if (ipv4_get_version(hdr) != IPV4_VERSION) {
        return -EINVAL;
    }

    /* 2. IHL check */
    uint8_t ihl = ipv4_get_ihl(hdr);
    if (ihl < IPV4_MIN_IHL) {
        return -EINVAL;
    }

    size_t hdr_len = (size_t)(ihl * 4);
    if (hdr_len > packet_len) {
        return -EINVAL;
    }

    /* 3. Total Length check */
    uint16_t total_len = net_ntohs(hdr->total_len);
    if (total_len < hdr_len || total_len > packet_len) {
        return -EINVAL;
    }

    /* 4. Checksum verification */
    if (net_checksum(packet, hdr_len) != 0) {
        return -EINVAL;
    }

    if (out_hdr) {
        kmemcpy(out_hdr, hdr, sizeof(ipv4_header_t));
    }

    if (out_payload) {
        *out_payload = (const uint8_t*)packet + hdr_len;
    }

    if (out_payload_len) {
        *out_payload_len = (size_t)(total_len - hdr_len);
    }

    return EOK;
}

/* Ingress Packet Demultiplexing */
int ipv4_dispatch_packet(ipv4_registry_t* reg, net_device_t* dev, const void* ip_packet, size_t len) {
    if (!reg || !dev || !ip_packet || len < IPV4_MIN_HEADER_LEN) {
        return -EINVAL;
    }

    reg->rx_packets++;

    ipv4_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;

    int rc = ipv4_parse_header(ip_packet, len, &hdr, &payload, &payload_len);
    if (rc != EOK) {
        reg->dropped_packets++;
        return rc;
    }

    /* Drop if TTL is 0 */
    if (hdr.ttl == 0) {
        reg->dropped_packets++;
        return -EINVAL;
    }

    /* Drop fragmented packets explicitly: IPv4 reassembly is not supported */
    if (ipv4_is_fragment(&hdr)) {
        reg->dropped_packets++;
        return -EOPNOTSUPP;
    }

    /* Verify Destination IP Address */
    uint32_t dest = hdr.dest_ip;
    bool is_for_us = false;

    if (dest == dev->ipv4_addr) {
        is_for_us = true;
    } else if (dest == net_ipv4(127, 0, 0, 1) || (dest & 0x000000FFU) == 0x7FU) {
        is_for_us = true;
    } else if (dest == IPV4_ADDR_BROADCAST) {
        is_for_us = true;
    } else if (dev->ipv4_subnet != 0 && (dest == (dev->ipv4_addr | ~dev->ipv4_subnet))) {
        is_for_us = true;
    }

    if (!is_for_us) {
        reg->dropped_packets++;
        return -EADDRNOTAVAIL;
    }

    /* Look up registered L4 handler */
    ipv4_rx_handler_fn handler_fn = NULL;
    spinlock_acquire(&reg->lock);
    for (size_t i = 0; i < IPV4_MAX_L4_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].protocol == hdr.protocol) {
            handler_fn = reg->handlers[i].handler;
            break;
        }
    }
    spinlock_release(&reg->lock);

    if (!handler_fn) {
        reg->dropped_packets++;
        return -EPROTONOSUPPORT;
    }

    reg->dispatched_packets++;
    return handler_fn(dev, &hdr, payload, payload_len);
}

/* Packet Serialization */
int ipv4_build_packet(net_pkt_t* pkt,
                      uint32_t src_ip,
                      uint32_t dest_ip,
                      uint8_t proto,
                      uint8_t ttl,
                      const void* payload,
                      size_t payload_len) {
    if (!pkt || (!payload && payload_len > 0U)) {
        return -EINVAL;
    }

    if (payload_len > NET_PKT_BUFFER_SIZE - IPV4_MIN_HEADER_LEN) {
        return -EMSGSIZE;
    }
    size_t total_len = IPV4_MIN_HEADER_LEN + payload_len;

    kmemset(pkt->data, 0, total_len);
    ipv4_header_t* hdr = (ipv4_header_t*)pkt->data;

    ipv4_set_version_ihl(hdr, IPV4_VERSION, IPV4_MIN_IHL);
    hdr->tos = 0;
    hdr->total_len = net_htons((uint16_t)total_len);
    hdr->id = net_htons(g_ipv4_id_counter++);
    hdr->flags_frag = net_htons(IPV4_FLAG_DF);
    hdr->ttl = ttl ? ttl : IPV4_DEFAULT_TTL;
    hdr->protocol = proto;
    hdr->checksum = 0;
    hdr->src_ip = src_ip;
    hdr->dest_ip = dest_ip;

    hdr->checksum = ipv4_header_checksum(hdr);

    if (payload && payload_len > 0) {
        kmemcpy(pkt->data + IPV4_MIN_HEADER_LEN, payload, payload_len);
    }

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Outbound Packet Routing, Resolution, and Transmission */
int ipv4_send_packet(ipv4_route_table_t* route_table,
                     arp_table_t* arp_tbl,
                     uint32_t dest_ip,
                     uint8_t proto,
                     const void* payload,
                     size_t payload_len) {
    if (!route_table || dest_ip == 0) {
        return -EINVAL;
    }

    /* 1. Route lookup via Longest Prefix Match */
    ipv4_route_entry_t route;
    int rc = ipv4_route_lookup(route_table, dest_ip, &route);
    if (rc != EOK) {
        return rc;
    }

    net_device_t* dev = route.dev;
    if (!dev || !(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    /* 2. Source IP selection */
    uint32_t src_ip = dev->ipv4_addr;
    if (src_ip == 0) {
        if (dest_ip == net_ipv4(127, 0, 0, 1)) {
            src_ip = net_ipv4(127, 0, 0, 1);
        }
    }

    /* 3. Build IP Packet */
    net_pkt_t ip_pkt;
    rc = ipv4_build_packet(&ip_pkt, src_ip, dest_ip, proto, IPV4_DEFAULT_TTL, payload, payload_len);
    if (rc != EOK) {
        return rc;
    }

    /* 4. Determine Next Hop IP */
    uint32_t next_hop = (route.gateway != 0) ? route.gateway : dest_ip;

    /* 5. Device Transmission */
    if (!dev->net_ops || !dev->net_ops->transmit) {
        return -ENODEV;
    }

    if (dev->net_flags & NET_FLAG_LOOPBACK) {
        /* Loopback encapsulation */
        net_pkt_t eth_frame;
        rc = eth_encapsulate(&eth_frame, dev->mac.addr, dev->mac.addr, ETHERTYPE_IPV4, ip_pkt.data, ip_pkt.length);
        if (rc != EOK) {
            return rc;
        }
        return dev->net_ops->transmit(dev, eth_frame.data, eth_frame.length);
    } else {
        /* Standard Ethernet interface requires MAC resolution */
        uint8_t dest_mac[ETH_ALEN];
        if (dest_ip == IPV4_ADDR_BROADCAST) {
            kmemset(dest_mac, 0xFF, ETH_ALEN);
        } else {
            if (!arp_tbl) {
                arp_tbl = arp_get_default_table();
            }
            rc = arp_table_lookup(arp_tbl, next_hop, dest_mac);
            if (rc != EOK) {
                /* Trigger broadcast ARP request if possible */
                net_pkt_t arp_pkt;
                if (arp_build_request(&arp_pkt, dev->mac.addr, dev->ipv4_addr, next_hop) == EOK) {
                    dev->net_ops->transmit(dev, arp_pkt.data, arp_pkt.length);
                }
                return -EHOSTUNREACH;
            }
        }

        net_pkt_t eth_frame;
        rc = eth_encapsulate(&eth_frame, dest_mac, dev->mac.addr, ETHERTYPE_IPV4, ip_pkt.data, ip_pkt.length);
        if (rc != EOK) {
            return rc;
        }
        return dev->net_ops->transmit(dev, eth_frame.data, eth_frame.length);
    }
}

/* Layer 2 Protocol Demux Handler */
int ipv4_rx_handler(net_device_t* dev,
                    const eth_header_t* eth_hdr,
                    const void* payload,
                    size_t len) {
    (void)eth_hdr;
    return ipv4_dispatch_packet(&g_default_ipv4_registry, dev, payload, len);
}

/* Subsystem Lifecycle and Singletons */
void ipv4_init(void) {
    ipv4_route_init(&g_default_route_table);
    ipv4_registry_init(&g_default_ipv4_registry);

    /* Register with default Ethernet registry */
    eth_register_handler(eth_get_default_registry(), ETHERTYPE_IPV4, ipv4_rx_handler);

    /* Automatically add loopback route if lo0 device is present */
    device_t* lo_dev = device_lookup_by_name(LOOPBACK_DEVICE_NAME);
    if (lo_dev && lo_dev->dev_class == DEV_CLASS_NET) {
        net_device_t* net_dev = (net_device_t*)lo_dev;
        ipv4_route_add(&g_default_route_table,
                       0x0000007FU,  /* 127.0.0.0 */
                       0x000000FFU,  /* 255.0.0.0 */
                       0,
                       net_dev,
                       1,
                       ROUTE_FLAG_UP | ROUTE_FLAG_STATIC);
    }
}

ipv4_route_table_t* ipv4_get_default_routing_table(void) {
    return &g_default_route_table;
}

ipv4_registry_t* ipv4_get_default_registry(void) {
    return &g_default_ipv4_registry;
}
