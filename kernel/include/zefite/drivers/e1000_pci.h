#ifndef ZEFITE_DRIVERS_E1000_PCI_H
#define ZEFITE_DRIVERS_E1000_PCI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/net/netdev.h"

/* Intel 82540EM (e1000) PCI Network Device IDs */
#define E1000_PCI_VENDOR_ID              0x8086U
#define E1000_PCI_DEV_82540EM            0x100EU

/* BAR0 Memory-Mapped Register Offsets (32-bit) */
#define E1000_REG_CTRL                   0x0000U
#define E1000_REG_STATUS                 0x0008U
#define E1000_REG_EERD                   0x0014U
#define E1000_REG_ICR                    0x00C0U
#define E1000_REG_IMC                    0x00D8U
#define E1000_REG_RCTL                   0x0100U
#define E1000_REG_TCTL                   0x0400U
#define E1000_REG_RDBAL                  0x2800U
#define E1000_REG_RDBAH                  0x2804U
#define E1000_REG_RDLEN                  0x2808U
#define E1000_REG_RDH                    0x2810U
#define E1000_REG_RDT                    0x2818U
#define E1000_REG_TDBAL                  0x3800U
#define E1000_REG_TDBAH                  0x3804U
#define E1000_REG_TDLEN                  0x3808U
#define E1000_REG_TDH                    0x3810U
#define E1000_REG_TDT                    0x3818U
#define E1000_REG_MTA                    0x5200U
#define E1000_REG_RAL0                   0x5400U
#define E1000_REG_RAH0                   0x5404U

/* CTRL Bits */
#define E1000_CTRL_SLU                   (1U << 6)
#define E1000_CTRL_RST                   (1U << 26)

/* STATUS Bits */
#define E1000_STATUS_LU                  (1U << 1)

/* EERD (EEPROM Read) Bits */
#define E1000_EERD_START                 (1U << 0)
#define E1000_EERD_DONE                  (1U << 4)
#define E1000_EERD_ADDR_SHIFT            8U
#define E1000_EERD_DATA_SHIFT            16U

/* RCTL Bits (BSIZE bits 17:16 = 00 selects 2048-byte buffers) */
#define E1000_RCTL_EN                    (1U << 1)
#define E1000_RCTL_UPE                   (1U << 3)
#define E1000_RCTL_MPE                   (1U << 4)
#define E1000_RCTL_LPE                   (1U << 5)
#define E1000_RCTL_BAM                   (1U << 15)
#define E1000_RCTL_BSIZE_2048            (0U << 16)

/* TCTL Bits */
#define E1000_TCTL_EN                    (1U << 1)
#define E1000_TCTL_PSP                   (1U << 3)
#define E1000_TCTL_CT_SHIFT              4U
#define E1000_TCTL_COLD_SHIFT            12U
#define E1000_TCTL_CT_FD                 0xFU
#define E1000_TCTL_COLD_FD               0x40U

/* RAH Bits */
#define E1000_RAH_AV                     (1U << 31)

/* TX Descriptor Command / Status Bits */
#define E1000_TXD_CMD_EOP                0x01U
#define E1000_TXD_CMD_IFCS               0x02U
#define E1000_TXD_CMD_RS                 0x04U
#define E1000_TXD_STAT_DD                0x01U

/* RX Descriptor Status Bits */
#define E1000_RXD_STAT_DD                0x01U
#define E1000_RXD_STAT_EOP               0x02U

/* Geometry and Limits */
#define E1000_PAGE_SIZE                  4096U
#define E1000_MAX_NICS                   2U
#define E1000_NUM_RX_DESC                16U
#define E1000_NUM_TX_DESC                16U
#define E1000_BUFFER_SIZE                2048U
#define E1000_RX_RING_BYTES              (E1000_NUM_RX_DESC * 16U)
#define E1000_TX_RING_BYTES              (E1000_NUM_TX_DESC * 16U)
#define E1000_MTA_WORDS                  128U
#define E1000_SPEED_MBPS                 1000U
#define E1000_RESET_POLLS                10000U
#define E1000_EERD_POLLS                 1000U
#define E1000_TX_POLLS                   1000U

/* Injectable BAR0 MMIO Operations (Hardware Identity Map or Host Test Mock) */
typedef struct e1000_pci_io_ops {
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void     (*write32)(void *ctx, uint32_t offset, uint32_t val);
    void    *ctx;
} e1000_pci_io_ops_t;

/* Legacy 16-byte Descriptor Layouts (8254x datasheet) */
typedef struct e1000_pci_tx_desc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} __attribute__((packed)) e1000_pci_tx_desc_t;

typedef struct e1000_pci_rx_desc {
    uint64_t addr;
    uint16_t length;
    uint16_t csum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} __attribute__((packed)) e1000_pci_rx_desc_t;

typedef struct e1000_pci_nic {
    net_device_t       base;
    e1000_pci_io_ops_t io;
    bool               present;
    bool               link_up;
    uint16_t           rx_tail;
    uint16_t           tx_tail;
    uint16_t           tx_reclaim;
    bool               tx_in_use[E1000_NUM_TX_DESC];
    e1000_pci_tx_desc_t *tx_ring;
    e1000_pci_rx_desc_t *rx_ring;
    uint8_t            *tx_buf;
    uint8_t            *rx_buf;
    spinlock_t         lock;
} e1000_pci_nic_t;

/* Driver Lifecycle & Inspection */
int  e1000_pci_init(void);
int  e1000_pci_init_with_ops(const e1000_pci_io_ops_t *ops);
void e1000_pci_reset(void);

size_t            e1000_pci_get_nic_count(void);
e1000_pci_nic_t  *e1000_pci_get_nic(size_t index);
int               e1000_pci_poll_rx(e1000_pci_nic_t *nic);
void              e1000_pci_poll_all(void);
const net_device_ops_t *e1000_pci_get_ops(void);

#endif /* ZEFITE_DRIVERS_E1000_PCI_H */
