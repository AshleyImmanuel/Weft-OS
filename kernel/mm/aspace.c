#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

static aspace_t kernel_aspace;
static aspace_t *current_aspace = NULL;
static spinlock_t aspace_subsys_lock = SPINLOCK_INIT;

bool aspace_is_valid_user_range(uint64_t virt_addr, size_t size) {
    if (size == 0) {
        return (virt_addr >= ASPACE_USER_MIN_ADDR) && (virt_addr <= ASPACE_USER_MAX_ADDR);
    }

    if (virt_addr < ASPACE_USER_MIN_ADDR) {
        return false;
    }

    uint64_t end = virt_addr + size - 1;
    if (end < virt_addr) {
        return false;
    }

    return (end <= ASPACE_USER_MAX_ADDR);
}

int aspace_init_subsystem(void) {
    uint64_t flags = spinlock_irqsave(&aspace_subsys_lock);
    page_table_t *root = vmm_get_kernel_pml4();
    uint64_t phys = vmm_get_kernel_pml4_phys();
    if (!root || !phys) {
        spinlock_irqrestore(&aspace_subsys_lock, flags);
        return ASPACE_ERR_INVALID;
    }
    kernel_aspace.pml4_virt = root;
    kernel_aspace.pml4_phys = phys;
    spinlock_init(&kernel_aspace.lock);
    kernel_aspace.refcount = 1;
    kernel_aspace.mapped_pages = 0;
    kernel_aspace.is_kernel = true;
    page_fault_telemetry_init(&kernel_aspace.fault_telemetry);

    current_aspace = &kernel_aspace;

    spinlock_irqrestore(&aspace_subsys_lock, flags);
    return ASPACE_OK;
}

aspace_t *aspace_get_kernel(void) {
    return &kernel_aspace;
}

aspace_t *aspace_get_current(void) {
    return current_aspace;
}

aspace_t *aspace_create(void) {
    aspace_t *aspace = (aspace_t *)kmalloc(sizeof(aspace_t));
    if (!aspace) {
        return NULL;
    }

    uint64_t pml4_phys = 0;
    page_table_t *pml4_virt = vmm_create_user_pml4(&pml4_phys);
    if (!pml4_virt) {
        kfree(aspace);
        return NULL;
    }

    aspace->pml4_phys = pml4_phys;
    aspace->pml4_virt = pml4_virt;
    spinlock_init(&aspace->lock);
    aspace->refcount = 1;
    aspace->mapped_pages = 0;
    aspace->is_kernel = false;
    page_fault_telemetry_init(&aspace->fault_telemetry);

    return aspace;
}

void aspace_ref(aspace_t *aspace) {
    if (!aspace) return;

    uint64_t flags = spinlock_irqsave(&aspace->lock);
    aspace->refcount++;
    spinlock_irqrestore(&aspace->lock, flags);
}

static int aspace_switch_unlocked(aspace_t *aspace) {
    if (!aspace) {
        return ASPACE_ERR_NULL;
    }
    if (current_aspace == aspace) {
        return ASPACE_OK;
    }
    int rc = vmm_switch_pml4(aspace->pml4_phys);
    if (rc == VMM_OK) {
        current_aspace = aspace;
    }
    return (rc == VMM_OK) ? ASPACE_OK : ASPACE_ERR_INVALID;
}

void aspace_unref(aspace_t *aspace) {
    if (!aspace) return;

    uint64_t flags = spinlock_irqsave(&aspace->lock);
    aspace->refcount--;
    bool should_destroy = (aspace->refcount <= 0 && !aspace->is_kernel);
    spinlock_irqrestore(&aspace->lock, flags);

    if (should_destroy) {
        uint64_t subsys_flags = spinlock_irqsave(&aspace_subsys_lock);
        if (current_aspace == aspace) {
            aspace_switch_unlocked(&kernel_aspace);
        }
        spinlock_irqrestore(&aspace_subsys_lock, subsys_flags);

        vmm_destroy_user_pml4(aspace->pml4_virt, true);
        kfree(aspace);
    }
}

int aspace_map(aspace_t *aspace, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags) {
    if (!aspace || !aspace->pml4_virt) {
        return ASPACE_ERR_NULL;
    }
    if (size == 0) {
        return ASPACE_OK;
    }

    if (!aspace_is_valid_user_range(virt_addr, size)) {
        return ASPACE_ERR_INVALID;
    }

    if ((virt_addr & (PAGE_SIZE - 1)) != 0 || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return ASPACE_ERR_INVALID;
    }

    uint64_t map_flags = flags | VMM_FLAG_USER | VMM_FLAG_PRESENT;
    size_t page_count = (size + PAGE_SIZE - 1) / PAGE_SIZE;

    uint64_t irq_flags = spinlock_irqsave(&aspace->lock);
    int rc = vmm_map_range(aspace->pml4_virt, virt_addr, phys_addr, size, map_flags);
    if (rc == VMM_OK) {
        aspace->mapped_pages += page_count;
    }
    spinlock_irqrestore(&aspace->lock, irq_flags);

    switch (rc) {
        case VMM_OK:                  return ASPACE_OK;
        case VMM_ERR_ALREADY_MAPPED: return ASPACE_ERR_ALREADY;
        case VMM_ERR_OOM:             return ASPACE_ERR_OOM;
        default:                      return ASPACE_ERR_INVALID;
    }
}

int aspace_unmap(aspace_t *aspace, uint64_t virt_addr, size_t size, bool free_frames) {
    if (!aspace || !aspace->pml4_virt) {
        return ASPACE_ERR_NULL;
    }
    if (size == 0) {
        return ASPACE_OK;
    }

    if (!aspace_is_valid_user_range(virt_addr, size)) {
        return ASPACE_ERR_INVALID;
    }

    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return ASPACE_ERR_INVALID;
    }

    size_t page_count = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    int first_error = ASPACE_OK;
    size_t removed = 0;

    uint64_t irq_flags = spinlock_irqsave(&aspace->lock);

    /* Remove translations first and release frames only afterwards, so a
       frame can never be reused while its mapping still exists (VM05). */
    for (size_t i = 0; i < page_count; i++) {
        uint64_t page_va = virt_addr + i * PAGE_SIZE;
        uint64_t page_pa = 0;
        int rc = vmm_unmap_page_ex(aspace->pml4_virt, page_va, true, &page_pa);
        if (rc == VMM_OK) {
            removed++;
            if (free_frames && page_pa != 0) {
                pmm_free_frame(page_pa & VMM_FRAME_MASK);
            }
        } else if (rc != VMM_ERR_NOT_MAPPED && first_error == ASPACE_OK) {
            first_error = ASPACE_ERR_INVALID;
        }
    }

    /* Accounting reflects mappings actually removed, not the requested range. */
    if (aspace->mapped_pages >= removed) {
        aspace->mapped_pages -= removed;
    } else {
        aspace->mapped_pages = 0;
    }

    spinlock_irqrestore(&aspace->lock, irq_flags);

    return first_error;
}

int aspace_alloc(aspace_t *aspace, uint64_t virt_addr, size_t size, uint64_t flags) {
    if (!aspace || !aspace->pml4_virt) {
        return ASPACE_ERR_NULL;
    }
    if (size == 0) {
        return ASPACE_OK;
    }

    if (!aspace_is_valid_user_range(virt_addr, size)) {
        return ASPACE_ERR_INVALID;
    }

    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return ASPACE_ERR_INVALID;
    }

    size_t page_count = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t map_flags = flags | VMM_FLAG_USER | VMM_FLAG_PRESENT;

    uint64_t irq_flags = spinlock_irqsave(&aspace->lock);

    for (size_t i = 0; i < page_count; i++) {
        uint64_t page_va = virt_addr + i * PAGE_SIZE;

        if (vmm_virt_to_phys(aspace->pml4_virt, page_va) != 0) {
            /* Roll back already mapped pages */
            for (size_t j = 0; j < i; j++) {
                uint64_t rollback_va = virt_addr + j * PAGE_SIZE;
                uint64_t rollback_pa = vmm_virt_to_phys(aspace->pml4_virt, rollback_va);
                vmm_unmap_page(aspace->pml4_virt, rollback_va);
                if (rollback_pa != 0) {
                    pmm_free_frame(rollback_pa & VMM_FRAME_MASK);
                }
            }
            spinlock_irqrestore(&aspace->lock, irq_flags);
            return ASPACE_ERR_ALREADY;
        }

        uint64_t frame = pmm_alloc_frame();
        if (frame == PMM_FRAME_INVALID) {
            for (size_t j = 0; j < i; j++) {
                uint64_t rollback_va = virt_addr + j * PAGE_SIZE;
                uint64_t rollback_pa = vmm_virt_to_phys(aspace->pml4_virt, rollback_va);
                vmm_unmap_page(aspace->pml4_virt, rollback_va);
                if (rollback_pa != 0) {
                    pmm_free_frame(rollback_pa & VMM_FRAME_MASK);
                }
            }
            spinlock_irqrestore(&aspace->lock, irq_flags);
            return ASPACE_ERR_OOM;
        }

        /* Zero newly allocated frame to eliminate kernel data leak */
        void *kvirt = vmm_phys_to_virt(frame);
        kmemset(kvirt, 0, PAGE_SIZE);

        int mrc = vmm_map_page(aspace->pml4_virt, page_va, frame, map_flags);
        if (mrc != VMM_OK) {
            pmm_free_frame(frame);
            for (size_t j = 0; j < i; j++) {
                uint64_t rollback_va = virt_addr + j * PAGE_SIZE;
                uint64_t rollback_pa = vmm_virt_to_phys(aspace->pml4_virt, rollback_va);
                vmm_unmap_page(aspace->pml4_virt, rollback_va);
                if (rollback_pa != 0) {
                    pmm_free_frame(rollback_pa & VMM_FRAME_MASK);
                }
            }
            spinlock_irqrestore(&aspace->lock, irq_flags);
            return ASPACE_ERR_OOM;
        }
    }

    aspace->mapped_pages += page_count;
    spinlock_irqrestore(&aspace->lock, irq_flags);
    return ASPACE_OK;
}

int aspace_set_permissions(aspace_t *aspace, uint64_t virt_addr, size_t size, uint64_t flags) {
    if (!aspace || !aspace->pml4_virt) {
        return ASPACE_ERR_NULL;
    }
    if (size == 0) {
        return ASPACE_OK;
    }

    if (!aspace_is_valid_user_range(virt_addr, size)) {
        return ASPACE_ERR_INVALID;
    }

    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return ASPACE_ERR_INVALID;
    }

    size_t page_count = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t perm_flags = flags | VMM_FLAG_USER | VMM_FLAG_PRESENT;

    uint64_t irq_flags = spinlock_irqsave(&aspace->lock);

    /* Preflight the whole range before mutating anything so a failure cannot
       leave an already-modified prefix (VM06). */
    for (size_t i = 0; i < page_count; i++) {
        uint64_t page_va = virt_addr + i * PAGE_SIZE;
        uint64_t current_flags = 0;
        int rc = vmm_get_page_flags(aspace->pml4_virt, page_va, &current_flags);
        if (rc != VMM_OK) {
            spinlock_irqrestore(&aspace->lock, irq_flags);
            return ASPACE_ERR_NOT_FOUND;
        }
    }

    for (size_t i = 0; i < page_count; i++) {
        uint64_t page_va = virt_addr + i * PAGE_SIZE;
        int rc = vmm_set_permissions(aspace->pml4_virt, page_va, perm_flags);
        if (rc != VMM_OK) {
            spinlock_irqrestore(&aspace->lock, irq_flags);
            return ASPACE_ERR_NOT_FOUND;
        }
    }

    spinlock_irqrestore(&aspace->lock, irq_flags);
    return ASPACE_OK;
}

uint64_t aspace_virt_to_phys(const aspace_t *aspace, uint64_t virt_addr) {
    if (!aspace || !aspace->pml4_virt) {
        return 0;
    }

    aspace_t *mut = (aspace_t *)(uintptr_t)aspace;
    uint64_t irq_flags = spinlock_irqsave(&mut->lock);
    uint64_t phys = vmm_virt_to_phys(aspace->pml4_virt, virt_addr);
    spinlock_irqrestore(&mut->lock, irq_flags);
    return phys;
}

int aspace_get_page_flags(const aspace_t *aspace, uint64_t virt_addr, uint64_t *out_flags) {
    if (!aspace || !aspace->pml4_virt || !out_flags) {
        return ASPACE_ERR_NULL;
    }

    aspace_t *mut = (aspace_t *)(uintptr_t)aspace;
    uint64_t irq_flags = spinlock_irqsave(&mut->lock);
    int rc = vmm_get_page_flags(aspace->pml4_virt, virt_addr, out_flags);
    spinlock_irqrestore(&mut->lock, irq_flags);
    return (rc == VMM_OK) ? ASPACE_OK : ASPACE_ERR_NOT_FOUND;
}

int aspace_find_free_region(const aspace_t *aspace, uint64_t start_hint, size_t size, uint64_t *out_addr) {
    if (!aspace || !aspace->pml4_virt || !out_addr) {
        return ASPACE_ERR_NULL;
    }
    if (size == 0 || size > (ASPACE_USER_MMAP_LIMIT - ASPACE_USER_MMAP_BASE)) {
        return ASPACE_ERR_INVALID;
    }

    size_t aligned_len = (size + PAGE_SIZE - 1) & ~((size_t)PAGE_SIZE - 1);
    if (aligned_len < size || aligned_len > (ASPACE_USER_MMAP_LIMIT - ASPACE_USER_MMAP_BASE)) {
        return ASPACE_ERR_INVALID;
    }

    uint64_t start = start_hint;
    if (start < ASPACE_USER_MMAP_BASE || start >= ASPACE_USER_MMAP_LIMIT) {
        start = ASPACE_USER_MMAP_BASE;
    }
    start = (start + PAGE_SIZE - 1) & ~((uint64_t)PAGE_SIZE - 1);
    if (start < ASPACE_USER_MMAP_BASE || start >= ASPACE_USER_MMAP_LIMIT) {
        start = ASPACE_USER_MMAP_BASE;
    }

    aspace_t *mut = (aspace_t *)(uintptr_t)aspace;
    uint64_t irq_flags = spinlock_irqsave(&mut->lock);

    size_t page_count = aligned_len / PAGE_SIZE;
    uint64_t arena_limit = ASPACE_USER_MMAP_LIMIT;
    uint64_t cand = start;
    bool wrapped = false;

    for (;;) {
        if (cand >= arena_limit || (uint64_t)aligned_len > (arena_limit - cand)) {
            if (!wrapped && start > ASPACE_USER_MMAP_BASE) {
                wrapped = true;
                cand = ASPACE_USER_MMAP_BASE;
                arena_limit = start;
                continue;
            }
            spinlock_irqrestore(&mut->lock, irq_flags);
            return ASPACE_ERR_OOM;
        }

        bool conflict = false;
        size_t conflict_idx = 0;
        for (size_t i = 0; i < page_count; i++) {
            uint64_t probe = cand + (uint64_t)i * PAGE_SIZE;
            if (vmm_virt_to_phys(aspace->pml4_virt, probe) != 0) {
                conflict = true;
                conflict_idx = i;
                break;
            }
        }

        if (!conflict) {
            *out_addr = cand;
            spinlock_irqrestore(&mut->lock, irq_flags);
            return ASPACE_OK;
        }

        cand += (uint64_t)(conflict_idx + 1) * PAGE_SIZE;
    }
}

int aspace_switch(aspace_t *aspace) {
    uint64_t flags = spinlock_irqsave(&aspace_subsys_lock);
    int rc = aspace_switch_unlocked(aspace);
    spinlock_irqrestore(&aspace_subsys_lock, flags);
    return rc;
}

int aspace_switch_kernel(void) {
    return aspace_switch(&kernel_aspace);
}
