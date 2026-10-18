#include "zefite/drivers/loopback.h"
#include "zefite/kstring.h"
#include "zefite/device.h"
#include "zefite/errno.h"

int loopback_transmit(struct net_device* dev, const void* frame, size_t length) {
    if (!dev || !frame || length == 0) {
        return -EINVAL;
    }

    if (length > dev->mtu && length > LOOPBACK_MAX_FRAME) {
        return -EMSGSIZE;
    }

    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    /* Reflect transmitted frame directly into the receive queue */
    int rc = net_queue_push(&dev->rx_queue, frame, length, NET_PKT_F_NONE);
    if (rc != EOK) {
        dev->stats.tx_dropped++;
        dev->stats.rx_dropped++;
        return rc;
    }

    dev->stats.tx_packets++;
    dev->stats.tx_bytes += length;
    dev->stats.rx_packets++;
    dev->stats.rx_bytes += length;

    return EOK;
}

int loopback_receive(struct net_device* dev, void* buf, size_t max_len, size_t* actual_len) {
    if (!dev || !buf || !actual_len) {
        return -EINVAL;
    }

    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

int loopback_set_link_state(struct net_device* dev, bool up) {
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

int loopback_get_stats(struct net_device* dev, net_stats_t* stats_out) {
    if (!dev || !stats_out) {
        return -EINVAL;
    }

    *stats_out = dev->stats;
    return EOK;
}

static const net_device_ops_t g_loopback_ops = {
    .transmit = loopback_transmit,
    .receive = loopback_receive,
    .set_link_state = loopback_set_link_state,
    .get_stats = loopback_get_stats,
};

const net_device_ops_t* loopback_get_ops(void) {
    return &g_loopback_ops;
}

int loopback_init(net_device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }

    net_mac_addr_t zero_mac = { .addr = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } };

    int rc = net_device_init(dev,
                             LOOPBACK_DEVICE_NAME,
                             &zero_mac,
                             LOOPBACK_MTU,
                             LOOPBACK_SPEED_MBPS,
                             NET_FLAG_UP | NET_FLAG_LOOPBACK,
                             &g_loopback_ops);
    if (rc != EOK) {
        return rc;
    }

    dev->base.flags |= DEV_FLAG_VIRTUAL;
    net_device_set_ipv4(dev, 0x0100007F, 0x000000FF, 0); /* 127.0.0.1 / 255.0.0.0 */

    /* Register into unified device registry */
    return device_register(&dev->base);
}
