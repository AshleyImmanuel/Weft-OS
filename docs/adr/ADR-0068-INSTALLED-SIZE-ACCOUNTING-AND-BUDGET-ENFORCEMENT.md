# ADR-0068: Installed-Size Accounting and Budget Enforcement

- Status: Accepted (Stage A / Phase A13)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Zefite OS enforces a strict General Purpose clean installed footprint ceiling (`<= 30 GB`, decimal `30,000,000,000` bytes) and a provisional Stage A reference image target (`<= 5 GiB`). Optional capability packs (`CAP_PACK_AI_PLATFORM`, `CAP_PACK_OPTIONAL`, `CAP_PACK_DRIVER_EXT`), staging caches, and VM disk containers must be measured separately without distorting the GP base measurement.

## Decision
Introduce `pkg_accounting.h` / `pkg_accounting.c`:

1. **Separated Footprint Breakdown (`pkg_footprint_report_t`)**: Measures exact per-class byte sums from active capabilities in `pkg_txn_store_t`, active live file sizes, repository cache payloads, and uncleaned transaction journal staging/backup bytes, plus reference disk image (`image_manifest_info_t`) kernel payload + partition allocation bytes.
2. **GP Clean Base Budget Check (`pkg_accounting_check_gp_budget`)**: Computes GP Base Total (`gp_base_declared_bytes + image_allocated_bytes` when image metrics are supplied, or declared + live GP base bytes) and checks strictly against `PKG_ACCOUNTING_GP_CEILING_BYTES` (`30000000000ULL`) and optional `stage_a_target_bytes` (`5368709120ULL`, 5 GiB). Returns `-ENOSPC` if GP base exceeds ceiling.
3. **Optional Pack Exclusion**: `CAP_PACK_AI_PLATFORM`, `CAP_PACK_OPTIONAL`, and `CAP_PACK_DRIVER_EXT` bytes are reported individually in `ai_platform_pack_bytes`, `optional_pack_bytes`, and `driver_ext_pack_bytes` and explicitly excluded from the clean GP base ceiling comparison.

## Consequences
- Automated unit and release verification catches GP bloat before packaging releases.
- Allocated image container size vs actual live kernel/payload footprint are clearly separated per `SIZE_BUDGETS_AND_CODE_HYGIENE.md`.
