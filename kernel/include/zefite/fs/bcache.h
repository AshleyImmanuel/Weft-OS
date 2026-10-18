#ifndef ZEFITE_FS_BCACHE_H
#define ZEFITE_FS_BCACHE_H

#include "zefite/device.h"

#define BCACHE_CAPACITY     64
#define BCACHE_MAX_BLOCK_SZ 4096
#define BCACHE_HASH_BUCKETS 32

typedef struct bcache_entry {
    device_t* dev;
    uint64_t block_lba;
    uint32_t block_size;
    uint8_t data[BCACHE_MAX_BLOCK_SZ];
    bool is_valid;
    bool is_dirty;
    uint32_t pin_count;
    uint64_t last_access;

    struct bcache_entry* hash_next;
    struct bcache_entry* lru_prev;
    struct bcache_entry* lru_next;
} bcache_entry_t;

/* Initialize the bounded block cache subsystem */
int bcache_init(void);

/* Acquire a block entry from cache (or disk if miss). Increments pin_count. */
int bcache_get(device_t* dev, uint64_t block_lba, bcache_entry_t** out_entry);

/* Release block entry. Decrements pin_count. If mark_dirty is true, flags for write-back. */
void bcache_put(bcache_entry_t* entry, bool mark_dirty);

/* Write back dirty entry to underlying block device */
int bcache_sync_entry(bcache_entry_t* entry);

/* Flush all dirty blocks for the specified device and issue hardware barrier */
int bcache_flush_device(device_t* dev);

/* Flush all dirty blocks across all devices in the cache */
int bcache_flush_all(void);

/* Invalidate and purge cached blocks for a device (fails if blocks are dirty unless forced) */
int bcache_invalidate_device(device_t* dev, bool force);

/* Telemetry queries */
size_t bcache_dirty_count(device_t* dev);
size_t bcache_pinned_count(void);

#endif /* ZEFITE_FS_BCACHE_H */
