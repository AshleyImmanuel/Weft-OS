#include "zefite/gp/gp_account_ui.h"
#include "zefite/kstring.h"

static void sync_entries_from_identity(gp_account_ui_t *ui) {
    ui->entry_count = 0;
    kmemset(ui->entries, 0, sizeof(ui->entries));
    uid_t max_uid = UID_USER;

    /* Probe root, daemon, and user UID ranges allocated by identity subsystem. */
    static const uid_t base_uids[] = { UID_ROOT, UID_DAEMON };
    for (size_t i = 0; i < sizeof(base_uids) / sizeof(base_uids[0]); i++) {
        user_account_t acc;
        if (identity_lookup_uid(base_uids[i], &acc) == 0 && ui->entry_count < IDENTITY_MAX_USERS) {
            gp_account_ui_entry_t *e = &ui->entries[ui->entry_count++];
            e->uid = acc.uid;
            e->gid = acc.gid;
            kstrlcpy(e->username, acc.username, sizeof(e->username));
            e->is_admin = (acc.rights & IDENTITY_RIGHT_ADMIN) != 0;
            e->active_session = (acc.uid == ui->active_uid);
        }
    }

    for (uid_t u = UID_USER; u < UID_USER + 64U && ui->entry_count < IDENTITY_MAX_USERS; u++) {
        user_account_t acc;
        if (identity_lookup_uid(u, &acc) == 0) {
            gp_account_ui_entry_t *e = &ui->entries[ui->entry_count++];
            e->uid = acc.uid;
            e->gid = acc.gid;
            kstrlcpy(e->username, acc.username, sizeof(e->username));
            e->is_admin = (acc.rights & IDENTITY_RIGHT_ADMIN) != 0;
            e->active_session = (acc.uid == ui->active_uid);
            if (u >= max_uid) {
                max_uid = u + 1U;
            }
        }
    }
    ui->next_user_uid = max_uid;
}

static void populate_lockscreen_roster(const gp_account_ui_t *ui, lockscreen_t *ls) {
    if (!ls) {
        return;
    }
    for (uint32_t i = 0; i < ui->entry_count; i++) {
        lockscreen_add_user(ls, ui->entries[i].username, ui->entries[i].uid);
    }
}

int gp_account_ui_init(gp_account_ui_t *ui, lockscreen_t *lockscreen) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    ui->active_uid = (uid_t)-1;
    ui->next_user_uid = UID_USER;
    ui->supported_features_mask = GP_ACCOUNT_OPT_STANDARD_PASS | GP_ACCOUNT_OPT_ADMIN_ELEV;
    sync_entries_from_identity(ui);
    populate_lockscreen_roster(ui, lockscreen);
    kstrlcpy(ui->last_status, "Account manager ready", sizeof(ui->last_status));
    return 0;
}

int gp_account_ui_create_user(gp_account_ui_t *ui,
                              lockscreen_t *lockscreen,
                              const char *username,
                              const char *password,
                              uint32_t option_flags,
                              uid_t *out_uid) {
    if (!ui || !ui->initialized || !username || !password) {
        return -EINVAL;
    }
    if ((option_flags & (GP_ACCOUNT_OPT_BIOMETRIC | GP_ACCOUNT_OPT_CLOUD_SSO)) != 0) {
        kstrlcpy(ui->last_status, "Unsupported security feature requested", sizeof(ui->last_status));
        return -EOPNOTSUPP;
    }
    if (kstrlen(username) == 0 || kstrlen(password) < GP_ACCOUNT_MIN_PASS_LEN) {
        kstrlcpy(ui->last_status, "Username or password policy not met (min 8 chars)", sizeof(ui->last_status));
        return -EINVAL;
    }

    uint32_t rights = IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE | IDENTITY_RIGHT_EXEC;
    if ((option_flags & GP_ACCOUNT_OPT_ADMIN_ELEV) != 0) {
        rights |= IDENTITY_RIGHT_ADMIN | IDENTITY_RIGHT_NET_ADMIN;
    }

    uid_t assigned_uid = ui->next_user_uid;
    int rc = identity_register_user(assigned_uid, GID_USER, username, password, rights);
    if (rc != 0) {
        ksnprintf(ui->last_status, sizeof(ui->last_status), "Account creation rejected (%d)", rc);
        return rc;
    }

    if (lockscreen) {
        lockscreen_add_user(lockscreen, username, assigned_uid);
    }
    sync_entries_from_identity(ui);
    if (out_uid) {
        *out_uid = assigned_uid;
    }
    ksnprintf(ui->last_status, sizeof(ui->last_status), "Created user %s (uid=%u)", username, assigned_uid);
    return 0;
}

int gp_account_ui_login(gp_account_ui_t *ui,
                        lockscreen_t *lockscreen,
                        const char *username,
                        const char *password) {
    if (!ui || !ui->initialized || !username || !password) {
        return -EINVAL;
    }

    if (lockscreen) {
        uint32_t idx = 0;
        bool found = false;
        for (uint32_t i = 0; i < lockscreen->user_count; i++) {
            if (kstrcmp(lockscreen->users[i].username, username) == 0) {
                idx = i;
                found = true;
                break;
            }
        }
        if (found) {
            lockscreen_select_user(lockscreen, idx);
            lockscreen_clear_password(lockscreen);
            for (size_t k = 0; password[k] != '\0'; k++) {
                lockscreen_handle_key(lockscreen, 0, password[k]);
            }
            int lrc = lockscreen_submit_password(lockscreen);
            if (lrc != 0) {
                kstrlcpy(ui->last_status, lockscreen->status_msg, sizeof(ui->last_status));
                return lrc;
            }
        }
    }

    uid_t authed_uid = (uid_t)-1;
    int rc = identity_authenticate(username, password, &authed_uid);
    if (rc != 0) {
        kstrlcpy(ui->last_status, "Authentication failed", sizeof(ui->last_status));
        return rc;
    }
    ui->active_uid = authed_uid;
    sync_entries_from_identity(ui);
    ksnprintf(ui->last_status, sizeof(ui->last_status), "Signed in as %s", username);
    return 0;
}

int gp_account_ui_change_password(gp_account_ui_t *ui,
                                  uid_t caller_uid,
                                  uid_t target_uid,
                                  const char *new_password) {
    if (!ui || !ui->initialized || !new_password) {
        return -EINVAL;
    }
    if (kstrlen(new_password) < GP_ACCOUNT_MIN_PASS_LEN) {
        kstrlcpy(ui->last_status, "New password below minimum length", sizeof(ui->last_status));
        return -EINVAL;
    }
    int rc = identity_change_password(caller_uid, target_uid, new_password);
    ksnprintf(ui->last_status, sizeof(ui->last_status),
              rc == 0 ? "Password updated" : "Password update denied (%d)", rc);
    return rc;
}

int gp_account_ui_simulate_restart(gp_account_ui_t *ui,
                                   lockscreen_t *lockscreen,
                                   compositor_t *comp) {
    if (!ui) {
        return -EINVAL;
    }
    if (lockscreen) {
        lockscreen_destroy(lockscreen);
        int lrc = lockscreen_init(lockscreen, comp);
        if (lrc != 0) {
            return lrc;
        }
        lockscreen_lock(lockscreen);
    }
    /* Re-initialize UI session without resetting identity user table */
    return gp_account_ui_init(ui, lockscreen);
}
