#include "zefite/apps/pkg_signature.h"
#include "cap_manifest_internal.h"

/* --------------------------------------------------------------------------
 * Internal Helpers
 * -------------------------------------------------------------------------- */

static int fail_sig(cap_manifest_validation_result_t *diag,
                    int err,
                    const char *field,
                    const char *detail) {
    return cap_manifest_fail_validation(diag, err, field, detail);
}

static void build_domain_message(const char *domain,
                                 const uint8_t digest[SHA256_DIGEST_SIZE],
                                 uint8_t out_msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE]) {
    kmemcpy(out_msg, domain, PKG_SIG_DOMAIN_LEN);
    kmemcpy(out_msg + PKG_SIG_DOMAIN_LEN, digest, SHA256_DIGEST_SIZE);
}

static bool is_valid_repo_url(const char *url, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(url, max_buf, &len) || len < 8) {
        return false;
    }
    bool is_https = (kstrncmp(url, "https://", 8) == 0);
    bool is_local = (kstrncmp(url, "file:///", 8) == 0);
    if (!is_https && !is_local) {
        return false;
    }
    return cap_manifest_is_valid_nonempty_text(url, max_buf);
}

static int validate_trusted_key_for_op(const pkg_trust_store_t *store,
                                       const char *publisher_id,
                                       const char *key_id,
                                       cap_sig_algorithm_t alg,
                                       pkg_key_role_t required_role,
                                       uint64_t signed_epoch,
                                       uint64_t current_epoch,
                                       pkg_trusted_key_t *out_key,
                                       cap_manifest_validation_result_t *diag) {
    if (alg != CAP_SIG_ALG_ED25519) {
        return fail_sig(diag, -EPROTONOSUPPORT, "signature.algorithm",
                        "unsupported package signature algorithm");
    }

    int rc = pkg_trust_store_lookup(store, publisher_id, key_id, out_key);
    if (rc != 0) {
        return fail_sig(diag, -EACCES, "signature.key_id",
                        "signing key not present in trust store");
    }
    if (out_key->revoked) {
        return fail_sig(diag, -EACCES, "signature.key_id",
                        "signing key has been revoked");
    }
    if (out_key->algorithm != alg) {
        return fail_sig(diag, -EPERM, "signature.algorithm",
                        "signature algorithm mismatches trusted key");
    }
    if (out_key->role != required_role && out_key->role != PKG_KEY_ROLE_ROOT) {
        return fail_sig(diag, -EPERM, "signature.key_id",
                        "trusted key lacks required signing role");
    }
    if (signed_epoch < out_key->not_before_epoch || signed_epoch > out_key->not_after_epoch) {
        return fail_sig(diag, -ETIMEDOUT, "signature.timestamp_epoch",
                        "signature timestamp outside key validity window");
    }
    if (current_epoch != 0 &&
        (current_epoch < out_key->not_before_epoch || current_epoch > out_key->not_after_epoch)) {
        return fail_sig(diag, -ETIMEDOUT, "signature.key_id",
                        "trusted signing key expired or not yet valid");
    }
    return 0;
}

/* --------------------------------------------------------------------------
 * Trust Store Governance
 * -------------------------------------------------------------------------- */

int pkg_trust_store_init(pkg_trust_store_t *store) {
    if (!store) {
        return -EINVAL;
    }
    kmemset(store, 0, sizeof(*store));
    spinlock_init(&store->lock);
    return 0;
}

int pkg_trust_store_add_key(pkg_trust_store_t *store,
                            const char *publisher_id,
                            const char *key_id,
                            pkg_key_role_t role,
                            const uint8_t public_key[ED25519_PUBLIC_KEY_SIZE],
                            uint64_t not_before_epoch,
                            uint64_t not_after_epoch) {
    if (!store || !publisher_id || !key_id || !public_key) {
        return -EINVAL;
    }
    if (!cap_manifest_is_valid_reverse_dns_id(publisher_id, CAP_MANIFEST_PUB_MAX)) {
        return -EINVAL;
    }
    if (!cap_manifest_is_valid_nonempty_text(key_id, CAP_MANIFEST_KEY_ID_MAX)) {
        return -EINVAL;
    }
    if (role < PKG_KEY_ROLE_ROOT || role > PKG_KEY_ROLE_REPO_META) {
        return -EINVAL;
    }
    if (cap_manifest_is_zero_bytes(public_key, ED25519_PUBLIC_KEY_SIZE)) {
        return -EINVAL;
    }
    if (not_after_epoch <= not_before_epoch) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&store->lock);

    for (size_t i = 0; i < PKG_TRUST_MAX_KEYS; i++) {
        if (store->keys[i].active &&
            kstrcmp(store->keys[i].publisher_id, publisher_id) == 0 &&
            kstrcmp(store->keys[i].key_id, key_id) == 0) {
            spinlock_irqrestore(&store->lock, flags);
            return -EEXIST;
        }
    }

    if (store->key_count >= PKG_TRUST_MAX_KEYS) {
        spinlock_irqrestore(&store->lock, flags);
        return -ENOSPC;
    }

    pkg_trusted_key_t *slot = NULL;
    for (size_t i = 0; i < PKG_TRUST_MAX_KEYS; i++) {
        if (!store->keys[i].active) {
            slot = &store->keys[i];
            break;
        }
    }
    if (!slot) {
        spinlock_irqrestore(&store->lock, flags);
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->revoked = false;
    slot->algorithm = CAP_SIG_ALG_ED25519;
    slot->role = role;
    kstrlcpy(slot->publisher_id, publisher_id, sizeof(slot->publisher_id));
    kstrlcpy(slot->key_id, key_id, sizeof(slot->key_id));
    kmemcpy(slot->public_key, public_key, ED25519_PUBLIC_KEY_SIZE);
    sha256_hash(public_key, ED25519_PUBLIC_KEY_SIZE, slot->fingerprint_sha256);
    slot->not_before_epoch = not_before_epoch;
    slot->not_after_epoch = not_after_epoch;
    store->key_count++;

    spinlock_irqrestore(&store->lock, flags);
    return 0;
}

int pkg_trust_store_revoke_key(pkg_trust_store_t *store,
                               const char *publisher_id,
                               const char *key_id,
                               const char *reason) {
    if (!store || !publisher_id || !key_id) {
        return -EINVAL;
    }
    if (!cap_manifest_is_valid_nonempty_text(reason, CAP_MANIFEST_REASON_MAX)) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&store->lock);
    for (size_t i = 0; i < PKG_TRUST_MAX_KEYS; i++) {
        pkg_trusted_key_t *k = &store->keys[i];
        if (k->active &&
            kstrcmp(k->publisher_id, publisher_id) == 0 &&
            kstrcmp(k->key_id, key_id) == 0) {
            k->revoked = true;
            kstrlcpy(k->revocation_reason, reason, sizeof(k->revocation_reason));
            spinlock_irqrestore(&store->lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&store->lock, flags);
    return -ENOENT;
}

int pkg_trust_store_lookup(const pkg_trust_store_t *store,
                           const char *publisher_id,
                           const char *key_id,
                           pkg_trusted_key_t *out_key) {
    if (!store || !publisher_id || !key_id) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&((pkg_trust_store_t *)store)->lock);
    for (size_t i = 0; i < PKG_TRUST_MAX_KEYS; i++) {
        const pkg_trusted_key_t *k = &store->keys[i];
        if (k->active &&
            kstrcmp(k->publisher_id, publisher_id) == 0 &&
            kstrcmp(k->key_id, key_id) == 0) {
            if (out_key) {
                *out_key = *k;
            }
            spinlock_irqrestore(&((pkg_trust_store_t *)store)->lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&((pkg_trust_store_t *)store)->lock, flags);
    return -ENOENT;
}

int pkg_trust_store_commit_repo_serial(pkg_trust_store_t *store, uint64_t serial) {
    if (!store || serial == 0) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&store->lock);
    if (serial < store->min_repo_serial) {
        spinlock_irqrestore(&store->lock, flags);
        return -EPERM;
    }
    store->min_repo_serial = serial;
    spinlock_irqrestore(&store->lock, flags);
    return 0;
}

/* --------------------------------------------------------------------------
 * Capability Manifest Signing & Verification
 * -------------------------------------------------------------------------- */

int pkg_sig_sign_manifest(cap_manifest_t *manifest,
                          const uint8_t seed[ED25519_SEED_SIZE],
                          const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                          const char *key_id,
                          uint64_t timestamp_epoch) {
    if (!manifest || !seed || !pk || !key_id || timestamp_epoch == 0) {
        return -EINVAL;
    }

    manifest->signature.algorithm = CAP_SIG_ALG_ED25519;
    kstrlcpy(manifest->signature.key_id, key_id, sizeof(manifest->signature.key_id));
    manifest->signature.timestamp_epoch = timestamp_epoch;
    manifest->signature.signature_len = ED25519_SIGNATURE_SIZE;

    int rc = cap_manifest_seal_digest(manifest);
    if (rc != 0) {
        return rc;
    }

    uint8_t msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE];
    build_domain_message(PKG_SIG_DOMAIN_MANIFEST, manifest->signature.manifest_sha256, msg);
    ed25519_sign(msg, sizeof(msg), seed, pk, manifest->signature.signature);
    return 0;
}

int pkg_sig_verify_manifest(const pkg_trust_store_t *store,
                            const cap_manifest_t *manifest,
                            uint64_t current_epoch,
                            cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!store || !manifest) {
        return fail_sig(out_diag, -EINVAL, "manifest", "null trust store or manifest");
    }

    int rc = cap_manifest_validate(manifest, out_diag);
    if (rc != 0) {
        return rc;
    }
    if (manifest->signature.signature_len != ED25519_SIGNATURE_SIZE) {
        return fail_sig(out_diag, -EINVAL, "signature.signature_len",
                        "invalid Ed25519 signature length");
    }

    pkg_trusted_key_t key;
    rc = validate_trusted_key_for_op(store,
                                     manifest->signature.publisher_id,
                                     manifest->signature.key_id,
                                     manifest->signature.algorithm,
                                     PKG_KEY_ROLE_PUBLISHER,
                                     manifest->signature.timestamp_epoch,
                                     current_epoch,
                                     &key,
                                     out_diag);
    if (rc != 0) {
        return rc;
    }

    uint8_t msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE];
    build_domain_message(PKG_SIG_DOMAIN_MANIFEST, manifest->signature.manifest_sha256, msg);
    if (!ed25519_verify(manifest->signature.signature, msg, sizeof(msg), key.public_key)) {
        return fail_sig(out_diag, -EACCES, "signature.signature",
                        "Ed25519 manifest signature verification failed");
    }

    return 0;
}

int pkg_sig_verify_file_payload(const cap_owned_file_t *file_entry,
                                const void *data,
                                size_t data_len) {
    if (!file_entry || (!data && data_len > 0)) {
        return -EINVAL;
    }
    if ((uint64_t)data_len != file_entry->size_bytes) {
        return -EBADMSG;
    }

    uint8_t actual[SHA256_DIGEST_SIZE];
    sha256_hash(data ? data : "", data_len, actual);
    if (!crypto_ct_equal(actual, file_entry->sha256, SHA256_DIGEST_SIZE)) {
        return -EILSEQ;
    }
    return 0;
}

/* --------------------------------------------------------------------------
 * Repository Metadata Signing & Verification
 * -------------------------------------------------------------------------- */

static void feed_u32_le(sha256_ctx_t *ctx, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFU),
        (uint8_t)((v >> 8) & 0xFFU),
        (uint8_t)((v >> 16) & 0xFFU),
        (uint8_t)((v >> 24) & 0xFFU)
    };
    sha256_update(ctx, le, sizeof(le));
}

static void feed_u64_le(sha256_ctx_t *ctx, uint64_t v) {
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)((v >> (i * 8)) & 0xFFULL);
    }
    sha256_update(ctx, le, sizeof(le));
}

static void feed_str_le(sha256_ctx_t *ctx, const char *s, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(s, max_buf, &len)) {
        len = max_buf;
    }
    feed_u32_le(ctx, (uint32_t)len);
    if (len > 0) {
        sha256_update(ctx, s, len);
    }
}

int pkg_repo_meta_init(pkg_repo_metadata_t *meta,
                       const char *repo_id,
                       const char *repo_url,
                       const char *publisher_id,
                       cap_update_channel_t channel,
                       uint64_t serial,
                       uint64_t issued_epoch,
                       uint64_t expires_epoch) {
    if (!meta || !repo_id || !repo_url || !publisher_id) {
        return -EINVAL;
    }
    kmemset(meta, 0, sizeof(*meta));
    meta->magic = PKG_REPO_META_MAGIC;
    meta->schema_version = PKG_REPO_META_SCHEMA_VERSION;
    kstrlcpy(meta->repo_id, repo_id, sizeof(meta->repo_id));
    kstrlcpy(meta->repo_url, repo_url, sizeof(meta->repo_url));
    kstrlcpy(meta->publisher_id, publisher_id, sizeof(meta->publisher_id));
    meta->channel = channel;
    meta->serial = serial;
    meta->issued_epoch = issued_epoch;
    meta->expires_epoch = expires_epoch;
    return 0;
}

int pkg_repo_meta_compute_digest(const pkg_repo_metadata_t *meta,
                                 uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    if (!meta || !out_sha256) {
        return -EINVAL;
    }

    sha256_ctx_t ctx;
    sha256_init(&ctx);
    feed_u32_le(&ctx, meta->magic);
    feed_u32_le(&ctx, meta->schema_version);
    feed_str_le(&ctx, meta->repo_id, sizeof(meta->repo_id));
    feed_str_le(&ctx, meta->repo_url, sizeof(meta->repo_url));
    feed_str_le(&ctx, meta->publisher_id, sizeof(meta->publisher_id));
    feed_u32_le(&ctx, (uint32_t)meta->channel);
    feed_u64_le(&ctx, meta->serial);
    feed_u64_le(&ctx, meta->issued_epoch);
    feed_u64_le(&ctx, meta->expires_epoch);
    feed_u32_le(&ctx, meta->package_count);
    sha256_update(&ctx, meta->index_sha256, SHA256_DIGEST_SIZE);
    feed_u32_le(&ctx, (uint32_t)meta->algorithm);
    feed_str_le(&ctx, meta->key_id, sizeof(meta->key_id));
    sha256_final(&ctx, out_sha256);
    return 0;
}

int pkg_repo_meta_sign(pkg_repo_metadata_t *meta,
                       const uint8_t seed[ED25519_SEED_SIZE],
                       const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                       const char *key_id) {
    if (!meta || !seed || !pk || !key_id) {
        return -EINVAL;
    }
    meta->algorithm = CAP_SIG_ALG_ED25519;
    kstrlcpy(meta->key_id, key_id, sizeof(meta->key_id));

    uint8_t digest[SHA256_DIGEST_SIZE];
    int rc = pkg_repo_meta_compute_digest(meta, digest);
    if (rc != 0) {
        return rc;
    }

    uint8_t msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE];
    build_domain_message(PKG_SIG_DOMAIN_REPO_META, digest, msg);
    ed25519_sign(msg, sizeof(msg), seed, pk, meta->signature);
    return 0;
}

int pkg_repo_meta_verify(const pkg_trust_store_t *store,
                         const pkg_repo_metadata_t *meta,
                         uint64_t current_epoch,
                         bool enforce_anti_rollback,
                         cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!store || !meta) {
        return fail_sig(out_diag, -EINVAL, "repo_meta", "null trust store or repository metadata");
    }
    if (meta->magic != PKG_REPO_META_MAGIC) {
        return fail_sig(out_diag, -EBADMSG, "repo.magic", "invalid repository metadata magic");
    }
    if (meta->schema_version != PKG_REPO_META_SCHEMA_VERSION) {
        return fail_sig(out_diag, -EPROTONOSUPPORT, "repo.schema_version",
                        "unsupported repository metadata version");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(meta->repo_id, sizeof(meta->repo_id))) {
        return fail_sig(out_diag, -EINVAL, "repo.repo_id", "invalid reverse-DNS repo_id");
    }
    if (!is_valid_repo_url(meta->repo_url, sizeof(meta->repo_url))) {
        return fail_sig(out_diag, -EINVAL, "repo.repo_url", "repository URL must use https:// or file:///");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(meta->publisher_id, sizeof(meta->publisher_id))) {
        return fail_sig(out_diag, -EINVAL, "repo.publisher_id", "invalid publisher_id");
    }
    if (meta->channel < CAP_CHANNEL_STABLE || meta->channel > CAP_CHANNEL_LOCAL) {
        return fail_sig(out_diag, -EINVAL, "repo.channel", "unknown repository channel");
    }
    if (meta->serial == 0) {
        return fail_sig(out_diag, -EINVAL, "repo.serial", "repository serial must be >= 1");
    }
    if (meta->issued_epoch == 0 || meta->expires_epoch <= meta->issued_epoch) {
        return fail_sig(out_diag, -EINVAL, "repo.expires_epoch", "invalid repository validity window");
    }
    if (current_epoch != 0 && current_epoch > meta->expires_epoch) {
        return fail_sig(out_diag, -ETIMEDOUT, "repo.expires_epoch", "repository metadata expired");
    }
    if (enforce_anti_rollback && meta->serial < store->min_repo_serial) {
        return fail_sig(out_diag, -EPERM, "repo.serial", "repository rollback detected");
    }
    if (cap_manifest_is_zero_bytes(meta->index_sha256, SHA256_DIGEST_SIZE)) {
        return fail_sig(out_diag, -EBADMSG, "repo.index_sha256", "repository index SHA-256 missing");
    }

    pkg_trusted_key_t key;
    int rc = validate_trusted_key_for_op(store,
                                         meta->publisher_id,
                                         meta->key_id,
                                         meta->algorithm,
                                         PKG_KEY_ROLE_REPO_META,
                                         meta->issued_epoch,
                                         current_epoch,
                                         &key,
                                         out_diag);
    if (rc != 0) {
        return rc;
    }

    uint8_t digest[SHA256_DIGEST_SIZE];
    rc = pkg_repo_meta_compute_digest(meta, digest);
    if (rc != 0) {
        return fail_sig(out_diag, rc, "repo.digest", "failed to compute repository metadata digest");
    }

    uint8_t msg[PKG_SIG_DOMAIN_LEN + SHA256_DIGEST_SIZE];
    build_domain_message(PKG_SIG_DOMAIN_REPO_META, digest, msg);
    if (!ed25519_verify(meta->signature, msg, sizeof(msg), key.public_key)) {
        return fail_sig(out_diag, -EACCES, "repo.signature",
                        "Ed25519 repository metadata signature verification failed");
    }

    return 0;
}
