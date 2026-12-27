#ifndef ZEFITE_DRIVERS_VIRTIO_MODERN_H
#define ZEFITE_DRIVERS_VIRTIO_MODERN_H

#include "zefite/types.h"
#include "zefite/drivers/pci.h"

/* OASIS VirtIO 1.2 PCI Device IDs (Modern Non-Transitional) */
#define VIRTIO_PCI_VENDOR_ID         0x1AF4U
#define VIRTIO_PCI_DEV_NET_MODERN    0x1041U
#define VIRTIO_PCI_DEV_BLK_MODERN    0x1042U

/* VirtIO PCI Capability cfg_type values (VirtIO 1.2 Section 4.1.4) */
#define VIRTIO_PCI_CAP_COMMON_CFG    1U
#define VIRTIO_PCI_CAP_NOTIFY_CFG    2U
#define VIRTIO_PCI_CAP_ISR_CFG       3U
#define VIRTIO_PCI_CAP_DEVICE_CFG    4U
#define VIRTIO_PCI_CAP_PCI_CFG       5U

/* Minimum capability lengths in PCI configuration space */
#define VIRTIO_PCI_CAP_MIN_LEN       16U
#define VIRTIO_PCI_NOTIFY_CAP_MIN_LEN 20U

/* VirtIO 1.2 Common Configuration Register Offsets (Section 4.1.4.3) */
#define VIRTIO_COMMON_DEV_FEAT_SEL   0x00U /* u32 R/W */
#define VIRTIO_COMMON_DEV_FEAT       0x04U /* u32 R   */
#define VIRTIO_COMMON_DRV_FEAT_SEL   0x08U /* u32 R/W */
#define VIRTIO_COMMON_DRV_FEAT       0x0CU /* u32 R/W */
#define VIRTIO_COMMON_MSIX_CONFIG    0x10U /* u16 R/W */
#define VIRTIO_COMMON_NUM_QUEUES     0x12U /* u16 R   */
#define VIRTIO_COMMON_DEV_STATUS     0x14U /* u8  R/W */
#define VIRTIO_COMMON_CFG_GEN        0x15U /* u8  R   */
#define VIRTIO_COMMON_QUEUE_SEL      0x16U /* u16 R/W */
#define VIRTIO_COMMON_QUEUE_SIZE     0x18U /* u16 R/W */
#define VIRTIO_COMMON_QUEUE_MSIX_VEC 0x1AU /* u16 R/W */
#define VIRTIO_COMMON_QUEUE_ENABLE   0x1CU /* u16 R/W */
#define VIRTIO_COMMON_QUEUE_NOTIFY_OFF 0x1EU /* u16 R */
#define VIRTIO_COMMON_QUEUE_DESC_LO  0x20U /* u32 R/W */
#define VIRTIO_COMMON_QUEUE_DESC_HI  0x24U /* u32 R/W */
#define VIRTIO_COMMON_QUEUE_DRV_LO   0x28U /* u32 R/W */
#define VIRTIO_COMMON_QUEUE_DRV_HI   0x2CU /* u32 R/W */
#define VIRTIO_COMMON_QUEUE_DEV_LO   0x30U /* u32 R/W */
#define VIRTIO_COMMON_QUEUE_DEV_HI   0x34U /* u32 R/W */
#define VIRTIO_COMMON_MIN_LEN        0x38U

/* VirtIO 1.2 Feature Bits & Constants */
#define VIRTIO_F_VERSION_1_HI        (1U << 0) /* Bit 32 in 64-bit feature mask */
#define VIRTIO_COMMON_NO_VECTOR      0xFFFFU
#define VIRTIO_MODERN_PAGE_SIZE      4096U

/* VirtIO 1.2 Device Status Bits */
#define VIRTIO_STATUS_ACKNOWLEDGE    0x01U
#define VIRTIO_STATUS_DRIVER         0x02U
#define VIRTIO_STATUS_DRIVER_OK      0x04U
#define VIRTIO_STATUS_FEATURES_OK    0x08U
#define VIRTIO_STATUS_FAILED         0x80U

/* Injectable MMIO operations for a single VirtIO PCI capability region.
 * Offsets are relative to the start of that capability region. */
typedef struct virtio_modern_io_ops {
    uint8_t  (*read8)(void *ctx, uint64_t offset);
    uint16_t (*read16)(void *ctx, uint64_t offset);
    uint32_t (*read32)(void *ctx, uint64_t offset);
    void     (*write8)(void *ctx, uint64_t offset, uint8_t val);
    void     (*write16)(void *ctx, uint64_t offset, uint16_t val);
    void     (*write32)(void *ctx, uint64_t offset, uint32_t val);
    void    *ctx;
} virtio_modern_io_ops_t;

typedef struct virtio_pci_cap_region {
    bool     present;
    uint8_t  cap_offset;
    uint8_t  bar;
    uint32_t offset;
    uint32_t length;
} virtio_pci_cap_region_t;

typedef struct virtio_modern_caps {
    virtio_pci_cap_region_t common;
    virtio_pci_cap_region_t notify;
    uint32_t                notify_off_multiplier;
    virtio_pci_cap_region_t isr;
    virtio_pci_cap_region_t device;
    virtio_pci_cap_region_t pci_cfg;
} virtio_modern_caps_t;

typedef struct virtio_modern_dev {
    virtio_modern_caps_t   caps;
    virtio_modern_io_ops_t common_io;
    virtio_modern_io_ops_t notify_io;
    virtio_modern_io_ops_t isr_io;
    virtio_modern_io_ops_t device_io;
    bool                   has_device_io;
} virtio_modern_dev_t;

/* Walk a PCI function's vendor-specific capability list and validate every
 * VirtIO 1.0+ capability against the device's decoded MMIO BAR bounds.
 * Returns EOK when common, notify, and isr regions are all present and valid. */
int virtio_modern_parse_caps(const pci_device_t *pdev, virtio_modern_caps_t *out_caps);

/* Compute the MMIO offset for a queue's notify doorbell given queue_notify_off. */
int virtio_modern_notify_offset(const virtio_modern_caps_t *caps,
                                uint16_t queue_notify_off,
                                uint64_t *out_bar_offset);

/* Parse, enable MMIO + bus mastering, and map all required capability regions. */
int virtio_modern_map_pci_caps(const pci_device_t *pdev, virtio_modern_dev_t *out_dev);

/* Split virtqueue layout calculation per OASIS VirtIO 1.2 Section 2.7. */
void virtio_modern_calc_ring_layout(uint16_t qsz,
                                    size_t desc_size,
                                    size_t *avail_offset_out,
                                    size_t *used_offset_out,
                                    size_t *total_bytes_out);

/* Device initialization, feature negotiation, queue setup, and doorbell notify. */
int  virtio_modern_reset(const virtio_modern_dev_t *dev);
int  virtio_modern_negotiate_features(const virtio_modern_dev_t *dev,
                                      uint32_t wanted_lo,
                                      uint32_t wanted_hi,
                                      uint32_t *neg_lo_out,
                                      uint32_t *neg_hi_out);
int  virtio_modern_query_queue_size(const virtio_modern_dev_t *dev,
                                    uint16_t q_index,
                                    uint16_t q_max_cap,
                                    uint16_t *qsz_out);
int  virtio_modern_enable_queue(const virtio_modern_dev_t *dev,
                                uint16_t q_index,
                                uint64_t desc_phys,
                                uint64_t avail_phys,
                                uint64_t used_phys,
                                uint64_t *notify_rel_off_out);
int  virtio_modern_notify_queue(const virtio_modern_dev_t *dev,
                                uint64_t notify_rel_off,
                                uint16_t q_index);
void virtio_modern_set_driver_ok(const virtio_modern_dev_t *dev);
void virtio_modern_set_failed(const virtio_modern_dev_t *dev);

#endif /* ZEFITE_DRIVERS_VIRTIO_MODERN_H */
