#ifndef ZEFITE_APPS_PKG_ACCOUNTING_H
#define ZEFITE_APPS_PKG_ACCOUNTING_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/image_builder.h"
#include "zefite/apps/pkg_repo.h"
#include "zefite/apps/pkg_txn.h"

/* Size Budget Ceilings (CONFIG / SIZE_BUDGETS_AND_CODE_HYGIENE.md) */
#define PKG_ACCOUNTING_GP_CEILING_BYTES      30000000000ULL /* 30 GB decimal GP base hard ceiling */
#define PKG_ACCOUNTING_STAGE_A_TARGET_BYTES  5368709120ULL  /* 5 GiB Stage A target */
#define PKG_ACCOUNTING_AI_PACK_TARGET_BYTES  2147483648ULL  /* 2 GiB optional AI pack target */

/* Separate Footprint Breakdown Report */
typedef struct pkg_footprint_report {
    uint64_t gp_base_declared_bytes;
    uint64_t gp_base_live_file_bytes;
    uint64_t optional_pack_bytes;
    uint64_t driver_ext_pack_bytes;
    uint64_t ai_platform_pack_bytes;

    uint64_t repo_cache_payload_bytes;
    uint64_t txn_staging_overhead_bytes;

    uint64_t image_allocated_bytes;
    uint64_t image_actual_kernel_bytes;

    uint64_t gp_clean_installed_total_bytes;
    uint64_t all_optional_packs_total_bytes;

    uint32_t base_capability_count;
    uint32_t optional_capability_count;

    bool within_gp_30gb_ceiling;
    bool within_stage_a_5gib_target;
} pkg_footprint_report_t;

int pkg_accounting_measure(const pkg_txn_store_t *store,
                           const pkg_repo_cache_t *repo_cache,
                           const image_manifest_info_t *image_info,
                           pkg_footprint_report_t *out_report);

int pkg_accounting_verify_clean_gp_budget(const pkg_footprint_report_t *report,
                                          uint64_t custom_ceiling_bytes);

int pkg_accounting_format_report(const pkg_footprint_report_t *report,
                                 char *out_buf,
                                 size_t buf_cap);

#endif /* ZEFITE_APPS_PKG_ACCOUNTING_H */
