#include "bootmgr_internal.h"

static uint32_t bootmgr_alloc_entry_id_unlocked(const bootmgr_store_t *s) {
    uint32_t candidate = 0x100U;
    for (uint32_t step = 0; step < BOOTMGR_MAX_ENTRIES + 8U; step++) {
        if (bootmgr_find_entry_unlocked(s, candidate) == NULL) {
            return candidate;
        }
        candidate++;
    }
    return 0U;
}

static int bootmgr_alloc_slot_unlocked(bootmgr_store_t *s) {
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (!s->entries[i].active) {
            return (int)i;
        }
    }
    return -ENOSPC;
}

static int bootmgr_abort_or_leave_journal(bootmgr_store_t *s,
                                          int err_code,
                                          const bootmgr_txn_opts_t *opts,
                                          bootmgr_txn_result_t *out_res,
                                          const char *fail_msg) {
    uint64_t tid = s->journal.txn_id;
    bool auto_rec = opts ? opts->auto_recover_on_failure : true;
    if (auto_rec && s->journal.has_backup) {
        bootmgr_restore_snapshot_unlocked(s, &s->journal.backup);
        bootmgr_seal_journal_unlocked(&s->journal, BOOTMGR_TXN_ROLLED_BACK);
        bootmgr_fill_result(out_res,
                            tid,
                            err_code,
                            BOOTMGR_TXN_ROLLED_BACK,
                            true,
                            true,
                            bootmgr_has_recovery_route_unlocked(s),
                            fail_msg);
    } else {
        bootmgr_fill_result(out_res,
                            tid,
                            err_code,
                            s->journal.state,
                            false,
                            bootmgr_external_preserved_unlocked(s, &s->journal.backup),
                            bootmgr_has_recovery_route_unlocked(s),
                            fail_msg);
    }
    return err_code;
}

int bootmgr_store_init(bootmgr_store_t *store,
                       uint32_t esp_capacity_bytes,
                       uint32_t esp_used_bytes) {
    if (!store || esp_capacity_bytes == 0U || esp_used_bytes > esp_capacity_bytes) {
        return -EINVAL;
    }
    kmemset(store, 0, sizeof(*store));
    store->magic = BOOTMGR_STORE_MAGIC;
    store->schema_version = BOOTMGR_SCHEMA_VERSION;
    store->esp_mounted = true;
    store->esp_readonly = false;
    store->esp_capacity_bytes = esp_capacity_bytes;
    store->esp_used_bytes = esp_used_bytes;
    store->next_txn_id = 1ULL;
    spinlock_init(&store->lock);
    bootmgr_seal_store_unlocked(store);
    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_IDLE);
    return 0;
}

int bootmgr_store_set_esp_readonly(bootmgr_store_t *store, bool readonly) {
    if (!store) {
        return -EINVAL;
    }
    spinlock_acquire(&store->lock);
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc == 0) {
        store->esp_readonly = readonly;
        bootmgr_seal_store_unlocked(store);
    }
    spinlock_release(&store->lock);
    return rc;
}

int bootmgr_store_register_existing(bootmgr_store_t *store,
                                    uint32_t entry_id,
                                    bootmgr_os_kind_t os_kind,
                                    const char *label,
                                    const char *efi_path,
                                    const char *part_uuid,
                                    bool make_default) {
    if (!store || entry_id == 0U) {
        return -EINVAL;
    }
    if (os_kind != BOOTMGR_OS_EXISTING && os_kind != BOOTMGR_OS_FIRMWARE_RECOVERY) {
        return -EINVAL;
    }
    if (!bootmgr_safe_text_valid(label, BOOTMGR_LABEL_MAX) ||
        !bootmgr_safe_text_valid(efi_path, BOOTMGR_PATH_MAX) ||
        !bootmgr_safe_text_valid(part_uuid, BOOTMGR_UUID_MAX)) {
        return -EINVAL;
    }

    spinlock_acquire(&store->lock);
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        spinlock_release(&store->lock);
        return rc;
    }
    if (bootmgr_find_entry_unlocked(store, entry_id) != NULL) {
        spinlock_release(&store->lock);
        return -EEXIST;
    }
    int slot = bootmgr_alloc_slot_unlocked(store);
    if (slot < 0) {
        spinlock_release(&store->lock);
        return slot;
    }

    bootmgr_entry_t *e = &store->entries[slot];
    kmemset(e, 0, sizeof(*e));
    e->active = true;
    e->protected_external = true;
    e->entry_id = entry_id;
    e->os_kind = os_kind;
    kstrlcpy(e->label, label, sizeof(e->label));
    kstrlcpy(e->efi_path, efi_path, sizeof(e->efi_path));
    kstrlcpy(e->partition_uuid, part_uuid, sizeof(e->partition_uuid));
    e->esp_footprint_bytes = BOOTMGR_ESP_ENTRY_COST_BYTES;

    store->entry_count++;
    if (store->boot_order_count < BOOTMGR_MAX_ENTRIES) {
        store->boot_order[store->boot_order_count++] = entry_id;
    }
    if (make_default || store->default_entry_id == 0U) {
        store->default_entry_id = entry_id;
        store->prior_default_entry_id = entry_id;
    }
    if (os_kind == BOOTMGR_OS_FIRMWARE_RECOVERY) {
        store->recovery_entry_id = entry_id;
    }

    kmemcpy(store->prior_boot_order, store->boot_order, sizeof(store->prior_boot_order));
    store->prior_boot_order_count = store->boot_order_count;
    bootmgr_seal_store_unlocked(store);
    spinlock_release(&store->lock);
    return 0;
}

int bootmgr_store_verify_integrity(const bootmgr_store_t *store) {
    if (!store) {
        return -EINVAL;
    }
    return bootmgr_verify_integrity_unlocked(store);
}

const bootmgr_entry_t *bootmgr_find_entry(const bootmgr_store_t *store, uint32_t entry_id) {
    if (!store) {
        return NULL;
    }
    return bootmgr_find_entry_unlocked(store, entry_id);
}

const bootmgr_entry_t *bootmgr_find_by_kind(const bootmgr_store_t *store,
                                            bootmgr_os_kind_t os_kind) {
    if (!store) {
        return NULL;
    }
    for (uint32_t i = 0; i < BOOTMGR_MAX_ENTRIES; i++) {
        if (store->entries[i].active && store->entries[i].os_kind == os_kind) {
            return &store->entries[i];
        }
    }
    return NULL;
}

int bootmgr_capture_snapshot(const bootmgr_store_t *store,
                             bootmgr_snapshot_t *out_snap) {
    if (!store || !out_snap) {
        return -EINVAL;
    }
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        return rc;
    }
    bootmgr_capture_snapshot_unlocked(store, out_snap);
    return 0;
}

int bootmgr_verify_external_preserved(const bootmgr_store_t *store,
                                      const bootmgr_snapshot_t *baseline) {
    if (!store || !baseline) {
        return -EINVAL;
    }
    return bootmgr_external_preserved_unlocked(store, baseline) ? 0 : -EPERM;
}

int bootmgr_add_zefite_entries(bootmgr_store_t *store,
                               const char *primary_label,
                               const char *primary_efi_path,
                               const char *recovery_label,
                               const char *recovery_efi_path,
                               const char *zefite_part_uuid,
                               const app_contract_version_t *os_ver,
                               bool set_zefite_first,
                               const bootmgr_txn_opts_t *opts,
                               bootmgr_txn_result_t *out_res) {
    if (!store || !os_ver) {
        return -EINVAL;
    }
    const char *p_label = primary_label ? primary_label : BOOTMGR_DEFAULT_PRIMARY_LABEL;
    const char *p_efi = primary_efi_path ? primary_efi_path : BOOTMGR_DEFAULT_PRIMARY_EFI;
    const char *r_label = recovery_label ? recovery_label : BOOTMGR_DEFAULT_RECOVERY_LABEL;
    const char *r_efi = recovery_efi_path ? recovery_efi_path : BOOTMGR_DEFAULT_RECOVERY_EFI;

    if (!bootmgr_safe_text_valid(p_label, BOOTMGR_LABEL_MAX) ||
        !bootmgr_safe_text_valid(p_efi, BOOTMGR_PATH_MAX) ||
        !bootmgr_safe_text_valid(r_label, BOOTMGR_LABEL_MAX) ||
        !bootmgr_safe_text_valid(r_efi, BOOTMGR_PATH_MAX) ||
        !bootmgr_safe_text_valid(zefite_part_uuid, BOOTMGR_UUID_MAX)) {
        return -EINVAL;
    }

    spinlock_acquire(&store->lock);
    int rc = bootmgr_verify_integrity_unlocked(store);
    if (rc != 0) {
        bootmgr_fill_result(out_res, 0ULL, rc, store->journal.state, false, false, false,
                            "ESP boot catalog corrupted; refusing mutation");
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_fault_point_t fp = opts ? opts->fault_point : BOOTMGR_FAULT_NONE;
    if (store->esp_readonly || fp == BOOTMGR_FAULT_READONLY_ESP) {
        bootmgr_fill_result(out_res, 0ULL, -EROFS, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "ESP is read-only; boot entry mutation blocked");
        spinlock_release(&store->lock);
        return -EROFS;
    }

    if (bootmgr_find_by_kind(store, BOOTMGR_OS_ZEFITE_PRIMARY) != NULL) {
        bootmgr_fill_result(out_res, 0ULL, -EEXIST, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "Zefite boot entry already registered");
        spinlock_release(&store->lock);
        return -EEXIST;
    }

    if (store->entry_count + 2U > BOOTMGR_MAX_ENTRIES ||
        store->boot_order_count + 2U > BOOTMGR_MAX_ENTRIES) {
        bootmgr_fill_result(out_res, 0ULL, -ENOSPC, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "Boot entry table full");
        spinlock_release(&store->lock);
        return -ENOSPC;
    }

    uint32_t needed_bytes = BOOTMGR_ESP_ENTRY_COST_BYTES * 2U;
    uint32_t reserve_bytes = (opts && opts->reserved_esp_bytes > 0U)
                                 ? opts->reserved_esp_bytes
                                 : BOOTMGR_ESP_MIN_FREE_BYTES;
    if (store->esp_used_bytes > store->esp_capacity_bytes ||
        needed_bytes > (store->esp_capacity_bytes - store->esp_used_bytes) ||
        (store->esp_capacity_bytes - store->esp_used_bytes - needed_bytes) < reserve_bytes) {
        bootmgr_fill_result(out_res, 0ULL, -ENOSPC, store->journal.state, false, true,
                            bootmgr_has_recovery_route_unlocked(store),
                            "Insufficient ESP free space for Zefite boot + recovery entries");
        spinlock_release(&store->lock);
        return -ENOSPC;
    }

    bootmgr_begin_journal_unlocked(store, BOOTMGR_OP_ADD_ZEFITE);
    if (fp == BOOTMGR_FAULT_AFTER_PREPARE) {
        rc = bootmgr_abort_or_leave_journal(store, -EIO, opts, out_res,
                                            "Interrupted after journal prepare");
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_STAGING);
    if (fp == BOOTMGR_FAULT_MID_STAGING) {
        rc = bootmgr_abort_or_leave_journal(store, -EIO, opts, out_res,
                                            "Interrupted during ESP staging");
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTING);

    store->prior_default_entry_id = store->default_entry_id;
    kmemcpy(store->prior_boot_order, store->boot_order, sizeof(store->prior_boot_order));
    store->prior_boot_order_count = store->boot_order_count;

    int slot_pri = bootmgr_alloc_slot_unlocked(store);
    if (slot_pri < 0) {
        rc = bootmgr_abort_or_leave_journal(store, slot_pri, opts, out_res,
                                            "Primary slot allocation failed");
        spinlock_release(&store->lock);
        return rc;
    }
    uint32_t pri_id = bootmgr_alloc_entry_id_unlocked(store);
    bootmgr_entry_t *ep = &store->entries[slot_pri];
    kmemset(ep, 0, sizeof(*ep));
    ep->active = true;
    ep->protected_external = false;
    ep->entry_id = pri_id;
    ep->os_kind = BOOTMGR_OS_ZEFITE_PRIMARY;
    kstrlcpy(ep->label, p_label, sizeof(ep->label));
    kstrlcpy(ep->efi_path, p_efi, sizeof(ep->efi_path));
    kstrlcpy(ep->partition_uuid, zefite_part_uuid, sizeof(ep->partition_uuid));
    ep->os_version = *os_ver;
    ep->esp_footprint_bytes = BOOTMGR_ESP_ENTRY_COST_BYTES;
    store->entry_count++;

    int slot_rec = bootmgr_alloc_slot_unlocked(store);
    if (slot_rec < 0) {
        rc = bootmgr_abort_or_leave_journal(store, slot_rec, opts, out_res,
                                            "Recovery slot allocation failed");
        spinlock_release(&store->lock);
        return rc;
    }
    uint32_t rec_id = bootmgr_alloc_entry_id_unlocked(store);
    bootmgr_entry_t *er = &store->entries[slot_rec];
    kmemset(er, 0, sizeof(*er));
    er->active = true;
    er->protected_external = false;
    er->entry_id = rec_id;
    er->os_kind = BOOTMGR_OS_ZEFITE_RECOVERY;
    kstrlcpy(er->label, r_label, sizeof(er->label));
    kstrlcpy(er->efi_path, r_efi, sizeof(er->efi_path));
    kstrlcpy(er->partition_uuid, zefite_part_uuid, sizeof(er->partition_uuid));
    er->os_version = *os_ver;
    er->esp_footprint_bytes = BOOTMGR_ESP_ENTRY_COST_BYTES;
    store->entry_count++;

    if (fp == BOOTMGR_FAULT_MID_COMMIT) {
        rc = bootmgr_abort_or_leave_journal(store, -EIO, opts, out_res,
                                            "Simulated power loss mid-commit");
        spinlock_release(&store->lock);
        return rc;
    }

    if (fp == BOOTMGR_FAULT_CORRUPT_ESP) {
        store->catalog_sha256[0] ^= 0xFFU;
        rc = bootmgr_abort_or_leave_journal(store, -EILSEQ, opts, out_res,
                                            "ESP checksum mismatch during commit");
        spinlock_release(&store->lock);
        return rc;
    }

    if (set_zefite_first) {
        uint32_t new_order[BOOTMGR_MAX_ENTRIES];
        kmemset(new_order, 0, sizeof(new_order));
        uint32_t idx = 0;
        new_order[idx++] = pri_id;
        for (uint32_t i = 0; i < store->boot_order_count && idx < BOOTMGR_MAX_ENTRIES; i++) {
            new_order[idx++] = store->boot_order[i];
        }
        if (idx < BOOTMGR_MAX_ENTRIES) {
            new_order[idx++] = rec_id;
        }
        kmemcpy(store->boot_order, new_order, sizeof(store->boot_order));
        store->boot_order_count = idx;
        store->default_entry_id = pri_id;
    } else {
        store->boot_order[store->boot_order_count++] = pri_id;
        store->boot_order[store->boot_order_count++] = rec_id;
    }

    if (store->recovery_entry_id == 0U) {
        store->recovery_entry_id = rec_id;
    }
    store->esp_used_bytes += needed_bytes;
    bootmgr_seal_store_unlocked(store);

    if (!bootmgr_external_preserved_unlocked(store, &store->journal.backup) ||
        !bootmgr_has_recovery_route_unlocked(store) ||
        fp == BOOTMGR_FAULT_HEALTH_CHECK_FAIL) {
        rc = bootmgr_abort_or_leave_journal(store, -EPERM, opts, out_res,
                                            "Post-commit boot invariant check failed");
        spinlock_release(&store->lock);
        return rc;
    }

    bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_COMMITTED);
    bootmgr_fill_result(out_res,
                        store->journal.txn_id,
                        0,
                        BOOTMGR_TXN_COMMITTED,
                        false,
                        true,
                        true,
                        "Zefite boot and recovery entries added preserving existing OS");
    spinlock_release(&store->lock);
    return 0;
}

int bootmgr_recover_on_boot(bootmgr_store_t *store, bootmgr_txn_result_t *out_res) {
    if (!store) {
        return -EINVAL;
    }
    spinlock_acquire(&store->lock);
    if (store->journal.magic != BOOTMGR_JOURNAL_MAGIC) {
        bootmgr_fill_result(out_res, 0ULL, -EBADMSG, BOOTMGR_TXN_IDLE, false, false, false,
                            "Bootmgr journal magic invalid");
        spinlock_release(&store->lock);
        return -EBADMSG;
    }

    uint8_t jdig[SHA256_DIGEST_SIZE];
    bootmgr_compute_journal_digest(&store->journal, jdig);
    if (kmemcmp(jdig, store->journal.journal_sha256, SHA256_DIGEST_SIZE) != 0) {
        bootmgr_fill_result(out_res, store->journal.txn_id, -EILSEQ, store->journal.state,
                            false, false, false, "Bootmgr journal digest corrupted");
        spinlock_release(&store->lock);
        return -EILSEQ;
    }

    if (store->journal.state == BOOTMGR_TXN_PREPARED ||
        store->journal.state == BOOTMGR_TXN_STAGING ||
        store->journal.state == BOOTMGR_TXN_COMMITTING) {
        if (!store->journal.has_backup) {
            bootmgr_fill_result(out_res, store->journal.txn_id, -EIO, store->journal.state,
                                false, false, false, "Missing backup snapshot for rollback");
            spinlock_release(&store->lock);
            return -EIO;
        }
        bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
        bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        bootmgr_fill_result(out_res,
                            store->journal.txn_id,
                            0,
                            BOOTMGR_TXN_ROLLED_BACK,
                            true,
                            bootmgr_external_preserved_unlocked(store, &store->journal.backup),
                            bootmgr_has_recovery_route_unlocked(store),
                            "Rolled back interrupted bootmgr transaction");
        spinlock_release(&store->lock);
        return 0;
    }

    int irc = bootmgr_verify_integrity_unlocked(store);
    if (irc != 0 && store->journal.has_backup) {
        bootmgr_restore_snapshot_unlocked(store, &store->journal.backup);
        bootmgr_seal_journal_unlocked(&store->journal, BOOTMGR_TXN_ROLLED_BACK);
        bootmgr_fill_result(out_res, store->journal.txn_id, 0, BOOTMGR_TXN_ROLLED_BACK,
                            true, true, bootmgr_has_recovery_route_unlocked(store),
                            "Repaired corrupted ESP catalog from backup snapshot");
        spinlock_release(&store->lock);
        return 0;
    }

    bootmgr_fill_result(out_res, store->journal.txn_id, irc, store->journal.state,
                        false, true, bootmgr_has_recovery_route_unlocked(store),
                        irc == 0 ? "Bootmgr store clean; no recovery needed" : "ESP store integrity error");
    spinlock_release(&store->lock);
    return irc;
}
