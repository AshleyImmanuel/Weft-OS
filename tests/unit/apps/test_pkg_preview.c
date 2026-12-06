#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_preview.h"

static void make_pack(cap_manifest_t *m,
                      const char *cap_id,
                      const char *display_name,
                      cap_manifest_pack_class_t pack_class,
                      uint64_t dl_bytes,
                      uint64_t inst_bytes,
                      uint32_t perm_scopes,
                      bool elevation,
                      bool reboot_req) {
    assert(cap_manifest_init_defaults(m, cap_id, display_name, "org.zefite.official") == 0);
    m->pack_class = pack_class;
    m->download_size_bytes = dl_bytes;
    m->installed_size_bytes = inst_bytes;
    m->staging_size_bytes = dl_bytes * 2;
    m->permissions.scopes = perm_scopes;
    m->permissions.cap_rights_mask = (perm_scopes != CAP_PERM_NONE) ? (CAP_RIGHT_READ | CAP_RIGHT_WRITE) : 0;
    if ((perm_scopes & CAP_PERM_FILESYSTEM) != 0) {
        strncpy(m->permissions.fs_read_paths, "/usr/lib/zefite", sizeof(m->permissions.fs_read_paths) - 1);
    }
    m->permissions.requires_elevation = elevation;
    m->permissions.requires_reboot_for_boundary = reboot_req;
    if (pack_class == CAP_PACK_BASE) {
        m->removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    }
    m->signature.algorithm = CAP_SIG_ALG_ED25519;
    strncpy(m->signature.key_id, "preview-key", sizeof(m->signature.key_id) - 1);
    m->signature.timestamp_epoch = 1750000000ULL;
    m->signature.signature_len = 64;
    memset(m->signature.signature, 0x5A, 64);
    assert(cap_manifest_seal_digest(m) == 0);
}

static void test_preview_determinism_and_no_side_effects(void) {
    printf("[test_pkg_preview] Running test_preview_determinism_and_no_side_effects...\n");

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_resolver_universe_t *u = (pkg_resolver_universe_t *)calloc(1, sizeof(pkg_resolver_universe_t));
    assert(u != NULL);
    assert(pkg_resolver_universe_init(u, CAP_ARCH_X86_64, &host_os) == 0);

    cap_manifest_t base, svc, devtools;
    make_pack(&base, "org.zefite.base.core", "Base Core", CAP_PACK_BASE,
              1000, 100000, CAP_PERM_NONE, false, false);
    make_pack(&svc, "org.zefite.svc.netpolicy", "Net Policy Daemon", CAP_PACK_OPTIONAL,
              4000, 20000, CAP_PERM_NETWORK | CAP_PERM_SERVICE, false, false);
    assert(cap_manifest_add_service(&svc, "zefite-netpol", "/usr/sbin/zefite-netpol",
                                    CAP_SVC_START_MODE_GATED, APP_RESTART_ON_FAILURE, 3, 10) == 0);
    assert(cap_manifest_seal_digest(&svc) == 0);

    make_pack(&devtools, "org.zefite.opt.devtools", "Developer Tools Pack", CAP_PACK_OPTIONAL,
              10000, 50000, CAP_PERM_FILESYSTEM | CAP_PERM_ADMIN, true, true);
    assert(cap_manifest_add_dependency(&devtools, "org.zefite.base.core", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_add_dependency(&devtools, "org.zefite.svc.netpolicy", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_add_service(&devtools, "zefite-devd", "/usr/sbin/zefite-devd",
                                    CAP_SVC_START_MODE_GATED, APP_RESTART_ON_FAILURE, 3, 20) == 0);
    uint8_t bin_hash[SHA256_DIGEST_SIZE];
    sha256_hash("devd-bin", 8, bin_hash);
    assert(cap_manifest_add_file(&devtools, "/usr/sbin/zefite-devd", CAP_FILE_BINARY,
                                 8192, 0755, bin_hash, false) == 0);
    devtools.removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
    devtools.removal.prompt_user_data = true;
    strncpy(devtools.removal.user_data_path, "/var/lib/devtools/workspaces",
            sizeof(devtools.removal.user_data_path) - 1);
    assert(cap_manifest_seal_digest(&devtools) == 0);

    assert(pkg_resolver_add_installed(u, &base, true) == 0);
    assert(pkg_resolver_add_candidate(u, &svc) == 0);
    assert(pkg_resolver_add_candidate(u, &devtools) == 0);

    /* Hash universe before preview to prove zero mutation */
    uint8_t universe_before[SHA256_DIGEST_SIZE], universe_after[SHA256_DIGEST_SIZE];
    sha256_hash(u, sizeof(*u), universe_before);

    pkg_preview_budget_t budget = { 1000000ULL, 100000ULL, 30000000000ULL };
    pkg_transaction_preview_t *pv1 = (pkg_transaction_preview_t *)calloc(1, sizeof(pkg_transaction_preview_t));
    pkg_transaction_preview_t *pv2 = (pkg_transaction_preview_t *)calloc(1, sizeof(pkg_transaction_preview_t));
    assert(pv1 != NULL && pv2 != NULL);

    assert(pkg_preview_install(u, "org.zefite.opt.devtools", NULL, &budget, pv1) == 0);
    assert(pkg_preview_install(u, "org.zefite.opt.devtools", NULL, &budget, pv2) == 0);

    sha256_hash(u, sizeof(*u), universe_after);
    assert(memcmp(universe_before, universe_after, SHA256_DIGEST_SIZE) == 0);
    assert(memcmp(pv1->preview_sha256, pv2->preview_sha256, SHA256_DIGEST_SIZE) == 0);

    assert(pv1->install_count == 2);
    assert(pv1->total_download_bytes == 14000ULL);
    assert(pv1->total_installed_delta_bytes == 70000LL);
    assert(pv1->peak_staging_bytes == 20000ULL);
    assert(pv1->peak_required_free_bytes == (14000ULL + 20000ULL + 70000ULL));
    assert(pv1->base_delta_bytes == 0);
    assert(pv1->optional_pack_delta_bytes == 70000LL);
    assert(pv1->requires_elevation == true);
    assert(pv1->requires_reboot == true);
    assert((pv1->combined_perm_scopes & (CAP_PERM_FILESYSTEM | CAP_PERM_NETWORK | CAP_PERM_SERVICE | CAP_PERM_ADMIN)) != 0);
    assert(pv1->affected_services_count == 2);
    assert(pv1->affected_files_count == 1);

    char sum1[512], sum2[512];
    size_t len1 = 0, len2 = 0;
    assert(pkg_preview_format_summary(pv1, sum1, sizeof(sum1), &len1) == 0);
    assert(pkg_preview_format_summary(pv2, sum2, sizeof(sum2), &len2) == 0);
    assert(len1 == len2 && strcmp(sum1, sum2) == 0);
    assert(strstr(sum1, "OP=INSTALL TARGET=org.zefite.opt.devtools") != NULL);

    free(pv1);
    free(pv2);
    free(u);
    printf("[test_pkg_preview] test_preview_determinism_and_no_side_effects passed.\n");
}

static void test_budget_ceilings_and_remove_preview(void) {
    printf("[test_pkg_preview] Running test_budget_ceilings_and_remove_preview...\n");

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_resolver_universe_t *u = (pkg_resolver_universe_t *)calloc(1, sizeof(pkg_resolver_universe_t));
    assert(u != NULL);
    assert(pkg_resolver_universe_init(u, CAP_ARCH_X86_64, &host_os) == 0);

    cap_manifest_t shared, app1, app2, base_addon;
    make_pack(&shared, "org.zefite.svc.shared", "Shared Service", CAP_PACK_OPTIONAL,
              1000, 10000, CAP_PERM_SERVICE, false, false);
    make_pack(&app1, "org.zefite.app.alpha", "Alpha App", CAP_PACK_OPTIONAL,
              2000, 15000, CAP_PERM_FILESYSTEM, false, false);
    assert(cap_manifest_add_dependency(&app1, "org.zefite.svc.shared", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    app1.removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
    app1.removal.prompt_user_data = true;
    strncpy(app1.removal.user_data_path, "/home/user/.alpha", sizeof(app1.removal.user_data_path) - 1);
    assert(cap_manifest_seal_digest(&app1) == 0);

    make_pack(&app2, "org.zefite.app.beta", "Beta App", CAP_PACK_OPTIONAL,
              2000, 15000, CAP_PERM_NONE, false, false);
    assert(cap_manifest_add_dependency(&app2, "org.zefite.svc.shared", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_seal_digest(&app2) == 0);

    make_pack(&base_addon, "org.zefite.base.ext", "Base Extension", CAP_PACK_BASE,
              5000, 50000, CAP_PERM_NONE, false, false);

    assert(pkg_resolver_add_installed(u, &shared, false) == 0);
    assert(pkg_resolver_add_installed(u, &app1, true) == 0);
    assert(pkg_resolver_add_installed(u, &app2, true) == 0);
    assert(pkg_resolver_add_candidate(u, &base_addon) == 0);

    pkg_transaction_preview_t *pv = (pkg_transaction_preview_t *)calloc(1, sizeof(pkg_transaction_preview_t));
    assert(pv != NULL);

    /* Insufficient disk space still computes exact space requirements and fails with -ENOSPC */
    pkg_preview_budget_t tight_disk = { 10000ULL, 100000ULL, 1000000ULL };
    assert(pkg_preview_install(u, "org.zefite.base.ext", NULL, &tight_disk, pv) == -ENOSPC);
    assert(pv->sufficient_disk_space == false);
    assert(pv->peak_required_free_bytes == (5000ULL + 10000ULL + 50000ULL));

    /* Sufficient disk, but GP base ceiling exceeded */
    pkg_preview_budget_t tight_base = { 1000000ULL, 980000ULL, 1000000ULL };
    assert(pkg_preview_install(u, "org.zefite.base.ext", NULL, &tight_base, pv) == -ENOSPC);
    assert(pv->sufficient_disk_space == true);
    assert(pv->within_base_ceiling == false);

    /* Remove preview shows KEEP_SHARED, negative delta, and user-data prompt */
    uint8_t before[SHA256_DIGEST_SIZE], after[SHA256_DIGEST_SIZE];
    sha256_hash(u, sizeof(*u), before);
    assert(pkg_preview_remove(u, "org.zefite.app.alpha", false, true, &tight_base, pv) == 0);
    sha256_hash(u, sizeof(*u), after);
    assert(memcmp(before, after, SHA256_DIGEST_SIZE) == 0);

    assert(pv->remove_count == 1);
    assert(pv->keep_shared_count == 1);
    assert(pv->total_installed_delta_bytes == -15000LL);
    assert(pv->requires_user_data_prompt == true);

    /* Failed plan propagates error cleanly without corrupting preview */
    assert(pkg_preview_remove(u, "org.zefite.svc.shared", false, true, &tight_base, pv) == -EBUSY);
    assert(strcmp(pv->conflict_cap_id, "org.zefite.app.alpha") == 0);

    free(pv);
    free(u);
    printf("[test_pkg_preview] test_budget_ceilings_and_remove_preview passed.\n");
}

int main(void) {
    printf("[test_pkg_preview] Starting Phase A06 Transaction Preview Unit Tests...\n");

    test_preview_determinism_and_no_side_effects();
    test_budget_ceilings_and_remove_preview();

    printf("[test_pkg_preview] ALL 2 PHASE A06 TRANSACTION PREVIEW SUITES PASSED.\n");
    return 0;
}
