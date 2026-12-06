#ifndef ZEFITE_LIVE_USB_ESP_H
#define ZEFITE_LIVE_USB_ESP_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/lib/sha256.h"

#define ESP_SECTOR_SIZE             512U
#define ESP_FAT32_MIN_CLUSTERS      65525U
#define ESP_FAT16_MIN_CLUSTERS      4085U
#define ESP_MAX_FILES               8U
#define ESP_PATH_MAX                128U

typedef enum esp_fat_type {
    ESP_FAT_NONE = 0,
    ESP_FAT_16   = 16,
    ESP_FAT_32   = 32
} esp_fat_type_t;

/* File entry to populate into the EFI System Partition */
typedef struct esp_file_spec {
    const char    *path; /* e.g. "/EFI/BOOT/BOOTX64.EFI" */
    const uint8_t *data;
    size_t         size;
} esp_file_spec_t;

/* Validated ESP telemetry */
typedef struct esp_info {
    esp_fat_type_t fat_type;
    uint32_t       total_sectors;
    uint32_t       sectors_per_fat;
    uint32_t       total_clusters;
    uint32_t       root_dir_sectors;
    uint32_t       first_data_sector;
    bool           fats_consistent;
    bool           bootx64_present;
    size_t         bootx64_size;
    bool           bootx64_has_entry;
    uint8_t        bootx64_sha256[SHA256_DIGEST_SIZE];
} esp_info_t;

/* Minimal valid PE32+ EFI Application stub generator (when no external .efi supplied) */
size_t esp_generate_minimal_efi_stub(uint8_t *out_buf, size_t buf_size);

/* Validate that a buffer begins with a structurally valid PE32+ EFI Application header */
int esp_validate_efi_pe32plus(const uint8_t *efi_buf, size_t efi_size);

/* Format an in-memory ESP slice (FAT32 when >= 65525 clusters, else FAT16) and write files */
int esp_format_and_populate(uint8_t *esp_buf, size_t esp_bytes,
                            const char *volume_label, uint32_t timestamp,
                            const esp_file_spec_t *files, size_t file_count,
                            esp_info_t *out_info);

/* Validate ESP geometry, FAT copies and PE32+ identity; stream the EFI digest and inspect its entry. */
int esp_validate(const uint8_t *esp_buf, size_t esp_bytes, esp_info_t *out_info);

/* Validate ESP on a block device slice via device_read */
int esp_validate_dev(device_t *dev, uint64_t esp_start_lba, uint64_t esp_sectors,
                     esp_info_t *out_info);

/* Locate and read an arbitrary 8.3 path (e.g., "/EFI/ZEFITE/LIVE.MAN") from the ESP */
int esp_read_file(const uint8_t *esp_buf, size_t esp_bytes,
                  const char *path, uint8_t *out_buf, size_t out_cap,
                  size_t *out_size);

/* Locate and read an arbitrary 8.3 path from an ESP on a block device slice */
int esp_read_file_dev(device_t *dev, uint64_t esp_start_lba, uint64_t esp_sectors,
                      const char *path, uint8_t *out_buf, size_t out_cap,
                      size_t *out_size);

#endif /* ZEFITE_LIVE_USB_ESP_H */
