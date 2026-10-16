#ifndef ZEFITE_DRIVERS_VBLK_H
#define ZEFITE_DRIVERS_VBLK_H

#include "zefite/device.h"

typedef enum vblk_fault_mode {
    VBLK_FAULT_NONE         = 0,
    VBLK_FAULT_IO_ERROR     = 1, /* All reads, writes, and flushes fail with -EIO */
    VBLK_FAULT_CORRUPT      = 2, /* Mutates read buffer data */
    VBLK_FAULT_READ_ERROR   = 3, /* Reads fail with -EIO */
    VBLK_FAULT_WRITE_ERROR  = 4, /* Writes fail with -EIO */
    VBLK_FAULT_FLUSH_ERROR  = 5, /* Flushes fail with -EIO */
    VBLK_FAULT_BAD_SECTOR   = 6, /* Specific LBA ranges fail with -EIO */
    VBLK_FAULT_TRANSIENT    = 7  /* Fails countdown times, then succeeds */
} vblk_fault_mode_t;

/* Virtual Block Device IOCTL Commands */
#define VBLK_IOCTL_GET_BUFFER_PTR   0x5601
#define VBLK_IOCTL_GET_FLUSH_COUNT  0x5602
#define VBLK_IOCTL_SET_FAULT_MODE   0x5603
#define VBLK_IOCTL_SET_BAD_SECTORS  0x5604
#define VBLK_IOCTL_GET_FAILED_OPS   0x5605

typedef struct vblk_device {
    device_t base;               /* Base device abstraction */
    uint8_t* backing_buffer;     /* In-memory disk image */
    size_t buffer_size;          /* Total size in bytes */
    vblk_fault_mode_t fault_mode;/* Simulated hardware fault injection */
    bool owns_buffer;            /* Whether the driver owns the backing buffer */
    uint32_t flush_count;        /* Flush invocation telemetry */
    uint64_t bad_lba_start;      /* Start LBA of simulated bad sector range */
    uint64_t bad_lba_count;      /* Count of sectors in bad sector range */
    uint32_t fail_countdown;     /* Count of operations to fail before healing */
    uint32_t ops_failed_count;   /* Count of operations rejected by fault injection */
} vblk_device_t;

/* Initialize and register a virtual block device */
int vblk_device_create(vblk_device_t* vdev, const char* name, void* buffer, size_t size, uint32_t sector_size, uint32_t flags);

/* Unregister and clean up virtual block device */
int vblk_device_destroy(vblk_device_t* vdev);

/* Configure fault injection */
void vblk_device_set_fault(vblk_device_t* vdev, vblk_fault_mode_t fault);
void vblk_device_set_bad_sectors(vblk_device_t* vdev, uint64_t start_lba, uint64_t count);
void vblk_device_set_transient_fault(vblk_device_t* vdev, vblk_fault_mode_t mode, uint32_t countdown);

/* Retrieve standard virtual block operations table */
const device_ops_t* vblk_get_ops(void);

#endif /* ZEFITE_DRIVERS_VBLK_H */
