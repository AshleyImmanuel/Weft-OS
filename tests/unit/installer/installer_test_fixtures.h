#ifndef ZEFITE_INSTALLER_TEST_FIXTURES_H
#define ZEFITE_INSTALLER_TEST_FIXTURES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

#include "zefite/installer/installer.h"

static inline void inst_fix_write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void inst_fix_encode_utf16(const char *ascii, installer_gpt_entry_t *ge) {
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

static inline void inst_fix_seal_gpt(uint8_t *buf, size_t bytes, installer_gpt_header_t *primary) {
    uint64_t total_sectors = (uint64_t)(bytes / INSTALLER_SECTOR_SIZE);
    uint32_t entries_per_sec = INSTALLER_SECTOR_SIZE / primary->sizeof_partition_entry;
    uint32_t array_sectors = (primary->num_partition_entries + entries_per_sec - 1U) / entries_per_sec;
    uint64_t backup_array_lba = primary->backup_lba - (uint64_t)array_sectors;

    uint32_t arr_crc = installer_crc32(
        buf + (size_t)(primary->partition_entry_lba * INSTALLER_SECTOR_SIZE),
        (size_t)primary->num_partition_entries * primary->sizeof_partition_entry);
    primary->partition_array_crc32 = arr_crc;

    /* Copy primary partition array to backup array */
    memcpy(buf + (size_t)(backup_array_lba * INSTALLER_SECTOR_SIZE),
           buf + (size_t)(primary->partition_entry_lba * INSTALLER_SECTOR_SIZE),
           (size_t)array_sectors * INSTALLER_SECTOR_SIZE);

    uint8_t hdr_sec[INSTALLER_SECTOR_SIZE];
    memset(hdr_sec, 0, sizeof(hdr_sec));
    primary->header_crc32 = 0U;
    memcpy(hdr_sec, primary, sizeof(*primary));
    primary->header_crc32 = installer_crc32(hdr_sec, primary->header_size);
    memcpy(hdr_sec, primary, sizeof(*primary));
    memcpy(buf + INSTALLER_SECTOR_SIZE, hdr_sec, INSTALLER_SECTOR_SIZE);

    installer_gpt_header_t backup = *primary;
    backup.current_lba = primary->backup_lba;
    backup.backup_lba = 1ULL;
    backup.partition_entry_lba = backup_array_lba;
    backup.header_crc32 = 0U;
    memset(hdr_sec, 0, sizeof(hdr_sec));
    memcpy(hdr_sec, &backup, sizeof(backup));
    backup.header_crc32 = installer_crc32(hdr_sec, backup.header_size);
    memcpy(hdr_sec, &backup, sizeof(backup));
    if (primary->backup_lba < total_sectors) {
        memcpy(buf + (size_t)(primary->backup_lba * INSTALLER_SECTOR_SIZE),
               hdr_sec, INSTALLER_SECTOR_SIZE);
    }
}

/* Format a clean disposable GPT disk image with optional ESP and foreign OS partition */
static inline void inst_fix_format_gpt_disk(uint8_t *buf,
                                            size_t bytes,
                                            bool add_esp,
                                            bool add_foreign_os,
                                            uint64_t foreign_sectors) {
    static const uint8_t guid_esp[16] = INSTALLER_ESP_GPT_GUID_INIT;
    static const uint8_t guid_ms[16] = INSTALLER_MS_BASIC_GPT_GUID_INIT;
    uint64_t total_sectors = (uint64_t)(bytes / INSTALLER_SECTOR_SIZE);
    memset(buf, 0, bytes);

    /* Protective MBR at LBA 0 */
    mbr_sector_t pmbr;
    mbr_init(&pmbr);
    uint32_t pmbr_count = (total_sectors - 1ULL > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)(total_sectors - 1ULL);
    mbr_set_partition(&pmbr, 0, MBR_PARTITION_STATUS_INACTIVE,
                      INSTALLER_MBR_TYPE_GPT_PROT, 1U, pmbr_count);
    memcpy(buf, &pmbr, sizeof(pmbr));

    installer_gpt_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.signature = INSTALLER_GPT_SIGNATURE;
    hdr.revision = INSTALLER_GPT_REVISION_1_0;
    hdr.header_size = INSTALLER_GPT_HEADER_MIN_SIZE;
    hdr.current_lba = 1ULL;
    hdr.backup_lba = total_sectors - 1ULL;
    hdr.partition_entry_lba = 2ULL;
    hdr.num_partition_entries = 128U;
    hdr.sizeof_partition_entry = 128U;
    hdr.first_usable_lba = 34ULL;
    hdr.last_usable_lba = total_sectors - 34ULL;
    for (int i = 0; i < 16; i++) {
        hdr.disk_guid[i] = (uint8_t)(0xA0 + i);
    }

    installer_gpt_entry_t *entries = (installer_gpt_entry_t *)(buf + (2U * INSTALLER_SECTOR_SIZE));
    uint64_t cursor = INSTALLER_ALIGN_SECTORS;
    uint32_t slot = 0U;

    if (add_esp) {
        uint64_t esp_secs = 4096ULL; /* 2 MiB */
        memcpy(entries[slot].type_guid, guid_esp, 16);
        entries[slot].part_guid[0] = 0x11;
        entries[slot].first_lba = cursor;
        entries[slot].last_lba = cursor + esp_secs - 1ULL;
        inst_fix_encode_utf16("EFI System", &entries[slot]);
        memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 82U, "FAT32   ", 8);
        inst_fix_write_le16(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 510U, MBR_BOOT_SIGNATURE);
        cursor += esp_secs;
        slot++;
    }

    if (add_foreign_os && foreign_sectors > 0ULL) {
        memcpy(entries[slot].type_guid, guid_ms, 16);
        entries[slot].part_guid[0] = 0x22;
        entries[slot].first_lba = cursor;
        entries[slot].last_lba = cursor + foreign_sectors - 1ULL;
        inst_fix_encode_utf16("HostOS", &entries[slot]);
        memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 3U, "NTFS    ", 8);
        /* Stamp recognizable payload pattern inside foreign partition */
        for (size_t k = 0; k < 256U; k++) {
            buf[(size_t)(cursor * INSTALLER_SECTOR_SIZE) + 512U + k] = (uint8_t)(k ^ 0x5AU);
        }
        cursor += foreign_sectors;
        slot++;
    }

    inst_fix_seal_gpt(buf, bytes, &hdr);
}

/* Format a clean disposable MBR disk image */
static inline void inst_fix_format_mbr_disk(uint8_t *buf,
                                            size_t bytes,
                                            bool add_esp,
                                            bool add_foreign_os,
                                            uint64_t foreign_sectors) {
    memset(buf, 0, bytes);
    mbr_sector_t mbr;
    mbr_init(&mbr);
    uint64_t cursor = MBR_DEFAULT_PARTITION_START_LBA;
    int slot = 0;

    if (add_esp) {
        uint32_t esp_secs = 4096U;
        mbr_set_partition(&mbr, slot++, MBR_PARTITION_STATUS_INACTIVE,
                          MBR_PARTITION_TYPE_EFI, (uint32_t)cursor, esp_secs);
        memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 82U, "FAT32   ", 8);
        cursor += esp_secs;
    }

    if (add_foreign_os && foreign_sectors > 0ULL) {
        mbr_set_partition(&mbr, slot++, MBR_PARTITION_STATUS_BOOTABLE,
                          INSTALLER_MBR_TYPE_NTFS, (uint32_t)cursor, (uint32_t)foreign_sectors);
        memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 3U, "NTFS    ", 8);
    }

    memcpy(buf, &mbr, sizeof(mbr));
}

#endif /* ZEFITE_INSTALLER_TEST_FIXTURES_H */
