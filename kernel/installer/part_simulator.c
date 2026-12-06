#include "zefite/installer/part_simulator.h"
#include "zefite/kstring.h"
#include "zefite/lib/ed25519.h"

static void write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void encode_utf16_label(const char *ascii, installer_gpt_entry_t *ge) {
    if (!ge) {
        return;
    }
    for (size_t i = 0; i < 36U; i++) {
        ge->name_utf16[i] = 0U;
    }
    if (!ascii) {
        return;
    }
    for (size_t i = 0; i < 35U && ascii[i] != '\0'; i++) {
        ge->name_utf16[i] = (uint16_t)(uint8_t)ascii[i];
    }
}

static void make_deterministic_part_guid(uint32_t slot, uint64_t start_lba, uint8_t out[16]) {
    uint8_t seed[12];
    seed[0] = (uint8_t)(slot & 0xFFU);
    seed[1] = (uint8_t)((slot >> 8) & 0xFFU);
    seed[2] = (uint8_t)((slot >> 16) & 0xFFU);
    seed[3] = (uint8_t)((slot >> 24) & 0xFFU);
    for (int i = 0; i < 8; i++) {
        seed[4 + i] = (uint8_t)((start_lba >> (i * 8)) & 0xFFULL);
    }
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_hash(seed, sizeof(seed), digest);
    kmemcpy(out, digest, 16);
    out[6] = (uint8_t)((out[6] & 0x0FU) | 0x40U);
    out[8] = (uint8_t)((out[8] & 0x3FU) | 0x80U);
}

static void update_gpt_header_crc(uint8_t sector[INSTALLER_SECTOR_SIZE],
                                  installer_gpt_header_t *hdr) {
    hdr->header_crc32 = 0U;
    kmemset(sector, 0, INSTALLER_SECTOR_SIZE);
    kmemcpy(sector, hdr, sizeof(*hdr));
    hdr->header_crc32 = installer_crc32(sector, hdr->header_size);
    kmemcpy(sector, hdr, sizeof(*hdr));
}

int installer_sim_init(installer_part_sim_t *sim,
                       uint8_t *image_buf,
                       size_t image_bytes,
                       uint32_t sector_size) {
    if (!sim || !image_buf || sector_size != INSTALLER_SECTOR_SIZE ||
        (image_bytes % sector_size) != 0U ||
        (image_bytes / sector_size) < 4096U) {
        return -EINVAL;
    }

    kmemset(sim, 0, sizeof(*sim));
    sim->magic = INSTALLER_SIM_MAGIC;
    sim->image_buf = image_buf;
    sim->image_bytes = image_bytes;
    sim->sector_size = sector_size;
    sim->total_sectors = (uint64_t)(image_bytes / sector_size);
    sim->physical_disk_ops = 0ULL;
    sha256_hash(image_buf, image_bytes, sim->pre_image_sha256);
    kmemcpy(sim->post_image_sha256, sim->pre_image_sha256, SHA256_DIGEST_SIZE);
    return EOK;
}

int installer_sim_set_fault(installer_part_sim_t *sim, installer_sim_fault_t fault) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC) {
        return -EINVAL;
    }
    sim->fault_point = fault;
    return EOK;
}

int installer_sim_set_read_only(installer_part_sim_t *sim, bool read_only) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC) {
        return -EINVAL;
    }
    sim->read_only = read_only;
    return EOK;
}

int installer_sim_set_pre_write_hook(installer_part_sim_t *sim,
                                     installer_sim_pre_write_fn hook,
                                     void *ctx) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC) {
        return -EINVAL;
    }
    sim->pre_write_hook = hook;
    sim->pre_write_ctx = ctx;
    return EOK;
}

int installer_sim_read_sector(const installer_part_sim_t *sim,
                              uint64_t lba,
                              uint8_t out_sector[INSTALLER_SECTOR_SIZE]) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC || !sim->image_buf || !out_sector) {
        return -EINVAL;
    }
    if (lba >= sim->total_sectors) {
        return -EIO;
    }
    kmemcpy(out_sector, sim->image_buf + (size_t)(lba * (uint64_t)sim->sector_size),
            INSTALLER_SECTOR_SIZE);
    return EOK;
}

int installer_sim_write_sector(installer_part_sim_t *sim,
                               uint64_t lba,
                               const uint8_t sector_data[INSTALLER_SECTOR_SIZE],
                               bool is_ptable_write,
                               bool is_esp_write,
                               bool is_part_data_write) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC || !sim->image_buf || !sector_data) {
        return -EINVAL;
    }
    sim->writes_attempted++;

    if (sim->read_only || sim->fault_point == INSTALLER_SIM_FAULT_WRITE_PROTECTED) {
        return -EROFS;
    }
    if (lba >= sim->total_sectors || sim->fault_point == INSTALLER_SIM_FAULT_TRUNCATED_IMAGE) {
        return -EIO;
    }
    if (is_ptable_write && sim->fault_point == INSTALLER_SIM_FAULT_IO_ON_PTABLE) {
        return -EIO;
    }
    if (is_esp_write && sim->fault_point == INSTALLER_SIM_FAULT_IO_ON_ESP) {
        return -EIO;
    }
    if (is_part_data_write && sim->fault_point == INSTALLER_SIM_FAULT_IO_ON_PART_DATA) {
        return -EIO;
    }

    uint8_t *dst = sim->image_buf + (size_t)(lba * (uint64_t)sim->sector_size);
    if (sim->pre_write_hook) {
        int hook_rc = sim->pre_write_hook(sim->pre_write_ctx, lba, dst);
        if (hook_rc != EOK) {
            return hook_rc;
        }
    }

    kmemcpy(dst, sector_data, INSTALLER_SECTOR_SIZE);
    sim->writes_committed++;
    sim->bytes_written += INSTALLER_SECTOR_SIZE;
    return EOK;
}

static int stage_partition_markers(installer_part_sim_t *sim,
                                   const installer_plan_preview_t *preview) {
    uint8_t sec[INSTALLER_SECTOR_SIZE];

    /* If a new ESP was created, write minimal FAT32 signature so RO probe identifies it */
    if (!preview->esp_reused) {
        kmemset(sec, 0, sizeof(sec));
        kmemcpy(&sec[3], "MSDOS5.0", 8);
        kmemcpy(&sec[82], "FAT32   ", 8);
        write_le16(&sec[510], MBR_BOOT_SIGNATURE);
        int rc = installer_sim_write_sector(sim, preview->esp_start_lba, sec, false, true, false);
        if (rc != EOK) {
            return rc;
        }
    }

    /* Stage lightweight ext2 superblock magic at Zefite root LBA + 2 (offset 1024 + 56) */
    kmemset(sec, 0, sizeof(sec));
    write_le16(&sec[56], 0xEF53U);
    return installer_sim_write_sector(sim, preview->zefite_start_lba + 2ULL, sec,
                                      false, false, true);
}

static int apply_gpt_plan(installer_part_sim_t *sim,
                          const installer_plan_preview_t *preview) {
    static const uint8_t guid_esp[16] = INSTALLER_ESP_GPT_GUID_INIT;
    static const uint8_t guid_zefite[16] = INSTALLER_ZEFITE_GPT_GUID_INIT;

    uint8_t hdr_sec[INSTALLER_SECTOR_SIZE];
    installer_gpt_header_t primary;
    int rc = installer_sim_read_sector(sim, 1ULL, hdr_sec);
    if (rc != EOK) {
        return rc;
    }
    kmemcpy(&primary, hdr_sec, sizeof(primary));
    if (primary.signature != INSTALLER_GPT_SIGNATURE ||
        primary.sizeof_partition_entry != sizeof(installer_gpt_entry_t)) {
        return -EBADMSG;
    }

    uint32_t entries_per_sec = INSTALLER_SECTOR_SIZE / primary.sizeof_partition_entry;
    uint32_t array_sectors = (primary.num_partition_entries + entries_per_sec - 1U) / entries_per_sec;
    uint64_t backup_array_lba = primary.backup_lba - (uint64_t)array_sectors;

    /* Stage partition markers before updating partition table entries */
    rc = stage_partition_markers(sim, preview);
    if (rc != EOK) {
        return rc;
    }

    uint32_t array_crc = 0U;
    uint32_t entry_idx = 0U;
    for (uint32_t s = 0U; s < array_sectors; s++) {
        uint8_t arr_sec[INSTALLER_SECTOR_SIZE];
        rc = installer_sim_read_sector(sim, primary.partition_entry_lba + s, arr_sec);
        if (rc != EOK) {
            return rc;
        }

        for (uint32_t e = 0U; e < entries_per_sec && entry_idx < primary.num_partition_entries; e++, entry_idx++) {
            uint8_t *slot_ptr = arr_sec + (e * primary.sizeof_partition_entry);
            if (!preview->esp_reused && entry_idx == preview->esp_part_index) {
                installer_gpt_entry_t ge;
                kmemset(&ge, 0, sizeof(ge));
                kmemcpy(ge.type_guid, guid_esp, 16);
                make_deterministic_part_guid(entry_idx, preview->esp_start_lba, ge.part_guid);
                ge.first_lba = preview->esp_start_lba;
                ge.last_lba = preview->esp_start_lba + preview->esp_sectors - 1ULL;
                encode_utf16_label("EFI System", &ge);
                kmemcpy(slot_ptr, &ge, sizeof(ge));
            } else if (entry_idx == preview->zefite_part_index) {
                installer_gpt_entry_t ge;
                kmemset(&ge, 0, sizeof(ge));
                kmemcpy(ge.type_guid, guid_zefite, 16);
                make_deterministic_part_guid(entry_idx, preview->zefite_start_lba, ge.part_guid);
                ge.first_lba = preview->zefite_start_lba;
                ge.last_lba = preview->zefite_start_lba + preview->zefite_sectors - 1ULL;
                encode_utf16_label(preview->boot_entry_label, &ge);
                kmemcpy(slot_ptr, &ge, sizeof(ge));
            }
            array_crc = installer_crc32_update(array_crc, slot_ptr, primary.sizeof_partition_entry);
        }

        rc = installer_sim_write_sector(sim, primary.partition_entry_lba + s, arr_sec, true, false, false);
        if (rc != EOK) {
            return rc;
        }
        rc = installer_sim_write_sector(sim, backup_array_lba + s, arr_sec, true, false, false);
        if (rc != EOK) {
            return rc;
        }
    }

    primary.partition_array_crc32 = array_crc;
    update_gpt_header_crc(hdr_sec, &primary);
    rc = installer_sim_write_sector(sim, 1ULL, hdr_sec, true, false, false);
    if (rc != EOK) {
        return rc;
    }

    installer_gpt_header_t backup = primary;
    backup.current_lba = primary.backup_lba;
    backup.backup_lba = 1ULL;
    backup.partition_entry_lba = backup_array_lba;
    update_gpt_header_crc(hdr_sec, &backup);
    return installer_sim_write_sector(sim, primary.backup_lba, hdr_sec, true, false, false);
}

static int apply_mbr_plan(installer_part_sim_t *sim,
                          const installer_plan_preview_t *preview) {
    uint8_t sec0[INSTALLER_SECTOR_SIZE];
    mbr_sector_t mbr;
    int rc = installer_sim_read_sector(sim, 0ULL, sec0);
    if (rc != EOK) {
        return rc;
    }
    kmemcpy(&mbr, sec0, sizeof(mbr));
    if (mbr_validate(&mbr) != EOK) {
        return -EBADMSG;
    }

    rc = stage_partition_markers(sim, preview);
    if (rc != EOK) {
        return rc;
    }

    if (!preview->esp_reused) {
        rc = mbr_set_partition(&mbr, (int)preview->esp_part_index,
                               MBR_PARTITION_STATUS_INACTIVE,
                               MBR_PARTITION_TYPE_EFI,
                               (uint32_t)preview->esp_start_lba,
                               (uint32_t)preview->esp_sectors);
        if (rc != EOK) {
            return rc;
        }
    }

    rc = mbr_set_partition(&mbr, (int)preview->zefite_part_index,
                           MBR_PARTITION_STATUS_INACTIVE,
                           MBR_PARTITION_TYPE_EXT2,
                           (uint32_t)preview->zefite_start_lba,
                           (uint32_t)preview->zefite_sectors);
    if (rc != EOK) {
        return rc;
    }

    kmemcpy(sec0, &mbr, sizeof(mbr));
    return installer_sim_write_sector(sim, 0ULL, sec0, true, false, false);
}

int installer_sim_run_plan(installer_part_sim_t *sim,
                           const installer_plan_preview_t *preview,
                           installer_disk_inventory_t *out_post_inv) {
    if (!sim || sim->magic != INSTALLER_SIM_MAGIC || !preview) {
        return -EINVAL;
    }
    if (!preview->feasible || preview->status_code != EOK) {
        return (preview->status_code != 0) ? preview->status_code : -EINVAL;
    }

    /* Verify current disposable image matches the exact inventory snapshot used for planning */
    installer_disk_inventory_t cur_inv;
    int rc = installer_inventory_probe_buffer(preview->target_disk_id,
                                              sim->image_buf, sim->image_bytes, &cur_inv);
    if (rc != EOK) {
        return rc;
    }
    if (!crypto_ct_equal(cur_inv.inventory_sha256, preview->source_inventory_sha256, SHA256_DIGEST_SIZE)) {
        return -EBADMSG;
    }

    if (preview->table_kind == INSTALLER_TABLE_GPT) {
        rc = apply_gpt_plan(sim, preview);
    } else if (preview->table_kind == INSTALLER_TABLE_MBR) {
        rc = apply_mbr_plan(sim, preview);
    } else {
        return -ENOTSUP;
    }

    if (rc != EOK) {
        return rc;
    }

    sha256_hash(sim->image_buf, sim->image_bytes, sim->post_image_sha256);

    if (out_post_inv) {
        rc = installer_inventory_probe_buffer(preview->target_disk_id,
                                              sim->image_buf, sim->image_bytes, out_post_inv);
        if (rc != EOK) {
            return rc;
        }
    }
    return EOK;
}
