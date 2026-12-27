#ifndef ZEFITE_DRIVERS_VIRTIO_BLK_H
#define ZEFITE_DRIVERS_VIRTIO_BLK_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/virtio_modern.h"

/* VirtIO PCI Transitional Block IDs */
#define VIRTIO_PCI_VENDOR_ID         0x1AF4U
#define VIRTIO_PCI_DEV_BLK_LEGACY    0x1001U

/* Modern VirtIO Block Device Config Offsets (relative to DEVICE_CFG cap) */
#define VIRTIO_BLK_DEV_CFG_CAP_LO    0x00U
#define VIRTIO_BLK_DEV_CFG_CAP_HI    0x04U
#define VIRTIO_BLK_DEV_CFG_BLK_SIZE  0x14U
#define VIRTIO_BLK_DEV_CFG_MIN_LEN   0x08U
#define VIRTIO_BLK_DEV_CFG_BLK_LEN   0x18U

/* Legacy VirtIO PCI BAR0 I/O Register Offsets */
#define VIRTIO_PCI_HOST_FEATURES     0x00U /* 32-bit R */
#define VIRTIO_PCI_GUEST_FEATURES    0x04U /* 32-bit R/W */
#define VIRTIO_PCI_QUEUE_PFN         0x08U /* 32-bit R/W */
#define VIRTIO_PCI_QUEUE_NUM         0x0CU /* 16-bit R */
#define VIRTIO_PCI_QUEUE_SEL         0x0EU /* 16-bit R/W */
#define VIRTIO_PCI_QUEUE_NOTIFY      0x10U /* 16-bit R/W */
#define VIRTIO_PCI_STATUS            0x12U /* 8-bit R/W */
#define VIRTIO_PCI_ISR               0x13U /* 8-bit R */
#define VIRTIO_PCI_CONFIG_CAP_LO     0x14U /* 32-bit R (512B sector count low) */
#define VIRTIO_PCI_CONFIG_CAP_HI     0x18U /* 32-bit R (512B sector count high) */
#define VIRTIO_PCI_CONFIG_BLK_SIZE   0x28U /* 32-bit R (valid if VIRTIO_BLK_F_BLK_SIZE) */

/* Device Status Bits */
#define VIRTIO_BLK_STATUS_ACK        0x01U
#define VIRTIO_BLK_STATUS_DRIVER     0x02U
#define VIRTIO_BLK_STATUS_DRIVER_OK  0x04U
#define VIRTIO_BLK_STATUS_FAILED     0x80U

/* VirtIO Block Feature Bits */
#define VIRTIO_BLK_F_RO              (1U << 5)
#define VIRTIO_BLK_F_BLK_SIZE        (1U << 6)
#define VIRTIO_BLK_F_FLUSH           (1U << 9)

/* Virtqueue Descriptor Flags */
#define VIRTIO_BLK_DESC_F_NEXT       1U
#define VIRTIO_BLK_DESC_F_WRITE      2U

/* Block Request Types & Status Codes */
#define VIRTIO_BLK_T_IN              0U
#define VIRTIO_BLK_T_OUT             1U
#define VIRTIO_BLK_T_FLUSH           4U

#define VIRTIO_BLK_S_OK              0U
#define VIRTIO_BLK_S_IOERR           1U
#define VIRTIO_BLK_S_UNSUPP          2U

#define VIRTIO_BLK_SECTOR_SIZE       512U
#define VIRTIO_BLK_VRING_ALIGN       4096U
#define VIRTIO_BLK_MAX_DRIVES        8U
#define VIRTIO_BLK_MAX_QUEUE_SIZE    1024U

/* Split Virtqueue Structures (OASIS VirtIO 1.2) */
typedef struct virtio_blk_vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed)) virtio_blk_vring_desc_t;

typedef struct virtio_blk_vring_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed)) virtio_blk_vring_used_elem_t;

/* 16-byte VirtIO Block Request Header */
typedef struct virtio_blk_req_hdr {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} __attribute__((packed)) virtio_blk_req_hdr_t;

/* Injectable BAR0 I/O Operations (Hardware Port I/O or Host Test Mock) */
typedef struct virtio_blk_io_ops {
    uint8_t  (*read8)(void *ctx, uint16_t offset);
    uint16_t (*read16)(void *ctx, uint16_t offset);
    uint32_t (*read32)(void *ctx, uint16_t offset);
    void     (*write8)(void *ctx, uint16_t offset, uint8_t val);
    void     (*write16)(void *ctx, uint16_t offset, uint16_t val);
    void     (*write32)(void *ctx, uint16_t offset, uint32_t val);
    void    *ctx;
} virtio_blk_io_ops_t;

typedef struct virtio_blk_drive {
    device_t                  base;
    virtio_blk_io_ops_t       io;
    virtio_modern_dev_t       modern;
    uint64_t                  notify_off;
    bool                      is_modern;
    bool                      present;
    bool                      has_flush;
    bool                      read_only;
    uint32_t                  features;
    uint16_t                  queue_size;
    uint16_t                  avail_idx;
    uint16_t                  last_used_idx;
    uint64_t                  total_sectors;
    uint32_t                  logical_blk_size;
    uint8_t                  *vring_mem;
    virtio_blk_vring_desc_t  *desc;
    uint16_t                 *avail_flags;
    uint16_t                 *avail_idx_ptr;
    uint16_t                 *avail_ring;
    volatile uint16_t        *used_idx_ptr;
    volatile virtio_blk_vring_used_elem_t *used_ring;
    virtio_blk_req_hdr_t     *req_hdr;
    volatile uint8_t         *req_status;
    uint8_t                  *dma_buf;
} virtio_blk_drive_t;

/* Driver Lifecycle & Inspection */
int  virtio_blk_init(void);
int  virtio_blk_init_with_ops(uint16_t io_base, const virtio_blk_io_ops_t *ops);
int  virtio_blk_modern_init_with_dev(const virtio_modern_dev_t *mdev);
void virtio_blk_reset(void);

size_t              virtio_blk_get_drive_count(void);
virtio_blk_drive_t *virtio_blk_get_drive(size_t index);
const device_ops_t *virtio_blk_get_ops(void);

#endif /* ZEFITE_DRIVERS_VIRTIO_BLK_H */
