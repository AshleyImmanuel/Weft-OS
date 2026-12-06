#include "zefite/live/root_snapshot.h"
#include "zefite/live/live_policy.h"
#include "zefite/live/usb_esp.h"
#include "zefite/drivers/vblk.h"
#include "zefite/fs/bcache.h"
#include "zefite/fs/vfs.h"

struct live_root_snapshot live_root_snapshot;
static vblk_device_t root_device;

static bool protect_fixed_disk(device_t *dev, void *context) {
    if (dev != &root_device.base && dev->dev_class == DEV_CLASS_BLOCK &&
        !(dev->flags & DEV_FLAG_REMOVABLE)) {
        int err = live_policy_register_device(live_policy_global(), dev, LIVE_MEDIA_INTERNAL_FIXED);
        if (err != EOK) {
            /* A full policy table must still leave every enumerated disk write-locked. */
            dev->flags |= DEV_FLAG_READONLY;
            *(int *)context = err;
        }
    }
    return true;
}

static int read_version(char *version, size_t capacity) {
    vfs_file_t *file;
    int err = vfs_open("/etc/version", VFS_O_RDONLY, 0, &file);
    if (err != EOK) return err;
    size_t nread = 0;
    if (file->node->type != VFS_NODE_FILE || !file->node->size) {
        err = -EBADMSG;
    } else if (file->node->size >= capacity) {
        err = -ENOSPC;
    } else {
        err = vfs_read(file, version, (size_t)file->node->size, &nread);
        if (err == EOK && nread != file->node->size) err = -EIO;
    }
    int close_err = vfs_close(file);
    if (err != EOK) return err;
    if (close_err != EOK) return close_err;
    if (nread && version[nread - 1] == '\n') nread--;
    if (nread && version[nread - 1] == '\r') nread--;
    if (!nread) return -EBADMSG;
    for (size_t i = 0; i < nread; ++i) {
        if ((uint8_t)version[i] < 0x20 || (uint8_t)version[i] > 0x7e) return -EBADMSG;
    }
    version[nread] = '\0';
    return EOK;
}

int live_root_mount(char *version, size_t capacity) {
    int err = live_policy_activate(live_policy_global(), true);
    if (err != EOK) return err;
    int protection_err = EOK;
    err = device_iterate(protect_fixed_disk, &protection_err);
    if (err != EOK) return err;
    if (protection_err != EOK) return protection_err;
    if (!version || !capacity || !live_root_snapshot.data || !live_root_snapshot.bytes) return -EINVAL;
    version[0] = '\0';
    if (device_lookup_by_name("live-root")) return -EBUSY;

    err = vblk_device_create(&root_device, "live-root", live_root_snapshot.data,
                             live_root_snapshot.bytes, ESP_SECTOR_SIZE, DEV_FLAG_READONLY);
    if (err != EOK) return err;
    err = vfs_mount(root_device.base.name, "/", "ext2", VFS_MNT_RDONLY);
    if (err == EOK) {
        err = read_version(version, capacity);
        if (err == EOK) return EOK;
        version[0] = '\0';
        int unmount_err = vfs_unmount("/");
        if (unmount_err != EOK) return unmount_err;
    }
    int cleanup_err = bcache_invalidate_device(&root_device.base, true);
    if (cleanup_err != EOK) return cleanup_err;
    cleanup_err = vblk_device_destroy(&root_device);
    return cleanup_err == EOK ? err : cleanup_err;
}
