#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/bootmgr/bootmgr.h"

static void setup_existing_dualboot_esp(bootmgr_store_t *store, uint32_t cap, uint32_t used) {
    assert(bootmgr_store_init(store, cap, used) == 0);
    assert(bootmgr_store_register_existing(store,
                                           0x0001U,
                                           BOOTMGR_OS_EXISTING,
                                           "Windows Boot Manager",
                                           "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                                           "11111111-2222-3333-4444-555555555555",
                                           true) == 0);
    assert(bootmgr_store_register_existing(store,
                                           0x0002U,
                                           BOOTMGR_OS_FIRMWARE_RECOVERY,
                                           "Vendor Recovery",
                                           "\\EFI\\OEM\\recovery.efi",
                                           "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE",
                                           false) == 0);
}

static void test_add_preserves_existing_and_recovery(void) {
    bootmgr_store_t store;
    setup_existing_dualboot_esp(&store, 100U * 1024U * 1024U, 32U * 1024U * 1024U);

    bootmgr_snapshot_t baseline;
    assert(bootmgr_capture_snapshot(&store, &baseline) == 0);

    app_contract_version_t os_ver;
    assert(app_contract_version_init(&os_ver, 1, 0, 0) == 0);

    bootmgr_txn_opts_t opts = {
        .fault_point = BOOTMGR_FAULT_NONE,
        .auto_recover_on_failure = true,
        .reserved_esp_bytes = 0U
    };
    bootmgr_txn_result_t res;
    assert(bootmgr_add_zefite_entries(&store,
                                      BOOTMGR_DEFAULT_PRIMARY_LABEL,
                                      BOOTMGR_DEFAULT_PRIMARY_EFI,
                                      BOOTMGR_DEFAULT_RECOVERY_LABEL,
                                      BOOTMGR_DEFAULT_RECOVERY_EFI,
                                      "99999999-8888-7777-6666-555555555555",
                                      &os_ver,
                                      true,
                                      &opts,
                                      &res) == 0);
    assert(res.final_state == BOOTMGR_TXN_COMMITTED);
    assert(res.existing_entries_preserved == true);
    assert(res.recovery_route_preserved == true);
    assert(bootmgr_store_verify_integrity(&store) == 0);
    assert(bootmgr_verify_external_preserved(&store, &baseline) == 0);

    const bootmgr_entry_t *pri = bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY);
    const bootmgr_entry_t *rec = bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_RECOVERY);
    const bootmgr_entry_t *ext = bootmgr_find_entry(&store, 0x0001U);
    assert(pri != NULL && rec != NULL && ext != NULL);
    assert(store.default_entry_id == pri->entry_id);
    assert(store.prior_default_entry_id == 0x0001U);
    assert(store.boot_order[0] == pri->entry_id);
}

static void test_corrupt_esp_refused_and_rollback(void) {
    bootmgr_store_t store;
    setup_existing_dualboot_esp(&store, 100U * 1024U * 1024U, 32U * 1024U * 1024U);

    bootmgr_snapshot_t baseline;
    assert(bootmgr_capture_snapshot(&store, &baseline) == 0);

    app_contract_version_t os_ver;
    assert(app_contract_version_init(&os_ver, 1, 0, 0) == 0);

    /* 1. Pre-corrupted ESP catalog must be rejected without mutation */
    bootmgr_store_t corrupt = store;
    corrupt.catalog_sha256[0] ^= 0x5AU;
    bootmgr_txn_result_t res;
    assert(bootmgr_add_zefite_entries(&corrupt, NULL, NULL, NULL, NULL,
                                      "ZEFITE-PART-1", &os_ver, true, NULL, &res) == -EILSEQ);

    /* 2. Mid-commit fault without auto-recover leaves journal recoverably pending */
    bootmgr_txn_opts_t fault_opts = {
        .fault_point = BOOTMGR_FAULT_MID_COMMIT,
        .auto_recover_on_failure = false,
        .reserved_esp_bytes = 0U
    };
    assert(bootmgr_add_zefite_entries(&store, NULL, NULL, NULL, NULL,
                                      "ZEFITE-PART-1", &os_ver, true, &fault_opts, &res) == -EIO);
    assert(res.rolled_back == false);
    assert(store.journal.state == BOOTMGR_TXN_COMMITTING);

    bootmgr_txn_result_t rec_res;
    assert(bootmgr_recover_on_boot(&store, &rec_res) == 0);
    assert(rec_res.rolled_back == true);
    assert(rec_res.final_state == BOOTMGR_TXN_ROLLED_BACK);
    assert(bootmgr_store_verify_integrity(&store) == 0);
    assert(bootmgr_verify_external_preserved(&store, &baseline) == 0);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL);
    assert(store.default_entry_id == 0x0001U);

    /* 3. Read-only ESP and insufficient ESP space must fail cleanly */
    assert(bootmgr_store_set_esp_readonly(&store, true) == 0);
    assert(bootmgr_add_zefite_entries(&store, NULL, NULL, NULL, NULL,
                                      "ZEFITE-PART-1", &os_ver, true, NULL, &res) == -EROFS);

    bootmgr_store_t tight_esp;
    setup_existing_dualboot_esp(&tight_esp, 1024U * 1024U, 950U * 1024U);
    assert(bootmgr_add_zefite_entries(&tight_esp, NULL, NULL, NULL, NULL,
                                      "ZEFITE-PART-1", &os_ver, true, NULL, &res) == -ENOSPC);
    assert(bootmgr_find_entry(&tight_esp, 0x0001U) != NULL);
}

int main(void) {
    printf("[test_bootmgr] Running R07 boot-entry manager unit tests...\n");
    test_add_preserves_existing_and_recovery();
    test_corrupt_esp_refused_and_rollback();
    printf("[test_bootmgr] ALL TESTS PASSED (2/2 suites)\n");
    return 0;
}
