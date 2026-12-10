/* Reuse the registered mount test's in-memory device and filesystem fixture. */
#define main registered_vfs_mount_tests
#include "../tests/unit/fs/test_vfs_mount.c"
#undef main

int main(void) {
    static uint8_t before[DISK_TOTAL_BYTES];
    setup_mock_subsystems();
    setup_test_disks();
    memcpy(before, g_disk0, sizeof(before));
    int rc = vfs_mount("vblk0", "/", "ext2", VFS_MNT_RDONLY);
    if (rc != EOK) return 2;
    bool mount_changed = memcmp(before, g_disk0, sizeof(before)) != 0;
    static uint8_t mounted[DISK_TOTAL_BYTES];
    memcpy(mounted, g_disk0, sizeof(mounted));
    rc = vfs_unmount("/");
    if (rc != EOK) return 2;
    bool unmount_changed = memcmp(mounted, g_disk0, sizeof(mounted)) != 0;
    printf("Backing bytes changed on read-only mount: %d, on unmount: %d\n",
           mount_changed, unmount_changed);
    return mount_changed || unmount_changed;
}
