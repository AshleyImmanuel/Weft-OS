#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_recovery_ui] Running U10 safe recovery UI tests...\n");
    gp_test_init_kernel_env();

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x51 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u10-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    gp_files_ui_t *files = (gp_files_ui_t *)calloc(1, sizeof(gp_files_ui_t));
    assert(store && files);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(gp_files_ui_init(files, "alice") == 0);
    assert(gp_files_ui_create_write(files, "/home/alice/work.doc", "IMPORTANT", 9, false) == 0);

    const uint8_t d1[] = "CORE_V1";
    const uint8_t d2[] = "CORE_V2";
    pkg_archive_bundle_t b1, b2;
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    assert(cap_manifest_init_defaults(&b1.manifest, "org.zefite.core", "Core", "org.zefite.official") == 0);
    assert(cap_manifest_init_defaults(&b2.manifest, "org.zefite.core", "Core", "org.zefite.official") == 0);
    app_contract_version_init(&b2.manifest.version, 2, 0, 0);
    b1.manifest.download_size_bytes = sizeof(d1) - 1; b1.manifest.installed_size_bytes = 64; b1.manifest.staging_size_bytes = 16;
    b2.manifest.download_size_bytes = sizeof(d2) - 1; b2.manifest.installed_size_bytes = 64; b2.manifest.staging_size_bytes = 16;
    uint8_t h1[SHA256_DIGEST_SIZE], h2[SHA256_DIGEST_SIZE];
    sha256_hash(d1, sizeof(d1) - 1, h1); sha256_hash(d2, sizeof(d2) - 1, h2);
    assert(cap_manifest_add_file(&b1.manifest, "/sbin/core", CAP_FILE_BINARY, sizeof(d1) - 1, 0755, h1, false) == 0);
    assert(cap_manifest_add_file(&b2.manifest, "/sbin/core", CAP_FILE_BINARY, sizeof(d2) - 1, 0755, h2, false) == 0);
    b1.files[0].data = d1; b1.files[0].size = sizeof(d1) - 1; strncpy(b1.files[0].path, "/sbin/core", sizeof(b1.files[0].path) - 1); b1.file_count = 1;
    b2.files[0].data = d2; b2.files[0].size = sizeof(d2) - 1; strncpy(b2.files[0].path, "/sbin/core", sizeof(b2.files[0].path) - 1); b2.file_count = 1;
    assert(pkg_sig_sign_manifest(&b1.manifest, seed, pk, "u10-k1", 1750000000ULL) == 0);
    assert(pkg_sig_sign_manifest(&b2.manifest, seed, pk, "u10-k1", 1750000000ULL) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_resolver_add_candidate(&store->universe, &b1.manifest) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.core", NULL, &b1, 1, &iopts, &res) == 0);

    /* Simulate mid-commit power loss without auto recover during v2 upgrade */
    cap_version_constraint_t v2_req;
    memset(&v2_req, 0, sizeof(v2_req));
    v2_req.has_min = true;
    v2_req.min_version = b2.manifest.version;
    pkg_txn_options_t crash = { .current_epoch = 1750000200ULL, .fault_point = PKG_FAULT_MID_COMMIT, .auto_recover_on_failure = false };
    assert(pkg_resolver_add_candidate(&store->universe, &b2.manifest) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.core", &v2_req, &b2, 1, &crash, &res) == -EIO);

    gp_recovery_ui_t rui;
    assert(gp_recovery_ui_init(&rui) == 0);
    assert(gp_recovery_ui_scan(&rui, store) == 0);
    assert(rui.pending_journal_detected == true && rui.consistency_ok == false);

    assert(gp_recovery_ui_repair_interrupted(&rui, store, &res) == 0);
    assert(rui.pending_journal_detected == false && rui.consistency_ok == true);
    assert(pkg_resolver_find_installed(&store->universe, "org.zefite.core")->manifest.version.major == 1);

    /* Destructive reset refused without backup ack + confirmation + exact token */
    assert(gp_recovery_ui_reset_profile(&rui, files, false, true, GP_RECOVERY_CONFIRM_TOKEN) == -EPERM);
    assert(gp_recovery_ui_reset_profile(&rui, files, true, false, GP_RECOVERY_CONFIRM_TOKEN) == -EPERM);
    assert(gp_recovery_ui_reset_profile(&rui, files, true, true, "WRONG") == -EPERM);
    assert(files->file_count == 1);

    assert(gp_recovery_ui_reset_profile(&rui, files, true, true, GP_RECOVERY_CONFIRM_TOKEN) == 0);
    assert(files->file_count == 0);

    app_sandbox_destroy(&files->sandbox);
    free(files);
    free(store);
    printf("[test_gp_recovery_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
