#include "zefite/gp/gp_updater_ui.h"
#include "zefite/kstring.h"

int gp_updater_ui_init(gp_updater_ui_t *ui, const app_contract_version_t *os_ver) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    ui->state = GP_UPD_STATE_IDLE;
    pkg_update_manager_init(&ui->mgr);
    if (os_ver) {
        ui->os_version = *os_ver;
    } else {
        app_contract_version_init(&ui->os_version, 1, 0, 0);
    }
    kstrlcpy(ui->status_text, "Ready to check for updates", sizeof(ui->status_text));
    return 0;
}

int gp_updater_ui_check(gp_updater_ui_t *ui,
                        const pkg_txn_store_t *store,
                        const pkg_repo_cache_t *repo_cache,
                        bool network_online,
                        uint64_t current_epoch) {
    if (!ui || !ui->initialized || !store || !repo_cache) {
        return -EINVAL;
    }
    if (store->journal.state == PKG_TXN_STAGING || store->journal.state == PKG_TXN_COMMITTING) {
        ui->state = GP_UPD_STATE_RECOVERY_REQUIRED;
        ui->last_error = -EBUSY;
        kstrlcpy(ui->status_text, "Interrupted transaction detected; open Recovery UI", sizeof(ui->status_text));
        return -EBUSY;
    }
    if (!network_online) {
        ui->state = GP_UPD_STATE_OFFLINE;
        ui->last_error = -ENETDOWN;
        kstrlcpy(ui->status_text, "Offline: check network settings to refresh updates", sizeof(ui->status_text));
        return -ENETDOWN;
    }

    ui->candidate_count = 0;
    int rc = pkg_update_check(&ui->mgr, store, repo_cache, current_epoch,
                              ui->candidates, PKG_UPDATE_MAX_AVAILABLE, &ui->candidate_count);
    ui->last_error = rc;
    if (rc != 0) {
        ui->state = GP_UPD_STATE_OFFLINE;
        ksnprintf(ui->status_text, sizeof(ui->status_text), "Update metadata check failed (%d)", rc);
        return rc;
    }

    if (ui->candidate_count == 0) {
        ui->state = GP_UPD_STATE_UP_TO_DATE;
        kstrlcpy(ui->status_text, "System is up to date", sizeof(ui->status_text));
    } else {
        ui->state = GP_UPD_STATE_UPDATES_AVAILABLE;
        ksnprintf(ui->status_text, sizeof(ui->status_text), "%u update(s) available",
                  (uint32_t)ui->candidate_count);
    }
    return 0;
}

int gp_updater_ui_apply(gp_updater_ui_t *ui,
                        pkg_txn_store_t *store,
                        const pkg_trust_store_t *trust_store,
                        const pkg_repo_cache_t *repo_cache,
                        const char *cap_id,
                        const pkg_archive_bundle_t *bundles,
                        size_t bundle_count,
                        const pkg_txn_options_t *opts,
                        pkg_txn_result_t *out_result) {
    if (!ui || !ui->initialized || !store || !trust_store || !repo_cache || !cap_id || !out_result) {
        return -EINVAL;
    }

    int rc = pkg_update_apply_target(&ui->mgr, store, trust_store, repo_cache,
                                     cap_id, bundles, bundle_count, opts, out_result);
    ui->last_error = rc;
    if (rc == 0) {
        ui->state = GP_UPD_STATE_UP_TO_DATE;
        ui->candidate_count = 0;
        ksnprintf(ui->status_text, sizeof(ui->status_text), "Updated %s successfully", cap_id);
    } else if (out_result->rolled_back) {
        ui->state = GP_UPD_STATE_FAILED_ROLLED_BACK;
        ksnprintf(ui->status_text, sizeof(ui->status_text),
                  "Update failed (%d) and rolled back safely", rc);
    } else if (store->journal.state == PKG_TXN_COMMITTING || store->journal.state == PKG_TXN_STAGING) {
        ui->state = GP_UPD_STATE_RECOVERY_REQUIRED;
        kstrlcpy(ui->status_text, "Update interrupted; recovery required", sizeof(ui->status_text));
    } else {
        ui->state = GP_UPD_STATE_FAILED_ROLLED_BACK;
        ksnprintf(ui->status_text, sizeof(ui->status_text), "Update failed before commit (%d)", rc);
    }
    return rc;
}
