#include "zefite/drivers/virtio_modern.h"
#include "zefite/kstring.h"
#if !defined(ZEFITE_HOST_TEST)
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/vmm.h"
#endif

#define VIRTIO_MODERN_RESET_POLLS 100000U

static bool is_valid_io_ops(const virtio_modern_io_ops_t *io) {
    return io && io->read8 && io->read16 && io->read32 &&
           io->write8 && io->write16 && io->write32;
}

static bool is_power_of_two_u16(uint16_t v) {
    return v != 0U && (v & (uint16_t)(v - 1U)) == 0U;
}

static uint16_t largest_pow2_le(uint16_t v) {
    uint16_t p = 1U;
    while ((uint32_t)p * 2U <= (uint32_t)v) {
        p = (uint16_t)(p * 2U);
    }
    return p;
}

static bool validate_cap_bar_span(const pci_device_t *pdev,
                                  uint8_t bar,
                                  uint32_t offset,
                                  uint32_t length) {
    if (bar >= PCI_MAX_BARS) {
        return false;
    }
    const pci_bar_t *b = &pdev->bars[bar];
    if (!b->valid || b->is_io || b->base == 0ULL || b->size == 0ULL) {
        return false;
    }
    if ((uint64_t)offset > b->size) {
        return false;
    }
    if ((uint64_t)length > b->size - (uint64_t)offset) {
        return false;
    }
    return true;
}

static void record_region(virtio_pci_cap_region_t *slot,
                          uint8_t cap_off,
                          uint8_t bar,
                          uint32_t offset,
                          uint32_t length) {
    if (slot->present) {
        return;
    }
    slot->present    = true;
    slot->cap_offset = cap_off;
    slot->bar        = bar;
    slot->offset     = offset;
    slot->length     = length;
}

int virtio_modern_parse_caps(const pci_device_t *pdev, virtio_modern_caps_t *out_caps) {
    if (!pdev || !out_caps) {
        return -EINVAL;
    }
    kmemset(out_caps, 0, sizeof(*out_caps));

    uint8_t cap_off = pci_find_cap(pdev, PCI_CAP_ID_VENDOR, 0U);
    uint8_t steps = 0U;
    while (cap_off != 0U && steps < PCI_CAP_LIST_MAX_STEPS) {
        steps++;
        uint8_t cap_len  = pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, (uint8_t)(cap_off + 2U));
        uint8_t cfg_type = pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, (uint8_t)(cap_off + 3U));
        uint8_t bar      = pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, (uint8_t)(cap_off + 4U));

        if (cap_len >= VIRTIO_PCI_CAP_MIN_LEN && (uint16_t)cap_off + (uint16_t)cap_len <= 256U) {
            uint32_t offset = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, (uint8_t)(cap_off + 8U));
            uint32_t length = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, (uint8_t)(cap_off + 12U));

            if (cfg_type == VIRTIO_PCI_CAP_PCI_CFG) {
                /* PCI_CFG provides fallback config-window access without requiring a BAR span. */
                record_region(&out_caps->pci_cfg, cap_off, bar, offset, length);
            } else if (length > 0U && validate_cap_bar_span(pdev, bar, offset, length)) {
                switch (cfg_type) {
                case VIRTIO_PCI_CAP_COMMON_CFG:
                    record_region(&out_caps->common, cap_off, bar, offset, length);
                    break;
                case VIRTIO_PCI_CAP_NOTIFY_CFG:
                    if (cap_len >= VIRTIO_PCI_NOTIFY_CAP_MIN_LEN && !out_caps->notify.present) {
                        uint32_t mult = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func,
                                                       (uint8_t)(cap_off + 16U));
                        record_region(&out_caps->notify, cap_off, bar, offset, length);
                        out_caps->notify_off_multiplier = mult;
                    }
                    break;
                case VIRTIO_PCI_CAP_ISR_CFG:
                    record_region(&out_caps->isr, cap_off, bar, offset, length);
                    break;
                case VIRTIO_PCI_CAP_DEVICE_CFG:
                    record_region(&out_caps->device, cap_off, bar, offset, length);
                    break;
                default:
                    break;
                }
            }
        }

        cap_off = pci_find_cap(pdev, PCI_CAP_ID_VENDOR, cap_off);
    }

    if (!out_caps->common.present || !out_caps->notify.present || !out_caps->isr.present) {
        return -ENOENT;
    }
    return EOK;
}

int virtio_modern_notify_offset(const virtio_modern_caps_t *caps,
                                uint16_t queue_notify_off,
                                uint64_t *out_bar_offset) {
    if (!caps || !out_bar_offset || !caps->notify.present) {
        return -EINVAL;
    }
    uint64_t rel = (uint64_t)queue_notify_off * (uint64_t)caps->notify_off_multiplier;
    if (rel >= (uint64_t)caps->notify.length ||
        (uint64_t)caps->notify.length - rel < 2U) {
        return -ERANGE;
    }
    *out_bar_offset = (uint64_t)caps->notify.offset + rel;
    return EOK;
}

#if !defined(ZEFITE_HOST_TEST)
static uint8_t vm_mmio_read8(void *ctx, uint64_t offset) {
    return *(volatile const uint8_t *)((uintptr_t)ctx + (uintptr_t)offset);
}

static uint16_t vm_mmio_read16(void *ctx, uint64_t offset) {
    return *(volatile const uint16_t *)((uintptr_t)ctx + (uintptr_t)offset);
}

static uint32_t vm_mmio_read32(void *ctx, uint64_t offset) {
    return *(volatile const uint32_t *)((uintptr_t)ctx + (uintptr_t)offset);
}

static void vm_mmio_write8(void *ctx, uint64_t offset, uint8_t val) {
    *(volatile uint8_t *)((uintptr_t)ctx + (uintptr_t)offset) = val;
}

static void vm_mmio_write16(void *ctx, uint64_t offset, uint16_t val) {
    *(volatile uint16_t *)((uintptr_t)ctx + (uintptr_t)offset) = val;
}

static void vm_mmio_write32(void *ctx, uint64_t offset, uint32_t val) {
    *(volatile uint32_t *)((uintptr_t)ctx + (uintptr_t)offset) = val;
}

static int map_cap_region(const pci_device_t *pdev,
                          const virtio_pci_cap_region_t *reg,
                          virtio_modern_io_ops_t *io_out) {
    const pci_bar_t *b = &pdev->bars[reg->bar];
    if ((uint64_t)reg->offset > UINT64_MAX - b->base) {
        return -EOVERFLOW;
    }
    void *virt = NULL;
    if (vmm_map_mmio(b->base + (uint64_t)reg->offset, (size_t)reg->length, &virt) != VMM_OK) {
        return -EIO;
    }
    io_out->read8   = vm_mmio_read8;
    io_out->read16  = vm_mmio_read16;
    io_out->read32  = vm_mmio_read32;
    io_out->write8  = vm_mmio_write8;
    io_out->write16 = vm_mmio_write16;
    io_out->write32 = vm_mmio_write32;
    io_out->ctx     = virt;
    return EOK;
}
#endif

int virtio_modern_map_pci_caps(const pci_device_t *pdev, virtio_modern_dev_t *out_dev) {
#if defined(ZEFITE_HOST_TEST)
    (void)pdev;
    (void)out_dev;
    return -ENODEV;
#else
    if (!pdev || !out_dev) {
        return -EINVAL;
    }
    kmemset(out_dev, 0, sizeof(*out_dev));

    int rc = virtio_modern_parse_caps(pdev, &out_dev->caps);
    if (rc != EOK) {
        return rc;
    }
    if (out_dev->caps.common.length < VIRTIO_COMMON_MIN_LEN ||
        out_dev->caps.notify.length < 2U ||
        out_dev->caps.isr.length < 1U) {
        return -ENOTSUP;
    }

    (void)pci_enable_mmio(pdev);
    (void)pci_enable_bus_master(pdev);

    rc = map_cap_region(pdev, &out_dev->caps.common, &out_dev->common_io);
    if (rc != EOK) {
        return rc;
    }
    rc = map_cap_region(pdev, &out_dev->caps.notify, &out_dev->notify_io);
    if (rc != EOK) {
        return rc;
    }
    rc = map_cap_region(pdev, &out_dev->caps.isr, &out_dev->isr_io);
    if (rc != EOK) {
        return rc;
    }
    if (out_dev->caps.device.present) {
        rc = map_cap_region(pdev, &out_dev->caps.device, &out_dev->device_io);
        if (rc != EOK) {
            return rc;
        }
        out_dev->has_device_io = true;
    }
    return EOK;
#endif
}

void virtio_modern_calc_ring_layout(uint16_t qsz,
                                    size_t desc_size,
                                    size_t *avail_offset_out,
                                    size_t *used_offset_out,
                                    size_t *total_bytes_out) {
    size_t desc_bytes  = (size_t)qsz * desc_size;
    size_t avail_bytes = 6U + (2U * (size_t)qsz);
    size_t used_offset = (desc_bytes + avail_bytes + 3U) & ~(size_t)3U;
    size_t used_bytes  = 6U + (8U * (size_t)qsz);
    size_t total_bytes = (used_offset + used_bytes + (VIRTIO_MODERN_PAGE_SIZE - 1U)) &
                         ~(size_t)(VIRTIO_MODERN_PAGE_SIZE - 1U);

    if (avail_offset_out) {
        *avail_offset_out = desc_bytes;
    }
    if (used_offset_out) {
        *used_offset_out = used_offset;
    }
    if (total_bytes_out) {
        *total_bytes_out = total_bytes;
    }
}

void virtio_modern_set_failed(const virtio_modern_dev_t *dev) {
    if (!dev || !is_valid_io_ops(&dev->common_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN) {
        return;
    }
    uint8_t cur = dev->common_io.read8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS);
    dev->common_io.write8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS,
                          (uint8_t)(cur | VIRTIO_STATUS_FAILED));
}

void virtio_modern_set_driver_ok(const virtio_modern_dev_t *dev) {
    if (!dev || !is_valid_io_ops(&dev->common_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN) {
        return;
    }
    uint8_t cur = dev->common_io.read8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS);
    dev->common_io.write8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS,
                          (uint8_t)(cur | VIRTIO_STATUS_DRIVER_OK));
}

int virtio_modern_reset(const virtio_modern_dev_t *dev) {
    if (!dev || !is_valid_io_ops(&dev->common_io) || !is_valid_io_ops(&dev->notify_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN ||
        dev->caps.notify.length < 2U) {
        return -EINVAL;
    }
    dev->common_io.write8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS, 0U);
    for (uint32_t i = 0U; i < VIRTIO_MODERN_RESET_POLLS; i++) {
        if (dev->common_io.read8(dev->common_io.ctx, VIRTIO_COMMON_DEV_STATUS) == 0U) {
            return EOK;
        }
#if !defined(ZEFITE_HOST_TEST)
        pause();
#endif
    }
    return -ETIMEDOUT;
}

int virtio_modern_negotiate_features(const virtio_modern_dev_t *dev,
                                     uint32_t wanted_lo,
                                     uint32_t wanted_hi,
                                     uint32_t *neg_lo_out,
                                     uint32_t *neg_hi_out) {
    if (!dev || !is_valid_io_ops(&dev->common_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN) {
        return -EINVAL;
    }
    const virtio_modern_io_ops_t *cio = &dev->common_io;

    cio->write8(cio->ctx, VIRTIO_COMMON_DEV_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
    cio->write8(cio->ctx, VIRTIO_COMMON_DEV_STATUS,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    cio->write32(cio->ctx, VIRTIO_COMMON_DEV_FEAT_SEL, 0U);
    uint32_t dev_lo = cio->read32(cio->ctx, VIRTIO_COMMON_DEV_FEAT);
    cio->write32(cio->ctx, VIRTIO_COMMON_DEV_FEAT_SEL, 1U);
    uint32_t dev_hi = cio->read32(cio->ctx, VIRTIO_COMMON_DEV_FEAT);

    /* Non-transitional modern devices must offer VIRTIO_F_VERSION_1 (bit 32). */
    if ((dev_hi & VIRTIO_F_VERSION_1_HI) == 0U) {
        virtio_modern_set_failed(dev);
        return -ENOTSUP;
    }

    uint32_t neg_lo = dev_lo & wanted_lo;
    uint32_t neg_hi = (dev_hi & wanted_hi) | VIRTIO_F_VERSION_1_HI;

    cio->write32(cio->ctx, VIRTIO_COMMON_DRV_FEAT_SEL, 0U);
    cio->write32(cio->ctx, VIRTIO_COMMON_DRV_FEAT, neg_lo);
    cio->write32(cio->ctx, VIRTIO_COMMON_DRV_FEAT_SEL, 1U);
    cio->write32(cio->ctx, VIRTIO_COMMON_DRV_FEAT, neg_hi);

    uint8_t status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK;
    cio->write8(cio->ctx, VIRTIO_COMMON_DEV_STATUS, status);
    uint8_t readback = cio->read8(cio->ctx, VIRTIO_COMMON_DEV_STATUS);
    if ((readback & VIRTIO_STATUS_FEATURES_OK) == 0U) {
        virtio_modern_set_failed(dev);
        return -ENOTSUP;
    }

    if (neg_lo_out) {
        *neg_lo_out = neg_lo;
    }
    if (neg_hi_out) {
        *neg_hi_out = neg_hi;
    }
    return EOK;
}

int virtio_modern_query_queue_size(const virtio_modern_dev_t *dev,
                                   uint16_t q_index,
                                   uint16_t q_max_cap,
                                   uint16_t *qsz_out) {
    if (!dev || !qsz_out || !is_valid_io_ops(&dev->common_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN) {
        return -EINVAL;
    }
    if (q_max_cap < 4U) {
        return -EINVAL;
    }
    const virtio_modern_io_ops_t *cio = &dev->common_io;
    cio->write16(cio->ctx, VIRTIO_COMMON_QUEUE_SEL, q_index);
    uint16_t offered = cio->read16(cio->ctx, VIRTIO_COMMON_QUEUE_SIZE);
    if (offered < 4U || !is_power_of_two_u16(offered)) {
        return -ENOTSUP;
    }
    uint16_t chosen = (offered > q_max_cap) ? largest_pow2_le(q_max_cap) : offered;
    if (chosen < 4U) {
        return -ENOTSUP;
    }
    cio->write16(cio->ctx, VIRTIO_COMMON_QUEUE_SIZE, chosen);
    *qsz_out = chosen;
    return EOK;
}

int virtio_modern_enable_queue(const virtio_modern_dev_t *dev,
                               uint16_t q_index,
                               uint64_t desc_phys,
                               uint64_t avail_phys,
                               uint64_t used_phys,
                               uint64_t *notify_rel_off_out) {
    if (!dev || !notify_rel_off_out || !is_valid_io_ops(&dev->common_io) ||
        dev->caps.common.length < VIRTIO_COMMON_MIN_LEN) {
        return -EINVAL;
    }
    if ((desc_phys & 0x0FULL) != 0ULL ||
        (avail_phys & 0x01ULL) != 0ULL ||
        (used_phys & 0x03ULL) != 0ULL) {
        return -EINVAL;
    }

    const virtio_modern_io_ops_t *cio = &dev->common_io;
    cio->write16(cio->ctx, VIRTIO_COMMON_QUEUE_SEL, q_index);
    cio->write16(cio->ctx, VIRTIO_COMMON_QUEUE_MSIX_VEC, VIRTIO_COMMON_NO_VECTOR);
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DESC_LO, (uint32_t)(desc_phys & 0xFFFFFFFFULL));
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DESC_HI, (uint32_t)(desc_phys >> 32));
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DRV_LO, (uint32_t)(avail_phys & 0xFFFFFFFFULL));
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DRV_HI, (uint32_t)(avail_phys >> 32));
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DEV_LO, (uint32_t)(used_phys & 0xFFFFFFFFULL));
    cio->write32(cio->ctx, VIRTIO_COMMON_QUEUE_DEV_HI, (uint32_t)(used_phys >> 32));

    uint16_t q_notify_off = cio->read16(cio->ctx, VIRTIO_COMMON_QUEUE_NOTIFY_OFF);
    uint64_t bar_off = 0ULL;
    int rc = virtio_modern_notify_offset(&dev->caps, q_notify_off, &bar_off);
    if (rc != EOK) {
        return rc;
    }
    uint64_t rel_off = bar_off - (uint64_t)dev->caps.notify.offset;

    cio->write16(cio->ctx, VIRTIO_COMMON_QUEUE_ENABLE, 1U);
    if (cio->read16(cio->ctx, VIRTIO_COMMON_QUEUE_ENABLE) == 0U) {
        return -EIO;
    }
    *notify_rel_off_out = rel_off;
    return EOK;
}

int virtio_modern_notify_queue(const virtio_modern_dev_t *dev,
                               uint64_t notify_rel_off,
                               uint16_t q_index) {
    if (!dev || !is_valid_io_ops(&dev->notify_io) || !dev->caps.notify.present) {
        return -EINVAL;
    }
    if (notify_rel_off >= (uint64_t)dev->caps.notify.length ||
        (uint64_t)dev->caps.notify.length - notify_rel_off < 2U) {
        return -ERANGE;
    }
    dev->notify_io.write16(dev->notify_io.ctx, notify_rel_off, q_index);
    return EOK;
}
