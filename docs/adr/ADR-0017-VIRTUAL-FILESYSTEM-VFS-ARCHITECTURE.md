# ADR-0017: Virtual Filesystem (VFS) Architecture and System Call Integration

## Status
Accepted

## Context
Operating systems require an abstraction layer between user-space system calls (`open`, `read`, `write`, `close`, `seek`) and underlying filesystem implementations (ext2, devfs, tmpfs). Without a Virtual Filesystem (VFS):
1. User applications would need filesystem-specific APIs, preventing uniform directory trees and cross-volume mounts.
2. Capability handle tables would lack a uniform file representation, forcing system calls to differentiate between storage backends.
3. Multiple filesystems could not be mounted simultaneously into a unified namespace hierarchy.

Zefite OS requires a thread-safe, modular Virtual Filesystem (VFS) that provides standard POSIX path resolution, hierarchical mounting, file descriptions, and capability integration.

## Decision
We implement the Virtual Filesystem in `kernel/include/zefite/vfs.h` and `kernel/core/vfs.c`:

### 1. Unified Namespace and Mount Table (`vfs_mount_t`)
- Supports hierarchical mount points (e.g. `/`, `/dev`, `/mnt/data`).
- Longest-prefix match resolves paths to the corresponding mounted filesystem instance.
- Filesystem drivers implement `vfs_fs_driver_t` (`mount`, `unmount`).

### 2. Vnode Abstraction (`vfs_node_t`, `vfs_node_ops_t`)
- Represents an active file or directory node in memory.
- Standard function pointers: `open`, `close`, `read`, `write`, `lookup`, `create`, `mkdir`.
- Node lifecycle is reference-counted (`refcount`) to prevent use-after-free conditions during concurrent file access or volume unmounting.

### 3. File Description (`vfs_file_t`)
- Represents an open file session with per-file seek offset (`offset`) and access flags (`VFS_O_RDONLY`, `VFS_O_WRONLY`, `VFS_O_RDWR`, `VFS_O_APPEND`, etc.).
- Bounded file table pool ensures predictable memory footprint.

### 4. Integration with Process Capability Security Model
- Added `CAP_TYPE_FILE` to `cap_type_t` in `kernel/include/zefite/capability.h`.
- `SYS_open` (`22`): Validates path buffer from user memory, resolves vnode, allocates `vfs_file_t`, and installs a capability token with `CAP_TYPE_FILE` and attenuated rights (`CAP_RIGHT_READ`, `CAP_RIGHT_WRITE`) into the calling process's handle table.
- `SYS_read` (`21`), `SYS_write` (`20`), and `SYS_close` (`23`): Inspect handle type; if `CAP_TYPE_FILE`, dispatch directly through VFS routines.

## Consequences
- **Positive**: Complete POSIX-compliant file I/O system calls available to user-space processes.
- **Positive**: Unified handle architecture: handles 0, 1, 2 represent console streams (`CAP_TYPE_CONSOLE`), while file handles represent `CAP_TYPE_FILE` and channel handles represent `CAP_TYPE_CHANNEL`.
- **Positive**: Extensible: Any filesystem (ext2, devfs, ramfs) mounts seamlessly into the directory tree.
- **Positive**: Memory-safe: Reference counting and bounded pools prevent resource exhaustion and dangling pointers.
