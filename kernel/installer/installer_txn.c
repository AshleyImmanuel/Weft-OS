#include "zefite/installer/installer_txn.h"
#include "zefite/kstring.h"
#include "zefite/lib/ed25519.h"

typedef struct txn_hook_state {
    installer_txn_ctx_t *ctx;
    installer_txn_fault_t fault_point;
    uint32_t write_calls;
} txn_hook_state_t;

static void compute_journal_digest(const installer_txn_journal_t *j,
                                   uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    size_t prefix_len = (size_t)((const uint8_t *)&j->journal_sha256 - (const uint8_t *)j);
    sha256_update(&ctx, j, prefix_len);
    sha256_final(&ctx, out_sha256);
}

static void seal_journal(installer_txn_journal_t *j, installer_txn_state_t new_state) {
    j->magic = INSTALLER_TXN_JOURNAL_MAGIC;
    j->state = new_state;
    compute_journal_digest(j, j->journal_sha256);
}

static bool has_pending_dirty_journal(const installer_txn_journal_t *j) {
    if (j->magic != INSTALLER_TXN_JOURNAL_MAGIC) {
        return false;
    }
    return j->state != INSTALLER_TXN_IDLE &&
           j->state != INSTALLER_TXN_COMMITTED &&
           j->state != INSTALLER_TXN_ROLLED_BACK;
}

static int record_undo_sector(installer_txn_journal_t *j,
                              uint64_t lba,
                              const uint8_t *orig_sector) {
    for (uint32_t i = 0; i < j->undo_count; i++) {
        if (j->undo_sectors[i].lba == lba) {
            return EOK; /* Original pre-transaction sector already preserved */
        }
    }
    if (j->undo_count >= INSTALLER_TXN_MAX_UNDO_SECTORS) {
        return -ENOSPC;
    }
    installer_txn_undo_sector_t *slot = &j->undo_sectors[j->undo_count++];
    slot->lba = lba;
    kmemcpy(slot->data, orig_sector, INSTALLER_SECTOR_SIZE);
    seal_journal(j, j->state);
    return EOK;
}

static int txn_pre_write_hook(void *opaque,
                              uint64_t lba,
                              const uint8_t *current_sector_bytes) {
    txn_hook_state_t *hs = (txn_hook_state_t *)opaque;
    if (!hs || !hs->ctx) {
        return -EINVAL;
    }
    hs->write_calls++;
    /* Inject mid-partition-table crash after 2 writes so partial image mutation must roll back */
    if (hs->fault_point == INSTALLER_TXN_FAULT_MID_PTABLE_WRITE && hs->write_calls >= 3U) {
        return -EIO;
    }
    return record_undo_sector(&hs->ctx->journal, lba, current_sector_bytes);
}

static int rollback_from_journal(installer_txn_ctx_t *ctx,
                                 installer_part_sim_t *sim,
                                 installer_txn_result_t *out_result) {
    installer_txn_journal_t *j = &ctx->journal;
    if (sim->read_only) {
        return -EROFS;
    }
    if (sim->total_sectors != j->total_sectors || sim->sector_size != j->sector_size) {
        return -EINVAL;
    }

    uint32_t restored = 0U;
    for (uint32_t i = j->undo_count; i > 0U; i--) {
        const installer_txn_undo_sector_t *u = &j->undo_sectors[i - 1U];
        if (u->lba >= sim->total_sectors) {
            return -EIO;
        }
        kmemcpy(sim->image_buf + (size_t)(u->lba * (uint64_t)sim->sector_size),
                u->data, INSTALLER_SECTOR_SIZE);
        restored++;
    }

    j->sectors_restored = restored;
    sha256_hash(sim->image_buf, sim->image_bytes, sim->post_image_sha256);
    bool exact = crypto_ct_equal(sim->post_image_sha256, j->pre_image_sha256, SHA256_DIGEST_SIZE);
    if (!exact) {
        return -EIO;
    }

    kmemcpy(j->post_image_sha256, sim->post_image_sha256, SHA256_DIGEST_SIZE);
    seal_journal(j, INSTALLER_TXN_ROLLED_BACK);

    if (out_result) {
        out_result->txn_id = j->txn_id;
        out_result->final_state = INSTALLER_TXN_ROLLED_BACK;
        out_result->rolled_back = true;
        out_result->image_restored_byte_exact = true;
        out_result->undo_sectors_captured = j->undo_count;
        out_result->undo_sectors_restored = restored;
        kmemcpy(out_result->final_image_sha256, sim->post_image_sha256, SHA256_DIGEST_SIZE);
    }
    return EOK;
}

static int stage_boot_metadata_sector(installer_part_sim_t *sim,
                                      const installer_plan_preview_t *preview) {
    uint8_t sec[INSTALLER_SECTOR_SIZE];
    kmemset(sec, 0, sizeof(sec));
    /* Non-destructive Zefite boot-staging record on Zefite partition LBA + 1 */
    kmemcpy(&sec[0], "ZBOOT1", 6);
    kstrlcpy((char *)&sec[8], preview->boot_entry_label, INSTALLER_BOOT_LABEL_MAX);
    kmemcpy(&sec[40], preview->plan_sha256, SHA256_DIGEST_SIZE);
    return installer_sim_write_sector(sim, preview->zefite_start_lba + 1ULL, sec,
                                      false, false, true);
}

int installer_txn_ctx_init(installer_txn_ctx_t *ctx) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    ctx->magic = INSTALLER_TXN_CTX_MAGIC;
    spinlock_init(&ctx->lock);
    seal_journal(&ctx->journal, INSTALLER_TXN_IDLE);
    return EOK;
}

int installer_txn_verify_journal(const installer_txn_journal_t *journal) {
    uint8_t expected[SHA256_DIGEST_SIZE];
    if (!journal || journal->magic != INSTALLER_TXN_JOURNAL_MAGIC) {
        return -EBADMSG;
    }
    if (journal->undo_count > INSTALLER_TXN_MAX_UNDO_SECTORS) {
        return -EBADMSG;
    }
    compute_journal_digest(journal, expected);
    if (!crypto_ct_equal(expected, journal->journal_sha256, SHA256_DIGEST_SIZE)) {
        return -EBADMSG;
    }
    return EOK;
}

int installer_txn_execute(installer_txn_ctx_t *ctx,
                          installer_part_sim_t *sim,
                          const installer_plan_preview_t *preview,
                          const installer_backup_gate_verdict_t *gate,
                          const installer_txn_request_t *req,
                          installer_txn_result_t *out_result) {
    if (!ctx || ctx->magic != INSTALLER_TXN_CTX_MAGIC ||
        !sim || sim->magic != INSTALLER_SIM_MAGIC ||
        !preview || !gate || !req || !out_result) {
        return -EINVAL;
    }

    kmemset(out_result, 0, sizeof(*out_result));

    spinlock_acquire(&ctx->lock);
    if (has_pending_dirty_journal(&ctx->journal)) {
        spinlock_release(&ctx->lock);
        out_result->status_code = -EBUSY;
        out_result->final_state = ctx->journal.state;
        kstrlcpy(out_result->detail, "pending interrupted journal must be recovered first",
                 sizeof(out_result->detail));
        return -EBUSY;
    }

    /* Strict Gate 1: Design & Security Approval */
    if (!req->design_security_approved) {
        spinlock_release(&ctx->lock);
        out_result->status_code = -EACCES;
        kstrlcpy(out_result->detail, "design and security approval required before write",
                 sizeof(out_result->detail));
        return -EACCES;
    }

    /* Strict Gate 2: Explicit Operator Confirmation + Token */
    if (!req->user_confirmed || kstrcmp(req->confirm_token, INSTALLER_CONFIRM_TOKEN) != 0) {
        spinlock_release(&ctx->lock);
        out_result->status_code = -EPERM;
        kstrlcpy(out_result->detail, "explicit confirmation token required",
                 sizeof(out_result->detail));
        return -EPERM;
    }

    /* Strict Gate 3: Valid Preview & Passed Backup Gate */
    if (!preview->feasible || preview->status_code != EOK) {
        int code = (preview->status_code != 0) ? preview->status_code : -EINVAL;
        spinlock_release(&ctx->lock);
        out_result->status_code = code;
        kstrlcpy(out_result->detail, "install preview infeasible", sizeof(out_result->detail));
        return code;
    }
    if (!gate->passed || gate->status_code != EOK || !gate->backup_verified || !gate->space_verified) {
        spinlock_release(&ctx->lock);
        out_result->status_code = -EACCES;
        kstrlcpy(out_result->detail, "backup and space prerequisite gate did not pass",
                 sizeof(out_result->detail));
        return -EACCES;
    }

    /* Strict Gate 4: TOCTOU SHA-256 Plan Binding */
    if (!crypto_ct_equal(gate->plan_sha256, preview->plan_sha256, SHA256_DIGEST_SIZE) ||
        !crypto_ct_equal(req->expected_plan_sha256, preview->plan_sha256, SHA256_DIGEST_SIZE)) {
        spinlock_release(&ctx->lock);
        out_result->status_code = -EBADMSG;
        kstrlcpy(out_result->detail, "plan SHA-256 mismatch (TOCTOU check failed)",
                 sizeof(out_result->detail));
        return -EBADMSG;
    }

    /* Prepare Write-Ahead Recovery Journal */
    installer_txn_journal_t *j = &ctx->journal;
    kmemset(j, 0, sizeof(*j));
    j->txn_id = ++ctx->next_txn_id;
    j->table_kind = preview->table_kind;
    j->sector_size = sim->sector_size;
    j->total_sectors = sim->total_sectors;
    kmemcpy(j->plan_sha256, preview->plan_sha256, SHA256_DIGEST_SIZE);
    sha256_hash(sim->image_buf, sim->image_bytes, j->pre_image_sha256);
    kmemcpy(sim->pre_image_sha256, j->pre_image_sha256, SHA256_DIGEST_SIZE);
    seal_journal(j, INSTALLER_TXN_PREPARED);

    int rc = EOK;
    const char *fail_msg = "";

    if (req->fault_point == INSTALLER_TXN_FAULT_AFTER_PREPARE) {
        rc = -EINTR;
        fail_msg = "interrupted after journal prepare";
        goto handle_failure;
    }

    /* Stage 1: Partition Table & Marker Write under Write-Ahead Undo Hook */
    seal_journal(j, INSTALLER_TXN_WRITING_PARTITIONS);
    txn_hook_state_t hook_state = {
        .ctx = ctx,
        .fault_point = req->fault_point,
        .write_calls = 0U
    };
    installer_sim_set_pre_write_hook(sim, txn_pre_write_hook, &hook_state);

    installer_disk_inventory_t post_inv;
    rc = installer_sim_run_plan(sim, preview, &post_inv);
    if (rc != EOK) {
        fail_msg = "interrupted during partition table write";
        goto handle_failure;
    }

    /* Stage 2: Boot Staging Record */
    seal_journal(j, INSTALLER_TXN_STAGING_BOOT);
    if (req->fault_point == INSTALLER_TXN_FAULT_USER_CANCEL) {
        rc = -EINTR;
        fail_msg = "operator cancelled during boot staging";
        goto handle_failure;
    }
    rc = stage_boot_metadata_sector(sim, preview);
    if (rc != EOK) {
        fail_msg = "I/O failure while staging boot metadata";
        goto handle_failure;
    }
    if (req->fault_point == INSTALLER_TXN_FAULT_MID_BOOT_STAGE) {
        rc = -EIO;
        fail_msg = "interrupted mid-boot-staging after write";
        goto handle_failure;
    }

    /* Stage 3: Post-Write Inventory & Integrity Verification */
    installer_sim_set_pre_write_hook(sim, NULL, NULL);
    seal_journal(j, INSTALLER_TXN_VERIFYING);
    if (req->fault_point == INSTALLER_TXN_FAULT_VERIFY_FAIL) {
        rc = -EBADMSG;
        fail_msg = "injected post-write verification failure";
        goto handle_failure;
    }

    rc = installer_inventory_probe_buffer(preview->target_disk_id,
                                          sim->image_buf, sim->image_bytes, &post_inv);
    if (rc != EOK || !post_inv.safe_to_target || !post_inv.has_esp) {
        rc = (rc != EOK) ? rc : -EBADMSG;
        fail_msg = "post-install disk inventory verification failed";
        goto handle_failure;
    }

    /* Finalize Commit */
    sha256_hash(sim->image_buf, sim->image_bytes, sim->post_image_sha256);
    kmemcpy(j->post_image_sha256, sim->post_image_sha256, SHA256_DIGEST_SIZE);
    seal_journal(j, INSTALLER_TXN_COMMITTED);

    out_result->txn_id = j->txn_id;
    out_result->status_code = EOK;
    out_result->final_state = INSTALLER_TXN_COMMITTED;
    out_result->rolled_back = false;
    out_result->image_restored_byte_exact = false;
    out_result->undo_sectors_captured = j->undo_count;
    out_result->undo_sectors_restored = 0U;
    kmemcpy(out_result->final_image_sha256, sim->post_image_sha256, SHA256_DIGEST_SIZE);
    kstrlcpy(out_result->detail, "installer transaction committed and verified",
             sizeof(out_result->detail));
    spinlock_release(&ctx->lock);
    return EOK;

handle_failure:
    installer_sim_set_pre_write_hook(sim, NULL, NULL);
    out_result->txn_id = j->txn_id;
    out_result->status_code = rc;
    out_result->undo_sectors_captured = j->undo_count;

    if (req->auto_recover_on_failure) {
        int rb_rc = rollback_from_journal(ctx, sim, out_result);
        if (rb_rc != EOK) {
            out_result->final_state = j->state;
            out_result->rolled_back = false;
            kstrlcpy(out_result->detail, "rollback failed during recovery",
                     sizeof(out_result->detail));
            spinlock_release(&ctx->lock);
            return rb_rc;
        }
        kstrlcpy(out_result->detail, fail_msg, sizeof(out_result->detail));
    } else {
        out_result->final_state = j->state;
        out_result->rolled_back = false;
        sha256_hash(sim->image_buf, sim->image_bytes, out_result->final_image_sha256);
        kstrlcpy(out_result->detail, fail_msg, sizeof(out_result->detail));
    }

    spinlock_release(&ctx->lock);
    return rc;
}

int installer_txn_recover(installer_txn_ctx_t *ctx,
                          installer_part_sim_t *sim,
                          installer_txn_result_t *out_result) {
    if (!ctx || ctx->magic != INSTALLER_TXN_CTX_MAGIC ||
        !sim || sim->magic != INSTALLER_SIM_MAGIC || !out_result) {
        return -EINVAL;
    }

    kmemset(out_result, 0, sizeof(*out_result));
    spinlock_acquire(&ctx->lock);

    int ver_rc = installer_txn_verify_journal(&ctx->journal);
    if (ver_rc != EOK) {
        spinlock_release(&ctx->lock);
        out_result->status_code = ver_rc;
        kstrlcpy(out_result->detail, "installer journal integrity verification failed",
                 sizeof(out_result->detail));
        return ver_rc;
    }

    if (!has_pending_dirty_journal(&ctx->journal)) {
        out_result->txn_id = ctx->journal.txn_id;
        out_result->status_code = EOK;
        out_result->final_state = ctx->journal.state;
        sha256_hash(sim->image_buf, sim->image_bytes, out_result->final_image_sha256);
        kstrlcpy(out_result->detail, "no interrupted installer journal to recover",
                 sizeof(out_result->detail));
        spinlock_release(&ctx->lock);
        return EOK;
    }

    installer_sim_set_pre_write_hook(sim, NULL, NULL);
    int rb_rc = rollback_from_journal(ctx, sim, out_result);
    out_result->status_code = rb_rc;
    kstrlcpy(out_result->detail,
             (rb_rc == EOK) ? "recovered interrupted installer transaction atomically"
                            : "atomic rollback failed",
             sizeof(out_result->detail));
    spinlock_release(&ctx->lock);
    return rb_rc;
}
