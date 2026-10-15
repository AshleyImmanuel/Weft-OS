#include "zefite/fs/ext2.h"
#include "zefite/bcache.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

static int ext2_read_raw_block(ext2_fs_t* fs, uint32_t block_num, void* buf) {
    if (!fs || !fs->dev || !buf) {
        return -EINVAL;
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

int ext2_mount(device_t* dev, ext2_fs_t* fs) {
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

    /* Validate block size */
    if (fs->sb.s_log_block_size > 6) {
        return -EINVAL; /* Exceeds maximum 64KB block size */
    }
    fs->block_size = 1024U << fs->sb.s_log_block_size;

    if (fs->sb.s_blocks_per_group == 0 || fs->sb.s_inodes_per_group == 0) {
        return -EINVAL;
    }
    if (dev->block_info.sector_size == 0) {
        return -EINVAL;
    }

    fs->sectors_per_block = fs->block_size / dev->block_info.sector_size;
    if (fs->sectors_per_block == 0) {
        return -EINVAL;
    }

    uint16_t inode_sz = (fs->sb.s_rev_level >= 1) ? fs->sb.s_inode_size : 128;
    if (inode_sz == 0 || inode_sz > fs->block_size) {
        return -EINVAL;
    }
    fs->inodes_per_block = fs->block_size / inode_sz;

    /* Calculate number of block groups */
    fs->block_groups_count = (fs->sb.s_blocks_count - fs->sb.s_first_data_block + fs->sb.s_blocks_per_group - 1) / fs->sb.s_blocks_per_group;
    if (fs->block_groups_count == 0 || fs->block_groups_count > EXT2_MAX_GROUP_DESCS) {
        return -EFBIG;
    }

    /* Locate and read Block Group Descriptor Table */
    uint32_t gdt_block = (fs->block_size == 1024) ? 2 : 1;
    uint8_t block_buf[BCACHE_MAX_BLOCK_SZ];

    err = ext2_read_raw_block(fs, gdt_block, block_buf);
    if (err != EOK) {
        return err;
    }

    size_t gdt_bytes = fs->block_groups_count * sizeof(ext2_group_desc_t);
    if (gdt_bytes > fs->block_size) {
        gdt_bytes = fs->block_size;
    }
    kmemcpy(fs->group_desc, block_buf, gdt_bytes);

    fs->is_mounted = true;
    return EOK;
}

int ext2_unmount(ext2_fs_t* fs) {
    if (!fs || !fs->is_mounted) {
        return -EINVAL;
    }
    bcache_flush_device(fs->dev);
    fs->is_mounted = false;
    return EOK;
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

int ext2_bmap(ext2_fs_t* fs, const ext2_inode_t* inode, uint32_t logical_block, uint32_t* out_physical_block) {
    if (!fs || !inode || !out_physical_block) {
        return -EINVAL;
    }

    uint32_t ptrs_per_block = fs->block_size / sizeof(uint32_t);
    uint8_t ind_buf[BCACHE_MAX_BLOCK_SZ];

    /* 1. Direct Blocks: 0 .. 11 */
    if (logical_block < 12) {
        *out_physical_block = inode->i_block[logical_block];
        return EOK;
    }

    /* 2. Singly Indirect Blocks */
    logical_block -= 12;
    if (logical_block < ptrs_per_block) {
        uint32_t ind_block = inode->i_block[12];
        if (ind_block == 0) {
            *out_physical_block = 0; /* Sparse hole */
            return EOK;
        }
        int err = ext2_read_raw_block(fs, ind_block, ind_buf);
        if (err != EOK) {
            return err;
        }
        *out_physical_block = ((uint32_t*)ind_buf)[logical_block];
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
        uint8_t sgl_buf[BCACHE_MAX_BLOCK_SZ];
        err = ext2_read_raw_block(fs, sgl_block, sgl_buf);
        if (err != EOK) {
            return err;
        }
        *out_physical_block = ((uint32_t*)sgl_buf)[idx2];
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
            /* Sparse hole: fill with zeroes */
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

            /* Bounds and corruption sanity checks */
            if (entry->rec_len < 8 || offset + entry->rec_len > fs->block_size) {
                return -EIO; /* Malformed directory entry */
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
        return -EINVAL; /* Absolute paths required */
    }

    /* Start at root directory (Inode 2) */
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
        /* Root directory "/" requested */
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
