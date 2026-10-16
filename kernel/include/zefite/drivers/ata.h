#ifndef ZEFITE_DRIVERS_ATA_H
#define ZEFITE_DRIVERS_ATA_H

#include "zefite/device.h"

#define ATA_SECTOR_SIZE 512

/* ATA Drive Structure */
typedef struct ata_drive {
    device_t base;
    uint16_t io_base;      /* e.g. 0x1F0 */
    uint16_t ctrl_base;    /* e.g. 0x3F6 */
    uint8_t drive_index;   /* 0 = Master, 1 = Slave */
    bool is_present;
    bool is_lba48;
    uint64_t total_sectors;
} ata_drive_t;

/* Initialize ATA subsystem and discover drives on primary and secondary IDE channels */
int ata_subsystem_init(void);

/* Probe and register ATA drive */
int ata_probe_drive(uint16_t io_base, uint16_t ctrl_base, uint8_t drive_index, ata_drive_t* out_drive, const char* dev_name);

#if defined(ZEFITE_HOST_TEST)
void ata_set_mock_buffer(uint8_t drive_index, void* buf, size_t size);
#endif

#endif /* ZEFITE_DRIVERS_ATA_H */
