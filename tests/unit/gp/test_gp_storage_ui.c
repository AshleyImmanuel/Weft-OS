#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_storage_ui] Running U09 storage manager measured reconciliation tests...\n");
    gp_test_init_kernel_env();

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x41 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u09-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    gp_files_ui_t *files = (gp_files_ui_t *)calloc(1, sizeof(gp_files_ui_t));
    assert(store && files);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(gp_files_ui_init(files, "alice") == 0);

    /* Add base package, app, and driver extension pack with known sizes */
    const struct { const char *id; cap_manifest_pack_class_t pc; uint64_t sz; const char *f; } items[3] = {
        { "org.zefite.base", CAP_PACK_BASE, 102400ULL, "/sbin/init" },
        { "org.zefite.editor", CAP_PACK_OPTIONAL, 40960ULL, "/usr/bin/edit" },
        { "org.zefite.drvext", CAP_PACK_DRIVER_EXT, 81920ULL, "/opt/drv/ext" }
    };
    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    for (int i = 0; i < 3; i++) {
        pkg_archive_bundle_t b;
        memset(&b, 0, sizeof(b));
        assert(cap_manifest_init_defaults(&b.manifest, items[i].id, items[i].id, "org.zefite.official") == 0);
        b.manifest.pack_class = items[i].pc;
        b.manifest.download_size_bytes = 4;
        b.manifest.installed_size_bytes = items[i].sz;
        b.manifest.staging_size_bytes = 4;
        if (items[i].pc == CAP_PACK_BASE) b.manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
        const uint8_t d[4] = { 'C', 'O', 'D', 'E' };
        uint8_t h[SHA256_DIGEST_SIZE];
        sha256_hash(d, 4, h);
        assert(cap_manifest_add_file(&b.manifest, items[i].f, CAP_FILE_BINARY, 4, 0755, h, false) == 0);
        b.files[0].data = d;
        b.files[0].size = 4;
        strncpy(b.files[0].path, items[i].f, sizeof(b.files[0].path) - 1);
        b.file_count = 1;
        assert(pkg_sig_sign_manifest(&b.manifest, seed, pk, "u09-k1", 1750000000ULL) == 0);
        assert(pkg_resolver_add_candidate(&store->universe, &b.manifest) == 0);
        assert(pkg_txn_apply_install(store, &trust, items[i].id, NULL, &b, 1, &iopts, &res) == 0);
    }

    assert(gp_files_ui_create_write(files, "/home/alice/project.dat", "ABCDEFGHIJ", 10, false) == 0);

    image_manifest_info_t img;
    memset(&img, 0, sizeof(img));
    img.kernel_size_bytes = 12000;

    gp_storage_breakdown_t view;
    assert(gp_storage_ui_measure(store, NULL, &img, files, 32ULL * 1024ULL * 1024ULL, &view) == 0);
    assert(view.system_bytes == 102400ULL + 12000ULL);
    assert(view.apps_bytes == 40960ULL);
    assert(view.optional_packs_bytes == 81920ULL);
    assert(view.user_data_bytes == 10ULL);
    assert(gp_storage_ui_verify_reconciliation(&view, 0) == 0);

    app_sandbox_destroy(&files->sandbox);
    free(files);
    free(store);
    printf("[test_gp_storage_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
