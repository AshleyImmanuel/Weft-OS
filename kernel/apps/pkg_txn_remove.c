#include "pkg_txn_internal.h"

static bool should_preserve_file(const cap_manifest_t *m,
                                 const pkg_txn_file_slot_t *file_slot,
                                 const pkg_txn_remove_options_t *opts) {
    if (opts->user_confirmed_purge) {
        return false;
    }
    for (uint16_t i = 0; i < m->file_count; i++) {
        if (kstrcmp(m->files[i].path, file_slot->path) == 0 && m->files[i].preserve_on_remove) {
            return true;
        }
    }
    if ((m->removal.behavior == CAP_REMOVAL_KEEP_USER_DATA || m->removal.prompt_user_data) &&
        m->removal.user_data_path[0] != '\0') {
        size_t prefix_len = kstrlen(m->removal.user_data_path);
        if (kstrncmp(file_slot->path, m->removal.user_data_path, prefix_len) == 0 &&
            (file_slot->path[prefix_len] == '\0' || file_slot->path[prefix_len] == '/')) {
            return true;
        }
    }
    return false;
}

static void deactivate_installed_cap(pkg_resolver_universe_t *u, const char *cap_id) {
    for (size_t i = 0; i < u->installed_count; i++) {
        if (u->installed[i].active && kstrcmp(u->installed[i].manifest.cap_id, cap_id) == 0) {
            u->installed[i].active = false;
            return;
        }
    }
}

static void stop_owned_services(pkg_txn_store_t *store,
                                const cap_manifest_t *m,
                                uint32_t *out_stopped) {
    for (uint16_t s = 0; s < m->service_count; s++) {
        pkg_txn_service_slot_t *slot = pkg_txn_find_service_slot_mut(store->services,
                                                                     PKG_TXN_MAX_SERVICES,
                                                                     m->services[s].service_name);
        if (slot && kstrcmp(slot->owner_cap_id, m->cap_id) == 0) {
            kmemset(slot, 0, sizeof(*slot));
            (*out_stopped)++;
        }
    }
}

int pkg_txn_apply_remove(pkg_txn_store_t *store,
                         const char *target_cap_id,
                         const pkg_txn_remove_options_t *opts,
                         pkg_txn_result_t *out_result) {
    if (!store || !target_cap_id || !out_result) {
        return -EINVAL;
    }
    kmemset(out_result, 0, sizeof(*out_result));

    pkg_txn_remove_options_t local_opts;
    kmemset(&local_opts, 0, sizeof(local_opts));
    if (opts) {
        local_opts = *opts;
    } else {
        local_opts.prune_unused_deps = true;
        local_opts.auto_recover_on_failure = true;
    }

    uint64_t lock_flags = spinlock_irqsave(&store->lock);

    if (store->journal.state != PKG_TXN_IDLE &&
        store->journal.state != PKG_TXN_COMMITTED &&
        store->journal.state != PKG_TXN_ROLLED_BACK) {
        spinlock_irqrestore(&store->lock, lock_flags);
        cap_manifest_fail_validation(&out_result->diag, -EBUSY, "journal.state",
                                     "unrecovered transaction journal present");
        out_result->status_code = -EBUSY;
        out_result->final_state = store->journal.state;
        return -EBUSY;
    }

    /* 1. Pre-flight resolution & preview */
    pkg_resolution_plan_t plan;
    int rc = pkg_resolver_plan_remove(&store->universe, target_cap_id,
                                      local_opts.cascade, local_opts.prune_unused_deps, &plan);
    if (rc != 0) {
        spinlock_irqrestore(&store->lock, lock_flags);
        cap_manifest_fail_validation(&out_result->diag, rc, plan.conflict_cap_id, plan.detail);
        out_result->status_code = rc;
        out_result->final_state = store->journal.state;
        return rc;
    }

    pkg_transaction_preview_t preview;
    rc = pkg_preview_remove(&store->universe, target_cap_id, local_opts.cascade,
                            local_opts.prune_unused_deps, local_opts.budget, &preview);
    if (rc != 0) {
        spinlock_irqrestore(&store->lock, lock_flags);
        cap_manifest_fail_validation(&out_result->diag, rc, preview.conflict_cap_id, preview.detail);
        out_result->status_code = rc;
        out_result->final_state = store->journal.state;
        return rc;
    }

    /* 2. Prepare write-ahead journal & full pre-removal snapshot */
    kmemset(&store->journal, 0, sizeof(store->journal));
    store->journal.txn_id = store->next_txn_id++;
    out_result->txn_id = store->journal.txn_id;
    store->journal.operation = PKG_OP_REMOVE;
    kstrlcpy(store->journal.target_cap_id, target_cap_id, sizeof(store->journal.target_cap_id));
    store->journal.backup_universe = store->universe;
    kmemcpy(store->journal.backup_services, store->services, sizeof(store->services));
    store->journal.has_backup_universe = true;
    pkg_txn_seal_journal(&store->journal, PKG_TXN_PREPARED);

    if (local_opts.fault_point == PKG_FAULT_AFTER_PREPARE ||
        local_opts.fault_point == PKG_FAULT_CANCEL_REQUESTED) {
        rc = pkg_txn_abort_or_rollback(store, out_result, -EINTR, local_opts.auto_recover_on_failure,
                                       "txn.remove.prepare", "removal interrupted after prepare");
        spinlock_irqrestore(&store->lock, lock_flags);
        return rc;
    }

    /* 3. Snapshot all files owned by packages slated for removal before deleting */
    pkg_txn_seal_journal(&store->journal, PKG_TXN_STAGING);
    for (size_t i = 0; i < plan.step_count; i++) {
        const pkg_plan_step_t *st = &plan.steps[i];
        if (st->action == PKG_ACTION_KEEP_SHARED) {
            out_result->preserved_shared_packages++;
            continue;
        }
        if (st->action != PKG_ACTION_REMOVE) {
            continue;
        }
        const pkg_installed_cap_t *inst = pkg_resolver_find_installed(&store->universe, st->cap_id);
        if (!inst) {
            continue;
        }
        for (size_t f = 0; f < PKG_TXN_MAX_FILES; f++) {
            const pkg_txn_file_slot_t *live = &store->live_files[f];
            if (!live->active || kstrcmp(live->owner_cap_id, st->cap_id) != 0) {
                continue;
            }
            rc = pkg_txn_snapshot_backup_file_if_exists(store, live->path);
            if (rc != 0) {
                rc = pkg_txn_abort_or_rollback(store, out_result, rc, true,
                                               "txn.remove.backup", "backup table full");
                spinlock_irqrestore(&store->lock, lock_flags);
                return rc;
            }
        }
    }

    /* 4. Commit removals (stop owned services, remove owned files, update universe) */
    pkg_txn_seal_journal(&store->journal, PKG_TXN_COMMITTING);
    for (size_t i = 0; i < plan.step_count; i++) {
        const pkg_plan_step_t *st = &plan.steps[i];
        if (st->action != PKG_ACTION_REMOVE) {
            continue;
        }
        const pkg_installed_cap_t *inst = pkg_resolver_find_installed(&store->universe, st->cap_id);
        if (!inst) {
            continue;
        }
        cap_manifest_t removed_manifest = inst->manifest;

        stop_owned_services(store, &removed_manifest, &out_result->services_stopped);

        for (size_t f = 0; f < PKG_TXN_MAX_FILES; f++) {
            pkg_txn_file_slot_t *live = &store->live_files[f];
            if (!live->active || kstrcmp(live->owner_cap_id, st->cap_id) != 0) {
                continue;
            }
            if (should_preserve_file(&removed_manifest, live, &local_opts)) {
                /* Transfer ownership of preserved user data to user-retained pool by keeping file?
                 * Wait: pkg_txn_verify_consistency checks live_files owner is installed!
                 * If user-data file is preserved after package removal, mark owner as preserved_data
                 * or re-bind only if cap_id still active; actually keep a clear rule:
                 * preserved user-data files are counted and cleared from package ownership if retained,
                 * or moved out of active package files. Here clear owner_cap_id to "" so consistency
                 * check distinguishes preserved user data from orphaned package binaries! */
                live->owner_cap_id[0] = '\0';
                out_result->files_preserved++;
            } else {
                kmemset(live, 0, sizeof(*live));
                out_result->files_removed++;
            }
        }

        deactivate_installed_cap(&store->universe, st->cap_id);
        out_result->removed_packages++;
        store->journal.committed_steps++;
        pkg_txn_seal_journal(&store->journal, PKG_TXN_COMMITTING);

        if (local_opts.fault_point == PKG_FAULT_MID_COMMIT) {
            rc = pkg_txn_abort_or_rollback(store, out_result, -EIO, local_opts.auto_recover_on_failure,
                                           "txn.remove.commit", "simulated power loss mid-removal");
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }
    }

    /* 5. Finalize journal */
    kmemset(store->journal.staged_files, 0, sizeof(store->journal.staged_files));
    kmemset(store->journal.backup_files, 0, sizeof(store->journal.backup_files));
    store->journal.staged_file_count = 0;
    store->journal.backup_file_count = 0;
    store->journal.has_backup_universe = false;
    pkg_txn_seal_journal(&store->journal, PKG_TXN_COMMITTED);

    out_result->status_code = 0;
    out_result->final_state = PKG_TXN_COMMITTED;
    spinlock_irqrestore(&store->lock, lock_flags);
    return 0;
}
