#ifndef ZEFITE_GP_MODE_H
#define ZEFITE_GP_MODE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_txn.h"
#include "zefite/video/settings.h"

/* Operating Profile Classification (INVARIANT) */
typedef enum gp_active_profile {
    GP_PROFILE_GENERAL_PURPOSE = 0,
    GP_PROFILE_AI_ASSISTED
} gp_active_profile_t;

/* Default-Mode Identity & Clean-Install Verification State */
typedef struct gp_mode_profile {
    gp_active_profile_t active_profile;
    bool gp_mode_enabled;
    bool ai_pack_installed;
    bool ai_platform_active;
    bool silent_optional_install_blocked;
    uint32_t base_pkg_count;
    uint32_t optional_pkg_count;
    char status_banner[96];
} gp_mode_profile_t;

int gp_mode_init_default(gp_mode_profile_t *prof);

int gp_mode_sync_from_store(gp_mode_profile_t *prof,
                            const pkg_txn_store_t *store,
                            settings_app_t *settings);

int gp_mode_verify_clean_install(const gp_mode_profile_t *prof,
                                 const pkg_txn_store_t *store);

int gp_mode_request_switch(gp_mode_profile_t *prof,
                           const pkg_txn_store_t *store,
                           settings_app_t *settings,
                           gp_active_profile_t target);

#endif /* ZEFITE_GP_MODE_H */
