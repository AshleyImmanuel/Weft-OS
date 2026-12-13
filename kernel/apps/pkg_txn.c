#include "pkg_txn_internal.h"

/* --------------------------------------------------------------------------
 * Internal Lookup, Journal Sealing & Rollback Helpers
 * -------------------------------------------------------------------------- */

static void compute_journal_digest(const pkg_txn_journal_t *j,
                                   uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    size_t prefix_len = (size_t)((const uint8_t *)&j->journal_sha256 - (const uint8_t *)j);
    sha256_update(&ctx, j, prefix_len);
    sha256_final(&ctx, out_sha256);
}

void pkg_txn_seal_journal(pkg_txn_journal_t *j, pkg_txn_state_t new_state) {
    j->magic = PKG_TXN_JOURNAL_MAGIC;
    j->state = new_state;
    compute_journal_digest(j, j->journal_sha256);
}

static const pkg_archive_bundle_t *find_bundle(const pkg_archive_bundle_t *bundles,
                                               size_t count,
                                               const char *cap_id,
                                               const app_contract_version_t *ver) {
    for (size_t i = 0; i < count; i++) {
        if (kstrcmp(bundles[i].manifest.cap_id, cap_id) == 0 &&
            app_contract_version_compare(&bundles[i].manifest.version, ver) == 0) {
            return &bundles[i];
        }
    }
    return NULL;
}

static const pkg_archive_file_blob_t *find_blob_in_bundle(const pkg_archive_bundle_t *b,
                                                           const char *path) {
    for (uint16_t i = 0; i < b->file_count; i++) {
        if (kstrcmp(b->files[i].path, path) == 0) {
            return &b->files[i];
        }
    }
    return NULL;
}

pkg_txn_file_slot_t *pkg_txn_find_file_slot_mut(pkg_txn_file_slot_t *slots,
                                                size_t cap,
                                                const char *path) {
    for (size_t i = 0; i < cap; i++) {
        if (slots[i].active && kstrcmp(slots[i].path, path) == 0) {
            return &slots[i];
        }
    }
    return NULL;
}

static pkg_txn_file_slot_t *alloc_file_slot(pkg_txn_file_slot_t *slots, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        if (!slots[i].active) {
            return &slots[i];
        }
    }
    return NULL;
}

pkg_txn_service_slot_t *pkg_txn_find_service_slot_mut(pkg_txn_service_slot_t *slots,
                                                      size_t cap,
                                                      const char *svc_name) {
    for (size_t i = 0; i < cap; i++) {
        if (slots[i].active && kstrcmp(slots[i].service_name, svc_name) == 0) {
            return &slots[i];
        }
    }
    return NULL;
}

int pkg_txn_snapshot_backup_file_if_exists(pkg_txn_store_t *store, const char *path) {
    if (pkg_txn_find_file_slot_mut(store->journal.backup_files, PKG_TXN_MAX_FILES, path) != NULL) {
        return 0; /* Already backed up in this transaction */
    }
    const pkg_txn_file_slot_t *existing = pkg_txn_find_file_slot_mut(store->live_files, PKG_TXN_MAX_FILES, path);
    if (!existing) {
        return 0; /* Fresh file: rollback simply deletes any staged/committed copy */
    }
    pkg_txn_file_slot_t *bk = alloc_file_slot(store->journal.backup_files, PKG_TXN_MAX_FILES);
    if (!bk) {
        return -ENOSPC;
    }
    *bk = *existing;
    store->journal.backup_file_count++;
    return 0;
}

void pkg_txn_rollback_journal_locked(pkg_txn_store_t *store) {
    pkg_txn_journal_t *j = &store->journal;

    /* 1. Restore pre-transaction universe and services if snapshot was taken */
    if (j->has_backup_universe) {
        store->universe = j->backup_universe;
        kmemcpy(store->services, j->backup_services, sizeof(store->services));
    }

    /* 2. Remove any newly committed files belonging to staged paths */
    for (size_t i = 0; i < PKG_TXN_MAX_FILES; i++) {
        if (!j->staged_files[i].active) {
            continue;
        }
        pkg_txn_file_slot_t *live = pkg_txn_find_file_slot_mut(store->live_files,
                                                               PKG_TXN_MAX_FILES,
                                                               j->staged_files[i].path);
        if (live) {
            kmemset(live, 0, sizeof(*live));
        }
    }

    /* 3. Restore backed-up pre-transaction files (upgrades/overwrites/removals) */
    for (size_t i = 0; i < PKG_TXN_MAX_FILES; i++) {
        if (!j->backup_files[i].active) {
            continue;
        }
        pkg_txn_file_slot_t *live = pkg_txn_find_file_slot_mut(store->live_files,
                                                               PKG_TXN_MAX_FILES,
                                                               j->backup_files[i].path);
        if (!live) {
            live = alloc_file_slot(store->live_files, PKG_TXN_MAX_FILES);
        }
        if (live) {
            *live = j->backup_files[i];
        }
    }

    /* 4. Clear transient staging and backup buffers, mark ROLLED_BACK */
    kmemset(j->staged_files, 0, sizeof(j->staged_files));
    kmemset(j->backup_files, 0, sizeof(j->backup_files));
    j->staged_file_count = 0;
    j->backup_file_count = 0;
    j->has_backup_universe = false;
    pkg_txn_seal_journal(j, PKG_TXN_ROLLED_BACK);
}

/* --------------------------------------------------------------------------
 * Store Lifecycle & Inspection
 * -------------------------------------------------------------------------- */

int pkg_txn_store_init(pkg_txn_store_t *store,
                       cap_manifest_arch_t host_arch,
                       const app_contract_version_t *host_os_ver) {
    if (!store || !host_os_ver) {
        return -EINVAL;
    }
    kmemset(store, 0, sizeof(*store));
    spinlock_init(&store->lock);
    store->next_txn_id = 1;
    store->journal.magic = PKG_TXN_JOURNAL_MAGIC;
    store->journal.state = PKG_TXN_IDLE;
    return pkg_resolver_universe_init(&store->universe, host_arch, host_os_ver);
}

const pkg_txn_file_slot_t *pkg_txn_find_live_file(const pkg_txn_store_t *store,
                                                   const char *path) {
    if (!store || !path) {
        return NULL;
    }
    return pkg_txn_find_file_slot_mut((pkg_txn_file_slot_t *)(uintptr_t)store->live_files,
                                      PKG_TXN_MAX_FILES, path);
}

const pkg_txn_service_slot_t *pkg_txn_find_service(const pkg_txn_store_t *store,
                                                   const char *service_name) {
    if (!store || !service_name) {
        return NULL;
    }
    return pkg_txn_find_service_slot_mut((pkg_txn_service_slot_t *)(uintptr_t)store->services,
                                         PKG_TXN_MAX_SERVICES,
                                         service_name);
}

/* --------------------------------------------------------------------------
 * Staging, Commit & Recovery Execution
 * -------------------------------------------------------------------------- */

static int stage_single_bundle(pkg_txn_store_t *store,
                               const pkg_trust_store_t *trust_store,
                               const pkg_archive_bundle_t *bundle,
                               uint64_t current_epoch,
                               cap_manifest_validation_result_t *diag) {
    int rc = pkg_sig_verify_manifest(trust_store, &bundle->manifest, current_epoch, diag);
    if (rc != 0) {
        return rc;
    }

    for (uint16_t f = 0; f < bundle->manifest.file_count; f++) {
        const cap_owned_file_t *meta_file = &bundle->manifest.files[f];
        const pkg_archive_file_blob_t *blob = find_blob_in_bundle(bundle, meta_file->path);
        if (!blob) {
            return cap_manifest_fail_validation(diag, -ENOENT, "bundle.file",
                                                "archive bundle missing declared file payload");
        }
        if (blob->size > PKG_TXN_MAX_FILE_SIZE) {
            return cap_manifest_fail_validation(diag, -EFBIG, "bundle.file.size",
                                                "file payload exceeds transaction slot bound");
        }
        rc = pkg_sig_verify_file_payload(meta_file, blob->data, blob->size);
        if (rc != 0) {
            return cap_manifest_fail_validation(diag, rc, "bundle.file.sha256",
                                                "file payload failed SHA-256 verification");
        }

        rc = pkg_txn_snapshot_backup_file_if_exists(store, meta_file->path);
        if (rc != 0) {
            return cap_manifest_fail_validation(diag, rc, "journal.backup", "backup table full");
        }

        pkg_txn_file_slot_t *stg = alloc_file_slot(store->journal.staged_files, PKG_TXN_MAX_FILES);
        if (!stg) {
            return cap_manifest_fail_validation(diag, -ENOSPC, "journal.staging", "staging table full");
        }
        kmemset(stg, 0, sizeof(*stg));
        stg->active = true;
        kstrlcpy(stg->owner_cap_id, bundle->manifest.cap_id, sizeof(stg->owner_cap_id));
        kstrlcpy(stg->path, meta_file->path, sizeof(stg->path));
        stg->mode = meta_file->mode;
        kmemcpy(stg->sha256, meta_file->sha256, SHA256_DIGEST_SIZE);
        stg->size = blob->size;
        if (blob->size > 0) {
            kmemcpy(stg->data, blob->data, blob->size);
        }
        store->journal.staged_file_count++;
    }

    return 0;
}

static int apply_universe_manifest(pkg_resolver_universe_t *u,
                                   const cap_manifest_t *m,
                                   bool explicit_req) {
    for (size_t i = 0; i < u->installed_count; i++) {
        if (u->installed[i].active && kstrcmp(u->installed[i].manifest.cap_id, m->cap_id) == 0) {
            u->installed[i].manifest = *m;
            if (explicit_req) {
                u->installed[i].explicitly_installed = true;
            }
            return 0;
        }
    }
    return pkg_resolver_add_installed(u, m, explicit_req);
}

static int commit_staged_files_for_cap(pkg_txn_store_t *store,
                                       const char *cap_id,
                                       uint32_t *out_files) {
    for (size_t i = 0; i < PKG_TXN_MAX_FILES; i++) {
        const pkg_txn_file_slot_t *stg = &store->journal.staged_files[i];
        if (!stg->active || kstrcmp(stg->owner_cap_id, cap_id) != 0) {
            continue;
        }
        pkg_txn_file_slot_t *live = pkg_txn_find_file_slot_mut(store->live_files, PKG_TXN_MAX_FILES, stg->path);
        if (!live) {
            live = alloc_file_slot(store->live_files, PKG_TXN_MAX_FILES);
        }
        if (!live) {
            return -ENOSPC;
        }
        *live = *stg;
        (*out_files)++;
    }
    return 0;
}

static int register_services_for_manifest(pkg_txn_store_t *store,
                                          const cap_manifest_t *m,
                                          uint32_t *out_services) {
    for (uint16_t s = 0; s < m->service_count; s++) {
        const cap_service_entry_t *svc = &m->services[s];
        pkg_txn_service_slot_t *slot = pkg_txn_find_service_slot_mut(store->services,
                                                                     PKG_TXN_MAX_SERVICES,
                                                                     svc->service_name);
        if (!slot) {
            for (size_t k = 0; k < PKG_TXN_MAX_SERVICES; k++) {
                if (!store->services[k].active) {
                    slot = &store->services[k];
                    break;
                }
            }
        }
        if (!slot) {
            return -ENOSPC;
        }
        slot->active = true;
        slot->running = (svc->startup_policy == CAP_SVC_START_AUTO_BOOT ||
                         svc->startup_policy == CAP_SVC_START_MODE_GATED);
        kstrlcpy(slot->owner_cap_id, m->cap_id, sizeof(slot->owner_cap_id));
        kstrlcpy(slot->service_name, svc->service_name, sizeof(slot->service_name));
        (*out_services)++;
    }
    return 0;
}

int pkg_txn_abort_or_rollback(pkg_txn_store_t *store,
                              pkg_txn_result_t *res,
                              int err,
                              bool auto_recover,
                              const char *field,
                              const char *detail) {
    cap_manifest_fail_validation(&res->diag, err, field, detail);
    res->status_code = err;
    if (auto_recover) {
        pkg_txn_rollback_journal_locked(store);
        res->rolled_back = true;
        res->final_state = store->journal.state;
        res->installed_packages = 0;
        res->upgraded_packages = 0;
        res->removed_packages = 0;
        res->preserved_shared_packages = 0;
        res->files_committed = 0;
        res->files_removed = 0;
        res->files_preserved = 0;
        res->services_started = 0;
        res->services_stopped = 0;
    } else {
        /* Leave interrupted journal state intact for pkg_txn_recover_on_boot() testing */
        res->rolled_back = false;
        res->final_state = store->journal.state;
    }
    return err;
}

int pkg_txn_apply_install(pkg_txn_store_t *store,
                          const pkg_trust_store_t *trust_store,
                          const char *target_cap_id,
                          const cap_version_constraint_t *constraint,
                          const pkg_archive_bundle_t *bundles,
                          size_t bundle_count,
                          const pkg_txn_options_t *opts,
                          pkg_txn_result_t *out_result) {
    if (!store || !trust_store || !target_cap_id || !bundles || !out_result) {
        return -EINVAL;
    }
    kmemset(out_result, 0, sizeof(*out_result));

    pkg_txn_options_t local_opts;
    kmemset(&local_opts, 0, sizeof(local_opts));
    if (opts) {
        local_opts = *opts;
    } else {
        local_opts.auto_recover_on_failure = true;
    }

    uint64_t lock_flags = spinlock_irqsave(&store->lock);

    /* Fail closed if an unrecovered journal exists from a previous crash */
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

    /* 1. Pre-flight resolution & budget preview (zero mutation) */
    pkg_resolution_plan_t plan;
    int rc = pkg_resolver_plan_install(&store->universe, target_cap_id, constraint, &plan);
    if (rc != 0) {
        spinlock_irqrestore(&store->lock, lock_flags);
        cap_manifest_fail_validation(&out_result->diag, rc, plan.conflict_cap_id, plan.detail);
        out_result->status_code = rc;
        out_result->final_state = store->journal.state;
        return rc;
    }

    pkg_transaction_preview_t preview;
    rc = pkg_preview_install(&store->universe, target_cap_id, constraint, local_opts.budget, &preview);
    if (rc != 0) {
        spinlock_irqrestore(&store->lock, lock_flags);
        cap_manifest_fail_validation(&out_result->diag, rc, preview.conflict_cap_id, preview.detail);
        out_result->status_code = rc;
        out_result->final_state = store->journal.state;
        return rc;
    }

    /* 2. Prepare write-ahead journal & pre-transaction backup snapshot */
    kmemset(&store->journal, 0, sizeof(store->journal));
    store->journal.txn_id = store->next_txn_id++;
    out_result->txn_id = store->journal.txn_id;
    store->journal.operation = PKG_OP_INSTALL;
    kstrlcpy(store->journal.target_cap_id, target_cap_id, sizeof(store->journal.target_cap_id));
    store->journal.backup_universe = store->universe;
    kmemcpy(store->journal.backup_services, store->services, sizeof(store->services));
    store->journal.has_backup_universe = true;
    pkg_txn_seal_journal(&store->journal, PKG_TXN_PREPARED);

    if (local_opts.fault_point == PKG_FAULT_AFTER_PREPARE ||
        local_opts.fault_point == PKG_FAULT_CANCEL_REQUESTED) {
        rc = pkg_txn_abort_or_rollback(store, out_result, -EINTR, local_opts.auto_recover_on_failure,
                                       "txn.prepare", "transaction interrupted after prepare");
        spinlock_irqrestore(&store->lock, lock_flags);
        return rc;
    }

    /* 3. Stage and cryptographically verify every bundle */
    pkg_txn_seal_journal(&store->journal, PKG_TXN_STAGING);
    const pkg_archive_bundle_t *step_bundles[PKG_RESOLVER_MAX_PLAN_STEPS];
    kmemset(step_bundles, 0, sizeof(step_bundles));

    for (size_t i = 0; i < plan.step_count; i++) {
        const pkg_plan_step_t *st = &plan.steps[i];
        if (st->action != PKG_ACTION_INSTALL && st->action != PKG_ACTION_UPGRADE) {
            continue;
        }
        const pkg_archive_bundle_t *b = find_bundle(bundles, bundle_count, st->cap_id, &st->version);
        if (!b) {
            rc = pkg_txn_abort_or_rollback(store, out_result, -ENOENT, true,
                                           "bundle", "missing package archive bundle for plan step");
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }
        rc = stage_single_bundle(store, trust_store, b, local_opts.current_epoch, &out_result->diag);
        if (rc != 0) {
            pkg_txn_rollback_journal_locked(store);
            out_result->status_code = rc;
            out_result->rolled_back = true;
            out_result->final_state = store->journal.state;
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }
        step_bundles[i] = b;
        pkg_txn_seal_journal(&store->journal, PKG_TXN_STAGING);

        if (local_opts.fault_point == PKG_FAULT_MID_STAGE) {
            rc = pkg_txn_abort_or_rollback(store, out_result, -EINTR, local_opts.auto_recover_on_failure,
                                           "txn.stage", "transaction interrupted mid-staging");
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }
    }

    pkg_txn_seal_journal(&store->journal, PKG_TXN_VERIFYING);
    if (local_opts.fault_point == PKG_FAULT_AFTER_VERIFY) {
        rc = pkg_txn_abort_or_rollback(store, out_result, -EINTR, local_opts.auto_recover_on_failure,
                                       "txn.verify", "transaction interrupted after verification");
        spinlock_irqrestore(&store->lock, lock_flags);
        return rc;
    }

    /* 4. Atomic promotion / commit phase */
    pkg_txn_seal_journal(&store->journal, PKG_TXN_COMMITTING);
    for (size_t i = 0; i < plan.step_count; i++) {
        const pkg_plan_step_t *st = &plan.steps[i];
        if (st->action != PKG_ACTION_INSTALL && st->action != PKG_ACTION_UPGRADE) {
            continue;
        }
        const pkg_archive_bundle_t *b = step_bundles[i];

        rc = commit_staged_files_for_cap(store, b->manifest.cap_id, &out_result->files_committed);
        if (rc == 0) {
            rc = apply_universe_manifest(&store->universe, &b->manifest, st->explicitly_requested);
        }
        if (rc == 0) {
            rc = register_services_for_manifest(store, &b->manifest, &out_result->services_started);
        }
        if (rc != 0) {
            rc = pkg_txn_abort_or_rollback(store, out_result, rc, true,
                                           "txn.commit", "commit failure triggered rollback");
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }

        if (st->action == PKG_ACTION_UPGRADE) {
            out_result->upgraded_packages++;
        } else {
            out_result->installed_packages++;
        }
        store->journal.committed_steps++;
        pkg_txn_seal_journal(&store->journal, PKG_TXN_COMMITTING);

        if (local_opts.fault_point == PKG_FAULT_MID_COMMIT) {
            rc = pkg_txn_abort_or_rollback(store, out_result, -EIO, local_opts.auto_recover_on_failure,
                                           "txn.commit", "simulated power loss mid-commit");
            spinlock_irqrestore(&store->lock, lock_flags);
            return rc;
        }

        if (local_opts.health_check) {
            rc = local_opts.health_check(local_opts.health_ctx, &b->manifest);
            if (rc != 0) {
                rc = pkg_txn_abort_or_rollback(store, out_result, rc, true,
                                               "txn.health", "post-install health check failed");
                spinlock_irqrestore(&store->lock, lock_flags);
                return rc;
            }
        }
    }

    if (local_opts.fault_point == PKG_FAULT_HEALTH_CHECK_FAIL) {
        rc = pkg_txn_abort_or_rollback(store, out_result, -EAGAIN, local_opts.auto_recover_on_failure,
                                       "txn.health", "simulated health check failure");
        spinlock_irqrestore(&store->lock, lock_flags);
        return rc;
    }

    /* 5. Finalize journal & purge transient backup/staging buffers */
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

int pkg_txn_recover_on_boot(pkg_txn_store_t *store,
                            pkg_txn_result_t *out_result) {
    if (!store) {
        return -EINVAL;
    }
    if (out_result) {
        kmemset(out_result, 0, sizeof(*out_result));
    }

    uint64_t lock_flags = spinlock_irqsave(&store->lock);
    pkg_txn_journal_t *j = &store->journal;

    if (j->magic != PKG_TXN_JOURNAL_MAGIC) {
        spinlock_irqrestore(&store->lock, lock_flags);
        return -EBADMSG;
    }

    uint8_t expected[SHA256_DIGEST_SIZE];
    compute_journal_digest(j, expected);
    if (!crypto_ct_equal(expected, j->journal_sha256, SHA256_DIGEST_SIZE)) {
        spinlock_irqrestore(&store->lock, lock_flags);
        return -EILSEQ;
    }

    if (j->state == PKG_TXN_IDLE || j->state == PKG_TXN_COMMITTED || j->state == PKG_TXN_ROLLED_BACK) {
        if (out_result) {
            out_result->txn_id = j->txn_id;
            out_result->final_state = j->state;
            out_result->rolled_back = false;
        }
        spinlock_irqrestore(&store->lock, lock_flags);
        return 0;
    }

    pkg_txn_rollback_journal_locked(store);
    if (out_result) {
        out_result->txn_id = j->txn_id;
        out_result->final_state = j->state;
        out_result->rolled_back = true;
    }
    spinlock_irqrestore(&store->lock, lock_flags);
    return 0;
}

int pkg_txn_verify_consistency(const pkg_txn_store_t *store) {
    if (!store) {
        return -EINVAL;
    }
    if (store->journal.state != PKG_TXN_IDLE &&
        store->journal.state != PKG_TXN_COMMITTED &&
        store->journal.state != PKG_TXN_ROLLED_BACK) {
        return -EBUSY;
    }
    for (size_t i = 0; i < PKG_TXN_MAX_FILES; i++) {
        const pkg_txn_file_slot_t *f = &store->live_files[i];
        if (!f->active) {
            continue;
        }
        /* Preserved user-data files have owner_cap_id cleared upon package removal */
        if (f->owner_cap_id[0] != '\0' &&
            pkg_resolver_find_installed(&store->universe, f->owner_cap_id) == NULL) {
            return -EFAULT; /* Orphaned package file whose owner is not installed */
        }
        uint8_t digest[SHA256_DIGEST_SIZE];
        sha256_hash(f->data, f->size, digest);
        if (!crypto_ct_equal(digest, f->sha256, SHA256_DIGEST_SIZE)) {
            return -EILSEQ;
        }
    }
    return 0;
}
