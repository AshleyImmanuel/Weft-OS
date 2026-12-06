#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/pci.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

typedef struct mock_pci_fn {
    bool     present;
    uint32_t regs[16];     /* 64 bytes of standard config space */
    uint32_t bar_masks[6]; /* Write-1s masks for BAR0..BAR5 */
} mock_pci_fn_t;

typedef struct mock_pci_bus {
    mock_pci_fn_t slots[2][4][8]; /* buses 0..1, devs 0..3, funcs 0..7 */
} mock_pci_bus_t;

static mock_pci_fn_t *mock_lookup(mock_pci_bus_t *b, uint8_t bus, uint8_t dev, uint8_t func) {
    if (bus >= 2 || dev >= 4 || func >= 8) {
        return NULL;
    }
    mock_pci_fn_t *fn = &b->slots[bus][dev][func];
    return fn->present ? fn : NULL;
}

static uint32_t mock_read32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    mock_pci_fn_t *fn = mock_lookup((mock_pci_bus_t *)ctx, bus, dev, func);
    if (!fn || (offset >> 2) >= 16U) {
        return 0xFFFFFFFFU;
    }
    return fn->regs[offset >> 2];
}

static void mock_write32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    mock_pci_fn_t *fn = mock_lookup((mock_pci_bus_t *)ctx, bus, dev, func);
    if (!fn || (offset >> 2) >= 16U) {
        return;
    }
    uint8_t idx = (uint8_t)(offset >> 2);
    if (idx >= 4U && idx <= 9U) {
        uint8_t bar_idx = (uint8_t)(idx - 4U);
        if (val == 0xFFFFFFFFU) {
            uint32_t type_bits = fn->regs[idx] & ((fn->regs[idx] & 1U) ? 0x3U : 0xFU);
            fn->regs[idx] = fn->bar_masks[bar_idx] | type_bits;
        } else {
            fn->regs[idx] = val;
        }
    } else {
        fn->regs[idx] = val;
    }
}

static void setup_mock_fn(mock_pci_fn_t *fn, uint16_t vendor, uint16_t device,
                          uint8_t cls, uint8_t sub, uint8_t pif, uint8_t hdr, uint8_t irq) {
    memset(fn, 0, sizeof(*fn));
    fn->present = true;
    fn->regs[0] = ((uint32_t)device << 16) | vendor;
    fn->regs[1] = PCI_CMD_IO_SPACE | PCI_CMD_MEM_SPACE;
    fn->regs[2] = ((uint32_t)cls << 24) | ((uint32_t)sub << 16) | ((uint32_t)pif << 8) | 0x01U;
    fn->regs[3] = ((uint32_t)hdr << 16);
    fn->regs[15] = (1U << 8) | irq;
}

static void test_pci_invalid_args(void) {
    pci_io_ops_t bad_ops = { NULL, mock_write32, NULL };
    TEST_ASSERT(pci_init_with_ops(NULL) == -EINVAL);
    TEST_ASSERT(pci_init_with_ops(&bad_ops) == -EINVAL);
    TEST_ASSERT(pci_enable_bus_master(NULL) == -EINVAL);
    TEST_ASSERT(pci_get_device(0) == NULL);
}

static void test_pci_scan_bars_and_enable(void) {
    mock_pci_bus_t bus;
    memset(&bus, 0, sizeof(bus));

    /* 00:00.0 Host bridge (multi-function bit clear, BAR sizing skipped) */
    setup_mock_fn(&bus.slots[0][0][0], 0x8086, 0x29C0, PCI_CLASS_BRIDGE, PCI_SUBCLASS_HOST, 0x00, 0x00, 0);

    /* 00:01.0 Multi-function device: AHCI SATA on func 0, NVMe on func 1 */
    setup_mock_fn(&bus.slots[0][1][0], 0x8086, 0x2922, PCI_CLASS_STORAGE, PCI_SUBCLASS_SATA, PCI_PROGIF_AHCI, 0x80, 11);
    bus.slots[0][1][0].regs[9] = 0xFEBD0000U;      /* BAR5 MMIO32 */
    bus.slots[0][1][0].bar_masks[5] = 0xFFFFF000U; /* 4 KiB */

    setup_mock_fn(&bus.slots[0][1][1], 0x1B36, 0x0010, PCI_CLASS_STORAGE, PCI_SUBCLASS_NVME, PCI_PROGIF_NVME, 0x00, 10);
    bus.slots[0][1][1].regs[4] = 0x1000000CU;      /* BAR0 64-bit prefetchable MMIO */
    bus.slots[0][1][1].regs[5] = 0x00000002U;      /* High 32 bits */
    bus.slots[0][1][1].bar_masks[0] = 0xFFFFC000U; /* 16 KiB */
    bus.slots[0][1][1].bar_masks[1] = 0xFFFFFFFFU;

    /* 00:02.0 VirtIO-Net with I/O BAR0 */
    setup_mock_fn(&bus.slots[0][2][0], 0x1AF4, 0x1000, PCI_CLASS_NET, 0x00, 0x00, 0x00, 9);
    bus.slots[0][2][0].regs[4] = 0xC001U;          /* BAR0 I/O at 0xC000 */
    bus.slots[0][2][0].bar_masks[0] = 0xFFFFFFE0U; /* 32 bytes */

    pci_io_ops_t ops = { mock_read32, mock_write32, &bus };
    TEST_ASSERT(pci_init_with_ops(&ops) == EOK);
    TEST_ASSERT(pci_get_device_count() == 4);

    const pci_device_t *ahci = pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_SATA, PCI_PROGIF_AHCI, 0);
    TEST_ASSERT(ahci != NULL);
    TEST_ASSERT(ahci->vendor_id == 0x8086 && ahci->device_id == 0x2922);
    TEST_ASSERT(ahci->bars[5].valid && !ahci->bars[5].is_io);
    TEST_ASSERT(ahci->bars[5].base == 0xFEBD0000ULL && ahci->bars[5].size == 4096ULL);

    const pci_device_t *nvme = pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_NVME, -1, 0);
    TEST_ASSERT(nvme != NULL && nvme->func == 1);
    TEST_ASSERT(nvme->bars[0].valid && nvme->bars[0].is_64bit && nvme->bars[0].prefetchable);
    TEST_ASSERT(nvme->bars[0].base == 0x0000000210000000ULL);
    TEST_ASSERT(nvme->bars[0].size == 16384ULL);
    TEST_ASSERT(!nvme->bars[1].valid);

    const pci_device_t *virtio = pci_find_by_id(0x1AF4, 0x1000, 0);
    TEST_ASSERT(virtio != NULL);
    TEST_ASSERT(virtio->bars[0].valid && virtio->bars[0].is_io);
    TEST_ASSERT(virtio->bars[0].base == 0xC000ULL && virtio->bars[0].size == 32ULL);

    /* Ensure BAR probe restored original BAR & command values, and bus mastering works */
    TEST_ASSERT(bus.slots[0][1][0].regs[9] == 0xFEBD0000U);
    TEST_ASSERT((bus.slots[0][1][0].regs[1] & PCI_CMD_BUS_MASTER) == 0);
    TEST_ASSERT(pci_enable_bus_master(ahci) == EOK);
    TEST_ASSERT((bus.slots[0][1][0].regs[1] & PCI_CMD_BUS_MASTER) != 0);

    pci_reset();
    TEST_ASSERT(pci_get_device_count() == 0);
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: PCI Bus Enumerator ===\n");
    test_pci_invalid_args();
    test_pci_scan_bars_and_enable();
    printf("[PASS] unit_tests_pci\n");
    return 0;
}
