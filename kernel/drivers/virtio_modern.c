#include "zefite/drivers/virtio_modern.h"
#include "zefite/kstring.h"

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
