#ifndef ZEFITE_GP_ACCOUNT_UI_H
#define ZEFITE_GP_ACCOUNT_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/identity.h"
#include "zefite/video/lockscreen.h"

#define GP_ACCOUNT_MIN_PASS_LEN  8U
#define GP_ACCOUNT_MAX_DISPLAY   16U

/* Supported Account Security Capability Flags */
#define GP_ACCOUNT_OPT_STANDARD_PASS  (1U << 0)
#define GP_ACCOUNT_OPT_ADMIN_ELEV     (1U << 1)
#define GP_ACCOUNT_OPT_BIOMETRIC      (1U << 2) /* Explicitly unsupported in Stage H */
#define GP_ACCOUNT_OPT_CLOUD_SSO      (1U << 3) /* Explicitly unsupported in Stage H */

typedef struct gp_account_ui_entry {
    uid_t uid;
    gid_t gid;
    char username[IDENTITY_NAME_MAX];
    bool is_admin;
    bool active_session;
} gp_account_ui_entry_t;

typedef struct gp_account_ui {
    bool initialized;
    uid_t active_uid;
    uid_t next_user_uid;
    uint32_t supported_features_mask;
    gp_account_ui_entry_t entries[IDENTITY_MAX_USERS];
    uint32_t entry_count;
    char last_status[96];
} gp_account_ui_t;

int gp_account_ui_init(gp_account_ui_t *ui, lockscreen_t *lockscreen);

int gp_account_ui_create_user(gp_account_ui_t *ui,
                              lockscreen_t *lockscreen,
                              const char *username,
                              const char *password,
                              uint32_t option_flags,
                              uid_t *out_uid);

int gp_account_ui_login(gp_account_ui_t *ui,
                        lockscreen_t *lockscreen,
                        const char *username,
                        const char *password);

int gp_account_ui_change_password(gp_account_ui_t *ui,
                                  uid_t caller_uid,
                                  uid_t target_uid,
                                  const char *new_password);

int gp_account_ui_simulate_restart(gp_account_ui_t *ui,
                                   lockscreen_t *lockscreen,
                                   compositor_t *comp);

#endif /* ZEFITE_GP_ACCOUNT_UI_H */
