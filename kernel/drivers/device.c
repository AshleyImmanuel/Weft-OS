#include "zefite/device.h"
#include "zefite/devmgr.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"

static device_t* g_device_table[DEVICE_MAX_COUNT];
static spinlock_t g_device_lock;
static device_id_t g_next_device_id = 1;
static bool g_device_subsystem_initialized = false;
static device_register_policy_fn g_register_policy_hook = NULL;
static device_register_policy_fn g_unregister_policy_hook = NULL;
static device_write_guard_fn g_write_guard_hook = NULL;

int device_subsystem_init(void) {
    spinlock_init(&g_device_lock);
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        g_device_table[i] = NULL;
    }
    g_next_device_id = 1;
    g_device_subsystem_initialized = true;
    g_register_policy_hook = NULL;
    g_unregister_policy_hook = NULL;
    g_write_guard_hook = NULL;
    devmgr_init();
    return EOK;
}

void device_set_policy_hooks(device_register_policy_fn reg_hook,
                             device_register_policy_fn unreg_hook,
                             device_write_guard_fn write_hook) {
    spinlock_acquire(&g_device_lock);
    g_register_policy_hook = reg_hook;
    g_unregister_policy_hook = unreg_hook;
    g_write_guard_hook = write_hook;
    spinlock_release(&g_device_lock);
}

static bool is_power_of_two(uint32_t val) {
    return (val > 0) && ((val & (val - 1)) == 0);
}

int device_register(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    if (dev->name[0] == '\0') {
        return -EINVAL;
    }
    if (dev->dev_class < DEV_CLASS_BLOCK || dev->dev_class > DEV_CLASS_DISPLAY) {
        return -EINVAL;
    }

    /* Validate block device geometry if applicable */
    if (dev->dev_class == DEV_CLASS_BLOCK) {
        if (!is_power_of_two(dev->block_info.sector_size)) {
            return -EINVAL;
        }
        if (dev->block_info.total_sectors == 0) {
            return -EINVAL;
        }
        if (dev->block_info.block_size < dev->block_info.sector_size ||
            (dev->block_info.block_size % dev->block_info.sector_size) != 0) {
            return -EINVAL;
        }
    }

    if (!g_device_subsystem_initialized) {
        device_subsystem_init();
    }

    spinlock_acquire(&g_device_lock);

    /* Verify device pointer is not already registered */
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        if (g_device_table[i] == dev) {
            spinlock_release(&g_device_lock);
            return -EALREADY;
        }
    }

    /* Verify uniqueness of canonical device name */
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        if (g_device_table[i] != NULL) {
            if (kstrcmp(g_device_table[i]->name, dev->name) == 0) {
                spinlock_release(&g_device_lock);
                return -EEXIST;
            }
        }
    }

    /* Locate available slot in device table */
    int free_slot = -1;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        if (g_device_table[i] == NULL) {
            free_slot = (int)i;
            break;
        }
    }

    if (free_slot == -1) {
        spinlock_release(&g_device_lock);
        return -ENOSPC;
    }

    dev->dev_id = g_next_device_id++;
    dev->refcount = 1; /* Registry holds initial reference */
    dev->status = DEV_STATUS_ONLINE;
    g_device_table[free_slot] = dev;
    device_register_policy_fn reg_hook = g_register_policy_hook;

    spinlock_release(&g_device_lock);

    /* Apply device provenance / live RO policy before controller open or I/O */
    if (reg_hook) {
        reg_hook(dev);
    }

    /* Invoke device open callback if defined */
    if (dev->ops && dev->ops->open) {
        int err = dev->ops->open(dev);
        if (err != EOK) {
            spinlock_acquire(&g_device_lock);
            g_device_table[free_slot] = NULL;
            dev->status = DEV_STATUS_ERROR;
            dev->refcount = 0;
            spinlock_release(&g_device_lock);
            return err;
        }
    }

    /* Dispatch lifecycle events */
    devmgr_dispatch_event(dev, DEV_EVENT_REGISTERED);
    devmgr_dispatch_event(dev, DEV_EVENT_ONLINE);

    return EOK;
}

int device_unregister(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }

    spinlock_acquire(&g_device_lock);

    int found_slot = -1;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        if (g_device_table[i] == dev) {
            found_slot = (int)i;
            break;
        }
    }

    if (found_slot == -1) {
        spinlock_release(&g_device_lock);
        return -ENODEV;
    }

    /* Remove from registry slot so new acquisitions fail */
    g_device_table[found_slot] = NULL;
    dev->status = DEV_STATUS_OFFLINE;

    if (dev->refcount > 0) {
        dev->refcount--;
    }
    uint32_t remaining_refs = dev->refcount;
    device_register_policy_fn unreg_hook = g_unregister_policy_hook;

    spinlock_release(&g_device_lock);

    if (unreg_hook) {
        unreg_hook(dev);
    }

    /* If no active references remain, invoke close and destructor */
    if (remaining_refs == 0) {
        if (dev->ops && dev->ops->close) {
            dev->ops->close(dev);
        }
        if (dev->destructor) {
            dev->destructor(dev);
        }
    }

    /* Dispatch removal event to all registered listeners */
    devmgr_dispatch_event(dev, DEV_EVENT_REMOVED);

    return EOK;
}

device_t* device_lookup_by_id(device_id_t dev_id) {
    if (dev_id == DEVICE_ID_INVALID) {
        return NULL;
    }

    spinlock_acquire(&g_device_lock);

    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        device_t* dev = g_device_table[i];
        if (dev && dev->dev_id == dev_id) {
            spinlock_release(&g_device_lock);
            return dev;
        }
    }

    spinlock_release(&g_device_lock);
    return NULL;
}

device_t* device_lookup_by_name(const char* name) {
    if (!name || name[0] == '\0') {
        return NULL;
    }

    spinlock_acquire(&g_device_lock);

    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        device_t* dev = g_device_table[i];
        if (dev && kstrcmp(dev->name, name) == 0) {
            spinlock_release(&g_device_lock);
            return dev;
        }
    }

    spinlock_release(&g_device_lock);
    return NULL;
}

int device_set_status(device_t* dev, device_status_t new_status) {
    return devmgr_set_device_status(dev, new_status);
}

device_t* device_acquire_by_id(device_id_t dev_id) {
    if (dev_id == DEVICE_ID_INVALID) {
        return NULL;
    }

    spinlock_acquire(&g_device_lock);

    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        device_t* dev = g_device_table[i];
        if (dev && dev->dev_id == dev_id && dev->status != DEV_STATUS_OFFLINE) {
            dev->refcount++;
            spinlock_release(&g_device_lock);
            return dev;
        }
    }

    spinlock_release(&g_device_lock);
    return NULL;
}

device_t* device_acquire_by_name(const char* name) {
    if (!name || name[0] == '\0') {
        return NULL;
    }

    spinlock_acquire(&g_device_lock);

    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        device_t* dev = g_device_table[i];
        if (dev && kstrcmp(dev->name, name) == 0 && dev->status != DEV_STATUS_OFFLINE) {
            dev->refcount++;
            spinlock_release(&g_device_lock);
            return dev;
        }
    }

    spinlock_release(&g_device_lock);
    return NULL;
}

void device_release(device_t* dev) {
    if (!dev) {
        return;
    }

    spinlock_acquire(&g_device_lock);

    if (dev->refcount > 0) {
        dev->refcount--;
    }
    uint32_t remaining = dev->refcount;

    spinlock_release(&g_device_lock);

    if (remaining == 0) {
        if (dev->ops && dev->ops->close) {
            dev->ops->close(dev);
        }
        if (dev->destructor) {
            dev->destructor(dev);
        }
    }
}

int device_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }

    *bytes_read = 0;

    if (dev->status == DEV_STATUS_OFFLINE) {
        return -ENODEV;
    }
    if (dev->status == DEV_STATUS_ERROR) {
        return -EIO;
    }

    if (dev->dev_class == DEV_CLASS_BLOCK) {
        uint64_t max_bytes = dev->block_info.total_sectors * (uint64_t)dev->block_info.sector_size;
        if (offset >= max_bytes) {
            return EOK; /* End of medium */
        }
        if (offset + count > max_bytes) {
            count = (size_t)(max_bytes - offset);
        }
    }

    if (!dev->ops || !dev->ops->read) {
        return -ENOSYS;
    }

    return dev->ops->read(dev, offset, buf, count, bytes_read);
}

int device_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }

    *bytes_written = 0;

    if (dev->status == DEV_STATUS_OFFLINE) {
        return -ENODEV;
    }
    if (dev->status == DEV_STATUS_ERROR) {
        return -EIO;
    }

    device_write_guard_fn write_guard = g_write_guard_hook;
    if (write_guard) {
        int guard_err = write_guard(dev);
        if (guard_err != EOK) {
            return guard_err;
        }
    }

    if (dev->flags & DEV_FLAG_READONLY) {
        return -EROFS;
    }

    if (dev->dev_class == DEV_CLASS_BLOCK) {
        uint64_t max_bytes = dev->block_info.total_sectors * (uint64_t)dev->block_info.sector_size;
        if (offset >= max_bytes || offset + count > max_bytes) {
            return -ENOSPC;
        }
    }

    if (!dev->ops || !dev->ops->write) {
        return -ENOSYS;
    }

    return dev->ops->write(dev, offset, buf, count, bytes_written);
}

int device_ioctl(device_t* dev, uint32_t cmd, void* arg) {
    if (!dev) {
        return -EINVAL;
    }
    if (dev->status == DEV_STATUS_OFFLINE) {
        return -ENODEV;
    }
    if (!dev->ops || !dev->ops->ioctl) {
        return -ENOSYS;
    }
    return dev->ops->ioctl(dev, cmd, arg);
}

int device_flush(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    if (dev->status == DEV_STATUS_OFFLINE) {
        return -ENODEV;
    }
    if (!dev->ops || !dev->ops->flush) {
        return EOK; /* No flush operation required for device */
    }
    return dev->ops->flush(dev);
}

int device_read_blocks(device_t* dev, uint64_t start_lba, uint32_t num_blocks, void* buf) {
    if (!dev || !buf || num_blocks == 0) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }

    uint64_t end_lba = start_lba + num_blocks;
    if (end_lba < start_lba || end_lba > dev->block_info.total_sectors) {
        return -EINVAL;
    }

    uint64_t byte_offset = start_lba * (uint64_t)dev->block_info.sector_size;
    size_t byte_count = (size_t)num_blocks * dev->block_info.sector_size;
    size_t read_bytes = 0;

    int err = device_read(dev, byte_offset, buf, byte_count, &read_bytes);
    if (err != EOK) {
        return err;
    }
    if (read_bytes != byte_count) {
        return -EIO;
    }

    return EOK;
}

int device_write_blocks(device_t* dev, uint64_t start_lba, uint32_t num_blocks, const void* buf) {
    if (!dev || !buf || num_blocks == 0) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }

    uint64_t end_lba = start_lba + num_blocks;
    if (end_lba < start_lba || end_lba > dev->block_info.total_sectors) {
        return -EINVAL;
    }

    uint64_t byte_offset = start_lba * (uint64_t)dev->block_info.sector_size;
    size_t byte_count = (size_t)num_blocks * dev->block_info.sector_size;
    size_t written_bytes = 0;

    int err = device_write(dev, byte_offset, buf, byte_count, &written_bytes);
    if (err != EOK) {
        return err;
    }
    if (written_bytes != byte_count) {
        return -EIO;
    }

    return EOK;
}

int device_iterate(device_iter_fn callback, void* ctx) {
    if (!callback) {
        return -EINVAL;
    }

    spinlock_acquire(&g_device_lock);

    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        device_t* dev = g_device_table[i];
        if (dev != NULL) {
            bool cont = callback(dev, ctx);
            if (!cont) {
                break;
            }
        }
    }

    spinlock_release(&g_device_lock);
    return EOK;
}

size_t device_count(void) {
    size_t count = 0;
    spinlock_acquire(&g_device_lock);
    for (size_t i = 0; i < DEVICE_MAX_COUNT; i++) {
        if (g_device_table[i] != NULL) {
            count++;
        }
    }
    spinlock_release(&g_device_lock);
    return count;
}
