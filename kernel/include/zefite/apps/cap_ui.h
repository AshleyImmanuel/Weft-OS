#ifndef ZEFITE_APPS_CAP_UI_H
#define ZEFITE_APPS_CAP_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/pkg_repo.h"
#include "zefite/apps/pkg_txn.h"
#include "zefite/video/settings.h"

#define CAP_UI_MAX_ITEMS     32U
#define CAP_UI_SUMMARY_MAX   128U

/* Capability Row Projected to Settings UI */
typedef struct cap_ui_item {
    bool active;
    char cap_id[CAP_MANIFEST_ID_MAX];
    char display_name[APP_CONTRACT_NAME_MAX];
    cap_manifest_pack_class_t pack_class;
    bool installed;
    bool update_available;
    app_contract_version_t installed_version;
    app_contract_version_t available_version;
    uint32_t dependency_count;
    char dependency_summary[CAP_UI_SUMMARY_MAX];
    uint64_t download_size_bytes;
    int64_t installed_delta_bytes;
    uint32_t permission_scopes;
    char permission_summary[CAP_UI_SUMMARY_MAX];
    uint32_t conflict_count;
    char conflict_reason[CAP_MANIFEST_REASON_MAX];
    bool requires_reboot;
    bool prompts_user_data;
    bool removal_blocked;
    char user_data_path[CAP_MANIFEST_PATH_MAX];
} cap_ui_item_t;

/* Synchronized Settings Capability Catalog View */
typedef struct cap_ui_state {
    uint32_t item_count;
    cap_ui_item_t items[CAP_UI_MAX_ITEMS];
    uint32_t selected_index;
    uint64_t last_sync_txn_id;
    int last_action_status;
    char last_action_message[CAP_UI_SUMMARY_MAX];
} cap_ui_state_t;

int cap_ui_state_init(cap_ui_state_t *ui);

int cap_ui_format_permissions(uint32_t scopes, char *out_buf, size_t buf_len);

int cap_ui_sync(cap_ui_state_t *ui,
                settings_app_t *settings,
                const pkg_txn_store_t *store,
                const pkg_repo_cache_t *repo_cache);

int cap_ui_execute_install(cap_ui_state_t *ui,
                           settings_app_t *settings,
                           pkg_txn_store_t *store,
                           const pkg_trust_store_t *trust_store,
                           const pkg_repo_cache_t *repo_cache,
                           const char *cap_id,
                           const pkg_archive_bundle_t *bundles,
                           size_t bundle_count,
                           const pkg_txn_options_t *opts,
                           pkg_txn_result_t *out_result);

int cap_ui_execute_remove(cap_ui_state_t *ui,
                          settings_app_t *settings,
                          pkg_txn_store_t *store,
                          const pkg_repo_cache_t *repo_cache,
                          const char *cap_id,
                          const pkg_txn_remove_options_t *opts,
                          pkg_txn_result_t *out_result);

int cap_ui_request_mode_toggle(cap_ui_state_t *ui,
                               settings_app_t *settings,
                               const pkg_txn_store_t *store,
                               cap_manifest_pack_class_t mode_pack,
                               bool enable);

const cap_ui_item_t *cap_ui_find_item(const cap_ui_state_t *ui, const char *cap_id);

#endif /* ZEFITE_APPS_CAP_UI_H */
