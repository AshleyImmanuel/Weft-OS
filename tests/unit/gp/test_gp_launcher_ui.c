#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_launcher_ui] Running U08 application launcher tests...\n");
    gp_test_init_kernel_env();

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x31 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u08-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    cap_ui_state_t *cap_ui = (cap_ui_state_t *)calloc(1, sizeof(cap_ui_state_t));
    app_launcher_t *launcher = (app_launcher_t *)calloc(1, sizeof(app_launcher_t));
    compositor_service_t *comp_svc = (compositor_service_t *)calloc(1, sizeof(compositor_service_t));
    gp_launcher_ui_t *lui = (gp_launcher_ui_t *)calloc(1, sizeof(gp_launcher_ui_t));
    assert(store && cap_ui && launcher && comp_svc && lui);

    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 800, 600) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);
    assert(compositor_service_init(comp_svc, &comp) == 0);
    assert(app_launcher_init(launcher, comp_svc) == 0);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(cap_ui_state_init(cap_ui) == 0);
    assert(gp_launcher_ui_init(lui) == 0);

    settings_app_t settings;
    assert(settings_init(&settings) == 0);

    /* Construct signed Calc app bundle */
    pkg_archive_bundle_t b;
    memset(&b, 0, sizeof(b));
    assert(cap_manifest_init_defaults(&b.manifest, "org.zefite.calc", "Calculator", "org.zefite.official") == 0);
    const uint8_t bin[] = "CALC_ELF_IMAGE";
    b.manifest.download_size_bytes = sizeof(bin) - 1;
    b.manifest.installed_size_bytes = (sizeof(bin) - 1) * 2;
    b.manifest.staging_size_bytes = sizeof(bin) - 1;
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bin, sizeof(bin) - 1, h);
    assert(cap_manifest_add_file(&b.manifest, "/usr/bin/calc", CAP_FILE_BINARY,
                                 sizeof(bin) - 1, 0755, h, false) == 0);
    b.files[0].data = bin;
    b.files[0].size = sizeof(bin) - 1;
    strncpy(b.files[0].path, "/usr/bin/calc", sizeof(b.files[0].path) - 1);
    b.file_count = 1;
    assert(pkg_sig_sign_manifest(&b.manifest, seed, pk, "u08-k1", 1750000000ULL) == 0);

    /* Uninstalled launch must fail cleanly */
    uint32_t inst_id = 0;
    assert(gp_launcher_ui_launch_app(lui, store, launcher, "org.zefite.calc", &inst_id) == -ENOENT);

    /* Install -> lists in launcher -> spawn succeeds */
    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    assert(gp_launcher_ui_install_app(lui, cap_ui, &settings, store, &trust, NULL,
                                      "org.zefite.calc", &b, 1, &iopts, launcher) == 0);
    assert(lui->item_count == 1);
    assert(gp_launcher_ui_launch_app(lui, store, launcher, "org.zefite.calc", &inst_id) == 0);
    assert(inst_id != 0 && lui->items[0].running == true);

    /* Remove -> terminates running instance -> post-remove launch fails cleanly */
    pkg_txn_remove_options_t ropts = { .prune_unused_deps = true, .auto_recover_on_failure = true };
    assert(gp_launcher_ui_remove_app(lui, cap_ui, &settings, store, NULL, launcher,
                                     "org.zefite.calc", &ropts) == 0);
    assert(lui->item_count == 0);
    assert(gp_launcher_ui_launch_app(lui, store, launcher, "org.zefite.calc", &inst_id) == -ENOENT);

    app_launcher_destroy(launcher);
    compositor_service_destroy(comp_svc);
    compositor_destroy(&comp);
    surface_destroy(&surf);
    free(lui);
    free(comp_svc);
    free(launcher);
    free(cap_ui);
    free(store);
    printf("[test_gp_launcher_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
