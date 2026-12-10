#ifndef ZEFITE_FS_EXT2_H
#define ZEFITE_FS_EXT2_H

#include "zefite/types.h"
#include "zefite/device.h"

#define EXT2_SUPER_MAGIC        0xEF53
#define EXT2_SUPERBLOCK_OFFSET  1024
#define EXT2_SUPERBLOCK_SIZE    1024
#define EXT2_ROOT_INO           2
#define EXT2_NAME_MAX           255

/* File Type Identifiers in Directory Entries */
#define EXT2_FT_UNKNOWN         0
#define EXT2_FT_REG_FILE        1
#define EXT2_FT_DIR             2
#define EXT2_FT_CHRDEV          3
#define EXT2_FT_BLKDEV          4
#define EXT2_FT_FIFO            5
#define EXT2_FT_SOCK            6
#define EXT2_FT_SYMLINK         7

/* Inode Mode File Types */
#define EXT2_S_IFMT             0xF000
#define EXT2_S_IFSOCK           0xC000
#define EXT2_S_IFLNK            0xA000
#define EXT2_S_IFREG            0x8000
#define EXT2_S_IFBLK            0x6000
#define EXT2_S_IFDIR            0x4000
#define EXT2_S_IFCHR            0x2000
#define EXT2_S_IFIFO            0x1000

/* Filesystem States (s_state) */
#define EXT2_VALID_FS           0x0001
#define EXT2_ERROR_FS           0x0002

/* ext2 On-Disk Superblock (1024 bytes) */
typedef struct __attribute__((packed)) ext2_superblock {
    uint32_t s_inodes_count;          /* Total number of inodes */
    uint32_t s_blocks_count;          /* Total number of blocks */
    uint32_t s_r_blocks_count;        /* Number of reserved blocks */
    uint32_t s_free_blocks_count;     /* Free blocks counter */
    uint32_t s_free_inodes_count;     /* Free inodes counter */
    uint32_t s_first_data_block;      /* First data block (0 or 1) */
    uint32_t s_log_block_size;        /* Block size = 1024 << s_log_block_size */
    uint32_t s_log_frag_size;         /* Fragment size */
    uint32_t s_blocks_per_group;      /* Blocks per group */
    uint32_t s_frags_per_group;       /* Fragments per group */
    uint32_t s_inodes_per_group;      /* Inodes per group */
    uint32_t s_mtime;                 /* Last mount time */
    uint32_t s_wtime;                 /* Last write time */
    uint16_t s_mnt_count;             /* Mount count */
    uint16_t s_max_mnt_count;         /* Max mount count */
    uint16_t s_magic;                 /* Magic signature: 0xEF53 */
    uint16_t s_state;                 /* File system state */
    uint16_t s_errors;                /* Behaviour when detecting errors */
    uint16_t s_minor_rev_level;       /* Minor revision level */
    uint32_t s_lastcheck;             /* Time of last check */
    uint32_t s_checkinterval;         /* Max time between checks */
    uint32_t s_creator_os;            /* Creator OS */
    uint32_t s_rev_level;             /* Revision level */
    uint16_t s_def_resuid;            /* Default uid for reserved blocks */
    uint16_t s_def_resgid;            /* Default gid for reserved blocks */
    /* Dynamic Revision Specific Fields */
    uint32_t s_first_ino;             /* First non-reserved inode */
    uint16_t s_inode_size;            /* Size of inode structure in bytes */
    uint16_t s_block_group_nr;        /* Block group # of this superblock */
    uint32_t s_feature_compat;        /* Compatible feature set */
    uint32_t s_feature_incompat;      /* Incompatible feature set */
    uint32_t s_feature_ro_compat;     /* Read-only compatible feature set */
    uint8_t  s_uuid[16];              /* 128-bit volume UUID */
    char     s_volume_name[16];       /* Volume name */
    char     s_last_mounted[64];      /* Path where last mounted */
    uint32_t s_algo_bitmap;           /* For compression */
    uint8_t  s_prealloc_blocks;       /* Performance preallocation */
    uint8_t  s_prealloc_dir_blocks;   /* Preallocation for directories */
    uint16_t s_padding1;
    uint8_t  s_journal_uuid[16];      /* UUID of journal superblock */
    uint32_t s_journal_inum;          /* Inode number of journal file */
    uint32_t s_journal_dev;           /* Device number of journal file */
    uint32_t s_last_orphan;           /* Start of list of inodes to delete */
    uint32_t s_hash_seed[4];          /* HTREE hash seed */
    uint8_t  s_def_hash_version;      /* Default hash version to use */
    uint8_t  s_reserved_char_pad;
    uint16_t s_reserved_word_pad;
    uint32_t s_default_mount_opts;
    uint32_t s_first_meta_bg;         /* First metablock group */
    uint8_t  s_reserved[760];         /* Unused padding up to 1024 bytes */
} ext2_superblock_t;

/* ext2 On-Disk Block Group Descriptor (32 bytes) */
typedef struct __attribute__((packed)) ext2_group_desc {
    uint32_t bg_block_bitmap;         /* Block address of block allocation bitmap */
    uint32_t bg_inode_bitmap;         /* Block address of inode allocation bitmap */
    uint32_t bg_inode_table;          /* Block address of first block of inode table */
    uint16_t bg_free_blocks_count;    /* Number of free blocks in group */
    uint16_t bg_free_inodes_count;    /* Number of free inodes in group */
    uint16_t bg_used_dirs_count;      /* Number of directories in group */
    uint16_t bg_pad;
    uint32_t bg_reserved[3];
} ext2_group_desc_t;

/* ext2 On-Disk Inode Structure (128 bytes) */
typedef struct __attribute__((packed)) ext2_inode {
    uint16_t i_mode;                  /* File mode (type and permissions) */
    uint16_t i_uid;                   /* Owner UID */
    uint32_t i_size;                  /* File size in bytes (lower 32 bits) */
    uint32_t i_atime;                 /* Access time */
    uint32_t i_ctime;                 /* Creation/inode change time */
    uint32_t i_mtime;                 /* Modification time */
    uint32_t i_dtime;                 /* Deletion time */
    uint16_t i_gid;                   /* Owner GID */
    uint16_t i_links_count;           /* Hard links count */
    uint32_t i_blocks;                /* 512-byte blocks count */
    uint32_t i_flags;                 /* File flags */
    uint32_t i_osd1;                  /* OS-dependent 1 */
    uint32_t i_block[15];             /* Pointers to blocks (0-11 direct, 12 indirect, 13 d-indirect, 14 t-indirect) */
    uint32_t i_generation;           /* File version (for NFS) */
    uint32_t i_file_acl;              /* File ACL */
    uint32_t i_dir_acl;               /* Directory ACL */
    uint32_t i_faddr;                 /* Fragment address */
    uint8_t  i_osd2[12];              /* OS-dependent 2 */
} ext2_inode_t;

/* ext2 On-Disk Directory Entry Header */
typedef struct __attribute__((packed)) ext2_dir_entry {
    uint32_t inode;                   /* Inode number */
    uint16_t rec_len;                 /* Directory entry length in bytes */
    uint8_t  name_len;                /* Name length */
    uint8_t  file_type;               /* File type (EXT2_FT_*) */
    char     name[EXT2_NAME_MAX];     /* Variable length name (padded to 4 bytes) */
} ext2_dir_entry_t;

#define EXT2_MAX_GROUP_DESCS 64
#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x0002U

static inline uint32_t ext2_descriptor_blocks(uint32_t groups, uint32_t block_size) {
    return (groups * sizeof(ext2_group_desc_t) + block_size - 1) / block_size;
}

/* In-Memory ext2 Filesystem Instance */
typedef struct ext2_fs {
    device_t* dev;
    ext2_superblock_t sb;
    ext2_group_desc_t group_desc[EXT2_MAX_GROUP_DESCS];
    uint32_t block_size;
    uint32_t block_groups_count;
    uint32_t inodes_per_block;
    uint32_t sectors_per_block;
    bool is_mounted;
    bool read_only;
    bool active_marker_pending;
} ext2_fs_t;

/* ext2 Lifecycle and Read Operations */
int ext2_mount(device_t* dev, ext2_fs_t* fs);
int ext2_mount_mode(device_t* dev, ext2_fs_t* fs, bool read_only);
int ext2_set_read_only(ext2_fs_t* fs, bool read_only);
int ext2_unmount(ext2_fs_t* fs);
int ext2_sync(ext2_fs_t* fs);
int ext2_read_inode(ext2_fs_t* fs, uint32_t inode_num, ext2_inode_t* out_inode);
int ext2_write_inode(ext2_fs_t* fs, uint32_t inode_num, const ext2_inode_t* inode);
int ext2_bmap(ext2_fs_t* fs, const ext2_inode_t* inode, uint32_t logical_block, uint32_t* out_physical_block);
int ext2_read_file(ext2_fs_t* fs, const ext2_inode_t* inode, uint64_t offset, void* buf, size_t count, size_t* bytes_read);
int ext2_write_file(ext2_fs_t* fs, uint32_t inode_num, uint64_t offset, const void* buf, size_t count, size_t* bytes_written);
int ext2_lookup(ext2_fs_t* fs, const ext2_inode_t* dir_inode, const char* name, uint32_t* out_inode_num);
int ext2_resolve_path(ext2_fs_t* fs, const char* path, ext2_inode_t* out_inode, uint32_t* out_inode_num);

/* ext2 Write Path and Allocation Operations */
int ext2_alloc_block(ext2_fs_t* fs, uint32_t* out_block);
int ext2_free_block(ext2_fs_t* fs, uint32_t block);
int ext2_alloc_inode(ext2_fs_t* fs, bool is_dir, uint32_t* out_inode_num);
int ext2_free_inode(ext2_fs_t* fs, uint32_t inode_num);
int ext2_create(ext2_fs_t* fs, const char* path, uint16_t mode, uint32_t* out_inode_num);
int ext2_mkdir(ext2_fs_t* fs, const char* path, uint16_t mode);
int ext2_mkdir_entry(ext2_fs_t* fs, uint32_t parent_ino, const char* name, uint16_t mode);
int ext2_add_dir_entry(ext2_fs_t* fs, uint32_t parent_ino, const char* name, uint32_t inode_num, uint8_t file_type);

#endif /* ZEFITE_FS_EXT2_H */


