#ifndef ZEFITE_SYSCALL_UACCESS_H
#define ZEFITE_SYSCALL_UACCESS_H

#include "zefite/types.h"
#include "zefite/errno.h"

/* Access Validation Flags */
#define UACCESS_READ       (1U << 0)
#define UACCESS_WRITE      (1U << 1)
#define UACCESS_EXEC       (1U << 2)
#define UACCESS_ALIGNED_2  (1U << 3)
#define UACCESS_ALIGNED_4  (1U << 4)
#define UACCESS_ALIGNED_8  (1U << 5)

/* Validate User Pointer Range and Alignment */
int validate_user_ptr(const void *ptr, size_t size, uint32_t flags);

/* Validate Bounded User String */
int validate_user_string(const char *user_str, size_t max_len, size_t *out_len);

/* Safe Copy Primitives between User and Kernel Spaces */
int copy_from_user(void *kernel_dst, const void *user_src, size_t n);
int copy_to_user(void *user_dst, const void *kernel_src, size_t n);
int copy_string_from_user(char *kernel_dst, const char *user_src, size_t max_len);

/* Typed Scaled Primitives */
int get_user_u32(const uint32_t *user_ptr, uint32_t *out_val);
int get_user_u64(const uint64_t *user_ptr, uint64_t *out_val);
int put_user_u32(uint32_t *user_ptr, uint32_t val);
int put_user_u64(uint64_t *user_ptr, uint64_t val);

#endif /* ZEFITE_SYSCALL_UACCESS_H */
