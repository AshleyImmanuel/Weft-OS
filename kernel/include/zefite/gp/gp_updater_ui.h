#ifndef ZEFITE_GP_UPDATER_UI_H
#define ZEFITE_GP_UPDATER_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_update.h"

typedef enum gp_updater_state {
    GP_UPD_STATE_IDLE = 0,
    GP_UPD_STATE_UP_TO_DATE,
    GP_UPD_STATE_UPDATES_AVAILABLE,
    GP_UPD_STATE_OFFLINE,
    GP_UPD_STATE_FAILED_ROLLED_BACK,
    GP_UPD_STATE_RECOVERY_REQUIRED
} gp_updater_state_t;

typedef struct gp_updater_ui {
    bool initialized;
    gp_updater_state_t state;
    pkg_update_manager_t mgr;
    pkg_update_candidate_t candidates[PKG_UPDATE_MAX_AVAILABLE];
    size_t candidate_count;
    app_contract_version_t os_version;
    int last_error;
    char status_text[96];
} gp_updater_ui_t;

int gp_updater_ui_init(gp_updater_ui_t *ui, const app_contract_version_t *os_ver);

int gp_updater_ui_check(gp_updater_ui_t *ui,
                        const pkg_txn_store_t *store,
                        const pkg_repo_cache_t *repo_cache,
                        bool network_online,
                        uint64_t current_epoch);

int gp_updater_ui_apply(gp_updater_ui_t *ui,
                        pkg_txn_store_t *store,
                        const pkg_trust_store_t *trust_store,
                        const pkg_repo_cache_t *repo_cache,
                        const char *cap_id,
                        const pkg_archive_bundle_t *bundles,
                        size_t bundle_count,
                        const pkg_txn_options_t *opts,
                        pkg_txn_result_t *out_result);

#endif /* ZEFITE_GP_UPDATER_UI_H */
