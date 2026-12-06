#include "bootmgr_internal.h"
#include "zefite/bootmgr/bootmgr_uninstall.h"

static bool bootmgr_is_zefite_kind(bootmgr_os_kind_t k) {
    return (k == BOOTMGR_OS_ZEFITE_PRIMARY || k == BOOTMGR_OS_ZEFITE_RECOVERY);
}

static uint32_t bootmgr_find_fallback_external_id_unlocked(const bootmgr_store_t *s) {
    if (s->prior_default_entry_id != 0U) {
        const bootmgr_entry_t *pe = bootmgr_find_entry_unlocked(s, s->prior_default_entry_id);
        if (pe && !bootmgr_is_zefite_kind(pe->os_kind)) {
            return pe->entry_id;
        }
    }
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (s->entries[i].active && s->entries[i].os_kind == BOOTMGR_OS_EXISTING) {
            return s->entries[i].entry_id;
        }
    }
    return 0U;
}

int bootmgr_uninstall_preview(const bootmgr_store_t *store,
                              bootmgr_uninstall_plan_t *out_plan) {
    if (!store || !out_plan) {
        return -EINVAL;
    }
    kmemset(out_plan, 0, sizeof(*out_plan));

    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        return rc;
    }

    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        const bootmgr_entry_t *e = &store->entries[i];
        if (!e->active) {
            continue;
        }
        if (bootmgr_is_zefite_kind(e->os_kind)) {
            out_plan->zefite_present = true;
            out_plan->entries_to_remove++;
            out_plan->reclaimed_esp_bytes += e->esp_footprint_bytes;
        } else {
            out_plan->external_entries_preserved++;
            if (e->os_kind == BOOTMGR_OS_FIRMWARE_RECOVERY ||
                e->os_kind == BOOTMGR_OS_EXISTING) {
                out_plan->recovery_route_intact = true;
            }
        }
    }

    out_plan->restored_default_id = bootmgr_find_fallback_external_id_unlocked(store);
    if (!out_plan->zefite_present) {
        kstrlcpy(out_plan->summary, "Zefite boot entries not present; nothing to uninstall",
                 sizeof(out_plan->summary));
    } else {
        ksnprintf(out_plan->summary, sizeof(out_plan->summary),
                  "Remove %u Zefite entries, restore default 0x%x, preserve %u external entries",
                  out_plan->entries_to_remove,
                  out_plan->restored_default_id,
                  out_plan->external_entries_preserved);
    }
    return 0;
}

int bootmgr_uninstall_execute(bootmgr_store_t *store,
                              bool explicit_confirmed,
                              const char *confirm_token,
                              const bootmgr_txn_opts_t *opts,
                              bootmgr_txn_result_t *out_res) {
    if (!store) {
        return -EINVAL;
    }
    if (!explicit_confirmed || !confirm_token ||
        kstrcmp(confirm_token, BOOTMGR_UNINSTALL_CONFIRM_TOKEN) != 0) {
        bootmgr_fill_result(out_res, 0ULL, -EPERM, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "Uninstall refused: explicit confirmation token required");
        return -EPERM;
    }

    spinlock_acquire(&store->lock);
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        bootmgr_fill_result(out_res, 0ULL, rc, store->journal.state, false, false, false,
                            "Uninstall aborted: ESP boot catalog integrity failed");
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_fault_point_t fp = opts ? opts->fault_point : BOOTMGR_FAULT_NONE;
    if (store->esp_readonly || fp == BOOTMGR_FAULT_READONLY_ESP) {
        bootmgr_fill_result(out_res, 0ULL, -EROFS, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "Uninstall aborted: ESP is read-only");
        spinlock_release(&store->lock);
        return -EROFS;
    }

    if (bootmgr_find_by_kind(store, BOOTMGR_OS_ZEFITE_PRIMARY) == NULL &&
        bootmgr_find_by_kind(store, BOOTMGR_OS_ZEFITE_RECOVERY) == NULL) {
        bootmgr_fill_result(out_res, 0ULL, -ENOENT, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "No Zefite boot entries found to remove");
        spinlock_release(&store->lock);
        return -ENOENT;
    }

    bootmgr_begin_journal_unlocked(store, BOOTMGR_OP_REMOVE_ZEFITE);
    if (fp == BOOTMGR_FAULT_AFTER_PREPARE) {
        bool auto_rec = opts ? opts->auto_recover_on_failure : true;
        if (auto_rec) {
            bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
            bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        }
        bootmgr_fill_result(out_res, store->journal.txn_id, -EIO, store->journal.state,
                            auto_rec, true, bootmgr_has_recovery_route_unlocked(store),
                            "Uninstall interrupted after prepare");
        spinlock_release(&store->lock);
        return -EIO;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTING);

    uint32_t reclaimed = 0U;
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        bootmgr_entry_t *e = &store->entries[i];
        if (!e->active) {
            continue;
        }
        if (e->protected_external) {
            continue;
        }
        if (bootmgr_is_zefite_kind(e->os_kind)) {
            reclaimed += e->esp_footprint_bytes;
            kmemset(e, 0, sizeof(*e));
            if (store->entry_count > 0U) {
                store->entry_count--;
            }
        }
    }

    if (fp == BOOTMGR_FAULT_MID_COMMIT) {
        bool auto_rec = opts ? opts->auto_recover_on_failure : true;
        if (auto_rec) {
            bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
            bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        }
        bootmgr_fill_result(out_res, store->journal.txn_id, -EIO, store->journal.state,
                            auto_rec,
                            bootmgr_external_preserved_unlocked(store, &store->journal.backup),
                            bootmgr_has_recovery_route_unlocked(store),
                            "Uninstall interrupted mid-commit");
        spinlock_release(&store->lock);
        return -EIO;
    }

    /* Rebuild boot order keeping only active non-Zefite entries in prior order */
    uint32_t clean_order[BOOTMGR_MAX_ENTRIES];
    kmemset(clean_order, 0, sizeof(clean_order));
    uint32_t clean_count = 0U;

    for (uint32_t i = 0; i < store->prior_boot_order_count && clean_count < BOOTMGR_MAX_ENTRIES; i++) {
        uint32_t id = store->prior_boot_order[i];
        const bootmgr_entry_t *e = bootmgr_find_entry_unlocked(store, id);
        if (e && !bootmgr_is_zefite_kind(e->os_kind)) {
            clean_order[clean_count++] = id;
        }
    }
    if (clean_count == 0U) {
        for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES && clean_count < BOOTMGR_MAX_ENTRIES; i++) {
            if (store->entries[i].active) {
                clean_order[clean_count++] = store->entries[i].entry_id;
            }
        }
    }

    kmemcpy(store->boot_order, clean_order, sizeof(store->boot_order));
    store->boot_order_count = clean_count;
    store->default_entry_id = bootmgr_find_fallback_external_id_unlocked(store);

    const bootmgr_entry_t *fw_rec = NULL;
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (store->entries[i].active && store->entries[i].os_kind == BOOTMGR_OS_FIRMWARE_RECOVERY) {
            fw_rec = &store->entries[i];
            break;
        }
    }
    store->recovery_entry_id = fw_rec ? fw_rec->entry_id : 0U;
    store->esp_used_bytes = (store->esp_used_bytes >= reclaimed)
                                ? (store->esp_used_bytes - reclaimed)
                                : 0U;
    bootmgr_seal_store_unlocked(store);

    if (!bootmgr_external_preserved_unlocked(store, &store->journal.backup)) {
        bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
        bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        bootmgr_fill_result(out_res, store->journal.txn_id, -EPERM, BOOTMGR_TXN_ROLLED_BACK,
                            true, true, bootmgr_has_recovery_route_unlocked(store),
                            "External OS entry verification failed; rolled back uninstall");
        spinlock_release(&store->lock);
        return -EPERM;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTED);
    bool rec_ok = (store->recovery_entry_id != 0U) || (store->default_entry_id != 0U);
    bootmgr_fill_result(out_res,
                        store->journal.txn_id,
                        0,
                        BOOTMGR_TXN_COMMITTED,
                        false,
                        true,
                        rec_ok,
                        "Zefite uninstalled cleanly; prior OS boot path restored");
    spinlock_release(&store->lock);
    return 0;
}
