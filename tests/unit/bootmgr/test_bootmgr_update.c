#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/bootmgr/bootmgr_update.h"

static void test_update_compat_and_rollback(void) {
    bootmgr_store_t store;
    assert(bootmgr_store_init(&store, 100U * 1024U * 1024U, 20U * 1024U * 1024U) == 0);
    assert(bootmgr_store_register_existing(&store, 0x0001U, BOOTMGR_OS_EXISTING,
                                           "Windows Boot Manager",
                                           "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                                           "WIN-UUID-0001", true) == 0);

    app_contract_version_t v1, v2, v0;
    assert(app_contract_version_init(&v1, 1, 0, 0) == 0);
    assert(app_contract_version_init(&v2, 1, 2, 0) == 0);
    assert(app_contract_version_init(&v0, 0, 9, 0) == 0);

    bootmgr_txn_result_t res;
    assert(bootmgr_add_zefite_entries(&store, NULL, NULL, NULL, NULL,
                                      "ZEFITE-UUID-1", &v1, true, NULL, &res) == 0);

    bootmgr_snapshot_t before_update;
    assert(bootmgr_capture_snapshot(&store, &before_update) == 0);

    /* 1. Update attempting to touch unrelated OS entries must be refused (-EPERM) */
    bootmgr_update_request_t bad_ext = {
        .target_version = v2,
        .new_primary_efi_path = "\\EFI\\zefite\\bootx64_v2.efi",
        .new_recovery_efi_path = "",
        .esp_delta_bytes = 4096U,
        .touches_external_entries = true,
        .allow_downgrade = false
    };
    bootmgr_update_compat_report_t report;
    assert(bootmgr_update_check_compat(&store, &bad_ext, &report) == -EPERM);
    assert(report.compatible == false);
    assert(bootmgr_update_apply_safe(&store, &bad_ext, NULL, &res) == -EPERM);

    /* 2. Unapproved downgrade must be refused (-EPERM) */
    bootmgr_update_request_t downgrade = bad_ext;
    downgrade.touches_external_entries = false;
    downgrade.target_version = v0;
    assert(bootmgr_update_check_compat(&store, &downgrade, &report) == -EPERM);

    /* 3. Valid update request passes compat check */
    bootmgr_update_request_t good_upd = {
        .target_version = v2,
        .new_primary_efi_path = "\\EFI\\zefite\\bootx64_v2.efi",
        .new_recovery_efi_path = "\\EFI\\zefite\\recoveryx64_v2.efi",
        .esp_delta_bytes = 16384U,
        .touches_external_entries = false,
        .allow_downgrade = false
    };
    assert(bootmgr_update_check_compat(&store, &good_upd, &report) == 0);
    assert(report.compatible == true);
    assert(report.preserves_external_entries == true);
    assert(report.preserves_recovery_route == true);

    /* 4. Mid-commit fault during update rolls back to v1 and preserves Windows entry */
    bootmgr_txn_opts_t fault_opts = {
        .fault_point = BOOTMGR_FAULT_MID_COMMIT,
        .auto_recover_on_failure = true,
        .reserved_esp_bytes = 0U
    };
    assert(bootmgr_update_apply_safe(&store, &good_upd, &fault_opts, &res) == -EIO);
    assert(res.rolled_back == true);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY)->os_version.minor == 0U);
    assert(bootmgr_verify_external_preserved(&store, &before_update) == 0);

    /* 5. Clean update succeeds and preserves existing OS entry + recovery route */
    assert(bootmgr_update_apply_safe(&store, &good_upd, NULL, &res) == 0);
    assert(res.final_state == BOOTMGR_TXN_COMMITTED);
    assert(res.existing_entries_preserved == true);
    assert(res.recovery_route_preserved == true);
    const bootmgr_entry_t *pri = bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY);
    assert(pri != NULL && pri->os_version.minor == 2U);
    assert(strcmp(pri->efi_path, "\\EFI\\zefite\\bootx64_v2.efi") == 0);
    assert(bootmgr_verify_external_preserved(&store, &before_update) == 0);
    assert(bootmgr_store_verify_integrity(&store) == 0);
}

int main(void) {
    printf("[test_bootmgr_update] Running R10 update compatibility unit tests...\n");
    test_update_compat_and_rollback();
    printf("[test_bootmgr_update] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
