#include "zefite/apps/pkg_update.h"
#include "zefite/kstring.h"

int pkg_update_manager_init(pkg_update_manager_t *mgr) {
    if (!mgr) {
        return -EINVAL;
    }
    kmemset(mgr, 0, sizeof(*mgr));
    return 0;
}

int pkg_update_check(pkg_update_manager_t *mgr,
                     const pkg_txn_store_t *store,
                     const pkg_repo_cache_t *repo_cache,
                     uint64_t current_epoch,
                     pkg_update_candidate_t *out_updates,
                     size_t max_updates,
                     size_t *out_count) {
    if (!mgr || !store || !repo_cache || !out_count) {
        return -EINVAL;
    }
    *out_count = 0;

    int rc = pkg_repo_cache_check_index_freshness(repo_cache, current_epoch, NULL);
    if (rc != 0) {
        return rc;
    }

    mgr->last_check_epoch = current_epoch;

    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active) {
            continue;
        }
        const pkg_repo_entry_t *best = NULL;
        rc = pkg_repo_index_find_best(&repo_cache->index,
                                      inst->manifest.cap_id,
                                      NULL,
                                      store->universe.host_arch,
                                      &store->universe.host_os_ver,
                                      &best);
        if (rc != 0 || !best) {
            continue;
        }
        if (app_contract_version_compare(&best->version, &inst->manifest.version) > 0) {
            if (out_updates && *out_count < max_updates) {
                pkg_update_candidate_t *u = &out_updates[*out_count];
                kmemset(u, 0, sizeof(*u));
                kstrlcpy(u->cap_id, inst->manifest.cap_id, sizeof(u->cap_id));
                u->current_version = inst->manifest.version;
                u->new_version = best->version;
                u->download_size_bytes = best->download_size_bytes;
                u->installed_delta_bytes = (int64_t)best->installed_size_bytes -
                                           (int64_t)inst->manifest.installed_size_bytes;
                u->requires_reboot = inst->manifest.permissions.requires_reboot_for_boundary;
            }
            (*out_count)++;
        }
    }
    return 0;
}

int pkg_update_apply_target(pkg_update_manager_t *mgr,
                            pkg_txn_store_t *store,
                            const pkg_trust_store_t *trust_store,
                            const pkg_repo_cache_t *repo_cache,
                            const char *cap_id,
                            const pkg_archive_bundle_t *bundles,
                            size_t bundle_count,
                            const pkg_txn_options_t *opts,
                            pkg_txn_result_t *out_result) {
    if (!mgr || !store || !trust_store || !repo_cache || !cap_id || !bundles || !out_result) {
        return -EINVAL;
    }
    kmemset(out_result, 0, sizeof(*out_result));

    uint64_t now_epoch = opts ? opts->current_epoch : 0;
    int rc = pkg_repo_cache_check_index_freshness(repo_cache, now_epoch, &out_result->diag);
    if (rc != 0) {
        out_result->status_code = rc;
        return rc;
    }

    const pkg_installed_cap_t *inst = pkg_resolver_find_installed(&store->universe, cap_id);
    if (!inst) {
        out_result->status_code = -ENOENT;
        return -ENOENT;
    }

    const pkg_repo_entry_t *best = NULL;
    rc = pkg_repo_index_find_best(&repo_cache->index,
                                  cap_id,
                                  NULL,
                                  store->universe.host_arch,
                                  &store->universe.host_os_ver,
                                  &best);
    if (rc != 0) {
        out_result->status_code = rc;
        return rc;
    }
    if (app_contract_version_compare(&best->version, &inst->manifest.version) <= 0) {
        out_result->status_code = -EALREADY;
        return -EALREADY;
    }

    /* Register available update bundles into resolver candidate pool if not already present */
    for (size_t i = 0; i < bundle_count; i++) {
        int arc = pkg_resolver_add_candidate(&store->universe, &bundles[i].manifest);
        if (arc != 0 && arc != -EEXIST) {
            out_result->status_code = arc;
            return arc;
        }
    }

    cap_version_constraint_t exact_ver;
    kmemset(&exact_ver, 0, sizeof(exact_ver));
    exact_ver.has_min = true;
    exact_ver.min_version = best->version;

    rc = pkg_txn_apply_install(store, trust_store, cap_id, &exact_ver,
                               bundles, bundle_count, opts, out_result);
    mgr->last_apply_epoch = now_epoch;
    mgr->last_txn_id = out_result->txn_id;
    if (rc == 0) {
        mgr->total_updates_applied += out_result->upgraded_packages;
    } else if (out_result->rolled_back) {
        mgr->total_rollbacks++;
    }
    return rc;
}
