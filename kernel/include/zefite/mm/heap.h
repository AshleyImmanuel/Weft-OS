#ifndef ZEFITE_MM_HEAP_H
#define ZEFITE_MM_HEAP_H

#include "zefite/types.h"

/* Payload alignment contract: kmalloc/kcalloc/krealloc return 16-byte
   aligned payloads (HEAP_ALIGNMENT). The heap does not provide page, DMA,
   or cache-line-specific alignment; consumers needing those must allocate
   whole physical pages through the PMM and manage the mapping themselves. */
#define HEAP_ALIGNMENT 16
#define HEAP_BLOCK_MAGIC 0x48454150 /* "HEAP" */

/* Returns zero on success. Rejected arenas leave the current heap intact. */
int kmalloc_init(void *initial_buffer, size_t initial_size);
int  kmalloc_expand(void *buffer, size_t size);

void *kmalloc(size_t size);
void *kcalloc(size_t num, size_t size);
void *krealloc(void *ptr, size_t new_size);
void  kfree(void *ptr);

size_t kmalloc_get_total_bytes(void);
size_t kmalloc_get_used_bytes(void);
size_t kmalloc_get_free_bytes(void);
size_t kmalloc_get_block_count(void);
/* Largest single free extent (payload bytes), for diagnostics and
   fragmentation monitoring (HP03). O(free-block) walk under the heap lock. */
size_t kmalloc_get_largest_free_bytes(void);

#endif /* ZEFITE_MM_HEAP_H */
