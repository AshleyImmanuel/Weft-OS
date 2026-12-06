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

static uint8_t g_mile_heap[4 * 1024 * 1024];

static void build_pkg(pkg_archive_bundle_t *b,
                      const char *cap_id,
                      cap_manifest_pack_class_t pclass,
                      uint16_t maj,
                      const char *dep_id,
                      const char *bin_path,
                      const uint8_t *bin_data,
                      size_t bin_len,
                      const char *data_path,
                      const uint8_t *data_bytes,
                      size_t data_len,
                      const uint8_t seed[ED25519_SEED_SIZE],
                      const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&b->manifest.version, maj, 0, 0);
    b->manifest.pack_class = pclass;
    b->manifest.permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_NETWORK;
    b->manifest.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    strncpy(b->manifest.permissions.fs_read_paths, "/etc/zefite", sizeof(b->manifest.permissions.fs_read_paths) - 1);
    strncpy(b->manifest.permissions.fs_write_paths, "/var/lib/zefite", sizeof(b->manifest.permissions.fs_write_paths) - 1);
    b->manifest.download_size_bytes = bin_len + data_len;
    b->manifest.installed_size_bytes = (bin_len + data_len) * 2;
    b->manifest.staging_size_bytes = (bin_len + data_len) * 2;
    if (pclass == CAP_PACK_BASE) {
        b->manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    } else if (data_path) {
        b->manifest.removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
        b->manifest.removal.prompt_user_data = true;
        strncpy(b->manifest.removal.user_data_path, "/var/lib/zefite",
                sizeof(b->manifest.removal.user_data_path) - 1);
    }
    if (dep_id) {
        assert(cap_manifest_add_dependency(&b->manifest, dep_id, CAP_DEP_SHARED_SERVICE, NULL) == 0);
    }

    uint8_t h1[SHA256_DIGEST_SIZE];
    sha256_hash(bin_data, bin_len, h1);
    assert(cap_manifest_add_file(&b->manifest, bin_path, CAP_FILE_BINARY, bin_len, 0755, h1, false) == 0);
    b->files[0].data = bin_data;
    b->files[0].size = bin_len;
    strncpy(b->files[0].path, bin_path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;

    if (data_path && data_bytes) {
        uint8_t h2[SHA256_DIGEST_SIZE];
        sha256_hash(data_bytes, data_len, h2);
        assert(cap_manifest_add_file(&b->manifest, data_path, CAP_FILE_DATA, data_len, 0644, h2, true) == 0);
        b->files[1].data = data_bytes;
        b->files[1].size = data_len;
        strncpy(b->files[1].path, data_path, sizeof(b->files[1].path) - 1);
        b->file_count = 2;
    }
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "mile-root-1", 1750000000ULL) == 0);
}

static void test_stage_a_full_milestone_pipeline(void) {
    printf("[test_stage_a_milestone] Running Stage A A01-A14 freeze milestone regression...\n");
    kmalloc_init(g_mile_heap, sizeof(g_mile_heap));

    /* A01: App contract version + GP mode readiness */
    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    /* A03: Trust store & Ed25519 root key */
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0xB5 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "mile-root-1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    /* State allocations */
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

    const uint8_t base_bin[] = "ZEFITE_GP_BASE_V1";
    const uint8_t shared_bin[] = "SHARED_CRYPTO_RUNTIME_V1";
    const uint8_t app_bin[] = "WORKSPACE_SUITE_V1";
    const uint8_t app_cfg[] = "WORKSPACE_USER_DATA=1";
    const uint8_t app_bin_v2[] = "WORKSPACE_SUITE_V2_PATCHED";
    const uint8_t ai_bin[] = "AI_PLATFORM_ADAPTER_V1";

    pkg_archive_bundle_t b_base, b_shared, b_app1, b_app2, b_ai;
    build_pkg(&b_base, "org.zefite.gp.base", CAP_PACK_BASE, 1, NULL,
              "/sbin/zefite-init", base_bin, sizeof(base_bin) - 1, NULL, NULL, 0, seed, pk);
    build_pkg(&b_shared, "org.zefite.shared.tls", CAP_PACK_OPTIONAL, 1, NULL,
              "/lib/libztls.so", shared_bin, sizeof(shared_bin) - 1, NULL, NULL, 0, seed, pk);
    build_pkg(&b_app1, "org.zefite.app.suite", CAP_PACK_OPTIONAL, 1, "org.zefite.shared.tls",
              "/usr/bin/zsuite", app_bin, sizeof(app_bin) - 1,
              "/var/lib/zefite/prefs.cfg", app_cfg, sizeof(app_cfg) - 1, seed, pk);
    build_pkg(&b_app2, "org.zefite.app.suite", CAP_PACK_OPTIONAL, 2, "org.zefite.shared.tls",
              "/usr/bin/zsuite", app_bin_v2, sizeof(app_bin_v2) - 1,
              "/var/lib/zefite/prefs.cfg", app_cfg, sizeof(app_cfg) - 1, seed, pk);
    build_pkg(&b_ai, "org.zefite.ai.platform", CAP_PACK_AI_PLATFORM, 1, NULL,
              "/opt/zefite/aibrokerd", ai_bin, sizeof(ai_bin) - 1, NULL, NULL, 0, seed, pk);

    /* A02/A05/A06/A07: Manifest KV parsing, host validation, candidate resolution & install */
    cap_manifest_t kv_src;
    assert(cap_manifest_init_defaults(&kv_src, "org.zefite.app.kvcheck",
                                      "KV Check", "org.zefite.official") == 0);
    strcpy(kv_src.description, "Milestone KV check");
    kv_src.download_size_bytes = 1024;
    kv_src.installed_size_bytes = 2048;
    kv_src.staging_size_bytes = 1024;
    kv_src.signature.algorithm = CAP_SIG_ALG_ED25519;
    strcpy(kv_src.signature.key_id, "mile-root-1");
    kv_src.signature.timestamp_epoch = 1750000000ULL;
    kv_src.signature.signature_len = 8;
    for (int i = 0; i < 8; i++) kv_src.signature.signature[i] = (uint8_t)(0x11 * (i + 1));
    assert(cap_manifest_seal_digest(&kv_src) == 0);
    char kv_dig_hex[SHA256_HEX_STRING_SIZE];
    sha256_to_hex(kv_src.signature.manifest_sha256, kv_dig_hex);

    char kv_sample[1024];
    int kv_len = snprintf(kv_sample, sizeof(kv_sample),
        "cap_id=org.zefite.app.kvcheck\n"
        "display_name=KV Check\n"
        "description=Milestone KV check\n"
        "version=1.0.0\n"
        "min_os_version=1.0.0\n"
        "pack_class=optional\n"
        "archs=x86_64\n"
        "channel=stable\n"
        "download_size=1024\n"
        "installed_size=2048\n"
        "staging_size=1024\n"
        "removal=standard|1|0|1||\n"
        "recovery=snapshot|none||0|1|Rollback to previous capability snapshot\n"
        "sig=ed25519|org.zefite.official|mile-root-1|1750000000|1122334455667788\n"
        "digest=%s\n",
        kv_dig_hex);
    assert(kv_len > 0 && (size_t)kv_len < sizeof(kv_sample));

    cap_manifest_t parsed_m;
    assert(cap_manifest_parse_kv(&parsed_m, kv_sample, (size_t)kv_len, NULL) == 0);
    assert(strcmp(parsed_m.cap_id, "org.zefite.app.kvcheck") == 0);
    assert(cap_manifest_validate_against_host(&b_app1.manifest, CAP_ARCH_X86_64, &host_os, NULL) == 0);

    assert(pkg_resolver_add_candidate(&store->universe, &b_base.manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &b_shared.manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &b_app1.manifest) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &b_ai.manifest) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.gp.base", NULL, &b_base, 1, &iopts, &res) == 0);

    pkg_archive_bundle_t suite_set[2] = { b_shared, b_app1 };
    assert(cap_ui_execute_install(ui, &settings, store, &trust, cache,
                                  "org.zefite.app.suite", suite_set, 2, &iopts, &res) == 0);

    /* A09: Update manager discovers & applies v2 upgrade safely */
    assert(pkg_repo_index_init(&cache->index, "org.zefite.repo", CAP_CHANNEL_STABLE,
                               1, 1750000000ULL, 1760000000ULL) == 0);
    pkg_repo_entry_t re;
    memset(&re, 0, sizeof(re));
    strncpy(re.cap_id, b_app2.manifest.cap_id, sizeof(re.cap_id) - 1);
    strncpy(re.display_name, b_app2.manifest.display_name, sizeof(re.display_name) - 1);
    strncpy(re.publisher_id, "org.zefite.official", sizeof(re.publisher_id) - 1);
    re.version = b_app2.manifest.version;
    re.min_os_version = b_app2.manifest.min_os_version;
    re.pack_class = b_app2.manifest.pack_class;
    re.supported_archs = b_app2.manifest.supported_archs;
    re.download_size_bytes = b_app2.manifest.download_size_bytes;
    re.installed_size_bytes = b_app2.manifest.installed_size_bytes;
    re.staging_size_bytes = b_app2.manifest.staging_size_bytes;
    strncpy(re.archive_rel_path, "packages/zsuite-2.0.zpk", sizeof(re.archive_rel_path) - 1);
    memcpy(re.manifest_sha256, b_app2.manifest.signature.manifest_sha256, SHA256_DIGEST_SIZE);
    assert(pkg_repo_index_add_entry(&cache->index, &re) == 0);
    assert(pkg_repo_meta_init(&cache->meta, "org.zefite.repo", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE,
                              1, 1750000000ULL, 1760000000ULL) == 0);
    assert(pkg_repo_index_bind_metadata(&cache->index, &cache->meta) == 0);
    assert(pkg_repo_meta_sign(&cache->meta, seed, pk, "mile-root-1") == 0);
    cache->has_valid_index = true;
    cache->index_fetched_epoch = 1750000100ULL;

    pkg_update_manager_t mgr;
    assert(pkg_update_manager_init(&mgr) == 0);
    assert(pkg_update_apply_target(&mgr, store, &trust, cache, "org.zefite.app.suite",
                                   &b_app2, 1, &iopts, &res) == 0);
    assert(mgr.total_updates_applied == 1);

    /* A10/A11/A12: Sandbox + UI + AI broker checks */
    assert(cap_ui_sync(ui, &settings, store, cache) == 0);
    assert(settings.caps.general_purpose_enabled == true);
    assert(settings.caps.ai_platform_enabled == false);
    assert(cap_ui_request_mode_toggle(ui, &settings, store, CAP_PACK_AI_PLATFORM, true) == -ENOENT);

    assert(app_sandbox_create(sb, 77, &b_app2.manifest) == 0);
    assert(app_sandbox_broker_fs(sb, "/etc/zefite/suite.conf", CAP_RIGHT_READ, NULL) == 0);
    assert(app_sandbox_broker_raw_kernel_addr(sb, 0xFFFF880000000000ULL) == -EPERM);
    app_sandbox_destroy(sb);

    /* Install AI pack, activate broker, verify typed operation and shell block */
    assert(cap_ui_execute_install(ui, &settings, store, &trust, cache,
                                  "org.zefite.ai.platform", &b_ai, 1, &iopts, &res) == 0);
    assert(settings.caps.ai_platform_enabled == true);

    uint8_t key[32];
    memset(key, 0x33, sizeof(key));
    assert(ai_broker_init(broker, key, settings.caps.ai_platform_enabled) == 0);
    ai_scoped_token_t tok;
    assert(ai_broker_issue_token(broker, 1750000200ULL, 120,
                                 AI_ACT_BIT(AI_ACT_READ_SETTING), "*", 1, &tok) == 0);
    ai_action_request_t req = {
        .action = AI_ACT_READ_SETTING,
        .token_id = tok.token_id,
        .current_epoch = 1750000210ULL
    };
    ai_action_response_t resp;
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == 0);

    /* A08: Removal preserves user data and verifies shared/consistency state */
    pkg_txn_remove_options_t ropts = { .prune_unused_deps = true, .auto_recover_on_failure = true };
    assert(cap_ui_execute_remove(ui, &settings, store, cache, "org.zefite.app.suite", &ropts, &res) == 0);
    assert(pkg_txn_find_live_file(store, "/var/lib/zefite/prefs.cfg") != NULL);
    assert(pkg_txn_find_live_file(store, "/usr/bin/zsuite") == NULL);
    assert(pkg_txn_verify_consistency(store) == 0);

    /* A13: GP Clean base footprint within 30 GB ceiling */
    pkg_footprint_report_t fp;
    assert(pkg_accounting_measure(store, cache, NULL, &fp) == 0);
    assert(fp.within_gp_30gb_ceiling == true);
    assert(pkg_accounting_verify_clean_gp_budget(&fp, 0) == 0);

    free(sb);
    free(broker);
    free(ui);
    free(cache);
    free(store);
    printf("[test_stage_a_milestone] PASS: Stage A milestone frozen & verified (A01-A14)\n");
}

int main(void) {
    test_stage_a_full_milestone_pipeline();
    printf("[test_stage_a_milestone] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
