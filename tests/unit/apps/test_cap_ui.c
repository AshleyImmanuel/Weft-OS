#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/cap_ui.h"
#include "zefite/mm/heap.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t g_ui_heap_pool[4 * 1024 * 1024];

static void init_keys(pkg_trust_store_t *trust,
                      uint8_t seed[ED25519_SEED_SIZE],
                      uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x81 + i);
    ed25519_public_key(seed, pk);
    assert(pkg_trust_store_init(trust) == 0);
    assert(pkg_trust_store_add_key(trust, "org.zefite.official", "ui-key-1",
                                   PKG_KEY_ROLE_PUBLISHER, pk, 1700000000ULL, 1800000000ULL) == 0);
}

static void make_pack(pkg_archive_bundle_t *b,
                      const char *cap_id,
                      cap_manifest_pack_class_t pclass,
                      const char *dep_id,
                      const char *conflict_id,
                      uint32_t scopes,
                      bool reboot_req,
                      const char *file_path,
                      const uint8_t *bytes,
                      size_t len,
                      const uint8_t seed[ED25519_SEED_SIZE],
                      const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    memset(b, 0, sizeof(*b));
    assert(cap_manifest_init_defaults(&b->manifest, cap_id, cap_id, "org.zefite.official") == 0);
    b->manifest.pack_class = pclass;
    b->manifest.permissions.scopes = scopes;
    b->manifest.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    b->manifest.permissions.requires_reboot_for_boundary = reboot_req;
    if ((scopes & CAP_PERM_FILESYSTEM) != 0) {
        strncpy(b->manifest.permissions.fs_read_paths, "/etc/zefite",
                sizeof(b->manifest.permissions.fs_read_paths) - 1);
    }
    b->manifest.download_size_bytes = len;
    b->manifest.installed_size_bytes = len * 2;
    b->manifest.staging_size_bytes = len * 2;
    if (dep_id) {
        assert(cap_manifest_add_dependency(&b->manifest, dep_id, CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    }
    if (conflict_id) {
        assert(cap_manifest_add_conflict(&b->manifest, conflict_id, NULL, "incompatible mode") == 0);
    }
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(bytes, len, h);
    assert(cap_manifest_add_file(&b->manifest, file_path, CAP_FILE_BINARY, len, 0755, h, false) == 0);
    b->files[0].data = bytes;
    b->files[0].size = len;
    strncpy(b->files[0].path, file_path, sizeof(b->files[0].path) - 1);
    b->file_count = 1;
    assert(pkg_sig_sign_manifest(&b->manifest, seed, pk, "ui-key-1", 1750000000ULL) == 0);
}

static void test_settings_capability_ui_sync_and_actions(void) {
    printf("[test_cap_ui] Running test_settings_capability_ui_sync_and_actions...\n");

    pkg_trust_store_t trust;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_keys(&trust, seed, pk);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    cap_ui_state_t *ui = (cap_ui_state_t *)calloc(1, sizeof(cap_ui_state_t));
    settings_app_t settings;
    surface_t surface;
    assert(store && cache && ui);

    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);
    assert(cap_ui_state_init(ui) == 0);
    assert(settings_init(&settings) == 0);

    const uint8_t dep_bin[] = "NET_CAPTURE_CORE_V1";
    const uint8_t ai_bin[] = "AI_PLATFORM_PACK_V1";
    pkg_archive_bundle_t bundles[2];
    make_pack(&bundles[0], "org.zefite.netcap", CAP_PACK_OPTIONAL, NULL, NULL,
              CAP_PERM_NETWORK | CAP_PERM_DEVICE, false,
              "/lib/netcap.so", dep_bin, sizeof(dep_bin) - 1, seed, pk);
    make_pack(&bundles[1], "org.zefite.ai.platform", CAP_PACK_AI_PLATFORM, "org.zefite.netcap", NULL,
              CAP_PERM_FILESYSTEM | CAP_PERM_NETWORK | CAP_PERM_DEVICE, true,
              "/bin/ai-broker", ai_bin, sizeof(ai_bin) - 1, seed, pk);

    /* Load candidates + signed repo index */
    assert(pkg_repo_index_init(&cache->index, "org.zefite.repo.stable", CAP_CHANNEL_STABLE,
                               1, 1750000100ULL, 1760000000ULL) == 0);
    for (int i = 0; i < 2; i++) {
        pkg_repo_entry_t re;
        memset(&re, 0, sizeof(re));
        strncpy(re.cap_id, bundles[i].manifest.cap_id, sizeof(re.cap_id) - 1);
        strncpy(re.display_name, bundles[i].manifest.display_name, sizeof(re.display_name) - 1);
        strncpy(re.publisher_id, "org.zefite.official", sizeof(re.publisher_id) - 1);
        re.version = bundles[i].manifest.version;
        re.min_os_version = bundles[i].manifest.min_os_version;
        re.pack_class = bundles[i].manifest.pack_class;
        re.supported_archs = bundles[i].manifest.supported_archs;
        re.download_size_bytes = bundles[i].manifest.download_size_bytes;
        re.installed_size_bytes = bundles[i].manifest.installed_size_bytes;
        re.staging_size_bytes = bundles[i].manifest.staging_size_bytes;
        strncpy(re.archive_rel_path, "packages/pack.zpk", sizeof(re.archive_rel_path) - 1);
        memcpy(re.manifest_sha256, bundles[i].manifest.signature.manifest_sha256, SHA256_DIGEST_SIZE);
        assert(pkg_repo_index_add_entry(&cache->index, &re) == 0);
        assert(pkg_resolver_add_candidate(&store->universe, &bundles[i].manifest) == 0);
    }
    cache->has_valid_index = true;
    cache->index_fetched_epoch = 1750000100ULL;
    kmalloc_init(g_ui_heap_pool, sizeof(g_ui_heap_pool));

    /* Initial sync: AI Platform absent -> toggle must refuse */
    assert(cap_ui_sync(ui, &settings, store, cache) == 0);
    assert(settings.caps.ai_platform_enabled == false);
    assert(cap_ui_request_mode_toggle(ui, &settings, store, CAP_PACK_AI_PLATFORM, true) == -ENOENT);
    assert(settings.caps.ai_platform_enabled == false);

    const cap_ui_item_t *avail = cap_ui_find_item(ui, "org.zefite.ai.platform");
    assert(avail != NULL && !avail->installed);
    assert(avail->dependency_count == 1);
    assert(avail->requires_reboot == true);
    assert(strstr(avail->permission_summary, "net") != NULL);
    assert(avail->download_size_bytes == (sizeof(dep_bin) - 1) + (sizeof(ai_bin) - 1));

    /* Execute GUI install -> updates package store AND Settings state */
    pkg_txn_options_t iopts = { .current_epoch = 1750000200ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(cap_ui_execute_install(ui, &settings, store, &trust, cache,
                                  "org.zefite.ai.platform", bundles, 2, &iopts, &res) == 0);
    assert(settings.caps.ai_platform_enabled == true);

    const cap_ui_item_t *inst = cap_ui_find_item(ui, "org.zefite.ai.platform");
    assert(inst != NULL && inst->installed);
    assert(inst->requires_reboot == true);

    /* Render Settings Modes tab with attached Capability UI view */
    assert(surface_create(&surface, 640, 480, PIXEL_FORMAT_BGRA8888) == 0);
    assert(settings_select_tab(&settings, SETTINGS_TAB_MODES) == 0);
    assert(settings_render(&settings, &surface) == 0);
    surface_destroy(&surface);

    /* Remove via UI -> updates package store & Settings toggle immediately */
    pkg_txn_remove_options_t ropts = { .prune_unused_deps = true, .auto_recover_on_failure = true };
    assert(cap_ui_execute_remove(ui, &settings, store, cache, "org.zefite.ai.platform", &ropts, &res) == 0);
    assert(settings.caps.ai_platform_enabled == false);
    assert(cap_ui_find_item(ui, "org.zefite.ai.platform")->installed == false);

    free(ui);
    free(cache);
    free(store);
    printf("[test_cap_ui] PASS: test_settings_capability_ui_sync_and_actions\n");
}

int main(void) {
    test_settings_capability_ui_sync_and_actions();
    printf("[test_cap_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
