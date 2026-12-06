#ifndef ZEFITE_APPS_PKG_RESOLVER_H
#define ZEFITE_APPS_PKG_RESOLVER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/apps/app_contract.h"
#include "zefite/apps/cap_manifest.h"

/* Resolver Graph Capacity Bounds (MANIFEST) */
#define PKG_RESOLVER_MAX_INSTALLED  32U
#define PKG_RESOLVER_MAX_CANDIDATES 64U
#define PKG_RESOLVER_MAX_PLAN_STEPS 64U

/* Resolution Operation Kind */
typedef enum pkg_plan_op {
    PKG_OP_INSTALL = 0,
    PKG_OP_REMOVE
} pkg_plan_op_t;

/* Individual Plan Step Action */
typedef enum pkg_plan_action {
    PKG_ACTION_INSTALL = 0,
    PKG_ACTION_UPGRADE,
    PKG_ACTION_REMOVE,
    PKG_ACTION_KEEP_SHARED,
    PKG_ACTION_SKIP_OPTIONAL
} pkg_plan_action_t;

/* Installed Capability State */
typedef struct pkg_installed_cap {
    bool active;
    bool explicitly_installed;
    cap_manifest_t manifest;
} pkg_installed_cap_t;

/* Resolver Universe (Installed Set + Available Candidates + Host Context) */
typedef struct pkg_resolver_universe {
    cap_manifest_arch_t host_arch;
    app_contract_version_t host_os_ver;
    pkg_installed_cap_t installed[PKG_RESOLVER_MAX_INSTALLED];
    size_t installed_count;
    cap_manifest_t candidates[PKG_RESOLVER_MAX_CANDIDATES];
    size_t candidate_count;
} pkg_resolver_universe_t;

/* Ordered Resolution Plan Step */
typedef struct pkg_plan_step {
    char cap_id[CAP_MANIFEST_ID_MAX];
    app_contract_version_t version;
    pkg_plan_action_t action;
    cap_dep_kind_t reason_dep_kind;
    bool explicitly_requested;
    uint64_t download_bytes;
    int64_t installed_delta_bytes;
    uint64_t staging_bytes;
    uint32_t dependents_after;
} pkg_plan_step_t;

/* Computed Install / Removal Plan & Diagnostic */
typedef struct pkg_resolution_plan {
    pkg_plan_op_t operation;
    char target_cap_id[CAP_MANIFEST_ID_MAX];
    int status_code;
    char conflict_cap_id[CAP_MANIFEST_ID_MAX];
    char detail[128];
    pkg_plan_step_t steps[PKG_RESOLVER_MAX_PLAN_STEPS];
    size_t step_count;
    uint64_t total_download_bytes;
    int64_t total_installed_delta_bytes;
    uint64_t total_staging_bytes;
} pkg_resolution_plan_t;

/* Universe Construction & Query */
int pkg_resolver_universe_init(pkg_resolver_universe_t *u,
                               cap_manifest_arch_t host_arch,
                               const app_contract_version_t *host_os_ver);

int pkg_resolver_add_installed(pkg_resolver_universe_t *u,
                               const cap_manifest_t *manifest,
                               bool explicitly_installed);

int pkg_resolver_add_candidate(pkg_resolver_universe_t *u,
                               const cap_manifest_t *manifest);

const pkg_installed_cap_t *pkg_resolver_find_installed(const pkg_resolver_universe_t *u,
                                                       const char *cap_id);

uint32_t pkg_resolver_count_dependents(const pkg_resolver_universe_t *u,
                                       const char *cap_id);

/* Install & Removal Plan Computation */
int pkg_resolver_plan_install(const pkg_resolver_universe_t *u,
                              const char *target_cap_id,
                              const cap_version_constraint_t *constraint,
                              pkg_resolution_plan_t *out_plan);

int pkg_resolver_plan_remove(const pkg_resolver_universe_t *u,
                             const char *target_cap_id,
                             bool cascade,
                             bool prune_unused_deps,
                             pkg_resolution_plan_t *out_plan);

#endif /* ZEFITE_APPS_PKG_RESOLVER_H */
