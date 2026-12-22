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

/* VirtIO 1.2 Device Status Bits */
#define VIRTIO_STATUS_ACKNOWLEDGE    0x01U
#define VIRTIO_STATUS_DRIVER         0x02U
#define VIRTIO_STATUS_DRIVER_OK      0x04U
#define VIRTIO_STATUS_FEATURES_OK    0x08U
#define VIRTIO_STATUS_FAILED         0x80U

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

/* Walk a PCI function's vendor-specific capability list and validate every
 * VirtIO 1.0+ capability against the device's decoded MMIO BAR bounds.
 * Returns EOK when common, notify, and isr regions are all present and valid. */
int virtio_modern_parse_caps(const pci_device_t *pdev, virtio_modern_caps_t *out_caps);

/* Compute the MMIO offset for a queue's notify doorbell given queue_notify_off. */
int virtio_modern_notify_offset(const virtio_modern_caps_t *caps,
                                uint16_t queue_notify_off,
                                uint64_t *out_bar_offset);

#endif /* ZEFITE_DRIVERS_VIRTIO_MODERN_H */
