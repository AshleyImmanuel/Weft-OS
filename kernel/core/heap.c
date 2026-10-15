#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

typedef struct heap_block {
    uint32_t magic;
    uint32_t is_free;
    size_t size;
    struct heap_block *next;
    struct heap_block *prev;
} __attribute__((aligned(16))) heap_block_t;

#define BLOCK_HEADER_SIZE sizeof(heap_block_t)
#define ALIGN_UP(size) (((size) + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1))

static heap_block_t *heap_head = NULL;
static size_t total_heap_bytes = 0;
static size_t used_heap_bytes = 0;
static size_t free_heap_bytes = 0;
static uintptr_t heap_start_addr = 0;
static uintptr_t heap_end_addr = 0;

void kmalloc_init(void *initial_buffer, size_t initial_size) {
    if (!initial_buffer || initial_size <= BLOCK_HEADER_SIZE + HEAP_ALIGNMENT) {
        return;
    }

    /* Ensure initial buffer is 16-byte aligned */
    uintptr_t raw = (uintptr_t)initial_buffer;
    uintptr_t aligned = (raw + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1);
    size_t adjustment = (size_t)(aligned - raw);
    if (adjustment >= initial_size) {
        return;
    }
    initial_size -= adjustment;

    heap_head = (heap_block_t *)aligned;
    heap_head->magic = HEAP_BLOCK_MAGIC;
    heap_head->is_free = 1;
    heap_head->size = initial_size - BLOCK_HEADER_SIZE;
    heap_head->next = NULL;
    heap_head->prev = NULL;

    heap_start_addr = aligned;
    heap_end_addr = aligned + initial_size;

    total_heap_bytes = initial_size;
    used_heap_bytes = BLOCK_HEADER_SIZE;
    free_heap_bytes = heap_head->size;

    serial_puts("[HEAP] Kernel Heap initialized\n");
}

int kmalloc_expand(void *buffer, size_t size) {
    if (!buffer || size <= BLOCK_HEADER_SIZE + HEAP_ALIGNMENT) {
        return -1;
    }

    uintptr_t raw = (uintptr_t)buffer;
    uintptr_t aligned = (raw + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1);
    size_t adjustment = (size_t)(aligned - raw);
    if (adjustment >= size) {
        return -1;
    }
    size -= adjustment;

    heap_block_t *new_block = (heap_block_t *)aligned;
    new_block->magic = HEAP_BLOCK_MAGIC;
    new_block->is_free = 1;
    new_block->size = size - BLOCK_HEADER_SIZE;
    new_block->next = NULL;

    if (!heap_head) {
        new_block->prev = NULL;
        heap_head = new_block;
    } else {
        heap_block_t *curr = heap_head;
        while (curr->next) {
            curr = curr->next;
        }
        curr->next = new_block;
        new_block->prev = curr;
    }

    if (aligned < heap_start_addr) {
        heap_start_addr = aligned;
    }
    if (aligned + size > heap_end_addr) {
        heap_end_addr = aligned + size;
    }

    total_heap_bytes += size;
    used_heap_bytes += BLOCK_HEADER_SIZE;
    free_heap_bytes += new_block->size;

    return 0;
}

void *kmalloc(size_t size) {
    if (size == 0 || !heap_head) {
        return NULL;
    }

    size_t aligned_size = ALIGN_UP(size);
    heap_block_t *curr = heap_head;

    while (curr) {
        if (curr->is_free && curr->size >= aligned_size) {
            /* Check if block can be split */
            if (curr->size >= aligned_size + BLOCK_HEADER_SIZE + HEAP_ALIGNMENT) {
                heap_block_t *new_block = (heap_block_t *)((uint8_t *)curr + BLOCK_HEADER_SIZE + aligned_size);
                new_block->magic = HEAP_BLOCK_MAGIC;
                new_block->is_free = 1;
                new_block->size = curr->size - aligned_size - BLOCK_HEADER_SIZE;
                new_block->next = curr->next;
                new_block->prev = curr;

                if (curr->next) {
                    curr->next->prev = new_block;
                }
                curr->next = new_block;
                curr->size = aligned_size;

                used_heap_bytes += BLOCK_HEADER_SIZE;
                free_heap_bytes -= BLOCK_HEADER_SIZE;
            }

            curr->is_free = 0;
            used_heap_bytes += curr->size;
            free_heap_bytes -= curr->size;

            return (void *)((uint8_t *)curr + BLOCK_HEADER_SIZE);
        }
        curr = curr->next;
    }

    return NULL;
}

void *kcalloc(size_t num, size_t size) {
    if (num != 0 && size > (SIZE_MAX / num)) {
        return NULL;
    }
    size_t total = num * size;
    void *ptr = kmalloc(total);
    if (ptr) {
        kmemset(ptr, 0, total);
    }
    return ptr;
}

void *krealloc(void *ptr, size_t new_size) {
    if (!ptr) {
        return kmalloc(new_size);
    }
    if (new_size == 0) {
        kfree(ptr);
        return NULL;
    }

    uintptr_t addr = (uintptr_t)ptr;
    if (addr < (heap_start_addr + BLOCK_HEADER_SIZE) || addr >= heap_end_addr) {
        return NULL;
    }
    if ((addr & (HEAP_ALIGNMENT - 1)) != 0) {
        return NULL;
    }

    heap_block_t *block = (heap_block_t *)((uint8_t *)ptr - BLOCK_HEADER_SIZE);
    if (block->magic != HEAP_BLOCK_MAGIC) {
        return NULL;
    }

    size_t aligned_new = ALIGN_UP(new_size);
    if (block->size >= aligned_new) {
        return ptr;
    }

    void *new_ptr = kmalloc(new_size);
    if (!new_ptr) {
        return NULL;
    }

    size_t copy_size = (block->size < new_size) ? block->size : new_size;
    kmemcpy(new_ptr, ptr, copy_size);
    kfree(ptr);

    return new_ptr;
}

void kfree(void *ptr) {
    if (!ptr || !heap_head) {
        return;
    }

    uintptr_t addr = (uintptr_t)ptr;
    if (addr < (heap_start_addr + BLOCK_HEADER_SIZE) || addr >= heap_end_addr) {
        serial_puts("[HEAP] Warning: Pointer outside heap bounds on kfree\n");
        return;
    }

    if ((addr & (HEAP_ALIGNMENT - 1)) != 0) {
        serial_puts("[HEAP] Warning: Unaligned pointer on kfree\n");
        return;
    }

    heap_block_t *block = (heap_block_t *)((uint8_t *)ptr - BLOCK_HEADER_SIZE);
    if (block->magic != HEAP_BLOCK_MAGIC) {
        serial_puts("[HEAP] Warning: Invalid magic on kfree\n");
        return;
    }

    if (block->is_free) {
        serial_puts("[HEAP] Warning: Double free detected\n");
        return;
    }

    block->is_free = 1;
    used_heap_bytes -= block->size;
    free_heap_bytes += block->size;

    /* Coalesce with next block if free */
    if (block->next && block->next->is_free) {
        block->size += BLOCK_HEADER_SIZE + block->next->size;
        block->next = block->next->next;
        if (block->next) {
            block->next->prev = block;
        }
        used_heap_bytes -= BLOCK_HEADER_SIZE;
        free_heap_bytes += BLOCK_HEADER_SIZE;
    }

    /* Coalesce with previous block if free */
    if (block->prev && block->prev->is_free) {
        block->prev->size += BLOCK_HEADER_SIZE + block->size;
        block->prev->next = block->next;
        if (block->next) {
            block->next->prev = block->prev;
        }
        used_heap_bytes -= BLOCK_HEADER_SIZE;
        free_heap_bytes += BLOCK_HEADER_SIZE;
    }
}

size_t kmalloc_get_total_bytes(void) {
    return total_heap_bytes;
}

size_t kmalloc_get_used_bytes(void) {
    return used_heap_bytes;
}

size_t kmalloc_get_free_bytes(void) {
    return free_heap_bytes;
}

size_t kmalloc_get_block_count(void) {
    size_t count = 0;
    heap_block_t *curr = heap_head;
    while (curr) {
        count++;
        curr = curr->next;
    }
    return count;
}
