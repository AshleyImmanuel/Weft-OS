#ifndef ZEFITE_INSTALLER_BACKUP_GATE_H
#define ZEFITE_INSTALLER_BACKUP_GATE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"
#include "zefite/installer/install_preview.h"

/* Backup Gate Limits & Scopes (INVARIANT) */
#define INSTALLER_BACKUP_ID_MAX             48U
#define INSTALLER_BACKUP_DEFAULT_MAX_AGE_S  86400ULL

#define INSTALLER_BACKUP_SCOPE_NONE         0U
#define INSTALLER_BACKUP_SCOPE_PTABLE       (1U << 0)
#define INSTALLER_BACKUP_SCOPE_ESP          (1U << 1)
#define INSTALLER_BACKUP_SCOPE_USER_DATA    (1U << 2)

/* Verified Backup Evidence Record (never implies backup exists unless verified) */
typedef struct installer_backup_record {
    bool     backup_present;
    bool     verified_digest_present;
    bool     recovery_media_verified;
    char     target_disk_id[INSTALLER_DISK_ID_MAX];
    char     backup_id[INSTALLER_BACKUP_ID_MAX];
    uint64_t created_epoch;
    uint64_t verified_epoch;
    uint64_t backup_bytes;
    uint32_t backup_scope_flags;
    uint8_t  expected_sha256[SHA256_DIGEST_SIZE];
    uint8_t  actual_sha256[SHA256_DIGEST_SIZE];
} installer_backup_record_t;

/* Prerequisite Evaluation Policy */
typedef struct installer_gate_policy {
    uint64_t current_epoch;
    uint64_t max_backup_age_secs; /* 0 = INSTALLER_BACKUP_DEFAULT_MAX_AGE_S */
    bool     require_recovery_media;
    bool     require_ptable_and_esp_backup;
    uint64_t min_headroom_bytes;
} installer_gate_policy_t;

/* Gate Verdict Bound to Plan SHA-256 */
typedef struct installer_backup_gate_verdict {
    bool     passed;
    int      status_code;
    bool     backup_verified;
    bool     space_verified;
    bool     recovery_verified;
    bool     freshness_verified;
    uint8_t  plan_sha256[SHA256_DIGEST_SIZE];
    uint8_t  backup_sha256[SHA256_DIGEST_SIZE];
    char     block_reason[128];
    char     rescue_instructions[160];
    uint8_t  verdict_sha256[SHA256_DIGEST_SIZE];
} installer_backup_gate_verdict_t;

/* Backup Record Setup, Digest Verification & Gate Enforcement */
int installer_backup_record_init(installer_backup_record_t *rec,
                                 const char *disk_id,
                                 const char *backup_id,
                                 uint32_t scope_flags,
                                 uint64_t created_epoch);

int installer_backup_verify_buffer(installer_backup_record_t *rec,
                                   const uint8_t *backup_data,
                                   size_t backup_len,
                                   const uint8_t expected_sha256[SHA256_DIGEST_SIZE],
                                   uint64_t verify_epoch);

int installer_backup_gate_evaluate(const installer_plan_preview_t *preview,
                                   const installer_backup_record_t *backup,
                                   const installer_gate_policy_t *policy,
                                   installer_backup_gate_verdict_t *out_verdict);

#endif /* ZEFITE_INSTALLER_BACKUP_GATE_H */
