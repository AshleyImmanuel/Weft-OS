#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_accounting.h"

static void add_signed_cap(pkg_txn_store_t *store,
                           const pkg_trust_store_t *trust,
                           const char *cap_id,
                           cap_manifest_pack_class_t pclass,
                           uint64_t installed_sz,
                           const char *fpath,
                           const uint8_t *payload,
                           size_t plen,
                           const uint8_t seed[ED25519_SEED_SIZE],
                           const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    pkg_archive_bundle_t b;
    memset(&b, 0, sizeof(b));
    assert(cap_manifest_init_defaults(&b.manifest, cap_id, cap_id, "org.zefite.official") == 0);
    b.manifest.pack_class = pclass;
    b.manifest.download_size_bytes = plen;
    b.manifest.installed_size_bytes = installed_sz;
    b.manifest.staging_size_bytes = plen * 2;
    if (pclass == CAP_PACK_BASE) {
        b.manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    }
    uint8_t h[SHA256_DIGEST_SIZE];
    sha256_hash(payload, plen, h);
    assert(cap_manifest_add_file(&b.manifest, fpath, CAP_FILE_BINARY, plen, 0755, h, false) == 0);
    b.files[0].data = payload;
    b.files[0].size = plen;
    strncpy(b.files[0].path, fpath, sizeof(b.files[0].path) - 1);
    b.file_count = 1;
    assert(pkg_sig_sign_manifest(&b.manifest, seed, pk, "acc-k1", 1750000000ULL) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &b.manifest) == 0);

    pkg_txn_options_t opts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, trust, cap_id, NULL, &b, 1, &opts, &res) == 0);
}

static void test_reference_image_and_size_accounting(void) {
    printf("[test_pkg_accounting] Running test_reference_image_and_size_accounting...\n");

    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x91 + i);
    ed25519_public_key(seed, pk);

    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "acc-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    assert(store && cache);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);

    const uint8_t base_bin[] = "ZEFITE_CORE_SHELL";
    const uint8_t drv_bin[] = "DRIVER_EXT_PACK";
    const uint8_t opt_bin[] = "OPTIONAL_MEDIA_PACK";
    add_signed_cap(store, &trust, "org.zefite.base.core", CAP_PACK_BASE,
                   256ULL * 1024ULL * 1024ULL, "/sbin/init",
                   base_bin, sizeof(base_bin) - 1, seed, pk);
    /* Optional driver & media packs added with huge nominal sizes that must NOT count toward GP base */
    add_signed_cap(store, &trust, "org.zefite.driver.ext", CAP_PACK_DRIVER_EXT,
                   1500ULL * 1000ULL * 1000ULL, "/opt/drv/ext",
                   drv_bin, sizeof(drv_bin) - 1, seed, pk);
    add_signed_cap(store, &trust, "org.zefite.optional.media", CAP_PACK_OPTIONAL,
                   35000000000ULL, "/opt/media/suite",
                   opt_bin, sizeof(opt_bin) - 1, seed, pk);

    /* Build real in-memory reference disk image via image_builder_create */
    image_builder_config_t icfg;
    image_builder_config_init_default(&icfg);
    const uint8_t dummy_kernel[4096] = { 0x5A, 0x45, 0x46 };
    icfg.kernel_payload = dummy_kernel;
    icfg.kernel_payload_size = sizeof(dummy_kernel);
    size_t disk_bytes = (size_t)icfg.total_sectors * icfg.sector_size;
    uint8_t *disk = (uint8_t *)malloc(disk_bytes);
    assert(disk != NULL);

    image_manifest_info_t img_info, verify_info;
    assert(image_builder_create(&icfg, disk, disk_bytes, &img_info) == 0);
    assert(image_builder_verify(disk, disk_bytes, &verify_info) == 0);
    assert(verify_info.image_size_bytes == disk_bytes);

    pkg_footprint_report_t report;
    assert(pkg_accounting_measure(store, cache, &img_info, &report) == 0);
    assert(report.base_capability_count == 1);
    assert(report.optional_capability_count == 2);
    assert(report.image_allocated_bytes == disk_bytes);
    assert(report.image_actual_kernel_bytes == sizeof(dummy_kernel));
    assert(report.optional_pack_bytes == 35000000000ULL);
    assert(report.driver_ext_pack_bytes == 1500ULL * 1000ULL * 1000ULL);
    assert(report.within_gp_30gb_ceiling == true);
    assert(report.within_stage_a_5gib_target == true);
    assert(pkg_accounting_verify_clean_gp_budget(&report, 0) == 0);

    /* Reject when GP clean base breaches ceiling */
    assert(pkg_accounting_verify_clean_gp_budget(&report, 1024ULL) == -ENOSPC);

    char summary[256];
    assert(pkg_accounting_format_report(&report, summary, sizeof(summary)) == 0);
    printf("[test_pkg_accounting] %s\n", summary);

    free(disk);
    free(cache);
    free(store);
    printf("[test_pkg_accounting] PASS: test_reference_image_and_size_accounting\n");
}

int main(void) {
    test_reference_image_and_size_accounting();
    printf("[test_pkg_accounting] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
