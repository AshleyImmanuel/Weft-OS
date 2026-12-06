#include "zefite/apps/app_sandbox.h"
#include "zefite/kstring.h"

/* Required permission scope bit for each sandbox domain */
static cap_perm_scope_t domain_required_scope(app_sandbox_domain_t domain) {
    switch (domain) {
        case APP_SANDBOX_FS:     return CAP_PERM_FILESYSTEM;
        case APP_SANDBOX_DEVICE: return CAP_PERM_DEVICE;
        case APP_SANDBOX_NET:    return CAP_PERM_NETWORK;
        case APP_SANDBOX_IPC:    return CAP_PERM_IPC;
        default:                 return CAP_PERM_NONE;
    }
}

/* Kernel handle object type bound to each sandbox domain */
static cap_type_t domain_handle_type(app_sandbox_domain_t domain) {
    switch (domain) {
        case APP_SANDBOX_FS:     return CAP_TYPE_FILE;
        case APP_SANDBOX_DEVICE: return CAP_TYPE_FILE;
        case APP_SANDBOX_NET:    return CAP_TYPE_SOCKET;
        case APP_SANDBOX_IPC:    return CAP_TYPE_CHANNEL;
        default:                 return CAP_TYPE_NONE;
    }
}

static bool has_unsafe_chars(const char *s, bool allow_colon) {
    if (!s || s[0] == '\0') {
        return true;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20U || c == 0x7FU || c == '\\' || c == '~' || c == '$' ||
            c == '`' || c == ';' || c == '|' || c == '&' || c == '*' ||
            c == ' ' || (!allow_colon && c == ':')) {
            return true;
        }
    }
    return false;
}

static bool is_safe_canonical_path(const char *path, bool require_dev_prefix) {
    if (!path || path[0] != '/' || has_unsafe_chars(path, false)) {
        return false;
    }
    size_t len = kstrlen(path);
    if (len >= APP_SANDBOX_TARGET_MAX) {
        return false;
    }
    if (require_dev_prefix && kstrncmp(path, "/dev/", 5) != 0) {
        return false;
    }

    for (size_t i = 0; i < len; i++) {
        if (path[i] == '/' && path[i + 1] == '/') {
            return false;
        }
        /* Reject '.' and '..' path components strictly to defeat directory traversal. */
        if (path[i] == '/') {
            const char *seg = path + i + 1;
            if (seg[0] == '.' && (seg[1] == '\0' || seg[1] == '/')) {
                return false;
            }
            if (seg[0] == '.' && seg[1] == '.' && (seg[2] == '\0' || seg[2] == '/')) {
                return false;
            }
        }
    }
    return true;
}

static bool is_safe_network_endpoint(const char *endpoint) {
    if (!endpoint || has_unsafe_chars(endpoint, true)) {
        return false;
    }
    size_t len = kstrlen(endpoint);
    if (len == 0 || len >= APP_SANDBOX_TARGET_MAX) {
        return false;
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (endpoint[i] == '.' && endpoint[i + 1] == '.') {
            return false;
        }
    }
    return true;
}

static bool is_safe_ipc_channel(const char *channel) {
    if (!channel || has_unsafe_chars(channel, false)) {
        return false;
    }
    size_t len = kstrlen(channel);
    if (len == 0 || len >= APP_SANDBOX_TARGET_MAX) {
        return false;
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (channel[i] == '.' && channel[i + 1] == '.') {
            return false;
        }
    }
    return true;
}

static bool path_matches_grant(const char *grant_prefix, const char *req_path) {
    size_t plen = kstrlen(grant_prefix);
    while (plen > 1 && grant_prefix[plen - 1] == '/') {
        plen--;
    }
    if (plen == 1 && grant_prefix[0] == '/') {
        return req_path[0] == '/';
    }
    if (kstrncmp(req_path, grant_prefix, plen) != 0) {
        return false;
    }
    return (req_path[plen] == '\0' || req_path[plen] == '/');
}

static int add_grant_locked(app_sandbox_ctx_t *ctx,
                            app_sandbox_domain_t domain,
                            const char *target,
                            uint32_t rights,
                            handle_t *out_handle) {
    cap_perm_scope_t req_scope = domain_required_scope(domain);
    if (req_scope == CAP_PERM_NONE || (ctx->allowed_scopes & req_scope) == 0) {
        ctx->denied_count++;
        return -EPERM;
    }
    if (rights == CAP_RIGHT_NONE || (rights & ~ctx->max_cap_rights) != 0) {
        ctx->denied_count++;
        return -EPERM;
    }

    if (domain == APP_SANDBOX_FS) {
        if (!is_safe_canonical_path(target, false)) {
            ctx->escape_attempt_count++;
            return -EINVAL;
        }
    } else if (domain == APP_SANDBOX_DEVICE) {
        if (!is_safe_canonical_path(target, true)) {
            ctx->escape_attempt_count++;
            return -EINVAL;
        }
    } else if (domain == APP_SANDBOX_NET) {
        if (!is_safe_network_endpoint(target)) {
            ctx->escape_attempt_count++;
            return -EINVAL;
        }
    } else {
        if (!is_safe_ipc_channel(target)) {
            ctx->escape_attempt_count++;
            return -EINVAL;
        }
    }

    app_sandbox_grant_t *slot = NULL;
    for (size_t i = 0; i < APP_SANDBOX_MAX_GRANTS; i++) {
        if (!ctx->grants[i].active) {
            slot = &ctx->grants[i];
            break;
        }
    }
    if (!slot) {
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    capability_t cap;
    kmemset(&cap, 0, sizeof(cap));
    cap.type = domain_handle_type(domain);
    cap.rights = rights & CAP_RIGHT_ALL;
    /* Keep kernel object pointer NULL for abstract path/endpoint policy grants
     * so handle_close() does not pass a sandbox slot pointer to vfs_close(). */
    cap.object = NULL;

    handle_t h = handle_allocate(&ctx->handles, cap);
    if (h == INVALID_HANDLE) {
        return -ENOSPC;
    }

    slot->active = true;
    slot->revoked = false;
    slot->grant_id = ctx->next_grant_id++;
    slot->cap_handle = h;
    slot->domain = domain;
    slot->rights = cap.rights;
    kstrlcpy(slot->target, target, sizeof(slot->target));

    if (out_handle) {
        *out_handle = h;
    }
    return 0;
}

static int ingest_colon_paths_locked(app_sandbox_ctx_t *ctx,
                                     const char *colon_list,
                                     uint32_t rights) {
    if (!colon_list || colon_list[0] == '\0') {
        return 0;
    }
    char path_buf[APP_SANDBOX_TARGET_MAX];
    size_t idx = 0;
    for (size_t i = 0;; i++) {
        char c = colon_list[i];
        if (c == ':' || c == '\0') {
            if (idx > 0) {
                path_buf[idx] = '\0';
                uint32_t effective_rights = rights & ctx->max_cap_rights;
                if (effective_rights != 0) {
                    int rc = add_grant_locked(ctx, APP_SANDBOX_FS, path_buf, effective_rights, NULL);
                    if (rc != 0) {
                        return rc;
                    }
                }
                idx = 0;
            }
            if (c == '\0') {
                break;
            }
        } else {
            if (idx + 1 >= sizeof(path_buf)) {
                return -ENAMETOOLONG;
            }
            path_buf[idx++] = c;
        }
    }
    return 0;
}

int app_sandbox_create(app_sandbox_ctx_t *ctx,
                       uint32_t sandbox_id,
                       const cap_manifest_t *manifest) {
    if (!ctx || !manifest || manifest->cap_id[0] == '\0') {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    handle_table_init(&ctx->handles);

    ctx->initialized = true;
    ctx->sealed = false;
    ctx->sandbox_id = sandbox_id;
    kstrlcpy(ctx->cap_id, manifest->cap_id, sizeof(ctx->cap_id));
    ctx->allowed_scopes = manifest->permissions.scopes;
    ctx->max_cap_rights = manifest->permissions.cap_rights_mask & CAP_RIGHT_ALL;
    ctx->requires_elevation = manifest->permissions.requires_elevation;
    ctx->next_grant_id = 1;

    if ((ctx->allowed_scopes & CAP_PERM_FILESYSTEM) != 0) {
        int rc = ingest_colon_paths_locked(ctx, manifest->permissions.fs_read_paths, CAP_RIGHT_READ);
        if (rc != 0) {
            app_sandbox_destroy(ctx);
            return rc;
        }
        rc = ingest_colon_paths_locked(ctx, manifest->permissions.fs_write_paths,
                                           CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (rc != 0) {
            app_sandbox_destroy(ctx);
            return rc;
        }
    }
    return 0;
}

int app_sandbox_seal(app_sandbox_ctx_t *ctx) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->sealed = true;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int app_sandbox_destroy(app_sandbox_ctx_t *ctx) {
    if (!ctx) {
        return -EINVAL;
    }
    if (!ctx->initialized) {
        return 0;
    }
    handle_table_destroy(&ctx->handles);
    kmemset(ctx->grants, 0, sizeof(ctx->grants));
    ctx->initialized = false;
    ctx->sealed = false;
    return 0;
}

int app_sandbox_grant_explicit(app_sandbox_ctx_t *ctx,
                               app_sandbox_domain_t domain,
                               const char *target,
                               uint32_t rights,
                               handle_t *out_handle) {
    if (!ctx || !ctx->initialized || !target) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (ctx->sealed) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    int rc = add_grant_locked(ctx, domain, target, rights, out_handle);
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_attenuate(app_sandbox_ctx_t *ctx,
                          handle_t grant_handle,
                          uint32_t rights_to_strip) {
    if (!ctx || !ctx->initialized || grant_handle == INVALID_HANDLE) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    int rc = handle_revoke(&ctx->handles, grant_handle, rights_to_strip);
    if (rc == 0) {
        for (size_t i = 0; i < APP_SANDBOX_MAX_GRANTS; i++) {
            if (ctx->grants[i].active && ctx->grants[i].cap_handle == grant_handle) {
                ctx->grants[i].rights &= ~rights_to_strip;
                break;
            }
        }
    }
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_revoke(app_sandbox_ctx_t *ctx, handle_t grant_handle) {
    if (!ctx || !ctx->initialized || grant_handle == INVALID_HANDLE) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    int rc = handle_close(&ctx->handles, grant_handle);
    for (size_t i = 0; i < APP_SANDBOX_MAX_GRANTS; i++) {
        if (ctx->grants[i].active && ctx->grants[i].cap_handle == grant_handle) {
            ctx->grants[i].revoked = true;
            ctx->grants[i].rights = CAP_RIGHT_NONE;
            break;
        }
    }
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

static int broker_domain_locked(app_sandbox_ctx_t *ctx,
                                app_sandbox_domain_t domain,
                                const char *target,
                                uint32_t requested_rights,
                                handle_t *out_handle) {
    if (requested_rights == CAP_RIGHT_NONE || (requested_rights & ~CAP_RIGHT_ALL) != 0) {
        ctx->denied_count++;
        return -EINVAL;
    }

    cap_perm_scope_t req_scope = domain_required_scope(domain);
    if ((ctx->allowed_scopes & req_scope) == 0) {
        ctx->denied_count++;
        return -EACCES;
    }

    for (size_t i = 0; i < APP_SANDBOX_MAX_GRANTS; i++) {
        const app_sandbox_grant_t *g = &ctx->grants[i];
        if (!g->active || g->revoked || g->domain != domain) {
            continue;
        }
        bool match = false;
        if (domain == APP_SANDBOX_FS) {
            match = path_matches_grant(g->target, target);
        } else {
            match = (kstrcmp(g->target, target) == 0);
        }
        if (!match) {
            continue;
        }

        capability_t cap;
        int rc = handle_lookup(&ctx->handles, g->cap_handle, requested_rights, &cap);
        if (rc == 0 && cap.type == domain_handle_type(domain)) {
            ctx->granted_count++;
            if (out_handle) {
                *out_handle = g->cap_handle;
            }
            return 0;
        }
    }

    ctx->denied_count++;
    return -EACCES;
}

int app_sandbox_broker_fs(app_sandbox_ctx_t *ctx,
                          const char *path,
                          uint32_t requested_rights,
                          handle_t *out_handle) {
    if (!ctx || !ctx->initialized || !path) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!is_safe_canonical_path(path, false)) {
        ctx->escape_attempt_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    int rc = broker_domain_locked(ctx, APP_SANDBOX_FS, path, requested_rights, out_handle);
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_broker_device(app_sandbox_ctx_t *ctx,
                              const char *dev_path,
                              uint32_t requested_rights,
                              handle_t *out_handle) {
    if (!ctx || !ctx->initialized || !dev_path) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!is_safe_canonical_path(dev_path, true)) {
        ctx->escape_attempt_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    int rc = broker_domain_locked(ctx, APP_SANDBOX_DEVICE, dev_path, requested_rights, out_handle);
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_broker_network(app_sandbox_ctx_t *ctx,
                               const char *endpoint,
                               uint32_t requested_rights,
                               handle_t *out_handle) {
    if (!ctx || !ctx->initialized || !endpoint) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!is_safe_network_endpoint(endpoint)) {
        ctx->escape_attempt_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    int rc = broker_domain_locked(ctx, APP_SANDBOX_NET, endpoint, requested_rights, out_handle);
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_broker_ipc(app_sandbox_ctx_t *ctx,
                           const char *channel_name,
                           uint32_t requested_rights,
                           handle_t *out_handle) {
    if (!ctx || !ctx->initialized || !channel_name) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!is_safe_ipc_channel(channel_name)) {
        ctx->escape_attempt_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    int rc = broker_domain_locked(ctx, APP_SANDBOX_IPC, channel_name, requested_rights, out_handle);
    spinlock_irqrestore(&ctx->lock, flags);
    return rc;
}

int app_sandbox_broker_raw_kernel_addr(app_sandbox_ctx_t *ctx, uint64_t addr) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    (void)addr;
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->escape_attempt_count++;
    ctx->denied_count++;
    spinlock_irqrestore(&ctx->lock, flags);
    return -EPERM;
}
