#include "zefite/uaccess.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/kstring.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/fault.h"
#include "zefite/process.h"
#include "zefite/thread.h"

static volatile uint64_t g_fallback_uaccess_fault_rip = 0;

#if !defined(ZEFITE_HOST_TEST)
extern int uaccess_copy_faultsafe(void *dst, const void *src, size_t n, volatile uint64_t *fixup_slot);
extern int uaccess_strn_chunk_faultsafe(char *dst_or_null, const char *src, size_t *len_inout, volatile uint64_t *fixup_slot);
#else
static bool host_strict_paging = false;
static size_t host_fault_after_bytes = (size_t)-1;

void uaccess_set_host_strict_paging(bool enabled) {
    host_strict_paging = enabled;
}

void uaccess_set_host_fault_after_bytes(size_t fail_after_bytes) {
    host_fault_after_bytes = fail_after_bytes;
}
#endif

uint64_t *uaccess_get_fault_fixup_slot(void) {
    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        return &curr->uaccess_fault_rip;
    }
    return (uint64_t *)(uintptr_t)&g_fallback_uaccess_fault_rip;
}

int uaccess_try_recover_fault(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    if (frame == NULL) {
        return PAGE_FAULT_UNHANDLED;
    }

    /* Only recover Ring 0 faults targeting canonical user addresses inside an active uaccess window. */
    if ((err_code & PF_ERR_USER) != 0 || (frame->cs & 0x3U) != 0) {
        return PAGE_FAULT_UNHANDLED;
    }
    if (!boundary_is_user_address(fault_addr)) {
        return PAGE_FAULT_UNHANDLED;
    }

    uint64_t *slot = uaccess_get_fault_fixup_slot();
    if (slot == NULL || *slot == 0) {
        return PAGE_FAULT_UNHANDLED;
    }

    frame->rip = *slot;
    *slot = 0;
    return PAGE_FAULT_HANDLED;
}

int uaccess_page_fault_handler(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    return uaccess_try_recover_fault(fault_addr, err_code, frame);
}

static const aspace_t *uaccess_active_user_aspace(void) {
    process_t *proc = process_get_current();
    if (proc != NULL && proc->aspace != NULL && !proc->aspace->is_kernel) {
        return proc->aspace;
    }

    aspace_t *cur = aspace_get_current();
    if (cur != NULL && !cur->is_kernel) {
        return cur;
    }

    return NULL;
}

static int uaccess_validate_page_in_aspace(const aspace_t *aspace, uint64_t page_addr, uint32_t flags) {
    if (aspace == NULL || aspace->is_kernel) {
        return 0;
    }

    uint64_t page_flags = 0;
    int rc = aspace_get_page_flags(aspace, page_addr, &page_flags);
    if (rc != ASPACE_OK) {
#if defined(ZEFITE_HOST_TEST)
        return host_strict_paging ? -EFAULT : 0;
#else
        return -EFAULT;
#endif
    }

    if ((page_flags & VMM_FLAG_PRESENT) == 0 || (page_flags & VMM_FLAG_USER) == 0) {
        return -EFAULT;
    }
    if ((flags & UACCESS_WRITE) != 0 && (page_flags & VMM_FLAG_WRITABLE) == 0) {
        return -EFAULT;
    }
    if ((flags & UACCESS_EXEC) != 0 && (page_flags & VMM_FLAG_NO_EXEC) != 0) {
        return -EFAULT;
    }

    return 0;
}

int uaccess_validate_range_in_aspace(const aspace_t *aspace, const void *ptr, size_t size, uint32_t flags) {
    uint64_t addr = (uint64_t)(uintptr_t)ptr;

    if (size == 0) {
        return -EINVAL;
    }

    if (ptr == NULL) {
        return -EFAULT;
    }

    if (!boundary_is_user_range(addr, size)) {
        return -EFAULT;
    }

    /* Enforce alignment constraints if specified */
    if ((flags & UACCESS_ALIGNED_2) && (addr & 0x1)) {
        return -EINVAL;
    }
    if ((flags & UACCESS_ALIGNED_4) && (addr & 0x3)) {
        return -EINVAL;
    }
    if ((flags & UACCESS_ALIGNED_8) && (addr & 0x7)) {
        return -EINVAL;
    }

    const aspace_t *target = (aspace != NULL) ? aspace : uaccess_active_user_aspace();
    if (target != NULL && !target->is_kernel) {
        uint64_t start_page = addr & ~((uint64_t)PAGE_SIZE - 1ULL);
        uint64_t end_addr = addr + (uint64_t)size - 1ULL;
        uint64_t end_page = end_addr & ~((uint64_t)PAGE_SIZE - 1ULL);

        for (uint64_t page = start_page; ; page += PAGE_SIZE) {
            int rc = uaccess_validate_page_in_aspace(target, page, flags);
            if (rc != 0) {
                return rc;
            }
            if (page == end_page) {
                break;
            }
        }
    }

    return 0;
}

int validate_user_ptr(const void *ptr, size_t size, uint32_t flags) {
    return uaccess_validate_range_in_aspace(NULL, ptr, size, flags);
}

#if defined(ZEFITE_HOST_TEST)
static int host_simulate_midcopy_fault(uint64_t fault_addr, bool is_write) {
    uint64_t *slot = uaccess_get_fault_fixup_slot();
    struct interrupt_frame frame;
    kmemset(&frame, 0, sizeof(frame));
    frame.int_no = 14;
    frame.cs = KERNEL_CS;
    frame.err_code = is_write ? PF_ERR_WRITE : 0ULL;
    frame.rip = 0xFFFFFFFF80001000ULL;

    const uint64_t sentinel_fixup = 0xFFFFFFFF80002000ULL;
    *slot = sentinel_fixup;

    int rc = page_fault_dispatch(fault_addr, frame.err_code, &frame);
    if (rc == PAGE_FAULT_HANDLED && frame.rip == sentinel_fixup) {
        return -1;
    }
    *slot = 0;
    return -1;
}

static int uaccess_copy_faultsafe_host(void *dst, const void *src, size_t n, uint64_t user_addr, bool is_write) {
    if (host_fault_after_bytes != (size_t)-1 && n > host_fault_after_bytes) {
        size_t partial = host_fault_after_bytes;
        host_fault_after_bytes = (size_t)-1;
        if (partial > 0) {
            kmemcpy(dst, src, partial);
        }
        (void)host_simulate_midcopy_fault(user_addr + (uint64_t)partial, is_write);
        return -1;
    }
    kmemcpy(dst, src, n);
    return 0;
}
#endif

static int uaccess_scan_or_copy_string(char *kernel_dst, const char *user_src, size_t max_len, size_t *out_len) {
    if (user_src == NULL) {
        return -EFAULT;
    }
    if (max_len == 0) {
        return -EINVAL;
    }

    uint64_t base = (uint64_t)(uintptr_t)user_src;
    if (!boundary_is_user_address(base)) {
        return -EFAULT;
    }

    const aspace_t *aspace = uaccess_active_user_aspace();
    size_t offset = 0;

    while (offset < max_len) {
        uint64_t cur = base + (uint64_t)offset;
        if (cur < base || !boundary_is_user_address(cur)) {
            if (kernel_dst != NULL) {
                kernel_dst[0] = '\0';
            }
            return -EFAULT;
        }

        uint64_t page = cur & ~((uint64_t)PAGE_SIZE - 1ULL);
        if (uaccess_validate_page_in_aspace(aspace, page, UACCESS_READ) != 0) {
            if (kernel_dst != NULL) {
                kernel_dst[0] = '\0';
            }
            return -EFAULT;
        }

        size_t page_rem = (size_t)(PAGE_SIZE - (cur & ((uint64_t)PAGE_SIZE - 1ULL)));
        size_t chunk = max_len - offset;
        if (chunk > page_rem) {
            chunk = page_rem;
        }

#if !defined(ZEFITE_HOST_TEST)
        size_t chunk_len = chunk;
        volatile uint64_t *fixup = (volatile uint64_t *)uaccess_get_fault_fixup_slot();
        int rc = uaccess_strn_chunk_faultsafe((kernel_dst != NULL) ? (kernel_dst + offset) : NULL,
                                              (const char *)(uintptr_t)cur,
                                              &chunk_len,
                                              fixup);
        if (rc == 0) {
            if (out_len != NULL) {
                *out_len = offset + chunk_len;
            }
            return 0;
        }
        if (rc < 0) {
            if (kernel_dst != NULL) {
                kernel_dst[0] = '\0';
            }
            return -EFAULT;
        }
#else
        const char *p = (const char *)(uintptr_t)cur;
        for (size_t i = 0; i < chunk; i++) {
            if (host_fault_after_bytes != (size_t)-1 && (offset + i) >= host_fault_after_bytes) {
                host_fault_after_bytes = (size_t)-1;
                (void)host_simulate_midcopy_fault(cur + (uint64_t)i, false);
                if (kernel_dst != NULL) {
                    kernel_dst[0] = '\0';
                }
                return -EFAULT;
            }
            char c = p[i];
            if (kernel_dst != NULL) {
                kernel_dst[offset + i] = c;
            }
            if (c == '\0') {
                if (out_len != NULL) {
                    *out_len = offset + i;
                }
                return 0;
            }
        }
#endif
        offset += chunk;
    }

    if (kernel_dst != NULL) {
        kernel_dst[0] = '\0';
    }
    return -ENAMETOOLONG;
}

int validate_user_string(const char *user_str, size_t max_len, size_t *out_len) {
    return uaccess_scan_or_copy_string(NULL, user_str, max_len, out_len);
}

int copy_from_user(void *kernel_dst, const void *user_src, size_t n) {
    if (kernel_dst == NULL || n == 0) {
        return -EINVAL;
    }

    int rc = validate_user_ptr(user_src, n, UACCESS_READ);
    if (rc != 0) {
        return rc;
    }

#if !defined(ZEFITE_HOST_TEST)
    volatile uint64_t *fixup = (volatile uint64_t *)uaccess_get_fault_fixup_slot();
    if (uaccess_copy_faultsafe(kernel_dst, user_src, n, fixup) != 0) {
        return -EFAULT;
    }
#else
    if (uaccess_copy_faultsafe_host(kernel_dst, user_src, n, (uint64_t)(uintptr_t)user_src, false) != 0) {
        return -EFAULT;
    }
#endif
    return 0;
}

int copy_to_user(void *user_dst, const void *kernel_src, size_t n) {
    if (kernel_src == NULL || n == 0) {
        return -EINVAL;
    }

    int rc = validate_user_ptr(user_dst, n, UACCESS_WRITE);
    if (rc != 0) {
        return rc;
    }

#if !defined(ZEFITE_HOST_TEST)
    volatile uint64_t *fixup = (volatile uint64_t *)uaccess_get_fault_fixup_slot();
    if (uaccess_copy_faultsafe(user_dst, kernel_src, n, fixup) != 0) {
        return -EFAULT;
    }
#else
    if (uaccess_copy_faultsafe_host(user_dst, kernel_src, n, (uint64_t)(uintptr_t)user_dst, true) != 0) {
        return -EFAULT;
    }
#endif
    return 0;
}

int copy_string_from_user(char *kernel_dst, const char *user_src, size_t max_len) {
    if (kernel_dst == NULL || max_len == 0) {
        return -EINVAL;
    }

    size_t str_len = 0;
    int rc = uaccess_scan_or_copy_string(kernel_dst, user_src, max_len, &str_len);
    if (rc != 0) {
        return rc;
    }

    return (int)str_len;
}

int get_user_u32(const uint32_t *user_ptr, uint32_t *out_val) {
    if (out_val == NULL) {
        return -EINVAL;
    }
    return copy_from_user(out_val, user_ptr, sizeof(uint32_t));
}

int get_user_u64(const uint64_t *user_ptr, uint64_t *out_val) {
    if (out_val == NULL) {
        return -EINVAL;
    }
    return copy_from_user(out_val, user_ptr, sizeof(uint64_t));
}

int put_user_u32(uint32_t *user_ptr, uint32_t val) {
    return copy_to_user(user_ptr, &val, sizeof(uint32_t));
}

int put_user_u64(uint64_t *user_ptr, uint64_t val) {
    return copy_to_user(user_ptr, &val, sizeof(uint64_t));
}
