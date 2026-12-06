#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "installer_test_fixtures.h"

#define TEST_DISK_BYTES (16U * 1024U * 1024U)

int main(void) {
    printf("[test_install_preview] Running R03 deterministic install plan preview tests...\n");

    uint8_t *img = (uint8_t *)malloc(TEST_DISK_BYTES);
    assert(img != NULL);

    installer_disk_inventory_t inv;
    installer_plan_request_t req;
    installer_plan_preview_t pv1, pv2;

    /* 1. GPT with ESP + Foreign OS -> deterministic reuse-ESP dual-boot preview */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);

    memset(&req, 0, sizeof(req));
    strcpy(req.target_disk_id, "vblk0");
    req.requested_root_bytes = INSTALLER_MIN_ROOT_BYTES;
    req.create_esp_if_missing = false;
    req.preserve_existing_os = true;
    strcpy(req.boot_label, "Zefite OS");

    assert(installer_plan_preview_build(&inv, &req, &pv1) == EOK);
    assert(installer_plan_preview_build(&inv, &req, &pv2) == EOK);
    assert(pv1.feasible == true && pv1.esp_reused == true);
    assert(pv1.foreign_os_part_count == 1U);
    assert((pv1.risk_flags & INSTALLER_RISK_FOREIGN_OS_PRESENT) != 0U);
    assert(memcmp(pv1.plan_sha256, pv2.plan_sha256, SHA256_DIGEST_SIZE) == 0);

    char summary[256];
    size_t slen = 0U;
    assert(installer_plan_preview_format(&pv1, summary, sizeof(summary), &slen) == EOK);
    assert(slen > 0U && strstr(summary, "feasible=yes") != NULL);

    /* 2. Missing ESP blocked when create_esp_if_missing == false, allowed when true */
    inst_fix_format_mbr_disk(img, TEST_DISK_BYTES, false, true, 8192ULL);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    assert(installer_plan_preview_build(&inv, &req, &pv1) == -ENOENT);
    assert(pv1.feasible == false);

    req.create_esp_if_missing = true;
    req.requested_esp_bytes = INSTALLER_MIN_ESP_BYTES;
    assert(installer_plan_preview_build(&inv, &req, &pv1) == EOK);
    assert(pv1.feasible == true && pv1.esp_reused == false);
    assert(pv1.total_required_bytes == INSTALLER_MIN_ESP_BYTES + INSTALLER_MIN_ROOT_BYTES);

    /* 3. Non-dualboot foreign OS overwrite refused */
    req.preserve_existing_os = false;
    assert(installer_plan_preview_build(&inv, &req, &pv1) == -EPERM);
    req.preserve_existing_os = true;

    /* 4. Insufficient space refused */
    req.requested_root_bytes = 32ULL * 1024ULL * 1024ULL;
    assert(installer_plan_preview_build(&inv, &req, &pv1) == -ENOSPC);
    assert((pv1.risk_flags & INSTALLER_RISK_INSUFFICIENT_SPACE) != 0U);

    /* 5. Encrypted / ambiguous target refused */
    memset(img, 0, TEST_DISK_BYTES);
    memcpy(img, "LUKS\xBA\xBE", 6);
    assert(installer_inventory_probe_buffer("vblk0", img, TEST_DISK_BYTES, &inv) == EOK);
    req.requested_root_bytes = INSTALLER_MIN_ROOT_BYTES;
    assert(installer_plan_preview_build(&inv, &req, &pv1) == -EACCES);
    assert(pv1.feasible == false);

    free(img);
    printf("[test_install_preview] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
