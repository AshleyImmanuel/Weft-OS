#include "gp_test_harness.h"

static void build_test_pkg(pkg_archive_bundle_t *b,
                           const char *cap_id,
                           cap_manifest_pack_class_t pclass,
                           const char *path,
                           const uint8_t *bytes,
                           size_t len,
                           const uint8_t seed[ED25519_SEED_SIZE],
                           const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    b->manifest.pack_class = pclass;
    b->manifest.download_size_bytes = len;
    b->manifest.installed_size_bytes = len * 2;
    b->manifest.staging_size_bytes = len;
    if (pclass == CAP_PACK_BASE) {
        b->manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    }
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bytes, len, h);
    assert(cap_manifest_add_file(&b->manifest, path, CAP_FILE_BINARY, len, 0755, h, false) == 0);
    b->files[0].data = bytes;
    b->files[0].size = len;
    strncpy(b->files[0].path, path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "u01-k1", 1750000000ULL) == 0);
}

int main(void) {
    printf("[test_gp_mode] Running U01 default-mode identity tests...\n");
    gp_test_init_kernel_env();

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x11 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u01-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    settings_app_t settings;
    assert(settings_init(&settings) == 0);
    gp_mode_profile_t prof;
    assert(gp_mode_init_default(&prof) == 0);

    const uint8_t base_bin[] = "ZEFITE_GP_CORE";
    const uint8_t opt_bin[] = "OPTIONAL_PACK_V1";
    pkg_archive_bundle_t b_base, b_opt;
    build_test_pkg(&b_base, "org.zefite.gp.base", CAP_PACK_BASE, "/sbin/init",
                   base_bin, sizeof(base_bin) - 1, seed, pk);
    build_test_pkg(&b_opt, "org.zefite.opt.tools", CAP_PACK_OPTIONAL, "/opt/tools/bin",
                   opt_bin, sizeof(opt_bin) - 1, seed, pk);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_resolver_add_candidate(&store->universe, &b_base.manifest) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.gp.base", NULL, &b_base, 1, &iopts, &res) == 0);

    /* Clean GP state: GP enabled, no optional pack preinstalled */
    assert(gp_mode_sync_from_store(&prof, store, &settings) == 0);
    assert(gp_mode_verify_clean_install(&prof, store) == 0);
    assert(settings.caps.general_purpose_enabled == true);
    assert(gp_mode_request_switch(&prof, store, &settings, GP_PROFILE_GENERAL_PURPOSE) == 0);
    assert(gp_mode_request_switch(&prof, store, &settings, (gp_active_profile_t)99) == -ENOTSUP);

    /* If optional pack present, verify_clean_install rejects silent preinstall claim */
    assert(pkg_resolver_add_candidate(&store->universe, &b_opt.manifest) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.opt.tools", NULL, &b_opt, 1, &iopts, &res) == 0);
    assert(gp_mode_verify_clean_install(&prof, store) == -EEXIST);
    assert(gp_mode_sync_from_store(&prof, store, &settings) == 0);
    assert(prof.optional_pkg_count == 1U);

    free(store);
    printf("[test_gp_mode] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
