#include "zefite/mbr.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

int mbr_init(mbr_sector_t* mbr) {
    if (!mbr) {
        return -EINVAL;
    }
    kmemset(mbr, 0, sizeof(*mbr));
    mbr->signature = MBR_BOOT_SIGNATURE;
    return EOK;
}

int mbr_set_partition(mbr_sector_t* mbr, int index, uint8_t status, uint8_t type, uint32_t start_lba, uint32_t sector_count) {
    if (!mbr || index < 0 || index >= MBR_MAX_PARTITIONS) {
        return -EINVAL;
    }
    if (start_lba == 0 || sector_count == 0) {
        return -EINVAL;
    }

    mbr_partition_entry_t* p = &mbr->partitions[index];
    p->status = status;
    p->type = type;
    p->start_lba = start_lba;
    p->sector_count = sector_count;

    /* Populate standard LBA-extension CHS addresses (0xFE, 0xFF, 0xFF) */
    p->start_chs[0] = 0x00;
    p->start_chs[1] = 0x02;
    p->start_chs[2] = 0x00;
    p->end_chs[0] = 0xFE;
    p->end_chs[1] = 0xFF;
    p->end_chs[2] = 0xFF;

    return EOK;
}

int mbr_get_partition(const mbr_sector_t* mbr, int index, mbr_partition_entry_t* out_entry) {
    if (!mbr || !out_entry || index < 0 || index >= MBR_MAX_PARTITIONS) {
        return -EINVAL;
    }
    *out_entry = mbr->partitions[index];
    return EOK;
}

int mbr_validate(const mbr_sector_t* mbr) {
    if (!mbr) {
        return -EINVAL;
    }
    if (mbr->signature != MBR_BOOT_SIGNATURE) {
        return -EINVAL;
    }

    /* Verify each non-empty partition has valid LBA offset and count */
    for (int i = 0; i < MBR_MAX_PARTITIONS; i++) {
        const mbr_partition_entry_t* p = &mbr->partitions[i];
        if (p->type == MBR_PARTITION_TYPE_EMPTY) {
            continue;
        }
        if (p->start_lba == 0 || p->sector_count == 0) {
            return -EINVAL; /* Partition cannot overlap MBR sector 0 or have zero size */
        }
        if ((uint64_t)p->start_lba + p->sector_count > 0xFFFFFFFFULL) {
            return -EFBIG; /* 32-bit LBA overflow */
        }
    }

    return EOK;
}
