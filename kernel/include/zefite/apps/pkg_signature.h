#ifndef ZEFITE_APPS_PKG_SIGNATURE_H
#define ZEFITE_APPS_PKG_SIGNATURE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/lib/ed25519.h"
#include "zefite/apps/cap_manifest.h"

/* Protocol & ABI Invariants (INVARIANT) */
#define PKG_REPO_META_MAGIC          0x5A524550U /* "ZREP" */
#define PKG_REPO_META_SCHEMA_VERSION 1U
#define PKG_SIG_DOMAIN_MANIFEST      "ZEFITE-CAP-V1"
#define PKG_SIG_DOMAIN_REPO_META     "ZEFITE-REP-V1"
#define PKG_SIG_DOMAIN_LEN           13U

/* Trust Store Capacity (MANIFEST) */
#define PKG_TRUST_MAX_KEYS           32U

/* Trusted Key Role */
typedef enum pkg_key_role {
    PKG_KEY_ROLE_ROOT = 0,
    PKG_KEY_ROLE_PUBLISHER,
    PKG_KEY_ROLE_REPO_META
} pkg_key_role_t;

/* Trusted Publisher / Repository Public Key Entry */
typedef struct pkg_trusted_key {
    bool active;
    bool revoked;
    cap_sig_algorithm_t algorithm;
    pkg_key_role_t role;
    char publisher_id[CAP_MANIFEST_PUB_MAX];
    char key_id[CAP_MANIFEST_KEY_ID_MAX];
    uint8_t public_key[ED25519_PUBLIC_KEY_SIZE];
    uint8_t fingerprint_sha256[SHA256_DIGEST_SIZE];
    uint64_t not_before_epoch;
    uint64_t not_after_epoch;
    char revocation_reason[CAP_MANIFEST_REASON_MAX];
} pkg_trusted_key_t;

/* System Trust Store (Keyring + Anti-Rollback Floor) */
typedef struct pkg_trust_store {
    pkg_trusted_key_t keys[PKG_TRUST_MAX_KEYS];
    size_t key_count;
    uint64_t min_repo_serial;
    spinlock_t lock;
} pkg_trust_store_t;

/* Signed Repository Metadata Contract */
typedef struct pkg_repo_metadata {
    uint32_t magic;
    uint16_t schema_version;
    char repo_id[CAP_MANIFEST_ID_MAX];
    char repo_url[CAP_MANIFEST_PATH_MAX];
    char publisher_id[CAP_MANIFEST_PUB_MAX];
    cap_update_channel_t channel;
    uint64_t serial;
    uint64_t issued_epoch;
    uint64_t expires_epoch;
    uint32_t package_count;
    uint8_t index_sha256[SHA256_DIGEST_SIZE];
    cap_sig_algorithm_t algorithm;
    char key_id[CAP_MANIFEST_KEY_ID_MAX];
    uint8_t signature[ED25519_SIGNATURE_SIZE];
} pkg_repo_metadata_t;

/* Trust Store Lifecycle & Key Governance */
int pkg_trust_store_init(pkg_trust_store_t *store);

int pkg_trust_store_add_key(pkg_trust_store_t *store,
                            const char *publisher_id,
                            const char *key_id,
                            pkg_key_role_t role,
                            const uint8_t public_key[ED25519_PUBLIC_KEY_SIZE],
                            uint64_t not_before_epoch,
                            uint64_t not_after_epoch);

int pkg_trust_store_revoke_key(pkg_trust_store_t *store,
                               const char *publisher_id,
                               const char *key_id,
                               const char *reason);

int pkg_trust_store_lookup(const pkg_trust_store_t *store,
                           const char *publisher_id,
                           const char *key_id,
                           pkg_trusted_key_t *out_key);

int pkg_trust_store_commit_repo_serial(pkg_trust_store_t *store, uint64_t serial);

/* Capability Manifest Signing & Verification */
int pkg_sig_sign_manifest(cap_manifest_t *manifest,
                          const uint8_t seed[ED25519_SEED_SIZE],
                          const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                          const char *key_id,
                          uint64_t timestamp_epoch);

int pkg_sig_verify_manifest(const pkg_trust_store_t *store,
                            const cap_manifest_t *manifest,
                            uint64_t current_epoch,
                            cap_manifest_validation_result_t *out_diag);

/* Package File Payload Verification */
int pkg_sig_verify_file_payload(const cap_owned_file_t *file_entry,
                                const void *data,
                                size_t data_len);

/* Signed Repository Metadata Contract */
int pkg_repo_meta_init(pkg_repo_metadata_t *meta,
                       const char *repo_id,
                       const char *repo_url,
                       const char *publisher_id,
                       cap_update_channel_t channel,
                       uint64_t serial,
                       uint64_t issued_epoch,
                       uint64_t expires_epoch);

int pkg_repo_meta_compute_digest(const pkg_repo_metadata_t *meta,
                                 uint8_t out_sha256[SHA256_DIGEST_SIZE]);

int pkg_repo_meta_sign(pkg_repo_metadata_t *meta,
                       const uint8_t seed[ED25519_SEED_SIZE],
                       const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                       const char *key_id);

int pkg_repo_meta_verify(const pkg_trust_store_t *store,
                         const pkg_repo_metadata_t *meta,
                         uint64_t current_epoch,
                         bool enforce_anti_rollback,
                         cap_manifest_validation_result_t *out_diag);

#endif /* ZEFITE_APPS_PKG_SIGNATURE_H */
