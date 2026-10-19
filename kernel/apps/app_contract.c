#include "zefite/apps/app_contract.h"
#include "zefite/kstring.h"

/* Helper: parse positive decimal integer */
static const char *parse_uint16(const char *p, uint16_t *out) {
    if (!p || !*p || *p < '0' || *p > '9') {
        return NULL;
    }
    uint32_t val = 0;
    while (*p >= '0' && *p <= '9') {
        val = val * 10 + (uint32_t)(*p - '0');
        if (val > 65535) {
            return NULL;
        }
        p++;
    }
    *out = (uint16_t)val;
    return p;
}

/* Helper: format uint16 into string */
static size_t format_uint16(uint16_t val, char *buf, size_t buf_len) {
    char temp[8];
    size_t pos = 0;
    if (val == 0) {
        temp[pos++] = '0';
    } else {
        uint16_t v = val;
        while (v > 0 && pos < sizeof(temp)) {
            temp[pos++] = (char)('0' + (v % 10));
            v /= 10;
        }
    }

    if (pos >= buf_len) {
        return 0;
    }

    for (size_t i = 0; i < pos; i++) {
        buf[i] = temp[pos - 1 - i];
    }
    buf[pos] = '\0';
    return pos;
}

int app_contract_version_init(app_contract_version_t *ver, uint16_t major, uint16_t minor, uint16_t patch) {
    if (!ver) {
        return -EINVAL;
    }
    kmemset(ver, 0, sizeof(app_contract_version_t));
    ver->major = major;
    ver->minor = minor;
    ver->patch = patch;
    return 0;
}

int app_contract_version_parse(app_contract_version_t *ver, const char *ver_str) {
    if (!ver || !ver_str) {
        return -EINVAL;
    }
    kmemset(ver, 0, sizeof(app_contract_version_t));

    const char *p = ver_str;
    p = parse_uint16(p, &ver->major);
    if (!p || *p != '.') {
        return -EINVAL;
    }
    p++; /* skip '.' */

    p = parse_uint16(p, &ver->minor);
    if (!p) {
        return -EINVAL;
    }

    if (*p == '.') {
        p++; /* skip '.' */
        p = parse_uint16(p, &ver->patch);
        if (!p) {
            return -EINVAL;
        }
    }

    /* Check for prerelease label (e.g. -beta, -rc1) */
    if (*p == '-') {
        p++;
        size_t idx = 0;
        while (*p && *p != '+' && idx < (APP_CONTRACT_PRERELEASE_MAX - 1)) {
            ver->prerelease[idx++] = *p++;
        }
        ver->prerelease[idx] = '\0';
    }

    /* Check for build metadata (+build123) */
    if (*p == '+') {
        p++;
        uint16_t b = 0;
        if (parse_uint16(p, &b)) {
            ver->build_num = b;
        }
    }

    return 0;
}

int app_contract_version_format(const app_contract_version_t *ver, char *buf, size_t buf_len) {
    if (!ver || !buf || buf_len < 8) {
        return -EINVAL;
    }

    size_t off = 0;
    size_t written = format_uint16(ver->major, buf + off, buf_len - off);
    if (written == 0) return -ENOMEM;
    off += written;

    if (off + 1 >= buf_len) return -ENOMEM;
    buf[off++] = '.';

    written = format_uint16(ver->minor, buf + off, buf_len - off);
    if (written == 0) return -ENOMEM;
    off += written;

    if (off + 1 >= buf_len) return -ENOMEM;
    buf[off++] = '.';

    written = format_uint16(ver->patch, buf + off, buf_len - off);
    if (written == 0) return -ENOMEM;
    off += written;

    if (ver->prerelease[0] != '\0') {
        if (off + 1 >= buf_len) return -ENOMEM;
        buf[off++] = '-';
        size_t pre_len = kstrlen(ver->prerelease);
        if (off + pre_len >= buf_len) return -ENOMEM;
        kmemcpy(buf + off, ver->prerelease, pre_len);
        off += pre_len;
    }

    buf[off] = '\0';
    return 0;
}

int app_contract_version_compare(const app_contract_version_t *v1, const app_contract_version_t *v2) {
    if (!v1 && !v2) return 0;
    if (!v1) return -1;
    if (!v2) return 1;

    if (v1->major != v2->major) {
        return (v1->major > v2->major) ? 1 : -1;
    }
    if (v1->minor != v2->minor) {
        return (v1->minor > v2->minor) ? 1 : -1;
    }
    if (v1->patch != v2->patch) {
        return (v1->patch > v2->patch) ? 1 : -1;
    }

    /* Prerelease precedence: normal version is greater than prerelease */
    bool v1_pre = (v1->prerelease[0] != '\0');
    bool v2_pre = (v2->prerelease[0] != '\0');
    if (!v1_pre && v2_pre) {
        return 1;
    }
    if (v1_pre && !v2_pre) {
        return -1;
    }
    if (v1_pre && v2_pre) {
        int cmp = kstrcmp(v1->prerelease, v2->prerelease);
        if (cmp != 0) {
            return (cmp > 0) ? 1 : -1;
        }
    }

    if (v1->build_num != v2->build_num) {
        return (v1->build_num > v2->build_num) ? 1 : -1;
    }

    return 0;
}

bool app_contract_is_compatible(const app_contract_version_t *app_min_ver, const app_contract_version_t *runtime_ver) {
    if (!app_min_ver || !runtime_ver) {
        return false;
    }

    /* Pre-1.0: exact major and minor must match */
    if (app_min_ver->major == 0) {
        if (runtime_ver->major != 0 || runtime_ver->minor != app_min_ver->minor) {
            return false;
        }
        return runtime_ver->patch >= app_min_ver->patch;
    }

    /* Post-1.0: Major version must match exactly (SemVer compatibility) */
    if (app_min_ver->major != runtime_ver->major) {
        return false;
    }

    if (runtime_ver->minor > app_min_ver->minor) {
        return true;
    }

    if (runtime_ver->minor == app_min_ver->minor) {
        return runtime_ver->patch >= app_min_ver->patch;
    }

    return false;
}

int app_contract_metadata_init_defaults(app_contract_metadata_t *meta, const char *app_id, const char *name, const char *publisher) {
    if (!meta || !app_id || !name) {
        return -EINVAL;
    }

    kmemset(meta, 0, sizeof(app_contract_metadata_t));
    kstrncpy(meta->app_id, app_id, sizeof(meta->app_id) - 1);
    kstrncpy(meta->name, name, sizeof(meta->name) - 1);
    if (publisher) {
        kstrncpy(meta->publisher_id, publisher, sizeof(meta->publisher_id) - 1);
    } else {
        kstrncpy(meta->publisher_id, "org.zefite.system", sizeof(meta->publisher_id) - 1);
    }

    app_contract_version_init(&meta->version, 1, 0, 0);
    app_contract_version_init(&meta->min_runtime_version, 1, 0, 0);

    meta->type = APP_TYPE_GUI;
    meta->category = APP_CATEGORY_UTILITY;
    meta->restart_policy = APP_RESTART_NEVER;
    meta->max_restarts = 0;
    meta->backoff_ms = 1000;
    meta->memory_limit_kb = 0; /* default */

    kstrncpy(meta->working_dir, "/", sizeof(meta->working_dir) - 1);
    ksnprintf(meta->binary_path, sizeof(meta->binary_path), "/bin/%s", app_id);

    return 0;
}

int app_contract_metadata_validate(const app_contract_metadata_t *meta) {
    if (!meta) {
        return -EINVAL;
    }

    /* Application ID: must be non-empty and formatted with at least one dot */
    size_t id_len = kstrlen(meta->app_id);
    if (id_len < 3 || id_len >= APP_CONTRACT_ID_MAX) {
        return -EINVAL;
    }

    bool has_dot = false;
    for (size_t i = 0; i < id_len; i++) {
        char c = meta->app_id[i];
        if (c == '.') {
            has_dot = true;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return -EINVAL; /* Illegal character in app_id */
        }
    }
    if (!has_dot) {
        return -EINVAL; /* Must follow reverse-DNS convention */
    }

    /* Name check */
    if (kstrlen(meta->name) == 0 || kstrlen(meta->name) >= APP_CONTRACT_NAME_MAX) {
        return -EINVAL;
    }

    /* Publisher ID check */
    if (kstrlen(meta->publisher_id) == 0 || kstrlen(meta->publisher_id) >= APP_CONTRACT_PUB_MAX) {
        return -EINVAL;
    }

    /* Execution entry: must either have binary_path or in-kernel entry_fn */
    if (kstrlen(meta->binary_path) == 0 && meta->entry_fn == NULL) {
        return -EINVAL;
    }

    /* Version validity */
    if (meta->version.major == 0 && meta->version.minor == 0 && meta->version.patch == 0) {
        return -EINVAL;
    }

    /* Restart policy validity */
    if (meta->restart_policy != APP_RESTART_NEVER && meta->max_restarts > 100) {
        return -EINVAL;
    }

    return 0;
}

int app_contract_lifecycle_init(app_contract_lifecycle_ctx_t *ctx, const app_contract_metadata_t *meta, uint32_t instance_id) {
    if (!ctx || !meta) {
        return -EINVAL;
    }

    int rc = app_contract_metadata_validate(meta);
    if (rc != 0) {
        return rc;
    }

    kmemset(ctx, 0, sizeof(app_contract_lifecycle_ctx_t));
    kmemcpy(&ctx->metadata, meta, sizeof(app_contract_metadata_t));
    ctx->instance_id = instance_id;
    ctx->current_state = APP_LIFECYCLE_INSTALLED;
    ctx->previous_state = APP_LIFECYCLE_UNINSTALLED;
    ctx->restart_tracker.max_restarts = meta->max_restarts;
    ctx->restart_tracker.backoff_delay_ms = meta->backoff_ms;
    spinlock_init(&ctx->lock);

    return 0;
}

bool app_contract_lifecycle_can_transition(app_lifecycle_state_t from, app_lifecycle_state_t to) {
    switch (from) {
        case APP_LIFECYCLE_UNINSTALLED:
            return (to == APP_LIFECYCLE_INSTALLED);

        case APP_LIFECYCLE_INSTALLED:
            return (to == APP_LIFECYCLE_STARTING || to == APP_LIFECYCLE_UNINSTALLED);

        case APP_LIFECYCLE_STARTING:
            return (to == APP_LIFECYCLE_RUNNING || to == APP_LIFECYCLE_STOPPING || to == APP_LIFECYCLE_CRASHED);

        case APP_LIFECYCLE_RUNNING:
            return (to == APP_LIFECYCLE_SUSPENDED || to == APP_LIFECYCLE_STOPPING || to == APP_LIFECYCLE_CRASHED);

        case APP_LIFECYCLE_SUSPENDED:
            return (to == APP_LIFECYCLE_RUNNING || to == APP_LIFECYCLE_STOPPING || to == APP_LIFECYCLE_CRASHED);

        case APP_LIFECYCLE_STOPPING:
            return (to == APP_LIFECYCLE_STOPPED || to == APP_LIFECYCLE_CRASHED);

        case APP_LIFECYCLE_STOPPED:
            return (to == APP_LIFECYCLE_STARTING || to == APP_LIFECYCLE_UNINSTALLED);

        case APP_LIFECYCLE_CRASHED:
            return (to == APP_LIFECYCLE_STARTING || to == APP_LIFECYCLE_STOPPED || to == APP_LIFECYCLE_UNINSTALLED);

        default:
            return false;
    }
}

int app_contract_lifecycle_transition(app_contract_lifecycle_ctx_t *ctx, app_lifecycle_state_t new_state) {
    if (!ctx) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (!app_contract_lifecycle_can_transition(ctx->current_state, new_state)) {
        spinlock_release(&ctx->lock);
        return -EINVAL;
    }

    ctx->previous_state = ctx->current_state;
    ctx->current_state = new_state;
    spinlock_release(&ctx->lock);

    return 0;
}

int app_contract_lifecycle_handle_exit(app_contract_lifecycle_ctx_t *ctx, int exit_code, bool crashed, uint64_t now_ms) {
    if (!ctx) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    ctx->exit_code = exit_code;
    ctx->crashed = crashed;
    ctx->termination_time_ms = now_ms;

    app_lifecycle_state_t next = (crashed || exit_code != 0) ? APP_LIFECYCLE_CRASHED : APP_LIFECYCLE_STOPPED;
    if (ctx->current_state != APP_LIFECYCLE_STOPPING) {
        ctx->previous_state = ctx->current_state;
    }
    ctx->current_state = next;
    spinlock_release(&ctx->lock);

    return 0;
}

bool app_contract_lifecycle_should_restart(const app_contract_lifecycle_ctx_t *ctx) {
    if (!ctx) {
        return false;
    }

    if (ctx->metadata.restart_policy == APP_RESTART_NEVER) {
        return false;
    }

    if (ctx->restart_tracker.restart_count >= ctx->restart_tracker.max_restarts) {
        return false;
    }

    if (ctx->metadata.restart_policy == APP_RESTART_ON_FAILURE) {
        return (ctx->crashed || ctx->exit_code != 0);
    }

    if (ctx->metadata.restart_policy == APP_RESTART_ALWAYS) {
        return true;
    }

    return false;
}

int app_contract_lifecycle_trigger_restart(app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms) {
    if (!ctx) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (!app_contract_lifecycle_should_restart(ctx)) {
        spinlock_release(&ctx->lock);
        return -EPERM;
    }

    ctx->restart_tracker.restart_count++;
    ctx->restart_tracker.last_restart_timestamp_ms = now_ms;
    ctx->previous_state = ctx->current_state;
    ctx->current_state = APP_LIFECYCLE_STARTING;
    ctx->crashed = false;
    ctx->exit_code = 0;
    spinlock_release(&ctx->lock);

    return 0;
}

int app_contract_lifecycle_record_heartbeat(app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms) {
    if (!ctx) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    ctx->last_heartbeat_ms = now_ms;
    spinlock_release(&ctx->lock);

    return 0;
}

bool app_contract_lifecycle_is_healthy(const app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms, uint64_t timeout_ms) {
    if (!ctx) {
        return false;
    }

    if (ctx->current_state != APP_LIFECYCLE_RUNNING) {
        return false;
    }

    if (ctx->last_heartbeat_ms == 0) {
        return true; /* Heartbeat not yet initialized */
    }

    if (now_ms < ctx->last_heartbeat_ms) {
        return true; /* Monotonic clock anomaly safeguard */
    }

    return (now_ms - ctx->last_heartbeat_ms) <= timeout_ms;
}

/* Fletcher-32 based 32-bit checksum for IPC envelope integrity */
uint32_t app_ipc_calculate_checksum(const app_ipc_envelope_t *env) {
    if (!env) {
        return 0;
    }

    uint16_t sum1 = 0xffff;
    uint16_t sum2 = 0xffff;

    /* Include header fields before payload */
    const uint8_t *p = (const uint8_t *)env;
    size_t header_bytes = (size_t)((const uint8_t *)&env->payload - (const uint8_t *)env);

    for (size_t i = 0; i < header_bytes; i++) {
        sum1 += p[i];
        sum2 += sum1;
    }

    /* Include payload */
    uint32_t payload_bytes = env->payload_size;
    if (payload_bytes > APP_IPC_MAX_PAYLOAD) {
        payload_bytes = APP_IPC_MAX_PAYLOAD;
    }

    for (size_t i = 0; i < payload_bytes; i++) {
        sum1 += env->payload[i];
        sum2 += sum1;
    }

    return ((uint32_t)sum2 << 16) | (uint32_t)sum1;
}

int app_ipc_envelope_init(app_ipc_envelope_t *env, const char *sender_id, const char *target_id, uint16_t msg_id, uint32_t flags) {
    if (!env || !sender_id || !target_id) {
        return -EINVAL;
    }

    kmemset(env, 0, sizeof(app_ipc_envelope_t));
    env->magic = APP_IPC_MAGIC;
    env->protocol_version = APP_IPC_PROTOCOL_VERSION;
    env->msg_id = msg_id;
    env->flags = flags;
    env->sequence_num = 1;

    kstrncpy(env->sender_id, sender_id, sizeof(env->sender_id) - 1);
    kstrncpy(env->target_id, target_id, sizeof(env->target_id) - 1);

    env->checksum = app_ipc_calculate_checksum(env);
    return 0;
}

int app_ipc_envelope_pack(app_ipc_envelope_t *env, const void *data, uint32_t size) {
    if (!env) {
        return -EINVAL;
    }

    if (size > APP_IPC_MAX_PAYLOAD) {
        return -EMSGSIZE;
    }

    if (size > 0 && !data) {
        return -EINVAL;
    }

    if (size > 0) {
        kmemcpy(env->payload, data, size);
    }
    env->payload_size = size;
    env->checksum = app_ipc_calculate_checksum(env);

    return 0;
}

int app_ipc_envelope_validate(const app_ipc_envelope_t *env) {
    if (!env) {
        return -EINVAL;
    }

    if (env->magic != APP_IPC_MAGIC) {
        return -EBADMSG;
    }

    if (env->protocol_version != APP_IPC_PROTOCOL_VERSION) {
        return -EPROTONOSUPPORT;
    }

    if (env->payload_size > APP_IPC_MAX_PAYLOAD) {
        return -EMSGSIZE;
    }

    if (kstrlen(env->sender_id) == 0 || kstrlen(env->target_id) == 0) {
        return -EINVAL;
    }

    uint32_t expected = app_ipc_calculate_checksum(env);
    if (env->checksum != expected) {
        return -EILSEQ;
    }

    return 0;
}
