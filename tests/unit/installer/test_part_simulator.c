#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "installer_test_fixtures.h"

#define TEST_DISK_BYTES (16U * 1024U * 1024U)

int main(void) {
    printf("[test_part_simulator] Running R05 disposable image-only partition simulator tests...\n");

    uint8_t *img = (uint8_t *)malloc(TEST_DISK_BYTES);
    assert(img != NULL);

    /* 1. GPT dual-boot simulation on disposable buffer */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);
    uint8_t foreign_before[256];
    memcpy(foreign_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U, sizeof(foreign_before));

    installer_disk_inventory_t pre_inv, post_inv;
    assert(installer_inventory_probe_buffer("sim0", img, TEST_DISK_BYTES, &pre_inv) == EOK);

    installer_plan_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.target_disk_id, "sim0");
    req.requested_root_bytes = INSTALLER_MIN_ROOT_BYTES;
    req.preserve_existing_os = true;
    strcpy(req.boot_label, "Zefite OS");

    installer_plan_preview_t pv;
    assert(installer_plan_preview_build(&pre_inv, &req, &pv) == EOK);

    installer_part_sim_t sim;
    assert(installer_sim_init(&sim, img, TEST_DISK_BYTES, INSTALLER_SECTOR_SIZE) == EOK);
    assert(sim.physical_disk_ops == 0ULL);

    /* Read-only refusal */
    assert(installer_sim_set_read_only(&sim, true) == EOK);
    assert(installer_sim_run_plan(&sim, &pv, &post_inv) == -EROFS);
    assert(sim.writes_committed == 0U && sim.physical_disk_ops == 0ULL);
    assert(installer_sim_set_read_only(&sim, false) == EOK);

    /* Fault injection on partition table */
    assert(installer_sim_set_fault(&sim, INSTALLER_SIM_FAULT_IO_ON_PTABLE) == EOK);
    assert(installer_sim_run_plan(&sim, &pv, &post_inv) == -EIO);
    assert(installer_sim_set_fault(&sim, INSTALLER_SIM_FAULT_NONE) == EOK);

    /* Re-format clean image and execute full GPT simulation */
    inst_fix_format_gpt_disk(img, TEST_DISK_BYTES, true, true, 8192ULL);
    assert(installer_inventory_probe_buffer("sim0", img, TEST_DISK_BYTES, &pre_inv) == EOK);
    assert(installer_plan_preview_build(&pre_inv, &req, &pv) == EOK);
    assert(installer_sim_init(&sim, img, TEST_DISK_BYTES, INSTALLER_SECTOR_SIZE) == EOK);
    assert(installer_sim_run_plan(&sim, &pv, &post_inv) == EOK);
    assert(sim.physical_disk_ops == 0ULL);
    assert(post_inv.safe_to_target == true);
    assert(post_inv.has_esp == true && post_inv.has_zefite_part == true);
    assert(post_inv.partition_count == 3U);
    assert(memcmp(foreign_before, img + (6144U * INSTALLER_SECTOR_SIZE) + 512U, sizeof(foreign_before)) == 0);

    /* 2. MBR dual-boot simulation creating ESP + Zefite root */
    inst_fix_format_mbr_disk(img, TEST_DISK_BYTES, false, true, 8192ULL);
    assert(installer_inventory_probe_buffer("sim0", img, TEST_DISK_BYTES, &pre_inv) == EOK);
    req.create_esp_if_missing = true;
    req.requested_esp_bytes = INSTALLER_MIN_ESP_BYTES;
    assert(installer_plan_preview_build(&pre_inv, &req, &pv) == EOK);
    assert(installer_sim_init(&sim, img, TEST_DISK_BYTES, INSTALLER_SECTOR_SIZE) == EOK);
    assert(installer_sim_run_plan(&sim, &pv, &post_inv) == EOK);
    assert(sim.physical_disk_ops == 0ULL);
    assert(post_inv.has_esp == true && post_inv.partition_count == 3U);

    free(img);
    printf("[test_part_simulator] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
