#include "cap_manifest_internal.h"

static void sha256_feed_u8(sha256_ctx_t *ctx, uint8_t v) {
    sha256_update(ctx, &v, 1);
}

static void sha256_feed_u16(sha256_ctx_t *ctx, uint16_t v) {
    uint8_t le[2];
    le[0] = (uint8_t)(v & 0xFFU);
    le[1] = (uint8_t)((v >> 8) & 0xFFU);
    sha256_update(ctx, le, sizeof(le));
}

static void sha256_feed_u32(sha256_ctx_t *ctx, uint32_t v) {
    uint8_t le[4];
    le[0] = (uint8_t)(v & 0xFFU);
    le[1] = (uint8_t)((v >> 8) & 0xFFU);
    le[2] = (uint8_t)((v >> 16) & 0xFFU);
    le[3] = (uint8_t)((v >> 24) & 0xFFU);
    sha256_update(ctx, le, sizeof(le));
}

static void sha256_feed_u64(sha256_ctx_t *ctx, uint64_t v) {
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)((v >> (i * 8)) & 0xFFULL);
    }
    sha256_update(ctx, le, sizeof(le));
}

static void sha256_feed_cstr(sha256_ctx_t *ctx, const char *s, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(s, max_buf, &len)) {
        len = max_buf;
    }
    sha256_feed_u32(ctx, (uint32_t)len);
    if (len > 0) {
        sha256_update(ctx, s, len);
    }
}

static void sha256_feed_version(sha256_ctx_t *ctx, const app_contract_version_t *v) {
    sha256_feed_u16(ctx, v->major);
    sha256_feed_u16(ctx, v->minor);
    sha256_feed_u16(ctx, v->patch);
    sha256_feed_cstr(ctx, v->prerelease, sizeof(v->prerelease));
    sha256_feed_u32(ctx, v->build_num);
}

static void sha256_feed_constraint(sha256_ctx_t *ctx, const cap_version_constraint_t *c) {
    sha256_feed_u8(ctx, c->has_min ? 1U : 0U);
    sha256_feed_u8(ctx, c->has_max ? 1U : 0U);
    sha256_feed_version(ctx, &c->min_version);
    sha256_feed_version(ctx, &c->max_version);
}

static void feed_dependencies(sha256_ctx_t *ctx, const cap_manifest_t *m) {
    sha256_feed_u16(ctx, m->dep_count);
    for (uint16_t i = 0; i < m->dep_count; i++) {
        const cap_dependency_entry_t *d = &m->dependencies[i];
        sha256_feed_cstr(ctx, d->cap_id, sizeof(d->cap_id));
        sha256_feed_u32(ctx, (uint32_t)d->kind);
        sha256_feed_constraint(ctx, &d->constraint);
        sha256_feed_u8(ctx, d->shared_ref_protected ? 1U : 0U);
    }
}

static void feed_conflicts(sha256_ctx_t *ctx, const cap_manifest_t *m) {
    sha256_feed_u16(ctx, m->conflict_count);
    for (uint16_t i = 0; i < m->conflict_count; i++) {
        const cap_conflict_entry_t *c = &m->conflicts[i];
        sha256_feed_cstr(ctx, c->cap_id, sizeof(c->cap_id));
        sha256_feed_constraint(ctx, &c->constraint);
        sha256_feed_cstr(ctx, c->reason, sizeof(c->reason));
    }
}

static void feed_permissions_and_services(sha256_ctx_t *ctx, const cap_manifest_t *m) {
    sha256_feed_u32(ctx, m->permissions.scopes);
    sha256_feed_u32(ctx, m->permissions.cap_rights_mask);
    sha256_feed_cstr(ctx, m->permissions.fs_read_paths, sizeof(m->permissions.fs_read_paths));
    sha256_feed_cstr(ctx, m->permissions.fs_write_paths, sizeof(m->permissions.fs_write_paths));
    sha256_feed_cstr(ctx, m->permissions.network_policy_note, sizeof(m->permissions.network_policy_note));
    sha256_feed_u8(ctx, m->permissions.requires_elevation ? 1U : 0U);
    sha256_feed_u8(ctx, m->permissions.requires_reboot_for_boundary ? 1U : 0U);

    sha256_feed_u16(ctx, m->service_count);
    for (uint16_t i = 0; i < m->service_count; i++) {
        const cap_service_entry_t *s = &m->services[i];
        sha256_feed_cstr(ctx, s->service_name, sizeof(s->service_name));
        sha256_feed_cstr(ctx, s->binary_path, sizeof(s->binary_path));
        sha256_feed_u32(ctx, (uint32_t)s->startup_policy);
        sha256_feed_u32(ctx, (uint32_t)s->restart_policy);
        sha256_feed_u32(ctx, s->max_restarts);
        sha256_feed_u16(ctx, s->stop_order);
    }
}

static void feed_files_and_lifecycle(sha256_ctx_t *ctx, const cap_manifest_t *m) {
    sha256_feed_u16(ctx, m->file_count);
    for (uint16_t i = 0; i < m->file_count; i++) {
        const cap_owned_file_t *f = &m->files[i];
        sha256_feed_cstr(ctx, f->path, sizeof(f->path));
        sha256_feed_u32(ctx, (uint32_t)f->role);
        sha256_feed_u64(ctx, f->size_bytes);
        sha256_feed_u16(ctx, f->mode);
        sha256_update(ctx, f->sha256, SHA256_DIGEST_SIZE);
        sha256_feed_u8(ctx, f->preserve_on_remove ? 1U : 0U);
    }

    sha256_feed_u32(ctx, (uint32_t)m->removal.behavior);
    sha256_feed_u8(ctx, m->removal.retain_shared_deps ? 1U : 0U);
    sha256_feed_u8(ctx, m->removal.prompt_user_data ? 1U : 0U);
    sha256_feed_u8(ctx, m->removal.require_service_stop ? 1U : 0U);
    sha256_feed_cstr(ctx, m->removal.user_data_path, sizeof(m->removal.user_data_path));
    sha256_feed_cstr(ctx, m->removal.fallback_mode_id, sizeof(m->removal.fallback_mode_id));

    sha256_feed_u32(ctx, (uint32_t)m->recovery.rollback_strategy);
    sha256_feed_u32(ctx, (uint32_t)m->recovery.health_check_kind);
    sha256_feed_cstr(ctx, m->recovery.health_target, sizeof(m->recovery.health_target));
    sha256_feed_u32(ctx, m->recovery.health_timeout_ms);
    sha256_feed_u8(ctx, m->recovery.checkpoint_required ? 1U : 0U);
    sha256_feed_cstr(ctx, m->recovery.recovery_instructions, sizeof(m->recovery.recovery_instructions));
}

int cap_manifest_compute_digest(const cap_manifest_t *manifest,
                                uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    if (!manifest || !out_sha256) {
        return -EINVAL;
    }
    if (manifest->dep_count > CAP_MANIFEST_MAX_DEPS ||
        manifest->conflict_count > CAP_MANIFEST_MAX_CONFLICTS ||
        manifest->service_count > CAP_MANIFEST_MAX_SERVICES ||
        manifest->file_count > CAP_MANIFEST_MAX_FILES) {
        return -EINVAL;
    }

    sha256_ctx_t ctx;
    sha256_init(&ctx);

    sha256_feed_u32(&ctx, manifest->magic);
    sha256_feed_u16(&ctx, manifest->schema_version);
    sha256_feed_cstr(&ctx, manifest->cap_id, sizeof(manifest->cap_id));
    sha256_feed_cstr(&ctx, manifest->display_name, sizeof(manifest->display_name));
    sha256_feed_cstr(&ctx, manifest->description, sizeof(manifest->description));
    sha256_feed_version(&ctx, &manifest->version);
    sha256_feed_version(&ctx, &manifest->min_os_version);

    sha256_feed_u32(&ctx, (uint32_t)manifest->pack_class);
    sha256_feed_u32(&ctx, manifest->supported_archs);
    sha256_feed_u32(&ctx, (uint32_t)manifest->update_channel);

    sha256_feed_u64(&ctx, manifest->download_size_bytes);
    sha256_feed_u64(&ctx, manifest->installed_size_bytes);
    sha256_feed_u64(&ctx, manifest->staging_size_bytes);

    feed_dependencies(&ctx, manifest);
    feed_conflicts(&ctx, manifest);
    feed_permissions_and_services(&ctx, manifest);
    feed_files_and_lifecycle(&ctx, manifest);

    /* Signature metadata excluding signature payload and digest itself */
    sha256_feed_u32(&ctx, (uint32_t)manifest->signature.algorithm);
    sha256_feed_cstr(&ctx, manifest->signature.publisher_id, sizeof(manifest->signature.publisher_id));
    sha256_feed_cstr(&ctx, manifest->signature.key_id, sizeof(manifest->signature.key_id));
    sha256_feed_u64(&ctx, manifest->signature.timestamp_epoch);

    sha256_final(&ctx, out_sha256);
    return 0;
}

int cap_manifest_seal_digest(cap_manifest_t *manifest) {
    if (!manifest) {
        return -EINVAL;
    }
    return cap_manifest_compute_digest(manifest, manifest->signature.manifest_sha256);
}
