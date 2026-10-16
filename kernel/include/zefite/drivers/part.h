#ifndef ZEFITE_DRIVERS_PART_H
#define ZEFITE_DRIVERS_PART_H

#include "zefite/device.h"
#include "zefite/mbr.h"

#define PART_MAX_DEVICES 16

/* Partition Block Device Abstraction */
typedef struct part_device {
    device_t base;
    device_t* parent;
    uint64_t start_lba;
    uint64_t sector_count;
    uint8_t part_type;
    uint8_t part_index;
    bool is_valid;
} part_device_t;

/* Initialize and register a partition sub-device */
int part_device_create(part_device_t* part_dev, const char* name, device_t* parent,
                       uint64_t start_lba, uint64_t sector_count, uint8_t part_type, uint8_t part_index);

/* Probe MBR partition table on a block device and register child partition devices */
int mbr_probe_partitions(device_t* disk, size_t* out_partitions_found);

/* Reset partition table device pool (test hygiene) */
void part_subsystem_reset(void);

#endif /* ZEFITE_DRIVERS_PART_H */
