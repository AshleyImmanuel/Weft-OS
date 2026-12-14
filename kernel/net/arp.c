#include "zefite/net/arp.h"
#include "zefite/net/ethernet.h"
#include "zefite/kstring.h"

/* Static Global Default ARP Cache Table */
static arp_table_t g_default_arp_table;
static uint64_t   g_arp_update_clock = 0;

void arp_table_init(arp_table_t* table) {
    if (!table) {
        return;
    }
    kmemset(table, 0, sizeof(arp_table_t));
    spinlock_init(&table->lock);
}

void arp_table_clear(arp_table_t* table) {
    if (!table) {
        return;
    }
    uint64_t irq_flags = spinlock_irqsave(&table->lock);
    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        table->entries[i].state = ARP_STATE_FREE;
        table->entries[i].ip = 0;
        table->entries[i].ttl_seconds = 0;
        table->entries[i].last_updated = 0;
        kmemset(table->entries[i].mac, 0, ETH_ALEN);
    }
    table->count = 0;
    spinlock_irqrestore(&table->lock, irq_flags);
}

int arp_table_lookup(arp_table_t* table, uint32_t ip, uint8_t* out_mac) {
    if (!table || ip == 0) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&table->lock);
    table->lookups++;

    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state != ARP_STATE_FREE && table->entries[i].ip == ip) {
            table->hits++;
            if (out_mac) {
                kmemcpy(out_mac, table->entries[i].mac, ETH_ALEN);
            }
            spinlock_irqrestore(&table->lock, irq_flags);
            return EOK;
        }
    }

    table->misses++;
    spinlock_irqrestore(&table->lock, irq_flags);
    return -ENOENT;
}

int arp_table_insert(arp_table_t* table, uint32_t ip, const uint8_t* mac, bool is_static, uint32_t ttl_sec) {
    if (!table || !mac || ip == 0) {
        return -EINVAL;
    }

    /* Reject broadcast, multicast, or all-zero hardware addresses */
    if (eth_is_broadcast(mac) || eth_is_multicast(mac) || eth_is_zero(mac)) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&table->lock);
    g_arp_update_clock++;

    /* 1. Update existing entry if present */
    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state != ARP_STATE_FREE && table->entries[i].ip == ip) {
            /* Guard static entries against dynamic overwrite */
            if (table->entries[i].state == ARP_STATE_STATIC && !is_static) {
                spinlock_irqrestore(&table->lock, irq_flags);
                return EOK;
            }

            kmemcpy(table->entries[i].mac, mac, ETH_ALEN);
            table->entries[i].state = is_static ? ARP_STATE_STATIC : ARP_STATE_RESOLVED;
            table->entries[i].ttl_seconds = ttl_sec;
            table->entries[i].last_updated = g_arp_update_clock;
            spinlock_irqrestore(&table->lock, irq_flags);
            return EOK;
        }
    }

    /* 2. Locate first available free slot */
    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state == ARP_STATE_FREE) {
            table->entries[i].ip = ip;
            kmemcpy(table->entries[i].mac, mac, ETH_ALEN);
            table->entries[i].state = is_static ? ARP_STATE_STATIC : ARP_STATE_RESOLVED;
            table->entries[i].ttl_seconds = ttl_sec;
            table->entries[i].last_updated = g_arp_update_clock;
            table->count++;
            spinlock_irqrestore(&table->lock, irq_flags);
            return EOK;
        }
    }

    /* 3. Table capacity reached: evict dynamic entry with lowest remaining TTL */
    int victim_idx = -1;
    uint32_t lowest_ttl = 0xFFFFFFFFU;

    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state == ARP_STATE_RESOLVED) {
            if (table->entries[i].ttl_seconds < lowest_ttl) {
                lowest_ttl = table->entries[i].ttl_seconds;
                victim_idx = (int)i;
            }
        }
    }

    if (victim_idx < 0) {
        /* All 64 entries are static: cannot evict */
        spinlock_irqrestore(&table->lock, irq_flags);
        return -ENOSPC;
    }

    table->entries[victim_idx].ip = ip;
    kmemcpy(table->entries[victim_idx].mac, mac, ETH_ALEN);
    table->entries[victim_idx].state = is_static ? ARP_STATE_STATIC : ARP_STATE_RESOLVED;
    table->entries[victim_idx].ttl_seconds = ttl_sec;
    table->entries[victim_idx].last_updated = g_arp_update_clock;
    table->evictions++;

    spinlock_irqrestore(&table->lock, irq_flags);
    return EOK;
}

int arp_table_delete(arp_table_t* table, uint32_t ip) {
    if (!table || ip == 0) {
        return -EINVAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&table->lock);
    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state != ARP_STATE_FREE && table->entries[i].ip == ip) {
            table->entries[i].state = ARP_STATE_FREE;
            table->entries[i].ip = 0;
            table->entries[i].ttl_seconds = 0;
            table->entries[i].last_updated = 0;
            kmemset(table->entries[i].mac, 0, ETH_ALEN);
            table->count--;
            spinlock_irqrestore(&table->lock, irq_flags);
            return EOK;
        }
    }

    spinlock_irqrestore(&table->lock, irq_flags);
    return -ENOENT;
}

size_t arp_table_age(arp_table_t* table, uint32_t delta_seconds) {
    if (!table || delta_seconds == 0) {
        return 0;
    }

    size_t expired_count = 0;
    uint64_t irq_flags = spinlock_irqsave(&table->lock);

    for (size_t i = 0; i < ARP_TABLE_CAPACITY; i++) {
        if (table->entries[i].state == ARP_STATE_RESOLVED) {
            if (table->entries[i].ttl_seconds <= delta_seconds) {
                table->entries[i].state = ARP_STATE_FREE;
                table->entries[i].ip = 0;
                table->entries[i].ttl_seconds = 0;
                table->entries[i].last_updated = 0;
                kmemset(table->entries[i].mac, 0, ETH_ALEN);
                table->count--;
                expired_count++;
            } else {
                table->entries[i].ttl_seconds -= delta_seconds;
            }
        }
    }

    spinlock_irqrestore(&table->lock, irq_flags);
    return expired_count;
}

int arp_build_request(net_pkt_t* pkt,
                      const uint8_t* sender_mac,
                      uint32_t sender_ip,
                      uint32_t target_ip) {
    if (!pkt || !sender_mac || sender_ip == 0 || target_ip == 0) {
        return -EINVAL;
    }

    arp_header_t arp;
    arp.htype = net_htons(ARP_HTYPE_ETHERNET);
    arp.ptype = net_htons(ARP_PTYPE_IPV4);
    arp.hlen = ARP_HLEN_ETHERNET;
    arp.plen = ARP_PLEN_IPV4;
    arp.opcode = net_htons(ARP_OP_REQUEST);

    kmemcpy(arp.sender_mac, sender_mac, ETH_ALEN);
    arp.sender_ip = sender_ip;
    kmemset(arp.target_mac, 0x00, ETH_ALEN);
    arp.target_ip = target_ip;

    static const uint8_t bcast_mac[ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

    return eth_encapsulate(pkt,
                           bcast_mac,
                           sender_mac,
                           ETHERTYPE_ARP,
                           &arp,
                           sizeof(arp_header_t));
}

int arp_build_reply(net_pkt_t* pkt,
                    const uint8_t* sender_mac,
                    uint32_t sender_ip,
                    const uint8_t* target_mac,
                    uint32_t target_ip) {
    if (!pkt || !sender_mac || !target_mac || sender_ip == 0 || target_ip == 0) {
        return -EINVAL;
    }

    arp_header_t arp;
    arp.htype = net_htons(ARP_HTYPE_ETHERNET);
    arp.ptype = net_htons(ARP_PTYPE_IPV4);
    arp.hlen = ARP_HLEN_ETHERNET;
    arp.plen = ARP_PLEN_IPV4;
    arp.opcode = net_htons(ARP_OP_REPLY);

    kmemcpy(arp.sender_mac, sender_mac, ETH_ALEN);
    arp.sender_ip = sender_ip;
    kmemcpy(arp.target_mac, target_mac, ETH_ALEN);
    arp.target_ip = target_ip;

    return eth_encapsulate(pkt,
                           target_mac,
                           sender_mac,
                           ETHERTYPE_ARP,
                           &arp,
                           sizeof(arp_header_t));
}

int arp_process_packet(net_device_t* dev,
                       const void* payload,
                       size_t len,
                       arp_table_t* table,
                       uint32_t local_ip) {
    if (!payload || len < sizeof(arp_header_t)) {
        return -EINVAL;
    }

    const arp_header_t* arp = (const arp_header_t*)payload;

    /* Validate protocol encapsulation and address lengths */
    if (net_ntohs(arp->htype) != ARP_HTYPE_ETHERNET ||
        net_ntohs(arp->ptype) != ARP_PTYPE_IPV4) {
        return -EPROTONOSUPPORT;
    }

    if (arp->hlen != ARP_HLEN_ETHERNET || arp->plen != ARP_PLEN_IPV4) {
        return -EINVAL;
    }

    /* Reject non-unicast sender hardware addresses */
    if (eth_is_broadcast(arp->sender_mac) ||
        eth_is_multicast(arp->sender_mac) ||
        eth_is_zero(arp->sender_mac)) {
        return -EINVAL;
    }

    /* Learn sender mapping if sender IP is valid */
    if (table && arp->sender_ip != 0) {
        arp_table_insert(table, arp->sender_ip, arp->sender_mac, false, ARP_DEFAULT_TTL);
    }

    uint16_t op = net_ntohs(arp->opcode);

    if (op == ARP_OP_REQUEST) {
        /* Determine local target IP address */
        uint32_t my_ip = local_ip;
        if (my_ip == 0 && dev) {
            my_ip = dev->ipv4_addr;
        }

        /* Check if the request is targeted at our address */
        if (my_ip != 0 && arp->target_ip == my_ip) {
            if (dev && dev->net_ops && dev->net_ops->transmit) {
                net_pkt_t reply_pkt;
                net_pkt_init(&reply_pkt);

                int rc = arp_build_reply(&reply_pkt,
                                         dev->mac.addr,
                                         my_ip,
                                         arp->sender_mac,
                                         arp->sender_ip);
                if (rc == EOK) {
                    dev->net_ops->transmit(dev, reply_pkt.data, reply_pkt.length);
                }
            }
            return EOK;
        }

        /* Request was for another host; sender learned above */
        return EOK;
    } else if (op == ARP_OP_REPLY) {
        /* Reply processed and learned into cache table */
        return EOK;
    }

    return -EOPNOTSUPP;
}

int arp_rx_handler(net_device_t* dev,
                   const eth_header_t* hdr,
                   const void* payload,
                   size_t len) {
    (void)hdr;
    if (!dev || !payload) {
        return -EINVAL;
    }

    return arp_process_packet(dev, payload, len, arp_get_default_table(), dev->ipv4_addr);
}

void arp_init(void) {
    arp_table_init(&g_default_arp_table);
    eth_register_handler(eth_get_default_registry(), ETHERTYPE_ARP, arp_rx_handler);
}

arp_table_t* arp_get_default_table(void) {
    return &g_default_arp_table;
}
