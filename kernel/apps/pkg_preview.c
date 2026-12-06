#include "zefite/apps/pkg_preview.h"
#include "zefite/kstring.h"

static const cap_manifest_t *find_manifest_for_step(const pkg_resolver_universe_t *u,
                                                    const pkg_plan_step_t *step) {
    if (step->action == PKG_ACTION_REMOVE || step->action == PKG_ACTION_KEEP_SHARED) {
        const pkg_installed_cap_t *inst = pkg_resolver_find_installed(u, step->cap_id);
        return inst ? &inst->manifest : NULL;
    }
    if (step->action == PKG_ACTION_INSTALL || step->action == PKG_ACTION_UPGRADE) {
        for (size_t i = 0; i < u->candidate_count; i++) {
            const cap_manifest_t *c = &u->candidates[i];
            if (kstrcmp(c->cap_id, step->cap_id) == 0 &&
                app_contract_version_compare(&c->version, &step->version) == 0) {
                return c;
            }
        }
    }
    return NULL;
}

static void record_service_unique(pkg_transaction_preview_t *pv, const char *svc_name) {
    if (!svc_name || svc_name[0] == '\0') {
        return;
    }
    for (uint32_t i = 0; i < pv->affected_services_count; i++) {
        if (kstrcmp(pv->affected_services[i], svc_name) == 0) {
            return;
        }
    }
    if (pv->affected_services_count < PKG_PREVIEW_MAX_SERVICES) {
        kstrlcpy(pv->affected_services[pv->affected_services_count],
                 svc_name,
                 CAP_MANIFEST_SVC_NAME_MAX);
        pv->affected_services_count++;
    }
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

static void feed_u64_le(sha256_ctx_t *ctx, uint64_t v) {
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)((v >> (i * 8)) & 0xFFULL);
    }
    sha256_update(ctx, le, sizeof(le));
}

static void seal_preview_digest(pkg_transaction_preview_t *pv) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);

    feed_u32_le(&ctx, (uint32_t)pv->operation);
    sha256_update(&ctx, pv->target_cap_id, kstrlen(pv->target_cap_id));
    feed_u32_le(&ctx, (uint32_t)pv->item_count);
    feed_u64_le(&ctx, pv->total_download_bytes);
    feed_u64_le(&ctx, (uint64_t)pv->total_installed_delta_bytes);
    feed_u64_le(&ctx, pv->peak_staging_bytes);
    feed_u64_le(&ctx, pv->peak_required_free_bytes);
    feed_u32_le(&ctx, pv->combined_perm_scopes);
    feed_u32_le(&ctx, pv->combined_cap_rights);
    feed_u32_le(&ctx, pv->affected_services_count);
    feed_u32_le(&ctx, pv->affected_files_count);

    for (size_t i = 0; i < pv->item_count; i++) {
        const pkg_preview_item_t *it = &pv->items[i];
        sha256_update(&ctx, it->cap_id, kstrlen(it->cap_id));
        feed_u32_le(&ctx, (uint32_t)it->action);
        feed_u32_le(&ctx, it->version.major);
        feed_u32_le(&ctx, it->version.minor);
        feed_u32_le(&ctx, it->version.patch);
        feed_u64_le(&ctx, it->download_bytes);
        feed_u64_le(&ctx, (uint64_t)it->installed_delta_bytes);
    }

    sha256_final(&ctx, pv->preview_sha256);
}

static int build_preview_from_plan(const pkg_resolver_universe_t *u,
                                   const pkg_resolution_plan_t *plan,
                                   const pkg_preview_budget_t *budget,
                                   pkg_transaction_preview_t *pv) {
    kmemset(pv, 0, sizeof(*pv));
    pv->operation = plan->operation;
    kstrlcpy(pv->target_cap_id, plan->target_cap_id, sizeof(pv->target_cap_id));
    pv->status_code = plan->status_code;
    kstrlcpy(pv->conflict_cap_id, plan->conflict_cap_id, sizeof(pv->conflict_cap_id));
    kstrlcpy(pv->detail, plan->detail, sizeof(pv->detail));

    if (plan->status_code != 0) {
        return plan->status_code;
    }

    pv->total_download_bytes = plan->total_download_bytes;
    pv->total_installed_delta_bytes = plan->total_installed_delta_bytes;
    pv->peak_staging_bytes = plan->total_staging_bytes;

    for (size_t i = 0; i < plan->step_count; i++) {
        const pkg_plan_step_t *st = &plan->steps[i];
        pkg_preview_item_t *it = &pv->items[pv->item_count++];

        kmemset(it, 0, sizeof(*it));
        kstrlcpy(it->cap_id, st->cap_id, sizeof(it->cap_id));
        it->version = st->version;
        it->action = st->action;
        it->download_bytes = st->download_bytes;
        it->installed_delta_bytes = st->installed_delta_bytes;
        it->staging_bytes = st->staging_bytes;
        it->dependents_after = st->dependents_after;

        const cap_manifest_t *m = find_manifest_for_step(u, st);
        if (m) {
            kstrlcpy(it->display_name, m->display_name, sizeof(it->display_name));
            it->pack_class = m->pack_class;
            it->perm_scopes = m->permissions.scopes;
            it->cap_rights_mask = m->permissions.cap_rights_mask;
            it->requires_elevation = m->permissions.requires_elevation;
            it->requires_reboot = m->permissions.requires_reboot_for_boundary;
            it->service_count = m->service_count;
            it->file_count = m->file_count;
            it->removal_behavior = m->removal.behavior;
            it->prompt_user_data = m->removal.prompt_user_data;
            kstrlcpy(it->user_data_path, m->removal.user_data_path, sizeof(it->user_data_path));
        }

        switch (st->action) {
            case PKG_ACTION_INSTALL:
                pv->install_count++;
                break;
            case PKG_ACTION_UPGRADE:
                pv->upgrade_count++;
                break;
            case PKG_ACTION_REMOVE:
                pv->remove_count++;
                break;
            case PKG_ACTION_KEEP_SHARED:
                pv->keep_shared_count++;
                break;
            case PKG_ACTION_SKIP_OPTIONAL:
                pv->skip_optional_count++;
                break;
            default:
                break;
        }

        bool mutating = (st->action == PKG_ACTION_INSTALL ||
                         st->action == PKG_ACTION_UPGRADE ||
                         st->action == PKG_ACTION_REMOVE);
        if (!mutating || !m) {
            continue;
        }

        if (m->pack_class == CAP_PACK_BASE) {
            pv->base_delta_bytes += st->installed_delta_bytes;
        } else {
            pv->optional_pack_delta_bytes += st->installed_delta_bytes;
        }

        pv->affected_files_count += m->file_count;
        for (uint16_t s = 0; s < m->service_count; s++) {
            record_service_unique(pv, m->services[s].service_name);
        }

        if (st->action == PKG_ACTION_INSTALL || st->action == PKG_ACTION_UPGRADE) {
            pv->combined_perm_scopes |= m->permissions.scopes;
            pv->combined_cap_rights |= m->permissions.cap_rights_mask;
            if (m->permissions.requires_elevation) {
                pv->requires_elevation = true;
            }
            if (m->permissions.requires_reboot_for_boundary) {
                pv->requires_reboot = true;
            }
        } else if (st->action == PKG_ACTION_REMOVE) {
            if (m->permissions.requires_elevation) {
                pv->requires_elevation = true;
            }
            if (m->permissions.requires_reboot_for_boundary) {
                pv->requires_reboot = true;
            }
            if (m->removal.prompt_user_data ||
                m->removal.behavior == CAP_REMOVAL_KEEP_USER_DATA) {
                pv->requires_user_data_prompt = true;
            }
        }
    }

    uint64_t net_growth = (pv->total_installed_delta_bytes > 0)
                              ? (uint64_t)pv->total_installed_delta_bytes
                              : 0ULL;
    pv->peak_required_free_bytes = pv->total_download_bytes + pv->peak_staging_bytes + net_growth;

    pv->sufficient_disk_space = true;
    pv->within_base_ceiling = true;

    if (budget) {
        pv->available_disk_bytes = budget->available_disk_bytes;
        if (pv->peak_required_free_bytes > budget->available_disk_bytes) {
            pv->sufficient_disk_space = false;
        }
        uint64_t ceiling = (budget->gp_base_ceiling_bytes > 0)
                               ? budget->gp_base_ceiling_bytes
                               : PKG_PREVIEW_DEFAULT_GP_CEILING;
        if (pv->base_delta_bytes > 0) {
            uint64_t projected_base = budget->gp_base_used_bytes + (uint64_t)pv->base_delta_bytes;
            if (projected_base > ceiling || projected_base < budget->gp_base_used_bytes) {
                pv->within_base_ceiling = false;
            }
        }
    }

    seal_preview_digest(pv);

    if (!pv->sufficient_disk_space) {
        pv->status_code = -ENOSPC;
        kstrlcpy(pv->detail, "insufficient disk space for peak transaction footprint", sizeof(pv->detail));
        return -ENOSPC;
    }
    if (!pv->within_base_ceiling) {
        pv->status_code = -ENOSPC;
        kstrlcpy(pv->detail, "projected base OS footprint exceeds GP ceiling", sizeof(pv->detail));
        return -ENOSPC;
    }

    return 0;
}

int pkg_preview_install(const pkg_resolver_universe_t *u,
                        const char *target_cap_id,
                        const cap_version_constraint_t *constraint,
                        const pkg_preview_budget_t *budget,
                        pkg_transaction_preview_t *out_preview) {
    if (!u || !target_cap_id || !out_preview) {
        return -EINVAL;
    }
    pkg_resolution_plan_t plan;
    pkg_resolver_plan_install(u, target_cap_id, constraint, &plan);
    return build_preview_from_plan(u, &plan, budget, out_preview);
}

int pkg_preview_remove(const pkg_resolver_universe_t *u,
                       const char *target_cap_id,
                       bool cascade,
                       bool prune_unused_deps,
                       const pkg_preview_budget_t *budget,
                       pkg_transaction_preview_t *out_preview) {
    if (!u || !target_cap_id || !out_preview) {
        return -EINVAL;
    }
    pkg_resolution_plan_t plan;
    pkg_resolver_plan_remove(u, target_cap_id, cascade, prune_unused_deps, &plan);
    return build_preview_from_plan(u, &plan, budget, out_preview);
}

static int append_text(char *buf, size_t cap, size_t *pos, const char *s) {
    size_t len = kstrlen(s);
    if (*pos + len >= cap) {
        return -ENOSPC;
    }
    kmemcpy(buf + *pos, s, len);
    *pos += len;
    buf[*pos] = '\0';
    return 0;
}

int pkg_preview_format_summary(const pkg_transaction_preview_t *preview,
                               char *out_buf,
                               size_t buf_cap,
                               size_t *out_len) {
    if (!preview || !out_buf || buf_cap < 64) {
        return -EINVAL;
    }

    size_t pos = 0;
    out_buf[0] = '\0';
    char line[256];

    ksnprintf(line, sizeof(line),
              "OP=%s TARGET=%s STATUS=%d INSTALL=%u UPGRADE=%u REMOVE=%u KEEP_SHARED=%u SKIP_OPT=%u\n",
              (preview->operation == PKG_OP_INSTALL) ? "INSTALL" : "REMOVE",
              preview->target_cap_id,
              preview->status_code,
              (unsigned int)preview->install_count,
              (unsigned int)preview->upgrade_count,
              (unsigned int)preview->remove_count,
              (unsigned int)preview->keep_shared_count,
              (unsigned int)preview->skip_optional_count);
    if (append_text(out_buf, buf_cap, &pos, line) != 0) return -ENOSPC;

    ksnprintf(line, sizeof(line),
              "DOWNLOAD=%llu INSTALLED_DELTA=%lld PEAK_FREE=%llu BASE_DELTA=%lld OPT_DELTA=%lld\n",
              (unsigned long long)preview->total_download_bytes,
              (long long)preview->total_installed_delta_bytes,
              (unsigned long long)preview->peak_required_free_bytes,
              (long long)preview->base_delta_bytes,
              (long long)preview->optional_pack_delta_bytes);
    if (append_text(out_buf, buf_cap, &pos, line) != 0) return -ENOSPC;

    ksnprintf(line, sizeof(line),
              "PERMS=0x%x ELEVATION=%u REBOOT=%u USER_DATA_PROMPT=%u SERVICES=%u FILES=%u\n",
              (unsigned int)preview->combined_perm_scopes,
              preview->requires_elevation ? 1U : 0U,
              preview->requires_reboot ? 1U : 0U,
              preview->requires_user_data_prompt ? 1U : 0U,
              (unsigned int)preview->affected_services_count,
              (unsigned int)preview->affected_files_count);
    if (append_text(out_buf, buf_cap, &pos, line) != 0) return -ENOSPC;

    if (out_len) {
        *out_len = pos;
    }
    return 0;
}
