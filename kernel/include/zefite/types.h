#ifndef ZEFITE_TYPES_H
#define ZEFITE_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint64_t phys_addr_t;
typedef uint64_t virt_addr_t;
typedef int32_t handle_t;
typedef uint32_t uid_t;
typedef uint32_t gid_t;

#define INVALID_HANDLE ((handle_t)-1)

#ifndef NULL
#define NULL ((void*)0)
#endif

#endif /* ZEFITE_TYPES_H */
