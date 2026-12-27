#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/virtio_modern.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

typedef struct mock_cfg {
    uint8_t space[256];
} mock_cfg_t;

static uint32_t mock_cfg_read32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    mock_cfg_t *c = (mock_cfg_t *)ctx;
    if (bus != 0U || dev != 3U || func != 0U || (uint16_t)offset + 4U > 256U) {
        return 0xFFFFFFFFU;
    }
    uint32_t v = 0U;
    memcpy(&v, &c->space[offset], 4U);
    return v;
}

static void mock_cfg_write32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    mock_cfg_t *c = (mock_cfg_t *)ctx;
    if (bus != 0U || dev != 3U || func != 0U || (uint16_t)offset + 4U > 256U) {
        return;
    }
    memcpy(&c->space[offset], &val, 4U);
}

static void put_u16(mock_cfg_t *c, uint8_t off, uint16_t v) { memcpy(&c->space[off], &v, 2U); }
static void put_u32(mock_cfg_t *c, uint8_t off, uint32_t v) { memcpy(&c->space[off], &v, 4U); }

static void init_modern_dev(mock_cfg_t *c, uint16_t dev_id) {
    memset(c, 0x00, sizeof(*c));
    put_u16(c, PCI_REG_VENDOR_ID, VIRTIO_PCI_VENDOR_ID);
    put_u16(c, PCI_REG_DEVICE_ID, dev_id);
    put_u16(c, PCI_REG_STATUS, PCI_STATUS_CAP_LIST);
    c->space[PCI_REG_HEADER_TYPE] = 0x00U;
    c->space[PCI_REG_CLASS_CODE]  = PCI_CLASS_NET;
    c->space[PCI_REG_CAP_PTR]     = 0x40U;
    /* 64-bit MMIO BAR4 (4 * 4 + 0x10 = 0x20) mapped at 0xFE000000 (size 0x4000). */
    put_u32(c, 0x20U, 0xFE000004U);
    put_u32(c, 0x24U, 0x00000000U);
}

static void write_virtio_cap(mock_cfg_t *c, uint8_t off, uint8_t next,
                             uint8_t cap_len, uint8_t cfg_type, uint8_t bar,
                             uint32_t bar_off, uint32_t length) {
    c->space[off + 0U] = PCI_CAP_ID_VENDOR;
    c->space[off + 1U] = next;
    c->space[off + 2U] = cap_len;
    c->space[off + 3U] = cfg_type;
    c->space[off + 4U] = bar;
    put_u32(c, (uint8_t)(off + 8U), bar_off);
    put_u32(c, (uint8_t)(off + 12U), length);
}

static const pci_device_t *setup_bus(mock_cfg_t *c, uint64_t bar4_size) {
    pci_io_ops_t ops = { .read32 = mock_cfg_read32, .write32 = mock_cfg_write32, .ctx = c };
    TEST_ASSERT(pci_init_with_ops(&ops) == EOK);
    pci_device_t *pdev = (pci_device_t *)pci_find_by_id(VIRTIO_PCI_VENDOR_ID,
                                                        VIRTIO_PCI_DEV_NET_MODERN, 0U);
    TEST_ASSERT(pdev != NULL);
    /* Populate BAR4 decoded size cleanly (mock write32 skips size-mask emulation). */
    pdev->bars[4].valid    = true;
    pdev->bars[4].is_io    = false;
    pdev->bars[4].is_64bit = true;
    pdev->bars[4].base     = 0xFE000000ULL;
    pdev->bars[4].size     = bar4_size;
    return pdev;
}

static void test_parse_all_caps_and_notify_offset(void) {
    mock_cfg_t c;
    init_modern_dev(&c, VIRTIO_PCI_DEV_NET_MODERN);

    write_virtio_cap(&c, 0x40U, 0x50U, 16U, VIRTIO_PCI_CAP_COMMON_CFG, 4U, 0x0000U, 0x1000U);
    write_virtio_cap(&c, 0x50U, 0x64U, 20U, VIRTIO_PCI_CAP_NOTIFY_CFG, 4U, 0x1000U, 0x1000U);
    put_u32(&c, 0x50U + 16U, 4U); /* notify_off_multiplier = 4 */
    write_virtio_cap(&c, 0x64U, 0x74U, 16U, VIRTIO_PCI_CAP_ISR_CFG,    4U, 0x2000U, 0x1000U);
    write_virtio_cap(&c, 0x74U, 0x00U, 16U, VIRTIO_PCI_CAP_DEVICE_CFG, 4U, 0x3000U, 0x1000U);

    const pci_device_t *pdev = setup_bus(&c, 0x4000ULL);
    virtio_modern_caps_t caps;
    TEST_ASSERT(virtio_modern_parse_caps(pdev, &caps) == EOK);
    TEST_ASSERT(caps.common.present && caps.common.bar == 4U && caps.common.offset == 0x0000U);
    TEST_ASSERT(caps.notify.present && caps.notify.bar == 4U && caps.notify_off_multiplier == 4U);
    TEST_ASSERT(caps.isr.present && caps.isr.offset == 0x2000U);
    TEST_ASSERT(caps.device.present && caps.device.offset == 0x3000U);

    uint64_t notify_off = 0U;
    TEST_ASSERT(virtio_modern_notify_offset(&caps, 0U, &notify_off) == EOK);
    TEST_ASSERT(notify_off == 0x1000ULL);
    TEST_ASSERT(virtio_modern_notify_offset(&caps, 3U, &notify_off) == EOK);
    TEST_ASSERT(notify_off == 0x100CULL);
    /* Doorbell past notify region end rejected. */
    TEST_ASSERT(virtio_modern_notify_offset(&caps, 1024U, &notify_off) == -ERANGE);
}

static void test_rejects_cycles_overflow_io_bar_and_missing_required(void) {
    mock_cfg_t c;
    init_modern_dev(&c, VIRTIO_PCI_DEV_NET_MODERN);

    /* Self-looping cycle at 0x40 (common only, notify/isr missing). */
    write_virtio_cap(&c, 0x40U, 0x40U, 16U, VIRTIO_PCI_CAP_COMMON_CFG, 4U, 0x0000U, 0x1000U);
    const pci_device_t *pdev = setup_bus(&c, 0x4000ULL);
    virtio_modern_caps_t caps;
    TEST_ASSERT(virtio_modern_parse_caps(pdev, &caps) == -ENOENT);
    TEST_ASSERT(caps.common.present && !caps.notify.present);

    /* Overflowing offset + length rejected. */
    init_modern_dev(&c, VIRTIO_PCI_DEV_NET_MODERN);
    write_virtio_cap(&c, 0x40U, 0x50U, 16U, VIRTIO_PCI_CAP_COMMON_CFG, 4U, 0xFFFFFFF0U, 0x100U);
    write_virtio_cap(&c, 0x50U, 0x64U, 20U, VIRTIO_PCI_CAP_NOTIFY_CFG, 4U, 0x1000U, 0x1000U);
    write_virtio_cap(&c, 0x64U, 0x00U, 16U, VIRTIO_PCI_CAP_ISR_CFG,    4U, 0x2000U, 0x1000U);
    pdev = setup_bus(&c, 0x4000ULL);
    TEST_ASSERT(virtio_modern_parse_caps(pdev, &caps) == -ENOENT);
    TEST_ASSERT(!caps.common.present);

    /* Truncated NOTIFY capability (< 20 bytes) ignored. */
    init_modern_dev(&c, VIRTIO_PCI_DEV_NET_MODERN);
    write_virtio_cap(&c, 0x40U, 0x50U, 16U, VIRTIO_PCI_CAP_COMMON_CFG, 4U, 0x0000U, 0x1000U);
    write_virtio_cap(&c, 0x50U, 0x64U, 16U, VIRTIO_PCI_CAP_NOTIFY_CFG, 4U, 0x1000U, 0x1000U);
    write_virtio_cap(&c, 0x64U, 0x00U, 16U, VIRTIO_PCI_CAP_ISR_CFG,    4U, 0x2000U, 0x1000U);
    pdev = setup_bus(&c, 0x4000ULL);
    TEST_ASSERT(virtio_modern_parse_caps(pdev, &caps) == -ENOENT);
    TEST_ASSERT(!caps.notify.present);

    /* Invalid/NULL args rejected. */
    TEST_ASSERT(virtio_modern_parse_caps(NULL, &caps) == -EINVAL);
    TEST_ASSERT(virtio_modern_parse_caps(pdev, NULL) == -EINVAL);
    TEST_ASSERT(virtio_modern_notify_offset(&caps, 0U, NULL) == -EINVAL);
}

typedef struct mock_common {
    uint32_t dev_feat_sel;
    uint32_t dev_feat[2];
    uint32_t drv_feat_sel;
    uint32_t drv_feat[2];
    uint16_t queue_sel;
    uint16_t queue_size[2];
    uint16_t queue_msix[2];
    uint16_t queue_enable[2];
    uint16_t queue_notify_off[2];
    uint32_t desc_lo[2], desc_hi[2];
    uint32_t drv_lo[2], drv_hi[2];
    uint32_t dev_lo[2], dev_hi[2];
    uint8_t  status;
    bool     reject_features_ok;
    bool     reject_queue_enable;
    uint64_t last_notify_off;
    uint16_t last_notify_q;
    uint32_t notify_count;
} mock_common_t;

static uint8_t mc_r8(void *ctx, uint64_t off) {
    mock_common_t *m = (mock_common_t *)ctx;
    return (off == VIRTIO_COMMON_DEV_STATUS) ? m->status : 0U;
}
static uint16_t mc_r16(void *ctx, uint64_t off) {
    mock_common_t *m = (mock_common_t *)ctx;
    uint16_t q = (m->queue_sel < 2U) ? m->queue_sel : 0U;
    switch (off) {
    case VIRTIO_COMMON_QUEUE_SIZE:       return m->queue_size[q];
    case VIRTIO_COMMON_QUEUE_ENABLE:     return m->queue_enable[q];
    case VIRTIO_COMMON_QUEUE_NOTIFY_OFF: return m->queue_notify_off[q];
    default: return 0U;
    }
}
static uint32_t mc_r32(void *ctx, uint64_t off) {
    mock_common_t *m = (mock_common_t *)ctx;
    if (off == VIRTIO_COMMON_DEV_FEAT) {
        return (m->dev_feat_sel < 2U) ? m->dev_feat[m->dev_feat_sel] : 0U;
    }
    return 0U;
}
static void mc_w8(void *ctx, uint64_t off, uint8_t val) {
    mock_common_t *m = (mock_common_t *)ctx;
    if (off == VIRTIO_COMMON_DEV_STATUS) {
        if (m->reject_features_ok && (val & VIRTIO_STATUS_FEATURES_OK) != 0U) {
            val = (uint8_t)(val & ~VIRTIO_STATUS_FEATURES_OK);
        }
        m->status = val;
    }
}
static void mc_w16(void *ctx, uint64_t off, uint16_t val) {
    mock_common_t *m = (mock_common_t *)ctx;
    uint16_t q = (m->queue_sel < 2U) ? m->queue_sel : 0U;
    switch (off) {
    case VIRTIO_COMMON_QUEUE_SEL:      m->queue_sel = val; break;
    case VIRTIO_COMMON_QUEUE_SIZE:     m->queue_size[q] = val; break;
    case VIRTIO_COMMON_QUEUE_MSIX_VEC: m->queue_msix[q] = val; break;
    case VIRTIO_COMMON_QUEUE_ENABLE:
        m->queue_enable[q] = m->reject_queue_enable ? 0U : val;
        break;
    default: break;
    }
}
static void mc_w32(void *ctx, uint64_t off, uint32_t val) {
    mock_common_t *m = (mock_common_t *)ctx;
    uint16_t q = (m->queue_sel < 2U) ? m->queue_sel : 0U;
    switch (off) {
    case VIRTIO_COMMON_DEV_FEAT_SEL: m->dev_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT_SEL: m->drv_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT:
        if (m->drv_feat_sel < 2U) { m->drv_feat[m->drv_feat_sel] = val; }
        break;
    case VIRTIO_COMMON_QUEUE_DESC_LO: m->desc_lo[q] = val; break;
    case VIRTIO_COMMON_QUEUE_DESC_HI: m->desc_hi[q] = val; break;
    case VIRTIO_COMMON_QUEUE_DRV_LO:  m->drv_lo[q] = val; break;
    case VIRTIO_COMMON_QUEUE_DRV_HI:  m->drv_hi[q] = val; break;
    case VIRTIO_COMMON_QUEUE_DEV_LO:  m->dev_lo[q] = val; break;
    case VIRTIO_COMMON_QUEUE_DEV_HI:  m->dev_hi[q] = val; break;
    default: break;
    }
}

static void mn_w16(void *ctx, uint64_t off, uint16_t val) {
    mock_common_t *m = (mock_common_t *)ctx;
    m->last_notify_off = off;
    m->last_notify_q = val;
    m->notify_count++;
}

static void test_transport_helpers(void) {
    mock_common_t mc;
    memset(&mc, 0, sizeof(mc));
    mc.status = VIRTIO_STATUS_DRIVER_OK;
    mc.dev_feat[0] = 0x00000240U;
    mc.dev_feat[1] = VIRTIO_F_VERSION_1_HI;
    mc.queue_size[0] = 256U;
    mc.queue_notify_off[0] = 3U;

    virtio_modern_dev_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.caps.common.present = true;
    dev.caps.common.length = VIRTIO_COMMON_MIN_LEN;
    dev.caps.notify.present = true;
    dev.caps.notify.offset = 0x1000U;
    dev.caps.notify.length = 0x100U;
    dev.caps.notify_off_multiplier = 4U;
    dev.common_io = (virtio_modern_io_ops_t){
        .read8 = mc_r8, .read16 = mc_r16, .read32 = mc_r32,
        .write8 = mc_w8, .write16 = mc_w16, .write32 = mc_w32, .ctx = &mc
    };
    dev.notify_io = (virtio_modern_io_ops_t){
        .read8 = mc_r8, .read16 = mc_r16, .read32 = mc_r32,
        .write8 = mc_w8, .write16 = mn_w16, .write32 = mc_w32, .ctx = &mc
    };

    TEST_ASSERT(virtio_modern_reset(&dev) == EOK);
    TEST_ASSERT(mc.status == 0U);

    uint32_t neg_lo = 0U, neg_hi = 0U;
    TEST_ASSERT(virtio_modern_negotiate_features(&dev, 0x00000200U, 0U, &neg_lo, &neg_hi) == EOK);
    TEST_ASSERT(neg_lo == 0x00000200U);
    TEST_ASSERT(neg_hi == VIRTIO_F_VERSION_1_HI);
    TEST_ASSERT((mc.status & VIRTIO_STATUS_FEATURES_OK) != 0U);

    size_t avail_off = 0U, used_off = 0U, total = 0U;
    virtio_modern_calc_ring_layout(64U, 16U, &avail_off, &used_off, &total);
    TEST_ASSERT(avail_off == 1024U);
    TEST_ASSERT((used_off & 3U) == 0U && used_off >= avail_off + 6U + 128U);
    TEST_ASSERT((total & 4095U) == 0U && total >= used_off + 6U + 512U);

    uint16_t chosen = 0U;
    TEST_ASSERT(virtio_modern_query_queue_size(&dev, 0U, 64U, &chosen) == EOK);
    TEST_ASSERT(chosen == 64U && mc.queue_size[0] == 64U);

    /* Unaligned physical addresses rejected. */
    uint64_t rel_off = 0U;
    TEST_ASSERT(virtio_modern_enable_queue(&dev, 0U, 0x1001ULL, 0x2000ULL, 0x3000ULL, &rel_off) == -EINVAL);
    TEST_ASSERT(virtio_modern_enable_queue(&dev, 0U, 0x1000ULL, 0x2001ULL, 0x3000ULL, &rel_off) == -EINVAL);
    TEST_ASSERT(virtio_modern_enable_queue(&dev, 0U, 0x1000ULL, 0x2000ULL, 0x3002ULL, &rel_off) == -EINVAL);

    TEST_ASSERT(virtio_modern_enable_queue(&dev, 0U, 0x100000010ULL, 0x200000002ULL,
                                           0x300000004ULL, &rel_off) == EOK);
    TEST_ASSERT(mc.queue_msix[0] == VIRTIO_COMMON_NO_VECTOR);
    TEST_ASSERT(mc.desc_hi[0] == 1U && mc.desc_lo[0] == 0x00000010U);
    TEST_ASSERT(mc.drv_hi[0] == 2U && mc.drv_lo[0] == 0x00000002U);
    TEST_ASSERT(mc.dev_hi[0] == 3U && mc.dev_lo[0] == 0x00000004U);
    TEST_ASSERT(mc.queue_enable[0] == 1U);
    TEST_ASSERT(rel_off == 12ULL);

    TEST_ASSERT(virtio_modern_notify_queue(&dev, rel_off, 0U) == EOK);
    TEST_ASSERT(mc.notify_count == 1U && mc.last_notify_off == 12ULL && mc.last_notify_q == 0U);
    TEST_ASSERT(virtio_modern_notify_queue(&dev, 0xFFULL, 0U) == -ERANGE);

    virtio_modern_set_driver_ok(&dev);
    TEST_ASSERT((mc.status & VIRTIO_STATUS_DRIVER_OK) != 0U);

    /* Rejects device without VIRTIO_F_VERSION_1. */
    mc.dev_feat[1] = 0U;
    TEST_ASSERT(virtio_modern_negotiate_features(&dev, 0U, 0U, &neg_lo, &neg_hi) == -ENOTSUP);
    TEST_ASSERT((mc.status & VIRTIO_STATUS_FAILED) != 0U);

    /* Rejects device clearing FEATURES_OK. */
    mc.dev_feat[1] = VIRTIO_F_VERSION_1_HI;
    mc.reject_features_ok = true;
    TEST_ASSERT(virtio_modern_negotiate_features(&dev, 0U, 0U, &neg_lo, &neg_hi) == -ENOTSUP);
    TEST_ASSERT((mc.status & VIRTIO_STATUS_FAILED) != 0U);
    mc.reject_features_ok = false;

    /* Rejects non-power-of-two queue size and failed queue_enable readback. */
    mc.queue_size[0] = 6U;
    TEST_ASSERT(virtio_modern_query_queue_size(&dev, 0U, 64U, &chosen) == -ENOTSUP);
    mc.queue_size[0] = 16U;
    mc.reject_queue_enable = true;
    TEST_ASSERT(virtio_modern_enable_queue(&dev, 0U, 0x1000ULL, 0x2000ULL, 0x3000ULL, &rel_off) == -EIO);
}

int main(void) {
    test_parse_all_caps_and_notify_offset();
    test_rejects_cycles_overflow_io_bar_and_missing_required();
    test_transport_helpers();
    printf("unit_tests_virtio_modern: all tests passed\n");
    return 0;
}
