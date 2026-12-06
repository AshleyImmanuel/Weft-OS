#ifndef ZEFITE_GP_LAUNCHER_UI_H
#define ZEFITE_GP_LAUNCHER_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/app_manifest.h"
#include "zefite/video/app_launch.h"
#include "zefite/apps/pkg_txn.h"
#include "zefite/apps/cap_ui.h"

#define GP_LAUNCHER_MAX_LISTED 32U

typedef struct gp_launcher_item {
    bool installed;
    char app_id[APP_ID_MAX];
    char title[APP_NAME_MAX];
    char binary_path[APP_PATH_MAX];
    bool running;
    uint32_t instance_id;
} gp_launcher_item_t;

typedef struct gp_launcher_ui {
    bool initialized;
    gp_launcher_item_t items[GP_LAUNCHER_MAX_LISTED];
    uint32_t item_count;
    char last_error_msg[96];
} gp_launcher_ui_t;

int gp_launcher_ui_init(gp_launcher_ui_t *ui);

int gp_launcher_ui_sync(gp_launcher_ui_t *ui,
                        const pkg_txn_store_t *store,
                        const app_launcher_t *launcher);

int gp_launcher_ui_install_app(gp_launcher_ui_t *ui,
                               cap_ui_state_t *cap_ui,
                               settings_app_t *settings,
                               pkg_txn_store_t *store,
                               const pkg_trust_store_t *trust_store,
                               const pkg_repo_cache_t *repo_cache,
                               const char *cap_id,
                               const pkg_archive_bundle_t *bundles,
                               size_t bundle_count,
                               const pkg_txn_options_t *opts,
                               app_launcher_t *launcher);

int gp_launcher_ui_launch_app(gp_launcher_ui_t *ui,
                              const pkg_txn_store_t *store,
                              app_launcher_t *launcher,
                              const char *app_id,
                              uint32_t *out_instance_id);

int gp_launcher_ui_remove_app(gp_launcher_ui_t *ui,
                              cap_ui_state_t *cap_ui,
                              settings_app_t *settings,
                              pkg_txn_store_t *store,
                              const pkg_repo_cache_t *repo_cache,
                              app_launcher_t *launcher,
                              const char *cap_id,
                              const pkg_txn_remove_options_t *opts);

#endif /* ZEFITE_GP_LAUNCHER_UI_H */
