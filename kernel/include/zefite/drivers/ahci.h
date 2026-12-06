#ifndef ZEFITE_DRIVERS_AHCI_H
#define ZEFITE_DRIVERS_AHCI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"

/* AHCI Generic Host Control (ABAR) Register Offsets */
#define AHCI_REG_CAP           0x00U
#define AHCI_REG_GHC           0x04U
#define AHCI_REG_IS            0x08U
#define AHCI_REG_PI            0x0CU
#define AHCI_REG_VS            0x10U

/* CAP Register Bits */
#define AHCI_CAP_NP_MASK       0x1FU
#define AHCI_CAP_S64A          (1U << 31)

/* GHC Register Bits */
#define AHCI_GHC_HR            (1U << 0)
#define AHCI_GHC_IE            (1U << 1)
#define AHCI_GHC_AE            (1U << 31)

/* Port Register Base & Offsets */
#define AHCI_PORT_BASE(p)      (0x100U + ((uint32_t)(p) * 0x80U))
#define AHCI_PORT_CLB          0x00U
#define AHCI_PORT_CLBU         0x04U
#define AHCI_PORT_FB           0x08U
#define AHCI_PORT_FBU          0x0CU
#define AHCI_PORT_IS           0x10U
#define AHCI_PORT_IE           0x14U
#define AHCI_PORT_CMD          0x18U
#define AHCI_PORT_TFD          0x20U
#define AHCI_PORT_SIG          0x24U
#define AHCI_PORT_SSTS         0x28U
#define AHCI_PORT_SERR         0x30U
#define AHCI_PORT_CI           0x38U

/* Port Command (PxCMD) Bits */
#define AHCI_PxCMD_ST          (1U << 0)
#define AHCI_PxCMD_FRE         (1U << 4)
#define AHCI_PxCMD_FR          (1U << 14)
#define AHCI_PxCMD_CR          (1U << 15)

/* Port Task File Data (PxTFD) Bits */
#define AHCI_PxTFD_ERR         (1U << 0)
#define AHCI_PxTFD_DRQ         (1U << 3)
#define AHCI_PxTFD_BSY         (1U << 7)

/* Port Signatures & SSTS Masks */
#define AHCI_SIG_ATA           0x00000101U
#define AHCI_SIG_ATAPI         0xEB140101U
#define AHCI_SIG_INVALID       0xFFFFFFFFU
#define AHCI_SSTS_DET_MASK     0x0FU
#define AHCI_SSTS_DET_PRESENT  0x03U
#define AHCI_SSTS_IPM_MASK     0x0F00U
#define AHCI_SSTS_IPM_ACTIVE   0x0100U

/* ATA Commands & FIS Types */
#define AHCI_FIS_TYPE_REG_H2D  0x27U
#define AHCI_ATA_CMD_READ_EXT  0x25U
#define AHCI_ATA_CMD_WRITE_EXT 0x35U
#define AHCI_ATA_CMD_FLUSH_EXT 0xEAU
#define AHCI_ATA_CMD_IDENTIFY  0xECU

/* IDENTIFY DEVICE word 83 bit 10: 48-bit address feature set supported */
#define AHCI_ID_WORD_CMDSET2   83U
#define AHCI_ID_CMDSET2_LBA48  (1U << 10)

#define AHCI_SECTOR_SIZE       512U
#define AHCI_MAX_PORTS         32U
#define AHCI_MAX_DRIVES        8U
#define AHCI_MODEL_MAX         41

/* AHCI Command Header (32 bytes, 1024-byte aligned Command List) */
typedef struct ahci_cmd_header {
    uint8_t  cfl_flags;   /* bits 4:0 = Command FIS length in DWORDS, 5=ATAPI, 6=Write */
    uint8_t  pmp_flags;
    uint16_t prdtl;       /* Physical Region Descriptor Table Length */
    uint32_t prdbc;       /* PRD Byte Count transferred */
    uint32_t ctba;        /* Command Table Descriptor Base Address */
    uint32_t ctbau;
    uint32_t rsv1[4];
} __attribute__((packed)) ahci_cmd_header_t;

/* Physical Region Descriptor Table Entry (16 bytes) */
typedef struct ahci_prdt_entry {
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv0;
    uint32_t dbc;         /* bit 31 = Interrupt on Completion, bits 21:0 = byte count - 1 */
} __attribute__((packed)) ahci_prdt_entry_t;

/* Host-to-Device Register FIS (20 bytes) */
typedef struct ahci_fis_reg_h2d {
    uint8_t fis_type;     /* 0x27 */
    uint8_t pmport_c;     /* bit 7 = 1 (Command), bits 3:0 = PM port */
    uint8_t command;
    uint8_t featurel;
    uint8_t lba0;
    uint8_t lba1;
    uint8_t lba2;
    uint8_t device;
    uint8_t lba3;
    uint8_t lba4;
    uint8_t lba5;
    uint8_t featureh;
    uint8_t countl;
    uint8_t counth;
    uint8_t icc;
    uint8_t control;
    uint8_t rsv1[4];
} __attribute__((packed)) ahci_fis_reg_h2d_t;

/* Command Table (256 bytes, 128-byte aligned) */
typedef struct ahci_cmd_table {
    uint8_t           cfis[64];
    uint8_t           acmd[16];
    uint8_t           rsv[48];
    ahci_prdt_entry_t prdt[1];
} __attribute__((packed)) ahci_cmd_table_t;

/* Injectable MMIO Operations (Hardware BAR5 or Host Test Mock) */
typedef struct ahci_mmio_ops {
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void     (*write32)(void *ctx, uint32_t offset, uint32_t val);
    void    *ctx;
} ahci_mmio_ops_t;

typedef struct ahci_drive {
    device_t          base;
    uint8_t           port;
    bool              present;
    uint64_t          total_sectors;
    char              model[AHCI_MODEL_MAX];
    ahci_cmd_header_t *cmd_list;   /* 1024-byte aligned (32 * 32B) */
    uint8_t           *rx_fis;     /* 256-byte aligned */
    ahci_cmd_table_t  *cmd_table;  /* 128-byte aligned */
    uint8_t           *dma_buf;    /* 4096-byte aligned bounce buffer */
} ahci_drive_t;

/* Driver Lifecycle & Inspection */
int  ahci_init(void);
int  ahci_init_with_ops(uint64_t abar_phys, const ahci_mmio_ops_t *ops);
void ahci_reset(void);

size_t        ahci_get_drive_count(void);
ahci_drive_t *ahci_get_drive(size_t index);
const device_ops_t *ahci_get_ops(void);

#endif /* ZEFITE_DRIVERS_AHCI_H */
