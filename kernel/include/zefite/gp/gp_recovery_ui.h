#ifndef ZEFITE_GP_RECOVERY_UI_H
#define ZEFITE_GP_RECOVERY_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_txn.h"
#include "zefite/gp/gp_files_ui.h"

#define GP_RECOVERY_CONFIRM_TOKEN "CONFIRM_RESET"

typedef struct gp_recovery_ui {
    bool initialized;
    bool pending_journal_detected;
    bool consistency_ok;
    bool backup_recommended;
    uint32_t repairs_completed;
    uint32_t resets_completed;
    char warning_banner[128];
    char last_action_msg[96];
} gp_recovery_ui_t;

int gp_recovery_ui_init(gp_recovery_ui_t *ui);
int gp_recovery_ui_scan(gp_recovery_ui_t *ui, const pkg_txn_store_t *store);
int gp_recovery_ui_repair_interrupted(gp_recovery_ui_t *ui, pkg_txn_store_t *store, pkg_txn_result_t *out_res);

int gp_recovery_ui_reset_profile(gp_recovery_ui_t *ui,
                                 gp_files_ui_t *files_ui,
                                 bool backup_warning_acked,
                                 bool destructive_confirmed,
                                 const char *confirmation_text);

#endif /* ZEFITE_GP_RECOVERY_UI_H */
