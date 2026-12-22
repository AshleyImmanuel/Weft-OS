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

int main(void) {
    test_parse_all_caps_and_notify_offset();
    test_rejects_cycles_overflow_io_bar_and_missing_required();
    printf("unit_tests_virtio_modern: all tests passed\n");
    return 0;
}
