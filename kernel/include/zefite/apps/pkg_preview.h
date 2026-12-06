#ifndef ZEFITE_APPS_PKG_PREVIEW_H
#define ZEFITE_APPS_PKG_PREVIEW_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/app_contract.h"
#include "zefite/apps/cap_manifest.h"
#include "zefite/apps/pkg_resolver.h"

/* Preview Limits (MANIFEST) */
#define PKG_PREVIEW_MAX_SERVICES        32U
#define PKG_PREVIEW_DEFAULT_GP_CEILING  30000000000ULL /* 30 GB decimal hard ceiling */

/* Storage Budget Constraints for Dry-Run Evaluation */
typedef struct pkg_preview_budget {
    uint64_t available_disk_bytes;
    uint64_t gp_base_used_bytes;
    uint64_t gp_base_ceiling_bytes; /* 0 = PKG_PREVIEW_DEFAULT_GP_CEILING */
} pkg_preview_budget_t;

/* Detailed Preview Item */
typedef struct pkg_preview_item {
    char cap_id[CAP_MANIFEST_ID_MAX];
    char display_name[CAP_MANIFEST_NAME_MAX];
    app_contract_version_t version;
    pkg_plan_action_t action;
    cap_manifest_pack_class_t pack_class;
    uint64_t download_bytes;
    int64_t installed_delta_bytes;
    uint64_t staging_bytes;
    uint32_t perm_scopes;
    uint32_t cap_rights_mask;
    bool requires_elevation;
    bool requires_reboot;
    uint16_t service_count;
    uint16_t file_count;
    cap_removal_behavior_t removal_behavior;
    bool prompt_user_data;
    char user_data_path[CAP_MANIFEST_PATH_MAX];
    uint32_t dependents_after;
} pkg_preview_item_t;

/* Deterministic Side-Effect-Free Transaction Preview */
typedef struct pkg_transaction_preview {
    pkg_plan_op_t operation;
    char target_cap_id[CAP_MANIFEST_ID_MAX];
    int status_code;
    char conflict_cap_id[CAP_MANIFEST_ID_MAX];
    char detail[128];

    pkg_preview_item_t items[PKG_RESOLVER_MAX_PLAN_STEPS];
    size_t item_count;

    uint32_t install_count;
    uint32_t upgrade_count;
    uint32_t remove_count;
    uint32_t keep_shared_count;
    uint32_t skip_optional_count;

    /* Disk & Footprint Impact */
    uint64_t total_download_bytes;
    int64_t total_installed_delta_bytes;
    uint64_t peak_staging_bytes;
    uint64_t peak_required_free_bytes;
    uint64_t available_disk_bytes;
    bool sufficient_disk_space;

    int64_t base_delta_bytes;
    int64_t optional_pack_delta_bytes;
    bool within_base_ceiling;

    /* Security, Service & User Impact */
    uint32_t combined_perm_scopes;
    uint32_t combined_cap_rights;
    bool requires_elevation;
    bool requires_reboot;
    bool requires_user_data_prompt;

    char affected_services[PKG_PREVIEW_MAX_SERVICES][CAP_MANIFEST_SVC_NAME_MAX];
    uint32_t affected_services_count;
    uint32_t affected_files_count;

    uint8_t preview_sha256[SHA256_DIGEST_SIZE];
} pkg_transaction_preview_t;

/* Read-Only Dry-Run Preview API */
int pkg_preview_install(const pkg_resolver_universe_t *u,
                        const char *target_cap_id,
                        const cap_version_constraint_t *constraint,
                        const pkg_preview_budget_t *budget,
                        pkg_transaction_preview_t *out_preview);

int pkg_preview_remove(const pkg_resolver_universe_t *u,
                       const char *target_cap_id,
                       bool cascade,
                       bool prune_unused_deps,
                       const pkg_preview_budget_t *budget,
                       pkg_transaction_preview_t *out_preview);

int pkg_preview_format_summary(const pkg_transaction_preview_t *preview,
                               char *out_buf,
                               size_t buf_cap,
                               size_t *out_len);

#endif /* ZEFITE_APPS_PKG_PREVIEW_H */
