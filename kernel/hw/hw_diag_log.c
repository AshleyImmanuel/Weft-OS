#include "zefite/hw/hw_diag_log.h"
#include "zefite/lib/kstring.h"

static hw_diag_log_t g_hw_diag_log;

static char ascii_tolower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool is_key_boundary(char c) {
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == ';' || c == ',' || c == '&' || c == '?' ||
            c == '(' || c == '[' || c == '"' || c == '\'');
}

static bool is_val_delim(char c) {
    return (c == '\0' || c == ' ' || c == '\t' || c == '\r' ||
            c == '\n' || c == ';' || c == ',' || c == '&' || c == ')');
}

static bool match_ci_prefix(const char *s, const char *kw, size_t *out_len) {
    size_t i = 0;
    while (kw[i] != '\0') {
        if (s[i] == '\0' || ascii_tolower(s[i]) != kw[i]) {
            return false;
        }
        i++;
    }
    *out_len = i;
    return true;
}

static size_t match_secret_kv_prefix(const char *p) {
    static const char *const k_secret_keys[] = {
        "password",
        "passwd",
        "passphrase",
        "private_key",
        "privkey",
        "credential",
        "api_key",
        "apikey",
        "secret",
        "token",
        "cookie",
        "psk",
        "auth",
        "key"
    };
    const size_t key_count = sizeof(k_secret_keys) / sizeof(k_secret_keys[0]);

    for (size_t i = 0; i < key_count; i++) {
        size_t kw_len = 0;
        if (!match_ci_prefix(p, k_secret_keys[i], &kw_len)) {
            continue;
        }
        size_t pos = kw_len;
        while (p[pos] == ' ') {
            pos++;
        }
        if (p[pos] == '=' || p[pos] == ':') {
            pos++;
            while (p[pos] == ' ') {
                pos++;
            }
            return pos;
        }
    }
    return 0;
}

static size_t match_bearer_prefix(const char *p) {
    size_t kw_len = 0;
    if (match_ci_prefix(p, "bearer ", &kw_len)) {
        size_t pos = kw_len;
        while (p[pos] == ' ') {
            pos++;
        }
        return pos;
    }
    if (match_ci_prefix(p, "authorization:", &kw_len)) {
        size_t pos = kw_len;
        while (p[pos] == ' ') {
            pos++;
        }
        size_t scheme_len = 0;
        if (match_ci_prefix(&p[pos], "bearer ", &scheme_len) ||
            match_ci_prefix(&p[pos], "basic ", &scheme_len)) {
            pos += scheme_len;
            while (p[pos] == ' ') {
                pos++;
            }
        }
        return pos;
    }
    return 0;
}

static bool append_str(char *dst, size_t dst_size, size_t *out_pos, const char *s) {
    while (*s != '\0') {
        if (*out_pos + 1 >= dst_size) {
            return false;
        }
        dst[(*out_pos)++] = *s++;
    }
    return true;
}

int hw_diag_redact_text(const char *src,
                        char *dst,
                        size_t dst_size,
                        bool *out_redacted) {
    if (!src || !dst || dst_size == 0) {
        return -EINVAL;
    }

    bool redacted = false;
    size_t i = 0;
    size_t out = 0;

    while (src[i] != '\0' && out + 1 < dst_size) {
        bool at_boundary = (i == 0) || is_key_boundary(src[i - 1]);
        size_t val_offset = 0;
        if (at_boundary) {
            val_offset = match_secret_kv_prefix(&src[i]);
            if (val_offset == 0) {
                val_offset = match_bearer_prefix(&src[i]);
            }
        }

        if (val_offset > 0) {
            for (size_t k = 0; k < val_offset && out + 1 < dst_size; k++) {
                dst[out++] = src[i + k];
            }
            i += val_offset;

            if (src[i] == '"' || src[i] == '\'') {
                char quote = src[i++];
                while (src[i] != '\0' && src[i] != quote) {
                    i++;
                }
                if (src[i] == quote) {
                    i++;
                }
            } else {
                while (!is_val_delim(src[i])) {
                    i++;
                }
            }

            (void)append_str(dst, dst_size, &out, HW_DIAG_REDACT_TOKEN);
            redacted = true;
            continue;
        }

        dst[out++] = src[i++];
    }

    dst[out] = '\0';
    if (out_redacted) {
        *out_redacted = redacted;
    }
    return EOK;
}

int hw_diag_log_init(hw_diag_log_t *log) {
    if (!log) {
        return -EINVAL;
    }
    kmemset(log, 0, sizeof(*log));
    spinlock_init(&log->lock);
    log->next_seq = 1;
    log->initialized = true;
    return EOK;
}

void hw_diag_log_clear(hw_diag_log_t *log) {
    if (!log || !log->initialized) {
        return;
    }
    spinlock_acquire(&log->lock);
    kmemset(log->entries, 0, sizeof(log->entries));
    log->head = 0;
    log->count = 0;
    log->dropped_count = 0;
    log->redactions_applied = 0;
    spinlock_release(&log->lock);
}

int hw_diag_log_record(hw_diag_log_t *log,
                       hw_diag_level_t level,
                       const char *subsystem,
                       const char *device_name,
                       int error_code,
                       const char *message,
                       uint64_t timestamp_ms) {
    if (!log || !log->initialized || !message) {
        return -EINVAL;
    }

    spinlock_acquire(&log->lock);

    size_t slot;
    if (log->count < HW_DIAG_MAX_ENTRIES) {
        slot = (log->head + log->count) % HW_DIAG_MAX_ENTRIES;
        log->count++;
    } else {
        slot = log->head;
        log->head = (log->head + 1) % HW_DIAG_MAX_ENTRIES;
        log->dropped_count++;
    }

    hw_diag_entry_t *e = &log->entries[slot];
    kmemset(e, 0, sizeof(*e));
    e->seq = log->next_seq++;
    e->timestamp_ms = timestamp_ms;
    e->level = level;
    e->error_code = error_code;
    kstrlcpy(e->subsystem, subsystem ? subsystem : "hw", sizeof(e->subsystem));
    kstrlcpy(e->device_name, device_name ? device_name : "none", sizeof(e->device_name));

    bool did_redact = false;
    hw_diag_redact_text(message, e->message, sizeof(e->message), &did_redact);
    e->redacted = did_redact;
    if (did_redact) {
        log->redactions_applied++;
    }

    spinlock_release(&log->lock);
    return EOK;
}

size_t hw_diag_log_count(const hw_diag_log_t *log) {
    if (!log || !log->initialized) {
        return 0;
    }
    return log->count;
}

int hw_diag_log_get_entry(const hw_diag_log_t *log,
                          size_t index,
                          hw_diag_entry_t *out_entry) {
    if (!log || !log->initialized || !out_entry) {
        return -EINVAL;
    }
    if (index >= log->count) {
        return -ENOENT;
    }
    size_t slot = (log->head + index) % HW_DIAG_MAX_ENTRIES;
    *out_entry = log->entries[slot];
    return EOK;
}

static bool has_prefix(const char *s, const char *prefix) {
    size_t plen = kstrlen(prefix);
    return kstrncmp(s, prefix, plen) == 0;
}

static bool contains_substr(const char *s, const char *sub) {
    size_t slen = kstrlen(sub);
    if (slen == 0) {
        return true;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (kstrncmp(&s[i], sub, slen) == 0) {
            return true;
        }
    }
    return false;
}

int hw_diag_validate_export_path(const char *path) {
    if (!path || path[0] == '\0') {
        return -EINVAL;
    }
    if (kstrlen(path) >= HW_DIAG_PATH_MAX) {
        return -ENAMETOOLONG;
    }
    if (contains_substr(path, "..") || contains_substr(path, "\\")) {
        return -EACCES;
    }
    if (has_prefix(path, "/dev/") || has_prefix(path, "/boot/") ||
        has_prefix(path, "/efi/") || has_prefix(path, "/etc/") ||
        kstrcmp(path, "hda") == 0 || kstrcmp(path, "sda") == 0) {
        return -EACCES;
    }
    if (has_prefix(path, "/var/log/zefite/") ||
        has_prefix(path, "/tmp/diag/") ||
        has_prefix(path, "diag:")) {
        return EOK;
    }
    return -EACCES;
}

int hw_diag_export_bundle(const hw_diag_log_t *log,
                          const char *export_path,
                          char *out_buf,
                          size_t out_cap,
                          hw_diag_export_sink_fn sink_opt,
                          void *sink_ctx,
                          hw_diag_export_result_t *out_res) {
    if (!log || !log->initialized || !out_buf || out_cap < 64 || !out_res) {
        return -EINVAL;
    }

    int path_rc = hw_diag_validate_export_path(export_path);
    if (path_rc != EOK) {
        return path_rc;
    }

    kmemset(out_res, 0, sizeof(*out_res));
    kstrlcpy(out_res->export_path, export_path, sizeof(out_res->export_path));

    size_t pos = 0;
    int hdr_len = ksnprintf(out_buf, out_cap,
                            "ZEFITE_DIAG_BUNDLE v1 entries=%u dropped=%llu redactions=%llu\n",
                            (unsigned int)log->count,
                            (unsigned long long)log->dropped_count,
                            (unsigned long long)log->redactions_applied);
    if (hdr_len < 0) {
        return -EIO;
    }
    pos = ((size_t)hdr_len < out_cap) ? (size_t)hdr_len : (out_cap - 1);

    for (size_t i = 0; i < log->count; i++) {
        hw_diag_entry_t entry;
        if (hw_diag_log_get_entry(log, i, &entry) != EOK) {
            continue;
        }
        /* Re-verify redaction on export as defense in depth */
        char safe_msg[HW_DIAG_MSG_MAX];
        bool re_redacted = false;
        hw_diag_redact_text(entry.message, safe_msg, sizeof(safe_msg), &re_redacted);
        if (entry.redacted || re_redacted) {
            out_res->redactions_verified++;
        }

        if (pos + 2 >= out_cap) {
            return -ENOSPC;
        }
        int line_len = ksnprintf(out_buf + pos, out_cap - pos,
                                 "[%llu][%s][%s][%s][err=%d] %s\n",
                                 (unsigned long long)entry.seq,
                                 hw_diag_level_name(entry.level),
                                 entry.subsystem,
                                 entry.device_name,
                                 entry.error_code,
                                 safe_msg);
        if (line_len < 0) {
            return -EIO;
        }
        if (pos + (size_t)line_len >= out_cap) {
            return -ENOSPC;
        }
        pos += (size_t)line_len;
        out_res->entries_exported++;
    }

    out_res->bytes_written = pos;
    sha256_hash(out_buf, pos, out_res->sha256_digest);
    sha256_to_hex(out_res->sha256_digest, out_res->sha256_hex);

    if (sink_opt) {
        int sink_rc = sink_opt(export_path, out_buf, pos, sink_ctx);
        if (sink_rc != EOK) {
            return sink_rc;
        }
    }

    return EOK;
}

const char *hw_diag_level_name(hw_diag_level_t level) {
    switch (level) {
        case HW_DIAG_LEVEL_INFO:     return "INFO";
        case HW_DIAG_LEVEL_WARN:     return "WARN";
        case HW_DIAG_LEVEL_ERROR:    return "ERROR";
        case HW_DIAG_LEVEL_CRITICAL: return "CRITICAL";
        default:                     return "UNKNOWN";
    }
}

hw_diag_log_t *hw_diag_log_global(void) {
    if (!g_hw_diag_log.initialized) {
        hw_diag_log_init(&g_hw_diag_log);
    }
    return &g_hw_diag_log;
}
