#include "zefite/drivers/nvme.h"
#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/live/live_policy.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

#define NVME_SPIN_TIMEOUT 200000U

typedef struct nvme_queue {
    nvme_sqe_t          *sq;
    volatile nvme_cqe_t *cq;
    uint16_t             qid;
    uint16_t             depth;
    uint16_t             sq_tail;
    uint16_t             cq_head;
    uint16_t             cq_phase;
    uint16_t             next_cid;
} nvme_queue_t;

typedef struct nvme_ctrl_state {
    uint64_t        bar0_phys;
    uint64_t        cap;
    uint32_t        dstrd;
    nvme_mmio_ops_t ops;
    bool            has_ops;
    bool            initialized;
    nvme_queue_t    admin_q;
    nvme_queue_t    io_q;
    uint8_t        *dma_buf;
    char            model[NVME_MODEL_MAX];
    nvme_ns_t       namespaces[NVME_MAX_NAMESPACES];
    size_t          ns_count;
    spinlock_t      lock;
} nvme_ctrl_state_t;

static nvme_ctrl_state_t g_nvme;

static inline void nvme_barrier(void) {
    __asm__ volatile("" ::: "memory");
}

static uint32_t nvme_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t nvme_le64(const uint8_t *p) {
    return (uint64_t)nvme_le32(p) |
           ((uint64_t)nvme_le32(p + 4) << 32);
}

static uint32_t nvme_mmio_read32(uint32_t offset) {
    return g_nvme.ops.read32(g_nvme.ops.ctx, offset);
}

static void nvme_mmio_write32(uint32_t offset, uint32_t val) {
    g_nvme.ops.write32(g_nvme.ops.ctx, offset, val);
}

static uint64_t nvme_mmio_read64(uint32_t offset) {
    uint32_t lo = nvme_mmio_read32(offset);
    uint32_t hi = nvme_mmio_read32(offset + 4U);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static void nvme_mmio_write64(uint32_t offset, uint64_t val) {
    nvme_mmio_write32(offset, (uint32_t)(val & 0xFFFFFFFFULL));
    nvme_mmio_write32(offset + 4U, (uint32_t)(val >> 32));
}

#if !defined(ZEFITE_HOST_TEST)
static uint32_t hw_nvme_read32(void *ctx, uint32_t offset) {
    uintptr_t base = (uintptr_t)ctx;
    volatile const uint32_t *reg = (volatile const uint32_t *)(base + offset);
    return *reg;
}

static void hw_nvme_write32(void *ctx, uint32_t offset, uint32_t val) {
    uintptr_t base = (uintptr_t)ctx;
    volatile uint32_t *reg = (volatile uint32_t *)(base + offset);
    *reg = val;
}
#endif

static void *nvme_alloc_dma_page(void) {
#if defined(ZEFITE_HOST_TEST)
    void *raw = kmalloc(NVME_PAGE_SIZE * 2U);
    if (!raw) {
        return NULL;
    }
    uintptr_t aligned = ((uintptr_t)raw + (NVME_PAGE_SIZE - 1U)) & ~(uintptr_t)(NVME_PAGE_SIZE - 1U);
    kmemset((void *)aligned, 0, NVME_PAGE_SIZE);
    return (void *)aligned;
#else
    uint64_t phys = pmm_alloc_frame();
    if (phys == PMM_FRAME_INVALID) {
        return NULL;
    }
    kmemset((void *)(uintptr_t)phys, 0, NVME_PAGE_SIZE);
    return (void *)(uintptr_t)phys;
#endif
}

static int nvme_wait_ready(bool want_ready) {
    for (uint32_t i = 0; i < NVME_SPIN_TIMEOUT; i++) {
        uint32_t csts = nvme_mmio_read32(NVME_REG_CSTS);
        if ((csts & NVME_CSTS_CFS) != 0U) {
            return -EIO;
        }
        bool is_ready = ((csts & NVME_CSTS_RDY) != 0U);
        if (is_ready == want_ready) {
            return EOK;
        }
        pause();
    }
    return -ETIMEDOUT;
}

static int nvme_queue_init(nvme_queue_t *q, uint16_t qid, uint16_t depth) {
    void *sq_page = nvme_alloc_dma_page();
    void *cq_page = nvme_alloc_dma_page();
    if (!sq_page || !cq_page) {
        return -ENOMEM;
    }
    kmemset(q, 0, sizeof(*q));
    q->sq       = (nvme_sqe_t *)sq_page;
    q->cq       = (volatile nvme_cqe_t *)cq_page;
    q->qid      = qid;
    q->depth    = depth;
    q->cq_phase = 1U;
    q->next_cid = 1U;
    return EOK;
}

static int nvme_submit_and_poll(nvme_queue_t *q, const nvme_sqe_t *cmd) {
    if (!q || !q->sq || !q->cq || !cmd || q->depth < 2U) {
        return -EINVAL;
    }

    uint16_t cid = q->next_cid++;
    if (q->next_cid == 0U) {
        q->next_cid = 1U;
    }

    nvme_sqe_t entry = *cmd;
    entry.cdw0 = (entry.cdw0 & 0xFFFFU) | ((uint32_t)cid << 16);
    q->sq[q->sq_tail] = entry;

    q->sq_tail = (uint16_t)((q->sq_tail + 1U) % q->depth);
    nvme_barrier();
    nvme_mmio_write32(NVME_SQ_TDBL(q->qid, g_nvme.dstrd), q->sq_tail);

    for (uint32_t i = 0; i < NVME_SPIN_TIMEOUT; i++) {
        uint16_t status = q->cq[q->cq_head].status;
        if (NVME_CQE_PHASE(status) == q->cq_phase) {
            nvme_barrier();
            uint16_t cqe_cid = q->cq[q->cq_head].cid;
            uint16_t cqe_sc  = NVME_CQE_STATUS(status);

            q->cq_head = (uint16_t)((q->cq_head + 1U) % q->depth);
            if (q->cq_head == 0U) {
                q->cq_phase ^= 1U;
            }
            nvme_mmio_write32(NVME_CQ_HDBL(q->qid, g_nvme.dstrd), q->cq_head);

            if (cqe_cid != cid || cqe_sc != 0U) {
                return -EIO;
            }
            return EOK;
        }
        pause();
    }

    return -ETIMEDOUT;
}

static int nvme_identify(uint32_t nsid, uint8_t cns) {
    nvme_sqe_t cmd;
    kmemset(&cmd, 0, sizeof(cmd));
    kmemset(g_nvme.dma_buf, 0, NVME_PAGE_SIZE);
    cmd.cdw0  = NVME_ADMIN_IDENTIFY;
    cmd.nsid  = nsid;
    cmd.prp1  = (uint64_t)(uintptr_t)g_nvme.dma_buf;
    cmd.cdw10 = (uint32_t)cns;
    return nvme_submit_and_poll(&g_nvme.admin_q, &cmd);
}

static int nvme_create_io_queues(uint16_t depth) {
    nvme_sqe_t cmd;

    /* Create I/O Completion Queue 1 (physically contiguous, polling) */
    kmemset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_CREATE_CQ;
    cmd.prp1  = (uint64_t)(uintptr_t)g_nvme.io_q.cq;
    cmd.cdw10 = (((uint32_t)(depth - 1U)) << 16) | 1U;
    cmd.cdw11 = 1U; /* PC = 1, IEN = 0 */
    int rc = nvme_submit_and_poll(&g_nvme.admin_q, &cmd);
    if (rc != EOK) {
        return rc;
    }

    /* Create I/O Submission Queue 1 bound to CQ 1 */
    kmemset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_CREATE_SQ;
    cmd.prp1  = (uint64_t)(uintptr_t)g_nvme.io_q.sq;
    cmd.cdw10 = (((uint32_t)(depth - 1U)) << 16) | 1U;
    cmd.cdw11 = (1U << 16) | 1U; /* CQID = 1, PC = 1 */
    return nvme_submit_and_poll(&g_nvme.admin_q, &cmd);
}

static int nvme_dev_open(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    nvme_ns_t *ns = (nvme_ns_t *)dev->driver_data;
    return (ns && ns->present) ? EOK : -ENODEV;
}

static int nvme_dev_close(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int nvme_issue_rw(nvme_ns_t *ns, uint8_t opc, uint64_t lba, uint16_t nlb) {
    nvme_sqe_t cmd;
    kmemset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = opc;
    cmd.nsid  = ns->nsid;
    cmd.prp1  = (uint64_t)(uintptr_t)g_nvme.dma_buf;
    cmd.cdw10 = (uint32_t)(lba & 0xFFFFFFFFULL);
    cmd.cdw11 = (uint32_t)(lba >> 32);
    cmd.cdw12 = (uint32_t)(nlb - 1U);
    return nvme_submit_and_poll(&g_nvme.io_q, &cmd);
}

static int nvme_dev_read(device_t *dev, uint64_t offset, void *buf, size_t count, size_t *bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    *bytes_read = 0;
    nvme_ns_t *ns = (nvme_ns_t *)dev->driver_data;
    if (!ns || !ns->present || ns->sector_size == 0U) {
        return -ENODEV;
    }
    if ((offset % ns->sector_size) != 0U || (count % ns->sector_size) != 0U) {
        return -EINVAL;
    }
    uint64_t total_bytes = ns->total_sectors * (uint64_t)ns->sector_size;
    if (offset >= total_bytes || count == 0U) {
        return EOK;
    }
    size_t to_read = count;
    if ((uint64_t)to_read > total_bytes - offset) {
        to_read = (size_t)(total_bytes - offset);
    }

    size_t max_chunk_sectors = NVME_PAGE_SIZE / ns->sector_size;
    spinlock_acquire(&g_nvme.lock);
    size_t done = 0;
    while (done < to_read) {
        uint64_t lba = (offset + done) / ns->sector_size;
        size_t rem_sectors = (to_read - done) / ns->sector_size;
        uint16_t chunk = (uint16_t)((rem_sectors > max_chunk_sectors) ? max_chunk_sectors : rem_sectors);
        size_t chunk_bytes = (size_t)chunk * ns->sector_size;

        int rc = nvme_issue_rw(ns, NVME_NVM_CMD_READ, lba, chunk);
        if (rc != EOK) {
            spinlock_release(&g_nvme.lock);
            *bytes_read = done;
            return rc;
        }
        kmemcpy((uint8_t *)buf + done, g_nvme.dma_buf, chunk_bytes);
        done += chunk_bytes;
    }
    spinlock_release(&g_nvme.lock);

    *bytes_read = done;
    return EOK;
}

static int nvme_dev_write(device_t *dev, uint64_t offset, const void *buf, size_t count, size_t *bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    *bytes_written = 0;
    if ((dev->flags & DEV_FLAG_READONLY) != 0U ||
        live_policy_check_device_write(live_policy_global(), dev) != EOK) {
        return -EROFS;
    }
    nvme_ns_t *ns = (nvme_ns_t *)dev->driver_data;
    if (!ns || !ns->present || ns->sector_size == 0U) {
        return -ENODEV;
    }
    if ((offset % ns->sector_size) != 0U || (count % ns->sector_size) != 0U) {
        return -EINVAL;
    }
    uint64_t total_bytes = ns->total_sectors * (uint64_t)ns->sector_size;
    if (offset > total_bytes || (uint64_t)count > total_bytes - offset) {
        return -ENOSPC;
    }

    size_t max_chunk_sectors = NVME_PAGE_SIZE / ns->sector_size;
    spinlock_acquire(&g_nvme.lock);
    size_t done = 0;
    while (done < count) {
        uint64_t lba = (offset + done) / ns->sector_size;
        size_t rem_sectors = (count - done) / ns->sector_size;
        uint16_t chunk = (uint16_t)((rem_sectors > max_chunk_sectors) ? max_chunk_sectors : rem_sectors);
        size_t chunk_bytes = (size_t)chunk * ns->sector_size;

        kmemcpy(g_nvme.dma_buf, (const uint8_t *)buf + done, chunk_bytes);
        int rc = nvme_issue_rw(ns, NVME_NVM_CMD_WRITE, lba, chunk);
        if (rc != EOK) {
            spinlock_release(&g_nvme.lock);
            *bytes_written = done;
            return rc;
        }
        done += chunk_bytes;
    }
    spinlock_release(&g_nvme.lock);

    *bytes_written = done;
    return EOK;
}

static int nvme_dev_flush(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    if ((dev->flags & DEV_FLAG_READONLY) != 0U) {
        return EOK;
    }
    nvme_ns_t *ns = (nvme_ns_t *)dev->driver_data;
    if (!ns || !ns->present) {
        return -ENODEV;
    }
    nvme_sqe_t cmd;
    kmemset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_NVM_CMD_FLUSH;
    cmd.nsid = ns->nsid;

    spinlock_acquire(&g_nvme.lock);
    int rc = nvme_submit_and_poll(&g_nvme.io_q, &cmd);
    spinlock_release(&g_nvme.lock);
    return rc;
}

static const device_ops_t g_nvme_ops = {
    .open  = nvme_dev_open,
    .close = nvme_dev_close,
    .read  = nvme_dev_read,
    .write = nvme_dev_write,
    .ioctl = NULL,
    .flush = nvme_dev_flush
};

static void nvme_parse_model(const uint8_t *id_ctrl, char out_model[NVME_MODEL_MAX]) {
    kmemcpy(out_model, id_ctrl + 24U, 40U);
    out_model[40] = '\0';
    for (int i = 39; i >= 0; i--) {
        if (out_model[i] == ' ' || out_model[i] == '\0') {
            out_model[i] = '\0';
        } else {
            break;
        }
    }
}

static void nvme_probe_namespace(uint32_t nsid) {
    if (g_nvme.ns_count >= NVME_MAX_NAMESPACES) {
        return;
    }
    if (nvme_identify(nsid, NVME_CNS_NAMESPACE) != EOK) {
        return;
    }

    const uint8_t *id = g_nvme.dma_buf;
    uint64_t nsze = nvme_le64(id + 0U);
    if (nsze == 0ULL) {
        return;
    }

    uint8_t flbas = (uint8_t)(id[26] & 0x0FU);
    uint8_t lbads = id[128U + ((size_t)flbas * 4U) + 2U];
    if (lbads < 9U || lbads > 12U) {
        return;
    }
    uint32_t sector_size = (uint32_t)(1U << lbads);
    if (nsze > (UINT64_MAX / (uint64_t)sector_size)) {
        return;
    }

    nvme_ns_t *ns = &g_nvme.namespaces[g_nvme.ns_count];
    kmemset(ns, 0, sizeof(*ns));
    ns->nsid          = nsid;
    ns->present       = true;
    ns->sector_size   = sector_size;
    ns->total_sectors = nsze;
    kstrlcpy(ns->model, g_nvme.model, NVME_MODEL_MAX);

    ns->base.dev_id = DEVICE_ID_INVALID;
    ns->base.parent_id = DEVICE_ID_INVALID;
    ksnprintf(ns->base.name, DEVICE_NAME_MAX_LEN, "nvme0n%u", (unsigned int)nsid);
    ns->base.dev_class = DEV_CLASS_BLOCK;
    ns->base.status = DEV_STATUS_ONLINE;
    ns->base.flags = DEV_FLAG_NONE;
    ns->base.ops = &g_nvme_ops;
    ns->base.driver_data = ns;
    ns->base.block_info.sector_size = sector_size;
    ns->base.block_info.total_sectors = nsze;
    ns->base.block_info.block_size = (sector_size < 4096U) ? 4096U : sector_size;

    if (device_register(&ns->base) != EOK) {
        ns->present = false;
        return;
    }

    if (live_policy_global()->active) {
        (void)live_policy_register_device(live_policy_global(), &ns->base,
                                          LIVE_MEDIA_INTERNAL_FIXED);
    }

    g_nvme.ns_count++;
}

static int nvme_disable_ctrl(void) {
    uint32_t cc = nvme_mmio_read32(NVME_REG_CC);
    if ((cc & NVME_CC_EN) != 0U) {
        nvme_mmio_write32(NVME_REG_CC, cc & ~NVME_CC_EN);
    }
    return nvme_wait_ready(false);
}

int nvme_init_with_ops(uint64_t bar0_phys, const nvme_mmio_ops_t *ops) {
    if (bar0_phys == 0ULL || !ops || !ops->read32 || !ops->write32) {
        return -EINVAL;
    }

    nvme_reset();
    g_nvme.bar0_phys = bar0_phys;
    g_nvme.ops = *ops;
    g_nvme.has_ops = true;

    uint64_t cap = nvme_mmio_read64(NVME_REG_CAP);
    if (cap == 0ULL || cap == 0xFFFFFFFFFFFFFFFFULL) {
        return -ENODEV;
    }
    if (NVME_CAP_MPSMIN(cap) > 0U || (cap & NVME_CAP_CSS_NVM) == 0ULL) {
        return -ENOTSUP;
    }
    uint32_t dstrd = NVME_CAP_DSTRD(cap);
    if (dstrd > 8U) {
        return -ENOTSUP;
    }
    uint32_t mqes = (uint32_t)(cap & NVME_CAP_MQES_MASK);
    uint16_t qdepth = NVME_QUEUE_DEPTH;
    if ((uint64_t)mqes + 1ULL < (uint64_t)qdepth) {
        qdepth = (uint16_t)(mqes + 1U);
    }
    if (qdepth < 2U) {
        return -ENOTSUP;
    }
    g_nvme.cap = cap;
    g_nvme.dstrd = dstrd;

    /* Mask all interrupts during polled bring-up and disable controller if running */
    nvme_mmio_write32(NVME_REG_INTMS, 0xFFFFFFFFU);
    int rc = nvme_disable_ctrl();
    if (rc != EOK) {
        return rc;
    }

    g_nvme.dma_buf = (uint8_t *)nvme_alloc_dma_page();
    if (!g_nvme.dma_buf) {
        return -ENOMEM;
    }
    rc = nvme_queue_init(&g_nvme.admin_q, 0U, qdepth);
    if (rc != EOK) {
        return rc;
    }
    rc = nvme_queue_init(&g_nvme.io_q, 1U, qdepth);
    if (rc != EOK) {
        return rc;
    }

    /* Program Admin Queue Attributes and base addresses */
    uint32_t aqa = (((uint32_t)(qdepth - 1U)) << 16) | (uint32_t)(qdepth - 1U);
    nvme_mmio_write32(NVME_REG_AQA, aqa);
    nvme_mmio_write64(NVME_REG_ASQ, (uint64_t)(uintptr_t)g_nvme.admin_q.sq);
    nvme_mmio_write64(NVME_REG_ACQ, (uint64_t)(uintptr_t)g_nvme.admin_q.cq);

    /* Enable controller with NVM command set, 4 KiB pages, 64B SQE, 16B CQE */
    uint32_t new_cc = NVME_CC_EN | NVME_CC_CSS_NVM | NVME_CC_MPS_4K |
                      NVME_CC_AMS_RR | NVME_CC_SHN_NONE |
                      NVME_CC_IOSQES_64 | NVME_CC_IOCQES_16;
    nvme_mmio_write32(NVME_REG_CC, new_cc);
    rc = nvme_wait_ready(true);
    if (rc != EOK) {
        (void)nvme_disable_ctrl();
        return rc;
    }

    /* Identify Controller */
    rc = nvme_identify(0U, NVME_CNS_CONTROLLER);
    if (rc != EOK) {
        (void)nvme_disable_ctrl();
        return rc;
    }
    nvme_parse_model(g_nvme.dma_buf, g_nvme.model);
    uint32_t nn = nvme_le32(g_nvme.dma_buf + 516U);

    /* Create I/O CQ/SQ #1 */
    rc = nvme_create_io_queues(qdepth);
    if (rc != EOK) {
        (void)nvme_disable_ctrl();
        return rc;
    }

    uint32_t nn_limit = (nn < NVME_MAX_NS_PROBE) ? nn : NVME_MAX_NS_PROBE;
    for (uint32_t nsid = 1U; nsid <= nn_limit; nsid++) {
        nvme_probe_namespace(nsid);
    }

    g_nvme.initialized = true;
    return EOK;
}

int nvme_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    const pci_device_t *pdev = pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_NVME, PCI_PROGIF_NVME, 0);
    if (!pdev || !pdev->bars[0].valid || pdev->bars[0].is_io ||
        pdev->bars[0].base == 0ULL || pdev->bars[0].size < 0x1010ULL) {
        return -ENODEV;
    }
    (void)pci_enable_mmio(pdev);
    (void)pci_enable_bus_master(pdev);

    nvme_mmio_ops_t hw_ops = {
        .read32  = hw_nvme_read32,
        .write32 = hw_nvme_write32,
        .ctx     = (void *)(uintptr_t)pdev->bars[0].base
    };
    return nvme_init_with_ops(pdev->bars[0].base, &hw_ops);
#endif
}

void nvme_reset(void) {
    kmemset(&g_nvme, 0, sizeof(g_nvme));
    spinlock_init(&g_nvme.lock);
}

size_t nvme_get_namespace_count(void) {
    return g_nvme.ns_count;
}

nvme_ns_t *nvme_get_namespace(size_t index) {
    if (index >= g_nvme.ns_count) {
        return NULL;
    }
    return &g_nvme.namespaces[index];
}

const device_ops_t *nvme_get_ops(void) {
    return &g_nvme_ops;
}
