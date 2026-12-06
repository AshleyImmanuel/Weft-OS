#include "zefite/installer/disk_inventory.h"
#include "zefite/kstring.h"

typedef struct mem_ro_ctx {
    const uint8_t *buf;
    size_t         bytes;
    uint32_t       sector_size;
} mem_ro_ctx_t;

static int mem_ro_read(void *ctx, uint64_t lba, uint32_t sector_count, void *out_buf) {
    const mem_ro_ctx_t *m = (const mem_ro_ctx_t *)ctx;
    if (!m || !m->buf || !out_buf || sector_count == 0U) {
        return -EINVAL;
    }
    if (lba > (uint64_t)(m->bytes / m->sector_size)) {
        return -EIO;
    }
    uint64_t offset = lba * (uint64_t)m->sector_size;
    uint64_t read_len = (uint64_t)sector_count * (uint64_t)m->sector_size;
    if (offset > m->bytes || read_len > (uint64_t)m->bytes - offset) {
        return -EIO;
    }
    kmemcpy(out_buf, m->buf + offset, (size_t)read_len);
    return EOK;
}

uint32_t installer_crc32_update(uint32_t crc, const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t c = crc ^ 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        c ^= (uint32_t)bytes[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(c & 1U);
            c = (c >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return c ^ 0xFFFFFFFFU;
}

uint32_t installer_crc32(const void *data, size_t len) {
    return installer_crc32_update(0U, data, len);
}

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void feed_u32_le(sha256_ctx_t *ctx, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFU),
        (uint8_t)((v >> 8) & 0xFFU),
        (uint8_t)((v >> 16) & 0xFFU),
        (uint8_t)((v >> 24) & 0xFFU)
    };
    sha256_update(ctx, le, sizeof(le));
}

static void feed_u64_le(sha256_ctx_t *ctx, uint64_t v) {
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)((v >> (i * 8)) & 0xFFULL);
    }
    sha256_update(ctx, le, sizeof(le));
}

static bool guid_is_zero(const uint8_t guid[16]) {
    for (size_t i = 0; i < 16; i++) {
        if (guid[i] != 0U) {
            return false;
        }
    }
    return true;
}

static bool guid_equal(const uint8_t a[16], const uint8_t b[16]) {
    return kmemcmp(a, b, 16) == 0;
}

static void set_hazard(installer_disk_inventory_t *inv, uint32_t flag, const char *reason) {
    inv->hazard_flags |= flag;
    inv->ambiguous = true;
    inv->safe_to_target = false;
    if (inv->hazard_reason[0] == '\0' && reason) {
        kstrlcpy(inv->hazard_reason, reason, sizeof(inv->hazard_reason));
    }
}

static void extract_utf16_label(const installer_gpt_entry_t *ge, char *out, size_t out_cap) {
    size_t j = 0;
    if (!ge || !out || out_cap == 0U) {
        return;
    }
    for (size_t i = 0; i < 36U && j + 1U < out_cap; i++) {
        uint16_t ch = ge->name_utf16[i];
        if (ch == 0U) {
            break;
        }
        if (ch >= 0x20U && ch <= 0x7EU) {
            out[j++] = (char)ch;
        } else {
            out[j++] = '?';
        }
    }
    out[j] = '\0';
}

/* Detect encryption containers or basic filesystem hints at a partition/disk start */
static void probe_sector_magic(installer_ro_read_fn read_fn,
                               void *ctx,
                               uint64_t base_lba,
                               uint64_t sector_count,
                               uint32_t sector_size,
                               bool *out_encrypted,
                               char *out_hint,
                               size_t hint_cap) {
    uint8_t sec[INSTALLER_SECTOR_SIZE];
    *out_encrypted = false;
    kstrlcpy(out_hint, "unformatted", hint_cap);

    if (read_fn(ctx, base_lba, 1U, sec) != EOK) {
        kstrlcpy(out_hint, "unreadable", hint_cap);
        return;
    }

    /* LUKS1/LUKS2 header magic: "LUKS\xBA\xBE" */
    if (sec[0] == 'L' && sec[1] == 'U' && sec[2] == 'K' && sec[3] == 'S' &&
        sec[4] == 0xBAU && sec[5] == 0xBEU) {
        *out_encrypted = true;
        kstrlcpy(out_hint, "LUKS", hint_cap);
        return;
    }

    /* BitLocker FVE header magic: "-FVE-FS-" at offset 3 */
    if (kmemcmp(&sec[3], "-FVE-FS-", 8) == 0) {
        *out_encrypted = true;
        kstrlcpy(out_hint, "BitLocker", hint_cap);
        return;
    }

    /* NTFS OEM ID */
    if (kmemcmp(&sec[3], "NTFS    ", 8) == 0) {
        kstrlcpy(out_hint, "NTFS", hint_cap);
        return;
    }

    /* FAT32 / FAT16 / FAT12 signatures */
    if (kmemcmp(&sec[82], "FAT32   ", 8) == 0) {
        kstrlcpy(out_hint, "FAT32", hint_cap);
        return;
    }
    if (kmemcmp(&sec[54], "FAT16   ", 8) == 0 || kmemcmp(&sec[54], "FAT12   ", 8) == 0) {
        kstrlcpy(out_hint, "FAT", hint_cap);
        return;
    }

    /* LVM2 physical volume label at sector +1 */
    if (sector_count >= 2ULL && read_fn(ctx, base_lba + 1ULL, 1U, sec) == EOK) {
        if (kmemcmp(sec, "LABELONE", 8) == 0) {
            *out_encrypted = true;
            kstrlcpy(out_hint, "LVM2", hint_cap);
            return;
        }
    }

    /* Ext2/3/4 superblock magic 0xEF53 at byte offset 1024 (LBA + 2, offset 56) */
    if (sector_count >= 3ULL && sector_size == INSTALLER_SECTOR_SIZE &&
        read_fn(ctx, base_lba + 2ULL, 1U, sec) == EOK) {
        if (read_le16(&sec[56]) == 0xEF53U) {
            kstrlcpy(out_hint, "ext2", hint_cap);
            return;
        }
    }
}

static bool buffer_all_zero(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] != 0U) {
            return false;
        }
    }
    return true;
}

static void sort_partitions_by_lba(installer_partition_info_t *parts, uint32_t count) {
    for (uint32_t i = 1; i < count; i++) {
        installer_partition_info_t key = parts[i];
        uint32_t j = i;
        while (j > 0U && parts[j - 1U].start_lba > key.start_lba) {
            parts[j] = parts[j - 1U];
            j--;
        }
        parts[j] = key;
    }
}

static void compute_free_extents(installer_disk_inventory_t *inv) {
    uint64_t cursor = inv->usable_first_lba;
    installer_partition_info_t sorted[INSTALLER_MAX_PARTITIONS];
    uint32_t n = inv->partition_count;

    if (inv->usable_last_lba < inv->usable_first_lba) {
        return;
    }
    if (n > INSTALLER_MAX_PARTITIONS) {
        n = INSTALLER_MAX_PARTITIONS;
    }
    for (uint32_t i = 0; i < n; i++) {
        sorted[i] = inv->partitions[i];
    }
    sort_partitions_by_lba(sorted, n);

    for (uint32_t i = 0; i < n; i++) {
        const installer_partition_info_t *p = &sorted[i];
        uint64_t p_end = p->start_lba + p->sector_count - 1ULL;
        uint64_t aligned_cursor = ((cursor + INSTALLER_ALIGN_SECTORS - 1ULL) / INSTALLER_ALIGN_SECTORS) * INSTALLER_ALIGN_SECTORS;

        if (p->start_lba > aligned_cursor && inv->free_extent_count < INSTALLER_MAX_PARTITIONS) {
            uint64_t gap_sectors = p->start_lba - aligned_cursor;
            if (gap_sectors >= INSTALLER_ALIGN_SECTORS) {
                installer_free_extent_t *ext = &inv->free_extents[inv->free_extent_count++];
                ext->start_lba = aligned_cursor;
                ext->sector_count = gap_sectors;
                ext->size_bytes = gap_sectors * (uint64_t)inv->sector_size;
                if (ext->size_bytes > inv->largest_free_extent_bytes) {
                    inv->largest_free_extent_bytes = ext->size_bytes;
                }
            }
        }
        if (p_end + 1ULL > cursor) {
            cursor = p_end + 1ULL;
        }
    }

    uint64_t tail_cursor = ((cursor + INSTALLER_ALIGN_SECTORS - 1ULL) / INSTALLER_ALIGN_SECTORS) * INSTALLER_ALIGN_SECTORS;
    if (tail_cursor <= inv->usable_last_lba && inv->free_extent_count < INSTALLER_MAX_PARTITIONS) {
        uint64_t tail_sectors = inv->usable_last_lba - tail_cursor + 1ULL;
        if (tail_sectors >= INSTALLER_ALIGN_SECTORS) {
            installer_free_extent_t *ext = &inv->free_extents[inv->free_extent_count++];
            ext->start_lba = tail_cursor;
            ext->sector_count = tail_sectors;
            ext->size_bytes = tail_sectors * (uint64_t)inv->sector_size;
            if (ext->size_bytes > inv->largest_free_extent_bytes) {
                inv->largest_free_extent_bytes = ext->size_bytes;
            }
        }
    }
}

static void check_geometry_and_esp(installer_disk_inventory_t *inv) {
    uint32_t esp_count = 0U;

    for (uint32_t i = 0; i < inv->partition_count; i++) {
        installer_partition_info_t *p = &inv->partitions[i];
        uint64_t p_end;

        if (p->sector_count == 0U || p->start_lba > inv->total_sectors ||
            p->sector_count > inv->total_sectors - p->start_lba) {
            set_hazard(inv, INSTALLER_HAZARD_PART_OUT_OF_BOUNDS, "partition exceeds disk bounds");
            continue;
        }
        p_end = p->start_lba + p->sector_count - 1ULL;
        if (p->start_lba < inv->usable_first_lba || p_end > inv->usable_last_lba) {
            set_hazard(inv, INSTALLER_HAZARD_PART_OUT_OF_BOUNDS, "partition outside usable LBA range");
        }
        if ((p->start_lba % INSTALLER_ALIGN_SECTORS) != 0U) {
            p->flags |= INSTALLER_PART_FLAG_UNALIGNED;
        }
        if (p->flags & INSTALLER_PART_FLAG_ESP) {
            esp_count++;
            if (inv->esp_part_index < 0) {
                inv->esp_part_index = (int32_t)i;
            }
        }
        if (p->flags & INSTALLER_PART_FLAG_ZEFITE) {
            inv->has_zefite_part = true;
            if (inv->zefite_part_index < 0) {
                inv->zefite_part_index = (int32_t)i;
            }
        }
        if (p->flags & INSTALLER_PART_FLAG_ENCRYPTED) {
            inv->has_encrypted = true;
            set_hazard(inv, INSTALLER_HAZARD_ENCRYPTED_CONTAINER, "encrypted or LVM container detected");
        }
        if (p->flags & INSTALLER_PART_FLAG_UNKNOWN_FS) {
            inv->has_unknown_layout = true;
            set_hazard(inv, INSTALLER_HAZARD_UNKNOWN_PARTITION, "unrecognized partition type");
        }

        for (uint32_t j = i + 1U; j < inv->partition_count; j++) {
            installer_partition_info_t *q = &inv->partitions[j];
            if (q->sector_count == 0U || q->start_lba > inv->total_sectors ||
                q->sector_count > inv->total_sectors - q->start_lba) {
                continue;
            }
            uint64_t q_end = q->start_lba + q->sector_count - 1ULL;
            if (!(p_end < q->start_lba || q_end < p->start_lba)) {
                p->flags |= INSTALLER_PART_FLAG_OVERLAPPING;
                q->flags |= INSTALLER_PART_FLAG_OVERLAPPING;
                set_hazard(inv, INSTALLER_HAZARD_PART_OVERLAP, "overlapping partition extents");
            }
        }
    }

    if (esp_count > 0U) {
        inv->has_esp = true;
    }
    if (esp_count > 1U) {
        set_hazard(inv, INSTALLER_HAZARD_MULTIPLE_ESP, "multiple EFI System Partitions found");
    }
}

static void seal_inventory_digest(installer_disk_inventory_t *inv) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, inv->disk_id, kstrlen(inv->disk_id));
    feed_u64_le(&ctx, inv->total_sectors);
    feed_u32_le(&ctx, inv->sector_size);
    feed_u32_le(&ctx, (uint32_t)inv->table_kind);
    feed_u32_le(&ctx, inv->hazard_flags);
    feed_u32_le(&ctx, inv->safe_to_target ? 1U : 0U);
    feed_u32_le(&ctx, inv->partition_count);
    for (uint32_t i = 0; i < inv->partition_count; i++) {
        const installer_partition_info_t *p = &inv->partitions[i];
        feed_u32_le(&ctx, p->index);
        feed_u64_le(&ctx, p->start_lba);
        feed_u64_le(&ctx, p->sector_count);
        feed_u32_le(&ctx, p->flags);
        sha256_update(&ctx, p->gpt_type_guid, 16);
    }
    feed_u32_le(&ctx, inv->free_extent_count);
    for (uint32_t i = 0; i < inv->free_extent_count; i++) {
        feed_u64_le(&ctx, inv->free_extents[i].start_lba);
        feed_u64_le(&ctx, inv->free_extents[i].sector_count);
    }
    sha256_final(&ctx, inv->inventory_sha256);
}

static bool validate_gpt_header_crc(const uint8_t *sector, const installer_gpt_header_t *hdr) {
    uint8_t copy[INSTALLER_SECTOR_SIZE];
    if (hdr->signature != INSTALLER_GPT_SIGNATURE ||
        hdr->header_size < INSTALLER_GPT_HEADER_MIN_SIZE ||
        hdr->header_size > INSTALLER_SECTOR_SIZE) {
        return false;
    }
    kmemcpy(copy, sector, hdr->header_size);
    kmemset(copy + 16, 0, 4); /* header_crc32 offset is 16 */
    return installer_crc32(copy, hdr->header_size) == hdr->header_crc32;
}

static int probe_gpt_layout(installer_ro_read_fn read_fn,
                            void *ctx,
                            installer_disk_inventory_t *inv) {
    static const uint8_t guid_esp[16] = INSTALLER_ESP_GPT_GUID_INIT;
    static const uint8_t guid_zefite[16] = INSTALLER_ZEFITE_GPT_GUID_INIT;
    static const uint8_t guid_ms_basic[16] = INSTALLER_MS_BASIC_GPT_GUID_INIT;
    static const uint8_t guid_linux_fs[16] = INSTALLER_LINUX_FS_GPT_GUID_INIT;

    uint8_t sec1[INSTALLER_SECTOR_SIZE];
    uint8_t sec_bak[INSTALLER_SECTOR_SIZE];
    installer_gpt_header_t primary;
    installer_gpt_header_t backup;

    if (inv->total_sectors < 68ULL) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_CRC_MISMATCH, "disk too small for GPT");
        return EOK;
    }
    if (read_fn(ctx, 1ULL, 1U, sec1) != EOK) {
        set_hazard(inv, INSTALLER_HAZARD_READ_ERROR, "failed to read primary GPT header");
        return -EIO;
    }
    kmemcpy(&primary, sec1, sizeof(primary));
    if (!validate_gpt_header_crc(sec1, &primary)) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_CRC_MISMATCH, "primary GPT header signature or CRC32 invalid");
        return EOK;
    }
    if (primary.current_lba != 1ULL ||
        primary.backup_lba >= inv->total_sectors ||
        primary.backup_lba <= primary.last_usable_lba ||
        primary.first_usable_lba > primary.last_usable_lba ||
        primary.sizeof_partition_entry < INSTALLER_GPT_ENTRY_MIN_SIZE ||
        primary.sizeof_partition_entry > INSTALLER_SECTOR_SIZE ||
        (INSTALLER_SECTOR_SIZE % primary.sizeof_partition_entry) != 0U ||
        primary.num_partition_entries == 0U ||
        primary.num_partition_entries > 1024U) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_CRC_MISMATCH, "invalid GPT geometry fields");
        return EOK;
    }

    /* Verify backup GPT header */
    if (read_fn(ctx, primary.backup_lba, 1U, sec_bak) != EOK) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_BACKUP_MISMATCH, "failed to read backup GPT header");
        return EOK;
    }
    kmemcpy(&backup, sec_bak, sizeof(backup));
    if (!validate_gpt_header_crc(sec_bak, &backup) ||
        backup.current_lba != primary.backup_lba ||
        backup.backup_lba != 1ULL ||
        !guid_equal(backup.disk_guid, primary.disk_guid) ||
        backup.partition_array_crc32 != primary.partition_array_crc32) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_BACKUP_MISMATCH, "backup GPT header diverges from primary");
        return EOK;
    }

    inv->usable_first_lba = primary.first_usable_lba;
    inv->usable_last_lba = primary.last_usable_lba;
    kmemcpy(inv->disk_guid, primary.disk_guid, 16);

    uint32_t entries_per_sector = INSTALLER_SECTOR_SIZE / primary.sizeof_partition_entry;
    uint32_t array_sectors = (primary.num_partition_entries + entries_per_sector - 1U) / entries_per_sector;
    if (primary.partition_entry_lba < 2ULL ||
        primary.partition_entry_lba + array_sectors > primary.first_usable_lba) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_CRC_MISMATCH, "GPT partition array overlaps usable area");
        return EOK;
    }

    /* Stream CRC32 over primary partition entry array and parse active entries */
    uint32_t array_crc = 0U;
    uint32_t entry_idx = 0U;
    for (uint32_t s = 0U; s < array_sectors; s++) {
        uint8_t arr_sec[INSTALLER_SECTOR_SIZE];
        if (read_fn(ctx, primary.partition_entry_lba + s, 1U, arr_sec) != EOK) {
            set_hazard(inv, INSTALLER_HAZARD_READ_ERROR, "failed to read GPT partition array");
            return -EIO;
        }
        for (uint32_t e = 0U; e < entries_per_sector && entry_idx < primary.num_partition_entries; e++, entry_idx++) {
            const uint8_t *raw = arr_sec + (e * primary.sizeof_partition_entry);
            array_crc = installer_crc32_update(array_crc, raw, primary.sizeof_partition_entry);

            installer_gpt_entry_t ge;
            kmemcpy(&ge, raw, sizeof(ge));
            if (guid_is_zero(ge.type_guid)) {
                continue;
            }
            if (inv->partition_count >= INSTALLER_MAX_PARTITIONS) {
                set_hazard(inv, INSTALLER_HAZARD_UNKNOWN_PARTITION, "partition count exceeds inventory capacity");
                continue;
            }

            installer_partition_info_t *pi = &inv->partitions[inv->partition_count];
            kmemset(pi, 0, sizeof(*pi));
            pi->index = entry_idx;
            pi->start_lba = ge.first_lba;
            pi->sector_count = (ge.last_lba >= ge.first_lba) ? (ge.last_lba - ge.first_lba + 1ULL) : 0ULL;
            pi->size_bytes = pi->sector_count * (uint64_t)inv->sector_size;
            kmemcpy(pi->gpt_type_guid, ge.type_guid, 16);
            kmemcpy(pi->gpt_part_guid, ge.part_guid, 16);
            pi->gpt_attributes = ge.attributes;
            extract_utf16_label(&ge, pi->label, sizeof(pi->label));

            bool enc = false;
            probe_sector_magic(read_fn, ctx, pi->start_lba, pi->sector_count, inv->sector_size,
                               &enc, pi->fs_hint, sizeof(pi->fs_hint));
            if (enc) {
                pi->flags |= INSTALLER_PART_FLAG_ENCRYPTED;
            }

            if (guid_equal(ge.type_guid, guid_esp)) {
                pi->flags |= INSTALLER_PART_FLAG_ESP;
            } else if (guid_equal(ge.type_guid, guid_zefite)) {
                pi->flags |= INSTALLER_PART_FLAG_ZEFITE;
            } else if (guid_equal(ge.type_guid, guid_ms_basic) || guid_equal(ge.type_guid, guid_linux_fs)) {
                pi->flags |= INSTALLER_PART_FLAG_FOREIGN_OS;
            } else {
                pi->flags |= INSTALLER_PART_FLAG_UNKNOWN_FS;
            }

            inv->partition_count++;
        }
    }

    if (array_crc != primary.partition_array_crc32) {
        set_hazard(inv, INSTALLER_HAZARD_GPT_CRC_MISMATCH, "GPT partition array CRC32 mismatch");
    }
    return EOK;
}

static void probe_mbr_layout(installer_ro_read_fn read_fn,
                             void *ctx,
                             const mbr_sector_t *mbr,
                             installer_disk_inventory_t *inv) {
    inv->usable_first_lba = MBR_DEFAULT_PARTITION_START_LBA;
    inv->usable_last_lba = (inv->total_sectors > 1ULL) ? (inv->total_sectors - 1ULL) : 0ULL;

    for (int i = 0; i < MBR_MAX_PARTITIONS; i++) {
        const mbr_partition_entry_t *e = &mbr->partitions[i];
        if (e->type == MBR_PARTITION_TYPE_EMPTY) {
            continue;
        }
        installer_partition_info_t *pi = &inv->partitions[inv->partition_count++];
        kmemset(pi, 0, sizeof(*pi));
        pi->index = (uint32_t)i;
        pi->start_lba = (uint64_t)e->start_lba;
        pi->sector_count = (uint64_t)e->sector_count;
        pi->size_bytes = pi->sector_count * (uint64_t)inv->sector_size;
        pi->mbr_type = e->type;
        ksnprintf(pi->label, sizeof(pi->label), "mbr-part-%d", i + 1);

        if (e->status == MBR_PARTITION_STATUS_BOOTABLE) {
            pi->flags |= INSTALLER_PART_FLAG_BOOTABLE;
        }

        bool enc = false;
        probe_sector_magic(read_fn, ctx, pi->start_lba, pi->sector_count, inv->sector_size,
                           &enc, pi->fs_hint, sizeof(pi->fs_hint));
        if (enc) {
            pi->flags |= INSTALLER_PART_FLAG_ENCRYPTED;
        }

        if (e->type == MBR_PARTITION_TYPE_EFI) {
            pi->flags |= INSTALLER_PART_FLAG_ESP;
        } else if (e->type == MBR_PARTITION_TYPE_EXT2 ||
                   e->type == INSTALLER_MBR_TYPE_NTFS ||
                   e->type == INSTALLER_MBR_TYPE_FAT32 ||
                   e->type == INSTALLER_MBR_TYPE_FAT32_LBA) {
            pi->flags |= INSTALLER_PART_FLAG_FOREIGN_OS;
        } else if (e->type == INSTALLER_MBR_TYPE_LINUX_LVM ||
                   e->type == INSTALLER_MBR_TYPE_LINUX_RAID) {
            pi->flags |= INSTALLER_PART_FLAG_ENCRYPTED;
        } else {
            pi->flags |= INSTALLER_PART_FLAG_UNKNOWN_FS;
        }
    }
}

int installer_inventory_probe(const char *disk_id,
                              uint64_t total_sectors,
                              uint32_t sector_size,
                              installer_ro_read_fn read_fn,
                              void *ctx,
                              installer_disk_inventory_t *out_inv) {
    uint8_t sec0[INSTALLER_SECTOR_SIZE];
    mbr_sector_t mbr;

    if (!disk_id || disk_id[0] == '\0' || !read_fn || !out_inv ||
        sector_size != INSTALLER_SECTOR_SIZE || total_sectors < 4096ULL) {
        return -EINVAL;
    }

    kmemset(out_inv, 0, sizeof(*out_inv));
    kstrlcpy(out_inv->disk_id, disk_id, sizeof(out_inv->disk_id));
    out_inv->total_sectors = total_sectors;
    out_inv->sector_size = sector_size;
    out_inv->total_bytes = total_sectors * (uint64_t)sector_size;
    out_inv->esp_part_index = -1;
    out_inv->zefite_part_index = -1;
    out_inv->safe_to_target = true;

    if (read_fn(ctx, 0ULL, 1U, sec0) != EOK) {
        set_hazard(out_inv, INSTALLER_HAZARD_READ_ERROR, "failed to read sector 0");
        seal_inventory_digest(out_inv);
        return -EIO;
    }

    /* Check raw-disk encryption / container magic on LBA 0 first */
    bool raw_encrypted = false;
    char raw_hint[INSTALLER_FS_HINT_MAX];
    probe_sector_magic(read_fn, ctx, 0ULL, total_sectors, sector_size,
                       &raw_encrypted, raw_hint, sizeof(raw_hint));
    if (raw_encrypted) {
        out_inv->table_kind = INSTALLER_TABLE_UNKNOWN;
        out_inv->has_encrypted = true;
        out_inv->has_unknown_layout = true;
        set_hazard(out_inv, INSTALLER_HAZARD_ENCRYPTED_CONTAINER, "raw encrypted volume on disk");
        seal_inventory_digest(out_inv);
        return EOK;
    }

    kmemcpy(&mbr, sec0, sizeof(mbr));
    if (mbr.signature != MBR_BOOT_SIGNATURE) {
        out_inv->table_kind = buffer_all_zero(sec0, sizeof(sec0)) ? INSTALLER_TABLE_NONE : INSTALLER_TABLE_UNKNOWN;
        out_inv->has_unknown_layout = true;
        set_hazard(out_inv, INSTALLER_HAZARD_UNKNOWN_TABLE, "missing MBR/GPT partition table signature");
        seal_inventory_digest(out_inv);
        return EOK;
    }

    int ee_count = 0;
    int other_mbr_count = 0;
    for (int i = 0; i < MBR_MAX_PARTITIONS; i++) {
        if (mbr.partitions[i].type == INSTALLER_MBR_TYPE_GPT_PROT) {
            ee_count++;
        } else if (mbr.partitions[i].type != MBR_PARTITION_TYPE_EMPTY) {
            other_mbr_count++;
        }
    }

    if (ee_count > 0 && other_mbr_count > 0) {
        out_inv->table_kind = INSTALLER_TABLE_HYBRID_MBR;
        set_hazard(out_inv, INSTALLER_HAZARD_HYBRID_MBR, "ambiguous hybrid MBR+GPT layout refused");
        seal_inventory_digest(out_inv);
        return EOK;
    }

    if (ee_count == 1 && other_mbr_count == 0) {
        out_inv->table_kind = INSTALLER_TABLE_GPT;
        int rc = probe_gpt_layout(read_fn, ctx, out_inv);
        if (rc != EOK) {
            seal_inventory_digest(out_inv);
            return rc;
        }
    } else {
        if (mbr_validate(&mbr) != EOK) {
            out_inv->table_kind = INSTALLER_TABLE_UNKNOWN;
            out_inv->has_unknown_layout = true;
            set_hazard(out_inv, INSTALLER_HAZARD_UNKNOWN_TABLE, "invalid MBR partition geometry");
            seal_inventory_digest(out_inv);
            return EOK;
        }
        out_inv->table_kind = INSTALLER_TABLE_MBR;
        probe_mbr_layout(read_fn, ctx, &mbr, out_inv);
    }

    check_geometry_and_esp(out_inv);
    compute_free_extents(out_inv);
    if (out_inv->free_extent_count == 0U) {
        out_inv->hazard_flags |= INSTALLER_HAZARD_NO_FREE_EXTENT;
    }
    seal_inventory_digest(out_inv);
    return EOK;
}

int installer_inventory_probe_buffer(const char *disk_id,
                                     const uint8_t *image_buf,
                                     size_t image_bytes,
                                     installer_disk_inventory_t *out_inv) {
    if (!image_buf || (image_bytes % INSTALLER_SECTOR_SIZE) != 0U) {
        return -EINVAL;
    }
    mem_ro_ctx_t ctx = {
        .buf = image_buf,
        .bytes = image_bytes,
        .sector_size = INSTALLER_SECTOR_SIZE
    };
    uint64_t total_sectors = (uint64_t)(image_bytes / INSTALLER_SECTOR_SIZE);
    return installer_inventory_probe(disk_id, total_sectors, INSTALLER_SECTOR_SIZE,
                                     mem_ro_read, &ctx, out_inv);
}

int installer_inventory_validate_target(const installer_disk_inventory_t *inv,
                                        uint64_t required_bytes) {
    if (!inv || required_bytes == 0ULL) {
        return -EINVAL;
    }
    if (inv->has_encrypted) {
        return -EACCES;
    }
    if (inv->has_unknown_layout || inv->table_kind == INSTALLER_TABLE_NONE ||
        inv->table_kind == INSTALLER_TABLE_UNKNOWN || inv->table_kind == INSTALLER_TABLE_HYBRID_MBR) {
        return -ENOTSUP;
    }
    if (inv->hazard_flags & (INSTALLER_HAZARD_GPT_CRC_MISMATCH |
                             INSTALLER_HAZARD_GPT_BACKUP_MISMATCH |
                             INSTALLER_HAZARD_PART_OVERLAP |
                             INSTALLER_HAZARD_PART_OUT_OF_BOUNDS |
                             INSTALLER_HAZARD_MULTIPLE_ESP |
                             INSTALLER_HAZARD_READ_ERROR)) {
        return -EBADMSG;
    }
    if (inv->ambiguous || !inv->safe_to_target) {
        return -EACCES;
    }
    if (inv->largest_free_extent_bytes < required_bytes) {
        return -ENOSPC;
    }
    return EOK;
}
