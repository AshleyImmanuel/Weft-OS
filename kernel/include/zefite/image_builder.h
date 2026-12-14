#ifndef ZEFITE_IMAGE_BUILDER_H
#define ZEFITE_IMAGE_BUILDER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "zefite/mbr.h"
#include "zefite/sha256.h"

#define IMAGE_DEFAULT_SECTORS        65536      /* 32 MiB default disk size */
#define IMAGE_DEFAULT_SECTOR_SIZE    512
#define IMAGE_DEFAULT_START_LBA      2048       /* 1 MiB alignment */
#define IMAGE_DEFAULT_BLOCK_SIZE     1024       /* 1 KiB ext2 blocks */
#define IMAGE_DEFAULT_VOLUME_LABEL   "zefite_root"
#define IMAGE_DETERMINISTIC_TIME     1700000000 /* Fixed pinned timestamp (Nov 2023) */

/* Configuration parameters for generating a Zefite VM disk image */
typedef struct image_builder_config {
    uint32_t    total_sectors;          /* Total size of raw disk image in sectors */
    uint32_t    sector_size;            /* Sector size in bytes (default 512) */
    uint32_t    partition_start_lba;    /* Starting LBA of primary ext2 partition */
    uint32_t    block_size;             /* Filesystem block size (1024 or 4096) */
    const char* volume_label;           /* Ext2 volume label (max 15 chars) */
    bool        deterministic;          /* When true, uses fixed timestamps and zeroed padding */
    uint32_t    fixed_timestamp;        /* Pinned timestamp for deterministic builds */
    const void* kernel_payload;         /* Memory buffer holding kernel binary */
    size_t      kernel_payload_size;    /* Size of kernel payload in bytes */
    const char* config_payload;         /* Boot configuration text (e.g. console=ttyS0) */
} image_builder_config_t;

/* Structural manifest and cryptographic telemetry of generated image */
typedef struct image_manifest_info {
    uint32_t total_sectors;
    uint32_t sector_size;
    uint64_t image_size_bytes;
    uint32_t partition_start_lba;
    uint32_t partition_sectors;
    uint8_t  partition_type;
    uint32_t block_size;
    uint32_t block_groups_count;
    size_t   kernel_size_bytes;
    char     kernel_sha256[SHA256_HEX_STRING_SIZE];
    char     image_sha256[SHA256_HEX_STRING_SIZE];
    bool     is_deterministic;
    uint32_t timestamp;
    char     volume_label[16];
} image_manifest_info_t;

/* Initialize configuration structure with safe production defaults */
void image_builder_config_init_default(image_builder_config_t* cfg);

/* Format ext2 filesystem inside an in-memory partition buffer. The caller
   owns the timestamp choice: pass a fixed value for reproducible images. */
int image_builder_format_ext2(void* partition_buf, size_t partition_bytes, uint32_t block_size,
                              const char* volume_label, uint32_t timestamp);

/* Generate a full MBR-partitioned and ext2-populated raw disk image in memory */
int image_builder_create(const image_builder_config_t* cfg, uint8_t* disk_buf, size_t disk_buf_size,
                         image_manifest_info_t* out_manifest);

/* Write a generated disk image and optional JSON manifest to the host filesystem */
int image_builder_write_files(const image_builder_config_t* cfg, const char* image_filepath,
                              const char* manifest_filepath, image_manifest_info_t* out_manifest);

/* Verify MBR partition table and ext2 filesystem integrity of a raw disk image */
int image_builder_verify(const uint8_t* disk_buf, size_t disk_buf_size, image_manifest_info_t* out_manifest);

#endif /* ZEFITE_IMAGE_BUILDER_H */
