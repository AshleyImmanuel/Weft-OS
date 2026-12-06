#ifndef ZEFITE_LIVE_USB_GPT_H
#define ZEFITE_LIVE_USB_GPT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/mbr.h"

#define GPT_SIGNATURE_MAGIC         0x5452415020494645ULL /* "EFI PART" */
#define GPT_REVISION_1_0            0x00010000U
#define GPT_HEADER_SIZE             92U
#define GPT_ENTRY_SIZE              128U
#define GPT_MAX_ENTRIES             128U
#define GPT_ARRAY_SECTORS           32U   /* (128 * 128) / 512 */
#define GPT_FIRST_USABLE_LBA        34ULL /* LBA 0 MBR, LBA 1 hdr, LBA 2..33 entries */
#define GPT_ALIGN_LBA               2048ULL
#define GPT_PROTECTIVE_MBR_TYPE     0xEEU
#define GPT_SECTOR_SIZE             512U

/* 16-byte Mixed-Endian UEFI GUID */
typedef struct __attribute__((packed)) gpt_guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t  data4[8];
} gpt_guid_t;

/* 92-byte GPT Header (occupies LBA 1 primary and LBA N-1 backup) */
typedef struct __attribute__((packed)) gpt_header {
    uint64_t   signature;
    uint32_t   revision;
    uint32_t   header_size;
    uint32_t   header_crc32;
    uint32_t   reserved;
    uint64_t   my_lba;
    uint64_t   alternate_lba;
    uint64_t   first_usable_lba;
    uint64_t   last_usable_lba;
    gpt_guid_t disk_guid;
    uint64_t   partition_entry_lba;
    uint32_t   num_partition_entries;
    uint32_t   sizeof_partition_entry;
    uint32_t   partition_entry_array_crc32;
} gpt_header_t;

/* 128-byte GPT Partition Entry */
typedef struct __attribute__((packed)) gpt_entry {
    gpt_guid_t type_guid;
    gpt_guid_t unique_guid;
    uint64_t   starting_lba;
    uint64_t   ending_lba; /* Inclusive */
    uint64_t   attributes;
    uint16_t   name[36];   /* UTF-16LE partition name */
} gpt_entry_t;

_Static_assert(sizeof(gpt_guid_t) == 16, "gpt_guid_t must be 16 bytes");
_Static_assert(sizeof(gpt_header_t) == 92, "gpt_header_t must be 92 bytes");
_Static_assert(sizeof(gpt_entry_t) == 128, "gpt_entry_t must be 128 bytes");

/* Validated GPT layout summary for Zefite Live USB */
typedef struct gpt_layout_info {
    uint64_t total_sectors;
    uint64_t esp_start_lba;
    uint64_t esp_sector_count;
    uint64_t root_start_lba;
    uint64_t root_sector_count;
    bool     primary_valid;
    bool     backup_valid;
    gpt_guid_t disk_guid;
} gpt_layout_info_t;

/* Standard UEFI Partition Type GUIDs */
void gpt_guid_esp(gpt_guid_t *out);
void gpt_guid_linux_data(gpt_guid_t *out);
void gpt_guid_make_deterministic(gpt_guid_t *out, uint32_t seed_tag);
bool gpt_guid_equal(const gpt_guid_t *a, const gpt_guid_t *b);
bool gpt_guid_is_zero(const gpt_guid_t *g);

/* Clean-room IEEE 802.3 CRC32 */
uint32_t gpt_crc32(const void *data, size_t len);

/* Write Protective MBR + Primary GPT + Backup GPT for ESP + Live Root layout */
int gpt_format_live_layout(uint8_t *disk_buf, size_t disk_bytes,
                           uint64_t esp_sectors, bool deterministic,
                           gpt_layout_info_t *out_info);

/* Validate Protective MBR, Primary GPT, Backup GPT, and partition bounds */
int gpt_validate_image(const uint8_t *disk_buf, size_t disk_bytes,
                       gpt_layout_info_t *out_info);

/* Recover corrupt Primary GPT header and array from valid Backup GPT */
int gpt_recover_primary_from_backup(uint8_t *disk_buf, size_t disk_bytes);

#endif /* ZEFITE_LIVE_USB_GPT_H */
