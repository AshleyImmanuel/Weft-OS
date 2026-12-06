#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "installer_test_fixtures.h"

#define TEST_DISK_BYTES (16U * 1024U * 1024U)

int main(void) {
    printf("[test_backup_gate] Running R04 backup & space prerequisite gate tests...\n");

    uint8_t *img = (uint8_t *)malloc(TEST_DISK_BYTES);
    assert(img != NULL);
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);

    installer_disk_inventory_t inv;
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);

    installer_plan_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.target_disk_id, "vblk0");
    req.requested_root_bytes = INSTALLER_MIN_ROOT_BYTES;
    req.preserve_existing_os = true;
    strcpy(req.boot_label, "Zefite OS");

    installer_plan_preview_t pv;
    assert(installer_plan_preview_build(&inv, &req, &pv) == EOK);

    const uint8_t backup_blob[] = "BACKUP_PTABLE_ESP_USER_SNAPSHOT_V1";
    uint8_t expected_sha[SHA256_DIGEST_SIZE];
    sha256_hash(backup_blob, sizeof(backup_blob), expected_sha);

    installer_gate_policy_t pol = {
        .current_epoch = 1750001000ULL,
        .max_backup_age_secs = 3600ULL,
        .require_recovery_media = true,
        .require_ptable_and_esp_backup = true,
        .min_headroom_bytes = 512ULL * 1024ULL
    };
    installer_backup_gate_verdict_t verdict;

    /* 1. NULL / missing backup strictly blocked (never implied) */
    assert(installer_backup_gate_evaluate(&pv, NULL, &pol, &verdict) == -ENOENT);
    assert(verdict.passed == false && verdict.backup_verified == false);

    /* 2. Initialized record without digest verification blocked */
    installer_backup_record_t rec;
    assert(installer_backup_record_init(&rec, "vblk0", "bak-001",
                                        INSTALLER_BACKUP_SCOPE_PTABLE | INSTALLER_BACKUP_SCOPE_ESP,
                                        1750000500ULL) == EOK);
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -ENOENT);
    assert(verdict.passed == false);

    /* 3. Tampered backup digest blocked */
    uint8_t wrong_sha[SHA256_DIGEST_SIZE];
    memcpy(wrong_sha, expected_sha, SHA256_DIGEST_SIZE);
    wrong_sha[0] ^= 0xFFU;
    assert(installer_backup_verify_buffer(&rec, backup_blob, sizeof(backup_blob), wrong_sha, 1750000600ULL) == -EBADMSG);
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -EBADMSG);
    assert(verdict.passed == false && verdict.backup_verified == false);

    /* 4. Valid digest, but recovery media unverified -> blocked */
    assert(installer_backup_verify_buffer(&rec, backup_blob, sizeof(backup_blob), expected_sha, 1750000600ULL) == EOK);
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -EACCES);
    assert(verdict.passed == false && verdict.recovery_verified == false);

    /* 5. Missing ESP scope -> blocked */
    rec.recovery_media_verified = true;
    rec.backup_scope_flags = INSTALLER_BACKUP_SCOPE_PTABLE;
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -EACCES);
    rec.backup_scope_flags = INSTALLER_BACKUP_SCOPE_PTABLE | INSTALLER_BACKUP_SCOPE_ESP;

    /* 6. Expired backup -> blocked */
    pol.current_epoch = 1750010000ULL;
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -ETIMEDOUT);
    assert(verdict.freshness_verified == false);
    pol.current_epoch = 1750001000ULL;

    /* 7. Insufficient headroom -> blocked with -ENOSPC */
    pol.min_headroom_bytes = TEST_DISK_BYTES;
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == -ENOSPC);
    assert(verdict.space_verified == false);
    pol.min_headroom_bytes = 512ULL * 1024ULL;

    /* 8. All prerequisites satisfied -> passes */
    assert(installer_backup_gate_evaluate(&pv, &rec, &pol, &verdict) == EOK);
    assert(verdict.passed == true && verdict.backup_verified == true &&
           verdict.space_verified == true && verdict.recovery_verified == true &&
           verdict.freshness_verified == true);

    free(img);
    printf("[test_backup_gate] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
