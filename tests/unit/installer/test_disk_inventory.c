#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "installer_test_fixtures.h"

#define TEST_DISK_BYTES (16U * 1024U * 1024U)

int main(void) {
    printf("[test_disk_inventory] Running R02 read-only disk inventory tests...\n");

    uint8_t *img = (uint8_t *)malloc(TEST_DISK_BYTES);
    assert(img != NULL);

    installer_disk_inventory_t inv;
    uint8_t pre_hash[SHA256_DIGEST_SIZE];
    uint8_t post_hash[SHA256_DIGEST_SIZE];

    /* 1. Valid GPT with ESP + Foreign NTFS OS + unallocated tail */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);
    sha256_hash(img, TEST_DISK_BYTES, pre_hash);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    sha256_hash(img, TEST_DISK_BYTES, post_hash);
    assert(memcmp(pre_hash, post_hash, SHA256_DIGEST_SIZE) == 0); /* Strictly read-only */
    assert(inv.table_kind == INSTALLER_TABLE_GPT);
    assert(inv.has_esp == true && inv.esp_part_index == 0);
    assert(inv.has_encrypted == false && inv.ambiguous == false && inv.safe_to_target == true);
    assert(inv.partition_count == 2U);
    assert(strcmp(inv.partitions[0].fs_hint, "FAT32") == 0);
    assert(strcmp(inv.partitions[1].fs_hint, "NTFS") == 0);
    assert(inv.free_extent_count >= 1U);
    assert(inv.largest_free_extent_bytes >= INSTALLER_MIN_ROOT_BYTES);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == EOK);
    assert(installer_inventory_validate_target(&inv, TEST_DISK_BYTES) == -ENOSPC);

    /* 2. Valid MBR with Foreign OS and no ESP */
    inst_fix_format_mbr_disk(img, TEST_DISK_BYTES, false, true, 8192ULL);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.table_kind == INSTALLER_TABLE_MBR);
    assert(inv.has_esp == false && inv.safe_to_target == true);
    assert(inv.partition_count == 1U);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == EOK);

    /* 3. Valid MBR with 0xEF ESP */
    inst_fix_format_mbr_disk(img, TEST_DISK_BYTES, true, true, 4096ULL);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.table_kind == INSTALLER_TABLE_MBR && inv.has_esp == true);

    /* 4. Blank & garbage LBA 0 -> refused */
    memset(img, 0, TEST_DISK_BYTES);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.table_kind == INSTALLER_TABLE_NONE && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -ENOTSUP);

    memset(img, 0xA5, INSTALLER_SECTOR_SIZE);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.table_kind == INSTALLER_TABLE_UNKNOWN && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -ENOTSUP);

    /* 5. Hybrid MBR -> strictly refused */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 4096ULL);
    mbr_sector_t hybrid;
    memcpy(&hybrid, img, sizeof(hybrid));
    mbr_set_partition(&hybrid, 1, MBR_PARTITION_STATUS_INACTIVE, MBR_PARTITION_TYPE_EXT2, 4096U, 4096U);
    memcpy(img, &hybrid, sizeof(hybrid));
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.table_kind == INSTALLER_TABLE_HYBRID_MBR && inv.ambiguous == true && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -ENOTSUP);

    /* 6. Corrupt GPT primary CRC32 -> refused */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 4096ULL);
    img[INSTALLER_SECTOR_SIZE + 24U] ^= 0xFFU; /* corrupt header field without updating CRC */
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert((inv.hazard_flags & INSTALLER_HAZARD_GPT_CRC_MISMATCH) != 0U && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -EBADMSG);

    /* 7. Backup GPT mismatch -> refused */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 4096ULL);
    uint64_t last_lba = (TEST_DISK_BYTES / INSTALLER_SECTOR_SIZE) - 1ULL;
    img[(size_t)(last_lba * INSTALLER_SECTOR_SIZE)] ^= 0x11U;
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert((inv.hazard_flags & INSTALLER_HAZARD_GPT_BACKUP_MISMATCH) != 0U && inv.safe_to_target == false);

    /* 8. Raw LUKS disk -> encrypted refused */
    memset(img, 0, TEST_DISK_BYTES);
    memcpy(img, "LUKS\xBA\xBE", 6);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.has_encrypted == true && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -EACCES);

    /* 9. BitLocker partition inside GPT -> encrypted refused */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 4096ULL);
    memcpy(img + (6144U * INSTALLER_SECTOR_SIZE) + 3U, "-FVE-FS-", 8);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.has_encrypted == true && inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&inv, INSTALLER_MIN_ROOT_BYTES) == -EACCES);

    /* 10. Unknown GPT partition GUID -> refused */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, false, 0ULL);
    installer_gpt_header_t hdr;
    memcpy(&hdr, img + INSTALLER_SECTOR_SIZE, sizeof(hdr));
    installer_gpt_entry_t *entries = (installer_gpt_entry_t *)(img + 2U * INSTALLER_SECTOR_SIZE);
    memset(entries[1].type_guid, 0x77, 16);
    entries[1].part_guid[0] = 0x99;
    entries[1].first_lba = 6144ULL;
    entries[1].last_lba = 8191ULL;
    inst_fix_seal_gpt(img, TEST_DISK_BYTES, &hdr);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(inv.has_unknown_layout == true && inv.safe_to_target == false);

    free(img);
    printf("[test_disk_inventory] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
