# Phase Report: FS05 - Provenance-Based Read-Only Internal Disk Enforcement Across All Storage Buses

- **Phase ID:** `FS05` (High)
- **Branch:** `phase/e03-fs05-provenance-ro` (merged cleanly to `main`)
- **Coverage Items Addressed:** `audit/COVERAGE.tsv` items 258-259, 305, 309-310; `audit/FINDINGS.md` finding `FS05`
- **Status:** PASS (verified freestanding C17 `-Werror`, full host build & CTest `139/139`, clean `-DZEFITE_BUILD_TESTS=OFF` build, live USB QEMU headless + VGA boot, and `observe_boot.py`)

## 1. Objective & Root Cause

Replace name-based (`hda`/`hdb`) internal-disk live-boot read-only enforcement with provenance-based enforcement across all storage buses (`ATA`, `AHCI`, `NVMe`, `VirtIO-Blk`, and partitions), armed before storage controller discovery, and clarify network fallback diagnostics when no hardware PCI NIC is present:
1. Previously internal-disk write blocking relied on fixed legacy device names (`hda`/`hdb`) and `live_policy` attachment happened after bus probing, leaving `ahci*`, `nvme*`, `vdblk*`, or partition devices exposed before protection attached.
2. Live-boot fallback network initialization (`init_network`) lacked an explicit hardware-absence diagnostic distinguishing software-emulated `net0` (no external link) from a hardware PCI NIC.

## 2. Changes

- `kernel/include/zefite/drivers/device.h` & `kernel/drivers/device.c`:
  - Added decoupled `device_register_policy_fn`, `device_write_guard_fn`, and `device_set_policy_hooks(reg_hook, unreg_hook, write_hook)`.
  - Wired `device_register` (before `dev->ops->open`), `device_unregister`, and `device_write` (before `(dev->flags & DEV_FLAG_READONLY)` check) to invoke registered policy hooks; reset hooks to `NULL` in `device_subsystem_init`.
- `kernel/include/zefite/live/live_policy.h` & `kernel/live/live_policy.c`:
  - Added `live_policy_classify_device` classifying `DEV_CLASS_BLOCK` devices by provenance (`usb0`/`live0` or `DEV_FLAG_REMOVABLE` -> `LIVE_MEDIA_BOOT_USB`; `DEV_FLAG_VIRTUAL` -> `LIVE_MEDIA_RAM_SCRATCH`; otherwise non-virtual, non-removable block devices including `ATA`, `AHCI`, `NVMe`, `VirtIO-Blk`, and inherited partitions -> `LIVE_MEDIA_INTERNAL_FIXED`).
  - Added parent provenance inheritance, retroactive `device_iterate` attachment on `live_policy_activate`, automatic tracking via `live_policy_on_device_registered` / `live_policy_on_device_unregistered`, direct write blocking via `live_policy_device_write_guard` returning `-EROFS`, and device-name lookup fallback in `live_policy_validate_mount_flags` / `live_policy_check_remount`.
- `kernel/kernel_main.c`:
  - Armed `live_policy_activate(live_policy_global(), true)` before `ata_subsystem_init()`, `ahci_init()`, `nvme_init()`, and `virtio_blk_init()` when `live_root_snapshot` is active, logging `[LIVE] Armed pre-discovery read-only internal-disk policy across storage buses`.
  - Removed fixed `"hda"`/`"hdb"` checks in `mount_legacy_root`.
  - Updated `init_network()` fallback diagnostic when `virtio_net_pci_init()` fails to `[NET] No hardware PCI NIC present; initialized software-emulated fallback (net0, no external link)`.
- `tests/unit/live/test_live_policy_and_recovery.c`:
  - Added `test_fs05_multibus_provenance_enforcement` testing disposable writable backends across `ata` (`hda`), `ahci` (`ahci0`), `nvme` (`nvme0n1`), `virtio_blk` (`vdblk0`), `usb1`, and virtual scratch (`vblk0`) across pre- and post-activation registration, verifying `-EROFS`, zero underlying `write_calls`, `total_blocked_writes == 4`, RW mount/remount rejection, and virtual scratch writability.

## 3. Verification Evidence & Measurements

| Check | Command | Result | Key Metrics / Output |
| :--- | :--- | :--- | :--- |
| Freestanding C17 `-Werror` Gate | `gcc -std=c17 -ffreestanding -mgeneral-regs-only ... -Werror -c kernel/drivers/device.c kernel/live/live_policy.c kernel/kernel_main.c` | PASS | 0 warnings, exit 0 |
| Full CMake + Ninja Build | `cmake --build build -j 4` | PASS | `2418/2418` targets built cleanly, exit 0 |
| Host Test Suite (`ctest`) | `ctest --test-dir build -j 4 --output-on-failure && build/unit_tests_live_policy_and_recovery.exe` | PASS | `139/139` passed (`20.13 sec`); `unit_tests_live_policy_and_recovery.exe` `[unit_tests_live_policy_and_recovery] ALL TESTS PASSED` |
| Production Clean Build | `cmake -S . -B build/fs05-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF && cmake --build build/fs05-clean -j 4` | PASS | `182/182` targets built; `SSE_REGS=0` (`objdump -d build/fs05-clean/zefite_kernel.exe`) |
| Artifact Determinism | `Get-FileHash build/zefite_kernel.bin,build/fs05-clean/zefite_kernel.bin,build/BOOTX64.EFI,build/fs05-clean/BOOTX64.EFI` | PASS | `zefite_kernel.bin` (`13607360` bytes): `3B21CFA91CB5526B4E5481315C22648E900D07E5731DA39FC6DE837455C5817A`; `BOOTX64.EFI` (`644096` bytes): `0CC35BD60CCDD6205388670A02E0EEA4F7A06B3A3456AAF6E70D59ABADAAFB52` |
| Live USB + QEMU + `observe_boot.py` | `scripts/build_usb_image.ps1`, `scripts/test_qemu_usb.ps1` (headless + `-Graphics`), `audit/observe_boot.py` | PASS | USB (`67108864` bytes) SHA-256 `96B77E7E265756622A8B1138480F1B264CE83BC4A2D8A54DD262DACBF98B7AE2`; headless + 1280x800 32-bpp VGA OK; `cr3="0x4000"`, `if_enabled=true`, `halted=1`; `[LIVE]`, `[NET]`, `[ZEFITE_KERNEL_BOOT_OK]` observed |

## 4. Boundary Statement

- `FS05` changes and tests are complete and merged into `main`. Stopped at the `FS05` phase boundary awaiting owner authorization for the next audit phase (`VM08` / `NT03` / `NT04` / `BL02` / `AR01` / `TE01`).
