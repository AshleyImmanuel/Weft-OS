#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

typedef struct pci_bus_state {
    pci_device_t devices[PCI_MAX_DEVICES];
    size_t       device_count;
    pci_io_ops_t ops;
    bool         has_ops;
    bool         initialized;
    spinlock_t   lock;
} pci_bus_state_t;

static pci_bus_state_t g_pci;

#if !defined(ZEFITE_HOST_TEST)
static uint32_t pci_make_address(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    return (1U << 31) |
           ((uint32_t)bus << 16) |
           ((uint32_t)(dev & 0x1FU) << 11) |
           ((uint32_t)(func & 0x07U) << 8) |
           ((uint32_t)(offset & 0xFCU));
}

static uint32_t hw_pci_read32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    (void)ctx;
    outl(PCI_CONFIG_ADDR_PORT, pci_make_address(bus, dev, func, offset));
    return inl(PCI_CONFIG_DATA_PORT);
}

static void hw_pci_write32(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    (void)ctx;
    outl(PCI_CONFIG_ADDR_PORT, pci_make_address(bus, dev, func, offset));
    outl(PCI_CONFIG_DATA_PORT, val);
}

static const pci_io_ops_t g_hw_pci_ops = {
    .read32  = hw_pci_read32,
    .write32 = hw_pci_write32,
    .ctx     = NULL
};
#endif

uint32_t pci_cfg_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    if (!g_pci.has_ops || !g_pci.ops.read32) {
        return 0xFFFFFFFFU;
    }
    return g_pci.ops.read32(g_pci.ops.ctx, bus, dev, func, (uint8_t)(offset & 0xFCU));
}

uint16_t pci_cfg_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t v = pci_cfg_read32(bus, dev, func, (uint8_t)(offset & 0xFCU));
    return (uint16_t)((v >> ((offset & 2U) * 8U)) & 0xFFFFU);
}

uint8_t pci_cfg_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t v = pci_cfg_read32(bus, dev, func, (uint8_t)(offset & 0xFCU));
    return (uint8_t)((v >> ((offset & 3U) * 8U)) & 0xFFU);
}

void pci_cfg_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    if (!g_pci.has_ops || !g_pci.ops.write32) {
        return;
    }
    g_pci.ops.write32(g_pci.ops.ctx, bus, dev, func, (uint8_t)(offset & 0xFCU), val);
}

void pci_cfg_write16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint16_t val) {
    uint8_t aligned = (uint8_t)(offset & 0xFCU);
    uint32_t shift = (uint32_t)(offset & 2U) * 8U;
    uint32_t cur = pci_cfg_read32(bus, dev, func, aligned);
    cur = (cur & ~(0xFFFFU << shift)) | ((uint32_t)val << shift);
    pci_cfg_write32(bus, dev, func, aligned, cur);
}

static void pci_probe_bars(pci_device_t *pdev) {
    /* Only size BARs on standard endpoint devices (type 0), skip host bridges */
    if ((pdev->header_type & 0x7FU) != 0x00U ||
        (pdev->class_code == PCI_CLASS_BRIDGE && pdev->subclass == PCI_SUBCLASS_HOST)) {
        return;
    }

    uint16_t orig_cmd = pci_cfg_read16(pdev->bus, pdev->dev, pdev->func, PCI_REG_COMMAND);
    uint16_t masked_cmd = (uint16_t)(orig_cmd & ~(PCI_CMD_IO_SPACE | PCI_CMD_MEM_SPACE));
    if (masked_cmd != orig_cmd) {
        pci_cfg_write16(pdev->bus, pdev->dev, pdev->func, PCI_REG_COMMAND, masked_cmd);
    }

    for (uint8_t i = 0; i < PCI_MAX_BARS; i++) {
        uint8_t reg = (uint8_t)(PCI_REG_BAR0 + (i * 4U));
        uint32_t orig_lo = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, reg);

        pci_cfg_write32(pdev->bus, pdev->dev, pdev->func, reg, 0xFFFFFFFFU);
        uint32_t mask_lo = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, reg);
        pci_cfg_write32(pdev->bus, pdev->dev, pdev->func, reg, orig_lo);

        if (mask_lo == 0U || mask_lo == 0xFFFFFFFFU) {
            continue;
        }

        if ((orig_lo & 0x01U) != 0U) {
            uint32_t addr_mask = mask_lo & 0xFFFFFFFCU;
            uint32_t size = (~addr_mask) + 1U;
            pdev->bars[i].base = (uint64_t)(orig_lo & 0xFFFFFFFCU);
            pdev->bars[i].size = (uint64_t)size;
            pdev->bars[i].is_io = true;
            pdev->bars[i].is_64bit = false;
            pdev->bars[i].prefetchable = false;
            pdev->bars[i].valid = (size > 0U);
        } else {
            uint8_t mem_type = (uint8_t)((orig_lo >> 1) & 0x03U);
            bool is_64 = (mem_type == 0x02U) && (i + 1U < PCI_MAX_BARS);
            bool prefetch = ((orig_lo & (1U << 3)) != 0U);

            if (is_64) {
                uint8_t reg_hi = (uint8_t)(PCI_REG_BAR0 + ((i + 1U) * 4U));
                uint32_t orig_hi = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, reg_hi);
                pci_cfg_write32(pdev->bus, pdev->dev, pdev->func, reg_hi, 0xFFFFFFFFU);
                uint32_t mask_hi = pci_cfg_read32(pdev->bus, pdev->dev, pdev->func, reg_hi);
                pci_cfg_write32(pdev->bus, pdev->dev, pdev->func, reg_hi, orig_hi);

                uint64_t full_base = ((uint64_t)orig_hi << 32) | (uint64_t)(orig_lo & 0xFFFFFFF0U);
                uint64_t full_mask = ((uint64_t)mask_hi << 32) | (uint64_t)(mask_lo & 0xFFFFFFF0U);
                uint64_t size = (~full_mask) + 1ULL;

                pdev->bars[i].base = full_base;
                pdev->bars[i].size = size;
                pdev->bars[i].is_io = false;
                pdev->bars[i].is_64bit = true;
                pdev->bars[i].prefetchable = prefetch;
                pdev->bars[i].valid = (size > 0ULL);
                i++; /* 64-bit BAR consumes next slot */
            } else {
                uint32_t addr_mask = mask_lo & 0xFFFFFFF0U;
                uint32_t size = (~addr_mask) + 1U;
                pdev->bars[i].base = (uint64_t)(orig_lo & 0xFFFFFFF0U);
                pdev->bars[i].size = (uint64_t)size;
                pdev->bars[i].is_io = false;
                pdev->bars[i].is_64bit = false;
                pdev->bars[i].prefetchable = prefetch;
                pdev->bars[i].valid = (size > 0U);
            }
        }
    }

    if (masked_cmd != orig_cmd) {
        pci_cfg_write16(pdev->bus, pdev->dev, pdev->func, PCI_REG_COMMAND, orig_cmd);
    }
}

static void pci_scan_function(uint8_t bus, uint8_t dev, uint8_t func) {
    if (g_pci.device_count >= PCI_MAX_DEVICES) {
        return;
    }

    uint32_t id_reg = pci_cfg_read32(bus, dev, func, PCI_REG_VENDOR_ID);
    uint16_t vendor = (uint16_t)(id_reg & 0xFFFFU);
    if (vendor == PCI_VENDOR_INVALID || vendor == 0x0000U) {
        return;
    }

    pci_device_t *pdev = &g_pci.devices[g_pci.device_count++];
    kmemset(pdev, 0, sizeof(*pdev));

    pdev->bus = bus;
    pdev->dev = dev;
    pdev->func = func;
    pdev->vendor_id = vendor;
    pdev->device_id = (uint16_t)((id_reg >> 16) & 0xFFFFU);

    uint32_t class_reg = pci_cfg_read32(bus, dev, func, PCI_REG_REVISION_ID);
    pdev->revision_id = (uint8_t)(class_reg & 0xFFU);
    pdev->prog_if     = (uint8_t)((class_reg >> 8) & 0xFFU);
    pdev->subclass    = (uint8_t)((class_reg >> 16) & 0xFFU);
    pdev->class_code  = (uint8_t)((class_reg >> 24) & 0xFFU);

    pdev->header_type = pci_cfg_read8(bus, dev, func, PCI_REG_HEADER_TYPE);
    pdev->irq_line    = pci_cfg_read8(bus, dev, func, PCI_REG_IRQ_LINE);
    pdev->irq_pin     = pci_cfg_read8(bus, dev, func, PCI_REG_IRQ_PIN);

    pci_probe_bars(pdev);
}

int pci_init_with_ops(const pci_io_ops_t *ops) {
    if (!ops || !ops->read32 || !ops->write32) {
        return -EINVAL;
    }

    pci_reset();
    g_pci.ops = *ops;
    g_pci.has_ops = true;

    for (uint16_t bus = 0; bus < 256U; bus++) {
        for (uint8_t dev = 0; dev < 32U; dev++) {
            uint16_t vendor = pci_cfg_read16((uint8_t)bus, dev, 0U, PCI_REG_VENDOR_ID);
            if (vendor == PCI_VENDOR_INVALID || vendor == 0x0000U) {
                continue;
            }
            pci_scan_function((uint8_t)bus, dev, 0U);
            uint8_t hdr = pci_cfg_read8((uint8_t)bus, dev, 0U, PCI_REG_HEADER_TYPE);
            if ((hdr & 0x80U) != 0U) {
                for (uint8_t func = 1U; func < 8U; func++) {
                    pci_scan_function((uint8_t)bus, dev, func);
                }
            }
        }
    }

    g_pci.initialized = true;
    return EOK;
}

int pci_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    return pci_init_with_ops(&g_hw_pci_ops);
#endif
}

void pci_reset(void) {
    kmemset(&g_pci, 0, sizeof(g_pci));
    spinlock_init(&g_pci.lock);
}

size_t pci_get_device_count(void) {
    return g_pci.device_count;
}

const pci_device_t *pci_get_device(size_t index) {
    if (index >= g_pci.device_count) {
        return NULL;
    }
    return &g_pci.devices[index];
}

const pci_device_t *pci_find_by_id(uint16_t vendor_id, uint16_t device_id, size_t start_index) {
    for (size_t i = start_index; i < g_pci.device_count; i++) {
        if (g_pci.devices[i].vendor_id == vendor_id &&
            g_pci.devices[i].device_id == device_id) {
            return &g_pci.devices[i];
        }
    }
    return NULL;
}

const pci_device_t *pci_find_by_class(uint8_t class_code, uint8_t subclass, int prog_if, size_t start_index) {
    for (size_t i = start_index; i < g_pci.device_count; i++) {
        const pci_device_t *d = &g_pci.devices[i];
        if (d->class_code == class_code && d->subclass == subclass) {
            if (prog_if < 0 || d->prog_if == (uint8_t)prog_if) {
                return d;
            }
        }
    }
    return NULL;
}

static int pci_set_command_bits(const pci_device_t *pdev, uint16_t bits) {
    if (!pdev || !g_pci.initialized) {
        return -EINVAL;
    }
    spinlock_acquire(&g_pci.lock);
    uint16_t cmd = pci_cfg_read16(pdev->bus, pdev->dev, pdev->func, PCI_REG_COMMAND);
    cmd |= bits;
    pci_cfg_write16(pdev->bus, pdev->dev, pdev->func, PCI_REG_COMMAND, cmd);
    spinlock_release(&g_pci.lock);
    return EOK;
}

int pci_enable_io(const pci_device_t *pdev) {
    return pci_set_command_bits(pdev, PCI_CMD_IO_SPACE);
}

int pci_enable_mmio(const pci_device_t *pdev) {
    return pci_set_command_bits(pdev, PCI_CMD_MEM_SPACE);
}

int pci_enable_bus_master(const pci_device_t *pdev) {
    return pci_set_command_bits(pdev, PCI_CMD_BUS_MASTER);
}

uint8_t pci_find_cap(const pci_device_t *pdev, uint8_t cap_id, uint8_t start_offset) {
    if (!pdev || !g_pci.initialized) {
        return 0U;
    }
    uint16_t status = pci_cfg_read16(pdev->bus, pdev->dev, pdev->func, PCI_REG_STATUS);
    if ((status & PCI_STATUS_CAP_LIST) == 0U) {
        return 0U;
    }

    uint8_t ptr = (start_offset == 0U)
                      ? pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, PCI_REG_CAP_PTR)
                      : pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, (uint8_t)(start_offset + 1U));
    ptr &= 0xFCU;

    for (uint8_t step = 0U; step < PCI_CAP_LIST_MAX_STEPS && ptr >= 0x40U && ptr <= 0xFCU; step++) {
        uint8_t id = pci_cfg_read8(pdev->bus, pdev->dev, pdev->func, ptr);
        if (id == cap_id) {
            return ptr;
        }
        uint8_t next = (uint8_t)(pci_cfg_read8(pdev->bus, pdev->dev, pdev->func,
                                               (uint8_t)(ptr + 1U)) & 0xFCU);
        if (next == 0U || next == ptr) {
            break;
        }
        ptr = next;
    }
    return 0U;
}
