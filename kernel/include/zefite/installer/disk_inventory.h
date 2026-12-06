#ifndef ZEFITE_INSTALLER_DISK_INVENTORY_H
#define ZEFITE_INSTALLER_DISK_INVENTORY_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"
#include "zefite/lib/mbr.h"

/* Disk Geometry & Inventory Limits (INVARIANT) */
#define INSTALLER_SECTOR_SIZE           512U
#define INSTALLER_ALIGN_SECTORS         2048U
#define INSTALLER_MAX_PARTITIONS        32U
#define INSTALLER_MAX_DISKS             8U
#define INSTALLER_DISK_ID_MAX           32U
#define INSTALLER_PART_LABEL_MAX        36U
#define INSTALLER_FS_HINT_MAX           16U

/* GPT & Protective MBR Constants (UEFI Specification Invariants) */
#define INSTALLER_GPT_SIGNATURE         0x5452415020494645ULL /* "EFI PART" */
#define INSTALLER_GPT_REVISION_1_0      0x00010000U
#define INSTALLER_GPT_HEADER_MIN_SIZE   92U
#define INSTALLER_GPT_ENTRY_MIN_SIZE    128U
#define INSTALLER_MBR_TYPE_GPT_PROT     0xEEU
#define INSTALLER_MBR_TYPE_NTFS         0x07U
#define INSTALLER_MBR_TYPE_FAT32_LBA    0x0CU
#define INSTALLER_MBR_TYPE_FAT32        0x0BU
#define INSTALLER_MBR_TYPE_LINUX_LVM    0x8EU
#define INSTALLER_MBR_TYPE_LINUX_RAID   0xFDU

/* Zefite OS Root Partition GPT Type GUID: 5A454649-5445-4F53-8000-5A4546495445 */
#define INSTALLER_ZEFITE_GPT_GUID_INIT \
    { 0x49, 0x46, 0x45, 0x5A, 0x45, 0x54, 0x53, 0x4F, \
      0x80, 0x00, 0x5A, 0x45, 0x46, 0x49, 0x54, 0x45 }

/* EFI System Partition GPT Type GUID: C12A7328-F81F-11D2-BA4B-00A0C93EC93B */
#define INSTALLER_ESP_GPT_GUID_INIT \
    { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, \
      0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B }

/* Microsoft Basic Data GPT Type GUID: EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 */
#define INSTALLER_MS_BASIC_GPT_GUID_INIT \
    { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, \
      0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 }

/* Linux Filesystem Data GPT Type GUID: 0FC63DAF-8483-4772-8E79-3D69D8477DE4 */
#define INSTALLER_LINUX_FS_GPT_GUID_INIT \
    { 0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, \
      0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 }

/* Partition Table Classification */
typedef enum installer_table_kind {
    INSTALLER_TABLE_NONE = 0,
    INSTALLER_TABLE_MBR,
    INSTALLER_TABLE_GPT,
    INSTALLER_TABLE_HYBRID_MBR,
    INSTALLER_TABLE_UNKNOWN
} installer_table_kind_t;

/* Partition Flags */
#define INSTALLER_PART_FLAG_BOOTABLE      (1U << 0)
#define INSTALLER_PART_FLAG_ESP           (1U << 1)
#define INSTALLER_PART_FLAG_ENCRYPTED     (1U << 2)
#define INSTALLER_PART_FLAG_ZEFITE        (1U << 3)
#define INSTALLER_PART_FLAG_FOREIGN_OS    (1U << 4)
#define INSTALLER_PART_FLAG_UNKNOWN_FS    (1U << 5)
#define INSTALLER_PART_FLAG_UNALIGNED     (1U << 6)
#define INSTALLER_PART_FLAG_OVERLAPPING   (1U << 7)

/* Inventory Hazard & Ambiguity Flags */
#define INSTALLER_HAZARD_NONE                 0U
#define INSTALLER_HAZARD_UNKNOWN_TABLE        (1U << 0)
#define INSTALLER_HAZARD_HYBRID_MBR           (1U << 1)
#define INSTALLER_HAZARD_GPT_CRC_MISMATCH     (1U << 2)
#define INSTALLER_HAZARD_GPT_BACKUP_MISMATCH  (1U << 3)
#define INSTALLER_HAZARD_PART_OVERLAP         (1U << 4)
#define INSTALLER_HAZARD_PART_OUT_OF_BOUNDS   (1U << 5)
#define INSTALLER_HAZARD_ENCRYPTED_CONTAINER  (1U << 6)
#define INSTALLER_HAZARD_UNKNOWN_PARTITION    (1U << 7)
#define INSTALLER_HAZARD_NO_FREE_EXTENT       (1U << 8)
#define INSTALLER_HAZARD_MULTIPLE_ESP         (1U << 9)
#define INSTALLER_HAZARD_READ_ERROR           (1U << 10)

/* GPT On-Disk Header (92-byte core layout) */
typedef struct __attribute__((packed)) installer_gpt_header {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc32;
    uint32_t reserved;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    uint8_t  disk_guid[16];
    uint64_t partition_entry_lba;
    uint32_t num_partition_entries;
    uint32_t sizeof_partition_entry;
    uint32_t partition_array_crc32;
} installer_gpt_header_t;

/* GPT On-Disk Partition Entry (128 bytes) */
typedef struct __attribute__((packed)) installer_gpt_entry {
    uint8_t  type_guid[16];
    uint8_t  part_guid[16];
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attributes;
    uint16_t name_utf16[36];
} installer_gpt_entry_t;

_Static_assert(sizeof(installer_gpt_header_t) == 92, "GPT header must be 92 bytes");
_Static_assert(sizeof(installer_gpt_entry_t) == 128, "GPT entry must be 128 bytes");

/* Read-Only Sector Callback (structurally incapable of mutation) */
typedef int (*installer_ro_read_fn)(void *ctx,
                                    uint64_t lba,
                                    uint32_t sector_count,
                                    void *out_buf);

/* Discovered Partition Record */
typedef struct installer_partition_info {
    uint32_t index;
    uint64_t start_lba;
    uint64_t sector_count;
    uint64_t size_bytes;
    uint8_t  mbr_type;
    uint8_t  gpt_type_guid[16];
    uint8_t  gpt_part_guid[16];
    uint64_t gpt_attributes;
    uint32_t flags;
    char     label[INSTALLER_PART_LABEL_MAX];
    char     fs_hint[INSTALLER_FS_HINT_MAX];
} installer_partition_info_t;

/* Unallocated Contiguous Free Extent */
typedef struct installer_free_extent {
    uint64_t start_lba;
    uint64_t sector_count;
    uint64_t size_bytes;
} installer_free_extent_t;

/* Complete Read-Only Disk Inventory */
typedef struct installer_disk_inventory {
    char     disk_id[INSTALLER_DISK_ID_MAX];
    uint64_t total_sectors;
    uint32_t sector_size;
    uint64_t total_bytes;

    installer_table_kind_t table_kind;
    bool     has_esp;
    int32_t  esp_part_index;
    bool     has_zefite_part;
    int32_t  zefite_part_index;
    bool     has_encrypted;
    bool     has_unknown_layout;
    bool     ambiguous;
    bool     safe_to_target;

    uint32_t hazard_flags;
    char     hazard_reason[128];

    uint64_t usable_first_lba;
    uint64_t usable_last_lba;
    uint8_t  disk_guid[16];

    uint32_t partition_count;
    installer_partition_info_t partitions[INSTALLER_MAX_PARTITIONS];

    uint32_t free_extent_count;
    installer_free_extent_t free_extents[INSTALLER_MAX_PARTITIONS];
    uint64_t largest_free_extent_bytes;

    uint8_t  inventory_sha256[SHA256_DIGEST_SIZE];
} installer_disk_inventory_t;

/* CRC32 IEEE 802.3 (Used for GPT Header & Partition Array Verification) */
uint32_t installer_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t installer_crc32(const void *data, size_t len);

/* Read-Only Inventory Discovery & Target Safety Gate */
int installer_inventory_probe(const char *disk_id,
                              uint64_t total_sectors,
                              uint32_t sector_size,
                              installer_ro_read_fn read_fn,
                              void *ctx,
                              installer_disk_inventory_t *out_inv);

int installer_inventory_probe_buffer(const char *disk_id,
                                     const uint8_t *image_buf,
                                     size_t image_bytes,
                                     installer_disk_inventory_t *out_inv);

int installer_inventory_validate_target(const installer_disk_inventory_t *inv,
                                        uint64_t required_bytes);

#endif /* ZEFITE_INSTALLER_DISK_INVENTORY_H */
