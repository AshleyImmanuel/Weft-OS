#include "zefite/fs/ext2.h"
#include "zefite/bcache.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

static bool ext2_read_only(const ext2_fs_t* fs) {
    return fs->read_only || fs->active_marker_pending || (fs->dev->flags & DEV_FLAG_READONLY);
}

/* Helper to read a logical filesystem block into buffer */
static int ext2_read_raw_block(ext2_fs_t* fs, uint32_t block_num, void* buf) {
    if (!fs || !fs->dev || !buf) {
        return -EINVAL;
    }
    if (fs->sb.s_blocks_count > 0 && block_num >= fs->sb.s_blocks_count) {
        return -EIO;
    }
    uint64_t start_lba = (uint64_t)block_num * fs->sectors_per_block;
    uint32_t sector_sz = fs->dev->block_info.sector_size;

    for (uint32_t s = 0; s < fs->sectors_per_block; s++) {
        bcache_entry_t* entry = NULL;
        int err = bcache_get(fs->dev, start_lba + s, &entry);
        if (err != EOK) {
            return err;
        }
        kmemcpy((uint8_t*)buf + (s * sector_sz), entry->data, sector_sz);
        bcache_put(entry, false);
    }
    return EOK;
}

/* Helper to write a logical filesystem block from buffer */
static int ext2_write_raw_block(ext2_fs_t* fs, uint32_t block_num, const void* buf) {
    if (!fs || !fs->dev || !buf) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) return -EROFS;
    if (fs->sb.s_blocks_count > 0 && block_num >= fs->sb.s_blocks_count) {
        return -EIO;
    }
    uint64_t start_lba = (uint64_t)block_num * fs->sectors_per_block;
    uint32_t sector_sz = fs->dev->block_info.sector_size;

    for (uint32_t s = 0; s < fs->sectors_per_block; s++) {
        bcache_entry_t* entry = NULL;
        int err = bcache_get(fs->dev, start_lba + s, &entry);
        if (err != EOK) {
            return err;
        }
        kmemcpy(entry->data, (const uint8_t*)buf + (s * sector_sz), sector_sz);
        bcache_put(entry, true); /* Mark dirty in cache */
    }
    return EOK;
}

static int ext2_write_superblock(ext2_fs_t* fs) {
    size_t written = 0;
    int err = device_write(fs->dev, EXT2_SUPERBLOCK_OFFSET, &fs->sb, sizeof(fs->sb), &written);
    if (err != EOK) return err;
    return written == sizeof(fs->sb) ? EOK : -EIO;
}

static int ext2_persist_superblock(ext2_fs_t* fs) {
    int err = ext2_write_superblock(fs);
    return err == EOK ? device_flush(fs->dev) : err;
}

static int ext2_transfer_descriptors(ext2_fs_t* fs, bool write) {
    uint32_t block = fs->sb.s_first_data_block + 1;
    uint8_t* descriptors = (uint8_t*)fs->group_desc;
    size_t remaining = fs->block_groups_count * sizeof(ext2_group_desc_t);
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];
    while (remaining) {
        size_t bytes = remaining < fs->block_size ? remaining : fs->block_size;
        int err = ext2_read_raw_block(fs, block, block_buf);
        if (err != EOK) return err;
        if (write) {
            kmemcpy(block_buf, descriptors, bytes);
            err = ext2_write_raw_block(fs, block, block_buf);
            if (err != EOK) return err;
        } else {
            kmemcpy(descriptors, block_buf, bytes);
        }
        descriptors += bytes;
        remaining -= bytes;
        block++;
    }
    return EOK;
}

static int ext2_commit_metadata(ext2_fs_t* fs) {
    if (ext2_read_only(fs)) return -EROFS;
    int err = ext2_write_superblock(fs);
    return err == EOK ? ext2_transfer_descriptors(fs, true) : err;
}

static uint32_t ext2_group_blocks(const ext2_fs_t* fs, uint32_t bg) {
    uint32_t start = fs->sb.s_first_data_block + bg * fs->sb.s_blocks_per_group;
    uint32_t left = fs->sb.s_blocks_count - start;
    return left < fs->sb.s_blocks_per_group ? left : fs->sb.s_blocks_per_group;
}

static bool ext2_valid_groups(const ext2_fs_t* fs) {
    uint32_t table_blocks = 1 + (fs->sb.s_inodes_per_group - 1) / fs->inodes_per_block;
    uint32_t descriptor_blocks = ext2_descriptor_blocks(fs->block_groups_count, fs->block_size);
    for (uint32_t i = 0; i < fs->block_groups_count; i++) {
        const ext2_group_desc_t* gd = &fs->group_desc[i];
        uint32_t first = fs->sb.s_first_data_block + i * fs->sb.s_blocks_per_group;
        uint32_t end = first + ext2_group_blocks(fs, i);
        if (i == 0) first += 1 + descriptor_blocks;
        if (gd->bg_block_bitmap < first || gd->bg_block_bitmap >= end ||
            gd->bg_inode_bitmap < first || gd->bg_inode_bitmap >= end ||
            gd->bg_inode_table < first || gd->bg_inode_table >= end ||
            table_blocks > end - gd->bg_inode_table) return false;
        uint32_t table_end = gd->bg_inode_table + table_blocks;
        if (gd->bg_block_bitmap == gd->bg_inode_bitmap ||
            (gd->bg_block_bitmap >= gd->bg_inode_table && gd->bg_block_bitmap < table_end) ||
            (gd->bg_inode_bitmap >= gd->bg_inode_table && gd->bg_inode_bitmap < table_end)) return false;
    }
    return true;
}

int ext2_mount(device_t* dev, ext2_fs_t* fs) {
    return ext2_mount_mode(dev, fs, false);
}

int ext2_mount_mode(device_t* dev, ext2_fs_t* fs, bool read_only) {
    if (!dev || !fs) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }

    kmemset(fs, 0, sizeof(*fs));
    fs->dev = dev;

    /* Read superblock at offset 1024 */
    size_t bytes_read = 0;
    int err = device_read(dev, EXT2_SUPERBLOCK_OFFSET, &fs->sb, sizeof(fs->sb), &bytes_read);
    if (err != EOK) {
        return err;
    }
    if (bytes_read != sizeof(fs->sb)) {
        return -EIO;
    }

    /* Verify superblock magic */
    if (fs->sb.s_magic != EXT2_SUPER_MAGIC) {
        return -EINVAL;
    }

    if (fs->sb.s_blocks_count == 0 || fs->sb.s_inodes_count < EXT2_ROOT_INO) {
        return -EINVAL;
    }
    if (fs->sb.s_first_data_block >= fs->sb.s_blocks_count) {
        return -EINVAL;
    }

    if (fs->sb.s_rev_level > 1 || fs->sb.s_feature_compat || fs->sb.s_feature_ro_compat ||
        (fs->sb.s_feature_incompat & ~EXT2_FEATURE_INCOMPAT_FILETYPE)) return -EOPNOTSUPP;
    if (fs->sb.s_log_block_size >= 32U ||
        ((uint32_t)BCACHE_MAX_BLOCK_SZ >> fs->sb.s_log_block_size) < 1024U) return -EINVAL;
    fs->block_size = 1024U << fs->sb.s_log_block_size;
    if (fs->sb.s_first_data_block != (uint32_t)(fs->block_size == 1024)) return -EINVAL;
    if ((fs->sb.s_frags_per_group || fs->sb.s_log_frag_size) &&
        (fs->sb.s_frags_per_group != fs->sb.s_blocks_per_group ||
         fs->sb.s_log_frag_size != fs->sb.s_log_block_size)) return -EOPNOTSUPP;

    if (!fs->sb.s_blocks_per_group || fs->sb.s_blocks_per_group > fs->block_size * 8 ||
        !fs->sb.s_inodes_per_group || fs->sb.s_inodes_per_group > fs->block_size * 8) {
        return -EINVAL;
    }
    if (!dev->block_info.sector_size || fs->block_size % dev->block_info.sector_size) {
        return -EINVAL;
    }

    fs->sectors_per_block = fs->block_size / dev->block_info.sector_size;
    if (fs->sb.s_blocks_count > dev->block_info.total_sectors / fs->sectors_per_block) {
        return -EINVAL;
    }

    uint16_t inode_sz = (fs->sb.s_rev_level >= 1) ? fs->sb.s_inode_size : 128;
    if (inode_sz < sizeof(ext2_inode_t) || fs->block_size % inode_sz) {
        return -EINVAL;
    }
    fs->inodes_per_block = fs->block_size / inode_sz;

    /* Calculate number of block groups */
    fs->block_groups_count = 1 + (fs->sb.s_blocks_count - fs->sb.s_first_data_block - 1) / fs->sb.s_blocks_per_group;
    if (fs->block_groups_count > EXT2_MAX_GROUP_DESCS) {
        return -EFBIG;
    }

    if (1 + (fs->sb.s_inodes_count - 1) / fs->sb.s_inodes_per_group != fs->block_groups_count ||
        ext2_descriptor_blocks(fs->block_groups_count, fs->block_size) >= ext2_group_blocks(fs, 0))
        return -EINVAL;
    err = ext2_transfer_descriptors(fs, false);
    if (err != EOK) return err;
    if (!ext2_valid_groups(fs)) return -EINVAL;

    fs->is_mounted = true;
    fs->read_only = true;
    err = ext2_set_read_only(fs, read_only || (dev->flags & DEV_FLAG_READONLY));
    if (err != EOK) fs->is_mounted = false;
    return err;
}

int ext2_set_read_only(ext2_fs_t* fs, bool read_only) {
    if (!fs || !fs->is_mounted) return -EINVAL;
    if (fs->read_only == read_only) {
        if (!read_only && (fs->dev->flags & DEV_FLAG_READONLY)) return -EROFS;
        return fs->active_marker_pending ? ext2_sync(fs) : EOK;
    }
    if (fs->dev->flags & DEV_FLAG_READONLY) return -EROFS;

    uint16_t old_state = fs->sb.s_state;
    uint16_t old_count = fs->sb.s_mnt_count;
    if (read_only) {
        /* Persist dirty blocks before publishing the clean superblock. */
        int err = ext2_sync(fs);
        if (err != EOK) return err;
        fs->sb.s_state = EXT2_VALID_FS;
    } else {
        fs->sb.s_state = EXT2_ERROR_FS;
        fs->sb.s_mnt_count++;
    }
    int err = ext2_persist_superblock(fs);
    if (err != EOK) {
        fs->sb.s_state = old_state;
        fs->sb.s_mnt_count = old_count;
        /* A short write or failed flush can leave a clean marker on the device.
           Block further mutations until the previous active marker is durable. */
        int restore = ext2_persist_superblock(fs);
        fs->active_marker_pending = read_only && restore != EOK;
        return err;
    }
    fs->read_only = read_only;
    return EOK;
}

int ext2_unmount(ext2_fs_t* fs) {
    int err = ext2_set_read_only(fs, true);
    if (err == EOK) fs->is_mounted = false;
    return err;
}

int ext2_sync(ext2_fs_t* fs) {
    if (!fs || !fs->is_mounted) {
        return -EINVAL;
    }
    if (fs->read_only) {
        return EOK;
    }
    if (fs->active_marker_pending) {
        int err = ext2_persist_superblock(fs);
        if (err != EOK) return err;
        fs->active_marker_pending = false;
    }
    int err = ext2_commit_metadata(fs);
    if (err != EOK) {
        return err;
    }
    return bcache_flush_device(fs->dev);
}

int ext2_read_inode(ext2_fs_t* fs, uint32_t inode_num, ext2_inode_t* out_inode) {
    if (!fs || !fs->is_mounted || !out_inode) {
        return -EINVAL;
    }
    if (inode_num < 1 || inode_num > fs->sb.s_inodes_count) {
        return -EINVAL;
    }

    uint16_t inode_sz = (fs->sb.s_rev_level >= 1) ? fs->sb.s_inode_size : 128;
    uint32_t bg = (inode_num - 1) / fs->sb.s_inodes_per_group;
    if (bg >= fs->block_groups_count) {
        return -EINVAL;
    }

    uint32_t index = (inode_num - 1) % fs->sb.s_inodes_per_group;
    uint32_t table_start = fs->group_desc[bg].bg_inode_table;
    uint32_t block_offset = (index * inode_sz) / fs->block_size;
    uint32_t byte_offset = (index * inode_sz) % fs->block_size;

    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];
    int err = ext2_read_raw_block(fs, table_start + block_offset, block_buf);
    if (err != EOK) {
        return err;
    }

    kmemcpy(out_inode, block_buf + byte_offset, sizeof(ext2_inode_t));
    return EOK;
}

int ext2_write_inode(ext2_fs_t* fs, uint32_t inode_num, const ext2_inode_t* inode) {
    if (!fs || !fs->is_mounted || !inode) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }
    if (inode_num < 1 || inode_num > fs->sb.s_inodes_count) {
        return -EINVAL;
    }

    uint16_t inode_sz = (fs->sb.s_rev_level >= 1) ? fs->sb.s_inode_size : 128;
    uint32_t bg = (inode_num - 1) / fs->sb.s_inodes_per_group;
    if (bg >= fs->block_groups_count) {
        return -EINVAL;
    }

    uint32_t index = (inode_num - 1) % fs->sb.s_inodes_per_group;
    uint32_t table_start = fs->group_desc[bg].bg_inode_table;
    uint32_t block_offset = (index * inode_sz) / fs->block_size;
    uint32_t byte_offset = (index * inode_sz) % fs->block_size;

    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];
    int err = ext2_read_raw_block(fs, table_start + block_offset, block_buf);
    if (err != EOK) {
        return err;
    }

    kmemcpy(block_buf + byte_offset, inode, sizeof(ext2_inode_t));
    return ext2_write_raw_block(fs, table_start + block_offset, block_buf);
}

int ext2_alloc_block(ext2_fs_t* fs, uint32_t* out_block) {
    if (!fs || !fs->is_mounted || !out_block) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }

    uint8_t bitmap[BCACHE_MAX_BLOCK_SZ];

    for (uint32_t bg = 0; bg < fs->block_groups_count; bg++) {
        if (fs->group_desc[bg].bg_free_blocks_count == 0) {
            continue;
        }

        uint32_t bitmap_block = fs->group_desc[bg].bg_block_bitmap;
        int err = ext2_read_raw_block(fs, bitmap_block, bitmap);
        if (err != EOK) {
            return err;
        }

        uint32_t max_blocks = ext2_group_blocks(fs, bg);
        for (uint32_t i = 0; i < max_blocks; i++) {
            uint32_t byte_idx = i / 8;
            uint8_t bit_mask = (uint8_t)(1U << (i % 8));

            if ((bitmap[byte_idx] & bit_mask) == 0) {
                /* Found free block */
                bitmap[byte_idx] |= bit_mask;
                err = ext2_write_raw_block(fs, bitmap_block, bitmap);
                if (err != EOK) {
                    return err;
                }

                fs->group_desc[bg].bg_free_blocks_count--;
                if (fs->sb.s_free_blocks_count > 0) {
                    fs->sb.s_free_blocks_count--;
                }
                ext2_commit_metadata(fs);

                uint32_t allocated_block = fs->sb.s_first_data_block + (bg * fs->sb.s_blocks_per_group) + i;

                /* Zero out allocated block */
                uint8_t zero_buf[BCACHE_MAX_BLOCK_SZ];
                kmemset(zero_buf, 0, fs->block_size);
                ext2_write_raw_block(fs, allocated_block, zero_buf);

                *out_block = allocated_block;
                return EOK;
            }
        }
    }

    return -ENOSPC;
}

int ext2_free_block(ext2_fs_t* fs, uint32_t block) {
    if (!fs || !fs->is_mounted || block < fs->sb.s_first_data_block || block >= fs->sb.s_blocks_count) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) return -EROFS;

    uint32_t rel = block - fs->sb.s_first_data_block;
    uint32_t bg = rel / fs->sb.s_blocks_per_group;
    if (bg >= fs->block_groups_count) {
        return -EINVAL;
    }

    uint32_t bit = rel % fs->sb.s_blocks_per_group;
    uint32_t bitmap_block = fs->group_desc[bg].bg_block_bitmap;

    uint8_t bitmap[BCACHE_MAX_BLOCK_SZ];
    int err = ext2_read_raw_block(fs, bitmap_block, bitmap);
    if (err != EOK) {
        return err;
    }

    bitmap[bit / 8] &= ~(1U << (bit % 8));
    err = ext2_write_raw_block(fs, bitmap_block, bitmap);
    if (err != EOK) {
        return err;
    }

    fs->group_desc[bg].bg_free_blocks_count++;
    fs->sb.s_free_blocks_count++;
    return ext2_commit_metadata(fs);
}

int ext2_alloc_inode(ext2_fs_t* fs, bool is_dir, uint32_t* out_inode_num) {
    if (!fs || !fs->is_mounted || !out_inode_num) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }

    uint8_t bitmap[BCACHE_MAX_BLOCK_SZ];
    uint32_t first_usable_ino = (fs->sb.s_rev_level >= 1) ? fs->sb.s_first_ino : 11;

    for (uint32_t bg = 0; bg < fs->block_groups_count; bg++) {
        if (fs->group_desc[bg].bg_free_inodes_count == 0) {
            continue;
        }

        uint32_t bitmap_block = fs->group_desc[bg].bg_inode_bitmap;
        int err = ext2_read_raw_block(fs, bitmap_block, bitmap);
        if (err != EOK) {
            return err;
        }

        uint32_t max_inodes = fs->sb.s_inodes_per_group;
        for (uint32_t i = 0; i < max_inodes; i++) {
            uint32_t ino = (bg * fs->sb.s_inodes_per_group) + i + 1;
            if (ino > fs->sb.s_inodes_count) break;
            if (ino < first_usable_ino) {
                continue; /* Skip reserved system inodes */
            }

            uint32_t byte_idx = i / 8;
            uint8_t bit_mask = (uint8_t)(1U << (i % 8));

            if ((bitmap[byte_idx] & bit_mask) == 0) {
                bitmap[byte_idx] |= bit_mask;
                err = ext2_write_raw_block(fs, bitmap_block, bitmap);
                if (err != EOK) {
                    return err;
                }

                fs->group_desc[bg].bg_free_inodes_count--;
                if (fs->sb.s_free_inodes_count > 0) {
                    fs->sb.s_free_inodes_count--;
                }
                if (is_dir) {
                    fs->group_desc[bg].bg_used_dirs_count++;
                }
                ext2_commit_metadata(fs);

                /* Clear on-disk inode record */
                ext2_inode_t clean_inode;
                kmemset(&clean_inode, 0, sizeof(clean_inode));
                clean_inode.i_links_count = 1;
                ext2_write_inode(fs, ino, &clean_inode);

                *out_inode_num = ino;
                return EOK;
            }
        }
    }

    return -ENOSPC;
}

int ext2_free_inode(ext2_fs_t* fs, uint32_t inode_num) {
    if (!fs || !fs->is_mounted || inode_num < 1 || inode_num > fs->sb.s_inodes_count) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) return -EROFS;

    uint32_t bg = (inode_num - 1) / fs->sb.s_inodes_per_group;
    uint32_t bit = (inode_num - 1) % fs->sb.s_inodes_per_group;
    uint32_t bitmap_block = fs->group_desc[bg].bg_inode_bitmap;

    uint8_t bitmap[BCACHE_MAX_BLOCK_SZ];
    int err = ext2_read_raw_block(fs, bitmap_block, bitmap);
    if (err != EOK) {
        return err;
    }

    bitmap[bit / 8] &= ~(1U << (bit % 8));
    err = ext2_write_raw_block(fs, bitmap_block, bitmap);
    if (err != EOK) {
        return err;
    }

    fs->group_desc[bg].bg_free_inodes_count++;
    fs->sb.s_free_inodes_count++;
    return ext2_commit_metadata(fs);
}

int ext2_bmap(ext2_fs_t* fs, const ext2_inode_t* inode, uint32_t logical_block, uint32_t* out_physical_block) {
    if (!fs || !inode || !out_physical_block) {
        return -EINVAL;
    }

    uint32_t ptrs_per_block = fs->block_size / sizeof(uint32_t);
    uint8_t ind_buf[BCACHE_MAX_BLOCK_SZ];

    /* 1. Direct Blocks: 0 .. 11 */
    if (logical_block < 12) {
        uint32_t phys = inode->i_block[logical_block];
        if (phys != 0 && fs->sb.s_blocks_count > 0 && phys >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        *out_physical_block = phys;
        return EOK;
    }

    /* 2. Singly Indirect Blocks */
    logical_block -= 12;
    if (logical_block < ptrs_per_block) {
        uint32_t ind_block = inode->i_block[12];
        if (ind_block == 0) {
            *out_physical_block = 0;
            return EOK;
        }
        if (fs->sb.s_blocks_count > 0 && ind_block >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        int err = ext2_read_raw_block(fs, ind_block, ind_buf);
        if (err != EOK) {
            return err;
        }
        uint32_t phys = ((uint32_t*)ind_buf)[logical_block];
        if (phys != 0 && fs->sb.s_blocks_count > 0 && phys >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        *out_physical_block = phys;
        return EOK;
    }

    /* 3. Doubly Indirect Blocks */
    logical_block -= ptrs_per_block;
    uint32_t dbl_capacity = ptrs_per_block * ptrs_per_block;
    if (logical_block < dbl_capacity) {
        uint32_t dbl_block = inode->i_block[13];
        if (dbl_block == 0) {
            *out_physical_block = 0;
            return EOK;
        }
        if (fs->sb.s_blocks_count > 0 && dbl_block >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        int err = ext2_read_raw_block(fs, dbl_block, ind_buf);
        if (err != EOK) {
            return err;
        }
        uint32_t idx1 = logical_block / ptrs_per_block;
        uint32_t idx2 = logical_block % ptrs_per_block;
        uint32_t sgl_block = ((uint32_t*)ind_buf)[idx1];
        if (sgl_block == 0) {
            *out_physical_block = 0;
            return EOK;
        }
        if (fs->sb.s_blocks_count > 0 && sgl_block >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        uint8_t sgl_buf[BCACHE_MAX_BLOCK_SZ];
        err = ext2_read_raw_block(fs, sgl_block, sgl_buf);
        if (err != EOK) {
            return err;
        }
        uint32_t phys = ((uint32_t*)sgl_buf)[idx2];
        if (phys != 0 && fs->sb.s_blocks_count > 0 && phys >= fs->sb.s_blocks_count) {
            return -EIO;
        }
        *out_physical_block = phys;
        return EOK;
    }

    return -EFBIG;
}

int ext2_read_file(ext2_fs_t* fs, const ext2_inode_t* inode, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    if (!fs || !inode || !buf || !bytes_read) {
        return -EINVAL;
    }

    *bytes_read = 0;

    if (offset >= inode->i_size) {
        return EOK; /* End of file */
    }
    if (offset + count > inode->i_size) {
        count = (size_t)(inode->i_size - offset);
    }

    size_t total_read = 0;
    uint8_t* dest = (uint8_t*)buf;
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];

    while (total_read < count) {
        uint32_t logical_block = (uint32_t)((offset + total_read) / fs->block_size);
        size_t block_offset = (size_t)((offset + total_read) % fs->block_size);
        size_t to_copy = fs->block_size - block_offset;
        if (to_copy > count - total_read) {
            to_copy = count - total_read;
        }

        uint32_t phys_block = 0;
        int err = ext2_bmap(fs, inode, logical_block, &phys_block);
        if (err != EOK) {
            return err;
        }

        if (phys_block == 0) {
            kmemset(dest + total_read, 0, to_copy);
        } else {
            err = ext2_read_raw_block(fs, phys_block, block_buf);
            if (err != EOK) {
                return err;
            }
            kmemcpy(dest + total_read, block_buf + block_offset, to_copy);
        }

        total_read += to_copy;
    }

    *bytes_read = total_read;
    return EOK;
}

int ext2_write_file(ext2_fs_t* fs, uint32_t inode_num, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    if (!fs || !fs->is_mounted || !buf || !bytes_written) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }

    *bytes_written = 0;
    if (count == 0) {
        return EOK;
    }

    ext2_inode_t inode;
    int err = ext2_read_inode(fs, inode_num, &inode);
    if (err != EOK) {
        return err;
    }

    if ((inode.i_mode & EXT2_S_IFMT) != EXT2_S_IFREG) {
        return -EINVAL;
    }

    size_t total_written = 0;
    const uint8_t* src = (const uint8_t*)buf;
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];

    while (total_written < count) {
        uint32_t logical_block = (uint32_t)((offset + total_written) / fs->block_size);
        size_t block_offset = (size_t)((offset + total_written) % fs->block_size);
        size_t to_write = fs->block_size - block_offset;
        if (to_write > count - total_written) {
            to_write = count - total_written;
        }

        uint32_t phys_block = 0;
        err = ext2_bmap(fs, &inode, logical_block, &phys_block);
        if (err != EOK) {
            return err;
        }

        if (phys_block == 0) {
            /* Allocate new block */
            if (logical_block < 12) {
                err = ext2_alloc_block(fs, &phys_block);
                if (err != EOK) {
                    return err;
                }
                inode.i_block[logical_block] = phys_block;
                inode.i_blocks += fs->sectors_per_block;
            } else {
                uint32_t ptrs_per_block = fs->block_size / sizeof(uint32_t);
                uint32_t rel_idx = logical_block - 12;

                if (rel_idx < ptrs_per_block) {
                    /* Singly indirect block allocation */
                    if (inode.i_block[12] == 0) {
                        uint32_t ind_blk = 0;
                        err = ext2_alloc_block(fs, &ind_blk);
                        if (err != EOK) {
                            return err;
                        }
                        inode.i_block[12] = ind_blk;
                        inode.i_blocks += fs->sectors_per_block;
                    }

                    err = ext2_alloc_block(fs, &phys_block);
                    if (err != EOK) {
                        return err;
                    }

                    uint8_t ind_table[BCACHE_MAX_BLOCK_SZ];
                    err = ext2_read_raw_block(fs, inode.i_block[12], ind_table);
                    if (err != EOK) {
                        return err;
                    }
                    ((uint32_t*)ind_table)[rel_idx] = phys_block;
                    err = ext2_write_raw_block(fs, inode.i_block[12], ind_table);
                    if (err != EOK) {
                        return err;
                    }
                    inode.i_blocks += fs->sectors_per_block;
                } else {
                    /* Doubly indirect block allocation */
                    uint32_t dbl_idx = rel_idx - ptrs_per_block;
                    uint32_t dbl_capacity = ptrs_per_block * ptrs_per_block;
                    if (dbl_idx >= dbl_capacity) {
                        return -EFBIG;
                    }

                    if (inode.i_block[13] == 0) {
                        uint32_t dbl_blk = 0;
                        err = ext2_alloc_block(fs, &dbl_blk);
                        if (err != EOK) {
                            return err;
                        }
                        inode.i_block[13] = dbl_blk;
                        inode.i_blocks += fs->sectors_per_block;
                    }

                    uint32_t idx1 = dbl_idx / ptrs_per_block;
                    uint32_t idx2 = dbl_idx % ptrs_per_block;

                    uint8_t dbl_table[BCACHE_MAX_BLOCK_SZ];
                    err = ext2_read_raw_block(fs, inode.i_block[13], dbl_table);
                    if (err != EOK) {
                        return err;
                    }

                    uint32_t sgl_blk = ((uint32_t*)dbl_table)[idx1];
                    if (sgl_blk == 0) {
                        err = ext2_alloc_block(fs, &sgl_blk);
                        if (err != EOK) {
                            return err;
                        }
                        ((uint32_t*)dbl_table)[idx1] = sgl_blk;
                        err = ext2_write_raw_block(fs, inode.i_block[13], dbl_table);
                        if (err != EOK) {
                            return err;
                        }
                        inode.i_blocks += fs->sectors_per_block;
                    }

                    err = ext2_alloc_block(fs, &phys_block);
                    if (err != EOK) {
                        return err;
                    }

                    uint8_t sgl_table[BCACHE_MAX_BLOCK_SZ];
                    err = ext2_read_raw_block(fs, sgl_blk, sgl_table);
                    if (err != EOK) {
                        return err;
                    }
                    ((uint32_t*)sgl_table)[idx2] = phys_block;
                    err = ext2_write_raw_block(fs, sgl_blk, sgl_table);
                    if (err != EOK) {
                        return err;
                    }
                    inode.i_blocks += fs->sectors_per_block;
                }
            }
        }

        /* Read-modify-write block data */
        err = ext2_read_raw_block(fs, phys_block, block_buf);
        if (err != EOK) {
            return err;
        }

        kmemcpy(block_buf + block_offset, src + total_written, to_write);
        err = ext2_write_raw_block(fs, phys_block, block_buf);
        if (err != EOK) {
            return err;
        }

        total_written += to_write;
    }

    if (offset + total_written > inode.i_size) {
        inode.i_size = (uint32_t)(offset + total_written);
    }

    err = ext2_write_inode(fs, inode_num, &inode);
    if (err != EOK) {
        return err;
    }

    *bytes_written = total_written;
    return EOK;
}

/* Helper to insert a directory record into a parent directory */
int ext2_add_dir_entry(ext2_fs_t* fs, uint32_t parent_ino, const char* name, uint32_t inode_num, uint8_t file_type) {
    if (!fs || !fs->is_mounted || !name) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }
    ext2_inode_t parent_inode;
    int err = ext2_read_inode(fs, parent_ino, &parent_inode);
    if (err != EOK) {
        return err;
    }
    if ((parent_inode.i_mode & EXT2_S_IFMT) != EXT2_S_IFDIR) {
        return -ENOTDIR;
    }

    size_t name_len = kstrlen(name);
    if (name_len == 0 || name_len > EXT2_NAME_MAX) {
        return -EINVAL;
    }

    /* Required record length for new entry (4-byte aligned) */
    uint16_t needed_len = (uint16_t)(8 + name_len);
    needed_len = (uint16_t)((needed_len + 3) & ~3);

    uint32_t num_blocks = (parent_inode.i_size + fs->block_size - 1) / fs->block_size;
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];

    for (uint32_t b = 0; b < num_blocks; b++) {
        uint32_t phys_block = 0;
        err = ext2_bmap(fs, &parent_inode, b, &phys_block);
        if (err != EOK || phys_block == 0) {
            continue;
        }

        err = ext2_read_raw_block(fs, phys_block, block_buf);
        if (err != EOK) {
            return err;
        }

        size_t offset = 0;
        while (offset < fs->block_size) {
            ext2_dir_entry_t* entry = (ext2_dir_entry_t*)(block_buf + offset);
            if (entry->rec_len < 8 || (entry->rec_len % 4) != 0 ||
                offset + entry->rec_len > fs->block_size ||
                entry->name_len > entry->rec_len - 8) {
                return -EIO;
            }

            uint16_t actual_len = (uint16_t)(8 + entry->name_len);
            actual_len = (uint16_t)((actual_len + 3) & ~3);

            if (entry->rec_len >= actual_len + needed_len) {
                /* Split entry: insert new entry into slack space */
                uint16_t remaining_len = entry->rec_len - actual_len;
                entry->rec_len = actual_len;

                ext2_dir_entry_t* new_entry = (ext2_dir_entry_t*)(block_buf + offset + actual_len);
                new_entry->inode = inode_num;
                new_entry->rec_len = remaining_len;
                new_entry->name_len = (uint8_t)name_len;
                new_entry->file_type = file_type;
                kmemcpy(new_entry->name, name, name_len);

                return ext2_write_raw_block(fs, phys_block, block_buf);
            }

            offset += entry->rec_len;
        }
    }

    /* All existing blocks are packed: allocate new directory block */
    if (num_blocks >= 12) {
        return -EFBIG;
    }

    uint32_t new_blk = 0;
    err = ext2_alloc_block(fs, &new_blk);
    if (err != EOK) {
        return err;
    }

    kmemset(block_buf, 0, fs->block_size);
    ext2_dir_entry_t* new_entry = (ext2_dir_entry_t*)block_buf;
    new_entry->inode = inode_num;
    new_entry->rec_len = (uint16_t)fs->block_size;
    new_entry->name_len = (uint8_t)name_len;
    new_entry->file_type = file_type;
    kmemcpy(new_entry->name, name, name_len);

    err = ext2_write_raw_block(fs, new_blk, block_buf);
    if (err != EOK) {
        return err;
    }

    parent_inode.i_block[num_blocks] = new_blk;
    parent_inode.i_size += fs->block_size;
    parent_inode.i_blocks += fs->sectors_per_block;

    return ext2_write_inode(fs, parent_ino, &parent_inode);
}

static void split_path(const char* path, char* parent_path, char* filename) {
    size_t len = kstrlen(path);
    while (len > 1 && path[len - 1] == '/') {
        len--;
    }

    size_t last_slash = 0;
    for (size_t i = 0; i < len; i++) {
        if (path[i] == '/') {
            last_slash = i;
        }
    }

    if (last_slash == 0) {
        kstrcpy(parent_path, "/");
        kstrncpy(filename, path + 1, len - 1);
        filename[len - 1] = '\0';
    } else {
        kstrncpy(parent_path, path, last_slash);
        parent_path[last_slash] = '\0';
        kstrncpy(filename, path + last_slash + 1, len - last_slash - 1);
        filename[len - last_slash - 1] = '\0';
    }
}

int ext2_create(ext2_fs_t* fs, const char* path, uint16_t mode, uint32_t* out_inode_num) {
    if (!fs || !fs->is_mounted || !path || !out_inode_num) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }
    if (path[0] != '/') {
        return -EINVAL;
    }

    char parent_path[EXT2_NAME_MAX * 2];
    char filename[EXT2_NAME_MAX + 1];
    split_path(path, parent_path, filename);

    if (filename[0] == '\0') {
        return -EINVAL;
    }

    ext2_inode_t parent_inode;
    uint32_t parent_ino = 0;
    int err = ext2_resolve_path(fs, parent_path, &parent_inode, &parent_ino);
    if (err != EOK) {
        return err;
    }

    /* Verify file doesn't already exist */
    uint32_t existing_ino = 0;
    err = ext2_lookup(fs, &parent_inode, filename, &existing_ino);
    if (err == EOK) {
        return -EEXIST;
    }

    /* Allocate new inode */
    uint32_t new_ino = 0;
    err = ext2_alloc_inode(fs, false, &new_ino);
    if (err != EOK) {
        return err;
    }

    ext2_inode_t new_inode;
    kmemset(&new_inode, 0, sizeof(new_inode));
    new_inode.i_mode = mode | EXT2_S_IFREG;
    new_inode.i_links_count = 1;
    new_inode.i_size = 0;
    new_inode.i_blocks = 0;

    err = ext2_write_inode(fs, new_ino, &new_inode);
    if (err != EOK) {
        ext2_free_inode(fs, new_ino);
        return err;
    }

    err = ext2_add_dir_entry(fs, parent_ino, filename, new_ino, EXT2_FT_REG_FILE);
    if (err != EOK) {
        ext2_free_inode(fs, new_ino);
        return err;
    }

    *out_inode_num = new_ino;
    return EOK;
}

int ext2_mkdir(ext2_fs_t* fs, const char* path, uint16_t mode) {
    if (!fs || !fs->is_mounted || !path) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }
    if (path[0] != '/') {
        return -EINVAL;
    }

    char parent_path[EXT2_NAME_MAX * 2];
    char filename[EXT2_NAME_MAX + 1];
    split_path(path, parent_path, filename);

    if (filename[0] == '\0') {
        return -EINVAL;
    }

    ext2_inode_t parent_inode;
    uint32_t parent_ino = 0;
    int err = ext2_resolve_path(fs, parent_path, &parent_inode, &parent_ino);
    if (err != EOK) {
        return err;
    }

    return ext2_mkdir_entry(fs, parent_ino, filename, mode);
}

int ext2_mkdir_entry(ext2_fs_t* fs, uint32_t parent_ino, const char* name, uint16_t mode) {
    if (!fs || !fs->is_mounted || !name) {
        return -EINVAL;
    }
    if (ext2_read_only(fs)) {
        return -EROFS;
    }

    ext2_inode_t parent_inode;
    int err = ext2_read_inode(fs, parent_ino, &parent_inode);
    if (err != EOK) {
        return err;
    }

    uint32_t existing = 0;
    if (ext2_lookup(fs, &parent_inode, name, &existing) == EOK) {
        return -EEXIST;
    }

    /* Allocate directory inode and data block */
    uint32_t new_ino = 0;
    err = ext2_alloc_inode(fs, true, &new_ino);
    if (err != EOK) {
        return err;
    }

    uint32_t dir_blk = 0;
    err = ext2_alloc_block(fs, &dir_blk);
    if (err != EOK) {
        ext2_free_inode(fs, new_ino);
        return err;
    }

    /* Initialize "." and ".." entries */
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];
    kmemset(block_buf, 0, fs->block_size);

    ext2_dir_entry_t* e1 = (ext2_dir_entry_t*)block_buf;
    e1->inode = new_ino;
    e1->rec_len = 12;
    e1->name_len = 1;
    e1->file_type = EXT2_FT_DIR;
    kmemcpy(e1->name, ".", 1);

    ext2_dir_entry_t* e2 = (ext2_dir_entry_t*)(block_buf + 12);
    e2->inode = parent_ino;
    e2->rec_len = (uint16_t)(fs->block_size - 12);
    e2->name_len = 2;
    e2->file_type = EXT2_FT_DIR;
    kmemcpy(e2->name, "..", 2);

    err = ext2_write_raw_block(fs, dir_blk, block_buf);
    if (err != EOK) {
        ext2_free_block(fs, dir_blk);
        ext2_free_inode(fs, new_ino);
        return err;
    }

    ext2_inode_t new_inode;
    kmemset(&new_inode, 0, sizeof(new_inode));
    new_inode.i_mode = mode | EXT2_S_IFDIR;
    new_inode.i_size = fs->block_size;
    new_inode.i_links_count = 2;
    new_inode.i_blocks = fs->sectors_per_block;
    new_inode.i_block[0] = dir_blk;

    err = ext2_write_inode(fs, new_ino, &new_inode);
    if (err != EOK) {
        ext2_free_block(fs, dir_blk);
        ext2_free_inode(fs, new_ino);
        return err;
    }

    err = ext2_add_dir_entry(fs, parent_ino, name, new_ino, EXT2_FT_DIR);
    if (err != EOK) {
        ext2_free_block(fs, dir_blk);
        ext2_free_inode(fs, new_ino);
        return err;
    }

    /* Update parent link count */
    parent_inode.i_links_count++;
    return ext2_write_inode(fs, parent_ino, &parent_inode);
}

int ext2_lookup(ext2_fs_t* fs, const ext2_inode_t* dir_inode, const char* name, uint32_t* out_inode_num) {
    if (!fs || !dir_inode || !name || !out_inode_num) {
        return -EINVAL;
    }
    if ((dir_inode->i_mode & EXT2_S_IFMT) != EXT2_S_IFDIR) {
        return -ENOTDIR;
    }

    size_t target_len = kstrlen(name);
    if (target_len == 0 || target_len > EXT2_NAME_MAX) {
        return -EINVAL;
    }

    uint32_t num_blocks = (dir_inode->i_size + fs->block_size - 1) / fs->block_size;
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];

    for (uint32_t b = 0; b < num_blocks; b++) {
        uint32_t phys_block = 0;
        int err = ext2_bmap(fs, dir_inode, b, &phys_block);
        if (err != EOK || phys_block == 0) {
            continue;
        }

        err = ext2_read_raw_block(fs, phys_block, block_buf);
        if (err != EOK) {
            return err;
        }

        size_t offset = 0;
        while (offset < fs->block_size) {
            const ext2_dir_entry_t* entry = (const ext2_dir_entry_t*)(block_buf + offset);

            if (entry->rec_len < 8 || (entry->rec_len % 4) != 0 ||
                offset + entry->rec_len > fs->block_size ||
                entry->name_len > entry->rec_len - 8) {
                return -EIO;
            }

            if (entry->inode != 0 && entry->name_len == target_len) {
                if (kmemcmp(entry->name, name, target_len) == 0) {
                    *out_inode_num = entry->inode;
                    return EOK;
                }
            }

            offset += entry->rec_len;
        }
    }

    return -ENOENT;
}

int ext2_resolve_path(ext2_fs_t* fs, const char* path, ext2_inode_t* out_inode, uint32_t* out_inode_num) {
    if (!fs || !path || !out_inode || !out_inode_num) {
        return -EINVAL;
    }
    if (path[0] != '/') {
        return -EINVAL;
    }

    uint32_t curr_ino = EXT2_ROOT_INO;
    ext2_inode_t curr_inode;
    int err = ext2_read_inode(fs, curr_ino, &curr_inode);
    if (err != EOK) {
        return err;
    }

    const char* p = path;
    while (*p == '/') {
        p++;
    }

    if (*p == '\0') {
        *out_inode_num = curr_ino;
        *out_inode = curr_inode;
        return EOK;
    }

    char component[EXT2_NAME_MAX + 1];

    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '/') {
            if (len >= EXT2_NAME_MAX) {
                return -ENAMETOOLONG;
            }
            component[len] = p[len];
            len++;
        }
        component[len] = '\0';
        p += len;
        while (*p == '/') {
            p++;
        }

        uint32_t next_ino = 0;
        err = ext2_lookup(fs, &curr_inode, component, &next_ino);
        if (err != EOK) {
            return err;
        }

        err = ext2_read_inode(fs, next_ino, &curr_inode);
        if (err != EOK) {
            return err;
        }
        curr_ino = next_ino;
    }

    *out_inode_num = curr_ino;
    *out_inode = curr_inode;
    return EOK;
}
