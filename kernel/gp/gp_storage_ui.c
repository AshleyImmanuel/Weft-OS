#include "zefite/gp/gp_storage_ui.h"
#include "zefite/kstring.h"

int gp_storage_ui_measure(const pkg_txn_store_t *store,
                          const pkg_repo_cache_t *repo_cache,
                          const image_manifest_info_t *image_info,
                          const gp_files_ui_t *files_ui,
                          uint64_t volume_capacity_bytes,
                          gp_storage_breakdown_t *out_view) {
    if (!store || !out_view || volume_capacity_bytes == 0) {
        return -EINVAL;
    }
    kmemset(out_view, 0, sizeof(*out_view));

    pkg_footprint_report_t fp;
    int rc = pkg_accounting_measure(store, repo_cache, image_info, &fp);
    if (rc != 0) {
        return rc;
    }

    out_view->total_capacity_bytes = volume_capacity_bytes;
    out_view->system_bytes = fp.gp_base_declared_bytes + fp.image_actual_kernel_bytes;
    out_view->apps_bytes = fp.optional_pack_bytes;
    out_view->optional_packs_bytes = fp.driver_ext_pack_bytes +
                                     fp.ai_platform_pack_bytes;
    out_view->user_data_bytes = files_ui ? gp_files_ui_total_user_bytes(files_ui) : 0ULL;
    out_view->cache_and_staging_bytes = fp.repo_cache_payload_bytes + fp.txn_staging_overhead_bytes;

    out_view->total_used_bytes = out_view->system_bytes +
                                 out_view->apps_bytes +
                                 out_view->optional_packs_bytes +
                                 out_view->user_data_bytes +
                                 out_view->cache_and_staging_bytes;

    if (out_view->total_used_bytes > out_view->total_capacity_bytes) {
        out_view->free_bytes = 0;
        out_view->reconciled = false;
        return -ENOSPC;
    }

    out_view->free_bytes = out_view->total_capacity_bytes - out_view->total_used_bytes;
    out_view->reconciled = (out_view->total_used_bytes + out_view->free_bytes == out_view->total_capacity_bytes);

    ksnprintf(out_view->summary_line, sizeof(out_view->summary_line),
              "sys=%lluB apps=%lluB packs=%lluB user=%lluB free=%lluB",
              (unsigned long long)out_view->system_bytes,
              (unsigned long long)out_view->apps_bytes,
              (unsigned long long)out_view->optional_packs_bytes,
              (unsigned long long)out_view->user_data_bytes,
              (unsigned long long)out_view->free_bytes);
    return 0;
}

int gp_storage_ui_verify_reconciliation(const gp_storage_breakdown_t *view,
                                        uint64_t max_rounding_bytes) {
    if (!view || !view->reconciled) {
        return -EINVAL;
    }
    uint64_t sum = view->system_bytes + view->apps_bytes + view->optional_packs_bytes +
                   view->user_data_bytes + view->cache_and_staging_bytes + view->free_bytes;
    uint64_t diff = (sum > view->total_capacity_bytes)
                    ? (sum - view->total_capacity_bytes)
                    : (view->total_capacity_bytes - sum);
    if (diff > max_rounding_bytes) {
        return -EINVAL;
    }
    return 0;
}
