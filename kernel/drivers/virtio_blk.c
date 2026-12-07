#include "zefite/drivers/virtio_blk.h"
#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/live/live_policy.h"
#include "zefite/sync.h"
#include "zefite/kstring.h"

#define VIRTIO_BLK_SPIN_TIMEOUT 200000U
#define VIRTIO_BLK_PAGE_SIZE    4096U
#define VIRTIO_BLK_BOUNCE_SECTS (VIRTIO_BLK_PAGE_SIZE / VIRTIO_BLK_SECTOR_SIZE)

typedef struct virtio_blk_state {
    virtio_blk_drive_t drives[VIRTIO_BLK_MAX_DRIVES];
    size_t             drive_count;
    spinlock_t         lock;
} virtio_blk_state_t;

static virtio_blk_state_t g_vblk;

static inline void vblk_barrier(void) {
    __asm__ volatile("" ::: "memory");
}

#if !defined(ZEFITE_HOST_TEST)
static uint8_t hw_vblk_read8(void *ctx, uint16_t offset) {
    return inb((uint16_t)((uintptr_t)ctx + offset));
}

static uint16_t hw_vblk_read16(void *ctx, uint16_t offset) {
    return inw((uint16_t)((uintptr_t)ctx + offset));
}

static uint32_t hw_vblk_read32(void *ctx, uint16_t offset) {
    return inl((uint16_t)((uintptr_t)ctx + offset));
}

static void hw_vblk_write8(void *ctx, uint16_t offset, uint8_t val) {
    outb((uint16_t)((uintptr_t)ctx + offset), val);
}

static void hw_vblk_write16(void *ctx, uint16_t offset, uint16_t val) {
    outw((uint16_t)((uintptr_t)ctx + offset), val);
}

static void hw_vblk_write32(void *ctx, uint16_t offset, uint32_t val) {
    outl((uint16_t)((uintptr_t)ctx + offset), val);
}
#endif

static void *vblk_alloc_pages(size_t page_count) {
    if (page_count == 0U) {
        return NULL;
    }
#if defined(ZEFITE_HOST_TEST)
    size_t bytes = page_count * VIRTIO_BLK_PAGE_SIZE;
    void *raw = kmalloc(bytes + VIRTIO_BLK_PAGE_SIZE);
    if (!raw) {
        return NULL;
    }
    uintptr_t aligned = ((uintptr_t)raw + (VIRTIO_BLK_PAGE_SIZE - 1U)) &
                        ~(uintptr_t)(VIRTIO_BLK_PAGE_SIZE - 1U);
    kmemset((void *)aligned, 0, bytes);
    return (void *)aligned;
#else
    uint64_t phys = pmm_alloc_frames(page_count);
    if (phys == PMM_FRAME_INVALID) {
        return NULL;
    }
    kmemset((void *)(uintptr_t)phys, 0, page_count * VIRTIO_BLK_PAGE_SIZE);
    return (void *)(uintptr_t)phys;
#endif
}

static int virtio_blk_submit(virtio_blk_drive_t *drv, uint32_t req_type,
                             uint64_t sector, bool is_write, size_t byte_count) {
    kmemset(drv->req_hdr, 0, sizeof(*drv->req_hdr));
    drv->req_hdr->type   = req_type;
    drv->req_hdr->sector = sector;
    *drv->req_status     = 0xFFU;

    drv->desc[0].addr = (uint64_t)(uintptr_t)drv->req_hdr;
    drv->desc[0].len  = (uint32_t)sizeof(*drv->req_hdr);
    drv->desc[0].flags = VIRTIO_BLK_DESC_F_NEXT;
    drv->desc[0].next  = 1U;

    if (byte_count > 0U) {
        drv->desc[1].addr  = (uint64_t)(uintptr_t)drv->dma_buf;
        drv->desc[1].len   = (uint32_t)byte_count;
        drv->desc[1].flags = (uint16_t)(VIRTIO_BLK_DESC_F_NEXT |
                                        (is_write ? 0U : VIRTIO_BLK_DESC_F_WRITE));
        drv->desc[1].next  = 2U;

        drv->desc[2].addr  = (uint64_t)(uintptr_t)drv->req_status;
        drv->desc[2].len   = 1U;
        drv->desc[2].flags = VIRTIO_BLK_DESC_F_WRITE;
        drv->desc[2].next  = 0U;
    } else {
        drv->desc[1].addr  = (uint64_t)(uintptr_t)drv->req_status;
        drv->desc[1].len   = 1U;
        drv->desc[1].flags = VIRTIO_BLK_DESC_F_WRITE;
        drv->desc[1].next  = 0U;
    }

    uint16_t slot = (uint16_t)(drv->avail_idx % drv->queue_size);
    drv->avail_ring[slot] = 0U;
    vblk_barrier();
    drv->avail_idx++;
    *drv->avail_idx_ptr = drv->avail_idx;
    vblk_barrier();

    drv->io.write16(drv->io.ctx, VIRTIO_PCI_QUEUE_NOTIFY, 0U);

    for (uint32_t i = 0; i < VIRTIO_BLK_SPIN_TIMEOUT; i++) {
        if (*drv->used_idx_ptr != drv->last_used_idx) {
            vblk_barrier();
            drv->last_used_idx++;
            uint8_t st = *drv->req_status;
            if (st == VIRTIO_BLK_S_OK) {
                return EOK;
            }
            if (st == VIRTIO_BLK_S_UNSUPP) {
                return -ENOTSUP;
            }
            return -EIO;
        }
        pause();
    }

    return -ETIMEDOUT;
}

static int virtio_blk_dev_open(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    virtio_blk_drive_t *drv = (virtio_blk_drive_t *)dev->driver_data;
    return (drv && drv->present) ? EOK : -ENODEV;
}

static int virtio_blk_dev_close(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int virtio_blk_dev_read(device_t *dev, uint64_t offset, void *buf,
                               size_t count, size_t *bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    *bytes_read = 0;
    virtio_blk_drive_t *drv = (virtio_blk_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    if ((offset % VIRTIO_BLK_SECTOR_SIZE) != 0U ||
        (count % VIRTIO_BLK_SECTOR_SIZE) != 0U) {
        return -EINVAL;
    }
    uint64_t total_bytes = drv->total_sectors * (uint64_t)VIRTIO_BLK_SECTOR_SIZE;
    if (offset >= total_bytes || count == 0U) {
        return EOK;
    }
    size_t to_read = count;
    if ((uint64_t)to_read > total_bytes - offset) {
        to_read = (size_t)(total_bytes - offset);
    }

    spinlock_acquire(&g_vblk.lock);
    size_t done = 0;
    while (done < to_read) {
        uint64_t sector = (offset + done) / VIRTIO_BLK_SECTOR_SIZE;
        size_t rem_sectors = (to_read - done) / VIRTIO_BLK_SECTOR_SIZE;
        size_t chunk = (rem_sectors > VIRTIO_BLK_BOUNCE_SECTS) ? VIRTIO_BLK_BOUNCE_SECTS : rem_sectors;
        size_t chunk_bytes = chunk * VIRTIO_BLK_SECTOR_SIZE;

        int rc = virtio_blk_submit(drv, VIRTIO_BLK_T_IN, sector, false, chunk_bytes);
        if (rc != EOK) {
            spinlock_release(&g_vblk.lock);
            *bytes_read = done;
            return rc;
        }
        kmemcpy((uint8_t *)buf + done, drv->dma_buf, chunk_bytes);
        done += chunk_bytes;
    }
    spinlock_release(&g_vblk.lock);

    *bytes_read = done;
    return EOK;
}

static int virtio_blk_dev_write(device_t *dev, uint64_t offset, const void *buf,
                                size_t count, size_t *bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    *bytes_written = 0;
    if ((dev->flags & DEV_FLAG_READONLY) != 0U ||
        live_policy_check_device_write(live_policy_global(), dev) != EOK) {
        return -EROFS;
    }
    virtio_blk_drive_t *drv = (virtio_blk_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    if ((offset % VIRTIO_BLK_SECTOR_SIZE) != 0U ||
        (count % VIRTIO_BLK_SECTOR_SIZE) != 0U) {
        return -EINVAL;
    }
    uint64_t total_bytes = drv->total_sectors * (uint64_t)VIRTIO_BLK_SECTOR_SIZE;
    if (offset > total_bytes || (uint64_t)count > total_bytes - offset) {
        return -ENOSPC;
    }

    spinlock_acquire(&g_vblk.lock);
    size_t done = 0;
    while (done < count) {
        uint64_t sector = (offset + done) / VIRTIO_BLK_SECTOR_SIZE;
        size_t rem_sectors = (count - done) / VIRTIO_BLK_SECTOR_SIZE;
        size_t chunk = (rem_sectors > VIRTIO_BLK_BOUNCE_SECTS) ? VIRTIO_BLK_BOUNCE_SECTS : rem_sectors;
        size_t chunk_bytes = chunk * VIRTIO_BLK_SECTOR_SIZE;

        kmemcpy(drv->dma_buf, (const uint8_t *)buf + done, chunk_bytes);
        int rc = virtio_blk_submit(drv, VIRTIO_BLK_T_OUT, sector, true, chunk_bytes);
        if (rc != EOK) {
            spinlock_release(&g_vblk.lock);
            *bytes_written = done;
            return rc;
        }
        done += chunk_bytes;
    }
    spinlock_release(&g_vblk.lock);

    *bytes_written = done;
    return EOK;
}

static int virtio_blk_dev_flush(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    if ((dev->flags & DEV_FLAG_READONLY) != 0U) {
        return EOK;
    }
    virtio_blk_drive_t *drv = (virtio_blk_drive_t *)dev->driver_data;
    if (!drv || !drv->present) {
        return -ENODEV;
    }
    if (!drv->has_flush) {
        return EOK;
    }
    spinlock_acquire(&g_vblk.lock);
    int rc = virtio_blk_submit(drv, VIRTIO_BLK_T_FLUSH, 0ULL, false, 0U);
    spinlock_release(&g_vblk.lock);
    return rc;
}

static const device_ops_t g_virtio_blk_ops = {
    .open  = virtio_blk_dev_open,
    .close = virtio_blk_dev_close,
    .read  = virtio_blk_dev_read,
    .write = virtio_blk_dev_write,
    .ioctl = NULL,
    .flush = virtio_blk_dev_flush
};

static int virtio_blk_probe_controller(const virtio_blk_io_ops_t *ops) {
    if (g_vblk.drive_count >= VIRTIO_BLK_MAX_DRIVES) {
        return -ENOSPC;
    }
    if (!ops || !ops->read8 || !ops->read16 || !ops->read32 ||
        !ops->write8 || !ops->write16 || !ops->write32) {
        return -EINVAL;
    }

    /* Reset device and acknowledge driver binding */
    ops->write8(ops->ctx, VIRTIO_PCI_STATUS, 0U);
    ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_ACK);
    ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_ACK | VIRTIO_BLK_STATUS_DRIVER);

    uint32_t host_feat = ops->read32(ops->ctx, VIRTIO_PCI_HOST_FEATURES);
    uint32_t guest_feat = host_feat & (VIRTIO_BLK_F_RO | VIRTIO_BLK_F_BLK_SIZE | VIRTIO_BLK_F_FLUSH);
    ops->write32(ops->ctx, VIRTIO_PCI_GUEST_FEATURES, guest_feat);

    uint64_t cap_lo = ops->read32(ops->ctx, VIRTIO_PCI_CONFIG_CAP_LO);
    uint64_t cap_hi = ops->read32(ops->ctx, VIRTIO_PCI_CONFIG_CAP_HI);
    uint64_t capacity = (cap_hi << 32) | cap_lo;
    if (capacity == 0ULL || capacity > (UINT64_MAX / (uint64_t)VIRTIO_BLK_SECTOR_SIZE)) {
        ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_FAILED);
        return -ENODEV;
    }

    uint32_t logical_blk_size = 4096U;
    if ((guest_feat & VIRTIO_BLK_F_BLK_SIZE) != 0U) {
        uint32_t cfg_blk = ops->read32(ops->ctx, VIRTIO_PCI_CONFIG_BLK_SIZE);
        if (cfg_blk >= VIRTIO_BLK_SECTOR_SIZE &&
            (cfg_blk % VIRTIO_BLK_SECTOR_SIZE) == 0U &&
            cfg_blk <= 4096U) {
            logical_blk_size = cfg_blk;
        }
    }

    ops->write16(ops->ctx, VIRTIO_PCI_QUEUE_SEL, 0U);
    uint16_t qsz = ops->read16(ops->ctx, VIRTIO_PCI_QUEUE_NUM);
    if (qsz < 4U || qsz > VIRTIO_BLK_MAX_QUEUE_SIZE || (qsz & (qsz - 1U)) != 0U) {
        ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_FAILED);
        return -ENOTSUP;
    }

    size_t desc_bytes  = (size_t)qsz * sizeof(virtio_blk_vring_desc_t);
    size_t avail_bytes = 6U + (2U * (size_t)qsz);
    size_t used_offset = (desc_bytes + avail_bytes + (VIRTIO_BLK_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_BLK_VRING_ALIGN - 1U);
    size_t used_bytes  = 6U + (8U * (size_t)qsz);
    size_t vring_total = (used_offset + used_bytes + (VIRTIO_BLK_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_BLK_VRING_ALIGN - 1U);

    uint8_t *vring_mem = (uint8_t *)vblk_alloc_pages(vring_total / VIRTIO_BLK_PAGE_SIZE);
    uint8_t *req_page  = (uint8_t *)vblk_alloc_pages(1U);
    uint8_t *dma_page  = (uint8_t *)vblk_alloc_pages(1U);
    if (!vring_mem || !req_page || !dma_page) {
        ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_FAILED);
        return -ENOMEM;
    }

    uint64_t vring_pfn = ((uint64_t)(uintptr_t)vring_mem) >> 12;
    if (vring_pfn > 0xFFFFFFFFULL) {
        ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_FAILED);
        return -ENOTSUP;
    }

    virtio_blk_drive_t *drv = &g_vblk.drives[g_vblk.drive_count];
    kmemset(drv, 0, sizeof(*drv));
    drv->io               = *ops;
    drv->present          = true;
    drv->read_only        = ((guest_feat & VIRTIO_BLK_F_RO) != 0U);
    drv->has_flush        = ((guest_feat & VIRTIO_BLK_F_FLUSH) != 0U);
    drv->features         = guest_feat;
    drv->queue_size       = qsz;
    drv->total_sectors    = capacity;
    drv->logical_blk_size = logical_blk_size;
    drv->vring_mem        = vring_mem;
    drv->desc             = (virtio_blk_vring_desc_t *)vring_mem;
    drv->avail_flags      = (uint16_t *)(vring_mem + desc_bytes);
    drv->avail_idx_ptr    = (uint16_t *)(vring_mem + desc_bytes + 2U);
    drv->avail_ring       = (uint16_t *)(vring_mem + desc_bytes + 4U);
    drv->used_idx_ptr     = (volatile uint16_t *)(vring_mem + used_offset + 2U);
    drv->used_ring        = (volatile virtio_blk_vring_used_elem_t *)(vring_mem + used_offset + 4U);
    drv->req_hdr          = (virtio_blk_req_hdr_t *)req_page;
    drv->req_status       = (volatile uint8_t *)(req_page + 64U);
    drv->dma_buf          = dma_page;

    /* Suppress interrupts during polled execution */
    *drv->avail_flags = 1U;

    ops->write32(ops->ctx, VIRTIO_PCI_QUEUE_PFN, (uint32_t)vring_pfn);
    ops->write8(ops->ctx, VIRTIO_PCI_STATUS,
                VIRTIO_BLK_STATUS_ACK | VIRTIO_BLK_STATUS_DRIVER | VIRTIO_BLK_STATUS_DRIVER_OK);

    drv->base.dev_id    = DEVICE_ID_INVALID;
    drv->base.parent_id = DEVICE_ID_INVALID;
    ksnprintf(drv->base.name, DEVICE_NAME_MAX_LEN, "vd%c",
              (char)('a' + (int)g_vblk.drive_count));
    drv->base.dev_class = DEV_CLASS_BLOCK;
    drv->base.status    = DEV_STATUS_ONLINE;
    drv->base.flags     = drv->read_only ? DEV_FLAG_READONLY : DEV_FLAG_NONE;
    drv->base.ops       = &g_virtio_blk_ops;
    drv->base.driver_data = drv;
    drv->base.block_info.sector_size   = VIRTIO_BLK_SECTOR_SIZE;
    drv->base.block_info.total_sectors = capacity;
    drv->base.block_info.block_size    = logical_blk_size;

    if (device_register(&drv->base) != EOK) {
        drv->present = false;
        ops->write8(ops->ctx, VIRTIO_PCI_STATUS, VIRTIO_BLK_STATUS_FAILED);
        return -EIO;
    }

    if (live_policy_global()->active) {
        (void)live_policy_register_device(live_policy_global(), &drv->base,
                                          LIVE_MEDIA_INTERNAL_FIXED);
    }

    g_vblk.drive_count++;
    return EOK;
}

int virtio_blk_init_with_ops(uint16_t io_base, const virtio_blk_io_ops_t *ops) {
    if (io_base == 0U || !ops) {
        return -EINVAL;
    }
    virtio_blk_reset();
    return virtio_blk_probe_controller(ops);
}

int virtio_blk_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    virtio_blk_reset();
    size_t pci_cnt = pci_get_device_count();
    for (size_t i = 0; i < pci_cnt && g_vblk.drive_count < VIRTIO_BLK_MAX_DRIVES; i++) {
        const pci_device_t *pdev = pci_find_by_id(VIRTIO_PCI_VENDOR_ID,
                                                  VIRTIO_PCI_DEV_BLK_LEGACY, i);
        if (!pdev) {
            break;
        }
        /* Advance outer index to match the found device */
        while (i < pci_cnt && pci_get_device(i) != pdev) {
            i++;
        }
        if (!pdev->bars[0].valid || !pdev->bars[0].is_io ||
            pdev->bars[0].base == 0ULL || pdev->bars[0].base > 0xFFFFULL ||
            pdev->bars[0].size < 0x20ULL) {
            continue;
        }

        (void)pci_enable_io(pdev);
        (void)pci_enable_bus_master(pdev);

        virtio_blk_io_ops_t hw_ops = {
            .read8   = hw_vblk_read8,
            .read16  = hw_vblk_read16,
            .read32  = hw_vblk_read32,
            .write8  = hw_vblk_write8,
            .write16 = hw_vblk_write16,
            .write32 = hw_vblk_write32,
            .ctx     = (void *)(uintptr_t)pdev->bars[0].base
        };
        (void)virtio_blk_probe_controller(&hw_ops);
    }

    return (g_vblk.drive_count > 0U) ? EOK : -ENODEV;
#endif
}

void virtio_blk_reset(void) {
    kmemset(&g_vblk, 0, sizeof(g_vblk));
    spinlock_init(&g_vblk.lock);
}

size_t virtio_blk_get_drive_count(void) {
    return g_vblk.drive_count;
}

virtio_blk_drive_t *virtio_blk_get_drive(size_t index) {
    if (index >= g_vblk.drive_count) {
        return NULL;
    }
    return &g_vblk.drives[index];
}

const device_ops_t *virtio_blk_get_ops(void) {
    return &g_virtio_blk_ops;
}
