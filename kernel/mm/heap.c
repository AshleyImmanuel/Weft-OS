#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"
#include "zefite/sync.h"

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
static spinlock_t heap_lock = SPINLOCK_INIT;

static inline int align_memory_region(void *buffer, size_t size, uintptr_t *aligned_addr, size_t *aligned_size) {
    if (!buffer || size <= BLOCK_HEADER_SIZE + HEAP_ALIGNMENT) {
        return -1;
    }
    uintptr_t raw = (uintptr_t)buffer;
    if (size > UINTPTR_MAX - raw) {
        return -1;
    }
    uintptr_t aligned = (raw + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1);
    size_t adjustment = (size_t)(aligned - raw);
    if (adjustment >= size || (size - adjustment) <= BLOCK_HEADER_SIZE) {
        return -1;
    }
    *aligned_addr = aligned;
    *aligned_size = size - adjustment;
    return 0;
}

static inline heap_block_t *ptr_to_valid_block(void *ptr) {
    if (!ptr || !heap_head) {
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
    return block;
}

static void heap_split_block_unlocked(heap_block_t *curr, size_t aligned_size) {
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
}

static void heap_coalesce_block_unlocked(heap_block_t *block) {
    if (block->next && block->next->is_free) {
        block->size += BLOCK_HEADER_SIZE + block->next->size;
        block->next = block->next->next;
        if (block->next) {
            block->next->prev = block;
        }
        used_heap_bytes -= BLOCK_HEADER_SIZE;
        free_heap_bytes += BLOCK_HEADER_SIZE;
    }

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

int kmalloc_init(void *initial_buffer, size_t initial_size) {
    uintptr_t aligned = 0;
    size_t size = 0;
    if (align_memory_region(initial_buffer, initial_size, &aligned, &size) != 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&heap_lock);

    heap_head = (heap_block_t *)aligned;
    heap_head->magic = HEAP_BLOCK_MAGIC;
    heap_head->is_free = 1;
    heap_head->size = size - BLOCK_HEADER_SIZE;
    heap_head->next = NULL;
    heap_head->prev = NULL;

    heap_start_addr = aligned;
    heap_end_addr = aligned + size;

    total_heap_bytes = size;
    used_heap_bytes = BLOCK_HEADER_SIZE;
    free_heap_bytes = heap_head->size;

    spinlock_irqrestore(&heap_lock, flags);

    serial_puts("[HEAP] Kernel Heap initialized\n");
    return 0;
}

int kmalloc_expand(void *buffer, size_t size) {
    uintptr_t aligned = 0;
    size_t valid_size = 0;
    if (align_memory_region(buffer, size, &aligned, &valid_size) != 0) {
        return -1;
    }

    uint64_t flags = spinlock_irqsave(&heap_lock);

    heap_block_t *new_block = (heap_block_t *)aligned;
    new_block->magic = HEAP_BLOCK_MAGIC;
    new_block->is_free = 1;
    new_block->size = valid_size - BLOCK_HEADER_SIZE;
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
    if (aligned + valid_size > heap_end_addr) {
        heap_end_addr = aligned + valid_size;
    }

    total_heap_bytes += valid_size;
    used_heap_bytes += BLOCK_HEADER_SIZE;
    free_heap_bytes += new_block->size;

    spinlock_irqrestore(&heap_lock, flags);
    return 0;
}

void *kmalloc(size_t size) {
    if (size == 0) {
        return NULL;
    }

    size_t aligned_size = ALIGN_UP(size);

    uint64_t flags = spinlock_irqsave(&heap_lock);

    if (!heap_head) {
        spinlock_irqrestore(&heap_lock, flags);
        return NULL;
    }

    heap_block_t *curr = heap_head;
    while (curr) {
        if (curr->is_free && curr->size >= aligned_size) {
            heap_split_block_unlocked(curr, aligned_size);

            curr->is_free = 0;
            used_heap_bytes += curr->size;
            free_heap_bytes -= curr->size;

            void *ptr = (void *)((uint8_t *)curr + BLOCK_HEADER_SIZE);
            spinlock_irqrestore(&heap_lock, flags);
            return ptr;
        }
        curr = curr->next;
    }

    spinlock_irqrestore(&heap_lock, flags);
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

    uint64_t flags = spinlock_irqsave(&heap_lock);

    heap_block_t *block = ptr_to_valid_block(ptr);
    if (!block) {
        spinlock_irqrestore(&heap_lock, flags);
        return NULL;
    }

    size_t aligned_new = ALIGN_UP(new_size);
    if (block->size >= aligned_new) {
        spinlock_irqrestore(&heap_lock, flags);
        return ptr;
    }

    size_t old_size = block->size;
    spinlock_irqrestore(&heap_lock, flags);

    void *new_ptr = kmalloc(new_size);
    if (!new_ptr) {
        return NULL;
    }

    size_t copy_size = (old_size < new_size) ? old_size : new_size;
    kmemcpy(new_ptr, ptr, copy_size);
    kfree(ptr);

    return new_ptr;
}

void kfree(void *ptr) {
    if (!ptr) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&heap_lock);

    heap_block_t *block = ptr_to_valid_block(ptr);
    if (!block || block->is_free) {
        spinlock_irqrestore(&heap_lock, flags);
        return;
    }

    block->is_free = 1;
    used_heap_bytes -= block->size;
    free_heap_bytes += block->size;

    heap_coalesce_block_unlocked(block);

    spinlock_irqrestore(&heap_lock, flags);
}

size_t kmalloc_get_total_bytes(void) {
    uint64_t flags = spinlock_irqsave(&heap_lock);
    size_t val = total_heap_bytes;
    spinlock_irqrestore(&heap_lock, flags);
    return val;
}

size_t kmalloc_get_used_bytes(void) {
    uint64_t flags = spinlock_irqsave(&heap_lock);
    size_t val = used_heap_bytes;
    spinlock_irqrestore(&heap_lock, flags);
    return val;
}

size_t kmalloc_get_free_bytes(void) {
    uint64_t flags = spinlock_irqsave(&heap_lock);
    size_t val = free_heap_bytes;
    spinlock_irqrestore(&heap_lock, flags);
    return val;
}

size_t kmalloc_get_block_count(void) {
    uint64_t flags = spinlock_irqsave(&heap_lock);
    size_t count = 0;
    heap_block_t *curr = heap_head;
    while (curr) {
        count++;
        curr = curr->next;
    }
    spinlock_irqrestore(&heap_lock, flags);
    return count;
}
