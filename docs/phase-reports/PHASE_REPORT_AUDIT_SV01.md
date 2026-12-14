# Phase Report: SV01 - Service Launch Rollback, Worker Requirement, and Resource Ownership

- **Phase ID:** `SV01` (High)
- **Branch:** `phase/e01-sv01-service-rollback` (merged cleanly to `main`)
- **Coverage Items Addressed:** `audit/COVERAGE.tsv` items 339-340; `audit/FINDINGS.md` finding `SV01`
- **Status:** PASS (verified freestanding C17 `-Werror`, full host build & CTest `139/139`, clean `-DZEFITE_BUILD_TESTS=OFF` build, live USB QEMU headless + VGA boot, and `observe_boot.py`)

## 1. Objective & Root Cause

Fix incomplete cleanup and premature state transition in `service_launch_locked` (`kernel/sched/service.c`):
1. `service_launch_locked` previously ignored `thread_create` / `process_add_thread` failure, marking a service `SERVICE_STATE_RUNNING` and incrementing `active_service_count` without a worker thread.
2. Failed `handle_allocate` / `channel_endpoint_ref` / `srv_h` paths lacked full rollback across process, address space, and IPC channel endpoints, fabricating dummy handle indices (`100 + desc->id`).
3. Stopping or tearing down a service closed `desc->supervisor_endpoint` without closing `desc->supervisor_channel` in `kernel_process->handles`, leaking supervisor capability handles across restarts.
4. `service_launch_locked` redundantly allocated/unref'd a temporary `aspace` wrapper around `process_create_kernel`, bypassing direct `process_create_kernel(..., NULL)` single-owner initialization.

## 2. Changes

- `kernel/sched/service.c` & `kernel/include/zefite/sched/service.h`:
  - Added `service_release_supervisor_channel_locked(desc)` to close `desc->supervisor_channel` on `kernel_process->handles` and close `desc->supervisor_endpoint` cleanly on stop, non-restarting exit, flapping failure, unregister, and launch rollback.
  - Updated `service_launch_locked` to allocate `proc` directly via `process_create_kernel(desc->config.name, NULL)`, fail closed and roll back created endpoints/handles/processes on `srv_h == INVALID_HANDLE`, `sup_h == INVALID_HANDLE`, `thread_create == NULL`, or `process_add_thread != 0` (`desc->state = SERVICE_STATE_FAILED`, `desc->pid = PROCESS_INVALID_PID`).
  - Added `#if defined(ZEFITE_HOST_TEST) void service_set_host_fail_next_worker_create(bool fail)` for deterministic worker-failure testing.
- `tests/unit/sched/test_service_supervisor.c`: Added `test_worker_creation_failure_rollback_and_handle_cleanup` verifying `-ENOMEM` rollback, zero leaked active services/processes/PMM frames, recovery on retry, and 20 start/stop cycles without `kernel_process` handle exhaustion.

## 3. Verification Evidence & Measurements

| Check | Command | Result | Key Metrics / Output |
| :--- | :--- | :--- | :--- |
| Freestanding C17 `-Werror` Gate | `gcc -std=c17 -ffreestanding -mgeneral-regs-only ... -Werror -c kernel/sched/service.c` | PASS | 0 warnings, exit 0 |
| Full CMake + Ninja Build | `cmake --build build -j 4` | PASS | `326/326` incremental targets rebuilt cleanly |
| Host Test Suite (`ctest`) | `ctest --test-dir build -j 4 --output-on-failure && build/unit_tests_service_supervisor.exe` | PASS | `139/139` passed (`16.80 sec`); `unit_tests_service_supervisor.exe` 11/11 passed including `test_worker_creation_failure_rollback_and_handle_cleanup` |
| Production Clean Build | `cmake -S . -B build/sv01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF && cmake --build build/sv01-clean -j 4` | PASS | `182/182` targets built; `SSE_REGS=0` |
| Artifact Determinism | `Get-FileHash build/{,sv01-clean/}zefite_kernel.bin build/{,sv01-clean/}BOOTX64.EFI` | PASS | `zefite_kernel.bin` (`13607360` bytes): `C6316541D84E37A360D7BE8C5362541C11CED7AA9DCA3AEA7D5DE68D04DC5109`; `BOOTX64.EFI` (`641536` bytes): `C1DD99829A07241479CC007A360C36980955FE606D2F453F7E0D965C72AF3C37` |
| Live USB + QEMU + `observe_boot.py` | `scripts/build_usb_image.ps1`, `scripts/test_qemu_usb.ps1` (headless + `-Graphics`), `audit/observe_boot.py` | PASS | USB SHA-256 `615E2D632A722C502D9936F8451F2D87CA19C14BA8A70176BDBF6EE980A8AAFF`; headless + 32-bpp VGA OK; `cr3="0x4000"`, `if_enabled=true`, `halted=1` |

## 4. Boundary Statement

- `SV01` changes and tests are complete and merged into `main`. Stopped at the `SV01` phase boundary awaiting owner authorization for the next audit phase (`FS06` / `FS05` / `VM08`).
