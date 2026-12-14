# Phase Report: FS06 - Serialize VFS Shared File Position and In-Flight Reference Retention

- **Phase ID:** `FS06` (High)
- **Branch:** `phase/e02-fs06-vfs-file-sync` (merged cleanly to `main`)
- **Coverage Items Addressed:** `audit/COVERAGE.tsv` items 245-246; `audit/FINDINGS.md` finding `FS06`
- **Status:** PASS (verified freestanding C17 `-Werror`, full host build & CTest `139/139`, clean `-DZEFITE_BUILD_TESTS=OFF` build, live USB QEMU headless + VGA boot, and `observe_boot.py`)

## 1. Objective & Root Cause

Eliminate unsynchronized offset updates and use-after-close windows on shared open file descriptions (`vfs_file_t`) across `vfs_read`, `vfs_write`, and `vfs_seek`:
1. Previously `vfs_read`, `vfs_write`, and `vfs_seek` read `file->is_open`, `file->node`, and `file->offset` and updated `file->offset` outside locking and without retaining `file`.
2. Concurrent calls over shared capability clones (`handle_table_clone` / `vfs_file_ref`) could tear `file->offset`, corrupt `VFS_O_APPEND` writes, overflow signed seek arithmetic, or race with `vfs_close` closing and freeing `file->node`.

## 2. Changes

- `kernel/include/zefite/fs/vfs.h`: Included `zefite/sync.h` and added `spinlock_t io_lock` to `struct vfs_file`.
- `kernel/fs/vfs.c`:
  - Initialized `file->io_lock` in `vfs_file_alloc`.
  - Added shared `vfs_file_acquire_io` validating open state, access flags (`VFS_O_RDONLY`/`VFS_O_WRONLY`), and `VFS_MNT_RDONLY` under `g_vfs_lock` while incrementing `file->refcount`.
  - Added overflow-safe `vfs_compute_seek_target` bounding positive/negative offsets within `[0, INT64_MAX]` without signed integer overflow UB.
  - Serialized offset snapshot, `node->ops->read`/`write` (plus `VFS_O_APPEND` sizing), and `file->offset` update under `file->io_lock`, releasing the retained `file` reference via `vfs_close(file)` only after unlocking `file->io_lock`.
- `tests/unit/fs/test_vfs.c`: Added `test_vfs_shared_description_and_inflight_close` testing cloned open file descriptions (`vfs_file_ref`), interleaved writes/seeks/reads, signed seek overflow `-EINVAL`, and concurrent last-holder `vfs_close` arriving mid-read (proving `node->ops->close` is deferred until `vfs_read` completes cleanly).

## 3. Verification Evidence & Measurements

| Check | Command | Result | Key Metrics / Output |
| :--- | :--- | :--- | :--- |
| Freestanding C17 `-Werror` Gate | `gcc -std=c17 -ffreestanding -mgeneral-regs-only ... -Werror -c kernel/fs/vfs.c` | PASS | 0 warnings, exit 0 |
| Full CMake + Ninja Build | `cmake --build build -j 4` | PASS | `683/683` incremental targets rebuilt cleanly |
| Host Test Suite (`ctest`) | `ctest --test-dir build -j 4 --output-on-failure && build/unit_tests_vfs.exe` | PASS | `139/139` passed (`16.31 sec`); `unit_tests_vfs.exe` 10/10 passed including `test_vfs_shared_description_and_inflight_close` |
| Production Clean Build | `cmake -S . -B build/fs06-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF && cmake --build build/fs06-clean -j 4` | PASS | `182/182` targets built; `SSE_REGS=0` |
| Artifact Determinism | `Get-FileHash build/{,fs06-clean/}zefite_kernel.bin build/{,fs06-clean/}BOOTX64.EFI` | PASS | `zefite_kernel.bin` (`13607360` bytes): `3505E0C09E81DBE2203D93195D683C68FEB7D0142EAA74312693C3197E489A6F`; `BOOTX64.EFI` (`642048` bytes): `49CC397876026DC7B0198690C426BF5764605ACF68208618B20F277B8EC1E325` |
| Live USB + QEMU + `observe_boot.py` | `scripts/build_usb_image.ps1`, `scripts/test_qemu_usb.ps1` (headless + `-Graphics`), `audit/observe_boot.py` | PASS | USB SHA-256 `E8A9E89A78650B18DC515408C457E1874B3E0182AA6B7BC761D4119624996269`; headless + 32-bpp VGA OK; `cr3="0x4000"`, `if_enabled=true`, `halted=1` |

## 4. Boundary Statement

- `FS06` changes and tests are complete and merged into `main`. Stopped at the `FS06` phase boundary awaiting owner authorization for the next audit phase (`FS05` / `NT03` / `NT04` / `BL02`).
