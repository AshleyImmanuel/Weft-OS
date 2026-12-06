#ifndef ZEFITE_GP_STORAGE_UI_H
#define ZEFITE_GP_STORAGE_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_accounting.h"
#include "zefite/gp/gp_files_ui.h"

typedef struct gp_storage_breakdown {
    uint64_t total_capacity_bytes;
    uint64_t system_bytes;
    uint64_t apps_bytes;
    uint64_t optional_packs_bytes;
    uint64_t user_data_bytes;
    uint64_t cache_and_staging_bytes;
    uint64_t total_used_bytes;
    uint64_t free_bytes;
    bool reconciled;
    char summary_line[160];
} gp_storage_breakdown_t;

int gp_storage_ui_measure(const pkg_txn_store_t *store,
                          const pkg_repo_cache_t *repo_cache,
                          const image_manifest_info_t *image_info,
                          const gp_files_ui_t *files_ui,
                          uint64_t volume_capacity_bytes,
                          gp_storage_breakdown_t *out_view);

int gp_storage_ui_verify_reconciliation(const gp_storage_breakdown_t *view,
                                        uint64_t max_rounding_bytes);

#endif /* ZEFITE_GP_STORAGE_UI_H */
