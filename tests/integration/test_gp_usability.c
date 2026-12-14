#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t g_phys[512 * 4096] __attribute__((aligned(4096)));
static uint8_t g_bm[512 / 8];
static uint8_t g_heap[8 * 1024 * 1024];

static void init_env(void) {
    pmm_init(g_bm, 512);
    pmm_set_base_address((uint64_t)g_phys);
    for (int i = 1; i < 512; i++) pmm_free_frame((uint64_t)g_phys + (uint64_t)i * PAGE_SIZE);
    kmalloc_init(g_heap, sizeof(g_heap));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    devmgr_init();
    net_subsystem_init();
    identity_init();
    app_registry_init();
}

int main(void) {
    printf("[test_gp_usability] Running U11 GUI-first scenario without terminal...\n");
    init_env();

    /* Register network adapter cleanly */
    net_device_t nd;
    net_mac_addr_t mac = { { 0x52, 0x54, 0x00, 0xAB, 0xCD, 0x01 } };
    assert(net_device_init(&nd, "eth0", &mac, 1500, 1000, NET_FLAG_UP | NET_FLAG_BROADCAST, NULL) == 0);
    nd.base.status = DEV_STATUS_ONLINE;
    assert(device_register(&nd.base) == 0);

    /* Compositor + desktop shell + lockscreen + settings */
    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    compositor_service_t comp_svc;
    lockscreen_t ls;
    app_launcher_t *launcher = (app_launcher_t *)calloc(1, sizeof(app_launcher_t));
    assert(launcher);
    assert(surface_create(&surf, 1024, 768, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 1024, 768) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);
    assert(compositor_service_init(&comp_svc, &comp) == 0);
    assert(app_launcher_init(launcher, &comp_svc) == 0);
    assert(lockscreen_init(&ls, &comp) == 0);
    assert(lockscreen_lock(&ls) == 0);

    /* 1. Create account & unlock session via lockscreen GUI */
    gp_account_ui_t acct;
    assert(gp_account_ui_init(&acct, &ls) == 0);
    uid_t uid = 0;
    assert(gp_account_ui_create_user(&acct, &ls, "maya", "DesktopPass9!",
                                     GP_ACCOUNT_OPT_STANDARD_PASS | GP_ACCOUNT_OPT_ADMIN_ELEV, &uid) == 0);
    assert(gp_account_ui_login(&acct, &ls, "maya", "DesktopPass9!") == 0);
    assert(!lockscreen_is_locked(&ls));

    /* 2. Configure network purely through Network Settings UI */
    gp_net_ui_t net_ui;
    assert(gp_net_ui_init(&net_ui) == 0);
    assert(gp_net_ui_configure_static(&net_ui, uid, "eth0", "10.0.2.15", "255.255.255.0", "10.0.2.2") == 0);
    assert(strcmp(gp_net_ui_find_iface(&net_ui, "eth0")->ipv4_str, "10.0.2.15") == 0);

    /* 3. Adjust display mode & theme purely through Settings UI */
    settings_app_t settings;
    gp_display_ui_t disp;
    assert(settings_init(&settings) == 0);
    assert(gp_display_ui_init(&disp) == 0);
    assert(gp_display_ui_set_mode(&disp, 1280, 720) == 0);
    disp.theme = THEME_PRESET_LIGHT;
    assert(gp_display_ui_apply(&disp, &settings, &comp) == 0);

    /* 4. Manage files in profile File Manager UI */
    gp_files_ui_t *files = (gp_files_ui_t *)calloc(1, sizeof(gp_files_ui_t));
    assert(files != NULL);
    assert(gp_files_ui_init(files, "maya") == 0);
    assert(gp_files_ui_create_write(files, "/home/maya/report.txt", "Quarterly Notes", 15, false) == 0);
    assert(filemgr_render(&files->fm, &surf) == 0);

    /* 5. Install & launch app via GUI Launcher + inspect Storage & Updater */
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x61 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u11-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    cap_ui_state_t *cap_ui = (cap_ui_state_t *)calloc(1, sizeof(cap_ui_state_t));
    gp_launcher_ui_t *lui = (gp_launcher_ui_t *)calloc(1, sizeof(gp_launcher_ui_t));
    assert(store && cache && cap_ui && lui);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);
    assert(pkg_repo_index_init(&cache->index, "org.zefite.repo", CAP_CHANNEL_STABLE,
                               1, 1750000000ULL, 1760000000ULL) == 0);
    assert(pkg_repo_meta_init(&cache->meta, "org.zefite.repo", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              1, 1750000000ULL, 1760000000ULL) == 0);
    assert(pkg_repo_index_bind_metadata(&cache->index, &cache->meta) == 0);
    assert(pkg_repo_meta_sign(&cache->meta, seed, pk, "u11-k1") == 0);
    cache->has_valid_index = true;
    cache->index_fetched_epoch = 1750000100ULL;
    assert(cap_ui_state_init(cap_ui) == 0);
    assert(gp_launcher_ui_init(lui) == 0);

    pkg_archive_bundle_t app_b;
    memset(&app_b, 0, sizeof(app_b));
    assert(cap_manifest_init_defaults(&app_b.manifest, "org.zefite.pad", "TextPad", "org.zefite.official") == 0);
    const uint8_t bin[] = "TEXTPAD_BIN";
    app_b.manifest.download_size_bytes = sizeof(bin) - 1;
    app_b.manifest.installed_size_bytes = 4096;
    app_b.manifest.staging_size_bytes = sizeof(bin) - 1;
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bin, sizeof(bin) - 1, h);
    assert(cap_manifest_add_file(&app_b.manifest, "/usr/bin/textpad", CAP_FILE_BINARY,
                                 sizeof(bin) - 1, 0755, h, false) == 0);
    app_b.files[0].data = bin; app_b.files[0].size = sizeof(bin) - 1;
    strncpy(app_b.files[0].path, "/usr/bin/textpad", sizeof(app_b.files[0].path) - 1);
    app_b.file_count = 1;
    assert(pkg_sig_sign_manifest(&app_b.manifest, seed, pk, "u11-k1", 1750000000ULL) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    assert(gp_launcher_ui_install_app(lui, cap_ui, &settings, store, &trust, cache,
                                      "org.zefite.pad", &app_b, 1, &iopts, launcher) == 0);
    uint32_t inst_id = 0;
    assert(gp_launcher_ui_launch_app(lui, store, launcher, "org.zefite.pad", &inst_id) == 0);

    gp_storage_breakdown_t sview;
    assert(gp_storage_ui_measure(store, cache, NULL, files, 16ULL * 1024ULL * 1024ULL, &sview) == 0);
    assert(sview.apps_bytes == 4096ULL && sview.user_data_bytes == 15ULL);
    assert(gp_storage_ui_verify_reconciliation(&sview, 0) == 0);

    gp_updater_ui_t upd;
    assert(gp_updater_ui_init(&upd, &host_os) == 0);
    assert(gp_updater_ui_check(&upd, store, cache, true, 1750000200ULL) == 0);
    assert(upd.state == GP_UPD_STATE_UP_TO_DATE);

    app_launcher_destroy(launcher);
    compositor_service_destroy(&comp_svc);
    lockscreen_destroy(&ls);
    compositor_destroy(&comp);
    surface_destroy(&surf);
    app_sandbox_destroy(&files->sandbox);
    free(lui); free(cap_ui); free(cache); free(store); free(files); free(launcher);
    printf("[test_gp_usability] PASS: full GUI-first GP scenario completed without terminal\n");
    return 0;
}
