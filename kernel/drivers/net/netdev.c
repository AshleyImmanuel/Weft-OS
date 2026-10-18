#include "zefite/net/netdev.h"
#include "zefite/kstring.h"
#include "zefite/devmgr.h"

void net_pkt_init(net_pkt_t* pkt) {
    if (!pkt) {
        return;
    }
    kmemset(pkt, 0, sizeof(net_pkt_t));
    pkt->head = 0;
    pkt->tail = 0;
    pkt->length = 0;
    pkt->flags = NET_PKT_F_NONE;
}

int net_pkt_put_data(net_pkt_t* pkt, const void* data, size_t len) {
    if (!pkt || !data || len == 0) {
        return -EINVAL;
    }
    if (pkt->tail + len > NET_PKT_BUFFER_SIZE) {
        return -ENOBUFS;
    }
    kmemcpy(&pkt->data[pkt->tail], data, len);
    pkt->tail += (uint32_t)len;
    pkt->length += (uint32_t)len;
    return EOK;
}

int net_pkt_push_header(net_pkt_t* pkt, size_t header_len) {
    if (!pkt || header_len == 0) {
        return -EINVAL;
    }
    if (pkt->head >= header_len) {
        pkt->head -= (uint32_t)header_len;
        pkt->length += (uint32_t)header_len;
        return EOK;
    }
    if (pkt->tail + header_len <= NET_PKT_BUFFER_SIZE) {
        if (pkt->length > 0) {
            kmemmove(&pkt->data[header_len], &pkt->data[pkt->head], pkt->length);
        }
        pkt->head = 0;
        pkt->tail = (uint32_t)(header_len + pkt->length);
        pkt->length += (uint32_t)header_len;
        return EOK;
    }
    return -ENOBUFS;
}

int net_pkt_pull_header(net_pkt_t* pkt, size_t header_len) {
    if (!pkt || header_len == 0 || pkt->length < header_len) {
        return -EINVAL;
    }
    pkt->head += (uint32_t)header_len;
    pkt->length -= (uint32_t)header_len;
    if (pkt->length == 0) {
        pkt->head = 0;
        pkt->tail = 0;
    }
    return EOK;
}

void net_queue_init(net_queue_t* q) {
    if (!q) {
        return;
    }
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    spinlock_init(&q->lock);
}

int net_queue_push(net_queue_t* q, const void* frame, size_t len, uint32_t flags) {
    if (!q || !frame || len == 0 || len > NET_PKT_BUFFER_SIZE) {
        return -EINVAL;
    }

    spinlock_acquire(&q->lock);
    if (q->count >= NET_MAX_QUEUE_DEPTH) {
        spinlock_release(&q->lock);
        return -ENOBUFS;
    }

    net_pkt_t* pkt = &q->packets[q->tail];
    net_pkt_init(pkt);
    kmemcpy(pkt->data, frame, len);
    pkt->head = 0;
    pkt->tail = (uint32_t)len;
    pkt->length = (uint32_t)len;
    pkt->flags = flags;

    q->tail = (q->tail + 1) % NET_MAX_QUEUE_DEPTH;
    q->count++;
    spinlock_release(&q->lock);

    return EOK;
}

int net_queue_pop(net_queue_t* q, void* out_buf, size_t max_len, size_t* out_len) {
    if (!q || !out_buf || !out_len) {
        return -EINVAL;
    }

    *out_len = 0;
    spinlock_acquire(&q->lock);
    if (q->count == 0) {
        spinlock_release(&q->lock);
        return -ENODATA;
    }

    net_pkt_t* pkt = &q->packets[q->head];
    if (max_len < pkt->length) {
        spinlock_release(&q->lock);
        return -EMSGSIZE;
    }

    kmemcpy(out_buf, &pkt->data[pkt->head], pkt->length);
    *out_len = pkt->length;

    q->head = (q->head + 1) % NET_MAX_QUEUE_DEPTH;
    q->count--;
    spinlock_release(&q->lock);

    return EOK;
}

size_t net_queue_count(net_queue_t* q) {
    if (!q) {
        return 0;
    }
    spinlock_acquire(&q->lock);
    size_t cnt = q->count;
    spinlock_release(&q->lock);
    return cnt;
}

int net_device_init(net_device_t* dev, const char* name, const net_mac_addr_t* mac,
                    uint32_t mtu, uint32_t speed_mbps, uint32_t flags,
                    const net_device_ops_t* ops) {
    if (!dev || !name) {
        return -EINVAL;
    }

    kmemset(dev, 0, sizeof(net_device_t));

    dev->base.dev_id = DEVICE_ID_INVALID;
    dev->base.parent_id = DEVICE_ID_INVALID;
    kstrncpy(dev->base.name, name, DEVICE_NAME_MAX_LEN - 1);
    dev->base.name[DEVICE_NAME_MAX_LEN - 1] = '\0';
    dev->base.dev_class = DEV_CLASS_NET;
    dev->base.status = (flags & NET_FLAG_UP) ? DEV_STATUS_ONLINE : DEV_STATUS_OFFLINE;
    dev->base.flags = (flags & NET_FLAG_LOOPBACK) ? DEV_FLAG_VIRTUAL : DEV_FLAG_NONE;
    dev->base.refcount = 0;
    dev->base.ops = NULL;
    dev->base.driver_data = dev;

    if (mac) {
        kmemcpy(dev->mac.addr, mac->addr, NET_MAC_ADDR_LEN);
    }

    dev->mtu = (mtu > 0) ? mtu : NET_DEFAULT_MTU;
    dev->link_speed_mbps = speed_mbps;
    dev->net_flags = flags;
    dev->net_ops = ops;

    net_queue_init(&dev->rx_queue);
    net_queue_init(&dev->tx_queue);

    return EOK;
}

int net_mac_format(const net_mac_addr_t* mac, char* buf, size_t max_len) {
    if (!mac || !buf || max_len < 18) {
        return -EINVAL;
    }

    static const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    for (int i = 0; i < NET_MAC_ADDR_LEN; i++) {
        uint8_t byte = mac->addr[i];
        buf[pos++] = hex[(byte >> 4) & 0x0F];
        buf[pos++] = hex[byte & 0x0F];
        if (i < NET_MAC_ADDR_LEN - 1) {
            buf[pos++] = ':';
        }
    }
    buf[pos] = '\0';
    return EOK;
}

int net_device_set_ipv4(net_device_t* dev, uint32_t ip, uint32_t subnet, uint32_t gateway) {
    if (!dev) {
        return -EINVAL;
    }
    dev->ipv4_addr = ip;
    dev->ipv4_subnet = subnet;
    dev->ipv4_gateway = gateway;
    return EOK;
}

