#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_txn.h"

static void init_pub(pkg_trust_store_t *trust,
                     uint8_t seed[ED25519_SEED_SIZE],
                     uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x60 + i);
    ed25519_public_key(seed, pk);
    assert(pkg_trust_store_init(trust) == 0);
    assert(pkg_trust_store_add_key(trust, "org.zefite.official", "pub-rm",
                                   PKG_KEY_ROLE_PUBLISHER, pk, 1700000000ULL, 1800000000ULL) == 0);
}

static void build_bundle(pkg_archive_bundle_t *b,
                         const char *cap_id,
                         const char *bin_path,
                         const uint8_t *bin_data,
                         size_t bin_len,
                         const char *data_path,
                         const uint8_t *data_bytes,
                         size_t data_len,
                         const char *svc_name,
                         const char *dep_id,
                         const uint8_t seed[ED25519_SEED_SIZE],
                         const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    b->manifest.download_size_bytes = bin_len + data_len;
    b->manifest.installed_size_bytes = (bin_len + data_len) * 2;
    b->manifest.staging_size_bytes = (bin_len + data_len) * 2;

    if (dep_id) {
        assert(cap_manifest_add_dependency(&b->manifest, dep_id, CAP_DEP_SHARED_SERVICE, NULL) == 0);
    }
    if (svc_name) {
        assert(cap_manifest_add_service(&b->manifest, svc_name, bin_path,
                                        CAP_SVC_START_AUTO_BOOT, APP_RESTART_ON_FAILURE, 3, 10) == 0);
    }

    uint8_t h1[SHA256_DIGEST_SIZE];
    sha256_hash(bin_data, bin_len, h1);
    assert(cap_manifest_add_file(&b->manifest, bin_path, CAP_FILE_BINARY,
                                 bin_len, 0755, h1, false) == 0);
    b->files[0].data = bin_data;
    b->files[0].size = bin_len;
    strncpy(b->files[0].path, bin_path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;

    if (data_path && data_bytes) {
        uint8_t h2[SHA256_DIGEST_SIZE];
        sha256_hash(data_bytes, data_len, h2);
        assert(cap_manifest_add_file(&b->manifest, data_path, CAP_FILE_DATA,
                                     data_len, 0644, h2, true) == 0);
        b->files[1].data = data_bytes;
        b->files[1].size = data_len;
        strncpy(b->files[1].path, data_path, sizeof(b->files[1].path) - 1);
        b->file_count = 2;
        b->manifest.removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
        b->manifest.removal.prompt_user_data = true;
        strncpy(b->manifest.removal.user_data_path, "/var/lib/netmon",
                sizeof(b->manifest.removal.user_data_path) - 1);
    }

    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "pub-rm", 1750000000ULL) == 0);
}

static void test_shared_dep_and_user_data_preservation(void) {
    printf("[test_pkg_remove] Running test_shared_dep_and_user_data_preservation...\n");

    pkg_trust_store_t trust;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_pub(&trust, seed, pk);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    const uint8_t svc_bin[] = "SHARED_NETPOL_BIN";
    const uint8_t app1_bin[] = "NETMON_TOOL_BIN";
    const uint8_t app1_data[] = "USER_NETMON_TRACE_NOTES";
    const uint8_t app2_bin[] = "AUDIT_VIEWER_BIN";

    pkg_archive_bundle_t *bundles = (pkg_archive_bundle_t *)calloc(3, sizeof(pkg_archive_bundle_t));
    assert(bundles != NULL);
    build_bundle(&bundles[0], "org.zefite.svc.shared", "/usr/sbin/shared-svc", svc_bin, sizeof(svc_bin),
                 NULL, NULL, 0, "shared-svc", NULL, seed, pk);
    build_bundle(&bundles[1], "org.zefite.app.netmon", "/usr/bin/netmon", app1_bin, sizeof(app1_bin),
                 "/var/lib/netmon/trace1.txt", app1_data, sizeof(app1_data), "netmon-svc",
                 "org.zefite.svc.shared", seed, pk);
    build_bundle(&bundles[2], "org.zefite.app.auditor", "/usr/bin/auditor", app2_bin, sizeof(app2_bin),
                 NULL, NULL, 0, "auditor-svc", "org.zefite.svc.shared", seed, pk);

    for (int i = 0; i < 3; i++) {
        assert(pkg_resolver_add_candidate(&store->universe, &bundles[i].manifest) == 0);
    }

    pkg_txn_options_t inst_opts;
    memset(&inst_opts, 0, sizeof(inst_opts));
    inst_opts.current_epoch = 1750000100ULL;
    inst_opts.auto_recover_on_failure = true;

    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.netmon", NULL,
                                 bundles, 3, &inst_opts, &res) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.app.auditor", NULL,
                                 bundles, 3, &inst_opts, &res) == 0);

    /* Removing netmon must delete /usr/bin/netmon, stop netmon-svc, keep shared-svc & auditor, and preserve user data */
    pkg_txn_remove_options_t rm_opts;
    memset(&rm_opts, 0, sizeof(rm_opts));
    rm_opts.prune_unused_deps = true;
    rm_opts.auto_recover_on_failure = true;

    assert(pkg_txn_apply_remove(store, "org.zefite.app.netmon", &rm_opts, &res) == 0);
    assert(res.removed_packages == 1);
    assert(res.preserved_shared_packages == 1);
    assert(res.files_removed == 1);
    assert(res.files_preserved == 1);
    assert(res.services_stopped == 1);
    assert(pkg_txn_verify_consistency(store) == 0);

    assert(pkg_txn_find_live_file(store, "/usr/bin/netmon") == NULL);
    assert(pkg_txn_find_service(store, "netmon-svc") == NULL);
    assert(pkg_txn_find_live_file(store, "/var/lib/netmon/trace1.txt") != NULL);
    assert(pkg_txn_find_live_file(store, "/usr/sbin/shared-svc") != NULL);
    assert(pkg_txn_find_service(store, "shared-svc")->running == true);
    assert(pkg_txn_find_live_file(store, "/usr/bin/auditor") != NULL);

    /* Simulated crash mid-removal of auditor -> boot recovery restores auditor & its files */
    rm_opts.fault_point = PKG_FAULT_MID_COMMIT;
    rm_opts.auto_recover_on_failure = false;
    assert(pkg_txn_apply_remove(store, "org.zefite.app.auditor", &rm_opts, &res) == -EIO);
    assert(pkg_txn_find_live_file(store, "/usr/bin/auditor") == NULL);

    assert(pkg_txn_recover_on_boot(store, &res) == 0);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);
    assert(pkg_txn_find_live_file(store, "/usr/bin/auditor") != NULL);
    assert(pkg_txn_find_service(store, "auditor-svc")->running == true);

    /* Clean removal of auditor now prunes auto-installed shared-svc too */
    rm_opts.fault_point = PKG_FAULT_NONE;
    rm_opts.auto_recover_on_failure = true;
    assert(pkg_txn_apply_remove(store, "org.zefite.app.auditor", &rm_opts, &res) == 0);
    assert(res.removed_packages == 2);
    assert(pkg_txn_find_live_file(store, "/usr/bin/auditor") == NULL);
    assert(pkg_txn_find_live_file(store, "/usr/sbin/shared-svc") == NULL);
    assert(pkg_txn_verify_consistency(store) == 0);

    free(bundles);
    free(store);
    printf("[test_pkg_remove] test_shared_dep_and_user_data_preservation passed.\n");
}

int main(void) {
    printf("[test_pkg_remove] Starting Phase A08 Removal Transaction Unit Tests...\n");

    test_shared_dep_and_user_data_preservation();

    printf("[test_pkg_remove] ALL PHASE A08 REMOVAL TRANSACTION TESTS PASSED.\n");
    return 0;
}
