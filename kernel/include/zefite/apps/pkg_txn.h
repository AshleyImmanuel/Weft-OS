#ifndef ZEFITE_APPS_PKG_TXN_H
#define ZEFITE_APPS_PKG_TXN_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/cap_manifest.h"
#include "zefite/apps/pkg_signature.h"
#include "zefite/apps/pkg_resolver.h"
#include "zefite/apps/pkg_preview.h"

/* Journal Protocol Invariants (INVARIANT) */
#define PKG_TXN_JOURNAL_MAGIC 0x5A54584EU /* "ZTXN" */
#define PKG_TXN_MAX_FILES     64U
#define PKG_TXN_MAX_FILE_SIZE 1024U
#define PKG_TXN_MAX_BUNDLES   16U
#define PKG_TXN_MAX_SERVICES  32U

/* Transaction Lifecycle State */
typedef enum pkg_txn_state {
    PKG_TXN_IDLE = 0,
    PKG_TXN_PREPARED,
    PKG_TXN_STAGING,
    PKG_TXN_VERIFYING,
    PKG_TXN_COMMITTING,
    PKG_TXN_COMMITTED,
    PKG_TXN_ROLLED_BACK
} pkg_txn_state_t;

/* Deterministic Fault / Interruption Injection Points */
typedef enum pkg_txn_fault_point {
    PKG_FAULT_NONE = 0,
    PKG_FAULT_AFTER_PREPARE,
    PKG_FAULT_MID_STAGE,
    PKG_FAULT_AFTER_VERIFY,
    PKG_FAULT_MID_COMMIT,
    PKG_FAULT_HEALTH_CHECK_FAIL,
    PKG_FAULT_CANCEL_REQUESTED
} pkg_txn_fault_point_t;

/* Managed File Entry (Live, Staged, or Backup Snapshot) */
typedef struct pkg_txn_file_slot {
    bool active;
    char owner_cap_id[CAP_MANIFEST_ID_MAX];
    char path[CAP_MANIFEST_PATH_MAX];
    uint16_t mode;
    uint8_t sha256[SHA256_DIGEST_SIZE];
    uint8_t data[PKG_TXN_MAX_FILE_SIZE];
    size_t size;
} pkg_txn_file_slot_t;

/* Service Runtime Record */
typedef struct pkg_txn_service_slot {
    bool active;
    bool running;
    char owner_cap_id[CAP_MANIFEST_ID_MAX];
    char service_name[CAP_MANIFEST_SVC_NAME_MAX];
} pkg_txn_service_slot_t;

/* Package Archive Bundle Provided to Transaction Engine */
typedef struct pkg_archive_file_blob {
    char path[CAP_MANIFEST_PATH_MAX];
    const uint8_t *data;
    size_t size;
} pkg_archive_file_blob_t;

typedef struct pkg_archive_bundle {
    cap_manifest_t manifest;
    pkg_archive_file_blob_t files[CAP_MANIFEST_MAX_FILES];
    uint16_t file_count;
} pkg_archive_bundle_t;

/* Persistent Write-Ahead Recovery Journal */
typedef struct pkg_txn_journal {
    uint32_t magic;
    uint64_t txn_id;
    pkg_txn_state_t state;
    pkg_plan_op_t operation;
    char target_cap_id[CAP_MANIFEST_ID_MAX];
    uint32_t staged_file_count;
    uint32_t backup_file_count;
    uint32_t committed_steps;
    bool has_backup_universe;
    pkg_resolver_universe_t backup_universe;
    pkg_txn_file_slot_t staged_files[PKG_TXN_MAX_FILES];
    pkg_txn_file_slot_t backup_files[PKG_TXN_MAX_FILES];
    pkg_txn_service_slot_t backup_services[PKG_TXN_MAX_SERVICES];
    uint8_t journal_sha256[SHA256_DIGEST_SIZE];
} pkg_txn_journal_t;

/* Complete Transactional Package Store */
typedef struct pkg_txn_store {
    pkg_resolver_universe_t universe;
    pkg_txn_file_slot_t live_files[PKG_TXN_MAX_FILES];
    pkg_txn_service_slot_t services[PKG_TXN_MAX_SERVICES];
    pkg_txn_journal_t journal;
    uint64_t next_txn_id;
    spinlock_t lock;
} pkg_txn_store_t;

/* Optional Health Check Hook */
typedef int (*pkg_txn_health_fn)(void *ctx, const cap_manifest_t *manifest);

/* Transaction Execution Options */
typedef struct pkg_txn_options {
    uint64_t current_epoch;
    const pkg_preview_budget_t *budget;
    pkg_txn_fault_point_t fault_point;
    pkg_txn_health_fn health_check;
    void *health_ctx;
    bool auto_recover_on_failure;
} pkg_txn_options_t;

/* Transaction Execution Result */
typedef struct pkg_txn_result {
    uint64_t txn_id;
    int status_code;
    pkg_txn_state_t final_state;
    uint32_t installed_packages;
    uint32_t upgraded_packages;
    uint32_t removed_packages;
    uint32_t preserved_shared_packages;
    uint32_t files_committed;
    uint32_t files_removed;
    uint32_t files_preserved;
    uint32_t services_started;
    uint32_t services_stopped;
    bool rolled_back;
    cap_manifest_validation_result_t diag;
} pkg_txn_result_t;

/* Removal Transaction Options */
typedef struct pkg_txn_remove_options {
    bool cascade;
    bool prune_unused_deps;
    bool user_confirmed_purge;
    const pkg_preview_budget_t *budget;
    pkg_txn_fault_point_t fault_point;
    bool auto_recover_on_failure;
} pkg_txn_remove_options_t;

/* Store Lifecycle & Inspection */
int pkg_txn_store_init(pkg_txn_store_t *store,
                       cap_manifest_arch_t host_arch,
                       const app_contract_version_t *host_os_ver);

const pkg_txn_file_slot_t *pkg_txn_find_live_file(const pkg_txn_store_t *store,
                                                   const char *path);

const pkg_txn_service_slot_t *pkg_txn_find_service(const pkg_txn_store_t *store,
                                                   const char *service_name);

/* Transactional Install, Removal & Crash Recovery */
int pkg_txn_apply_install(pkg_txn_store_t *store,
                          const pkg_trust_store_t *trust_store,
                          const char *target_cap_id,
                          const cap_version_constraint_t *constraint,
                          const pkg_archive_bundle_t *bundles,
                          size_t bundle_count,
                          const pkg_txn_options_t *opts,
                          pkg_txn_result_t *out_result);

int pkg_txn_apply_remove(pkg_txn_store_t *store,
                         const char *target_cap_id,
                         const pkg_txn_remove_options_t *opts,
                         pkg_txn_result_t *out_result);

int pkg_txn_recover_on_boot(pkg_txn_store_t *store,
                            pkg_txn_result_t *out_result);

int pkg_txn_verify_consistency(const pkg_txn_store_t *store);

#endif /* ZEFITE_APPS_PKG_TXN_H */
