#include "cap_manifest_internal.h"

/* --------------------------------------------------------------------------
 * Shared Validation Helpers
 * -------------------------------------------------------------------------- */

int cap_manifest_fail_validation(cap_manifest_validation_result_t *res,
                                 int err,
                                 const char *field,
                                 const char *detail) {
    if (res) {
        res->error_code = err;
        kstrlcpy(res->field, field ? field : "", sizeof(res->field));
        kstrlcpy(res->detail, detail ? detail : "", sizeof(res->detail));
    }
    return err;
}

bool cap_manifest_is_alnum_char(char c) {
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}

bool cap_manifest_is_valid_id_char(char c) {
    return cap_manifest_is_alnum_char(c) || c == '.' || c == '-' || c == '_';
}

bool cap_manifest_bounded_str_len(const char *s, size_t max_buf, size_t *out_len) {
    if (!s || max_buf == 0) {
        return false;
    }
    for (size_t i = 0; i < max_buf; i++) {
        if (s[i] == '\0') {
            *out_len = i;
            return true;
        }
    }
    return false;
}

bool cap_manifest_is_valid_reverse_dns_id(const char *id, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(id, max_buf, &len)) {
        return false;
    }
    if (len < 3 || len >= max_buf) {
        return false;
    }
    if (!cap_manifest_is_alnum_char(id[0]) || !cap_manifest_is_alnum_char(id[len - 1])) {
        return false;
    }

    bool has_dot = false;
    for (size_t i = 0; i < len; i++) {
        char c = id[i];
        if (!cap_manifest_is_valid_id_char(c)) {
            return false;
        }
        if (c == '.') {
            has_dot = true;
            if (i + 1 < len && id[i + 1] == '.') {
                return false;
            }
        }
    }
    return has_dot;
}

bool cap_manifest_is_valid_nonempty_text(const char *s, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(s, max_buf, &len) || len == 0) {
        return false;
    }
    bool has_printable = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F) {
            return false;
        }
        if (c > 0x20) {
            has_printable = true;
        }
    }
    return has_printable;
}

bool cap_manifest_is_valid_vfs_path(const char *path, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(path, max_buf, &len) || len == 0) {
        return false;
    }
    if (path[0] != '/') {
        return false;
    }
    if (len > 1 && path[len - 1] == '/') {
        return false;
    }

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x21 || c == 0x7F || c == '\\') {
            return false;
        }
        if (c == '/' && i + 1 < len && path[i + 1] == '/') {
            return false;
        }
    }

    /* Reject "." and ".." traversal segments */
    size_t seg_start = 1;
    while (seg_start <= len) {
        size_t seg_end = seg_start;
        while (seg_end < len && path[seg_end] != '/') {
            seg_end++;
        }
        size_t seg_len = seg_end - seg_start;
        if (seg_len == 1 && path[seg_start] == '.') {
            return false;
        }
        if (seg_len == 2 && path[seg_start] == '.' && path[seg_start + 1] == '.') {
            return false;
        }
        if (seg_end == len) {
            break;
        }
        seg_start = seg_end + 1;
    }

    return true;
}

bool cap_manifest_is_valid_path_list(const char *list, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(list, max_buf, &len) || len == 0) {
        return false;
    }

    char segment[CAP_MANIFEST_PATH_MAX];
    size_t pos = 0;
    while (pos <= len) {
        size_t end = pos;
        while (end < len && list[end] != ':') {
            end++;
        }
        size_t seg_len = end - pos;
        if (seg_len == 0 || seg_len >= sizeof(segment)) {
            return false;
        }
        kmemcpy(segment, list + pos, seg_len);
        segment[seg_len] = '\0';
        if (!cap_manifest_is_valid_vfs_path(segment, sizeof(segment))) {
            return false;
        }
        if (end == len) {
            break;
        }
        pos = end + 1;
    }
    return true;
}

bool cap_manifest_is_zero_bytes(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] != 0) {
            return false;
        }
    }
    return true;
}

static bool is_nonzero_version(const app_contract_version_t *v) {
    return v && (v->major != 0 || v->minor != 0 || v->patch != 0);
}

static bool is_valid_version_struct(const app_contract_version_t *v) {
    if (!v) {
        return false;
    }
    size_t pre_len = 0;
    if (!cap_manifest_bounded_str_len(v->prerelease, sizeof(v->prerelease), &pre_len)) {
        return false;
    }
    for (size_t i = 0; i < pre_len; i++) {
        if (!cap_manifest_is_valid_id_char(v->prerelease[i])) {
            return false;
        }
    }
    return true;
}

/* --------------------------------------------------------------------------
 * Initialization & Builder API
 * -------------------------------------------------------------------------- */

int cap_manifest_init_defaults(cap_manifest_t *manifest,
                               const char *cap_id,
                               const char *display_name,
                               const char *publisher_id) {
    if (!manifest || !cap_id || !display_name || !publisher_id) {
        return -EINVAL;
    }

    kmemset(manifest, 0, sizeof(cap_manifest_t));
    manifest->magic = CAP_MANIFEST_MAGIC;
    manifest->schema_version = CAP_MANIFEST_SCHEMA_VERSION;

    kstrlcpy(manifest->cap_id, cap_id, sizeof(manifest->cap_id));
    kstrlcpy(manifest->display_name, display_name, sizeof(manifest->display_name));
    kstrlcpy(manifest->description, display_name, sizeof(manifest->description));

    app_contract_version_init(&manifest->version, 1, 0, 0);
    app_contract_version_init(&manifest->min_os_version, 1, 0, 0);

    manifest->pack_class = CAP_PACK_OPTIONAL;
    manifest->supported_archs = CAP_ARCH_X86_64;
    manifest->update_channel = CAP_CHANNEL_STABLE;

    manifest->removal.behavior = CAP_REMOVAL_STANDARD;
    manifest->removal.retain_shared_deps = true;
    manifest->removal.require_service_stop = true;

    manifest->recovery.rollback_strategy = CAP_ROLLBACK_SNAPSHOT;
    manifest->recovery.health_check_kind = CAP_HEALTH_NONE;
    manifest->recovery.checkpoint_required = true;
    kstrlcpy(manifest->recovery.recovery_instructions,
             "Rollback to previous capability snapshot",
             sizeof(manifest->recovery.recovery_instructions));

    kstrlcpy(manifest->signature.publisher_id, publisher_id, sizeof(manifest->signature.publisher_id));
    return 0;
}

int cap_manifest_add_dependency(cap_manifest_t *manifest,
                                const char *cap_id,
                                cap_dep_kind_t kind,
                                const cap_version_constraint_t *constraint) {
    if (!manifest || !cap_id) {
        return -EINVAL;
    }
    if (manifest->dep_count >= CAP_MANIFEST_MAX_DEPS) {
        return -ENOSPC;
    }

    cap_dependency_entry_t *entry = &manifest->dependencies[manifest->dep_count];
    kmemset(entry, 0, sizeof(*entry));
    kstrlcpy(entry->cap_id, cap_id, sizeof(entry->cap_id));
    entry->kind = kind;
    entry->shared_ref_protected = (kind == CAP_DEP_SHARED_SERVICE);
    if (constraint) {
        entry->constraint = *constraint;
    }

    manifest->dep_count++;
    return 0;
}

int cap_manifest_add_conflict(cap_manifest_t *manifest,
                              const char *cap_id,
                              const cap_version_constraint_t *constraint,
                              const char *reason) {
    if (!manifest || !cap_id) {
        return -EINVAL;
    }
    if (manifest->conflict_count >= CAP_MANIFEST_MAX_CONFLICTS) {
        return -ENOSPC;
    }

    cap_conflict_entry_t *entry = &manifest->conflicts[manifest->conflict_count];
    kmemset(entry, 0, sizeof(*entry));
    kstrlcpy(entry->cap_id, cap_id, sizeof(entry->cap_id));
    if (constraint) {
        entry->constraint = *constraint;
    }
    if (reason) {
        kstrlcpy(entry->reason, reason, sizeof(entry->reason));
    }

    manifest->conflict_count++;
    return 0;
}

int cap_manifest_add_service(cap_manifest_t *manifest,
                             const char *service_name,
                             const char *binary_path,
                             cap_service_startup_t startup_policy,
                             app_restart_policy_t restart_policy,
                             uint32_t max_restarts,
                             uint16_t stop_order) {
    if (!manifest || !service_name || !binary_path) {
        return -EINVAL;
    }
    if (manifest->service_count >= CAP_MANIFEST_MAX_SERVICES) {
        return -ENOSPC;
    }

    cap_service_entry_t *entry = &manifest->services[manifest->service_count];
    kmemset(entry, 0, sizeof(*entry));
    kstrlcpy(entry->service_name, service_name, sizeof(entry->service_name));
    kstrlcpy(entry->binary_path, binary_path, sizeof(entry->binary_path));
    entry->startup_policy = startup_policy;
    entry->restart_policy = restart_policy;
    entry->max_restarts = max_restarts;
    entry->stop_order = stop_order;

    manifest->service_count++;
    return 0;
}

int cap_manifest_add_file(cap_manifest_t *manifest,
                          const char *path,
                          cap_file_role_t role,
                          uint64_t size_bytes,
                          uint16_t mode,
                          const uint8_t sha256[SHA256_DIGEST_SIZE],
                          bool preserve_on_remove) {
    if (!manifest || !path) {
        return -EINVAL;
    }
    if (manifest->file_count >= CAP_MANIFEST_MAX_FILES) {
        return -ENOSPC;
    }

    cap_owned_file_t *entry = &manifest->files[manifest->file_count];
    kmemset(entry, 0, sizeof(*entry));
    kstrlcpy(entry->path, path, sizeof(entry->path));
    entry->role = role;
    entry->size_bytes = size_bytes;
    entry->mode = mode;
    if (sha256) {
        kmemcpy(entry->sha256, sha256, SHA256_DIGEST_SIZE);
    }
    entry->preserve_on_remove = preserve_on_remove;

    manifest->file_count++;
    return 0;
}

/* --------------------------------------------------------------------------
 * Schema Validation Sub-Checks
 * -------------------------------------------------------------------------- */

bool cap_manifest_check_version_constraint(const cap_version_constraint_t *constraint,
                                           const app_contract_version_t *ver) {
    if (!constraint || !ver) {
        return false;
    }
    if (constraint->has_min && app_contract_version_compare(ver, &constraint->min_version) < 0) {
        return false;
    }
    if (constraint->has_max && app_contract_version_compare(ver, &constraint->max_version) >= 0) {
        return false;
    }
    return true;
}

static int validate_version_constraint(const cap_version_constraint_t *c,
                                       cap_manifest_validation_result_t *res,
                                       const char *field) {
    if (c->has_min && (!is_valid_version_struct(&c->min_version) || !is_nonzero_version(&c->min_version))) {
        return cap_manifest_fail_validation(res, -EINVAL, field, "invalid minimum version bound");
    }
    if (c->has_max && (!is_valid_version_struct(&c->max_version) || !is_nonzero_version(&c->max_version))) {
        return cap_manifest_fail_validation(res, -EINVAL, field, "invalid maximum version bound");
    }
    if (c->has_min && c->has_max &&
        app_contract_version_compare(&c->min_version, &c->max_version) >= 0) {
        return cap_manifest_fail_validation(res, -EINVAL, field, "min_version must be strictly less than max_version");
    }
    return 0;
}

static int validate_dependencies_and_conflicts(const cap_manifest_t *m,
                                               cap_manifest_validation_result_t *res) {
    if (m->dep_count > CAP_MANIFEST_MAX_DEPS) {
        return cap_manifest_fail_validation(res, -EOVERFLOW, "dep_count", "dependency count exceeds schema bound");
    }
    if (m->conflict_count > CAP_MANIFEST_MAX_CONFLICTS) {
        return cap_manifest_fail_validation(res, -EOVERFLOW, "conflict_count", "conflict count exceeds schema bound");
    }

    for (uint16_t i = 0; i < m->dep_count; i++) {
        const cap_dependency_entry_t *d = &m->dependencies[i];
        if (!cap_manifest_is_valid_reverse_dns_id(d->cap_id, sizeof(d->cap_id))) {
            return cap_manifest_fail_validation(res, -EINVAL, "dependencies.cap_id", "invalid dependency identifier");
        }
        if (kstrcmp(d->cap_id, m->cap_id) == 0) {
            return cap_manifest_fail_validation(res, -EINVAL, "dependencies.cap_id", "capability cannot depend on itself");
        }
        if (d->kind < CAP_DEP_REQUIRED_RUNTIME || d->kind > CAP_DEP_MUTUALLY_EXCLUSIVE) {
            return cap_manifest_fail_validation(res, -EINVAL, "dependencies.kind", "unknown dependency kind");
        }
        int rc = validate_version_constraint(&d->constraint, res, "dependencies.constraint");
        if (rc != 0) return rc;
        for (uint16_t j = 0; j < i; j++) {
            if (kstrcmp(m->dependencies[j].cap_id, d->cap_id) == 0) {
                return cap_manifest_fail_validation(res, -EEXIST, "dependencies.cap_id", "duplicate dependency entry");
            }
        }
    }

    for (uint16_t i = 0; i < m->conflict_count; i++) {
        const cap_conflict_entry_t *c = &m->conflicts[i];
        if (!cap_manifest_is_valid_reverse_dns_id(c->cap_id, sizeof(c->cap_id))) {
            return cap_manifest_fail_validation(res, -EINVAL, "conflicts.cap_id", "invalid conflict identifier");
        }
        if (kstrcmp(c->cap_id, m->cap_id) == 0) {
            return cap_manifest_fail_validation(res, -EINVAL, "conflicts.cap_id", "capability cannot conflict with itself");
        }
        if (!cap_manifest_is_valid_nonempty_text(c->reason, sizeof(c->reason))) {
            return cap_manifest_fail_validation(res, -EINVAL, "conflicts.reason", "conflict reason must be non-empty");
        }
        int rc = validate_version_constraint(&c->constraint, res, "conflicts.constraint");
        if (rc != 0) return rc;
        for (uint16_t j = 0; j < i; j++) {
            if (kstrcmp(m->conflicts[j].cap_id, c->cap_id) == 0) {
                return cap_manifest_fail_validation(res, -EEXIST, "conflicts.cap_id", "duplicate conflict entry");
            }
        }
        for (uint16_t j = 0; j < m->dep_count; j++) {
            if (m->dependencies[j].kind != CAP_DEP_MUTUALLY_EXCLUSIVE &&
                kstrcmp(m->dependencies[j].cap_id, c->cap_id) == 0) {
                return cap_manifest_fail_validation(res, -EINVAL, "conflicts.cap_id",
                                                    "target declared as both dependency and conflict");
            }
        }
    }

    return 0;
}

static int validate_permissions(const cap_manifest_t *m,
                                cap_manifest_validation_result_t *res) {
    const cap_permission_spec_t *p = &m->permissions;
    if ((p->scopes & ~CAP_PERM_ALL_MASK) != 0) {
        return cap_manifest_fail_validation(res, -EINVAL, "permissions.scopes", "unknown permission scope bits");
    }
    if ((p->cap_rights_mask & ~CAP_RIGHT_ALL) != 0) {
        return cap_manifest_fail_validation(res, -EINVAL, "permissions.cap_rights_mask",
                                            "unknown capability rights bits");
    }
    if (p->scopes == CAP_PERM_NONE && p->cap_rights_mask != CAP_RIGHT_NONE) {
        return cap_manifest_fail_validation(res, -EINVAL, "permissions.cap_rights_mask",
                                            "capability rights specified without any permission scope");
    }

    bool has_read = (p->fs_read_paths[0] != '\0');
    bool has_write = (p->fs_write_paths[0] != '\0');
    if ((p->scopes & CAP_PERM_FILESYSTEM) != 0) {
        if (!has_read && !has_write) {
            return cap_manifest_fail_validation(res, -EINVAL, "permissions.fs_paths",
                                                "filesystem permission requires at least one read or write path");
        }
        if (has_read && !cap_manifest_is_valid_path_list(p->fs_read_paths, sizeof(p->fs_read_paths))) {
            return cap_manifest_fail_validation(res, -EINVAL, "permissions.fs_read_paths",
                                                "malformed or traversing read path");
        }
        if (has_write && !cap_manifest_is_valid_path_list(p->fs_write_paths, sizeof(p->fs_write_paths))) {
            return cap_manifest_fail_validation(res, -EINVAL, "permissions.fs_write_paths",
                                                "malformed or traversing write path");
        }
    } else if (has_read || has_write) {
        return cap_manifest_fail_validation(res, -EINVAL, "permissions.fs_paths",
                                            "filesystem paths declared without CAP_PERM_FILESYSTEM scope");
    }

    if ((p->scopes & CAP_PERM_ADMIN) != 0 && !p->requires_elevation) {
        return cap_manifest_fail_validation(res, -EPERM, "permissions.requires_elevation",
                                            "admin scope requires explicit elevation flag");
    }
    return 0;
}

static int validate_services(const cap_manifest_t *m,
                             cap_manifest_validation_result_t *res) {
    if (m->service_count > CAP_MANIFEST_MAX_SERVICES) {
        return cap_manifest_fail_validation(res, -EOVERFLOW, "service_count", "service count exceeds schema bound");
    }

    for (uint16_t i = 0; i < m->service_count; i++) {
        const cap_service_entry_t *s = &m->services[i];
        size_t name_len = 0;
        if (!cap_manifest_bounded_str_len(s->service_name, sizeof(s->service_name), &name_len) ||
            name_len == 0 ||
            !cap_manifest_is_alnum_char(s->service_name[0]) ||
            !cap_manifest_is_alnum_char(s->service_name[name_len - 1])) {
            return cap_manifest_fail_validation(res, -EINVAL, "services.service_name", "invalid service name");
        }
        for (size_t k = 0; k < name_len; k++) {
            if (!cap_manifest_is_valid_id_char(s->service_name[k])) {
                return cap_manifest_fail_validation(res, -EINVAL, "services.service_name",
                                                    "illegal character in service name");
            }
        }
        if (!cap_manifest_is_valid_vfs_path(s->binary_path, sizeof(s->binary_path))) {
            return cap_manifest_fail_validation(res, -EINVAL, "services.binary_path",
                                                "service binary path must be safe absolute VFS path");
        }
        if (s->startup_policy < CAP_SVC_START_MANUAL || s->startup_policy > CAP_SVC_START_MODE_GATED) {
            return cap_manifest_fail_validation(res, -EINVAL, "services.startup_policy",
                                                "invalid service startup policy");
        }
        if (s->restart_policy < APP_RESTART_NEVER || s->restart_policy > APP_RESTART_ALWAYS) {
            return cap_manifest_fail_validation(res, -EINVAL, "services.restart_policy",
                                                "invalid service restart policy");
        }
        if (s->max_restarts > CAP_MANIFEST_MAX_RESTARTS) {
            return cap_manifest_fail_validation(res, -EINVAL, "services.max_restarts",
                                                "service max_restarts exceeds safe limit");
        }
        for (uint16_t j = 0; j < i; j++) {
            if (kstrcmp(m->services[j].service_name, s->service_name) == 0) {
                return cap_manifest_fail_validation(res, -EEXIST, "services.service_name", "duplicate service name");
            }
        }
    }

    return 0;
}

static int validate_files(const cap_manifest_t *m,
                          cap_manifest_validation_result_t *res) {
    if (m->file_count > CAP_MANIFEST_MAX_FILES) {
        return cap_manifest_fail_validation(res, -EOVERFLOW, "file_count", "owned file count exceeds schema bound");
    }

    uint64_t total_file_bytes = 0;
    for (uint16_t i = 0; i < m->file_count; i++) {
        const cap_owned_file_t *f = &m->files[i];
        if (!cap_manifest_is_valid_vfs_path(f->path, sizeof(f->path))) {
            return cap_manifest_fail_validation(res, -EINVAL, "files.path", "invalid or unsafe file path");
        }
        if (f->role < CAP_FILE_BINARY || f->role > CAP_FILE_DOC) {
            return cap_manifest_fail_validation(res, -EINVAL, "files.role", "invalid file role");
        }
        if (f->mode == 0 || f->mode > 07777U) {
            return cap_manifest_fail_validation(res, -EINVAL, "files.mode", "invalid POSIX file mode");
        }
        if ((f->role == CAP_FILE_BINARY || f->role == CAP_FILE_LIBRARY) && f->size_bytes == 0) {
            return cap_manifest_fail_validation(res, -EINVAL, "files.size_bytes",
                                                "binary or library file size must be > 0");
        }
        if (total_file_bytes > UINT64_MAX - f->size_bytes) {
            return cap_manifest_fail_validation(res, -EOVERFLOW, "files.size_bytes", "file size sum overflow");
        }
        total_file_bytes += f->size_bytes;

        bool needs_digest = (f->role == CAP_FILE_BINARY ||
                             f->role == CAP_FILE_LIBRARY ||
                             f->role == CAP_FILE_SERVICE_UNIT);
        if (needs_digest && cap_manifest_is_zero_bytes(f->sha256, SHA256_DIGEST_SIZE)) {
            return cap_manifest_fail_validation(res, -EBADMSG, "files.sha256",
                                                "executable or service unit missing SHA-256 digest");
        }
        for (uint16_t j = 0; j < i; j++) {
            if (kstrcmp(m->files[j].path, f->path) == 0) {
                return cap_manifest_fail_validation(res, -EEXIST, "files.path", "duplicate owned file path");
            }
        }
    }

    if (total_file_bytes > m->installed_size_bytes) {
        return cap_manifest_fail_validation(res, -EINVAL, "installed_size_bytes",
                                            "owned file total exceeds declared installed_size_bytes");
    }

    return 0;
}

static int validate_removal_and_recovery(const cap_manifest_t *m,
                                         cap_manifest_validation_result_t *res) {
    const cap_removal_plan_t *rm = &m->removal;
    if (rm->behavior < CAP_REMOVAL_STANDARD || rm->behavior > CAP_REMOVAL_PURGE) {
        return cap_manifest_fail_validation(res, -EINVAL, "removal.behavior", "invalid removal behavior");
    }
    if (m->pack_class == CAP_PACK_BASE && rm->behavior != CAP_REMOVAL_PROTECTED_BASE) {
        return cap_manifest_fail_validation(res, -EPERM, "removal.behavior",
                                            "base OS capability must be protected from standard removal");
    }
    if (rm->behavior == CAP_REMOVAL_KEEP_USER_DATA && !rm->prompt_user_data &&
        rm->user_data_path[0] == '\0') {
        return cap_manifest_fail_validation(res, -EINVAL, "removal.user_data_path",
                                            "keep_user_data policy requires user_data_path or prompt_user_data");
    }
    if (rm->user_data_path[0] != '\0' &&
        !cap_manifest_is_valid_vfs_path(rm->user_data_path, sizeof(rm->user_data_path))) {
        return cap_manifest_fail_validation(res, -EINVAL, "removal.user_data_path", "invalid user_data_path");
    }
    if (rm->fallback_mode_id[0] != '\0' &&
        !cap_manifest_is_valid_reverse_dns_id(rm->fallback_mode_id, sizeof(rm->fallback_mode_id))) {
        return cap_manifest_fail_validation(res, -EINVAL, "removal.fallback_mode_id", "invalid fallback mode ID");
    }
    if (m->service_count > 0 && !rm->require_service_stop && rm->behavior != CAP_REMOVAL_PROTECTED_BASE) {
        return cap_manifest_fail_validation(res, -EINVAL, "removal.require_service_stop",
                                            "removable capability with services must stop services before removal");
    }

    const cap_recovery_plan_t *rec = &m->recovery;
    if (rec->rollback_strategy < CAP_ROLLBACK_SNAPSHOT || rec->rollback_strategy > CAP_ROLLBACK_CLEAN_ABORT) {
        return cap_manifest_fail_validation(res, -EINVAL, "recovery.rollback_strategy", "invalid rollback strategy");
    }
    if (rec->health_check_kind < CAP_HEALTH_NONE || rec->health_check_kind > CAP_HEALTH_IPC_ENDPOINT) {
        return cap_manifest_fail_validation(res, -EINVAL, "recovery.health_check_kind", "invalid health check kind");
    }
    if (rec->health_check_kind != CAP_HEALTH_NONE) {
        if (!cap_manifest_is_valid_nonempty_text(rec->health_target, sizeof(rec->health_target))) {
            return cap_manifest_fail_validation(res, -EINVAL, "recovery.health_target",
                                                "health check enabled without target");
        }
        if (rec->health_timeout_ms == 0) {
            return cap_manifest_fail_validation(res, -EINVAL, "recovery.health_timeout_ms",
                                                "health check timeout must be > 0");
        }
    }
    if (!cap_manifest_is_valid_nonempty_text(rec->recovery_instructions, sizeof(rec->recovery_instructions))) {
        return cap_manifest_fail_validation(res, -EINVAL, "recovery.recovery_instructions",
                                            "recovery instructions required");
    }

    return 0;
}

static int validate_signature_and_digest(const cap_manifest_t *m,
                                         cap_manifest_validation_result_t *res) {
    const cap_signature_meta_t *sig = &m->signature;
    if (sig->algorithm <= CAP_SIG_ALG_NONE || sig->algorithm > CAP_SIG_ALG_ECDSA_P256) {
        return cap_manifest_fail_validation(res, -EPERM, "signature.algorithm",
                                            "capability manifest must specify valid signature algorithm");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(sig->publisher_id, sizeof(sig->publisher_id))) {
        return cap_manifest_fail_validation(res, -EINVAL, "signature.publisher_id", "invalid reverse-DNS publisher_id");
    }
    if (!cap_manifest_is_valid_nonempty_text(sig->key_id, sizeof(sig->key_id))) {
        return cap_manifest_fail_validation(res, -EINVAL, "signature.key_id", "signing key_id must be non-empty");
    }
    if (sig->timestamp_epoch == 0) {
        return cap_manifest_fail_validation(res, -EINVAL, "signature.timestamp_epoch",
                                            "signature timestamp must be non-zero");
    }
    if (sig->signature_len == 0 || sig->signature_len > CAP_MANIFEST_SIG_BYTES) {
        return cap_manifest_fail_validation(res, -EINVAL, "signature.signature_len", "invalid signature length");
    }
    if (cap_manifest_is_zero_bytes(sig->signature, sig->signature_len)) {
        return cap_manifest_fail_validation(res, -EPERM, "signature.signature", "signature bytes cannot be all zero");
    }

    uint8_t expected[SHA256_DIGEST_SIZE];
    int rc = cap_manifest_compute_digest(m, expected);
    if (rc != 0) {
        return cap_manifest_fail_validation(res, rc, "signature.manifest_sha256",
                                            "failed to compute manifest digest");
    }
    if (kmemcmp(expected, sig->manifest_sha256, SHA256_DIGEST_SIZE) != 0) {
        return cap_manifest_fail_validation(res, -EBADMSG, "signature.manifest_sha256",
                                            "manifest SHA-256 digest mismatch");
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * Public Validation API
 * -------------------------------------------------------------------------- */

int cap_manifest_validate(const cap_manifest_t *manifest,
                          cap_manifest_validation_result_t *out_result) {
    if (out_result) {
        kmemset(out_result, 0, sizeof(*out_result));
    }
    if (!manifest) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "manifest", "null manifest pointer");
    }
    if (manifest->magic != CAP_MANIFEST_MAGIC) {
        return cap_manifest_fail_validation(out_result, -EBADMSG, "magic", "invalid capability manifest magic");
    }
    if (manifest->schema_version != CAP_MANIFEST_SCHEMA_VERSION) {
        return cap_manifest_fail_validation(out_result, -EPROTONOSUPPORT, "schema_version",
                                            "unsupported manifest schema version");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(manifest->cap_id, sizeof(manifest->cap_id))) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "cap_id", "invalid reverse-DNS capability ID");
    }
    if (!cap_manifest_is_valid_nonempty_text(manifest->display_name, sizeof(manifest->display_name))) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "display_name", "display_name must be non-empty");
    }
    if (!cap_manifest_is_valid_nonempty_text(manifest->description, sizeof(manifest->description))) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "description", "description must be non-empty");
    }
    if (!is_valid_version_struct(&manifest->version) || !is_nonzero_version(&manifest->version)) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "version",
                                            "capability version must be valid and non-zero");
    }
    if (!is_valid_version_struct(&manifest->min_os_version) || !is_nonzero_version(&manifest->min_os_version)) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "min_os_version",
                                            "minimum OS version must be valid and non-zero");
    }
    if (manifest->pack_class < CAP_PACK_BASE || manifest->pack_class > CAP_PACK_DRIVER_EXT) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "pack_class", "unknown package classification");
    }
    if (manifest->supported_archs == CAP_ARCH_NONE || (manifest->supported_archs & ~CAP_ARCH_ANY) != 0) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "supported_archs",
                                            "invalid or empty architecture mask");
    }
    if (manifest->update_channel < CAP_CHANNEL_STABLE || manifest->update_channel > CAP_CHANNEL_LOCAL) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "update_channel", "unknown update channel");
    }
    if (manifest->installed_size_bytes == 0) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "installed_size_bytes", "installed size must be > 0");
    }

    int rc = validate_dependencies_and_conflicts(manifest, out_result);
    if (rc != 0) return rc;

    rc = validate_permissions(manifest, out_result);
    if (rc != 0) return rc;

    rc = validate_services(manifest, out_result);
    if (rc != 0) return rc;

    rc = validate_files(manifest, out_result);
    if (rc != 0) return rc;

    rc = validate_removal_and_recovery(manifest, out_result);
    if (rc != 0) return rc;

    return validate_signature_and_digest(manifest, out_result);
}

int cap_manifest_validate_against_host(const cap_manifest_t *manifest,
                                       cap_manifest_arch_t host_arch,
                                       const app_contract_version_t *host_os_ver,
                                       cap_manifest_validation_result_t *out_result) {
    int rc = cap_manifest_validate(manifest, out_result);
    if (rc != 0) {
        return rc;
    }
    if (!host_os_ver) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "host_os_ver", "null host OS version");
    }
    if (host_arch == CAP_ARCH_NONE || (manifest->supported_archs & (uint32_t)host_arch) == 0) {
        return cap_manifest_fail_validation(out_result, -ENOTSUP, "supported_archs",
                                            "capability does not support host architecture");
    }
    if (!app_contract_is_compatible(&manifest->min_os_version, host_os_ver)) {
        return cap_manifest_fail_validation(out_result, -EPROTONOSUPPORT, "min_os_version",
                                            "host OS runtime version incompatible");
    }
    return 0;
}
