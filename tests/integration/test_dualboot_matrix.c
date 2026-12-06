#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/bootmgr/dualboot_matrix.h"
#include "zefite/bootmgr/bootmgr_update.h"
#include "zefite/bootmgr/bootmgr_uninstall.h"

static dualboot_vm_target_t make_valid_gpt_target(void) {
    dualboot_vm_target_t t;
    memset(&t, 0, sizeof(t));
    snprintf(t.vm_profile_name, sizeof(t.vm_profile_name), "QEMU-UEFI-GPT-Win11");
    t.ptable = DUALBOOT_PTABLE_GPT;
    t.encryption = DUALBOOT_CRYPTO_NONE;
    t.is_disposable_image = true;
    t.has_esp = true;
    t.esp_writable = true;
    t.esp_capacity_bytes = 100U * 1024U * 1024U;
    t.esp_used_bytes = 32U * 1024U * 1024U;
    t.free_disk_bytes = 20ULL * 1024ULL * 1024ULL * 1024ULL;
    t.required_zefite_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
    t.has_existing_os = true;
    snprintf(t.existing_os_label, sizeof(t.existing_os_label), "Windows Boot Manager");
    snprintf(t.existing_efi_path, sizeof(t.existing_efi_path), "\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
    t.has_firmware_recovery = true;
    snprintf(t.recovery_efi_path, sizeof(t.recovery_efi_path), "\\EFI\\OEM\\recovery.efi");
    return t;
}

static void test_matrix_valid_gpt_and_mbr_dualboot(void) {
    app_contract_version_t os_ver;
    assert(app_contract_version_init(&os_ver, 1, 0, 0) == 0);

    /* Case 1: GPT + Existing OS + Firmware Recovery */
    dualboot_vm_target_t gpt = make_valid_gpt_target();
    bootmgr_store_t store;
    dualboot_matrix_outcome_t out;
    assert(dualboot_execute_install_matrix(&gpt, &store, &os_ver, NULL, &out) == 0);
    assert(out.refused_safely == false);
    assert(out.existing_os_intact == true);
    assert(out.recovery_intact == true);
    assert(bootmgr_find_entry(&store, 0x0001U) != NULL);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) != NULL);

    /* Case 2: MBR + Existing Linux */
    dualboot_vm_target_t mbr = make_valid_gpt_target();
    snprintf(mbr.vm_profile_name, sizeof(mbr.vm_profile_name), "QEMU-MBR-Linux");
    mbr.ptable = DUALBOOT_PTABLE_MBR;
    snprintf(mbr.existing_os_label, sizeof(mbr.existing_os_label), "Linux Boot");
    snprintf(mbr.existing_efi_path, sizeof(mbr.existing_efi_path), "\\EFI\\linux\\grubx64.efi");
    assert(dualboot_execute_install_matrix(&mbr, &store, &os_ver, NULL, &out) == 0);
    assert(out.existing_os_intact == true);
    assert(out.recovery_intact == true);
}

static void test_matrix_refusals_insufficient_encrypted_unsupported(void) {
    app_contract_version_t os_ver;
    assert(app_contract_version_init(&os_ver, 1, 0, 0) == 0);
    bootmgr_store_t store;
    dualboot_matrix_outcome_t out;

    /* Case 3: Insufficient disk space */
    dualboot_vm_target_t low_disk = make_valid_gpt_target();
    low_disk.free_disk_bytes = 512ULL * 1024ULL * 1024ULL;
    assert(dualboot_execute_install_matrix(&low_disk, &store, &os_ver, NULL, &out) == -ENOSPC);
    assert(out.refused_safely == true);
    assert(out.disk_unmodified == true);

    /* Case 4: Insufficient ESP space */
    dualboot_vm_target_t low_esp = make_valid_gpt_target();
    low_esp.esp_capacity_bytes = 32U * 1024U * 1024U;
    low_esp.esp_used_bytes = 32U * 1024U * 1024U - 65536U;
    assert(dualboot_execute_install_matrix(&low_esp, &store, &os_ver, NULL, &out) == -ENOSPC);
    assert(out.refused_safely == true);
    assert(out.disk_unmodified == true);

    /* Case 5: BitLocker / LUKS / FileVault encrypted volume refusal */
    dualboot_crypto_kind_t enc_cases[] = {
        DUALBOOT_CRYPTO_BITLOCKER,
        DUALBOOT_CRYPTO_LUKS,
        DUALBOOT_CRYPTO_FILEVAULT,
        DUALBOOT_CRYPTO_UNKNOWN_ENC
    };
    for (size_t i = 0; i < sizeof(enc_cases) / sizeof(enc_cases[0]); i++) {
        dualboot_vm_target_t enc = make_valid_gpt_target();
        enc.encryption = enc_cases[i];
        assert(dualboot_execute_install_matrix(&enc, &store, &os_ver, NULL, &out) == -EOPNOTSUPP);
        assert(out.refused_safely == true);
        assert(out.disk_unmodified == true);
    }

    /* Case 6: Unknown and hybrid partition tables refused */
    dualboot_vm_target_t unk = make_valid_gpt_target();
    unk.ptable = DUALBOOT_PTABLE_UNKNOWN;
    assert(dualboot_execute_install_matrix(&unk, &store, &os_ver, NULL, &out) == -EOPNOTSUPP);
    assert(out.refused_safely == true && out.disk_unmodified == true);

    dualboot_vm_target_t hyb = make_valid_gpt_target();
    hyb.ptable = DUALBOOT_PTABLE_HYBRID;
    assert(dualboot_execute_install_matrix(&hyb, &store, &os_ver, NULL, &out) == -EOPNOTSUPP);
    assert(out.refused_safely == true && out.disk_unmodified == true);

    /* Case 7: Non-disposable real target refused */
    dualboot_vm_target_t real_disk = make_valid_gpt_target();
    real_disk.is_disposable_image = false;
    assert(dualboot_execute_install_matrix(&real_disk, &store, &os_ver, NULL, &out) == -EPERM);
    assert(out.refused_safely == true && out.disk_unmodified == true);

    /* Case 8: Read-only ESP refused */
    dualboot_vm_target_t ro_esp = make_valid_gpt_target();
    ro_esp.esp_writable = false;
    assert(dualboot_execute_install_matrix(&ro_esp, &store, &os_ver, NULL, &out) == -EROFS);
    assert(out.refused_safely == true && out.disk_unmodified == true);
}

static void test_matrix_interruption_rollback_and_lifecycle(void) {
    app_contract_version_t v1, v2;
    assert(app_contract_version_init(&v1, 1, 0, 0) == 0);
    assert(app_contract_version_init(&v2, 1, 1, 0) == 0);

    dualboot_vm_target_t gpt = make_valid_gpt_target();
    bootmgr_store_t store;
    dualboot_matrix_outcome_t out;

    /* Interruption mid-commit without auto-recover triggers bootmgr_recover_on_boot */
    bootmgr_txn_opts_t crash_opts = {
        .fault_point = BOOTMGR_FAULT_MID_COMMIT,
        .auto_recover_on_failure = false,
        .reserved_esp_bytes = 0U
    };
    assert(dualboot_execute_install_matrix(&gpt, &store, &v1, &crash_opts, &out) == -EIO);
    assert(out.rollback_performed == true);
    assert(out.existing_os_intact == true);
    assert(out.recovery_intact == true);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL);

    /* Full lifecycle: Add -> Update -> Uninstall preserving existing OS */
    assert(dualboot_execute_install_matrix(&gpt, &store, &v1, NULL, &out) == 0);

    bootmgr_update_request_t upd = {
        .target_version = v2,
        .new_primary_efi_path = "\\EFI\\zefite\\bootx64_1_1.efi",
        .new_recovery_efi_path = "",
        .esp_delta_bytes = 8192U,
        .touches_external_entries = false,
        .allow_downgrade = false
    };
    bootmgr_txn_result_t tx_res;
    assert(bootmgr_update_apply_safe(&store, &upd, NULL, &tx_res) == 0);
    assert(tx_res.existing_entries_preserved == true);
    assert(tx_res.recovery_route_preserved == true);

    assert(bootmgr_uninstall_execute(&store, true, BOOTMGR_UNINSTALL_CONFIRM_TOKEN, NULL, &tx_res) == 0);
    assert(tx_res.existing_entries_preserved == true);
    assert(store.default_entry_id == 0x0001U);
    assert(bootmgr_find_entry(&store, 0x0001U) != NULL);
    assert(bootmgr_find_by_kind(&store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL);
}

int main(void) {
    printf("[test_dualboot_matrix] Running R08 dual-boot VM/image matrix tests...\n");
    test_matrix_valid_gpt_and_mbr_dualboot();
    test_matrix_refusals_insufficient_encrypted_unsupported();
    test_matrix_interruption_rollback_and_lifecycle();
    printf("[test_dualboot_matrix] ALL TESTS PASSED (3/3 suites)\n");
    return 0;
}
