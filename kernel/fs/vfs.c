#include "zefite/vfs.h"
#include "zefite/fs/ext2.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"

static vfs_mount_t g_mounts[VFS_MAX_MOUNTS];
static vfs_file_t g_file_table[VFS_MAX_OPEN_FILES];
static vfs_node_t g_node_pool[VFS_MAX_NODES];
static ext2_fs_t g_ext2_mount_pool[VFS_MAX_MOUNTS];
static spinlock_t g_vfs_lock = SPINLOCK_INIT;

/* Forward declarations */
static const vfs_node_ops_t g_ext2_vnode_ops;
static int ext2_vfs_mount(device_t* dev, const char* mount_point, uint32_t flags, vfs_mount_t* out_mount);
static int ext2_vfs_unmount(vfs_mount_t* mount);
static int ext2_vfs_sync(vfs_mount_t* mount);
static int ext2_vfs_remount(vfs_mount_t* mount, uint32_t flags);

static vfs_fs_driver_t g_builtin_ext2_driver = {
    .name = "ext2",
    .mount = ext2_vfs_mount,
    .unmount = ext2_vfs_unmount,
    .sync = ext2_vfs_sync,
    .remount = ext2_vfs_remount
};
static const vfs_fs_driver_t* g_fs_drivers[8] = { &g_builtin_ext2_driver };
static size_t g_driver_count = 1;

static vfs_node_t* alloc_node_on_mount(vfs_mount_t* mount) {
    spinlock_acquire(&g_vfs_lock);
    for (size_t i = 0; i < VFS_MAX_NODES; i++) {
        if (g_node_pool[i].refcount == 0) {
            vfs_node_t* node = &g_node_pool[i];
            kmemset(node, 0, sizeof(*node));
            node->refcount = 1;
            node->mount = mount;
            spinlock_release(&g_vfs_lock);
            return node;
        }
    }
    spinlock_release(&g_vfs_lock);
    return NULL;
}

vfs_node_t* vfs_node_alloc(void) {
    return alloc_node_on_mount(NULL);
}

void vfs_node_ref(vfs_node_t* node) {
    if (node) {
        spinlock_acquire(&g_vfs_lock);
        node->refcount++;
        spinlock_release(&g_vfs_lock);
    }
}

static void release_node_locked(vfs_node_t* node) {
    if (node && node->refcount > 0) node->refcount--;
}

void vfs_node_release(vfs_node_t* node) {
    if (node) {
        spinlock_acquire(&g_vfs_lock);
        release_node_locked(node);
        spinlock_release(&g_vfs_lock);
    }
}

int vfs_init(void) {
    spinlock_init(&g_vfs_lock);
    kmemset(g_mounts, 0, sizeof(g_mounts));
    kmemset(g_file_table, 0, sizeof(g_file_table));
    kmemset(g_node_pool, 0, sizeof(g_node_pool));
    kmemset(g_ext2_mount_pool, 0, sizeof(g_ext2_mount_pool));
    g_fs_drivers[0] = &g_builtin_ext2_driver;
    g_driver_count = 1;
    return EOK;
}

int vfs_register_fs(vfs_fs_driver_t* driver) {
    if (!driver || driver->name[0] == '\0') {
        return -EINVAL;
    }
    spinlock_acquire(&g_vfs_lock);
    for (size_t i = 0; i < g_driver_count; i++) {
        if (kstrcmp(g_fs_drivers[i]->name, driver->name) == 0) {
            spinlock_release(&g_vfs_lock);
            return -EEXIST;
        }
    }
    if (g_driver_count >= sizeof(g_fs_drivers) / sizeof(g_fs_drivers[0])) {
        spinlock_release(&g_vfs_lock);
        return -ENOSPC;
    }
    g_fs_drivers[g_driver_count++] = driver;
    spinlock_release(&g_vfs_lock);
    return EOK;
}

static const vfs_fs_driver_t* find_driver(const char* name) {
    for (size_t i = 0; i < g_driver_count; i++) {
        if (kstrcmp(g_fs_drivers[i]->name, name) == 0) {
            return g_fs_drivers[i];
        }
    }
    return NULL;
}

/* Locate longest-prefix mount matching path */
static vfs_mount_t* find_mount_for_path(const char* path, size_t* out_prefix_len) {
    vfs_mount_t* best_match = NULL;
    size_t max_len = 0;

    for (size_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].state != VFS_MOUNT_FREE) {
            const char* mp = g_mounts[i].mount_path;
            size_t mplen = kstrlen(mp);

            if (kstrncmp(path, mp, mplen) == 0) {
                if (path[mplen] == '/' || path[mplen] == '\0' || mplen == 1) {
                    if (mplen > max_len || best_match == NULL) {
                        max_len = mplen;
                        best_match = &g_mounts[i];
                    }
                }
            }
        }
    }

    if (out_prefix_len) {
        *out_prefix_len = max_len;
    }
    return best_match;
}

/* Resolve a path to its vnode */
int vfs_resolve_node(const char* path, vfs_node_t** out_node) {
    if (!path || !out_node || path[0] != '/') {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    size_t prefix_len = 0;
    vfs_mount_t* mnt = find_mount_for_path(path, &prefix_len);
    if (!mnt || mnt->state != VFS_MOUNT_ACTIVE) {
        spinlock_release(&g_vfs_lock);
        return mnt ? -EBUSY : -ENOENT;
    }

    vfs_node_t* curr = mnt->root_node;
    curr->refcount++;
    spinlock_release(&g_vfs_lock);

    const char* subpath = path + prefix_len;
    while (*subpath == '/') {
        subpath++;
    }

    if (*subpath == '\0') {
        *out_node = curr;
        return EOK;
    }

    char component[VFS_NAME_MAX + 1];

    while (*subpath != '\0') {
        size_t len = 0;
        while (subpath[len] != '\0' && subpath[len] != '/') {
            if (len >= VFS_NAME_MAX) {
                vfs_node_release(curr);
                return -ENAMETOOLONG;
            }
            component[len] = subpath[len];
            len++;
        }
        component[len] = '\0';
        subpath += len;
        while (*subpath == '/') {
            subpath++;
        }

        if (!curr->ops || !curr->ops->lookup) {
            vfs_node_release(curr);
            return -ENOTDIR;
        }

        vfs_node_t* next_node = NULL;
        int err = curr->ops->lookup(curr, component, &next_node);
        vfs_node_release(curr);
        if (err != EOK) {
            return err;
        }
        curr = next_node;
    }

    *out_node = curr;
    return EOK;
}

static vfs_mount_t* find_mount_exact(const char* path) {
    for (size_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].state != VFS_MOUNT_FREE && kstrcmp(g_mounts[i].mount_path, path) == 0)
            return &g_mounts[i];
    }
    return NULL;
}

int vfs_remount(const char* mount_point, uint32_t new_flags) {
    if (!mount_point || mount_point[0] != '/') {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    vfs_mount_t* target = find_mount_exact(mount_point);
    if (!target || target->state != VFS_MOUNT_ACTIVE) {
        spinlock_release(&g_vfs_lock);
        return target ? -EBUSY : -ENOENT;
    }

    /* Cannot remount hardware read-only device as read-write */
    if (!(new_flags & VFS_MNT_RDONLY) && target->dev && (target->dev->flags & DEV_FLAG_READONLY)) {
        spinlock_release(&g_vfs_lock);
        return -EROFS;
    }

    int err = EOK;
    if (target->driver->remount) {
        err = target->driver->remount(target, new_flags);
    } else if ((new_flags & VFS_MNT_RDONLY) && !(target->flags & VFS_MNT_RDONLY) &&
               target->driver->sync) {
        err = target->driver->sync(target);
    }
    if (err == EOK) target->flags = new_flags;
    spinlock_release(&g_vfs_lock);
    return err;
}

int vfs_sync(const char* mount_point) {
    int first_error = EOK;
    spinlock_acquire(&g_vfs_lock);
    for (size_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].state != VFS_MOUNT_FREE) {
            if (mount_point == NULL || kstrcmp(g_mounts[i].mount_path, mount_point) == 0) {
                vfs_mount_t* mnt = &g_mounts[i];
                if (mnt->state != VFS_MOUNT_ACTIVE) {
                    if (first_error == EOK) first_error = -EBUSY;
                    continue;
                }
                if (mnt->driver && mnt->driver->sync) {
                    int err = mnt->driver->sync(mnt);
                    if (first_error == EOK) first_error = err;
                }
            }
        }
    }
    spinlock_release(&g_vfs_lock);
    return first_error;
}

int vfs_mount(const char* dev_name, const char* mount_point, const char* fs_type, uint32_t flags) {
    if (!mount_point || mount_point[0] != '/') {
        return -EINVAL;
    }

    if (kstrlen(mount_point) >= VFS_PATH_MAX) return -ENAMETOOLONG;

    /* Handle dynamic remount request */
    if (flags & VFS_MNT_REMOUNT) {
        return vfs_remount(mount_point, flags);
    }

    if (!dev_name || !fs_type) {
        return -EINVAL;
    }

    device_t* dev = device_acquire_by_name(dev_name);
    if (!dev) {
        return -ENODEV;
    }

    /* If block device is hardware read-only, enforce VFS_MNT_RDONLY */
    if (dev->flags & DEV_FLAG_READONLY) {
        flags |= VFS_MNT_RDONLY;
    }

    /* If mounting a submount (not root "/"), verify target mount point directory exists */
    vfs_node_t* covered_node = NULL;
    if (kstrcmp(mount_point, "/") != 0) {
        int r_err = vfs_resolve_node(mount_point, &covered_node);
        if (r_err != EOK) {
            device_release(dev);
            return r_err;
        }
        if (covered_node->type != VFS_NODE_DIR) {
            vfs_node_release(covered_node);
            device_release(dev);
            return -ENOTDIR;
        }
    }

    spinlock_acquire(&g_vfs_lock);
    const vfs_fs_driver_t* driver = find_driver(fs_type);
    if (!driver) {
        spinlock_release(&g_vfs_lock);
        if (covered_node) {
            vfs_node_release(covered_node);
        }
        device_release(dev);
        return -ENODEV;
    }

    /* Check if mount point is already mounted */
    if (find_mount_exact(mount_point) ||
        (covered_node && find_mount_for_path(mount_point, NULL) != covered_node->mount)) {
        spinlock_release(&g_vfs_lock);
        if (covered_node) vfs_node_release(covered_node);
        device_release(dev);
        return -EBUSY;
    }

    /* Locate available mount slot */
    int slot = -1;
    for (size_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].state == VFS_MOUNT_FREE) {
            slot = (int)i;
            break;
        }
    }
    if (slot == -1) {
        spinlock_release(&g_vfs_lock);
        if (covered_node) {
            vfs_node_release(covered_node);
        }
        device_release(dev);
        return -ENOSPC;
    }

    vfs_mount_t* mnt = &g_mounts[slot];
    kmemset(mnt, 0, sizeof(*mnt));
    kstrlcpy(mnt->mount_path, mount_point, VFS_PATH_MAX);
    mnt->dev = dev;
    mnt->driver = driver;
    mnt->flags = flags;
    mnt->covered_node = covered_node;
    mnt->state = VFS_MOUNT_ATTACHING;

    spinlock_release(&g_vfs_lock);

    /* Delegate mount to driver */
    int err = driver->mount(dev, mount_point, flags, mnt);
    spinlock_acquire(&g_vfs_lock);
    if (err == EOK && !mnt->root_node) err = -EIO;
    if (err != EOK) {
        kmemset(mnt, 0, sizeof(*mnt));
        spinlock_release(&g_vfs_lock);
        if (covered_node) {
            vfs_node_release(covered_node);
        }
        device_release(dev);
        return err;
    }
    mnt->state = VFS_MOUNT_ACTIVE;
    spinlock_release(&g_vfs_lock);
    return EOK;
}

int vfs_unmount(const char* mount_point) {
    if (!mount_point || mount_point[0] != '/') {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    vfs_mount_t* target = find_mount_exact(mount_point);
    if (!target || target->state != VFS_MOUNT_ACTIVE) {
        spinlock_release(&g_vfs_lock);
        return target ? -EBUSY : -ENOENT;
    }

    /* Check 1: If any other active mount is nested under this mount, reject with -EBUSY */
    size_t target_len = kstrlen(mount_point);
    for (size_t i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (g_mounts[i].state != VFS_MOUNT_FREE && &g_mounts[i] != target) {
            const char* other_path = g_mounts[i].mount_path;
            if (target_len == 1 && mount_point[0] == '/') {
                /* Target is root '/', any other mount is a child mount! */
                spinlock_release(&g_vfs_lock);
                return -EBUSY;
            } else if (kstrncmp(other_path, mount_point, target_len) == 0 &&
                       (other_path[target_len] == '/' || other_path[target_len] == '\0')) {
                spinlock_release(&g_vfs_lock);
                return -EBUSY;
            }
        }
    }

    /* Check 2: Check if any active files belong to this mount */
    for (size_t i = 0; i < VFS_MAX_OPEN_FILES; i++) {
        if (g_file_table[i].is_open && g_file_table[i].node && g_file_table[i].node->mount == target) {
            spinlock_release(&g_vfs_lock);
            return -EBUSY;
        }
    }

    if (target->root_node->refcount > 1) {
        spinlock_release(&g_vfs_lock);
        return -EBUSY;
    }
    /* The mount owns one reference to its root. Other vnodes must be idle. */
    for (size_t i = 0; i < VFS_MAX_NODES; i++) {
        if (g_node_pool[i].mount == target && &g_node_pool[i] != target->root_node) {
            if (g_node_pool[i].refcount > 0) {
                spinlock_release(&g_vfs_lock);
                return -EBUSY;
            }
        }
    }

    target->state = VFS_MOUNT_DETACHING;
    spinlock_release(&g_vfs_lock);
    int err = target->driver->sync ? target->driver->sync(target) : EOK;
    if (err == EOK) err = target->driver->unmount(target);
    spinlock_acquire(&g_vfs_lock);
    if (err != EOK) {
        target->state = VFS_MOUNT_ACTIVE;
        spinlock_release(&g_vfs_lock);
        return err;
    }
    device_t* dev = target->dev;
    release_node_locked(target->root_node);
    release_node_locked(target->covered_node);
    kmemset(target, 0, sizeof(*target));
    spinlock_release(&g_vfs_lock);

    if (dev) {
        device_release(dev);
    }

    return EOK;
}

static void split_vfs_path(const char* path, char* parent, char* filename) {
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
        kstrcpy(parent, "/");
        kstrncpy(filename, path + 1, len - 1);
        filename[len - 1] = '\0';
    } else {
        kstrncpy(parent, path, last_slash);
        parent[last_slash] = '\0';
        kstrncpy(filename, path + last_slash + 1, len - last_slash - 1);
        filename[len - last_slash - 1] = '\0';
    }
}

int vfs_file_alloc(vfs_node_t* node, uint32_t flags, vfs_file_t** out_file) {
    if (!node || !out_file) {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    int slot = -1;
    for (size_t i = 0; i < VFS_MAX_OPEN_FILES; i++) {
        if (!g_file_table[i].is_open) {
            slot = (int)i;
            break;
        }
    }

    if (slot == -1) {
        spinlock_release(&g_vfs_lock);
        return -ENFILE;
    }

    vfs_file_t* file = &g_file_table[slot];
    file->node = node;
    file->flags = flags;
    file->offset = 0;
    file->refcount = 1;
    file->is_open = true;
    spinlock_init(&file->io_lock);

    if (flags & VFS_O_APPEND) {
        file->offset = node->size;
    }

    spinlock_release(&g_vfs_lock);
    *out_file = file;
    return EOK;
}

int vfs_open(const char* path, uint32_t flags, uint16_t mode, vfs_file_t** out_file) {
    if (!path || !out_file || path[0] != '/') {
        return -EINVAL;
    }
    *out_file = NULL;

    vfs_node_t* node = NULL;
    int err = vfs_resolve_node(path, &node);

    if (err == -ENOENT && (flags & VFS_O_CREAT)) {
        char parent[VFS_PATH_MAX];
        char filename[VFS_NAME_MAX + 1];
        split_vfs_path(path, parent, filename);

        vfs_node_t* parent_node = NULL;
        err = vfs_resolve_node(parent, &parent_node);
        if (err != EOK) {
            return err;
        }

        if (parent_node->mount && (parent_node->mount->flags & VFS_MNT_RDONLY)) {
            vfs_node_release(parent_node);
            return -EROFS;
        }

        if (!parent_node->ops || !parent_node->ops->create) {
            vfs_node_release(parent_node);
            return -EACCES;
        }

        err = parent_node->ops->create(parent_node, filename, mode, &node);
        vfs_node_release(parent_node);
        if (err != EOK) {
            return err;
        }
    } else if (err != EOK) {
        return err;
    } else if ((flags & VFS_O_CREAT) && (flags & VFS_O_EXCL)) {
        vfs_node_release(node);
        return -EEXIST;
    }

    /* Check read-only mount on existing node if write access is requested */
    if ((flags & (VFS_O_WRONLY | VFS_O_CREAT | VFS_O_TRUNC)) &&
        node->mount && (node->mount->flags & VFS_MNT_RDONLY)) {
        vfs_node_release(node);
        return -EROFS;
    }

    vfs_file_t* file = NULL;
    err = vfs_file_alloc(node, flags, &file);
    if (err != EOK) {
        vfs_node_release(node);
        return err;
    }


    if (node->ops && node->ops->open) {
        err = node->ops->open(node, flags);
        if (err != EOK) {
            vfs_close(file);
            return err;
        }
    }

    *out_file = file;
    return EOK;
}

int vfs_file_ref(vfs_file_t* file) {
    if (!file) {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    if (!file->is_open || file->refcount == 0) {
        spinlock_release(&g_vfs_lock);
        return -EBADF;
    }
    file->refcount++;
    spinlock_release(&g_vfs_lock);
    return EOK;
}

uint32_t vfs_file_get_ref_count(const vfs_file_t* file) {
    if (!file) {
        return 0;
    }

    spinlock_acquire(&g_vfs_lock);
    uint32_t count = file->is_open ? file->refcount : 0;
    spinlock_release(&g_vfs_lock);
    return count;
}

int vfs_close(vfs_file_t* file) {
    if (!file) {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    if (!file->is_open) {
        spinlock_release(&g_vfs_lock);
        return -EBADF;
    }

    if (file->refcount > 0) {
        file->refcount--;
    }
    if (file->refcount > 0) {
        spinlock_release(&g_vfs_lock);
        return EOK;
    }

    file->is_open = false;
    vfs_node_t* node = file->node;
    file->node = NULL;
    spinlock_release(&g_vfs_lock);

    if (node) {
        if (node->ops && node->ops->close) {
            node->ops->close(node);
        }
        vfs_node_release(node);
    }

    return EOK;
}

static int vfs_file_acquire_io(vfs_file_t* file, uint32_t required_flag, vfs_node_t** out_node) {
    if (!file || !out_node) {
        return -EINVAL;
    }

    spinlock_acquire(&g_vfs_lock);
    if (!file->is_open || !file->node || file->refcount == 0) {
        spinlock_release(&g_vfs_lock);
        return -EBADF;
    }
    if (required_flag != 0 && !(file->flags & required_flag)) {
        spinlock_release(&g_vfs_lock);
        return -EBADF;
    }
    if (required_flag == VFS_O_WRONLY &&
        file->node->mount && (file->node->mount->flags & VFS_MNT_RDONLY)) {
        spinlock_release(&g_vfs_lock);
        return -EROFS;
    }
    file->refcount++;
    *out_node = file->node;
    spinlock_release(&g_vfs_lock);
    return EOK;
}

static int vfs_compute_seek_target(uint64_t base, int64_t offset, uint64_t* out_target) {
    if (offset >= 0) {
        uint64_t delta = (uint64_t)offset;
        if (base > (uint64_t)INT64_MAX || delta > (uint64_t)INT64_MAX - base) {
            return -EINVAL;
        }
        *out_target = base + delta;
    } else {
        uint64_t back = (uint64_t)(-(offset + 1)) + 1ULL;
        if (back > base) {
            return -EINVAL;
        }
        *out_target = base - back;
    }
    return EOK;
}

int vfs_read(vfs_file_t* file, void* buf, size_t count, size_t* bytes_read) {
    if (!file || !buf || !bytes_read) {
        return -EINVAL;
    }

    vfs_node_t* node = NULL;
    int err = vfs_file_acquire_io(file, VFS_O_RDONLY, &node);
    if (err != EOK) {
        return err;
    }

    if (!node->ops || !node->ops->read) {
        (void)vfs_close(file);
        return -ENOSYS;
    }

    spinlock_acquire(&file->io_lock);
    uint64_t op_offset = file->offset;
    size_t actual_read = 0;
    err = node->ops->read(node, op_offset, buf, count, &actual_read);
    if (err == EOK) {
        file->offset = op_offset + actual_read;
        *bytes_read = actual_read;
    }
    spinlock_release(&file->io_lock);

    (void)vfs_close(file);
    return err;
}

int vfs_write(vfs_file_t* file, const void* buf, size_t count, size_t* bytes_written) {
    if (!file || !buf || !bytes_written) {
        return -EINVAL;
    }

    vfs_node_t* node = NULL;
    int err = vfs_file_acquire_io(file, VFS_O_WRONLY, &node);
    if (err != EOK) {
        return err;
    }

    if (!node->ops || !node->ops->write) {
        (void)vfs_close(file);
        return -ENOSYS;
    }

    spinlock_acquire(&file->io_lock);
    uint64_t op_offset = (file->flags & VFS_O_APPEND) ? node->size : file->offset;
    size_t actual_written = 0;
    err = node->ops->write(node, op_offset, buf, count, &actual_written);
    if (err == EOK) {
        file->offset = op_offset + actual_written;
        *bytes_written = actual_written;
    }
    spinlock_release(&file->io_lock);

    (void)vfs_close(file);
    return err;
}

int vfs_seek(vfs_file_t* file, int64_t offset, int whence, uint64_t* new_offset) {
    if (!file) {
        return -EBADF;
    }

    vfs_node_t* node = NULL;
    int err = vfs_file_acquire_io(file, 0, &node);
    if (err != EOK) {
        return err;
    }

    spinlock_acquire(&file->io_lock);
    uint64_t target = 0;
    switch (whence) {
        case VFS_SEEK_SET:
            err = (offset < 0) ? -EINVAL : EOK;
            target = (err == EOK) ? (uint64_t)offset : 0;
            break;
        case VFS_SEEK_CUR:
            err = vfs_compute_seek_target(file->offset, offset, &target);
            break;
        case VFS_SEEK_END:
            err = vfs_compute_seek_target(node->size, offset, &target);
            break;
        default:
            err = -EINVAL;
            break;
    }

    if (err == EOK) {
        file->offset = target;
        if (new_offset) {
            *new_offset = target;
        }
    }
    spinlock_release(&file->io_lock);

    (void)vfs_close(file);
    return err;
}

int vfs_mkdir(const char* path, uint16_t mode) {
    if (!path || path[0] != '/') {
        return -EINVAL;
    }

    char parent[VFS_PATH_MAX];
    char dirname[VFS_NAME_MAX + 1];
    split_vfs_path(path, parent, dirname);

    vfs_node_t* parent_node = NULL;
    int err = vfs_resolve_node(parent, &parent_node);
    if (err != EOK) {
        return err;
    }

    if (parent_node->mount && (parent_node->mount->flags & VFS_MNT_RDONLY)) {
        vfs_node_release(parent_node);
        return -EROFS;
    }

    if (!parent_node->ops || !parent_node->ops->mkdir) {
        vfs_node_release(parent_node);
        return -EACCES;
    }

    err = parent_node->ops->mkdir(parent_node, dirname, mode);
    vfs_node_release(parent_node);
    return err;
}

int vfs_stat(const char* path, vfs_stat_t* out_stat) {
    if (!path || !out_stat) {
        return -EINVAL;
    }
    vfs_node_t* node = NULL;
    int err = vfs_resolve_node(path, &node);
    if (err != EOK) {
        return err;
    }

    if (node->ops && node->ops->stat) {
        err = node->ops->stat(node, out_stat);
    } else {
        out_stat->inode_num = node->inode_num;
        out_stat->mode = node->mode;
        out_stat->uid = node->uid;
        out_stat->gid = node->gid;
        out_stat->size = node->size;
        out_stat->links_count = 1;
        err = EOK;
    }

    vfs_node_release(node);
    return err;
}

/* ========================================================================= */
/* ext2 VFS Driver Implementation                                           */
/* ========================================================================= */

static int ext2_vfs_node_read(vfs_node_t* node, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    ext2_fs_t* fs = (ext2_fs_t*)node->mount->fs_data;
    ext2_inode_t ino;
    int err = ext2_read_inode(fs, node->inode_num, &ino);
    if (err != EOK) {
        return err;
    }
    return ext2_read_file(fs, &ino, offset, buf, count, bytes_read);
}

static int ext2_vfs_node_write(vfs_node_t* node, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    ext2_fs_t* fs = (ext2_fs_t*)node->mount->fs_data;
    int err = ext2_write_file(fs, node->inode_num, offset, buf, count, bytes_written);
    if (err == EOK) {
        if (offset + *bytes_written > node->size) {
            node->size = offset + *bytes_written;
        }
    }
    return err;
}

static int ext2_vfs_node_lookup(vfs_node_t* dir, const char* name, vfs_node_t** out_node) {
    ext2_fs_t* fs = (ext2_fs_t*)dir->mount->fs_data;
    ext2_inode_t dir_ino;
    int err = ext2_read_inode(fs, dir->inode_num, &dir_ino);
    if (err != EOK) {
        return err;
    }

    uint32_t target_ino_num = 0;
    err = ext2_lookup(fs, &dir_ino, name, &target_ino_num);
    if (err != EOK) {
        return err;
    }

    ext2_inode_t target_ino;
    err = ext2_read_inode(fs, target_ino_num, &target_ino);
    if (err != EOK) {
        return err;
    }

    vfs_node_t* node = alloc_node_on_mount(dir->mount);
    if (!node) {
        return -ENOMEM;
    }

    kstrlcpy(node->name, name, VFS_NAME_MAX);
    node->inode_num = target_ino_num;
    node->size = target_ino.i_size;
    node->mode = target_ino.i_mode;
    node->uid = target_ino.i_uid;
    node->gid = target_ino.i_gid;
    node->ops = &g_ext2_vnode_ops;

    if ((target_ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR) {
        node->type = VFS_NODE_DIR;
    } else {
        node->type = VFS_NODE_FILE;
    }

    *out_node = node;
    return EOK;
}

static int ext2_vfs_node_create(vfs_node_t* dir, const char* name, uint16_t mode, vfs_node_t** out_node) {
    ext2_fs_t* fs = (ext2_fs_t*)dir->mount->fs_data;

    uint32_t new_ino = 0;
    int err = ext2_alloc_inode(fs, false, &new_ino);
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

    err = ext2_add_dir_entry(fs, dir->inode_num, name, new_ino, EXT2_FT_REG_FILE);
    if (err != EOK) {
        ext2_free_inode(fs, new_ino);
        return err;
    }

    return ext2_vfs_node_lookup(dir, name, out_node);
}

static int ext2_vfs_node_mkdir(vfs_node_t* dir, const char* name, uint16_t mode) {
    ext2_fs_t* fs = (ext2_fs_t*)dir->mount->fs_data;
    return ext2_mkdir_entry(fs, dir->inode_num, name, mode);
}

static int ext2_vfs_node_stat(vfs_node_t* node, vfs_stat_t* out_stat) {
    ext2_fs_t* fs = (ext2_fs_t*)node->mount->fs_data;
    ext2_inode_t ino;
    int err = ext2_read_inode(fs, node->inode_num, &ino);
    if (err != EOK) {
        return err;
    }

    out_stat->inode_num = node->inode_num;
    out_stat->mode = ino.i_mode;
    out_stat->uid = ino.i_uid;
    out_stat->gid = ino.i_gid;
    out_stat->size = ino.i_size;
    out_stat->links_count = ino.i_links_count;
    out_stat->atime = ino.i_atime;
    out_stat->mtime = ino.i_mtime;
    out_stat->ctime = ino.i_ctime;
    return EOK;
}

static const vfs_node_ops_t g_ext2_vnode_ops = {
    .open = NULL,
    .close = NULL,
    .read = ext2_vfs_node_read,
    .write = ext2_vfs_node_write,
    .lookup = ext2_vfs_node_lookup,
    .create = ext2_vfs_node_create,
    .mkdir = ext2_vfs_node_mkdir,
    .stat = ext2_vfs_node_stat
};



static int ext2_vfs_mount(device_t* dev, const char* mount_point, uint32_t flags, vfs_mount_t* out_mount) {
    (void)mount_point;

    /* The reserved VFS slot owns the corresponding ext2 context until detach. */
    ext2_fs_t* fs = &g_ext2_mount_pool[out_mount - g_mounts];
    vfs_node_t* root = alloc_node_on_mount(out_mount);
    if (!root) return -ENOMEM;
    int err = ext2_mount_mode(dev, fs, (flags & VFS_MNT_RDONLY) != 0);
    if (err != EOK) {
        vfs_node_release(root);
        return err;
    }

    kstrlcpy(root->name, "/", VFS_NAME_MAX);
    root->type = VFS_NODE_DIR;
    root->inode_num = EXT2_ROOT_INO;
    root->mode = 0755;
    root->size = fs->block_size;
    root->ops = &g_ext2_vnode_ops;

    out_mount->fs_data = fs;
    out_mount->root_node = root;
    return EOK;
}

static int ext2_vfs_unmount(vfs_mount_t* mount) {
    if (!mount || !mount->fs_data) {
        return -EINVAL;
    }
    return ext2_unmount(mount->fs_data);
}

static int ext2_vfs_sync(vfs_mount_t* mount) {
    if (!mount || !mount->fs_data) {
        return -EINVAL;
    }
    return ext2_sync(mount->fs_data);
}
static int ext2_vfs_remount(vfs_mount_t* mount, uint32_t flags) {
    return ext2_set_read_only(mount->fs_data, (flags & VFS_MNT_RDONLY) != 0);
}
