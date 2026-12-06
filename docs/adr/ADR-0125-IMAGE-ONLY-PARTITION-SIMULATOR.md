# ADR-0125: Image-Only Partition Simulator (R05)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Installer
- Related phase and requirements: Phase R05, `ADR-0121`, `kernel/include/zefite/installer/part_simulator.h`, `kernel/installer/part_simulator.c`

## Context
Partition-table mutation logic (GPT/MBR updates, ESP staging, Zefite partition creation, and fault handling) must be thoroughly tested and exercised before any physical disk path is ever permitted, with a hard structural guarantee of zero physical disk I/O.

## Decision drivers
- Zero physical disk I/O (`physical_disk_ops == 0` invariant).
- Support deterministic fault injection (`WRITE_PROTECTED`, `IO_ON_PTABLE`, `IO_ON_ESP`, `IO_ON_PART_DATA`, `TRUNCATED_IMAGE`).
- Provide a pre-write sector observer hook so `R06` can snapshot original sector bytes into its write-ahead undo journal.

## Options considered
1. **Mock block driver wrapping host file descriptors**: Rejected; easier to misconfigure onto real device paths and lacks explicit `pre_write_hook`.
2. **Caller-owned disposable memory buffer simulator `installer_part_sim_t` (Chosen)**: Structurally incapable of physical disk access and directly observable by `installer_txn`.

## Decision
Implement `part_simulator` (`kernel/installer/part_simulator.c`):
- `installer_sim_init()` initializes `installer_part_sim_t` (`INSTALLER_SIM_MAGIC = 0x5A53494DU`) over a caller-supplied disposable image buffer, hashing `pre_image_sha256` and locking `physical_disk_ops = 0`.
- `installer_sim_write_sector()` enforces `read_only` (`-EROFS`), fault injection (`-EIO` / `-EINVAL`), and invokes `pre_write_hook` before mutating any sector.
- `installer_sim_run_plan()` applies feasible `installer_plan_preview_t` steps to the disposable buffer and re-probes `out_post_inv` via `R02`.

## Consequences
- Positive: Full GPT/MBR partitioning logic verified safely in memory with deterministic fault injection and zero risk to host storage.
- Negative: Large multi-gigabyte disk layouts are scaled down to compact disposable image buffers in unit/integration tests.

## Security and failure behavior
- Read-only mode returns `-EROFS`; injected faults return `-EIO` or `-EINVAL`; `pre_write_hook` failure aborts write prior to buffer mutation.

## Validation plan
- `unit_tests_part_simulator` (`tests/unit/installer/test_part_simulator.c`) verifying GPT/MBR partitioning, `physical_disk_ops == 0`, read-only refusal, and all fault injection points.

## Rollback or reconsideration trigger
- Add optional disposable-file backend only if future VM tests require multi-gigabyte sparse image simulation outside RAM.

## Sources and provenance
- `docs/security/THREAT_MODEL_INSTALLER.md` (`INV-5`); `kernel/include/zefite/installer/part_simulator.h` (accessed 2026-12-06).
