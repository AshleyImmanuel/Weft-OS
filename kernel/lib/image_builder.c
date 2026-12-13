#include "zefite/image_builder.h"
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

#ifdef ZEFITE_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#endif

void image_builder_config_init_default(image_builder_config_t* cfg) {
    if (!cfg) return;
    kmemset(cfg, 0, sizeof(*cfg));
    cfg->total_sectors = IMAGE_DEFAULT_SECTORS;
    cfg->sector_size = IMAGE_DEFAULT_SECTOR_SIZE;
    cfg->partition_start_lba = IMAGE_DEFAULT_START_LBA;
    cfg->block_size = IMAGE_DEFAULT_BLOCK_SIZE;
    cfg->volume_label = IMAGE_DEFAULT_VOLUME_LABEL;
    cfg->deterministic = true;
    cfg->fixed_timestamp = IMAGE_DETERMINISTIC_TIME;
    cfg->kernel_payload = NULL;
    cfg->kernel_payload_size = 0;
    cfg->config_payload = "console=ttyS0 root=/dev/vda1 quiet\n";
}

int image_builder_format_ext2(void* partition_buf, size_t partition_bytes, uint32_t block_size,
                              const char* volume_label, bool deterministic, uint32_t timestamp) {
    (void)deterministic; /* Caller supplies fixed or wall-clock timestamp */
    if (!partition_buf || partition_bytes < (1024 * 1024)) {
        return -EINVAL; /* Minimum 1 MiB partition */
    }
    if (block_size != 1024 && block_size != 4096) {
        return -EINVAL; /* Supported block sizes */
    }

    if (partition_bytes / block_size > UINT32_MAX) return -EFBIG;
    uint32_t total_blocks = (uint32_t)(partition_bytes / block_size);
    uint32_t blocks_per_group = block_size * 8;
    uint32_t first_data_block = (block_size == 1024) ? 1 : 0;
    uint32_t num_groups = 1 + (total_blocks - first_data_block - 1) / blocks_per_group;

    if (num_groups > EXT2_MAX_GROUP_DESCS) {
        return -EFBIG;
    }

    uint32_t inodes_per_group = 512;
    uint32_t total_inodes = inodes_per_group * num_groups;
    uint32_t inodes_per_block = block_size / 128;
    uint32_t inode_table_blocks = inodes_per_group / inodes_per_block;
    uint32_t gdt_block = first_data_block + 1;
    uint32_t first_bitmap = gdt_block + ext2_descriptor_blocks(num_groups, block_size);
    uint32_t last_group_blocks = total_blocks - first_data_block - (num_groups - 1) * blocks_per_group;
    uint32_t last_metadata = 2 + inode_table_blocks;
    if (num_groups == 1) last_metadata += first_bitmap - first_data_block + 1;
    if (last_group_blocks < last_metadata) return -ENOSPC;

    uint8_t* pbuf = (uint8_t*)partition_buf;
    kmemset(pbuf, 0, partition_bytes);

    /* 1. Superblock Setup (Offset 1024) */
    ext2_superblock_t* sb = (ext2_superblock_t*)(pbuf + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = total_inodes;
    sb->s_blocks_count = total_blocks;
    sb->s_r_blocks_count = total_blocks / 20;
    sb->s_first_data_block = first_data_block;
    sb->s_log_block_size = (block_size == 1024) ? 0 : 2;
    sb->s_blocks_per_group = blocks_per_group;
    sb->s_frags_per_group = blocks_per_group;
    sb->s_log_frag_size = sb->s_log_block_size;
    sb->s_feature_incompat = EXT2_FEATURE_INCOMPAT_FILETYPE;
    sb->s_inodes_per_group = inodes_per_group;
    sb->s_mtime = timestamp;
    sb->s_wtime = timestamp;
    sb->s_mnt_count = 0;
    sb->s_max_mnt_count = 30;
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_state = EXT2_VALID_FS;
    sb->s_errors = 1;
    sb->s_rev_level = 1;
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    kstrncpy(sb->s_volume_name, volume_label ? volume_label : IMAGE_DEFAULT_VOLUME_LABEL, sizeof(sb->s_volume_name) - 1);
    sb->s_volume_name[sizeof(sb->s_volume_name) - 1] = '\0';

    /* 2. Group Descriptor Table Setup */
    ext2_group_desc_t* gdt = (ext2_group_desc_t*)(pbuf + ((uint64_t)gdt_block * block_size));

    uint32_t total_free_blocks = 0;
    uint32_t total_free_inodes = 0;

    for (uint32_t bg = 0; bg < num_groups; bg++) {
        uint32_t bg_start = first_data_block + (bg * blocks_per_group);
        uint32_t bg_blocks = blocks_per_group;
        if (bg == num_groups - 1) {
            bg_blocks = total_blocks - bg_start;
        }

        uint32_t blk_bmp_blk = (bg == 0) ? first_bitmap : bg_start;
        uint32_t ino_bmp_blk = blk_bmp_blk + 1;
        uint32_t ino_tbl_blk = blk_bmp_blk + 2;

        gdt[bg].bg_block_bitmap = blk_bmp_blk;
        gdt[bg].bg_inode_bitmap = ino_bmp_blk;
        gdt[bg].bg_inode_table = ino_tbl_blk;
        gdt[bg].bg_used_dirs_count = (bg == 0) ? 1 : 0;

        uint8_t* blk_bmp = pbuf + ((uint64_t)blk_bmp_blk * block_size);
        uint8_t* ino_bmp = pbuf + ((uint64_t)ino_bmp_blk * block_size);

        if (bg == 0) {
            /* Group 0 metadata overhead: superblock, GDT, bitmaps, inode table, plus root dir data block */
            uint32_t root_block = ino_tbl_blk + inode_table_blocks;
            uint32_t reserved = root_block - bg_start + 1;
            for (uint32_t b = 0; b < reserved; b++) {
                blk_bmp[b / 8] |= (uint8_t)(1U << (b % 8));
            }
            gdt[bg].bg_free_blocks_count = (uint16_t)(bg_blocks - reserved);
            total_free_blocks += gdt[bg].bg_free_blocks_count;

            /* Inode bitmap: reserve 1..10, allocate 2 (root dir) */
            for (uint32_t in = 0; in < 10; in++) {
                ino_bmp[in / 8] |= (uint8_t)(1U << (in % 8));
            }
            gdt[bg].bg_free_inodes_count = (uint16_t)(inodes_per_group - 10);
            total_free_inodes += gdt[bg].bg_free_inodes_count;

            /* Root Directory Inode (Inode 2 in Inode Table) */
            ext2_inode_t* itbl = (ext2_inode_t*)(pbuf + ((uint64_t)ino_tbl_blk * block_size));
            ext2_inode_t* root_ino = &itbl[1]; /* Inode 2 */
            root_ino->i_mode = EXT2_S_IFDIR | 0755;
            root_ino->i_size = block_size;
            root_ino->i_atime = timestamp;
            root_ino->i_ctime = timestamp;
            root_ino->i_mtime = timestamp;
            root_ino->i_links_count = 2;
            root_ino->i_blocks = block_size / 512;
            root_ino->i_block[0] = root_block;

            /* Root Directory Entries: "." and ".." */
            uint8_t* rdata = pbuf + ((uint64_t)root_block * block_size);
            ext2_dir_entry_t* de1 = (ext2_dir_entry_t*)rdata;
            de1->inode = 2;
            de1->rec_len = 12;
            de1->name_len = 1;
            de1->file_type = EXT2_FT_DIR;
            kmemcpy(de1->name, ".", 1);

            ext2_dir_entry_t* de2 = (ext2_dir_entry_t*)(rdata + 12);
            de2->inode = 2;
            de2->rec_len = (uint16_t)(block_size - 12);
            de2->name_len = 2;
            de2->file_type = EXT2_FT_DIR;
            kmemcpy(de2->name, "..", 2);
        } else {
            /* Secondary groups: reserve block bitmap, inode bitmap, inode table */
            uint32_t reserved = 2 + inode_table_blocks;
            for (uint32_t b = 0; b < reserved; b++) {
                blk_bmp[b / 8] |= (uint8_t)(1U << (b % 8));
            }
            gdt[bg].bg_free_blocks_count = (uint16_t)(bg_blocks - reserved);
            total_free_blocks += gdt[bg].bg_free_blocks_count;

            gdt[bg].bg_free_inodes_count = (uint16_t)inodes_per_group;
            total_free_inodes += gdt[bg].bg_free_inodes_count;
        }
    }

    sb->s_free_blocks_count = total_free_blocks;
    sb->s_free_inodes_count = total_free_inodes;

    return EOK;
}

static int image_populate_file(ext2_fs_t* fs, const char* path, uint16_t mode,
                               const void* data, size_t size) {
    uint32_t f_ino = 0;
    int err = ext2_create(fs, path, EXT2_S_IFREG | mode, &f_ino);
    if (err != EOK) {
        return err;
    }
    if (data && size > 0) {
        size_t written = 0;
        err = ext2_write_file(fs, f_ino, 0, data, size, &written);
        if (err != EOK) {
            return err;
        }
        if (written != size) {
            return -EIO;
        }
    }
    return EOK;
}

int image_builder_create(const image_builder_config_t* cfg, uint8_t* disk_buf, size_t disk_buf_size,
                         image_manifest_info_t* out_manifest) {
    if (!cfg || !disk_buf) {
        return -EINVAL;
    }
    size_t req_bytes = (size_t)cfg->total_sectors * cfg->sector_size;
    if (disk_buf_size < req_bytes) {
        return -ENOSPC;
    }
    if (cfg->partition_start_lba >= cfg->total_sectors) {
        return -EINVAL;
    }

    /* Step 1: Zero entire disk image */
    kmemset(disk_buf, 0, req_bytes);

    /* Step 2: Initialize Master Boot Record (MBR) at Sector 0 */
    mbr_sector_t* mbr = (mbr_sector_t*)disk_buf;
    int err = mbr_init(mbr);
    if (err != EOK) {
        return err;
    }

    uint32_t part_sectors = cfg->total_sectors - cfg->partition_start_lba;
    err = mbr_set_partition(mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2,
                            cfg->partition_start_lba, part_sectors);
    if (err != EOK) {
        return err;
    }

    err = mbr_validate(mbr);
    if (err != EOK) {
        return err;
    }

    /* Step 3: Format Ext2 Filesystem on Partition Slice */
    size_t part_bytes = (size_t)part_sectors * cfg->sector_size;
    uint8_t* part_slice = disk_buf + ((uint64_t)cfg->partition_start_lba * cfg->sector_size);

    uint32_t timestamp = cfg->fixed_timestamp;
#ifdef ZEFITE_HOST_TEST
    if (!cfg->deterministic && cfg->fixed_timestamp == 0) {
        timestamp = (uint32_t)time(NULL);
    }
#endif
    if (timestamp == 0) {
        timestamp = IMAGE_DETERMINISTIC_TIME;
    }

    err = image_builder_format_ext2(part_slice, part_bytes, cfg->block_size, cfg->volume_label,
                                    cfg->deterministic, timestamp);
    if (err != EOK) {
        return err;
    }

    /* Step 4: Mount Partition and Populate Filesystem */
    device_subsystem_init();
    bcache_init();

    vblk_device_t vblk;
    err = vblk_device_create(&vblk, "mkimage_part", part_slice, part_bytes, cfg->sector_size, DEV_FLAG_NONE);
    if (err != EOK) {
        return err;
    }

    ext2_fs_t fs;
    err = ext2_mount(&vblk.base, &fs);
    if (err != EOK) {
        vblk_device_destroy(&vblk);
        return err;
    }

    /* Populate directory structure: /boot, /etc, /bin, /dev, /var, /home */
    static const char* const sys_dirs[] = {
        "/boot", "/etc", "/bin", "/dev", "/var", "/home"
    };
    for (size_t i = 0; i < sizeof(sys_dirs) / sizeof(sys_dirs[0]); i++) {
        err = ext2_mkdir(&fs, sys_dirs[i], 0755);
        if (err != EOK && err != -EEXIST) {
            ext2_unmount(&fs);
            bcache_flush_device(&vblk.base);
            vblk_device_destroy(&vblk);
            return err;
        }
    }

    /* Populate system configuration files */
    const char* hostname = "zefite-os\n";
    err = image_populate_file(&fs, "/etc/hostname", 0644, hostname, kstrlen(hostname));
    if (err != EOK) {
        ext2_unmount(&fs);
        bcache_flush_device(&vblk.base);
        vblk_device_destroy(&vblk);
        return err;
    }

    const char* version = "0.1.0\n";
    err = image_populate_file(&fs, "/etc/version", 0644, version, kstrlen(version));
    if (err != EOK) {
        ext2_unmount(&fs);
        bcache_flush_device(&vblk.base);
        vblk_device_destroy(&vblk);
        return err;
    }

    const char* os_release = "NAME=Zefite OS\nVERSION=0.1.0\nID=zefite\nPRETTY_NAME=Zefite OS 0.1.0\n";
    err = image_populate_file(&fs, "/etc/os-release", 0644, os_release, kstrlen(os_release));
    if (err != EOK) {
        ext2_unmount(&fs);
        bcache_flush_device(&vblk.base);
        vblk_device_destroy(&vblk);
        return err;
    }

    const char* boot_cfg = cfg->config_payload ? cfg->config_payload : "console=ttyS0 root=/dev/vda1 quiet\n";
    err = image_populate_file(&fs, "/boot/config.txt", 0644, boot_cfg, kstrlen(boot_cfg));
    if (err != EOK) {
        ext2_unmount(&fs);
        bcache_flush_device(&vblk.base);
        vblk_device_destroy(&vblk);
        return err;
    }

    /* /boot/kernel.bin */
    char kernel_hash[SHA256_HEX_STRING_SIZE] = {0};
    if (cfg->kernel_payload && cfg->kernel_payload_size > 0) {
        err = image_populate_file(&fs, "/boot/kernel.bin", 0644, cfg->kernel_payload, cfg->kernel_payload_size);
        if (err != EOK) {
            ext2_unmount(&fs);
            bcache_flush_device(&vblk.base);
            vblk_device_destroy(&vblk);
            return err;
        }
        uint8_t khash_bin[SHA256_DIGEST_SIZE];
        sha256_hash(cfg->kernel_payload, cfg->kernel_payload_size, khash_bin);
        sha256_to_hex(khash_bin, kernel_hash);
    }

    /* Sync and unmount */
    ext2_sync(&fs);
    ext2_unmount(&fs);
    bcache_flush_device(&vblk.base);
    vblk_device_destroy(&vblk);

    /* Step 5: Normalize Superblock Mount Count and Timestamps */
    ext2_superblock_t* dsb = (ext2_superblock_t*)(part_slice + EXT2_SUPERBLOCK_OFFSET);
    dsb->s_mnt_count = 0;
    dsb->s_mtime = timestamp;
    dsb->s_wtime = timestamp;

    /* Step 6: Compute Full Image SHA-256 Checksum */
    uint8_t img_hash_bin[SHA256_DIGEST_SIZE];
    sha256_hash(disk_buf, req_bytes, img_hash_bin);
    char img_hash_hex[SHA256_HEX_STRING_SIZE];
    sha256_to_hex(img_hash_bin, img_hash_hex);

    /* Step 7: Populate Output Manifest Telemetry */
    if (out_manifest) {
        uint32_t total_blocks = (uint32_t)(part_bytes / cfg->block_size);
        uint32_t blocks_per_group = (cfg->block_size == 1024) ? 8192 : (cfg->block_size * 8);
        uint32_t first_data_block = (cfg->block_size == 1024) ? 1 : 0;
        uint32_t num_groups = (total_blocks - first_data_block + blocks_per_group - 1) / blocks_per_group;

        kmemset(out_manifest, 0, sizeof(*out_manifest));
        out_manifest->total_sectors = cfg->total_sectors;
        out_manifest->sector_size = cfg->sector_size;
        out_manifest->image_size_bytes = req_bytes;
        out_manifest->partition_start_lba = cfg->partition_start_lba;
        out_manifest->partition_sectors = part_sectors;
        out_manifest->partition_type = MBR_PARTITION_TYPE_EXT2;
        out_manifest->block_size = cfg->block_size;
        out_manifest->block_groups_count = num_groups;
        out_manifest->kernel_size_bytes = cfg->kernel_payload_size;
        kstrncpy(out_manifest->kernel_sha256, kernel_hash, SHA256_HEX_STRING_SIZE - 1);
        kstrncpy(out_manifest->image_sha256, img_hash_hex, SHA256_HEX_STRING_SIZE - 1);
        out_manifest->is_deterministic = cfg->deterministic;
        out_manifest->timestamp = timestamp;
        kstrncpy(out_manifest->volume_label, cfg->volume_label ? cfg->volume_label : IMAGE_DEFAULT_VOLUME_LABEL, 15);
    }

    return EOK;
}

int image_builder_verify(const uint8_t* disk_buf, size_t disk_buf_size, image_manifest_info_t* out_manifest) {
    if (!disk_buf || disk_buf_size < (2 * 1024 * 1024)) {
        return -EINVAL;
    }

    /* 1. Verify MBR */
    const mbr_sector_t* mbr = (const mbr_sector_t*)disk_buf;
    int err = mbr_validate(mbr);
    if (err != EOK) {
        return err;
    }

    mbr_partition_entry_t part0;
    err = mbr_get_partition(mbr, 0, &part0);
    if (err != EOK || part0.type != MBR_PARTITION_TYPE_EXT2) {
        return -EINVAL;
    }

    uint64_t part_byte_offset = (uint64_t)part0.start_lba * 512;
    if (part_byte_offset + ((uint64_t)part0.sector_count * 512) > disk_buf_size) {
        return -EINVAL;
    }

    /* 2. Verify Ext2 Superblock */
    const ext2_superblock_t* sb = (const ext2_superblock_t*)(disk_buf + part_byte_offset + EXT2_SUPERBLOCK_OFFSET);
    if (sb->s_magic != EXT2_SUPER_MAGIC) {
        return -EINVAL;
    }

    /* 3. Compute SHA-256 */
    uint8_t hash_bin[SHA256_DIGEST_SIZE];
    sha256_hash(disk_buf, disk_buf_size, hash_bin);

    if (out_manifest) {
        kmemset(out_manifest, 0, sizeof(*out_manifest));
        out_manifest->total_sectors = (uint32_t)(disk_buf_size / 512);
        out_manifest->sector_size = 512;
        out_manifest->image_size_bytes = disk_buf_size;
        out_manifest->partition_start_lba = part0.start_lba;
        out_manifest->partition_sectors = part0.sector_count;
        out_manifest->partition_type = part0.type;
        out_manifest->block_size = 1024U << sb->s_log_block_size;
        sha256_to_hex(hash_bin, out_manifest->image_sha256);
        kstrncpy(out_manifest->volume_label, sb->s_volume_name, 15);
    }

    return EOK;
}

#ifdef ZEFITE_HOST_TEST
int image_builder_write_files(const image_builder_config_t* cfg, const char* image_filepath,
                              const char* manifest_filepath, image_manifest_info_t* out_manifest) {
    if (!cfg || !image_filepath) {
        return -EINVAL;
    }

    size_t req_bytes = (size_t)cfg->total_sectors * cfg->sector_size;
    uint8_t* disk_buf = (uint8_t*)malloc(req_bytes);
    if (!disk_buf) {
        return -ENOMEM;
    }

    image_manifest_info_t manifest;
    int err = image_builder_create(cfg, disk_buf, req_bytes, &manifest);
    if (err != EOK) {
        free(disk_buf);
        return err;
    }

    /* Write disk image */
    FILE* fp = fopen(image_filepath, "wb");
    if (!fp) {
        free(disk_buf);
        return -EIO;
    }
    size_t written = fwrite(disk_buf, 1, req_bytes, fp);
    fclose(fp);
    free(disk_buf);

    if (written != req_bytes) {
        return -EIO;
    }

    /* Write JSON manifest if path provided */
    if (manifest_filepath) {
        FILE* mfp = fopen(manifest_filepath, "w");
        if (mfp) {
            fprintf(mfp, "{\n");
            fprintf(mfp, "  \"format\": \"raw_mbr_ext2\",\n");
            fprintf(mfp, "  \"image_file\": \"");
            for (const char* p = image_filepath; *p; p++) {
                if (*p == '\\') {
                    fputc('/', mfp);
                } else {
                    fputc(*p, mfp);
                }
            }
            fprintf(mfp, "\",\n");
            fprintf(mfp, "  \"image_size_bytes\": %llu,\n", (unsigned long long)manifest.image_size_bytes);
            fprintf(mfp, "  \"total_sectors\": %u,\n", manifest.total_sectors);
            fprintf(mfp, "  \"sector_size\": %u,\n", manifest.sector_size);
            fprintf(mfp, "  \"partition_start_lba\": %u,\n", manifest.partition_start_lba);
            fprintf(mfp, "  \"partition_sectors\": %u,\n", manifest.partition_sectors);
            fprintf(mfp, "  \"partition_type\": \"0x%02X\",\n", manifest.partition_type);
            fprintf(mfp, "  \"ext2_block_size\": %u,\n", manifest.block_size);
            fprintf(mfp, "  \"volume_label\": \"%s\",\n", manifest.volume_label);
            fprintf(mfp, "  \"deterministic\": %s,\n", manifest.is_deterministic ? "true" : "false");
            fprintf(mfp, "  \"timestamp\": %u,\n", manifest.timestamp);
            fprintf(mfp, "  \"kernel_size_bytes\": %zu,\n", manifest.kernel_size_bytes);
            fprintf(mfp, "  \"kernel_sha256\": \"%s\",\n", manifest.kernel_sha256);
            fprintf(mfp, "  \"image_sha256\": \"%s\",\n", manifest.image_sha256);
            fprintf(mfp, "  \"directories\": [\"/boot\", \"/etc\", \"/bin\", \"/dev\", \"/var\", \"/home\"],\n");
            if (cfg->kernel_payload && cfg->kernel_payload_size > 0) {
                fprintf(mfp, "  \"files\": [\"/boot/kernel.bin\", \"/boot/config.txt\", \"/etc/hostname\", \"/etc/version\", \"/etc/os-release\"]\n");
            } else {
                fprintf(mfp, "  \"files\": [\"/boot/config.txt\", \"/etc/hostname\", \"/etc/version\", \"/etc/os-release\"]\n");
            }
            fprintf(mfp, "}\n");
            fclose(mfp);
        }
    }

    if (out_manifest) {
        *out_manifest = manifest;
    }

    return EOK;
}
#endif
