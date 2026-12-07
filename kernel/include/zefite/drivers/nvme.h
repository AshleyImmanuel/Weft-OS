#ifndef ZEFITE_DRIVERS_NVME_H
#define ZEFITE_DRIVERS_NVME_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"

/* NVMe Controller BAR0 Register Offsets */
#define NVME_REG_CAP           0x0000U /* 64-bit Controller Capabilities */
#define NVME_REG_VS            0x0008U /* 32-bit Version */
#define NVME_REG_INTMS         0x000CU /* 32-bit Interrupt Mask Set */
#define NVME_REG_INTMC         0x0010U /* 32-bit Interrupt Mask Clear */
#define NVME_REG_CC            0x0014U /* 32-bit Controller Configuration */
#define NVME_REG_CSTS          0x001CU /* 32-bit Controller Status */
#define NVME_REG_AQA           0x0024U /* 32-bit Admin Queue Attributes */
#define NVME_REG_ASQ           0x0028U /* 64-bit Admin Submission Queue Base */
#define NVME_REG_ACQ           0x0030U /* 64-bit Admin Completion Queue Base */
#define NVME_REG_DB_BASE       0x1000U /* Doorbell Registers Base */

/* CAP Register Fields */
#define NVME_CAP_MQES_MASK     0xFFFFULL
#define NVME_CAP_DSTRD(cap)    ((uint32_t)(((cap) >> 32) & 0x0FULL))
#define NVME_CAP_CSS_NVM       (1ULL << 37)
#define NVME_CAP_MPSMIN(cap)   ((uint32_t)(((cap) >> 48) & 0x0FULL))

/* CC Register Bits */
#define NVME_CC_EN             (1U << 0)
#define NVME_CC_CSS_NVM        (0U << 4)
#define NVME_CC_MPS_4K         (0U << 7)
#define NVME_CC_AMS_RR         (0U << 11)
#define NVME_CC_SHN_NONE       (0U << 14)
#define NVME_CC_IOSQES_64      (6U << 16) /* 2^6 = 64 bytes */
#define NVME_CC_IOCQES_16      (4U << 20) /* 2^4 = 16 bytes */

/* CSTS Register Bits */
#define NVME_CSTS_RDY          (1U << 0)
#define NVME_CSTS_CFS          (1U << 1)

/* Doorbell Offsets */
#define NVME_SQ_TDBL(qid, dstrd) (NVME_REG_DB_BASE + ((2U * (uint32_t)(qid)) * (4U << (dstrd))))
#define NVME_CQ_HDBL(qid, dstrd) (NVME_REG_DB_BASE + ((2U * (uint32_t)(qid) + 1U) * (4U << (dstrd))))

/* Admin Opcodes */
#define NVME_ADMIN_CREATE_SQ   0x01U
#define NVME_ADMIN_CREATE_CQ   0x05U
#define NVME_ADMIN_IDENTIFY    0x06U

/* Identify CNS Values */
#define NVME_CNS_NAMESPACE     0x00U
#define NVME_CNS_CONTROLLER    0x01U

/* NVM Command Set Opcodes */
#define NVME_NVM_CMD_FLUSH     0x00U
#define NVME_NVM_CMD_WRITE     0x01U
#define NVME_NVM_CMD_READ      0x02U

/* Completion Queue Entry Status Helpers */
#define NVME_CQE_PHASE(status) ((uint16_t)((status) & 1U))
#define NVME_CQE_STATUS(status) ((uint16_t)(((status) >> 1) & 0x7FFFU))

/* Limits */
#define NVME_PAGE_SIZE         4096U
#define NVME_QUEUE_DEPTH       16U
#define NVME_MAX_NAMESPACES    8U
#define NVME_MAX_NS_PROBE      16U
#define NVME_MODEL_MAX         41

/* NVMe 64-byte Submission Queue Entry */
typedef struct nvme_sqe {
    uint32_t cdw0;   /* bits 7:0 OPC, 9:8 FUSE, 15:14 PSDT, 31:16 CID */
    uint32_t nsid;
    uint32_t rsv2[2];
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} __attribute__((packed)) nvme_sqe_t;

/* NVMe 16-byte Completion Queue Entry */
typedef struct nvme_cqe {
    uint32_t dw0;
    uint32_t dw1;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status; /* bit 0 = Phase Tag, bits 15:1 = Status Field */
} __attribute__((packed)) nvme_cqe_t;

/* Injectable MMIO Operations (BAR0 or Host Test Mock) */
typedef struct nvme_mmio_ops {
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void     (*write32)(void *ctx, uint32_t offset, uint32_t val);
    void    *ctx;
} nvme_mmio_ops_t;

typedef struct nvme_namespace {
    device_t base;
    uint32_t nsid;
    bool     present;
    uint32_t sector_size;
    uint64_t total_sectors;
    char     model[NVME_MODEL_MAX];
} nvme_ns_t;

/* Driver Lifecycle & Inspection */
int  nvme_init(void);
int  nvme_init_with_ops(uint64_t bar0_phys, const nvme_mmio_ops_t *ops);
void nvme_reset(void);

size_t              nvme_get_namespace_count(void);
nvme_ns_t          *nvme_get_namespace(size_t index);
const device_ops_t *nvme_get_ops(void);

#endif /* ZEFITE_DRIVERS_NVME_H */
