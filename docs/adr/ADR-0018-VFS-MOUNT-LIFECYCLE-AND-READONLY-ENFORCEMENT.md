# ADR-0018: VFS Mount Lifecycle, Remounting, and Read-Only Enforcement

## Status
Accepted

## Context
In Phase S07, Zefite OS implemented the core Virtual Filesystem (VFS) interface, basic root mounting (`/`), active vnode reference tracking, open file handle management, and capability syscall integration.
Phase S08 extends this architecture to complete the storage lifecycle management required for production operation:
1. **Read-Only Mount Enforcement (`VFS_MNT_RDONLY`)**: System root or specific volumes may be mounted read-only (e.g. recovery disks, live CDs, secure system partitions). Any mutating operation (`open` for write, file creation, truncation, directory creation) must fail closed with `-EROFS`.
2. **Dynamic Remounting (`vfs_remount`)**: The system must be capable of transitioning an active volume between Read-Only and Read-Write modes without unmounting (e.g. during system maintenance or when root remounts read-write after boot integrity validation).
3. **Sub-mount Resolution and Mount Stacking**: Systems mount secondary block devices at hierarchical mount points (e.g. `/mnt`, `/var`, `/home`). The path resolution engine must cross mount boundaries cleanly while resolving canonical paths and parent (`..`) traversals.
4. **Unmount Safety and Cascading Invalidation**: Unmounting a volume must strictly reject busy conditions (`-EBUSY` when open files, active vnodes, or child sub-mounts exist), flush dirty block caches, release cached vnodes, and detach the concrete filesystem state without memory or resource leaks.
5. **Privilege & System Call Integration**: Mounting and unmounting operations manipulate core system storage topography; they must be guarded by capability permissions or system-level administrative checks.

## Decision Drivers
- **Fail-Closed Security**: Prevent unauthorized or accidental disk mutations when mounted with `VFS_MNT_RDONLY`.
- **Clean Sub-Mount Traversal**: Allow path resolution to cross mount points seamlessly without hardcoded paths.
- **Leak-Free Teardown**: Ensure unmount properly syncs filesystem metadata, flushes dirty blocks, and releases all allocated memory and device bindings.
- **Zero Emojis & Clean-Room**: Adhere strictly to project coding standards and independent microkernel engineering.

## Architecture and Design

### 1. Mount Flags and State Representation
Mount flags in `kernel/include/zefite/vfs.h`:
```c
#define VFS_MNT_RDONLY      0x0001  /* Read-only filesystem */
#define VFS_MNT_NOSUID      0x0002  /* Disallow setuid execution */
#define VFS_MNT_NODEV       0x0004  /* Disallow device access */
#define VFS_MNT_REMOUNT     0x0020  /* Remount active filesystem */
```
Each `vfs_mount_t` tracks:
- `char mount_path[VFS_PATH_MAX]`: Absolute path where mounted.
- `vfs_node_t* covered_node`: The directory vnode in the parent filesystem that is covered by this mount.
- `vfs_node_t* root_node`: The root vnode of the mounted filesystem.
- `uint32_t flags`: Active mount flags (including `VFS_MNT_RDONLY`).
- `vfs_mount_state_t state`: Free, attaching, active or detaching. The VFS lock protects state transitions and vnode reference counts.

The VFS reserves the path and slot before calling the mount driver. The built-in ext2 driver uses that slot's index for its private context. Lookup selects the longest reserved prefix and acquires a root reference only on an active mount. An attaching or detaching prefix returns `-EBUSY`, including when its parent contains an accessible directory of the same name.

Unmount accepts only the mount table's own root reference. It also checks for child reservations, open files and referenced child vnodes. It marks the mount detaching under the same lock, then releases the lock for sync and unmount callbacks. A callback error restores the active mount. Success releases the root and covered references under the lock before recycling the slot. A caller duplicating a vnode reference must already own a live reference.

### 2. Read-Only Write Path Protection
All mutating operations check the target mount's flags:
- `vfs_open`: If flags contain `VFS_O_WRONLY`, `VFS_O_RDWR`, `VFS_O_CREAT`, or `VFS_O_TRUNC`, check `if (mount->flags & VFS_MNT_RDONLY) return -EROFS;`.
- `vfs_write`: `if (file->node->mount->flags & VFS_MNT_RDONLY) return -EROFS;`.
- `vfs_mkdir`: `if (parent_node->mount->flags & VFS_MNT_RDONLY) return -EROFS;`.

### 3. Dynamic Remount (`vfs_remount`)
```c
int vfs_remount(const char* mount_point, uint32_t new_flags);
```
- Locates the active mount.
- If transitioning from Read-Write to Read-Only (`VFS_MNT_RDONLY`), triggers filesystem synchronization (`fs_ops->sync`) to flush all dirty blocks and metadata before locking the mount as read-only.
- Updates `mount->flags`.

The ext2 driver keeps the effective read-only mode in its mounted instance. A read-only mount, sync or unmount leaves the device untouched. Before enabling writes, ext2 persists the active superblock marker. Before switching back to read-only it writes and flushes pending metadata and data, then persists the clean marker. The VFS publishes the new mode only after both the filesystem and device accept the transition. A failed unmount keeps the mount available for retry. If the device cannot confirm restoration of the active marker, ext2 rejects further mutations until a successful sync restores it.

### 4. Hierarchical Mount Hierarchy and Path Traversal
- Path resolution matches the longest mount prefix in the mount table.
- Sub-mounts can be mounted on any existing empty directory vnode (`covered_node`).
- When resolving a path that enters a mount point, resolution shifts to `mount->root`.
- When resolving `..` from the root of a mounted filesystem, resolution steps out to `covered_node->parent` in the parent mount.
- Unmounting checks whether any other active mount has its `covered_node` inside this mount; if so, returns `-EBUSY`.

### 5. System Call Integration
Syscalls `SYS_mount` and `SYS_umount` are added to the dispatch table:
- `SYS_mount(dev_name, mount_point, fs_type, flags)`: Validates user strings and registers mount.
- `SYS_umount(mount_point, flags)`: Validates path and unmounts volume cleanly.

## Consequences
- Full support for read-only root and secondary file partitions.
- Prevents filesystem corruption during maintenance and shutdown via structured unmounting.
- Enables safe dual-boot and immutable system installations.
