#include "e2e_harness.h"

#include "zefite/live/live_boot.h"
#include "zefite/live/usb_guard.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_display_input.h"
#include "zefite/hw/hw_net_path.h"
#include "zefite/hw/hw_storage_guard.h"
#include "zefite/hw/hw_power.h"
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_probe.h"
#include "zefite/installer/installer.h"
#include "zefite/bootmgr/bootmgr.h"
#include "zefite/bootmgr/bootmgr_uninstall.h"
#include "zefite/bootmgr/bootmgr_update.h"
#include "zefite/bootmgr/dualboot_matrix.h"

/* --------------------------------------------------------------------------
 * Local Clean-Room GPT Dual-Boot Image Helper (Stage L Fixture)
 * -------------------------------------------------------------------------- */
static void kl_write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void kl_encode_utf16(const char *ascii, installer_gpt_entry_t *ge) {
    for (size_t i = 0; i < 36U; i++) {
        ge->name_utf16[i] = 0U;
    }
    if (!ascii) {
        return;
    }
    for (size_t i = 0; i < 35U && ascii[i] != '\0'; i++) {
        ge->name_utf16[i] = (uint16_t)(uint8_t)ascii[i];
    }
}

static void kl_format_gpt_dualboot_disk(uint8_t *buf, size_t bytes, uint64_t foreign_sectors) {
    static const uint8_t guid_esp[16] = INSTALLER_ESP_GPT_GUID_INIT;
    static const uint8_t guid_ms[16] = INSTALLER_MS_BASIC_GPT_GUID_INIT;
    uint64_t total_sectors = (uint64_t)(bytes / INSTALLER_SECTOR_SIZE);
    memset(buf, 0, bytes);

    mbr_sector_t pmbr;
    mbr_init(&pmbr);
    uint32_t pmbr_cnt = (total_sectors - 1ULL > 0xFFFFFFFFULL)
                            ? 0xFFFFFFFFU
                            : (uint32_t)(total_sectors - 1ULL);
    mbr_set_partition(&pmbr, 0, MBR_PARTITION_STATUS_INACTIVE,
                      INSTALLER_MBR_TYPE_GPT_PROT, 1U, pmbr_cnt);
    memcpy(buf, &pmbr, sizeof(pmbr));

    installer_gpt_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.signature = INSTALLER_GPT_SIGNATURE;
    hdr.revision = INSTALLER_GPT_REVISION_1_0;
    hdr.header_size = INSTALLER_GPT_HEADER_MIN_SIZE;
    hdr.current_lba = 1ULL;
    hdr.backup_lba = total_sectors - 1ULL;
    hdr.partition_entry_lba = 2ULL;
    hdr.num_partition_entries = 128U;
    hdr.sizeof_partition_entry = 128U;
    hdr.first_usable_lba = 34ULL;
    hdr.last_usable_lba = total_sectors - 34ULL;
    for (int i = 0; i < 16; i++) {
        hdr.disk_guid[i] = (uint8_t)(0xB0 + i);
    }

    installer_gpt_entry_t *entries =
        (installer_gpt_entry_t *)(buf + (2U * INSTALLER_SECTOR_SIZE));
    uint64_t cursor = INSTALLER_ALIGN_SECTORS;

    /* Slot 0: Existing EFI System Partition (2 MiB) */
    uint64_t esp_secs = 4096ULL;
    memcpy(entries[0].type_guid, guid_esp, 16);
    entries[0].part_guid[0] = 0x11;
    entries[0].first_lba = cursor;
    entries[0].last_lba = cursor + esp_secs - 1ULL;
    kl_encode_utf16("EFI System", &entries[0]);
    memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 82U, "FAT32   ", 8);
    kl_write_le16(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 510U, MBR_BOOT_SIGNATURE);
    cursor += esp_secs;

    /* Slot 1: Foreign OS NTFS Partition */
    memcpy(entries[1].type_guid, guid_ms, 16);
    entries[1].part_guid[0] = 0x22;
    entries[1].first_lba = cursor;
    entries[1].last_lba = cursor + foreign_sectors - 1ULL;
    kl_encode_utf16("HostOS", &entries[1]);
    memcpy(buf + (size_t)(cursor * INSTALLER_SECTOR_SIZE) + 3U, "NTFS    ", 8);
    for (size_t k = 0; k < 256U; k++) {
        buf[(size_t)(cursor * INSTALLER_SECTOR_SIZE) + 512U + k] = (uint8_t)(k ^ 0x5AU);
    }

    uint32_t entries_per_sec = INSTALLER_SECTOR_SIZE / hdr.sizeof_partition_entry;
    uint32_t array_secs = (hdr.num_partition_entries + entries_per_sec - 1U) / entries_per_sec;
    uint64_t backup_arr_lba = hdr.backup_lba - (uint64_t)array_secs;

    hdr.partition_array_crc32 = installer_crc32(
        buf + (size_t)(hdr.partition_entry_lba * INSTALLER_SECTOR_SIZE),
        (size_t)hdr.num_partition_entries * hdr.sizeof_partition_entry);

    memcpy(buf + (size_t)(backup_arr_lba * INSTALLER_SECTOR_SIZE),
           buf + (size_t)(hdr.partition_entry_lba * INSTALLER_SECTOR_SIZE),
           (size_t)array_secs * INSTALLER_SECTOR_SIZE);

    uint8_t sec[INSTALLER_SECTOR_SIZE];
    memset(sec, 0, sizeof(sec));
    hdr.header_crc32 = 0U;
    memcpy(sec, &hdr, sizeof(hdr));
    hdr.header_crc32 = installer_crc32(sec, hdr.header_size);
    memcpy(sec, &hdr, sizeof(hdr));
    memcpy(buf + INSTALLER_SECTOR_SIZE, sec, INSTALLER_SECTOR_SIZE);

    installer_gpt_header_t bkp = hdr;
    bkp.current_lba = hdr.backup_lba;
    bkp.backup_lba = 1ULL;
    bkp.partition_entry_lba = backup_arr_lba;
    bkp.header_crc32 = 0U;
    memset(sec, 0, sizeof(sec));
    memcpy(sec, &bkp, sizeof(bkp));
    bkp.header_crc32 = installer_crc32(sec, bkp.header_size);
    memcpy(sec, &bkp, sizeof(bkp));
    memcpy(buf + (size_t)(hdr.backup_lba * INSTALLER_SECTOR_SIZE), sec, INSTALLER_SECTOR_SIZE);
}

/* --------------------------------------------------------------------------
 * KL-LIVE-01: Live USB Determinism, Wrong-Target Guard & RO Internal Disks
 * -------------------------------------------------------------------------- */
static void test_kl_live_01_usb_build_guard_and_ro_internal(void) {
    e2e_reset_part_env();

    /* 1. Wrong-target guard blocks internal OS disk, allows confirmed disposable image */
    usb_guard_policy_t guard_pol;
    usb_guard_policy_init_default(&guard_pol);

    usb_target_descriptor_t internal_target;
    E2E_ASSERT_EQ_INT(0, usb_guard_classify_device_path("\\\\.\\PhysicalDrive0",
                                                        128ULL * 1024ULL * 1024ULL,
                                                        &internal_target));
    snprintf(guard_pol.expected_target_id, sizeof(guard_pol.expected_target_id),
             "%s", internal_target.device_id);
    snprintf(guard_pol.confirm_token, sizeof(guard_pol.confirm_token),
             "%s", USB_GUARD_CONFIRM_TOKEN);
    usb_guard_decision_t dec;
    E2E_ASSERT_EQ_INT(-EPERM, usb_guard_evaluate_target(&internal_target, &guard_pol,
                                                         64ULL * 1024ULL * 1024ULL, &dec));
    E2E_ASSERT(dec.allowed == false);
    E2E_ASSERT_EQ_INT(USB_GUARD_ERR_SYSTEM_DISK, dec.reason_code);
    E2E_ASSERT_NO_EMOJI(dec.reason_msg);

    usb_target_descriptor_t img_target;
    E2E_ASSERT_EQ_INT(0, usb_guard_classify_device_path("build/zefite_usb.img",
                                                        128ULL * 1024ULL * 1024ULL,
                                                        &img_target));
    snprintf(guard_pol.expected_target_id, sizeof(guard_pol.expected_target_id),
             "%s", img_target.device_id);
    snprintf(guard_pol.confirm_token, sizeof(guard_pol.confirm_token),
             "%s", USB_GUARD_CONFIRM_TOKEN);
    E2E_ASSERT_EQ_INT(0, usb_guard_evaluate_target(&img_target, &guard_pol,
                                                   64ULL * 1024ULL * 1024ULL, &dec));
    E2E_ASSERT(dec.allowed == true);

    /* 2. Build two deterministic 64 MiB Live USB images and prove bit-for-bit equality */
    live_usb_config_t cfg;
    live_usb_config_init_default(&cfg);
    static const uint8_t kern_stub[2048] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 'Z', 'L', 'I', 'V', 'E' };
    cfg.kernel_payload = kern_stub;
    cfg.kernel_payload_size = sizeof(kern_stub);

    size_t usb_bytes = (size_t)cfg.total_sectors * (size_t)cfg.sector_size;
    uint8_t *usb_a = (uint8_t *)calloc(1, usb_bytes);
    uint8_t *usb_b = (uint8_t *)calloc(1, usb_bytes);
    E2E_ASSERT(usb_a != NULL && usb_b != NULL);

    live_usb_manifest_t man_a, man_b;
    char sha_a[SHA256_HEX_STRING_SIZE], sha_b[SHA256_HEX_STRING_SIZE];
    E2E_ASSERT_EQ_INT(0, live_usb_image_create(&cfg, usb_a, usb_bytes, &man_a, sha_a));
    E2E_ASSERT_EQ_INT(0, live_usb_image_create(&cfg, usb_b, usb_bytes, &man_b, sha_b));
    E2E_ASSERT_STR_EQ(sha_a, sha_b);
    E2E_ASSERT(memcmp(usb_a, usb_b, usb_bytes) == 0);
    E2E_ASSERT_EQ_INT(0, live_usb_image_verify(usb_a, usb_bytes, &man_b, sha_b));

    /* 3. Live boot probe enforces read-only internal disk with zero-byte mutation */
    uint8_t *int_disk = NULL;
    size_t int_bytes = 0;
    image_manifest_info_t int_info;
    E2E_ASSERT_EQ_INT(0, e2e_create_disposable_disk(IMAGE_DEFAULT_SECTORS, true,
                                                    &int_disk, &int_bytes, &int_info));
    uint8_t int_pre_sha[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(int_disk, int_bytes, int_pre_sha);

    vblk_device_t usb_dev, hda_dev;
    E2E_ASSERT_EQ_INT(0, vblk_device_create(&usb_dev, "usb0", usb_a, usb_bytes,
                                            LIVE_USB_DEFAULT_SECTOR_SIZE, DEV_FLAG_REMOVABLE));
    E2E_ASSERT_EQ_INT(0, vblk_device_create(&hda_dev, "hda", int_disk, int_bytes,
                                            IMAGE_DEFAULT_SECTOR_SIZE, DEV_FLAG_NONE));

    live_policy_state_t lpol;
    live_policy_init(&lpol);
    live_boot_ctx_t lctx;
    live_boot_ctx_init(&lctx);
    device_t *internals[1] = { &hda_dev.base };
    E2E_ASSERT_EQ_INT(0, live_boot_probe_and_verify(&lctx, &usb_dev.base, &lpol, internals, 1U));
    E2E_ASSERT_EQ_INT(LIVE_STATE_READY, lctx.state);
    E2E_ASSERT(lctx.ro_internal_enforced == true);
    E2E_ASSERT((hda_dev.base.flags & DEV_FLAG_READONLY) != 0U);
    E2E_ASSERT_EQ_INT(-EROFS, live_policy_check_device_write(&lpol, &hda_dev.base));

    uint8_t int_post_sha[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(int_disk, int_bytes, int_post_sha);
    E2E_ASSERT(memcmp(int_pre_sha, int_post_sha, SHA256_DIGEST_SIZE) == 0);

    char diag_buf[512];
    E2E_ASSERT_EQ_INT(0, live_boot_format_diagnostics(&lctx, diag_buf, sizeof(diag_buf)));
    E2E_ASSERT_NO_EMOJI(diag_buf);

    free(int_disk);
    free(usb_b);
    free(usb_a);
    e2e_reset_part_env();
}

/* --------------------------------------------------------------------------
 * KL-HW-01: Hardware Probe, Net/Storage Guards, Power & Redacted Diagnostics
 * -------------------------------------------------------------------------- */
typedef struct kl_sim_nvram {
    bool present;
    hw_power_marker_t marker;
} kl_sim_nvram_t;

static int kl_nv_read(hw_power_marker_t *out, void *ctx) {
    kl_sim_nvram_t *nv = (kl_sim_nvram_t *)ctx;
    if (!nv->present) return -ENOENT;
    *out = nv->marker;
    return EOK;
}

static int kl_nv_write(const hw_power_marker_t *in, void *ctx) {
    kl_sim_nvram_t *nv = (kl_sim_nvram_t *)ctx;
    nv->marker = *in;
    nv->present = true;
    return EOK;
}

typedef struct kl_power_ctrl {
    uint32_t shutdowns;
    hw_net_path_t *net_path;
} kl_power_ctrl_t;

static int kl_sim_shutdown(void *ctx) {
    ((kl_power_ctrl_t *)ctx)->shutdowns++;
    return EOK;
}

static int kl_sim_net_quiesce(void *ctx) {
    kl_power_ctrl_t *p = (kl_power_ctrl_t *)ctx;
    if (p->net_path && hw_net_path_get_state(p->net_path) == HW_NET_STATE_CONNECTED) {
        return hw_net_path_disconnect(p->net_path, 500ULL);
    }
    return EOK;
}

static int kl_sim_net_set_link(struct net_device *dev, bool up) {
    if (!dev) return -EINVAL;
    if (up) dev->net_flags |= NET_FLAG_UP;
    else dev->net_flags &= ~NET_FLAG_UP;
    return EOK;
}

static const net_device_ops_t g_kl_net_ops = {
    .transmit = NULL,
    .receive = NULL,
    .set_link_state = kl_sim_net_set_link,
    .get_stats = NULL
};

static uint32_t g_kl_fb_front[320 * 240];
static uint32_t g_kl_fb_back[320 * 240];
static uint8_t g_kl_hda_buf[64 * 512];

static void test_kl_hw_01_matrix_power_and_diagnostics(void) {
    e2e_reset_part_env();
    net_subsystem_init();

    hw_matrix_t matrix;
    hw_diag_log_t diag;
    hw_net_path_t net_path;
    hw_storage_guard_t sguard;
    hw_display_input_report_t di_report;
    hw_probe_summary_t probe_sum;

    E2E_ASSERT_EQ_INT(0, hw_matrix_init(&matrix));
    E2E_ASSERT_EQ_INT(0, hw_matrix_load_defaults(&matrix));
    E2E_ASSERT_EQ_INT(0, hw_diag_log_init(&diag));
    E2E_ASSERT_EQ_INT(0, hw_net_path_init(&net_path, &matrix, &diag));
    E2E_ASSERT_EQ_INT(0, hw_storage_guard_init(&sguard, &diag));

    kl_sim_nvram_t nv = {0};
    kl_power_ctrl_t pctrl = { 0U, &net_path };
    hw_power_marker_store_ops_t nv_ops = { kl_nv_read, kl_nv_write, &nv };
    hw_power_backend_ops_t back_ops = { kl_sim_shutdown, NULL, NULL, &pctrl };
    hw_power_ctx_t pwr;
    E2E_ASSERT_EQ_INT(0, hw_power_init(&pwr, &nv_ops, &back_ops, &diag));
    E2E_ASSERT_EQ_INT(0, hw_power_register_flush_hook(&pwr, "net_quiesce",
                                                      kl_sim_net_quiesce, &pctrl, true));
    bool unclean = true;
    E2E_ASSERT_EQ_INT(0, hw_power_boot_check(&pwr, 10ULL, &unclean));
    E2E_ASSERT(unclean == false);

    fb_device_t fb0;
    vinput_device_t kbd0;
    vblk_device_t hda;
    net_device_t net0;
    net_mac_addr_t mac0 = {{ 0x52, 0x54, 0x00, 0x22, 0x33, 0x44 }};

    memset(g_kl_hda_buf, 0, sizeof(g_kl_hda_buf));
    mbr_sector_t mbr;
    mbr_init(&mbr);
    mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2, 2048U, 4096U);
    memcpy(g_kl_hda_buf, &mbr, sizeof(mbr));
    uint8_t hda_pre[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(g_kl_hda_buf, sizeof(g_kl_hda_buf), hda_pre);

    E2E_ASSERT_EQ_INT(0, fb_device_init(&fb0, 320, 240, 320 * 4,
                                        PIXEL_FORMAT_BGRA8888, g_kl_fb_front, g_kl_fb_back));
    E2E_ASSERT_EQ_INT(0, vinput_device_create(&kbd0, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE));
    E2E_ASSERT_EQ_INT(0, vblk_device_create(&hda, "hda", g_kl_hda_buf, sizeof(g_kl_hda_buf),
                                            512U, DEV_FLAG_NONE));
    E2E_ASSERT_EQ_INT(0, net_device_init(&net0, "net0", &mac0, 1500, 1000,
                                         NET_FLAG_BROADCAST, &g_kl_net_ops));
    E2E_ASSERT_EQ_INT(0, device_register(&net0.base));

    E2E_ASSERT_EQ_INT(0, hw_probe_run_all(&matrix, &di_report, &sguard, &diag, 100ULL, &probe_sum));
    E2E_ASSERT(probe_sum.displays_probed == 1U);
    E2E_ASSERT(probe_sum.inputs_probed == 1U);
    E2E_ASSERT(probe_sum.storage_probed == 1U);
    E2E_ASSERT(probe_sum.net_probed >= 1U);

    hw_net_adapter_t ad_eth = {
        .ifname = "net0", .target_id = "qemu-virtio-net",
        .kind = HW_NET_KIND_ETHERNET, .vendor_id = 0x1AF4, .device_id = 0x1000,
        .support_state = HW_SUPPORT_TESTED, .netdev = &net0
    };
    hw_net_adapter_t ad_wifi = {
        .ifname = "wlan0", .target_id = "wifi-unsupported",
        .kind = HW_NET_KIND_WIFI, .vendor_id = 0x8086, .device_id = 0x2723,
        .support_state = HW_SUPPORT_UNSUPPORTED, .netdev = NULL
    };
    E2E_ASSERT_EQ_INT(0, hw_net_path_register_adapter(&net_path, &ad_eth));
    E2E_ASSERT_EQ_INT(0, hw_net_path_register_adapter(&net_path, &ad_wifi));
    E2E_ASSERT_EQ_INT(-ENOTSUP, hw_net_path_connect(&net_path, "wlan0", "CorpAP", "SuperSecret99", 200ULL));
    E2E_ASSERT_EQ_INT(0, hw_net_path_connect(&net_path, "net0", NULL, NULL, 210ULL));

    /* Guarded write block on internal hda leaves image byte-identical */
    uint8_t scratch_sec[512];
    memset(scratch_sec, 0xAA, sizeof(scratch_sec));
    E2E_ASSERT_EQ_INT(-EPERM, hw_storage_guarded_write_blocks(&sguard, &hda.base, 0, 1, scratch_sec, 300ULL));
    uint8_t hda_post[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(g_kl_hda_buf, sizeof(g_kl_hda_buf), hda_post);
    E2E_ASSERT(memcmp(hda_pre, hda_post, SHA256_DIGEST_SIZE) == 0);

    /* Diagnostic log redaction & export */
    E2E_ASSERT_EQ_INT(0, hw_diag_log_record(&diag, HW_DIAG_LEVEL_WARN, "net", "net0", -EACCES,
                                            "Auth failed token=E2E_SECRET_TOKEN_XYZ", 400ULL));
    char bundle[16384];
    hw_diag_export_result_t exp_res;
    E2E_ASSERT_EQ_INT(0, hw_diag_export_bundle(&diag, "/var/log/zefite/kl_e2e.diag",
                                               bundle, sizeof(bundle), NULL, NULL, &exp_res));
    E2E_ASSERT_STR_NOT_CONTAINS(bundle, "SuperSecret99");
    E2E_ASSERT_STR_NOT_CONTAINS(bundle, "E2E_SECRET_TOKEN_XYZ");
    E2E_ASSERT(strstr(bundle, "[REDACTED]") != NULL);
    E2E_ASSERT_NO_EMOJI(bundle);

    /* Clean shutdown persists CLEAN power marker and quiesces network */
    E2E_ASSERT_EQ_INT(0, hw_power_request(&pwr, HW_POWER_ACTION_SHUTDOWN, false, 500ULL));
    E2E_ASSERT_EQ_INT(1, pctrl.shutdowns);
    E2E_ASSERT_EQ_INT(HW_POWER_STATE_CLEAN, pwr.marker.state);
    E2E_ASSERT_EQ_INT(HW_NET_STATE_DISCONNECTED, hw_net_path_get_state(&net_path));

    e2e_reset_part_env();
}

/* --------------------------------------------------------------------------
 * KL-INST-01: Installer Inventory, Preview, Backup Gate, Sim & Rollback Txn
 * -------------------------------------------------------------------------- */
static void test_kl_inst_01_preview_gate_sim_and_rollback(void) {
    const size_t sim_bytes = 24U * 1024U * 1024U;
    uint8_t *img = (uint8_t *)malloc(sim_bytes);
    installer_txn_ctx_t *txn_ctx = (installer_txn_ctx_t *)calloc(1, sizeof(installer_txn_ctx_t));
    E2E_ASSERT(img != NULL && txn_ctx != NULL);
    E2E_ASSERT_EQ_INT(0, installer_txn_ctx_init(txn_ctx));

    /* 1. Encrypted LUKS disk refused before planning */
    memset(img, 0, sim_bytes);
    memcpy(img, "LUKS\xBA\xBE", 6);
    installer_disk_inventory_t enc_inv;
    E2E_ASSERT_EQ_INT(0, installer_inventory_probe_buffer("disk_enc", img, sim_bytes, &enc_inv));
    E2E_ASSERT(enc_inv.has_encrypted == true && enc_inv.safe_to_target == false);
    E2E_ASSERT_EQ_INT(-EACCES, installer_inventory_validate_target(&enc_inv, INSTALLER_MIN_ROOT_BYTES));

    /* 2. GPT dual-boot target inventory + side-effect-free preview */
    kl_format_gpt_dualboot_disk(img, sim_bytes, 12288ULL);
    uint8_t foreign_before[256];
    memcpy(foreign_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U, sizeof(foreign_before));
    uint8_t baseline_sha[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(img, sim_bytes, baseline_sha);

    installer_disk_inventory_t pre_inv;
    E2E_ASSERT_EQ_INT(0, installer_inventory_probe_buffer("disk0", img, sim_bytes, &pre_inv));
    E2E_ASSERT(pre_inv.safe_to_target == true && pre_inv.has_esp == true);

    installer_plan_request_t req;
    memset(&req, 0, sizeof(req));
    kstrlcpy(req.target_disk_id, "disk0", sizeof(req.target_disk_id));
    req.requested_root_bytes = 8ULL * 1024ULL * 1024ULL;
    req.preserve_existing_os = true;
    kstrlcpy(req.boot_label, "Zefite OS", sizeof(req.boot_label));

    installer_plan_preview_t pv;
    E2E_ASSERT_EQ_INT(0, installer_plan_preview_build(&pre_inv, &req, &pv));
    E2E_ASSERT(pv.feasible == true && pv.esp_reused == true);
    E2E_ASSERT_NO_EMOJI(pv.risk_summary);

    /* 3. Backup gate enforces verified backup before allowing transaction */
    installer_gate_policy_t gpol = {
        .current_epoch = 1750005000ULL,
        .max_backup_age_secs = 86400ULL,
        .require_recovery_media = true,
        .require_ptable_and_esp_backup = true,
        .min_headroom_bytes = 1024ULL * 1024ULL
    };
    installer_backup_gate_verdict_t gate;
    E2E_ASSERT_EQ_INT(-ENOENT, installer_backup_gate_evaluate(&pv, NULL, &gpol, &gate));

    static const uint8_t bak_blob[] = "ZEFITE_KL_VERIFIED_BACKUP";
    uint8_t bak_sha[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(bak_blob, sizeof(bak_blob), bak_sha);
    installer_backup_record_t bak;
    E2E_ASSERT_EQ_INT(0, installer_backup_record_init(&bak, "disk0", "bak-kl-1",
                                                      INSTALLER_BACKUP_SCOPE_PTABLE |
                                                      INSTALLER_BACKUP_SCOPE_ESP |
                                                      INSTALLER_BACKUP_SCOPE_USER_DATA,
                                                      1750004000ULL));
    E2E_ASSERT_EQ_INT(0, installer_backup_verify_buffer(&bak, bak_blob, sizeof(bak_blob),
                                                        bak_sha, 1750004100ULL));
    bak.recovery_media_verified = true;
    E2E_ASSERT_EQ_INT(0, installer_backup_gate_evaluate(&pv, &bak, &gpol, &gate));
    E2E_ASSERT(gate.passed == true);

    /* 4. Mid-boot-stage crash injection + atomic undo rollback */
    installer_part_sim_t sim;
    E2E_ASSERT_EQ_INT(0, installer_sim_init(&sim, img, sim_bytes, INSTALLER_SECTOR_SIZE));

    installer_txn_request_t treq;
    memset(&treq, 0, sizeof(treq));
    treq.design_security_approved = true;
    treq.user_confirmed = true;
    kstrlcpy(treq.confirm_token, INSTALLER_CONFIRM_TOKEN, sizeof(treq.confirm_token));
    memcpy(treq.expected_plan_sha256, pv.plan_sha256, SHA256_DIGEST_SIZE);
    treq.fault_point = INSTALLER_TXN_FAULT_MID_BOOT_STAGE;
    treq.auto_recover_on_failure = false;

    installer_txn_result_t tres;
    E2E_ASSERT_EQ_INT(-EIO, installer_txn_execute(txn_ctx, &sim, &pv, &gate, &treq, &tres));
    E2E_ASSERT_EQ_INT(0, installer_txn_recover(txn_ctx, &sim, &tres));
    E2E_ASSERT(tres.image_restored_byte_exact == true);

    uint8_t rec_sha[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(img, sim_bytes, rec_sha);
    E2E_ASSERT(memcmp(baseline_sha, rec_sha, SHA256_DIGEST_SIZE) == 0);

    /* 5. Clean install on disposable image preserves foreign OS partition byte-for-byte */
    treq.fault_point = INSTALLER_TXN_FAULT_NONE;
    treq.auto_recover_on_failure = true;
    E2E_ASSERT_EQ_INT(0, installer_txn_execute(txn_ctx, &sim, &pv, &gate, &treq, &tres));
    E2E_ASSERT_EQ_INT(INSTALLER_TXN_COMMITTED, tres.final_state);
    E2E_ASSERT_EQ_U64(0ULL, sim.physical_disk_ops);
    E2E_ASSERT(memcmp(foreign_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U,
                      sizeof(foreign_before)) == 0);

    free(txn_ctx);
    free(img);
}

/* --------------------------------------------------------------------------
 * KL-BOOT-01: Dual-Boot Add, Matrix Refusals, Update Compat & Clean Uninstall
 * -------------------------------------------------------------------------- */
static void test_kl_boot_01_dualboot_add_update_uninstall(void) {
    app_contract_version_t v1, v2;
    app_contract_version_init(&v1, 1, 0, 0);
    app_contract_version_init(&v2, 1, 1, 0);

    dualboot_vm_target_t target;
    memset(&target, 0, sizeof(target));
    kstrlcpy(target.vm_profile_name, "QEMU-UEFI-GPT-Win11", sizeof(target.vm_profile_name));
    target.ptable = DUALBOOT_PTABLE_GPT;
    target.encryption = DUALBOOT_CRYPTO_NONE;
    target.is_disposable_image = true;
    target.has_esp = true;
    target.esp_writable = true;
    target.esp_capacity_bytes = 100U * 1024U * 1024U;
    target.esp_used_bytes = 32U * 1024U * 1024U;
    target.free_disk_bytes = 20ULL * 1024ULL * 1024ULL * 1024ULL;
    target.required_zefite_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
    target.has_existing_os = true;
    kstrlcpy(target.existing_os_label, "Windows Boot Manager", sizeof(target.existing_os_label));
    kstrlcpy(target.existing_efi_path, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
             sizeof(target.existing_efi_path));
    target.has_firmware_recovery = true;
    kstrlcpy(target.recovery_efi_path, "\\EFI\\OEM\\recovery.efi", sizeof(target.recovery_efi_path));

    /* Encrypted BitLocker layout refused without touching disk */
    dualboot_vm_target_t bitlocker = target;
    bitlocker.encryption = DUALBOOT_CRYPTO_BITLOCKER;
    bootmgr_store_t store;
    dualboot_matrix_outcome_t out;
    E2E_ASSERT_EQ_INT(-EOPNOTSUPP, dualboot_execute_install_matrix(&bitlocker, &store, &v1, NULL, &out));
    E2E_ASSERT(out.refused_safely == true && out.disk_unmodified == true);

    /* Valid disposable dual-boot add */
    E2E_ASSERT_EQ_INT(0, dualboot_execute_install_matrix(&target, &store, &v1, NULL, &out));
    E2E_ASSERT(out.existing_os_intact == true && out.recovery_intact == true);
    E2E_ASSERT_NO_EMOJI(out.diagnostic);

    /* Update compat rejects external entry modification, allows safe v2 upgrade */
    bootmgr_update_request_t bad_upd = {
        .target_version = v2,
        .new_primary_efi_path = "\\EFI\\zefite\\bootx64_v2.efi",
        .new_recovery_efi_path = "",
        .esp_delta_bytes = 8192U,
        .touches_external_entries = true,
        .allow_downgrade = false
    };
    bootmgr_update_compat_report_t compat;
    E2E_ASSERT_EQ_INT(-EPERM, bootmgr_update_check_compat(&store, &bad_upd, &compat));

    bad_upd.touches_external_entries = false;
    E2E_ASSERT_EQ_INT(0, bootmgr_update_check_compat(&store, &bad_upd, &compat));
    E2E_ASSERT(compat.compatible == true);

    bootmgr_txn_result_t tx_res;
    E2E_ASSERT_EQ_INT(0, bootmgr_update_apply_safe(&store, &bad_upd, NULL, &tx_res));
    E2E_ASSERT(tx_res.existing_entries_preserved == true);
    E2E_ASSERT(tx_res.recovery_route_preserved == true);
    E2E_ASSERT_NO_EMOJI(tx_res.summary);

    /* Confirmed clean uninstall removes Zefite and restores prior Windows default */
    E2E_ASSERT_EQ_INT(-EPERM, bootmgr_uninstall_execute(&store, false,
                                                         BOOTMGR_UNINSTALL_CONFIRM_TOKEN,
                                                         NULL, &tx_res));
    E2E_ASSERT_EQ_INT(0, bootmgr_uninstall_execute(&store, true,
                                                     BOOTMGR_UNINSTALL_CONFIRM_TOKEN,
                                                     NULL, &tx_res));
    E2E_ASSERT(tx_res.existing_entries_preserved == true);
    E2E_ASSERT_EQ_INT(0x0001, (int)store.default_entry_id);
    E2E_ASSERT(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL);
    E2E_ASSERT(bootmgr_find_entry(&store, 0x0001U) != NULL);
    E2E_ASSERT_NO_EMOJI(tx_res.summary);
}

/* --------------------------------------------------------------------------
 * KL-NOGATE-01: Clean GP Baseline & Zero Cybersecurity Mode Hooks
 * -------------------------------------------------------------------------- */
static void test_kl_nogate_01_clean_gp_and_no_cyber(void) {
    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(store != NULL);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    gp_mode_profile_t prof;
    E2E_ASSERT_EQ_INT(0, gp_mode_init_default(&prof));
    E2E_ASSERT_EQ_INT(0, gp_mode_verify_clean_install(&prof, store));
    E2E_ASSERT_EQ_INT(GP_PROFILE_GENERAL_PURPOSE, prof.active_profile);
    E2E_ASSERT(prof.gp_mode_enabled == true);
    E2E_ASSERT_EQ_INT(0, (int)prof.optional_pkg_count);
    E2E_ASSERT_NO_EMOJI(prof.status_banner);

    image_manifest_info_t img_info;
    memset(&img_info, 0, sizeof(img_info));
    img_info.image_size_bytes = 33554432ULL;
    img_info.kernel_size_bytes = 12317420U;

    pkg_footprint_report_t fp;
    E2E_ASSERT_EQ_INT(0, pkg_accounting_measure(store, NULL, &img_info, &fp));
    E2E_ASSERT(fp.within_gp_30gb_ceiling == true);
    E2E_ASSERT_EQ_INT(0, pkg_accounting_verify_clean_gp_budget(&fp, 0));

    free(store);
}

int main(void) {
    e2e_init_kernel_env();

    E2E_RUN_TEST("KL-LIVE-01", test_kl_live_01_usb_build_guard_and_ro_internal);
    E2E_RUN_TEST("KL-HW-01", test_kl_hw_01_matrix_power_and_diagnostics);
    E2E_RUN_TEST("KL-INST-01", test_kl_inst_01_preview_gate_sim_and_rollback);
    E2E_RUN_TEST("KL-BOOT-01", test_kl_boot_01_dualboot_add_update_uninstall);
    E2E_RUN_TEST("KL-NOGATE-01", test_kl_nogate_01_clean_gp_and_no_cyber);

    return e2e_suite_summary("e2e_tests_stage_kl");
}
