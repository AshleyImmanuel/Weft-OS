#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "installer_test_fixtures.h"

#define TEST_DISK_BYTES (16U * 1024U * 1024U)

static void setup_preview_and_gate(uint8_t *img,
                                   installer_plan_preview_t *pv,
                                   installer_backup_gate_verdict_t *gate) {
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);
    installer_disk_inventory_t inv;
    assert(installer_inventory_probe_buffer("sim0", img, TEST_DISK_BYTES, &inv) == EOK);

    installer_plan_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.target_disk_id, "sim0");
    req.requested_root_bytes = INSTALLER_MIN_ROOT_BYTES;
    req.preserve_existing_os = true;
    strcpy(req.boot_label, "Zefite OS");
    assert(installer_plan_preview_build(&inv, &req, pv) == EOK);

    const uint8_t bak[] = "VERIFIED_BACKUP_PAYLOAD";
    uint8_t sha[SHA256_DIGEST_SIZE];
    sha256_hash(bak, sizeof(bak), sha);
    installer_backup_record_t rec;
    assert(installer_backup_record_init(&rec, "sim0", "bak-txn",
                                        INSTALLER_BACKUP_SCOPE_PTABLE | INSTALLER_BACKUP_SCOPE_ESP,
                                        1750000100ULL) == EOK);
    assert(installer_backup_verify_buffer(&rec, bak, sizeof(bak), sha, 1750000200ULL) == EOK);
    rec.recovery_media_verified = true;

    installer_gate_policy_t pol = {
        .current_epoch = 1750000300ULL,
        .max_backup_age_secs = 3600ULL,
        .require_recovery_media = true,
        .require_ptable_and_esp_backup = true,
        .min_headroom_bytes = 0ULL
    };
    assert(installer_backup_gate_evaluate(pv, &rec, &pol, gate) == EOK);
}

int main(void) {
    printf("[test_installer_txn] Running R06 journaled installer transaction & rollback tests...\n");

    uint8_t *img = (uint8_t *)malloc(TEST_DISK_BYTES);
    installer_txn_ctx_t *ctx = (installer_txn_ctx_t *)calloc(1, sizeof(installer_txn_ctx_t));
    assert(img != NULL && ctx != NULL);
    assert(installer_txn_ctx_init(ctx) == EOK);

    installer_plan_preview_t pv;
    installer_backup_gate_verdict_t gate;
    installer_part_sim_t sim;
    installer_txn_request_t treq;
    installer_txn_result_t tres;
    uint8_t orig_sha[SHA256_DIGEST_SIZE];
    uint8_t cur_sha[SHA256_DIGEST_SIZE];

    setup_preview_and_gate(img, &pv, &gate);
    sha256_hash(img, TEST_DISK_BYTES, orig_sha);
    assert(installer_sim_init(&sim, img, TEST_DISK_BYTES, INSTALLER_SECTOR_SIZE) == EOK);

    /* 1. Missing design/security approval or confirmation token refused */
    memset(&treq, 0, sizeof(treq));
    treq.design_security_approved = false;
    treq.user_confirmed = true;
    strcpy(treq.confirm_token, INSTALLER_CONFIRM_TOKEN);
    memcpy(treq.expected_plan_sha256, pv.plan_sha256, SHA256_DIGEST_SIZE);
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EACCES);

    treq.design_security_approved = true;
    strcpy(treq.confirm_token, "WRONG_TOKEN");
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EPERM);

    /* 2. TOCTOU plan digest mismatch refused */
    strcpy(treq.confirm_token, INSTALLER_CONFIRM_TOKEN);
    treq.expected_plan_sha256[0] ^= 0xAAU;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EBADMSG);
    sha256_hash(img, TEST_DISK_BYTES, cur_sha);
    assert(memcmp(orig_sha, cur_sha, SHA256_DIGEST_SIZE) == 0);

    /* 3. Mid-partition-write fault with auto-recover restores byte-identical image */
    memcpy(treq.expected_plan_sha256, pv.plan_sha256, SHA256_DIGEST_SIZE);
    treq.auto_recover_on_failure = true;
    treq.fault_point = INSTALLER_TXN_FAULT_MID_PTABLE_WRITE;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EIO);
    assert(tres.rolled_back == true && tres.image_restored_byte_exact == true);
    assert(tres.final_state == INSTALLER_TXN_ROLLED_BACK);
    assert(tres.undo_sectors_captured >= 2U && tres.undo_sectors_restored == tres.undo_sectors_captured);
    sha256_hash(img, TEST_DISK_BYTES, cur_sha);
    assert(memcmp(orig_sha, cur_sha, SHA256_DIGEST_SIZE) == 0);

    /* 4. Mid-boot-stage fault with auto-recover restores byte-identical image */
    treq.fault_point = INSTALLER_TXN_FAULT_MID_BOOT_STAGE;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EIO);
    assert(tres.rolled_back == true && tres.image_restored_byte_exact == true);
    sha256_hash(img, TEST_DISK_BYTES, cur_sha);
    assert(memcmp(orig_sha, cur_sha, SHA256_DIGEST_SIZE) == 0);

    /* 5. Simulated power loss (auto_recover == false) -> dirty journal blocks new txns -> recover restores byte-exact */
    treq.auto_recover_on_failure = false;
    treq.fault_point = INSTALLER_TXN_FAULT_MID_PTABLE_WRITE;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EIO);
    assert(tres.rolled_back == false && tres.final_state == INSTALLER_TXN_WRITING_PARTITIONS);

    treq.fault_point = INSTALLER_TXN_FAULT_NONE;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == -EBUSY);

    assert(installer_txn_verify_journal(&ctx->journal) == EOK);
    assert(installer_txn_recover(ctx, &sim, &tres) == EOK);
    assert(tres.rolled_back == true && tres.image_restored_byte_exact == true);
    assert(tres.final_state == INSTALLER_TXN_ROLLED_BACK);
    sha256_hash(img, TEST_DISK_BYTES, cur_sha);
    assert(memcmp(orig_sha, cur_sha, SHA256_DIGEST_SIZE) == 0);

    /* 6. Clean confirmed commit */
    treq.fault_point = INSTALLER_TXN_FAULT_NONE;
    treq.auto_recover_on_failure = true;
    assert(installer_txn_execute(ctx, &sim, &pv, &gate, &treq, &tres) == EOK);
    assert(tres.final_state == INSTALLER_TXN_COMMITTED && tres.rolled_back == false);
    assert(sim.physical_disk_ops == 0ULL);

    installer_disk_inventory_t post_inv;
    assert(installer_inventory_probe_buffer("sim0", img, TEST_DISK_BYTES, &post_inv) == EOK);
    assert(post_inv.has_zefite_part == true && post_inv.has_esp == true && post_inv.safe_to_target == true);
    assert(memcmp(img + (size_t)(pv.zefite_start_lba + 1ULL) * INSTALLER_SECTOR_SIZE, "ZBOOT1", 6) == 0);

    free(ctx);
    free(img);
    printf("[test_installer_txn] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
