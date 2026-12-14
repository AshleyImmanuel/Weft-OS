#ifndef ZEFITE_DRIVERS_DEVICE_H
#define ZEFITE_DRIVERS_DEVICE_H

#include "zefite/types.h"
#include "zefite/errno.h"

#define DEVICE_NAME_MAX_LEN 32
#define DEVICE_MAX_COUNT    64

typedef uint32_t device_id_t;
#define DEVICE_ID_INVALID   0

/* Device Class Definitions */
typedef enum device_class {
    DEV_CLASS_UNKNOWN = 0,
    DEV_CLASS_BLOCK   = 1,
    DEV_CLASS_CHAR    = 2,
    DEV_CLASS_NET     = 3,
    DEV_CLASS_INPUT   = 4,
    DEV_CLASS_BUS     = 5,
    DEV_CLASS_DISPLAY = 6
} device_class_t;

/* Device Status Lifecycle */
typedef enum device_status {
    DEV_STATUS_OFFLINE = 0,
    DEV_STATUS_ONLINE  = 1,
    DEV_STATUS_BUSY    = 2,
    DEV_STATUS_ERROR   = 3
} device_status_t;

/* Operational Flags */
#define DEV_FLAG_NONE       0x00000000
#define DEV_FLAG_READONLY   0x00000001
#define DEV_FLAG_REMOVABLE  0x00000002
#define DEV_FLAG_VIRTUAL    0x00000004

/* Block Device Geometry and Properties */
typedef struct block_dev_info {
    uint32_t sector_size;     /* Hardware sector size in bytes (e.g. 512, 4096) */
    uint64_t total_sectors;   /* Total number of addressable sectors */
    uint32_t block_size;      /* Logical block size in bytes (e.g. 4096) */
} block_dev_info_t;

struct device;

/* Standard Device Operations Table */
typedef struct device_ops {
    int (*open)(struct device* dev);
    int (*close)(struct device* dev);
    int (*read)(struct device* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read);
    int (*write)(struct device* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written);
    int (*ioctl)(struct device* dev, uint32_t cmd, void* arg);
    int (*flush)(struct device* dev);
} device_ops_t;

/* Unified Device Descriptor */
typedef struct device {
    device_id_t dev_id;
    device_id_t parent_id; /* ID of parent bus/controller (DEVICE_ID_INVALID if root) */
    char name[DEVICE_NAME_MAX_LEN];
    device_class_t dev_class;
    device_status_t status;
    uint32_t flags;
    uint32_t refcount;
    const device_ops_t* ops;
    void* driver_data;
    block_dev_info_t block_info; /* Meaningful when dev_class == DEV_CLASS_BLOCK */
    void (*destructor)(struct device* dev);
} device_t;

/* Device Subsystem Lifecycle */
int device_subsystem_init(void);

/* Registration and Lookup */
int device_register(device_t* dev);
int device_unregister(device_t* dev);
int device_set_status(device_t* dev, device_status_t new_status);

/* Non-retaining Device Inspection */
device_t* device_lookup_by_id(device_id_t dev_id);
device_t* device_lookup_by_name(const char* name);

/* Reference-Counted Acquisition and Release */
device_t* device_acquire_by_id(device_id_t dev_id);
device_t* device_acquire_by_name(const char* name);
void device_release(device_t* dev);

/* High-Level Checked I/O Wrappers */
int device_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read);
int device_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written);
int device_ioctl(device_t* dev, uint32_t cmd, void* arg);
int device_flush(device_t* dev);

/* Block Device Helper Routines */
int device_read_blocks(device_t* dev, uint64_t start_lba, uint32_t num_blocks, void* buf);
int device_write_blocks(device_t* dev, uint64_t start_lba, uint32_t num_blocks, const void* buf);

/* Device Enumeration */
typedef bool (*device_iter_fn)(device_t* dev, void* ctx);
int device_iterate(device_iter_fn callback, void* ctx);
size_t device_count(void);

/* Policy & Write Guard Hooks (decoupled from live_policy linkage) */
typedef void (*device_register_policy_fn)(device_t* dev);
typedef int (*device_write_guard_fn)(const device_t* dev);
void device_set_policy_hooks(device_register_policy_fn reg_hook,
                             device_register_policy_fn unreg_hook,
                             device_write_guard_fn write_hook);

#endif /* ZEFITE_DRIVERS_DEVICE_H */
