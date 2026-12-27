#ifndef ZEFITE_DRIVERS_VIRTIO_NET_H
#define ZEFITE_DRIVERS_VIRTIO_NET_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/sync.h"

#define VIRTIO_NET_DEVICE_NAME     "net0"
#define VIRTIO_NET_MTU             NET_DEFAULT_MTU   /* 1500 bytes standard MTU */
#define VIRTIO_NET_MAX_FRAME       NET_MAX_FRAME_LEN /* 1518 bytes standard Ethernet frame */
#define VIRTIO_NET_SPEED_MBPS      10000             /* 10 Gbps virtual paravirtualized link */

/* VirtIO Device Status Bits (OASIS VirtIO 1.2 section 2.1) */
#define VIRTIO_STATUS_ACKNOWLEDGE    0x01U
#define VIRTIO_STATUS_DRIVER         0x02U
#define VIRTIO_STATUS_DRIVER_OK      0x04U
#define VIRTIO_STATUS_FEATURES_OK    0x08U
#define VIRTIO_STATUS_DEVICE_NEEDS_RESET 64
#define VIRTIO_STATUS_FAILED         0x80U

/* VirtIO-Net Feature Bits (OASIS VirtIO 1.2 section 5.1.3) */
#define VIRTIO_NET_F_CSUM          (1ULL << 0)
#define VIRTIO_NET_F_GUEST_CSUM    (1ULL << 1)
#define VIRTIO_NET_F_MAC           (1ULL << 5)
#define VIRTIO_NET_F_STATUS        (1ULL << 16)
#define VIRTIO_NET_F_MRG_RXBUF     (1ULL << 15)

/* Virtqueue Descriptor Flags (OASIS VirtIO 1.2 section 2.7.5) */
#define VRING_DESC_F_NEXT          1
#define VRING_DESC_F_WRITE         2
#define VRING_DESC_F_INDIRECT      4

/* VirtIO-Net Queue Sizing */
#define VIRTIO_NET_QUEUE_SIZE      16

/* VirtIO Network Header Flags & GSO Types (OASIS VirtIO 1.2 section 5.1.6) */
#define VIRTIO_NET_HDR_F_NEEDS_CSUM    1
#define VIRTIO_NET_HDR_F_DATA_VALID    2

#define VIRTIO_NET_HDR_GSO_NONE        0
#define VIRTIO_NET_HDR_GSO_TCPV4       1
#define VIRTIO_NET_HDR_GSO_UDP         3
#define VIRTIO_NET_HDR_GSO_TCPV6       4
#define VIRTIO_NET_HDR_GSO_ECN         0x80

#pragma pack(push, 1)

/* 10-byte VirtIO Network Packet Header */
typedef struct virtio_net_hdr {
    uint8_t flags;
    uint8_t gso_type;
    uint16_t hdr_len;
    uint16_t gso_size;
    uint16_t csum_start;
    uint16_t csum_offset;
    uint16_t num_buffers; /* Extended 12-byte header with merged rx buffers */
} virtio_net_hdr_t;

/* Split Virtqueue Descriptor Table Entry (16 bytes) */
typedef struct vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} vring_desc_t;

/* Split Virtqueue Available Ring */
typedef struct vring_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[VIRTIO_NET_QUEUE_SIZE];
    uint16_t used_event;
} vring_avail_t;

/* Split Virtqueue Used Ring Element (8 bytes) */
typedef struct vring_used_elem {
    uint32_t id;
    uint32_t len;
} vring_used_elem_t;

/* Split Virtqueue Used Ring */
typedef struct vring_used {
    uint16_t flags;
    uint16_t idx;
    vring_used_elem_t ring[VIRTIO_NET_QUEUE_SIZE];
    uint16_t avail_event;
} vring_used_t;

#pragma pack(pop)

/* Virtqueue Management Structure */
typedef struct virtqueue {
    uint16_t size;
    uint16_t last_used_idx;
    uint16_t free_head;
    uint16_t num_free;

    vring_desc_t desc[VIRTIO_NET_QUEUE_SIZE];
    vring_avail_t avail;
    vring_used_t used;

    /* Preallocated static buffer storage for each descriptor */
    uint8_t buffers[VIRTIO_NET_QUEUE_SIZE][NET_PKT_BUFFER_SIZE + sizeof(virtio_net_hdr_t)];

    spinlock_t lock;
} virtqueue_t;

/* VirtIO-Net Device Structure */
typedef struct virtio_net_device {
    net_device_t base;

    uint8_t status;
    uint64_t features;
    bool initialized;

    virtqueue_t rx_vq; /* Queue 0: RX */
    virtqueue_t tx_vq; /* Queue 1: TX */
} virtio_net_device_t;

/* Device Driver Lifecycle */
int virtio_net_init(virtio_net_device_t *dev, const net_mac_addr_t *mac);
int virtio_net_reset(virtio_net_device_t *dev);

/* Device Operations (net_device_ops_t) */
int virtio_net_transmit(struct net_device *dev, const void *frame, size_t length);
int virtio_net_receive(struct net_device *dev, void *buf, size_t max_len, size_t *actual_len);
int virtio_net_set_link_state(struct net_device *dev, bool up);
int virtio_net_get_stats(struct net_device *dev, net_stats_t *stats_out);
const net_device_ops_t *virtio_net_get_ops(void);

/* Queue Maintenance and Dispatch */
int virtio_net_poll_rx(virtio_net_device_t *dev);
int virtio_net_refill_rx(virtio_net_device_t *dev);

/* Simulation / Test Injection Hooks */
int virtio_net_inject_rx_packet(virtio_net_device_t *dev, const void *frame, size_t len);
size_t virtio_net_get_tx_pending(virtio_net_device_t *dev);
int virtio_net_pop_tx_packet(virtio_net_device_t *dev, void *buf, size_t max_len, size_t *actual_len);

#endif /* ZEFITE_DRIVERS_VIRTIO_NET_H */
