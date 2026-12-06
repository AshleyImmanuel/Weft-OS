#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/drivers/vblk.h"
#include "zefite/lib/mbr.h"
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_storage_guard.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

#define DISK_SECTORS 64U
#define SECTOR_SZ    512U

static uint8_t g_internal_disk[DISK_SECTORS * SECTOR_SZ];
static uint8_t g_usb_disk[DISK_SECTORS * SECTOR_SZ];
static uint8_t g_disposable_disk[DISK_SECTORS * SECTOR_SZ];
static uint8_t g_ro_disk[DISK_SECTORS * SECTOR_SZ];

static void seed_mbr_disk(uint8_t *buf, uint8_t part_type) {
    memset(buf, 0xA5, DISK_SECTORS * SECTOR_SZ);
    mbr_sector_t mbr;
    TEST_ASSERT(mbr_init(&mbr) == 0);
    TEST_ASSERT(mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE,
                                  part_type, 2048U, 4096U) == 0);
    memcpy(buf, &mbr, sizeof(mbr));
}

static void test_ro_discovery_and_zero_mutation(void) {
    device_subsystem_init();
    devmgr_init();

    seed_mbr_disk(g_internal_disk, MBR_PARTITION_TYPE_EXT2);
    seed_mbr_disk(g_usb_disk, 0xEE); /* GPT protective MBR */

    uint8_t internal_snapshot[DISK_SECTORS * SECTOR_SZ];
    memcpy(internal_snapshot, g_internal_disk, sizeof(internal_snapshot));

    vblk_device_t v_internal;
    vblk_device_t v_usb;
    TEST_ASSERT(vblk_device_create(&v_internal, "hda", g_internal_disk,
                                   sizeof(g_internal_disk), SECTOR_SZ, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vblk_device_create(&v_usb, "usb0", g_usb_disk,
                                   sizeof(g_usb_disk), SECTOR_SZ, DEV_FLAG_REMOVABLE) == EOK);

    hw_diag_log_t diag;
    hw_storage_guard_t guard;
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_storage_guard_init(&guard, &diag) == EOK);

    TEST_ASSERT(hw_storage_discover_ro_all(&guard, 100ULL) == EOK);
    TEST_ASSERT(guard.device_count == 2);
    TEST_ASSERT(guard.ro_probes == 2);

    const hw_storage_id_t *id_hda = hw_storage_find_id(&guard, "hda");
    TEST_ASSERT(id_hda != NULL);
    TEST_ASSERT(id_hda->scheme == HW_STORAGE_SCHEME_MBR);
    TEST_ASSERT(id_hda->role == HW_STORAGE_ROLE_INTERNAL);
    TEST_ASSERT(id_hda->partition_count == 1);

    const hw_storage_id_t *id_usb = hw_storage_find_id(&guard, "usb0");
    TEST_ASSERT(id_usb != NULL);
    TEST_ASSERT(id_usb->scheme == HW_STORAGE_SCHEME_GPT);
    TEST_ASSERT(id_usb->role == HW_STORAGE_ROLE_LIVE_USB);
    TEST_ASSERT(id_usb->has_gpt_protective == true);

    /* Confirm 0 bytes mutated on internal disk during discovery */
    TEST_ASSERT(memcmp(g_internal_disk, internal_snapshot, sizeof(internal_snapshot)) == 0);
}

static void test_destructive_write_blocking_and_plan_gate(void) {
    device_subsystem_init();
    devmgr_init();

    seed_mbr_disk(g_internal_disk, MBR_PARTITION_TYPE_EXT2);
    memset(g_disposable_disk, 0x11, sizeof(g_disposable_disk));
    memset(g_ro_disk, 0x22, sizeof(g_ro_disk));

    uint8_t internal_snapshot[DISK_SECTORS * SECTOR_SZ];
    memcpy(internal_snapshot, g_internal_disk, sizeof(internal_snapshot));

    vblk_device_t v_internal;
    vblk_device_t v_disp;
    vblk_device_t v_ro;
    TEST_ASSERT(vblk_device_create(&v_internal, "hda", g_internal_disk,
                                   sizeof(g_internal_disk), SECTOR_SZ, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vblk_device_create(&v_disp, "vtest0", g_disposable_disk,
                                   sizeof(g_disposable_disk), SECTOR_SZ, DEV_FLAG_VIRTUAL) == EOK);
    TEST_ASSERT(vblk_device_create(&v_ro, "ro0", g_ro_disk,
                                   sizeof(g_ro_disk), SECTOR_SZ, DEV_FLAG_VIRTUAL | DEV_FLAG_READONLY) == EOK);

    hw_diag_log_t diag;
    hw_storage_guard_t guard;
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_storage_guard_init(&guard, &diag) == EOK);

    uint8_t payload[SECTOR_SZ];
    memset(payload, 0x7E, sizeof(payload));

    /* 1. Default policy blocks destructive write to internal & virtual disks */
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_internal.base, 0, 1, payload, 200ULL) == -EPERM);
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_disp.base, 10, 1, payload, 201ULL) == -EPERM);
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_ro.base, 10, 1, payload, 202ULL) == -EROFS);
    TEST_ASSERT(guard.blocked_write_attempts == 3);
    TEST_ASSERT(memcmp(g_internal_disk, internal_snapshot, sizeof(internal_snapshot)) == 0);

    /* 2. Unapproved plan rejected */
    hw_storage_test_plan_t bad_plan = {
        .plan_id = "PLAN-01",
        .target_dev_name = "vtest0",
        .expected_total_sectors = DISK_SECTORS,
        .allowed_lba_start = 10,
        .allowed_lba_end = 20,
        .owner_approved = false,
        .disposable_media_confirmed = true,
        .expired = false
    };
    TEST_ASSERT(hw_storage_set_test_plan(&guard, &bad_plan, 210ULL) == -EPERM);

    /* 3. Approved plan for vtest0 with wrong sector count blocks wrong-target write */
    hw_storage_test_plan_t wrong_size_plan = bad_plan;
    wrong_size_plan.owner_approved = true;
    wrong_size_plan.expected_total_sectors = DISK_SECTORS + 100U;
    TEST_ASSERT(hw_storage_set_test_plan(&guard, &wrong_size_plan, 220ULL) == EOK);
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_disp.base, 10, 1, payload, 221ULL) == -EACCES);

    /* 4. Exact approved disposable plan permits only LBA [10, 20) on vtest0 */
    hw_storage_test_plan_t good_plan = wrong_size_plan;
    good_plan.expected_total_sectors = DISK_SECTORS;
    TEST_ASSERT(hw_storage_set_test_plan(&guard, &good_plan, 230ULL) == EOK);

    /* Out-of-range LBA blocked */
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_disp.base, 0, 1, payload, 231ULL) == -ERANGE);
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_disp.base, 19, 2, payload, 232ULL) == -ERANGE);

    /* Internal disk hda still blocked even with active plan for vtest0 */
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_internal.base, 10, 1, payload, 233ULL) == -EACCES);

    /* Valid write to vtest0 LBA 10 succeeds */
    TEST_ASSERT(hw_storage_guarded_write_blocks(&guard, &v_disp.base, 10, 1, payload, 240ULL) == EOK);
    TEST_ASSERT(guard.authorized_write_ops == 1);
    TEST_ASSERT(g_disposable_disk[10 * SECTOR_SZ] == 0x7E);
    TEST_ASSERT(g_disposable_disk[0] == 0x11);
    TEST_ASSERT(memcmp(g_internal_disk, internal_snapshot, sizeof(internal_snapshot)) == 0);
}

int main(void) {
    printf("[test_hw_storage_guard] Running H08 storage RO ID & destructive write guard tests...\n");
    test_ro_discovery_and_zero_mutation();
    test_destructive_write_blocking_and_plan_gate();
    printf("[test_hw_storage_guard] ALL TESTS PASSED.\n");
    return 0;
}
