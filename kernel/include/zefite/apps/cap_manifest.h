#ifndef ZEFITE_APPS_CAP_MANIFEST_H
#define ZEFITE_APPS_CAP_MANIFEST_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/capability.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/app_contract.h"

/* Protocol & ABI Invariants (INVARIANT) */
#define CAP_MANIFEST_MAGIC          0x5A434150U /* "ZCAP" */
#define CAP_MANIFEST_SCHEMA_VERSION 1U
#define CAP_MANIFEST_SIG_BYTES      64U
#define CAP_MANIFEST_MAX_RESTARTS   100U
#define CAP_MANIFEST_MAX_TEXT_BYTES 8192U

/* Schema Capacity Bounds (MANIFEST) */
#define CAP_MANIFEST_ID_MAX         64
#define CAP_MANIFEST_NAME_MAX       64
#define CAP_MANIFEST_DESC_MAX       192
#define CAP_MANIFEST_PUB_MAX        64
#define CAP_MANIFEST_PATH_MAX       128
#define CAP_MANIFEST_REASON_MAX     96
#define CAP_MANIFEST_KEY_ID_MAX     64
#define CAP_MANIFEST_RECOVERY_MAX   192
#define CAP_MANIFEST_SVC_NAME_MAX   32
#define CAP_MANIFEST_MAX_DEPS       16
#define CAP_MANIFEST_MAX_CONFLICTS  16
#define CAP_MANIFEST_MAX_SERVICES   8
#define CAP_MANIFEST_MAX_FILES      32

/* Capability Package Classification */
typedef enum cap_manifest_pack_class {
    CAP_PACK_BASE = 0,       /* Core General Purpose OS component (protected) */
    CAP_PACK_OPTIONAL,       /* Standard optional application or feature pack */
    CAP_PACK_MODE,           /* Top-level OS mode profile */
    CAP_PACK_DRIVER_EXT = 4  /* Value 3 is reserved for retired AI packages. */
} cap_manifest_pack_class_t;

static inline bool cap_manifest_pack_class_supported(uint64_t value) {
    return value == CAP_PACK_BASE || value == CAP_PACK_OPTIONAL ||
           value == CAP_PACK_MODE || value == CAP_PACK_DRIVER_EXT;
}

/* Supported Hardware Architectures (Bitmask) */
typedef enum cap_manifest_arch {
    CAP_ARCH_NONE    = 0,
    CAP_ARCH_X86_64  = (1U << 0),
    CAP_ARCH_ARM64   = (1U << 1),
    CAP_ARCH_RISCV64 = (1U << 2),
    CAP_ARCH_ANY     = (CAP_ARCH_X86_64 | CAP_ARCH_ARM64 | CAP_ARCH_RISCV64)
} cap_manifest_arch_t;

/* Update Channels */
typedef enum cap_update_channel {
    CAP_CHANNEL_STABLE = 0,
    CAP_CHANNEL_LTS,
    CAP_CHANNEL_BETA,
    CAP_CHANNEL_NIGHTLY,
    CAP_CHANNEL_LOCAL
} cap_update_channel_t;

/* Dependency Semantics (TDD Section 8) */
typedef enum cap_dep_kind {
    CAP_DEP_REQUIRED_RUNTIME = 0,  /* Mandatory runtime dependency */
    CAP_DEP_OPTIONAL_INTEGRATION,  /* Soft enhancement if installed */
    CAP_DEP_SHARED_SERVICE,        /* Reference-counted shared system service */
    CAP_DEP_MUTUALLY_EXCLUSIVE     /* Cannot coexist with target capability */
} cap_dep_kind_t;

/* Semantic Version Constraint Range */
typedef struct cap_version_constraint {
    bool has_min;
    bool has_max;
    app_contract_version_t min_version; /* Inclusive lower bound */
    app_contract_version_t max_version; /* Exclusive upper bound */
} cap_version_constraint_t;

/* Capability Dependency Declaration */
typedef struct cap_dependency_entry {
    char cap_id[CAP_MANIFEST_ID_MAX];
    cap_dep_kind_t kind;
    cap_version_constraint_t constraint;
    bool shared_ref_protected;
} cap_dependency_entry_t;

/* Capability Conflict Declaration */
typedef struct cap_conflict_entry {
    char cap_id[CAP_MANIFEST_ID_MAX];
    cap_version_constraint_t constraint;
    char reason[CAP_MANIFEST_REASON_MAX];
} cap_conflict_entry_t;

/* Permission Scopes Requested by Capability (Bitmask) */
typedef enum cap_perm_scope {
    CAP_PERM_NONE       = 0,
    CAP_PERM_FILESYSTEM = (1U << 0),
    CAP_PERM_NETWORK    = (1U << 1),
    CAP_PERM_DEVICE     = (1U << 2),
    CAP_PERM_SERVICE    = (1U << 3),
    CAP_PERM_ADMIN      = (1U << 4),
    CAP_PERM_IPC        = (1U << 5),
    CAP_PERM_DISPLAY    = (1U << 6),
    CAP_PERM_ALL_MASK   = 0x0000007FU
} cap_perm_scope_t;

/* Declared Permissions Specification */
typedef struct cap_permission_spec {
    uint32_t scopes;                                /* Bitmask of cap_perm_scope_t */
    uint32_t cap_rights_mask;                       /* Bitmask of CAP_RIGHT_* */
    char fs_read_paths[CAP_MANIFEST_PATH_MAX];      /* Colon-separated allowed read roots */
    char fs_write_paths[CAP_MANIFEST_PATH_MAX];     /* Colon-separated allowed write roots */
    char network_policy_note[CAP_MANIFEST_REASON_MAX];
    bool requires_elevation;
    bool requires_reboot_for_boundary;
} cap_permission_spec_t;

/* Service Startup Policy */
typedef enum cap_service_startup {
    CAP_SVC_START_MANUAL = 0,
    CAP_SVC_START_ON_DEMAND,
    CAP_SVC_START_AUTO_BOOT,
    CAP_SVC_START_MODE_GATED
} cap_service_startup_t;

/* Managed Service Declaration */
typedef struct cap_service_entry {
    char service_name[CAP_MANIFEST_SVC_NAME_MAX];
    char binary_path[CAP_MANIFEST_PATH_MAX];
    cap_service_startup_t startup_policy;
    app_restart_policy_t restart_policy;
    uint32_t max_restarts;
    uint16_t stop_order; /* Lower values stopped first on removal */
} cap_service_entry_t;

/* Owned File Role Classification */
typedef enum cap_file_role {
    CAP_FILE_BINARY = 0,
    CAP_FILE_LIBRARY,
    CAP_FILE_CONFIG,
    CAP_FILE_DATA,
    CAP_FILE_SERVICE_UNIT,
    CAP_FILE_DOC
} cap_file_role_t;

/* Owned File Entry */
typedef struct cap_owned_file {
    char path[CAP_MANIFEST_PATH_MAX];
    cap_file_role_t role;
    uint64_t size_bytes;
    uint16_t mode; /* POSIX permission bits (0..07777) */
    uint8_t sha256[SHA256_DIGEST_SIZE];
    bool preserve_on_remove;
} cap_owned_file_t;

/* Removal Behavior Policy */
typedef enum cap_removal_behavior {
    CAP_REMOVAL_STANDARD = 0,
    CAP_REMOVAL_PROTECTED_BASE, /* Cannot be uninstalled from standard system */
    CAP_REMOVAL_KEEP_USER_DATA, /* Retains user-created workspaces/labs */
    CAP_REMOVAL_PURGE           /* Removes configs and state with explicit consent */
} cap_removal_behavior_t;

/* Removal & Dependency Safety Plan */
typedef struct cap_removal_plan {
    cap_removal_behavior_t behavior;
    bool retain_shared_deps;
    bool prompt_user_data;
    bool require_service_stop;
    char user_data_path[CAP_MANIFEST_PATH_MAX];
    char fallback_mode_id[CAP_MANIFEST_ID_MAX];
} cap_removal_plan_t;

/* Rollback Strategy */
typedef enum cap_rollback_strategy {
    CAP_ROLLBACK_SNAPSHOT = 0,
    CAP_ROLLBACK_PREVIOUS_VERSION,
    CAP_ROLLBACK_DISABLE_FEATURE,
    CAP_ROLLBACK_CLEAN_ABORT
} cap_rollback_strategy_t;

/* Post-Install / Post-Update Health Check Kind */
typedef enum cap_health_check_kind {
    CAP_HEALTH_NONE = 0,
    CAP_HEALTH_SERVICE_PING,
    CAP_HEALTH_FILE_VERIFY,
    CAP_HEALTH_IPC_ENDPOINT
} cap_health_check_kind_t;

/* Health Check & Recovery Metadata */
typedef struct cap_recovery_plan {
    cap_rollback_strategy_t rollback_strategy;
    cap_health_check_kind_t health_check_kind;
    char health_target[CAP_MANIFEST_PATH_MAX];
    uint32_t health_timeout_ms;
    bool checkpoint_required;
    char recovery_instructions[CAP_MANIFEST_RECOVERY_MAX];
} cap_recovery_plan_t;

/* Cryptographic Signature Algorithm */
typedef enum cap_sig_algorithm {
    CAP_SIG_ALG_NONE = 0,
    CAP_SIG_ALG_ED25519,
    CAP_SIG_ALG_RSA_PSS_SHA256,
    CAP_SIG_ALG_ECDSA_P256
} cap_sig_algorithm_t;

/* Signature & Integrity Metadata */
typedef struct cap_signature_meta {
    cap_sig_algorithm_t algorithm;
    char publisher_id[CAP_MANIFEST_PUB_MAX];
    char key_id[CAP_MANIFEST_KEY_ID_MAX];
    uint64_t timestamp_epoch;
    uint8_t signature[CAP_MANIFEST_SIG_BYTES];
    uint16_t signature_len;
    uint8_t manifest_sha256[SHA256_DIGEST_SIZE];
} cap_signature_meta_t;

/* Complete Declarative Capability Manifest */
typedef struct cap_manifest {
    uint32_t magic;          /* CAP_MANIFEST_MAGIC */
    uint16_t schema_version; /* CAP_MANIFEST_SCHEMA_VERSION */

    char cap_id[CAP_MANIFEST_ID_MAX];
    char display_name[CAP_MANIFEST_NAME_MAX];
    char description[CAP_MANIFEST_DESC_MAX];
    app_contract_version_t version;
    app_contract_version_t min_os_version;

    cap_manifest_pack_class_t pack_class;
    uint32_t supported_archs; /* Bitmask of cap_manifest_arch_t */
    cap_update_channel_t update_channel;

    uint64_t download_size_bytes;
    uint64_t installed_size_bytes;
    uint64_t staging_size_bytes;

    cap_dependency_entry_t dependencies[CAP_MANIFEST_MAX_DEPS];
    uint16_t dep_count;

    cap_conflict_entry_t conflicts[CAP_MANIFEST_MAX_CONFLICTS];
    uint16_t conflict_count;

    cap_permission_spec_t permissions;

    cap_service_entry_t services[CAP_MANIFEST_MAX_SERVICES];
    uint16_t service_count;

    cap_owned_file_t files[CAP_MANIFEST_MAX_FILES];
    uint16_t file_count;

    cap_removal_plan_t removal;
    cap_recovery_plan_t recovery;
    cap_signature_meta_t signature;
} cap_manifest_t;

/* Structured Validation Diagnostic */
typedef struct cap_manifest_validation_result {
    int error_code;
    char field[48];
    char detail[128];
} cap_manifest_validation_result_t;

/* Initialization & Builder Helpers */
int cap_manifest_init_defaults(cap_manifest_t *manifest,
                               const char *cap_id,
                               const char *display_name,
                               const char *publisher_id);

int cap_manifest_add_dependency(cap_manifest_t *manifest,
                                const char *cap_id,
                                cap_dep_kind_t kind,
                                const cap_version_constraint_t *constraint);

int cap_manifest_add_conflict(cap_manifest_t *manifest,
                              const char *cap_id,
                              const cap_version_constraint_t *constraint,
                              const char *reason);

int cap_manifest_add_service(cap_manifest_t *manifest,
                             const char *service_name,
                             const char *binary_path,
                             cap_service_startup_t startup_policy,
                             app_restart_policy_t restart_policy,
                             uint32_t max_restarts,
                             uint16_t stop_order);

int cap_manifest_add_file(cap_manifest_t *manifest,
                          const char *path,
                          cap_file_role_t role,
                          uint64_t size_bytes,
                          uint16_t mode,
                          const uint8_t sha256[SHA256_DIGEST_SIZE],
                          bool preserve_on_remove);

/* Canonical Digest & Sealing */
int cap_manifest_compute_digest(const cap_manifest_t *manifest,
                                uint8_t out_sha256[SHA256_DIGEST_SIZE]);
int cap_manifest_seal_digest(cap_manifest_t *manifest);

/* Validation & Compatibility Checking */
bool cap_manifest_check_version_constraint(const cap_version_constraint_t *constraint,
                                           const app_contract_version_t *ver);

int cap_manifest_validate(const cap_manifest_t *manifest,
                          cap_manifest_validation_result_t *out_result);

int cap_manifest_validate_against_host(const cap_manifest_t *manifest,
                                       cap_manifest_arch_t host_arch,
                                       const app_contract_version_t *host_os_ver,
                                       cap_manifest_validation_result_t *out_result);

/* Untrusted Text Manifest Parser */
int cap_manifest_parse_kv(cap_manifest_t *manifest,
                          const char *text,
                          size_t text_len,
                          cap_manifest_validation_result_t *out_result);

#endif /* ZEFITE_APPS_CAP_MANIFEST_H */
