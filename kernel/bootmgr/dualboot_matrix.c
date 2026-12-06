#include "bootmgr_internal.h"
#include "zefite/bootmgr/dualboot_matrix.h"

static void dualboot_set_outcome(dualboot_matrix_outcome_t *out,
                                 int rc,
                                 bool refused,
                                 bool unmodified,
                                 bool ext_ok,
                                 bool rec_ok,
                                 bool rolled_back,
                                 const char *msg) {
    if (!out) {
        return;
    }
    kmemset(out, 0, sizeof(*out));
    out->status_code = rc;
    out->refused_safely = refused;
    out->disk_unmodified = unmodified;
    out->existing_os_intact = ext_ok;
    out->recovery_intact = rec_ok;
    out->rollback_performed = rolled_back;
    if (msg) {
        kstrlcpy(out->diagnostic, msg, sizeof(out->diagnostic));
    }
}

int dualboot_preflight_validate(const dualboot_vm_target_t *target,
                                dualboot_matrix_outcome_t *out_outcome) {
    if (!target || !out_outcome) {
        return -EINVAL;
    }

    if (!target->is_disposable_image) {
        dualboot_set_outcome(out_outcome, -EPERM, true, true, true, true, false,
                             "Refused: dual-boot matrix requires disposable VM or image target");
        return -EPERM;
    }

    if (target->ptable == DUALBOOT_PTABLE_UNKNOWN ||
        target->ptable == DUALBOOT_PTABLE_HYBRID) {
        dualboot_set_outcome(out_outcome, -EOPNOTSUPP, true, true, true, true, false,
                             "Refused: unsupported or ambiguous partition table layout");
        return -EOPNOTSUPP;
    }

    if (target->encryption != DUALBOOT_CRYPTO_NONE) {
        dualboot_set_outcome(out_outcome, -EOPNOTSUPP, true, true, true, true, false,
                             "Refused: encrypted volume (BitLocker/LUKS/FileVault) not modified");
        return -EOPNOTSUPP;
    }

    if (!target->has_esp || target->esp_capacity_bytes == 0U ||
        target->esp_used_bytes > target->esp_capacity_bytes) {
        dualboot_set_outcome(out_outcome, -ENODEV, true, true, true, true, false,
                             "Refused: missing or invalid EFI System Partition");
        return -ENODEV;
    }

    if (!target->esp_writable) {
        dualboot_set_outcome(out_outcome, -EROFS, true, true, true, true, false,
                             "Refused: EFI System Partition is read-only");
        return -EROFS;
    }

    uint32_t esp_free = target->esp_capacity_bytes - target->esp_used_bytes;
    uint32_t esp_need = BOOTMGR_ESP_ENTRY_COST_BYTES * 2U + BOOTMGR_ESP_MIN_FREE_BYTES;
    if (esp_free < esp_need || target->free_disk_bytes < target->required_zefite_bytes) {
        dualboot_set_outcome(out_outcome, -ENOSPC, true, true, true, true, false,
                             "Refused: insufficient unallocated disk or ESP space");
        return -ENOSPC;
    }

    dualboot_set_outcome(out_outcome, 0, false, true, true, true, false,
                         "Preflight passed for disposable dual-boot target");
    return 0;
}

int dualboot_execute_install_matrix(const dualboot_vm_target_t *target,
                                    bootmgr_store_t *store,
                                    const app_contract_version_t *os_ver,
                                    const bootmgr_txn_opts_t *opts,
                                    dualboot_matrix_outcome_t *out_outcome) {
    if (!target || !store || !os_ver || !out_outcome) {
        return -EINVAL;
    }

    int rc = dualboot_preflight_validate(target, out_outcome);
    if (rc != 0) {
        return rc;
    }

    rc = bootmgr_store_init(store, target->esp_capacity_bytes, target->esp_used_bytes);
    if (rc != 0) {
        dualboot_set_outcome(out_outcome, rc, true, true, true, true, false,
                             "Failed to initialize ESP boot store");
        return rc;
    }

    if (target->has_existing_os) {
        rc = bootmgr_store_register_existing(store,
                                             0x0001U,
                                             BOOTMGR_OS_EXISTING,
                                             target->existing_os_label,
                                             target->existing_efi_path,
                                             "EXISTING-OS-PART-UUID",
                                             true);
        if (rc != 0) {
            dualboot_set_outcome(out_outcome, rc, true, true, false, false, false,
                                 "Failed to register existing OS boot entry");
            return rc;
        }
    }

    if (target->has_firmware_recovery) {
        rc = bootmgr_store_register_existing(store,
                                             0x0002U,
                                             BOOTMGR_OS_FIRMWARE_RECOVERY,
                                             "System Firmware Recovery",
                                             target->recovery_efi_path,
                                             "RECOVERY-PART-UUID",
                                             false);
        if (rc != 0) {
            dualboot_set_outcome(out_outcome, rc, true, true, true, false, false,
                                 "Failed to register firmware recovery entry");
            return rc;
        }
    }

    bootmgr_snapshot_t before;
    rc = bootmgr_capture_snapshot(store, &before);
    if (rc != 0) {
        dualboot_set_outcome(out_outcome, rc, true, true, true, true, false,
                             "Failed to capture pre-install snapshot");
        return rc;
    }

    bootmgr_txn_result_t tx_res;
    rc = bootmgr_add_zefite_entries(store,
                                    BOOTMGR_DEFAULT_PRIMARY_LABEL,
                                    BOOTMGR_DEFAULT_PRIMARY_EFI,
                                    BOOTMGR_DEFAULT_RECOVERY_LABEL,
                                    BOOTMGR_DEFAULT_RECOVERY_EFI,
                                    "ZEFITE-ROOT-PART-UUID",
                                    os_ver,
                                    true,
                                    opts,
                                    &tx_res);
    if (rc != 0) {
        bool rolled = tx_res.rolled_back;
        if (!rolled && store->journal.state != BOOTMGR_TXN_IDLE) {
            bootmgr_txn_result_t rec_res;
            if (bootmgr_recover_on_boot(store, &rec_res) == 0) {
                rolled = rec_res.rolled_back;
            }
        }
        bool ext_ok = (bootmgr_verify_external_preserved(store, &before) == 0);
        dualboot_set_outcome(out_outcome,
                             rc,
                             false,
                             ext_ok,
                             ext_ok,
                             tx_res.recovery_route_preserved || ext_ok,
                             rolled,
                             tx_res.summary);
        return rc;
    }

    bool ext_ok = (bootmgr_verify_external_preserved(store, &before) == 0);
    dualboot_set_outcome(out_outcome,
                         0,
                         false,
                         false,
                         ext_ok,
                         tx_res.recovery_route_preserved,
                         false,
                         "Dual-boot install matrix passed with existing OS and recovery intact");
    return 0;
}
