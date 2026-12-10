#include "zefite/drivers/part.h"
#include "zefite/devmgr.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

static part_device_t g_part_devices[PART_MAX_DEVICES];
static size_t g_part_device_count = 0;

static int part_dev_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    *bytes_read = 0;
    part_device_t* part = (part_device_t*)dev;
    if (!part->is_valid || !part->parent) {
        return -ENODEV;
    }

    uint32_t sector_sz = dev->block_info.sector_size;
    uint64_t total_bytes = part->sector_count * sector_sz;
    if (offset >= total_bytes) {
        return EOK;
    }
    if (count > total_bytes - offset) {
        count = (size_t)(total_bytes - offset);
    }

    uint64_t parent_offset = (part->start_lba * sector_sz) + offset;
    return device_read(part->parent, parent_offset, buf, count, bytes_read);
}

static int part_dev_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    *bytes_written = 0;
    part_device_t* part = (part_device_t*)dev;
    if (!part->is_valid || !part->parent) {
        return -ENODEV;
    }
    if (dev->flags & DEV_FLAG_READONLY) {
        return -EROFS;
    }

    uint32_t sector_sz = dev->block_info.sector_size;
    uint64_t total_bytes = part->sector_count * sector_sz;
    if (offset >= total_bytes || count > total_bytes - offset) {
        return -ENOSPC;
    }

    uint64_t parent_offset = (part->start_lba * sector_sz) + offset;
    return device_write(part->parent, parent_offset, buf, count, bytes_written);
}

static int part_dev_flush(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    part_device_t* part = (part_device_t*)dev;
    if (!part->is_valid || !part->parent) {
        return -ENODEV;
    }
    return device_flush(part->parent);
}

static const device_ops_t g_part_ops = {
    .open = NULL,
    .close = NULL,
    .read = part_dev_read,
    .write = part_dev_write,
    .ioctl = NULL,
    .flush = part_dev_flush
};

void part_subsystem_reset(void) {
    for (size_t i = 0; i < PART_MAX_DEVICES; i++) {
        if (g_part_devices[i].is_valid) {
            device_unregister(&g_part_devices[i].base);
            g_part_devices[i].is_valid = false;
        }
    }
    g_part_device_count = 0;
}

int part_device_create(part_device_t* part_dev, const char* name, device_t* parent,
                       uint64_t start_lba, uint64_t sector_count, uint8_t part_type, uint8_t part_index) {
    if (!part_dev || !name || !parent) {
        return -EINVAL;
    }
    if (parent->dev_class != DEV_CLASS_BLOCK) {
        return -EINVAL;
    }
    uint32_t sector_size = parent->block_info.sector_size;
    uint64_t parent_sectors = parent->block_info.total_sectors;
    if (!sector_size || !sector_count || start_lba >= parent_sectors ||
        sector_count > parent_sectors - start_lba) {
        return -EINVAL;
    }
    /* The parent byte I/O API represents the entire device length in uint64_t. */
    if (parent_sectors > UINT64_MAX / sector_size) return -EOVERFLOW;

    kmemset(part_dev, 0, sizeof(*part_dev));
    part_dev->parent = parent;
    part_dev->start_lba = start_lba;
    part_dev->sector_count = sector_count;
    part_dev->part_type = part_type;
    part_dev->part_index = part_index;
    part_dev->is_valid = true;

    kstrlcpy(part_dev->base.name, name, DEVICE_NAME_MAX_LEN);
    part_dev->base.dev_class = DEV_CLASS_BLOCK;
    part_dev->base.flags = parent->flags;
    part_dev->base.ops = &g_part_ops;
    uint32_t b_size = parent->block_info.block_size ? parent->block_info.block_size : 1024;
    part_dev->base.block_info.sector_size = sector_size;
    part_dev->base.block_info.block_size = b_size;
    part_dev->base.block_info.total_sectors = sector_count;

    int err = device_register(&part_dev->base);
    if (err != EOK) {
        part_dev->is_valid = false;
        return err;
    }

    devmgr_attach_child(parent, &part_dev->base);
    devmgr_dispatch_event(&part_dev->base, DEV_EVENT_REGISTERED);
    return EOK;
}

int mbr_probe_partitions(device_t* disk, size_t* out_partitions_found) {
    if (!disk) {
        return -EINVAL;
    }
    if (disk->dev_class != DEV_CLASS_BLOCK) {
        return -EINVAL;
    }

    uint8_t sector_buf[512];
    size_t bytes_read = 0;
    int err = device_read(disk, 0, sector_buf, sizeof(sector_buf), &bytes_read);
    if (err != EOK || bytes_read != sizeof(sector_buf)) {
        return (err != EOK) ? err : -EIO;
    }

    const mbr_sector_t* mbr = (const mbr_sector_t*)sector_buf;
    err = mbr_validate(mbr);
    if (err != EOK) {
        if (out_partitions_found) {
            *out_partitions_found = 0;
        }
        return EOK; /* Not an error; disk simply does not contain an MBR */
    }

    size_t found = 0;
    for (int i = 0; i < MBR_MAX_PARTITIONS; i++) {
        mbr_partition_entry_t entry;
        if (mbr_get_partition(mbr, i, &entry) != EOK) {
            continue;
        }
        if (entry.type == MBR_PARTITION_TYPE_EMPTY || entry.sector_count == 0) {
            continue;
        }

        if (g_part_device_count >= PART_MAX_DEVICES) {
            break;
        }

        char part_name[DEVICE_NAME_MAX_LEN];
        size_t dlen = kstrlen(disk->name);
        if (dlen + 3 >= DEVICE_NAME_MAX_LEN) {
            continue;
        }
        kstrlcpy(part_name, disk->name, sizeof(part_name));
        part_name[dlen] = (char)('1' + i);
        part_name[dlen + 1] = '\0';

        size_t slot = g_part_device_count;
        int perr = part_device_create(&g_part_devices[slot], part_name, disk,
                                      entry.start_lba, entry.sector_count, entry.type, (uint8_t)(i + 1));
        if (perr == EOK) {
            g_part_device_count++;
            found++;
        }
    }

    if (out_partitions_found) {
        *out_partitions_found = found;
    }
    return EOK;
}
