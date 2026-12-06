#include "gp_test_harness.h"

static void make_upd_pkg(pkg_archive_bundle_t *b,
                         const char *cap_id,
                         uint16_t maj,
                         const char *path,
                         const uint8_t *bytes,
                         size_t len,
                         const uint8_t seed[ED25519_SEED_SIZE],
                         const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&b->manifest.version, maj, 0, 0);
    b->manifest.download_size_bytes = len;
    b->manifest.installed_size_bytes = len * 2;
    b->manifest.staging_size_bytes = len;
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bytes, len, h);
    assert(cap_manifest_add_file(&b->manifest, path, CAP_FILE_BINARY, len, 0755, h, false) == 0);
    b->files[0].data = bytes;
    b->files[0].size = len;
    strncpy(b->files[0].path, path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "u06-k1", 1750000000ULL) == 0);
}

int main(void) {
    printf("[test_gp_updater_ui] Running U06 system updater UI tests...\n");
    gp_test_init_kernel_env();

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x21 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u06-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    assert(store && cache);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);

    const uint8_t v1[] = "SHELL_UPD_V1";
    const uint8_t v2[] = "SHELL_UPD_V2_FIXED";
    pkg_archive_bundle_t b1, b2;
    make_upd_pkg(&b1, "org.zefite.desktop", 1, "/bin/zshell", v1, sizeof(v1) - 1, seed, pk);
    make_upd_pkg(&b2, "org.zefite.desktop", 2, "/bin/zshell", v2, sizeof(v2) - 1, seed, pk);
    assert(pkg_resolver_add_candidate(&store->universe, &b1.manifest) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.desktop", NULL, &b1, 1, &iopts, &res) == 0);

    /* Index v2 */
    assert(pkg_repo_index_init(&cache->index, "org.zefite.repo", CAP_CHANNEL_STABLE,
                               1, 1750000000ULL, 1760000000ULL) == 0);
    pkg_repo_entry_t re;
    memset(&re, 0, sizeof(re));
    strncpy(re.cap_id, b2.manifest.cap_id, sizeof(re.cap_id) - 1);
    strncpy(re.display_name, b2.manifest.display_name, sizeof(re.display_name) - 1);
    strncpy(re.publisher_id, "org.zefite.official", sizeof(re.publisher_id) - 1);
    re.version = b2.manifest.version;
    re.min_os_version = b2.manifest.min_os_version;
    re.supported_archs = b2.manifest.supported_archs;
    re.download_size_bytes = b2.manifest.download_size_bytes;
    re.installed_size_bytes = b2.manifest.installed_size_bytes;
    strncpy(re.archive_rel_path, "packages/zshell-2.0.zpk", sizeof(re.archive_rel_path) - 1);
    assert(pkg_repo_index_add_entry(&cache->index, &re) == 0);
    assert(pkg_repo_meta_init(&cache->meta, "org.zefite.repo", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              1, 1750000000ULL, 1760000000ULL) == 0);
    assert(pkg_repo_index_bind_metadata(&cache->index, &cache->meta) == 0);
    assert(pkg_repo_meta_sign(&cache->meta, seed, pk, "u06-k1") == 0);
    cache->has_valid_index = true;
    cache->index_fetched_epoch = 1750000100ULL;

    gp_updater_ui_t ui;
    assert(gp_updater_ui_init(&ui, &host_os) == 0);

    /* 1. Offline check surfaces GP_UPD_STATE_OFFLINE */
    assert(gp_updater_ui_check(&ui, store, cache, false, 1750000200ULL) == -ENETDOWN);
    assert(ui.state == GP_UPD_STATE_OFFLINE);

    /* 2. Online check surfaces available v2 */
    assert(gp_updater_ui_check(&ui, store, cache, true, 1750000200ULL) == 0);
    assert(ui.state == GP_UPD_STATE_UPDATES_AVAILABLE && ui.candidate_count == 1);

    /* 3. Bad update rolls back cleanly and UI reports FAILED_ROLLED_BACK */
    pkg_txn_options_t bad_opts = { .current_epoch = 1750000200ULL,
                                   .fault_point = PKG_FAULT_HEALTH_CHECK_FAIL,
                                   .auto_recover_on_failure = true };
    assert(gp_updater_ui_apply(&ui, store, &trust, cache, "org.zefite.desktop", &b2, 1, &bad_opts, &res) == -EAGAIN);
    assert(ui.state == GP_UPD_STATE_FAILED_ROLLED_BACK);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.desktop")->manifest.version.major == 1);

    /* 4. Valid apply transitions to GP_UPD_STATE_UP_TO_DATE and v2 */
    assert(gp_updater_ui_apply(&ui, store, &trust, cache, "org.zefite.desktop", &b2, 1, &iopts, &res) == 0);
    assert(ui.state == GP_UPD_STATE_UP_TO_DATE);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.desktop")->manifest.version.major == 2);

    free(cache);
    free(store);
    printf("[test_gp_updater_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
