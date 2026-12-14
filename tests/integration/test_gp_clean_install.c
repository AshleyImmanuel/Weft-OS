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

static uint8_t g_phys[512 * 4096] __attribute__((aligned(4096)));
static uint8_t g_bm[512 / 8];
static uint8_t g_heap[8 * 1024 * 1024];

int main(void) {
    printf("[test_gp_clean_install] Running U12 clean install end-to-end smoke test...\n");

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
    identity_init();
    app_registry_init();

    /* 1. Build clean MBR + ext2 disk image */
    image_builder_config_t icfg;
    image_builder_config_init_default(&icfg);
    const uint8_t kern_img[4096] = { 0x7F, 'E', 'L', 'F' };
    icfg.kernel_payload = kern_img;
    icfg.kernel_payload_size = sizeof(kern_img);
    size_t disk_bytes = (size_t)icfg.total_sectors * icfg.sector_size;
    uint8_t *disk = (uint8_t *)malloc(disk_bytes);
    assert(disk != NULL);
    image_manifest_info_t img_info, verify_info;
    assert(image_builder_create(&icfg, disk, disk_bytes, &img_info) == 0);
    assert(image_builder_verify(disk, disk_bytes, &verify_info) == 0);

    /* 2. Boot baseline GP package store + default GP profile */
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) seed[i] = (uint8_t)(0x72 + i);
    ed25519_public_key(seed, pk);
    pkg_trust_store_t trust;
    assert(pkg_trust_store_init(&trust) == 0);
    assert(pkg_trust_store_add_key(&trust, "org.zefite.official", "u12-k1",
                                   PKG_KEY_ROLE_ROOT, pk, 1700000000ULL, 1800000000ULL) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    gp_files_ui_t *files = (gp_files_ui_t *)calloc(1, sizeof(gp_files_ui_t));
    assert(store && files);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    pkg_archive_bundle_t base_b;
    memset(&base_b, 0, sizeof(base_b));
    assert(cap_manifest_init_defaults(&base_b.manifest, "org.zefite.gp.desktop", "Zefite GP", "org.zefite.official") == 0);
    base_b.manifest.pack_class = CAP_PACK_BASE;
    base_b.manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    const uint8_t bbin[] = "ZEFITE_GP_SHELL";
    base_b.manifest.download_size_bytes = sizeof(bbin) - 1;
    base_b.manifest.installed_size_bytes = 256ULL * 1024ULL;
    base_b.manifest.staging_size_bytes = sizeof(bbin) - 1;
    uint8_t bh[SHA256_DIGEST_SIZE];
    sha256_hash(bbin, sizeof(bbin) - 1, bh);
    assert(cap_manifest_add_file(&base_b.manifest, "/sbin/zgp", CAP_FILE_BINARY,
                                 sizeof(bbin) - 1, 0755, bh, false) == 0);
    base_b.files[0].data = bbin; base_b.files[0].size = sizeof(bbin) - 1;
    strncpy(base_b.files[0].path, "/sbin/zgp", sizeof(base_b.files[0].path) - 1);
    base_b.file_count = 1;
    assert(pkg_sig_sign_manifest(&base_b.manifest, seed, pk, "u12-k1", 1750000000ULL) == 0);
    assert(pkg_resolver_add_candidate(&store->universe, &base_b.manifest) == 0);

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    assert(pkg_txn_apply_install(store, &trust, "org.zefite.gp.desktop", NULL, &base_b, 1, &iopts, &res) == 0);

    /* 3. Verify clean GP mode + account + desktop shell + file + settings + shutdown health */
    settings_app_t settings;
    assert(settings_init(&settings) == 0);
    gp_mode_profile_t prof;
    assert(gp_mode_init_default(&prof) == 0);
    assert(gp_mode_sync_from_store(&prof, store, &settings) == 0);
    assert(gp_mode_verify_clean_install(&prof, store) == 0);

    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    desktop_shell_t shell;
    lockscreen_t ls;
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 800, 600) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);
    assert(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);
    assert(lockscreen_init(&ls, &comp) == 0);
    assert(lockscreen_lock(&ls) == 0);

    gp_account_ui_t acct;
    assert(gp_account_ui_init(&acct, &ls) == 0);
    assert(gp_account_ui_create_user(&acct, &ls, "owner", "CleanBoot1!",
                                     GP_ACCOUNT_OPT_STANDARD_PASS, NULL) == 0);
    assert(gp_account_ui_login(&acct, &ls, "owner", "CleanBoot1!") == 0);

    assert(gp_files_ui_init(files, "owner") == 0);
    assert(gp_files_ui_create_write(files, "/home/owner/welcome.txt", "Zefite Ready", 12, false) == 0);

    gp_display_ui_t disp;
    assert(gp_display_ui_init(&disp) == 0);
    assert(gp_display_ui_apply(&disp, &settings, &comp) == 0);
    assert(settings_apply_to_system(&settings, &shell, &comp) == 0);
    assert(shell_render(&shell, &surf) == 0);

    /* Shutdown consistency + recovery scan */
    gp_recovery_ui_t rui;
    assert(gp_recovery_ui_init(&rui) == 0);
    assert(gp_recovery_ui_scan(&rui, store) == 0);
    assert(rui.consistency_ok == true && !rui.pending_journal_detected);

    pkg_footprint_report_t fp;
    assert(pkg_accounting_measure(store, NULL, &img_info, &fp) == 0);
    assert(fp.within_gp_30gb_ceiling == true);
    assert(fp.gp_clean_installed_total_bytes <= 10ULL * 1024ULL * 1024ULL * 1024ULL);

    lockscreen_destroy(&ls);
    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&surf);
    app_sandbox_destroy(&files->sandbox);
    free(files);
    free(store);
    free(disk);
    printf("[test_gp_clean_install] PASS: U12 clean install smoke verified\n");
    return 0;
}
