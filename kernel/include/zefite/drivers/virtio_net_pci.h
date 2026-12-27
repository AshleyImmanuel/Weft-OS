#ifndef ZEFITE_DRIVERS_VIRTIO_NET_PCI_H
#define ZEFITE_DRIVERS_VIRTIO_NET_PCI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/net/netdev.h"
#include "zefite/drivers/virtio_modern.h"

/* VirtIO PCI Transitional Network IDs */
#define VIRTIO_NET_PCI_VENDOR_ID         0x1AF4U
#define VIRTIO_NET_PCI_DEV_LEGACY        0x1000U

/* Modern VirtIO Network Device Config Offsets (relative to DEVICE_CFG cap) */
#define VIRTIO_NET_DEV_CFG_MAC0          0x00U
#define VIRTIO_NET_DEV_CFG_STATUS        0x06U
#define VIRTIO_NET_DEV_CFG_MAC_LEN       0x06U
#define VIRTIO_NET_DEV_CFG_STATUS_LEN    0x08U
#define VIRTIO_NET_PCI_HDR_LEN_LEGACY    10U
#define VIRTIO_NET_PCI_HDR_LEN_MODERN    12U

/* Legacy VirtIO PCI BAR0 I/O Register Offsets */
#define VIRTIO_NET_PCI_REG_HOST_FEATURES  0x00U /* 32-bit R */
#define VIRTIO_NET_PCI_REG_GUEST_FEATURES 0x04U /* 32-bit R/W */
#define VIRTIO_NET_PCI_REG_QUEUE_PFN      0x08U /* 32-bit R/W */
#define VIRTIO_NET_PCI_REG_QUEUE_NUM      0x0CU /* 16-bit R */
#define VIRTIO_NET_PCI_REG_QUEUE_SEL      0x0EU /* 16-bit R/W */
#define VIRTIO_NET_PCI_REG_QUEUE_NOTIFY   0x10U /* 16-bit R/W */
#define VIRTIO_NET_PCI_REG_STATUS         0x12U /* 8-bit R/W */
#define VIRTIO_NET_PCI_REG_ISR            0x13U /* 8-bit R */
#define VIRTIO_NET_PCI_REG_MAC0           0x14U /* 6 x 8-bit R (when F_MAC) */
#define VIRTIO_NET_PCI_REG_LINK_STATUS    0x1AU /* 16-bit R (when F_STATUS) */

/* Device Status Bits */
#define VIRTIO_NET_PCI_STATUS_ACK         0x01U
#define VIRTIO_NET_PCI_STATUS_DRIVER      0x02U
#define VIRTIO_NET_PCI_STATUS_DRIVER_OK   0x04U
#define VIRTIO_NET_PCI_STATUS_FAILED      0x80U

/* Negotiated Legacy Feature Bits */
#define VIRTIO_NET_PCI_F_MAC              (1U << 5)
#define VIRTIO_NET_PCI_F_STATUS           (1U << 16)

/* Device Config Link Status Bit */
#define VIRTIO_NET_PCI_S_LINK_UP          0x0001U

/* Virtqueue Descriptor Flags */
#define VIRTIO_NET_PCI_DESC_F_NEXT        1U
#define VIRTIO_NET_PCI_DESC_F_WRITE       2U

/* Queue Indices */
#define VIRTIO_NET_PCI_QUEUE_RX           0U
#define VIRTIO_NET_PCI_QUEUE_TX           1U

/* Geometry and Limits */
#define VIRTIO_NET_PCI_PAGE_SIZE          4096U
#define VIRTIO_NET_PCI_VRING_ALIGN        4096U
#define VIRTIO_NET_PCI_MAX_NICS           4U
#define VIRTIO_NET_PCI_MAX_QUEUE_SIZE     1024U
#define VIRTIO_NET_PCI_MAX_SLOTS          16U
#define VIRTIO_NET_PCI_SLOT_BYTES         2048U
#define VIRTIO_NET_PCI_SPEED_MBPS         10000U

/* Legacy 10-byte VirtIO Network Header (MRG_RXBUF not negotiated) */
typedef struct virtio_net_pci_hdr {
    uint8_t  flags;
    uint8_t  gso_type;
    uint16_t hdr_len;
    uint16_t gso_size;
    uint16_t csum_start;
    uint16_t csum_offset;
} __attribute__((packed)) virtio_net_pci_hdr_t;

/* Split Virtqueue Structures (OASIS VirtIO 1.2) */
typedef struct virtio_net_pci_vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed)) virtio_net_pci_vring_desc_t;

typedef struct virtio_net_pci_vring_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed)) virtio_net_pci_vring_used_elem_t;

/* Injectable BAR0 I/O Operations (Hardware Port I/O or Host Test Mock) */
typedef struct virtio_net_pci_io_ops {
    uint8_t  (*read8)(void *ctx, uint16_t offset);
    uint16_t (*read16)(void *ctx, uint16_t offset);
    uint32_t (*read32)(void *ctx, uint16_t offset);
    void     (*write8)(void *ctx, uint16_t offset, uint8_t val);
    void     (*write16)(void *ctx, uint16_t offset, uint16_t val);
    void     (*write32)(void *ctx, uint16_t offset, uint32_t val);
    void    *ctx;
} virtio_net_pci_io_ops_t;

typedef struct virtio_net_pci_queue {
    uint16_t queue_size;
    uint16_t buf_count;
    uint16_t avail_idx;
    uint16_t last_used_idx;
    uint64_t notify_off;
    uint8_t  *vring_mem;
    uint8_t  *buf_mem;
    virtio_net_pci_vring_desc_t *desc;
    uint16_t *avail_flags;
    uint16_t *avail_idx_ptr;
    uint16_t *avail_ring;
    volatile uint16_t *used_idx_ptr;
    volatile virtio_net_pci_vring_used_elem_t *used_ring;
    bool slot_in_use[VIRTIO_NET_PCI_MAX_SLOTS];
} virtio_net_pci_queue_t;

typedef struct virtio_net_pci_nic {
    net_device_t             base;
    virtio_net_pci_io_ops_t  io;
    virtio_modern_dev_t      modern;
    bool                     is_modern;
    size_t                   hdr_len;
    bool                     present;
    bool                     link_up;
    uint32_t                 features;
    virtio_net_pci_queue_t   rxq;
    virtio_net_pci_queue_t   txq;
    spinlock_t               lock;
} virtio_net_pci_nic_t;

/* Driver Lifecycle & Inspection */
int  virtio_net_pci_init(void);
int  virtio_net_pci_init_with_ops(uint16_t io_base, const virtio_net_pci_io_ops_t *ops);
int  virtio_net_pci_modern_init_with_dev(const virtio_modern_dev_t *mdev);
void virtio_net_pci_reset(void);

size_t                virtio_net_pci_get_nic_count(void);
virtio_net_pci_nic_t *virtio_net_pci_get_nic(size_t index);
int                   virtio_net_pci_poll_rx(virtio_net_pci_nic_t *nic);
void                  virtio_net_pci_poll_all(void);
const net_device_ops_t *virtio_net_pci_get_ops(void);

#endif /* ZEFITE_DRIVERS_VIRTIO_NET_PCI_H */
