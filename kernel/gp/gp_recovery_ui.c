#include "zefite/gp/gp_recovery_ui.h"
#include "zefite/kstring.h"

int gp_recovery_ui_init(gp_recovery_ui_t *ui) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    ui->consistency_ok = true;
    ui->backup_recommended = true;
    kstrlcpy(ui->warning_banner,
             "Back up /home user files before performing any destructive profile reset.",
             sizeof(ui->warning_banner));
    kstrlcpy(ui->last_action_msg, "Recovery advisor ready", sizeof(ui->last_action_msg));
    return 0;
}

int gp_recovery_ui_scan(gp_recovery_ui_t *ui, const pkg_txn_store_t *store) {
    if (!ui || !ui->initialized || !store) {
        return -EINVAL;
    }
    ui->pending_journal_detected = (store->journal.state == PKG_TXN_PREPARED ||
                                    store->journal.state == PKG_TXN_STAGING ||
                                    store->journal.state == PKG_TXN_COMMITTING);
    ui->consistency_ok = (pkg_txn_verify_consistency(store) == 0) && !ui->pending_journal_detected;

    if (ui->pending_journal_detected) {
        kstrlcpy(ui->last_action_msg, "Pending update journal found; repair available", sizeof(ui->last_action_msg));
    } else if (!ui->consistency_ok) {
        kstrlcpy(ui->last_action_msg, "Package consistency warning detected", sizeof(ui->last_action_msg));
    } else {
        kstrlcpy(ui->last_action_msg, "System healthy: no pending recovery", sizeof(ui->last_action_msg));
    }
    return 0;
}

int gp_recovery_ui_repair_interrupted(gp_recovery_ui_t *ui,
                                      pkg_txn_store_t *store,
                                      pkg_txn_result_t *out_res) {
    if (!ui || !ui->initialized || !store || !out_res) {
        return -EINVAL;
    }
    int rc = pkg_txn_recover_on_boot(store, out_res);
    if (rc == 0) {
        ui->repairs_completed++;
        gp_recovery_ui_scan(ui, store);
        kstrlcpy(ui->last_action_msg, "Recovered interrupted transaction cleanly", sizeof(ui->last_action_msg));
    } else {
        ksnprintf(ui->last_action_msg, sizeof(ui->last_action_msg), "Recovery error (%d)", rc);
    }
    return rc;
}

int gp_recovery_ui_reset_profile(gp_recovery_ui_t *ui,
                                 gp_files_ui_t *files_ui,
                                 bool backup_warning_acked,
                                 bool destructive_confirmed,
                                 const char *confirmation_text) {
    if (!ui || !ui->initialized || !files_ui) {
        return -EINVAL;
    }
    if (!backup_warning_acked || !destructive_confirmed || !confirmation_text ||
        kstrcmp(confirmation_text, GP_RECOVERY_CONFIRM_TOKEN) != 0) {
        kstrlcpy(ui->last_action_msg,
                 "Reset blocked: confirmation and backup acknowledgement required",
                 sizeof(ui->last_action_msg));
        return -EPERM;
    }

    for (size_t i = 0; i < GP_FILES_MAX_FILES; i++) {
        if (files_ui->files[i].active) {
            kmemset(&files_ui->files[i], 0, sizeof(files_ui->files[i]));
        }
    }
    gp_files_ui_sync_view(files_ui);
    ui->resets_completed++;
    kstrlcpy(ui->last_action_msg, "Profile data cleared after explicit confirmation", sizeof(ui->last_action_msg));
    return 0;
}
