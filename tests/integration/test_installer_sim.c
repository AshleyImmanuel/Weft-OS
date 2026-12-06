#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/installer/installer.h"
#include "../unit/installer/installer_test_fixtures.h"

#define SIM_IMAGE_BYTES (24U * 1024U * 1024U)

int main(void) {
    printf("[test_installer_sim] Running R02-R06 end-to-end disposable dual-boot simulation...\n");

    uint8_t *img = (uint8_t *)malloc(SIM_IMAGE_BYTES);
    installer_txn_ctx_t *ctx = (installer_txn_ctx_t *)calloc(1, sizeof(installer_txn_ctx_t));
    assert(img != NULL && ctx != NULL);
    assert(installer_txn_ctx_init(ctx) == EOK);

    /* Phase 1: Refuse unsafe encrypted/unknown target before planning */
    memset(img, 0, SIM_IMAGE_BYTES);
    memcpy(img, "LUKS\xBA\xBE", 6);
    installer_disk_inventory_t bad_inv;
    assert(installer_inventory_probe_buffer("usb_or_disk0", img, SIM_IMAGE_BYTES, &bad_inv) == EOK);
    assert(bad_inv.has_encrypted == true && bad_inv.safe_to_target == false);
    assert(installer_inventory_validate_target(&bad_inv, INSTALLER_MIN_ROOT_BYTES) == -EACCES);

    /* Phase 2: Prepare realistic GPT dual-boot target with existing ESP + Foreign OS */
    inst_fix_format_gpt_disk(img, SIM_IMAGE_BYTES, true, true, 12288ULL);
    uint8_t foreign_payload_before[256];
    memcpy(foreign_payload_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U, sizeof(foreign_payload_before));
    uint8_t baseline_sha[SHA256_DIGEST_SIZE];
    sha256_hash(img, SIM_IMAGE_BYTES, baseline_sha);

    installer_disk_inventory_t pre_inv;
    assert(installer_inventory_probe_buffer("disk0", img, SIM_IMAGE_BYTES, &pre_inv) == EOK);
    assert(pre_inv.safe_to_target == true && pre_inv.has_esp == true);

    /* Phase 3: Deterministic plan preview */
    installer_plan_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.target_disk_id, "disk0");
    req.requested_root_bytes = 8ULL * 1024ULL * 1024ULL;
    req.preserve_existing_os = true;
    strcpy(req.boot_label, "Zefite OS");

    installer_plan_preview_t pv;
    assert(installer_plan_preview_build(&pre_inv, &req, &pv) == EOK);
    assert(pv.feasible == true && pv.esp_reused == true);

    /* Phase 4: Backup prerequisite gate blocks unverified backup, passes once verified */
    installer_gate_policy_t pol = {
        .current_epoch = 1750005000ULL,
        .max_backup_age_secs = 86400ULL,
        .require_recovery_media = true,
        .require_ptable_and_esp_backup = true,
        .min_headroom_bytes = 1024ULL * 1024ULL
    };
    installer_backup_gate_verdict_t gate;
    assert(installer_backup_gate_evaluate(&pv, NULL, &pol, &gate) == -ENOENT);

    const uint8_t backup_archive[] = "ZEFITE_R04_VERIFIED_PTABLE_ESP_BACKUP";
    uint8_t backup_sha[SHA256_DIGEST_SIZE];
    sha256_hash(backup_archive, sizeof(backup_archive), backup_sha);

    installer_backup_record_t bak;
    assert(installer_backup_record_init(&bak, "disk0", "bak-e2e",
                                        INSTALLER_BACKUP_SCOPE_PTABLE | INSTALLER_BACKUP_SCOPE_ESP | INSTALLER_BACKUP_SCOPE_USER_DATA,
                                        1750004000ULL) == EOK);
    assert(installer_backup_verify_buffer(&bak, backup_archive, sizeof(backup_archive), backup_sha, 1750004100ULL) == EOK);
    bak.recovery_media_verified = true;
    assert(installer_backup_gate_evaluate(&pv, &bak, &pol, &gate) == EOK);

    /* Phase 5: Mid-transaction crash injection -> recovery restores exact baseline SHA-256 */
    installer_part_sim_t sim;
    assert(installer_sim_init(&sim, img, SIM_IMAGE_BYTES, INSTALLER_SECTOR_SIZE) == EOK);

    installer_txn_request_t treq;
    memset(&treq, 0, sizeof(treq));
    treq.design_security_approved = true;
    treq.user_confirmed = true;
    strcpy(treq.confirm_token, INSTALLER_CONFIRM_TOKEN);
    memcpy(treq.expected_plan_sha256, pv.plan_sha256, SHA256_DIGEST_SIZE);
    treq.fault_point = INSTALLER_TXN_FAULT_MID_BOOT_STAGE;
    treq.auto_recover_on_failure = false;

    installer_txn_result_t tres;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EIO);
    assert(installer_txn_recover(ctx, &sim, &tres) == EOK);
    assert(tres.image_restored_byte_exact == true);

    uint8_t recovered_sha[SHA256_DIGEST_SIZE];
    sha256_hash(img, SIM_IMAGE_BYTES, recovered_sha);
    assert(memcmp(baseline_sha, recovered_sha, SHA256_DIGEST_SIZE) == 0);

    /* Phase 6: Clean confirmed transaction -> dual-boot layout verified, foreign OS untouched */
    treq.fault_point = INSTALLER_TXN_FAULT_NONE;
    treq.auto_recover_on_failure = true;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == EOK);
    assert(tres.final_state == INSTALLER_TXN_COMMITTED);
    assert(sim.physical_disk_ops == 0ULL);

    installer_disk_inventory_t post_inv;
    assert(installer_inventory_probe_buffer("disk0", img, SIM_IMAGE_BYTES, &post_inv) == EOK);
    assert(post_inv.partition_count == 3U);
    assert(post_inv.has_esp == true && post_inv.has_zefite_part == true);
    assert(post_inv.safe_to_target == true);
    assert(memcmp(foreign_payload_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U, sizeof(foreign_payload_before)) == 0);

    free(ctx);
    free(img);
    printf("[test_installer_sim] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
