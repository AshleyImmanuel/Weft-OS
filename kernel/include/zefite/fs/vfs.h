#ifndef ZEFITE_FS_VFS_H
#define ZEFITE_FS_VFS_H

#include "zefite/types.h"
#include "zefite/device.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

#define VFS_NAME_MAX        255
#define VFS_PATH_MAX        1024
#define VFS_MAX_MOUNTS      16
#define VFS_MAX_OPEN_FILES  128
#define VFS_MAX_NODES       256

/* Access Modes and Open Flags */
#define VFS_O_RDONLY        0x0001
#define VFS_O_WRONLY        0x0002
#define VFS_O_RDWR          0x0003
#define VFS_O_CREAT         0x0040
#define VFS_O_EXCL          0x0080
#define VFS_O_TRUNC         0x0200
#define VFS_O_APPEND        0x0400

/* Seek Whence Options */
#define VFS_SEEK_SET        0
#define VFS_SEEK_CUR        1
#define VFS_SEEK_END        2

/* Node Types */
#define VFS_NODE_FILE       1
#define VFS_NODE_DIR        2
#define VFS_NODE_DEV        3
#define VFS_NODE_SYMLINK    4
#define VFS_NODE_SOCKET     5

/* Mount Flags */
#define VFS_MNT_RDONLY      0x0001
#define VFS_MNT_NOSUID      0x0002
#define VFS_MNT_NODEV       0x0004
#define VFS_MNT_REMOUNT     0x0020

struct vfs_node;
struct vfs_mount;
struct vfs_file;

/* File Statistics Block */
typedef struct vfs_stat {
    uint32_t dev_id;
    uint32_t inode_num;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint64_t size;
    uint32_t links_count;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
} vfs_stat_t;

/* Vnode Operations Dispatch Table */
typedef struct vfs_node_ops {
    int (*open)(struct vfs_node* node, uint32_t flags);
    int (*close)(struct vfs_node* node);
    int (*read)(struct vfs_node* node, uint64_t offset, void* buf, size_t count, size_t* bytes_read);
    int (*write)(struct vfs_node* node, uint64_t offset, const void* buf, size_t count, size_t* bytes_written);
    int (*lookup)(struct vfs_node* dir, const char* name, struct vfs_node** out_node);
    int (*create)(struct vfs_node* dir, const char* name, uint16_t mode, struct vfs_node** out_node);
    int (*mkdir)(struct vfs_node* dir, const char* name, uint16_t mode);
    int (*stat)(struct vfs_node* node, vfs_stat_t* out_stat);
} vfs_node_ops_t;

/* Active Virtual Inode / Vnode */
typedef struct vfs_node {
    char name[VFS_NAME_MAX];
    uint32_t type;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint64_t size;
    uint32_t inode_num;
    uint32_t refcount;
    struct vfs_mount* mount;
    const vfs_node_ops_t* ops;
    void* internal_data;
} vfs_node_t;

/* Filesystem Driver Descriptor */
typedef struct vfs_fs_driver {
    char name[32];
    int (*mount)(device_t* dev, const char* mount_point, uint32_t flags, struct vfs_mount* out_mount);
    int (*unmount)(struct vfs_mount* mount);
    int (*sync)(struct vfs_mount* mount);
    int (*remount)(struct vfs_mount* mount, uint32_t flags);
} vfs_fs_driver_t;

/* Mount Point Record */
typedef enum {
    VFS_MOUNT_FREE,
    VFS_MOUNT_ATTACHING,
    VFS_MOUNT_ACTIVE,
    VFS_MOUNT_DETACHING
} vfs_mount_state_t;

typedef struct vfs_mount {
    char mount_path[VFS_PATH_MAX];
    device_t* dev;
    const vfs_fs_driver_t* driver;
    vfs_node_t* root_node;
    vfs_node_t* covered_node;
    uint32_t flags;
    vfs_mount_state_t state;
    void* fs_data;
} vfs_mount_t;

/* Open File Description */
typedef struct vfs_file {
    vfs_node_t* node;
    uint64_t offset;
    uint32_t flags;
    uint32_t refcount;
    bool is_open;
    spinlock_t io_lock;
} vfs_file_t;

/* VFS Subsystem Lifecycle */
int vfs_init(void);

/* Driver Registration */
int vfs_register_fs(vfs_fs_driver_t* driver);

/* Mount Point Management */
int vfs_mount(const char* dev_name, const char* mount_point, const char* fs_type, uint32_t flags);
int vfs_remount(const char* mount_point, uint32_t new_flags);
int vfs_unmount(const char* mount_point);
int vfs_sync(const char* mount_point);

/* High-Level File System Operations */
int vfs_open(const char* path, uint32_t flags, uint16_t mode, vfs_file_t** out_file);
int vfs_file_ref(vfs_file_t* file);
uint32_t vfs_file_get_ref_count(const vfs_file_t* file);
int vfs_close(vfs_file_t* file);
int vfs_read(vfs_file_t* file, void* buf, size_t count, size_t* bytes_read);
int vfs_write(vfs_file_t* file, const void* buf, size_t count, size_t* bytes_written);
int vfs_seek(vfs_file_t* file, int64_t offset, int whence, uint64_t* new_offset);
int vfs_mkdir(const char* path, uint16_t mode);
int vfs_stat(const char* path, vfs_stat_t* out_stat);

/* Vnode Allocation and Reference Management */
vfs_node_t* vfs_node_alloc(void);
void vfs_node_ref(vfs_node_t* node);
void vfs_node_release(vfs_node_t* node);
int vfs_resolve_node(const char* path, vfs_node_t** out_node);
int vfs_file_alloc(vfs_node_t* node, uint32_t flags, vfs_file_t** out_file);

#endif /* ZEFITE_FS_VFS_H */
