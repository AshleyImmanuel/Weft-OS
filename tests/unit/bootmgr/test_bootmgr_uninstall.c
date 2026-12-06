#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/bootmgr/bootmgr_uninstall.h"

static void test_uninstall_preserves_existing_os_and_restores_order(void) {
    bootmgr_store_t store;
    assert(bootmgr_store_init(&store, 100U * 1024U * 1024U, 20U * 1024U * 1024U) == 0);
    assert(bootmgr_store_register_existing(&store, 0x0001U, BOOTMGR_OS_EXISTING,
                                           "Existing Linux", "\\EFI\\linux\\grubx64.efi",
                                           "LINUX-UUID-0001", true) == 0);
    assert(bootmgr_store_register_existing(&store, 0x0002U, BOOTMGR_OS_FIRMWARE_RECOVERY,
                                           "OEM Recovery", "\\EFI\\OEM\\rec.efi",
                                           "OEM-UUID-0002", false) == 0);

    bootmgr_snapshot_t pre_install;
    assert(bootmgr_capture_snapshot(&store, &pre_install) == 0);

    app_contract_version_t os_ver;
    assert(app_contract_version_init(&os_ver, 1, 0, 0) == 0);

    bootmgr_txn_result_t res;
    assert(bootmgr_add_zefite_entries(&store, NULL, NULL, NULL, NULL,
                                      "ZEFITE-UUID-0003", &os_ver, true, NULL, &res) == 0);

    bootmgr_uninstall_plan_t plan;
    assert(bootmgr_uninstall_preview(&store, &plan) == 0);
    assert(plan.zefite_present == true);
    assert(plan.entries_to_remove == 2U);
    assert(plan.external_entries_preserved == 2U);
    assert(plan.restored_default_id == 0x0001U);
    assert(plan.reclaimed_esp_bytes == BOOTMGR_ESP_ENTRY_COST_BYTES * 2U);

    /* Unconfirmed or wrong token must be refused with -EPERM */
    assert(bootmgr_uninstall_execute(&store, false, BOOTMGR_UNINSTALL_CONFIRM_TOKEN, NULL, &res) == -EPERM);
    assert(bootmgr_uninstall_execute(&store, true, "WRONG_TOKEN", NULL, &res) == -EPERM);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) != NULL);

    /* Mid-commit fault rolls back cleanly */
    bootmgr_txn_opts_t fault_opts = {
        .fault_point = BOOTMGR_FAULT_MID_COMMIT,
        .auto_recover_on_failure = true,
        .reserved_esp_bytes = 0U
    };
    assert(bootmgr_uninstall_execute(&store, true, BOOTMGR_UNINSTALL_CONFIRM_TOKEN,
                                     &fault_opts, &res) == -EIO);
    assert(res.rolled_back == true);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) != NULL);
    assert(bootmgr_verify_external_preserved(&store, &pre_install) == 0);

    /* Confirmed clean uninstall removes Zefite entries and restores prior boot path */
    assert(bootmgr_uninstall_execute(&store, true, BOOTMGR_UNINSTALL_CONFIRM_TOKEN, NULL, &res) == 0);
    assert(res.final_state == BOOTMGR_TXN_COMMITTED);
    assert(res.existing_entries_preserved == true);
    assert(res.recovery_route_preserved == true);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_RECOVERY) == NULL);
    assert(store.default_entry_id == 0x0001U);
    assert(store.boot_order_count == 2U);
    assert(store.boot_order[0] == 0x0001U);
    assert(store.boot_order[1] == 0x0002U);
    assert(store.esp_used_bytes == 20U * 1024U * 1024U);
    assert(bootmgr_verify_external_preserved(&store, &pre_install) == 0);
    assert(bootmgr_store_verify_integrity(&store) == 0);
}

int main(void) {
    printf("[test_bootmgr_uninstall] Running R09 dual-boot uninstall unit tests...\n");
    test_uninstall_preserves_existing_os_and_restores_order();
    printf("[test_bootmgr_uninstall] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
