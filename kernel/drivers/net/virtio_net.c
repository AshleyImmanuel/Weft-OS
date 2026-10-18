#include "zefite/drivers/virtio_net.h"
#include "zefite/kstring.h"
#include "zefite/device.h"
#include "zefite/errno.h"

static void virtqueue_init(virtqueue_t *vq, bool is_rx) {
    if (!vq) {
        return;
    }
    kmemset(vq, 0, sizeof(virtqueue_t));
    vq->size = VIRTIO_NET_QUEUE_SIZE;
    vq->last_used_idx = 0;
    vq->free_head = 0;
    vq->num_free = VIRTIO_NET_QUEUE_SIZE;
    spinlock_init(&vq->lock);

    for (uint16_t i = 0; i < VIRTIO_NET_QUEUE_SIZE; i++) {
        vq->desc[i].next = (uint16_t)((i + 1) % VIRTIO_NET_QUEUE_SIZE);
        vq->desc[i].addr = (uint64_t)vq->buffers[i];
        vq->desc[i].len = sizeof(vq->buffers[i]);
        if (is_rx) {
            vq->desc[i].flags = VRING_DESC_F_WRITE;
            vq->avail.ring[i] = i;
        } else {
            vq->desc[i].flags = 0;
        }
    }

    if (is_rx) {
        vq->avail.idx = VIRTIO_NET_QUEUE_SIZE;
        vq->num_free = 0;
    } else {
        vq->avail.idx = 0;
        vq->num_free = VIRTIO_NET_QUEUE_SIZE;
    }
}

int virtio_net_transmit(struct net_device *dev, const void *frame, size_t length) {
    if (!dev || !frame || length == 0) {
        return -EINVAL;
    }

    if (length > dev->mtu && length > VIRTIO_NET_MAX_FRAME) {
        return -EMSGSIZE;
    }

    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    virtio_net_device_t *vdev = (virtio_net_device_t *)dev;
    virtqueue_t *tx_vq = &vdev->tx_vq;

    spinlock_acquire(&tx_vq->lock);

    if (tx_vq->num_free == 0) {
        dev->stats.tx_dropped++;
        spinlock_release(&tx_vq->lock);
        return -ENOBUFS;
    }

    uint16_t desc_idx = tx_vq->free_head;
    tx_vq->free_head = tx_vq->desc[desc_idx].next;
    tx_vq->num_free--;

    /* Prepend VirtIO Network Header */
    virtio_net_hdr_t *hdr = (virtio_net_hdr_t *)tx_vq->buffers[desc_idx];
    kmemset(hdr, 0, sizeof(virtio_net_hdr_t));
    kmemcpy(tx_vq->buffers[desc_idx] + sizeof(virtio_net_hdr_t), frame, length);

    tx_vq->desc[desc_idx].addr = (uint64_t)tx_vq->buffers[desc_idx];
    tx_vq->desc[desc_idx].len = (uint32_t)(sizeof(virtio_net_hdr_t) + length);
    tx_vq->desc[desc_idx].flags = 0;

    uint16_t avail_slot = (uint16_t)(tx_vq->avail.idx % VIRTIO_NET_QUEUE_SIZE);
    tx_vq->avail.ring[avail_slot] = desc_idx;
    tx_vq->avail.idx++;

    dev->stats.tx_packets++;
    dev->stats.tx_bytes += length;

    spinlock_release(&tx_vq->lock);
    return EOK;
}

int virtio_net_poll_rx(virtio_net_device_t *vdev) {
    if (!vdev) {
        return -EINVAL;
    }

    virtqueue_t *rx_vq = &vdev->rx_vq;
    spinlock_acquire(&rx_vq->lock);

    while (rx_vq->last_used_idx != rx_vq->used.idx) {
        uint16_t used_slot = (uint16_t)(rx_vq->last_used_idx % VIRTIO_NET_QUEUE_SIZE);
        uint16_t desc_idx = (uint16_t)rx_vq->used.ring[used_slot].id;
        uint32_t total_len = rx_vq->used.ring[used_slot].len;

        if (desc_idx < VIRTIO_NET_QUEUE_SIZE && total_len > sizeof(virtio_net_hdr_t)) {
            size_t frame_len = total_len - sizeof(virtio_net_hdr_t);
            const uint8_t *frame_data = rx_vq->buffers[desc_idx] + sizeof(virtio_net_hdr_t);

            int rc = net_queue_push(&vdev->base.rx_queue, frame_data, frame_len, NET_PKT_F_NONE);
            if (rc == EOK) {
                vdev->base.stats.rx_packets++;
                vdev->base.stats.rx_bytes += frame_len;
            } else {
                vdev->base.stats.rx_dropped++;
            }
        }

        /* Recycle descriptor back into available ring for subsequent receptions */
        uint16_t avail_slot = (uint16_t)(rx_vq->avail.idx % VIRTIO_NET_QUEUE_SIZE);
        rx_vq->avail.ring[avail_slot] = desc_idx;
        rx_vq->avail.idx++;

        rx_vq->last_used_idx++;
    }

    spinlock_release(&rx_vq->lock);
    return EOK;
}

int virtio_net_receive(struct net_device *dev, void *buf, size_t max_len, size_t *actual_len) {
    if (!dev || !buf || !actual_len) {
        return -EINVAL;
    }

    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    virtio_net_device_t *vdev = (virtio_net_device_t *)dev;

    /* Process any pending frames from the virtqueue */
    virtio_net_poll_rx(vdev);

    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

int virtio_net_set_link_state(struct net_device *dev, bool up) {
    if (!dev) {
        return -EINVAL;
    }

    if (up) {
        dev->net_flags |= NET_FLAG_UP;
        dev->base.status = DEV_STATUS_ONLINE;
    } else {
        dev->net_flags &= ~NET_FLAG_UP;
        dev->base.status = DEV_STATUS_OFFLINE;
    }

    return EOK;
}

int virtio_net_get_stats(struct net_device *dev, net_stats_t *stats_out) {
    if (!dev || !stats_out) {
        return -EINVAL;
    }

    *stats_out = dev->stats;
    return EOK;
}

static const net_device_ops_t g_virtio_net_ops = {
    .transmit = virtio_net_transmit,
    .receive = virtio_net_receive,
    .set_link_state = virtio_net_set_link_state,
    .get_stats = virtio_net_get_stats,
};

const net_device_ops_t *virtio_net_get_ops(void) {
    return &g_virtio_net_ops;
}

int virtio_net_reset(virtio_net_device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }

    dev->status = 0;
    virtqueue_init(&dev->rx_vq, true);
    virtqueue_init(&dev->tx_vq, false);
    return EOK;
}

int virtio_net_init(virtio_net_device_t *dev, const net_mac_addr_t *mac) {
    if (!dev) {
        return -EINVAL;
    }

    kmemset(dev, 0, sizeof(virtio_net_device_t));

    /* 1. Device Handshake (OASIS VirtIO 1.2 section 3.1.1) */
    dev->status = VIRTIO_STATUS_ACKNOWLEDGE;
    dev->status |= VIRTIO_STATUS_DRIVER;

    /* 2. Feature Negotiation */
    dev->features = VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS;
    dev->status |= VIRTIO_STATUS_FEATURES_OK;

    /* 3. Virtqueue Ring Initialization */
    virtqueue_init(&dev->rx_vq, true);
    virtqueue_init(&dev->tx_vq, false);

    /* 4. MAC Address Setup */
    net_mac_addr_t dev_mac;
    if (mac) {
        dev_mac = *mac;
    } else {
        /* Standard QEMU default MAC */
        dev_mac.addr[0] = 0x52;
        dev_mac.addr[1] = 0x54;
        dev_mac.addr[2] = 0x00;
        dev_mac.addr[3] = 0x12;
        dev_mac.addr[4] = 0x34;
        dev_mac.addr[5] = 0x56;
    }

    /* 5. Initialize base network device descriptor */
    int rc = net_device_init(&dev->base,
                             VIRTIO_NET_DEVICE_NAME,
                             &dev_mac,
                             VIRTIO_NET_MTU,
                             VIRTIO_NET_SPEED_MBPS,
                             NET_FLAG_UP,
                             &g_virtio_net_ops);
    if (rc != EOK) {
        dev->status = VIRTIO_STATUS_FAILED;
        return rc;
    }

    dev->base.base.status = DEV_STATUS_ONLINE;
    dev->status |= VIRTIO_STATUS_DRIVER_OK;
    dev->initialized = true;

    /* 6. Register into unified system device manager */
    return device_register(&dev->base.base);
}

/* Simulation / Test Injection Hooks */

int virtio_net_inject_rx_packet(virtio_net_device_t *dev, const void *frame, size_t len) {
    if (!dev || !frame || len == 0 || len > VIRTIO_NET_MAX_FRAME) {
        return -EINVAL;
    }

    virtqueue_t *rx_vq = &dev->rx_vq;
    spinlock_acquire(&rx_vq->lock);

    /* Check if guest driver has posted available receive buffers */
    if (rx_vq->avail.idx == rx_vq->used.idx) {
        spinlock_release(&rx_vq->lock);
        return -ENOBUFS;
    }

    uint16_t avail_slot = (uint16_t)(rx_vq->used.idx % VIRTIO_NET_QUEUE_SIZE);
    uint16_t desc_idx = rx_vq->avail.ring[avail_slot];

    if (desc_idx >= VIRTIO_NET_QUEUE_SIZE) {
        spinlock_release(&rx_vq->lock);
        return -EFAULT;
    }

    /* Write VirtIO network header followed by frame payload */
    virtio_net_hdr_t *hdr = (virtio_net_hdr_t *)rx_vq->buffers[desc_idx];
    kmemset(hdr, 0, sizeof(virtio_net_hdr_t));
    kmemcpy(rx_vq->buffers[desc_idx] + sizeof(virtio_net_hdr_t), frame, len);

    uint16_t used_slot = (uint16_t)(rx_vq->used.idx % VIRTIO_NET_QUEUE_SIZE);
    rx_vq->used.ring[used_slot].id = desc_idx;
    rx_vq->used.ring[used_slot].len = (uint32_t)(sizeof(virtio_net_hdr_t) + len);
    rx_vq->used.idx++;

    spinlock_release(&rx_vq->lock);

    /* Poll receive queue to extract frame into network queue */
    return virtio_net_poll_rx(dev);
}

size_t virtio_net_get_tx_pending(virtio_net_device_t *dev) {
    if (!dev) {
        return 0;
    }
    virtqueue_t *tx_vq = &dev->tx_vq;
    spinlock_acquire(&tx_vq->lock);
    size_t pending = (size_t)(tx_vq->avail.idx - tx_vq->last_used_idx);
    spinlock_release(&tx_vq->lock);
    return pending;
}

int virtio_net_pop_tx_packet(virtio_net_device_t *dev, void *buf, size_t max_len, size_t *actual_len) {
    if (!dev || !buf || !actual_len) {
        return -EINVAL;
    }

    virtqueue_t *tx_vq = &dev->tx_vq;
    spinlock_acquire(&tx_vq->lock);

    if (tx_vq->last_used_idx == tx_vq->avail.idx) {
        spinlock_release(&tx_vq->lock);
        return -ENOENT;
    }

    uint16_t avail_slot = (uint16_t)(tx_vq->last_used_idx % VIRTIO_NET_QUEUE_SIZE);
    uint16_t desc_idx = tx_vq->avail.ring[avail_slot];

    if (desc_idx >= VIRTIO_NET_QUEUE_SIZE) {
        spinlock_release(&tx_vq->lock);
        return -EFAULT;
    }

    uint32_t total_len = tx_vq->desc[desc_idx].len;
    if (total_len <= sizeof(virtio_net_hdr_t)) {
        spinlock_release(&tx_vq->lock);
        return -EINVAL;
    }

    size_t payload_len = total_len - sizeof(virtio_net_hdr_t);
    size_t to_copy = (payload_len <= max_len) ? payload_len : max_len;
    kmemcpy(buf, tx_vq->buffers[desc_idx] + sizeof(virtio_net_hdr_t), to_copy);
    *actual_len = to_copy;

    /* Mark descriptor as used by device */
    uint16_t used_slot = (uint16_t)(tx_vq->used.idx % VIRTIO_NET_QUEUE_SIZE);
    tx_vq->used.ring[used_slot].id = desc_idx;
    tx_vq->used.ring[used_slot].len = total_len;
    tx_vq->used.idx++;

    tx_vq->last_used_idx++;

    /* Return descriptor back to free list */
    tx_vq->desc[desc_idx].next = tx_vq->free_head;
    tx_vq->free_head = desc_idx;
    tx_vq->num_free++;

    spinlock_release(&tx_vq->lock);
    return EOK;
}
