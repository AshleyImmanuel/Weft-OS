#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_update.h"

static void init_keys(pkg_trust_store_t *trust,
                      uint8_t seed[ED25519_SEED_SIZE],
                      uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x71 + i);
    ed25519_public_key(seed, pk);
    assert(pkg_trust_store_init(trust) == 0);
    assert(pkg_trust_store_add_key(trust, "org.zefite.official", "upd-key-1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);
}

static void make_bundle(pkg_archive_bundle_t *b,
                        const char *cap_id,
                        uint16_t maj,
                        uint16_t min,
                        const char *path,
                        const uint8_t *bytes,
                        size_t len,
                        const uint8_t seed[ED25519_SEED_SIZE],
                        const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&b->manifest.version, maj, min, 0);
    b->manifest.download_size_bytes = len;
    b->manifest.installed_size_bytes = len * 2;
    b->manifest.staging_size_bytes = len * 2;
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bytes, len, h);
    assert(cap_manifest_add_file(&b->manifest, path, CAP_FILE_BINARY, len, 0755, h, false) == 0);
    b->files[0].data = bytes;
    b->files[0].size = len;
    strncpy(b->files[0].path, path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "upd-key-1", 1750000000ULL) == 0);
}

static void test_update_check_apply_bad_update_and_powerloss(void) {
    printf("[test_pkg_update] Running test_update_check_apply_bad_update_and_powerloss...\n");

    pkg_trust_store_t trust;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_keys(&trust, seed, pk);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    assert(store != NULL && cache != NULL);

    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);

    const uint8_t v1_bin[] = "ZEFITE_EDITOR_V1_0";
    const uint8_t v2_bin[] = "ZEFITE_EDITOR_V2_0_FIXED";

    pkg_archive_bundle_t b1, b2;
    make_bundle(&b1, "org.zefite.app.editor", 1, 0, "/usr/bin/zedit", v1_bin, sizeof(v1_bin), seed, pk);
    make_bundle(&b2, "org.zefite.app.editor", 2, 0, "/usr/bin/zedit", v2_bin, sizeof(v2_bin), seed, pk);
    assert(pkg_resolver_add_candidate(&store->universe, &b1.manifest) == 0);

    pkg_txn_options_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.current_epoch = 1750000100ULL;
    opts.auto_recover_on_failure = true;

    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.editor", NULL, &b1, 1, &opts, &res) == 0);

    /* Populate repository cache with v2.0 */
    pkg_repo_index_t idx;
    assert(pkg_repo_index_init(&idx, "org.zefite.repo.stable", CAP_CHANNEL_STABLE,
                               1, 1750000000ULL, 1755000000ULL) == 0);
    pkg_repo_entry_t re;
    memset(&re, 0, sizeof(re));
    strncpy(re.cap_id, "org.zefite.app.editor", sizeof(re.cap_id) - 1);
    strncpy(re.display_name, "Zefite Editor", sizeof(re.display_name) - 1);
    strncpy(re.publisher_id, "org.zefite.official", sizeof(re.publisher_id) - 1);
    app_contract_version_init(&re.version, 2, 0, 0);
    app_contract_version_init(&re.min_os_version, 1, 0, 0);
    re.pack_class = CAP_PACK_OPTIONAL;
    re.supported_archs = CAP_ARCH_X86_64;
    re.download_size_bytes = sizeof(v2_bin);
    re.installed_size_bytes = sizeof(v2_bin) * 2;
    strncpy(re.archive_rel_path, "packages/zedit-2.0.zpk", sizeof(re.archive_rel_path) - 1);
    sha256_hash(v2_bin, sizeof(v2_bin), re.archive_sha256);
    memcpy(re.manifest_sha256, b2.manifest.signature.manifest_sha256, SHA256_DIGEST_SIZE);
    assert(pkg_repo_index_add_entry(&idx, &re) == 0);

    cache->index = idx;
    assert(pkg_repo_meta_init(&cache->meta, "org.zefite.repo.stable", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              1, 1750000000ULL, 1755000000ULL) == 0);
    assert(pkg_repo_index_bind_metadata(&idx, &cache->meta) == 0);
    assert(pkg_repo_meta_sign(&cache->meta, seed, pk, "upd-key-1") == 0);
    cache->index_fetched_epoch = 1750000100ULL;
    cache->has_valid_index = true;

    pkg_update_manager_t mgr;
    assert(pkg_update_manager_init(&mgr) == 0);

    pkg_update_candidate_t avail[4];
    size_t avail_count = 0;
    assert(pkg_update_check(&mgr, store, cache, 1750000200ULL, avail, 4, &avail_count) == 0);
    assert(avail_count == 1);
    assert(avail[0].new_version.major == 2);

    /* 1. Bad update (health check fail) rolls back cleanly to v1.0 */
    opts.current_epoch = 1750000200ULL;
    opts.fault_point = PKG_FAULT_HEALTH_CHECK_FAIL;
    opts.auto_recover_on_failure = true;
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.app.editor",
                                   &b2, 1, &opts, &res) == -EAGAIN);
    assert(mgr.total_rollbacks == 1);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.app.editor")->manifest.version.major == 1);

    /* 2. Power loss mid-commit during update recovers back to v1.0 */
    opts.fault_point = PKG_FAULT_MID_COMMIT;
    opts.auto_recover_on_failure = false;
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.app.editor",
                                   &b2, 1, &opts, &res) == -EIO);
    assert(pkg_txn_recover_on_boot(store, &res) == 0);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(memcmp(pkg_txn_find_live_file(store, "/usr/bin/zedit")->data, v1_bin, sizeof(v1_bin)) == 0);

    /* 3. Clean update succeeds to v2.0 */
    opts.fault_point = PKG_FAULT_NONE;
    opts.auto_recover_on_failure = true;
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.app.editor",
                                   &b2, 1, &opts, &res) == 0);
    assert(mgr.total_updates_applied == 1);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(memcmp(pkg_txn_find_live_file(store, "/usr/bin/zedit")->data, v2_bin, sizeof(v2_bin)) == 0);

    free(cache);
    free(store);
    printf("[test_pkg_update] test_update_check_apply_bad_update_and_powerloss passed.\n");
}

int main(void) {
    printf("[test_pkg_update] Starting Phase A09 Update Manager Unit Tests...\n");

    test_update_check_apply_bad_update_and_powerloss();

    printf("[test_pkg_update] ALL PHASE A09 UPDATE MANAGER TESTS PASSED.\n");
    return 0;
}
