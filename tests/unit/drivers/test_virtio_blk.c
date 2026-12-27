#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#endif

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/mm/heap.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/virtio_blk.h"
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

static void *alloc_host_heap_pool(size_t size) {
#if defined(_WIN32)
    void *p = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p != NULL && (((uint64_t)(uintptr_t)p) >> 12) <= 0xFFFFFFFFULL) {
        return p;
    }
#elif defined(__unix__) || defined(__APPLE__)
#if defined(MAP_32BIT)
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
#else
    void *p = mmap((void *)(uintptr_t)0x20000000ULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (p != MAP_FAILED && (((uint64_t)(uintptr_t)p) >> 12) <= 0xFFFFFFFFULL) {
        return p;
    }
#endif
    return g_heap_pool;
}

typedef struct mock_virtio_blk {
    uint32_t host_features;
    uint32_t guest_features;
    uint32_t queue_pfn;
    uint16_t queue_size;
    uint16_t queue_sel;
    uint8_t  status;
    uint64_t capacity;
    uint32_t blk_size;
    uint16_t last_avail_idx;
    uint16_t used_idx;
    uint32_t req_count;
    uint32_t flush_count;
    uint8_t  inject_status;
    uint8_t  disk[64 * VIRTIO_BLK_SECTOR_SIZE];
} mock_virtio_blk_t;

static void mock_process_queue(mock_virtio_blk_t *m) {
    if (m->queue_pfn == 0U || m->queue_size == 0U) {
        return;
    }
    uint8_t *base = (uint8_t *)(uintptr_t)((uint64_t)m->queue_pfn << 12);
    size_t desc_bytes  = (size_t)m->queue_size * sizeof(virtio_blk_vring_desc_t);
    size_t avail_bytes = 6U + (2U * (size_t)m->queue_size);
    size_t used_offset = (desc_bytes + avail_bytes + (VIRTIO_BLK_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_BLK_VRING_ALIGN - 1U);

    const virtio_blk_vring_desc_t *desc = (const virtio_blk_vring_desc_t *)base;
    const uint16_t *avail_idx_ptr = (const uint16_t *)(base + desc_bytes + 2U);
    const uint16_t *avail_ring    = (const uint16_t *)(base + desc_bytes + 4U);
    uint16_t *used_idx_ptr        = (uint16_t *)(base + used_offset + 2U);
    virtio_blk_vring_used_elem_t *used_ring =
        (virtio_blk_vring_used_elem_t *)(base + used_offset + 4U);

    while (m->last_avail_idx != *avail_idx_ptr) {
        uint16_t head = avail_ring[m->last_avail_idx % m->queue_size];
        m->last_avail_idx++;
        m->req_count++;

        const virtio_blk_req_hdr_t *hdr =
            (const virtio_blk_req_hdr_t *)(uintptr_t)desc[head].addr;
        uint16_t idx1 = desc[head].next;
        uint8_t *status_ptr = NULL;
        uint32_t written_len = 1U;

        if ((desc[idx1].flags & VIRTIO_BLK_DESC_F_NEXT) != 0U) {
            uint8_t *data = (uint8_t *)(uintptr_t)desc[idx1].addr;
            uint32_t dlen = desc[idx1].len;
            uint16_t idx2 = desc[idx1].next;
            status_ptr = (uint8_t *)(uintptr_t)desc[idx2].addr;

            if (m->inject_status != VIRTIO_BLK_S_OK) {
                *status_ptr = m->inject_status;
            } else if (hdr->type == VIRTIO_BLK_T_IN) {
                TEST_ASSERT((desc[idx1].flags & VIRTIO_BLK_DESC_F_WRITE) != 0U);
                memcpy(data, &m->disk[hdr->sector * VIRTIO_BLK_SECTOR_SIZE], dlen);
                written_len = dlen + 1U;
                *status_ptr = VIRTIO_BLK_S_OK;
            } else if (hdr->type == VIRTIO_BLK_T_OUT) {
                TEST_ASSERT((desc[idx1].flags & VIRTIO_BLK_DESC_F_WRITE) == 0U);
                memcpy(&m->disk[hdr->sector * VIRTIO_BLK_SECTOR_SIZE], data, dlen);
                *status_ptr = VIRTIO_BLK_S_OK;
            } else {
                *status_ptr = VIRTIO_BLK_S_UNSUPP;
            }
        } else {
            status_ptr = (uint8_t *)(uintptr_t)desc[idx1].addr;
            if (m->inject_status != VIRTIO_BLK_S_OK) {
                *status_ptr = m->inject_status;
            } else if (hdr->type == VIRTIO_BLK_T_FLUSH) {
                m->flush_count++;
                *status_ptr = VIRTIO_BLK_S_OK;
            } else {
                *status_ptr = VIRTIO_BLK_S_UNSUPP;
            }
        }

        used_ring[m->used_idx % m->queue_size].id  = head;
        used_ring[m->used_idx % m->queue_size].len = written_len;
        m->used_idx++;
        *used_idx_ptr = m->used_idx;
    }
}

static uint8_t mock_read8(void *ctx, uint16_t off) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_STATUS) return m->status;
    return 0U;
}

static uint16_t mock_read16(void *ctx, uint16_t off) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_QUEUE_NUM) return (m->queue_sel == 0U) ? m->queue_size : 0U;
    if (off == VIRTIO_PCI_QUEUE_SEL) return m->queue_sel;
    return 0U;
}

static uint32_t mock_read32(void *ctx, uint16_t off) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_HOST_FEATURES)   return m->host_features;
    if (off == VIRTIO_PCI_GUEST_FEATURES)  return m->guest_features;
    if (off == VIRTIO_PCI_QUEUE_PFN)       return m->queue_pfn;
    if (off == VIRTIO_PCI_CONFIG_CAP_LO)   return (uint32_t)(m->capacity & 0xFFFFFFFFULL);
    if (off == VIRTIO_PCI_CONFIG_CAP_HI)   return (uint32_t)(m->capacity >> 32);
    if (off == VIRTIO_PCI_CONFIG_BLK_SIZE) return m->blk_size;
    return 0U;
}

static void mock_write8(void *ctx, uint16_t off, uint8_t val) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_STATUS) {
        m->status = val;
        if (val == 0U) {
            m->guest_features = 0U;
            m->queue_pfn      = 0U;
            m->last_avail_idx = 0U;
            m->used_idx       = 0U;
        }
    }
}

static void mock_write16(void *ctx, uint16_t off, uint16_t val) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_QUEUE_SEL) {
        m->queue_sel = val;
    } else if (off == VIRTIO_PCI_QUEUE_NOTIFY && val == 0U) {
        mock_process_queue(m);
    }
}

static void mock_write32(void *ctx, uint16_t off, uint32_t val) {
    mock_virtio_blk_t *m = (mock_virtio_blk_t *)ctx;
    if (off == VIRTIO_PCI_GUEST_FEATURES) m->guest_features = val;
    else if (off == VIRTIO_PCI_QUEUE_PFN) m->queue_pfn = val;
}

static void mock_init(mock_virtio_blk_t *m, uint32_t features, uint16_t qsz, uint64_t sectors) {
    memset(m, 0, sizeof(*m));
    m->host_features = features;
    m->queue_size    = qsz;
    m->capacity      = sectors;
    m->blk_size      = 4096U;
    m->inject_status = VIRTIO_BLK_S_OK;
}

static virtio_blk_io_ops_t mock_ops(mock_virtio_blk_t *m) {
    virtio_blk_io_ops_t ops = {
        .read8   = mock_read8,
        .read16  = mock_read16,
        .read32  = mock_read32,
        .write8  = mock_write8,
        .write16 = mock_write16,
        .write32 = mock_write32,
        .ctx     = m
    };
    return ops;
}

static void test_vblk_invalid_args(void) {
    mock_virtio_blk_t m;
    virtio_blk_io_ops_t ops = mock_ops(&m);
    TEST_ASSERT(virtio_blk_init_with_ops(0U, &ops) == -EINVAL);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, NULL) == -EINVAL);
    ops.read32 = NULL;
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == -EINVAL);
    TEST_ASSERT(virtio_blk_get_drive(0) == NULL);
}

static void test_vblk_probe_rw_flush_and_ro_feature(void) {
    device_subsystem_init();
    live_policy_init(live_policy_global());

    mock_virtio_blk_t m;
    mock_init(&m, VIRTIO_BLK_F_BLK_SIZE | VIRTIO_BLK_F_FLUSH, 128U, 64ULL);
    memcpy(&m.disk[2U * VIRTIO_BLK_SECTOR_SIZE], "ZEFITE-VBLK-OK", 14);
    virtio_blk_io_ops_t ops = mock_ops(&m);

    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == EOK);
    TEST_ASSERT(m.status == (VIRTIO_BLK_STATUS_ACK | VIRTIO_BLK_STATUS_DRIVER | VIRTIO_BLK_STATUS_DRIVER_OK));
    TEST_ASSERT(virtio_blk_get_drive_count() == 1U);

    virtio_blk_drive_t *drv = virtio_blk_get_drive(0);
    TEST_ASSERT(drv != NULL && drv->present && !drv->read_only && drv->has_flush);
    TEST_ASSERT(drv->total_sectors == 64ULL);
    TEST_ASSERT(drv->logical_blk_size == 4096U);

    device_t *dev = device_acquire_by_name("vda");
    TEST_ASSERT(dev != NULL);

    uint8_t rbuf[VIRTIO_BLK_SECTOR_SIZE];
    size_t nread = 0;
    TEST_ASSERT(device_read(dev, 2ULL * VIRTIO_BLK_SECTOR_SIZE, rbuf, VIRTIO_BLK_SECTOR_SIZE, &nread) == EOK);
    TEST_ASSERT(nread == VIRTIO_BLK_SECTOR_SIZE);
    TEST_ASSERT(memcmp(rbuf, "ZEFITE-VBLK-OK", 14) == 0);

    /* Unaligned access rejected */
    TEST_ASSERT(device_read(dev, 1ULL, rbuf, VIRTIO_BLK_SECTOR_SIZE, &nread) == -EINVAL);

    /* Write, flush, and readback */
    uint8_t wbuf[VIRTIO_BLK_SECTOR_SIZE];
    memset(wbuf, 0x3C, sizeof(wbuf));
    size_t nwritten = 0;
    TEST_ASSERT(device_write(dev, 4ULL * VIRTIO_BLK_SECTOR_SIZE, wbuf, VIRTIO_BLK_SECTOR_SIZE, &nwritten) == EOK);
    TEST_ASSERT(nwritten == VIRTIO_BLK_SECTOR_SIZE);
    TEST_ASSERT(device_flush(dev) == EOK);
    TEST_ASSERT(m.flush_count == 1U);

    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(device_read(dev, 4ULL * VIRTIO_BLK_SECTOR_SIZE, rbuf, VIRTIO_BLK_SECTOR_SIZE, &nread) == EOK);
    TEST_ASSERT(memcmp(rbuf, wbuf, VIRTIO_BLK_SECTOR_SIZE) == 0);

    /* Live policy read-only protection */
    live_policy_activate(live_policy_global(), true);
    TEST_ASSERT(live_policy_register_device(live_policy_global(), dev, LIVE_MEDIA_INTERNAL_FIXED) == EOK);
    TEST_ASSERT(device_write(dev, 4ULL * VIRTIO_BLK_SECTOR_SIZE, wbuf, VIRTIO_BLK_SECTOR_SIZE, &nwritten) == -EROFS);
    device_release(dev);
    live_policy_init(live_policy_global());
    virtio_blk_reset();

    /* Hardware VIRTIO_BLK_F_RO marks DEV_FLAG_READONLY at probe time */
    device_subsystem_init();
    mock_init(&m, VIRTIO_BLK_F_RO | VIRTIO_BLK_F_FLUSH, 256U, 64ULL);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == EOK);
    dev = device_acquire_by_name("vda");
    TEST_ASSERT(dev != NULL);
    TEST_ASSERT((dev->flags & DEV_FLAG_READONLY) != 0U);
    TEST_ASSERT(device_write(dev, 0ULL, wbuf, VIRTIO_BLK_SECTOR_SIZE, &nwritten) == -EROFS);
    TEST_ASSERT(device_flush(dev) == EOK);
    TEST_ASSERT(m.flush_count == 0U);
    device_release(dev);
    virtio_blk_reset();
}

static void test_vblk_bounds_and_multi_chunk(void) {
    device_subsystem_init();
    mock_virtio_blk_t m;
    mock_init(&m, 0U /* no FLUSH */, 128U, 64ULL);
    virtio_blk_io_ops_t ops = mock_ops(&m);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == EOK);

    device_t *dev = &virtio_blk_get_drive(0)->base;
    const device_ops_t *dops = virtio_blk_get_ops();
    const uint64_t disk_bytes = 64ULL * VIRTIO_BLK_SECTOR_SIZE;

    /* 16 sectors (8 KiB) exceeds 4 KiB bounce page and issues 2 requests */
    static uint8_t wbuf[16U * VIRTIO_BLK_SECTOR_SIZE];
    static uint8_t rbuf[16U * VIRTIO_BLK_SECTOR_SIZE];
    for (size_t i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(i * 13U + 1U);
    }
    size_t n = 0;
    TEST_ASSERT(dops->write(dev, 8ULL * VIRTIO_BLK_SECTOR_SIZE, wbuf, sizeof(wbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(wbuf));
    TEST_ASSERT(m.req_count == 2U);

    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(dops->read(dev, 8ULL * VIRTIO_BLK_SECTOR_SIZE, rbuf, sizeof(rbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(rbuf));
    TEST_ASSERT(memcmp(rbuf, wbuf, sizeof(rbuf)) == 0);
    TEST_ASSERT(dops->flush(dev) == EOK); /* no-op when VIRTIO_BLK_F_FLUSH absent */
    TEST_ASSERT(m.flush_count == 0U);

    /* Bounds & wrapping checks */
    TEST_ASSERT(dops->read(dev, 63ULL * VIRTIO_BLK_SECTOR_SIZE, rbuf, 2U * VIRTIO_BLK_SECTOR_SIZE, &n) == EOK);
    TEST_ASSERT(n == VIRTIO_BLK_SECTOR_SIZE);
    TEST_ASSERT(dops->read(dev, disk_bytes, rbuf, VIRTIO_BLK_SECTOR_SIZE, &n) == EOK);
    TEST_ASSERT(n == 0U);
    TEST_ASSERT(dops->read(dev, 0ULL, rbuf, VIRTIO_BLK_SECTOR_SIZE + 1U, &n) == -EINVAL);

    TEST_ASSERT(dops->write(dev, 63ULL * VIRTIO_BLK_SECTOR_SIZE, wbuf, 2U * VIRTIO_BLK_SECTOR_SIZE, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, disk_bytes, wbuf, VIRTIO_BLK_SECTOR_SIZE, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, UINT64_MAX - 511ULL, wbuf, VIRTIO_BLK_SECTOR_SIZE, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, 512ULL, wbuf, (size_t)(SIZE_MAX - 511ULL), &n) == -ENOSPC);

    virtio_blk_reset();
}

static void test_vblk_error_and_capability_paths(void) {
    mock_virtio_blk_t m;
    virtio_blk_io_ops_t ops = mock_ops(&m);

    device_subsystem_init();
    mock_init(&m, 0U, 128U, 0ULL);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == -ENODEV);
    TEST_ASSERT((m.status & VIRTIO_BLK_STATUS_FAILED) != 0U);

    mock_init(&m, 0U, 3U /* non-power-of-two */, 64ULL);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == -ENOTSUP);
    TEST_ASSERT((m.status & VIRTIO_BLK_STATUS_FAILED) != 0U);

    device_subsystem_init();
    mock_init(&m, VIRTIO_BLK_F_FLUSH, 128U, 64ULL);
    TEST_ASSERT(virtio_blk_init_with_ops(0xC000U, &ops) == EOK);
    device_t *dev = device_acquire_by_name("vda");
    TEST_ASSERT(dev != NULL);

    uint8_t buf[VIRTIO_BLK_SECTOR_SIZE];
    size_t n = 0;
    m.inject_status = VIRTIO_BLK_S_IOERR;
    TEST_ASSERT(device_read(dev, 0ULL, buf, sizeof(buf), &n) == -EIO);
    m.inject_status = VIRTIO_BLK_S_UNSUPP;
    TEST_ASSERT(device_flush(dev) == -ENOTSUP);

    device_release(dev);
    virtio_blk_reset();
}

typedef struct mock_modern_blk {
    uint32_t dev_feat_sel;
    uint32_t dev_feat[2];
    uint32_t drv_feat_sel;
    uint32_t drv_feat[2];
    uint16_t queue_sel;
    uint16_t queue_size;
    uint16_t queue_enable;
    uint16_t queue_notify_off;
    uint64_t desc_addr;
    uint64_t avail_addr;
    uint64_t used_addr;
    uint8_t  status;
    uint64_t capacity;
    uint32_t blk_size;
    uint16_t last_avail_idx;
    uint16_t used_idx;
    uint32_t flush_count;
    uint8_t  inject_status;
    bool     reject_features_ok;
    uint8_t  disk[64 * VIRTIO_BLK_SECTOR_SIZE];
} mock_modern_blk_t;

static void mm_blk_process(mock_modern_blk_t *m) {
    if (!m->queue_enable || m->queue_size == 0U) {
        return;
    }
    const virtio_blk_vring_desc_t *desc = (const virtio_blk_vring_desc_t *)(uintptr_t)m->desc_addr;
    const uint16_t *avail_idx_ptr = (const uint16_t *)(uintptr_t)(m->avail_addr + 2ULL);
    const uint16_t *avail_ring    = (const uint16_t *)(uintptr_t)(m->avail_addr + 4ULL);
    uint16_t *used_idx_ptr        = (uint16_t *)(uintptr_t)(m->used_addr + 2ULL);
    virtio_blk_vring_used_elem_t *used_ring =
        (virtio_blk_vring_used_elem_t *)(uintptr_t)(m->used_addr + 4ULL);

    while (m->last_avail_idx != *avail_idx_ptr) {
        uint16_t head = avail_ring[m->last_avail_idx % m->queue_size];
        m->last_avail_idx++;
        const virtio_blk_req_hdr_t *hdr = (const virtio_blk_req_hdr_t *)(uintptr_t)desc[head].addr;
        uint16_t idx1 = desc[head].next;
        uint8_t *status_ptr = NULL;
        uint32_t written_len = 1U;
        if ((desc[idx1].flags & VIRTIO_BLK_DESC_F_NEXT) != 0U) {
            uint8_t *data = (uint8_t *)(uintptr_t)desc[idx1].addr;
            uint32_t dlen = desc[idx1].len;
            uint16_t idx2 = desc[idx1].next;
            status_ptr = (uint8_t *)(uintptr_t)desc[idx2].addr;
            if (m->inject_status == VIRTIO_BLK_S_OK) {
                size_t off = (size_t)hdr->sector * VIRTIO_BLK_SECTOR_SIZE;
                if (hdr->type == VIRTIO_BLK_T_IN && off + dlen <= sizeof(m->disk)) {
                    memcpy(data, &m->disk[off], dlen);
                    written_len = dlen + 1U;
                } else if (hdr->type == VIRTIO_BLK_T_OUT && off + dlen <= sizeof(m->disk)) {
                    memcpy(&m->disk[off], data, dlen);
                }
            }
        } else {
            status_ptr = (uint8_t *)(uintptr_t)desc[idx1].addr;
            if (hdr->type == VIRTIO_BLK_T_FLUSH) {
                m->flush_count++;
            }
        }
        *status_ptr = m->inject_status;
        used_ring[m->used_idx % m->queue_size].id  = head;
        used_ring[m->used_idx % m->queue_size].len = written_len;
        m->used_idx++;
        *used_idx_ptr = m->used_idx;
    }
}

static uint8_t mb_c_r8(void *ctx, uint64_t off) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    return (off == VIRTIO_COMMON_DEV_STATUS) ? m->status : 0U;
}
static uint16_t mb_c_r16(void *ctx, uint64_t off) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    if (off == VIRTIO_COMMON_QUEUE_SIZE) { return m->queue_size; }
    if (off == VIRTIO_COMMON_QUEUE_ENABLE) { return m->queue_enable; }
    if (off == VIRTIO_COMMON_QUEUE_NOTIFY_OFF) { return m->queue_notify_off; }
    return 0U;
}
static uint32_t mb_c_r32(void *ctx, uint64_t off) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    return (off == VIRTIO_COMMON_DEV_FEAT && m->dev_feat_sel < 2U) ? m->dev_feat[m->dev_feat_sel] : 0U;
}
static void mb_c_w8(void *ctx, uint64_t off, uint8_t val) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    if (off == VIRTIO_COMMON_DEV_STATUS) {
        if (m->reject_features_ok && (val & VIRTIO_STATUS_FEATURES_OK) != 0U) {
            val = (uint8_t)(val & ~VIRTIO_STATUS_FEATURES_OK);
        }
        m->status = val;
    }
}
static void mb_c_w16(void *ctx, uint64_t off, uint16_t val) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    if (off == VIRTIO_COMMON_QUEUE_SEL) { m->queue_sel = val; }
    else if (off == VIRTIO_COMMON_QUEUE_SIZE) { m->queue_size = val; }
    else if (off == VIRTIO_COMMON_QUEUE_ENABLE) { m->queue_enable = val; }
}
static void mb_c_w32(void *ctx, uint64_t off, uint32_t val) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    switch (off) {
    case VIRTIO_COMMON_DEV_FEAT_SEL: m->dev_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT_SEL: m->drv_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT:
        if (m->drv_feat_sel < 2U) { m->drv_feat[m->drv_feat_sel] = val; }
        break;
    case VIRTIO_COMMON_QUEUE_DESC_LO:
        m->desc_addr = (m->desc_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DESC_HI:
        m->desc_addr = (m->desc_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    case VIRTIO_COMMON_QUEUE_DRV_LO:
        m->avail_addr = (m->avail_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DRV_HI:
        m->avail_addr = (m->avail_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    case VIRTIO_COMMON_QUEUE_DEV_LO:
        m->used_addr = (m->used_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DEV_HI:
        m->used_addr = (m->used_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    default: break;
    }
}
static void mb_n_w16(void *ctx, uint64_t off, uint16_t val) {
    (void)off; (void)val;
    mm_blk_process((mock_modern_blk_t *)ctx);
}
static uint32_t mb_d_r32(void *ctx, uint64_t off) {
    mock_modern_blk_t *m = (mock_modern_blk_t *)ctx;
    if (off == VIRTIO_BLK_DEV_CFG_CAP_LO) { return (uint32_t)(m->capacity & 0xFFFFFFFFULL); }
    if (off == VIRTIO_BLK_DEV_CFG_CAP_HI) { return (uint32_t)(m->capacity >> 32); }
    if (off == VIRTIO_BLK_DEV_CFG_BLK_SIZE) { return m->blk_size; }
    return 0U;
}

static virtio_modern_dev_t make_modern_blk_dev(mock_modern_blk_t *m, uint32_t dev_cfg_len) {
    virtio_modern_dev_t d;
    memset(&d, 0, sizeof(d));
    d.caps.common.present = true;
    d.caps.common.length = VIRTIO_COMMON_MIN_LEN;
    d.caps.notify.present = true;
    d.caps.notify.offset = 0x1000U;
    d.caps.notify.length = 0x100U;
    d.caps.notify_off_multiplier = 4U;
    d.caps.isr.present = true;
    d.caps.isr.length = 4U;
    d.caps.device.present = true;
    d.caps.device.length = dev_cfg_len;
    d.has_device_io = true;
    d.common_io = (virtio_modern_io_ops_t){
        .read8 = mb_c_r8, .read16 = mb_c_r16, .read32 = mb_c_r32,
        .write8 = mb_c_w8, .write16 = mb_c_w16, .write32 = mb_c_w32, .ctx = m
    };
    d.notify_io = (virtio_modern_io_ops_t){
        .read8 = mb_c_r8, .read16 = mb_c_r16, .read32 = mb_c_r32,
        .write8 = mb_c_w8, .write16 = mb_n_w16, .write32 = mb_c_w32, .ctx = m
    };
    d.device_io = (virtio_modern_io_ops_t){
        .read8 = mb_c_r8, .read16 = mb_c_r16, .read32 = mb_d_r32,
        .write8 = mb_c_w8, .write16 = mb_c_w16, .write32 = mb_c_w32, .ctx = m
    };
    return d;
}

static void test_vblk_modern_rw_flush_and_errors(void) {
    mock_modern_blk_t m;
    memset(&m, 0, sizeof(m));
    m.dev_feat[0] = VIRTIO_BLK_F_FLUSH | VIRTIO_BLK_F_BLK_SIZE;
    m.dev_feat[1] = VIRTIO_F_VERSION_1_HI;
    m.queue_size = 256U;
    m.queue_notify_off = 2U;
    m.capacity = 64ULL;
    m.blk_size = 1024U;
    m.inject_status = VIRTIO_BLK_S_OK;

    virtio_modern_dev_t mdev = make_modern_blk_dev(&m, VIRTIO_BLK_DEV_CFG_BLK_LEN);
    device_subsystem_init();
    TEST_ASSERT(virtio_blk_modern_init_with_dev(&mdev) == EOK);
    TEST_ASSERT(m.queue_size == 64U);
    TEST_ASSERT((m.status & VIRTIO_STATUS_DRIVER_OK) != 0U);
    TEST_ASSERT((m.drv_feat[1] & VIRTIO_F_VERSION_1_HI) != 0U);

    device_t *dev = device_acquire_by_name("vda");
    TEST_ASSERT(dev != NULL);
    TEST_ASSERT(dev->block_info.block_size == 1024U);

    uint8_t wbuf[2 * VIRTIO_BLK_SECTOR_SIZE];
    uint8_t rbuf[2 * VIRTIO_BLK_SECTOR_SIZE];
    memset(wbuf, 0xA5, sizeof(wbuf));
    memset(rbuf, 0x00, sizeof(rbuf));
    size_t n = 0U;
    TEST_ASSERT(device_write(dev, 4ULL * VIRTIO_BLK_SECTOR_SIZE, wbuf, sizeof(wbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(wbuf));
    TEST_ASSERT(device_flush(dev) == EOK);
    TEST_ASSERT(m.flush_count == 1U);
    TEST_ASSERT(device_read(dev, 4ULL * VIRTIO_BLK_SECTOR_SIZE, rbuf, sizeof(rbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(rbuf) && memcmp(rbuf, wbuf, sizeof(wbuf)) == 0);

    m.inject_status = VIRTIO_BLK_S_IOERR;
    TEST_ASSERT(device_read(dev, 0ULL, rbuf, VIRTIO_BLK_SECTOR_SIZE, &n) == -EIO);
    device_release(dev);

    /* Reject missing VIRTIO_F_VERSION_1 and truncated device_cfg. */
    m.dev_feat[1] = 0U;
    device_subsystem_init();
    TEST_ASSERT(virtio_blk_modern_init_with_dev(&mdev) == -ENOTSUP);
    TEST_ASSERT((m.status & VIRTIO_STATUS_FAILED) != 0U);

    virtio_modern_dev_t short_dev = make_modern_blk_dev(&m, 4U);
    TEST_ASSERT(virtio_blk_modern_init_with_dev(&short_dev) == -EINVAL);
    TEST_ASSERT(virtio_blk_modern_init_with_dev(NULL) == -EINVAL);

    /* Modern RO feature enforces -EROFS. */
    m.dev_feat[0] = VIRTIO_BLK_F_RO;
    m.dev_feat[1] = VIRTIO_F_VERSION_1_HI;
    m.queue_size = 64U;
    m.inject_status = VIRTIO_BLK_S_OK;
    device_subsystem_init();
    TEST_ASSERT(virtio_blk_modern_init_with_dev(&mdev) == EOK);
    dev = device_acquire_by_name("vda");
    TEST_ASSERT(dev != NULL);
    TEST_ASSERT(device_write(dev, 0ULL, wbuf, VIRTIO_BLK_SECTOR_SIZE, &n) == -EROFS);
    device_release(dev);
    virtio_blk_reset();
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: VirtIO-Blk PCI Driver ===\n");
    void *pool = alloc_host_heap_pool(sizeof(g_heap_pool));
    TEST_ASSERT((((uint64_t)(uintptr_t)pool) >> 12) <= 0xFFFFFFFFULL);
    kmalloc_init(pool, sizeof(g_heap_pool));
    device_subsystem_init();
    test_vblk_invalid_args();
    test_vblk_probe_rw_flush_and_ro_feature();
    test_vblk_bounds_and_multi_chunk();
    test_vblk_error_and_capability_paths();
    test_vblk_modern_rw_flush_and_errors();
    printf("[PASS] unit_tests_virtio_blk\n");
    return 0;
}
