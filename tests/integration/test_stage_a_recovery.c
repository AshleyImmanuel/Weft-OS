#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"
#include "zefite/image_builder.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t g_int_heap[4 * 1024 * 1024];

static void setup_bundle(pkg_archive_bundle_t *b,
                         const char *cap_id,
                         cap_manifest_pack_class_t pclass,
                         uint16_t maj,
                         uint16_t min,
                         const char *fpath,
                         const uint8_t *bytes,
                         size_t len,
                         const char *svc_name,
                         const uint8_t seed[ED25519_SEED_SIZE],
                         const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&b->manifest.version, maj, min, 0);
    b->manifest.pack_class = pclass;
    b->manifest.permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_SERVICE | CAP_PERM_AI_BROKER;
    b->manifest.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    strncpy(b->manifest.permissions.fs_read_paths, "/etc/zefite", sizeof(b->manifest.permissions.fs_read_paths) - 1);
    strncpy(b->manifest.permissions.fs_write_paths, "/var/lib/notes", sizeof(b->manifest.permissions.fs_write_paths) - 1);
    b->manifest.download_size_bytes = len;
    b->manifest.installed_size_bytes = len * 4;
    b->manifest.staging_size_bytes = len * 2;
    if (pclass == CAP_PACK_BASE) {
        b->manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    }
    if (svc_name) {
        assert(cap_manifest_add_service(&b->manifest, svc_name, fpath,
                                        CAP_SVC_START_AUTO_BOOT, APP_RESTART_ON_FAILURE, 3, 10) == 0);
    }
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bytes, len, h);
    assert(cap_manifest_add_file(&b->manifest, fpath, CAP_FILE_BINARY, len, 0755, h, false) == 0);
    b->files[0].data = bytes;
    b->files[0].size = len;
    strncpy(b->files[0].path, fpath, sizeof(b->files[0].path) - 1);
    b->file_count = 1;
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "int-root-1", 1750000000ULL) == 0);
}

static void add_repo_entry(pkg_repo_index_t *idx, const cap_manifest_t *m, const char *rel) {
    pkg_repo_entry_t re;
    memset(&re, 0, sizeof(re));
    strncpy(re.cap_id, m->cap_id, sizeof(re.cap_id) - 1);
    strncpy(re.display_name, m->display_name, sizeof(re.display_name) - 1);
    strncpy(re.publisher_id, "org.zefite.official", sizeof(re.publisher_id) - 1);
    re.version = m->version;
    re.min_os_version = m->min_os_version;
    re.pack_class = m->pack_class;
    re.supported_archs = m->supported_archs;
    re.download_size_bytes = m->download_size_bytes;
    re.installed_size_bytes = m->installed_size_bytes;
    re.staging_size_bytes = m->staging_size_bytes;
    strncpy(re.archive_rel_path, rel, sizeof(re.archive_rel_path) - 1);
    memcpy(re.manifest_sha256, m->signature.manifest_sha256, SHA256_DIGEST_SIZE);
    assert(pkg_repo_index_add_entry(idx, &re) == 0);
}

static void test_end_to_end_update_failure_and_boot_recovery(void) {
    printf("[test_stage_a_recovery] Running end-to-end boot, UI, update-failure & recovery...\n");
    kmalloc_init(g_int_heap, sizeof(g_int_heap));

    /* 1. Build and verify reference bootable disk image */
    image_builder_config_t icfg;
    image_builder_config_init_default(&icfg);
    const uint8_t kbuf[2048] = { 0x7F, 'E', 'L', 'F' };
    icfg.kernel_payload = kbuf;
    icfg.kernel_payload_size = sizeof(kbuf);
    size_t disk_bytes = (size_t)icfg.total_sectors * icfg.sector_size;
    uint8_t *disk = (uint8_t *)malloc(disk_bytes);
    assert(disk != NULL);
    image_manifest_info_t img_info, verify_info;
    assert(image_builder_create(&icfg, disk, disk_bytes, &img_info) == 0);
    assert(image_builder_verify(disk, disk_bytes, &verify_info) == 0);

    /* 2. Keys, store, repo cache, UI, update manager, AI broker */
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0xA3 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "int-root-1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    cap_ui_state_t *ui = (cap_ui_state_t *)calloc(1, sizeof(cap_ui_state_t));
    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    app_sandbox_ctx_t *sb = (app_sandbox_ctx_t *)calloc(1, sizeof(app_sandbox_ctx_t));
    assert(store && cache && ui && broker && sb);

    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);
    assert(cap_ui_state_init(ui) == 0);
    settings_app_t settings;
    assert(settings_init(&settings) == 0);

    const uint8_t base_bin[] = "BASE_RUNTIME_V1";
    const uint8_t app_v1[] = "NOTES_SERVICE_V1_0";
    const uint8_t app_v2[] = "NOTES_SERVICE_V2_0_HARDENED";

    pkg_archive_bundle_t b_base, b_v1, b_v2;
    setup_bundle(&b_base, "org.zefite.base", CAP_PACK_BASE, 1, 0,
                 "/sbin/base", base_bin, sizeof(base_bin) - 1, NULL, seed, pk);
    setup_bundle(&b_v1, "org.zefite.notes", CAP_PACK_OPTIONAL, 1, 0,
                 "/usr/bin/notesd", app_v1, sizeof(app_v1) - 1, "notesd", seed, pk);
    setup_bundle(&b_v2, "org.zefite.notes", CAP_PACK_OPTIONAL, 2, 0,
                 "/usr/bin/notesd", app_v2, sizeof(app_v2) - 1, "notesd", seed, pk);

    assert(pkg_resolver_add_candidate(&store->universe, &b_base.manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &b_v1.manifest) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.base", NULL, &b_base, 1, &iopts, &res) == 0);
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.notes", NULL, &b_v1, 1, &iopts, &res) == 0);

    /* Index v2 update */
    assert(pkg_repo_index_init(&cache->index, "org.zefite.repo.stable", CAP_CHANNEL_STABLE,
                               1, 1750000000ULL, 1760000000ULL) == 0);
    add_repo_entry(&cache->index, &b_v2.manifest, "packages/notes-2.0.zpk");
    assert(pkg_repo_meta_init(&cache->meta, "org.zefite.repo.stable", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              1, 1750000000ULL, 1760000000ULL) == 0);
    assert(pkg_repo_index_bind_metadata(&cache->index, &cache->meta) == 0);
    assert(pkg_repo_meta_sign(&cache->meta, seed, pk, "int-root-1") == 0);
    cache->index_fetched_epoch = 1750000100ULL;
    cache->has_valid_index = true;

    /* Sync UI & measure GP base */
    assert(cap_ui_sync(ui, &settings, store, cache) == 0);
    assert(cap_ui_find_item(ui, "org.zefite.notes")->update_available == true);
    pkg_footprint_report_t fp;
    assert(pkg_accounting_measure(store, cache, &img_info, &fp) == 0);
    assert(pkg_accounting_verify_clean_gp_budget(&fp, 0) == 0);

    pkg_update_manager_t mgr;
    assert(pkg_update_manager_init(&mgr) == 0);

    /* 3. Mid-update power loss WITHOUT auto-recover -> simulates crash before boot recovery */
    pkg_txn_options_t crash_opts = {
        .current_epoch = 1750000200ULL,
        .fault_point = PKG_FAULT_MID_COMMIT,
        .auto_recover_on_failure = false
    };
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.notes",
                                   &b_v2, 1, &crash_opts, &res) == -EIO);
    assert(store->journal.state == PKG_TXN_COMMITTING);

    /* Reboot recovery reconciles journal back to clean v1.0 */
    assert(pkg_txn_recover_on_boot(store, &res) == 0);
    assert(res.rolled_back == true);
    assert(pkg_txn_verify_consistency(store) == 0);
    const pkg_installed_cap_t *cur = pkg_resolver_find_installed(&store->universe, "org.zefite.notes");
    assert(cur != NULL && cur->manifest.version.major == 1);
    const pkg_txn_file_slot_t *fslot = pkg_txn_find_live_file(store, "/usr/bin/notesd");
    assert(fslot != NULL && fslot->size == sizeof(app_v1) - 1);

    /* 4. Re-apply valid update -> succeeds & syncs Settings UI to v2.0 */
    pkg_txn_options_t good_opts = { .current_epoch = 1750000300ULL, .auto_recover_on_failure = true };
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.notes",
                                   &b_v2, 1, &good_opts, &res) == 0);
    assert(cap_ui_sync(ui, &settings, store, cache) == 0);
    assert(cap_ui_find_item(ui, "org.zefite.notes")->installed_version.major == 2);
    assert(cap_ui_find_item(ui, "org.zefite.notes")->update_available == false);

    /* 5. Sandbox updated v2 app and verify AI broker audit path */
    assert(app_sandbox_create(sb, 500, &b_v2.manifest) == 0);
    assert(app_sandbox_broker_fs(sb, "/etc/zefite/app.cfg", CAP_RIGHT_READ, NULL) == 0);
    assert(app_sandbox_broker_fs(sb, "/var/lib/notes/../shadow", CAP_RIGHT_READ, NULL) == -EPERM);
    app_sandbox_destroy(sb);

    uint8_t bkey[32];
    memset(bkey, 0x5A, sizeof(bkey));
    assert(ai_broker_init(broker, bkey, true) == 0);
    ai_scoped_token_t tok;
    assert(ai_broker_issue_token(broker, 1750000300ULL, 120,
                                 AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1, &tok) == 0);
    ai_action_request_t req = {
        .action = AI_ACT_QUERY_STATUS,
        .token_id = tok.token_id,
        .current_epoch = 1750000310ULL
    };
    ai_action_response_t resp;
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == 0);
    assert(resp.allowed == true);

    /* Image remains valid */
    assert(image_builder_verify(disk, disk_bytes, &verify_info) == 0);

    free(sb);
    free(broker);
    free(ui);
    free(cache);
    free(store);
    free(disk);
    printf("[test_stage_a_recovery] PASS: end-to-end recovery verified\n");
}

int main(void) {
    test_end_to_end_update_failure_and_boot_recovery();
    printf("[test_stage_a_recovery] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
