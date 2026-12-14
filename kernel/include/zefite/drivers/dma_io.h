#ifndef ZEFITE_DRIVERS_DMA_IO_H
#define ZEFITE_DRIVERS_DMA_IO_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"

#if !defined(ZEFITE_HOST_TEST)
#include "zefite/arch/x86_64/cpu.h"
#endif

#define DRIVER_DMA_PAGE_SIZE 4096U

static inline void driver_io_barrier(void) {
    __asm__ volatile("" ::: "memory");
}

static inline uint32_t driver_read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t driver_read_le64(const uint8_t *p) {
    return (uint64_t)driver_read_le32(p) |
           ((uint64_t)driver_read_le32(p + 4) << 32);
}

static inline uint64_t driver_dma_phys(const volatile void *virt) {
    return vmm_virt_to_phys_direct(virt);
}

static inline void *driver_dma_alloc_pages(size_t page_count) {
    if (page_count == 0U) {
        return NULL;
    }
#if defined(ZEFITE_HOST_TEST)
    size_t bytes = page_count * DRIVER_DMA_PAGE_SIZE;
    void *raw = kmalloc(bytes + DRIVER_DMA_PAGE_SIZE + sizeof(void *));
    if (!raw) {
        return NULL;
    }
    uintptr_t base = (uintptr_t)raw + sizeof(void *);
    uintptr_t aligned = (base + (DRIVER_DMA_PAGE_SIZE - 1U)) &
                        ~(uintptr_t)(DRIVER_DMA_PAGE_SIZE - 1U);
    ((void **)aligned)[-1] = raw;
    kmemset((void *)aligned, 0, bytes);
    return (void *)aligned;
#else
    uint64_t phys = pmm_alloc_frames(page_count);
    if (phys == PMM_FRAME_INVALID) {
        return NULL;
    }
    void *virt = vmm_phys_to_virt(phys);
    kmemset(virt, 0, page_count * DRIVER_DMA_PAGE_SIZE);
    return virt;
#endif
}

static inline void driver_dma_free_pages(void *page, size_t page_count) {
    if (!page || page_count == 0U) {
        return;
    }
#if defined(ZEFITE_HOST_TEST)
    (void)page_count;
    kfree(((void **)page)[-1]);
#else
    pmm_free_frames(driver_dma_phys(page), page_count);
#endif
}

static inline void virtio_legacy_calc_ring_layout(uint16_t qsz,
                                                  size_t desc_size,
                                                  size_t *desc_bytes_out,
                                                  size_t *used_offset_out,
                                                  size_t *vring_total_out) {
    size_t align = DRIVER_DMA_PAGE_SIZE;
    size_t desc_bytes = (size_t)qsz * desc_size;
    size_t avail_bytes = 6U + (2U * (size_t)qsz);
    size_t used_offset = (desc_bytes + avail_bytes + (align - 1U)) & ~(align - 1U);
    size_t used_bytes = 6U + (8U * (size_t)qsz);
    size_t vring_total = (used_offset + used_bytes + (align - 1U)) & ~(align - 1U);

    if (desc_bytes_out) {
        *desc_bytes_out = desc_bytes;
    }
    if (used_offset_out) {
        *used_offset_out = used_offset;
    }
    if (vring_total_out) {
        *vring_total_out = vring_total;
    }
}

#if !defined(ZEFITE_HOST_TEST)
static inline uint32_t driver_mmio_read32(void *ctx, uint32_t offset) {
    uintptr_t base = (uintptr_t)ctx;
    volatile const uint32_t *reg = (volatile const uint32_t *)(base + offset);
    return *reg;
}

static inline void driver_mmio_write32(void *ctx, uint32_t offset, uint32_t val) {
    uintptr_t base = (uintptr_t)ctx;
    volatile uint32_t *reg = (volatile uint32_t *)(base + offset);
    *reg = val;
}

static inline uint8_t driver_pio_read8(void *ctx, uint16_t offset) {
    return inb((uint16_t)((uintptr_t)ctx + offset));
}

static inline uint16_t driver_pio_read16(void *ctx, uint16_t offset) {
    return inw((uint16_t)((uintptr_t)ctx + offset));
}

static inline uint32_t driver_pio_read32(void *ctx, uint16_t offset) {
    return inl((uint16_t)((uintptr_t)ctx + offset));
}

static inline void driver_pio_write8(void *ctx, uint16_t offset, uint8_t val) {
    outb((uint16_t)((uintptr_t)ctx + offset), val);
}

static inline void driver_pio_write16(void *ctx, uint16_t offset, uint16_t val) {
    outw((uint16_t)((uintptr_t)ctx + offset), val);
}

static inline void driver_pio_write32(void *ctx, uint16_t offset, uint32_t val) {
    outl((uint16_t)((uintptr_t)ctx + offset), val);
}
#endif

#endif /* ZEFITE_DRIVERS_DMA_IO_H */
