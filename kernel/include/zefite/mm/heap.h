#ifndef ZEFITE_MM_HEAP_H
#define ZEFITE_MM_HEAP_H

#include "zefite/types.h"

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

#endif /* ZEFITE_MM_HEAP_H */
