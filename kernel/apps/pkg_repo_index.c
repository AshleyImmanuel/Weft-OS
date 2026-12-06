#include "zefite/apps/pkg_repo.h"
#include "cap_manifest_internal.h"

/* --------------------------------------------------------------------------
 * Internal Validation & Canonical Digest Helpers
 * -------------------------------------------------------------------------- */

static bool is_safe_rel_path(const char *path, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(path, max_buf, &len) || len == 0) {
        return false;
    }
    if (path[0] == '/' || path[len - 1] == '/') {
        return false;
    }

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x21 || c == 0x7F || c == '\\' || c == ':') {
            return false;
        }
        if (c == '/' && i + 1 < len && path[i + 1] == '/') {
            return false;
        }
    }

    size_t seg_start = 0;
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

static void feed_u16_le(sha256_ctx_t *ctx, uint16_t v) {
    uint8_t le[2] = { (uint8_t)(v & 0xFFU), (uint8_t)((v >> 8) & 0xFFU) };
    sha256_update(ctx, le, sizeof(le));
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

static void feed_str_le(sha256_ctx_t *ctx, const char *s, size_t max_buf) {
    size_t len = 0;
    if (!cap_manifest_bounded_str_len(s, max_buf, &len)) {
        len = max_buf;
    }
    feed_u32_le(ctx, (uint32_t)len);
    if (len > 0) {
        sha256_update(ctx, s, len);
    }
}

static void feed_ver_le(sha256_ctx_t *ctx, const app_contract_version_t *v) {
    feed_u16_le(ctx, v->major);
    feed_u16_le(ctx, v->minor);
    feed_u16_le(ctx, v->patch);
    feed_str_le(ctx, v->prerelease, sizeof(v->prerelease));
    feed_u32_le(ctx, v->build_num);
}

/* --------------------------------------------------------------------------
 * Index Initialization, Building & Canonical Digest
 * -------------------------------------------------------------------------- */

int pkg_repo_index_init(pkg_repo_index_t *index,
                        const char *repo_id,
                        cap_update_channel_t channel,
                        uint64_t serial,
                        uint64_t issued_epoch,
                        uint64_t expires_epoch) {
    if (!index || !repo_id) {
        return -EINVAL;
    }
    kmemset(index, 0, sizeof(*index));
    index->magic = PKG_REPO_INDEX_MAGIC;
    index->schema_version = PKG_REPO_INDEX_SCHEMA_VERSION;
    kstrlcpy(index->repo_id, repo_id, sizeof(index->repo_id));
    index->channel = channel;
    index->serial = serial;
    index->issued_epoch = issued_epoch;
    index->expires_epoch = expires_epoch;
    return 0;
}

int pkg_repo_index_add_entry(pkg_repo_index_t *index, const pkg_repo_entry_t *entry) {
    if (!index || !entry) {
        return -EINVAL;
    }
    if (index->entry_count >= PKG_REPO_MAX_ENTRIES) {
        return -ENOSPC;
    }
    index->entries[index->entry_count++] = *entry;
    return 0;
}

int pkg_repo_index_compute_digest(const pkg_repo_index_t *index,
                                  uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    if (!index || !out_sha256) {
        return -EINVAL;
    }
    if (index->entry_count > PKG_REPO_MAX_ENTRIES) {
        return -EOVERFLOW;
    }

    sha256_ctx_t ctx;
    sha256_init(&ctx);

    feed_u32_le(&ctx, index->magic);
    feed_u16_le(&ctx, index->schema_version);
    feed_str_le(&ctx, index->repo_id, sizeof(index->repo_id));
    feed_u32_le(&ctx, (uint32_t)index->channel);
    feed_u64_le(&ctx, index->serial);
    feed_u64_le(&ctx, index->issued_epoch);
    feed_u64_le(&ctx, index->expires_epoch);
    feed_u32_le(&ctx, index->entry_count);

    for (uint32_t i = 0; i < index->entry_count; i++) {
        const pkg_repo_entry_t *e = &index->entries[i];
        feed_str_le(&ctx, e->cap_id, sizeof(e->cap_id));
        feed_str_le(&ctx, e->display_name, sizeof(e->display_name));
        feed_str_le(&ctx, e->publisher_id, sizeof(e->publisher_id));
        feed_ver_le(&ctx, &e->version);
        feed_ver_le(&ctx, &e->min_os_version);
        feed_u32_le(&ctx, (uint32_t)e->pack_class);
        feed_u32_le(&ctx, e->supported_archs);
        feed_u64_le(&ctx, e->download_size_bytes);
        feed_u64_le(&ctx, e->installed_size_bytes);
        feed_u64_le(&ctx, e->staging_size_bytes);
        feed_str_le(&ctx, e->archive_rel_path, sizeof(e->archive_rel_path));
        sha256_update(&ctx, e->archive_sha256, SHA256_DIGEST_SIZE);
        sha256_update(&ctx, e->manifest_sha256, SHA256_DIGEST_SIZE);
    }

    sha256_final(&ctx, out_sha256);
    return 0;
}

int pkg_repo_index_bind_metadata(const pkg_repo_index_t *index,
                                 pkg_repo_metadata_t *meta) {
    if (!index || !meta) {
        return -EINVAL;
    }
    meta->package_count = index->entry_count;
    return pkg_repo_index_compute_digest(index, meta->index_sha256);
}

/* --------------------------------------------------------------------------
 * Index Validation & Lookup
 * -------------------------------------------------------------------------- */

static int validate_entry(const pkg_repo_index_t *index,
                          uint32_t idx,
                          cap_manifest_validation_result_t *diag) {
    const pkg_repo_entry_t *e = &index->entries[idx];
    if (!cap_manifest_is_valid_reverse_dns_id(e->cap_id, sizeof(e->cap_id))) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.cap_id", "invalid capability ID");
    }
    if (!cap_manifest_is_valid_nonempty_text(e->display_name, sizeof(e->display_name))) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.display_name", "empty display name");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(e->publisher_id, sizeof(e->publisher_id))) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.publisher_id", "invalid publisher ID");
    }
    if (e->version.major == 0 && e->version.minor == 0 && e->version.patch == 0) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.version", "zero entry version");
    }
    if (e->min_os_version.major == 0 && e->min_os_version.minor == 0 && e->min_os_version.patch == 0) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.min_os_version", "zero min OS version");
    }
    if (e->pack_class < CAP_PACK_BASE || e->pack_class > CAP_PACK_DRIVER_EXT) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.pack_class", "invalid pack class");
    }
    if (e->supported_archs == CAP_ARCH_NONE || (e->supported_archs & ~CAP_ARCH_ANY) != 0) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.supported_archs", "invalid arch mask");
    }
    if (e->download_size_bytes == 0 || e->installed_size_bytes == 0) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.size", "package sizes must be > 0");
    }
    if (!is_safe_rel_path(e->archive_rel_path, sizeof(e->archive_rel_path))) {
        return cap_manifest_fail_validation(diag, -EINVAL, "index.entry.archive_rel_path",
                                            "unsafe or traversing archive path");
    }
    if (cap_manifest_is_zero_bytes(e->archive_sha256, SHA256_DIGEST_SIZE) ||
        cap_manifest_is_zero_bytes(e->manifest_sha256, SHA256_DIGEST_SIZE)) {
        return cap_manifest_fail_validation(diag, -EBADMSG, "index.entry.sha256",
                                            "missing archive or manifest SHA-256 digest");
    }

    for (uint32_t j = 0; j < idx; j++) {
        const pkg_repo_entry_t *prev = &index->entries[j];
        if (kstrcmp(prev->cap_id, e->cap_id) == 0 &&
            app_contract_version_compare(&prev->version, &e->version) == 0 &&
            (prev->supported_archs & e->supported_archs) != 0) {
            return cap_manifest_fail_validation(diag, -EEXIST, "index.entry",
                                                "duplicate capability/version/arch index entry");
        }
    }
    return 0;
}

int pkg_repo_index_validate(const pkg_repo_index_t *index,
                            const pkg_repo_metadata_t *meta,
                            cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!index) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "index", "null repository index");
    }
    if (index->magic != PKG_REPO_INDEX_MAGIC) {
        return cap_manifest_fail_validation(out_diag, -EBADMSG, "index.magic", "invalid repository index magic");
    }
    if (index->schema_version != PKG_REPO_INDEX_SCHEMA_VERSION) {
        return cap_manifest_fail_validation(out_diag, -EPROTONOSUPPORT, "index.schema_version",
                                            "unsupported repository index version");
    }
    if (!cap_manifest_is_valid_reverse_dns_id(index->repo_id, sizeof(index->repo_id))) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "index.repo_id", "invalid reverse-DNS repo_id");
    }
    if (index->channel < CAP_CHANNEL_STABLE || index->channel > CAP_CHANNEL_LOCAL) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "index.channel", "invalid channel");
    }
    if (index->serial == 0 || index->issued_epoch == 0 || index->expires_epoch <= index->issued_epoch) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "index.serial",
                                            "invalid index serial or validity window");
    }
    if (index->entry_count > PKG_REPO_MAX_ENTRIES) {
        return cap_manifest_fail_validation(out_diag, -EOVERFLOW, "index.entry_count",
                                            "index entry count exceeds schema bound");
    }

    for (uint32_t i = 0; i < index->entry_count; i++) {
        int rc = validate_entry(index, i, out_diag);
        if (rc != 0) {
            return rc;
        }
    }

    if (meta) {
        if (kstrcmp(index->repo_id, meta->repo_id) != 0 ||
            index->channel != meta->channel ||
            index->serial != meta->serial ||
            index->issued_epoch != meta->issued_epoch ||
            index->expires_epoch != meta->expires_epoch) {
            return cap_manifest_fail_validation(out_diag, -EBADMSG, "index.meta_match",
                                                "index header does not match signed repository metadata");
        }
        if (index->entry_count != meta->package_count) {
            return cap_manifest_fail_validation(out_diag, -EBADMSG, "index.entry_count",
                                                "index entry_count mismatches metadata package_count");
        }

        uint8_t digest[SHA256_DIGEST_SIZE];
        int rc = pkg_repo_index_compute_digest(index, digest);
        if (rc != 0) {
            return cap_manifest_fail_validation(out_diag, rc, "index.digest", "digest calculation failed");
        }
        if (!crypto_ct_equal(digest, meta->index_sha256, SHA256_DIGEST_SIZE)) {
            return cap_manifest_fail_validation(out_diag, -EILSEQ, "index.sha256",
                                                "repository index SHA-256 does not match signed metadata");
        }
    }

    return 0;
}

int pkg_repo_index_find_best(const pkg_repo_index_t *index,
                             const char *cap_id,
                             const cap_version_constraint_t *constraint,
                             cap_manifest_arch_t host_arch,
                             const app_contract_version_t *host_os_ver,
                             const pkg_repo_entry_t **out_entry) {
    if (!index || !cap_id || !out_entry || host_arch == CAP_ARCH_NONE) {
        return -EINVAL;
    }

    const pkg_repo_entry_t *best = NULL;
    bool saw_id = false;
    bool saw_arch = false;

    for (uint32_t i = 0; i < index->entry_count; i++) {
        const pkg_repo_entry_t *e = &index->entries[i];
        if (kstrcmp(e->cap_id, cap_id) != 0) {
            continue;
        }
        saw_id = true;
        if ((e->supported_archs & (uint32_t)host_arch) == 0) {
            continue;
        }
        saw_arch = true;
        if (host_os_ver && !app_contract_is_compatible(&e->min_os_version, host_os_ver)) {
            continue;
        }
        if (constraint && !cap_manifest_check_version_constraint(constraint, &e->version)) {
            continue;
        }
        if (!best || app_contract_version_compare(&e->version, &best->version) > 0) {
            best = e;
        }
    }

    if (!best) {
        if (saw_id && !saw_arch) {
            return -ENOTSUP;
        }
        return -ENOENT;
    }

    *out_entry = best;
    return 0;
}

/* --------------------------------------------------------------------------
 * Serialization & Untrusted Text Index Parser
 * -------------------------------------------------------------------------- */

static int append_fmt(char *buf, size_t cap, size_t *pos, const char *str) {
    size_t len = kstrlen(str);
    if (*pos + len >= cap) {
        return -ENOSPC;
    }
    kmemcpy(buf + *pos, str, len);
    *pos += len;
    buf[*pos] = '\0';
    return 0;
}

static const char *channel_to_str(cap_update_channel_t ch) {
    switch (ch) {
        case CAP_CHANNEL_STABLE:  return "stable";
        case CAP_CHANNEL_LTS:     return "lts";
        case CAP_CHANNEL_BETA:    return "beta";
        case CAP_CHANNEL_NIGHTLY: return "nightly";
        case CAP_CHANNEL_LOCAL:   return "local";
        default:                  return NULL;
    }
}

int pkg_repo_index_serialize(const pkg_repo_index_t *index,
                             char *out_buf,
                             size_t buf_cap,
                             size_t *out_len) {
    if (!index || !out_buf || buf_cap < 64) {
        return -EINVAL;
    }
    int rc = pkg_repo_index_validate(index, NULL, NULL);
    if (rc != 0) {
        return rc;
    }

    const char *ch_str = channel_to_str(index->channel);
    if (!ch_str) {
        return -EINVAL;
    }

    size_t pos = 0;
    out_buf[0] = '\0';
    char line[768];
    int n = ksnprintf(line, sizeof(line),
                      "ZRIX|%u|%s|%s|%llu|%llu|%llu|%u\n",
                      (unsigned int)index->schema_version,
                      index->repo_id,
                      ch_str,
                      (unsigned long long)index->serial,
                      (unsigned long long)index->issued_epoch,
                      (unsigned long long)index->expires_epoch,
                      (unsigned int)index->entry_count);
    if (n < 0 || (size_t)n >= sizeof(line)) return -ENOSPC;
    rc = append_fmt(out_buf, buf_cap, &pos, line);
    if (rc != 0) return rc;

    for (uint32_t i = 0; i < index->entry_count; i++) {
        const pkg_repo_entry_t *e = &index->entries[i];
        char ver_str[32], min_os_str[32];
        char arch_hex[SHA256_HEX_STRING_SIZE], man_hex[SHA256_HEX_STRING_SIZE];
        if (app_contract_version_format(&e->version, ver_str, sizeof(ver_str)) != 0 ||
            app_contract_version_format(&e->min_os_version, min_os_str, sizeof(min_os_str)) != 0) {
            return -EINVAL;
        }
        sha256_to_hex(e->archive_sha256, arch_hex);
        sha256_to_hex(e->manifest_sha256, man_hex);

        n = ksnprintf(line, sizeof(line),
                      "PKG|%s|%s|%s|%s|%s|%u|%u|%llu|%llu|%llu|%s|%s|%s\n",
                      e->cap_id,
                      e->display_name,
                      e->publisher_id,
                      ver_str,
                      min_os_str,
                      (unsigned int)e->pack_class,
                      (unsigned int)e->supported_archs,
                      (unsigned long long)e->download_size_bytes,
                      (unsigned long long)e->installed_size_bytes,
                      (unsigned long long)e->staging_size_bytes,
                      e->archive_rel_path,
                      arch_hex,
                      man_hex);
        if (n < 0 || (size_t)n >= sizeof(line)) return -ENOSPC;
        rc = append_fmt(out_buf, buf_cap, &pos, line);
        if (rc != 0) return rc;
    }

    if (out_len) {
        *out_len = pos;
    }
    return 0;
}

static int parse_u64_dec(const char *s, uint64_t *out) {
    if (!s || !*s) return -EINVAL;
    uint64_t val = 0;
    while (*s) {
        if (*s < '0' || *s > '9') return -EINVAL;
        uint64_t d = (uint64_t)(*s++ - '0');
        if (val > (UINT64_MAX - d) / 10ULL) return -EOVERFLOW;
        val = val * 10ULL + d;
    }
    *out = val;
    return 0;
}

static int parse_sha256_hex(const char *hex, uint8_t out[SHA256_DIGEST_SIZE]) {
    if (!hex || kstrlen(hex) != SHA256_DIGEST_SIZE * 2) {
        return -EINVAL;
    }
    for (size_t i = 0; i < SHA256_DIGEST_SIZE; i++) {
        uint8_t byte = 0;
        for (size_t j = 0; j < 2; j++) {
            char c = hex[i * 2 + j];
            uint8_t nib;
            if (c >= '0' && c <= '9') nib = (uint8_t)(c - '0');
            else if (c >= 'a' && c <= 'f') nib = (uint8_t)(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') nib = (uint8_t)(10 + c - 'A');
            else return -EINVAL;
            byte = (uint8_t)((byte << 4) | nib);
        }
        out[i] = byte;
    }
    return 0;
}

static size_t split_pipe_fields(char *buf, char **parts, size_t max_parts) {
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

static int parse_header_line(pkg_repo_index_t *index, char *line, uint32_t *out_expected_count) {
    char *parts[9];
    if (split_pipe_fields(line, parts, 8) != 8) {
        return -EBADMSG;
    }
    if (kstrcmp(parts[0], "ZRIX") != 0) {
        return -EBADMSG;
    }

    uint64_t schema = 0, serial = 0, issued = 0, expires = 0, cnt = 0;
    if (parse_u64_dec(parts[1], &schema) != 0 || schema != PKG_REPO_INDEX_SCHEMA_VERSION) {
        return -EPROTONOSUPPORT;
    }

    cap_update_channel_t ch = CAP_CHANNEL_STABLE;
    if (kstrcmp(parts[3], "stable") == 0) ch = CAP_CHANNEL_STABLE;
    else if (kstrcmp(parts[3], "lts") == 0) ch = CAP_CHANNEL_LTS;
    else if (kstrcmp(parts[3], "beta") == 0) ch = CAP_CHANNEL_BETA;
    else if (kstrcmp(parts[3], "nightly") == 0) ch = CAP_CHANNEL_NIGHTLY;
    else if (kstrcmp(parts[3], "local") == 0) ch = CAP_CHANNEL_LOCAL;
    else return -EINVAL;

    if (parse_u64_dec(parts[4], &serial) != 0 ||
        parse_u64_dec(parts[5], &issued) != 0 ||
        parse_u64_dec(parts[6], &expires) != 0 ||
        parse_u64_dec(parts[7], &cnt) != 0) {
        return -EINVAL;
    }
    if (cnt > PKG_REPO_MAX_ENTRIES) {
        return -EOVERFLOW;
    }

    *out_expected_count = (uint32_t)cnt;
    return pkg_repo_index_init(index, parts[2], ch, serial, issued, expires);
}

static int parse_pkg_line(pkg_repo_index_t *index, char *line) {
    char *parts[15];
    if (split_pipe_fields(line, parts, 14) != 14) {
        return -EBADMSG;
    }
    if (kstrcmp(parts[0], "PKG") != 0) {
        return -EBADMSG;
    }

    pkg_repo_entry_t e;
    kmemset(&e, 0, sizeof(e));
    kstrlcpy(e.cap_id, parts[1], sizeof(e.cap_id));
    kstrlcpy(e.display_name, parts[2], sizeof(e.display_name));
    kstrlcpy(e.publisher_id, parts[3], sizeof(e.publisher_id));

    if (app_contract_version_parse(&e.version, parts[4]) != 0 ||
        app_contract_version_parse(&e.min_os_version, parts[5]) != 0) {
        return -EINVAL;
    }

    uint64_t pclass = 0, archs = 0;
    if (parse_u64_dec(parts[6], &pclass) != 0 ||
        parse_u64_dec(parts[7], &archs) != 0 ||
        parse_u64_dec(parts[8], &e.download_size_bytes) != 0 ||
        parse_u64_dec(parts[9], &e.installed_size_bytes) != 0 ||
        parse_u64_dec(parts[10], &e.staging_size_bytes) != 0) {
        return -EINVAL;
    }
    if (pclass > CAP_PACK_DRIVER_EXT || archs > UINT32_MAX) {
        return -EINVAL;
    }
    e.pack_class = (cap_manifest_pack_class_t)pclass;
    e.supported_archs = (uint32_t)archs;

    kstrlcpy(e.archive_rel_path, parts[11], sizeof(e.archive_rel_path));
    if (parse_sha256_hex(parts[12], e.archive_sha256) != 0 ||
        parse_sha256_hex(parts[13], e.manifest_sha256) != 0) {
        return -EBADMSG;
    }

    return pkg_repo_index_add_entry(index, &e);
}

int pkg_repo_index_parse(pkg_repo_index_t *index,
                         const char *text,
                         size_t text_len,
                         cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!index || !text || text_len == 0) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "index.text", "empty or null index text");
    }
    if (text_len > PKG_REPO_INDEX_MAX_TEXT_BYTES) {
        return cap_manifest_fail_validation(out_diag, -E2BIG, "index.text", "index text exceeds maximum size");
    }

    kmemset(index, 0, sizeof(*index));
    char line[768];
    size_t pos = 0;
    bool saw_header = false;
    uint32_t expected_count = 0;

    while (pos < text_len) {
        size_t end = pos;
        while (end < text_len && text[end] != '\n' && text[end] != '\r') {
            if (text[end] == '\0') {
                return cap_manifest_fail_validation(out_diag, -EILSEQ, "index.text",
                                                    "embedded NUL byte in repository index");
            }
            end++;
        }

        size_t line_len = end - pos;
        if (line_len >= sizeof(line)) {
            return cap_manifest_fail_validation(out_diag, -E2BIG, "index.line", "index line exceeds buffer bound");
        }

        if (line_len > 0) {
            kmemcpy(line, text + pos, line_len);
            line[line_len] = '\0';
            if (line[0] != '#') {
                int rc = 0;
                if (!saw_header) {
                    rc = parse_header_line(index, line, &expected_count);
                    if (rc != 0) {
                        return cap_manifest_fail_validation(out_diag, rc, "index.header",
                                                            "malformed repository index header");
                    }
                    saw_header = true;
                } else {
                    rc = parse_pkg_line(index, line);
                    if (rc != 0) {
                        return cap_manifest_fail_validation(out_diag, rc, "index.entry",
                                                            "malformed repository package line");
                    }
                }
            }
        }

        pos = end;
        while (pos < text_len && (text[pos] == '\n' || text[pos] == '\r')) {
            pos++;
        }
    }

    if (!saw_header) {
        return cap_manifest_fail_validation(out_diag, -EBADMSG, "index.header", "missing repository index header");
    }
    if (index->entry_count != expected_count) {
        return cap_manifest_fail_validation(out_diag, -EBADMSG, "index.entry_count",
                                            "truncated or mismatched entry count in index");
    }

    return pkg_repo_index_validate(index, NULL, out_diag);
}
