#include "zefite/uaccess.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/kstring.h"

int validate_user_ptr(const void *ptr, size_t size, uint32_t flags) {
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

    return 0;
}

int validate_user_string(const char *user_str, size_t max_len, size_t *out_len) {
    if (user_str == NULL || max_len == 0) {
        return -EFAULT;
    }

    uint64_t start = (uint64_t)(uintptr_t)user_str;
    if (!boundary_is_user_address(start)) {
        return -EFAULT;
    }

    size_t len = 0;
    while (len < max_len) {
        uint64_t curr = start + len;
        if (!boundary_is_user_address(curr)) {
            return -EFAULT;
        }

        if (user_str[len] == '\0') {
            if (out_len) {
                *out_len = len;
            }
            return 0;
        }
        len++;
    }

    return -ENAMETOOLONG;
}

int copy_from_user(void *kernel_dst, const void *user_src, size_t n) {
    if (n == 0) {
        return 0;
    }

    if (kernel_dst == NULL) {
        return -EINVAL;
    }

    int rc = validate_user_ptr(user_src, n, UACCESS_READ);
    if (rc != 0) {
        return rc;
    }

    kmemcpy(kernel_dst, user_src, n);
    return 0;
}

int copy_to_user(void *user_dst, const void *kernel_src, size_t n) {
    if (n == 0) {
        return 0;
    }

    if (kernel_src == NULL) {
        return -EINVAL;
    }

    int rc = validate_user_ptr(user_dst, n, UACCESS_WRITE);
    if (rc != 0) {
        return rc;
    }

    kmemcpy(user_dst, kernel_src, n);
    return 0;
}

int copy_string_from_user(char *kernel_dst, const char *user_src, size_t max_len) {
    if (kernel_dst == NULL) {
        return -EINVAL;
    }

    size_t str_len = 0;
    int rc = validate_user_string(user_src, max_len, &str_len);
    if (rc != 0) {
        return rc;
    }

    kmemcpy(kernel_dst, user_src, str_len + 1);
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
