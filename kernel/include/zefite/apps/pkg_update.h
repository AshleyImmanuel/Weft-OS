#ifndef ZEFITE_APPS_PKG_UPDATE_H
#define ZEFITE_APPS_PKG_UPDATE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_repo.h"
#include "zefite/apps/pkg_txn.h"

#define PKG_UPDATE_MAX_AVAILABLE 32U

/* Available Capability Upgrade Descriptor */
typedef struct pkg_update_candidate {
    char cap_id[CAP_MANIFEST_ID_MAX];
    app_contract_version_t current_version;
    app_contract_version_t new_version;
    uint64_t download_size_bytes;
    int64_t installed_delta_bytes;
    bool requires_reboot;
} pkg_update_candidate_t;

/* Update Manager State */
typedef struct pkg_update_manager {
    uint64_t last_check_epoch;
    uint64_t last_apply_epoch;
    uint64_t last_txn_id;
    uint32_t total_updates_applied;
    uint32_t total_rollbacks;
} pkg_update_manager_t;

int pkg_update_manager_init(pkg_update_manager_t *mgr);

int pkg_update_check(pkg_update_manager_t *mgr,
                     const pkg_txn_store_t *store,
                     const pkg_repo_cache_t *repo_cache,
                     uint64_t current_epoch,
                     pkg_update_candidate_t *out_updates,
                     size_t max_updates,
                     size_t *out_count);

int pkg_update_apply_target(pkg_update_manager_t *mgr,
                            pkg_txn_store_t *store,
                            const pkg_trust_store_t *trust_store,
                            const pkg_repo_cache_t *repo_cache,
                            const char *cap_id,
                            const pkg_archive_bundle_t *bundles,
                            size_t bundle_count,
                            const pkg_txn_options_t *opts,
                            pkg_txn_result_t *out_result);

#endif /* ZEFITE_APPS_PKG_UPDATE_H */
