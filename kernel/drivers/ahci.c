#include "zefite/drivers/ahci.h"
#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/live/live_policy.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

#define AHCI_SPIN_TIMEOUT     200000U
#define AHCI_BOUNCE_SECTORS   8U

typedef struct ahci_ctrl_state {
    uint64_t        abar_phys;
    uint32_t        cap;
    ahci_mmio_ops_t ops;
    bool            has_ops;
    bool            initialized;
    ahci_drive_t    drives[AHCI_MAX_DRIVES];
    size_t          drive_count;
    spinlock_t      lock;
} ahci_ctrl_state_t;

static ahci_ctrl_state_t g_ahci;

static uint32_t ahci_mmio_read32(uint32_t offset) {
    return g_ahci.ops.read32(g_ahci.ops.ctx, offset);
}

static void ahci_mmio_write32(uint32_t offset, uint32_t val) {
    g_ahci.ops.write32(g_ahci.ops.ctx, offset, val);
}

#if !defined(ZEFITE_HOST_TEST)
static uint32_t hw_ahci_read32(void *ctx, uint32_t offset) {
    uintptr_t base = (uintptr_t)ctx;
    volatile const uint32_t *reg = (volatile const uint32_t *)(base + offset);
    return *reg;
}

static void hw_ahci_write32(void *ctx, uint32_t offset, uint32_t val) {
    uintptr_t base = (uintptr_t)ctx;
    volatile uint32_t *reg = (volatile uint32_t *)(base + offset);
    *reg = val;
}
#endif

static int ahci_port_stop(uint8_t port) {
    uint32_t pbase = AHCI_PORT_BASE(port);
    uint32_t cmd = ahci_mmio_read32(pbase + AHCI_PORT_CMD);
    cmd &= ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE);
    ahci_mmio_write32(pbase + AHCI_PORT_CMD, cmd);

    for (uint32_t i = 0; i < AHCI_SPIN_TIMEOUT; i++) {
        uint32_t cur = ahci_mmio_read32(pbase + AHCI_PORT_CMD);
        if ((cur & (AHCI_PxCMD_FR | AHCI_PxCMD_CR)) == 0U) {
            return EOK;
        }
        pause();
    }
    return -ETIMEDOUT;
}

static void ahci_port_start(uint8_t port) {
    uint32_t pbase = AHCI_PORT_BASE(port);
    for (uint32_t i = 0; i < AHCI_SPIN_TIMEOUT; i++) {
        if ((ahci_mmio_read32(pbase + AHCI_PORT_CMD) & AHCI_PxCMD_CR) == 0U) {
            break;
        }
        pause();
    }
    uint32_t cmd = ahci_mmio_read32(pbase + AHCI_PORT_CMD);
    cmd |= AHCI_PxCMD_FRE | AHCI_PxCMD_ST;
    ahci_mmio_write32(pbase + AHCI_PORT_CMD, cmd);
}

/*
 * PxSIG is only valid once the device's initial D2H Register FIS has been
 * received, which requires FIS receive (PxCMD.FRE). Firmware may hand the
 * port over with FRE clear and PxSIG still at its reset value.
 */
static int ahci_port_read_signature(uint8_t port, uint32_t *sig_out) {
    uint32_t pbase = AHCI_PORT_BASE(port);
    uint32_t cmd = ahci_mmio_read32(pbase + AHCI_PORT_CMD);
    ahci_mmio_write32(pbase + AHCI_PORT_CMD, cmd | AHCI_PxCMD_FRE);

    for (uint32_t i = 0; i < AHCI_SPIN_TIMEOUT; i++) {
        uint32_t sig = ahci_mmio_read32(pbase + AHCI_PORT_SIG);
        if (sig != AHCI_SIG_INVALID) {
            *sig_out = sig;
            return EOK;
        }
        pause();
    }
    return -ENODEV;
}

static int ahci_issue_cmd(ahci_drive_t *drv, uint8_t ata_cmd, uint64_t lba,
                          uint16_t sector_count, bool is_write, size_t byte_count) {
    uint32_t pbase = AHCI_PORT_BASE(drv->port);

    for (uint32_t i = 0; i < AHCI_SPIN_TIMEOUT; i++) {
        uint32_t tfd = ahci_mmio_read32(pbase + AHCI_PORT_TFD);
        if ((tfd & (AHCI_PxTFD_BSY | AHCI_PxTFD_DRQ)) == 0U) {
            break;
        }
        if (i + 1U == AHCI_SPIN_TIMEOUT) {
            return -EBUSY;
        }
        pause();
    }

    ahci_mmio_write32(pbase + AHCI_PORT_IS, 0xFFFFFFFFU);

    ahci_cmd_header_t *hdr = &drv->cmd_list[0];
    kmemset(hdr, 0, sizeof(*hdr));
    hdr->cfl_flags = (uint8_t)(sizeof(ahci_fis_reg_h2d_t) / 4U);
    if (is_write) {
        hdr->cfl_flags |= (1U << 6);
    }
    hdr->prdtl = (byte_count > 0U) ? 1U : 0U;

    uint64_t ctbl_phys = (uint64_t)(uintptr_t)drv->cmd_table;
    hdr->ctba  = (uint32_t)(ctbl_phys & 0xFFFFFFFFULL);
    hdr->ctbau = (uint32_t)(ctbl_phys >> 32);

    kmemset(drv->cmd_table, 0, sizeof(*drv->cmd_table));
    if (byte_count > 0U) {
        uint64_t buf_phys = (uint64_t)(uintptr_t)drv->dma_buf;
        drv->cmd_table->prdt[0].dba  = (uint32_t)(buf_phys & 0xFFFFFFFFULL);
        drv->cmd_table->prdt[0].dbau = (uint32_t)(buf_phys >> 32);
        drv->cmd_table->prdt[0].dbc  = (uint32_t)((byte_count - 1U) & 0x003FFFFFU);
    }

    ahci_fis_reg_h2d_t *fis = (ahci_fis_reg_h2d_t *)drv->cmd_table->cfis;
    fis->fis_type = AHCI_FIS_TYPE_REG_H2D;
    fis->pmport_c = 0x80U;
    fis->command  = ata_cmd;
    fis->device   = (ata_cmd == AHCI_ATA_CMD_IDENTIFY) ? 0x00U : (1U << 6); /* LBA mode */
    fis->lba0     = (uint8_t)(lba & 0xFFULL);
    fis->lba1     = (uint8_t)((lba >> 8) & 0xFFULL);
    fis->lba2     = (uint8_t)((lba >> 16) & 0xFFULL);
    fis->lba3     = (uint8_t)((lba >> 24) & 0xFFULL);
    fis->lba4     = (uint8_t)((lba >> 32) & 0xFFULL);
    fis->lba5     = (uint8_t)((lba >> 40) & 0xFFULL);
    fis->countl   = (uint8_t)(sector_count & 0xFFU);
    fis->counth   = (uint8_t)((sector_count >> 8) & 0xFFU);

    ahci_mmio_write32(pbase + AHCI_PORT_CI, 1U);

    for (uint32_t i = 0; i < AHCI_SPIN_TIMEOUT; i++) {
        uint32_t ci = ahci_mmio_read32(pbase + AHCI_PORT_CI);
        uint32_t tfd = ahci_mmio_read32(pbase + AHCI_PORT_TFD);
        if ((tfd & AHCI_PxTFD_ERR) != 0U) {
            return -EIO;
        }
        if ((ci & 1U) == 0U) {
            return EOK;
        }
        pause();
    }

    return -ETIMEDOUT;
}

static int ahci_dev_open(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    ahci_drive_t *drv = (ahci_drive_t *)dev->driver_data;
    return (drv && drv->present) ? EOK : -ENODEV;
}

static int ahci_dev_close(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int ahci_dev_read(device_t *dev, uint64_t offset, void *buf, size_t count, size_t *bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    *bytes_read = 0;
    ahci_drive_t *drv = (ahci_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    if ((offset % AHCI_SECTOR_SIZE) != 0 || (count % AHCI_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }
    uint64_t total_bytes = drv->total_sectors * AHCI_SECTOR_SIZE;
    if (offset >= total_bytes || count == 0U) {
        return EOK;
    }
    size_t to_read = count;
    if (to_read > total_bytes - offset) {
        to_read = (size_t)(total_bytes - offset);
    }

    spinlock_acquire(&g_ahci.lock);
    size_t done = 0;
    while (done < to_read) {
        uint64_t lba = (offset + done) / AHCI_SECTOR_SIZE;
        size_t rem_sectors = (to_read - done) / AHCI_SECTOR_SIZE;
        uint16_t chunk = (uint16_t)((rem_sectors > AHCI_BOUNCE_SECTORS) ? AHCI_BOUNCE_SECTORS : rem_sectors);
        size_t chunk_bytes = (size_t)chunk * AHCI_SECTOR_SIZE;

        int rc = ahci_issue_cmd(drv, AHCI_ATA_CMD_READ_EXT, lba, chunk, false, chunk_bytes);
        if (rc != EOK) {
            spinlock_release(&g_ahci.lock);
            *bytes_read = done;
            return rc;
        }
        kmemcpy((uint8_t *)buf + done, drv->dma_buf, chunk_bytes);
        done += chunk_bytes;
    }
    spinlock_release(&g_ahci.lock);

    *bytes_read = done;
    return EOK;
}

static int ahci_dev_write(device_t *dev, uint64_t offset, const void *buf, size_t count, size_t *bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    *bytes_written = 0;
    if ((dev->flags & DEV_FLAG_READONLY) != 0U ||
        live_policy_check_device_write(live_policy_global(), dev) != EOK) {
        return -EROFS;
    }
    ahci_drive_t *drv = (ahci_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    if ((offset % AHCI_SECTOR_SIZE) != 0 || (count % AHCI_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }
    uint64_t total_bytes = drv->total_sectors * AHCI_SECTOR_SIZE;
    if (offset > total_bytes || count > total_bytes - offset) {
        return -ENOSPC;
    }

    spinlock_acquire(&g_ahci.lock);
    size_t done = 0;
    while (done < count) {
        uint64_t lba = (offset + done) / AHCI_SECTOR_SIZE;
        size_t rem_sectors = (count - done) / AHCI_SECTOR_SIZE;
        uint16_t chunk = (uint16_t)((rem_sectors > AHCI_BOUNCE_SECTORS) ? AHCI_BOUNCE_SECTORS : rem_sectors);
        size_t chunk_bytes = (size_t)chunk * AHCI_SECTOR_SIZE;

        kmemcpy(drv->dma_buf, (const uint8_t *)buf + done, chunk_bytes);
        int rc = ahci_issue_cmd(drv, AHCI_ATA_CMD_WRITE_EXT, lba, chunk, true, chunk_bytes);
        if (rc != EOK) {
            spinlock_release(&g_ahci.lock);
            *bytes_written = done;
            return rc;
        }
        done += chunk_bytes;
    }
    spinlock_release(&g_ahci.lock);

    *bytes_written = done;
    return EOK;
}

static int ahci_dev_flush(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    if ((dev->flags & DEV_FLAG_READONLY) != 0U) {
        return EOK;
    }
    ahci_drive_t *drv = (ahci_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    spinlock_acquire(&g_ahci.lock);
    int rc = ahci_issue_cmd(drv, AHCI_ATA_CMD_FLUSH_EXT, 0ULL, 0U, false, 0U);
    spinlock_release(&g_ahci.lock);
    return rc;
}

static const device_ops_t g_ahci_ops = {
    .open  = ahci_dev_open,
    .close = ahci_dev_close,
    .read  = ahci_dev_read,
    .write = ahci_dev_write,
    .ioctl = NULL,
    .flush = ahci_dev_flush
};

static void *ahci_alloc_dma_page(void) {
#if defined(ZEFITE_HOST_TEST)
    void *raw = kmalloc(8192U);
    if (!raw) {
        return NULL;
    }
    uintptr_t aligned = ((uintptr_t)raw + 4095U) & ~(uintptr_t)4095U;
    kmemset((void *)aligned, 0, 4096U);
    return (void *)aligned;
#else
    uint64_t phys = pmm_alloc_frame();
    if (phys == PMM_FRAME_INVALID) {
        return NULL;
    }
    kmemset((void *)(uintptr_t)phys, 0, 4096U);
    return (void *)(uintptr_t)phys;
#endif
}

static int ahci_parse_identify(ahci_drive_t *drv, const uint16_t *id) {
    /* Only READ/WRITE DMA EXT are issued, so the 48-bit feature set is mandatory. */
    if ((id[AHCI_ID_WORD_CMDSET2] & AHCI_ID_CMDSET2_LBA48) == 0U) {
        return -ENOTSUP;
    }
    uint64_t lba48 = ((uint64_t)id[103] << 48) | ((uint64_t)id[102] << 32) |
                     ((uint64_t)id[101] << 16) | (uint64_t)id[100];
    uint64_t lba28 = ((uint64_t)id[61] << 16) | (uint64_t)id[60];
    drv->total_sectors = (lba48 > 0ULL) ? lba48 : lba28;
    if (drv->total_sectors == 0ULL) {
        return -ENODEV;
    }

    for (size_t i = 0; i < 20U; i++) {
        uint16_t w = id[27U + i];
        drv->model[i * 2U]     = (char)((w >> 8) & 0xFFU);
        drv->model[i * 2U + 1] = (char)(w & 0xFFU);
    }
    drv->model[40] = '\0';
    for (int i = 39; i >= 0; i--) {
        if (drv->model[i] == ' ' || drv->model[i] == '\0') {
            drv->model[i] = '\0';
        } else {
            break;
        }
    }
    return EOK;
}

static bool ahci_dma_reachable(const void *page) {
    if ((g_ahci.cap & AHCI_CAP_S64A) != 0U) {
        return true;
    }
    return ((uint64_t)(uintptr_t)page + 4096ULL) <= 0x100000000ULL;
}

/*
 * A port that failed after its engines were pointed at our pages is stopped
 * but its pages are deliberately not freed: if the stop timed out the HBA may
 * still write the Received FIS area.
 */
static int ahci_probe_abort(uint8_t port, int rc) {
    (void)ahci_port_stop(port);
    return rc;
}

static int ahci_probe_port(uint8_t port) {
    if (g_ahci.drive_count >= AHCI_MAX_DRIVES) {
        return -ENOSPC;
    }
    uint32_t pbase = AHCI_PORT_BASE(port);
    uint32_t ssts = ahci_mmio_read32(pbase + AHCI_PORT_SSTS);
    if ((ssts & AHCI_SSTS_DET_MASK) != AHCI_SSTS_DET_PRESENT ||
        (ssts & AHCI_SSTS_IPM_MASK) != AHCI_SSTS_IPM_ACTIVE) {
        return -ENODEV;
    }

    /* A known non-ATA signature is rejected before any DMA memory is committed. */
    uint32_t sig = ahci_mmio_read32(pbase + AHCI_PORT_SIG);
    if (sig != AHCI_SIG_ATA && sig != AHCI_SIG_INVALID) {
        return -ENOTSUP;
    }

    if (ahci_port_stop(port) != EOK) {
        return -ETIMEDOUT;
    }

    /* Pack Command List (0..1023), Received FIS (1024..1279), Command Table (1280..1535) in one page */
    uint8_t *ctrl_page = (uint8_t *)ahci_alloc_dma_page();
    uint8_t *dma_page  = (uint8_t *)ahci_alloc_dma_page();
    if (!ctrl_page || !dma_page) {
        return -ENOMEM;
    }
    if (!ahci_dma_reachable(ctrl_page) || !ahci_dma_reachable(dma_page)) {
        return -ENOTSUP;
    }

    ahci_drive_t *drv = &g_ahci.drives[g_ahci.drive_count];
    kmemset(drv, 0, sizeof(*drv));
    drv->port      = port;
    drv->cmd_list  = (ahci_cmd_header_t *)ctrl_page;
    drv->rx_fis    = ctrl_page + 1024U;
    drv->cmd_table = (ahci_cmd_table_t *)(ctrl_page + 1280U);
    drv->dma_buf   = dma_page;

    uint64_t clb_phys = (uint64_t)(uintptr_t)drv->cmd_list;
    uint64_t fb_phys  = (uint64_t)(uintptr_t)drv->rx_fis;
    ahci_mmio_write32(pbase + AHCI_PORT_CLB,  (uint32_t)(clb_phys & 0xFFFFFFFFULL));
    ahci_mmio_write32(pbase + AHCI_PORT_CLBU, (uint32_t)(clb_phys >> 32));
    ahci_mmio_write32(pbase + AHCI_PORT_FB,   (uint32_t)(fb_phys & 0xFFFFFFFFULL));
    ahci_mmio_write32(pbase + AHCI_PORT_FBU,  (uint32_t)(fb_phys >> 32));
    ahci_mmio_write32(pbase + AHCI_PORT_SERR, 0xFFFFFFFFU);
    ahci_mmio_write32(pbase + AHCI_PORT_IS,   0xFFFFFFFFU);

    int sig_rc = ahci_port_read_signature(port, &sig);
    if (sig_rc != EOK) {
        return ahci_probe_abort(port, sig_rc);
    }
    if (sig != AHCI_SIG_ATA) {
        return ahci_probe_abort(port, -ENOTSUP);
    }

    ahci_port_start(port);

    if (ahci_issue_cmd(drv, AHCI_ATA_CMD_IDENTIFY, 0ULL, 1U, false, AHCI_SECTOR_SIZE) != EOK) {
        return ahci_probe_abort(port, -EIO);
    }

    int id_rc = ahci_parse_identify(drv, (const uint16_t *)drv->dma_buf);
    if (id_rc != EOK) {
        return ahci_probe_abort(port, id_rc);
    }
    drv->present = true;

    drv->base.dev_id = DEVICE_ID_INVALID;
    drv->base.parent_id = DEVICE_ID_INVALID;
    ksnprintf(drv->base.name, DEVICE_NAME_MAX_LEN, "ahci%u", (unsigned int)g_ahci.drive_count);
    drv->base.dev_class = DEV_CLASS_BLOCK;
    drv->base.status = DEV_STATUS_ONLINE;
    drv->base.flags = DEV_FLAG_NONE;
    drv->base.ops = &g_ahci_ops;
    drv->base.driver_data = drv;
    drv->base.block_info.sector_size = AHCI_SECTOR_SIZE;
    drv->base.block_info.total_sectors = drv->total_sectors;
    drv->base.block_info.block_size = 4096U;

    if (device_register(&drv->base) != EOK) {
        drv->present = false;
        return ahci_probe_abort(port, -EIO);
    }

    if (live_policy_global()->active) {
        (void)live_policy_register_device(live_policy_global(), &drv->base,
                                          LIVE_MEDIA_INTERNAL_FIXED);
    }

    g_ahci.drive_count++;
    return EOK;
}

int ahci_init_with_ops(uint64_t abar_phys, const ahci_mmio_ops_t *ops) {
    if (abar_phys == 0ULL || !ops || !ops->read32 || !ops->write32) {
        return -EINVAL;
    }

    ahci_reset();
    g_ahci.abar_phys = abar_phys;
    g_ahci.ops = *ops;
    g_ahci.has_ops = true;

    /* Enable AHCI mode */
    uint32_t ghc = ahci_mmio_read32(AHCI_REG_GHC);
    if ((ghc & AHCI_GHC_AE) == 0U) {
        ahci_mmio_write32(AHCI_REG_GHC, ghc | AHCI_GHC_AE);
    }

    uint32_t pi = ahci_mmio_read32(AHCI_REG_PI);
    g_ahci.cap = ahci_mmio_read32(AHCI_REG_CAP);
    uint8_t max_ports = (uint8_t)((g_ahci.cap & AHCI_CAP_NP_MASK) + 1U);

    for (uint8_t p = 0; p < max_ports && p < AHCI_MAX_PORTS; p++) {
        if ((pi & (1U << p)) != 0U) {
            (void)ahci_probe_port(p);
        }
    }

    g_ahci.initialized = true;
    return EOK;
}

int ahci_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    const pci_device_t *pdev = pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_SATA, PCI_PROGIF_AHCI, 0);
    if (!pdev || !pdev->bars[5].valid || pdev->bars[5].is_io || pdev->bars[5].base == 0ULL) {
        return -ENODEV;
    }
    (void)pci_enable_mmio(pdev);
    (void)pci_enable_bus_master(pdev);

    ahci_mmio_ops_t hw_ops = {
        .read32  = hw_ahci_read32,
        .write32 = hw_ahci_write32,
        .ctx     = (void *)(uintptr_t)pdev->bars[5].base
    };
    return ahci_init_with_ops(pdev->bars[5].base, &hw_ops);
#endif
}

void ahci_reset(void) {
    kmemset(&g_ahci, 0, sizeof(g_ahci));
    spinlock_init(&g_ahci.lock);
}

size_t ahci_get_drive_count(void) {
    return g_ahci.drive_count;
}

ahci_drive_t *ahci_get_drive(size_t index) {
    if (index >= g_ahci.drive_count) {
        return NULL;
    }
    return &g_ahci.drives[index];
}

const device_ops_t *ahci_get_ops(void) {
    return &g_ahci_ops;
}
