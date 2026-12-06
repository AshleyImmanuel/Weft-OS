#include "zefite/installer/backup_gate.h"
#include "zefite/kstring.h"
#include "zefite/lib/ed25519.h"

static bool digest_is_zero(const uint8_t d[SHA256_DIGEST_SIZE]) {
    uint8_t acc = 0U;
    for (size_t i = 0; i < SHA256_DIGEST_SIZE; i++) {
        acc |= d[i];
    }
    return acc == 0U;
}

static void feed_u32_le(sha256_ctx_t *ctx, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFU),
        (uint8_t)((v >> 8) & 0xFFU),
        (uint8_t)((v >> 16) & 0xFFU),
        (uint8_t)((v >> 24) & 0xFFU)
    };
    sha256_update(ctx, le, sizeof(le));
}

static void seal_verdict(installer_backup_gate_verdict_t *v) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    feed_u32_le(&ctx, v->passed ? 1U : 0U);
    feed_u32_le(&ctx, (uint32_t)v->status_code);
    feed_u32_le(&ctx, v->backup_verified ? 1U : 0U);
    feed_u32_le(&ctx, v->space_verified ? 1U : 0U);
    feed_u32_le(&ctx, v->recovery_verified ? 1U : 0U);
    feed_u32_le(&ctx, v->freshness_verified ? 1U : 0U);
    sha256_update(&ctx, v->plan_sha256, SHA256_DIGEST_SIZE);
    sha256_update(&ctx, v->backup_sha256, SHA256_DIGEST_SIZE);
    sha256_final(&ctx, v->verdict_sha256);
}

static int fail_verdict(installer_backup_gate_verdict_t *v,
                        int code,
                        const char *reason) {
    v->passed = false;
    v->status_code = code;
    kstrlcpy(v->block_reason, reason, sizeof(v->block_reason));
    kstrlcpy(v->rescue_instructions,
             "Boot live rescue media, back up partition table + ESP + user files, verify SHA-256, and free contiguous space.",
             sizeof(v->rescue_instructions));
    seal_verdict(v);
    return code;
}

int installer_backup_record_init(installer_backup_record_t *rec,
                                 const char *disk_id,
                                 const char *backup_id,
                                 uint32_t scope_flags,
                                 uint64_t created_epoch) {
    if (!rec || !disk_id || disk_id[0] == '\0' || !backup_id || backup_id[0] == '\0') {
        return -EINVAL;
    }
    kmemset(rec, 0, sizeof(*rec));
    kstrlcpy(rec->target_disk_id, disk_id, sizeof(rec->target_disk_id));
    kstrlcpy(rec->backup_id, backup_id, sizeof(rec->backup_id));
    rec->backup_scope_flags = scope_flags;
    rec->created_epoch = created_epoch;
    /* backup_present and verified_digest_present remain false until proven */
    return EOK;
}

int installer_backup_verify_buffer(installer_backup_record_t *rec,
                                   const uint8_t *backup_data,
                                   size_t backup_len,
                                   const uint8_t expected_sha256[SHA256_DIGEST_SIZE],
                                   uint64_t verify_epoch) {
    if (!rec || !backup_data || backup_len == 0U || !expected_sha256 || verify_epoch == 0ULL) {
        return -EINVAL;
    }
    rec->verified_digest_present = false;
    sha256_hash(backup_data, backup_len, rec->actual_sha256);
    kmemcpy(rec->expected_sha256, expected_sha256, SHA256_DIGEST_SIZE);
    rec->backup_bytes = (uint64_t)backup_len;
    rec->backup_present = true;
    rec->verified_epoch = verify_epoch;

    if (digest_is_zero(expected_sha256) ||
        !crypto_ct_equal(rec->actual_sha256, rec->expected_sha256, SHA256_DIGEST_SIZE)) {
        return -EBADMSG;
    }
    rec->verified_digest_present = true;
    return EOK;
}

int installer_backup_gate_evaluate(const installer_plan_preview_t *preview,
                                   const installer_backup_record_t *backup,
                                   const installer_gate_policy_t *policy,
                                   installer_backup_gate_verdict_t *out_verdict) {
    if (!preview || !policy || !out_verdict) {
        return -EINVAL;
    }

    kmemset(out_verdict, 0, sizeof(*out_verdict));
    kmemcpy(out_verdict->plan_sha256, preview->plan_sha256, SHA256_DIGEST_SIZE);

    if (!preview->feasible || preview->status_code != EOK) {
        return fail_verdict(out_verdict,
                            (preview->status_code != 0) ? preview->status_code : -EINVAL,
                            "install plan preview is not feasible");
    }

    /* Check space and headroom first so insufficient space is never masked */
    if (preview->available_contiguous_bytes < preview->total_required_bytes ||
        (preview->available_contiguous_bytes - preview->total_required_bytes) < policy->min_headroom_bytes) {
        return fail_verdict(out_verdict, -ENOSPC,
                            "insufficient contiguous space or safety headroom for install");
    }
    out_verdict->space_verified = true;

    /* Never imply backup exists unless explicitly present and verified */
    if (!backup || !backup->backup_present) {
        return fail_verdict(out_verdict, -ENOENT,
                            "no verified backup present; install blocked");
    }
    if (kstrcmp(backup->target_disk_id, preview->target_disk_id) != 0) {
        return fail_verdict(out_verdict, -EINVAL,
                            "backup target disk ID mismatch");
    }
    if (!backup->verified_digest_present ||
        digest_is_zero(backup->expected_sha256) ||
        digest_is_zero(backup->actual_sha256) ||
        !crypto_ct_equal(backup->expected_sha256, backup->actual_sha256, SHA256_DIGEST_SIZE)) {
        return fail_verdict(out_verdict, -EBADMSG,
                            "backup SHA-256 verification missing or failed");
    }
    kmemcpy(out_verdict->backup_sha256, backup->actual_sha256, SHA256_DIGEST_SIZE);
    out_verdict->backup_verified = true;

    if (policy->require_ptable_and_esp_backup) {
        uint32_t req_scope = INSTALLER_BACKUP_SCOPE_PTABLE | INSTALLER_BACKUP_SCOPE_ESP;
        if ((backup->backup_scope_flags & req_scope) != req_scope) {
            return fail_verdict(out_verdict, -EACCES,
                                "backup missing partition table or ESP coverage");
        }
    }

    if (policy->require_recovery_media && !backup->recovery_media_verified) {
        return fail_verdict(out_verdict, -EACCES,
                            "bootable recovery media not verified");
    }
    out_verdict->recovery_verified = true;

    uint64_t max_age = policy->max_backup_age_secs ? policy->max_backup_age_secs : INSTALLER_BACKUP_DEFAULT_MAX_AGE_S;
    if (policy->current_epoch == 0ULL ||
        policy->current_epoch < backup->verified_epoch ||
        (policy->current_epoch - backup->verified_epoch) > max_age) {
        return fail_verdict(out_verdict, -ETIMEDOUT,
                            "backup verification expired or clock invalid");
    }
    out_verdict->freshness_verified = true;

    out_verdict->passed = true;
    out_verdict->status_code = EOK;
    kstrlcpy(out_verdict->rescue_instructions,
             "Backup verified; recovery media ready for rollback if interrupted.",
             sizeof(out_verdict->rescue_instructions));
    seal_verdict(out_verdict);
    return EOK;
}
