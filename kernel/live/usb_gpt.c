#include "zefite/live/usb_gpt.h"
#include "zefite/lib/kstring.h"

uint32_t gpt_crc32(const void *data, size_t len) {
    if (!data && len > 0) {
        return 0;
    }
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)bytes[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void gpt_guid_esp(gpt_guid_t *out) {
    if (!out) return;
    /* C12A7328-F81F-11D2-BA4B-00A0C93EC93B */
    out->data1 = 0xC12A7328U;
    out->data2 = 0xF81FU;
    out->data3 = 0x11D2U;
    out->data4[0] = 0xBA;
    out->data4[1] = 0x4B;
    out->data4[2] = 0x00;
    out->data4[3] = 0xA0;
    out->data4[4] = 0xC9;
    out->data4[5] = 0x3E;
    out->data4[6] = 0xC9;
    out->data4[7] = 0x3B;
}

void gpt_guid_linux_data(gpt_guid_t *out) {
    if (!out) return;
    /* 0FC63DAF-8483-4772-8E79-3D69D8477DE4 */
    out->data1 = 0x0FC63DAFU;
    out->data2 = 0x8483U;
    out->data3 = 0x4772U;
    out->data4[0] = 0x8E;
    out->data4[1] = 0x79;
    out->data4[2] = 0x3D;
    out->data4[3] = 0x69;
    out->data4[4] = 0xD8;
    out->data4[5] = 0x47;
    out->data4[6] = 0x7D;
    out->data4[7] = 0xE4;
}

void gpt_guid_make_deterministic(gpt_guid_t *out, uint32_t seed_tag) {
    if (!out) return;
    out->data1 = 0x5A454600U ^ seed_tag;
    out->data2 = 0x4C49U;
    out->data3 = 0x4000U | (uint16_t)(seed_tag & 0x0FFFU); /* Version 4 bit pattern */
    out->data4[0] = 0x80U | (uint8_t)((seed_tag >> 8) & 0x3FU);
    out->data4[1] = (uint8_t)(seed_tag & 0xFFU);
    out->data4[2] = 'Z';
    out->data4[3] = 'E';
    out->data4[4] = 'F';
    out->data4[5] = 'I';
    out->data4[6] = 'T';
    out->data4[7] = 'E';
}

bool gpt_guid_equal(const gpt_guid_t *a, const gpt_guid_t *b) {
    if (!a || !b) return false;
    return kmemcmp(a, b, sizeof(gpt_guid_t)) == 0;
}

bool gpt_guid_is_zero(const gpt_guid_t *g) {
    if (!g) return true;
    const uint8_t *p = (const uint8_t *)g;
    for (size_t i = 0; i < sizeof(gpt_guid_t); i++) {
        if (p[i] != 0) return false;
    }
    return true;
}

static void gpt_write_utf16_name(gpt_entry_t *ent, const char *ascii) {
    uint16_t buf[36];
    kmemset(buf, 0, sizeof(buf));
    if (ascii) {
        size_t len = kstrlen(ascii);
        if (len > 35U) {
            len = 35U;
        }
        for (size_t i = 0; i < len; i++) {
            buf[i] = (uint16_t)(uint8_t)ascii[i];
        }
    }
    kmemcpy(ent->name, buf, sizeof(buf));
}

static uint32_t gpt_compute_header_crc(const gpt_header_t *hdr) {
    gpt_header_t copy;
    kmemcpy(&copy, hdr, sizeof(copy));
    copy.header_crc32 = 0;
    return gpt_crc32(&copy, GPT_HEADER_SIZE);
}

static int gpt_validate_header_block(const uint8_t *disk_buf, uint64_t total_sectors,
                                     uint64_t expected_lba, uint64_t expected_alt_lba,
                                     uint64_t expected_array_lba, gpt_header_t *out_hdr) {
    if (expected_lba >= total_sectors || expected_array_lba + GPT_ARRAY_SECTORS > total_sectors) {
        return -EINVAL;
    }

    gpt_header_t hdr;
    kmemcpy(&hdr, disk_buf + (expected_lba * GPT_SECTOR_SIZE), sizeof(hdr));

    if (hdr.signature != GPT_SIGNATURE_MAGIC || hdr.revision != GPT_REVISION_1_0) {
        return -EBADMSG;
    }
    if (hdr.header_size != GPT_HEADER_SIZE || hdr.sizeof_partition_entry != GPT_ENTRY_SIZE) {
        return -EBADMSG;
    }
    if (hdr.num_partition_entries == 0 || hdr.num_partition_entries > GPT_MAX_ENTRIES) {
        return -EBADMSG;
    }
    if (hdr.my_lba != expected_lba || hdr.alternate_lba != expected_alt_lba) {
        return -EBADMSG;
    }
    if (hdr.partition_entry_lba != expected_array_lba) {
        return -EBADMSG;
    }
    if (hdr.first_usable_lba < GPT_FIRST_USABLE_LBA ||
        hdr.last_usable_lba >= total_sectors - (GPT_ARRAY_SECTORS + 1ULL) ||
        hdr.first_usable_lba > hdr.last_usable_lba) {
        return -EBADMSG;
    }

    uint32_t calc_hdr_crc = gpt_compute_header_crc(&hdr);
    if (calc_hdr_crc != hdr.header_crc32) {
        return -EBADMSG;
    }

    size_t array_bytes = (size_t)hdr.num_partition_entries * hdr.sizeof_partition_entry;
    const uint8_t *arr = disk_buf + (expected_array_lba * GPT_SECTOR_SIZE);
    uint32_t calc_arr_crc = gpt_crc32(arr, array_bytes);
    if (calc_arr_crc != hdr.partition_entry_array_crc32) {
        return -EBADMSG;
    }

    if (out_hdr) {
        *out_hdr = hdr;
    }
    return EOK;
}

int gpt_format_live_layout(uint8_t *disk_buf, size_t disk_bytes,
                           uint64_t esp_sectors, bool deterministic,
                           gpt_layout_info_t *out_info) {
    if (!disk_buf || (disk_bytes % GPT_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }

    uint64_t total_sectors = disk_bytes / GPT_SECTOR_SIZE;
    if (total_sectors < GPT_ALIGN_LBA + esp_sectors + 2048ULL + GPT_ARRAY_SECTORS + 1ULL) {
        return -ENOSPC;
    }
    if (esp_sectors < 4096ULL) {
        return -EINVAL;
    }

    uint64_t first_usable = GPT_FIRST_USABLE_LBA;
    uint64_t last_usable = total_sectors - (GPT_ARRAY_SECTORS + 2ULL);
    uint64_t esp_start = GPT_ALIGN_LBA;
    uint64_t esp_end = esp_start + esp_sectors - 1ULL;
    uint64_t root_start = esp_end + 1ULL;
    uint64_t root_end = last_usable;

    if (root_end <= root_start || (root_end - root_start + 1ULL) < 2048ULL) {
        return -ENOSPC;
    }

    /* Protective MBR at LBA 0 */
    mbr_sector_t pmbr;
    int err = mbr_init(&pmbr);
    if (err != EOK) {
        return err;
    }
    uint32_t pmbr_sectors = (total_sectors - 1ULL > 0xFFFFFFFFULL)
                            ? 0xFFFFFFFFU
                            : (uint32_t)(total_sectors - 1ULL);
    err = mbr_set_partition(&pmbr, 0, MBR_PARTITION_STATUS_INACTIVE,
                            GPT_PROTECTIVE_MBR_TYPE, 1U, pmbr_sectors);
    if (err != EOK) {
        return err;
    }
    kmemcpy(disk_buf, &pmbr, sizeof(pmbr));

    /* Build GPT Partition Entries Array */
    uint8_t array_buf[GPT_MAX_ENTRIES * GPT_ENTRY_SIZE];
    kmemset(array_buf, 0, sizeof(array_buf));

    gpt_entry_t e0;
    kmemset(&e0, 0, sizeof(e0));
    gpt_guid_esp(&e0.type_guid);
    gpt_guid_make_deterministic(&e0.unique_guid, deterministic ? 0x1001U : 0x2001U);
    e0.starting_lba = esp_start;
    e0.ending_lba = esp_end;
    e0.attributes = 0;
    gpt_write_utf16_name(&e0, "ZEFITE_ESP");
    kmemcpy(array_buf, &e0, sizeof(e0));

    gpt_entry_t e1;
    kmemset(&e1, 0, sizeof(e1));
    gpt_guid_linux_data(&e1.type_guid);
    gpt_guid_make_deterministic(&e1.unique_guid, deterministic ? 0x1002U : 0x2002U);
    e1.starting_lba = root_start;
    e1.ending_lba = root_end;
    e1.attributes = 0;
    gpt_write_utf16_name(&e1, "ZEFITE_LIVE");
    kmemcpy(array_buf + GPT_ENTRY_SIZE, &e1, sizeof(e1));

    uint32_t array_crc = gpt_crc32(array_buf, sizeof(array_buf));

    gpt_guid_t disk_guid;
    gpt_guid_make_deterministic(&disk_guid, deterministic ? 0x5A460001U : 0x5A460099U);

    /* Primary GPT Header (LBA 1) + Array (LBA 2..33) */
    gpt_header_t primary;
    kmemset(&primary, 0, sizeof(primary));
    primary.signature = GPT_SIGNATURE_MAGIC;
    primary.revision = GPT_REVISION_1_0;
    primary.header_size = GPT_HEADER_SIZE;
    primary.my_lba = 1ULL;
    primary.alternate_lba = total_sectors - 1ULL;
    primary.first_usable_lba = first_usable;
    primary.last_usable_lba = last_usable;
    primary.disk_guid = disk_guid;
    primary.partition_entry_lba = 2ULL;
    primary.num_partition_entries = GPT_MAX_ENTRIES;
    primary.sizeof_partition_entry = GPT_ENTRY_SIZE;
    primary.partition_entry_array_crc32 = array_crc;
    primary.header_crc32 = gpt_compute_header_crc(&primary);

    kmemset(disk_buf + GPT_SECTOR_SIZE, 0, GPT_SECTOR_SIZE);
    kmemcpy(disk_buf + GPT_SECTOR_SIZE, &primary, sizeof(primary));
    kmemcpy(disk_buf + (2ULL * GPT_SECTOR_SIZE), array_buf, sizeof(array_buf));

    /* Backup GPT Array (N-33..N-2) + Header (N-1) */
    uint64_t backup_arr_lba = total_sectors - (GPT_ARRAY_SECTORS + 1ULL);
    uint64_t backup_hdr_lba = total_sectors - 1ULL;

    gpt_header_t backup = primary;
    backup.my_lba = backup_hdr_lba;
    backup.alternate_lba = 1ULL;
    backup.partition_entry_lba = backup_arr_lba;
    backup.header_crc32 = gpt_compute_header_crc(&backup);

    kmemcpy(disk_buf + (backup_arr_lba * GPT_SECTOR_SIZE), array_buf, sizeof(array_buf));
    kmemset(disk_buf + (backup_hdr_lba * GPT_SECTOR_SIZE), 0, GPT_SECTOR_SIZE);
    kmemcpy(disk_buf + (backup_hdr_lba * GPT_SECTOR_SIZE), &backup, sizeof(backup));

    if (out_info) {
        kmemset(out_info, 0, sizeof(*out_info));
        out_info->total_sectors = total_sectors;
        out_info->esp_start_lba = esp_start;
        out_info->esp_sector_count = esp_sectors;
        out_info->root_start_lba = root_start;
        out_info->root_sector_count = root_end - root_start + 1ULL;
        out_info->primary_valid = true;
        out_info->backup_valid = true;
        out_info->disk_guid = disk_guid;
    }

    return EOK;
}

static int gpt_extract_partitions(const uint8_t *disk_buf, uint64_t array_lba,
                                  const gpt_header_t *hdr, gpt_layout_info_t *info) {
    gpt_guid_t esp_type;
    gpt_guid_t root_type;
    gpt_guid_esp(&esp_type);
    gpt_guid_linux_data(&root_type);

    bool found_esp = false;
    bool found_root = false;

    const uint8_t *arr = disk_buf + (array_lba * GPT_SECTOR_SIZE);
    for (uint32_t i = 0; i < hdr->num_partition_entries; i++) {
        gpt_entry_t ent;
        kmemcpy(&ent, arr + ((size_t)i * GPT_ENTRY_SIZE), sizeof(ent));
        if (gpt_guid_is_zero(&ent.type_guid)) {
            continue;
        }
        if (ent.starting_lba < hdr->first_usable_lba ||
            ent.ending_lba > hdr->last_usable_lba ||
            ent.ending_lba < ent.starting_lba) {
            return -EBADMSG;
        }
        if (gpt_guid_equal(&ent.type_guid, &esp_type) && !found_esp) {
            info->esp_start_lba = ent.starting_lba;
            info->esp_sector_count = ent.ending_lba - ent.starting_lba + 1ULL;
            found_esp = true;
        } else if (gpt_guid_equal(&ent.type_guid, &root_type) && !found_root) {
            info->root_start_lba = ent.starting_lba;
            info->root_sector_count = ent.ending_lba - ent.starting_lba + 1ULL;
            found_root = true;
        }
    }

    if (!found_esp || !found_root) {
        return -ENOENT;
    }
    /* Ensure ESP and Live Root do not overlap */
    uint64_t esp_end = info->esp_start_lba + info->esp_sector_count - 1ULL;
    uint64_t root_end = info->root_start_lba + info->root_sector_count - 1ULL;
    if (!(esp_end < info->root_start_lba || root_end < info->esp_start_lba)) {
        return -EBADMSG;
    }

    return EOK;
}

int gpt_validate_image(const uint8_t *disk_buf, size_t disk_bytes,
                       gpt_layout_info_t *out_info) {
    if (!disk_buf || (disk_bytes % GPT_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }

    uint64_t total_sectors = disk_bytes / GPT_SECTOR_SIZE;
    if (total_sectors < GPT_FIRST_USABLE_LBA + GPT_ARRAY_SECTORS + 4ULL) {
        return -EINVAL;
    }

    gpt_layout_info_t info;
    kmemset(&info, 0, sizeof(info));
    info.total_sectors = total_sectors;

    /* Check Protective MBR */
    mbr_sector_t pmbr;
    kmemcpy(&pmbr, disk_buf, sizeof(pmbr));
    if (mbr_validate(&pmbr) != EOK) {
        if (out_info) *out_info = info;
        return -EBADMSG;
    }
    mbr_partition_entry_t p0;
    if (mbr_get_partition(&pmbr, 0, &p0) != EOK || p0.type != GPT_PROTECTIVE_MBR_TYPE) {
        if (out_info) *out_info = info;
        return -EBADMSG;
    }

    gpt_header_t primary_hdr;
    gpt_header_t backup_hdr;
    uint64_t backup_hdr_lba = total_sectors - 1ULL;
    uint64_t backup_arr_lba = total_sectors - (GPT_ARRAY_SECTORS + 1ULL);

    int pri_err = gpt_validate_header_block(disk_buf, total_sectors, 1ULL,
                                            backup_hdr_lba, 2ULL, &primary_hdr);
    int bak_err = gpt_validate_header_block(disk_buf, total_sectors, backup_hdr_lba,
                                            1ULL, backup_arr_lba, &backup_hdr);

    info.primary_valid = (pri_err == EOK);
    info.backup_valid = (bak_err == EOK);

    if (pri_err != EOK) {
        if (bak_err == EOK) {
            info.disk_guid = backup_hdr.disk_guid;
            (void)gpt_extract_partitions(disk_buf, backup_arr_lba, &backup_hdr, &info);
        }
        if (out_info) *out_info = info;
        return pri_err;
    }

    if (bak_err != EOK) {
        info.disk_guid = primary_hdr.disk_guid;
        (void)gpt_extract_partitions(disk_buf, 2ULL, &primary_hdr, &info);
        if (out_info) *out_info = info;
        return bak_err;
    }

    /* Ensure Primary and Backup GPTs describe the exact same disk & partition array */
    if (!gpt_guid_equal(&primary_hdr.disk_guid, &backup_hdr.disk_guid) ||
        primary_hdr.partition_entry_array_crc32 != backup_hdr.partition_entry_array_crc32) {
        if (out_info) *out_info = info;
        return -EBADMSG;
    }

    info.disk_guid = primary_hdr.disk_guid;
    int part_err = gpt_extract_partitions(disk_buf, 2ULL, &primary_hdr, &info);
    if (out_info) {
        *out_info = info;
    }
    return part_err;
}

int gpt_recover_primary_from_backup(uint8_t *disk_buf, size_t disk_bytes) {
    if (!disk_buf || (disk_bytes % GPT_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }

    uint64_t total_sectors = disk_bytes / GPT_SECTOR_SIZE;
    if (total_sectors < GPT_FIRST_USABLE_LBA + GPT_ARRAY_SECTORS + 4ULL) {
        return -EINVAL;
    }

    uint64_t backup_hdr_lba = total_sectors - 1ULL;
    uint64_t backup_arr_lba = total_sectors - (GPT_ARRAY_SECTORS + 1ULL);

    gpt_header_t backup_hdr;
    int bak_err = gpt_validate_header_block(disk_buf, total_sectors, backup_hdr_lba,
                                            1ULL, backup_arr_lba, &backup_hdr);
    if (bak_err != EOK) {
        return bak_err;
    }

    /* Restore Protective MBR if damaged */
    mbr_sector_t pmbr;
    mbr_init(&pmbr);
    uint32_t pmbr_sectors = (total_sectors - 1ULL > 0xFFFFFFFFULL)
                            ? 0xFFFFFFFFU
                            : (uint32_t)(total_sectors - 1ULL);
    mbr_set_partition(&pmbr, 0, MBR_PARTITION_STATUS_INACTIVE,
                      GPT_PROTECTIVE_MBR_TYPE, 1U, pmbr_sectors);
    kmemcpy(disk_buf, &pmbr, sizeof(pmbr));

    /* Copy Backup Partition Array -> Primary Partition Array (LBA 2..33) */
    size_t arr_bytes = (size_t)backup_hdr.num_partition_entries * GPT_ENTRY_SIZE;
    kmemcpy(disk_buf + (2ULL * GPT_SECTOR_SIZE),
            disk_buf + (backup_arr_lba * GPT_SECTOR_SIZE),
            arr_bytes);

    /* Rebuild Primary Header at LBA 1 */
    gpt_header_t primary_hdr = backup_hdr;
    primary_hdr.my_lba = 1ULL;
    primary_hdr.alternate_lba = backup_hdr_lba;
    primary_hdr.partition_entry_lba = 2ULL;
    primary_hdr.header_crc32 = gpt_compute_header_crc(&primary_hdr);

    kmemset(disk_buf + GPT_SECTOR_SIZE, 0, GPT_SECTOR_SIZE);
    kmemcpy(disk_buf + GPT_SECTOR_SIZE, &primary_hdr, sizeof(primary_hdr));

    return EOK;
}
