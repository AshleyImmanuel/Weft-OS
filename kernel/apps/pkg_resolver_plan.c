#include "zefite/apps/pkg_resolver.h"
#include "zefite/kstring.h"

/* --------------------------------------------------------------------------
 * Shared Plan Diagnostic & Step Emission Helpers
 * -------------------------------------------------------------------------- */

static int fail_plan(pkg_resolution_plan_t *plan,
                     int err,
                     const char *conflict_id,
                     const char *detail) {
    if (plan) {
        plan->status_code = err;
        kstrlcpy(plan->conflict_cap_id, conflict_id ? conflict_id : "", sizeof(plan->conflict_cap_id));
        kstrlcpy(plan->detail, detail ? detail : "", sizeof(plan->detail));
    }
    return err;
}

static int append_plan_step(pkg_resolution_plan_t *plan, const pkg_plan_step_t *step) {
    if (plan->step_count >= PKG_RESOLVER_MAX_PLAN_STEPS) {
        return fail_plan(plan, -ENOSPC, step->cap_id, "resolution plan exceeds step limit");
    }
    for (size_t i = 0; i < plan->step_count; i++) {
        if (kstrcmp(plan->steps[i].cap_id, step->cap_id) == 0) {
            return 0; /* Already emitted in topological order */
        }
    }
    plan->steps[plan->step_count++] = *step;
    plan->total_download_bytes += step->download_bytes;
    plan->total_installed_delta_bytes += step->installed_delta_bytes;
    if (step->staging_bytes > plan->total_staging_bytes) {
        plan->total_staging_bytes = step->staging_bytes;
    }
    return 0;
}

/* --------------------------------------------------------------------------
 * Install Solver Context (3-Color DFS + Multi-Constraint Selection)
 * -------------------------------------------------------------------------- */

typedef enum dfs_color {
    DFS_UNVISITED = 0,
    DFS_VISITING,
    DFS_VISITED
} dfs_color_t;

typedef struct install_node {
    bool active;
    dfs_color_t color;
    const cap_manifest_t *manifest;
    bool already_installed;
    bool is_upgrade;
    bool explicitly_requested;
    cap_dep_kind_t reason_dep_kind;
    uint64_t prev_installed_size;
} install_node_t;

typedef struct install_solver_ctx {
    const pkg_resolver_universe_t *u;
    pkg_resolution_plan_t *plan;
    install_node_t nodes[PKG_RESOLVER_MAX_PLAN_STEPS];
    size_t node_count;
} install_solver_ctx_t;

static install_node_t *find_install_node(install_solver_ctx_t *ctx, const char *cap_id) {
    for (size_t i = 0; i < ctx->node_count; i++) {
        if (ctx->nodes[i].active && kstrcmp(ctx->nodes[i].manifest->cap_id, cap_id) == 0) {
            return &ctx->nodes[i];
        }
    }
    return NULL;
}

static bool host_supports_manifest(const pkg_resolver_universe_t *u, const cap_manifest_t *m) {
    return (m->supported_archs & (uint32_t)u->host_arch) != 0 &&
           app_contract_is_compatible(&m->min_os_version, &u->host_os_ver);
}

static bool manifest_pairs_conflict(const cap_manifest_t *a, const cap_manifest_t *b) {
    for (uint16_t i = 0; i < a->conflict_count; i++) {
        const cap_conflict_entry_t *c = &a->conflicts[i];
        if (kstrcmp(c->cap_id, b->cap_id) == 0 &&
            cap_manifest_check_version_constraint(&c->constraint, &b->version)) {
            return true;
        }
    }
    for (uint16_t i = 0; i < a->dep_count; i++) {
        const cap_dependency_entry_t *d = &a->dependencies[i];
        if (d->kind == CAP_DEP_MUTUALLY_EXCLUSIVE &&
            kstrcmp(d->cap_id, b->cap_id) == 0 &&
            cap_manifest_check_version_constraint(&d->constraint, &b->version)) {
            return true;
        }
    }
    return false;
}

static bool check_candidate_against_installed_conflicts(const install_solver_ctx_t *ctx,
                                                      const cap_manifest_t *cand,
                                                      const char **out_conflict_id) {
    for (size_t i = 0; i < ctx->u->installed_count; i++) {
        const pkg_installed_cap_t *inst = &ctx->u->installed[i];
        if (!inst->active || kstrcmp(inst->manifest.cap_id, cand->cap_id) == 0) {
            continue;
        }
        if (manifest_pairs_conflict(cand, &inst->manifest) ||
            manifest_pairs_conflict(&inst->manifest, cand)) {
            if (out_conflict_id) *out_conflict_id = inst->manifest.cap_id;
            return true;
        }
    }
    for (size_t i = 0; i < ctx->node_count; i++) {
        const cap_manifest_t *other = ctx->nodes[i].manifest;
        if (kstrcmp(other->cap_id, cand->cap_id) == 0) {
            continue;
        }
        if (manifest_pairs_conflict(cand, other) || manifest_pairs_conflict(other, cand)) {
            if (out_conflict_id) *out_conflict_id = other->cap_id;
            return true;
        }
    }
    return false;
}

/* Check all existing installed & planned dependents' constraints on target cap_id */
static bool satisfies_existing_plan_constraints(const install_solver_ctx_t *ctx,
                                              const cap_manifest_t *cand) {
    for (size_t i = 0; i < ctx->node_count; i++) {
        const cap_manifest_t *m = ctx->nodes[i].manifest;
        for (uint16_t d = 0; d < m->dep_count; d++) {
            const cap_dependency_entry_t *dep = &m->dependencies[d];
            if ((dep->kind == CAP_DEP_REQUIRED_RUNTIME || dep->kind == CAP_DEP_SHARED_SERVICE) &&
                kstrcmp(dep->cap_id, cand->cap_id) == 0 &&
                !cap_manifest_check_version_constraint(&dep->constraint, &cand->version)) {
                return false;
            }
        }
    }
    return true;
}

static const cap_manifest_t *select_best_candidate(const install_solver_ctx_t *ctx,
                                                   const char *cap_id,
                                                   const cap_version_constraint_t *constraint,
                                                   bool *out_saw_id,
                                                   bool *out_saw_host_ok) {
    const cap_manifest_t *best = NULL;
    *out_saw_id = false;
    *out_saw_host_ok = false;

    for (size_t i = 0; i < ctx->u->candidate_count; i++) {
        const cap_manifest_t *m = &ctx->u->candidates[i];
        if (kstrcmp(m->cap_id, cap_id) != 0) {
            continue;
        }
        *out_saw_id = true;
        if (!host_supports_manifest(ctx->u, m)) {
            continue;
        }
        *out_saw_host_ok = true;
        if (constraint && !cap_manifest_check_version_constraint(constraint, &m->version)) {
            continue;
        }
        if (!satisfies_existing_plan_constraints(ctx, m)) {
            continue;
        }
        if (!best || app_contract_version_compare(&m->version, &best->version) > 0) {
            best = m;
        }
    }
    return best;
}

static int resolve_install_dfs(install_solver_ctx_t *ctx,
                               const char *cap_id,
                               const cap_version_constraint_t *constraint,
                               bool explicit_req,
                               cap_dep_kind_t reason_kind) {
    install_node_t *existing = find_install_node(ctx, cap_id);
    if (existing) {
        if (existing->color == DFS_VISITING) {
            return fail_plan(ctx->plan, -EDEADLK, cap_id, "dependency cycle detected");
        }
        if (constraint && !cap_manifest_check_version_constraint(constraint, &existing->manifest->version)) {
            /* Attempt upgrade from candidates if existing was already installed */
            if (!existing->already_installed) {
                return fail_plan(ctx->plan, -EPROTONOSUPPORT, cap_id,
                                 "conflicting version constraints across dependencies");
            }
        } else {
            return 0;
        }
    }

    const pkg_installed_cap_t *inst = pkg_resolver_find_installed(ctx->u, cap_id);
    const cap_manifest_t *chosen = NULL;
    bool already_installed = false;
    bool is_upgrade = false;
    uint64_t prev_size = 0;

    if (inst && (!constraint || cap_manifest_check_version_constraint(constraint, &inst->manifest.version))) {
        chosen = &inst->manifest;
        already_installed = true;
    } else {
        bool saw_id = false, saw_host = false;
        chosen = select_best_candidate(ctx, cap_id, constraint, &saw_id, &saw_host);
        if (!chosen) {
            if (!saw_id) {
                return fail_plan(ctx->plan, -ENOENT, cap_id, "missing required capability");
            }
            if (!saw_host) {
                return fail_plan(ctx->plan, -ENOTSUP, cap_id,
                                 "no candidate compatible with host arch/OS");
            }
            return fail_plan(ctx->plan, -EPROTONOSUPPORT, cap_id,
                             "no candidate satisfies version constraints");
        }
        if (inst) {
            if (app_contract_version_compare(&chosen->version, &inst->manifest.version) <= 0) {
                return fail_plan(ctx->plan, -EPROTONOSUPPORT, cap_id,
                                 "installed version incompatible and no newer upgrade available");
            }
            is_upgrade = true;
            prev_size = inst->manifest.installed_size_bytes;
        }
    }

    const char *conflict_id = NULL;
    if (check_candidate_against_installed_conflicts(ctx, chosen, &conflict_id)) {
        return fail_plan(ctx->plan, -EEXIST, conflict_id,
                         "capability conflicts with installed or planned package");
    }

    install_node_t *node = existing;
    if (!node) {
        if (ctx->node_count >= PKG_RESOLVER_MAX_PLAN_STEPS) {
            return fail_plan(ctx->plan, -ENOSPC, cap_id, "install graph exceeds capacity");
        }
        node = &ctx->nodes[ctx->node_count++];
        kmemset(node, 0, sizeof(*node));
        node->active = true;
    }
    node->color = DFS_VISITING;
    node->manifest = chosen;
    node->already_installed = already_installed;
    node->is_upgrade = is_upgrade;
    node->explicitly_requested = explicit_req;
    node->reason_dep_kind = reason_kind;
    node->prev_installed_size = prev_size;

    for (uint16_t i = 0; i < chosen->dep_count; i++) {
        const cap_dependency_entry_t *dep = &chosen->dependencies[i];
        if (dep->kind == CAP_DEP_MUTUALLY_EXCLUSIVE) {
            continue; /* Enforced via conflict checks */
        }

        if (dep->kind == CAP_DEP_OPTIONAL_INTEGRATION) {
            pkg_resolution_plan_t *orig_plan = ctx->plan;
            pkg_resolution_plan_t probe_plan = *orig_plan;
            install_solver_ctx_t probe_ctx = *ctx;
            probe_ctx.plan = &probe_plan;
            int opt_rc = resolve_install_dfs(&probe_ctx, dep->cap_id, &dep->constraint, false, dep->kind);
            if (opt_rc == 0) {
                *ctx = probe_ctx;
                ctx->plan = orig_plan;
                *orig_plan = probe_plan;
            } else {
                pkg_plan_step_t skip;
                kmemset(&skip, 0, sizeof(skip));
                kstrlcpy(skip.cap_id, dep->cap_id, sizeof(skip.cap_id));
                skip.action = PKG_ACTION_SKIP_OPTIONAL;
                skip.reason_dep_kind = CAP_DEP_OPTIONAL_INTEGRATION;
                int arc = append_plan_step(ctx->plan, &skip);
                if (arc != 0) return arc;
            }
            continue;
        }

        int rc = resolve_install_dfs(ctx, dep->cap_id, &dep->constraint, false, dep->kind);
        if (rc != 0) {
            return rc;
        }
    }

    node->color = DFS_VISITED;
    if (!node->already_installed) {
        pkg_plan_step_t step;
        kmemset(&step, 0, sizeof(step));
        kstrlcpy(step.cap_id, chosen->cap_id, sizeof(step.cap_id));
        step.version = chosen->version;
        step.action = node->is_upgrade ? PKG_ACTION_UPGRADE : PKG_ACTION_INSTALL;
        step.reason_dep_kind = node->reason_dep_kind;
        step.explicitly_requested = node->explicitly_requested;
        step.download_bytes = chosen->download_size_bytes;
        step.installed_delta_bytes = (int64_t)chosen->installed_size_bytes - (int64_t)node->prev_installed_size;
        step.staging_bytes = chosen->staging_size_bytes;
        return append_plan_step(ctx->plan, &step);
    }

    return 0;
}

int pkg_resolver_plan_install(const pkg_resolver_universe_t *u,
                              const char *target_cap_id,
                              const cap_version_constraint_t *constraint,
                              pkg_resolution_plan_t *out_plan) {
    if (!u || !target_cap_id || !out_plan) {
        return -EINVAL;
    }

    kmemset(out_plan, 0, sizeof(*out_plan));
    out_plan->operation = PKG_OP_INSTALL;
    kstrlcpy(out_plan->target_cap_id, target_cap_id, sizeof(out_plan->target_cap_id));

    install_solver_ctx_t ctx;
    kmemset(&ctx, 0, sizeof(ctx));
    ctx.u = u;
    ctx.plan = out_plan;

    int rc = resolve_install_dfs(&ctx, target_cap_id, constraint, true, CAP_DEP_REQUIRED_RUNTIME);
    if (rc != 0) {
        out_plan->status_code = rc;
    }
    return rc;
}

/* --------------------------------------------------------------------------
 * Removal Solver (Reverse Dependents + Shared Service Protection)
 * -------------------------------------------------------------------------- */

typedef struct remove_solver_ctx {
    const pkg_resolver_universe_t *u;
    pkg_resolution_plan_t *plan;
    bool marked_remove[PKG_RESOLVER_MAX_INSTALLED];
    dfs_color_t color[PKG_RESOLVER_MAX_INSTALLED];
    bool cascade;
} remove_solver_ctx_t;

static int find_installed_index(const pkg_resolver_universe_t *u, const char *cap_id) {
    for (size_t i = 0; i < u->installed_count; i++) {
        if (u->installed[i].active && kstrcmp(u->installed[i].manifest.cap_id, cap_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool is_protected_base(const cap_manifest_t *m) {
    return m->pack_class == CAP_PACK_BASE ||
           m->removal.behavior == CAP_REMOVAL_PROTECTED_BASE;
}

static uint32_t remaining_dependents_count(const remove_solver_ctx_t *ctx, size_t target_idx) {
    const char *target_id = ctx->u->installed[target_idx].manifest.cap_id;
    uint32_t count = 0;
    for (size_t i = 0; i < ctx->u->installed_count; i++) {
        if (!ctx->u->installed[i].active || ctx->marked_remove[i] || i == target_idx) {
            continue;
        }
        const cap_manifest_t *m = &ctx->u->installed[i].manifest;
        for (uint16_t d = 0; d < m->dep_count; d++) {
            const cap_dependency_entry_t *dep = &m->dependencies[d];
            if ((dep->kind == CAP_DEP_REQUIRED_RUNTIME || dep->kind == CAP_DEP_SHARED_SERVICE) &&
                kstrcmp(dep->cap_id, target_id) == 0) {
                count++;
                break;
            }
        }
    }
    return count;
}

static int mark_remove_dfs(remove_solver_ctx_t *ctx, size_t idx, bool explicit_target) {
    const pkg_installed_cap_t *inst = &ctx->u->installed[idx];
    if (is_protected_base(&inst->manifest)) {
        return fail_plan(ctx->plan, -EPERM, inst->manifest.cap_id,
                         "base or protected capability cannot be removed");
    }
    if (ctx->color[idx] == DFS_VISITED) {
        return 0;
    }
    if (ctx->color[idx] == DFS_VISITING) {
        return fail_plan(ctx->plan, -EDEADLK, inst->manifest.cap_id,
                         "cycle in installed dependency graph");
    }

    ctx->color[idx] = DFS_VISITING;

    /* Process reverse dependents before removing this capability */
    for (size_t i = 0; i < ctx->u->installed_count; i++) {
        if (!ctx->u->installed[i].active || i == idx || ctx->marked_remove[i]) {
            continue;
        }
        const cap_manifest_t *other = &ctx->u->installed[i].manifest;
        for (uint16_t d = 0; d < other->dep_count; d++) {
            const cap_dependency_entry_t *dep = &other->dependencies[d];
            if ((dep->kind == CAP_DEP_REQUIRED_RUNTIME || dep->kind == CAP_DEP_SHARED_SERVICE) &&
                kstrcmp(dep->cap_id, inst->manifest.cap_id) == 0) {
                if (!ctx->cascade) {
                    return fail_plan(ctx->plan, -EBUSY, other->cap_id,
                                     "capability still required by installed dependent");
                }
                int rc = mark_remove_dfs(ctx, i, false);
                if (rc != 0) {
                    return rc;
                }
                break;
            }
        }
    }

    ctx->color[idx] = DFS_VISITED;
    ctx->marked_remove[idx] = true;

    pkg_plan_step_t step;
    kmemset(&step, 0, sizeof(step));
    kstrlcpy(step.cap_id, inst->manifest.cap_id, sizeof(step.cap_id));
    step.version = inst->manifest.version;
    step.action = PKG_ACTION_REMOVE;
    step.explicitly_requested = explicit_target;
    step.installed_delta_bytes = -(int64_t)inst->manifest.installed_size_bytes;
    return append_plan_step(ctx->plan, &step);
}

int pkg_resolver_plan_remove(const pkg_resolver_universe_t *u,
                             const char *target_cap_id,
                             bool cascade,
                             bool prune_unused_deps,
                             pkg_resolution_plan_t *out_plan) {
    if (!u || !target_cap_id || !out_plan) {
        return -EINVAL;
    }

    kmemset(out_plan, 0, sizeof(*out_plan));
    out_plan->operation = PKG_OP_REMOVE;
    kstrlcpy(out_plan->target_cap_id, target_cap_id, sizeof(out_plan->target_cap_id));

    int target_idx = find_installed_index(u, target_cap_id);
    if (target_idx < 0) {
        return fail_plan(out_plan, -ENOENT, target_cap_id, "capability is not installed");
    }

    remove_solver_ctx_t ctx;
    kmemset(&ctx, 0, sizeof(ctx));
    ctx.u = u;
    ctx.plan = out_plan;
    ctx.cascade = cascade;

    int rc = mark_remove_dfs(&ctx, (size_t)target_idx, true);
    if (rc != 0) {
        return rc;
    }

    /* Evaluate dependencies of removed nodes for shared-service retention or safe pruning */
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < u->installed_count; i++) {
            if (!u->installed[i].active || ctx.marked_remove[i]) {
                continue;
            }
            const pkg_installed_cap_t *cand = &u->installed[i];
            /* Check whether any removed node depended on cand */
            bool referenced_by_removed = false;
            cap_dep_kind_t ref_kind = CAP_DEP_REQUIRED_RUNTIME;
            for (size_t r = 0; r < u->installed_count; r++) {
                if (!ctx.marked_remove[r]) continue;
                const cap_manifest_t *rm = &u->installed[r].manifest;
                for (uint16_t d = 0; d < rm->dep_count; d++) {
                    if ((rm->dependencies[d].kind == CAP_DEP_REQUIRED_RUNTIME ||
                         rm->dependencies[d].kind == CAP_DEP_SHARED_SERVICE) &&
                        kstrcmp(rm->dependencies[d].cap_id, cand->manifest.cap_id) == 0) {
                        referenced_by_removed = true;
                        ref_kind = rm->dependencies[d].kind;
                        break;
                    }
                }
                if (referenced_by_removed) break;
            }
            if (!referenced_by_removed) {
                continue;
            }

            uint32_t remaining_refs = remaining_dependents_count(&ctx, i);
            if (!prune_unused_deps ||
                remaining_refs > 0 ||
                cand->explicitly_installed ||
                is_protected_base(&cand->manifest)) {
                pkg_plan_step_t keep;
                kmemset(&keep, 0, sizeof(keep));
                kstrlcpy(keep.cap_id, cand->manifest.cap_id, sizeof(keep.cap_id));
                keep.version = cand->manifest.version;
                keep.action = PKG_ACTION_KEEP_SHARED;
                keep.reason_dep_kind = ref_kind;
                keep.dependents_after = remaining_refs;
                rc = append_plan_step(out_plan, &keep);
                if (rc != 0) return rc;
            } else {
                ctx.marked_remove[i] = true;
                changed = true;
                pkg_plan_step_t prune;
                kmemset(&prune, 0, sizeof(prune));
                kstrlcpy(prune.cap_id, cand->manifest.cap_id, sizeof(prune.cap_id));
                prune.version = cand->manifest.version;
                prune.action = PKG_ACTION_REMOVE;
                prune.reason_dep_kind = ref_kind;
                prune.installed_delta_bytes = -(int64_t)cand->manifest.installed_size_bytes;
                rc = append_plan_step(out_plan, &prune);
                if (rc != 0) return rc;
            }
        }
    }

    return 0;
}
