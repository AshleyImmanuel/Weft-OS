#ifndef ZEFITE_DRIVERS_VBLK_H
#define ZEFITE_DRIVERS_VBLK_H

#include "zefite/device.h"

typedef enum vblk_fault_mode {
    VBLK_FAULT_NONE       = 0,
    VBLK_FAULT_IO_ERROR   = 1,
    VBLK_FAULT_CORRUPT    = 2
} vblk_fault_mode_t;

typedef struct vblk_device {
    device_t base;               /* Base device abstraction */
    uint8_t* backing_buffer;     /* In-memory disk image */
    size_t buffer_size;          /* Total size in bytes */
    vblk_fault_mode_t fault_mode;/* Simulated hardware fault injection */
    bool owns_buffer;            /* Whether the driver owns the backing buffer */
    uint32_t flush_count;        /* Flush invocation telemetry */
} vblk_device_t;

/* Initialize and register a virtual block device */
int vblk_device_create(vblk_device_t* vdev, const char* name, void* buffer, size_t size, uint32_t sector_size, uint32_t flags);

/* Unregister and clean up virtual block device */
int vblk_device_destroy(vblk_device_t* vdev);

/* Configure fault injection */
void vblk_device_set_fault(vblk_device_t* vdev, vblk_fault_mode_t fault);

/* Retrieve standard virtual block operations table */
const device_ops_t* vblk_get_ops(void);

#endif /* ZEFITE_DRIVERS_VBLK_H */
