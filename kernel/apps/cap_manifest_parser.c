#include "cap_manifest_internal.h"

typedef struct cap_enum_map {
    const char *name;
    uint32_t value;
} cap_enum_map_t;

static const cap_enum_map_t g_pack_class_map[] = {
    { "base",     CAP_PACK_BASE },
    { "optional", CAP_PACK_OPTIONAL },
    { "mode",     CAP_PACK_MODE },
    { "ai",       CAP_PACK_AI_PLATFORM },
    { "driver",   CAP_PACK_DRIVER_EXT }
};

static const cap_enum_map_t g_channel_map[] = {
    { "stable",  CAP_CHANNEL_STABLE },
    { "lts",     CAP_CHANNEL_LTS },
    { "beta",    CAP_CHANNEL_BETA },
    { "nightly", CAP_CHANNEL_NIGHTLY },
    { "local",   CAP_CHANNEL_LOCAL }
};

static const cap_enum_map_t g_arch_map[] = {
    { "x86_64",  CAP_ARCH_X86_64 },
    { "arm64",   CAP_ARCH_ARM64 },
    { "riscv64", CAP_ARCH_RISCV64 },
    { "any",     CAP_ARCH_ANY }
};

static const cap_enum_map_t g_perm_scope_map[] = {
    { "filesystem", CAP_PERM_FILESYSTEM },
    { "network",    CAP_PERM_NETWORK },
    { "device",     CAP_PERM_DEVICE },
    { "service",    CAP_PERM_SERVICE },
    { "admin",      CAP_PERM_ADMIN },
    { "ipc",        CAP_PERM_IPC },
    { "display",    CAP_PERM_DISPLAY },
    { "ai_broker",  CAP_PERM_AI_BROKER }
};

static const cap_enum_map_t g_dep_kind_map[] = {
    { "required",  CAP_DEP_REQUIRED_RUNTIME },
    { "optional",  CAP_DEP_OPTIONAL_INTEGRATION },
    { "shared",    CAP_DEP_SHARED_SERVICE },
    { "exclusive", CAP_DEP_MUTUALLY_EXCLUSIVE }
};

static const cap_enum_map_t g_svc_startup_map[] = {
    { "manual",     CAP_SVC_START_MANUAL },
    { "on_demand",  CAP_SVC_START_ON_DEMAND },
    { "auto_boot",  CAP_SVC_START_AUTO_BOOT },
    { "mode_gated", CAP_SVC_START_MODE_GATED }
};

static const cap_enum_map_t g_restart_map[] = {
    { "never",      APP_RESTART_NEVER },
    { "on_failure", APP_RESTART_ON_FAILURE },
    { "always",     APP_RESTART_ALWAYS }
};

static const cap_enum_map_t g_file_role_map[] = {
    { "binary",       CAP_FILE_BINARY },
    { "library",      CAP_FILE_LIBRARY },
    { "config",       CAP_FILE_CONFIG },
    { "data",         CAP_FILE_DATA },
    { "service_unit", CAP_FILE_SERVICE_UNIT },
    { "doc",          CAP_FILE_DOC }
};

static const cap_enum_map_t g_removal_map[] = {
    { "standard",       CAP_REMOVAL_STANDARD },
    { "protected_base", CAP_REMOVAL_PROTECTED_BASE },
    { "keep_user_data", CAP_REMOVAL_KEEP_USER_DATA },
    { "purge",          CAP_REMOVAL_PURGE }
};

static const cap_enum_map_t g_rollback_map[] = {
    { "snapshot",         CAP_ROLLBACK_SNAPSHOT },
    { "previous_version", CAP_ROLLBACK_PREVIOUS_VERSION },
    { "disable_feature",  CAP_ROLLBACK_DISABLE_FEATURE },
    { "clean_abort",      CAP_ROLLBACK_CLEAN_ABORT }
};

static const cap_enum_map_t g_health_map[] = {
    { "none",         CAP_HEALTH_NONE },
    { "service_ping", CAP_HEALTH_SERVICE_PING },
    { "file_verify",  CAP_HEALTH_FILE_VERIFY },
    { "ipc_endpoint", CAP_HEALTH_IPC_ENDPOINT }
};

static const cap_enum_map_t g_sig_alg_map[] = {
    { "ed25519",        CAP_SIG_ALG_ED25519 },
    { "rsa_pss_sha256", CAP_SIG_ALG_RSA_PSS_SHA256 },
    { "ecdsa_p256",     CAP_SIG_ALG_ECDSA_P256 }
};

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int lookup_enum(const cap_enum_map_t *table, size_t count, const char *name, uint32_t *out) {
    if (!name || !out) {
        return -EINVAL;
    }
    for (size_t i = 0; i < count; i++) {
        if (kstrcmp(table[i].name, name) == 0) {
            *out = table[i].value;
            return 0;
        }
    }
    return -EINVAL;
}

static int parse_flag_list(const cap_enum_map_t *table, size_t count, const char *val, uint32_t *out_mask) {
    char tmp[128];
    size_t len = kstrlen(val);
    if (len == 0 || len >= sizeof(tmp)) {
        return -EINVAL;
    }
    kstrlcpy(tmp, val, sizeof(tmp));

    uint32_t mask = 0;
    char *p = tmp;
    while (*p) {
        char *comma = kstrchr(p, ',');
        if (comma) {
            *comma = '\0';
        }
        uint32_t flag = 0;
        if (lookup_enum(table, count, p, &flag) != 0) {
            return -EINVAL;
        }
        mask |= flag;
        if (!comma) {
            break;
        }
        p = comma + 1;
        if (*p == '\0') {
            return -EINVAL;
        }
    }
    *out_mask = mask;
    return (mask != 0) ? 0 : -EINVAL;
}

static int parse_u64_str(const char *s, int base, uint64_t *out) {
    if (!s || !*s) {
        return -EINVAL;
    }
    if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) {
            return -EINVAL;
        }
    }
    uint64_t val = 0;
    while (*s) {
        uint64_t digit = 0;
        char c = *s++;
        if (c >= '0' && c <= '9') {
            digit = (uint64_t)(c - '0');
        } else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = (uint64_t)(10 + c - 'a');
        } else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = (uint64_t)(10 + c - 'A');
        } else {
            return -EINVAL;
        }
        if (digit >= (uint64_t)base) {
            return -EINVAL;
        }
        if (val > (UINT64_MAX - digit) / (uint64_t)base) {
            return -EOVERFLOW;
        }
        val = val * (uint64_t)base + digit;
    }
    *out = val;
    return 0;
}

static int parse_hex_bytes(const char *hex, uint8_t *out, size_t max_bytes, size_t *out_len) {
    if (!hex || !out) {
        return -EINVAL;
    }
    size_t len = kstrlen(hex);
    if (len == 0 || (len % 2) != 0 || (len / 2) > max_bytes) {
        return -EINVAL;
    }
    for (size_t i = 0; i < len; i += 2) {
        uint8_t byte = 0;
        for (size_t j = 0; j < 2; j++) {
            char c = hex[i + j];
            uint8_t nibble;
            if (c >= '0' && c <= '9') nibble = (uint8_t)(c - '0');
            else if (c >= 'a' && c <= 'f') nibble = (uint8_t)(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') nibble = (uint8_t)(10 + c - 'A');
            else return -EINVAL;
            byte = (uint8_t)((byte << 4) | nibble);
        }
        out[i / 2] = byte;
    }
    if (out_len) {
        *out_len = len / 2;
    }
    return 0;
}

static int parse_bool_str(const char *s, bool *out) {
    if (!s || !out) {
        return -EINVAL;
    }
    if (kstrcmp(s, "1") == 0 || kstrcmp(s, "true") == 0) {
        *out = true;
        return 0;
    }
    if (kstrcmp(s, "0") == 0 || kstrcmp(s, "false") == 0) {
        *out = false;
        return 0;
    }
    return -EINVAL;
}

static size_t split_pipes(char *buf, char **parts, size_t max_parts) {
    if (max_parts == 0) {
        return 0;
    }
    size_t count = 0;
    char *p = buf;
    parts[count++] = p;
    while (*p) {
        if (*p == '|') {
            *p = '\0';
            if (count >= max_parts) {
                return count + 1;
            }
            parts[count++] = p + 1;
        }
        p++;
    }
    return count;
}

static int parse_dep_line(cap_manifest_t *m, char *val) {
    char *parts[5];
    size_t n = split_pipes(val, parts, 4);
    if (n < 2 || n > 4) {
        return -EINVAL;
    }

    uint32_t kind = 0;
    if (lookup_enum(g_dep_kind_map, ARRAY_COUNT(g_dep_kind_map), parts[0], &kind) != 0) {
        return -EINVAL;
    }

    cap_version_constraint_t vc;
    kmemset(&vc, 0, sizeof(vc));
    if (n >= 3 && parts[2][0] != '\0') {
        if (kstrncmp(parts[2], ">=", 2) != 0) return -EINVAL;
        if (app_contract_version_parse(&vc.min_version, parts[2] + 2) != 0) return -EINVAL;
        vc.has_min = true;
    }
    if (n == 4 && parts[3][0] != '\0') {
        if (parts[3][0] != '<') return -EINVAL;
        if (app_contract_version_parse(&vc.max_version, parts[3] + 1) != 0) return -EINVAL;
        vc.has_max = true;
    }

    return cap_manifest_add_dependency(m, parts[1], (cap_dep_kind_t)kind, &vc);
}

static int parse_service_line(cap_manifest_t *m, char *val) {
    char *parts[7];
    if (split_pipes(val, parts, 6) != 6) {
        return -EINVAL;
    }

    uint32_t sp = 0, rp = 0;
    if (lookup_enum(g_svc_startup_map, ARRAY_COUNT(g_svc_startup_map), parts[2], &sp) != 0) {
        return -EINVAL;
    }
    if (lookup_enum(g_restart_map, ARRAY_COUNT(g_restart_map), parts[3], &rp) != 0) {
        return -EINVAL;
    }

    uint64_t max_r = 0, stop_ord = 0;
    if (parse_u64_str(parts[4], 10, &max_r) != 0 || max_r > CAP_MANIFEST_MAX_RESTARTS) return -EINVAL;
    if (parse_u64_str(parts[5], 10, &stop_ord) != 0 || stop_ord > UINT16_MAX) return -EINVAL;

    return cap_manifest_add_service(m, parts[0], parts[1],
                                    (cap_service_startup_t)sp, (app_restart_policy_t)rp,
                                    (uint32_t)max_r, (uint16_t)stop_ord);
}

static int parse_file_line(cap_manifest_t *m, char *val) {
    char *parts[7];
    if (split_pipes(val, parts, 6) != 6) {
        return -EINVAL;
    }

    uint32_t role = 0;
    if (lookup_enum(g_file_role_map, ARRAY_COUNT(g_file_role_map), parts[1], &role) != 0) {
        return -EINVAL;
    }

    uint64_t size_b = 0, mode_o = 0;
    if (parse_u64_str(parts[2], 10, &size_b) != 0) return -EINVAL;
    if (parse_u64_str(parts[3], 8, &mode_o) != 0 || mode_o > 07777U) return -EINVAL;

    uint8_t digest[SHA256_DIGEST_SIZE];
    kmemset(digest, 0, sizeof(digest));
    if (parts[4][0] != '\0' && kstrcmp(parts[4], "-") != 0) {
        size_t dlen = 0;
        if (parse_hex_bytes(parts[4], digest, sizeof(digest), &dlen) != 0 || dlen != SHA256_DIGEST_SIZE) {
            return -EINVAL;
        }
    }

    bool preserve = false;
    if (parse_bool_str(parts[5], &preserve) != 0) {
        return -EINVAL;
    }

    return cap_manifest_add_file(m, parts[0], (cap_file_role_t)role,
                                 size_b, (uint16_t)mode_o, digest, preserve);
}

static int parse_removal_line(cap_manifest_t *m, char *val) {
    char *parts[7];
    if (split_pipes(val, parts, 6) != 6) {
        return -EINVAL;
    }

    uint32_t behavior = 0;
    if (lookup_enum(g_removal_map, ARRAY_COUNT(g_removal_map), parts[0], &behavior) != 0) {
        return -EINVAL;
    }
    m->removal.behavior = (cap_removal_behavior_t)behavior;

    if (parse_bool_str(parts[1], &m->removal.retain_shared_deps) != 0) return -EINVAL;
    if (parse_bool_str(parts[2], &m->removal.prompt_user_data) != 0) return -EINVAL;
    if (parse_bool_str(parts[3], &m->removal.require_service_stop) != 0) return -EINVAL;
    kstrlcpy(m->removal.user_data_path, parts[4], sizeof(m->removal.user_data_path));
    kstrlcpy(m->removal.fallback_mode_id, parts[5], sizeof(m->removal.fallback_mode_id));
    return 0;
}

static int parse_recovery_line(cap_manifest_t *m, char *val) {
    char *parts[7];
    if (split_pipes(val, parts, 6) != 6) {
        return -EINVAL;
    }

    uint32_t rollback = 0, health = 0;
    if (lookup_enum(g_rollback_map, ARRAY_COUNT(g_rollback_map), parts[0], &rollback) != 0) return -EINVAL;
    if (lookup_enum(g_health_map, ARRAY_COUNT(g_health_map), parts[1], &health) != 0) return -EINVAL;
    m->recovery.rollback_strategy = (cap_rollback_strategy_t)rollback;
    m->recovery.health_check_kind = (cap_health_check_kind_t)health;

    kstrlcpy(m->recovery.health_target, parts[2], sizeof(m->recovery.health_target));
    uint64_t timeout = 0;
    if (parse_u64_str(parts[3], 10, &timeout) != 0 || timeout > UINT32_MAX) return -EINVAL;
    m->recovery.health_timeout_ms = (uint32_t)timeout;

    if (parse_bool_str(parts[4], &m->recovery.checkpoint_required) != 0) return -EINVAL;
    kstrlcpy(m->recovery.recovery_instructions, parts[5], sizeof(m->recovery.recovery_instructions));
    return 0;
}

static int parse_sig_line(cap_manifest_t *m, char *val) {
    char *parts[6];
    if (split_pipes(val, parts, 5) != 5) {
        return -EINVAL;
    }

    uint32_t alg = 0;
    if (lookup_enum(g_sig_alg_map, ARRAY_COUNT(g_sig_alg_map), parts[0], &alg) != 0) {
        return -EINVAL;
    }
    m->signature.algorithm = (cap_sig_algorithm_t)alg;

    kstrlcpy(m->signature.publisher_id, parts[1], sizeof(m->signature.publisher_id));
    kstrlcpy(m->signature.key_id, parts[2], sizeof(m->signature.key_id));

    uint64_t ts = 0;
    if (parse_u64_str(parts[3], 10, &ts) != 0) {
        return -EINVAL;
    }
    m->signature.timestamp_epoch = ts;

    size_t sig_len = 0;
    if (parse_hex_bytes(parts[4], m->signature.signature, CAP_MANIFEST_SIG_BYTES, &sig_len) != 0) {
        return -EINVAL;
    }
    m->signature.signature_len = (uint16_t)sig_len;
    return 0;
}

typedef struct parse_singleton_state {
    bool saw_cap_id;
    bool saw_removal;
    bool saw_recovery;
    bool saw_sig;
    bool saw_digest;
} parse_singleton_state_t;

static int dispatch_kv_entry(cap_manifest_t *m,
                             const char *key,
                             char *val,
                             parse_singleton_state_t *seen) {
    uint32_t enum_val = 0;

    if (kstrcmp(key, "cap_id") == 0) {
        if (seen->saw_cap_id) return -EEXIST;
        seen->saw_cap_id = true;
        kstrlcpy(m->cap_id, val, sizeof(m->cap_id));
        return 0;
    }
    if (kstrcmp(key, "display_name") == 0) {
        kstrlcpy(m->display_name, val, sizeof(m->display_name));
        return 0;
    }
    if (kstrcmp(key, "description") == 0) {
        kstrlcpy(m->description, val, sizeof(m->description));
        return 0;
    }
    if (kstrcmp(key, "version") == 0) {
        return app_contract_version_parse(&m->version, val);
    }
    if (kstrcmp(key, "min_os_version") == 0) {
        return app_contract_version_parse(&m->min_os_version, val);
    }
    if (kstrcmp(key, "pack_class") == 0) {
        int rc = lookup_enum(g_pack_class_map, ARRAY_COUNT(g_pack_class_map), val, &enum_val);
        if (rc == 0) m->pack_class = (cap_manifest_pack_class_t)enum_val;
        return rc;
    }
    if (kstrcmp(key, "archs") == 0) {
        return parse_flag_list(g_arch_map, ARRAY_COUNT(g_arch_map), val, &m->supported_archs);
    }
    if (kstrcmp(key, "channel") == 0) {
        int rc = lookup_enum(g_channel_map, ARRAY_COUNT(g_channel_map), val, &enum_val);
        if (rc == 0) m->update_channel = (cap_update_channel_t)enum_val;
        return rc;
    }
    if (kstrcmp(key, "download_size") == 0) {
        return parse_u64_str(val, 10, &m->download_size_bytes);
    }
    if (kstrcmp(key, "installed_size") == 0) {
        return parse_u64_str(val, 10, &m->installed_size_bytes);
    }
    if (kstrcmp(key, "staging_size") == 0) {
        return parse_u64_str(val, 10, &m->staging_size_bytes);
    }
    if (kstrcmp(key, "perm_scopes") == 0) {
        if (kstrcmp(val, "none") == 0) {
            m->permissions.scopes = CAP_PERM_NONE;
            return 0;
        }
        return parse_flag_list(g_perm_scope_map, ARRAY_COUNT(g_perm_scope_map), val, &m->permissions.scopes);
    }
    if (kstrcmp(key, "perm_rights") == 0) {
        uint64_t r = 0;
        int rc = parse_u64_str(val, 16, &r);
        if (rc == 0 && r > UINT32_MAX) rc = -EOVERFLOW;
        if (rc == 0) m->permissions.cap_rights_mask = (uint32_t)r;
        return rc;
    }
    if (kstrcmp(key, "perm_fs_read") == 0) {
        kstrlcpy(m->permissions.fs_read_paths, val, sizeof(m->permissions.fs_read_paths));
        return 0;
    }
    if (kstrcmp(key, "perm_fs_write") == 0) {
        kstrlcpy(m->permissions.fs_write_paths, val, sizeof(m->permissions.fs_write_paths));
        return 0;
    }
    if (kstrcmp(key, "perm_net_policy") == 0) {
        kstrlcpy(m->permissions.network_policy_note, val, sizeof(m->permissions.network_policy_note));
        return 0;
    }
    if (kstrcmp(key, "perm_elevation") == 0) {
        return parse_bool_str(val, &m->permissions.requires_elevation);
    }
    if (kstrcmp(key, "perm_reboot") == 0) {
        return parse_bool_str(val, &m->permissions.requires_reboot_for_boundary);
    }
    if (kstrcmp(key, "dep") == 0) {
        return parse_dep_line(m, val);
    }
    if (kstrcmp(key, "conflict") == 0) {
        char *parts[3];
        if (split_pipes(val, parts, 2) != 2) return -EINVAL;
        return cap_manifest_add_conflict(m, parts[0], NULL, parts[1]);
    }
    if (kstrcmp(key, "service") == 0) {
        return parse_service_line(m, val);
    }
    if (kstrcmp(key, "file") == 0) {
        return parse_file_line(m, val);
    }
    if (kstrcmp(key, "removal") == 0) {
        if (seen->saw_removal) return -EEXIST;
        seen->saw_removal = true;
        return parse_removal_line(m, val);
    }
    if (kstrcmp(key, "recovery") == 0) {
        if (seen->saw_recovery) return -EEXIST;
        seen->saw_recovery = true;
        return parse_recovery_line(m, val);
    }
    if (kstrcmp(key, "sig") == 0) {
        if (seen->saw_sig) return -EEXIST;
        seen->saw_sig = true;
        return parse_sig_line(m, val);
    }
    if (kstrcmp(key, "digest") == 0) {
        if (seen->saw_digest) return -EEXIST;
        size_t dlen = 0;
        int rc = parse_hex_bytes(val, m->signature.manifest_sha256, SHA256_DIGEST_SIZE, &dlen);
        if (rc == 0 && dlen != SHA256_DIGEST_SIZE) return -EINVAL;
        if (rc == 0) seen->saw_digest = true;
        return rc;
    }
    return -EINVAL;
}

int cap_manifest_parse_kv(cap_manifest_t *manifest,
                          const char *text,
                          size_t text_len,
                          cap_manifest_validation_result_t *out_result) {
    if (out_result) {
        kmemset(out_result, 0, sizeof(*out_result));
    }
    if (!manifest || !text || text_len == 0) {
        return cap_manifest_fail_validation(out_result, -EINVAL, "text", "empty or null manifest text");
    }
    if (text_len > CAP_MANIFEST_MAX_TEXT_BYTES) {
        return cap_manifest_fail_validation(out_result, -E2BIG, "text", "manifest text exceeds maximum size");
    }

    kmemset(manifest, 0, sizeof(*manifest));
    manifest->magic = CAP_MANIFEST_MAGIC;
    manifest->schema_version = CAP_MANIFEST_SCHEMA_VERSION;

    char line[512];
    size_t pos = 0;
    parse_singleton_state_t seen;
    kmemset(&seen, 0, sizeof(seen));

    while (pos < text_len) {
        size_t end = pos;
        while (end < text_len && text[end] != '\n' && text[end] != '\r') {
            if (text[end] == '\0') {
                return cap_manifest_fail_validation(out_result, -EILSEQ, "text", "embedded NUL byte in manifest text");
            }
            end++;
        }

        size_t line_len = end - pos;
        if (line_len >= sizeof(line)) {
            return cap_manifest_fail_validation(out_result, -E2BIG, "line", "manifest line exceeds buffer bound");
        }

        if (line_len > 0) {
            kmemcpy(line, text + pos, line_len);
            line[line_len] = '\0';

            if (line[0] != '#') {
                char *eq = kstrchr(line, '=');
                if (!eq || eq == line || eq[1] == '\0') {
                    return cap_manifest_fail_validation(out_result, -EINVAL, "line", "malformed key=value line");
                }
                *eq = '\0';
                int rc = dispatch_kv_entry(manifest, line, eq + 1, &seen);
                if (rc != 0) {
                    return cap_manifest_fail_validation(out_result, rc, line, "invalid or duplicate manifest key/value");
                }
            }
        }

        pos = end;
        while (pos < text_len && (text[pos] == '\n' || text[pos] == '\r')) {
            pos++;
        }
    }

    if (!seen.saw_digest) {
        return cap_manifest_fail_validation(out_result, -EBADMSG, "digest",
                                            "signed manifest text missing canonical SHA-256 digest");
    }

    return cap_manifest_validate(manifest, out_result);
}
