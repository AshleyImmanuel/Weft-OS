#include "zefite/net/ethernet.h"
#include "zefite/kstring.h"

bool eth_addr_equal(const uint8_t* a, const uint8_t* b) {
    if (!a || !b) {
        return false;
    }
    return kmemcmp(a, b, ETH_ALEN) == 0;
}

bool eth_is_broadcast(const uint8_t* mac) {
    if (!mac) {
        return false;
    }
    for (int i = 0; i < ETH_ALEN; i++) {
        if (mac[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

bool eth_is_multicast(const uint8_t* mac) {
    if (!mac) {
        return false;
    }
    /* Bit 0 of the first octet indicates multicast; broadcast is excluded */
    return (mac[0] & 0x01) != 0 && !eth_is_broadcast(mac);
}

bool eth_is_unicast(const uint8_t* mac) {
    if (!mac) {
        return false;
    }
    return (mac[0] & 0x01) == 0 && !eth_is_zero(mac);
}

bool eth_is_zero(const uint8_t* mac) {
    if (!mac) {
        return false;
    }
    for (int i = 0; i < ETH_ALEN; i++) {
        if (mac[i] != 0x00) {
            return false;
        }
    }
    return true;
}

bool eth_should_accept(const net_device_t* dev, const uint8_t* dest_mac) {
    if (!dev || !dest_mac) {
        return false;
    }

    /* 1. Promiscuous mode accepts all traffic */
    if (dev->net_flags & NET_FLAG_PROMISC) {
        return true;
    }

    /* 2. Broadcast packets */
    if (eth_is_broadcast(dest_mac)) {
        return true;
    }

    /* 3. Multicast packets */
    if (eth_is_multicast(dest_mac)) {
        return true;
    }

    /* 4. Directed unicast matching local MAC */
    if (eth_addr_equal(dev->mac.addr, dest_mac)) {
        return true;
    }

    /* 5. Loopback interfaces accept all packets destined to themselves */
    if ((dev->net_flags & NET_FLAG_LOOPBACK) && eth_is_zero(dest_mac)) {
        return true;
    }

    return false;
}

int eth_encapsulate(net_pkt_t* pkt,
                    const uint8_t* dest_mac,
                    const uint8_t* src_mac,
                    uint16_t ethertype,
                    const void* payload,
                    size_t payload_len) {
    if (!pkt || !dest_mac || !src_mac || !payload || payload_len == 0) {
        return -EINVAL;
    }

    if (payload_len > ETH_MAX_PAYLOAD) {
        return -EMSGSIZE;
    }

    net_pkt_init(pkt);

    /* Enforce IEEE 802.3 minimum payload constraint (46 bytes) */
    size_t pad = (payload_len < ETH_MIN_PAYLOAD) ? (ETH_MIN_PAYLOAD - payload_len) : 0;
    size_t total_len = ETH_HLEN + payload_len + pad;

    if (total_len > NET_PKT_BUFFER_SIZE) {
        return -ENOBUFS;
    }

    /* Serialize Ethernet II Header (14 bytes) */
    kmemcpy(&pkt->data[0], dest_mac, ETH_ALEN);
    kmemcpy(&pkt->data[ETH_ALEN], src_mac, ETH_ALEN);
    uint16_t net_type = net_htons(ethertype);
    kmemcpy(&pkt->data[ETH_ALEN * 2], &net_type, sizeof(uint16_t));

    /* Serialize Payload */
    kmemcpy(&pkt->data[ETH_HLEN], payload, payload_len);

    /* Zero-fill runt padding if necessary */
    if (pad > 0) {
        kmemset(&pkt->data[ETH_HLEN + payload_len], 0, pad);
    }

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;

    if (eth_is_broadcast(dest_mac)) {
        pkt->flags |= NET_PKT_F_BROADCAST;
    } else if (eth_is_multicast(dest_mac)) {
        pkt->flags |= NET_PKT_F_MULTICAST;
    }

    return EOK;
}

int eth_parse_header(const void* frame,
                     size_t frame_len,
                     eth_header_t* out_hdr,
                     const void** out_payload,
                     size_t* out_payload_len) {
    if (!frame || frame_len < ETH_HLEN || !out_hdr) {
        return -EINVAL;
    }

    const uint8_t* raw = (const uint8_t*)frame;

    kmemcpy(out_hdr->dest, raw, ETH_ALEN);
    kmemcpy(out_hdr->src, raw + ETH_ALEN, ETH_ALEN);

    uint16_t net_type = 0;
    kmemcpy(&net_type, raw + (ETH_ALEN * 2), sizeof(uint16_t));
    out_hdr->ethertype = net_ntohs(net_type);

    if (out_payload) {
        *out_payload = raw + ETH_HLEN;
    }

    if (out_payload_len) {
        *out_payload_len = frame_len - ETH_HLEN;
    }

    return EOK;
}

void eth_registry_init(eth_registry_t* reg) {
    if (!reg) {
        return;
    }

    kmemset(reg, 0, sizeof(eth_registry_t));
    spinlock_init(&reg->lock);
}

void eth_registry_reset(eth_registry_t* reg) {
    if (!reg) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);
    kmemset(reg->handlers, 0, sizeof(reg->handlers));
    reg->handler_count = 0;
    reg->total_frames_received = 0;
    reg->total_frames_dispatched = 0;
    reg->total_frames_dropped = 0;
    spinlock_irqrestore(&reg->lock, flags);
}

int eth_register_handler(eth_registry_t* reg, uint16_t ethertype, eth_rx_handler_fn handler) {
    if (!reg || !handler) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);

    /* Check if already registered */
    for (size_t i = 0; i < ETH_MAX_PROTOCOL_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].ethertype == ethertype) {
            reg->handlers[i].handler = handler;
            spinlock_irqrestore(&reg->lock, flags);
            return EOK;
        }
    }

    /* Find empty slot */
    for (size_t i = 0; i < ETH_MAX_PROTOCOL_HANDLERS; i++) {
        if (!reg->handlers[i].active) {
            reg->handlers[i].ethertype = ethertype;
            reg->handlers[i].handler = handler;
            reg->handlers[i].active = true;
            reg->handler_count++;
            spinlock_irqrestore(&reg->lock, flags);
            return EOK;
        }
    }

    spinlock_irqrestore(&reg->lock, flags);
    return -ENOBUFS; /* Maximum protocol handler capacity reached */
}

int eth_unregister_handler(eth_registry_t* reg, uint16_t ethertype) {
    if (!reg) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);

    for (size_t i = 0; i < ETH_MAX_PROTOCOL_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].ethertype == ethertype) {
            reg->handlers[i].active = false;
            reg->handlers[i].handler = NULL;
            if (reg->handler_count > 0) {
                reg->handler_count--;
            }
            spinlock_irqrestore(&reg->lock, flags);
            return EOK;
        }
    }

    spinlock_irqrestore(&reg->lock, flags);
    return -ENOENT;
}

int eth_dispatch_frame(eth_registry_t* reg, net_device_t* dev, const void* frame, size_t frame_len) {
    if (!reg || !dev || !frame || frame_len < ETH_HLEN) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);
    reg->total_frames_received++;
    spinlock_irqrestore(&reg->lock, flags);

    eth_header_t hdr;
    const void* payload = NULL;
    size_t payload_len = 0;

    int rc = eth_parse_header(frame, frame_len, &hdr, &payload, &payload_len);
    if (rc != EOK) {
        flags = spinlock_irqsave(&reg->lock);
        reg->total_frames_dropped++;
        spinlock_irqrestore(&reg->lock, flags);
        return rc;
    }

    /* Destination MAC Filtering */
    if (!eth_should_accept(dev, hdr.dest)) {
        flags = spinlock_irqsave(&reg->lock);
        reg->total_frames_dropped++;
        spinlock_irqrestore(&reg->lock, flags);
        return -EADDRNOTAVAIL;
    }

    /* Locate registered protocol handler */
    eth_rx_handler_fn target_handler = NULL;

    flags = spinlock_irqsave(&reg->lock);
    for (size_t i = 0; i < ETH_MAX_PROTOCOL_HANDLERS; i++) {
        if (reg->handlers[i].active && reg->handlers[i].ethertype == hdr.ethertype) {
            target_handler = reg->handlers[i].handler;
            break;
        }
    }
    spinlock_irqrestore(&reg->lock, flags);

    if (!target_handler) {
        flags = spinlock_irqsave(&reg->lock);
        reg->total_frames_dropped++;
        spinlock_irqrestore(&reg->lock, flags);
        return -EPROTONOSUPPORT;
    }

    /* Invoke protocol handler outside the spinlock */
    rc = target_handler(dev, &hdr, payload, payload_len);

    flags = spinlock_irqsave(&reg->lock);
    if (rc == EOK) {
        reg->total_frames_dispatched++;
    } else {
        reg->total_frames_dropped++;
    }
    spinlock_irqrestore(&reg->lock, flags);

    return rc;
}

static eth_registry_t g_default_registry;
static bool g_default_registry_initialized = false;

eth_registry_t* eth_get_default_registry(void) {
    if (!g_default_registry_initialized) {
        eth_registry_init(&g_default_registry);
        g_default_registry_initialized = true;
    }
    return &g_default_registry;
}
