#ifndef ZEFITE_DRIVERS_PCI_H
#define ZEFITE_DRIVERS_PCI_H

#include "zefite/types.h"
#include "zefite/errno.h"

/* PCI Type-1 Configuration Ports */
#define PCI_CONFIG_ADDR_PORT   0x0CF8U
#define PCI_CONFIG_DATA_PORT   0x0CFCU

/* Standard PCI Configuration Register Offsets */
#define PCI_REG_VENDOR_ID      0x00U
#define PCI_REG_DEVICE_ID      0x02U
#define PCI_REG_COMMAND        0x04U
#define PCI_REG_STATUS         0x06U
#define PCI_REG_REVISION_ID    0x08U
#define PCI_REG_PROG_IF        0x09U
#define PCI_REG_SUBCLASS       0x0AU
#define PCI_REG_CLASS_CODE     0x0BU
#define PCI_REG_HEADER_TYPE    0x0EU
#define PCI_REG_BAR0           0x10U
#define PCI_REG_CAP_PTR        0x34U
#define PCI_REG_IRQ_LINE       0x3CU
#define PCI_REG_IRQ_PIN        0x3DU

/* PCI Status Register Bits */
#define PCI_STATUS_CAP_LIST    (1U << 4)

/* Standard PCI Capability IDs */
#define PCI_CAP_ID_VENDOR      0x09U
#define PCI_CAP_LIST_MAX_STEPS 48U

/* PCI Command Register Bits */
#define PCI_CMD_IO_SPACE       (1U << 0)
#define PCI_CMD_MEM_SPACE      (1U << 1)
#define PCI_CMD_BUS_MASTER     (1U << 2)
#define PCI_CMD_INT_DISABLE    (1U << 10)

/* PCI Class / Subclass Constants */
#define PCI_CLASS_STORAGE      0x01U
#define PCI_SUBCLASS_IDE       0x01U
#define PCI_SUBCLASS_SATA      0x06U
#define PCI_PROGIF_AHCI        0x01U
#define PCI_SUBCLASS_NVME      0x08U
#define PCI_PROGIF_NVME        0x02U

#define PCI_CLASS_NET          0x02U
#define PCI_CLASS_DISPLAY      0x03U
#define PCI_CLASS_BRIDGE       0x06U
#define PCI_SUBCLASS_HOST      0x00U
#define PCI_CLASS_SERIAL_BUS   0x0CU
#define PCI_SUBCLASS_USB       0x03U
#define PCI_PROGIF_XHCI        0x30U

#define PCI_VENDOR_INVALID     0xFFFFU
#define PCI_MAX_DEVICES        64U
#define PCI_MAX_BARS           6U

typedef struct pci_bar {
    uint64_t base;
    uint64_t size;
    bool     is_io;
    bool     is_64bit;
    bool     prefetchable;
    bool     valid;
} pci_bar_t;

typedef struct pci_device {
    uint8_t   bus;
    uint8_t   dev;
    uint8_t   func;
    uint16_t  vendor_id;
    uint16_t  device_id;
    uint8_t   class_code;
    uint8_t   subclass;
    uint8_t   prog_if;
    uint8_t   revision_id;
    uint8_t   header_type;
    uint8_t   irq_line;
    uint8_t   irq_pin;
    pci_bar_t bars[PCI_MAX_BARS];
} pci_device_t;

/* Injectable PCI Config Space Access (Hardware or Host Test Mock) */
typedef struct pci_io_ops {
    uint32_t (*read32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
    void     (*write32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val);
    void    *ctx;
} pci_io_ops_t;

/* Lifecycle & Scanning */
int  pci_init(void);
int  pci_init_with_ops(const pci_io_ops_t *ops);
void pci_reset(void);

/* Config Access Helpers */
uint32_t pci_cfg_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
uint16_t pci_cfg_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
uint8_t  pci_cfg_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
void     pci_cfg_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val);
void     pci_cfg_write16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint16_t val);

/* Device Lookup & Control */
size_t              pci_get_device_count(void);
const pci_device_t *pci_get_device(size_t index);
const pci_device_t *pci_find_by_id(uint16_t vendor_id, uint16_t device_id, size_t start_index);
const pci_device_t *pci_find_by_class(uint8_t class_code, uint8_t subclass, int prog_if, size_t start_index);

int pci_enable_io(const pci_device_t *pdev);
int pci_enable_mmio(const pci_device_t *pdev);
int pci_enable_bus_master(const pci_device_t *pdev);

/* Bounded, cycle-safe PCI capability list lookup starting at start_offset
 * (pass 0 to start from PCI_REG_CAP_PTR). Returns offset or 0 if not found. */
uint8_t pci_find_cap(const pci_device_t *pdev, uint8_t cap_id, uint8_t start_offset);

#endif /* ZEFITE_DRIVERS_PCI_H */
