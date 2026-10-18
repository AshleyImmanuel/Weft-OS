#include "zefite/bcache.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"

static bcache_entry_t g_bcache_pool[BCACHE_CAPACITY];
static bcache_entry_t* g_hash_table[BCACHE_HASH_BUCKETS];
static bcache_entry_t* g_lru_head = NULL;
static bcache_entry_t* g_lru_tail = NULL;
static uint64_t g_access_counter = 0;
static spinlock_t g_bcache_lock;
static bool g_bcache_initialized = false;

static inline size_t bcache_hash(device_t* dev, uint64_t lba) {
    return (size_t)(((uintptr_t)dev ^ lba ^ (lba >> 16)) % BCACHE_HASH_BUCKETS);
}

static void lru_remove(bcache_entry_t* entry) {
    if (entry->lru_prev) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else if (g_lru_head == entry) {
        g_lru_head = entry->lru_next;
    }

    if (entry->lru_next) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else if (g_lru_tail == entry) {
        g_lru_tail = entry->lru_prev;
    }

    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

static void lru_insert_head(bcache_entry_t* entry) {
    entry->lru_prev = NULL;
    entry->lru_next = g_lru_head;
    if (g_lru_head) {
        g_lru_head->lru_prev = entry;
    }
    g_lru_head = entry;
    if (!g_lru_tail) {
        g_lru_tail = entry;
    }
}

static void lru_touch(bcache_entry_t* entry) {
    lru_remove(entry);
    lru_insert_head(entry);
    entry->last_access = ++g_access_counter;
}

static void hash_insert(bcache_entry_t* entry) {
    size_t bucket = bcache_hash(entry->dev, entry->block_lba);
    entry->hash_next = g_hash_table[bucket];
    g_hash_table[bucket] = entry;
}

static void hash_remove(bcache_entry_t* entry) {
    size_t bucket = bcache_hash(entry->dev, entry->block_lba);
    bcache_entry_t** curr = &g_hash_table[bucket];
    while (*curr) {
        if (*curr == entry) {
            *curr = entry->hash_next;
            entry->hash_next = NULL;
            return;
        }
        curr = &(*curr)->hash_next;
    }
}

int bcache_init(void) {
    spinlock_init(&g_bcache_lock);
    kmemset(g_bcache_pool, 0, sizeof(g_bcache_pool));
    for (size_t i = 0; i < BCACHE_HASH_BUCKETS; i++) {
        g_hash_table[i] = NULL;
    }
    g_lru_head = NULL;
    g_lru_tail = NULL;
    g_access_counter = 0;

    /* Link all entries into initial clean LRU list */
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        bcache_entry_t* entry = &g_bcache_pool[i];
        lru_insert_head(entry);
    }

    g_bcache_initialized = true;
    return EOK;
}

int bcache_get(device_t* dev, uint64_t block_lba, bcache_entry_t** out_entry) {
    if (!dev || !out_entry) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }

    uint32_t block_sz = dev->block_info.sector_size;
    if (block_sz == 0 || block_sz > BCACHE_MAX_BLOCK_SZ) {
        return -EINVAL;
    }

    if (!g_bcache_initialized) {
        bcache_init();
    }

    spinlock_acquire(&g_bcache_lock);

    /* 1. Check for Cache Hit */
    size_t bucket = bcache_hash(dev, block_lba);
    bcache_entry_t* entry = g_hash_table[bucket];
    while (entry) {
        if (entry->is_valid && entry->dev == dev && entry->block_lba == block_lba) {
            entry->pin_count++;
            lru_touch(entry);
            spinlock_release(&g_bcache_lock);
            *out_entry = entry;
            return EOK;
        }
        entry = entry->hash_next;
    }

    /* 2. Cache Miss: Find Eviction Candidate */
    bcache_entry_t* candidate = NULL;

    /* Scan 1: Check for uninitialized / invalid slot */
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        if (!g_bcache_pool[i].is_valid && g_bcache_pool[i].pin_count == 0) {
            candidate = &g_bcache_pool[i];
            break;
        }
    }

    /* Scan 2: Search LRU tail for unpinned entry */
    if (!candidate) {
        bcache_entry_t* curr = g_lru_tail;
        while (curr) {
            if (curr->pin_count == 0) {
                candidate = curr;
                break;
            }
            curr = curr->lru_prev;
        }
    }

    if (!candidate) {
        /* All cache entries are currently pinned */
        spinlock_release(&g_bcache_lock);
        return -EBUSY;
    }

    /* 3. Write back dirty candidate before recycling */
    if (candidate->is_valid && candidate->is_dirty) {
        candidate->pin_count = 1; /* Protect from concurrent eviction */
        spinlock_release(&g_bcache_lock);

        int err = device_write_blocks(candidate->dev, candidate->block_lba, 1, candidate->data);

        spinlock_acquire(&g_bcache_lock);
        candidate->pin_count = 0;

        if (err != EOK) {
            spinlock_release(&g_bcache_lock);
            return err;
        }
        candidate->is_dirty = false;
    }

    /* Remove previous hash mapping */
    if (candidate->is_valid) {
        hash_remove(candidate);
    }

    /* Configure candidate for new block */
    candidate->dev = dev;
    candidate->block_lba = block_lba;
    candidate->block_size = block_sz;
    candidate->is_dirty = false;
    candidate->is_valid = false;
    candidate->pin_count = 1; /* Pin while loading */

    hash_insert(candidate);
    lru_touch(candidate);

    /* Release lock while performing storage read */
    spinlock_release(&g_bcache_lock);

    int read_err = device_read_blocks(dev, block_lba, 1, candidate->data);

    spinlock_acquire(&g_bcache_lock);

    if (read_err != EOK) {
        hash_remove(candidate);
        candidate->is_valid = false;
        candidate->pin_count = 0;
        spinlock_release(&g_bcache_lock);
        return read_err;
    }

    candidate->is_valid = true;
    spinlock_release(&g_bcache_lock);

    *out_entry = candidate;
    return EOK;
}

void bcache_put(bcache_entry_t* entry, bool mark_dirty) {
    if (!entry) {
        return;
    }

    spinlock_acquire(&g_bcache_lock);

    if (entry->pin_count > 0) {
        entry->pin_count--;
    }
    if (mark_dirty) {
        entry->is_dirty = true;
    }
    lru_touch(entry);

    spinlock_release(&g_bcache_lock);
}

int bcache_sync_entry(bcache_entry_t* entry) {
    if (!entry) {
        return -EINVAL;
    }

    spinlock_acquire(&g_bcache_lock);

    if (!entry->is_valid || !entry->is_dirty) {
        spinlock_release(&g_bcache_lock);
        return EOK;
    }

    entry->pin_count++;
    spinlock_release(&g_bcache_lock);

    int err = device_write_blocks(entry->dev, entry->block_lba, 1, entry->data);

    spinlock_acquire(&g_bcache_lock);
    entry->pin_count--;

    if (err == EOK) {
        entry->is_dirty = false;
    }

    spinlock_release(&g_bcache_lock);
    return err;
}

int bcache_flush_device(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }

    int first_error = EOK;

    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        bcache_entry_t* entry = &g_bcache_pool[i];
        if (entry->is_valid && entry->dev == dev && entry->is_dirty) {
            int err = bcache_sync_entry(entry);
            if (err != EOK && first_error == EOK) {
                first_error = err;
            }
        }
    }

    int flush_err = device_flush(dev);
    if (flush_err != EOK && first_error == EOK) {
        first_error = flush_err;
    }

    return first_error;
}

int bcache_flush_all(void) {
    int first_error = EOK;

    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        bcache_entry_t* entry = &g_bcache_pool[i];
        if (entry->is_valid && entry->is_dirty) {
            int err = bcache_sync_entry(entry);
            if (err != EOK && first_error == EOK) {
                first_error = err;
            }
        }
    }

    return first_error;
}

int bcache_invalidate_device(device_t* dev, bool force) {
    if (!dev) {
        return -EINVAL;
    }

    spinlock_acquire(&g_bcache_lock);

    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        bcache_entry_t* entry = &g_bcache_pool[i];
        if (entry->is_valid && entry->dev == dev) {
            if (entry->pin_count > 0) {
                spinlock_release(&g_bcache_lock);
                return -EBUSY;
            }
            if (entry->is_dirty && !force) {
                spinlock_release(&g_bcache_lock);
                return -EBUSY;
            }
            hash_remove(entry);
            entry->is_valid = false;
            entry->is_dirty = false;
            lru_touch(entry);
        }
    }

    spinlock_release(&g_bcache_lock);
    return EOK;
}

size_t bcache_dirty_count(device_t* dev) {
    size_t count = 0;
    spinlock_acquire(&g_bcache_lock);
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        if (g_bcache_pool[i].is_valid && g_bcache_pool[i].is_dirty) {
            if (!dev || g_bcache_pool[i].dev == dev) {
                count++;
            }
        }
    }
    spinlock_release(&g_bcache_lock);
    return count;
}

size_t bcache_pinned_count(void) {
    size_t count = 0;
    spinlock_acquire(&g_bcache_lock);
    for (size_t i = 0; i < BCACHE_CAPACITY; i++) {
        if (g_bcache_pool[i].is_valid && g_bcache_pool[i].pin_count > 0) {
            count++;
        }
    }
    spinlock_release(&g_bcache_lock);
    return count;
}
