#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/mm/heap.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/nvme.h"
#include "zefite/live/live_policy.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }

static uint8_t g_heap_pool[1024 * 1024];

typedef struct mock_nvme_q {
    uint64_t sq_base;
    uint64_t cq_base;
    uint16_t depth;
    uint16_t sq_head;
    uint16_t cq_tail;
    uint16_t cq_phase;
    bool     active;
} mock_nvme_q_t;

typedef struct mock_nvme_ctrl {
    uint64_t      cap;
    uint32_t      vs;
    uint32_t      intms;
    uint32_t      cc;
    uint32_t      csts;
    uint32_t      aqa;
    uint64_t      asq;
    uint64_t      acq;
    mock_nvme_q_t admin_q;
    mock_nvme_q_t io_q;

    bool          cfs_on_enable;
    bool          fail_identify;
    bool          fail_io_cmd;
    uint32_t      nn;
    uint64_t      ns1_sectors;
    uint8_t       ns1_lbads;
    uint32_t      flush_count;
    uint32_t      io_cmds_run;
    uint8_t       disk[128 * 4096];
} mock_nvme_ctrl_t;

static void mock_post_cqe(mock_nvme_q_t *q, uint16_t cid, uint16_t sc) {
    nvme_cqe_t *cq = (nvme_cqe_t *)(uintptr_t)q->cq_base;
    nvme_cqe_t *cqe = &cq[q->cq_tail];
    memset(cqe, 0, sizeof(*cqe));
    cqe->sq_head = q->sq_head;
    cqe->cid     = cid;
    cqe->status  = (uint16_t)(((sc & 0x7FFFU) << 1) | (q->cq_phase & 1U));

    q->cq_tail = (uint16_t)((q->cq_tail + 1U) % q->depth);
    if (q->cq_tail == 0U) {
        q->cq_phase ^= 1U;
    }
}

static void mock_run_admin(mock_nvme_ctrl_t *m, uint16_t new_tail) {
    const nvme_sqe_t *sq = (const nvme_sqe_t *)(uintptr_t)m->admin_q.sq_base;
    while (m->admin_q.sq_head != new_tail) {
        const nvme_sqe_t *cmd = &sq[m->admin_q.sq_head];
        m->admin_q.sq_head = (uint16_t)((m->admin_q.sq_head + 1U) % m->admin_q.depth);

        uint8_t opc = (uint8_t)(cmd->cdw0 & 0xFFU);
        uint16_t cid = (uint16_t)(cmd->cdw0 >> 16);
        uint16_t sc = 0U;

        if (opc == NVME_ADMIN_IDENTIFY) {
            if (m->fail_identify) {
                sc = 0x02U;
            } else {
                uint8_t *buf = (uint8_t *)(uintptr_t)cmd->prp1;
                memset(buf, 0, NVME_PAGE_SIZE);
                uint8_t cns = (uint8_t)(cmd->cdw10 & 0xFFU);
                if (cns == NVME_CNS_CONTROLLER) {
                    const char *mn = "ZEFITE-NVME-MOCK";
                    memset(buf + 24, ' ', 40);
                    memcpy(buf + 24, mn, strlen(mn));
                    buf[516] = (uint8_t)(m->nn & 0xFFU);
                    buf[517] = (uint8_t)((m->nn >> 8) & 0xFFU);
                    buf[518] = (uint8_t)((m->nn >> 16) & 0xFFU);
                    buf[519] = (uint8_t)((m->nn >> 24) & 0xFFU);
                } else if (cns == NVME_CNS_NAMESPACE) {
                    if (cmd->nsid == 1U) {
                        uint64_t nsze = m->ns1_sectors;
                        for (size_t i = 0; i < 8U; i++) {
                            buf[i] = (uint8_t)((nsze >> (i * 8U)) & 0xFFU);
                        }
                        buf[26] = 0U; /* FLBAS = 0 */
                        buf[128U + 2U] = m->ns1_lbads;
                    }
                }
            }
        } else if (opc == NVME_ADMIN_CREATE_CQ) {
            m->io_q.cq_base  = cmd->prp1;
            m->io_q.depth    = (uint16_t)(((cmd->cdw10 >> 16) & 0xFFFFU) + 1U);
            m->io_q.cq_tail  = 0U;
            m->io_q.cq_phase = 1U;
        } else if (opc == NVME_ADMIN_CREATE_SQ) {
            m->io_q.sq_base = cmd->prp1;
            m->io_q.sq_head = 0U;
            m->io_q.active  = true;
        } else {
            sc = 0x01U;
        }

        mock_post_cqe(&m->admin_q, cid, sc);
    }
}

static void mock_run_io(mock_nvme_ctrl_t *m, uint16_t new_tail) {
    const nvme_sqe_t *sq = (const nvme_sqe_t *)(uintptr_t)m->io_q.sq_base;
    uint32_t sector_sz = (uint32_t)(1U << m->ns1_lbads);

    while (m->io_q.sq_head != new_tail) {
        const nvme_sqe_t *cmd = &sq[m->io_q.sq_head];
        m->io_q.sq_head = (uint16_t)((m->io_q.sq_head + 1U) % m->io_q.depth);
        m->io_cmds_run++;

        uint8_t opc = (uint8_t)(cmd->cdw0 & 0xFFU);
        uint16_t cid = (uint16_t)(cmd->cdw0 >> 16);
        uint16_t sc = 0U;

        if (m->fail_io_cmd) {
            sc = 0x04U;
        } else if (opc == NVME_NVM_CMD_READ || opc == NVME_NVM_CMD_WRITE) {
            uint64_t lba = ((uint64_t)cmd->cdw11 << 32) | (uint64_t)cmd->cdw10;
            uint32_t nlb = (cmd->cdw12 & 0xFFFFU) + 1U;
            size_t bytes = (size_t)nlb * sector_sz;
            uint8_t *buf = (uint8_t *)(uintptr_t)cmd->prp1;
            if (opc == NVME_NVM_CMD_READ) {
                memcpy(buf, &m->disk[lba * sector_sz], bytes);
            } else {
                memcpy(&m->disk[lba * sector_sz], buf, bytes);
            }
        } else if (opc == NVME_NVM_CMD_FLUSH) {
            m->flush_count++;
        } else {
            sc = 0x01U;
        }

        mock_post_cqe(&m->io_q, cid, sc);
    }
}

static uint32_t mock_nvme_read32(void *ctx, uint32_t offset) {
    mock_nvme_ctrl_t *m = (mock_nvme_ctrl_t *)ctx;
    if (offset == NVME_REG_CAP)        return (uint32_t)(m->cap & 0xFFFFFFFFULL);
    if (offset == NVME_REG_CAP + 4U)   return (uint32_t)(m->cap >> 32);
    if (offset == NVME_REG_VS)         return m->vs;
    if (offset == NVME_REG_INTMS)      return m->intms;
    if (offset == NVME_REG_CC)         return m->cc;
    if (offset == NVME_REG_CSTS)       return m->csts;
    if (offset == NVME_REG_AQA)        return m->aqa;
    if (offset == NVME_REG_ASQ)        return (uint32_t)(m->asq & 0xFFFFFFFFULL);
    if (offset == NVME_REG_ASQ + 4U)   return (uint32_t)(m->asq >> 32);
    if (offset == NVME_REG_ACQ)        return (uint32_t)(m->acq & 0xFFFFFFFFULL);
    if (offset == NVME_REG_ACQ + 4U)   return (uint32_t)(m->acq >> 32);
    return 0U;
}

static void mock_nvme_write32(void *ctx, uint32_t offset, uint32_t val) {
    mock_nvme_ctrl_t *m = (mock_nvme_ctrl_t *)ctx;
    uint32_t dstrd = NVME_CAP_DSTRD(m->cap);

    if (offset == NVME_REG_INTMS) {
        m->intms |= val;
    } else if (offset == NVME_REG_INTMC) {
        m->intms &= ~val;
    } else if (offset == NVME_REG_CC) {
        bool was_en = (m->cc & NVME_CC_EN) != 0U;
        bool now_en = (val & NVME_CC_EN) != 0U;
        m->cc = val;
        if (!now_en) {
            m->csts &= ~NVME_CSTS_RDY;
        } else if (!was_en && now_en) {
            if (m->cfs_on_enable) {
                m->csts |= NVME_CSTS_CFS;
            } else {
                m->admin_q.sq_base  = m->asq;
                m->admin_q.cq_base  = m->acq;
                m->admin_q.depth    = (uint16_t)((m->aqa & 0x0FFFU) + 1U);
                m->admin_q.sq_head  = 0U;
                m->admin_q.cq_tail  = 0U;
                m->admin_q.cq_phase = 1U;
                m->admin_q.active   = true;
                m->csts |= NVME_CSTS_RDY;
            }
        }
    } else if (offset == NVME_REG_AQA) {
        m->aqa = val;
    } else if (offset == NVME_REG_ASQ) {
        m->asq = (m->asq & 0xFFFFFFFF00000000ULL) | (uint64_t)val;
    } else if (offset == NVME_REG_ASQ + 4U) {
        m->asq = (m->asq & 0x00000000FFFFFFFFULL) | ((uint64_t)val << 32);
    } else if (offset == NVME_REG_ACQ) {
        m->acq = (m->acq & 0xFFFFFFFF00000000ULL) | (uint64_t)val;
    } else if (offset == NVME_REG_ACQ + 4U) {
        m->acq = (m->acq & 0x00000000FFFFFFFFULL) | ((uint64_t)val << 32);
    } else if (offset == NVME_SQ_TDBL(0U, dstrd)) {
        mock_run_admin(m, (uint16_t)val);
    } else if (offset == NVME_SQ_TDBL(1U, dstrd)) {
        mock_run_io(m, (uint16_t)val);
    }
}

static void mock_ctrl_init(mock_nvme_ctrl_t *m, uint32_t dstrd, uint64_t sectors, uint8_t lbads) {
    memset(m, 0, sizeof(*m));
    m->cap = 0x00FFULL | ((uint64_t)dstrd << 32) | NVME_CAP_CSS_NVM;
    m->vs  = 0x00010400U;
    m->nn  = 2U; /* NS1 active, NS2 empty */
    m->ns1_sectors = sectors;
    m->ns1_lbads   = lbads;
}

static void test_nvme_invalid_args(void) {
    nvme_mmio_ops_t bad = { NULL, mock_nvme_write32, NULL };
    TEST_ASSERT(nvme_init_with_ops(0ULL, &bad) == -EINVAL);
    TEST_ASSERT(nvme_init_with_ops(0xFEBD0000ULL, NULL) == -EINVAL);
    TEST_ASSERT(nvme_init_with_ops(0xFEBD0000ULL, &bad) == -EINVAL);
    TEST_ASSERT(nvme_get_namespace(0) == NULL);
}

static void test_nvme_probe_rw_flush_and_ro_guard(void) {
    device_subsystem_init();
    live_policy_init(live_policy_global());

    mock_nvme_ctrl_t ctrl;
    mock_ctrl_init(&ctrl, 2U /* non-zero DSTRD */, 64ULL, 9U /* 512B */);
    /* Firmware left controller enabled: driver must disable then re-enable. */
    ctrl.cc   = NVME_CC_EN;
    ctrl.csts = NVME_CSTS_RDY;
    memcpy(&ctrl.disk[2U * 512U], "ZEFITE-NVME-OK", 14);

    nvme_mmio_ops_t ops = { mock_nvme_read32, mock_nvme_write32, &ctrl };
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == EOK);
    TEST_ASSERT(ctrl.intms == 0xFFFFFFFFU);
    TEST_ASSERT((ctrl.cc & NVME_CC_EN) != 0U);
    TEST_ASSERT(nvme_get_namespace_count() == 1U);

    nvme_ns_t *ns = nvme_get_namespace(0);
    TEST_ASSERT(ns != NULL && ns->present);
    TEST_ASSERT(ns->nsid == 1U);
    TEST_ASSERT(ns->sector_size == 512U);
    TEST_ASSERT(ns->total_sectors == 64ULL);
    TEST_ASSERT(strcmp(ns->model, "ZEFITE-NVME-MOCK") == 0);

    device_t *dev = device_acquire_by_name("nvme0n1");
    TEST_ASSERT(dev != NULL);

    uint8_t rbuf[512];
    size_t nread = 0;
    TEST_ASSERT(device_read(dev, 2ULL * 512U, rbuf, 512U, &nread) == EOK);
    TEST_ASSERT(nread == 512U);
    TEST_ASSERT(memcmp(rbuf, "ZEFITE-NVME-OK", 14) == 0);

    /* Unaligned access rejected */
    TEST_ASSERT(device_read(dev, 1ULL, rbuf, 512U, &nread) == -EINVAL);

    /* Write, flush, and readback */
    uint8_t wbuf[512];
    memset(wbuf, 0xA5, sizeof(wbuf));
    size_t nwritten = 0;
    TEST_ASSERT(device_write(dev, 3ULL * 512U, wbuf, 512U, &nwritten) == EOK);
    TEST_ASSERT(nwritten == 512U);
    TEST_ASSERT(device_flush(dev) == EOK);
    TEST_ASSERT(ctrl.flush_count == 1U);

    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(device_read(dev, 3ULL * 512U, rbuf, 512U, &nread) == EOK);
    TEST_ASSERT(memcmp(rbuf, wbuf, 512U) == 0);

    /* Read-only flag and live policy guard block writes; flush remains harmless EOK */
    dev->flags |= DEV_FLAG_READONLY;
    TEST_ASSERT(device_write(dev, 3ULL * 512U, wbuf, 512U, &nwritten) == -EROFS);
    TEST_ASSERT(device_flush(dev) == EOK);
    TEST_ASSERT(ctrl.flush_count == 1U);

    dev->flags &= ~DEV_FLAG_READONLY;
    live_policy_activate(live_policy_global(), true);
    TEST_ASSERT(live_policy_register_device(live_policy_global(), dev, LIVE_MEDIA_INTERNAL_FIXED) == EOK);
    TEST_ASSERT(device_write(dev, 3ULL * 512U, wbuf, 512U, &nwritten) == -EROFS);

    device_release(dev);
    live_policy_init(live_policy_global());
    nvme_reset();
}

static void test_nvme_4k_sector_and_phase_wrap(void) {
    device_subsystem_init();
    mock_nvme_ctrl_t ctrl;
    mock_ctrl_init(&ctrl, 0U, 32ULL, 12U /* 4096B */);

    nvme_mmio_ops_t ops = { mock_nvme_read32, mock_nvme_write32, &ctrl };
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == EOK);
    TEST_ASSERT(nvme_get_namespace_count() == 1U);
    TEST_ASSERT(nvme_get_namespace(0)->sector_size == 4096U);

    device_t *dev = device_acquire_by_name("nvme0n1");
    TEST_ASSERT(dev != NULL);

    static uint8_t wbuf[4096];
    static uint8_t rbuf[4096];
    /* Execute > 2 * NVME_QUEUE_DEPTH commands to wrap SQ/CQ rings and flip phase twice */
    for (uint32_t s = 0; s < 24U; s++) {
        memset(wbuf, (int)(0x30U + s), sizeof(wbuf));
        size_t n = 0;
        TEST_ASSERT(device_write(dev, (uint64_t)s * 4096ULL, wbuf, 4096U, &n) == EOK);
        TEST_ASSERT(n == 4096U);
        memset(rbuf, 0, sizeof(rbuf));
        TEST_ASSERT(device_read(dev, (uint64_t)s * 4096ULL, rbuf, 4096U, &n) == EOK);
        TEST_ASSERT(n == 4096U);
        TEST_ASSERT(memcmp(rbuf, wbuf, 4096U) == 0);
    }
    TEST_ASSERT(ctrl.io_cmds_run == 48U);

    device_release(dev);
    nvme_reset();
}

static void test_nvme_bounds_and_multi_chunk(void) {
    device_subsystem_init();
    mock_nvme_ctrl_t ctrl;
    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);

    nvme_mmio_ops_t ops = { mock_nvme_read32, mock_nvme_write32, &ctrl };
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == EOK);
    device_t *dev = &nvme_get_namespace(0)->base;
    const device_ops_t *dops = nvme_get_ops();
    const uint64_t disk_bytes = 64ULL * 512ULL;

    /* 16 sectors (8 KiB) exceeds 4 KiB bounce buffer and requires 2 I/O commands */
    static uint8_t wbuf[16U * 512U];
    static uint8_t rbuf[16U * 512U];
    for (size_t i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(i * 11U + 5U);
    }
    size_t n = 0;
    TEST_ASSERT(dops->write(dev, 10ULL * 512ULL, wbuf, sizeof(wbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(wbuf));
    TEST_ASSERT(ctrl.io_cmds_run == 2U);
    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(dops->read(dev, 10ULL * 512ULL, rbuf, sizeof(rbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(rbuf));
    TEST_ASSERT(memcmp(rbuf, wbuf, sizeof(rbuf)) == 0);

    /* Reads straddling EOF truncate; reads at/past EOF return 0; unaligned count fails */
    TEST_ASSERT(dops->read(dev, 63ULL * 512ULL, rbuf, 2U * 512U, &n) == EOK);
    TEST_ASSERT(n == 512U);
    TEST_ASSERT(dops->read(dev, disk_bytes, rbuf, 512U, &n) == EOK);
    TEST_ASSERT(n == 0U);
    TEST_ASSERT(dops->read(dev, 0ULL, rbuf, 513U, &n) == -EINVAL);

    /* Writes past EOF and wrapping offset/count refused */
    TEST_ASSERT(dops->write(dev, 63ULL * 512ULL, wbuf, 2U * 512U, &n) == -ENOSPC);
    TEST_ASSERT(n == 0U);
    TEST_ASSERT(dops->write(dev, disk_bytes, wbuf, 512U, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, UINT64_MAX - 511ULL, wbuf, 512U, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, 512ULL, wbuf, (size_t)(SIZE_MAX - 511ULL), &n) == -ENOSPC);

    nvme_reset();
}

static void test_nvme_error_and_capability_paths(void) {
    mock_nvme_ctrl_t ctrl;
    nvme_mmio_ops_t ops = { mock_nvme_read32, mock_nvme_write32, &ctrl };

    device_subsystem_init();
    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.cap = 0ULL;
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -ENODEV);

    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.cap |= (1ULL << 48); /* MPSMIN = 1 (> 4 KiB) */
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -ENOTSUP);

    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.cap &= ~NVME_CAP_CSS_NVM;
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -ENOTSUP);

    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.cap &= ~NVME_CAP_MQES_MASK; /* MQES = 0 => 1 entry (< 2) */
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -ENOTSUP);

    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.cfs_on_enable = true;
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -EIO);
    TEST_ASSERT((ctrl.cc & NVME_CC_EN) == 0U);

    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    ctrl.fail_identify = true;
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == -EIO);
    TEST_ASSERT((ctrl.cc & NVME_CC_EN) == 0U);

    /* I/O failure mid-session */
    device_subsystem_init();
    mock_ctrl_init(&ctrl, 0U, 64ULL, 9U);
    TEST_ASSERT(nvme_init_with_ops(0xFEB00000ULL, &ops) == EOK);
    device_t *dev = device_acquire_by_name("nvme0n1");
    TEST_ASSERT(dev != NULL);
    ctrl.fail_io_cmd = true;
    uint8_t buf[512];
    size_t n = 0;
    TEST_ASSERT(device_read(dev, 0ULL, buf, 512U, &n) == -EIO);
    TEST_ASSERT(n == 0U);
    device_release(dev);
    nvme_reset();
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: PCIe NVMe Driver ===\n");
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
    test_nvme_invalid_args();
    test_nvme_probe_rw_flush_and_ro_guard();
    test_nvme_4k_sector_and_phase_wrap();
    test_nvme_bounds_and_multi_chunk();
    test_nvme_error_and_capability_paths();
    printf("[PASS] unit_tests_nvme\n");
    return 0;
}
