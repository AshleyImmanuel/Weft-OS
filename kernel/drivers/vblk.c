#include "zefite/drivers/vblk.h"
#include "zefite/kstring.h"

static int vblk_open(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int vblk_close(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int vblk_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    vblk_device_t* vdev = (vblk_device_t*)dev;

    if (vdev->fault_mode == VBLK_FAULT_IO_ERROR) {
        return -EIO;
    }

    if (offset >= vdev->buffer_size) {
        *bytes_read = 0;
        return EOK;
    }

    size_t avail = vdev->buffer_size - (size_t)offset;
    size_t to_read = (count < avail) ? count : avail;

    kmemcpy(buf, vdev->backing_buffer + offset, to_read);

    if (vdev->fault_mode == VBLK_FAULT_CORRUPT && to_read > 0) {
        /* Invert first byte to simulate medium corruption */
        ((uint8_t*)buf)[0] ^= 0xFF;
    }

    *bytes_read = to_read;
    return EOK;
}

static int vblk_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    vblk_device_t* vdev = (vblk_device_t*)dev;

    if (vdev->fault_mode == VBLK_FAULT_IO_ERROR) {
        return -EIO;
    }
    if (dev->flags & DEV_FLAG_READONLY) {
        return -EROFS;
    }

    if (offset >= vdev->buffer_size || offset + count > vdev->buffer_size) {
        return -ENOSPC;
    }

    kmemcpy(vdev->backing_buffer + offset, buf, count);
    *bytes_written = count;
    return EOK;
}

static int vblk_ioctl(device_t* dev, uint32_t cmd, void* arg) {
    if (!dev) {
        return -EINVAL;
    }
    vblk_device_t* vdev = (vblk_device_t*)dev;

    switch (cmd) {
        case 0x5601: /* Get buffer pointer (internal/testing only) */
            if (arg) {
                *(void**)arg = vdev->backing_buffer;
                return EOK;
            }
            return -EINVAL;
        case 0x5602: /* Get flush count */
            if (arg) {
                *(uint32_t*)arg = vdev->flush_count;
                return EOK;
            }
            return -EINVAL;
        default:
            return -ENOSYS;
    }
}

static int vblk_flush(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
    vblk_device_t* vdev = (vblk_device_t*)dev;
    if (vdev->fault_mode == VBLK_FAULT_IO_ERROR) {
        return -EIO;
    }
    vdev->flush_count++;
    return EOK;
}

static const device_ops_t g_vblk_ops = {
    .open = vblk_open,
    .close = vblk_close,
    .read = vblk_read,
    .write = vblk_write,
    .ioctl = vblk_ioctl,
    .flush = vblk_flush
};

const device_ops_t* vblk_get_ops(void) {
    return &g_vblk_ops;
}

int vblk_device_create(vblk_device_t* vdev, const char* name, void* buffer, size_t size, uint32_t sector_size, uint32_t flags) {
    if (!vdev || !name || !buffer || size == 0 || sector_size == 0) {
        return -EINVAL;
    }

    /* Validate sector size is power of two */
    if ((sector_size & (sector_size - 1)) != 0) {
        return -EINVAL;
    }
    if ((size % sector_size) != 0) {
        return -EINVAL;
    }

    kmemset(vdev, 0, sizeof(*vdev));
    kstrlcpy(vdev->base.name, name, DEVICE_NAME_MAX_LEN);
    vdev->base.dev_class = DEV_CLASS_BLOCK;
    vdev->base.flags = flags | DEV_FLAG_VIRTUAL;
    vdev->base.ops = &g_vblk_ops;
    vdev->base.block_info.sector_size = sector_size;
    vdev->base.block_info.total_sectors = size / sector_size;
    vdev->base.block_info.block_size = sector_size;

    vdev->backing_buffer = (uint8_t*)buffer;
    vdev->buffer_size = size;
    vdev->fault_mode = VBLK_FAULT_NONE;
    vdev->owns_buffer = false;
    vdev->flush_count = 0;

    return device_register(&vdev->base);
}

int vblk_device_destroy(vblk_device_t* vdev) {
    if (!vdev) {
        return -EINVAL;
    }
    return device_unregister(&vdev->base);
}

void vblk_device_set_fault(vblk_device_t* vdev, vblk_fault_mode_t fault) {
    if (vdev) {
        vdev->fault_mode = fault;
    }
}
