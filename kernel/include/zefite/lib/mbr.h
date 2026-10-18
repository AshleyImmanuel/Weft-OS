#ifndef ZEFITE_LIB_MBR_H
#define ZEFITE_LIB_MBR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MBR_BOOT_SIGNATURE               0xAA55
#define MBR_MAX_PARTITIONS               4
#define MBR_PARTITION_TYPE_EMPTY         0x00
#define MBR_PARTITION_TYPE_EXT2          0x83
#define MBR_PARTITION_TYPE_EFI           0xEF
#define MBR_PARTITION_STATUS_BOOTABLE    0x80
#define MBR_PARTITION_STATUS_INACTIVE    0x00
#define MBR_DEFAULT_PARTITION_START_LBA  2048

/* 16-byte MBR Partition Table Entry */
typedef struct __attribute__((packed)) mbr_partition_entry {
    uint8_t  status;          /* 0x80 = bootable, 0x00 = inactive */
    uint8_t  start_chs[3];    /* Legacy starting Cylinder-Head-Sector */
    uint8_t  type;            /* Partition type code (0x83 = Linux/ext2) */
    uint8_t  end_chs[3];      /* Legacy ending Cylinder-Head-Sector */
    uint32_t start_lba;       /* Starting LBA sector (little endian) */
    uint32_t sector_count;    /* Total sector count (little endian) */
} mbr_partition_entry_t;

/* 512-byte Master Boot Record Sector */
typedef struct __attribute__((packed)) mbr_sector {
    uint8_t  bootstrap[446];                               /* Bootstrap machine code area */
    mbr_partition_entry_t partitions[MBR_MAX_PARTITIONS];  /* 4 Primary partition entries */
    uint16_t signature;                                    /* Boot signature 0xAA55 */
} mbr_sector_t;

_Static_assert(sizeof(mbr_partition_entry_t) == 16, "mbr_partition_entry_t must be exactly 16 bytes");
_Static_assert(sizeof(mbr_sector_t) == 512, "mbr_sector_t must be exactly 512 bytes");

/* Initialize an empty MBR sector with zeroed bootstrap and valid signature */
int mbr_init(mbr_sector_t* mbr);

/* Configure a primary partition table entry */
int mbr_set_partition(mbr_sector_t* mbr, int index, uint8_t status, uint8_t type, uint32_t start_lba, uint32_t sector_count);

/* Retrieve a partition table entry */
int mbr_get_partition(const mbr_sector_t* mbr, int index, mbr_partition_entry_t* out_entry);

/* Validate MBR signature and partition alignment rules */
int mbr_validate(const mbr_sector_t* mbr);

#endif /* ZEFITE_LIB_MBR_H */
