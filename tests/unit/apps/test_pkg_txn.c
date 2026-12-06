#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_txn.h"

static void init_publisher(pkg_trust_store_t *trust,
                           uint8_t seed[ED25519_SEED_SIZE],
                           uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) {
        seed[i] = (uint8_t)(0x40 + i);
    }
    ed25519_public_key(seed, pk);
    assert(pkg_trust_store_init(trust) == 0);
    assert(pkg_trust_store_add_key(trust, "org.zefite.official", "pub-2026",
                                   PKG_KEY_ROLE_PUBLISHER, pk, 1700000000ULL, 1800000000ULL) == 0);
}

static void make_signed_bundle(pkg_archive_bundle_t *b,
                               const char *cap_id,
                               uint16_t maj,
                               uint16_t min,
                               const char *file_path,
                               const uint8_t *file_data,
                               size_t file_size,
                               const char *svc_name,
                               const char *dep_id,
                               const uint8_t seed[ED25519_SEED_SIZE],
                               const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&b->manifest.version, maj, min, 0);
    b->manifest.download_size_bytes = file_size;
    b->manifest.installed_size_bytes = file_size * 2;
    b->manifest.staging_size_bytes = file_size * 2;

    if (dep_id) {
        assert(cap_manifest_add_dependency(&b->manifest, dep_id, CAP_DEP_SHARED_SERVICE, NULL) == 0);
    }
    if (svc_name) {
        assert(cap_manifest_add_service(&b->manifest, svc_name, file_path,
                                        CAP_SVC_START_AUTO_BOOT, APP_RESTART_ON_FAILURE, 3, 10) == 0);
    }

    uint8_t fhash[SHA256_DIGEST_SIZE];
    sha256_hash(file_data, file_size, fhash);
    assert(cap_manifest_add_file(&b->manifest, file_path, CAP_FILE_BINARY,
                                 file_size, 0755, fhash, false) == 0);
    b->files[0].data = file_data;
    b->files[0].size = file_size;
    strncpy(b->files[0].path, file_path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;

    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "pub-2026", 1750000000ULL) == 0);
}

static void test_clean_install_and_upgrade(void) {
    printf("[test_pkg_txn] Running test_clean_install_and_upgrade...\n");

    pkg_trust_store_t trust;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_publisher(&trust, seed, pk);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    const uint8_t svc_bin[] = "ZEFITE_NETPOLICY_DAEMON_V1";
    const uint8_t app_bin_v1[] = "ZEFITE_DEVTOOLS_V1";
    const uint8_t app_bin_v2[] = "ZEFITE_DEVTOOLS_V2_UPGRADED";

    pkg_archive_bundle_t *bundles = (pkg_archive_bundle_t *)calloc(2, sizeof(pkg_archive_bundle_t));
    assert(bundles != NULL);
    make_signed_bundle(&bundles[0], "org.zefite.svc.netpol", 1, 0,
                       "/usr/sbin/zefite-netpol", svc_bin, sizeof(svc_bin),
                       "zefite-netpol", NULL, seed, pk);
    make_signed_bundle(&bundles[1], "org.zefite.opt.devtools", 1, 0,
                       "/usr/bin/zefite-devtool", app_bin_v1, sizeof(app_bin_v1),
                       "zefite-devtool", "org.zefite.svc.netpol", seed, pk);

    assert(pkg_resolver_add_candidate(&store->universe, &bundles[0].manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &bundles[1].manifest) == 0);

    pkg_preview_budget_t budget = { 1000000ULL, 0, 30000000000ULL };
    pkg_txn_options_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.current_epoch = 1750000100ULL;
    opts.budget = &budget;
    opts.auto_recover_on_failure = true;

    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.opt.devtools", NULL,
                                 bundles, 2, &opts, &res) == 0);
    assert(res.final_state == PKG_TXN_COMMITTED);
    assert(res.installed_packages == 2);
    assert(res.files_committed == 2);
    assert(res.services_started == 2);
    assert(pkg_txn_verify_consistency(store) == 0);

    const pkg_txn_file_slot_t *f = pkg_txn_find_live_file(store, "/usr/bin/zefite-devtool");
    assert(f != NULL && f->size == sizeof(app_bin_v1));
    assert(memcmp(f->data, app_bin_v1, sizeof(app_bin_v1)) == 0);
    assert(pkg_txn_find_service(store, "zefite-devtool")->running == true);

    /* Upgrade devtools 1.0 -> 2.0 */
    pkg_archive_bundle_t upg_bundle;
    make_signed_bundle(&upg_bundle, "org.zefite.opt.devtools", 2, 0,
                       "/usr/bin/zefite-devtool", app_bin_v2, sizeof(app_bin_v2),
                       "zefite-devtool", "org.zefite.svc.netpol", seed, pk);
    assert(pkg_resolver_add_candidate(&store->universe, &upg_bundle.manifest) == 0);

    cap_version_constraint_t req_v2;
    memset(&req_v2, 0, sizeof(req_v2));
    req_v2.has_min = true;
    app_contract_version_init(&req_v2.min_version, 2, 0, 0);

    assert(pkg_txn_apply_install(store, &trust, "org.zefite.opt.devtools", &req_v2,
                                 &upg_bundle, 1, &opts, &res) == 0);
    assert(res.upgraded_packages == 1);
    assert(pkg_txn_verify_consistency(store) == 0);
    f = pkg_txn_find_live_file(store, "/usr/bin/zefite-devtool");
    assert(f != NULL && f->size == sizeof(app_bin_v2));
    assert(memcmp(f->data, app_bin_v2, sizeof(app_bin_v2)) == 0);

    free(bundles);
    free(store);
    printf("[test_pkg_txn] test_clean_install_and_upgrade passed.\n");
}

static void test_interrupted_install_and_boot_recovery(void) {
    printf("[test_pkg_txn] Running test_interrupted_install_and_boot_recovery...\n");

    pkg_trust_store_t trust;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_publisher(&trust, seed, pk);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    /* Install v1.0 cleanly first as baseline */
    const uint8_t svc_bin[] = "ZEFITE_SVC_V1";
    const uint8_t app_v1[] = "ZEFITE_APP_V1_GOOD";
    const uint8_t app_v2[] = "ZEFITE_APP_V2_BROKEN_POWERLOSS";

    pkg_archive_bundle_t *bundles = (pkg_archive_bundle_t *)calloc(2, sizeof(pkg_archive_bundle_t));
    assert(bundles != NULL);
    make_signed_bundle(&bundles[0], "org.zefite.svc.base", 1, 0,
                       "/usr/sbin/base-svc", svc_bin, sizeof(svc_bin),
                       "base-svc", NULL, seed, pk);
    make_signed_bundle(&bundles[1], "org.zefite.app.target", 1, 0,
                       "/usr/bin/target", app_v1, sizeof(app_v1),
                       "target-svc", "org.zefite.svc.base", seed, pk);

    assert(pkg_resolver_add_candidate(&store->universe, &bundles[0].manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &bundles[1].manifest) == 0);

    pkg_preview_budget_t budget = { 1000000ULL, 0, 30000000000ULL };
    pkg_txn_options_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.current_epoch = 1750000100ULL;
    opts.budget = &budget;
    opts.auto_recover_on_failure = true;

    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", NULL,
                                 bundles, 2, &opts, &res) == 0);

    /* Candidate v2.0 + new optional helper */
    const uint8_t helper_bin[] = "ZEFITE_NEW_HELPER";
    pkg_archive_bundle_t *v2_bundles = (pkg_archive_bundle_t *)calloc(2, sizeof(pkg_archive_bundle_t));
    assert(v2_bundles != NULL);
    make_signed_bundle(&v2_bundles[0], "org.zefite.app.helper", 1, 0,
                       "/usr/bin/helper", helper_bin, sizeof(helper_bin),
                       "helper-svc", NULL, seed, pk);
    make_signed_bundle(&v2_bundles[1], "org.zefite.app.target", 2, 0,
                       "/usr/bin/target", app_v2, sizeof(app_v2),
                       "target-svc", "org.zefite.app.helper", seed, pk);
    assert(pkg_resolver_add_candidate(&store->universe, &v2_bundles[0].manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &v2_bundles[1].manifest) == 0);

    cap_version_constraint_t req_v2;
    memset(&req_v2, 0, sizeof(req_v2));
    req_v2.has_min = true;
    app_contract_version_init(&req_v2.min_version, 2, 0, 0);

    /* 1. Interrupt MID_STAGE with auto_recover=true -> rolls back cleanly */
    opts.fault_point = PKG_FAULT_MID_STAGE;
    opts.auto_recover_on_failure = true;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", &req_v2,
                                 v2_bundles, 2, &opts, &res) == -EINTR);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(pkg_txn_find_live_file(store, "/usr/bin/helper") == NULL);
    assert(pkg_txn_find_live_file(store, "/usr/bin/target")->size == sizeof(app_v1));

    /* 2. Health check failure -> automatic rollback */
    opts.fault_point = PKG_FAULT_HEALTH_CHECK_FAIL;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", &req_v2,
                                 v2_bundles, 2, &opts, &res) == -EAGAIN);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.app.target")->manifest.version.major == 1);

    /* 3. Simulate sudden power loss MID_COMMIT (auto_recover=false leaves dirty journal) */
    opts.fault_point = PKG_FAULT_MID_COMMIT;
    opts.auto_recover_on_failure = false;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", &req_v2,
                                 v2_bundles, 2, &opts, &res) == -EIO);
    assert(res.rolled_back == false);
    assert(res.final_state == PKG_TXN_COMMITTING);
    assert(pkg_txn_verify_consistency(store) == -EBUSY);
    /* Helper was committed mid-transaction before crash! */
    assert(pkg_txn_find_live_file(store, "/usr/bin/helper") != NULL);

    /* New transactions blocked until boot recovery runs */
    opts.fault_point = PKG_FAULT_NONE;
    opts.auto_recover_on_failure = true;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", &req_v2,
                                 v2_bundles, 2, &opts, &res) == -EBUSY);

    /* Run boot recovery -> undoes partial helper install & restores target v1.0 */
    pkg_txn_result_t rec_res;
    assert(pkg_txn_recover_on_boot(store, &rec_res) == 0);
    assert(rec_res.rolled_back == true);
    assert(rec_res.final_state == PKG_TXN_ROLLED_BACK);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(pkg_txn_find_live_file(store, "/usr/bin/helper") == NULL);
    assert(pkg_txn_find_service(store, "helper-svc") == NULL);
    const pkg_txn_file_slot_t *restored = pkg_txn_find_live_file(store, "/usr/bin/target");
    assert(restored != NULL && restored->size == sizeof(app_v1));
    assert(memcmp(restored->data, app_v1, sizeof(app_v1)) == 0);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.app.target")->manifest.version.major == 1);

    /* 4. Tampered file payload fails verification & rolls back cleanly */
    const uint8_t evil_bytes[] = "ZEFITE_TAMPERED_MALICIOUS";
    v2_bundles[0].files[0].data = evil_bytes;
    v2_bundles[0].files[0].size = sizeof(evil_bytes);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.target", &req_v2,
                                 v2_bundles, 2, &opts, &res) == -EBADMSG);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);

    free(v2_bundles);
    free(bundles);
    free(store);
    printf("[test_pkg_txn] test_interrupted_install_and_boot_recovery passed.\n");
}

int main(void) {
    printf("[test_pkg_txn] Starting Phase A07 Install Transaction Unit Tests...\n");

    test_clean_install_and_upgrade();
    test_interrupted_install_and_boot_recovery();

    printf("[test_pkg_txn] ALL 2 PHASE A07 INSTALL TRANSACTION SUITES PASSED.\n");
    return 0;
}
