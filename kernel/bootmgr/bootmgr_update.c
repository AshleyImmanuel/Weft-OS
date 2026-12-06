#include "bootmgr_internal.h"
#include "zefite/bootmgr/bootmgr_update.h"

static int bootmgr_evaluate_update_unlocked(const bootmgr_store_t *s,
                                            const bootmgr_update_request_t *req,
                                            bootmgr_update_compat_report_t *out) {
    kmemset(out, 0, sizeof(*out));
    int rc = bootmgr_verify_integrity_unlocked(s);
    if (rc != 0) {
        out->denial_code = rc;
        kstrlcpy(out->reason, "ESP boot catalog corrupted; update refused", sizeof(out->reason));
        return rc;
    }

    const bootmgr_entry_t *pri = NULL;
    const bootmgr_entry_t *rec = NULL;
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (!s->entries[i].active) {
            continue;
        }
        if (s->entries[i].os_kind == BOOTMGR_OS_ZEFITE_PRIMARY) {
            pri = &s->entries[i];
        } else if (s->entries[i].os_kind == BOOTMGR_OS_ZEFITE_RECOVERY) {
            rec = &s->entries[i];
        }
    }

    if (!pri || !rec) {
        out->zefite_present = false;
        out->denial_code = -ENOENT;
        kstrlcpy(out->reason, "Zefite primary or recovery entry missing", sizeof(out->reason));
        return -ENOENT;
    }
    out->zefite_present = true;

    if (req->touches_external_entries) {
        out->preserves_external_entries = false;
        out->denial_code = -EPERM;
        kstrlcpy(out->reason, "Update forbidden from modifying unrelated OS boot entries",
                 sizeof(out->reason));
        return -EPERM;
    }
    out->preserves_external_entries = true;
    out->preserves_recovery_route = true;

    if (req->new_primary_efi_path[0] != '\0' &&
        !bootmgr_safe_text_valid(req->new_primary_efi_path, BOOTMGR_PATH_MAX)) {
        out->denial_code = -EINVAL;
        kstrlcpy(out->reason, "Invalid primary EFI path in update request", sizeof(out->reason));
        return -EINVAL;
    }
    if (req->new_recovery_efi_path[0] != '\0' &&
        !bootmgr_safe_text_valid(req->new_recovery_efi_path, BOOTMGR_PATH_MAX)) {
        out->denial_code = -EINVAL;
        kstrlcpy(out->reason, "Invalid recovery EFI path in update request", sizeof(out->reason));
        return -EINVAL;
    }

    if (!req->allow_downgrade &&
        app_contract_version_compare(&req->target_version, &pri->os_version) < 0) {
        out->denial_code = -EPERM;
        kstrlcpy(out->reason, "Version downgrade blocked without explicit override",
                 sizeof(out->reason));
        return -EPERM;
    }

    uint32_t avail = s->esp_capacity_bytes - s->esp_used_bytes;
    out->required_esp_bytes = req->esp_delta_bytes;
    out->available_esp_bytes = avail;
    if (req->esp_delta_bytes > avail || (avail - req->esp_delta_bytes) < BOOTMGR_ESP_MIN_FREE_BYTES) {
        out->sufficient_esp_space = false;
        out->denial_code = -ENOSPC;
        kstrlcpy(out->reason, "Insufficient ESP space while preserving dual-boot entries",
                 sizeof(out->reason));
        return -ENOSPC;
    }

    out->sufficient_esp_space = true;
    out->compatible = true;
    out->denial_code = 0;
    kstrlcpy(out->reason, "Update compatible with dual-boot configuration and recovery route",
             sizeof(out->reason));
    return 0;
}

int bootmgr_update_check_compat(const bootmgr_store_t *store,
                                const bootmgr_update_request_t *req,
                                bootmgr_update_compat_report_t *out_report) {
    if (!store || !req || !out_report) {
        return -EINVAL;
    }
    return bootmgr_evaluate_update_unlocked(store, req, out_report);
}

int bootmgr_update_apply_safe(bootmgr_store_t *store,
                              const bootmgr_update_request_t *req,
                              const bootmgr_txn_opts_t *opts,
                              bootmgr_txn_result_t *out_res) {
    if (!store || !req) {
        return -EINVAL;
    }

    spinlock_acquire(&store->lock);
    bootmgr_update_compat_report_t compat;
    int rc = bootmgr_evaluate_update_unlocked(store, req, &compat);
    if (rc != 0) {
        bootmgr_fill_result(out_res, 0ULL, rc, store->journal.state, false,
                            compat.preserves_external_entries,
                            compat.preserves_recovery_route,
                            compat.reason);
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_fault_point_t fp = opts ? opts->fault_point : BOOTMGR_FAULT_NONE;
    if (store->esp_readonly || fp == BOOTMGR_FAULT_READONLY_ESP) {
        bootmgr_fill_result(out_res, 0ULL, -EROFS, store->journal.state, false, true, true,
                            "Update refused: ESP is read-only");
        spinlock_release(&store->lock);
        return -EROFS;
    }

    bootmgr_begin_journal_unlocked(store, BOOTMGR_OP_UPDATE_ZEFITE);
    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTING);

    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        bootmgr_entry_t *e = &store->entries[i];
        if (!e->active || e->protected_external) {
            continue;
        }
        if (e->os_kind == BOOTMGR_OS_ZEFITE_PRIMARY) {
            e->os_version = req->target_version;
            if (req->new_primary_efi_path[0] != '\0') {
                kstrlcpy(e->efi_path, req->new_primary_efi_path, sizeof(e->efi_path));
            }
            e->esp_footprint_bytes += req->esp_delta_bytes;
        } else if (e->os_kind == BOOTMGR_OS_ZEFITE_RECOVERY) {
            e->os_version = req->target_version;
            if (req->new_recovery_efi_path[0] != '\0') {
                kstrlcpy(e->efi_path, req->new_recovery_efi_path, sizeof(e->efi_path));
            }
        }
    }

    if (fp == BOOTMGR_FAULT_MID_COMMIT || fp == BOOTMGR_FAULT_HEALTH_CHECK_FAIL) {
        int ret_err = (fp == BOOTMGR_FAULT_MID_COMMIT) ? -EIO : -EAGAIN;
        bool auto_rec = opts ? opts->auto_recover_on_failure : true;
        if (auto_rec) {
            bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
            bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        }
        bootmgr_fill_result(out_res, store->journal.txn_id, ret_err, store->journal.state,
                            auto_rec,
                            bootmgr_external_preserved_unlocked(store, &store->journal.backup),
                            bootmgr_has_recovery_route_unlocked(store),
                            "Update fault detected; dual-boot state protected");
        spinlock_release(&store->lock);
        return ret_err;
    }

    store->esp_used_bytes += req->esp_delta_bytes;
    bootmgr_seal_store_unlocked(store);

    if (!bootmgr_external_preserved_unlocked(store, &store->journal.backup) ||
        !bootmgr_has_recovery_route_unlocked(store)) {
        bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
        bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        bootmgr_fill_result(out_res, store->journal.txn_id, -EPERM, BOOTMGR_TXN_ROLLED_BACK,
                            true, true, true,
                            "Update violated dual-boot invariant; rolled back");
        spinlock_release(&store->lock);
        return -EPERM;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTED);
    bootmgr_fill_result(out_res,
                        store->journal.txn_id,
                        0,
                        BOOTMGR_TXN_COMMITTED,
                        false,
                        true,
                        true,
                        "Zefite update applied cleanly with dual-boot entries preserved");
    spinlock_release(&store->lock);
    return 0;
}
